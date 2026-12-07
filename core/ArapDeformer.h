#pragma once

#include "AnimationSampler.h"
#include "PhysicsSimulator.h"
#include "RigDocument.h"
#include "Skinning.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace aerig
{
// Pre-factorized 2D As-Rigid-As-Possible (ARAP) mesh deformer.
// Keeps Eigen headers isolated from public callers.
class ArapMeshDeformer
{
public:
    static std::optional<ArapMeshDeformer> Create(
        std::span<const Vec2> restPositions,
        std::span<const std::uint32_t> triangleIndices,
        std::span<const Pin> pins,
        std::span<const float> vertexStiffness = {});

    ~ArapMeshDeformer();
    ArapMeshDeformer(ArapMeshDeformer&&) noexcept;
    ArapMeshDeformer& operator=(ArapMeshDeformer&&) noexcept;
    ArapMeshDeformer(const ArapMeshDeformer&) = delete;
    ArapMeshDeformer& operator=(const ArapMeshDeformer&) = delete;

    // Solves deformed vertex positions for `posedPins` (matching the pins passed to Create).
    std::vector<Vec2> Solve(std::span<const Pin> posedPins, int iterations = 6) const;

private:
    struct State;
    explicit ArapMeshDeformer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

// Evaluates pin target positions, bend rotations, and scales at `timeSeconds`
// from `doc.animations[activeClipIndex].pinTracks`, optionally adding stateless
// pin sway and cached pin physics offsets.
std::vector<Pin> EvaluateMeshPinsAtTime(
    const RigDocument& doc,
    std::size_t meshIndex,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop,
    bool applySway = true,
    bool applyCachedPhysics = true);

std::optional<PinPhysicsClipCache> BakePinPhysicsClip(
    const RigDocument& doc,
    std::size_t clipIndex,
    PhysicsBakeSettings settings = {});

const PinPhysicsClipCache* FindPinPhysicsCache(
    const RigDocument& doc,
    std::size_t clipIndex,
    AnimationPlayback playback);

// Stateless helper that builds and solves ARAP over `basePositions`.
// Falls back to `basePositions` when no active Position/Bend pins exist or solving fails.
std::vector<Vec2> DeformMeshWithPins(
    const Mesh& mesh,
    std::span<const Vec2> basePositions,
    std::span<const Pin> pins,
    int iterations = 6);

// Unified mesh deformation pipeline honoring `mesh.deformationMode` with explicit `posedPins`.
std::vector<Vec2> DeformMesh(
    const Mesh& mesh,
    const SkinningPalette& palette,
    std::span<const Pin> posedPins,
    int arapIterations = 6);

// Unified mesh deformation pipeline using `mesh.pins`.
std::vector<Vec2> DeformMesh(
    const Mesh& mesh,
    const SkinningPalette& palette,
    int arapIterations = 6);

// Returns triangle indices [0 .. triCount - 1] sorted ascending by average
// `mesh.vertexOverlapDepth` (back-to-front painter's order).
std::vector<std::size_t> SortMeshTrianglesByOverlap(const Mesh& mesh);
} // namespace aerig
