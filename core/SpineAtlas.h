#pragma once

#include "RigDocument.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aerig
{
struct SpineAtlasPage
{
    std::string imageName;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float scale = 1.0f;
    bool pma = false;
};

struct SpineAtlasRegion
{
    std::string name;
    std::size_t pageIndex = 0;
    int x = 0;
    int y = 0;
    int width = 0;       // Unrotated width in atlas pixels
    int height = 0;      // Unrotated height in atlas pixels
    int origWidth = 0;   // Original untrimmed width (0 = same as width)
    int origHeight = 0;  // Original untrimmed height (0 = same as height)
    int offsetX = 0;     // Trim offset X from left
    int offsetY = 0;     // Trim offset Y from bottom (Spine convention)
    int rotateDegrees = 0; // 0, 90, 180, 270
};

struct SpineAtlas
{
    std::vector<SpineAtlasPage> pages;
    std::vector<SpineAtlasRegion> regions;
};

// Parses Spine 3.8 / 4.x text .atlas format.
std::optional<SpineAtlas> ParseSpineAtlasText(const std::string& text, std::string& errorMessage);

// Parses a .atlas file from disk.
std::optional<SpineAtlas> LoadSpineAtlasFile(const std::filesystem::path& atlasPath, std::string& errorMessage);

// Extracts an atlas region from its page RGBA8 pixels into a standalone straight-alpha ImageLayer
// (un-rotating 90/180/270 deg and restoring untrimmed origWidth x origHeight bounds if trimmed).
ImageLayer ExtractAtlasRegionToLayer(
    const SpineAtlasRegion& region,
    const SpineAtlasPage& page,
    const ImageLayer& pageImage,
    LayerId assignedId);
} // namespace aerig
