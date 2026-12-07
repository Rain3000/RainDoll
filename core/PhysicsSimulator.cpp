#include "PhysicsSimulator.h"

#include "AnimationChannel.h"
#include "AffineTransform.h"
#include "PoseEvaluator.h"
#include "SwayEvaluator.h"

#include <glm/mat2x2.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace aerig
{
namespace
{
constexpr std::size_t kMaxCachedOffsets = 1'000'000; // 20 MB of offsets per clip.
constexpr double kTurn = 2.0 * std::numbers::pi;

using BoneIndices = std::unordered_map<BoneId, std::size_t>;

struct SpringPoint
{
    glm::dvec2 driver{0.0};
    glm::dvec2 offset{0.0};
    glm::dvec2 velocity{0.0};
};

struct BonePhysics
{
    const PhysicsConstraint* constraint = nullptr;
    std::size_t track = 0;
    SpringPoint origin;
    SpringPoint tip;
};

bool ValidConstraint(const PhysicsConstraint& settings)
{
    return std::isfinite(settings.inertia) && settings.inertia >= 0.0f && settings.inertia <= 1.0f &&
           std::isfinite(settings.strength) && settings.strength >= 0.0f &&
           std::isfinite(settings.damping) && settings.damping >= 0.0f &&
           std::isfinite(settings.mass) && settings.mass > 0.0f &&
           std::isfinite(settings.wind) && std::isfinite(settings.gravity) &&
           std::isfinite(settings.speedLimit) && settings.speedLimit >= 0.0f &&
           std::isfinite(settings.angleLimitRadians) && settings.angleLimitRadians >= 0.0f &&
           std::isfinite(settings.mix) && settings.mix >= 0.0f && settings.mix <= 1.0f;
}

bool ValidGlobals(const PhysicsGlobalSettings& g)
{
    return std::isfinite(g.inertia) && g.inertia >= 0.0f && g.inertia <= 1.0f &&
           std::isfinite(g.strength) && g.strength >= 0.0f &&
           std::isfinite(g.damping) && g.damping >= 0.0f &&
           std::isfinite(g.mass) && g.mass > 0.0f &&
           std::isfinite(g.wind) && std::isfinite(g.gravity) &&
           std::isfinite(g.mix) && g.mix >= 0.0f && g.mix <= 1.0f;
}

bool ValidatePhysicsTrack(const PhysicsAnimationTrack& track, double duration)
{
    if (!detail::ValidateAnimationChannel(track.inertia, duration) ||
        !detail::ValidateAnimationChannel(track.strength, duration) ||
        !detail::ValidateAnimationChannel(track.damping, duration) ||
        !detail::ValidateAnimationChannel(track.mass, duration) ||
        !detail::ValidateAnimationChannel(track.wind, duration) ||
        !detail::ValidateAnimationChannel(track.gravity, duration) ||
        !detail::ValidateAnimationChannel(track.mix, duration))
    {
        return false;
    }
    return std::ranges::all_of(track.resetTimesSeconds, [duration](double t) {
        return std::isfinite(t) && t >= 0.0 && t <= duration;
    });
}

float SampleParam(const AnimationChannel& channel, double time, float fallback, float minVal, float maxVal)
{
    if (channel.empty())
    {
        return std::clamp(fallback, minVal, maxVal);
    }
    const auto sampled = detail::SampleAnimationChannel(channel, time, fallback);
    if (!sampled || !std::isfinite(*sampled))
    {
        return std::clamp(fallback, minVal, maxVal);
    }
    return std::clamp(*sampled, minVal, maxVal);
}

PhysicsConstraint EvaluateEffectiveConstraint(const PhysicsConstraint& resolvedBase,
                                              const PhysicsAnimationTrack* boneTrack,
                                              const PhysicsAnimationTrack* globalTrack,
                                              double time)
{
    PhysicsConstraint out = resolvedBase;
    const auto pickChannel = [&](bool useGlobal, const AnimationChannel PhysicsAnimationTrack::*member) -> const AnimationChannel* {
        const PhysicsAnimationTrack* src = useGlobal ? globalTrack : boneTrack;
        return src ? &(src->*member) : nullptr;
    };
    const auto sampleField = [&](bool useGlobal, const AnimationChannel PhysicsAnimationTrack::*member,
                                 float& field, float minVal, float maxVal) {
        if (const auto* ch = pickChannel(useGlobal, member); ch && !ch->empty())
        {
            field = SampleParam(*ch, time, field, minVal, maxVal);
        }
    };
    constexpr float kLarge = 1e9f;
    sampleField(out.useGlobalInertia, &PhysicsAnimationTrack::inertia, out.inertia, 0.0f, 1.0f);
    sampleField(out.useGlobalStrength, &PhysicsAnimationTrack::strength, out.strength, 0.0f, kLarge);
    sampleField(out.useGlobalDamping, &PhysicsAnimationTrack::damping, out.damping, 0.0f, kLarge);
    sampleField(out.useGlobalMass, &PhysicsAnimationTrack::mass, out.mass, 0.01f, kLarge);
    sampleField(out.useGlobalWind, &PhysicsAnimationTrack::wind, out.wind, -kLarge, kLarge);
    sampleField(out.useGlobalGravity, &PhysicsAnimationTrack::gravity, out.gravity, -kLarge, kLarge);
    sampleField(out.useGlobalMix, &PhysicsAnimationTrack::mix, out.mix, 0.0f, 1.0f);
    return out;
}

bool HasResetInInterval(const PhysicsAnimationTrack* track, double prevTime, double currTime,
                        bool isInitial, bool loopWrap)
{
    if (!track)
    {
        return false;
    }
    for (const double r : track->resetTimesSeconds)
    {
        if (isInitial)
        {
            if (r == 0.0)
            {
                return true;
            }
        }
        else if ((prevTime < r && r <= currTime) || (loopWrap && r == 0.0))
        {
            return true;
        }
    }
    return false;
}

void StepPoint(SpringPoint& point, glm::dvec2 driver, double dt, const PhysicsConstraint& settings)
{
    if (dt > 0.0)
    {
        glm::dvec2 movement = driver - point.driver;
        const double distance = std::hypot(movement.x, movement.y);
        const double limit = dt * settings.speedLimit;
        if (distance > limit)
        {
            movement *= limit / distance;
        }
        point.offset -= movement * static_cast<double>(settings.inertia);

        // Implicit Euler uses the displacement and velocity at the end of
        // the step. Stiff springs remain stable even at a coarse sample rate.
        const glm::dvec2 force(settings.wind, settings.gravity);
        const double invMass = 1.0 / settings.mass;
        const double stiffness = settings.strength * invMass;
        point.velocity = (point.velocity + dt * (force * invMass - stiffness * point.offset)) /
                         (1.0 + dt * settings.damping + dt * dt * stiffness);
        point.offset += dt * point.velocity;
    }
    point.driver = driver;
}

void ApplyOffset(const PhysicsOffset& offset, Transform2D& pose)
{
    pose.translation.x += offset.translation.x;
    pose.translation.y += offset.translation.y;
    pose.rotationRadians += offset.rotationRadians;
    pose.scale.x *= std::clamp(1.0f + offset.scaleX, 0.05f, 4.0f);
    pose.shearRadians.x += offset.shearXRadians;
}

PhysicsOffset StepBone(BonePhysics& state, const PhysicsConstraint& settings,
                       const glm::dmat3& parent, const glm::dmat3& base,
                       const Transform2D& local, float boneLength, double dt)
{
    const glm::dvec2 origin(base[2]);
    const glm::dvec2 tipAxis = glm::dvec2(base[0]) * static_cast<double>(std::max(0.0f, boneLength));
    const glm::dvec2 tip = origin + tipAxis;
    StepPoint(state.origin, origin, dt, settings);
    StepPoint(state.tip, tip, dt, settings);

    const glm::dmat2 axes(parent);
    const double determinant = glm::determinant(axes);
    if (!std::isfinite(determinant) || determinant == 0.0)
    {
        return {};
    }
    const auto invParent = glm::inverse(axes);
    const glm::dvec2 translation = invParent * state.origin.offset;
    const glm::dvec2 appliedTranslation(settings.translateX ? translation.x : 0.0,
                                        settings.translateY ? translation.y : 0.0);
    const double mix = settings.mix;
    PhysicsOffset offset;
    offset.translation = {static_cast<float>(mix * appliedTranslation.x),
                          static_cast<float>(mix * appliedTranslation.y)};
    const glm::dvec2 baseAxis = invParent * tipAxis;
    const double length = std::hypot(baseAxis.x, baseAxis.y);
    if (length > 1e-7 && (settings.rotate || settings.scaleX || settings.shearX))
    {
        const glm::dvec2 displaced = baseAxis + invParent * state.tip.offset - appliedTranslation;
        const double limit = std::min<double>(settings.angleLimitRadians, std::numbers::pi);
        const double angle = std::remainder(std::atan2(displaced.y, displaced.x) -
                                            std::atan2(baseAxis.y, baseAxis.x), kTurn);
        const double bend = std::clamp(angle, -limit, limit) * mix;
        const double rotationWeight = settings.rotate && settings.shearX ? 0.5 : 1.0;
        offset.rotationRadians = settings.rotate ? static_cast<float>(bend * rotationWeight) : 0.0f;
        offset.shearXRadians = settings.shearX ? static_cast<float>(bend * rotationWeight) : 0.0f;
        if (settings.scaleX && local.scale.x != 0.0f)
        {
            const double relativeLength = glm::dot(displaced, baseAxis / length) / length;
            offset.scaleX = static_cast<float>((std::clamp(relativeLength, 0.05, 4.0) - 1.0) * mix);
        }
    }
    return offset;
}

bool BuildOrder(std::span<const Bone> bones, const BoneIndices& indices,
                std::vector<std::size_t>& parents, std::vector<std::size_t>& order)
{
    const auto root = bones.size();
    parents.assign(root, root);
    std::vector<std::vector<std::size_t>> children(root);
    for (std::size_t i = 0; i < root; ++i)
    {
        if (bones[i].parentId == kNoBone)
        {
            order.push_back(i);
        }
        else
        {
            const auto parent = indices.find(bones[i].parentId);
            if (parent == indices.end())
            {
                return false;
            }
            parents[i] = parent->second;
            children[parent->second].push_back(i);
        }
    }
    for (std::size_t i = 0; i < order.size(); ++i)
    {
        const auto& next = children[order[i]];
        order.insert(order.end(), next.begin(), next.end());
    }
    return order.size() == root;
}

PhysicsOffset LerpOffset(const PhysicsOffset& a, const PhysicsOffset& b, float t)
{
    return {{std::lerp(a.translation.x, b.translation.x, t), std::lerp(a.translation.y, b.translation.y, t)},
            std::lerp(a.rotationRadians, b.rotationRadians, t),
            std::lerp(a.scaleX, b.scaleX, t), std::lerp(a.shearXRadians, b.shearXRadians, t)};
}

bool CloseLoop(PhysicsCacheTrack& track, const PhysicsConstraint& settings, float maxMix)
{
    auto& samples = track.samples;
    const PhysicsOffset first = samples.front();
    const PhysicsOffset last = samples.back();
    const float effectiveMix = std::max(settings.mix, maxMix);
    const float bendLimit = std::min(settings.angleLimitRadians, std::numbers::pi_v<float>) *
                            effectiveMix * (settings.rotate && settings.shearX ? 0.5f : 1.0f);
    for (std::size_t index = 1; index + 1 < samples.size(); ++index)
    {
        const double u = static_cast<double>(index) / static_cast<double>(samples.size() - 1);
        const double blend = u * u * (3.0 - 2.0 * u);
        const auto correct = [blend](float value, float start, float end) {
            return static_cast<float>(value + (static_cast<double>(start) - end) * blend);
        };
        auto& sample = samples[index];
        sample.translation.x = correct(sample.translation.x, first.translation.x, last.translation.x);
        sample.translation.y = correct(sample.translation.y, first.translation.y, last.translation.y);
        if (!std::isfinite(sample.translation.x) || !std::isfinite(sample.translation.y))
        {
            return false;
        }
        sample.rotationRadians = std::clamp(
            correct(sample.rotationRadians, first.rotationRadians, last.rotationRadians), -bendLimit, bendLimit);
        sample.scaleX = std::clamp(correct(sample.scaleX, first.scaleX, last.scaleX), -0.95f, 3.0f);
        sample.shearXRadians = std::clamp(
            correct(sample.shearXRadians, first.shearXRadians, last.shearXRadians), -bendLimit, bendLimit);
    }
    samples.back() = first;
    return true;
}
std::optional<double> ComputeCacheProgress(const PhysicsClipCache& cache, double timeSeconds,
                                           AnimationPlayback playback)
{
    if (!std::isfinite(timeSeconds) || !std::isfinite(cache.durationSeconds) || cache.durationSeconds <= 0.0)
    {
        return std::nullopt;
    }
    double time = timeSeconds;
    if (playback == AnimationPlayback::Loop)
    {
        time = std::fmod(time, cache.durationSeconds);
        if (time < 0.0)
        {
            time += cache.durationSeconds;
        }
    }
    return std::clamp(time / cache.durationSeconds, 0.0, 1.0);
}

void ApplyCacheTrack(const PhysicsCacheTrack& track, double progress,
                     const BoneIndices& boneIndices, std::span<Transform2D> pose)
{
    const auto target = boneIndices.find(track.boneId);
    if (track.samples.size() < 2 || target == boneIndices.end())
    {
        return;
    }
    const auto last = track.samples.size() - 1;
    const double position = progress * static_cast<double>(last);
    const auto lower = static_cast<std::size_t>(position);
    const auto upper = std::min(lower + 1, last);
    const float blend = static_cast<float>(position - static_cast<double>(lower));
    ApplyOffset(LerpOffset(track.samples[lower], track.samples[upper], blend), pose[target->second]);
}
} // namespace

PhysicsConstraint ResolvePhysicsConstraint(
    const PhysicsConstraint& constraint, const PhysicsGlobalSettings& globals) noexcept
{
    PhysicsConstraint out = constraint;
    if (out.useGlobalInertia)
    {
        out.inertia = globals.inertia;
    }
    if (out.useGlobalStrength)
    {
        out.strength = globals.strength;
    }
    if (out.useGlobalDamping)
    {
        out.damping = globals.damping;
    }
    if (out.useGlobalMass)
    {
        out.mass = globals.mass;
    }
    if (out.useGlobalWind)
    {
        out.wind = globals.wind;
    }
    if (out.useGlobalGravity)
    {
        out.gravity = globals.gravity;
    }
    if (out.useGlobalMix)
    {
        out.mix = globals.mix;
    }
    return out;
}

struct BonePhysicsSimulation::State
{
    std::vector<Bone> bones;
    std::vector<PhysicsConstraint> constraints;
    std::vector<PhysicsConstraint> resolvedConstraints;
    PhysicsGlobalSettings globals;
    BoneIndices indices;
    std::vector<std::size_t> parents;
    std::vector<std::size_t> order;
    std::vector<BonePhysics> perBone;
    std::vector<std::size_t> targets;
    std::vector<glm::dmat3> world;
    std::vector<PhysicsOffset> offsets;
    bool primed = false;
};

BonePhysicsSimulation::BonePhysicsSimulation(std::unique_ptr<State> state) : state_(std::move(state)) {}
BonePhysicsSimulation::~BonePhysicsSimulation() = default;
BonePhysicsSimulation::BonePhysicsSimulation(BonePhysicsSimulation&&) noexcept = default;
BonePhysicsSimulation& BonePhysicsSimulation::operator=(BonePhysicsSimulation&&) noexcept = default;

std::optional<BonePhysicsSimulation> BonePhysicsSimulation::Create(
    std::span<const Bone> bones,
    std::span<const PhysicsConstraint> constraints,
    const PhysicsGlobalSettings& globals)
{
    if (bones.empty() || constraints.empty() || !ValidGlobals(globals))
    {
        return std::nullopt;
    }
    auto state = std::make_unique<State>();
    state->bones.assign(bones.begin(), bones.end());
    state->constraints.assign(constraints.begin(), constraints.end());
    state->globals = globals;
    state->resolvedConstraints.reserve(constraints.size());
    for (const auto& c : constraints)
    {
        state->resolvedConstraints.push_back(ResolvePhysicsConstraint(c, globals));
    }
    state->indices.reserve(bones.size());
    for (std::size_t i = 0; i < bones.size(); ++i)
    {
        if (bones[i].id == kNoBone || !state->indices.emplace(bones[i].id, i).second)
        {
            return std::nullopt;
        }
    }
    if (!BuildOrder(bones, state->indices, state->parents, state->order))
    {
        return std::nullopt;
    }
    state->perBone.resize(bones.size());
    for (std::size_t cIdx = 0; cIdx < state->resolvedConstraints.size(); ++cIdx)
    {
        const auto& constraint = state->resolvedConstraints[cIdx];
        if (!constraint.enabled)
        {
            continue;
        }
        const auto bone = state->indices.find(constraint.boneId);
        if (bone == state->indices.end() || state->perBone[bone->second].constraint ||
            !ValidConstraint(constraint) || !std::isfinite(bones[bone->second].length))
        {
            return std::nullopt;
        }
        auto& item = state->perBone[bone->second];
        item.constraint = &constraint;
        item.track = state->targets.size();
        state->targets.push_back(bone->second);
    }
    if (state->targets.empty())
    {
        return std::nullopt;
    }
    state->world.resize(bones.size());
    state->offsets.resize(state->targets.size());
    return BonePhysicsSimulation(std::move(state));
}

bool BonePhysicsSimulation::Matches(std::span<const Bone> bones,
                                    std::span<const PhysicsConstraint> constraints,
                                    const PhysicsGlobalSettings& globals) const
{
    return state_->globals == globals &&
           std::ranges::equal(bones, state_->bones) &&
           std::ranges::equal(constraints, state_->constraints);
}

bool BonePhysicsSimulation::Step(std::span<const Transform2D> driverPose, double dt)
{
    auto& state = *state_;
    if (driverPose.size() != state.bones.size() || !std::isfinite(dt) || dt < 0.0)
    {
        return false;
    }
    const double elapsed = state.primed ? dt : 0.0;
    for (const auto index : state.order)
    {
        const auto parentIndex = state.parents[index];
        const auto parent = parentIndex == state.bones.size() ? glm::dmat3(1.0) : state.world[parentIndex];
        auto local = driverPose[index];
        auto world = parent * detail::MakeLocalMatrix(local);
        auto& item = state.perBone[index];
        if (item.constraint)
        {
            const auto offset = StepBone(item, *item.constraint, parent, world, local, state.bones[index].length, elapsed);
            state.offsets[item.track] = offset;
            ApplyOffset(offset, local);
            world = parent * detail::MakeLocalMatrix(local);
        }
        if (!detail::IsFinite(world))
        {
            return false;
        }
        state.world[index] = world;
    }
    state.primed = true;
    return true;
}

void BonePhysicsSimulation::Apply(std::span<Transform2D> pose) const
{
    if (!state_->primed || pose.size() != state_->bones.size())
    {
        return;
    }
    for (std::size_t i = 0; i < state_->targets.size(); ++i)
    {
        ApplyOffset(state_->offsets[i], pose[state_->targets[i]]);
    }
}

void BonePhysicsSimulation::Reset()
{
    auto& state = *state_;
    for (auto& item : state.perBone)
    {
        item.origin = {};
        item.tip = {};
    }
    std::ranges::fill(state.offsets, PhysicsOffset{});
    state.primed = false;
}

std::optional<PhysicsClipCache> BakePhysicsClip(
    const RigDocument& doc, std::size_t clipIndex, PhysicsBakeSettings settings)
{
    if (settings.stop.stop_requested() || clipIndex >= doc.animations.size() || !std::in_range<std::uint32_t>(clipIndex) ||
        settings.stepsPerSecond == 0 || (settings.looping && settings.warmupCycles > 16) ||
        doc.physicsConstraints.empty() || !ValidGlobals(doc.physicsGlobals))
    {
        return std::nullopt;
    }
    const AnimationClip& clip = doc.animations[clipIndex];
    const double duration = clip.durationSeconds;
    const double requestedSteps = std::max(1.0, std::ceil(duration * settings.stepsPerSecond));
    if (!std::isfinite(duration) || duration <= 0.0 || requestedSteps >= kMaxCachedOffsets)
    {
        return std::nullopt;
    }
    const PhysicsAnimationTrack* globalTrack = nullptr;
    std::unordered_map<BoneId, const PhysicsAnimationTrack*> boneTracks;
    for (const auto& track : clip.physicsTracks)
    {
        if (!ValidatePhysicsTrack(track, duration))
        {
            return std::nullopt;
        }
        if (track.boneId == kNoBone)
        {
            globalTrack = &track;
        }
        else
        {
            boneTracks[track.boneId] = &track;
        }
    }

    const auto steps = static_cast<std::size_t>(requestedSteps);
    const auto sampler = AnimationSampler::Create(doc.bones, clip);
    auto simulation = BonePhysicsSimulation::Create(doc.bones, doc.physicsConstraints, doc.physicsGlobals);
    if (!sampler || !simulation)
    {
        return std::nullopt;
    }
    auto& state = *simulation->state_;
    if (state.targets.size() > kMaxCachedOffsets / (steps + 1))
    {
        return std::nullopt;
    }

    PhysicsClipCache cache{static_cast<std::uint32_t>(clipIndex), duration, settings.looping, {}};
    cache.tracks.reserve(state.targets.size());
    for (const auto bone : state.targets)
    {
        cache.tracks.push_back({doc.bones[bone].id, std::vector<PhysicsOffset>(steps + 1)});
    }
    std::vector<float> maxMixPerTrack(cache.tracks.size(), 0.0f);

    const auto constraintOrder = ResolveConstraintOrder(doc);
    std::unordered_map<std::uint32_t, const IkConstraint*> ikById;
    ikById.reserve(doc.ikConstraints.size());
    for (const auto& ik : doc.ikConstraints)
    {
        if (ik.id != 0)
        {
            ikById[ik.id] = &ik;
        }
    }

    const double dt = duration / static_cast<double>(steps);
    const auto warmup = settings.looping ? settings.warmupCycles : 0u;
    const auto computeWorldMatrices = [&](const std::vector<Transform2D>& pose) {
        for (const auto index : state.order)
        {
            const auto parentIndex = state.parents[index];
            const auto parent = parentIndex == state.bones.size() ? glm::dmat3(1.0) : state.world[parentIndex];
            state.world[index] = parent * detail::MakeLocalMatrix(pose[index]);
            if (!detail::IsFinite(state.world[index]))
            {
                return false;
            }
        }
        return true;
    };

    const auto evaluateStep = [&](double prevStepTime, double currStepTime, double sampleTime,
                                  double stepDuration, bool isInitial, bool recordMaxMix) {
        if (settings.stop.stop_requested())
        {
            return false;
        }
        auto pose = sampler->Sample(sampleTime);
        if (!pose)
        {
            return false;
        }
        ApplySwayConstraints(doc.bones, doc.swayConstraints, state.indices, sampleTime, duration, *pose);

        const double elapsed = state.primed ? stepDuration : 0.0;
        const bool loopWrap = settings.looping && !isInitial && currStepTime >= duration - 1e-12;
        const bool globalReset = HasResetInInterval(globalTrack, prevStepTime, currStepTime, isInitial, loopWrap);

        for (const auto& orderItem : constraintOrder)
        {
            if (orderItem.kind == ConstraintKind::Ik)
            {
                const auto ikIt = ikById.find(orderItem.targetId);
                if (ikIt != ikById.end())
                {
                    detail::ApplySingleIkConstraint(doc, *ikIt->second, state.indices, *pose);
                }
            }
            else if (orderItem.kind == ConstraintKind::Physics)
            {
                const auto boneIt = state.indices.find(orderItem.targetId);
                if (boneIt == state.indices.end())
                {
                    continue;
                }
                const std::size_t boneIdx = boneIt->second;
                auto& item = state.perBone[boneIdx];
                if (!item.constraint)
                {
                    continue;
                }
                if (!computeWorldMatrices(*pose))
                {
                    return false;
                }
                const auto parentIdx = state.parents[boneIdx];
                const auto parent = parentIdx == state.bones.size() ? glm::dmat3(1.0) : state.world[parentIdx];
                const auto& world = state.world[boneIdx];
                const auto trackIt = boneTracks.find(orderItem.targetId);
                const PhysicsAnimationTrack* boneTrack = trackIt != boneTracks.end() ? trackIt->second : nullptr;
                const bool resetNow = globalReset ||
                                      HasResetInInterval(boneTrack, prevStepTime, currStepTime, isInitial, loopWrap);
                if (resetNow)
                {
                    const glm::dvec2 origin(world[2]);
                    const glm::dvec2 tipAxis = glm::dvec2(world[0]) * static_cast<double>(std::max(0.0f, state.bones[boneIdx].length));
                    item.origin = {origin, {0.0, 0.0}, {0.0, 0.0}};
                    item.tip = {origin + tipAxis, {0.0, 0.0}, {0.0, 0.0}};
                    state.offsets[item.track] = {};
                }
                else
                {
                    const PhysicsConstraint effective =
                        EvaluateEffectiveConstraint(*item.constraint, boneTrack, globalTrack, sampleTime);
                    if (recordMaxMix)
                    {
                        maxMixPerTrack[item.track] = std::max(maxMixPerTrack[item.track], effective.mix);
                    }
                    const auto offset = StepBone(
                        item, effective, parent, world, (*pose)[boneIdx], state.bones[boneIdx].length, elapsed);
                    state.offsets[item.track] = offset;
                    ApplyOffset(offset, (*pose)[boneIdx]);
                }
            }
        }
        state.primed = true;
        return true;
    };

    if (!evaluateStep(0.0, 0.0, 0.0, 0.0, true, warmup == 0))
    {
        return std::nullopt;
    }
    const auto save = [&](std::size_t sample) {
        for (std::size_t i = 0; i < cache.tracks.size(); ++i)
        {
            cache.tracks[i].samples[sample] = state.offsets[i];
        }
    };
    for (std::uint32_t cycle = 0; cycle <= warmup; ++cycle)
    {
        const bool saveCycle = cycle == warmup;
        if (saveCycle)
        {
            save(0);
        }
        for (std::size_t step = 1; step <= steps; ++step)
        {
            const double prevTime = dt * static_cast<double>(step - 1);
            const double currTime = step == steps ? duration : dt * static_cast<double>(step);
            const double sampleTime = step == steps ? (settings.looping ? 0.0 : duration) : currTime;
            if (!evaluateStep(prevTime, currTime, sampleTime, dt, false, saveCycle))
            {
                return std::nullopt;
            }
            if (saveCycle)
            {
                save(step);
            }
        }
    }
    if (settings.looping)
    {
        for (std::size_t i = 0; i < cache.tracks.size(); ++i)
        {
            auto& track = cache.tracks[i];
            if (!CloseLoop(track, *state.perBone[state.indices.at(track.boneId)].constraint, maxMixPerTrack[i]))
            {
                return std::nullopt;
            }
        }
    }
    return cache;
}

const PhysicsClipCache* FindPhysicsCache(const RigDocument& doc, std::size_t clipIndex, AnimationPlayback playback)
{
    if (clipIndex >= doc.animations.size())
    {
        return nullptr;
    }
    const auto cache = std::ranges::find_if(doc.physicsCaches, [&](const auto& entry) {
        return entry && entry->clipIndex == clipIndex &&
               entry->durationSeconds == doc.animations[clipIndex].durationSeconds &&
               (playback == AnimationPlayback::Clamp || entry->looping);
    });
    if (cache == doc.physicsCaches.end())
    {
        return nullptr;
    }
    return cache->get();
}

void ApplyCachedPhysics(const PhysicsClipCache& cache, double timeSeconds, AnimationPlayback playback,
                        const BoneIndices& boneIndices, std::span<Transform2D> pose)
{
    const auto progress = ComputeCacheProgress(cache, timeSeconds, playback);
    if (!progress)
    {
        return;
    }
    for (const auto& track : cache.tracks)
    {
        ApplyCacheTrack(track, *progress, boneIndices, pose);
    }
}

void ApplyCachedPhysicsForBone(const PhysicsClipCache& cache, BoneId boneId, double timeSeconds,
                               AnimationPlayback playback, const BoneIndices& boneIndices,
                               std::span<Transform2D> pose)
{
    const auto progress = ComputeCacheProgress(cache, timeSeconds, playback);
    if (!progress)
    {
        return;
    }
    for (const auto& track : cache.tracks)
    {
        if (track.boneId == boneId)
        {
            ApplyCacheTrack(track, *progress, boneIndices, pose);
            break;
        }
    }
}
} // namespace aerig
