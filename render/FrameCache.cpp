#include "FrameCache.h"

#include "DocumentSerialization.h"
#include "PngOutput.h"
#include "stb_image.h"

#include <lz4.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <system_error>
#include <unordered_map>

namespace aerig::render
{
namespace
{
constexpr std::array<char, 4> kManifestMagic{'A', 'R', 'G', 'C'};
constexpr std::array<char, 4> kFrameMagic{'A', 'R', 'G', 'F'};
constexpr std::uint32_t kManifestVersion = 1;

struct ManifestRecord
{
    std::array<char, 4> magic = kManifestMagic;
    std::uint32_t version = kManifestVersion;
    std::uint64_t docHash = 0;
    double fps = 30.0;
    double durationSeconds = 0.0;
    std::uint32_t clipIndex = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint32_t frameCount = 0;
    std::uint8_t looping = 1;
    std::uint8_t enabled = 1;
    std::uint8_t format = 0; // 0 = Lz4, 1 = PngSequence
    std::uint8_t reserved = 0;
    std::uint32_t reserved2 = 0;
};
static_assert(sizeof(ManifestRecord) == 56);

std::atomic<std::uint64_t> g_manifestCacheEpoch{1};

void BumpManifestCacheEpoch() noexcept
{
    g_manifestCacheEpoch.fetch_add(1, std::memory_order_release);
}

struct FrameFileHeader
{
    std::array<char, 4> magic = kFrameMagic;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint32_t rawSize = 0;
    std::uint32_t compressedSize = 0;
};
static_assert(sizeof(FrameFileHeader) == 20);

std::filesystem::path ResolveCacheRoot(const std::filesystem::path& cacheRoot)
{
    return cacheRoot.empty() ? DefaultFrameCacheRoot() : cacheRoot;
}

std::string HexHash16(std::uint64_t hash)
{
    char buf[24] = {};
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(buf);
}

std::filesystem::path ClipCacheDir(
    const std::filesystem::path& root, std::uint64_t docHash, std::uint32_t clipIndex)
{
    return root / HexHash16(docHash) / ("clip_" + std::to_string(clipIndex));
}

std::filesystem::path FrameFilePath(
    const std::filesystem::path& clipDir, std::uint32_t frameIndex, FrameCacheFormat format = FrameCacheFormat::Lz4)
{
    char name[32] = {};
    std::snprintf(
        name,
        sizeof(name),
        format == FrameCacheFormat::PngSequence ? "frame_%06u.png" : "frame_%06u.lz4",
        frameIndex);
    return clipDir / name;
}

bool ReadManifestFile(const std::filesystem::path& manifestPath, ManifestRecord& out)
{
    std::ifstream in(manifestPath, std::ios::binary);
    if (!in.is_open())
    {
        return false;
    }
    ManifestRecord tmp{};
    in.read(reinterpret_cast<char*>(&tmp), sizeof(tmp));
    if (!in || in.gcount() != static_cast<std::streamsize>(sizeof(tmp)))
    {
        return false;
    }
    if (tmp.magic != kManifestMagic || tmp.version != kManifestVersion)
    {
        return false;
    }
    out = tmp;
    return true;
}

bool WriteManifestAtomic(const std::filesystem::path& clipDir, const ManifestRecord& rec)
{
    const auto tmpPath = clipDir / "manifest.tmp";
    const auto finalPath = clipDir / "manifest.bin";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
        {
            return false;
        }
        out.write(reinterpret_cast<const char*>(&rec), sizeof(rec));
        out.flush();
        if (!out.good())
        {
            return false;
        }
    }
    return MoveFileExW(tmpPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

bool ManifestMatchesSpec(const ManifestRecord& m, const FrameCacheSpec& spec) noexcept
{
    return m.docHash == spec.docHash &&
           m.clipIndex == spec.clipIndex &&
           m.width == spec.width &&
           m.height == spec.height &&
           m.frameCount > 0 &&
           std::abs(m.fps - spec.fps) <= 1e-3 &&
           std::abs(m.durationSeconds - spec.durationSeconds) <= 1e-4 &&
           (m.looping != 0) == spec.looping;
}

std::uint64_t SumDirectoryBytes(const std::filesystem::path& dir)
{
    std::uint64_t total = 0;
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec))
    {
        return 0;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
    {
        if (ec)
        {
            break;
        }
        if (entry.is_regular_file(ec))
        {
            total += static_cast<std::uint64_t>(entry.file_size(ec));
        }
    }
    return total;
}

bool HasAnyAnimatedPin(const aerig::RigDocument& doc) noexcept
{
    for (const aerig::Mesh& mesh : doc.meshes)
    {
        for (const aerig::Pin& pin : mesh.pins)
        {
            if (pin.sway.enabled || pin.physics.enabled)
            {
                return true;
            }
        }
    }
    return false;
}

void ResampleRgbaBilinearRoi(const std::uint8_t* src,
                             int srcW,
                             int srcH,
                             int fullRenderW,
                             int fullRenderH,
                             int roiOffsetX,
                             int roiOffsetY,
                             std::uint8_t* dst,
                             int dstW,
                             int dstH) noexcept
{
    const double scaleToSrcX = static_cast<double>(srcW) / static_cast<double>(std::max(1, fullRenderW));
    const double scaleToSrcY = static_cast<double>(srcH) / static_cast<double>(std::max(1, fullRenderH));

    auto sampleClamped = [&](int sx, int sy, int c) -> float {
        const int cx = std::clamp(sx, 0, srcW - 1);
        const int cy = std::clamp(sy, 0, srcH - 1);
        return static_cast<float>(src[(static_cast<std::size_t>(cy) * srcW + cx) * 4 + c]);
    };

    for (int oy = 0; oy < dstH; ++oy)
    {
        const double fyFull = static_cast<double>(oy + roiOffsetY) + 0.5;
        const bool yInBounds = fyFull >= 0.0 && fyFull <= static_cast<double>(fullRenderH);
        const double syF = fyFull * scaleToSrcY - 0.5;
        const int y0 = static_cast<int>(std::floor(syF));
        const int y1 = y0 + 1;
        const float ty = static_cast<float>(syF - static_cast<double>(y0));

        std::uint8_t* dstRow = dst + static_cast<std::size_t>(oy) * dstW * 4;
        for (int ox = 0; ox < dstW; ++ox)
        {
            const double fxFull = static_cast<double>(ox + roiOffsetX) + 0.5;
            if (!yInBounds || fxFull < 0.0 || fxFull > static_cast<double>(fullRenderW))
            {
                dstRow[ox * 4 + 0] = 0;
                dstRow[ox * 4 + 1] = 0;
                dstRow[ox * 4 + 2] = 0;
                dstRow[ox * 4 + 3] = 0;
                continue;
            }
            const double sxF = fxFull * scaleToSrcX - 0.5;
            const int x0 = static_cast<int>(std::floor(sxF));
            const int x1 = x0 + 1;
            const float tx = static_cast<float>(sxF - static_cast<double>(x0));

            for (int c = 0; c < 4; ++c)
            {
                const float c00 = sampleClamped(x0, y0, c);
                const float c10 = sampleClamped(x1, y0, c);
                const float c01 = sampleClamped(x0, y1, c);
                const float c11 = sampleClamped(x1, y1, c);
                const float top = c00 + (c10 - c00) * tx;
                const float bot = c01 + (c11 - c01) * tx;
                const float val = top + (bot - top) * ty;
                dstRow[ox * 4 + c] = static_cast<std::uint8_t>(std::clamp(std::lround(val), 0L, 255L));
            }
        }
    }
}
} // namespace

std::filesystem::path DefaultFrameCacheRoot()
{
    wchar_t buf[MAX_PATH] = {};
    const DWORD overrideLen = GetEnvironmentVariableW(L"AE_RIG_CACHE_DIR", buf, MAX_PATH);
    if (overrideLen > 0 && overrideLen < MAX_PATH)
    {
        return std::filesystem::path(buf);
    }

    const DWORD localAppLen = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (localAppLen > 0 && localAppLen < MAX_PATH)
    {
        return std::filesystem::path(buf) / L"AeRig" / L"PreRenderCache";
    }

    const DWORD tempLen = GetTempPathW(MAX_PATH, buf);
    if (tempLen > 0 && tempLen < MAX_PATH)
    {
        return std::filesystem::path(buf) / L"AeRigPreRenderCache";
    }
    return std::filesystem::path(L"AeRigPreRenderCache");
}

std::uint64_t ComputeDocumentCacheHash(const aerig::RigDocument& doc)
{
    const auto bytes = aerig::SerializeDocument(doc);
    if (!bytes.has_value())
    {
        return 0;
    }
    std::uint64_t hash = 14695981039346656037ull;
    for (std::byte b : *bytes)
    {
        hash ^= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(b));
        hash *= 1099511628211ull;
    }
    return hash == 0 ? 1ull : hash;
}

FrameCacheSpec BuildFrameCacheSpec(
    const aerig::RigDocument& doc,
    std::size_t clipIndex,
    int canvasWidth,
    int canvasHeight,
    double fps,
    FrameCacheFormat format)
{
    FrameCacheSpec spec;
    spec.docHash = ComputeDocumentCacheHash(doc);
    spec.clipIndex = static_cast<std::uint32_t>(clipIndex);
    spec.width = std::max(0, canvasWidth);
    spec.height = std::max(0, canvasHeight);
    spec.fps = (std::isfinite(fps) && fps > 0.0) ? fps : 30.0;
    if (clipIndex < doc.animations.size() &&
        std::isfinite(doc.animations[clipIndex].durationSeconds) &&
        doc.animations[clipIndex].durationSeconds > 0.0)
    {
        spec.durationSeconds = doc.animations[clipIndex].durationSeconds;
    }
    else
    {
        spec.durationSeconds = 0.0;
    }
    spec.looping = doc.loopAnimation;
    spec.format = format;
    return spec;
}

FrameCacheInfo InspectFrameCache(const FrameCacheSpec& spec,
                                 std::optional<std::uint64_t> knownPriorHash,
                                 const std::filesystem::path& cacheRoot)
{
    FrameCacheInfo info;
    if (spec.docHash == 0)
    {
        return info;
    }
    const std::filesystem::path root = ResolveCacheRoot(cacheRoot);
    const std::filesystem::path clipDir = ClipCacheDir(root, spec.docHash, spec.clipIndex);
    info.cacheDir = clipDir;

    ManifestRecord rec{};
    std::error_code ec;
    if (ReadManifestFile(clipDir / "manifest.bin", rec))
    {
        const FrameCacheFormat recFmt =
            (rec.format == static_cast<std::uint8_t>(FrameCacheFormat::PngSequence))
                ? FrameCacheFormat::PngSequence
                : FrameCacheFormat::Lz4;
        if (std::filesystem::exists(FrameFilePath(clipDir, 0, recFmt), ec))
        {
            info.enabled = (rec.enabled != 0);
            info.format = recFmt;
            info.frameCount = rec.frameCount;
            info.totalBytes = SumDirectoryBytes(clipDir);
            info.cachedWidth = rec.width;
            info.cachedHeight = rec.height;
            info.cachedFps = rec.fps;
            info.status = ManifestMatchesSpec(rec, spec) ? FrameCacheStatus::Valid : FrameCacheStatus::Stale;
            return info;
        }
    }

    if (knownPriorHash.has_value() && *knownPriorHash != 0 && *knownPriorHash != spec.docHash)
    {
        const std::filesystem::path priorDir = ClipCacheDir(root, *knownPriorHash, spec.clipIndex);
        ManifestRecord priorRec{};
        if (ReadManifestFile(priorDir / "manifest.bin", priorRec))
        {
            info.status = FrameCacheStatus::Stale;
            info.enabled = (priorRec.enabled != 0);
            info.format = (priorRec.format == static_cast<std::uint8_t>(FrameCacheFormat::PngSequence))
                              ? FrameCacheFormat::PngSequence
                              : FrameCacheFormat::Lz4;
            info.frameCount = priorRec.frameCount;
            info.totalBytes = SumDirectoryBytes(priorDir);
            info.cachedWidth = priorRec.width;
            info.cachedHeight = priorRec.height;
            info.cachedFps = priorRec.fps;
            info.cacheDir = priorDir;
            return info;
        }
    }

    return info;
}

bool SetFrameCacheEnabled(
    const FrameCacheSpec& spec, bool enabled, const std::filesystem::path& cacheRoot)
{
    if (spec.docHash == 0)
    {
        return false;
    }
    const std::filesystem::path root = ResolveCacheRoot(cacheRoot);
    const std::filesystem::path clipDir = ClipCacheDir(root, spec.docHash, spec.clipIndex);
    ManifestRecord rec{};
    if (!ReadManifestFile(clipDir / "manifest.bin", rec) || !ManifestMatchesSpec(rec, spec))
    {
        return false;
    }
    rec.enabled = enabled ? 1 : 0;
    const bool ok = WriteManifestAtomic(clipDir, rec);
    BumpManifestCacheEpoch();
    return ok;
}

bool PreRenderClipToCache(
    const aerig::RigDocument& doc,
    const FrameCacheSpec& spec,
    const std::function<void(std::uint32_t done, std::uint32_t total)>& onProgress,
    const std::atomic<bool>* cancelFlag,
    std::string* errorMessage,
    const std::filesystem::path& cacheRoot)
{
    auto setErr = [&](const std::string& msg) {
        if (errorMessage != nullptr)
        {
            *errorMessage = msg;
        }
    };

    if (spec.docHash == 0 || spec.width <= 0 || spec.height <= 0 || !std::isfinite(spec.fps) || spec.fps <= 0.0)
    {
        setErr("无效的预渲染参数（尺寸/帧率或文档哈希无效）。");
        return false;
    }

    std::uint32_t frameCount = 1;
    if (spec.durationSeconds > 0.0)
    {
        if (spec.looping)
        {
            frameCount = std::max<std::uint32_t>(
                1, static_cast<std::uint32_t>(std::llround(spec.durationSeconds * spec.fps)));
        }
        else
        {
            frameCount = std::max<std::uint32_t>(
                1, static_cast<std::uint32_t>(std::ceil(spec.durationSeconds * spec.fps)) + 1);
        }
    }

    const std::filesystem::path root = ResolveCacheRoot(cacheRoot);
    const std::filesystem::path clipDir = ClipCacheDir(root, spec.docHash, spec.clipIndex);
    std::error_code ec;
    std::filesystem::remove_all(clipDir, ec);
    BumpManifestCacheEpoch();
    std::filesystem::create_directories(clipDir, ec);
    if (ec)
    {
        setErr("无法创建预渲染缓存目录: " + clipDir.string());
        return false;
    }

    // 若目标 clipIndex 与 doc.activeAnimationIndex 不一致，临时构造轻量文档以便 OffscreenRenderer 采样对应片段。
    std::optional<aerig::RigDocument> overrideClipDoc;
    const aerig::RigDocument* docPtr = &doc;
    if (!doc.animations.empty() && spec.clipIndex < doc.animations.size() &&
        (doc.activeAnimationIndex != spec.clipIndex || doc.loopAnimation != spec.looping))
    {
        overrideClipDoc = doc;
        overrideClipDoc->activeAnimationIndex = spec.clipIndex;
        overrideClipDoc->loopAnimation = spec.looping;
        docPtr = &*overrideClipDoc;
    }

    const bool hasAnim = !docPtr->animations.empty() || !docPtr->swayConstraints.empty() ||
                         !docPtr->physicsConstraints.empty() || !docPtr->pinPhysicsCaches.empty() ||
                         HasAnyAnimatedPin(*docPtr);

    const std::size_t rawSize = static_cast<std::size_t>(spec.width) * static_cast<std::size_t>(spec.height) * 4u;
    if (rawSize > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        setErr("单帧缓冲超出 LZ4 限制。");
        return false;
    }
    const int rawInt = static_cast<int>(rawSize);
    const int maxCompressedBytes = LZ4_compressBound(rawInt);
    std::vector<std::uint8_t> rgbaBuffer;
    std::vector<char> compressedBuffer(static_cast<std::size_t>(maxCompressedBytes));
    std::string renderErr;

    for (std::uint32_t f = 0; f < frameCount; ++f)
    {
        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire))
        {
            std::filesystem::remove_all(clipDir, ec);
            setErr("预渲染已取消。");
            return false;
        }

        DocumentRenderRequest req;
        req.width = spec.width;
        req.height = spec.height;
        req.canvasWidth = spec.width;
        req.canvasHeight = spec.height;
        req.fullRenderWidth = spec.width;
        req.fullRenderHeight = spec.height;
        req.document = docPtr;
        req.timeSeconds = static_cast<double>(f) / spec.fps;
        req.evaluateAnimation = hasAnim;
        req.docHash = spec.docHash;

        if (!RenderDocumentToRgba(req, rgbaBuffer, renderErr) || rgbaBuffer.size() < rawSize)
        {
            std::filesystem::remove_all(clipDir, ec);
            setErr(renderErr.empty() ? "离屏渲染缓存帧失败。" : renderErr);
            return false;
        }

        if (spec.format == FrameCacheFormat::PngSequence)
        {
            const std::string pngBytes = EncodePng(spec.width, spec.height, rgbaBuffer);
            if (pngBytes.empty())
            {
                std::filesystem::remove_all(clipDir, ec);
                setErr("PNG 编码帧数据失败。");
                return false;
            }
            std::ofstream out(FrameFilePath(clipDir, f, FrameCacheFormat::PngSequence), std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                std::filesystem::remove_all(clipDir, ec);
                setErr("无法写入预渲染 PNG 帧文件。");
                return false;
            }
            out.write(pngBytes.data(), static_cast<std::streamsize>(pngBytes.size()));
            out.flush();
            if (!out.good())
            {
                std::filesystem::remove_all(clipDir, ec);
                setErr("写入预渲染 PNG 帧文件失败（可能磁盘空间不足）。");
                return false;
            }
        }
        else
        {
            const int compSize = LZ4_compress_default(
                reinterpret_cast<const char*>(rgbaBuffer.data()),
                compressedBuffer.data(),
                rawInt,
                maxCompressedBytes);
            if (compSize <= 0)
            {
                std::filesystem::remove_all(clipDir, ec);
                setErr("LZ4 压缩帧数据失败。");
                return false;
            }

            FrameFileHeader hdr{};
            hdr.width = static_cast<std::int32_t>(spec.width);
            hdr.height = static_cast<std::int32_t>(spec.height);
            hdr.rawSize = static_cast<std::uint32_t>(rawSize);
            hdr.compressedSize = static_cast<std::uint32_t>(compSize);

            std::ofstream out(FrameFilePath(clipDir, f, FrameCacheFormat::Lz4), std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                std::filesystem::remove_all(clipDir, ec);
                setErr("无法写入预渲染帧文件。");
                return false;
            }
            out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
            out.write(compressedBuffer.data(), compSize);
            out.flush();
            if (!out.good())
            {
                std::filesystem::remove_all(clipDir, ec);
                setErr("写入预渲染帧文件失败（可能磁盘空间不足）。");
                return false;
            }
        }

        if (onProgress)
        {
            onProgress(f + 1, frameCount);
        }
    }

    ManifestRecord rec{};
    rec.docHash = spec.docHash;
    rec.clipIndex = spec.clipIndex;
    rec.width = static_cast<std::int32_t>(spec.width);
    rec.height = static_cast<std::int32_t>(spec.height);
    rec.fps = spec.fps;
    rec.durationSeconds = spec.durationSeconds;
    rec.frameCount = frameCount;
    rec.looping = spec.looping ? 1 : 0;
    rec.enabled = 1;
    rec.format = static_cast<std::uint8_t>(spec.format);

    if (!WriteManifestAtomic(clipDir, rec))
    {
        std::filesystem::remove_all(clipDir, ec);
        setErr("写入预渲染清单 manifest.bin 失败。");
        return false;
    }
    BumpManifestCacheEpoch();
    return true;
}

bool TryReadCachedFrame(const DocumentRenderRequest& request,
                        double fps,
                        std::vector<std::uint8_t>& outRgba,
                        const std::filesystem::path& cacheRoot)
{
    if (request.document == nullptr || request.width <= 0 || request.height <= 0 ||
        !std::isfinite(fps) || fps <= 0.0 || !std::isfinite(request.timeSeconds))
    {
        return false;
    }

    const aerig::RigDocument& doc = *request.document;
    const std::uint32_t clipIdx =
        !doc.animations.empty()
            ? static_cast<std::uint32_t>(std::min<std::size_t>(doc.activeAnimationIndex, doc.animations.size() - 1))
            : 0u;
    const std::uint64_t docHash = request.docHash != 0 ? request.docHash : ComputeDocumentCacheHash(doc);
    if (docHash == 0)
    {
        return false;
    }

    const int canvasW = request.canvasWidth > 0 ? request.canvasWidth : request.width;
    const int canvasH = request.canvasHeight > 0 ? request.canvasHeight : request.height;
    const double duration =
        (clipIdx < doc.animations.size() && std::isfinite(doc.animations[clipIdx].durationSeconds) &&
         doc.animations[clipIdx].durationSeconds > 0.0)
            ? doc.animations[clipIdx].durationSeconds
            : 0.0;

    const std::filesystem::path root = ResolveCacheRoot(cacheRoot);
    const std::filesystem::path clipDir = ClipCacheDir(root, docHash, clipIdx);

    // 线程局部缓存 manifest.bin，避免 MFR 每帧重复打开 manifest.bin
    struct ThreadManifestCache
    {
        std::uint64_t epoch = 0;
        std::uint64_t docHash = 0;
        std::uint32_t clipIdx = 0;
        std::filesystem::path root;
        bool hasFile = false;
        ManifestRecord rec{};
    };
    thread_local ThreadManifestCache tlManifest;
    const std::uint64_t curEpoch = g_manifestCacheEpoch.load(std::memory_order_acquire);
    if (tlManifest.epoch != curEpoch || tlManifest.docHash != docHash ||
        tlManifest.clipIdx != clipIdx || tlManifest.root != root)
    {
        tlManifest.epoch = curEpoch;
        tlManifest.docHash = docHash;
        tlManifest.clipIdx = clipIdx;
        tlManifest.root = root;
        tlManifest.hasFile = ReadManifestFile(clipDir / "manifest.bin", tlManifest.rec);
    }
    if (!tlManifest.hasFile || tlManifest.rec.enabled == 0)
    {
        return false;
    }
    const ManifestRecord& rec = tlManifest.rec;

    FrameCacheSpec expected{};
    expected.docHash = docHash;
    expected.clipIndex = clipIdx;
    expected.width = canvasW;
    expected.height = canvasH;
    expected.fps = fps;
    expected.durationSeconds = duration;
    expected.looping = doc.loopAnimation;
    if (!ManifestMatchesSpec(rec, expected))
    {
        return false;
    }

    std::uint32_t frameIdx = 0;
    if (rec.durationSeconds > 0.0 && rec.frameCount > 1)
    {
        // 先在未取模的原始时间上判定是否为整帧（避免 float32 动画时长导致循环后 fmod 出现 0.002 帧漂移而全部 miss！）
        const double rawFPos = request.timeSeconds * rec.fps;
        const long long rawRounded = std::llround(rawFPos);
        if (std::abs(rawFPos - static_cast<double>(rawRounded)) > 1e-3)
        {
            // 运动模糊等子帧请求：非整数帧直接回退到实时高精度渲染。
            return false;
        }
        if (rec.looping != 0)
        {
            const long long countLL = static_cast<long long>(rec.frameCount);
            frameIdx = static_cast<std::uint32_t>((rawRounded % countLL + countLL) % countLL);
        }
        else
        {
            frameIdx = static_cast<std::uint32_t>(
                std::clamp<long long>(rawRounded, 0, static_cast<long long>(rec.frameCount) - 1));
        }
    }

    const FrameCacheFormat recFmt =
        (rec.format == static_cast<std::uint8_t>(FrameCacheFormat::PngSequence))
            ? FrameCacheFormat::PngSequence
            : FrameCacheFormat::Lz4;
    const int fullRenderW = request.fullRenderWidth > 0 ? request.fullRenderWidth : request.width;
    const int fullRenderH = request.fullRenderHeight > 0 ? request.fullRenderHeight : request.height;

    if (recFmt == FrameCacheFormat::PngSequence)
    {
        std::ifstream in(FrameFilePath(clipDir, frameIdx, FrameCacheFormat::PngSequence), std::ios::binary | std::ios::ate);
        if (!in.is_open())
        {
            return false;
        }
        const std::streamoff totalSizeOff = in.tellg();
        if (totalSizeOff <= 8 || totalSizeOff > static_cast<std::streamoff>(std::numeric_limits<int>::max()))
        {
            return false;
        }
        const auto fileBytes = static_cast<std::size_t>(totalSizeOff);
        in.seekg(0, std::ios::beg);

        thread_local std::vector<unsigned char> tlPngFile;
        tlPngFile.resize(fileBytes);
        if (!in.read(reinterpret_cast<char*>(tlPngFile.data()), static_cast<std::streamsize>(fileBytes)))
        {
            return false;
        }

        int pngW = 0;
        int pngH = 0;
        int comp = 0;
        stbi_uc* decoded = stbi_load_from_memory(tlPngFile.data(), static_cast<int>(fileBytes), &pngW, &pngH, &comp, 4);
        if (decoded == nullptr)
        {
            return false;
        }
        if (pngW != rec.width || pngH != rec.height)
        {
            stbi_image_free(decoded);
            return false;
        }

        // EncodePng 写出的是直通 Alpha（straight RGBA），还原为与 OffscreenRenderer 一致的预乘 RGBA。
        const std::size_t pxCount = static_cast<std::size_t>(pngW) * static_cast<std::size_t>(pngH);
        for (std::size_t i = 0; i < pxCount; ++i)
        {
            std::uint8_t* p = decoded + i * 4;
            const unsigned a = p[3];
            if (a == 0)
            {
                p[0] = p[1] = p[2] = 0;
            }
            else if (a < 255)
            {
                p[0] = static_cast<std::uint8_t>((p[0] * a + 127u) / 255u);
                p[1] = static_cast<std::uint8_t>((p[1] * a + 127u) / 255u);
                p[2] = static_cast<std::uint8_t>((p[2] * a + 127u) / 255u);
            }
        }

        const bool directCopy = (request.width == pngW && request.height == pngH &&
                                 fullRenderW == pngW && fullRenderH == pngH &&
                                 request.roiOffsetX == 0 && request.roiOffsetY == 0);
        if (directCopy)
        {
            outRgba.assign(decoded, decoded + pxCount * 4u);
            stbi_image_free(decoded);
            return true;
        }

        const std::size_t outBytes =
            static_cast<std::size_t>(request.width) * static_cast<std::size_t>(request.height) * 4u;
        outRgba.resize(outBytes);
        ResampleRgbaBilinearRoi(decoded,
                                pngW,
                                pngH,
                                fullRenderW,
                                fullRenderH,
                                request.roiOffsetX,
                                request.roiOffsetY,
                                outRgba.data(),
                                request.width,
                                request.height);
        stbi_image_free(decoded);
        return true;
    }

    std::ifstream in(FrameFilePath(clipDir, frameIdx, FrameCacheFormat::Lz4), std::ios::binary | std::ios::ate);
    if (!in.is_open())
    {
        return false;
    }
    const std::streamoff totalSizeOff = in.tellg();
    if (totalSizeOff < static_cast<std::streamoff>(sizeof(FrameFileHeader)))
    {
        return false;
    }
    const auto fileBytes = static_cast<std::size_t>(totalSizeOff);
    in.seekg(0, std::ios::beg);

    thread_local std::vector<char> tlCompressed;
    tlCompressed.resize(fileBytes);
    if (!in.read(tlCompressed.data(), static_cast<std::streamsize>(fileBytes)))
    {
        return false;
    }

    FrameFileHeader hdr{};
    std::memcpy(&hdr, tlCompressed.data(), sizeof(hdr));
    if (hdr.magic != kFrameMagic || hdr.width != rec.width || hdr.height != rec.height ||
        hdr.compressedSize == 0 ||
        sizeof(FrameFileHeader) + static_cast<std::size_t>(hdr.compressedSize) > fileBytes)
    {
        return false;
    }

    const std::size_t expectedRaw =
        static_cast<std::size_t>(hdr.width) * static_cast<std::size_t>(hdr.height) * 4u;
    if (hdr.rawSize != expectedRaw ||
        expectedRaw > static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        return false;
    }

    const bool directCopy = (request.width == hdr.width && request.height == hdr.height &&
                             fullRenderW == hdr.width && fullRenderH == hdr.height &&
                             request.roiOffsetX == 0 && request.roiOffsetY == 0);

    if (directCopy)
    {
        outRgba.resize(expectedRaw);
        const int dec = LZ4_decompress_safe(
            tlCompressed.data() + sizeof(FrameFileHeader),
            reinterpret_cast<char*>(outRgba.data()),
            static_cast<int>(hdr.compressedSize),
            static_cast<int>(expectedRaw));
        return dec == static_cast<int>(expectedRaw);
    }

    thread_local std::vector<std::uint8_t> tlRaw;
    tlRaw.resize(expectedRaw);
    const int dec = LZ4_decompress_safe(
        tlCompressed.data() + sizeof(FrameFileHeader),
        reinterpret_cast<char*>(tlRaw.data()),
        static_cast<int>(hdr.compressedSize),
        static_cast<int>(expectedRaw));
    if (dec != static_cast<int>(expectedRaw))
    {
        return false;
    }

    const std::size_t outBytes =
        static_cast<std::size_t>(request.width) * static_cast<std::size_t>(request.height) * 4u;
    outRgba.resize(outBytes);
    ResampleRgbaBilinearRoi(tlRaw.data(),
                            hdr.width,
                            hdr.height,
                            fullRenderW,
                            fullRenderH,
                            request.roiOffsetX,
                            request.roiOffsetY,
                            outRgba.data(),
                            request.width,
                            request.height);
    return true;
}

std::uint64_t ClearFrameCache(std::uint64_t docHash, const std::filesystem::path& cacheRoot)
{
    if (docHash == 0)
    {
        return 0;
    }
    const std::filesystem::path dir = ResolveCacheRoot(cacheRoot) / HexHash16(docHash);
    const std::uint64_t bytes = SumDirectoryBytes(dir);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    BumpManifestCacheEpoch();
    return ec ? 0 : bytes;
}

std::uint64_t ClearAllFrameCaches(const std::filesystem::path& cacheRoot)
{
    const std::filesystem::path root = ResolveCacheRoot(cacheRoot);
    const std::uint64_t bytes = SumDirectoryBytes(root);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    BumpManifestCacheEpoch();
    return ec ? 0 : bytes;
}
} // namespace aerig::render
