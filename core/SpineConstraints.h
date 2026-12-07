#pragma once

#include "AnimationSampler.h"
#include "RigDocument.h"
#include "Skinning.h"

#include <glm/mat3x3.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace aerig
{
// Applies a single Spine-style TransformConstraint in-place to `pose`.
void ApplyTransformConstraint(
    const RigDocument& doc,
    const TransformConstraint& constraint,
    const std::unordered_map<BoneId, std::size_t>& boneIndices,
    std::vector<Transform2D>& pose);

// Applies a single Spine-style PathConstraint in-place to `pose`.
// Evaluates the target slot's PathAttachment cubic Bezier curve and positions/rotates the bone chain along it.
void ApplyPathConstraint(
    const RigDocument& doc,
    const PathConstraint& constraint,
    const std::unordered_map<BoneId, std::size_t>& boneIndices,
    std::vector<Transform2D>& pose);

// Evaluates FFD Deform vertex offsets for a (skinName, slotId, attachmentName) at `timeSeconds`.
// Returns an empty vector if no deform track matches; otherwise returns `vertexCount` offsets.
std::vector<Vec2> EvaluateDeformOffsets(
    const RigDocument& doc,
    const std::string& skinName,
    SlotId slotId,
    const std::string& attachmentName,
    std::size_t vertexCount,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop);

// Evaluates world-space polygon points for a ClippingAttachment (supporting weighted or bone-local vertices).
std::vector<Vec2> EvaluateClippingPolygon(
    const Attachment& attachment,
    const glm::dmat3& boneWorld,
    const SkinningPalette* skinPalette) noexcept;

// Collects all EventKeyframes triggered in (prevTimeSeconds, currentTimeSeconds] (handling wrap-around when looping).
std::vector<EventKeyframe> CollectTriggeredEvents(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double prevTimeSeconds,
    double currentTimeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop);
} // namespace aerig
