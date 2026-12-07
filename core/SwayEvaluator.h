#pragma once

#include "RigDocument.h"

#include <optional>
#include <span>
#include <unordered_map>

namespace aerig
{
// Accepts a contiguous chain in either direction.
bool IsSwayChain(
    std::span<const BoneId> boneIds,
    std::span<const Bone> bones,
    const std::unordered_map<BoneId, std::size_t>& boneIndexById);

// Applies angular bends or joint-position orbits in document constraint order.
// A missing or broken chain is skipped. Evaluation is independent of prior frames.
void ApplySwayConstraints(
    std::span<const Bone> bones,
    std::span<const SwayConstraint> constraints,
    const std::unordered_map<BoneId, std::size_t>& boneIndexById,
    double timeSeconds,
    std::optional<double> clipDuration,
    std::span<Transform2D> pose);
} // namespace aerig
