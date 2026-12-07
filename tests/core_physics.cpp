#include <doctest.h>

#include "DocumentSerialization.h"
#include "PhysicsSimulator.h"
#include "PoseEvaluator.h"

#include <cmath>
#include <numbers>

using namespace aerig;

namespace
{
RigDocument MakePhysicsDocument()
{
    RigDocument doc;
    // Child-first storage exercises parent-first physics evaluation.
    doc.bones = {
        {2, "Hair", 1, {{10.0f, 0.0f}, std::numbers::pi_v<float> / 2.0f}, 30.0f},
        {1, "Head", kNoBone, {}, 10.0f},
    };
    AnimationCurve hold;
    hold.interpolation = AnimationInterpolation::Hold;
    BoneAnimationTrack track;
    track.boneId = 1;
    track.translation.x = {{0.0, 0.0f, hold}, {0.5, 20.0f, hold}, {0.8, 20.0f}};
    doc.animations = {{"Turn", 1.5, {track}}};
    doc.physicsConstraints = {{.boneId = 2}};
    return doc;
}
} // namespace

TEST_CASE("Physics lags a parent motion, returns toward rest and samples out of order")
{
    auto doc = MakePhysicsDocument();
    const auto cache = BakePhysicsClip(doc, 0);
    REQUIRE(cache.has_value());
    REQUIRE(cache->tracks.size() == 1);
    const auto& track = cache->tracks.front();
    CHECK(track.boneId == 2);
    REQUIRE(track.samples.size() == 91);
    CHECK(track.samples[29].rotationRadians == doctest::Approx(0.0));
    CHECK(track.samples[30].rotationRadians > 0.35f);
    CHECK(std::abs(track.samples.back().rotationRadians) < 0.03f);
    CHECK(BakePhysicsClip(doc, 0) == cache);
    doc.physicsCaches.push_back(std::make_shared<const PhysicsClipCache>(*cache));

    const auto at = [&](double time) {
        return EvaluateDocumentPoseAtTime(doc, 0, time, AnimationPlayback::Clamp, false);
    };
    const float atImpact = at(0.5)[0].rotationRadians;
    CHECK(atImpact > doc.bones[0].bindTransform.rotationRadians);
    CHECK(at(1.5)[0].rotationRadians < atImpact);
    CHECK(at(0.25)[0].rotationRadians == doc.bones[0].bindTransform.rotationRadians);
    CHECK(at(0.5)[0].rotationRadians == atImpact);
    const float subframe = at(30.5 / 60.0)[0].rotationRadians;
    CHECK(subframe == doctest::Approx((atImpact + at(31.0 / 60.0)[0].rotationRadians) / 2.0f));
    CHECK(EvaluateDocumentPoseAtTime(doc, 0, 0.5, AnimationPlayback::Clamp, false, true, false)[0].rotationRadians ==
          doc.bones[0].bindTransform.rotationRadians);
}

TEST_CASE("Physics uses the parent's simulated transform and respects channel and angle limits")
{
    auto doc = MakePhysicsDocument();
    doc.physicsConstraints[0].angleLimitRadians = 0.1f;
    const auto childOnly = BakePhysicsClip(doc, 0);
    REQUIRE(childOnly.has_value());
    CHECK(childOnly->tracks[0].samples[30].rotationRadians == doctest::Approx(0.1));
    PhysicsConstraint parent;
    parent.boneId = 1;
    parent.translateX = true;
    parent.rotate = false;
    parent.inertia = 1.0f;
    parent.strength = 0.0f;
    doc.physicsConstraints.push_back(parent);
    const auto coupled = BakePhysicsClip(doc, 0);
    REQUIRE(coupled.has_value());
    CHECK(coupled->tracks[1].samples[30].translation.x == doctest::Approx(-20.0));
    CHECK(coupled->tracks[1].samples[30].rotationRadians == 0.0f);
    CHECK(coupled->tracks[0].samples[30].rotationRadians == doctest::Approx(0.0));
}

TEST_CASE("A child initially resists a sharp turn and then follows its animated parent")
{
    auto doc = MakePhysicsDocument();
    auto& track = doc.animations[0].boneTracks[0];
    track.translation.x.clear();
    AnimationCurve hold;
    hold.interpolation = AnimationInterpolation::Hold;
    track.rotationRadians = {{0.0, 0.0f, hold}, {0.5, std::numbers::pi_v<float> / 2.0f}};
    const auto cache = BakePhysicsClip(doc, 0);
    REQUIRE(cache.has_value());
    const auto& samples = cache->tracks.front().samples;
    CHECK(samples[30].rotationRadians < -0.2f);
    CHECK(std::abs(samples.back().rotationRadians) < 0.03f);
}

TEST_CASE("Live physics responds to a direct pose edit without a clip or cache")
{
    auto doc = MakePhysicsDocument();
    doc.animations.clear();
    auto simulation = BonePhysicsSimulation::Create(doc.bones, doc.physicsConstraints);
    REQUIRE(simulation.has_value());
    auto driver = EvaluateDocumentPose(doc, false);
    REQUIRE(simulation->Step(driver, 0.0));
    driver[1].rotationRadians = std::numbers::pi_v<float> / 2.0f;
    REQUIRE(simulation->Step(driver, 1.0 / 60.0));
    auto preview = driver;
    simulation->Apply(preview);
    CHECK(preview[0].rotationRadians < driver[0].rotationRadians - 0.2f);
    CHECK(preview[1] == driver[1]);
    for (int i = 0; i < 60; ++i)
    {
        REQUIRE(simulation->Step(driver, 1.0 / 60.0));
    }
    preview = driver;
    simulation->Apply(preview);
    CHECK(std::abs(preview[0].rotationRadians - driver[0].rotationRadians) < 0.03f);
    CHECK(doc.animations.empty());
    CHECK(doc.physicsCaches.empty());
}

TEST_CASE("Cached physics is applied after IK")
{
    auto doc = MakePhysicsDocument();
    doc.bones[0].bindTransform.rotationRadians = 0.0f;
    doc.animations[0].boneTracks.clear();
    doc.ikConstraints = {{1, "Arm", {1, 2}, {22.0f, 12.0f}}};
    PhysicsClipCache cache;
    cache.durationSeconds = doc.animations[0].durationSeconds;
    PhysicsOffset offset;
    offset.rotationRadians = 0.3f;
    cache.tracks = {{2, {offset, offset}}};
    doc.physicsCaches.push_back(std::make_shared<const PhysicsClipCache>(cache));
    const auto base = EvaluateDocumentPoseAtTime(doc, 0, 0.0, AnimationPlayback::Clamp, false, true, false);
    const auto physics = EvaluateDocumentPoseAtTime(doc, 0, 0.0, AnimationPlayback::Clamp, false);
    CHECK(std::abs(base[0].rotationRadians) > 0.1f);
    CHECK(physics[0].rotationRadians == doctest::Approx(base[0].rotationRadians + 0.3f));
}

TEST_CASE("Looping physics joins its endpoints and persists immutable cache frames")
{
    auto doc = MakePhysicsDocument();
    doc.animations[0].durationSeconds = 0.97;
    auto& physics = doc.physicsConstraints.front();
    physics.wind = 13.0f;
    physics.gravity = 9.0f;
    physics.translateY = true;
    physics.shearX = true;
    physics.scaleX = true;
    physics.damping = 5.0f;
    physics.mass = 1.25f;
    physics.mix = 0.8f;
    const auto cache = BakePhysicsClip(doc, 0, {.looping = true});
    REQUIRE(cache.has_value());
    REQUIRE(cache->tracks[0].samples.size() == 60);
    const auto& frames = cache->tracks[0].samples;
    CHECK(frames.front() == frames.back());
    CHECK(frames.front() != frames[30]);
    CHECK(frames[30].rotationRadians != 0.0f);
    CHECK(frames[30].scaleX != 0.0f);
    CHECK(frames[30].shearXRadians != 0.0f);
    CHECK(frames[30].translation.y != 0.0f);
    doc.physicsCaches.push_back(std::make_shared<const PhysicsClipCache>(*cache));
    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());
    const auto migrated = DeserializeDocument(*bytes);
    REQUIRE(migrated.document.has_value());
    CHECK(migrated.document->physicsConstraints == doc.physicsConstraints);
    REQUIRE(migrated.document->physicsCaches.size() == 1);
    CHECK(*migrated.document->physicsCaches.front() == *doc.physicsCaches.front());
    auto oldOrder = *bytes;
    oldOrder[4] = std::byte{12};
    // Strip v14/v16/v17/v18/v21/v23/v24-only fields from the serialized stream to construct a true v12 fixture:
    // trailing fields (64 + bones*4 bytes), 7 useGlobal* bools (28 bytes), and clip extra empty lists (28 bytes).
    const std::size_t cachesBytes = 4 + 28 + frames.size() * 20;
    const std::size_t trailingStart = oldOrder.size() - (64 + doc.bones.size() * 4);
    const std::size_t useGlobalStart = trailingStart - cachesBytes - 28;
    const std::size_t clipExtrasStart = useGlobalStart - 68 - 24 - 28;
    oldOrder.erase(oldOrder.begin() + static_cast<std::ptrdiff_t>(trailingStart), oldOrder.end());
    oldOrder.erase(oldOrder.begin() + static_cast<std::ptrdiff_t>(useGlobalStart),
                   oldOrder.begin() + static_cast<std::ptrdiff_t>(useGlobalStart + 28));
    oldOrder.erase(oldOrder.begin() + static_cast<std::ptrdiff_t>(clipExtrasStart),
                   oldOrder.begin() + static_cast<std::ptrdiff_t>(clipExtrasStart + 28));
    const auto upgraded = DeserializeDocument(oldOrder);
    REQUIRE(upgraded.document.has_value());
    CHECK(upgraded.document->physicsConstraints == doc.physicsConstraints);
    CHECK(upgraded.document->physicsCaches.empty());
    const auto at = [&](double time) {
        return EvaluateDocumentPoseAtTime(*migrated.document, 0, time, AnimationPlayback::Loop, false);
    };
    CHECK(at(0.0) == at(0.97));
    CHECK(at(-0.17)[0].rotationRadians == doctest::Approx(at(0.80)[0].rotationRadians));
    CHECK(at(0.97 - 1e-7)[0].rotationRadians == doctest::Approx(at(0.0)[0].rotationRadians));
    CHECK_FALSE(DeserializeDocument(std::span{*bytes}.first(bytes->size() - 1)).document.has_value());
}

TEST_CASE("Physics rejects missing bones, invalid masses and zero-duration clips")
{
    auto doc = MakePhysicsDocument();
    CHECK_FALSE(BakePhysicsClip(doc, 1).has_value());
    doc.physicsConstraints[0].boneId = 99;
    CHECK_FALSE(BakePhysicsClip(doc, 0).has_value());
    doc.physicsConstraints[0].boneId = 2;
    doc.physicsConstraints[0].mass = 0.0f;
    CHECK_FALSE(BakePhysicsClip(doc, 0).has_value());
    doc.physicsConstraints[0].mass = 1.0f;
    doc.animations[0].durationSeconds = 0.0;
    CHECK_FALSE(BakePhysicsClip(doc, 0).has_value());
}

TEST_CASE("Global physics settings override flagged local parameters in live and baked simulation")
{
    auto doc = MakePhysicsDocument();
    doc.animations[0].boneTracks.clear();
    doc.physicsGlobals.wind = 400.0f;
    doc.physicsGlobals.strength = 80.0f;
    doc.physicsConstraints[0].wind = 0.0f;
    doc.physicsConstraints[0].useGlobalWind = true;
    doc.physicsConstraints[0].useGlobalStrength = true;

    const auto cache = BakePhysicsClip(doc, 0);
    REQUIRE(cache.has_value());
    // Global wind pushes the horizontal hair bone (pointing +Y in bind pose -> +X wind bends it negative rotation).
    CHECK(std::abs(cache->tracks[0].samples.back().rotationRadians) > 0.1f);

    // Turning off useGlobalWind restores 0 wind -> zero motion on static animation.
    doc.physicsConstraints[0].useGlobalWind = false;
    const auto calm = BakePhysicsClip(doc, 0);
    REQUIRE(calm.has_value());
    CHECK(std::abs(calm->tracks[0].samples.back().rotationRadians) < 1e-5f);
}

TEST_CASE("Animated physics parameter tracks and reset keyframes take effect during baking")
{
    auto doc = MakePhysicsDocument();
    doc.animations[0].boneTracks.clear();
    doc.physicsConstraints[0].useGlobalWind = true;
    PhysicsAnimationTrack globalTrack;
    globalTrack.boneId = kNoBone;
    globalTrack.wind = {{0.0, 0.0f}, {0.5, 0.0f}, {1.5, 800.0f}};
    doc.animations[0].physicsTracks = {globalTrack};

    const auto windRamp = BakePhysicsClip(doc, 0);
    REQUIRE(windRamp.has_value());
    CHECK(std::abs(windRamp->tracks[0].samples[30].rotationRadians) < 1e-5f);
    CHECK(std::abs(windRamp->tracks[0].samples.back().rotationRadians) > 0.15f);

    // Teleport parent at t=0.5s; a reset keyframe at t=0.5s clears the teleport impulse.
    auto teleportDoc = MakePhysicsDocument();
    const auto withoutReset = BakePhysicsClip(teleportDoc, 0);
    REQUIRE(withoutReset.has_value());
    CHECK(withoutReset->tracks[0].samples[30].rotationRadians > 0.35f);

    PhysicsAnimationTrack resetTrack;
    resetTrack.boneId = 2;
    resetTrack.resetTimesSeconds = {0.5};
    teleportDoc.animations[0].physicsTracks = {resetTrack};
    const auto withReset = BakePhysicsClip(teleportDoc, 0);
    REQUIRE(withReset.has_value());
    CHECK(withReset->tracks[0].samples[30].rotationRadians == doctest::Approx(0.0f));
    CHECK(withReset->tracks[0].samples[31].rotationRadians == doctest::Approx(0.0f));
}

TEST_CASE("Constraint order determines whether IK or physics evaluates first")
{
    RigDocument doc;
    doc.bones = {
        {1, "Upper", kNoBone, {}, 50.0f},
        {2, "Lower", 1, {{50.0f, 0.0f}}, 50.0f},
    };
    doc.animations = {{"Move", 1.0, {}}};
    doc.ikConstraints = {{1, "ArmIK", {1, 2}, {70.0f, 40.0f}}};
    doc.physicsConstraints = {{
        .boneId = 2,
        .wind = 1200.0f,
    }};

    // Default order: IK first, then Physics bends bone 2 away from the IK target.
    doc.constraintOrder = {{ConstraintKind::Ik, 1}, {ConstraintKind::Physics, 2}};
    const auto ikThenPhysCache = BakePhysicsClip(doc, 0);
    REQUIRE(ikThenPhysCache.has_value());
    doc.physicsCaches = {std::make_shared<const PhysicsClipCache>(*ikThenPhysCache)};
    const auto ikThenPhysPose = EvaluateDocumentPoseAtTime(doc, 0, 1.0, AnimationPlayback::Clamp, false);

    // Reversed order: Physics first, then IK solves back toward the target.
    doc.constraintOrder = {{ConstraintKind::Physics, 2}, {ConstraintKind::Ik, 1}};
    doc.physicsCaches.clear();
    const auto physThenIkCache = BakePhysicsClip(doc, 0);
    REQUIRE(physThenIkCache.has_value());
    doc.physicsCaches = {std::make_shared<const PhysicsClipCache>(*physThenIkCache)};
    const auto physThenIkPose = EvaluateDocumentPoseAtTime(doc, 0, 1.0, AnimationPlayback::Clamp, false);

    CHECK(std::abs(ikThenPhysPose[1].rotationRadians - physThenIkPose[1].rotationRadians) > 0.1f);
}
