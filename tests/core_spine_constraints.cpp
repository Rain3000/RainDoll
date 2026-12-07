#include <doctest.h>

#include "BoneTransforms.h"
#include "DocumentSerialization.h"
#include "PoseEvaluator.h"
#include "SpineConstraints.h"

#include <cmath>
#include <numbers>

using namespace aerig;

TEST_CASE("BoneTransformMode supports OnlyTranslation, NoRotationOrReflection, NoScale, NoScaleOrReflection")
{
    Bone parent;
    parent.id = 1;
    parent.name = "parent";
    parent.bindTransform = {
        {100.0f, 50.0f},
        static_cast<float>(std::numbers::pi * 0.5),
        {2.0f, -2.0f}, // 90 deg rotation + scale 2 + negative Y reflection
        {},
    };

    auto solveWithMode = [&](BoneTransformMode mode) -> glm::dmat3 {
        Bone child;
        child.id = 2;
        child.name = "child";
        child.parentId = 1;
        child.bindTransform = {{10.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}};
        child.transformMode = mode;
        const std::vector<Bone> bones = {parent, child};
        const auto worlds = SolveBoneWorldTransforms(bones);
        REQUIRE(worlds.has_value());
        return (*worlds)[1];
    };

    // OnlyTranslation: world position follows parent, but basis is identity!
    {
        const glm::dmat3 m = solveWithMode(BoneTransformMode::OnlyTranslation);
        CHECK(m[2][0] == doctest::Approx(100.0));
        CHECK(m[2][1] == doctest::Approx(70.0)); // (10,0) * scale 2 rotated 90 deg -> (0, 20) + (100, 50)
        CHECK(m[0][0] == doctest::Approx(1.0));
        CHECK(m[0][1] == doctest::Approx(0.0));
        CHECK(m[1][0] == doctest::Approx(0.0));
        CHECK(m[1][1] == doctest::Approx(1.0));
    }

    // NoRotationOrReflection: positive scale (2, 2), zero rotation, no reflection!
    {
        const glm::dmat3 m = solveWithMode(BoneTransformMode::NoRotationOrReflection);
        CHECK(m[0][0] == doctest::Approx(2.0));
        CHECK(m[0][1] == doctest::Approx(0.0));
        CHECK(m[1][0] == doctest::Approx(0.0));
        CHECK(m[1][1] == doctest::Approx(2.0));
    }

    // NoScale: inherits 90 deg rotation AND reflection (det < 0), unit length axes!
    {
        const glm::dmat3 m = solveWithMode(BoneTransformMode::NoScale);
        CHECK(std::hypot(m[0][0], m[0][1]) == doctest::Approx(1.0));
        CHECK(std::hypot(m[1][0], m[1][1]) == doctest::Approx(1.0));
        const double det = m[0][0] * m[1][1] - m[1][0] * m[0][1];
        CHECK(det == doctest::Approx(-1.0));
    }

    // NoScaleOrReflection: inherits 90 deg rotation, unit length axes, positive det (+1)!
    {
        const glm::dmat3 m = solveWithMode(BoneTransformMode::NoScaleOrReflection);
        CHECK(std::hypot(m[0][0], m[0][1]) == doctest::Approx(1.0));
        CHECK(std::hypot(m[1][0], m[1][1]) == doctest::Approx(1.0));
        const double det = m[0][0] * m[1][1] - m[1][0] * m[0][1];
        CHECK(det == doctest::Approx(1.0));
    }
}

TEST_CASE("TransformConstraint drives bones in world and local/relative modes")
{
    RigDocument doc;
    doc.bones = {
        {1, "target", kNoBone, {{200.0f, 100.0f}, 0.5f, {1.5f, 1.5f}, {}}, 30.0f},
        {2, "driven", kNoBone, {{10.0f, 20.0f}, 0.0f, {1.0f, 1.0f}, {}}, 30.0f},
    };

    TransformConstraint tc;
    tc.id = 1;
    tc.name = "follow";
    tc.boneIds = {2};
    tc.targetBoneId = 1;
    tc.offsetTranslation = {10.0f, -5.0f};
    tc.mixX = 1.0f;
    tc.mixY = 0.5f;
    tc.mixRotate = 1.0f;
    tc.mixScaleX = 1.0f;
    tc.mixScaleY = 0.0f;
    tc.local = false;
    tc.relative = false;
    doc.transformConstraints.push_back(tc);

    const auto pose = EvaluateDocumentPose(doc, true);
    REQUIRE(pose.size() == 2);
    // World-mode offset is transformed by the target bone's 2x2 world matrix (Spine spec).
    const float c = std::cos(0.5f) * 1.5f;
    const float s = std::sin(0.5f) * 1.5f;
    const float expectedTx = 200.0f + c * 10.0f - s * (-5.0f);
    const float expectedTy = 20.0f + ((100.0f + s * 10.0f + c * (-5.0f)) - 20.0f) * 0.5f;
    CHECK(pose[1].translation.x == doctest::Approx(expectedTx).epsilon(0.01));
    CHECK(pose[1].translation.y == doctest::Approx(expectedTy).epsilon(0.01));
    CHECK(pose[1].rotationRadians == doctest::Approx(0.5f));
    CHECK(pose[1].scale.x == doctest::Approx(1.5f));
    CHECK(pose[1].scale.y == doctest::Approx(1.0f));
}

TEST_CASE("PathConstraint places and rotates bone chain along a PathAttachment")
{
    RigDocument doc;
    doc.bones = {
        {1, "b0", kNoBone, {{0.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}}, 50.0f},
        {2, "b1", 1, {{50.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}}, 50.0f},
    };

    // Straight horizontal cubic Bezier path from (0, 100) to (200, 100)
    Attachment pathAtt;
    pathAtt.name = "rail";
    pathAtt.type = AttachmentType::Path;
    pathAtt.pathClosed = false;
    pathAtt.vertices = {
        {{-20.0f, 100.0f}, {}}, {{0.0f, 100.0f}, {}}, {{60.0f, 100.0f}, {}},
        {{140.0f, 100.0f}, {}}, {{200.0f, 100.0f}, {}}, {{220.0f, 100.0f}, {}},
    };

    doc.slots = {{.id = 1, .name = "path_slot", .boneId = kNoBone, .attachmentName = "rail"}};
    doc.skins = {{.name = "default", .entries = {{1, "rail", pathAtt}}}};

    PathConstraint pc;
    pc.id = 1;
    pc.name = "follow_rail";
    pc.boneIds = {1, 2};
    pc.targetSlotId = 1;
    pc.positionMode = PathPositionMode::Percent;
    pc.spacingMode = PathSpacingMode::Length;
    pc.rotateMode = PathRotateMode::Tangent;
    pc.position = 0.25f; // 25% of 200 = 50px
    pc.spacing = 0.0f;
    doc.pathConstraints.push_back(pc);

    const auto pose = EvaluateDocumentPose(doc, true);
    const auto worlds = SolveBoneWorldTransforms(doc.bones, pose);
    REQUIRE(worlds.has_value());
    // Bone 0 at x=50, y=100; Bone 1 at x=100, y=100
    CHECK((*worlds)[0][2][0] == doctest::Approx(50.0).epsilon(1e-2));
    CHECK((*worlds)[0][2][1] == doctest::Approx(100.0).epsilon(1e-2));
    CHECK((*worlds)[1][2][0] == doctest::Approx(100.0).epsilon(1e-2));
    CHECK((*worlds)[1][2][1] == doctest::Approx(100.0).epsilon(1e-2));
}

TEST_CASE("DeformAnimationTrack interpolates vertex offsets and EventKeyframes fire across loop wrap")
{
    RigDocument doc;
    AnimationClip clip;
    clip.name = "run";
    clip.durationSeconds = 1.0;

    DeformAnimationTrack dt;
    dt.skinName = "default";
    dt.slotId = 1;
    dt.attachmentName = "cloth";
    dt.keys = {
        {0.0, {{0.0f, 0.0f}, {10.0f, 0.0f}}, {AnimationInterpolation::Linear}},
        {1.0, {{20.0f, -10.0f}, {10.0f, 30.0f}}, {AnimationInterpolation::Linear}},
    };
    clip.deformTracks.push_back(dt);

    clip.eventKeys = {
        {.timeSeconds = 0.1, .eventName = "step_l", .intValue = 1},
        {.timeSeconds = 0.9, .eventName = "step_r", .intValue = 2},
    };
    doc.animations.push_back(clip);

    const auto offsets = EvaluateDeformOffsets(doc, "default", 1, "cloth", 2, 0, 0.5, AnimationPlayback::Clamp);
    REQUIRE(offsets.size() == 2);
    CHECK(offsets[0].x == doctest::Approx(10.0f));
    CHECK(offsets[0].y == doctest::Approx(-5.0f));
    CHECK(offsets[1].x == doctest::Approx(10.0f));
    CHECK(offsets[1].y == doctest::Approx(15.0f));

    // Loop wrap from 0.85 -> 0.15 should trigger both step_r (0.9) and step_l (0.1)!
    const auto fired = CollectTriggeredEvents(doc, 0, 0.85, 1.15, AnimationPlayback::Loop);
    REQUIRE(fired.size() == 2);
    CHECK(fired[0].eventName == "step_l");
    CHECK(fired[1].eventName == "step_r");
}

TEST_CASE("ARIG v24 round-trips BoneTransformMode, TransformConstraint, PathConstraint, Events, and DeformTracks")
{
    RigDocument doc;
    Bone b;
    b.id = 1;
    b.name = "b";
    b.transformMode = BoneTransformMode::NoScaleOrReflection;
    doc.bones.push_back(b);

    TransformConstraint tc;
    tc.id = 1;
    tc.name = "tc";
    tc.boneIds = {1};
    tc.targetBoneId = 1;
    tc.mixRotate = 0.5f;
    tc.local = true;
    tc.relative = true;
    doc.transformConstraints.push_back(tc);

    PathConstraint pc;
    pc.id = 2;
    pc.name = "pc";
    pc.boneIds = {1};
    pc.targetSlotId = 5;
    pc.spacingMode = PathSpacingMode::Proportional;
    pc.rotateMode = PathRotateMode::ChainScale;
    pc.position = 0.35f;
    doc.pathConstraints.push_back(pc);

    doc.constraintOrder = {{ConstraintKind::Transform, 1}, {ConstraintKind::Path, 2}};
    doc.events.push_back({"footstep", 7, 0.5f, "grass", "sfx/step.wav", 0.8f, -0.2f});

    AnimationClip clip;
    clip.name = "c";
    clip.durationSeconds = 1.0;
    clip.deformTracks.push_back({"default", 5, "mesh", {{0.25, {{1.0f, -2.0f}}, {}}}});
    clip.eventKeys.push_back({0.5, "footstep", 7, 0.5f, "grass", 0.8f, -0.2f});
    doc.animations.push_back(clip);

    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());
    const auto read = DeserializeDocument(*bytes);
    REQUIRE(read.document.has_value());
    CHECK(read.error == DocumentReadError::None);
    CHECK(read.document->bones == doc.bones);
    CHECK(read.document->transformConstraints == doc.transformConstraints);
    CHECK(read.document->pathConstraints == doc.pathConstraints);
    CHECK(read.document->constraintOrder == doc.constraintOrder);
    CHECK(read.document->events == doc.events);
    CHECK(read.document->animations == doc.animations);
}
