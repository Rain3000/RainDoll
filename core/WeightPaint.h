#pragma once

#include "RigDocument.h"

#include <span>
#include <vector>

namespace aerig
{
struct AutoWeightParams
{
    // Inverse-distance falloff exponent: weight ~ 1 / (dist + smoothRadius)^falloffPower.
    float falloffPower = 2.0f;
    // Softening radius in canvas pixels so weights blend smoothly across joints.
    float smoothRadius = 18.0f;
};

enum class WeightBrushMode
{
    Add = 0,
    Subtract = 1,
    Replace = 2,
    Smooth = 3,
};

struct WeightBrushParams
{
    WeightBrushMode mode = WeightBrushMode::Add;
    BoneId targetBoneId = kNoBone;
    Vec2 center{};
    float radius = 60.0f;
    float strength = 0.35f;    // [0, 1]
    float replaceValue = 1.0f; // [0, 1], used by Replace mode
    bool useSoftFalloff = true;
};

// Merges duplicate bone entries, drops zero/invalid entries, keeps top kMaxVertexWeights,
// and normalizes positive weights to sum to 1.0.
void NormalizeVertexWeights(Vertex& vertex) noexcept;

// Returns the weight of boneId on vertex (0 if not present).
float GetVertexBoneWeight(const Vertex& vertex, BoneId boneId) noexcept;

// Collects unique bone IDs with positive weight on any vertex in the mesh (sorted ascending).
std::vector<BoneId> CollectMeshBoundBones(const Mesh& mesh);

// Removes boneId from all vertices in mesh and re-normalizes remaining weights.
// Returns true if any vertex weight changed.
bool RemoveBoneFromMeshWeights(Mesh& mesh, BoneId boneId);

// Computes smooth automatic bone weights for every vertex in mesh using world-space
// distance to each bone segment. If boundBoneIds is empty, all bones in `bones` are used.
// Returns false if mesh has no vertices, no valid bones exist, or hierarchy is invalid.
bool ComputeAutoWeights(Mesh& mesh,
                        std::span<const Bone> bones,
                        std::span<const BoneId> boundBoneIds = {},
                        const AutoWeightParams& params = {});

// Applies one brush dab to mesh vertices within params.radius of params.center.
// Returns true if any vertex weight changed.
bool ApplyWeightBrush(Mesh& mesh, const WeightBrushParams& params);

// Smooths weights across the entire mesh by blending each vertex with its triangle neighbors.
// Returns true if any vertex weight changed.
bool SmoothAllMeshWeights(Mesh& mesh, float strength = 0.5f);
} // namespace aerig
