#pragma once

#include "SpineJson.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aerig
{
// Clean-room Spine 4.2 binary (.skel) reader.
SpineImportResult ImportSpineBinaryBytes(
    std::span<const std::byte> bytes,
    const SpineImportOptions& options = {});

// Reads a Spine 4.2 .skel file from disk and automatically loads its companion .atlas + .png.
SpineImportResult ImportSpineBinaryFile(
    const std::filesystem::path& skelPath,
    const SpineImportOptions& options = {});

// Clean-room Spine 4.2 binary (.skel) writer.
std::optional<std::vector<std::byte>> ExportSpineBinaryBytes(
    const RigDocument& doc,
    std::string& errorMessage,
    float originX = 640.0f,
    float originY = 540.0f);

// Writes a RainDoll RigDocument to a Spine 4.2 .skel file on disk.
bool ExportSpineBinaryFile(
    const RigDocument& doc,
    const std::filesystem::path& outSkelPath,
    std::string& errorMessage,
    float originX = 640.0f,
    float originY = 540.0f);
} // namespace aerig
