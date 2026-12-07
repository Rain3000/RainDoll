#include "EditorSession.h"

#include "PhysicsPresets.h"
#include "PoseEvaluator.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace aerig
{
namespace
{
constexpr double kPhysicsKeyEpsilon = 1e-4;

AnimationChannel& SelectPhysicsChannel(PhysicsAnimationTrack& track, PhysicsParamChannel channel) noexcept
{
    switch (channel)
    {
        case PhysicsParamChannel::Inertia: return track.inertia;
        case PhysicsParamChannel::Strength: return track.strength;
        case PhysicsParamChannel::Damping: return track.damping;
        case PhysicsParamChannel::Mass: return track.mass;
        case PhysicsParamChannel::Wind: return track.wind;
        case PhysicsParamChannel::Gravity: return track.gravity;
        case PhysicsParamChannel::Mix: return track.mix;
    }
    return track.mix;
}

bool ValidateAndNormalizePhysicsParamValue(PhysicsParamChannel channel, float& value) noexcept
{
    if (!std::isfinite(value))
    {
        return false;
    }
    switch (channel)
    {
        case PhysicsParamChannel::Inertia:
        case PhysicsParamChannel::Mix:
            if (value < 0.0f || value > 1.0f)
            {
                return false;
            }
            return true;
        case PhysicsParamChannel::Strength:
        case PhysicsParamChannel::Damping:
            if (value < 0.0f)
            {
                return false;
            }
            return true;
        case PhysicsParamChannel::Mass:
            if (value <= 0.0f)
            {
                return false;
            }
            return true;
        case PhysicsParamChannel::Wind:
        case PhysicsParamChannel::Gravity:
            return true;
    }
    return false;
}

bool IsPhysicsTrackEmpty(const PhysicsAnimationTrack& track) noexcept
{
    return track.inertia.empty() && track.strength.empty() && track.damping.empty() &&
           track.mass.empty() && track.wind.empty() && track.gravity.empty() &&
           track.mix.empty() && track.resetTimesSeconds.empty();
}

std::vector<BoneId> OrderSelectedChain(const RigDocument& doc, const std::vector<BoneId>& selected)
{
    if (selected.empty())
    {
        return {};
    }
    std::unordered_map<BoneId, std::size_t> indices;
    indices.reserve(doc.bones.size());
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        if (doc.bones[i].id != kNoBone)
        {
            indices.emplace(doc.bones[i].id, i);
        }
    }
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
    ordered.reserve(selected.size());
    for (BoneId id = root; id != kNoBone && ordered.size() < selected.size();)
    {
        ordered.push_back(id);
        const auto child = childOf.find(id);
        id = child != childOf.end() ? child->second : kNoBone;
    }
    return ordered.size() == selected.size() ? ordered : std::vector<BoneId>{};
}
} // namespace

const PhysicsConstraint* EditorSession::FindPhysicsConstraint(BoneId boneId) const noexcept
{
    const auto& constraints = Document().physicsConstraints;
    const auto it = std::ranges::find(constraints, boneId, &PhysicsConstraint::boneId);
    return it == constraints.end() ? nullptr : &*it;
}

CommandResult EditorSession::SetPhysicsConstraint(PhysicsConstraint constraint)
{
    const auto* original = FindPhysicsConstraint(constraint.boneId);
    if (!original || !IsValidPhysicsConstraint(constraint))
    {
        return CommandResult::Rejected;
    }
    if (*original == constraint)
    {
        return CommandResult::NoChange;
    }
    return Execute(DocumentCommand{
        .label = "调整骨骼物理",
        .apply = [constraint = std::move(constraint)](RigDocument& draft) {
            auto it = std::ranges::find(draft.physicsConstraints, constraint.boneId, &PhysicsConstraint::boneId);
            if (it == draft.physicsConstraints.end())
            {
                return CommandResult::Rejected;
            }
            *it = constraint;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::ApplyPhysicsChainPreset(const std::vector<BoneId>& boneIds, std::size_t presetIndex)
{
    const auto presets = PhysicsPresets();
    if (presetIndex >= presets.size() || boneIds.empty())
    {
        return CommandResult::Rejected;
    }
    const auto& doc = Document();
    const auto chain = OrderSelectedChain(doc, boneIds);
    if (chain.empty())
    {
        return CommandResult::Rejected;
    }
    if (mode_ != EditorMode::Setup)
    {
        for (const BoneId id : chain)
        {
            if (!FindPhysicsConstraint(id))
            {
                return CommandResult::Rejected;
            }
        }
    }

    const auto& preset = presets[presetIndex];
    std::vector<PhysicsConstraint> targets;
    targets.reserve(chain.size());
    bool anyChanged = false;
    for (std::size_t i = 0; i < chain.size(); ++i)
    {
        const float t = chain.size() == 1
                            ? 0.5f
                            : static_cast<float>(i) / static_cast<float>(chain.size() - 1);
        PhysicsConstraint target = BuildPhysicsConstraintFromPreset(chain[i], preset, t);
        if (!IsValidPhysicsConstraint(target))
        {
            return CommandResult::Rejected;
        }
        const auto* existing = FindPhysicsConstraint(chain[i]);
        if (!existing || *existing != target)
        {
            anyChanged = true;
        }
        targets.push_back(target);
    }
    if (!anyChanged)
    {
        return CommandResult::NoChange;
    }

    return Execute(DocumentCommand{
        .label = "应用骨骼物理预设",
        .apply = [targets = std::move(targets)](RigDocument& draft) {
            for (const auto& target : targets)
            {
                auto it = std::ranges::find(draft.physicsConstraints, target.boneId, &PhysicsConstraint::boneId);
                if (it != draft.physicsConstraints.end())
                {
                    *it = target;
                }
                else
                {
                    draft.physicsConstraints.push_back(target);
                }
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetPhysicsGlobalSettings(PhysicsGlobalSettings globals)
{
    if (!IsValidPhysicsGlobals(globals))
    {
        return CommandResult::Rejected;
    }
    if (Document().physicsGlobals == globals)
    {
        return CommandResult::NoChange;
    }
    return Execute(DocumentCommand{
        .label = "调整全局物理",
        .apply = [globals](RigDocument& draft) {
            draft.physicsGlobals = globals;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetPhysicsParamKeyframe(std::size_t clipIndex,
                                                     BoneId boneId,
                                                     PhysicsParamChannel channel,
                                                     double timeSeconds,
                                                     float value,
                                                     AnimationInterpolation interpolation)
{
    const auto& doc = Document();
    if (clipIndex >= doc.animations.size() || !std::isfinite(timeSeconds) || timeSeconds < 0.0 ||
        timeSeconds > doc.animations[clipIndex].durationSeconds ||
        (boneId != kNoBone && !FindPhysicsConstraint(boneId)) ||
        !ValidateAndNormalizePhysicsParamValue(channel, value))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "物理参数关键帧",
        .apply = [clipIndex, boneId, channel, timeSeconds, value, interpolation](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].physicsTracks;
            auto trackIt = std::ranges::find(tracks, boneId, &PhysicsAnimationTrack::boneId);
            if (trackIt == tracks.end())
            {
                tracks.push_back({.boneId = boneId});
                trackIt = tracks.end() - 1;
            }
            auto& ch = SelectPhysicsChannel(*trackIt, channel);
            for (auto& key : ch)
            {
                if (std::abs(key.timeSeconds - timeSeconds) <= kPhysicsKeyEpsilon)
                {
                    if (key.value == value && key.outgoing.interpolation == interpolation)
                    {
                        return CommandResult::NoChange;
                    }
                    key.value = value;
                    key.outgoing.interpolation = interpolation;
                    return CommandResult::Applied;
                }
            }
            AnimationCurve curve;
            curve.interpolation = interpolation;
            ch.push_back({timeSeconds, value, curve});
            std::ranges::sort(ch, {}, &AnimationKeyframe::timeSeconds);
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeletePhysicsParamKeyframe(std::size_t clipIndex,
                                                        BoneId boneId,
                                                        PhysicsParamChannel channel,
                                                        double timeSeconds)
{
    const auto& doc = Document();
    if (clipIndex >= doc.animations.size() || !std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除物理参数关键帧",
        .apply = [clipIndex, boneId, channel, timeSeconds](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].physicsTracks;
            auto trackIt = std::ranges::find(tracks, boneId, &PhysicsAnimationTrack::boneId);
            if (trackIt == tracks.end())
            {
                return CommandResult::NoChange;
            }
            auto& ch = SelectPhysicsChannel(*trackIt, channel);
            const auto removed = std::erase_if(ch, [timeSeconds](const AnimationKeyframe& key) {
                return std::abs(key.timeSeconds - timeSeconds) <= kPhysicsKeyEpsilon;
            });
            if (removed == 0)
            {
                return CommandResult::NoChange;
            }
            if (IsPhysicsTrackEmpty(*trackIt))
            {
                tracks.erase(trackIt);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::TogglePhysicsResetKeyframe(std::size_t clipIndex, BoneId boneId, double timeSeconds)
{
    const auto& doc = Document();
    if (clipIndex >= doc.animations.size() || !std::isfinite(timeSeconds) || timeSeconds < 0.0 ||
        timeSeconds > doc.animations[clipIndex].durationSeconds ||
        (boneId != kNoBone && !FindPhysicsConstraint(boneId)))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "物理重置关键帧",
        .apply = [clipIndex, boneId, timeSeconds](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].physicsTracks;
            auto trackIt = std::ranges::find(tracks, boneId, &PhysicsAnimationTrack::boneId);
            if (trackIt == tracks.end())
            {
                tracks.push_back({.boneId = boneId});
                trackIt = tracks.end() - 1;
            }
            auto& resets = trackIt->resetTimesSeconds;
            const auto existing = std::ranges::find_if(resets, [timeSeconds](double t) {
                return std::abs(t - timeSeconds) <= kPhysicsKeyEpsilon;
            });
            if (existing != resets.end())
            {
                resets.erase(existing);
                if (IsPhysicsTrackEmpty(*trackIt))
                {
                    tracks.erase(trackIt);
                }
            }
            else
            {
                resets.push_back(timeSeconds);
                std::ranges::sort(resets);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::MoveConstraintOrder(ConstraintKind kind, std::uint32_t targetId, int delta)
{
    if (mode_ != EditorMode::Setup || targetId == 0 || delta == 0)
    {
        return CommandResult::Rejected;
    }
    auto order = ResolveConstraintOrder(Document());
    const auto it = std::ranges::find_if(order, [&](const ConstraintOrderItem& item) {
        return item.kind == kind && item.targetId == targetId;
    });
    if (it == order.end())
    {
        return CommandResult::Rejected;
    }
    const auto oldIndex = static_cast<std::ptrdiff_t>(it - order.begin());
    const auto maxIndex = static_cast<std::ptrdiff_t>(order.size() - 1);
    const auto newIndex = std::clamp<std::ptrdiff_t>(oldIndex + delta, 0, maxIndex);
    if (newIndex == oldIndex)
    {
        return CommandResult::NoChange;
    }
    const auto item = *it;
    order.erase(it);
    order.insert(order.begin() + newIndex, item);

    return Execute(DocumentCommand{
        .label = "调整约束顺序",
        .apply = [order = std::move(order)](RigDocument& draft) mutable {
            draft.constraintOrder = std::move(order);
            return CommandResult::Applied;
        },
    });
}
} // namespace aerig
