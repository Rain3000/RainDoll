#pragma once

// LZ4 预渲染磁盘帧缓存（不依赖 AE SDK，符合 AGENTS.md 目录隔离规范）。
//
// 用途：
// - 在编辑器内将某段动画逐帧离屏渲染并通过 LZ4 压缩落盘；
// - 记录内容哈希、画布尺寸、帧率与循环模式；任意参数/关键帧/图层修改导致哈希或配置变化时自动判定过期；
// - AE 多帧渲染（MFR）线程只读访问：使用 thread_local 缓冲与无锁只读文件读取，直接返回整帧或降分辨率/ROI 切片，
//   若遇开启运动模糊的子帧采样则返回 false 自动退回实时 D3D11 渲染。

#include "OffscreenRenderer.h"
#include "RigDocument.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aerig::render
{
enum class FrameCacheStatus
{
    Missing = 0,
    Valid = 1,
    Stale = 2,
};

enum class FrameCacheFormat : std::uint8_t
{
    Lz4 = 0,
    PngSequence = 1,
};

struct FrameCacheSpec
{
    std::uint64_t docHash = 0;
    std::uint32_t clipIndex = 0;
    int width = 0;
    int height = 0;
    double fps = 30.0;
    double durationSeconds = 0.0;
    bool looping = true;
    FrameCacheFormat format = FrameCacheFormat::Lz4;
};

struct FrameCacheInfo
{
    FrameCacheStatus status = FrameCacheStatus::Missing;
    bool enabled = true;
    FrameCacheFormat format = FrameCacheFormat::Lz4;
    std::uint32_t frameCount = 0;
    std::uint64_t totalBytes = 0;
    int cachedWidth = 0;
    int cachedHeight = 0;
    double cachedFps = 0.0;
    std::filesystem::path cacheDir;
};

// 默认缓存根目录（可通过环境变量 AE_RIG_CACHE_DIR 覆盖，默认位于 %LOCALAPPDATA%\AeRig\PreRenderCache）。
std::filesystem::path DefaultFrameCacheRoot();

// 计算当前文档的 64 位 FNV-1a 内容哈希（用于判定缓存是否过期）。
std::uint64_t ComputeDocumentCacheHash(const aerig::RigDocument& doc);

// 构造指定动画段、画布尺寸与帧率对应的缓存规格描述符。
FrameCacheSpec BuildFrameCacheSpec(
    const aerig::RigDocument& doc,
    std::size_t clipIndex,
    int canvasWidth,
    int canvasHeight,
    double fps,
    FrameCacheFormat format = FrameCacheFormat::Lz4);

// 检查磁盘缓存状态（有效 / 已过期 / 未生成）。
FrameCacheInfo InspectFrameCache(
    const FrameCacheSpec& spec,
    std::optional<std::uint64_t> knownPriorHash = std::nullopt,
    const std::filesystem::path& cacheRoot = {});

// 切换已有有效缓存的启用开关（AE 是否优先读取该缓存），不重渲染帧图像。
bool SetFrameCacheEnabled(
    const FrameCacheSpec& spec, bool enabled, const std::filesystem::path& cacheRoot = {});

// 逐帧离屏渲染并 LZ4 压缩写入磁盘；支持进度回调与原子取消标记。
bool PreRenderClipToCache(
    const aerig::RigDocument& doc,
    const FrameCacheSpec& spec,
    const std::function<void(std::uint32_t done, std::uint32_t total)>& onProgress = {},
    const std::atomic<bool>* cancelFlag = nullptr,
    std::string* errorMessage = nullptr,
    const std::filesystem::path& cacheRoot = {});

// 锁自由、MFR 线程安全的缓存读取接口：
// - 缓存未生成 / 过期 / 被禁用 / 请求运动模糊子帧时返回 false（调用方回退实时渲染）；
// - 命中时支持完整输出、降分辨率缩放及 SmartFX 局部 ROI 裁剪输出。
bool TryReadCachedFrame(
    const DocumentRenderRequest& request,
    double fps,
    std::vector<std::uint8_t>& outRgba,
    const std::filesystem::path& cacheRoot = {});

// 删除指定文档哈希下的缓存目录并返回释放的字节数。
std::uint64_t ClearFrameCache(std::uint64_t docHash, const std::filesystem::path& cacheRoot = {});

// 清理缓存根目录下所有预渲染缓存并返回释放的字节数。
std::uint64_t ClearAllFrameCaches(const std::filesystem::path& cacheRoot = {});

} // namespace aerig::render
