#pragma once

#include "RigDocument.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace aerig::render
{
// Converts an offscreen premultiplied RGBA frame to an encoded straight-alpha PNG.
// Consumes the pixel buffer by converting it in place.
std::string EncodePng(int width, int height, std::vector<std::uint8_t>& rgba);

enum class PngSequenceStatus
{
    Completed,
    Cancelled,
    Failed,
};

struct PngSequenceRequest
{
    std::filesystem::path parentFolder;
    int width = 0;
    int height = 0;
    double fps = 0;
    double durationWithoutClip = 0;
};

struct PngSequenceResult
{
    PngSequenceStatus status = PngSequenceStatus::Failed;
    std::filesystem::path folder;
    std::uint32_t frameCount = 0;
    std::string error;
};

// Samples the snapshot's active clip at frame / fps, excluding the out point.
// Publishes a new numbered folder only after every frame has been saved.
PngSequenceResult ExportPngSequence(
    RigDocument snapshot,
    const PngSequenceRequest& request,
    std::stop_token stop = {},
    const std::function<void(std::uint32_t, std::uint32_t)>& progress = {});
} // namespace aerig::render
