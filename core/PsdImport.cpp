#include "PsdImport.h"

#include "Psd/Psd.h"
#include "Psd/PsdChannel.h"
#include "Psd/PsdChannelType.h"
#include "Psd/PsdColorMode.h"
#include "Psd/PsdDocument.h"
#include "Psd/PsdLayer.h"
#include "Psd/PsdLayerMaskSection.h"
#include "Psd/PsdLayerType.h"
#include "Psd/PsdMallocAllocator.h"
#include "Psd/PsdMemoryFile.h"
#include "Psd/PsdNativeFile.h"
#include "Psd/PsdParseDocument.h"
#include "Psd/PsdParseLayerMaskSection.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace aerig
{
namespace
{
std::string Utf16ToUtf8(const std::uint16_t* utf16)
{
    if (utf16 == nullptr)
    {
        return {};
    }

    std::string out;
    for (std::size_t i = 0; utf16[i] != 0; ++i)
    {
        std::uint32_t codepoint = utf16[i];
        if (codepoint >= 0xD800u && codepoint <= 0xDBFFu && utf16[i + 1] >= 0xDC00u && utf16[i + 1] <= 0xDFFFu)
        {
            const std::uint32_t high = codepoint - 0xD800u;
            const std::uint32_t low = static_cast<std::uint32_t>(utf16[++i]) - 0xDC00u;
            codepoint = 0x10000u + ((high << 10u) | low);
        }

        if (codepoint <= 0x7Fu)
        {
            out.push_back(static_cast<char>(codepoint));
        }
        else if (codepoint <= 0x7FFu)
        {
            out.push_back(static_cast<char>(0xC0u | (codepoint >> 6u)));
            out.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
        else if (codepoint <= 0xFFFFu)
        {
            out.push_back(static_cast<char>(0xE0u | (codepoint >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0u | (codepoint >> 18u)));
            out.push_back(static_cast<char>(0x80u | ((codepoint >> 12u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
        }
    }
    return out;
}

std::uint8_t SampleChannelByte(const void* channelData, std::size_t pixelIndex, unsigned int bitsPerChannel)
{
    if (channelData == nullptr)
    {
        return 0;
    }

    switch (bitsPerChannel)
    {
    case 8:
        return static_cast<const std::uint8_t*>(channelData)[pixelIndex];
    case 16:
        return static_cast<std::uint8_t>(static_cast<const std::uint16_t*>(channelData)[pixelIndex] >> 8u);
    case 32:
    {
        const float v = static_cast<const float*>(channelData)[pixelIndex];
        if (!std::isfinite(v))
        {
            return 0;
        }
        const float clamped = std::clamp(v, 0.0f, 1.0f);
        return static_cast<std::uint8_t>(clamped * 255.0f + 0.5f);
    }
    default:
        return 0;
    }
}

const psd::Channel* FindChannel(const psd::Layer& layer, std::int16_t channelType)
{
    for (unsigned int i = 0; i < layer.channelCount; ++i)
    {
        if (layer.channels[i].type == channelType && layer.channels[i].data != nullptr)
        {
            return &layer.channels[i];
        }
    }
    return nullptr;
}

bool ComputeEffectiveVisibility(const psd::Layer* layer)
{
    for (const psd::Layer* current = layer; current != nullptr; current = current->parent)
    {
        if (!current->isVisible)
        {
            return false;
        }
    }
    return true;
}

float ComputeEffectiveOpacity(const psd::Layer* layer)
{
    float opacity = 1.0f;
    for (const psd::Layer* current = layer; current != nullptr; current = current->parent)
    {
        opacity *= static_cast<float>(current->opacity) / 255.0f;
    }
    return std::clamp(opacity, 0.0f, 1.0f);
}
PsdImportResult DecodePsdFileHandle(psd::File* file, psd::Allocator* allocator)
{
    PsdImportResult result;
    psd::Document* document = psd::CreateDocument(file, allocator);
    if (document == nullptr)
    {
        result.errorMessage = "PSD 文件头无效或文件已损坏。";
        return result;
    }

    auto cleanupDoc = [&]() {
        psd::DestroyDocument(document, allocator);
    };

    if (document->width == 0 || document->height == 0)
    {
        cleanupDoc();
        result.errorMessage = "PSD 画布尺寸无效。";
        return result;
    }

    if (document->colorMode != psd::colorMode::RGB && document->colorMode != psd::colorMode::GRAYSCALE)
    {
        cleanupDoc();
        result.errorMessage = "仅支持 RGB 或灰度色彩模式的 PSD（请先在 Photoshop 中转为 RGB 模式）。";
        return result;
    }

    if (document->bitsPerChannel != 8 && document->bitsPerChannel != 16 && document->bitsPerChannel != 32)
    {
        cleanupDoc();
        result.errorMessage = "仅支持 8 / 16 / 32 位通道深度的 PSD。";
        return result;
    }

    result.canvasWidth = document->width;
    result.canvasHeight = document->height;

    psd::LayerMaskSection* layerSection = psd::ParseLayerMaskSection(document, file, allocator);
    if (layerSection == nullptr)
    {
        cleanupDoc();
        result.errorMessage = "PSD 中不包含图层数据。";
        return result;
    }

    const bool isGrayscale = (document->colorMode == psd::colorMode::GRAYSCALE);
    const unsigned int bpc = document->bitsPerChannel;

    for (unsigned int i = 0; i < layerSection->layerCount; ++i)
    {
        psd::Layer* srcLayer = &layerSection->layers[i];
        if (srcLayer->type != psd::layerType::ANY || srcLayer->channels == nullptr || srcLayer->channelCount == 0)
        {
            continue;
        }

        const std::int64_t width64 = static_cast<std::int64_t>(srcLayer->right) - static_cast<std::int64_t>(srcLayer->left);
        const std::int64_t height64 = static_cast<std::int64_t>(srcLayer->bottom) - static_cast<std::int64_t>(srcLayer->top);
        if (width64 <= 0 || height64 <= 0)
        {
            continue;
        }

        // 防止损坏图层在 fileOffset==0 时触发 psd_sdk 内部读取文件头。
        bool hasValidChannelOffset = false;
        for (unsigned int c = 0; c < srcLayer->channelCount; ++c)
        {
            if (srcLayer->channels[c].fileOffset > 0ull)
            {
                hasValidChannelOffset = true;
                break;
            }
        }
        if (!hasValidChannelOffset)
        {
            continue;
        }

        const std::uint64_t pixelCount = static_cast<std::uint64_t>(width64) * static_cast<std::uint64_t>(height64);
        const std::uint64_t byteCount = pixelCount * 4ull;
        if (byteCount > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()))
        {
            continue;
        }

        psd::ExtractLayer(document, file, allocator, srcLayer);

        const psd::Channel* chR = FindChannel(*srcLayer, psd::channelType::R);
        const psd::Channel* chG = isGrayscale ? chR : FindChannel(*srcLayer, psd::channelType::G);
        const psd::Channel* chB = isGrayscale ? chR : FindChannel(*srcLayer, psd::channelType::B);
        const psd::Channel* chA = FindChannel(*srcLayer, psd::channelType::TRANSPARENCY_MASK);
        if (chR == nullptr && chG == nullptr && chB == nullptr && chA == nullptr)
        {
            continue;
        }

        ImageLayer dstLayer;
        dstLayer.name = Utf16ToUtf8(srcLayer->utf16Name);
        if (dstLayer.name.empty())
        {
            dstLayer.name = srcLayer->name.c_str();
        }
        if (dstLayer.name.empty())
        {
            dstLayer.name = "PSD 图层 " + std::to_string(result.layers.size() + 1);
        }

        dstLayer.width = static_cast<std::uint32_t>(width64);
        dstLayer.height = static_cast<std::uint32_t>(height64);
        dstLayer.position = Vec2{static_cast<float>(srcLayer->left), static_cast<float>(srcLayer->top)};
        dstLayer.visible = ComputeEffectiveVisibility(srcLayer);
        dstLayer.opacity = ComputeEffectiveOpacity(srcLayer);
        dstLayer.rgbaPixels.resize(static_cast<std::size_t>(byteCount));

        for (std::size_t p = 0; p < static_cast<std::size_t>(pixelCount); ++p)
        {
            dstLayer.rgbaPixels[p * 4 + 0] = chR != nullptr ? SampleChannelByte(chR->data, p, bpc) : 0u;
            dstLayer.rgbaPixels[p * 4 + 1] = chG != nullptr ? SampleChannelByte(chG->data, p, bpc) : 0u;
            dstLayer.rgbaPixels[p * 4 + 2] = chB != nullptr ? SampleChannelByte(chB->data, p, bpc) : 0u;
            dstLayer.rgbaPixels[p * 4 + 3] = chA != nullptr ? SampleChannelByte(chA->data, p, bpc) : 255u;
        }

        result.layers.push_back(std::move(dstLayer));
    }

    psd::DestroyLayerMaskSection(layerSection, allocator);
    cleanupDoc();

    if (result.layers.empty())
    {
        result.errorMessage = "PSD 中未找到可导入的像素图层。";
    }
    return result;
}
} // namespace

PsdImportResult DecodePsdMemory(std::span<const std::uint8_t> psdBytes)
{
    PsdImportResult result;
    if (psdBytes.empty())
    {
        result.errorMessage = "PSD 数据为空。";
        return result;
    }

    psd::MallocAllocator allocator;
    psd::MemoryFile memoryFile(&allocator);
    if (!memoryFile.Open(psdBytes.data(), static_cast<std::uint64_t>(psdBytes.size())))
    {
        result.errorMessage = "无法打开 PSD 内存流。";
        return result;
    }

    result = DecodePsdFileHandle(&memoryFile, &allocator);
    memoryFile.Close();
    return result;
}

PsdImportResult LoadPsdFile(const std::filesystem::path& filePath)
{
    PsdImportResult result;
    if (!std::filesystem::exists(filePath))
    {
        result.errorMessage = "无法打开 PSD 文件。";
        return result;
    }

    // 直接通过 NativeFile 按需流式读取大 PSD，避免把数百 MB~2GB 文件整份拷贝进内存。
    psd::MallocAllocator allocator;
    psd::NativeFile nativeFile(&allocator);
    if (!nativeFile.OpenRead(filePath.c_str()))
    {
        result.errorMessage = "无法打开 PSD 文件。";
        return result;
    }

    result = DecodePsdFileHandle(&nativeFile, &allocator);
    nativeFile.Close();
    return result;
}
} // namespace aerig
