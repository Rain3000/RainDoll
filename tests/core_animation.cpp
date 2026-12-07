#include <doctest.h>

#include "AnimationSampler.h"
#include "BoneTransforms.h"

#include <glm/vec3.hpp>

#include <array>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

using namespace aerig;

namespace
{
Bone MakeAnimationBone(BoneId id, BoneId parentId = kNoBone)
{
    Bone bone;
    bone.id = id;
    bone.parentId = parentId;
    return bone;
}

BoneAnimationTrack MakeAnimationTrack(BoneId boneId)
{
    BoneAnimationTrack track;
    track.boneId = boneId;
    return track;
}

std::vector<Transform2D> SamplePose(const AnimationSampler& sampler, double timeSeconds,
                                   AnimationPlayback playback = AnimationPlayback::Clamp)
{
    auto pose = sampler.Sample(timeSeconds, playback);
    REQUIRE(pose.has_value());
    return std::move(*pose);
}
} // namespace

TEST_CASE("Animation channels sample independently and inherit unkeyed bind values")
{
    std::array bones{MakeAnimationBone(7), MakeAnimationBone(2)};
    bones[0].bindTransform = {{9.0f, -5.0f}, -0.5f, {3.0f, -4.0f}, {0.3f, -0.2f}};
    bones[1].bindTransform.translation = {100.0f, 200.0f};

    auto track = MakeAnimationTrack(7);
    track.translation.x = {{1.0, 2.0f}, {3.0, 6.0f}};
    track.rotationRadians = {{0.0, 0.0f}, {4.0, 4.0f * std::numbers::pi_v<float>}};
    track.scale.y = {{0.0, -2.0f}, {2.0, -6.0f}};
    track.shearRadians.y = {{2.0, 0.5f}};

    const auto sampler = AnimationSampler::Create(bones, {"Walk", 4.0, {track}});
    REQUIRE(sampler.has_value());

    const auto after = SamplePose(*sampler, 3.25);
    const auto before = SamplePose(*sampler, 0.25);
    const auto between = SamplePose(*sampler, 2.0);
    REQUIRE(between.size() == 2);
    CHECK(after[0].translation.x == 6.0f);
    CHECK(before[0].translation.x == 2.0f);
    CHECK(between[0].translation.x == 4.0f);
    CHECK(between[0].translation.y == -5.0f);
    CHECK(between[0].rotationRadians == doctest::Approx(2.0 * std::numbers::pi));
    CHECK(between[0].scale.x == 3.0f);
    CHECK(between[0].scale.y == -6.0f);
    CHECK(before[0].scale.y == -2.5f);
    CHECK(between[0].shearRadians.x == 0.3f);
    CHECK(before[0].shearRadians.y == 0.5f);
    CHECK(between[1].translation.x == 100.0f);
    CHECK(between[1].translation.y == 200.0f);
    CHECK(SamplePose(*sampler, 0.25)[0].rotationRadians == before[0].rotationRadians);
}

TEST_CASE("Hold and cubic Bezier curves are selected by each outgoing key")
{
    AnimationCurve hold;
    hold.interpolation = AnimationInterpolation::Hold;
    const AnimationCurve ease{AnimationInterpolation::CubicBezier, 0.0f, 1.0f, 0.0f, 1.0f};
    const AnimationCurve easeTail{AnimationInterpolation::CubicBezier, 1.0f, 0.0f, 1.0f, 0.0f};
    const AnimationCurve overshoot{AnimationInterpolation::CubicBezier, 0.0f, 2.0f, 0.0f, 2.0f};
    auto track = MakeAnimationTrack(1);
    track.translation.x = {{0.0, 2.0f, hold}, {1.0, 4.0f, ease}, {3.0, 12.0f}};
    track.translation.y = {{1.0, 1.0f, overshoot}, {3.0, 3.0f}};
    track.shearRadians.x = {{1.0, 2.0f, easeTail}, {3.0, 10.0f}};
    const std::array bones{MakeAnimationBone(1)};
    const auto sampler = AnimationSampler::Create(bones, {"Curves", 3.0, {track}});
    REQUIRE(sampler.has_value());

    CHECK(SamplePose(*sampler, 0.999)[0].translation.x == 2.0f);
    CHECK(SamplePose(*sampler, 1.0)[0].translation.x == 4.0f);
    const auto middle = SamplePose(*sampler, 1.25);
    // t = 1/2 on the Bezier curve produces x = 1/8 of the two-second segment.
    CHECK(middle[0].translation.x == doctest::Approx(11.0));
    CHECK(middle[0].translation.y == doctest::Approx(4.25));
    // Reversing the x control points maps the same t = 1/2 to x = 7/8.
    CHECK(SamplePose(*sampler, 2.75)[0].shearRadians.x == doctest::Approx(3.0));
    CHECK(SamplePose(*sampler, 3.0)[0].translation.x == 12.0f);
}

TEST_CASE("Animation time clamps or wraps independently of sampling history")
{
    auto track = MakeAnimationTrack(1);
    track.translation.x = {{0.0, 0.0f}, {2.0, 10.0f}};
    const std::array bones{MakeAnimationBone(1)};
    const auto sampler = AnimationSampler::Create(bones, {"Playback", 2.0, {track}});
    REQUIRE(sampler.has_value());

    const auto xAt = [&sampler](double time, AnimationPlayback playback = AnimationPlayback::Clamp) {
        return SamplePose(*sampler, time, playback)[0].translation.x;
    };
    CHECK(xAt(2.25) == 10.0f);
    CHECK(xAt(-0.5) == 0.0f);
    CHECK(xAt(-0.5, AnimationPlayback::Loop) == 7.5f);
    CHECK(xAt(6.5, AnimationPlayback::Loop) == 2.5f);
    CHECK(xAt(2.0, AnimationPlayback::Loop) == 0.0f);
    CHECK(xAt(-4.0, AnimationPlayback::Loop) == 0.0f);
    CHECK(xAt(-1.0e-18, AnimationPlayback::Loop) == doctest::Approx(10.0));
    CHECK(xAt(0.5, AnimationPlayback::Loop) == 2.5f);
    CHECK(xAt(2.0) == 10.0f);
    CHECK(xAt(-0.5, AnimationPlayback::Loop) == 7.5f);
}

TEST_CASE("A sampler owns one selected clip and works with an unordered skeleton")
{
    RigDocument document;
    document.bones = {MakeAnimationBone(2, 1), MakeAnimationBone(1)};
    document.bones[0].bindTransform.translation = {2.0f, 0.0f};
    document.bones[1].bindTransform.translation = {1.0f, 1.0f};

    auto turns = MakeAnimationTrack(1);
    turns.rotationRadians = {{0.0, 0.0f}, {2.0, std::numbers::pi_v<float>}};
    auto lengthens = MakeAnimationTrack(2);
    lengthens.translation.x = {{0.0, 2.0f}, {2.0, 4.0f}};
    document.animations = {{"Turns", 2.0, {turns}}, {"Lengthens", 2.0, {lengthens}}};

    const auto turnsSampler = AnimationSampler::Create(document.bones, document.animations[0]);
    const auto lengthensSampler = AnimationSampler::Create(document.bones, document.animations[1]);
    REQUIRE(turnsSampler.has_value());
    REQUIRE(lengthensSampler.has_value());
    document.animations.clear();

    document.bones[0].bindTransform.translation = {-3.0f, 0.0f};
    document.bones[1].bindTransform.translation = {-5.0f, -7.0f};
    const auto turned = SamplePose(*turnsSampler, 1.0);
    const auto lengthened = SamplePose(*lengthensSampler, 1.0);
    REQUIRE(turned.size() == 2);
    REQUIRE(lengthened.size() == 2);
    CHECK(turned[0].translation.x == 2.0f);
    CHECK(turned[1].rotationRadians == doctest::Approx(std::numbers::pi / 2.0));
    CHECK(lengthened[0].translation.x == 3.0f);
    CHECK(lengthened[1].rotationRadians == 0.0f);
    const auto world = SolveBoneWorldTransforms(document.bones, turned);
    REQUIRE(world.has_value());
    const auto childOrigin = (*world)[0] * glm::dvec3(0.0, 0.0, 1.0);
    CHECK(childOrigin.x == doctest::Approx(1.0));
    CHECK(childOrigin.y == doctest::Approx(3.0));
}

TEST_CASE("A zero-duration clip and a skeleton-free clip are stable")
{
    auto track = MakeAnimationTrack(1);
    track.shearRadians.x = {{0.0, 1.0f}};
    const std::array bones{MakeAnimationBone(1)};
    const auto sampler = AnimationSampler::Create(bones, {"Still", 0.0, {track}});
    REQUIRE(sampler.has_value());
    CHECK(SamplePose(*sampler, -1.0e9, AnimationPlayback::Loop)[0].shearRadians.x == 1.0f);
    CHECK(SamplePose(*sampler, 1.0e9)[0].shearRadians.x == 1.0f);

    const auto emptySampler = AnimationSampler::Create({}, {"Empty", 0.0, {}});
    REQUIRE(emptySampler.has_value());
    CHECK(SamplePose(*emptySampler, 0.5).empty());
}

TEST_CASE("Malformed animation clips cannot create a sampler")
{
    auto bones = std::array{MakeAnimationBone(1), MakeAnimationBone(2)};
    auto track = MakeAnimationTrack(1);
    track.translation.x = {{0.0, 1.0f}, {1.0, 2.0f}};
    AnimationClip clip{"Clip", 1.0, {track}};
    auto& keys = clip.boneTracks[0].translation.x;

    SUBCASE("Negative duration")
    {
        clip.durationSeconds = -1.0;
    }
    SUBCASE("Nonfinite duration")
    {
        clip.durationSeconds = std::numeric_limits<double>::infinity();
    }
    SUBCASE("Unknown tracked bone")
    {
        clip.boneTracks[0].boneId = 99;
    }
    SUBCASE("Duplicate tracks")
    {
        clip.boneTracks.push_back(track);
    }
    SUBCASE("Duplicate bone IDs")
    {
        bones[1].id = bones[0].id;
    }
    SUBCASE("Reserved bone ID")
    {
        bones[1].id = kNoBone;
    }
    SUBCASE("Nonfinite bind value")
    {
        bones[1].bindTransform.scale.x = std::numeric_limits<float>::quiet_NaN();
    }
    SUBCASE("Unsorted keys")
    {
        std::swap(keys[0], keys[1]);
    }
    SUBCASE("Duplicate key time")
    {
        keys[1].timeSeconds = keys[0].timeSeconds;
    }
    SUBCASE("Key beyond the duration")
    {
        keys[1].timeSeconds = 2.0;
    }
    SUBCASE("Negative key time")
    {
        keys[0].timeSeconds = -1.0;
    }
    SUBCASE("Nonfinite key time")
    {
        keys[1].timeSeconds = std::numeric_limits<double>::quiet_NaN();
    }
    SUBCASE("Nonfinite key value")
    {
        keys[1].value = std::numeric_limits<float>::infinity();
    }
    SUBCASE("Unknown interpolation")
    {
        keys[0].outgoing.interpolation = static_cast<AnimationInterpolation>(99);
    }
    SUBCASE("Bezier x outside its normalized interval")
    {
        keys[0].outgoing = {AnimationInterpolation::CubicBezier, -0.1f, 0.5f, 0.5f, 0.5f};
    }
    SUBCASE("Nonfinite Bezier control")
    {
        keys[0].outgoing.interpolation = AnimationInterpolation::CubicBezier;
        keys[0].outgoing.y2 = std::numeric_limits<float>::infinity();
    }

    CHECK_FALSE(AnimationSampler::Create(bones, clip).has_value());
}

TEST_CASE("Animation samples reject invalid time and unrepresentable curve values")
{
    auto track = MakeAnimationTrack(1);
    constexpr float largest = std::numeric_limits<float>::max();
    const AnimationCurve overshoot{AnimationInterpolation::CubicBezier, 0.0f, 2.0f, 0.0f, 2.0f};
    track.scale.x = {{0.0, -largest, overshoot}, {1.0, largest}};
    const std::array bones{MakeAnimationBone(1)};
    const auto sampler = AnimationSampler::Create(bones, {"Overshoot", 1.0, {track}});
    REQUIRE(sampler.has_value());

    CHECK_FALSE(sampler->Sample(std::numeric_limits<double>::quiet_NaN()).has_value());
    CHECK_FALSE(sampler->Sample(std::numeric_limits<double>::infinity()).has_value());
    CHECK_FALSE(sampler->Sample(0.0, static_cast<AnimationPlayback>(99)).has_value());
    CHECK_FALSE(sampler->Sample(0.125).has_value());
    CHECK(SamplePose(*sampler, 1.0)[0].scale.x == largest);
}
