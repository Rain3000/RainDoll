#pragma once

#include "RigDocument.h"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace aerig
{
enum class AnimationPlayback
{
    Clamp,
    Loop,
};

class AnimationSampler
{
public:
    // Validates the clip and owns a snapshot of its tracks and the bind pose.
    // Bone IDs must be unique, with at most one track per known bone.
    static std::optional<AnimationSampler> Create(std::span<const Bone> bones, AnimationClip clip);

    // Returns one local transform per bone, in the original storage order.
    // Empty channels use the bind value; populated channels hold their endpoints.
    // The same time and playback mode always produce the same pose. Non-finite
    // times or sampled values outside the float range return nullopt.
    std::optional<std::vector<Transform2D>> Sample(
        double timeSeconds, AnimationPlayback playback = AnimationPlayback::Clamp) const;

private:
    struct ResolvedTrack
    {
        std::size_t boneIndex;
        BoneAnimationTrack channels;
    };

    AnimationSampler() = default;

    double durationSeconds_ = 0.0;
    std::vector<Transform2D> bindPose_;
    std::vector<ResolvedTrack> tracks_;
};
} // namespace aerig
