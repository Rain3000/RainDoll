#include "AnimationSampler.h"

#include "AffineTransform.h"
#include "AnimationChannel.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace aerig
{
namespace
{
bool ValidateTrack(const BoneAnimationTrack& track, double durationSeconds)
{
    const AnimationChannel* channels[] = {
        &track.translation.x, &track.translation.y, &track.rotationRadians,
        &track.scale.x, &track.scale.y, &track.shearRadians.x, &track.shearRadians.y,
    };
    return std::ranges::all_of(channels, [durationSeconds](const AnimationChannel* channel) {
        return detail::ValidateAnimationChannel(*channel, durationSeconds);
    });
}

std::optional<double> PlaybackTime(double timeSeconds, double durationSeconds, AnimationPlayback playback)
{
    if (!std::isfinite(timeSeconds))
    {
        return std::nullopt;
    }

    switch (playback)
    {
        case AnimationPlayback::Clamp:
            return std::clamp(timeSeconds, 0.0, durationSeconds);
        case AnimationPlayback::Loop:
        {
            if (durationSeconds == 0.0)
            {
                return 0.0;
            }
            const double remainder = std::fmod(timeSeconds, durationSeconds);
            if (remainder < 0.0)
            {
                // Rounding a tiny negative remainder must not return the loop end.
                return std::min(remainder + durationSeconds, std::nextafter(durationSeconds, 0.0));
            }
            return remainder;
        }
    }
    return std::nullopt;
}

bool SampleVector(const AnimatedVec2& channels, double timeSeconds, Vec2& value)
{
    const auto x = detail::SampleAnimationChannel(channels.x, timeSeconds, value.x);
    const auto y = detail::SampleAnimationChannel(channels.y, timeSeconds, value.y);
    if (!x || !y)
    {
        return false;
    }
    value = {*x, *y};
    return true;
}
} // namespace

std::optional<AnimationSampler> AnimationSampler::Create(std::span<const Bone> bones, AnimationClip clip)
{
    if (!std::isfinite(clip.durationSeconds) || clip.durationSeconds < 0.0)
    {
        return std::nullopt;
    }

    AnimationSampler sampler;
    sampler.durationSeconds_ = clip.durationSeconds;
    sampler.bindPose_.reserve(bones.size());
    sampler.tracks_.reserve(clip.boneTracks.size());
    std::unordered_map<BoneId, std::size_t> indices;
    indices.reserve(bones.size());
    for (const Bone& bone : bones)
    {
        if (bone.id == kNoBone || !detail::IsFinite(bone.bindTransform) ||
            !indices.emplace(bone.id, sampler.bindPose_.size()).second)
        {
            return std::nullopt;
        }
        sampler.bindPose_.push_back(bone.bindTransform);
    }

    for (BoneAnimationTrack& track : clip.boneTracks)
    {
        const auto position = indices.find(track.boneId);
        if (position == indices.end() || !ValidateTrack(track, clip.durationSeconds))
        {
            return std::nullopt;
        }
        sampler.tracks_.push_back({position->second, std::move(track)});
        indices.erase(position);
    }
    return sampler;
}

std::optional<std::vector<Transform2D>> AnimationSampler::Sample(
    double timeSeconds, AnimationPlayback playback) const
{
    const auto time = PlaybackTime(timeSeconds, durationSeconds_, playback);
    if (!time)
    {
        return std::nullopt;
    }

    auto pose = bindPose_;
    for (const ResolvedTrack& track : tracks_)
    {
        Transform2D& bone = pose[track.boneIndex];
        const auto rotation = detail::SampleAnimationChannel(track.channels.rotationRadians, *time,
                                                             bone.rotationRadians);
        if (!rotation || !SampleVector(track.channels.translation, *time, bone.translation) ||
            !SampleVector(track.channels.scale, *time, bone.scale) ||
            !SampleVector(track.channels.shearRadians, *time, bone.shearRadians))
        {
            return std::nullopt;
        }
        bone.rotationRadians = *rotation;
    }
    return pose;
}
} // namespace aerig
