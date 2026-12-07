#include <doctest.h>

#include "BoneTransforms.h"
#include "DocumentSerialization.h"
#include "SlotEvaluator.h"

#include <cmath>
#include <numbers>

using namespace aerig;

TEST_CASE("ARIG v23 round-trips Slots, Skins, multi-type Attachments, SlotAnimationTracks, and DrawOrderKeyframes")
{
    RigDocument doc;
    doc.bones.push_back({10, "root", kNoBone, {{100.0f, 200.0f}, 0.0f, {1.0f, 1.0f}, {}}, 50.0f});

    Slot s1;
    s1.id = 1;
    s1.name = "body";
    s1.boneId = 10;
    s1.color = {0.9f, 0.8f, 0.7f, 0.95f};
    s1.darkColor = {0.1f, 0.2f, 0.3f};
    s1.hasDarkColor = true;
    s1.blendMode = BlendMode::Additive;
    s1.attachmentName = "body_slot";
    s1.visible = true;

    Slot s2;
    s2.id = 2;
    s2.name = "weapon";
    s2.boneId = 10;
    s2.blendMode = BlendMode::Screen;
    s2.attachmentName = "sword";
    doc.slots = {s1, s2};

    Attachment region;
    region.name = "body_region";
    region.type = AttachmentType::Region;
    region.layerId = 7;
    region.path = "images/body";
    region.color = {1.0f, 0.9f, 0.8f, 1.0f};
    region.position = {12.0f, -8.0f};
    region.rotationRadians = 0.25f;
    region.scale = {1.2f, 0.9f};
    region.width = 64.0f;
    region.height = 128.0f;

    Attachment mesh;
    mesh.name = "sword_mesh";
    mesh.type = AttachmentType::Mesh;
    mesh.layerId = 8;
    mesh.hullVertexCount = 3;
    mesh.vertices = {
        {{0.0f, 0.0f}, {0.0f, 0.0f}, {{{10, 1.0f}}}},
        {{10.0f, 0.0f}, {1.0f, 0.0f}, {{{10, 1.0f}}}},
        {{0.0f, 10.0f}, {0.0f, 1.0f}, {{{10, 1.0f}}}},
    };
    mesh.triangleIndices = {0, 1, 2};
    mesh.edges = {0, 1, 1, 2, 2, 0};

    Attachment linked;
    linked.name = "sword_gold";
    linked.type = AttachmentType::LinkedMesh;
    linked.layerId = 9;
    linked.path = "images/sword_gold";
    linked.parentSkinName = "default";
    linked.parentAttachmentName = "sword";
    linked.inheritTimelines = true;

    Attachment clipAtt;
    clipAtt.name = "mask";
    clipAtt.type = AttachmentType::Clipping;
    clipAtt.clipEndSlotId = 2;
    clipAtt.vertices = {{{0.0f, 0.0f}, {}}, {{10.0f, 0.0f}, {}}, {{5.0f, 10.0f}, {}}};

    Skin defaultSkin;
    defaultSkin.name = "default";
    defaultSkin.entries.push_back({1, "body_slot", region});
    defaultSkin.entries.push_back({2, "sword", mesh});
    defaultSkin.entries.push_back({1, "mask", clipAtt});

    Skin goldSkin;
    goldSkin.name = "gold";
    goldSkin.entries.push_back({2, "sword", linked});
    goldSkin.boneIds = {10};
    goldSkin.ikConstraintIds = {3};
    goldSkin.physicsConstraintBoneIds = {10};

    doc.skins = {defaultSkin, goldSkin};
    doc.activeSkinNames = {"gold"};

    AnimationClip clip;
    clip.name = "attack";
    clip.durationSeconds = 1.0;

    SlotAnimationTrack track;
    track.slotId = 2;
    track.attachmentKeys = {{0.0, "sword"}, {0.5, ""}};
    track.color.a = {{0.0, 1.0f, {}}, {1.0, 0.25f, {}}};
    track.darkColor.r = {{0.0, 0.0f, {}}, {1.0, 0.5f, {}}};
    clip.slotTracks.push_back(track);

    DrawOrderKeyframe doKey;
    doKey.timeSeconds = 0.5;
    doKey.offsets = {{1, 1}}; // Move slot 1 forward by +1
    clip.drawOrderKeys.push_back(doKey);
    doc.animations.push_back(clip);

    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());

    const auto read = DeserializeDocument(*bytes);
    REQUIRE(read.document.has_value());
    CHECK(read.error == DocumentReadError::None);
    CHECK(read.document->slots == doc.slots);
    CHECK(read.document->skins == doc.skins);
    CHECK(read.document->activeSkinNames == doc.activeSkinNames);
    REQUIRE(read.document->animations.size() == 1);
    CHECK(read.document->animations[0].slotTracks == doc.animations[0].slotTracks);
    CHECK(read.document->animations[0].drawOrderKeys == doc.animations[0].drawOrderKeys);
}

TEST_CASE("Multi-skin resolution, LinkedMesh geometry lookup, and skin bone activation")
{
    RigDocument doc;
    doc.slots = {
        {.id = 1, .name = "head", .attachmentName = "hat"},
        {.id = 2, .name = "hand", .attachmentName = "weapon"},
    };

    Attachment defaultHat{.name = "cap", .type = AttachmentType::Region, .layerId = 1};
    Attachment defaultWeapon{
        .name = "iron_sword",
        .type = AttachmentType::Mesh,
        .layerId = 2,
        .vertices = {{{0.0f, 0.0f}, {0.0f, 0.0f}}, {{10.0f, 0.0f}, {1.0f, 0.0f}}, {{0.0f, 10.0f}, {0.0f, 1.0f}}},
        .triangleIndices = {0, 1, 2},
    };
    Attachment knightHelmet{.name = "helmet", .type = AttachmentType::Region, .layerId = 3};
    Attachment fireSword{
        .name = "fire_sword",
        .type = AttachmentType::LinkedMesh,
        .layerId = 4,
        .parentSkinName = "default",
        .parentAttachmentName = "weapon",
    };

    doc.skins = {
        {.name = "default", .entries = {{1, "hat", defaultHat}, {2, "weapon", defaultWeapon}}},
        {.name = "knight", .entries = {{1, "hat", knightHelmet}}, .boneIds = {101}},
        {.name = "fire", .entries = {{2, "weapon", fireSword}}, .boneIds = {102}},
    };

    // Default skin only
    {
        const auto r1 = ResolveSlotAttachment(doc, 1, "hat");
        REQUIRE(r1.attachment != nullptr);
        CHECK(r1.attachment->name == "cap");
        CHECK(r1.geometrySource == r1.attachment);
        CHECK(IsBoneActiveInSkins(doc, 999) == true);  // Unrestricted bone
        CHECK(IsBoneActiveInSkins(doc, 101) == false); // Restricted to knight skin
    }

    // Mix-and-match: knight + fire skins active simultaneously
    doc.activeSkinNames = {"knight", "fire"};
    {
        const auto r1 = ResolveSlotAttachment(doc, 1, "hat");
        REQUIRE(r1.attachment != nullptr);
        CHECK(r1.attachment->name == "helmet");

        const auto r2 = ResolveSlotAttachment(doc, 2, "weapon");
        REQUIRE(r2.attachment != nullptr);
        CHECK(r2.attachment->name == "fire_sword");
        CHECK(r2.attachment->layerId == 4);
        REQUIRE(r2.geometrySource != nullptr);
        CHECK(r2.geometrySource->name == "iron_sword");
        CHECK(r2.geometrySource->vertices.size() == 3);

        CHECK(IsBoneActiveInSkins(doc, 101) == true);
        CHECK(IsBoneActiveInSkins(doc, 102) == true);
    }
}

TEST_CASE("EvaluateSlotsAtTime evaluates attachment switches, RGBA/DarkColor channels, and DrawOrder offsets")
{
    RigDocument doc;
    doc.slots = {
        {.id = 1, .name = "bg", .attachmentName = "a"},
        {.id = 2, .name = "mid", .attachmentName = "b"},
        {.id = 3, .name = "fg", .attachmentName = "c"},
    };

    AnimationClip clip;
    clip.name = "anim";
    clip.durationSeconds = 1.0;

    SlotAnimationTrack t1;
    t1.slotId = 1;
    t1.attachmentKeys = {{0.25, "a_alt"}, {0.75, ""}};
    t1.color.a = {{0.0, 1.0f, {}}, {1.0, 0.0f, {}}};
    t1.darkColor.r = {{0.0, 0.0f, {}}, {1.0, 1.0f, {}}};
    clip.slotTracks.push_back(t1);

    // At t=0.5, move slot 1 (index 0) forward by +2 -> [mid(1), fg(2), bg(0)]
    clip.drawOrderKeys = {
        {.timeSeconds = 0.5, .offsets = {{1, 2}}},
        {.timeSeconds = 0.8, .offsets = {}}, // Reset to setup order
    };
    doc.animations.push_back(clip);

    const auto s0 = EvaluateSlotsAtTime(doc, 0, 0.1, AnimationPlayback::Clamp);
    REQUIRE(s0.slots.size() == 3);
    CHECK(s0.slots[0].attachmentName == "a");
    CHECK(s0.slots[0].color.a == doctest::Approx(0.9f));
    CHECK(s0.slots[0].hasDarkColor == true);
    CHECK(s0.slots[0].darkColor.r == doctest::Approx(0.1f));
    CHECK(s0.drawOrder == std::vector<std::size_t>{0, 1, 2});

    const auto sMid = EvaluateSlotsAtTime(doc, 0, 0.5, AnimationPlayback::Clamp);
    CHECK(sMid.slots[0].attachmentName == "a_alt");
    CHECK(sMid.slots[0].color.a == doctest::Approx(0.5f));
    CHECK(sMid.drawOrder == std::vector<std::size_t>{1, 2, 0});

    const auto sEnd = EvaluateSlotsAtTime(doc, 0, 0.85, AnimationPlayback::Clamp);
    CHECK(sEnd.slots[0].attachmentName.empty());
    CHECK(sEnd.drawOrder == std::vector<std::size_t>{0, 1, 2});
}

TEST_CASE("ComputeRegionAttachmentCorners transforms region by bone world matrix")
{
    Bone b;
    b.id = 1;
    b.name = "root";
    b.bindTransform = {{100.0f, 50.0f}, static_cast<float>(std::numbers::pi * 0.5), {1.0f, 1.0f}, {}};
    const auto worlds = SolveBoneWorldTransforms(std::span<const Bone>(&b, 1));
    REQUIRE(worlds.has_value());

    Attachment region;
    region.type = AttachmentType::Region;
    region.width = 20.0f;
    region.height = 10.0f;
    region.position = {10.0f, 0.0f}; // +10 along bone +X -> rotated 90 deg -> (100, 60)

    const auto corners = ComputeRegionAttachmentCorners(region, (*worlds)[0]);
    // Local top-left (-10, -5) around center (10, 0) -> bone local (0, -5) -> world (105, 50)
    CHECK(corners[0].x == doctest::Approx(105.0f).epsilon(1e-4));
    CHECK(corners[0].y == doctest::Approx(50.0f).epsilon(1e-4));
    // Local bottom-right (10, 5) around center (10, 0) -> bone local (20, 5) -> world (95, 70)
    CHECK(corners[2].x == doctest::Approx(95.0f).epsilon(1e-4));
    CHECK(corners[2].y == doctest::Approx(70.0f).epsilon(1e-4));
}
