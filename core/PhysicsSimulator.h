#pragma once

#include "AnimationSampler.h"

#include <span>
#include <stop_token>
#include <unordered_map>

namespace aerig
{
struct PhysicsBakeSettings
{
    std::uint32_t stepsPerSecond = 60; // Maximum step is 1 / stepsPerSecond.
    bool looping = false;
    std::uint32_t warmupCycles = 3;
    std::stop_token stop;
};

PhysicsConstraint ResolvePhysicsConstraint(
    const PhysicsConstraint& constraint, const PhysicsGlobalSettings& globals) noexcept;

// Per-editor or per-bake solver state. Render threads only use the immutable cache.
class BonePhysicsSimulation
{
public:
    static std::optional<BonePhysicsSimulation> Create(
        std::span<const Bone> bones,
        std::span<const PhysicsConstraint> constraints,
        const PhysicsGlobalSettings& globals = {});
    ~BonePhysicsSimulation();
    BonePhysicsSimulation(BonePhysicsSimulation&&) noexcept;
    BonePhysicsSimulation& operator=(BonePhysicsSimulation&&) noexcept;

    bool Matches(std::span<const Bone> bones,
                 std::span<const PhysicsConstraint> constraints,
                 const PhysicsGlobalSettings& globals = {}) const;
    // The first call primes the driver. Further calls advance one fixed step.
    bool Step(std::span<const Transform2D> driverPose, double dt);
    void Apply(std::span<Transform2D> pose) const;
    void Reset();

private:
    struct State;
    explicit BonePhysicsSimulation(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;

    friend std::optional<PhysicsClipCache> BakePhysicsClip(
        const RigDocument& doc, std::size_t clipIndex, PhysicsBakeSettings settings);
};

// Precomputes one clip from the keyed animation, sway and IK. The returned
// corrections already include mix and are applied in local bone space.
std::optional<PhysicsClipCache> BakePhysicsClip(
    const RigDocument& doc, std::size_t clipIndex, PhysicsBakeSettings settings = {});

const PhysicsClipCache* FindPhysicsCache(
    const RigDocument& doc, std::size_t clipIndex, AnimationPlayback playback);

// Interpolates the immutable cache. This function never runs the simulation.
void ApplyCachedPhysics(const PhysicsClipCache& cache, double timeSeconds, AnimationPlayback playback,
                        const std::unordered_map<BoneId, std::size_t>& boneIndices, std::span<Transform2D> pose);

void ApplyCachedPhysicsForBone(const PhysicsClipCache& cache, BoneId boneId, double timeSeconds,
                               AnimationPlayback playback, const std::unordered_map<BoneId, std::size_t>& boneIndices,
                               std::span<Transform2D> pose);
} // namespace aerig
