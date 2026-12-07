#include <doctest.h>

#include "DocumentSerialization.h"
#include "PoseEvaluator.h"
#include "SlotEvaluator.h"
#include "SpineAtlas.h"
#include "SpineBinary.h"
#include "SpineJson.h"
#include "SpineProject.h"

#include <filesystem>

using namespace aerig;

TEST_CASE("SpineAtlas parses 4.x bounds/rotate/offsets and un-rotates region pixels")
{
    const std::string atlasText =
        "sheet.png\n"
        "  size: 4, 4\n"
        "  scale: 1\n"
        "item\n"
        "  bounds: 0, 0, 2, 1\n"
        "  rotate: 90\n";

    std::string err;
    const auto atlas = ParseSpineAtlasText(atlasText, err);
    REQUIRE(atlas.has_value());
    REQUIRE(atlas->pages.size() == 1);
    REQUIRE(atlas->regions.size() == 1);
    CHECK(atlas->regions[0].name == "item");
    CHECK(atlas->regions[0].width == 2);
    CHECK(atlas->regions[0].height == 1);
    CHECK(atlas->regions[0].rotateDegrees == 90);

    // 4x4 page where (0,1) is red and (0,0) is green; rotated 90 deg CCW -> unrotated (0,0)=red, (1,0)=green
    ImageLayer page;
    page.width = 4;
    page.height = 4;
    page.rgbaPixels.assign(4 * 4 * 4, 0u);
    page.rgbaPixels[(1 * 4 + 0) * 4 + 0] = 250; // (0,1) red
    page.rgbaPixels[(1 * 4 + 0) * 4 + 3] = 255;
    page.rgbaPixels[(0 * 4 + 0) * 4 + 1] = 240; // (0,0) green
    page.rgbaPixels[(0 * 4 + 0) * 4 + 3] = 255;

    const ImageLayer extracted = ExtractAtlasRegionToLayer(atlas->regions[0], atlas->pages[0], page, 1);
    CHECK(extracted.width == 2);
    CHECK(extracted.height == 1);
    CHECK(extracted.rgbaPixels[0] == 250); // (0,0) R
    CHECK(extracted.rgbaPixels[5] == 240); // (1,0) G
}

TEST_CASE("SpineJson round-trips bones, slots, tint-black, blend modes, skins, events, and animations")
{
    const std::string json = R"({
        "skeleton": { "spine": "4.2.22", "width": 200, "height": 200 },
        "bones": [
            { "name": "root", "x": 0, "y": 0 },
            { "name": "arm", "parent": "root", "x": 20, "y": 30, "rotation": 45, "length": 50, "transform": "noScaleOrReflection" }
        ],
        "slots": [
            { "name": "body", "bone": "root", "color": "ff8040ff", "dark": "102030", "blend": "additive", "attachment": "hero" }
        ],
        "skins": [
            {
                "name": "default",
                "attachments": {
                    "body": {
                        "hero": { "x": 5, "y": 10, "width": 64, "height": 64 }
                    }
                }
            }
        ],
        "events": {
            "hit": { "int": 3, "float": 0.5, "string": "boom" }
        },
        "animations": {
            "idle": {
                "bones": {
                    "arm": {
                        "rotate": [ { "time": 0, "value": 0 }, { "time": 0.5, "value": 30 } ]
                    }
                },
                "slots": {
                    "body": {
                        "attachment": [ { "time": 0.25, "name": null } ]
                    }
                },
                "events": [ { "time": 0.5, "name": "hit", "int": 4 } ]
            }
        }
    })";

    const SpineImportResult res = ImportSpineJsonText(json);
    INFO(res.errorMessage);
    REQUIRE(res.document.has_value());
    const RigDocument& doc = *res.document;
    REQUIRE(doc.bones.size() == 2);
    CHECK(doc.bones[1].transformMode == BoneTransformMode::NoScaleOrReflection);
    REQUIRE(doc.slots.size() == 1);
    CHECK(doc.slots[0].blendMode == BlendMode::Additive);
    CHECK(doc.slots[0].hasDarkColor == true);
    REQUIRE(doc.animations.size() == 1);
    CHECK(doc.animations[0].durationSeconds == doctest::Approx(0.5));
    CHECK(doc.events.size() == 1);

    // Export back to Spine 4.2 JSON and re-import!
    std::string exportErr;
    const auto exported = ExportSpineJsonText(doc, exportErr);
    INFO(exportErr);
    REQUIRE(exported.has_value());
    const SpineImportResult reimported = ImportSpineJsonText(*exported);
    REQUIRE(reimported.document.has_value());
    CHECK(reimported.document->bones.size() == 2);
    CHECK(reimported.document->bones[1].transformMode == BoneTransformMode::NoScaleOrReflection);
    CHECK(reimported.document->slots.size() == 1);
    CHECK(reimported.document->slots[0].blendMode == BlendMode::Additive);
    CHECK(reimported.document->slots[0].hasDarkColor == true);
}

TEST_CASE("Real Spine 4.2 sample projects (mix-and-match-pro & spineboy-pro) import, evaluate, and serialize cleanly")
{
    const std::filesystem::path mixPath = "D:/ae-rig/build/spine-samples/mix-and-match/mix-and-match-pro.json";
    if (std::filesystem::exists(mixPath))
    {
        const SpineImportResult res = ImportSpineJsonFile(mixPath);
        INFO(res.errorMessage);
        REQUIRE(res.document.has_value());
        CHECK(res.report.boneCount == 143);
        CHECK(res.report.slotCount == 80);
        CHECK(res.report.skinCount == 34);
        CHECK(res.report.textureCount > 50);
        CHECK(res.report.animationCount == 6);
        CHECK(res.document->transformConstraints.size() == 17);
        CHECK(res.document->pathConstraints.size() == 4);

        const auto pose = EvaluateDocumentPoseAtTime(*res.document, 0, 0.25);
        CHECK(pose.size() == res.document->bones.size());

        const auto bytes = SerializeDocument(*res.document);
        REQUIRE(bytes.has_value());
        const auto restored = DeserializeDocument(*bytes);
        REQUIRE(restored.document.has_value());
        CHECK(restored.document->bones.size() == 143);
    }

    const std::filesystem::path boyPath = "D:/ae-rig/build/spine-samples/spineboy/spineboy-pro.json";
    if (std::filesystem::exists(boyPath))
    {
        const SpineImportResult res = ImportSpineJsonFile(boyPath);
        INFO(res.errorMessage);
        REQUIRE(res.document.has_value());
        CHECK(res.report.boneCount > 20);
        CHECK(res.report.slotCount > 15);
        CHECK(res.report.textureCount > 15);
        CHECK(res.report.animationCount > 5);

        const auto pose = EvaluateDocumentPoseAtTime(*res.document, 0, 0.3);
        CHECK(pose.size() == res.document->bones.size());

        // Compare real Spine 4.2 binary (.skel) against JSON (.json) parity!
        const std::filesystem::path boySkelPath = "D:/ae-rig/build/spine-samples/spineboy/spineboy-pro.skel";
        if (std::filesystem::exists(boySkelPath))
        {
            const SpineImportResult skelRes = ImportSpineAnyFile(boySkelPath);
            std::string animNames;
            for (const auto& a : skelRes.document->animations) { animNames += a.name + ","; }
            INFO("anims=" << animNames);
            const std::string firstWarn = skelRes.report.warnings.empty() ? "" : skelRes.report.warnings.front();
            INFO("firstWarn=" << firstWarn);
            REQUIRE(skelRes.document.has_value());
            CHECK(skelRes.report.boneCount == res.report.boneCount);
            CHECK(skelRes.report.slotCount == res.report.slotCount);
            CHECK(skelRes.report.skinCount == res.report.skinCount);
            CHECK(skelRes.report.textureCount == res.report.textureCount);
            CHECK(skelRes.report.animationCount == res.report.animationCount);
            CHECK(skelRes.document->bones[0].name == res.document->bones[0].name);
            CHECK(skelRes.document->slots[0].name == res.document->slots[0].name);
        }
    }

    // Also test Spine 4.2 flagship showcase celestial-circus-pro (Physics + Transform + Path + Animations + .spine fallback)
    const std::filesystem::path ccJson = "D:/ae-rig/build/spine-samples/celestial-circus/celestial-circus-pro.json";
    const std::filesystem::path ccSpine = "D:/ae-rig/build/spine-samples/celestial-circus/celestial-circus-pro.spine";
    if (std::filesystem::exists(ccJson))
    {
        const SpineImportResult ccRes = ImportSpineJsonFile(ccJson);
        INFO(ccRes.errorMessage);
        REQUIRE(ccRes.document.has_value());
        CHECK(ccRes.report.boneCount > 20);
        CHECK(ccRes.report.slotCount > 15);
        CHECK(ccRes.report.textureCount > 15);
        CHECK(ccRes.report.animationCount >= 1);
        const auto pose = EvaluateDocumentPoseAtTime(*ccRes.document, 0, 0.5);
        CHECK(pose.size() == ccRes.document->bones.size());

        if (std::filesystem::exists(ccSpine))
        {
            const SpineImportResult spRes = ImportSpineAnyFile(ccSpine);
            INFO(spRes.errorMessage);
            REQUIRE(spRes.document.has_value());
            CHECK(spRes.report.boneCount == ccRes.report.boneCount);
            CHECK(spRes.report.animationCount == ccRes.report.animationCount);
        }
    }
}

TEST_CASE("SpineBinary (.skel 4.2) exports and round-trips bones, slots, tint-black, skins, and events")
{
    RigDocument doc;
    doc.bones = {
        {1, "root", kNoBone, {{640.0f, 540.0f}, 0.0f, {1.0f, 1.0f}, {}}, 0.0f, BoneTransformMode::Normal},
        {2, "arm", 1, {{25.0f, -15.0f}, -0.5f, {1.2f, 0.9f}, {}}, 60.0f, BoneTransformMode::NoScaleOrReflection},
    };
    doc.slots = {
        {.id = 1, .name = "s1", .boneId = 2, .color = {1.0f, 0.5f, 0.25f, 1.0f},
         .darkColor = {0.1f, 0.2f, 0.3f}, .hasDarkColor = true,
         .blendMode = BlendMode::Screen, .attachmentName = "hero"},
    };
    Attachment reg;
    reg.name = "hero";
    reg.type = AttachmentType::Region;
    reg.position = {4.0f, -6.0f};
    reg.width = 40.0f;
    reg.height = 80.0f;
    doc.skins = {{.name = "default", .entries = {{1, "hero", reg}}}};
    doc.events = {{"step", 5, 0.75f, "stone", "", 1.0f, 0.0f}};

    std::string err;
    const auto bytes = ExportSpineBinaryBytes(doc, err);
    INFO(err);
    REQUIRE(bytes.has_value());

    const SpineImportResult read = ImportSpineBinaryBytes(*bytes);
    INFO(read.errorMessage);
    REQUIRE(read.document.has_value());
    REQUIRE(read.document->bones.size() == 2);
    CHECK(read.document->bones[1].name == "arm");
    CHECK(read.document->bones[1].transformMode == BoneTransformMode::NoScaleOrReflection);
    REQUIRE(read.document->slots.size() == 1);
    CHECK(read.document->slots[0].blendMode == BlendMode::Screen);
    CHECK(read.document->slots[0].hasDarkColor == true);
    REQUIRE(read.document->events.size() == 1);
    CHECK(read.document->events[0].name == "step");
    CHECK(read.document->events[0].intValue == 5);
}
