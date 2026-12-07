#pragma once

#include "PoseEvaluator.h"
#include "RigDocument.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace aerig
{
constexpr std::uint32_t kMinMeshWarpGridDim = 1;
constexpr std::uint32_t kMaxMeshWarpGridDim = 16;
constexpr std::uint32_t kMinMeshWarpQuality = 2;
constexpr std::uint32_t kMaxMeshWarpQuality = 16;

// Creates an undeformed rows x columns Bezier Mesh Warp grid with smooth 1/3 tangent handles.
[[nodiscard]] MeshWarpGrid CreateDefaultMeshWarpGrid(std::uint32_t rows = 3,
                                                     std::uint32_t columns = 3,
                                                     bool enabled = true,
                                                     std::uint32_t quality = 8);

[[nodiscard]] bool IsMeshWarpValid(const MeshWarpGrid& grid) noexcept;

// Evaluates a Bilinear Coons Patch over the cubic Bezier Mesh Warp grid for uv in [0, 1]^2.
[[nodiscard]] Vec2 EvaluateMeshWarpUv(const MeshWarpGrid& grid, Vec2 uv) noexcept;

// Evaluates a single cubic Bezier curve segment between two adjacent control points.
[[nodiscard]] Vec2 EvalCubicBezier2D(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t) noexcept;

// Samples the layer's MeshWarpGrid at timeSeconds, interpolating meshWarpKeys if present.
[[nodiscard]] MeshWarpGrid EvaluateLayerMeshWarpAtTime(const RigDocument& document,
                                                       const ImageLayer& layer,
                                                       std::optional<std::size_t> clipIndex,
                                                       double timeSeconds,
                                                       AnimationPlayback playback = AnimationPlayback::Clamp);

struct MeshWarpTriVert
{
    Vec2 canvasPos;
    Vec2 uv;
};

// Tessellates the MeshWarpGrid into canvas-space triangles (3 vertices per triangle).
// Shared by both OffscreenRenderer (AE final render) and EditorApp (viewport preview).
void BuildMeshWarpTriangles(const ImageLayer& layer,
                            const MeshWarpGrid& grid,
                            const EvaluatedLayerTransform& layerTf,
                            std::vector<MeshWarpTriVert>& outVerts);
} // namespace aerig
