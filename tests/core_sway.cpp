#include <doctest.h>

#include "DocumentSerialization.h"
#include "BoneTransforms.h"
#include "InverseKinematics.h"
#include "PoseEvaluator.h"

#include <limits>
#include <numbers>

using namespace aerig;

namespace
{
RigDocument MakeSwayDocument()
{
    RigDocument doc;
    // Store the tip before its parent to exercise ID-based resolution.
    doc.bones = {{3, "Tip", 2, {{5.0f, 0.0f}}, 5.0f},
                 {1, "Root", kNoBone, {}, 5.0f},
                 {2, "Middle", 1, {{5.0f, 0.0f}}, 5.0f}};
    auto& sway = doc.swayConstraints.emplace_back();
    sway.boneIds = {1, 2, 3};
    sway.motion = SwayMotion::Angular;
    sway.amplitudeRadians = 1.0f;
    sway.rootAmplitudeRatio = 0.25f;
    sway.phaseLagRadians = 0.0f;
    sway.delaySecondsPerBone = 0.0f;
    sway.noiseStrength = 0.0f;
    sway.fixRoot = false;
    return doc;
}

float TipRotation(const RigDocument& doc, double time)
{
    const auto clip = doc.animations.empty() ? std::nullopt : std::optional<std::size_t>{0};
    return EvaluateDocumentPoseAtTime(doc, clip, time)[0].rotationRadians;
}

} // namespace

TEST_CASE("Sway adds a delayed angular wave on top of keyframes and working pose")
{
    auto doc = MakeSwayDocument();
    BoneAnimationTrack tipTrack;
    tipTrack.boneId = 3;
    tipTrack.rotationRadians = {{0.0, 0.4f}, {1.0, 0.8f}};
    doc.animations = {{"Turn", 1.0, {tipTrack}}};
    auto& sway = doc.swayConstraints.front();
    sway.mix = 0.5f;
    sway.falloffExponent = 2.0f;
    sway.windAngleRadians = 0.2f;

    const auto peak = EvaluateDocumentPoseAtTime(doc, 0, 0.25);
    CHECK(peak[0].rotationRadians == doctest::Approx(1.1));
    CHECK(peak[1].rotationRadians == doctest::Approx(0.15));
    CHECK(peak[2].rotationRadians == doctest::Approx(0.2625));
    CHECK(peak[2].translation.x == 5.0f);

    sway.phaseLagRadians = std::numbers::pi_v<float> / 2.0f;
    CHECK(TipRotation(doc, 0.25) == doctest::Approx(0.6));
    CHECK(TipRotation(doc, 0.5) == doctest::Approx(1.2));

    Transform2D overrideTransform = doc.bones[0].bindTransform;
    overrideTransform.rotationRadians = 1.0f;
    doc.currentPose.push_back({3, overrideTransform});
    CHECK(TipRotation(doc, 0.5) == doctest::Approx(1.6));
    CHECK(EvaluateDocumentPoseAtTime(doc, 0, 0.5, AnimationPlayback::Loop, true, false)[0].rotationRadians == 1.0f);
    CHECK(EvaluateDocumentPose(doc, false)[0].rotationRadians == 0.0f);
}

TEST_CASE("Delay propagates a bent wave down the chain and start phase shifts every bone")
{
    auto doc = MakeSwayDocument();
    auto& sway = doc.swayConstraints.front();
    sway.rootAmplitudeRatio = 1.0f;
    sway.delaySecondsPerBone = 0.25f;

    const auto jointBends = [&](double time) {
        const auto pose = EvaluateDocumentPoseAtTime(doc, std::nullopt, time);
        return std::array{pose[1].rotationRadians, pose[2].rotationRadians, pose[0].rotationRadians};
    };
    const auto first = jointBends(0.25);
    const auto second = jointBends(0.5);
    const auto third = jointBends(0.75);
    CHECK(first[0] == doctest::Approx(1.0));
    CHECK(first[1] == doctest::Approx(0.0));
    CHECK(first[2] == doctest::Approx(-1.0));
    CHECK(second[1] == doctest::Approx(1.0));
    CHECK(third[2] == doctest::Approx(1.0));

    sway.startPhaseRadians = std::numbers::pi_v<float> / 2.0f;
    const auto shifted = jointBends(0.25);
    for (std::size_t i = 0; i < shifted.size(); ++i)
    {
        CHECK(shifted[i] == doctest::Approx(second[i]));
    }
    sway.startPhaseRadians = 0.0f;
    sway.delaySecondsPerBone = 0.0f;
    const auto synchronous = jointBends(0.25);
    CHECK(synchronous == std::array{1.0f, 1.0f, 1.0f});

    sway.delaySecondsPerBone = 0.25f;
    sway.boneIds = {3, 2, 1};
    const auto reversed = jointBends(0.25);
    CHECK(reversed[0] == doctest::Approx(-1.0));
    CHECK(reversed[2] == doctest::Approx(1.0));
}

TEST_CASE("Angular sway bends every flexible joint and subdivision does not amplify the arc")
{
    const auto posesFor = [](BoneId count) {
        RigDocument doc;
        auto& sway = doc.swayConstraints.emplace_back();
        sway.motion = SwayMotion::Angular;
        sway.amplitudeRadians = 0.4f;
        sway.rootAmplitudeRatio = 1.0f;
        sway.phaseLagRadians = 0.0f;
        sway.delaySecondsPerBone = 0.0f;
        sway.noiseStrength = 0.0f;
        for (BoneId id = 1; id <= count; ++id)
        {
            const float length = 40.0f / static_cast<float>(count - 1);
            doc.bones.push_back({id, {}, id - 1, {{id > 1 ? length : 0.0f, 0.0f}}, length});
            sway.boneIds.push_back(id);
        }
        return EvaluateDocumentPoseAtTime(doc, std::nullopt, 0.25);
    };
    const auto coarse = posesFor(5);
    const auto fine = posesFor(9);
    const auto integratedBend = [](const auto& pose) {
        CHECK(pose.front().rotationRadians == 0.0f);
        double bend = 0.0;
        for (std::size_t i = 1; i < pose.size(); ++i)
        {
            CHECK(pose[i].rotationRadians > 0.0f);
            CHECK(pose[i].scale.x == 1.0f);
            CHECK(pose[i].scale.y == 1.0f);
            bend += pose[i].rotationRadians;
        }
        return bend;
    };
    CHECK(integratedBend(coarse) == doctest::Approx(1.2));
    CHECK(integratedBend(fine) == doctest::Approx(1.2));
}

TEST_CASE("Sway handles locked endpoints, disabled constraints and invalid chains")
{
    auto doc = MakeSwayDocument();
    auto& sway = doc.swayConstraints.front();
    sway.fixRoot = true;
    sway.fixTip = true;
    const auto locked = EvaluateDocumentPoseAtTime(doc, std::nullopt, 0.25);
    CHECK(locked[0].rotationRadians == 0.0f);
    CHECK(locked[1].rotationRadians == 0.0f);
    CHECK(locked[2].rotationRadians == doctest::Approx(0.625));

    sway.fixTip = false;
    sway.enabled = false;
    CHECK(TipRotation(doc, 0.25) == 0.0f);
    sway.enabled = true;
    sway.mix = 0.0f;
    CHECK(TipRotation(doc, 0.25) == 0.0f);
    sway.mix = 1.0f;
    CHECK(TipRotation(doc, std::numeric_limits<double>::infinity()) == 0.0f);
    sway.boneIds = {1, 2, 999};
    CHECK(EvaluateDocumentPoseAtTime(doc, std::nullopt, 0.25)[2].rotationRadians == 0.0f);
    sway.boneIds = {1, 3};
    CHECK(TipRotation(doc, 0.25) == 0.0f);
}

TEST_CASE("Joint orbit moves the tail in two dimensions and can anchor both ends")
{
    auto doc = MakeSwayDocument();
    auto& sway = doc.swayConstraints.front();
    sway.motion = SwayMotion::JointOrbit;
    sway.distanceRatio = 0.2f;
    sway.roundness = 0.5f;
    sway.fixRoot = true;
    const auto worldAt = [&](double time) {
        return SolveBoneWorldTransforms(doc.bones, EvaluateDocumentPoseAtTime(doc, std::nullopt, time));
    };
    const auto first = worldAt(0.0);
    const auto quarter = worldAt(0.25);
    const auto opposite = worldAt(0.5);
    REQUIRE(first.has_value());
    REQUIRE(quarter.has_value());
    REQUIRE(opposite.has_value());
    const glm::dvec3 tipLocal{5.0, 0.0, 1.0};
    const auto outbound = (*first)[0] * tipLocal;
    const auto lateral = (*quarter)[0] * tipLocal;
    const auto returning = (*opposite)[0] * tipLocal;
    CHECK(outbound.x == doctest::Approx(16.5));
    CHECK(lateral.y == doctest::Approx(3.0));
    CHECK(returning.x == doctest::Approx(13.5));
    CHECK((*quarter)[1][2].x == 0.0);
    CHECK((*quarter)[1][2].y == 0.0);
    CHECK((*quarter)[2][2].y == doctest::Approx(1.0));
    CHECK(((*quarter)[1] * tipLocal).y == doctest::Approx((*quarter)[2][2].y));

    sway.delaySecondsPerBone = 0.125f;
    const auto delayed = worldAt(0.25);
    REQUIRE(delayed.has_value());
    CHECK((*delayed)[2][2].y > 0.5);
    CHECK(((*delayed)[0] * tipLocal).y < -1.0);
    sway.fixTip = true;
    const auto anchored = worldAt(0.25);
    REQUIRE(anchored.has_value());
    const auto fixedTail = (*anchored)[0] * tipLocal;
    CHECK(fixedTail.x == doctest::Approx(15.0));
    CHECK(fixedTail.y == doctest::Approx(0.0).epsilon(1e-5));
    CHECK((*anchored)[2][2].y > 0.5);
}

TEST_CASE("Seeded sway is repeatable out of order and fits a whole number of clip cycles")
{
    auto doc = MakeSwayDocument();
    doc.animations = {{"Loop", 1.75, {}}};
    auto& sway = doc.swayConstraints.front();
    sway.noiseStrength = 0.75f;
    sway.noiseSeed = 123;
    sway.delaySecondsPerBone = 0.13f;
    const float sample = TipRotation(doc, 0.375);
    CHECK(TipRotation(doc, 1.125) != sample);
    CHECK(TipRotation(doc, 0.375) == sample);
    CHECK(TipRotation(doc, -1.375) == doctest::Approx(sample));
    CHECK(TipRotation(doc, 2.125) == doctest::Approx(sample));
    CHECK(TipRotation(doc, 0.0) == TipRotation(doc, 1.75));
    CHECK(TipRotation(doc, 0.0) ==
          EvaluateDocumentPoseAtTime(doc, 0, 1.75, AnimationPlayback::Clamp)[0].rotationRadians);
    CHECK(TipRotation(doc, 1.75 - 1e-7) == doctest::Approx(TipRotation(doc, 0.0)).epsilon(1e-5));

    ++sway.noiseSeed;
    CHECK(TipRotation(doc, 0.375) != sample);
    sway.alignToClipLoop = false;
    CHECK(TipRotation(doc, 0.375) != TipRotation(doc, 2.125));
}

TEST_CASE("IK consumes the pose after sway")
{
    auto doc = MakeSwayDocument();
    const auto beforeIk = EvaluateDocumentPoseAtTime(doc, std::nullopt, 0.25);
    doc.ikConstraints = {{1, "Leg", {1, 2, 3}, {8.0f, 5.0f}}};
    const auto& ik = doc.ikConstraints.front();
    const auto solved = SolveIk(doc.bones, ik.boneIds, ik.targetPosition, beforeIk);
    REQUIRE(solved.has_value());
    const auto pose = EvaluateDocumentPoseAtTime(doc, std::nullopt, 0.25);
    for (std::size_t index = 0; index < pose.size(); ++index)
    {
        CHECK(pose[index].rotationRadians == solved->localPose[index].rotationRadians);
    }
}

TEST_CASE("Current ARIG round-trips orbit controls and migrates earlier sway records")
{
    auto doc = MakeSwayDocument();
    auto& sway = doc.swayConstraints.front();
    sway.id = 9;
    sway.name = "Hair";
    sway.frequencyHz = 0.625f;
    sway.amplitudeRadians = 0.875f;
    sway.falloffExponent = 2.0f;
    sway.phaseLagRadians = 1.25f;
    sway.noiseStrength = 0.5f;
    sway.noiseSeed = 42;
    sway.windAngleRadians = -0.375f;
    sway.fixTip = true;
    sway.alignToClipLoop = false;
    sway.mix = 0.75f;
    sway.enabled = false;
    sway.delaySecondsPerBone = 0.1875f;
    sway.startPhaseRadians = -0.75f;
    sway.motion = SwayMotion::JointOrbit;
    sway.distanceRatio = 0.21875f;
    sway.roundness = 0.4375f;
    const auto saved = SerializeDocument(doc);
    REQUIRE(saved.has_value());
    const auto loaded = DeserializeDocument(*saved);
    REQUIRE(loaded.document.has_value());
    REQUIRE(loaded.document->swayConstraints.size() == 1);
    const auto& restored = loaded.document->swayConstraints.front();
    CHECK(restored.id == sway.id);
    CHECK(restored.name == sway.name);
    CHECK(restored.boneIds == sway.boneIds);
    CHECK(restored.frequencyHz == sway.frequencyHz);
    CHECK(restored.amplitudeRadians == sway.amplitudeRadians);
    CHECK(restored.rootAmplitudeRatio == sway.rootAmplitudeRatio);
    CHECK(restored.falloffExponent == sway.falloffExponent);
    CHECK(restored.phaseLagRadians == sway.phaseLagRadians);
    CHECK(restored.noiseStrength == sway.noiseStrength);
    CHECK(restored.noiseSeed == sway.noiseSeed);
    CHECK(restored.windAngleRadians == sway.windAngleRadians);
    CHECK(restored.fixRoot == sway.fixRoot);
    CHECK(restored.fixTip == sway.fixTip);
    CHECK(restored.alignToClipLoop == sway.alignToClipLoop);
    CHECK(restored.mix == sway.mix);
    CHECK(restored.enabled == sway.enabled);
    CHECK(restored.delaySecondsPerBone == sway.delaySecondsPerBone);
    CHECK(restored.startPhaseRadians == sway.startPhaseRadians);
    CHECK(restored.motion == sway.motion);
    CHECK(restored.distanceRatio == sway.distanceRatio);
    CHECK(restored.roundness == sway.roundness);
    CHECK_FALSE(DeserializeDocument(std::span{*saved}.first(saved->size() - 1)).document.has_value());

    auto v10 = *saved;
    v10[4] = std::byte{10};
    v10.resize(v10.size() - (84 + doc.bones.size() * 4)); // v11..v24 trailing fields + per-bone transformMode.
    const auto migratedV10 = DeserializeDocument(v10);
    REQUIRE(migratedV10.document.has_value());
    REQUIRE(migratedV10.document->swayConstraints.size() == 1);
    CHECK(migratedV10.document->swayConstraints.front().motion == SwayMotion::Angular);
    CHECK(migratedV10.document->swayConstraints.front().delaySecondsPerBone == sway.delaySecondsPerBone);

    auto v9 = v10;
    v9[4] = std::byte{9};
    v9.resize(v9.size() - 8);
    const auto migrated = DeserializeDocument(v9);
    REQUIRE(migrated.document.has_value());
    REQUIRE(migrated.document->swayConstraints.size() == 1);
    auto expected = sway;
    expected.delaySecondsPerBone = 0.0f;
    expected.startPhaseRadians = 0.0f;
    expected.motion = SwayMotion::Angular;
    expected.distanceRatio = SwayConstraint{}.distanceRatio;
    expected.roundness = SwayConstraint{}.roundness;
    CHECK(migrated.document->swayConstraints.front() == expected);
}
