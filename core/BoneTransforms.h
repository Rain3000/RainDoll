#pragma once

#include "RigDocument.h"

#include <glm/mat3x3.hpp>

#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace aerig
{
// Matrices map bone-local homogeneous column vectors (x, y, 1) to document space.
// Positive rotation turns +X toward +Y. Each shear angle offsets its own basis axis.
//
// An empty local pose selects the bind pose; otherwise it must supply one local
// transform per bone. Results follow input order. Invalid hierarchies, pose sizes,
// or nonfinite transforms return std::nullopt. Zero scales are valid.
std::optional<std::vector<glm::dmat3>> SolveBoneWorldTransforms(
    std::span<const Bone> bones, std::span<const Transform2D> localPose = {});

// Fast zero-hash-build path reusing an existing boneId -> index map and output buffer.
bool SolveBoneWorldTransformsFast(
    std::span<const Bone> bones,
    std::span<const Transform2D> localPose,
    const std::unordered_map<BoneId, std::size_t>& boneIndexById,
    std::vector<glm::dmat3>& outWorld);
} // namespace aerig
