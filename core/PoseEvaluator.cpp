#include "PoseEvaluator.h"

#include "AnimationChannel.h"
#include "BoneTransforms.h"
#include "InverseKinematics.h"
#include "PhysicsSimulator.h"
#include "SpineConstraints.h"
#include "SwayEvaluator.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace aerig
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

float WrapAngleRadians(float delta) noexcept
{
    while (delta > kPi)
    {
        delta -= kTwoPi;
    }
    while (delta < -kPi)
    {
        delta += kTwoPi;
    }
    return delta;
}
} // namespace

std::vector<Transform2D> EvaluateDocumentPoseAtTime(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback,
    bool applyPoseOverrides,
    bool applySway,
    bool applyPhysics)
{
    std::vector<Transform2D> pose;
    pose.reserve(doc.bones.size());
    for (const Bone& bone : doc.bones)
    {
        pose.push_back(bone.bindTransform);
    }
    if (doc.bones.empty())
    {
        return pose;
    }

    std::optional<double> clipDuration;
    // 1) Sample active animation clip if provided.
    if (activeClipIndex.has_value() && *activeClipIndex < doc.animations.size())
    {
        const AnimationClip& clip = doc.animations[*activeClipIndex];
        if (auto sampler = AnimationSampler::Create(doc.bones, clip))
        {
            clipDuration = clip.durationSeconds;
            if (auto sampled = sampler->Sample(timeSeconds, playback))
            {
                if (sampled->size() == pose.size())
                {
                    pose = std::move(*sampled);
                }
            }
        }
    }

    std::unordered_map<BoneId, std::size_t> boneIndexById;
    boneIndexById.reserve(doc.bones.size());
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        if (doc.bones[i].id != kNoBone)
        {
            boneIndexById[doc.bones[i].id] = i;
        }
    }

    // 2) Overlay current working pose overrides (unkeyed Animate edits).
    if (applyPoseOverrides)
    {
        for (const BonePose& overridePose : doc.currentPose)
        {
            const auto it = boneIndexById.find(overridePose.boneId);
            if (it != boneIndexById.end())
            {
                pose[it->second] = overridePose.localTransform;
            }
        }
    }

    // 3) Add sway to the input local rotations before solving IK.
    if (applySway && !doc.swayConstraints.empty())
    {
        double swayTime = timeSeconds;
        if (playback == AnimationPlayback::Clamp && clipDuration && *clipDuration > 0.0 &&
            std::isfinite(timeSeconds))
        {
            swayTime = std::clamp(timeSeconds, 0.0, *clipDuration);
        }
        ApplySwayConstraints(doc.bones, doc.swayConstraints, boneIndexById, swayTime, clipDuration, pose);
    }

    // Apply IK and cached physics in the resolved constraint order.
    const PhysicsClipCache* cache = (applyPhysics && activeClipIndex && clipDuration)
                                        ? FindPhysicsCache(doc, *activeClipIndex, playback)
                                        : nullptr;
    const auto order = ResolveConstraintOrder(doc);
    for (const auto& item : order)
    {
        if (item.kind == ConstraintKind::Ik)
        {
            const auto ikIt = std::ranges::find(doc.ikConstraints, item.targetId, &IkConstraint::id);
            if (ikIt != doc.ikConstraints.end())
            {
                detail::ApplySingleIkConstraint(doc, *ikIt, boneIndexById, pose);
            }
        }
        else if (item.kind == ConstraintKind::Transform)
        {
            const auto tcIt = std::ranges::find(doc.transformConstraints, item.targetId, &TransformConstraint::id);
            if (tcIt != doc.transformConstraints.end())
            {
                ApplyTransformConstraint(doc, *tcIt, boneIndexById, pose);
            }
        }
        else if (item.kind == ConstraintKind::Path)
        {
            const auto pcIt = std::ranges::find(doc.pathConstraints, item.targetId, &PathConstraint::id);
            if (pcIt != doc.pathConstraints.end())
            {
                ApplyPathConstraint(doc, *pcIt, boneIndexById, pose);
            }
        }
        else if (cache != nullptr)
        {
            ApplyCachedPhysicsForBone(*cache, item.targetId, timeSeconds, playback, boneIndexById, pose);
        }
    }

    return pose;
}

std::vector<ConstraintOrderItem> ResolveConstraintOrder(const RigDocument& doc)
{
    std::unordered_set<std::uint32_t> ikIds;
    ikIds.reserve(doc.ikConstraints.size());
    for (const auto& ik : doc.ikConstraints)
    {
        if (ik.id != 0)
        {
            ikIds.insert(ik.id);
        }
    }
    std::unordered_set<BoneId> physicsBoneIds;
    physicsBoneIds.reserve(doc.physicsConstraints.size());
    for (const auto& p : doc.physicsConstraints)
    {
        if (p.boneId != kNoBone)
        {
            physicsBoneIds.insert(p.boneId);
        }
    }

    std::unordered_set<std::uint32_t> transformIds;
    transformIds.reserve(doc.transformConstraints.size());
    for (const auto& tc : doc.transformConstraints)
    {
        if (tc.id != 0)
        {
            transformIds.insert(tc.id);
        }
    }
    std::unordered_set<std::uint32_t> pathIds;
    pathIds.reserve(doc.pathConstraints.size());
    for (const auto& pc : doc.pathConstraints)
    {
        if (pc.id != 0)
        {
            pathIds.insert(pc.id);
        }
    }

    std::vector<ConstraintOrderItem> result;
    result.reserve(ikIds.size() + physicsBoneIds.size() + transformIds.size() + pathIds.size());
    std::unordered_set<std::uint32_t> seenIk;
    std::unordered_set<BoneId> seenPhysics;
    std::unordered_set<std::uint32_t> seenTransform;
    std::unordered_set<std::uint32_t> seenPath;

    for (const auto& item : doc.constraintOrder)
    {
        if (item.kind == ConstraintKind::Ik)
        {
            if (ikIds.contains(item.targetId) && seenIk.insert(item.targetId).second)
            {
                result.push_back(item);
            }
        }
        else if (item.kind == ConstraintKind::Physics)
        {
            if (physicsBoneIds.contains(item.targetId) && seenPhysics.insert(item.targetId).second)
            {
                result.push_back(item);
            }
        }
        else if (item.kind == ConstraintKind::Transform)
        {
            if (transformIds.contains(item.targetId) && seenTransform.insert(item.targetId).second)
            {
                result.push_back(item);
            }
        }
        else if (item.kind == ConstraintKind::Path)
        {
            if (pathIds.contains(item.targetId) && seenPath.insert(item.targetId).second)
            {
                result.push_back(item);
            }
        }
    }
    for (const auto& ik : doc.ikConstraints)
    {
        if (ik.id != 0 && seenIk.insert(ik.id).second)
        {
            result.push_back({ConstraintKind::Ik, ik.id});
        }
    }
    for (const auto& tc : doc.transformConstraints)
    {
        if (tc.id != 0 && seenTransform.insert(tc.id).second)
        {
            result.push_back({ConstraintKind::Transform, tc.id});
        }
    }
    for (const auto& pc : doc.pathConstraints)
    {
        if (pc.id != 0 && seenPath.insert(pc.id).second)
        {
            result.push_back({ConstraintKind::Path, pc.id});
        }
    }

    // Order unlisted physics constraints topologically (parents before children)
    // so coupled parent-child chains simulate cleanly regardless of bone storage order.
    std::unordered_map<BoneId, std::size_t> boneIndex;
    boneIndex.reserve(doc.bones.size());
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        if (doc.bones[i].id != kNoBone)
        {
            boneIndex[doc.bones[i].id] = i;
        }
    }
    std::vector<std::vector<std::size_t>> children(doc.bones.size());
    std::vector<std::size_t> topoOrder;
    topoOrder.reserve(doc.bones.size());
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        const auto parentIt = doc.bones[i].parentId == kNoBone ? boneIndex.end() : boneIndex.find(doc.bones[i].parentId);
        if (parentIt == boneIndex.end())
        {
            topoOrder.push_back(i);
        }
        else
        {
            children[parentIt->second].push_back(i);
        }
    }
    for (std::size_t i = 0; i < topoOrder.size(); ++i)
    {
        const auto& next = children[topoOrder[i]];
        topoOrder.insert(topoOrder.end(), next.begin(), next.end());
    }
    for (const std::size_t idx : topoOrder)
    {
        const BoneId id = doc.bones[idx].id;
        if (physicsBoneIds.contains(id) && seenPhysics.insert(id).second)
        {
            result.push_back({ConstraintKind::Physics, id});
        }
    }
    for (const auto& p : doc.physicsConstraints)
    {
        if (p.boneId != kNoBone && seenPhysics.insert(p.boneId).second)
        {
            result.push_back({ConstraintKind::Physics, p.boneId});
        }
    }
    return result;
}

void detail::ApplySingleIkConstraint(const RigDocument& doc,
                                     const IkConstraint& constraint,
                                     const std::unordered_map<BoneId, std::size_t>& boneIndexById,
                                     std::vector<Transform2D>& pose)
{
    if (!constraint.enabled || constraint.boneIds.empty())
    {
        return;
    }
    const float mix = std::clamp(constraint.mix, 0.0f, 1.0f);
    if (mix <= 1e-5f)
    {
        return;
    }

    Vec2 targetPos = constraint.targetPosition;
    thread_local std::vector<glm::dmat3> tlWorlds;
    bool hasWorlds = false;
    if (constraint.targetBoneId != kNoBone || constraint.boneIds.size() == 1)
    {
        hasWorlds = SolveBoneWorldTransformsFast(doc.bones, pose, boneIndexById, tlWorlds);
    }
    if (constraint.targetBoneId != kNoBone && hasWorlds)
    {
        const auto tIt = boneIndexById.find(constraint.targetBoneId);
        if (tIt != boneIndexById.end() && tIt->second < tlWorlds.size())
        {
            const glm::dmat3& tw = tlWorlds[tIt->second];
            targetPos = {static_cast<float>(tw[2][0]), static_cast<float>(tw[2][1])};
        }
    }

    // Spine 1-bone IK (aim at target + optional compress/stretch/uniform)
    if (constraint.boneIds.size() == 1)
    {
        if (!hasWorlds)
        {
            return;
        }
        const auto bIt = boneIndexById.find(constraint.boneIds[0]);
        if (bIt == boneIndexById.end() || bIt->second >= tlWorlds.size())
        {
            return;
        }
        const std::size_t bIdx = bIt->second;
        const Bone& bone = doc.bones[bIdx];
        const glm::dmat3& bw = tlWorlds[bIdx];
        const double dxW = static_cast<double>(targetPos.x) - bw[2][0];
        const double dyW = static_cast<double>(targetPos.y) - bw[2][1];
        if (!std::isfinite(dxW) || !std::isfinite(dyW))
        {
            return;
        }

        // Convert target vector into the bone's parent space (accounting for BoneTransformMode).
        glm::dmat2 parentLin(1.0);
        if (bone.parentId != kNoBone && bone.transformMode != BoneTransformMode::OnlyTranslation)
        {
            const auto pIt = boneIndexById.find(bone.parentId);
            if (pIt != boneIndexById.end() && pIt->second < tlWorlds.size())
            {
                const glm::dmat3& pm = tlWorlds[pIt->second];
                if (bone.transformMode == BoneTransformMode::Normal)
                {
                    parentLin = glm::dmat2(pm[0][0], pm[0][1], pm[1][0], pm[1][1]);
                }
                else if (bone.transformMode == BoneTransformMode::NoRotationOrReflection)
                {
                    parentLin = glm::dmat2(std::hypot(pm[0][0], pm[0][1]), 0.0,
                                           0.0, std::hypot(pm[1][0], pm[1][1]));
                }
                else
                {
                    const double det = pm[0][0] * pm[1][1] - pm[1][0] * pm[0][1];
                    const double ang = std::atan2(pm[0][1], pm[0][0]);
                    const double c = std::cos(ang);
                    const double s = std::sin(ang);
                    const double rSign = (bone.transformMode == BoneTransformMode::NoScale && det < 0.0) ? -1.0 : 1.0;
                    parentLin = glm::dmat2(c, s, -s * rSign, c * rSign);
                }
            }
        }
        const double det = parentLin[0][0] * parentLin[1][1] - parentLin[1][0] * parentLin[0][1];
        if (std::fabs(det) < 1e-10)
        {
            return;
        }
        const glm::dvec2 localT = glm::inverse(parentLin) * glm::dvec2(dxW, dyW);
        const double localDist = std::hypot(localT.x, localT.y);
        if (localDist > 1e-6)
        {
            const float curSx = pose[bIdx].scale.x;
            double desiredRot = std::atan2(localT.y, localT.x) - static_cast<double>(pose[bIdx].shearRadians.x);
            if (curSx < 0.0f)
            {
                desiredRot += static_cast<double>(kPi);
            }
            const float curRot = pose[bIdx].rotationRadians;
            const float deltaRot = WrapAngleRadians(static_cast<float>(desiredRot) - curRot);
            pose[bIdx].rotationRadians = curRot + deltaRot * mix;
        }
        if ((constraint.compress || constraint.stretch) && bone.length > 1e-4f)
        {
            const float curAbsSx = std::fabs(pose[bIdx].scale.x);
            const float desiredAbsSx = static_cast<float>(localDist / static_cast<double>(bone.length));
            if ((constraint.compress && desiredAbsSx < curAbsSx) ||
                (constraint.stretch && desiredAbsSx > curAbsSx))
            {
                const float newAbsSx = curAbsSx + (desiredAbsSx - curAbsSx) * mix;
                const float ratio = (curAbsSx > 1e-5f) ? (newAbsSx / curAbsSx) : 1.0f;
                pose[bIdx].scale.x = (pose[bIdx].scale.x < 0.0f) ? -newAbsSx : newAbsSx;
                if (constraint.uniform)
                {
                    pose[bIdx].scale.y *= ratio;
                }
            }
        }
        return;
    }

    IkOptions options;
    options.bend = constraint.bendPositive ? IkBend::Positive : IkBend::Negative;
    const auto solved = SolveIk(doc.bones, constraint.boneIds, targetPos, pose, options);
    if (!solved.has_value() || solved->localPose.size() != pose.size())
    {
        return;
    }

    if (mix >= 1.0f - 1e-5f)
    {
        pose = solved->localPose;
    }
    else
    {
        for (BoneId id : constraint.boneIds)
        {
            const auto it = boneIndexById.find(id);
            if (it != boneIndexById.end())
            {
                const std::size_t idx = it->second;
                const float curRot = pose[idx].rotationRadians;
                const float dstRot = solved->localPose[idx].rotationRadians;
                pose[idx].rotationRadians = curRot + WrapAngleRadians(dstRot - curRot) * mix;
            }
        }
    }
}

void detail::ApplyDocumentIk(const RigDocument& doc, const std::unordered_map<BoneId, std::size_t>& boneIndexById,
                             std::vector<Transform2D>& pose)
{
    for (const IkConstraint& constraint : doc.ikConstraints)
    {
        ApplySingleIkConstraint(doc, constraint, boneIndexById, pose);
    }
}

std::vector<Transform2D> EvaluateDocumentPose(const RigDocument& doc, bool applyPoseAndIk)
{
    if (!applyPoseAndIk)
    {
        std::vector<Transform2D> bindPose;
        bindPose.reserve(doc.bones.size());
        for (const Bone& bone : doc.bones)
        {
            bindPose.push_back(bone.bindTransform);
        }
        return bindPose;
    }
    return EvaluateDocumentPoseAtTime(doc, std::nullopt, 0.0, AnimationPlayback::Clamp, true);
}

std::optional<SkinningPalette> EvaluateDocumentSkinning(const RigDocument& doc, bool applyPoseAndIk)
{
    const auto pose = EvaluateDocumentPose(doc, applyPoseAndIk);
    return BuildSkinningPalette(doc.bones, pose);
}

std::optional<SkinningPalette> EvaluateDocumentSkinningAtTime(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback,
    bool applyPoseOverrides)
{
    const auto pose = EvaluateDocumentPoseAtTime(doc, activeClipIndex, timeSeconds, playback, applyPoseOverrides);
    return BuildSkinningPalette(doc.bones, pose);
}

EvaluatedLayerTransform EvaluateLayerTransformAtTime(
    const RigDocument& doc,
    const ImageLayer& layer,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback)
{
    EvaluatedLayerTransform out{
        .position = layer.position,
        .scale = layer.scale,
        .rotationRadians = layer.rotationRadians,
    };
    if (!activeClipIndex.has_value() || *activeClipIndex >= doc.animations.size() || !std::isfinite(timeSeconds) ||
        layer.id == kNoLayer)
    {
        return out;
    }

    const AnimationClip& clip = doc.animations[*activeClipIndex];
    if (!std::isfinite(clip.durationSeconds) || clip.durationSeconds < 0.0)
    {
        return out;
    }

    double evalTime = timeSeconds;
    if (playback == AnimationPlayback::Clamp)
    {
        evalTime = std::clamp(timeSeconds, 0.0, clip.durationSeconds);
    }
    else if (clip.durationSeconds == 0.0)
    {
        evalTime = 0.0;
    }
    else
    {
        const double rem = std::fmod(timeSeconds, clip.durationSeconds);
        evalTime = rem < 0.0
                       ? std::min(rem + clip.durationSeconds, std::nextafter(clip.durationSeconds, 0.0))
                       : rem;
    }

    for (const LayerAnimationTrack& track : clip.layerTracks)
    {
        if (track.layerId != layer.id)
        {
            continue;
        }
        if (!track.position.x.empty() && detail::ValidateAnimationChannel(track.position.x, clip.durationSeconds))
        {
            if (const auto v = detail::SampleAnimationChannel(track.position.x, evalTime, out.position.x))
            {
                out.position.x = *v;
            }
        }
        if (!track.position.y.empty() && detail::ValidateAnimationChannel(track.position.y, clip.durationSeconds))
        {
            if (const auto v = detail::SampleAnimationChannel(track.position.y, evalTime, out.position.y))
            {
                out.position.y = *v;
            }
        }
        if (!track.rotationRadians.empty() &&
            detail::ValidateAnimationChannel(track.rotationRadians, clip.durationSeconds))
        {
            if (const auto v = detail::SampleAnimationChannel(track.rotationRadians, evalTime, out.rotationRadians))
            {
                out.rotationRadians = *v;
            }
        }
        if (!track.scale.x.empty() && detail::ValidateAnimationChannel(track.scale.x, clip.durationSeconds))
        {
            if (const auto v = detail::SampleAnimationChannel(track.scale.x, evalTime, out.scale.x))
            {
                out.scale.x = std::clamp(*v, 0.01f, 20.0f);
            }
        }
        if (!track.scale.y.empty() && detail::ValidateAnimationChannel(track.scale.y, clip.durationSeconds))
        {
            if (const auto v = detail::SampleAnimationChannel(track.scale.y, evalTime, out.scale.y))
            {
                out.scale.y = std::clamp(*v, 0.01f, 20.0f);
            }
        }
        break;
    }
    return out;
}
} // namespace aerig
