#pragma once

#include "RigDocument.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace aerig
{
struct SpineImportOptions
{
    // Canvas origin in RainDoll pixels where Spine's (0, 0) maps.
    float originX = 640.0f;
    float originY = 540.0f;
    // Uniform scale applied to Spine world units (1.0 = 1:1 pixels).
    float scale = 1.0f;
    // When true, auto-scales large skeletons (e.g. > canvas size) and centers them into canvasWidth x canvasHeight.
    bool autoFitCanvas = false;
    float canvasWidth = 1280.0f;
    float canvasHeight = 720.0f;
    // Optional explicit .atlas path. When empty, searches automatically beside the .json file.
    std::filesystem::path atlasPath;
};

struct SpineImportReport
{
    std::string spineVersion;
    std::size_t boneCount = 0;
    std::size_t slotCount = 0;
    std::size_t skinCount = 0;
    std::size_t attachmentCount = 0;
    std::size_t textureCount = 0;
    std::size_t animationCount = 0;
    std::size_t constraintCount = 0;
    float skeletonWidth = 0.0f;
    float skeletonHeight = 0.0f;
    std::vector<std::string> warnings;
};

struct SpineImportResult
{
    std::optional<RigDocument> document;
    SpineImportReport report;
    std::string errorMessage;
};

// Imports a Spine 3.8 / 4.x JSON text (without external atlas textures unless already provided).
SpineImportResult ImportSpineJsonText(
    const std::string& jsonText,
    const SpineImportOptions& options = {});

// Imports a Spine 3.8 / 4.x JSON file from disk, automatically loading its companion .atlas + .png
// (or loose images in the skeleton's images directory) as ImageLayers.
SpineImportResult ImportSpineJsonFile(
    const std::filesystem::path& jsonPath,
    const SpineImportOptions& options = {});

// Exports a RainDoll RigDocument to Spine 4.2 JSON text.
std::optional<std::string> ExportSpineJsonText(
    const RigDocument& doc,
    std::string& errorMessage,
    float originX = 640.0f,
    float originY = 540.0f);

// Exports a RainDoll RigDocument to a Spine 4.2 .json file on disk.
bool ExportSpineJsonFile(
    const RigDocument& doc,
    const std::filesystem::path& outJsonPath,
    std::string& errorMessage,
    float originX = 640.0f,
    float originY = 540.0f);
} // namespace aerig
