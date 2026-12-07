#include "SwayEvaluator.h"

#include "AffineTransform.h"
#include "BoneTransforms.h"

#include <glm/mat2x2.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aerig
{
namespace
{
constexpr double kTurn = 2.0 * std::numbers::pi;

struct SwayWave
{
    double phase;
    double lag;
    double rootRatio;
    double exponent;
    double noiseStrength;
    double noisePhaseA;
    double noisePhaseB;

    double PhaseAt(double u) const { return phase - u * lag; }
    double GainAt(double u) const { return std::lerp(rootRatio, 1.0, std::pow(u, exponent)); }
    double LateralAt(double angle) const
    {
        const double noise = 0.82 * std::sin(2.0 * angle + noisePhaseA) +
                             0.18 * std::sin(5.0 * angle + noisePhaseB);
        return std::sin(angle) + noiseStrength * noise;
    }
};

double Length(const glm::dvec2& v) { return std::hypot(v.x, v.y); }
glm::dvec2 Normal(const glm::dvec2& v) { return {-v.y, v.x}; }

// Fit the bone's world frame to the displacement of the two points it joins.
// The frame rotates and stretches along the segment and retains its width.
glm::dmat3 FitOrbitSegment(const glm::dmat3& before, const glm::dvec2& start,
                          const glm::dvec2& originalSegment, const glm::dvec2& newSegment)
{
    glm::dmat3 world = before;
    const double originalLength = Length(originalSegment);
    const double newLength = Length(newSegment);
    if (originalLength > 1e-7 && newLength > 1e-7)
    {
        const auto from = originalSegment / originalLength;
        const auto to = newSegment / newLength;
        const glm::dmat2 warp = glm::dmat2(newSegment / originalLength, Normal(to)) *
                                glm::transpose(glm::dmat2(from, Normal(from)));
        world[0] = glm::dvec3(warp * glm::dvec2(before[0]), 0.0);
        world[1] = glm::dvec3(warp * glm::dvec2(before[1]), 0.0);
    }
    world[2] = glm::dvec3(start, 1.0);
    return world;
}

Transform2D AddOrbitDelta(const Transform2D& pose, const Transform2D& bind, const glm::dmat3& local)
{
    const double rotationX = std::atan2(local[0].y * std::copysign(1.0, bind.scale.x),
                                       local[0].x * std::copysign(1.0, bind.scale.x));
    const double rotationY = std::atan2(-local[1].x * std::copysign(1.0, bind.scale.y),
                                       local[1].y * std::copysign(1.0, bind.scale.y));
    const double dx = std::remainder(rotationX - bind.rotationRadians - bind.shearRadians.x, kTurn);
    const double dy = std::remainder(rotationY - bind.rotationRadians - bind.shearRadians.y, kTurn);
    Transform2D result = pose;
    result.translation.x += static_cast<float>(local[2].x - bind.translation.x);
    result.translation.y += static_cast<float>(local[2].y - bind.translation.y);
    result.rotationRadians += static_cast<float>(dx);
    result.scale.x *= static_cast<float>(Length(glm::dvec2(local[0])) / std::abs(bind.scale.x));
    result.scale.y *= static_cast<float>(Length(glm::dvec2(local[1])) / std::abs(bind.scale.y));
    result.shearRadians.y += static_cast<float>(dy - dx);
    return result;
}

void ApplyJointOrbit(const SwayConstraint& sway, const SwayWave& wave, bool reversed,
                     std::span<const Bone> bones, std::span<const glm::dmat3> bindWorld,
                     const std::unordered_map<BoneId, std::size_t>& indices,
                     std::span<Transform2D> pose)
{
    const auto count = sway.boneIds.size();
    const auto boneIndex = [&](std::size_t i) { return indices.at(sway.boneIds[reversed ? count - 1 - i : i]); };
    std::vector<glm::dvec2> jointPositions;
    jointPositions.reserve(count + 1);
    for (std::size_t i = 0; i < count; ++i)
    {
        jointPositions.emplace_back(bindWorld[boneIndex(i)][2]);
    }
    const auto last = boneIndex(count - 1);
    jointPositions.emplace_back(bindWorld[last] * glm::dvec3(bones[last].length, 0.0, 1.0));

    std::vector<double> arc(count + 1, 0.0);
    for (std::size_t i = 1; i <= count; ++i)
    {
        arc[i] = arc[i - 1] + Length(jointPositions[i] - jointPositions[i - 1]);
    }
    const double radius = arc.back() * std::clamp(sway.distanceRatio, 0.0f, 0.5f) * std::min(sway.mix, 1.0f);
    if (!std::isfinite(radius) || radius <= 0.0)
    {
        return;
    }

    auto targets = jointPositions;
    const double cosWind = std::cos(sway.windAngleRadians);
    const double sinWind = std::sin(sway.windAngleRadians);
    for (std::size_t i = 0; i <= count; ++i)
    {
        const auto waveIndex = reversed ? count - i : i;
        if ((waveIndex == 0 && sway.fixRoot) || (waveIndex == count && sway.fixTip))
        {
            continue;
        }
        const double arcRatio = arc[i] / arc.back();
        const double u = reversed ? 1.0 - arcRatio : arcRatio;
        const auto tangent = jointPositions[std::min(i + 1, count)] - jointPositions[i > 0 ? i - 1 : 0];
        const double span = Length(tangent);
        if (span <= 1e-7)
        {
            continue;
        }
        const auto along = (cosWind * tangent + sinWind * Normal(tangent)) / span;
        const double phase = wave.PhaseAt(u);
        const double tipTaper = sway.fixTip ? 1.0 - u * u : 1.0;
        const double gain = tipTaper * (sway.fixRoot ? std::pow(u, wave.exponent) : wave.GainAt(u));
        const double roundness = std::clamp(sway.roundness, 0.0f, 1.0f);
        targets[i] += radius * gain *
                      (Normal(along) * wave.LateralAt(phase) + along * (roundness * std::cos(phase)));
    }

    const BoneId parentId = bones[boneIndex(0)].parentId;
    glm::dmat3 parent = parentId == kNoBone ? glm::dmat3(1.0) : bindWorld[indices.at(parentId)];
    std::vector<Transform2D> transformed;
    transformed.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto index = boneIndex(i);
        const auto& bind = bones[index].bindTransform;
        const auto world = FitOrbitSegment(bindWorld[index], targets[i], jointPositions[i + 1] - jointPositions[i],
                                           targets[i + 1] - targets[i]);
        const double determinant = glm::determinant(parent);
        if (!std::isfinite(determinant) || determinant == 0.0 || bind.scale.x == 0.0f || bind.scale.y == 0.0f)
        {
            return;
        }
        const auto updated = AddOrbitDelta(pose[index], bind, glm::inverse(parent) * world);
        if (!detail::IsFinite(updated))
        {
            return;
        }
        transformed.push_back(updated);
        parent = world;
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        pose[boneIndex(i)] = transformed[i];
    }
}

double SeedPhase(std::uint32_t seed)
{
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    seed ^= seed >> 16;
    return kTurn * (static_cast<double>(seed) / 4294967296.0);
}

double WaveFrequency(const SwayConstraint& sway, std::optional<double> clipDuration)
{
    if (sway.frequencyHz <= 0.0f)
    {
        return 0.0;
    }
    if (sway.alignToClipLoop && clipDuration && *clipDuration > 0.0)
    {
        const double cycles = std::max(1.0, std::round(*clipDuration * sway.frequencyHz));
        const double alignedFrequency = cycles / *clipDuration;
        if (std::isfinite(alignedFrequency) && alignedFrequency > 0.0)
        {
            return alignedFrequency;
        }
    }
    return sway.frequencyHz;
}

bool IsForwardChain(std::span<const BoneId> ids, std::span<const Bone> bones,
                    const std::unordered_map<BoneId, std::size_t>& boneIndexById, bool reversed)
{
    BoneId previous = kNoBone;
    BoneId rootParent = kNoBone;
    for (std::size_t i = 0; i < ids.size(); ++i)
    {
        const BoneId id = ids[reversed ? ids.size() - 1 - i : i];
        const auto found = boneIndexById.find(id);
        if (found == boneIndexById.end())
        {
            return false;
        }
        const BoneId parent = bones[found->second].parentId;
        if (previous == kNoBone)
        {
            rootParent = parent;
        }
        else if (parent != previous || id == rootParent)
        {
            return false;
        }
        if (id == parent)
        {
            return false;
        }
        previous = id;
    }
    return true;
}
} // namespace

bool IsSwayChain(std::span<const BoneId> boneIds, std::span<const Bone> bones,
                 const std::unordered_map<BoneId, std::size_t>& boneIndexById)
{
    return !boneIds.empty() &&
           (IsForwardChain(boneIds, bones, boneIndexById, false) ||
            IsForwardChain(boneIds, bones, boneIndexById, true));
}

void ApplySwayConstraints(
    std::span<const Bone> bones,
    std::span<const SwayConstraint> constraints,
    const std::unordered_map<BoneId, std::size_t>& boneIndexById,
    double timeSeconds,
    std::optional<double> clipDuration,
    std::span<Transform2D> pose)
{
    if (!std::isfinite(timeSeconds))
    {
        return;
    }

    std::optional<std::vector<glm::dmat3>> bindWorld;
    bool bindSolved = false;
    for (const SwayConstraint& sway : constraints)
    {
        if (!sway.enabled || sway.boneIds.empty() || sway.mix <= 0.0f ||
            !std::isfinite(sway.mix) || !std::isfinite(sway.frequencyHz) ||
            !std::isfinite(sway.amplitudeRadians) || !std::isfinite(sway.rootAmplitudeRatio) ||
            !std::isfinite(sway.falloffExponent) || !std::isfinite(sway.phaseLagRadians) ||
            !std::isfinite(sway.noiseStrength) || !std::isfinite(sway.windAngleRadians) ||
            !std::isfinite(sway.delaySecondsPerBone) || !std::isfinite(sway.startPhaseRadians) ||
            !std::isfinite(sway.distanceRatio) || !std::isfinite(sway.roundness))
        {
            continue;
        }

        const bool reversed = !IsForwardChain(sway.boneIds, bones, boneIndexById, false);
        if (reversed && !IsForwardChain(sway.boneIds, bones, boneIndexById, true))
        {
            continue;
        }
        const double mix = std::min(sway.mix, 1.0f);
        const double frequency = WaveFrequency(sway, clipDuration);
        const double period = frequency > 0.0 ? 1.0 / frequency : 0.0;
        const double waveTime = sway.alignToClipLoop && clipDuration && *clipDuration > 0.0
            ? std::fmod(timeSeconds, *clipDuration)
            : timeSeconds;
        const double phase = std::remainder(sway.startPhaseRadians, kTurn) +
                             (period > 0.0 ? kTurn * std::remainder(waveTime, period) / period : 0.0);
        const double delay = period > 0.0
            ? kTurn * std::remainder(std::max(sway.delaySecondsPerBone, 0.0f), period) / period
            : 0.0;
        const double amplitude = std::clamp<double>(sway.amplitudeRadians, 0.0, std::numbers::pi);
        const double wind = std::remainder(sway.windAngleRadians, kTurn);
        const double noiseStrength = std::clamp(sway.noiseStrength, 0.0f, 1.0f);
        const double noisePhaseA = SeedPhase(sway.noiseSeed);
        const double noisePhaseB = SeedPhase(sway.noiseSeed ^ 0x9e3779b9u);
        const bool jointOrbit = sway.motion == SwayMotion::JointOrbit;
        const std::size_t intervals = jointOrbit ? sway.boneIds.size() : sway.boneIds.size() - 1;
        const SwayWave wave{
            phase, static_cast<double>(intervals) * delay + sway.phaseLagRadians,
            std::clamp(sway.rootAmplitudeRatio, 0.0f, 1.0f), std::max(sway.falloffExponent, 0.01f),
            noiseStrength, noisePhaseA, noisePhaseB,
        };
        if (jointOrbit)
        {
            if (!bindSolved)
            {
                bindWorld = SolveBoneWorldTransforms(bones);
                bindSolved = true;
            }
            if (bindWorld)
            {
                ApplyJointOrbit(sway, wave, reversed, bones, *bindWorld, boneIndexById, pose);
            }
            continue;
        }

        // Allocate curvature along the flexible part of the chain. Unlike world
        // headings, local bend angles should accumulate through the hierarchy.
        const std::size_t first = sway.fixRoot ? 1 : 0;
        const std::size_t end = sway.boneIds.size() - (sway.fixTip ? 1 : 0);
        if (first >= end)
        {
            continue;
        }
        const auto bendLength = [&](std::size_t index) {
            const float length = bones[boneIndexById.at(sway.boneIds[index])].length;
            return std::isfinite(length) && length > 0.0f ? static_cast<double>(length) : 1.0;
        };
        double totalLength = 0.0;
        for (std::size_t index = first; index < end; ++index)
        {
            totalLength += bendLength(index);
        }
        // At high subdivision density, keep the strength of a three-joint bend
        // and spread it over the finer chain instead of amplifying the motion.
        const double strength = static_cast<double>(std::min<std::size_t>(end - first, 3)) * mix / totalLength;
        for (std::size_t index = first; index < end; ++index)
        {
            const double u = intervals == 0 ? 1.0 : static_cast<double>(index) / static_cast<double>(intervals);
            const double localBend = bendLength(index) * wave.GainAt(u) * strength *
                                     (wind + amplitude * wave.LateralAt(wave.PhaseAt(u)));
            pose[boneIndexById.at(sway.boneIds[index])].rotationRadians += static_cast<float>(localBend);
        }
    }
}
} // namespace aerig
