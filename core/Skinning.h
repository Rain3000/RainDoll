#pragma once

#include "RigDocument.h"

#include <glm/mat3x3.hpp>

#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace aerig
{
using SkinningPalette = std::unordered_map<BoneId, glm::dmat3>;

// Local poses follow bone storage order. Pass an empty span to use the bind pose.
// Invalid hierarchies or poses return nullopt. Non-invertible bind transforms
// and non-finite skin transforms are omitted from the palette.
std::optional<SkinningPalette> BuildSkinningPalette(
    std::span<const Bone> bones, std::span<const Transform2D> localPose = {});

// Returns document-space positions in mesh vertex order. Weights from usable
// influences are normalized. Pins-only meshes and unweighted vertices retain
// their original positions for the next deformation stage.
std::vector<Vec2> SkinMesh(const Mesh& mesh, const SkinningPalette& palette);
} // namespace aerig
