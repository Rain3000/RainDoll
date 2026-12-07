#include "Skinning.h"

#include "AffineTransform.h"
#include "BoneTransforms.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/mat2x2.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cmath>
#include <limits>

namespace aerig
{
namespace
{
Vec2 SkinVertex(const Vertex& vertex, const SkinningPalette& palette)
{
    const glm::dvec3 position(vertex.position.x, vertex.position.y, 1.0);
    glm::dvec2 weightedPosition(0.0);
    double totalWeight = 0.0;

    for (const VertexWeight& influence : vertex.weights)
    {
        if (influence.boneId == kNoBone || !std::isfinite(influence.weight) || influence.weight <= 0.0f)
        {
            continue;
        }

        const auto transform = palette.find(influence.boneId);
        if (transform == palette.end())
        {
            continue;
        }

        const glm::dvec2 moved(transform->second * position);
        if (!std::isfinite(moved.x) || !std::isfinite(moved.y))
        {
            continue;
        }

        weightedPosition += moved * static_cast<double>(influence.weight);
        totalWeight += influence.weight;
    }

    if (totalWeight == 0.0)
    {
        return vertex.position;
    }

    const glm::dvec2 result = weightedPosition / totalWeight;
    constexpr double maxPosition = std::numeric_limits<float>::max();
    if (std::abs(result.x) <= maxPosition && std::abs(result.y) <= maxPosition)
    {
        return {static_cast<float>(result.x), static_cast<float>(result.y)};
    }
    return vertex.position;
}
} // namespace

std::optional<SkinningPalette> BuildSkinningPalette(
    std::span<const Bone> bones, std::span<const Transform2D> localPose)
{
    const auto bindWorld = SolveBoneWorldTransforms(bones);
    if (!bindWorld)
    {
        return std::nullopt;
    }

    std::optional<std::vector<glm::dmat3>> posedWorld;
    if (!localPose.empty())
    {
        posedWorld = SolveBoneWorldTransforms(bones, localPose);
        if (!posedWorld)
        {
            return std::nullopt;
        }
    }

    SkinningPalette palette;
    palette.reserve(bones.size());
    for (std::size_t index = 0; index < bones.size(); ++index)
    {
        const glm::dmat3& bind = (*bindWorld)[index];
        const double determinant = glm::determinant(glm::dmat2(bind));
        if (!std::isfinite(determinant) || determinant == 0.0)
        {
            continue;
        }

        const glm::dmat3 skin = posedWorld
            ? (*posedWorld)[index] * glm::affineInverse(bind)
            : glm::dmat3(1.0);
        if (detail::IsFinite(skin))
        {
            palette.emplace(bones[index].id, skin);
        }
    }
    return palette;
}

std::vector<Vec2> SkinMesh(const Mesh& mesh, const SkinningPalette& palette)
{
    std::vector<Vec2> positions;
    positions.reserve(mesh.vertices.size());
    if (mesh.deformationMode == DeformationMode::PinsOnly)
    {
        for (const Vertex& vertex : mesh.vertices)
        {
            positions.push_back(vertex.position);
        }
        return positions;
    }

    for (const Vertex& vertex : mesh.vertices)
    {
        positions.push_back(SkinVertex(vertex, palette));
    }
    return positions;
}
} // namespace aerig
