#include "PngOutput.h"

#include "ArapDeformer.h"
#include "OffscreenRenderer.h"
#include "PhysicsSimulator.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>
#include <memory>
#include <stdexcept>

namespace aerig::render
{
namespace
{
using Microsoft::WRL::ComPtr;

class ComApartment
{
public:
    ComApartment()
    {
        if (FAILED(init_) && init_ != RPC_E_CHANGED_MODE)
        {
            throw std::runtime_error("无法初始化 Windows 图像组件。");
        }
    }
    ~ComApartment()
    {
        if (SUCCEEDED(init_))
        {
            CoUninitialize();
        }
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    HRESULT init_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
};

class PngEncoder
{
public:
    PngEncoder()
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory_))))
        {
            throw std::runtime_error("无法启动 PNG 编码器。");
        }
    }

    void WriteFile(const std::filesystem::path& path, int width, int height, std::vector<std::uint8_t>& rgba)
    {
        ComPtr<IWICStream> stream;
        if (FAILED(factory_->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)))
        {
            throw std::runtime_error("无法创建 PNG 文件。");
        }
        Encode(stream.Get(), width, height, rgba);
    }

    void Encode(IStream* stream, int width, int height, std::vector<std::uint8_t>& rgba)
    {
        if (width <= 0 || height <= 0 || static_cast<std::uint64_t>(width) * height * 4 != rgba.size() ||
            rgba.size() > std::numeric_limits<UINT>::max())
        {
            throw std::runtime_error("PNG 像素缓冲尺寸无效。");
        }
        // The renderer blends into premultiplied RGBA; WIC PNG expects straight BGRA.
        for (std::size_t i = 0; i < rgba.size(); i += 4)
        {
            const unsigned alpha = rgba[i + 3];
            if (alpha > 0 && alpha < 255)
            {
                for (std::size_t channel = 0; channel < 3; ++channel)
                {
                    const unsigned color = (rgba[i + channel] * 255u + alpha / 2) / alpha;
                    rgba[i + channel] = static_cast<std::uint8_t>(std::min(color, 255u));
                }
            }
            std::swap(rgba[i], rgba[i + 2]);
        }
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        if (FAILED(factory_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
            FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) ||
            FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
            FAILED(frame->SetSize(width, height)) || FAILED(frame->SetPixelFormat(&format)) ||
            format != GUID_WICPixelFormat32bppBGRA ||
            FAILED(frame->WritePixels(height, width * 4, static_cast<UINT>(rgba.size()), rgba.data())) ||
            FAILED(frame->Commit()) || FAILED(encoder->Commit()))
        {
            throw std::runtime_error("无法编码或写入 PNG。请检查输出目录和可用磁盘空间。");
        }
    }

private:
    ComApartment apartment_;
    ComPtr<IWICImagingFactory> factory_;
};

std::filesystem::path FrameName(std::uint32_t index, int digits)
{
    wchar_t name[32]{};
    std::swprintf(name, std::size(name), L"frame_%0*u.png", digits, index);
    return name;
}

class StagedSequence
{
public:
    explicit StagedSequence(const std::filesystem::path& parent)
    {
        GUID guid{};
        wchar_t id[40]{};
        if (FAILED(CoCreateGuid(&guid)) || StringFromGUID2(guid, id, static_cast<int>(std::size(id))) == 0)
        {
            throw std::runtime_error("无法生成 PNG 导出目录名称。");
        }
        folder_ = parent / (std::wstring(L".rig-png-") + id);
        if (!CreateDirectoryW(folder_.c_str(), nullptr))
        {
            throw std::runtime_error("无法在所选位置创建 PNG 序列目录。");
        }
    }

    ~StagedSequence()
    {
        if (!folder_.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(folder_, ec);
        }
    }
    StagedSequence(const StagedSequence&) = delete;
    StagedSequence& operator=(const StagedSequence&) = delete;

    const std::filesystem::path& Folder() const noexcept { return folder_; }

    std::filesystem::path Publish(std::stop_token stop)
    {
        const auto parent = folder_.parent_path();
        for (unsigned suffix = 1; suffix < 100000 && !stop.stop_requested(); ++suffix)
        {
            const auto name = suffix == 1 ? std::wstring(L"Rig_PNG") : L"Rig_PNG_" + std::to_wstring(suffix);
            auto output = parent / name;
            if (MoveFileExW(folder_.c_str(), output.c_str(), MOVEFILE_WRITE_THROUGH))
            {
                folder_.clear();
                return output;
            }
            std::error_code error;
            if (!std::filesystem::exists(output, error) || error)
            {
                throw std::runtime_error("无法提交 PNG 序列目录。");
            }
        }
        if (stop.stop_requested())
        {
            return {};
        }
        throw std::runtime_error("导出目录名称已用完，请选择其他文件夹。");
    }

private:
    std::filesystem::path folder_;
};

// Keep a matching cache or bake only the clip that the exporter will render.
template <typename Cache, typename Bake>
void PreparePhysics(const RigDocument& doc, std::size_t clip,
                    std::vector<std::shared_ptr<const Cache>>& caches, std::stop_token stop, Bake bake,
                    const char* errorMessage)
{
    if (stop.stop_requested())
    {
        return;
    }
    const auto duration = doc.animations[clip].durationSeconds;
    std::erase_if(caches, [&](const auto& item) {
        return item && item->clipIndex == clip && (item->looping != doc.loopAnimation ||
                                                  item->durationSeconds != duration);
    });
    if (std::ranges::any_of(caches, [&](const auto& item) { return item && item->clipIndex == clip; }))
    {
        return;
    }
    auto baked = bake(doc, clip, PhysicsBakeSettings{.looping = doc.loopAnimation, .stop = stop});
    if (baked)
    {
        caches.push_back(std::make_shared<const Cache>(std::move(*baked)));
    }
    else if (!stop.stop_requested())
    {
        throw std::runtime_error(errorMessage);
    }
}

PngSequenceResult Cancelled()
{
    return {.status = PngSequenceStatus::Cancelled};
}
} // namespace

std::string EncodePng(int width, int height, std::vector<std::uint8_t>& rgba)
{
    PngEncoder encoder;
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)))
    {
        throw std::runtime_error("无法创建 PNG 内存流。");
    }
    encoder.Encode(stream.Get(), width, height, rgba);
    STATSTG stat{};
    LARGE_INTEGER origin{};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > std::numeric_limits<ULONG>::max() ||
        FAILED(stream->Seek(origin, STREAM_SEEK_SET, nullptr)))
    {
        throw std::runtime_error("无法读取编码后的 PNG。");
    }
    std::string png(static_cast<std::size_t>(stat.cbSize.QuadPart), '\0');
    ULONG read = 0;
    if (FAILED(stream->Read(png.data(), static_cast<ULONG>(png.size()), &read)) || read != png.size())
    {
        throw std::runtime_error("PNG 数据读取不完整。");
    }
    return png;
}

PngSequenceResult ExportPngSequence(
    RigDocument snapshot, const PngSequenceRequest& request, std::stop_token stop,
    const std::function<void(std::uint32_t, std::uint32_t)>& progress)
{
    try
    {
        if (stop.stop_requested())
        {
            return Cancelled();
        }
        if (request.width <= 0 || request.height <= 0 || request.width > 16384 || request.height > 16384 ||
            !std::isfinite(request.fps) || request.fps <= 0 || request.parentFolder.empty())
        {
            throw std::runtime_error("PNG 导出的目录、画布尺寸或帧率无效。");
        }
        const auto clip = snapshot.activeAnimationIndex;
        if (!snapshot.animations.empty() && clip >= snapshot.animations.size())
        {
            throw std::runtime_error("找不到要导出的动画片段。");
        }
        const bool hasClip = !snapshot.animations.empty();
        const double duration = hasClip ? snapshot.animations[clip].durationSeconds : request.durationWithoutClip;
        const double exactFrames = duration * request.fps;
        if (!std::isfinite(exactFrames) || duration < 0 || exactFrames >= std::numeric_limits<std::uint32_t>::max())
        {
            throw std::runtime_error("动画时长无效或导出帧数超出范围。");
        }
        // Ignore numerical noise at an integer frame boundary.
        const double tolerance = 8 * std::numeric_limits<double>::epsilon() * std::max(1.0, exactFrames);
        const auto frames = static_cast<std::uint32_t>(std::max(1.0, std::ceil(exactFrames - tolerance)));
        const int digits = std::max(6, static_cast<int>(std::to_wstring(frames).size()));

        if (hasClip && duration > 0)
        {
            if (std::ranges::any_of(snapshot.physicsConstraints, [](const PhysicsConstraint& physics) {
                return physics.enabled && physics.mix > 0;
            }))
            {
                PreparePhysics(snapshot, clip, snapshot.physicsCaches, stop, BakePhysicsClip,
                               "无法烘焙当前片段的骨骼物理。");
            }
            if (std::ranges::any_of(snapshot.meshes, [](const Mesh& mesh) {
                return std::ranges::any_of(mesh.pins, [](const Pin& pin) {
                    return pin.enabled && pin.kind != PinKind::Starch && pin.physics.enabled && pin.physics.mix > 0;
                });
            }))
            {
                PreparePhysics(snapshot, clip, snapshot.pinPhysicsCaches, stop, BakePinPhysicsClip,
                               "无法烘焙当前片段的图钉物理。");
            }
        }
        if (stop.stop_requested())
        {
            return Cancelled();
        }

        StagedSequence stage(request.parentFolder);
        PngEncoder encoder;
        snapshot.color.r *= snapshot.color.a;
        snapshot.color.g *= snapshot.color.a;
        snapshot.color.b *= snapshot.color.a;
        DocumentRenderRequest frame{.width = request.width, .height = request.height,
                                     .document = &snapshot, .evaluateAnimation = true};
        std::vector<std::uint8_t> pixels;
        if (progress)
        {
            progress(0, frames);
        }
        for (std::uint32_t i = 0; i < frames; ++i)
        {
            if (stop.stop_requested())
            {
                return Cancelled();
            }
            frame.timeSeconds = static_cast<double>(i) / request.fps;
            std::string renderError;
            if (!RenderDocumentToRgba(frame, pixels, renderError))
            {
                throw std::runtime_error("离屏渲染 PNG 帧失败。" + renderError);
            }
            if (stop.stop_requested())
            {
                return Cancelled();
            }
            encoder.WriteFile(stage.Folder() / FrameName(i + 1, digits), request.width, request.height, pixels);
            if (progress)
            {
                progress(i + 1, frames);
            }
        }
        auto output = stage.Publish(stop);
        if (output.empty())
        {
            return Cancelled();
        }
        return {PngSequenceStatus::Completed, std::move(output), frames, {}};
    }
    catch (const std::exception& error)
    {
        return {.status = PngSequenceStatus::Failed, .error = error.what()};
    }
}
} // namespace aerig::render
