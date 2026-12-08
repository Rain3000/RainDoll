#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "BoneTransforms.h"
#include "DocumentSerialization.h"
#include "EditorSession.h"
#include "PhysicsPresets.h"
#include "PoseEvaluator.h"
#include "ViewportCamera.h"

#include <limits>

namespace
{
aerig::RigDocument MakeTestDocument()
{
    aerig::RigDocument doc;
    doc.color = aerig::ColorRgba{0.2f, 0.3f, 0.4f, 1.0f};

    aerig::Bone root;
    root.id = 1;
    root.name = "root";
    root.length = 50.0f;

    aerig::Bone arm;
    arm.id = 2;
    arm.name = "arm";
    arm.parentId = 1;
    arm.length = 40.0f;

    doc.bones = {root, arm};

    aerig::Mesh mesh;
    mesh.name = "body";
    doc.meshes.push_back(mesh);

    aerig::AnimationClip clip;
    clip.name = "walk";
    clip.durationSeconds = 1.5;
    doc.animations.push_back(clip);

    return doc;
}
} // namespace

TEST_CASE("Adding physics to a selection preserves existing settings and undoes the batch together")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.bones.push_back({3, "Tip", 2, {}, 20.0f});
    doc.bones.push_back({4, "Other", 1, {}, 20.0f});
    doc.physicsConstraints = {{.boneId = 2, .damping = 14.0f, .mix = 0.3f}};
    const auto original = doc.physicsConstraints;
    EditorSession session(std::move(doc));

    CHECK(session.AddPhysicsConstraints({1, 99}) == CommandResult::Rejected);
    CHECK(session.Document().physicsConstraints == original);
    REQUIRE(session.AddPhysicsConstraints({3, 2, 1, 3}) == CommandResult::Applied);
    const auto& added = session.Document().physicsConstraints;
    REQUIRE(added.size() == 3);
    CHECK(added[0] == original[0]);
    CHECK(added[1].boneId == 1);
    CHECK(added[2].boneId == 3);
    CHECK(session.AddPhysicsConstraints({1, 2, 3}) == CommandResult::Rejected);
    REQUIRE(session.Undo());
    CHECK(session.Document().physicsConstraints == original);
    CHECK_FALSE(session.CanUndo());
    REQUIRE(session.Redo());
    CHECK(session.Document().physicsConstraints.size() == 3);
    session.SetMode(EditorMode::Animate);
    CHECK(session.AddPhysicsConstraints({4}) == CommandResult::Rejected);
}

TEST_CASE("Physics cache is undoable and invalidates only affected clips")
{
    using namespace aerig;
    RigDocument doc = MakeTestDocument();
    doc.animations.push_back({"rest", 2.0, {}});
    EditorSession session(doc);
    REQUIRE(session.AddPhysicsConstraint(2) == CommandResult::Applied);
    CHECK(session.AddPhysicsConstraint(2) == CommandResult::Rejected);
    REQUIRE(session.RebuildPhysicsCache(0, {}) == CommandResult::Applied);
    CHECK(session.RebuildPhysicsCache(0, {}) == CommandResult::NoChange);
    REQUIRE(session.RebuildPhysicsCache(1, {.looping = true}) == CommandResult::Applied);
    REQUIRE(session.Document().physicsCaches.size() == 2);
    CHECK(session.SetBackgroundColor({0.0f, 0.0f, 0.0f, 1.0f}) == CommandResult::Applied);
    CHECK(session.Document().physicsCaches.size() == 2);

    session.SetMode(EditorMode::Animate);
    REQUIRE(session.SetBoneKeyframe(0, 1, BoneChannelKind::TranslateX, 0.5, 30.0f) == CommandResult::Applied);
    CHECK(FindPhysicsCache(session.Document(), 0, AnimationPlayback::Clamp) == nullptr);
    REQUIRE(FindPhysicsCache(session.Document(), 1, AnimationPlayback::Loop) != nullptr);
    REQUIRE(session.Undo());
    CHECK(session.Document().physicsCaches.size() == 2);
    CHECK(session.RemovePhysicsConstraint(2) == CommandResult::Rejected);

    session.SetMode(EditorMode::Setup);
    REQUIRE(session.RemovePhysicsConstraint(2) == CommandResult::Applied);
    CHECK(session.Document().physicsCaches.empty());
    REQUIRE(session.Undo());
    CHECK(session.Document().physicsCaches.size() == 2);
    REQUIRE(session.DeleteBone(2) == CommandResult::Applied);
    CHECK(session.Document().physicsConstraints.empty());
    CHECK(session.Document().physicsCaches.empty());
}

TEST_CASE("Applying physics prepares each clip and refreshes caches after an IK target edit")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.animations.push_back({"rest", 2.0, {}});
    doc.ikConstraints = {{1, "Arm", {1, 2}, {70.0f, 20.0f}}};
    EditorSession session(doc);
    REQUIRE(session.AddPhysicsConstraint(2) == CommandResult::Applied);
    CHECK(session.Document().physicsCaches.empty());
    CHECK(session.PreparePhysicsCachesForApply(true) == 0);
    REQUIRE(session.Document().physicsCaches.size() == 2);
    const auto first = session.Document().physicsCaches.front();
    CHECK(session.PreparePhysicsCachesForApply(true) == 0);
    CHECK(session.Document().physicsCaches.front() == first);
    REQUIRE(session.SetIkTargetPosition(1, {62.0f, 15.0f}) == CommandResult::Applied);
    CHECK(session.Document().physicsCaches.empty());
    CHECK(session.PreparePhysicsCachesForApply(false) == 0);
    REQUIRE(session.Document().physicsCaches.size() == 2);
    CHECK_FALSE(session.Document().physicsCaches.front()->looping);
}

TEST_CASE("SetPhysicsConstraint edits parameters in both modes, invalidates cache, and supports undo")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    EditorSession session(std::move(doc));
    REQUIRE(session.AddPhysicsConstraint(2) == CommandResult::Applied);
    REQUIRE(session.RebuildPhysicsCache(0, {}) == CommandResult::Applied);
    REQUIRE(session.Document().physicsCaches.size() == 1);

    const auto* initial = session.FindPhysicsConstraint(2);
    REQUIRE(initial != nullptr);
    CHECK(session.FindPhysicsConstraint(99) == nullptr);
    CHECK(session.SetPhysicsConstraint(*initial) == CommandResult::NoChange);

    PhysicsConstraint invalid = *initial;
    invalid.boneId = 99;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.mass = 0.0f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.inertia = 1.2f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.strength = -1.0f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.damping = -0.1f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.speedLimit = -5.0f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.angleLimitRadians = -0.1f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.mix = 1.5f;
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    invalid = *initial;
    invalid.wind = std::numeric_limits<float>::quiet_NaN();
    CHECK(session.SetPhysicsConstraint(invalid) == CommandResult::Rejected);

    PhysicsConstraint updated{
        .boneId = 2,
        .enabled = true,
        .translateX = true,
        .translateY = true,
        .rotate = true,
        .scaleX = true,
        .shearX = true,
        .inertia = 0.85f,
        .strength = 240.0f,
        .damping = 4.5f,
        .mass = 1.6f,
        .wind = 150.0f,
        .gravity = 320.0f,
        .speedLimit = 2500.0f,
        .angleLimitRadians = 1.1f,
        .mix = 0.75f,
    };

    session.SetMode(EditorMode::Animate);
    REQUIRE(session.SetPhysicsConstraint(updated) == CommandResult::Applied);
    REQUIRE(session.FindPhysicsConstraint(2) != nullptr);
    CHECK(*session.FindPhysicsConstraint(2) == updated);
    CHECK(session.Document().physicsCaches.empty());

    REQUIRE(session.Undo());
    CHECK(session.Document().physicsCaches.size() == 1);
    CHECK(session.FindPhysicsConstraint(2)->strength == doctest::Approx(120.0f));

    REQUIRE(session.Redo());
    CHECK(*session.FindPhysicsConstraint(2) == updated);
    CHECK(session.Document().physicsCaches.empty());

    session.SetMode(EditorMode::Setup);
    PhysicsConstraint disabled = updated;
    disabled.enabled = false;
    REQUIRE(session.SetPhysicsConstraint(disabled) == CommandResult::Applied);
    CHECK_FALSE(session.FindPhysicsConstraint(2)->enabled);
}

TEST_CASE("ApplyPhysicsChainPreset validates all presets, applies root-to-tip gradient, and undoes atomically")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.bones.push_back({3, "tip", 2, {{40.0f, 0.0f}}, 30.0f});
    doc.bones.push_back({4, "branch", 1, {{0.0f, 20.0f}}, 25.0f});

    // All built-in presets produce valid BonePhysicsSimulation configurations.
    const auto presets = PhysicsPresets();
    REQUIRE(presets.size() == 10);
    for (const auto& preset : presets)
    {
        std::vector<PhysicsConstraint> built;
        built.push_back(BuildPhysicsConstraintFromPreset(1, preset, 0.0f));
        built.push_back(BuildPhysicsConstraintFromPreset(2, preset, 0.5f));
        built.push_back(BuildPhysicsConstraintFromPreset(3, preset, 1.0f));
        CHECK(BonePhysicsSimulation::Create(doc.bones, built).has_value());
    }

    EditorSession session(std::move(doc));
    REQUIRE(session.AddPhysicsConstraint(2) == CommandResult::Applied);

    // Reject invalid, duplicate, disconnected, branching, or out-of-range preset indices.
    CHECK(session.ApplyPhysicsChainPreset({1, 2, 3}, presets.size()) == CommandResult::Rejected);
    CHECK(session.ApplyPhysicsChainPreset({}, 0) == CommandResult::Rejected);
    CHECK(session.ApplyPhysicsChainPreset({1, 1, 2}, 0) == CommandResult::Rejected);
    CHECK(session.ApplyPhysicsChainPreset({1, 3}, 0) == CommandResult::Rejected);
    CHECK(session.ApplyPhysicsChainPreset({2, 3, 4}, 0) == CommandResult::Rejected);
    CHECK(session.ApplyPhysicsChainPreset({1, 99}, 0) == CommandResult::Rejected);

    // Unordered chain {3, 1, 2} must be ordered root->tip (1 -> 2 -> 3) and applied in one undo step.
    REQUIRE(session.ApplyPhysicsChainPreset({3, 1, 2}, 0) == CommandResult::Applied);
    CHECK(session.ApplyPhysicsChainPreset({1, 2, 3}, 0) == CommandResult::NoChange);

    const auto* c1 = session.FindPhysicsConstraint(1);
    const auto* c2 = session.FindPhysicsConstraint(2);
    const auto* c3 = session.FindPhysicsConstraint(3);
    REQUIRE(c1 != nullptr);
    REQUIRE(c2 != nullptr);
    REQUIRE(c3 != nullptr);

    // "长发": strength decreases root->tip, inertia and angleLimit increase root->tip.
    CHECK(c1->strength > c2->strength);
    CHECK(c2->strength > c3->strength);
    CHECK(c1->inertia < c2->inertia);
    CHECK(c2->inertia < c3->inertia);
    CHECK(c1->angleLimitRadians < c2->angleLimitRadians);
    CHECK(c2->angleLimitRadians < c3->angleLimitRadians);

    // In Animate mode: allow updating existing chain presets, reject chains missing constraints.
    session.SetMode(EditorMode::Animate);
    CHECK(session.ApplyPhysicsChainPreset({1, 4}, 1) == CommandResult::Rejected);
    REQUIRE(session.ApplyPhysicsChainPreset({3, 2, 1}, 1) == CommandResult::Applied);
    CHECK(session.FindPhysicsConstraint(1)->strength == doctest::Approx(presets[1].strengthRoot));
    CHECK(session.FindPhysicsConstraint(3)->strength == doctest::Approx(presets[1].strengthTip));

    // Single undo restores previous "长发" preset; another undo restores before preset.
    REQUIRE(session.Undo());
    CHECK(session.FindPhysicsConstraint(1)->strength == doctest::Approx(presets[0].strengthRoot));
    REQUIRE(session.Undo());
    CHECK(session.FindPhysicsConstraint(1) == nullptr);
    CHECK(session.FindPhysicsConstraint(3) == nullptr);
    REQUIRE(session.FindPhysicsConstraint(2) != nullptr);
}

TEST_CASE("Global physics, parameter keyframes, reset keyframes, and constraint order commands work with undo")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.ikConstraints = {{1, "ArmIK", {1, 2}, {60.0f, 20.0f}}};
    EditorSession session(std::move(doc));
    REQUIRE(session.AddPhysicsConstraint(2) == CommandResult::Applied);
    REQUIRE(session.RebuildPhysicsCache(0, {}) == CommandResult::Applied);
    REQUIRE(session.Document().physicsCaches.size() == 1);

    // Global settings command + validation + cache invalidation + undo.
    PhysicsGlobalSettings badGlobals;
    badGlobals.mass = 0.0f;
    CHECK(session.SetPhysicsGlobalSettings(badGlobals) == CommandResult::Rejected);
    PhysicsGlobalSettings newGlobals;
    newGlobals.wind = 250.0f;
    newGlobals.strength = 90.0f;
    REQUIRE(session.SetPhysicsGlobalSettings(newGlobals) == CommandResult::Applied);
    CHECK(session.SetPhysicsGlobalSettings(newGlobals) == CommandResult::NoChange);
    CHECK(session.Document().physicsCaches.empty());
    CHECK(session.Document().physicsGlobals == newGlobals);
    REQUIRE(session.Undo());
    CHECK(session.Document().physicsCaches.size() == 1);

    // Parameter keyframes (per-bone and global) + reset keyframe + delete + undo.
    CHECK(session.SetPhysicsParamKeyframe(0, 99, PhysicsParamChannel::Wind, 0.5, 100.0f) == CommandResult::Rejected);
    CHECK(session.SetPhysicsParamKeyframe(0, 2, PhysicsParamChannel::Mass, 0.5, 0.0f) == CommandResult::Rejected);
    REQUIRE(session.SetPhysicsParamKeyframe(0, 2, PhysicsParamChannel::Wind, 0.5, 300.0f) == CommandResult::Applied);
    REQUIRE(session.SetPhysicsParamKeyframe(0, kNoBone, PhysicsParamChannel::Gravity, 0.25, 180.0f) ==
            CommandResult::Applied);
    REQUIRE(session.TogglePhysicsResetKeyframe(0, 2, 0.5) == CommandResult::Applied);
    CHECK(session.Document().animations[0].physicsTracks.size() == 2);
    REQUIRE(session.DeletePhysicsParamKeyframe(0, kNoBone, PhysicsParamChannel::Gravity, 0.25) ==
            CommandResult::Applied);
    CHECK(session.Document().animations[0].physicsTracks.size() == 1);
    REQUIRE(session.TogglePhysicsResetKeyframe(0, 2, 0.5) == CommandResult::Applied);
    REQUIRE(session.Undo());
    CHECK(session.Document().animations[0].physicsTracks[0].resetTimesSeconds == std::vector<double>{0.5});

    // Constraint order move (Setup only) + cache invalidation + delete cleanup.
    CHECK(session.MoveConstraintOrder(ConstraintKind::Physics, 2, -1) == CommandResult::Applied);
    REQUIRE(session.Document().constraintOrder.size() == 2);
    CHECK(session.Document().constraintOrder[0] == ConstraintOrderItem{ConstraintKind::Physics, 2});
    CHECK(session.Document().constraintOrder[1] == ConstraintOrderItem{ConstraintKind::Ik, 1});
    CHECK(session.MoveConstraintOrder(ConstraintKind::Physics, 2, -1) == CommandResult::NoChange);
    session.SetMode(EditorMode::Animate);
    CHECK(session.MoveConstraintOrder(ConstraintKind::Physics, 2, 1) == CommandResult::Rejected);
    session.SetMode(EditorMode::Setup);
    REQUIRE(session.RemovePhysicsConstraint(2) == CommandResult::Applied);
    CHECK(session.Document().constraintOrder == std::vector<ConstraintOrderItem>{{ConstraintKind::Ik, 1}});
    CHECK(session.Document().animations[0].physicsTracks.empty());
}

TEST_CASE("Delete removes selected timeline keys in one undo step")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    auto& tracks = doc.animations[0].boneTracks;
    tracks.resize(2);
    tracks[0].boneId = 1;
    tracks[0].translation.x = {{0.5, 12.0f}, {1.0, 18.0f}};
    tracks[0].rotationRadians = {{0.5, 0.25f}, {1.0, 0.5f}};
    tracks[1].boneId = 2;
    tracks[1].rotationRadians = {{0.5, 0.75f}};
    tracks[1].shearRadians.y = {{0.5, 0.2f}, {1.0, 0.3f}};
    doc.animations.push_back(doc.animations[0]);
    const auto original = doc.animations;
    EditorSession session(std::move(doc));
    REQUIRE(session.DeleteBoneKeyframes(0, {
        {1, 0.5, BoneChannelKind::Rotate}, {2, 0.5, std::nullopt},
        {2, 0.5, std::nullopt}, {99, 0.5, std::nullopt},
    }) == CommandResult::Applied);
    const auto& after = session.Document().animations;
    CHECK(after[0].boneTracks[0].rotationRadians == AnimationChannel{{1.0, 0.5f}});
    CHECK(after[0].boneTracks[0].translation.x == original[0].boneTracks[0].translation.x);
    CHECK(after[0].boneTracks[1].rotationRadians.empty());
    CHECK(after[0].boneTracks[1].shearRadians.y == AnimationChannel{{1.0, 0.3f}});
    CHECK(after[1] == original[1]);
    REQUIRE(session.DeleteBoneKeyframes(0, {{1, 0.5, BoneChannelKind::Rotate}}) == CommandResult::NoChange);
    REQUIRE(session.Undo());
    CHECK(session.Document().animations == original);
    CHECK_FALSE(session.CanUndo());
    REQUIRE(session.Redo());
    CHECK(session.Document().animations[0].boneTracks[1].rotationRadians.empty());
}

TEST_CASE("A successful save establishes a new undo and redo checkpoint")
{
    using namespace aerig;
    EditorSession session(MakeTestDocument());
    REQUIRE(session.SetBackgroundColor({1.0f, 0.0f, 0.0f, 1.0f}) == CommandResult::Applied);
    session.MarkSaved();
    CHECK_FALSE(session.HasUnsavedChanges());
    REQUIRE(session.CanUndo());

    REQUIRE(session.SetBackgroundColor({0.0f, 1.0f, 0.0f, 1.0f}) == CommandResult::Applied);
    CHECK(session.HasUnsavedChanges());
    REQUIRE(session.Undo());
    CHECK_FALSE(session.HasUnsavedChanges());
    REQUIRE(session.Undo());
    CHECK(session.HasUnsavedChanges());
    REQUIRE(session.Redo());
    CHECK_FALSE(session.HasUnsavedChanges());

    REQUIRE(session.Undo());
    REQUIRE(session.SetBackgroundColor({0.0f, 0.0f, 1.0f, 1.0f}) == CommandResult::Applied);
    CHECK_FALSE(session.CanRedo());
    CHECK(session.HasUnsavedChanges());
    session.MarkSaved();
    CHECK_FALSE(session.HasUnsavedChanges());
}

TEST_CASE("EditorSession defaults, mode toggle, and panel visibility reset")
{
    aerig::EditorSession session(MakeTestDocument());

    CHECK(session.Mode() == aerig::EditorMode::Setup);
    CHECK(session.Selection().kind == aerig::SelectionKind::Document);
    CHECK_FALSE(session.CanUndo());
    CHECK_FALSE(session.CanRedo());
    CHECK_FALSE(session.HasUnsavedChanges());
    CHECK(session.DocumentGeneration() == 0);

    session.ToggleMode();
    CHECK(session.Mode() == aerig::EditorMode::Animate);
    session.ToggleMode();
    CHECK(session.Mode() == aerig::EditorMode::Setup);

    session.Panels().hierarchy = false;
    session.Panels().timeline = false;
    session.ResetPanelVisibility();
    CHECK(session.Panels().viewport);
    CHECK(session.Panels().hierarchy);
    CHECK(session.Panels().inspector);
    CHECK(session.Panels().timeline);
}

TEST_CASE("EditorSession background color edits go through undo/redo and track unsaved state")
{
    aerig::EditorSession session(MakeTestDocument());

    // Setting the same color is a no-op and must not pollute undo stack.
    CHECK(session.SetBackgroundColor(aerig::ColorRgba{0.2f, 0.3f, 0.4f, 1.0f}) == aerig::CommandResult::NoChange);
    CHECK_FALSE(session.CanUndo());
    CHECK_FALSE(session.HasUnsavedChanges());
    CHECK(session.DocumentGeneration() == 0);

    // First real edit.
    CHECK(session.SetBackgroundColor(aerig::ColorRgba{0.9f, 0.1f, 0.2f, 1.0f}) == aerig::CommandResult::Applied);
    CHECK(session.CanUndo());
    CHECK_FALSE(session.CanRedo());
    CHECK(session.HasUnsavedChanges());
    CHECK(session.UndoLabel() == "修改背景颜色");
    CHECK(session.Document().color.r == doctest::Approx(0.9f));
    CHECK(session.DocumentGeneration() == 1);

    // Second edit clamps out-of-range values.
    CHECK(session.SetBackgroundColor(aerig::ColorRgba{-1.0f, 2.0f, 0.5f, 1.5f}) == aerig::CommandResult::Applied);
    CHECK(session.Document().color.r == doctest::Approx(0.0f));
    CHECK(session.Document().color.g == doctest::Approx(1.0f));
    CHECK(session.Document().color.b == doctest::Approx(0.5f));
    CHECK(session.Document().color.a == doctest::Approx(1.0f));

    // Undo twice returns to clean initial state.
    CHECK(session.Undo());
    CHECK(session.CanRedo());
    CHECK(session.HasUnsavedChanges());
    CHECK(session.Document().color.r == doctest::Approx(0.9f));

    CHECK(session.Undo());
    CHECK_FALSE(session.CanUndo());
    CHECK(session.CanRedo());
    CHECK_FALSE(session.HasUnsavedChanges());
    CHECK(session.Document().color.r == doctest::Approx(0.2f));

    // Redo restores the first edit.
    CHECK(session.Redo());
    CHECK(session.HasUnsavedChanges());
    CHECK(session.Document().color.r == doctest::Approx(0.9f));

    // New edit after undo discards redo branch.
    CHECK(session.SetBackgroundColor(aerig::ColorRgba{0.1f, 0.8f, 0.3f, 1.0f}) == aerig::CommandResult::Applied);
    CHECK_FALSE(session.CanRedo());
    CHECK(session.Document().color.g == doctest::Approx(0.8f));
}

TEST_CASE("EditorSession selection sanitizes automatically when targets disappear on undo")
{
    aerig::EditorSession session(MakeTestDocument());

    session.SelectBone(2);
    CHECK(session.Selection().kind == aerig::SelectionKind::Bone);
    CHECK(session.Selection().boneId == 2);

    // Invalid bone falls back to document.
    session.SelectBone(999);
    CHECK(session.Selection().kind == aerig::SelectionKind::Document);

    // Add a bone via command, select it, then undo -> selection falls back to document.
    const aerig::CommandResult added = session.Execute(aerig::DocumentCommand{
        .label = "添加骨骼",
        .apply = [](aerig::RigDocument& draft) {
            aerig::Bone hand;
            hand.id = 3;
            hand.name = "hand";
            hand.parentId = 2;
            draft.bones.push_back(hand);
            return aerig::CommandResult::Applied;
        },
    });
    CHECK(added == aerig::CommandResult::Applied);

    session.SelectBone(3);
    CHECK(session.Selection().kind == aerig::SelectionKind::Bone);
    CHECK(session.Selection().boneId == 3);

    CHECK(session.Undo());
    CHECK(session.Selection().kind == aerig::SelectionKind::Document);

    // Mesh and animation selection bounds check.
    session.SelectMesh(0);
    CHECK(session.Selection().kind == aerig::SelectionKind::Mesh);
    session.SelectMesh(5);
    CHECK(session.Selection().kind == aerig::SelectionKind::Document);

    session.SelectAnimation(0);
    CHECK(session.Selection().kind == aerig::SelectionKind::Animation);
    session.SelectAnimation(5);
    CHECK(session.Selection().kind == aerig::SelectionKind::Document);
}

TEST_CASE("ViewportCamera coordinate transforms, fit, pan, and cursor-anchored zoom")
{
    aerig::ViewportCamera camera;
    const float vpW = 1000.0f;
    const float vpH = 600.0f;

    camera.FitCanvas(1920.0f, 1080.0f, vpW, vpH, 40.0f);
    CHECK(camera.CenterCanvas().x == doctest::Approx(960.0f));
    CHECK(camera.CenterCanvas().y == doctest::Approx(540.0f));
    // Available area is 920x520 -> min(920/1920, 520/1080) = 920/1920
    CHECK(camera.Zoom() == doctest::Approx(920.0f / 1920.0f));

    // Round-trip canvas <-> viewport transform.
    const aerig::Vec2 sampleCanvas{320.0f, 810.0f};
    const aerig::Vec2 sampleVp = camera.CanvasToViewport(sampleCanvas, vpW, vpH);
    const aerig::Vec2 roundTrip = camera.ViewportToCanvas(sampleVp, vpW, vpH);
    CHECK(roundTrip.x == doctest::Approx(sampleCanvas.x));
    CHECK(roundTrip.y == doctest::Approx(sampleCanvas.y));

    // Pan shifts projected point by exact screen delta.
    const aerig::Vec2 beforePan = camera.CanvasToViewport(sampleCanvas, vpW, vpH);
    camera.PanByScreenDelta(aerig::Vec2{75.0f, -40.0f});
    const aerig::Vec2 afterPan = camera.CanvasToViewport(sampleCanvas, vpW, vpH);
    CHECK(afterPan.x == doctest::Approx(beforePan.x + 75.0f));
    CHECK(afterPan.y == doctest::Approx(beforePan.y - 40.0f));

    // Zoom at an arbitrary viewport anchor keeps that canvas point stationary on screen.
    const aerig::Vec2 anchorVp{260.0f, 430.0f};
    const aerig::Vec2 canvasUnderAnchorBefore = camera.ViewportToCanvas(anchorVp, vpW, vpH);
    camera.ZoomAtViewportPoint(2.0f, anchorVp, vpW, vpH);
    const aerig::Vec2 canvasUnderAnchorAfter = camera.ViewportToCanvas(anchorVp, vpW, vpH);
    CHECK(canvasUnderAnchorAfter.x == doctest::Approx(canvasUnderAnchorBefore.x).epsilon(1e-4));
    CHECK(canvasUnderAnchorAfter.y == doctest::Approx(canvasUnderAnchorBefore.y).epsilon(1e-4));

    // Zoom clamping and 100% reset.
    camera.ZoomAtViewportPoint(1000.0f, anchorVp, vpW, vpH);
    CHECK(camera.Zoom() == doctest::Approx(aerig::ViewportCamera::kMaxZoom));
    camera.ZoomAtViewportPoint(0.0001f, anchorVp, vpW, vpH);
    CHECK(camera.Zoom() == doctest::Approx(aerig::ViewportCamera::kMinZoom));

    camera.ResetZoom100(1920.0f, 1080.0f);
    CHECK(camera.Zoom() == doctest::Approx(1.0f));
    CHECK(camera.CenterCanvas().x == doctest::Approx(960.0f));
    CHECK(camera.CenterCanvas().y == doctest::Approx(540.0f));

    // Grid step stays positive and produces readable screen spacing across zooms.
    for (float z : {0.1f, 0.5f, 1.0f, 2.5f, 10.0f})
    {
        const float step = aerig::ViewportCamera::ComputeGridStep(z, 28.0f);
        CHECK(step > 0.0f);
        CHECK(step * z >= 28.0f - 1e-3f);
    }
}

TEST_CASE("EditorSession image layer commands support add, edit, reorder, delete, and undo/redo")
{
    aerig::EditorSession session(MakeTestDocument());

    auto makeLayer = [](const char* name, aerig::Vec2 pos) {
        aerig::ImageLayer layer;
        layer.name = name;
        layer.width = 4;
        layer.height = 4;
        layer.position = pos;
        layer.rgbaPixels.assign(4u * 4u * 4u, 255);
        return layer;
    };

    // Invalid pixel buffer is rejected.
    aerig::ImageLayer broken;
    broken.name = "broken";
    broken.width = 4;
    broken.height = 4;
    CHECK(session.AddImageLayer(broken) == aerig::CommandResult::Rejected);

    // Add two layers -> auto-assigned IDs 1 and 2, latest selected.
    CHECK(session.AddImageLayer(makeLayer("bg_part", {10.0f, 20.0f})) == aerig::CommandResult::Applied);
    CHECK(session.AddImageLayer(makeLayer("fg_part", {30.0f, 40.0f})) == aerig::CommandResult::Applied);
    REQUIRE(session.Document().layers.size() == 2);
    const aerig::LayerId id1 = session.Document().layers[0].id;
    const aerig::LayerId id2 = session.Document().layers[1].id;
    CHECK(id1 != aerig::kNoLayer);
    CHECK(id2 != id1);
    CHECK(session.Selection().kind == aerig::SelectionKind::Layer);
    CHECK(session.Selection().layerId == id2);

    // Visibility, position, opacity edits + no-op checks.
    CHECK(session.SetLayerVisibility(id2, false) == aerig::CommandResult::Applied);
    CHECK(session.SetLayerVisibility(id2, false) == aerig::CommandResult::NoChange);
    CHECK_FALSE(session.FindLayer(id2)->visible);

    CHECK(session.SetLayerPosition(id2, {100.0f, 200.0f}) == aerig::CommandResult::Applied);
    CHECK(session.FindLayer(id2)->position.x == doctest::Approx(100.0f));
    CHECK(session.FindLayer(id2)->position.y == doctest::Approx(200.0f));

    CHECK(session.SetLayerOpacity(id2, 0.5f) == aerig::CommandResult::Applied);
    CHECK(session.FindLayer(id2)->opacity == doctest::Approx(0.5f));

    // Reorder id2 down below id1.
    CHECK(session.MoveLayerOrder(id2, -1) == aerig::CommandResult::Applied);
    CHECK(session.Document().layers[0].id == id2);
    CHECK(session.Document().layers[1].id == id1);

    // Undo reorder restores original order.
    CHECK(session.Undo());
    CHECK(session.Document().layers[0].id == id1);
    CHECK(session.Document().layers[1].id == id2);

    // Delete selected layer -> selection falls back to Document, undo restores layer.
    CHECK(session.RemoveImageLayer(id2) == aerig::CommandResult::Applied);
    CHECK(session.Document().layers.size() == 1);
    CHECK(session.Selection().kind == aerig::SelectionKind::Document);

    CHECK(session.Undo());
    CHECK(session.Document().layers.size() == 2);
    CHECK(session.FindLayer(id2) != nullptr);
}

TEST_CASE("EditorSession PSD import and re-import preserve edited transforms and support atomic undo")
{
    aerig::EditorSession session(MakeTestDocument());

    auto makeLayer = [](const char* name, std::uint32_t w, std::uint32_t h, aerig::Vec2 pos, std::uint8_t r) {
        aerig::ImageLayer layer;
        layer.name = name;
        layer.width = w;
        layer.height = h;
        layer.position = pos;
        layer.rgbaPixels.assign(static_cast<std::size_t>(w) * h * 4u, 255);
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i)
        {
            layer.rgbaPixels[i * 4 + 0] = r;
        }
        return layer;
    };

    aerig::PsdApplySummary summary;
    std::vector<aerig::ImageLayer> initialPsd;
    initialPsd.push_back(makeLayer("body", 4, 4, {10.0f, 20.0f}, 100));
    initialPsd.push_back(makeLayer("head", 4, 4, {30.0f, 5.0f}, 120));

    CHECK(session.ImportPsdLayers(std::move(initialPsd), false, &summary) == aerig::CommandResult::Applied);
    CHECK(summary.addedCount == 2);
    CHECK(summary.updatedCount == 0);
    REQUIRE(session.Document().layers.size() == 2);

    const aerig::LayerId headId = session.Document().layers[1].id;
    CHECK(session.SetLayerPosition(headId, {99.0f, 88.0f}) == aerig::CommandResult::Applied);
    CHECK(session.SetLayerVisibility(headId, false) == aerig::CommandResult::Applied);
    CHECK(session.SetLayerOpacity(headId, 0.4f) == aerig::CommandResult::Applied);

    // Re-import PSD: "head" has updated pixels & size, "hat" is new.
    std::vector<aerig::ImageLayer> updatedPsd;
    updatedPsd.push_back(makeLayer("head", 6, 6, {0.0f, 0.0f}, 222));
    updatedPsd.push_back(makeLayer("hat", 2, 2, {40.0f, 0.0f}, 50));

    CHECK(session.ImportPsdLayers(std::move(updatedPsd), true, &summary) == aerig::CommandResult::Applied);
    CHECK(summary.updatedCount == 1);
    CHECK(summary.addedCount == 1);
    REQUIRE(session.Document().layers.size() == 3);

    // Existing "head" kept user-edited position/visibility/opacity/id, while updating pixels & size.
    const aerig::ImageLayer* updatedHead = session.FindLayer(headId);
    REQUIRE(updatedHead != nullptr);
    CHECK(updatedHead->width == 6u);
    CHECK(updatedHead->height == 6u);
    CHECK(updatedHead->rgbaPixels[0] == 222);
    CHECK(updatedHead->position.x == doctest::Approx(99.0f));
    CHECK(updatedHead->position.y == doctest::Approx(88.0f));
    CHECK_FALSE(updatedHead->visible);
    CHECK(updatedHead->opacity == doctest::Approx(0.4f));

    // New "hat" was appended.
    CHECK(session.Document().layers[2].name == "hat");

    // Single undo reverts the entire re-import atomically.
    CHECK(session.Undo());
    REQUIRE(session.Document().layers.size() == 2);
    CHECK(session.FindLayer(headId)->width == 4u);
    CHECK(session.FindLayer(headId)->rgbaPixels[0] == 120);
}

TEST_CASE("EditorSession bone commands support create, transform, reparent preserving world pose, delete, and undo")
{
    aerig::EditorSession session;

    // Create root -> upper_arm -> forearm chain.
    aerig::BoneId rootId = aerig::kNoBone;
    aerig::BoneId upperId = aerig::kNoBone;
    aerig::BoneId forearmId = aerig::kNoBone;

    aerig::Transform2D rootT;
    rootT.translation = {100.0f, 200.0f};
    CHECK(session.CreateBone("root", aerig::kNoBone, rootT, 80.0f, &rootId) == aerig::CommandResult::Applied);
    CHECK(session.Selection().kind == aerig::SelectionKind::Bone);
    CHECK(session.Selection().boneId == rootId);

    aerig::Transform2D upperT;
    upperT.translation = {80.0f, 0.0f};
    upperT.rotationRadians = 0.5f;
    CHECK(session.CreateBone("upper_arm", rootId, upperT, 100.0f, &upperId) == aerig::CommandResult::Applied);

    aerig::Transform2D foreT;
    foreT.translation = {100.0f, 0.0f};
    foreT.rotationRadians = -0.25f;
    CHECK(session.CreateBone("forearm", upperId, foreT, 90.0f, &forearmId) == aerig::CommandResult::Applied);

    CHECK(session.IsBoneDescendant(forearmId, rootId));
    CHECK(session.IsBoneDescendant(forearmId, upperId));
    CHECK_FALSE(session.IsBoneDescendant(rootId, forearmId));

    // Rename & length & transform edits.
    CHECK(session.RenameBone(forearmId, "lower_arm") == aerig::CommandResult::Applied);
    CHECK(session.FindBone(forearmId)->name == "lower_arm");
    CHECK(session.SetBoneLength(forearmId, 95.0f) == aerig::CommandResult::Applied);
    CHECK(session.FindBone(forearmId)->length == doctest::Approx(95.0f));

    // Cycle reparent must be rejected.
    CHECK(session.ReparentBone(rootId, forearmId) == aerig::CommandResult::Rejected);
    CHECK(session.ReparentBone(upperId, upperId) == aerig::CommandResult::Rejected);

    // Reparent forearm directly to root -> world origin must stay identical!
    const auto worldsBefore = aerig::SolveBoneWorldTransforms(session.Document().bones);
    REQUIRE(worldsBefore.has_value());
    const double foreXBefore = (*worldsBefore)[2][2][0];
    const double foreYBefore = (*worldsBefore)[2][2][1];

    CHECK(session.ReparentBone(forearmId, rootId) == aerig::CommandResult::Applied);
    CHECK(session.FindBone(forearmId)->parentId == rootId);

    const auto worldsAfter = aerig::SolveBoneWorldTransforms(session.Document().bones);
    REQUIRE(worldsAfter.has_value());
    CHECK((*worldsAfter)[2][2][0] == doctest::Approx(foreXBefore).epsilon(1e-3));
    CHECK((*worldsAfter)[2][2][1] == doctest::Approx(foreYBefore).epsilon(1e-3));

    // Undo reparent restores upperId as parent.
    CHECK(session.Undo());
    CHECK(session.FindBone(forearmId)->parentId == upperId);

    // Delete parent bone (upper_arm) -> cascades and deletes child forearm together (Spine behavior).
    CHECK(session.DeleteBone(upperId) == aerig::CommandResult::Applied);
    CHECK(session.FindBone(upperId) == nullptr);
    CHECK(session.FindBone(forearmId) == nullptr);
    CHECK(session.Document().bones.size() == 1u);
    CHECK(session.FindBone(rootId) != nullptr);

    // Undo delete restores both upper_arm and forearm with their hierarchy intact.
    CHECK(session.Undo());
    CHECK(session.FindBone(upperId) != nullptr);
    REQUIRE(session.FindBone(forearmId) != nullptr);
    CHECK(session.FindBone(forearmId)->parentId == upperId);
}

TEST_CASE("Automatic binding limits weights to explicitly supplied bones and a single layer")
{
    using namespace aerig;
    RigDocument doc = MakeTestDocument();
    for (LayerId id : {10u, 20u})
    {
        auto& layer = doc.layers.emplace_back();
        layer.id = id;
        layer.width = 16;
        layer.height = 16;
        layer.rgbaPixels.resize(16u * 16u * 4u, 255);
    }
    EditorSession session(doc);
    REQUIRE(session.AutoWeightLayer(20, {2}) == CommandResult::Applied);
    REQUIRE(session.FindMeshIndexForLayer(20).has_value());
    const auto otherMesh = *session.FindMeshIndexForLayer(20);

    CHECK(session.AutoWeightLayer(10, {}) == CommandResult::Rejected);
    CHECK(session.AutoWeightLayer(99, {1}) == CommandResult::Rejected);
    CHECK(session.AutoWeightLayer(10, {99}) == CommandResult::Rejected);
    CHECK_FALSE(session.FindMeshIndexForLayer(10).has_value());

    REQUIRE(session.AutoWeightLayer(10, {1}) == CommandResult::Applied);
    REQUIRE(session.FindMeshIndexForLayer(10).has_value());
    const auto selectedMesh = *session.FindMeshIndexForLayer(10);
    CHECK(CollectMeshBoundBones(session.Document().meshes[selectedMesh]) == std::vector<BoneId>{1});
    CHECK(CollectMeshBoundBones(session.Document().meshes[otherMesh]) == std::vector<BoneId>{2});
    REQUIRE(session.Undo());
    CHECK_FALSE(session.FindMeshIndexForLayer(10).has_value());
    REQUIRE(session.Redo());

    const auto& automaticGrid = session.Document().meshes[selectedMesh];
    CHECK(automaticGrid.hullVertexCount > 4);
    CHECK(automaticGrid.vertices.size() > automaticGrid.hullVertexCount);
    REQUIRE(session.AutoWeightLayer(10, {1, 2}) == CommandResult::Applied);
    CHECK(CollectMeshBoundBones(session.Document().meshes[selectedMesh]).size() == 2u);
    CHECK(CollectMeshBoundBones(session.Document().meshes[otherMesh]) == std::vector<BoneId>{2});
    REQUIRE(session.Undo());
    CHECK(CollectMeshBoundBones(session.Document().meshes[selectedMesh]) == std::vector<BoneId>{1});
    REQUIRE(session.ResetMeshToQuadForLayer(10) == CommandResult::Applied);
    REQUIRE(session.AutoWeightLayer(10, {1, 2}, {}, true) == CommandResult::Applied);
    CHECK(session.Document().meshes[selectedMesh].hullVertexCount > 4);
    REQUIRE(session.Undo());
    CHECK(session.Document().meshes[selectedMesh].vertices.size() == 4);
    session.SetMode(EditorMode::Animate);
    CHECK(session.AutoWeightLayer(10, {2}) == CommandResult::Rejected);
}

TEST_CASE("Editor sway orders a selected chain and supports undoable settings and reversal")
{
    using namespace aerig;
    RigDocument doc = MakeTestDocument();
    doc.bones.push_back({3, "Branch", 1, {}, 40.0f});
    EditorSession session(doc);
    CHECK(session.CreateSwayConstraint({1, 2, 3}) == CommandResult::Rejected);
    CHECK(session.CreateSwayConstraint({2, 3}) == CommandResult::Rejected);
    REQUIRE(session.CreateSwayConstraint({2, 1}) == CommandResult::Applied);
    REQUIRE(session.Selection().kind == SelectionKind::SwayConstraint);
    const auto id = session.Selection().swayId;
    REQUIRE(session.FindSwayConstraint(id) != nullptr);
    auto sway = *session.FindSwayConstraint(id);
    CHECK(sway.boneIds == std::vector<BoneId>{1, 2});
    sway.motion = SwayMotion::Angular;
    sway.windAngleRadians = 0.5f;
    sway.amplitudeRadians = 0.0f;
    sway.boneIds = {2, 1};
    REQUIRE(session.SetSwayConstraint(sway) == CommandResult::Applied);
    CHECK(session.SetSwayConstraint(sway) == CommandResult::NoChange);
    const auto pose = EvaluateDocumentPoseAtTime(session.Document(), std::nullopt, 0.0);
    CHECK(pose[0].rotationRadians == doctest::Approx(0.5));
    CHECK(pose[1].rotationRadians == 0.0f);
    REQUIRE(session.Undo());
    CHECK(session.FindSwayConstraint(id)->boneIds == std::vector<BoneId>{1, 2});
    REQUIRE(session.Redo());
    REQUIRE(session.DeleteSwayConstraint(id) == CommandResult::Applied);
    CHECK(session.Selection().kind == SelectionKind::Document);
    REQUIRE(session.Undo());
    REQUIRE(session.FindSwayConstraint(id) != nullptr);
}

TEST_CASE("Baking sway preserves sampled poses in all clips and undoes as a single edit")
{
    using namespace aerig;
    RigDocument doc = MakeTestDocument();
    doc.animations.push_back({"Turn", 2.0, {}});
    auto& track = doc.animations[0].boneTracks.emplace_back();
    track.boneId = 2;
    track.translation.x = {{0.0, 2.0f}, {1.5, 4.0f}};
    track.rotationRadians = {{0.0, 0.1f}, {0.375, 0.4f}, {1.5, 0.7f}};
    EditorSession session(doc);
    REQUIRE(session.CreateSwayConstraint({1, 2}) == CommandResult::Applied);
    const auto bakeId = session.Selection().swayId;
    auto settings = *session.FindSwayConstraint(bakeId);
    settings.motion = SwayMotion::Angular;
    REQUIRE(session.SetSwayConstraint(settings) == CommandResult::Applied);
    REQUIRE(session.CreateSwayConstraint({2}) == CommandResult::Applied);
    const auto liveId = session.Selection().swayId;
    const auto expected = session.Document();
    session.SetMode(EditorMode::Animate);
    CHECK(session.BakeSwayConstraint(bakeId, 0.0, 2.0) == CommandResult::Rejected);
    REQUIRE(session.BakeSwayConstraint(bakeId, 4.0, 2.0) == CommandResult::Applied);
    CHECK_FALSE(session.FindSwayConstraint(bakeId)->enabled);
    CHECK(session.FindSwayConstraint(liveId)->enabled);
    CHECK(session.Document().animations[0].boneTracks[0].translation.x.size() == 2);
    for (const double time : {0.0, 0.25, 0.375, 0.5, 1.5})
    {
        for (std::size_t clip = 0; clip < 2; ++clip)
        {
            if (clip == 1 && time == 0.375)
            {
                continue; // Only clip 0 has an original key here.
            }
            const auto before = EvaluateDocumentPoseAtTime(expected, clip, time, AnimationPlayback::Clamp, false);
            const auto after = EvaluateDocumentPoseAtTime(
                session.Document(), clip, time, AnimationPlayback::Clamp, false);
            CHECK(after[1].rotationRadians == doctest::Approx(before[1].rotationRadians));
            CHECK(after[1].translation.x == before[1].translation.x);
        }
    }
    REQUIRE(session.Undo());
    CHECK(session.FindSwayConstraint(bakeId)->enabled);
    CHECK(session.Document().animations[0].boneTracks[0].rotationRadians.size() == 3);
    CHECK(session.Document().animations[1].boneTracks.empty());
    REQUIRE(session.Redo());
    CHECK_FALSE(session.FindSwayConstraint(bakeId)->enabled);
}

TEST_CASE("Baking a sway-only document creates a clip and retains the working pose")
{
    using namespace aerig;
    RigDocument doc = MakeTestDocument();
    doc.animations.clear();
    Transform2D local;
    local.translation = {3.0f, 4.0f};
    local.rotationRadians = 0.625f;
    doc.currentPose = {{2, local}};
    EditorSession session(doc);
    REQUIRE(session.CreateSwayConstraint({2}) == CommandResult::Applied);
    const auto id = session.Selection().swayId;
    const auto before = EvaluateDocumentPoseAtTime(session.Document(), std::nullopt, 0.25);
    REQUIRE(session.BakeSwayConstraint(id, 4.0, 1.75) == CommandResult::Applied);
    REQUIRE(session.Document().animations.size() == 1);
    const auto after = EvaluateDocumentPoseAtTime(session.Document(), 0, 0.25);
    CHECK(after[1].translation.x == before[1].translation.x);
    CHECK(after[1].rotationRadians == doctest::Approx(before[1].rotationRadians));
    CHECK(after[1].translation.y == doctest::Approx(before[1].translation.y));
    CHECK(after[1].scale.x == doctest::Approx(before[1].scale.x));
    CHECK(after[1].shearRadians.y == doctest::Approx(before[1].shearRadians.y));
    REQUIRE(session.Undo());
    CHECK(session.Document().animations.empty());
    CHECK(session.Document().currentPose.size() == 1);
}

TEST_CASE("EditorSession mesh generation and manual vertex editing support undo/redo")
{
    aerig::EditorSession session;

    aerig::ImageLayer layer;
    layer.name = "sleeve";
    layer.width = 64;
    layer.height = 64;
    layer.position = {100.0f, 50.0f};
    layer.rgbaPixels.assign(64u * 64u * 4u, 255);
    REQUIRE(session.AddImageLayer(layer) == aerig::CommandResult::Applied);
    const aerig::LayerId layerId = session.Document().layers[0].id;

    std::size_t meshIdx = 999;
    REQUIRE(session.GenerateMeshForLayer(layerId, {}, &meshIdx) == aerig::CommandResult::Applied);
    REQUIRE(meshIdx == 0);
    CHECK(session.Selection().kind == aerig::SelectionKind::Mesh);
    CHECK(session.Selection().index == 0);

    const std::size_t initialVerts = session.Document().meshes[0].vertices.size();
    CHECK(initialVerts >= 4u);
    CHECK(session.Document().meshes[0].triangleIndices.size() >= 6u);

    // Add vertex, move vertex, remove vertex.
    CHECK(session.AddMeshVertex(0, {132.0f, 82.0f}) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].vertices.size() == initialVerts + 1);

    CHECK(session.MoveMeshVertex(0, initialVerts, {140.0f, 90.0f}) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].vertices[initialVerts].position.x == doctest::Approx(140.0f));

    CHECK(session.RemoveMeshVertex(0, initialVerts) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].vertices.size() == initialVerts);

    // Undo restores the removed vertex.
    CHECK(session.Undo());
    CHECK(session.Document().meshes[0].vertices.size() == initialVerts + 1);

    CHECK(session.SetMeshDeformationMode(0, aerig::DeformationMode::BonesThenPins) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].deformationMode == aerig::DeformationMode::BonesThenPins);

    // Spine 描绘命令保留变形模式并支持撤销/重做。
    aerig::SpineTraceParams traceParams;
    traceParams.detail = 50.0f;
    traceParams.concavity = 40.0f;
    traceParams.refinement = 30.0f;
    traceParams.alphaThreshold = 8;
    traceParams.paddingPx = 2;
    REQUIRE(session.TraceMeshForLayer(layerId, traceParams, &meshIdx) == aerig::CommandResult::Applied);
    CHECK(meshIdx == 0);
    CHECK(session.Document().meshes[0].deformationMode == aerig::DeformationMode::BonesThenPins);
    CHECK(session.Document().meshes[0].hullVertexCount >= 3u);
    CHECK(session.Undo());
    CHECK(session.Redo());

    // Spine Reset to 4-vertex quad + InsertHullVertex on boundary edge.
    REQUIRE(session.ResetMeshToQuadForLayer(layerId) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].vertices.size() == 4u);
    CHECK(session.Document().meshes[0].hullVertexCount == 4u);

    // One-click interior vertex generation preserves hullVertexCount and is undoable.
    REQUIRE(session.GenerateInteriorMeshVertices(0, 20.0f) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].vertices.size() > 4u);
    CHECK(session.Document().meshes[0].hullVertexCount == 4u);
    CHECK(session.Undo());
    CHECK(session.Document().meshes[0].vertices.size() == 4u);

    REQUIRE(session.InsertHullVertex(0, 0, {132.0f, 50.0f}) == aerig::CommandResult::Applied);
    CHECK(session.Document().meshes[0].vertices.size() == 5u);
    CHECK(session.Document().meshes[0].hullVertexCount == 5u);
    CHECK(session.Document().meshes[0].triangleIndices.size() >= 9u);

    // T3.3 AutoWeight, SetMeshVertexWeights, SmoothMeshWeights, UnbindBoneFromMesh + Undo/Redo.
    aerig::BoneId boneA = aerig::kNoBone;
    aerig::BoneId boneB = aerig::kNoBone;
    REQUIRE(session.CreateBone("upper", aerig::kNoBone, {{100.0f, 82.0f}, 0.0f, {1.0f, 1.0f}, {}}, 32.0f, &boneA) ==
            aerig::CommandResult::Applied);
    REQUIRE(session.CreateBone("lower", boneA, {{32.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}}, 32.0f, &boneB) ==
            aerig::CommandResult::Applied);

    REQUIRE(session.AutoWeightMesh(0, {boneA, boneB}) == aerig::CommandResult::Applied);
    CHECK(aerig::CollectMeshBoundBones(session.Document().meshes[0]).size() == 2u);

    // Smooth + Unbind + Undo restores boneB weights.
    CHECK(session.SmoothMeshWeights(0, 0.5f) == aerig::CommandResult::Applied);
    REQUIRE(session.UnbindBoneFromMesh(0, boneB) == aerig::CommandResult::Applied);
    CHECK(aerig::CollectMeshBoundBones(session.Document().meshes[0]) == std::vector<aerig::BoneId>{boneA});

    REQUIRE(session.Undo());
    CHECK(aerig::CollectMeshBoundBones(session.Document().meshes[0]).size() == 2u);

    // T3.4 Pose & IK commands + Undo/Redo.
    std::uint32_t ikId = 0;
    REQUIRE(session.CreateIkConstraint("arm_IK", {boneA, boneB}, {164.0f, 82.0f}, true, &ikId) ==
            aerig::CommandResult::Applied);
    REQUIRE(ikId != 0);
    CHECK(session.Selection().kind == aerig::SelectionKind::IkConstraint);
    CHECK(session.Selection().ikId == ikId);

    CHECK(session.SetIkTargetPosition(ikId, {132.0f, 114.0f}) == aerig::CommandResult::Applied);
    CHECK(session.SetIkBendDirection(ikId, false) == aerig::CommandResult::Applied);
    CHECK(session.SetIkMix(ikId, 0.75f) == aerig::CommandResult::Applied);
    CHECK(session.SetIkEnabled(ikId, false) == aerig::CommandResult::Applied);

    const aerig::IkConstraint* ik = session.FindIkConstraint(ikId);
    REQUIRE(ik != nullptr);
    CHECK(ik->targetPosition.x == doctest::Approx(132.0f));
    CHECK(ik->bendPositive == false);
    CHECK(ik->mix == doctest::Approx(0.75f));
    CHECK(ik->enabled == false);

    aerig::Transform2D posed;
    posed.translation = {100.0f, 82.0f};
    posed.rotationRadians = 0.5f;
    CHECK(session.SetBonePose(boneA, posed) == aerig::CommandResult::Applied);
    CHECK(session.Document().currentPose.size() == 1u);

    CHECK(session.ResetPose() == aerig::CommandResult::Applied);
    CHECK(session.Document().currentPose.empty());

    CHECK(session.DeleteIkConstraint(ikId) == aerig::CommandResult::Applied);
    CHECK(session.Document().ikConstraints.empty());
    CHECK(session.Undo());
    CHECK(session.Document().ikConstraints.size() == 1u);

    // Layer scale + FitLayersToCanvas (oversized layer scales uniformly and centers in canvas).
    aerig::ImageLayer hugeLayer;
    hugeLayer.name = "poster_oversized";
    hugeLayer.width = 200;
    hugeLayer.height = 100;
    hugeLayer.position = {-50.0f, -25.0f};
    hugeLayer.rgbaPixels.assign(200u * 100u * 4u, 255);
    REQUIRE(session.AddImageLayer(hugeLayer) == aerig::CommandResult::Applied);
    const aerig::LayerId hugeId = session.Document().layers.back().id;

    REQUIRE(session.FitLayersToCanvas({hugeId}, 100.0f, 50.0f) == aerig::CommandResult::Applied);
    const aerig::ImageLayer* fitted = session.FindLayer(hugeId);
    REQUIRE(fitted != nullptr);
    CHECK(fitted->scale.x == doctest::Approx(0.5f).epsilon(1e-3f));
    CHECK(fitted->scale.y == doctest::Approx(0.5f).epsilon(1e-3f));
    CHECK(fitted->position.x == doctest::Approx(0.0f).epsilon(1e-2f));
    CHECK(fitted->position.y == doctest::Approx(0.0f).epsilon(1e-2f));

    CHECK(session.Undo());
    CHECK(session.FindLayer(hugeId)->scale.x == doctest::Approx(1.0f));

    REQUIRE(session.SetLayerRotation(hugeId, 0.75f) == aerig::CommandResult::Applied);
    CHECK(session.FindLayer(hugeId)->rotationRadians == doctest::Approx(0.75f));
    CHECK(session.Undo());
    CHECK(session.FindLayer(hugeId)->rotationRadians == doctest::Approx(0.0f));

    // T4.1 Animation clips & keyframe commands + Undo/Redo.
    std::size_t clipIdx = 999;
    REQUIRE(session.CreateAnimationClip("walk", 1.0, &clipIdx) == aerig::CommandResult::Applied);
    REQUIRE(clipIdx == 0);
    CHECK(session.RenameAnimationClip(clipIdx, "walk_cycle") == aerig::CommandResult::Applied);
    CHECK(session.SetAnimationDuration(clipIdx, 1.5) == aerig::CommandResult::Applied);

    aerig::Transform2D t0{{100.0f, 82.0f}, 0.0f, {1.0f, 1.0f}, {}};
    aerig::Transform2D t1{{100.0f, 82.0f}, 1.0f, {1.0f, 1.0f}, {}};
    REQUIRE(session.SetBoneTransformKeyframes(clipIdx, boneA, 0.0, t0) == aerig::CommandResult::Applied);
    REQUIRE(session.SetBoneTransformKeyframes(clipIdx, boneA, 0.5, t1) == aerig::CommandResult::Applied);
    REQUIRE(session.Document().animations[clipIdx].boneTracks.size() == 1u);
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians.size() == 2u);

    // Move keyframe from 0.5s -> 1.0s, then delete, then Undo restores it.
    REQUIRE(session.MoveBoneKeyframeTime(clipIdx, boneA, aerig::BoneChannelKind::Rotate, 0.5, 1.0) ==
            aerig::CommandResult::Applied);
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians[1].timeSeconds == doctest::Approx(1.0));
    REQUIRE(session.DeleteAllBoneKeyframesAtTime(clipIdx, boneA, 1.0) == aerig::CommandResult::Applied);
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians.size() == 1u);
    CHECK(session.Undo());
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians.size() == 2u);

    // T4.2 Graph Editor 2D keyframe edit + Bezier curve edit + Undo.
    REQUIRE(session.EditBoneKeyframe2D(clipIdx, boneA, aerig::BoneChannelKind::Rotate, 1.0, 0.75, 1.5f) ==
            aerig::CommandResult::Applied);
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians[1].timeSeconds == doctest::Approx(0.75));
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians[1].value == doctest::Approx(1.5f));

    aerig::AnimationCurve overshoot{aerig::AnimationInterpolation::CubicBezier, 0.3f, 0.0f, 0.55f, 1.35f};
    REQUIRE(session.SetBoneKeyframeCurve(clipIdx, boneA, aerig::BoneChannelKind::Rotate, 0.0, overshoot) ==
            aerig::CommandResult::Applied);
    CHECK(session.Document().animations[clipIdx].boneTracks[0].rotationRadians[0].outgoing.y2 == doctest::Approx(1.35f));

    // Regression: keying a bone must clear any stale currentPose override so the bone doesn't snap back.
    aerig::Transform2D stalePose{{100.0f, 82.0f}, -0.8f, {1.0f, 1.0f}, {}};
    REQUIRE(session.SetBonePose(boneA, stalePose) == aerig::CommandResult::Applied);
    REQUIRE(!session.Document().currentPose.empty());
    aerig::Transform2D newKeyPose{{130.0f, 95.0f}, 0.6f, {1.0f, 1.0f}, {}};
    REQUIRE(session.SetBoneTransformKeyframes(clipIdx, boneA, 0.5, newKeyPose) == aerig::CommandResult::Applied);
    const bool stillInCurrentPose = std::any_of(
        session.Document().currentPose.begin(),
        session.Document().currentPose.end(),
        [boneA](const aerig::BonePose& p) { return p.boneId == boneA; });
    CHECK_FALSE(stillInCurrentPose);
}

TEST_CASE("EditorSession pin editing, vertex stiffness/overlap brushes, and pin keyframes work with undo")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.meshes[0].vertices = {
        {{0.0f, 0.0f}, {0.0f, 0.0f}},
        {{20.0f, 0.0f}, {1.0f, 0.0f}},
        {{0.0f, 20.0f}, {0.0f, 1.0f}},
    };
    doc.meshes[0].triangleIndices = {0, 1, 2};
    EditorSession session(std::move(doc));

    // Add Position pin: switches unweighted mesh from BonesOnly to PinsOnly and selects the pin.
    PinId p1 = kNoPin;
    REQUIRE(session.AddPin(0, PinKind::Position, {5.0f, 5.0f}, &p1) == CommandResult::Applied);
    CHECK(p1 == 1);
    CHECK(session.Document().meshes[0].deformationMode == DeformationMode::PinsOnly);
    CHECK(session.Selection().kind == SelectionKind::Pin);
    CHECK(session.Selection().pinId == p1);

    // Undo restores BonesOnly and removes pin.
    REQUIRE(session.Undo());
    CHECK(session.Document().meshes[0].pins.empty());
    CHECK(session.Document().meshes[0].deformationMode == DeformationMode::BonesOnly);
    REQUIRE(session.Redo());
    CHECK(session.Document().meshes[0].pins.size() == 1);

    // Paint vertex stiffness & overlap depth (Setup only).
    REQUIRE(session.SetMeshVertexStiffness(0, {0.0f, 5.0f, 10.0f}) == CommandResult::Applied);
    CHECK(session.SetMeshVertexStiffness(0, {0.0f, -1.0f, 2.0f}) == CommandResult::Rejected);
    REQUIRE(session.SetMeshVertexOverlapDepth(0, {0.0f, -2.0f, 3.0f}) == CommandResult::Applied);

    // Animate mode: move pin target, keyframe it, reset targets, delete keyframe.
    session.SetMode(EditorMode::Animate);
    Pin posed = *session.FindPin(0, p1);
    posed.targetPosition = {35.0f, 15.0f};
    REQUIRE(session.SetPinProperties(0, posed) == CommandResult::Applied);
    CHECK(session.FindPin(0, p1)->targetPosition.x == doctest::Approx(35.0f));
    REQUIRE(session.SetPinKeyframe(0, 0, p1, 0.5, {40.0f, 25.0f}, 0.3f, 1.2f) == CommandResult::Applied);
    CHECK(session.Document().animations[0].pinTracks.size() == 1);
    REQUIRE(session.ResetMeshPinTargets(0) == CommandResult::Applied);
    CHECK(session.FindPin(0, p1)->targetPosition.x == doctest::Approx(5.0f));
    REQUIRE(session.DeletePinKeyframe(0, 0, p1, 0.5) == CommandResult::Applied);
    CHECK(session.Document().animations[0].pinTracks.empty());

    // DeletePin rejected in Animate, allowed in Setup.
    CHECK(session.DeletePin(0, p1) == CommandResult::Rejected);
    session.SetMode(EditorMode::Setup);
    REQUIRE(session.DeletePin(0, p1) == CommandResult::Applied);
    CHECK(session.Document().meshes[0].pins.empty());
}

TEST_CASE("EditorSession pin sway/physics editing prepares and invalidates pinPhysicsCaches with undo")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.meshes[0].vertices = {
        {{0.0f, 0.0f}, {0.0f, 0.0f}},
        {{20.0f, 0.0f}, {1.0f, 0.0f}},
        {{0.0f, 20.0f}, {0.0f, 1.0f}},
    };
    doc.meshes[0].triangleIndices = {0, 1, 2};
    EditorSession session(std::move(doc));

    BoneId rootBone = kNoBone;
    REQUIRE(session.CreateBone("Root", kNoBone, {{0.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}}, 40.0f, &rootBone) ==
            CommandResult::Applied);
    PinId pinId = kNoPin;
    REQUIRE(session.AddPin(0, PinKind::Position, {20.0f, 0.0f}, &pinId) == CommandResult::Applied);

    Pin updatedPin = *session.FindPin(0, pinId);
    updatedPin.boneId = rootBone;
    updatedPin.sway.enabled = true;
    updatedPin.sway.amplitudePx = 12.0f;
    updatedPin.physics.enabled = true;
    updatedPin.physics.inertia = 0.85f;
    updatedPin.physics.strength = 90.0f;
    REQUIRE(session.SetPinProperties(0, updatedPin) == CommandResult::Applied);
    CHECK(session.FindPin(0, pinId)->sway.enabled);
    CHECK(session.FindPin(0, pinId)->physics.enabled);

    session.SetMode(EditorMode::Animate);
    Transform2D t0{{0.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}};
    Transform2D t1{{50.0f, 0.0f}, 0.0f, {1.0f, 1.0f}, {}};
    REQUIRE(session.SetBoneTransformKeyframes(0, rootBone, 0.0, t0) == CommandResult::Applied);
    REQUIRE(session.SetBoneTransformKeyframes(0, rootBone, 0.5, t1) == CommandResult::Applied);
    REQUIRE(session.SetBoneTransformKeyframes(0, rootBone, 1.0, t0) == CommandResult::Applied);

    CHECK(session.PreparePhysicsCachesForApply(true) == 0u);
    REQUIRE(session.Document().pinPhysicsCaches.size() == 1u);
    CHECK(session.Document().pinPhysicsCaches[0]->looping);

    // Editing a pin parameter invalidates pinPhysicsCaches, and Undo restores it cleanly.
    Pin tweaked = *session.FindPin(0, pinId);
    tweaked.physics.damping = 4.0f;
    REQUIRE(session.SetPinProperties(0, tweaked) == CommandResult::Applied);
    CHECK(session.Document().pinPhysicsCaches.empty());
    REQUIRE(session.Undo());
    CHECK(session.FindPin(0, pinId)->physics.damping == doctest::Approx(7.0f));
}

TEST_CASE("EditorSession ApplyPinChainAutoSway builds root-to-tip wave and ClearMeshPinSway undoes cleanly")
{
    using namespace aerig;
    auto doc = MakeTestDocument();
    doc.meshes[0].vertices = {
        {{0.0f, 0.0f}, {0.0f, 0.0f}},
        {{100.0f, 0.0f}, {1.0f, 0.0f}},
        {{0.0f, 100.0f}, {0.0f, 1.0f}},
    };
    doc.meshes[0].triangleIndices = {0, 1, 2};
    EditorSession session(std::move(doc));

    PinId rootId = kNoPin;
    PinId midId = kNoPin;
    PinId tipId = kNoPin;
    REQUIRE(session.AddPin(0, PinKind::Position, {10.0f, 10.0f}, &rootId) == CommandResult::Applied);
    REQUIRE(session.AddPin(0, PinKind::Position, {50.0f, 10.0f}, &midId) == CommandResult::Applied);
    REQUIRE(session.AddPin(0, PinKind::Bend, {90.0f, 10.0f}, &tipId) == CommandResult::Applied);

    PinChainSwayConfig cfg;
    cfg.frequencyHz = 1.5f;
    cfg.tipAmplitudePx = 24.0f;
    cfg.delayRadiansPerStep = 0.8f;
    cfg.falloffExponent = 1.5f;
    cfg.fixRoot = true;
    REQUIRE(session.ApplyPinChainAutoSway(0, rootId, cfg) == CommandResult::Applied);

    const Pin* rootPin = session.FindPin(0, rootId);
    const Pin* midPin = session.FindPin(0, midId);
    const Pin* tipPin = session.FindPin(0, tipId);
    REQUIRE(rootPin != nullptr);
    REQUIRE(midPin != nullptr);
    REQUIRE(tipPin != nullptr);

    CHECK_FALSE(rootPin->sway.enabled);
    CHECK(midPin->sway.enabled);
    CHECK(tipPin->sway.enabled);
    CHECK(tipPin->sway.amplitudePx > midPin->sway.amplitudePx);
    CHECK(tipPin->sway.amplitudePx == doctest::Approx(24.0f));
    CHECK(tipPin->sway.phaseRadians < midPin->sway.phaseRadians);
    CHECK(midPin->sway.angleRadians == doctest::Approx(std::numbers::pi_v<float> * 0.5f).epsilon(1e-4));

    REQUIRE(session.ClearMeshPinSway(0) == CommandResult::Applied);
    CHECK_FALSE(session.FindPin(0, midId)->sway.enabled);
    CHECK_FALSE(session.FindPin(0, tipId)->sway.enabled);
    REQUIRE(session.Undo());
    CHECK(session.FindPin(0, tipId)->sway.enabled);
    REQUIRE(session.Redo());
    CHECK_FALSE(session.FindPin(0, tipId)->sway.enabled);
}

TEST_CASE("EditorSession ApplyHostLayers imports transformed precomp layers and refreshes pixels preserving weights")
{
    using namespace aerig;
    EditorSession session;

    auto makeSolidLayer = [](const std::string& name, std::uint32_t w, std::uint32_t h,
                             Vec2 pos, Vec2 scale, float rot, std::uint8_t r, std::uint8_t g) {
        ImageLayer layer;
        layer.name = name;
        layer.width = w;
        layer.height = h;
        layer.position = pos;
        layer.scale = scale;
        layer.rotationRadians = rot;
        layer.opacity = 0.85f;
        layer.visible = true;
        layer.rgbaPixels.resize(static_cast<std::size_t>(w) * h * 4u);
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i)
        {
            layer.rgbaPixels[i * 4 + 0] = r;
            layer.rgbaPixels[i * 4 + 1] = g;
            layer.rgbaPixels[i * 4 + 2] = 0;
            layer.rgbaPixels[i * 4 + 3] = 255;
        }
        return layer;
    };

    PsdApplySummary summary;
    std::vector<LayerId> addedIds;
    std::vector<ImageLayer> initial = {
        makeSolidLayer("BG_FX", 1920, 1080, {10.0f, 20.0f}, {1.5f, 1.25f}, 0.3f, 200, 10),
        makeSolidLayer("Arm_FX", 6, 10, {100.0f, 50.0f}, {1.0f, 1.0f}, -0.2f, 20, 220),
    };
    for (int i = 2; i < 8; ++i)
    {
        initial.push_back(makeSolidLayer("Effect_" + std::to_string(i), 1280, 720,
                                         {10.0f, 20.0f}, {1.0f, 1.0f}, 0.0f, 200, 10));
    }
    REQUIRE(session.ApplyHostLayers(std::move(initial), true, "导入 AE 预合成图层", &summary, &addedIds) ==
            CommandResult::Applied);
    CHECK(summary.addedCount == 8u);
    CHECK(summary.updatedCount == 0u);
    REQUIRE(addedIds.size() == 8u);
    REQUIRE(session.Document().layers.size() == 8u);
    CHECK(session.Document().layers[0].scale.x == doctest::Approx(1.5f));
    CHECK(session.Document().layers[1].rotationRadians == doctest::Approx(-0.2f));

    // Attach a bone + auto-weighted mesh to Arm_FX.
    BoneId boneId = kNoBone;
    REQUIRE(session.CreateBone("Arm", kNoBone, {{100.0f, 55.0f}, 0.0f, {1.0f, 1.0f}, {}}, 20.0f, &boneId) ==
            CommandResult::Applied);
    REQUIRE(session.AutoWeightLayer(addedIds[1], {boneId}, AutoWeightParams{}, false) == CommandResult::Applied);
    REQUIRE(session.Document().meshes.size() == 1u);
    const std::size_t origMeshVerts = session.Document().meshes[0].vertices.size();

    // Refresh matching layer with updated size & applied effect pixels; existing mesh/weights stay intact.
    std::vector<ImageLayer> refreshed = {
        makeSolidLayer("Glow_FX", 8, 8, {10.0f, 20.0f}, {1.0f, 1.0f}, 0.0f, 90, 120),
        makeSolidLayer("Arm_FX", 12, 14, {98.0f, 48.0f}, {1.0f, 1.0f}, 0.0f, 99, 180),
        makeSolidLayer("Glow_FX", 8, 8, {10.0f, 20.0f}, {1.0f, 1.0f}, 0.0f, 90, 120),
    };
    REQUIRE(session.ApplyHostLayers(std::move(refreshed), true, "刷新 AE 预合成图层", &summary) ==
            CommandResult::Applied);
    CHECK(summary.addedCount == 2u);
    CHECK(summary.updatedCount == 1u);
    REQUIRE(session.Document().layers.size() == 10u);
    CHECK(session.Document().layers[8].name == "Glow_FX");
    CHECK(session.Document().layers[9].name == "Glow_FX");
    CHECK(session.Document().layers[1].width == 12u);
    CHECK(session.Document().layers[1].height == 14u);
    CHECK(session.Document().layers[1].rgbaPixels[0] == 99);
    CHECK(session.Document().layers[1].rotationRadians == doctest::Approx(-0.2f));
    REQUIRE(session.Document().meshes.size() == 1u);
    CHECK(session.Document().meshes[0].vertices.size() >= 4u);
    CHECK(session.Document().meshes[0].vertices[0].weights[0].boneId == boneId);

    // Undo restores prior pre-refresh pixel snapshot cleanly.
    REQUIRE(session.Undo());
    REQUIRE(session.Document().layers.size() == 8u);
    CHECK(session.Document().layers[1].width == 6u);
    CHECK(session.Document().layers[1].rgbaPixels[0] == 20);
}

TEST_CASE("EditorSession layer transform keyframes evaluate, serialize v18 and undo/redo")
{
    using namespace aerig;
    EditorSession session;

    ImageLayer layer;
    layer.name = "HeroLayer";
    layer.width = 100;
    layer.height = 100;
    layer.position = {10.0f, 20.0f};
    layer.scale = {1.0f, 1.0f};
    layer.rotationRadians = 0.0f;
    layer.rgbaPixels.assign(100u * 100u * 4u, 255u);
    REQUIRE(session.AddImageLayer(std::move(layer)) == CommandResult::Applied);
    const LayerId lid = session.Document().layers[0].id;

    std::size_t clipIdx = 0;
    REQUIRE(session.CreateAnimationClip("LayerAnim", 2.0, &clipIdx) == CommandResult::Applied);
    REQUIRE(session.SetLayerTransformKeyframes(
                clipIdx, lid, 0.0, {10.0f, 20.0f}, 0.0f, {1.0f, 1.0f}, true, true, true, AnimationInterpolation::Linear) ==
            CommandResult::Applied);
    REQUIRE(session.SetLayerTransformKeyframes(
                clipIdx, lid, 2.0, {110.0f, 220.0f}, 2.0f, {2.0f, 3.0f}, true, true, true, AnimationInterpolation::Linear) ==
            CommandResult::Applied);

    const auto mid = EvaluateLayerTransformAtTime(session.Document(), session.Document().layers[0], clipIdx, 1.0,
                                                  AnimationPlayback::Clamp);
    CHECK(mid.position.x == doctest::Approx(60.0f));
    CHECK(mid.position.y == doctest::Approx(120.0f));
    CHECK(mid.rotationRadians == doctest::Approx(1.0f));
    CHECK(mid.scale.x == doctest::Approx(1.5f));
    CHECK(mid.scale.y == doctest::Approx(2.0f));

    // Also add Rotate and Scale pins and verify v18 roundtrip
    Mesh m;
    m.name = "PinMesh";
    m.layerId = lid;
    m.vertices = {{{0, 0}, {0, 0}}, {{100, 0}, {1, 0}}, {{0, 100}, {0, 1}}};
    m.triangleIndices = {0, 1, 2};
    m.pins = {
        {.id = 1, .name = "R", .kind = PinKind::Rotate, .position = {20, 20}, .rotationRadians = 0.5f},
        {.id = 2, .name = "S", .kind = PinKind::Scale, .position = {40, 40}, .scale = 1.5f},
    };
    RigDocument docCopy = session.Document();
    docCopy.meshes.push_back(m);
    const auto bytes = SerializeDocument(docCopy);
    REQUIRE(bytes.has_value());
    const auto restored = DeserializeDocument(*bytes);
    REQUIRE(restored.document.has_value());
    REQUIRE(restored.document->animations[0].layerTracks.size() == 1u);
    CHECK(restored.document->animations[0].layerTracks[0].layerId == lid);
    CHECK(restored.document->meshes[0].pins[0].kind == PinKind::Rotate);
    CHECK(restored.document->meshes[0].pins[1].kind == PinKind::Scale);

    // Undo / delete layer keyframes
    REQUIRE(session.DeleteAllLayerKeyframesAtTime(clipIdx, lid, 2.0) == CommandResult::Applied);
    const auto afterDel = EvaluateLayerTransformAtTime(session.Document(), session.Document().layers[0], clipIdx, 1.0,
                                                       AnimationPlayback::Clamp);
    CHECK(afterDel.position.x == doctest::Approx(10.0f));
    REQUIRE(session.Undo());
    const auto afterUndo = EvaluateLayerTransformAtTime(session.Document(), session.Document().layers[0], clipIdx, 1.0,
                                                        AnimationPlayback::Clamp);
    CHECK(afterUndo.position.x == doctest::Approx(60.0f));
}

TEST_CASE("ApplyPinChainAutoSway with explicit selected pins only affects selected subset")
{
    using namespace aerig;
    RigDocument doc;
    Mesh m;
    m.name = "Ribbon";
    m.vertices = {{{0, 0}, {0, 0}}, {{200, 0}, {1, 0}}, {{200, 200}, {1, 1}}, {{0, 200}, {0, 1}}};
    m.triangleIndices = {0, 1, 2, 0, 2, 3};
    doc.meshes.push_back(m);

    EditorSession session(doc);
    PinId p1 = kNoPin, p2 = kNoPin, p3 = kNoPin, p4 = kNoPin;
    REQUIRE(session.AddPin(0, PinKind::Position, {10.0f, 10.0f}, &p1) == CommandResult::Applied);
    REQUIRE(session.AddPin(0, PinKind::Position, {10.0f, 60.0f}, &p2) == CommandResult::Applied);
    REQUIRE(session.AddPin(0, PinKind::Position, {10.0f, 110.0f}, &p3) == CommandResult::Applied);
    REQUIRE(session.AddPin(0, PinKind::Position, {150.0f, 10.0f}, &p4) == CommandResult::Applied);

    PinChainSwayConfig cfg;
    cfg.fixRoot = true;
    cfg.tipAmplitudePx = 24.0f;

    // Only select p2 -> p3; p1 and p4 must remain without sway!
    REQUIRE(session.ApplyPinChainAutoSway(0, p2, cfg, {p2, p3}) == CommandResult::Applied);
    CHECK_FALSE(session.FindPin(0, p1)->sway.enabled);
    CHECK_FALSE(session.FindPin(0, p2)->sway.enabled); // fixRoot=true fixes first selected pin
    CHECK(session.FindPin(0, p3)->sway.enabled);
    CHECK(session.FindPin(0, p3)->sway.amplitudePx == doctest::Approx(24.0f));
    CHECK_FALSE(session.FindPin(0, p4)->sway.enabled);
}

TEST_CASE("ApplyHostLayers refresh with expanded glow bounds aligns layer, expands mesh, and transfers weights and pins")
{
    using namespace aerig;
    EditorSession session;

    // Initial 64x64 opaque square at (100, 100)
    ImageLayer orig;
    orig.name = "Arm";
    orig.width = 64;
    orig.height = 64;
    orig.position = {100.0f, 100.0f};
    orig.rgbaPixels.assign(64u * 64u * 4u, 255);
    REQUIRE(session.ApplyHostLayers({orig}, false) == CommandResult::Applied);
    const LayerId lid = session.Document().layers[0].id;

    // Create bone + auto-weight + add pin
    BoneId boneId = kNoBone;
    REQUIRE(session.CreateBone("arm_bone", kNoBone, {{132.0f, 132.0f}, 0.0f, {1.0f, 1.0f}, {}}, 40.0f, &boneId) ==
            CommandResult::Applied);
    REQUIRE(session.AutoWeightLayer(lid, {boneId}) == CommandResult::Applied);
    PinId pinId = kNoPin;
    REQUIRE(session.AddPin(0, PinKind::Position, {132.0f, 132.0f}, &pinId) == CommandResult::Applied);

    // Simulate adding AE Glow: bounds expand outward by 20px on every side -> 104x104 at (80, 80)
    ImageLayer glowed;
    glowed.name = "Arm";
    glowed.width = 104;
    glowed.height = 104;
    glowed.position = {80.0f, 80.0f};
    glowed.rgbaPixels.assign(104u * 104u * 4u, 255);

    PsdApplySummary summary;
    REQUIRE(session.ApplyHostLayers({glowed}, true, "刷新 AE 预合成图层", &summary) == CommandResult::Applied);
    CHECK(summary.updatedCount == 1u);
    CHECK(summary.addedCount == 0u);
    CHECK(session.Document().layers[0].width == 104u);
    CHECK(session.Document().layers[0].height == 104u);
    CHECK(session.Document().layers[0].position.x == doctest::Approx(80.0f));
    CHECK(session.Document().layers[0].position.y == doctest::Approx(80.0f));

    // Mesh expanded to cover glow halo, preserved pin, and transferred bone weights to all vertices!
    const Mesh& mesh = session.Document().meshes[0];
    REQUIRE(mesh.pins.size() == 1u);
    CHECK(mesh.pins[0].id == pinId);
    float minX = 1e9f, maxX = -1e9f;
    bool allWeighted = !mesh.vertices.empty();
    for (const Vertex& v : mesh.vertices)
    {
        minX = std::min(minX, v.position.x);
        maxX = std::max(maxX, v.position.x);
        if (v.weights[0].boneId != boneId || v.weights[0].weight < 0.99f)
        {
            allWeighted = false;
        }
    }
    CHECK(minX <= 82.0f);
    CHECK(maxX >= 182.0f);
    CHECK(allWeighted);
}

TEST_CASE("EditorSession Slot, Skin, Attachment, and DrawOrder commands support Undo/Redo")
{
    using namespace aerig;
    EditorSession session;

    ImageLayer layer;
    layer.name = "Sword";
    layer.width = 32;
    layer.height = 64;
    layer.position = {10.0f, 20.0f};
    layer.rgbaPixels.assign(32u * 64u * 4u, 255u);
    REQUIRE(session.AddImageLayer(std::move(layer)) == CommandResult::Applied);
    const LayerId lid = session.Document().layers[0].id;

    const SlotId s1 = session.CreateSlotFromLayer(lid);
    REQUIRE(s1 != kNoSlot);
    CHECK(session.Selection().kind == SelectionKind::Slot);
    CHECK(session.Selection().slotId == s1);
    REQUIRE(session.Document().slots.size() == 1u);
    REQUIRE(session.Document().skins.size() == 1u);
    CHECK(session.Document().skins[0].name == "default");

    const SlotId s2 = session.CreateSlot("Shield");
    REQUIRE(s2 != kNoSlot);
    REQUIRE(session.Document().slots.size() == 2u);
    CHECK(session.Document().slots[0].id == s1);
    CHECK(session.Document().slots[1].id == s2);

    // Reorder draw order + Undo
    REQUIRE(session.MoveSlotOrder(s1, 1) == CommandResult::Applied);
    CHECK(session.Document().slots[0].id == s2);
    CHECK(session.Document().slots[1].id == s1);
    REQUIRE(session.Undo());
    CHECK(session.Document().slots[0].id == s1);

    // Skins + multi-skin activation + attachment keyframes + DrawOrder keyframes
    REQUIRE(session.CreateSkin("gold") == CommandResult::Applied);
    REQUIRE(session.SetActiveSkins({"gold"}) == CommandResult::Applied);
    CHECK(session.Document().activeSkinNames == std::vector<std::string>{"gold"});

    std::size_t clipIdx = 0;
    REQUIRE(session.CreateAnimationClip("Swap", 1.0, &clipIdx) == CommandResult::Applied);
    REQUIRE(session.SetSlotAttachmentKeyframe(clipIdx, s1, 0.5, "") == CommandResult::Applied);
    REQUIRE(session.SetSlotColorKeyframe(clipIdx, s1, 0.5, {1.0f, 0.5f, 0.25f, 0.75f}, ColorRgb{0.1f, 0.2f, 0.3f}) ==
            CommandResult::Applied);
    REQUIRE(session.SetDrawOrderKeyframe(clipIdx, 0.5, {{s1, 1}}) == CommandResult::Applied);
    REQUIRE(session.Document().animations[clipIdx].slotTracks.size() == 1u);
    REQUIRE(session.Document().animations[clipIdx].drawOrderKeys.size() == 1u);

    // Delete slot cleans up tracks and sanitizes selection
    session.SelectSlot(s1);
    REQUIRE(session.DeleteSlot(s1) == CommandResult::Applied);
    CHECK(session.Selection().kind == SelectionKind::Document);
    CHECK(session.Document().slots.size() == 1u);
    CHECK(session.Document().animations[clipIdx].slotTracks.empty());
    REQUIRE(session.Undo());
    CHECK(session.Document().slots.size() == 2u);
}

TEST_CASE("EditorSession Stage S2 commands (TransformMode, Transform/Path constraints, Events, Deform) support Undo/Redo")
{
    using namespace aerig;
    EditorSession session;

    BoneId b1 = kNoBone;
    BoneId b2 = kNoBone;
    REQUIRE(session.CreateBone("root", kNoBone, {{0.0f, 0.0f}}, 50.0f, &b1) == CommandResult::Applied);
    REQUIRE(session.CreateBone("child", b1, {{50.0f, 0.0f}}, 50.0f, &b2) == CommandResult::Applied);

    REQUIRE(session.SetBoneTransformMode(b2, BoneTransformMode::NoScaleOrReflection) == CommandResult::Applied);
    CHECK(session.FindBone(b2)->transformMode == BoneTransformMode::NoScaleOrReflection);
    REQUIRE(session.Undo());
    CHECK(session.FindBone(b2)->transformMode == BoneTransformMode::Normal);
    REQUIRE(session.Redo());

    const std::uint32_t tcId = session.CreateTransformConstraint("follow", {b2}, b1);
    REQUIRE(tcId != 0);
    REQUIRE(session.Document().transformConstraints.size() == 1u);
    REQUIRE(session.DeleteTransformConstraint(tcId) == CommandResult::Applied);
    CHECK(session.Document().transformConstraints.empty());
    REQUIRE(session.Undo());
    CHECK(session.Document().transformConstraints.size() == 1u);

    const SlotId pathSlot = session.CreateSlot("path_slot");
    const std::uint32_t pcId = session.CreatePathConstraint("rail", {b1, b2}, pathSlot);
    REQUIRE(pcId != 0);
    REQUIRE(session.Document().pathConstraints.size() == 1u);

    REQUIRE(session.AddEvent({"hit", 1, 0.5f, "sfx", "", 1.0f, 0.0f}) == CommandResult::Applied);
    std::size_t clipIdx = 0;
    REQUIRE(session.CreateAnimationClip("anim", 1.0, &clipIdx) == CommandResult::Applied);
    REQUIRE(session.SetEventKeyframe(clipIdx, {0.4, "hit", 2, 0.5f, "sfx", 1.0f, 0.0f}) == CommandResult::Applied);
    REQUIRE(session.SetDeformKeyframe(clipIdx, "default", pathSlot, "mesh", {0.25, {{3.0f, -4.0f}}, {}}) ==
            CommandResult::Applied);
    CHECK(session.Document().animations[clipIdx].eventKeys.size() == 1u);
    CHECK(session.Document().animations[clipIdx].deformTracks.size() == 1u);

    REQUIRE(session.DeleteEvent("hit") == CommandResult::Applied);
    CHECK(session.Document().events.empty());
    CHECK(session.Document().animations[clipIdx].eventKeys.empty());
    REQUIRE(session.Undo());
    CHECK(session.Document().events.size() == 1u);
    CHECK(session.Document().animations[clipIdx].eventKeys.size() == 1u);
}
