#include "BoneTransforms.h"

#include "AffineTransform.h"

#include <glm/vec3.hpp>

#include <cmath>
#include <cstddef>
#include <unordered_map>

namespace aerig
{
namespace
{
enum class VisitState
{
    Unvisited,
    Visiting,
    Solved,
};

} // namespace

std::optional<std::vector<glm::dmat3>> SolveBoneWorldTransforms(
    std::span<const Bone> bones, std::span<const Transform2D> localPose)
{
    const bool useBindPose = localPose.empty();
    if (!useBindPose && localPose.size() != bones.size())
    {
        return std::nullopt;
    }

    std::unordered_map<BoneId, std::size_t> boneIndices;
    boneIndices.reserve(bones.size());
    for (std::size_t index = 0; index < bones.size(); ++index)
    {
        const BoneId id = bones[index].id;
        if (id == kNoBone || !boneIndices.emplace(id, index).second)
        {
            return std::nullopt;
        }
    }

    const std::size_t rootParent = bones.size();
    std::vector<std::size_t> parents(bones.size(), rootParent);
    for (std::size_t index = 0; index < bones.size(); ++index)
    {
        const BoneId parentId = bones[index].parentId;
        if (parentId == kNoBone)
        {
            continue;
        }
        const auto parent = boneIndices.find(parentId);
        if (parent == boneIndices.end())
        {
            return std::nullopt;
        }
        parents[index] = parent->second;
    }

    std::vector<glm::dmat3> world(bones.size());
    std::vector<VisitState> states(bones.size(), VisitState::Unvisited);
    std::vector<std::size_t> path;
    for (std::size_t index = 0; index < bones.size(); ++index)
    {
        std::size_t ancestor = index;
        while (ancestor != rootParent && states[ancestor] != VisitState::Solved)
        {
            if (states[ancestor] == VisitState::Visiting)
            {
                return std::nullopt;
            }
            states[ancestor] = VisitState::Visiting;
            path.push_back(ancestor);
            ancestor = parents[ancestor];
        }

        // The path runs from child toward root; solve in reverse to use each parent once.
        while (!path.empty())
        {
            const std::size_t current = path.back();
            path.pop_back();
            const Transform2D& transform = useBindPose ? bones[current].bindTransform : localPose[current];
            if (!detail::IsFinite(transform))
            {
                return std::nullopt;
            }

            const glm::dmat3 local = detail::MakeLocalMatrix(transform);
            const std::size_t parent = parents[current];
            if (parent == rootParent)
            {
                world[current] = local;
            }
            else
            {
                const glm::dmat3& pm = world[parent];
                const BoneTransformMode mode = bones[current].transformMode;
                if (mode == BoneTransformMode::Normal)
                {
                    world[current] = pm * local;
                }
                else
                {
                    const glm::dvec3 worldPos = pm * glm::dvec3(transform.translation.x, transform.translation.y, 1.0);
                    glm::dmat3 localNoTrans = local;
                    localNoTrans[2] = glm::dvec3(0.0, 0.0, 1.0);

                    glm::dmat3 inherited(1.0);
                    if (mode == BoneTransformMode::OnlyTranslation)
                    {
                        // Inherit translation only; rotation/scale/reflection come purely from local.
                    }
                    else if (mode == BoneTransformMode::NoRotationOrReflection)
                    {
                        const double sx = std::hypot(pm[0][0], pm[0][1]);
                        const double sy = std::hypot(pm[1][0], pm[1][1]);
                        inherited[0] = glm::dvec3(sx, 0.0, 0.0);
                        inherited[1] = glm::dvec3(0.0, sy, 0.0);
                    }
                    else
                    {
                        // NoScale or NoScaleOrReflection: inherit parent rotation, strip scale.
                        const double pa = pm[0][0];
                        const double pb = pm[1][0];
                        const double pc = pm[0][1];
                        const double pd = pm[1][1];
                        const double det = pa * pd - pb * pc;
                        const double angle = std::atan2(pc, pa);
                        const double c = std::cos(angle);
                        const double s = std::sin(angle);
                        const double reflectSign =
                            (mode == BoneTransformMode::NoScale && det < 0.0) ? -1.0 : 1.0;
                        inherited[0] = glm::dvec3(c, s, 0.0);
                        inherited[1] = glm::dvec3(-s * reflectSign, c * reflectSign, 0.0);
                    }

                    glm::dmat3 combined = inherited * localNoTrans;
                    combined[2] = glm::dvec3(worldPos.x, worldPos.y, 1.0);
                    world[current] = combined;
                }
            }
            if (!detail::IsFinite(world[current]))
            {
                return std::nullopt;
            }
            states[current] = VisitState::Solved;
        }
    }

    return world;
}

bool SolveBoneWorldTransformsFast(
    std::span<const Bone> bones,
    std::span<const Transform2D> localPose,
    const std::unordered_map<BoneId, std::size_t>& boneIndexById,
    std::vector<glm::dmat3>& outWorld)
{
    const bool useBindPose = localPose.empty();
    if (!useBindPose && localPose.size() != bones.size())
    {
        return false;
    }
    const std::size_t n = bones.size();
    outWorld.resize(n);

    auto computeOne = [&](std::size_t current, std::size_t parent) -> bool {
        const Transform2D& transform = useBindPose ? bones[current].bindTransform : localPose[current];
        if (!detail::IsFinite(transform))
        {
            return false;
        }
        const glm::dmat3 local = detail::MakeLocalMatrix(transform);
        if (parent >= n)
        {
            outWorld[current] = local;
        }
        else
        {
            const glm::dmat3& pm = outWorld[parent];
            const BoneTransformMode mode = bones[current].transformMode;
            if (mode == BoneTransformMode::Normal)
            {
                outWorld[current] = pm * local;
            }
            else
            {
                const glm::dvec3 worldPos = pm * glm::dvec3(transform.translation.x, transform.translation.y, 1.0);
                glm::dmat3 localNoTrans = local;
                localNoTrans[2] = glm::dvec3(0.0, 0.0, 1.0);
                glm::dmat3 inherited(1.0);
                if (mode == BoneTransformMode::NoRotationOrReflection)
                {
                    const double sx = std::hypot(pm[0][0], pm[0][1]);
                    const double sy = std::hypot(pm[1][0], pm[1][1]);
                    inherited[0] = glm::dvec3(sx, 0.0, 0.0);
                    inherited[1] = glm::dvec3(0.0, sy, 0.0);
                }
                else if (mode != BoneTransformMode::OnlyTranslation)
                {
                    const double pa = pm[0][0];
                    const double pb = pm[1][0];
                    const double pc = pm[0][1];
                    const double pd = pm[1][1];
                    const double det = pa * pd - pb * pc;
                    const double angle = std::atan2(pc, pa);
                    const double c = std::cos(angle);
                    const double s = std::sin(angle);
                    const double reflectSign =
                        (mode == BoneTransformMode::NoScale && det < 0.0) ? -1.0 : 1.0;
                    inherited[0] = glm::dvec3(c, s, 0.0);
                    inherited[1] = glm::dvec3(-s * reflectSign, c * reflectSign, 0.0);
                }
                glm::dmat3 combined = inherited * localNoTrans;
                combined[2] = glm::dvec3(worldPos.x, worldPos.y, 1.0);
                outWorld[current] = combined;
            }
        }
        return detail::IsFinite(outWorld[current]);
    };

    // Fast linear pass when bones are already topologically ordered (true for all Spine rigs).
    for (std::size_t i = 0; i < n; ++i)
    {
        const BoneId pid = bones[i].parentId;
        if (pid == kNoBone)
        {
            if (!computeOne(i, n)) return false;
            continue;
        }
        const auto pit = boneIndexById.find(pid);
        if (pit == boneIndexById.end()) return false;
        if (pit->second >= i)
        {
            // Non-topological fallback.
            if (auto w = SolveBoneWorldTransforms(bones, localPose))
            {
                outWorld = std::move(*w);
                return true;
            }
            return false;
        }
        if (!computeOne(i, pit->second)) return false;
    }
    return true;
}
} // namespace aerig
