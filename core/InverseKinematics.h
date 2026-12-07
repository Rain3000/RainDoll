#pragma once

#include "RigDocument.h"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace aerig
{
enum class IkBend
{
    Positive,
    Negative,
};

struct IkOptions
{
    // Two-bone turn direction in the space of the first bone's parent.
    IkBend bend = IkBend::Positive;
    double tolerance = 1e-4; // Document units.
    std::size_t maxIterations = 128;
};

struct IkResult
{
    std::vector<Transform2D> localPose;
    Vec2 tip;
    double error = 0.0;
    bool reached = false;
};

// Chain IDs run from root to tip through direct parent-child links. Each segment
// ends at the next joint, and the final segment ends at the final bone's +X tip.
// The returned pose uses bone storage order and only changes chain rotations.
// Empty localPose selects the bind pose. Out-of-range targets are clamped in the
// first parent's space. Invalid inputs return nullopt. Internal chain transforms
// must preserve relative lengths under rotation (uniform scale, including
// reflections, and matching X/Y shear angles). The ancestor may be any
// invertible affine transform.
std::optional<IkResult> SolveIk(
    std::span<const Bone> bones, std::span<const BoneId> chain, Vec2 target,
    std::span<const Transform2D> localPose = {}, const IkOptions& options = {});
} // namespace aerig
