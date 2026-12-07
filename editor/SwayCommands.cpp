#include "EditorSession.h"

#include "AnimationChannel.h"
#include "SwayEvaluator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <utility>

namespace aerig
{
namespace
{
using BoneIndices = std::unordered_map<BoneId, std::size_t>;

BoneIndices IndexBones(const RigDocument& doc)
{
    BoneIndices indices;
    indices.reserve(doc.bones.size());
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        if (doc.bones[i].id != kNoBone)
        {
            indices.emplace(doc.bones[i].id, i);
        }
    }
    return indices;
}

std::vector<BoneId> OrderSelectedChain(const RigDocument& doc, const std::vector<BoneId>& selected)
{
    if (selected.empty())
    {
        return {};
    }
    const auto indices = IndexBones(doc);
    const std::unordered_set<BoneId> selectedIds(selected.begin(), selected.end());
    if (selectedIds.size() != selected.size())
    {
        return {};
    }
    std::unordered_map<BoneId, BoneId> childOf;
    BoneId root = kNoBone;
    for (const BoneId id : selected)
    {
        const auto index = indices.find(id);
        if (index == indices.end())
        {
            return {};
        }
        const BoneId parent = doc.bones[index->second].parentId;
        if (!selectedIds.contains(parent))
        {
            if (root != kNoBone)
            {
                return {};
            }
            root = id;
        }
        else if (!childOf.emplace(parent, id).second)
        {
            return {};
        }
    }

    std::vector<BoneId> ordered;
    for (BoneId id = root; id != kNoBone && ordered.size() < selected.size();)
    {
        ordered.push_back(id);
        const auto child = childOf.find(id);
        id = child != childOf.end() ? child->second : kNoBone;
    }
    return ordered.size() == selected.size() ? ordered : std::vector<BoneId>{};
}

AnimationClip ClipFromWorkingPose(const RigDocument& doc)
{
    AnimationClip clip{"飘动", 0.0, {}};
    for (const auto& pose : doc.currentPose)
    {
        BoneAnimationTrack track;
        track.boneId = pose.boneId;
        const auto& t = pose.localTransform;
        track.translation.x = {{0.0, t.translation.x}};
        track.translation.y = {{0.0, t.translation.y}};
        track.rotationRadians = {{0.0, t.rotationRadians}};
        track.scale.x = {{0.0, t.scale.x}};
        track.scale.y = {{0.0, t.scale.y}};
        track.shearRadians.x = {{0.0, t.shearRadians.x}};
        track.shearRadians.y = {{0.0, t.shearRadians.y}};
        clip.boneTracks.push_back(std::move(track));
    }
    return clip;
}

std::array<AnimationChannel*, 7> TransformChannels(BoneAnimationTrack& track)
{
    return {&track.translation.x, &track.translation.y, &track.rotationRadians, &track.scale.x,
            &track.scale.y, &track.shearRadians.x, &track.shearRadians.y};
}

std::array<float, 7> TransformValues(const Transform2D& t)
{
    return {t.translation.x, t.translation.y, t.rotationRadians, t.scale.x,
            t.scale.y, t.shearRadians.x, t.shearRadians.y};
}

bool BakeClip(AnimationClip& clip, const RigDocument& doc, const SwayConstraint& sway,
              const BoneIndices& indices, double fps, double defaultDuration, std::size_t& keyBudget)
{
    const double originalDuration = clip.durationSeconds;
    if (originalDuration == 0.0)
    {
        clip.durationSeconds = defaultDuration;
    }
    const double duration = clip.durationSeconds;
    const double lastFrame = std::floor(duration * fps);
    if (!std::isfinite(lastFrame) || lastFrame < 0.0 || lastFrame + 2.0 > static_cast<double>(keyBudget))
    {
        return false;
    }

    const bool orbit = sway.motion == SwayMotion::JointOrbit;
    constexpr std::size_t rotation = 2;
    constexpr std::size_t scaleX = 3;
    constexpr std::size_t scaleY = 4;
    constexpr std::size_t channelCount = 7;
    const std::size_t firstChannel = orbit ? 0 : rotation;
    const std::size_t endChannel = orbit ? channelCount : rotation + 1;
    // Store track indices while adding missing tracks. The vector may reallocate.
    std::vector<std::size_t> trackIndices;
    std::vector<double> times;
    for (std::size_t i = 0; i < sway.boneIds.size(); ++i)
    {
        if (!orbit && ((i == 0 && sway.fixRoot) || (i + 1 == sway.boneIds.size() && sway.fixTip)))
        {
            continue;
        }
        const BoneId id = sway.boneIds[i];
        const auto track = std::ranges::find(clip.boneTracks, id, &BoneAnimationTrack::boneId);
        trackIndices.push_back(static_cast<std::size_t>(track - clip.boneTracks.begin()));
        if (track == clip.boneTracks.end())
        {
            clip.boneTracks.emplace_back().boneId = id;
        }
        else
        {
            const auto sourceChannels = TransformChannels(*track);
            for (std::size_t c = firstChannel; c < endChannel; ++c)
            {
                const auto& keys = *sourceChannels[c];
                if (!detail::ValidateAnimationChannel(keys, duration) || keys.size() > keyBudget - times.size())
                {
                    return false;
                }
                for (const auto& key : keys)
                {
                    times.push_back(key.timeSeconds);
                }
            }
        }
    }
    if (trackIndices.empty() || lastFrame + 2.0 > static_cast<double>(keyBudget - times.size()))
    {
        return false;
    }
    for (std::size_t frame = 0; frame <= static_cast<std::size_t>(lastFrame); ++frame)
    {
        const double time = static_cast<double>(frame) / fps;
        if (time < duration)
        {
            times.push_back(time);
        }
    }
    times.push_back(duration);
    std::ranges::sort(times);
    times.erase(std::unique(times.begin(), times.end()), times.end());
    const auto channelsToBake = endChannel - firstChannel;
    if (times.size() > keyBudget / trackIndices.size() / channelsToBake)
    {
        return false;
    }
    keyBudget -= times.size() * trackIndices.size() * channelsToBake;

    struct BakedTrack
    {
        std::size_t boneIndex;
        std::array<AnimationChannel*, channelCount> original;
        std::array<AnimationChannel, channelCount> samples;
        std::array<bool, channelCount> changed{};
    };
    std::vector<BakedTrack> tracks;
    tracks.reserve(trackIndices.size());
    for (const auto trackIndex : trackIndices)
    {
        auto& track = clip.boneTracks[trackIndex];
        auto& baked = tracks.emplace_back(BakedTrack{indices.at(track.boneId), TransformChannels(track), {}});
        for (std::size_t c = firstChannel; c < endChannel; ++c)
        {
            baked.samples[c].reserve(times.size());
        }
    }
    std::vector<Transform2D> offsets(doc.bones.size());
    const auto clipDuration = originalDuration > 0.0 ? std::optional{originalDuration} : std::nullopt;
    for (const double time : times)
    {
        for (const BoneId id : sway.boneIds)
        {
            offsets[indices.at(id)] = Transform2D{};
        }
        ApplySwayConstraints(doc.bones, std::span{&sway, 1}, indices, time, clipDuration, offsets);
        for (auto& track : tracks)
        {
            const auto bind = TransformValues(doc.bones[track.boneIndex].bindTransform);
            const auto delta = TransformValues(offsets[track.boneIndex]);
            for (std::size_t c = firstChannel; c < endChannel; ++c)
            {
                const auto base = detail::SampleAnimationChannel(*track.original[c], time, bind[c]);
                if (!base)
                {
                    return false;
                }
                const bool scale = c == scaleX || c == scaleY;
                const float value = scale ? *base * delta[c] : *base + delta[c];
                if (!std::isfinite(value))
                {
                    return false;
                }
                track.changed[c] |= std::abs(delta[c] - (scale ? 1.0f : 0.0f)) > 1e-7f;
                track.samples[c].push_back({time, value});
            }
        }
    }
    for (auto& track : tracks)
    {
        for (std::size_t c = firstChannel; c < endChannel; ++c)
        {
            if (track.changed[c])
            {
                *track.original[c] = std::move(track.samples[c]);
            }
        }
    }
    return true;
}
} // namespace

void EditorSession::SelectSwayConstraint(std::uint32_t swayId) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::SwayConstraint;
    selection_.swayId = swayId;
    SanitizeSelection();
}

const SwayConstraint* EditorSession::FindSwayConstraint(std::uint32_t swayId) const noexcept
{
    const auto& constraints = Document().swayConstraints;
    const auto it = std::ranges::find(constraints, swayId, &SwayConstraint::id);
    return it == constraints.end() ? nullptr : &*it;
}

CommandResult EditorSession::CreateSwayConstraint(std::vector<BoneId> selectedBones)
{
    if (mode_ != EditorMode::Setup)
    {
        return CommandResult::Rejected;
    }
    auto chain = OrderSelectedChain(Document(), selectedBones);
    if (chain.empty())
    {
        return CommandResult::Rejected;
    }
    std::uint32_t lastId = 0;
    for (const auto& sway : Document().swayConstraints)
    {
        lastId = std::max(lastId, sway.id);
    }
    if (lastId == std::numeric_limits<std::uint32_t>::max())
    {
        return CommandResult::Rejected;
    }
    SwayConstraint sway;
    sway.id = lastId + 1;
    sway.name = "飘动 " + std::to_string(sway.id);
    sway.boneIds = std::move(chain);
    sway.fixRoot = sway.boneIds.size() > 1;
    const auto id = sway.id;
    const auto result = Execute(DocumentCommand{
        .label = "添加自动飘动",
        .apply = [sway = std::move(sway)](RigDocument& draft) mutable {
            draft.swayConstraints.push_back(std::move(sway));
            return CommandResult::Applied;
        },
    });
    if (result == CommandResult::Applied)
    {
        SelectSwayConstraint(id);
    }
    return result;
}

CommandResult EditorSession::SetSwayConstraint(SwayConstraint sway)
{
    const auto* original = FindSwayConstraint(sway.id);
    if (!original || !std::isfinite(sway.frequencyHz) || !std::isfinite(sway.amplitudeRadians) ||
        !std::isfinite(sway.rootAmplitudeRatio) || !std::isfinite(sway.falloffExponent) ||
        !std::isfinite(sway.phaseLagRadians) || !std::isfinite(sway.noiseStrength) ||
        !std::isfinite(sway.windAngleRadians) || !std::isfinite(sway.mix) ||
        !std::isfinite(sway.delaySecondsPerBone) || sway.delaySecondsPerBone < 0.0f ||
        !std::isfinite(sway.startPhaseRadians) || !std::isfinite(sway.distanceRatio) ||
        !std::isfinite(sway.roundness))
    {
        return CommandResult::Rejected;
    }
    if (*original == sway)
    {
        return CommandResult::NoChange;
    }
    if (sway.boneIds != original->boneIds &&
        (mode_ != EditorMode::Setup ||
         !IsSwayChain(sway.boneIds, Document().bones, IndexBones(Document()))))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "调整自动飘动",
        .apply = [sway = std::move(sway)](RigDocument& draft) mutable {
            auto it = std::ranges::find(draft.swayConstraints, sway.id, &SwayConstraint::id);
            *it = std::move(sway);
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteSwayConstraint(std::uint32_t swayId)
{
    if (mode_ != EditorMode::Setup || !FindSwayConstraint(swayId))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除自动飘动",
        .apply = [swayId](RigDocument& draft) {
            std::erase_if(draft.swayConstraints, [swayId](const SwayConstraint& sway) { return sway.id == swayId; });
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::BakeSwayConstraint(std::uint32_t swayId, double fps, double defaultDuration)
{
    if (!std::isfinite(fps) || fps <= 0.0 || !std::isfinite(defaultDuration) || defaultDuration <= 0.0)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "烘焙自动飘动",
        .apply = [swayId, fps, defaultDuration](RigDocument& draft) {
            auto sway = std::ranges::find(draft.swayConstraints, swayId, &SwayConstraint::id);
            const auto indices = IndexBones(draft);
            if (sway == draft.swayConstraints.end() || !sway->enabled || sway->mix <= 0.0f ||
                !IsSwayChain(sway->boneIds, draft.bones, indices))
            {
                return CommandResult::Rejected;
            }
            if (draft.animations.empty())
            {
                draft.animations.push_back(ClipFromWorkingPose(draft));
                draft.currentPose.clear();
            }
            // Each baked key occupies 32 bytes in ARIG. Bound the size of an
            // individual operation, including its copy in the undo history.
            std::size_t keyBudget = 1'000'000;
            for (auto& clip : draft.animations)
            {
                if (!BakeClip(clip, draft, *sway, indices, fps, defaultDuration, keyBudget))
                {
                    return CommandResult::Rejected;
                }
            }
            std::erase_if(draft.currentPose, [&](const BonePose& pose) {
                const auto found = std::ranges::find(sway->boneIds, pose.boneId);
                return found != sway->boneIds.end() &&
                       (sway->motion == SwayMotion::JointOrbit ||
                        ((found != sway->boneIds.begin() || !sway->fixRoot) &&
                         (found + 1 != sway->boneIds.end() || !sway->fixTip)));
            });
            sway->enabled = false;
            return CommandResult::Applied;
        },
    });
}
} // namespace aerig
