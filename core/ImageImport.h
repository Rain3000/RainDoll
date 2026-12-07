#pragma once

#include "RigDocument.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace aerig
{
struct ImageImportResult
{
    std::optional<ImageLayer> layer;
    std::string errorMessage;
};

// 从内存 PNG 字节流解码 RGBA8 图像图层。
ImageImportResult DecodePngMemory(std::span<const std::uint8_t> pngBytes, std::string_view layerName = {});

// 从磁盘路径加载 PNG 文件并解码为 RGBA8 图像图层（支持中文路径）。
ImageImportResult LoadPngFile(const std::filesystem::path& filePath);
} // namespace aerig
