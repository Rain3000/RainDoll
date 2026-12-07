#include "SpineAtlas.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string_view>

namespace aerig
{
namespace
{
std::string_view Trim(std::string_view sv)
{
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
    {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
    {
        sv.remove_suffix(1);
    }
    return sv;
}

std::vector<std::string_view> SplitComma(std::string_view sv)
{
    std::vector<std::string_view> parts;
    while (!sv.empty())
    {
        const std::size_t pos = sv.find(',');
        if (pos == std::string_view::npos)
        {
            parts.push_back(Trim(sv));
            break;
        }
        parts.push_back(Trim(sv.substr(0, pos)));
        sv.remove_prefix(pos + 1);
    }
    return parts;
}

int ParseInt(std::string_view sv, int fallback = 0)
{
    sv = Trim(sv);
    int val = fallback;
    std::from_chars(sv.data(), sv.data() + sv.size(), val);
    return val;
}

float ParseFloat(std::string_view sv, float fallback = 1.0f)
{
    sv = Trim(sv);
    if (sv.empty())
    {
        return fallback;
    }
    try
    {
        return std::stof(std::string(sv));
    }
    catch (...)
    {
        return fallback;
    }
}
} // namespace

std::optional<SpineAtlas> ParseSpineAtlasText(const std::string& text, std::string& errorMessage)
{
    SpineAtlas atlas;
    std::istringstream iss(text);
    std::string rawLine;

    bool expectPageHeader = true;
    std::size_t currentPageIdx = static_cast<std::size_t>(-1);
    SpineAtlasRegion* currentRegion = nullptr;

    while (std::getline(iss, rawLine))
    {
        // Strip UTF-8 BOM on first line if present
        if (rawLine.size() >= 3 &&
            static_cast<unsigned char>(rawLine[0]) == 0xEF &&
            static_cast<unsigned char>(rawLine[1]) == 0xBB &&
            static_cast<unsigned char>(rawLine[2]) == 0xBF)
        {
            rawLine.erase(0, 3);
        }
        const std::string_view trimmed = Trim(rawLine);
        if (trimmed.empty())
        {
            expectPageHeader = true;
            currentRegion = nullptr;
            continue;
        }

        const bool isIndented = (!rawLine.empty() && (rawLine[0] == ' ' || rawLine[0] == '\t'));
        const std::size_t colonPos = trimmed.find(':');

        if (expectPageHeader && !isIndented && colonPos == std::string_view::npos)
        {
            SpineAtlasPage page;
            page.imageName = std::string(trimmed);
            atlas.pages.push_back(std::move(page));
            currentPageIdx = atlas.pages.size() - 1;
            expectPageHeader = false;
            currentRegion = nullptr;
            continue;
        }

        if (currentPageIdx >= atlas.pages.size())
        {
            continue;
        }

        if (colonPos == std::string_view::npos)
        {
            // New region name!
            SpineAtlasRegion reg;
            reg.name = std::string(trimmed);
            reg.pageIndex = currentPageIdx;
            atlas.regions.push_back(std::move(reg));
            currentRegion = &atlas.regions.back();
            continue;
        }

        const std::string_view key = Trim(trimmed.substr(0, colonPos));
        const std::string_view val = Trim(trimmed.substr(colonPos + 1));

        if (currentRegion == nullptr)
        {
            // Page property
            SpineAtlasPage& page = atlas.pages[currentPageIdx];
            if (key == "size")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 2)
                {
                    page.width = static_cast<std::uint32_t>(std::max(0, ParseInt(parts[0])));
                    page.height = static_cast<std::uint32_t>(std::max(0, ParseInt(parts[1])));
                }
            }
            else if (key == "scale")
            {
                page.scale = std::max(1e-4f, ParseFloat(val, 1.0f));
            }
            else if (key == "pma")
            {
                page.pma = (val == "true" || val == "1");
            }
        }
        else
        {
            // Region property (supports both Spine 4.x and Spine 3.8 keys)
            if (key == "bounds")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 4)
                {
                    currentRegion->x = ParseInt(parts[0]);
                    currentRegion->y = ParseInt(parts[1]);
                    currentRegion->width = ParseInt(parts[2]);
                    currentRegion->height = ParseInt(parts[3]);
                }
            }
            else if (key == "xy")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 2)
                {
                    currentRegion->x = ParseInt(parts[0]);
                    currentRegion->y = ParseInt(parts[1]);
                }
            }
            else if (key == "size")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 2)
                {
                    currentRegion->width = ParseInt(parts[0]);
                    currentRegion->height = ParseInt(parts[1]);
                }
            }
            else if (key == "offsets")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 4)
                {
                    currentRegion->offsetX = ParseInt(parts[0]);
                    currentRegion->offsetY = ParseInt(parts[1]);
                    currentRegion->origWidth = ParseInt(parts[2]);
                    currentRegion->origHeight = ParseInt(parts[3]);
                }
            }
            else if (key == "orig")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 2)
                {
                    currentRegion->origWidth = ParseInt(parts[0]);
                    currentRegion->origHeight = ParseInt(parts[1]);
                }
            }
            else if (key == "offset")
            {
                const auto parts = SplitComma(val);
                if (parts.size() >= 2)
                {
                    currentRegion->offsetX = ParseInt(parts[0]);
                    currentRegion->offsetY = ParseInt(parts[1]);
                }
            }
            else if (key == "rotate")
            {
                if (val == "true")
                {
                    currentRegion->rotateDegrees = 90;
                }
                else if (val == "false")
                {
                    currentRegion->rotateDegrees = 0;
                }
                else
                {
                    currentRegion->rotateDegrees = ParseInt(val, 0);
                }
            }
        }
    }

    if (atlas.pages.empty())
    {
        errorMessage = "图集文件为空或格式无法识别";
        return std::nullopt;
    }
    return atlas;
}

std::optional<SpineAtlas> LoadSpineAtlasFile(const std::filesystem::path& atlasPath, std::string& errorMessage)
{
    std::ifstream in(atlasPath, std::ios::binary);
    if (!in.is_open())
    {
        errorMessage = "无法打开图集文件: " + atlasPath.string();
        return std::nullopt;
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return ParseSpineAtlasText(oss.str(), errorMessage);
}

ImageLayer ExtractAtlasRegionToLayer(
    const SpineAtlasRegion& region,
    const SpineAtlasPage& page,
    const ImageLayer& pageImage,
    LayerId assignedId)
{
    ImageLayer layer;
    layer.id = assignedId;
    layer.name = region.name;

    const int rw = std::max(0, region.width);
    const int rh = std::max(0, region.height);
    const int outW = region.origWidth > 0 ? region.origWidth : rw;
    const int outH = region.origHeight > 0 ? region.origHeight : rh;
    if (rw <= 0 || rh <= 0 || outW <= 0 || outH <= 0 ||
        pageImage.width == 0 || pageImage.height == 0 ||
        pageImage.rgbaPixels.size() < static_cast<std::size_t>(pageImage.width) * pageImage.height * 4)
    {
        return layer;
    }

    layer.width = static_cast<std::uint32_t>(outW);
    layer.height = static_cast<std::uint32_t>(outH);
    layer.rgbaPixels.assign(static_cast<std::size_t>(outW) * outH * 4, 0u);

    // Spine offsetY is measured from the bottom of the original image; convert to top-down row offset.
    const int dstBaseX = region.offsetX;
    const int dstBaseY = outH - rh - region.offsetY;
    const int rot = ((region.rotateDegrees % 360) + 360) % 360;

    for (int ly = 0; ly < rh; ++ly)
    {
        for (int lx = 0; lx < rw; ++lx)
        {
            int sx = 0;
            int sy = 0;
            if (rot == 90)
            {
                // Spine rotate: 90 means the packed region is rotated 90 deg CCW in atlas (width/height swapped).
                // Unrotated (lx, ly) maps to packed (x + ly, y + rw - 1 - lx).
                sx = region.x + ly;
                sy = region.y + (rw - 1 - lx);
            }
            else if (rot == 180)
            {
                sx = region.x + (rw - 1 - lx);
                sy = region.y + (rh - 1 - ly);
            }
            else if (rot == 270)
            {
                sx = region.x + (rh - 1 - ly);
                sy = region.y + lx;
            }
            else
            {
                sx = region.x + lx;
                sy = region.y + ly;
            }

            const int dx = dstBaseX + lx;
            const int dy = dstBaseY + ly;
            if (sx < 0 || sy < 0 ||
                sx >= static_cast<int>(pageImage.width) || sy >= static_cast<int>(pageImage.height) ||
                dx < 0 || dy < 0 || dx >= outW || dy >= outH)
            {
                continue;
            }

            const std::size_t srcIdx = (static_cast<std::size_t>(sy) * pageImage.width + static_cast<std::size_t>(sx)) * 4;
            const std::size_t dstIdx = (static_cast<std::size_t>(dy) * static_cast<std::size_t>(outW) + static_cast<std::size_t>(dx)) * 4;
            std::uint8_t r = pageImage.rgbaPixels[srcIdx + 0];
            std::uint8_t g = pageImage.rgbaPixels[srcIdx + 1];
            std::uint8_t b = pageImage.rgbaPixels[srcIdx + 2];
            const std::uint8_t a = pageImage.rgbaPixels[srcIdx + 3];
            // Un-premultiply if atlas is marked PMA.
            if (page.pma && a > 0 && a < 255)
            {
                const float invA = 255.0f / static_cast<float>(a);
                r = static_cast<std::uint8_t>(std::min(255.0f, std::round(r * invA)));
                g = static_cast<std::uint8_t>(std::min(255.0f, std::round(g * invA)));
                b = static_cast<std::uint8_t>(std::min(255.0f, std::round(b * invA)));
            }
            layer.rgbaPixels[dstIdx + 0] = r;
            layer.rgbaPixels[dstIdx + 1] = g;
            layer.rgbaPixels[dstIdx + 2] = b;
            layer.rgbaPixels[dstIdx + 3] = a;
        }
    }
    return layer;
}
} // namespace aerig
