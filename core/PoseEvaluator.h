#pragma once

#include "AnimationSampler.h"
#include "RigDocument.h"
#include "Skinning.h"

#include <cstddef>
#include <optional>
#include <unordered_map>
#include <vector>

namespace aerig
{
// Evaluates the document's bone local poses in bone storage order.
// When applyPoseAndIk is false, returns the bind pose directly (Setup mode).
// When applyPoseAndIk is true, applies the working pose, sway and IK at time zero.
std::vector<Transform2D> EvaluateDocumentPose(const RigDocument& doc, bool applyPoseAndIk = true);

// Evaluates bone local poses by sampling `activeClipIndex` at `timeSeconds` (if valid),
// optionally overlaying doc.currentPose, then applying sway, IK and cached
// physics. Authoring can disable procedural offsets.
std::vector<Transform2D> EvaluateDocumentPoseAtTime(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop,
    bool applyPoseOverrides = true,
    bool applySway = true,
    bool applyPhysics = true);

// Resolves the effective constraint evaluation order for `doc`:
// valid deduplicated entries from `doc.constraintOrder`, followed by any
// remaining IK constraints and then any remaining Physics constraints.
std::vector<ConstraintOrderItem> ResolveConstraintOrder(const RigDocument& doc);

namespace detail
{
// Shared by visible posing and simulation drivers.
void ApplySingleIkConstraint(const RigDocument& doc,
                               const IkConstraint& constraint,
                               const std::unordered_map<BoneId, std::size_t>& boneIndices,
                               std::vector<Transform2D>& pose);
void ApplyDocumentIk(const RigDocument& doc, const std::unordered_map<BoneId, std::size_t>& boneIndices,
                     std::vector<Transform2D>& pose);
} // namespace detail

// Convenience helper that evaluates poses and builds the skinning palette.
std::optional<SkinningPalette> EvaluateDocumentSkinning(const RigDocument& doc, bool applyPoseAndIk = true);

std::optional<SkinningPalette> EvaluateDocumentSkinningAtTime(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop,
    bool applyPoseOverrides = true);

struct EvaluatedLayerTransform
{
    Vec2 position;
    Vec2 scale{1.0f, 1.0f};
    float rotationRadians = 0.0f;
    bool operator==(const EvaluatedLayerTransform&) const = default;
};

// Samples a layer's animated transform (position, rotation, scale) from activeClipIndex at timeSeconds,
// falling back to the layer's base transform for any unkeyed channel.
EvaluatedLayerTransform EvaluateLayerTransformAtTime(
    const RigDocument& doc,
    const ImageLayer& layer,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop);
} // namespace aerig
