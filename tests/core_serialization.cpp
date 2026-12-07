#include <doctest.h>

#include "AnimationSampler.h"
#include "DocumentSerialization.h"
#include "MeshWarp.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <vector>

using namespace aerig;

namespace
{
using Bytes = std::vector<std::byte>;

Bytes ByteFixture(std::initializer_list<unsigned char> values)
{
    Bytes bytes;
    for (const unsigned char value : values)
    {
        bytes.push_back(static_cast<std::byte>(value));
    }
    return bytes;
}

void SetLittleEndianU32(Bytes& bytes, std::size_t offset, std::uint32_t value)
{
    for (unsigned int index = 0; index < 4; ++index)
    {
        bytes.at(offset + index) = static_cast<std::byte>((value >> (index * 8)) & 0xffu);
    }
}

void CheckReadError(std::span<const std::byte> bytes, DocumentReadError error)
{
    const auto result = DeserializeDocument(bytes);
    CHECK_FALSE(result.document.has_value());
    CHECK(result.error == error);
}

void CheckColor(const ColorRgba& actual, const ColorRgba& expected)
{
    CHECK(actual.r == expected.r);
    CHECK(actual.g == expected.g);
    CHECK(actual.b == expected.b);
    CHECK(actual.a == expected.a);
}

void CheckVec2(const Vec2& actual, const Vec2& expected)
{
    CHECK(actual.x == expected.x);
    CHECK(actual.y == expected.y);
}

void CheckTransform(const Transform2D& actual, const Transform2D& expected)
{
    CheckVec2(actual.translation, expected.translation);
    CHECK(actual.rotationRadians == expected.rotationRadians);
    CheckVec2(actual.scale, expected.scale);
    CheckVec2(actual.shearRadians, expected.shearRadians);
}

void CheckChannel(const AnimationChannel& actual, const AnimationChannel& expected)
{
    REQUIRE(actual.size() == expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index)
    {
        const auto& key = actual[index];
        const auto& expectedKey = expected[index];
        CHECK(key.timeSeconds == expectedKey.timeSeconds);
        CHECK(key.value == expectedKey.value);
        CHECK(key.outgoing.interpolation == expectedKey.outgoing.interpolation);
        CHECK(key.outgoing.x1 == expectedKey.outgoing.x1);
        CHECK(key.outgoing.y1 == expectedKey.outgoing.y1);
        CHECK(key.outgoing.x2 == expectedKey.outgoing.x2);
        CHECK(key.outgoing.y2 == expectedKey.outgoing.y2);
    }
}

AnimationChannel MakeKeys(float first, float last)
{
    const AnimationCurve cubic{AnimationInterpolation::CubicBezier, 0.25f, 0.125f, 0.75f, 0.875f};
    const AnimationCurve hold{AnimationInterpolation::Hold, 0.125f, -0.5f, 0.875f, 1.5f};
    return {{0.25, first, cubic}, {1.75, last, hold}};
}
} // namespace

TEST_CASE("An empty v16 rig has a canonical little-endian byte layout and earlier streams still load")
{
    RigDocument document;
    document.color = {0.5f, -0.25f, 1.0f, -0.0f};
    const auto expectedV8 = ByteFixture({
        'A', 'R', 'I', 'G', 8, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 1, 0, 0, 0,
    });
    auto expectedV13 = expectedV8;
    SetLittleEndianU32(expectedV13, 4, 13);
    expectedV13.resize(68, std::byte{0});

    // v14 appends PhysicsGlobalSettings (28 bytes) and constraintOrder list count (4 bytes).
    auto expectedV14 = expectedV13;
    SetLittleEndianU32(expectedV14, 4, 14);
    const auto defaultGlobalsBytes = ByteFixture({
        0x00, 0x00, 0x40, 0x3f, // inertia = 0.75f
        0x00, 0x00, 0xf0, 0x42, // strength = 120.0f
        0x00, 0x00, 0x00, 0x41, // damping = 8.0f
        0x00, 0x00, 0x80, 0x3f, // mass = 1.0f
        0x00, 0x00, 0x00, 0x00, // wind = 0.0f
        0x00, 0x00, 0x00, 0x00, // gravity = 0.0f
        0x00, 0x00, 0x80, 0x3f, // mix = 1.0f
        0, 0, 0, 0,             // constraintOrder count = 0
    });
    expectedV14.insert(expectedV14.end(), defaultGlobalsBytes.begin(), defaultGlobalsBytes.end());
    REQUIRE(expectedV14.size() == 100);

    auto expectedV15 = expectedV14;
    SetLittleEndianU32(expectedV15, 4, 15);

    auto expectedV16 = expectedV15;
    SetLittleEndianU32(expectedV16, 4, 16);

    auto expectedV17 = expectedV16;
    SetLittleEndianU32(expectedV17, 4, 17);
    expectedV17.insert(expectedV17.end(), {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}}); // pinPhysicsCaches count = 0
    REQUIRE(expectedV17.size() == 104);

    auto expectedV18 = expectedV17;
    SetLittleEndianU32(expectedV18, 4, 18);
    REQUIRE(expectedV18.size() == 104);

    auto expectedV19 = expectedV18;
    SetLittleEndianU32(expectedV19, 4, 19);
    REQUIRE(expectedV19.size() == 104);

    auto expectedV20 = expectedV19;
    SetLittleEndianU32(expectedV20, 4, 20);
    REQUIRE(expectedV20.size() == 104);

    auto expectedV21 = expectedV20;
    SetLittleEndianU32(expectedV21, 4, 21);
    expectedV21.insert(expectedV21.end(), {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}}); // WorkspaceMode::Unselected
    REQUIRE(expectedV21.size() == 108);

    auto expectedV22 = expectedV21;
    SetLittleEndianU32(expectedV22, 4, 22);
    REQUIRE(expectedV22.size() == 108);

    // v23 appends slots (4), skins (4), activeSkinNames (4) = 120 bytes.
    auto expectedV23 = expectedV22;
    SetLittleEndianU32(expectedV23, 4, 23);
    expectedV23.resize(120, std::byte{0});
    REQUIRE(expectedV23.size() == 120);

    // v24 appends transformConstraints (4), pathConstraints (4), events (4) = 132 bytes.
    auto expectedV24 = expectedV23;
    SetLittleEndianU32(expectedV24, 4, 24);
    expectedV24.resize(132, std::byte{0});
    REQUIRE(expectedV24.size() == 132);

    // v25 appends per-IK targetBoneId (empty doc stays 132 bytes).
    auto expectedV25 = expectedV24;
    SetLittleEndianU32(expectedV25, 4, 25);
    REQUIRE(expectedV25.size() == 132);

    const auto bytes = SerializeDocument(document);
    REQUIRE(bytes.has_value());
    CHECK(*bytes == expectedV25);

    const auto restoredV24 = DeserializeDocument(expectedV24);
    REQUIRE(restoredV24.document.has_value());
    CHECK(restoredV24.document->ikConstraints.empty());

    const auto restoredV23 = DeserializeDocument(expectedV23);
    REQUIRE(restoredV23.document.has_value());
    CHECK(restoredV23.error == DocumentReadError::None);

    const auto restoredV22 = DeserializeDocument(expectedV22);
    REQUIRE(restoredV22.document.has_value());
    CHECK(restoredV22.error == DocumentReadError::None);
    CHECK(restoredV22.document->slots.empty());
    CHECK(restoredV22.document->skins.empty());
    CHECK(restoredV22.document->activeSkinNames.empty());

    const auto restoredV18 = DeserializeDocument(expectedV18);
    REQUIRE(restoredV18.document.has_value());
    CHECK(restoredV18.error == DocumentReadError::None);

    const auto restoredV19 = DeserializeDocument(expectedV19);
    REQUIRE(restoredV19.document.has_value());
    CHECK(restoredV19.error == DocumentReadError::None);

    const auto restoredV20 = DeserializeDocument(expectedV20);
    REQUIRE(restoredV20.document.has_value());
    CHECK(restoredV20.error == DocumentReadError::None);

    const auto restoredV21 = DeserializeDocument(expectedV21);
    REQUIRE(restoredV21.document.has_value());
    CHECK(restoredV21.error == DocumentReadError::None);

    const auto restored = DeserializeDocument(expectedV24);
    REQUIRE(restored.document.has_value());
    CHECK(restored.error == DocumentReadError::None);
    CHECK(restored.document->version == kDocumentVersion);
    CheckColor(restored.document->color, document.color);
    CHECK(std::bit_cast<std::uint32_t>(restored.document->color.a) == 0x80000000u);
    CHECK(restored.document->bones.empty());
    CHECK(restored.document->meshes.empty());
    CHECK(restored.document->animations.empty());
    CHECK(restored.document->layers.empty());
    CHECK(restored.document->ikConstraints.empty());
    CHECK(restored.document->currentPose.empty());
    CHECK(restored.document->activeAnimationIndex == 0u);
    CHECK(restored.document->loopAnimation == true);
    CHECK(restored.document->swayConstraints.empty());
    CHECK(restored.document->physicsConstraints.empty());
    CHECK(restored.document->physicsCaches.empty());
    CHECK(restored.document->physicsGlobals == PhysicsGlobalSettings{});
    CHECK(restored.document->constraintOrder.empty());
    CHECK(restored.document->pinPhysicsCaches.empty());

    const auto migratedV17 = DeserializeDocument(expectedV17);
    REQUIRE(migratedV17.document.has_value());
    CHECK(migratedV17.document->version == kDocumentVersion);

    const auto migratedV16 = DeserializeDocument(expectedV16);
    REQUIRE(migratedV16.document.has_value());
    CHECK(migratedV16.document->version == kDocumentVersion);

    const auto migratedV15 = DeserializeDocument(expectedV15);
    REQUIRE(migratedV15.document.has_value());
    CHECK(migratedV15.document->version == kDocumentVersion);

    const auto migratedV14 = DeserializeDocument(expectedV14);
    REQUIRE(migratedV14.document.has_value());
    CHECK(migratedV14.document->version == kDocumentVersion);

    const auto migratedV13 = DeserializeDocument(expectedV13);
    REQUIRE(migratedV13.document.has_value());
    CHECK(migratedV13.document->version == kDocumentVersion);
    CHECK(migratedV13.document->physicsGlobals == PhysicsGlobalSettings{});
    CHECK(migratedV13.document->constraintOrder.empty());

    auto legacyV11 = expectedV13;
    SetLittleEndianU32(legacyV11, 4, 11);
    legacyV11.resize(60);
    const auto migratedV11 = DeserializeDocument(legacyV11);
    REQUIRE(migratedV11.document.has_value());
    CHECK(migratedV11.document->version == kDocumentVersion);
    CHECK(migratedV11.document->physicsConstraints.empty());
    CHECK(migratedV11.document->physicsCaches.empty());

    auto legacyV8 = expectedV8;
    SetLittleEndianU32(legacyV8, 48, 2); // Active clip.
    SetLittleEndianU32(legacyV8, 52, 0); // Loop off.
    const auto migratedV8 = DeserializeDocument(legacyV8);
    REQUIRE(migratedV8.document.has_value());
    CHECK(migratedV8.document->version == kDocumentVersion);
    CHECK(migratedV8.document->activeAnimationIndex == 2);
    CHECK_FALSE(migratedV8.document->loopAnimation);
    CHECK(migratedV8.document->swayConstraints.empty());

    // Backward compatibility: ARIG v1..v7 streams must deserialize cleanly.
    const auto legacyV1 = ByteFixture({
        'A', 'R', 'I', 'G', 1, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV1).document.has_value());

    const auto legacyV2 = ByteFixture({
        'A', 'R', 'I', 'G', 2, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV2).document.has_value());

    const auto legacyV3 = ByteFixture({
        'A', 'R', 'I', 'G', 3, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV3).document.has_value());

    const auto legacyV4 = ByteFixture({
        'A', 'R', 'I', 'G', 4, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV4).document.has_value());

    const auto legacyV5 = ByteFixture({
        'A', 'R', 'I', 'G', 5, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV5).document.has_value());

    const auto legacyV6 = ByteFixture({
        'A', 'R', 'I', 'G', 6, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV6).document.has_value());

    const auto legacyV7 = ByteFixture({
        'A', 'R', 'I', 'G', 7, 0, 0, 0,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x80, 0xbe,
        0x00, 0x00, 0x80, 0x3f, 0x00, 0x00, 0x00, 0x80,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
    });
    CHECK(DeserializeDocument(legacyV7).document.has_value());
}

TEST_CASE("A round trip preserves rig geometry and every animated bone channel")
{
    RigDocument document;
    document.color = {0.375f, 0.25f, 0.625f, 0.75f};
    document.bones = {
        {202, std::string{"hand\0left", 9}, 101, {{2.0f, -3.0f}, 0.5f, {0.75f, -1.25f}, {0.25f, -0.5f}}, 4.0f},
        {101, "Arm", kNoBone, {{-5.0f, 6.0f}, -0.75f, {1.25f, 2.0f}, {-0.125f, 0.375f}}, 7.0f},
    };

    auto& mesh = document.meshes.emplace_back();
    mesh.name = "\xe7\xbd\x91\xe6\xa0\xbc";
    mesh.deformationMode = DeformationMode::BonesThenPins;
    mesh.vertices = {
        {{-2.0f, 3.0f}, {0.125f, 0.25f}, {{{101, 0.125f}, {202, 0.25f}, {101, 0.5f}, {202, 0.125f}}}},
        {{4.0f, 5.0f}, {0.375f, 0.5f}, {{{202, 1.0f}}}},
        {{6.0f, -7.0f}, {0.625f, 0.75f}, {{{101, 1.0f}}}},
    };
    mesh.triangleIndices = {2, 0, 1};
    mesh.pins = {
        {.id = 1, .name = "PinA", .kind = PinKind::Position, .position = {-0.5f, 0.75f}, .targetPosition = {-0.5f, 0.75f}, .boneId = 202},
        {.id = 2, .name = "PinB", .kind = PinKind::Bend, .position = {0.125f, -0.25f}, .targetPosition = {1.5f, -2.5f}, .rotationRadians = 0.5f, .scale = 1.25f, .radius = 45.0f, .boneId = kNoBone},
    };
    mesh.vertexStiffness = {0.0f, 1.5f, 3.0f};
    mesh.vertexOverlapDepth = {0.0f, 0.5f, -0.5f};
    document.meshes.push_back({"Guide", 9u, DeformationMode::PinsOnly, 0u, {}, {}, {}});

    BoneAnimationTrack track;
    track.boneId = 202;
    track.translation = {MakeKeys(1.0f, 3.0f), MakeKeys(4.0f, -2.0f)};
    track.rotationRadians = MakeKeys(-1.0f, 9.0f);
    track.scale = {MakeKeys(0.25f, 0.75f), MakeKeys(1.0f, -2.0f)};
    track.shearRadians = {MakeKeys(-0.125f, 0.375f), MakeKeys(-0.5f, 0.25f)};
    BoneAnimationTrack staticTrack;
    staticTrack.boneId = 101;
    document.animations = {{"Wave", 2.5, {track, staticTrack}}, {"Rest", 0.0, {}}};

    const auto bytes = SerializeDocument(document);
    REQUIRE(bytes.has_value());
    const auto repeated = SerializeDocument(document);
    REQUIRE(repeated.has_value());
    CHECK(*bytes == *repeated);
    const auto result = DeserializeDocument(*bytes);
    REQUIRE(result.document.has_value());
    CHECK(result.error == DocumentReadError::None);
    const auto& restored = *result.document;
    CHECK(restored.version == document.version);
    CheckColor(restored.color, document.color);

    REQUIRE(restored.bones.size() == document.bones.size());
    for (std::size_t index = 0; index < document.bones.size(); ++index)
    {
        const auto& bone = restored.bones[index];
        const auto& original = document.bones[index];
        CHECK(bone.id == original.id);
        CHECK(bone.parentId == original.parentId);
        CHECK(bone.name == original.name);
        CHECK(bone.length == original.length);
        CheckTransform(bone.bindTransform, original.bindTransform);
    }

    REQUIRE(restored.meshes.size() == document.meshes.size());
    for (std::size_t meshIndex = 0; meshIndex < document.meshes.size(); ++meshIndex)
    {
        const auto& restoredMesh = restored.meshes[meshIndex];
        const auto& original = document.meshes[meshIndex];
        CHECK(restoredMesh.name == original.name);
        CHECK(restoredMesh.deformationMode == original.deformationMode);
        CHECK(restoredMesh.triangleIndices == original.triangleIndices);
        REQUIRE(restoredMesh.vertices.size() == original.vertices.size());
        for (std::size_t index = 0; index < original.vertices.size(); ++index)
        {
            const auto& vertex = restoredMesh.vertices[index];
            const auto& originalVertex = original.vertices[index];
            CheckVec2(vertex.position, originalVertex.position);
            CheckVec2(vertex.uv, originalVertex.uv);
            for (std::size_t weight = 0; weight < originalVertex.weights.size(); ++weight)
            {
                CHECK(vertex.weights[weight].boneId == originalVertex.weights[weight].boneId);
                CHECK(vertex.weights[weight].weight == originalVertex.weights[weight].weight);
            }
        }
        REQUIRE(restoredMesh.pins.size() == original.pins.size());
        for (std::size_t index = 0; index < original.pins.size(); ++index)
        {
            CHECK(restoredMesh.pins[index] == original.pins[index]);
        }
        CHECK(restoredMesh.vertexStiffness == original.vertexStiffness);
        CHECK(restoredMesh.vertexOverlapDepth == original.vertexOverlapDepth);
    }

    REQUIRE(restored.animations.size() == document.animations.size());
    for (std::size_t clipIndex = 0; clipIndex < document.animations.size(); ++clipIndex)
    {
        const auto& clip = restored.animations[clipIndex];
        const auto& original = document.animations[clipIndex];
        CHECK(clip.name == original.name);
        CHECK(clip.durationSeconds == original.durationSeconds);
        REQUIRE(clip.boneTracks.size() == original.boneTracks.size());
        for (std::size_t index = 0; index < original.boneTracks.size(); ++index)
        {
            const auto& restoredTrack = clip.boneTracks[index];
            const auto& originalTrack = original.boneTracks[index];
            CHECK(restoredTrack.boneId == originalTrack.boneId);
            CheckChannel(restoredTrack.translation.x, originalTrack.translation.x);
            CheckChannel(restoredTrack.translation.y, originalTrack.translation.y);
            CheckChannel(restoredTrack.rotationRadians, originalTrack.rotationRadians);
            CheckChannel(restoredTrack.scale.x, originalTrack.scale.x);
            CheckChannel(restoredTrack.scale.y, originalTrack.scale.y);
            CheckChannel(restoredTrack.shearRadians.x, originalTrack.shearRadians.x);
            CheckChannel(restoredTrack.shearRadians.y, originalTrack.shearRadians.y);
        }
    }

    const auto reencoded = SerializeDocument(restored);
    REQUIRE(reencoded.has_value());
    CHECK(*reencoded == *bytes);
    const auto sampler = AnimationSampler::Create(restored.bones, restored.animations.front());
    REQUIRE(sampler.has_value());
    const auto pose = sampler->Sample(1.0);
    REQUIRE(pose.has_value());
    REQUIRE(pose->size() == 2);
    CHECK((*pose)[0].translation.x == doctest::Approx(2.0));
    CHECK((*pose)[0].rotationRadians == doctest::Approx(4.0));
    CheckTransform((*pose)[1], document.bones[1].bindTransform);
}

TEST_CASE("Known legacy color records migrate into the current document model")
{
    const auto legacyV1 = ByteFixture({
        1, 0, 0, 0, 0x12, 0x34, 0x56, 0x78,
        0x00, 0x00, 0x00, 0x3e, 0x00, 0x00, 0x80, 0x3e,
        0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x40, 0x3f,
    });
    auto migrated = DeserializeDocument(legacyV1);
    REQUIRE(migrated.document.has_value());
    CHECK(migrated.error == DocumentReadError::None);
    CHECK(migrated.document->version == kDocumentVersion);
    CheckColor(migrated.document->color, {0.125f, 0.25f, 0.5f, 0.75f});
    CHECK(migrated.document->bones.empty());
    CHECK(migrated.document->meshes.empty());
    CHECK(migrated.document->animations.empty());
    const auto upgraded = SerializeDocument(*migrated.document);
    REQUIRE(upgraded.has_value());
    REQUIRE(upgraded->size() == 132);
    CHECK((*upgraded)[0] == std::byte{'A'});
    const auto reopened = DeserializeDocument(*upgraded);
    REQUIRE(reopened.document.has_value());
    CheckColor(reopened.document->color, migrated.document->color);

    auto legacyV0 = legacyV1;
    SetLittleEndianU32(legacyV0, 0, 0);
    SetLittleEndianU32(legacyV0, 8, 0x7fc00000u);
    migrated = DeserializeDocument(legacyV0);
    REQUIRE(migrated.document.has_value());
    CHECK(migrated.error == DocumentReadError::None);
    CHECK(migrated.document->version == kDocumentVersion);
    CheckColor(migrated.document->color, kDefaultColor);
    CHECK(migrated.document->bones.empty());
    CHECK(migrated.document->meshes.empty());
    CHECK(migrated.document->animations.empty());

    auto unsupportedLegacy = legacyV1;
    SetLittleEndianU32(unsupportedLegacy, 0, 2);
    CheckReadError(unsupportedLegacy, DocumentReadError::UnsupportedVersion);
    auto nonfiniteLegacy = legacyV1;
    SetLittleEndianU32(nonfiniteLegacy, 8, 0x7fc00000u);
    CheckReadError(nonfiniteLegacy, DocumentReadError::InvalidFormat);
    CheckReadError(std::span{legacyV1}.first(legacyV1.size() - 1), DocumentReadError::InvalidFormat);
    auto extendedLegacy = legacyV1;
    extendedLegacy.push_back(std::byte{0});
    CheckReadError(extendedLegacy, DocumentReadError::InvalidFormat);
}

TEST_CASE("Every truncated prefix of a populated core record is rejected")
{
    RigDocument document;
    document.bones.push_back({1, "Root"});
    document.meshes.push_back({"Mesh"});
    document.animations.push_back({"Clip", 1.0, {}});
    const auto complete = SerializeDocument(document);
    REQUIRE(complete.has_value());

    for (std::size_t size = 0; size < complete->size(); ++size)
    {
        CAPTURE(size);
        CheckReadError(std::span{*complete}.first(size), DocumentReadError::InvalidFormat);
    }
}

TEST_CASE("Corrupt or unrecognized core records never yield a document")
{
    const auto complete = SerializeDocument({});
    REQUIRE(complete.has_value());
    auto corrupted = *complete;
    SUBCASE("bad magic")
    {
        corrupted[0] = std::byte{'?'};
    }
    SUBCASE("impossible bone count")
    {
        SetLittleEndianU32(corrupted, 24, 0xffffffffu);
    }
    SUBCASE("nonfinite color")
    {
        SetLittleEndianU32(corrupted, 8, 0x7f800000u);
    }
    SUBCASE("trailing data")
    {
        corrupted.push_back(std::byte{0});
    }
    CheckReadError(corrupted, DocumentReadError::InvalidFormat);

}

TEST_CASE("A future core format version is distinguished from invalid data")
{
    const auto complete = SerializeDocument({});
    REQUIRE(complete.has_value());
    auto bytes = *complete;
    SetLittleEndianU32(bytes, 4, kDocumentFormatVersion + 1);
    CheckReadError(bytes, DocumentReadError::UnsupportedVersion);
}

TEST_CASE("Corrupt nested counts and unknown enum values are rejected")
{
    RigDocument document;
    document.meshes.emplace_back();
    const auto valid = SerializeDocument(document);
    REQUIRE(valid.has_value());
    auto bytes = *valid;
    SUBCASE("mesh name length cannot exceed the frame")
    {
        SetLittleEndianU32(bytes, 32, 0xffffffffu);
    }
    SUBCASE("mesh vertices cannot claim bytes outside the frame")
    {
        SetLittleEndianU32(bytes, 40, 0xffffffffu);
    }
    SUBCASE("deformation mode must be known")
    {
        SetLittleEndianU32(bytes, 40, 3);
    }
    CheckReadError(bytes, DocumentReadError::InvalidFormat);
}

TEST_CASE("Writer refuses unsupported or unrepresentable fields")
{
    RigDocument document;
    SUBCASE("unsupported model version")
    {
        document.version = kDocumentVersion + 1;
    }
    SUBCASE("nonfinite color")
    {
        document.color.g = std::numeric_limits<float>::quiet_NaN();
    }
    SUBCASE("unknown deformation mode")
    {
        document.meshes.emplace_back().deformationMode = static_cast<DeformationMode>(-1);
    }
    SUBCASE("nonfinite animation duration")
    {
        document.animations.emplace_back().durationSeconds = std::numeric_limits<double>::infinity();
    }
    SUBCASE("unknown interpolation")
    {
        AnimationKeyframe key;
        key.outgoing.interpolation = static_cast<AnimationInterpolation>(3);
        document.animations.emplace_back().boneTracks.emplace_back().rotationRadians.push_back(key);
    }
    SUBCASE("nonfinite animation curve control")
    {
        AnimationKeyframe key;
        key.outgoing.y2 = std::numeric_limits<float>::infinity();
        document.animations.emplace_back().boneTracks.emplace_back().rotationRadians.push_back(key);
    }
    CHECK_FALSE(SerializeDocument(document).has_value());
}

TEST_CASE("Serialization preserves draft data for later model validation")
{
    RigDocument document;
    auto& track = document.animations.emplace_back().boneTracks.emplace_back();
    track.boneId = 42;
    track.rotationRadians = {{2.0, 5.0f}, {1.0, 7.0f}};

    const auto bytes = SerializeDocument(document);
    REQUIRE(bytes.has_value());
    const auto decoded = DeserializeDocument(*bytes);
    REQUIRE(decoded.document.has_value());
    REQUIRE(decoded.document->animations.size() == 1);
    REQUIRE(decoded.document->animations.front().boneTracks.size() == 1);
    const auto& decodedTrack = decoded.document->animations.front().boneTracks.front();
    CHECK(decodedTrack.boneId == 42);
    CheckChannel(decodedTrack.rotationRadians, track.rotationRadians);
    CHECK_FALSE(AnimationSampler::Create(decoded.document->bones, decoded.document->animations.front()).has_value());
}

TEST_CASE("Serialization round-trips image layers and rejects mismatched pixel buffers")
{
    RigDocument document;
    ImageLayer layer;
    layer.id = 7;
    layer.name = "hair_front";
    layer.width = 2;
    layer.height = 2;
    layer.position = {120.5f, -34.25f};
    layer.opacity = 0.75f;
    layer.visible = false;
    layer.rgbaPixels = {
        255, 0, 0, 255,   0, 255, 0, 200,
        0, 0, 255, 128,   255, 255, 255, 0,
    };
    document.layers.push_back(layer);

    const auto bytes = SerializeDocument(document);
    REQUIRE(bytes.has_value());
    const auto restored = DeserializeDocument(*bytes);
    REQUIRE(restored.document.has_value());
    REQUIRE(restored.document->layers.size() == 1);
    const ImageLayer& out = restored.document->layers[0];
    CHECK(out.id == 7u);
    CHECK(out.name == "hair_front");
    CHECK(out.width == 2u);
    CHECK(out.height == 2u);
    CHECK(out.position.x == doctest::Approx(120.5f));
    CHECK(out.position.y == doctest::Approx(-34.25f));
    CHECK(out.opacity == doctest::Approx(0.75f));
    CHECK(out.visible == false);
    CHECK(out.rgbaPixels == layer.rgbaPixels);

    // Mismatched pixel buffer size must be refused by writer.
    document.layers[0].rgbaPixels.pop_back();
    CHECK_FALSE(SerializeDocument(document).has_value());
}

TEST_CASE("ARIG v15 round-trips Starch pins and mesh stiffness/overlap arrays")
{
    RigDocument doc;
    Mesh m;
    m.name = "Body";
    m.deformationMode = DeformationMode::BonesThenPins;
    m.vertices = {{{0.0f, 0.0f}, {0.0f, 0.0f}}, {{10.0f, 0.0f}, {1.0f, 0.0f}}, {{0.0f, 10.0f}, {0.0f, 1.0f}}};
    m.triangleIndices = {0, 1, 2};
    m.pins = {
        {.id = 10, .name = "Anchor", .kind = PinKind::Position, .position = {1.0f, 1.0f}, .targetPosition = {4.0f, 5.0f}, .boneId = kNoBone, .enabled = true},
        {.id = 11, .name = "Starch1", .kind = PinKind::Starch, .position = {5.0f, 2.0f}, .targetPosition = {5.0f, 2.0f}, .stiffness = 12.0f, .radius = 32.0f, .boneId = kNoBone, .enabled = true},
    };
    m.vertexStiffness = {1.0f, 2.5f, 0.0f};
    m.vertexOverlapDepth = {-1.0f, 0.0f, 2.0f};
    doc.meshes.push_back(std::move(m));

    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());
    const auto restored = DeserializeDocument(*bytes);
    REQUIRE(restored.document.has_value());
    REQUIRE(restored.document->meshes.size() == 1);
    CHECK(restored.document->meshes[0].pins == doc.meshes[0].pins);
    CHECK(restored.document->meshes[0].vertexStiffness == doc.meshes[0].vertexStiffness);
    CHECK(restored.document->meshes[0].vertexOverlapDepth == doc.meshes[0].vertexOverlapDepth);
}

TEST_CASE("ARIG v14 round-trips physics globals, parameter tracks, reset keys, and constraint order")
{
    RigDocument doc;
    doc.bones = {{1, "Root", kNoBone, {}, 50.0f}, {2, "Hair", 1, {{50.0f, 0.0f}}, 40.0f}};
    doc.ikConstraints = {{7, "LegIK", {1, 2}, {60.0f, 30.0f}}};
    doc.physicsConstraints = {{
        .boneId = 2,
        .useGlobalInertia = true,
        .useGlobalStrength = false,
        .useGlobalDamping = true,
        .useGlobalMass = false,
        .useGlobalWind = true,
        .useGlobalGravity = false,
        .useGlobalMix = true,
    }};
    doc.physicsGlobals = {
        .inertia = 0.88f,
        .strength = 95.0f,
        .damping = 4.2f,
        .mass = 1.4f,
        .wind = 210.0f,
        .gravity = 150.0f,
        .mix = 0.9f,
    };
    doc.constraintOrder = {
        {ConstraintKind::Physics, 2},
        {ConstraintKind::Ik, 7},
    };
    AnimationClip clip{"Walk", 2.0, {}};
    PhysicsAnimationTrack globalTrack;
    globalTrack.boneId = kNoBone;
    globalTrack.wind = {{0.0, 0.0f}, {1.5, 400.0f}};
    globalTrack.resetTimesSeconds = {0.75, 1.5};
    PhysicsAnimationTrack boneTrack;
    boneTrack.boneId = 2;
    boneTrack.strength = {{0.0, 120.0f}, {1.0, 40.0f}};
    boneTrack.resetTimesSeconds = {0.5};
    clip.physicsTracks = {globalTrack, boneTrack};
    PinAnimationTrack pinTrack;
    pinTrack.meshIndex = 0;
    pinTrack.pinId = 10;
    pinTrack.targetPosition.x = {{0.0, 1.0f}, {1.0, 42.0f}};
    pinTrack.targetPosition.y = {{0.0, 2.0f}, {1.0, -15.0f}};
    pinTrack.rotationRadians = {{0.0, 0.0f}, {1.0, 0.75f}};
    pinTrack.scale = {{0.0, 1.0f}, {1.0, 1.5f}};
    clip.pinTracks = {pinTrack};
    doc.animations = {clip};

    Mesh pinMesh;
    pinMesh.name = "Ribbon";
    Pin swayPin;
    swayPin.id = 1;
    swayPin.name = "RibbonTip";
    swayPin.kind = PinKind::Position;
    swayPin.position = {10.0f, 20.0f};
    swayPin.targetPosition = {10.0f, 20.0f};
    swayPin.sway = {true, 1.5f, 18.0f, 0.4f, 0.25f, 0.3f, true};
    swayPin.physics = {true, 0.8f, 140.0f, 6.5f, 1.2f, 25.0f, 15.0f, 1600.0f, 0.9f};
    pinMesh.pins = {swayPin};
    doc.meshes = {pinMesh};

    PinPhysicsClipCache pinCache;
    pinCache.clipIndex = 0;
    pinCache.durationSeconds = 1.0;
    pinCache.looping = true;
    pinCache.tracks = {PinPhysicsCacheTrack{0, 1, {{0.5f, -1.0f}, {1.5f, -2.0f}}}};
    doc.pinPhysicsCaches = {std::make_shared<const PinPhysicsClipCache>(pinCache)};

    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());
    const auto restored = DeserializeDocument(*bytes);
    REQUIRE(restored.document.has_value());
    CHECK(restored.document->physicsGlobals == doc.physicsGlobals);
    CHECK(restored.document->physicsConstraints == doc.physicsConstraints);
    CHECK(restored.document->constraintOrder == doc.constraintOrder);
    REQUIRE(restored.document->animations.size() == 1);
    CHECK(restored.document->animations[0].physicsTracks == doc.animations[0].physicsTracks);
    CHECK(restored.document->animations[0].pinTracks == doc.animations[0].pinTracks);
    REQUIRE(restored.document->meshes.size() == 1);
    REQUIRE(restored.document->meshes[0].pins.size() == 1);
    CHECK(restored.document->meshes[0].pins[0].sway == swayPin.sway);
    CHECK(restored.document->meshes[0].pins[0].physics == swayPin.physics);
    REQUIRE(restored.document->pinPhysicsCaches.size() == 1);
    CHECK(*restored.document->pinPhysicsCaches[0] == pinCache);
}

TEST_CASE("serialization round-trips layer solo flags and effective visibility")
{
    RigDocument doc;
    ImageLayer a;
    a.id = 1;
    a.name = "Body";
    a.width = 1;
    a.height = 1;
    a.visible = true;
    a.solo = false;
    a.rgbaPixels = {255, 0, 0, 255};

    ImageLayer b;
    b.id = 2;
    b.name = "Hair";
    b.width = 1;
    b.height = 1;
    b.visible = true;
    b.solo = true;
    b.matteLayerId = 1;
    b.matteMode = TrackMatteMode::AlphaInverted;
    b.rgbaPixels = {0, 255, 0, 255};

    ImageLayer c;
    c.id = 3;
    c.name = "HiddenSolo";
    c.width = 1;
    c.height = 1;
    c.visible = false;
    c.solo = true;
    c.rgbaPixels = {0, 0, 255, 255};

    doc.layers = {a, b, c};
    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());
    const auto restored = DeserializeDocument(*bytes);
    REQUIRE(restored.document.has_value());
    REQUIRE(restored.document->layers.size() == 3);
    CHECK(restored.document->layers[0].solo == false);
    CHECK(restored.document->layers[1].solo == true);
    CHECK(restored.document->layers[1].matteLayerId == 1u);
    CHECK(restored.document->layers[1].matteMode == TrackMatteMode::AlphaInverted);
    CHECK(restored.document->layers[2].solo == true);
    CHECK(restored.document->layers[2].matteLayerId == kNoLayer);
    CHECK(restored.document->layers[2].matteMode == TrackMatteMode::None);
    CHECK(HasAnySoloLayer(*restored.document));
    CHECK_FALSE(IsLayerEffectivelyVisible(*restored.document, restored.document->layers[0]));
    CHECK(IsLayerEffectivelyVisible(*restored.document, restored.document->layers[1]));
    CHECK_FALSE(IsLayerEffectivelyVisible(*restored.document, restored.document->layers[2]));
}

TEST_CASE("MeshWarp Coons patch evaluation, keyframe interpolation, and v22 round trip")
{
    MeshWarpGrid grid = CreateDefaultMeshWarpGrid(2, 2, true, 6);
    REQUIRE(IsMeshWarpValid(grid));
    REQUIRE(grid.points.size() == 9);

    // Undeformed grid must evaluate to identity UV everywhere.
    for (const Vec2 uv : {Vec2{0.0f, 0.0f}, Vec2{0.25f, 0.75f}, Vec2{0.5f, 0.5f}, Vec2{1.0f, 1.0f}})
    {
        const Vec2 out = EvaluateMeshWarpUv(grid, uv);
        CHECK(std::fabs(out.x - uv.x) < 1e-4f);
        CHECK(std::fabs(out.y - uv.y) < 1e-4f);
    }

    // Move center control point (row 1, col 1 -> index 4).
    MeshWarpGrid deformed = grid;
    deformed.points[4].position = Vec2{0.65f, 0.35f};
    const Vec2 centerOut = EvaluateMeshWarpUv(deformed, Vec2{0.5f, 0.5f});
    CHECK(std::fabs(centerOut.x - 0.65f) < 1e-4f);
    CHECK(std::fabs(centerOut.y - 0.35f) < 1e-4f);
    const Vec2 cornerOut = EvaluateMeshWarpUv(deformed, Vec2{0.0f, 0.0f});
    CHECK(std::fabs(cornerOut.x) < 1e-4f);
    CHECK(std::fabs(cornerOut.y) < 1e-4f);

    RigDocument doc;
    ImageLayer layer;
    layer.id = 10;
    layer.name = "WarpLayer";
    layer.width = 64;
    layer.height = 64;
    layer.rgbaPixels.assign(64u * 64u * 4u, 255u);
    layer.meshWarp = grid;
    doc.layers.push_back(layer);

    AnimationClip clip;
    clip.name = "Main";
    clip.durationSeconds = 1.0;
    LayerAnimationTrack track;
    track.layerId = 10;
    track.meshWarpKeys.push_back(MeshWarpKeyframe{0.0, grid.points, AnimationInterpolation::Linear});
    track.meshWarpKeys.push_back(MeshWarpKeyframe{1.0, deformed.points, AnimationInterpolation::Linear});
    clip.layerTracks.push_back(track);
    doc.animations.push_back(clip);

    // Midpoint interpolation at t = 0.5
    const MeshWarpGrid mid = EvaluateLayerMeshWarpAtTime(doc, doc.layers[0], 0, 0.5, AnimationPlayback::Clamp);
    REQUIRE(IsMeshWarpValid(mid));
    CHECK(std::fabs(mid.points[4].position.x - 0.575f) < 1e-4f);
    CHECK(std::fabs(mid.points[4].position.y - 0.425f) < 1e-4f);

    // v22 serialization round trip
    const auto bytes = SerializeDocument(doc);
    REQUIRE(bytes.has_value());
    const auto restored = DeserializeDocument(*bytes);
    REQUIRE(restored.document.has_value());
    REQUIRE(restored.document->layers.size() == 1);
    CHECK(restored.document->layers[0].meshWarp == grid);
    REQUIRE(restored.document->animations.size() == 1);
    REQUIRE(restored.document->animations[0].layerTracks.size() == 1);
    REQUIRE(restored.document->animations[0].layerTracks[0].meshWarpKeys.size() == 2);
    CHECK(restored.document->animations[0].layerTracks[0].meshWarpKeys[1].points[4].position == Vec2{0.65f, 0.35f});
}
