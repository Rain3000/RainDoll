#pragma once

#include "SpineJson.h"

#include <filesystem>
#include <optional>

namespace aerig
{
// Locates a local Spine Editor CLI executable (checking SPINE_CLI_PATH and standard Windows install paths).
std::optional<std::filesystem::path> FindLocalSpineCli();

// Imports a .spine project file by bridging through local Spine CLI to export JSON + .atlas + .png.
// When Spine CLI is not installed, returns a clear user-friendly error message without crashing.
SpineImportResult ImportSpineProjectFile(
    const std::filesystem::path& spinePath,
    const SpineImportOptions& options = {});

// Unified dispatcher: imports .json, .skel, or .spine automatically by file extension.
SpineImportResult ImportSpineAnyFile(
    const std::filesystem::path& path,
    const SpineImportOptions& options = {});
} // namespace aerig
