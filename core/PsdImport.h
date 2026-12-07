#pragma once

#include "RigDocument.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace aerig
{
struct PsdImportResult
{
    std::uint32_t canvasWidth = 0;
    std::uint32_t canvasHeight = 0;
    // 按画家顺序排列（索引 0 为最底层，末尾为最顶层），保留原 PSD 坐标、顺序、可见性与不透明度。
    std::vector<ImageLayer> layers;
    std::string errorMessage;

    bool Ok() const noexcept
    {
        return errorMessage.empty() && canvasWidth > 0 && canvasHeight > 0;
    }
};

// 从内存字节流解析 PSD 文档与图层。
PsdImportResult DecodePsdMemory(std::span<const std::uint8_t> psdBytes);

// 从本地磁盘路径加载并解析 PSD 文件（支持中文路径）。
PsdImportResult LoadPsdFile(const std::filesystem::path& filePath);
} // namespace aerig
