#include "ImageImport.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#include "stb_image.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincodec.h>

#include <cstring>
#include <fstream>
#include <limits>
#include <vector>

namespace aerig
{
namespace
{
std::string PathToUtf8String(const std::filesystem::path& path)
{
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// 当 stb_image 无法识别（例如伪 PNG 后缀的 WebP / TIFF / HEIF）时，使用 Windows 内置 WIC 解码兜底。
bool DecodeImageWithWic(std::span<const std::uint8_t> bytes,
                        std::uint32_t& outWidth,
                        std::uint32_t& outHeight,
                        std::vector<std::uint8_t>& outRgba)
{
    if (bytes.empty() || bytes.size() > static_cast<std::size_t>(std::numeric_limits<DWORD>::max()))
    {
        return false;
    }

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool needUninit = SUCCEEDED(coHr);

    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    bool ok = false;

    do
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,
                                    nullptr,
                                    CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))) ||
            factory == nullptr)
        {
            break;
        }
        if (FAILED(factory->CreateStream(&stream)) || stream == nullptr)
        {
            break;
        }
        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))))
        {
            break;
        }
        if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            decoder == nullptr)
        {
            break;
        }
        if (FAILED(decoder->GetFrame(0, &frame)) || frame == nullptr)
        {
            break;
        }
        UINT w = 0;
        UINT h = 0;
        if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0)
        {
            break;
        }
        const std::uint64_t totalBytes = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * 4ull;
        if (totalBytes > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()))
        {
            break;
        }
        if (FAILED(factory->CreateFormatConverter(&converter)) || converter == nullptr)
        {
            break;
        }
        if (FAILED(converter->Initialize(frame,
                                         GUID_WICPixelFormat32bppRGBA,
                                         WICBitmapDitherTypeNone,
                                         nullptr,
                                         0.0,
                                         WICBitmapPaletteTypeCustom)))
        {
            break;
        }
        outRgba.resize(static_cast<std::size_t>(totalBytes));
        if (FAILED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(totalBytes), outRgba.data())))
        {
            outRgba.clear();
            break;
        }
        outWidth = static_cast<std::uint32_t>(w);
        outHeight = static_cast<std::uint32_t>(h);
        ok = true;
    } while (false);

    if (converter != nullptr)
        converter->Release();
    if (frame != nullptr)
        frame->Release();
    if (decoder != nullptr)
        decoder->Release();
    if (stream != nullptr)
        stream->Release();
    if (factory != nullptr)
        factory->Release();
    if (needUninit)
        CoUninitialize();
    return ok;
}
} // namespace

ImageImportResult DecodePngMemory(std::span<const std::uint8_t> pngBytes, std::string_view layerName)
{
    ImageImportResult result;
    if (pngBytes.empty())
    {
        result.errorMessage = "图像数据为空。";
        return result;
    }
    if (pngBytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        result.errorMessage = "图像数据过大，无法解码。";
        return result;
    }

    int width = 0;
    int height = 0;
    int channelsInFile = 0;
    stbi_uc* decoded = stbi_load_from_memory(
        pngBytes.data(), static_cast<int>(pngBytes.size()), &width, &height, &channelsInFile, 4);
    if (decoded != nullptr)
    {
        if (width <= 0 || height <= 0)
        {
            stbi_image_free(decoded);
            result.errorMessage = "图像尺寸无效。";
            return result;
        }

        const std::uint64_t byteCount = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ull;
        if (byteCount > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()))
        {
            stbi_image_free(decoded);
            result.errorMessage = "图像像素缓冲区超出上限。";
            return result;
        }

        ImageLayer layer;
        layer.name = layerName.empty() ? "图像图层" : std::string(layerName);
        layer.width = static_cast<std::uint32_t>(width);
        layer.height = static_cast<std::uint32_t>(height);
        layer.opacity = 1.0f;
        layer.visible = true;
        layer.rgbaPixels.resize(static_cast<std::size_t>(byteCount));
        std::memcpy(layer.rgbaPixels.data(), decoded, static_cast<std::size_t>(byteCount));
        stbi_image_free(decoded);

        result.layer = std::move(layer);
        return result;
    }

    // 兜底：使用 Windows WIC 解码（兼容伪 PNG 后缀的 WebP / TIFF / HEIF 等格式）
    std::uint32_t wicW = 0;
    std::uint32_t wicH = 0;
    std::vector<std::uint8_t> wicRgba;
    if (DecodeImageWithWic(pngBytes, wicW, wicH, wicRgba))
    {
        ImageLayer layer;
        layer.name = layerName.empty() ? "图像图层" : std::string(layerName);
        layer.width = wicW;
        layer.height = wicH;
        layer.opacity = 1.0f;
        layer.visible = true;
        layer.rgbaPixels = std::move(wicRgba);
        result.layer = std::move(layer);
        return result;
    }

    const char* reason = stbi_failure_reason();
    result.errorMessage = reason != nullptr
                              ? (std::string("图像解码失败（") + reason + "），请确认文件未损坏或转为标准 PNG。")
                              : "图像解码失败，请确认文件未损坏或转为标准 PNG。";
    return result;
}

ImageImportResult LoadPngFile(const std::filesystem::path& filePath)
{
    ImageImportResult result;
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file)
    {
        result.errorMessage = "无法打开图像文件。";
        return result;
    }

    const std::streampos endPos = file.tellg();
    if (endPos <= 0)
    {
        result.errorMessage = "图像文件为空或无法读取大小。";
        return result;
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(endPos));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
    {
        result.errorMessage = "读取图像文件内容失败。";
        return result;
    }

    const std::string stem = PathToUtf8String(filePath.stem());
    return DecodePngMemory(bytes, stem);
}
} // namespace aerig
