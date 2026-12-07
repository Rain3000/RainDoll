#include <doctest.h>

#include "BoneTransforms.h"
#include "Skinning.h"

#include <glm/vec3.hpp>

#include <array>
#include <limits>
#include <numbers>
#include <span>

using namespace aerig;

namespace
{
constexpr float kQuarterTurn = std::numbers::pi_v<float> / 2.0f;
constexpr float kThirtyDegrees = std::numbers::pi_v<float> / 6.0f;

Bone MakeBone(BoneId id, BoneId parentId = kNoBone, Transform2D bindTransform = {})
{
    Bone bone;
    bone.id = id;
    bone.parentId = parentId;
    bone.bindTransform = bindTransform;
    return bone;
}

void CheckPoint(double x, double y, double expectedX, double expectedY)
{
    CHECK(x == doctest::Approx(expectedX).epsilon(1e-6));
    CHECK(y == doctest::Approx(expectedY).epsilon(1e-6));
}
} // namespace

TEST_CASE("World transforms follow parent IDs regardless of bone storage order")
{
    const std::array bones{
        MakeBone(3, 2, {{-4.0f, 1.0f}}),
        MakeBone(2, 1, {{1.0f, 2.0f}, -kQuarterTurn, {1.0f, 2.0f}}),
        MakeBone(1, kNoBone, {{10.0f, -2.0f}, kQuarterTurn, {2.0f, 3.0f}}),
        MakeBone(9, kNoBone, {{20.0f, 30.0f}}),
    };

    const auto world = SolveBoneWorldTransforms(bones);
    REQUIRE(world.has_value());
    REQUIRE(world->size() == bones.size());

    const glm::dvec3 origin{0.0, 0.0, 1.0};
    const auto rootOrigin = (*world)[2] * origin;
    const auto middleOrigin = (*world)[1] * origin;
    const auto leafOrigin = (*world)[0] * origin;
    const auto leafPoint = (*world)[0] * glm::dvec3{2.0, -1.0, 1.0};
    const auto otherRootOrigin = (*world)[3] * origin;

    CheckPoint(rootOrigin.x, rootOrigin.y, 10.0, -2.0);
    CheckPoint(middleOrigin.x, middleOrigin.y, 4.0, 0.0);
    CheckPoint(leafOrigin.x, leafOrigin.y, -8.0, 4.0);
    CheckPoint(leafPoint.x, leafPoint.y, -2.0, 0.0);
    CheckPoint(otherRootOrigin.x, otherRootOrigin.y, 20.0, 30.0);
    CHECK(leafPoint.z == 1.0);
}

TEST_CASE("An empty rig has an empty pose and leaves mesh positions alone")
{
    const auto world = SolveBoneWorldTransforms({});
    REQUIRE(world.has_value());
    CHECK(world->empty());

    const auto palette = BuildSkinningPalette({});
    REQUIRE(palette.has_value());
    CHECK(palette->empty());
    Mesh mesh;
    mesh.vertices.emplace_back().position = {2.0f, 5.0f};
    const auto positions = SkinMesh(mesh, *palette);
    REQUIRE(positions.size() == 1);
    CheckPoint(positions[0].x, positions[0].y, 2.0, 5.0);
}

TEST_CASE("Angular shear and negative scale affect each local axis")
{
    const std::array bones{
        MakeBone(1, kNoBone, {{}, kQuarterTurn, {-2.0f, 3.0f}, {kThirtyDegrees, -kThirtyDegrees}}),
    };
    const auto world = SolveBoneWorldTransforms(bones);
    REQUIRE(world.has_value());

    const auto xAxis = (*world)[0] * glm::dvec3{1.0, 0.0, 0.0};
    const auto yAxis = (*world)[0] * glm::dvec3{0.0, 1.0, 0.0};
    CheckPoint(xAxis.x, xAxis.y, 1.0, -std::numbers::sqrt3);
    CheckPoint(yAxis.x, yAxis.y, -1.5 * std::numbers::sqrt3, 1.5);
}

TEST_CASE("World solving rejects malformed hierarchies and invalid local poses")
{
    std::array bones{MakeBone(1), MakeBone(2, 1)};
    std::span<const Transform2D> localPose;
    const std::array<Transform2D, 1> partialPose{};

    SUBCASE("Reserved ID")
    {
        bones[0].id = kNoBone;
    }
    SUBCASE("Duplicate ID")
    {
        bones[1].id = bones[0].id;
    }
    SUBCASE("Missing parent")
    {
        bones[1].parentId = 3;
    }
    SUBCASE("Self-parent")
    {
        bones[1].parentId = bones[1].id;
    }
    SUBCASE("Cycle through multiple bones")
    {
        bones[0].parentId = bones[1].id;
    }
    SUBCASE("Partial local pose")
    {
        localPose = partialPose;
    }
    SUBCASE("Nonfinite transform")
    {
        bones[0].bindTransform.translation.x = std::numeric_limits<float>::infinity();
    }

    CHECK_FALSE(SolveBoneWorldTransforms(bones, localPose).has_value());
    CHECK_FALSE(BuildSkinningPalette(bones, localPose).has_value());
}

TEST_CASE("Skinning applies the posed world and inverse bind transforms before blending")
{
    const std::array bones{
        MakeBone(2, 1, {{0.0f, 2.0f}}),
        MakeBone(1, kNoBone, {{10.0f, 0.0f}}),
    };
    const std::array<Transform2D, 2> localPose{{
        {{0.0f, 4.0f}},
        {{20.0f, 0.0f}, kQuarterTurn},
    }};

    Mesh mesh;
    auto& vertex = mesh.vertices.emplace_back();
    vertex.position = {12.0f, 3.0f};
    vertex.weights = {{{1, 0.125f}, {2, 0.375f}}};

    const auto bindPalette = BuildSkinningPalette(bones);
    REQUIRE(bindPalette.has_value());
    const auto bindPositions = SkinMesh(mesh, *bindPalette);
    REQUIRE(bindPositions.size() == 1);
    CheckPoint(bindPositions[0].x, bindPositions[0].y, 12.0, 3.0);

    const auto posedPalette = BuildSkinningPalette(bones, localPose);
    REQUIRE(posedPalette.has_value());
    const auto posedPositions = SkinMesh(mesh, *posedPalette);
    REQUIRE(posedPositions.size() == 1);
    // The root influence maps the vertex to (17, 2), the child to (15, 2).
    CheckPoint(posedPositions[0].x, posedPositions[0].y, 15.5, 2.0);

    mesh.deformationMode = DeformationMode::BonesThenPins;
    const auto combinedPositions = SkinMesh(mesh, *posedPalette);
    REQUIRE(combinedPositions.size() == 1);
    CheckPoint(combinedPositions[0].x, combinedPositions[0].y, 15.5, 2.0);

    mesh.deformationMode = DeformationMode::PinsOnly;
    const auto pinsOnlyPositions = SkinMesh(mesh, *posedPalette);
    REQUIRE(pinsOnlyPositions.size() == 1);
    CheckPoint(pinsOnlyPositions[0].x, pinsOnlyPositions[0].y, 12.0, 3.0);
}

TEST_CASE("Skinning sums all four vertex influences")
{
    const std::array bones{MakeBone(1), MakeBone(2), MakeBone(3), MakeBone(4)};
    const std::array<Transform2D, 4> localPose{{
        {{8.0f, 0.0f}},
        {{0.0f, 4.0f}},
        {{-4.0f, 0.0f}},
        {{0.0f, -8.0f}},
    }};
    const auto palette = BuildSkinningPalette(bones, localPose);
    REQUIRE(palette.has_value());

    Mesh mesh;
    auto& vertex = mesh.vertices.emplace_back();
    vertex.position = {2.0f, 5.0f};
    vertex.weights = {{{1, 0.125f}, {2, 0.125f}, {3, 0.25f}, {4, 0.5f}}};

    const auto positions = SkinMesh(mesh, *palette);
    REQUIRE(positions.size() == 1);
    CheckPoint(positions[0].x, positions[0].y, 2.0, 1.5);
}

TEST_CASE("Missing or singular binds and invalid weights do not move unweighted vertices")
{
    Transform2D singularBind;
    singularBind.scale.x = 0.0f;
    const std::array bones{MakeBone(1), MakeBone(2, kNoBone, singularBind)};
    const std::array<Transform2D, 2> localPose{{{{8.0f, 0.0f}}, {}}};
    const auto palette = BuildSkinningPalette(bones, localPose);
    REQUIRE(palette.has_value());
    CHECK(palette->contains(1));
    CHECK_FALSE(palette->contains(2));

    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float infinity = std::numeric_limits<float>::infinity();
    Mesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = {3.0f, 7.0f};
    mesh.vertices[0].weights = {{{1, 0.25f}, {2, 0.5f}, {99, 0.75f}, {1, infinity}}};
    mesh.vertices[1].position = {4.0f, -2.0f};
    mesh.vertices[1].weights = {{{1, nan}, {1, -1.0f}, {1, 0.0f}, {kNoBone, 1.0f}}};
    mesh.vertices[2].position = {-3.0f, 1.0f};

    const auto positions = SkinMesh(mesh, *palette);
    REQUIRE(positions.size() == mesh.vertices.size());
    CheckPoint(positions[0].x, positions[0].y, 11.0, 7.0);
    CheckPoint(positions[1].x, positions[1].y, 4.0, -2.0);
    CheckPoint(positions[2].x, positions[2].y, -3.0, 1.0);
}
