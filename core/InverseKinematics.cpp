#include "InverseKinematics.h"

#include "BoneTransforms.h"
#include "IkGeometry.h"

#include <glm/mat2x2.hpp>
#include <glm/matrix.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cmath>
#include <limits>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace aerig
{
namespace
{
using BoneIndices = std::unordered_map<BoneId, std::size_t>;

std::optional<std::vector<std::size_t>> FindChain(
    std::span<const Bone> bones, std::span<const BoneId> chain, const BoneIndices& indices)
{
    std::vector<std::size_t> chainIndices;
    chainIndices.reserve(chain.size());
    for (std::size_t index = 0; index < chain.size(); ++index)
    {
        const auto bone = indices.find(chain[index]);
        if (bone == indices.end() || (index > 0 && bones[bone->second].parentId != chain[index - 1]))
        {
            return std::nullopt;
        }
        chainIndices.push_back(bone->second);
    }
    return chainIndices;
}

glm::dmat2 Rotation(double angle)
{
    const double cosine = std::cos(angle);
    const double sine = std::sin(angle);
    return {{cosine, sine}, {-sine, cosine}};
}

glm::dmat2 LocalAxes(const Transform2D& transform)
{
    const auto x = Rotation(transform.shearRadians.x)[0] * std::copysign(1.0, transform.scale.x);
    const auto y = Rotation(transform.shearRadians.y)[1] * std::copysign(1.0, transform.scale.y);
    return {x, y};
}

struct LinkFrame
{
    glm::dmat2 axes;
    glm::dvec2 direction;
};

struct ChainGeometry
{
    std::vector<glm::dvec2> joints;
    std::vector<double> lengths;
    std::vector<LinkFrame> frames;
};

std::optional<ChainGeometry> MakeChainGeometry(
    std::span<const std::size_t> chain, std::span<const Transform2D> pose, double tipLength)
{
    ChainGeometry geometry;
    geometry.joints.reserve(chain.size() + 1);
    geometry.lengths.reserve(chain.size());
    geometry.frames.reserve(chain.size());
    geometry.joints.emplace_back(0.0);

    glm::dmat2 orientation(1.0);
    double scale = 1.0;
    double reach = 0.0;
    for (std::size_t index = 0; index < chain.size(); ++index)
    {
        const Transform2D& transform = pose[chain[index]];
        const bool isTip = index + 1 == chain.size();
        if (!isTip && (std::abs(transform.scale.x) != std::abs(transform.scale.y) ||
                       transform.shearRadians.x != transform.shearRadians.y))
        {
            return std::nullopt;
        }

        glm::dvec2 offset(tipLength, 0.0);
        if (!isTip)
        {
            const Vec2 translation = pose[chain[index + 1]].translation;
            offset = {translation.x, translation.y};
        }

        const double offsetLength = std::hypot(offset.x, offset.y);
        scale *= std::abs(static_cast<double>(transform.scale.x));
        const double length = scale * offsetLength;
        reach += length;
        if (!(length > 0.0) || !std::isfinite(reach))
        {
            return std::nullopt;
        }

        const glm::dmat2 axes = LocalAxes(transform);
        const glm::dvec2 direction = axes * (offset / offsetLength);
        const glm::dmat2 rotation = Rotation(transform.rotationRadians);
        geometry.joints.push_back(geometry.joints.back() + orientation * (rotation * direction) * length);
        geometry.lengths.push_back(length);
        geometry.frames.push_back({axes, direction});
        orientation = orientation * rotation * axes;
    }
    return geometry;
}

void ApplyChainRotations(std::span<const std::size_t> chain, const ChainGeometry& geometry,
                         std::span<const glm::dvec2> joints, std::span<Transform2D> pose)
{
    glm::dmat2 orientation(1.0);
    for (std::size_t index = 0; index < chain.size(); ++index)
    {
        const glm::dvec2 direction = glm::transpose(orientation) * (joints[index + 1] - joints[index]);
        const LinkFrame& frame = geometry.frames[index];
        const double angle = std::atan2(direction.y, direction.x) -
                             std::atan2(frame.direction.y, frame.direction.x);
        const float rotation = static_cast<float>(std::remainder(angle, 2.0 * std::numbers::pi));
        pose[chain[index]].rotationRadians = rotation;
        orientation = orientation * Rotation(rotation) * frame.axes;
    }
}
} // namespace

std::optional<IkResult> SolveIk(
    std::span<const Bone> bones, std::span<const BoneId> chain, Vec2 target,
    std::span<const Transform2D> localPose, const IkOptions& options)
{
    if (chain.size() < 2 || !std::isfinite(target.x) || !std::isfinite(target.y) ||
        !std::isfinite(options.tolerance) || options.tolerance <= 0.0 || options.maxIterations == 0)
    {
        return std::nullopt;
    }

    const auto world = SolveBoneWorldTransforms(bones, localPose);
    if (!world)
    {
        return std::nullopt;
    }

    BoneIndices indices;
    indices.reserve(bones.size());
    for (std::size_t index = 0; index < bones.size(); ++index)
    {
        indices.emplace(bones[index].id, index);
    }
    const auto chainIndices = FindChain(bones, chain, indices);
    if (!chainIndices)
    {
        return std::nullopt;
    }

    const std::size_t root = chainIndices->front();
    const std::size_t tip = chainIndices->back();
    const double tipLength = bones[tip].length;
    if (!std::isfinite(tipLength) || tipLength <= 0.0)
    {
        return std::nullopt;
    }

    const BoneId parentId = bones[root].parentId;
    const glm::dmat2 parent = parentId == kNoBone
        ? glm::dmat2(1.0)
        : glm::dmat2((*world)[indices.at(parentId)]);
    const double determinant = glm::determinant(parent);
    if (!std::isfinite(determinant) || determinant == 0.0)
    {
        return std::nullopt;
    }
    const glm::dvec2 documentTarget(target.x, target.y);
    const glm::dvec2 rootOrigin((*world)[root][2]);
    const glm::dvec2 parentSpaceTarget = glm::inverse(parent) * (documentTarget - rootOrigin);
    if (!std::isfinite(std::hypot(parentSpaceTarget.x, parentSpaceTarget.y)))
    {
        return std::nullopt;
    }

    IkResult result;
    result.localPose.reserve(bones.size());
    for (std::size_t index = 0; index < bones.size(); ++index)
    {
        result.localPose.push_back(localPose.empty() ? bones[index].bindTransform : localPose[index]);
    }
    auto geometry = MakeChainGeometry(*chainIndices, result.localPose, tipLength);
    if (!geometry)
    {
        return std::nullopt;
    }

    // The Frobenius norm bounds how much the ancestor can magnify a local error.
    const double ancestorScale = std::hypot(std::hypot(parent[0].x, parent[0].y),
                                           std::hypot(parent[1].x, parent[1].y));
    const auto joints = detail::SolveIkGeometry(
        std::move(geometry->joints), geometry->lengths, parentSpaceTarget,
        options.bend == IkBend::Positive, options.tolerance / ancestorScale, options.maxIterations);
    ApplyChainRotations(*chainIndices, *geometry, joints, result.localPose);

    const auto solvedWorld = SolveBoneWorldTransforms(bones, result.localPose);
    if (!solvedWorld)
    {
        return std::nullopt;
    }
    const glm::dvec2 end((*solvedWorld)[tip] * glm::dvec3(tipLength, 0.0, 1.0));
    constexpr double maxPosition = std::numeric_limits<float>::max();
    if (!(std::abs(end.x) <= maxPosition && std::abs(end.y) <= maxPosition))
    {
        return std::nullopt;
    }
    result.tip = {static_cast<float>(end.x), static_cast<float>(end.y)};
    result.error = std::hypot(end.x - documentTarget.x, end.y - documentTarget.y);
    result.reached = result.error <= options.tolerance;
    return result;
}
} // namespace aerig
