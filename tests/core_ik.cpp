#include <doctest.h>

#include "BoneTransforms.h"
#include "InverseKinematics.h"

#include <glm/vec3.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <span>

using namespace aerig;

namespace
{
Bone MakeBone(BoneId id, BoneId parentId = kNoBone, Vec2 translation = {}, float length = 1.0f)
{
    Bone bone;
    bone.id = id;
    bone.parentId = parentId;
    bone.bindTransform.translation = translation;
    bone.length = length;
    return bone;
}

void CheckPoint(double x, double y, double expectedX, double expectedY)
{
    CHECK(x == doctest::Approx(expectedX).epsilon(1e-6));
    CHECK(y == doctest::Approx(expectedY).epsilon(1e-6));
}

glm::dvec3 CheckForwardTip(std::span<const Bone> bones, const IkResult& result,
                          std::size_t lastBone, Vec2 target)
{
    const auto world = SolveBoneWorldTransforms(bones, result.localPose);
    REQUIRE(world.has_value());
    const glm::dvec3 tip = (*world)[lastBone] * glm::dvec3{bones[lastBone].length, 0.0, 1.0};
    CheckPoint(result.tip.x, result.tip.y, tip.x, tip.y);
    CHECK(result.error == doctest::Approx(std::hypot(tip.x - target.x, tip.y - target.y)).epsilon(1e-6));
    return tip;
}

void CheckTranslationScaleAndShear(const Transform2D& original, const Transform2D& solved)
{
    CHECK(solved.translation.x == original.translation.x);
    CHECK(solved.translation.y == original.translation.y);
    CHECK(solved.scale.x == original.scale.x);
    CHECK(solved.scale.y == original.scale.y);
    CHECK(solved.shearRadians.x == original.shearRadians.x);
    CHECK(solved.shearRadians.y == original.shearRadians.y);
}
} // namespace

TEST_CASE("Two-bone IK bends the elbow to either side of the target axis")
{
    const std::array bones{MakeBone(2, 1, {2.0f, 0.0f}, 2.0f), MakeBone(1)};
    constexpr std::array<BoneId, 2> chain{1, 2};
    constexpr Vec2 target{2.0f, 2.0f};
    IkOptions options;
    Vec2 expectedElbow{2.0f, 0.0f};

    SUBCASE("Positive bend")
    {
        options.bend = IkBend::Positive;
    }
    SUBCASE("Negative bend")
    {
        options.bend = IkBend::Negative;
        expectedElbow = {0.0f, 2.0f};
    }

    const auto result = SolveIk(bones, chain, target, {}, options);
    REQUIRE(result.has_value());
    CHECK(result->reached);
    const auto tip = CheckForwardTip(bones, *result, 0, target);
    CheckPoint(tip.x, tip.y, 2.0, 2.0);

    const auto world = SolveBoneWorldTransforms(bones, result->localPose);
    REQUIRE(world.has_value());
    const glm::dvec3 elbow = (*world)[0] * glm::dvec3{0.0, 0.0, 1.0};
    CheckPoint(elbow.x, elbow.y, expectedElbow.x, expectedElbow.y);
}

TEST_CASE("Two-bone IK clamps to the minimum and maximum reach")
{
    const std::array bones{MakeBone(1), MakeBone(2, 1, {3.0f, 0.0f})};
    constexpr std::array<BoneId, 2> chain{1, 2};
    Vec2 target{};
    Vec2 expectedTip{};
    double expectedError = 0.0;

    SUBCASE("Beyond maximum reach")
    {
        target = {-10.0f, 0.0f};
        expectedTip = {-4.0f, 0.0f};
        expectedError = 6.0;
    }
    SUBCASE("Inside minimum reach")
    {
        target = {0.5f, 0.0f};
        expectedTip = {2.0f, 0.0f};
        expectedError = 1.5;
    }

    const auto result = SolveIk(bones, chain, target);
    REQUIRE(result.has_value());
    CHECK_FALSE(result->reached);
    CHECK(result->error == doctest::Approx(expectedError));
    const auto tip = CheckForwardTip(bones, *result, 1, target);
    CheckPoint(tip.x, tip.y, expectedTip.x, expectedTip.y);
}

TEST_CASE("A two-bone target at the root produces a finite and repeatable result")
{
    auto bones = std::array{MakeBone(1), MakeBone(2, 1, {2.0f, 0.0f}, 2.0f)};
    constexpr std::array<BoneId, 2> chain{1, 2};
    double expectedDistance = 0.0;

    SUBCASE("Equal lengths fold to the root")
    {
        expectedDistance = 0.0;
    }
    SUBCASE("Unequal lengths fold to the minimum radius")
    {
        bones[1].length = 1.0f;
        expectedDistance = 1.0;
    }

    const auto result = SolveIk(bones, chain, {});
    const auto repeated = SolveIk(bones, chain, {});
    REQUIRE(result.has_value());
    REQUIRE(repeated.has_value());
    CHECK(result->reached == (expectedDistance == 0.0));
    const auto tip = CheckForwardTip(bones, *result, 1, {});
    CHECK(std::hypot(tip.x, tip.y) == doctest::Approx(expectedDistance).epsilon(1e-6));
    CHECK(result->localPose[0].rotationRadians == repeated->localPose[0].rotationRadians);
    CHECK(result->localPose[1].rotationRadians == repeated->localPose[1].rotationRadians);
}

TEST_CASE("Multi-bone IK can bend an initially straight chain toward an inward target")
{
    const std::array bones{
        MakeBone(1),
        MakeBone(2, 1, {1.0f, 0.0f}),
        MakeBone(3, 2, {1.0f, 0.0f}),
        MakeBone(4, 3, {1.0f, 0.0f}),
    };
    constexpr std::array<BoneId, 4> chain{1, 2, 3, 4};
    Vec2 target;
    SUBCASE("Target strictly inside the chain")
    {
        target = {1.25f, 0.0f};
    }
    SUBCASE("Target at the root")
    {
        target = {};
    }

    const auto result = SolveIk(bones, chain, target);
    REQUIRE(result.has_value());
    CHECK(result->reached);
    const auto tip = CheckForwardTip(bones, *result, 3, target);
    CHECK(std::hypot(tip.x - target.x, tip.y - target.y) <= IkOptions{}.tolerance);
}

TEST_CASE("A dominant middle segment sets the minimum reach of a multi-bone chain")
{
    const std::array bones{
        MakeBone(1),
        MakeBone(2, 1, {1.0f, 0.0f}),
        MakeBone(3, 2, {4.0f, 0.0f}),
    };
    constexpr std::array<BoneId, 3> chain{1, 2, 3};
    constexpr Vec2 target{0.75f, 0.0f};
    const auto result = SolveIk(bones, chain, target);
    REQUIRE(result.has_value());
    CHECK_FALSE(result->reached);
    CHECK(result->error == doctest::Approx(1.25));
    const auto tip = CheckForwardTip(bones, *result, 2, target);
    CheckPoint(tip.x, tip.y, 2.0, 0.0);
}

TEST_CASE("IK solves in an affine parent's space and changes only chain rotations")
{
    const std::array bones{
        MakeBone(2, 1, {0.0f, 2.0f}, 2.0f),
        MakeBone(9),
        MakeBone(1, 8, {1.0f, 2.0f}, 17.0f),
        MakeBone(8),
    };
    // The authored child is offset along its parent's +Y axis.
    const std::array<Transform2D, 4> pose{{
        {{0.0f, 2.0f}, 0.3f},
        {{100.0f, -10.0f}, 0.7f, {4.0f, 2.0f}},
        {{1.0f, 2.0f}, 0.42f, {-1.0f, 1.0f}, {0.2f, 0.2f}},
        {{7.0f, -4.0f}, std::numbers::pi_v<float> / 2.0f, {2.0f, 3.0f}},
    }};
    constexpr std::array<BoneId, 2> chain{1, 2};
    constexpr Vec2 target{-5.0f, 2.0f};

    const auto result = SolveIk(bones, chain, target, pose);
    REQUIRE(result.has_value());
    REQUIRE(result->localPose.size() == pose.size());
    CHECK(result->reached);
    const auto tip = CheckForwardTip(bones, *result, 0, target);
    CheckPoint(tip.x, tip.y, target.x, target.y);

    for (std::size_t index = 0; index < pose.size(); ++index)
    {
        CheckTranslationScaleAndShear(pose[index], result->localPose[index]);
    }
    CHECK(result->localPose[1].rotationRadians == pose[1].rotationRadians);
    CHECK(result->localPose[3].rotationRadians == pose[3].rotationRadians);
}

TEST_CASE("IK rejects invalid chains and inputs")
{
    std::array bones{MakeBone(8), MakeBone(1, 8), MakeBone(2, 1, {1.0f, 0.0f})};
    std::array<BoneId, 2> ids{1, 2};
    std::span<const BoneId> chain = ids;
    std::span<const Transform2D> pose;
    const std::array<Transform2D, 1> partialPose{};
    Vec2 target{1.0f, 1.0f};
    IkOptions options;

    SUBCASE("Too few bones")
    {
        chain = chain.first(1);
    }
    SUBCASE("Unknown bone ID")
    {
        ids[1] = 10;
    }
    SUBCASE("Repeated bone ID")
    {
        ids[1] = ids[0];
    }
    SUBCASE("Noncontiguous bones")
    {
        ids[0] = 8;
    }
    SUBCASE("Wrong pose size")
    {
        pose = partialPose;
    }
    SUBCASE("Nonfinite target")
    {
        target.x = std::numeric_limits<float>::infinity();
    }
    SUBCASE("Nonfinite pose")
    {
        bones[1].bindTransform.rotationRadians = std::numeric_limits<float>::quiet_NaN();
    }
    SUBCASE("Singular ancestor")
    {
        bones[0].bindTransform.scale.x = 0.0f;
    }
    SUBCASE("Anisotropic scale inside the chain")
    {
        bones[1].bindTransform.scale.x = 2.0f;
    }
    SUBCASE("Nonuniform shear inside the chain")
    {
        bones[1].bindTransform.shearRadians.x = 0.1f;
    }
    SUBCASE("Collapsed intermediate segment")
    {
        bones[2].bindTransform.translation = {};
    }
    SUBCASE("Collapsed terminal segment")
    {
        bones[2].length = 0.0f;
    }
    SUBCASE("Invalid tolerance")
    {
        options.tolerance = 0.0;
    }
    SUBCASE("No iterations allowed")
    {
        options.maxIterations = 0;
    }

    CHECK_FALSE(SolveIk(bones, chain, target, pose, options).has_value());
}
