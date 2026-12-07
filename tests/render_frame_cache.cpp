#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "FrameCache.h"
#include "ImageImport.h"
#include "OffscreenRenderer.h"
#include "PngOutput.h"
#include "SpineJson.h"
#include "SpineProject.h"

#include <iostream>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace
{
std::filesystem::path MakeTempCacheDir(const char* tag)
{
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           ("ae_rig_test_" + std::string(tag) + "_" + std::to_string(ticks));
}

aerig::RigDocument MakeAnimatedRedLayerDoc()
{
    aerig::RigDocument doc;
    doc.bones = {{1, "Root", aerig::kNoBone, {{0.0f, 0.0f}}, 4.0f}};
    aerig::ImageLayer layer;
    layer.id = 1;
    layer.name = "RedSquare";
    layer.width = 4;
    layer.height = 4;
    layer.position = {4.0f, 2.0f};
    layer.rgbaPixels.resize(4u * 4u * 4u);
    for (std::size_t i = 0; i < 16; ++i)
    {
        layer.rgbaPixels[i * 4 + 0] = 255;
        layer.rgbaPixels[i * 4 + 1] = 20;
        layer.rgbaPixels[i * 4 + 2] = 40;
        layer.rgbaPixels[i * 4 + 3] = 255;
    }
    doc.layers = {std::move(layer)};

    aerig::Mesh mesh;
    mesh.name = "Mesh";
    mesh.layerId = 1;
    mesh.deformationMode = aerig::DeformationMode::BonesOnly;
    mesh.vertices = {
        {{4.0f, 2.0f}, {0.0f, 0.0f}, {{{1, 1.0f}}}},
        {{8.0f, 2.0f}, {1.0f, 0.0f}, {{{1, 1.0f}}}},
        {{8.0f, 6.0f}, {1.0f, 1.0f}, {{{1, 1.0f}}}},
        {{4.0f, 6.0f}, {0.0f, 1.0f}, {{{1, 1.0f}}}},
    };
    mesh.triangleIndices = {0, 1, 2, 0, 2, 3};
    doc.meshes = {std::move(mesh)};

    aerig::AnimationClip clip;
    clip.name = "MoveRight";
    clip.durationSeconds = 0.5;
    aerig::BoneAnimationTrack tr;
    tr.boneId = 1;
    tr.translation.x = {{0.0, 0.0f}, {0.5, 4.0f}};
    clip.boneTracks = {tr};
    doc.animations = {clip};
    doc.activeAnimationIndex = 0;
    doc.loopAnimation = false;
    return doc;
}
} // namespace

TEST_CASE("LZ4 FrameCache bakes, validates, detects stale edits, supports downsample/ROI, and cleans up")
{
    using namespace aerig::render;
    const std::filesystem::path cacheRoot = MakeTempCacheDir("frame_cache");
    std::error_code ec;
    std::filesystem::remove_all(cacheRoot, ec);

    aerig::RigDocument doc = MakeAnimatedRedLayerDoc();
    const std::uint64_t hashA = ComputeDocumentCacheHash(doc);
    CHECK(hashA != 0);
    CHECK(hashA == ComputeDocumentCacheHash(doc));

    const FrameCacheSpec spec = BuildFrameCacheSpec(doc, 0, 16, 8, 10.0);
    CHECK(InspectFrameCache(spec, std::nullopt, cacheRoot).status == FrameCacheStatus::Missing);

    std::uint32_t lastDone = 0;
    std::uint32_t reportedTotal = 0;
    std::string bakeErr;
    REQUIRE(PreRenderClipToCache(
        doc,
        spec,
        [&](std::uint32_t done, std::uint32_t total) {
            lastDone = done;
            reportedTotal = total;
        },
        nullptr,
        &bakeErr,
        cacheRoot));
    // duration=0.5s, fps=10, non-loop -> ceil(5)+1 = 6 frames (t=0.0..0.5s)
    CHECK(reportedTotal == 6u);
    CHECK(lastDone == 6u);

    const FrameCacheInfo validInfo = InspectFrameCache(spec, std::nullopt, cacheRoot);
    CHECK(validInfo.status == FrameCacheStatus::Valid);
    CHECK(validInfo.enabled);
    CHECK(validInfo.frameCount == 6u);
    CHECK(validInfo.totalBytes > 0u);

    // Resolution mismatch with same docHash reports Stale.
    FrameCacheSpec wrongSize = spec;
    wrongSize.width = 32;
    CHECK(InspectFrameCache(wrongSize, std::nullopt, cacheRoot).status == FrameCacheStatus::Stale);

    // Exact frame match against live RenderDocumentToRgba at frame 5 (t = 0.5s, shifted +4 px -> x=[8..12)).
    std::vector<std::uint8_t> liveRgba;
    DocumentRenderRequest fullReq;
    fullReq.width = 16;
    fullReq.height = 8;
    fullReq.canvasWidth = 16;
    fullReq.canvasHeight = 8;
    fullReq.fullRenderWidth = 16;
    fullReq.fullRenderHeight = 8;
    fullReq.document = &doc;
    fullReq.timeSeconds = 0.5;
    fullReq.evaluateAnimation = true;
    fullReq.docHash = hashA;
    std::string liveErr;
    REQUIRE(RenderDocumentToRgba(fullReq, liveRgba, liveErr));

    std::vector<std::uint8_t> cachedRgba;
    REQUIRE(TryReadCachedFrame(fullReq, 10.0, cachedRgba, cacheRoot));
    CHECK(cachedRgba == liveRgba);
    CHECK(cachedRgba[(2 * 16 + 9) * 4 + 0] == 255);
    CHECK(cachedRgba[(2 * 16 + 5) * 4 + 3] == 0);

    // 1/2 downsample cache read (16x8 -> 8x4): x=[8..12) becomes x=[4..6), y=[2..6) becomes y=[1..3).
    DocumentRenderRequest dsReq = fullReq;
    dsReq.width = 8;
    dsReq.height = 4;
    dsReq.fullRenderWidth = 8;
    dsReq.fullRenderHeight = 4;
    std::vector<std::uint8_t> dsRgba;
    REQUIRE(TryReadCachedFrame(dsReq, 10.0, dsRgba, cacheRoot));
    CHECK(dsRgba[(1 * 8 + 4) * 4 + 0] == 255);
    CHECK(dsRgba[(1 * 8 + 1) * 4 + 3] == 0);

    // Partial ROI cache read (right half 4x4 tile at roiOffsetX=4, fullRender=8x4): x=4 in full becomes x=0 in ROI.
    DocumentRenderRequest roiReq = dsReq;
    roiReq.width = 4;
    roiReq.height = 4;
    roiReq.roiOffsetX = 4;
    roiReq.roiOffsetY = 0;
    std::vector<std::uint8_t> roiRgba;
    REQUIRE(TryReadCachedFrame(roiReq, 10.0, roiRgba, cacheRoot));
    CHECK(roiRgba[(1 * 4 + 0) * 4 + 0] == 255);
    CHECK(roiRgba[(0 * 4 + 0) * 4 + 3] == 0);

    // Sub-frame request (motion blur half-frame t = 0.05s at 10 fps -> f=0.5) must return false for live render.
    DocumentRenderRequest subReq = fullReq;
    subReq.timeSeconds = 0.05;
    CHECK_FALSE(TryReadCachedFrame(subReq, 10.0, cachedRgba, cacheRoot));

    // Disable cache toggle keeps files intact while causing TryReadCachedFrame to miss.
    REQUIRE(SetFrameCacheEnabled(spec, false, cacheRoot));
    CHECK_FALSE(TryReadCachedFrame(fullReq, 10.0, cachedRgba, cacheRoot));
    CHECK_FALSE(InspectFrameCache(spec, std::nullopt, cacheRoot).enabled);
    REQUIRE(SetFrameCacheEnabled(spec, true, cacheRoot));
    REQUIRE(TryReadCachedFrame(fullReq, 10.0, cachedRgba, cacheRoot));

    // Editing document changes hash and causes Stale detection when prior hash is tracked.
    doc.color = {0.1f, 0.2f, 0.3f, 1.0f};
    const FrameCacheSpec editedSpec = BuildFrameCacheSpec(doc, 0, 16, 8, 10.0);
    CHECK(editedSpec.docHash != hashA);
    CHECK(InspectFrameCache(editedSpec, hashA, cacheRoot).status == FrameCacheStatus::Stale);

    // Mid-bake cancellation deletes partial directory cleanly.
    std::atomic<bool> cancel{false};
    CHECK_FALSE(PreRenderClipToCache(
        doc,
        editedSpec,
        [&](std::uint32_t done, std::uint32_t) {
            if (done >= 2)
            {
                cancel.store(true);
            }
        },
        &cancel,
        &bakeErr,
        cacheRoot));
    CHECK(InspectFrameCache(editedSpec, std::nullopt, cacheRoot).status == FrameCacheStatus::Missing);

    // Clear removes remaining cache files and reports non-zero freed bytes.
    CHECK(ClearAllFrameCaches(cacheRoot) > 0u);
    CHECK(InspectFrameCache(spec, std::nullopt, cacheRoot).status == FrameCacheStatus::Missing);

    std::filesystem::remove_all(cacheRoot, ec);
}

TEST_CASE("PNG sequence exports the active clip at native size with straight alpha and safe cancellation")
{
    using namespace aerig::render;
    struct TempFolder
    {
        std::filesystem::path root = MakeTempCacheDir("png_sequence");
        ~TempFolder()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }
    } temp;
    const auto parent = temp.root / L"序列导出";
    REQUIRE(std::filesystem::create_directories(parent));
    aerig::RigDocument doc = MakeAnimatedRedLayerDoc();
    doc.animations.insert(doc.animations.begin(), aerig::AnimationClip{"Unused", 2.0});
    doc.activeAnimationIndex = 1;
    doc.layers.front().opacity = 0.5f;
    const PngSequenceRequest request{.parentFolder = parent, .width = 16, .height = 8, .fps = 10};

    std::vector<std::uint32_t> progress;
    const auto first = ExportPngSequence(doc, request, {}, [&](std::uint32_t done, std::uint32_t total) {
        CHECK(total == 5);
        progress.push_back(done);
    });
    INFO(first.error);
    REQUIRE(first.status == PngSequenceStatus::Completed);
    CHECK(first.folder == parent / "Rig_PNG");
    CHECK(first.frameCount == 5);
    CHECK(progress == std::vector<std::uint32_t>{0, 1, 2, 3, 4, 5});
    CHECK_FALSE(std::filesystem::exists(first.folder / "frame_000006.png"));

    const auto start = aerig::LoadPngFile(first.folder / "frame_000001.png");
    const auto end = aerig::LoadPngFile(first.folder / "frame_000005.png");
    REQUIRE(start.layer.has_value());
    REQUIRE(end.layer.has_value());
    CHECK(start.layer->width == 16);
    CHECK(start.layer->height == 8);
    const auto pixel = [](const aerig::ImageLayer& layer, int x, int y, int channel) {
        return layer.rgbaPixels[(static_cast<std::size_t>(y) * layer.width + x) * 4 + channel];
    };
    CHECK(pixel(*start.layer, 5, 3, 0) == 255);
    CHECK(pixel(*start.layer, 5, 3, 1) == doctest::Approx(20).epsilon(0.1));
    CHECK(pixel(*start.layer, 5, 3, 2) == doctest::Approx(40).epsilon(0.1));
    CHECK(pixel(*start.layer, 5, 3, 3) == doctest::Approx(128).epsilon(0.02));
    CHECK(pixel(*start.layer, 10, 3, 3) == 0);
    CHECK(pixel(*end.layer, 10, 3, 3) == doctest::Approx(128).epsilon(0.02));
    CHECK(pixel(*end.layer, 5, 3, 3) == 0);

    const auto repeated = ExportPngSequence(doc, request);
    REQUIRE(repeated.status == PngSequenceStatus::Completed);
    CHECK(repeated.folder == parent / "Rig_PNG_2");
    CHECK(std::filesystem::exists(first.folder / "frame_000001.png"));

    for (const auto cancelAfter : {1u, 5u})
    {
        std::stop_source stop;
        const auto cancelled = ExportPngSequence(doc, request, stop.get_token(), [&](std::uint32_t done, std::uint32_t) {
            if (done == cancelAfter) stop.request_stop();
        });
        CHECK(cancelled.status == PngSequenceStatus::Cancelled);
        CHECK(cancelled.folder.empty());
        CHECK(std::distance(std::filesystem::directory_iterator(parent), std::filesystem::directory_iterator{}) == 2);
    }

    doc.animations.clear();
    auto still = request;
    still.fps = 30000.0 / 1001.0;
    still.durationWithoutClip = 3.0 * 1001.0 / 30000.0;
    const auto hostDuration = ExportPngSequence(doc, still);
    REQUIRE(hostDuration.status == PngSequenceStatus::Completed);
    CHECK(hostDuration.frameCount == 3);
    still.durationWithoutClip = 0;
    const auto noDuration = ExportPngSequence(doc, still);
    REQUIRE(noDuration.status == PngSequenceStatus::Completed);
    CHECK(noDuration.frameCount == 1);
    still.parentFolder = first.folder / "frame_000001.png";
    CHECK(ExportPngSequence(doc, still).status == PngSequenceStatus::Failed);
}

TEST_CASE("OffscreenRenderer renders Slots with tint-black, Additive blend, Skin swap, and DrawOrder animation")
{
    auto makeSolidLayer = [](aerig::LayerId id, const char* name, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
        aerig::ImageLayer layer;
        layer.id = id;
        layer.name = name;
        layer.width = 4;
        layer.height = 4;
        layer.rgbaPixels.resize(4 * 4 * 4);
        for (std::size_t i = 0; i < 16; ++i)
        {
            layer.rgbaPixels[i * 4 + 0] = r;
            layer.rgbaPixels[i * 4 + 1] = g;
            layer.rgbaPixels[i * 4 + 2] = b;
            layer.rgbaPixels[i * 4 + 3] = a;
        }
        return layer;
    };

    aerig::RigDocument doc;
    doc.color = {0.0f, 0.0f, 0.0f, 1.0f};
    doc.layers = {
        makeSolidLayer(1, "black_tex", 0, 0, 0, 255),
        makeSolidLayer(2, "red_tex", 200, 0, 0, 255),
        makeSolidLayer(3, "green_tex", 0, 200, 0, 255),
    };

    aerig::Slot sBack;
    sBack.id = 1;
    sBack.name = "back";
    sBack.color = {1.0f, 1.0f, 1.0f, 1.0f};
    sBack.darkColor = {0.0f, 0.0f, 0.5f}; // Blue tint-black on black texture -> ~128 blue!
    sBack.hasDarkColor = true;
    sBack.attachmentName = "item";

    aerig::Slot sFront;
    sFront.id = 2;
    sFront.name = "front";
    sFront.blendMode = aerig::BlendMode::Additive;
    sFront.attachmentName = "overlay";
    doc.slots = {sBack, sFront};

    aerig::Attachment attBlack;
    attBlack.name = "black";
    attBlack.type = aerig::AttachmentType::Region;
    attBlack.layerId = 1;
    attBlack.position = {8.0f, 8.0f};
    attBlack.width = 16.0f;
    attBlack.height = 16.0f;

    aerig::Attachment attRed = attBlack;
    attRed.name = "red";
    attRed.layerId = 2;

    aerig::Attachment attGreen = attBlack;
    attGreen.name = "green";
    attGreen.layerId = 3;

    doc.skins = {
        {.name = "default", .entries = {{1, "item", attBlack}, {2, "overlay", attRed}}},
        {.name = "alt", .entries = {{2, "overlay", attGreen}}},
    };

    // At t=0.5, move slot 1 (back) forward by +1 so back draws on top of front.
    aerig::AnimationClip clip;
    clip.name = "order";
    clip.durationSeconds = 1.0;
    clip.drawOrderKeys.push_back({0.5, {{1, 1}}});
    doc.animations.push_back(clip);
    doc.loopAnimation = false;

    auto renderPixelCenter = [&](double t) -> std::array<std::uint8_t, 4> {
        aerig::render::DocumentRenderRequest req;
        req.width = 16;
        req.height = 16;
        req.document = &doc;
        req.evaluateAnimation = true;
        req.timeSeconds = t;
        std::vector<std::uint8_t> rgba;
        std::string err;
        REQUIRE(aerig::render::RenderDocumentToRgba(req, rgba, err));
        const std::size_t idx = (8 * 16 + 8) * 4;
        return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2], rgba[idx + 3]};
    };

    // t=0.0: back (darkColor blue ~128) then front Additive (red ~200) -> (200, 0, 128, 255)
    const auto p0 = renderPixelCenter(0.0);
    CHECK(p0[0] >= 190);
    CHECK(p0[1] <= 10);
    CHECK(p0[2] >= 118);
    CHECK(p0[2] <= 138);

    // t=0.6: DrawOrder puts back (Normal blend, darkColor blue ~128) on top of front -> (0, 0, 128, 255)
    const auto pSwap = renderPixelCenter(0.6);
    CHECK(pSwap[0] <= 10);
    CHECK(pSwap[2] >= 118);
    CHECK(pSwap[2] <= 138);

    // Activate "alt" skin: front switches from red_tex to green_tex at t=0.0 -> (0, 200, 128, 255)
    doc.activeSkinNames = {"alt"};
    const auto pAlt = renderPixelCenter(0.0);
    CHECK(pAlt[0] <= 10);
    CHECK(pAlt[1] >= 190);
    CHECK(pAlt[2] >= 118);
}

TEST_CASE("OffscreenRenderer clips slots via ClippingAttachment stencil polygon and stops at clipEndSlotId")
{
    auto makeSolid = [](aerig::LayerId id, const char* name, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        aerig::ImageLayer l;
        l.id = id;
        l.name = name;
        l.width = 4;
        l.height = 4;
        l.rgbaPixels.resize(4 * 4 * 4);
        for (std::size_t i = 0; i < 16; ++i)
        {
            l.rgbaPixels[i * 4 + 0] = r;
            l.rgbaPixels[i * 4 + 1] = g;
            l.rgbaPixels[i * 4 + 2] = b;
            l.rgbaPixels[i * 4 + 3] = 255;
        }
        return l;
    };

    aerig::RigDocument doc;
    doc.color = {0.0f, 0.0f, 0.0f, 1.0f};
    doc.layers = {
        makeSolid(1, "red", 240, 0, 0),
        makeSolid(2, "blue", 0, 0, 240),
    };

    // Slot 1: Clipping polygon covering left half x=[0..8], y=[0..16], ending after Slot 2!
    aerig::Attachment clipAtt;
    clipAtt.name = "left_clip";
    clipAtt.type = aerig::AttachmentType::Clipping;
    clipAtt.clipEndSlotId = 2;
    clipAtt.vertices = {
        {{0.0f, 0.0f}, {}},
        {{8.0f, 0.0f}, {}},
        {{8.0f, 16.0f}, {}},
        {{0.0f, 16.0f}, {}},
    };

    // Slot 2: Full-canvas red region (clipped to left half!)
    aerig::Attachment redAtt;
    redAtt.name = "red_full";
    redAtt.type = aerig::AttachmentType::Region;
    redAtt.layerId = 1;
    redAtt.position = {8.0f, 8.0f};
    redAtt.width = 16.0f;
    redAtt.height = 16.0f;

    // Slot 3: Right-half blue region (after clipEndSlotId=2, so NOT clipped!)
    aerig::Attachment blueAtt;
    blueAtt.name = "blue_right";
    blueAtt.type = aerig::AttachmentType::Region;
    blueAtt.layerId = 2;
    blueAtt.position = {12.0f, 8.0f};
    blueAtt.width = 8.0f;
    blueAtt.height = 16.0f;

    doc.slots = {
        {.id = 1, .name = "clip", .attachmentName = "left_clip"},
        {.id = 2, .name = "clipped_red", .attachmentName = "red_full"},
        {.id = 3, .name = "unclipped_blue", .attachmentName = "blue_right"},
    };
    doc.skins = {{
        .name = "default",
        .entries = {{1, "left_clip", clipAtt}, {2, "red_full", redAtt}, {3, "blue_right", blueAtt}},
    }};

    aerig::render::DocumentRenderRequest req;
    req.width = 16;
    req.height = 16;
    req.document = &doc;
    std::vector<std::uint8_t> rgba;
    std::string err;
    REQUIRE(aerig::render::RenderDocumentToRgba(req, rgba, err));

    // Left pixel (4, 8): inside clip -> red!
    const std::size_t leftIdx = (8 * 16 + 4) * 4;
    CHECK(rgba[leftIdx + 0] >= 230);
    CHECK(rgba[leftIdx + 2] <= 10);

    // Right pixel (12, 8): outside clip for red, unclipped for blue -> pure blue!
    const std::size_t rightIdx = (8 * 16 + 12) * 4;
    CHECK(rgba[rightIdx + 0] <= 10);
    CHECK(rgba[rightIdx + 2] >= 230);
}

TEST_CASE("Render real Spine 4.2 samples (celestial-circus & mix-and-match) to verify visual fidelity")
{
    auto renderSample = [](const std::filesystem::path& jsonPath,
                           const std::string& extraSkin,
                           const std::filesystem::path& outPng) {
        if (!std::filesystem::exists(jsonPath)) return;
        aerig::SpineImportOptions opts;
        opts.autoFitCanvas = true;
        opts.canvasWidth = 640.0f;
        opts.canvasHeight = 480.0f;
        auto res = aerig::ImportSpineAnyFile(jsonPath, opts);
        if (!res.document.has_value())
        {
            std::cout << "[renderSample] FAILED " << jsonPath.string() << ": " << res.errorMessage << "\n";
        }
        REQUIRE(res.document.has_value());
        std::cout << "[renderSample] OK " << jsonPath.filename().string()
                  << " v=" << res.report.spineVersion
                  << " bones=" << res.document->bones.size()
                  << " slots=" << res.document->slots.size()
                  << " skins=" << res.document->skins.size()
                  << " layers=" << res.document->layers.size()
                  << " ik=" << res.document->ikConstraints.size()
                  << " tc=" << res.document->transformConstraints.size()
                  << " pc=" << res.document->pathConstraints.size()
                  << " phys=" << res.document->physicsConstraints.size()
                  << " anims=" << res.document->animations.size() << "\n";
        res.document->color = {0.12f, 0.13f, 0.15f, 1.0f};
        if (!extraSkin.empty())
        {
            res.document->activeSkinNames = {extraSkin};
        }
        aerig::render::DocumentRenderRequest req;
        req.width = 640;
        req.height = 480;
        req.document = &*res.document;
        req.evaluateAnimation = true;
        req.timeSeconds = 0.0;
        std::vector<std::uint8_t> rgba;
        std::string err;
        REQUIRE(aerig::render::RenderDocumentToRgba(req, rgba, err));
        const std::string png = aerig::render::EncodePng(640, 480, rgba);
        REQUIRE(!png.empty());
        std::ofstream out(outPng, std::ios::binary | std::ios::trunc);
        out.write(png.data(), static_cast<std::streamsize>(png.size()));
        CHECK(out.good());
    };

    renderSample("D:/ae-rig/build/spine-samples/celestial-circus/celestial-circus-pro.json",
                 "",
                 "D:/ae-rig/build/spine-samples/celestial-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/mix-and-match/mix-and-match-pro.json",
                 "full-skins/girl",
                 "D:/ae-rig/build/spine-samples/mix-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/bd2-char000201/char000201.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/bd2-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/bd2-cutscene-char000201/cutscene_char000201.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/bd2-cutscene-000201-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/bd2-cutscene-char000101/cutscene_char000101.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/bd2-cutscene-000101-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/bd2-cutscene_char103501/cutscene_char103501.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/bd2-cutscene-103501-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/bd2-cutscene_char103401/cutscene_char103401.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/bd2-cutscene-103401-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/nikke-neon/neon.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/nikke-neon-preview.png");
    renderSample("D:/ae-rig/build/spine-samples/bd2-dating21/illust_dating21.skel",
                 "",
                 "D:/ae-rig/build/spine-samples/bd2-dating21-preview.png");
}

TEST_CASE("FrameCache PngSequence mode writes standard PNG frames and reads full + downsampled ROI")
{
    const auto cacheRoot = MakeTempCacheDir("png_seq_cache");
    aerig::RigDocument doc;
    doc.color = {0.1f, 0.2f, 0.3f, 1.0f};
    aerig::ImageLayer layer;
    layer.id = 1;
    layer.name = "box";
    layer.width = 8;
    layer.height = 8;
    layer.position = {4.0f, 4.0f};
    layer.rgbaPixels.assign(8 * 8 * 4, 0u);
    for (int i = 0; i < 64; ++i)
    {
        layer.rgbaPixels[i * 4 + 0] = 220;
        layer.rgbaPixels[i * 4 + 1] = 80;
        layer.rgbaPixels[i * 4 + 2] = 40;
        layer.rgbaPixels[i * 4 + 3] = 255;
    }
    doc.layers.push_back(layer);
    aerig::AnimationClip clip;
    clip.name = "move";
    clip.durationSeconds = 0.2;
    doc.animations.push_back(clip);
    doc.loopAnimation = true;

    const auto spec = aerig::render::BuildFrameCacheSpec(
        doc, 0, 16, 16, 10.0, aerig::render::FrameCacheFormat::PngSequence);
    std::string err;
    REQUIRE(aerig::render::PreRenderClipToCache(doc, spec, {}, nullptr, &err, cacheRoot));

    const auto info = aerig::render::InspectFrameCache(spec, std::nullopt, cacheRoot);
    CHECK(info.status == aerig::render::FrameCacheStatus::Valid);
    CHECK(info.format == aerig::render::FrameCacheFormat::PngSequence);
    CHECK(info.frameCount == 2);
    CHECK(std::filesystem::exists(info.cacheDir / "frame_000000.png"));
    CHECK(std::filesystem::exists(info.cacheDir / "frame_000001.png"));

    aerig::render::DocumentRenderRequest req;
    req.width = 16;
    req.height = 16;
    req.canvasWidth = 16;
    req.canvasHeight = 16;
    req.fullRenderWidth = 16;
    req.fullRenderHeight = 16;
    req.document = &doc;
    req.docHash = spec.docHash;
    req.evaluateAnimation = true;
    // Test loop 3 (t = 0.5s -> frame 5 -> 5 % 2 = 1) to verify looped PNG sequence cache hit!
    req.timeSeconds = 0.5;
    std::vector<std::uint8_t> cachedRgba;
    REQUIRE(aerig::render::TryReadCachedFrame(req, 10.0, cachedRgba, cacheRoot));
    REQUIRE(cachedRgba.size() == 16 * 16 * 4);
    const std::size_t center = (6 * 16 + 6) * 4;
    CHECK(cachedRgba[center + 0] >= 210);
    CHECK(cachedRgba[center + 1] >= 70);

    std::error_code ec;
    std::filesystem::remove_all(cacheRoot, ec);
}

TEST_CASE("Find and benchmark ~300-frame animation in dating23_1")
{
    const std::filesystem::path p = "D:/ae-rig/build/spine-samples/bd2-dating23_1/illust_dating23_1.skel";
    if (!std::filesystem::exists(p)) return;
    aerig::SpineImportOptions opts;
    opts.autoFitCanvas = true;
    opts.canvasWidth = 1280.0f;
    opts.canvasHeight = 720.0f;
    auto res = aerig::ImportSpineAnyFile(p, opts);
    REQUIRE(res.document.has_value());
    auto& doc = *res.document;
    std::size_t longestIdx = 0;
    for (std::size_t i = 0; i < doc.animations.size(); ++i)
    {
        const auto& a = doc.animations[i];
        if (a.durationSeconds > doc.animations[longestIdx].durationSeconds)
        {
            longestIdx = i;
        }
        if (a.durationSeconds >= 6.0 || i < 5)
        {
            std::cout << "  anim[" << i << "] " << a.name
                      << " dur=" << a.durationSeconds << "s (" << (a.durationSeconds * 30.0) << "f@30)"
                      << " bones=" << a.boneTracks.size()
                      << " slots=" << a.slotTracks.size()
                      << " deforms=" << a.deformTracks.size()
                      << " drawOrders=" << a.drawOrderKeys.size() << "\n";
        }
    }
    doc.activeAnimationIndex = static_cast<std::uint32_t>(longestIdx);
    std::cout << "Benchmarking longest anim[" << longestIdx << "] " << doc.animations[longestIdx].name << ":\n";
    std::vector<std::uint8_t> rgba;
    std::string err;
    for (int f = 0; f <= 290; f += 20)
    {
        const auto t0 = std::chrono::steady_clock::now();
        aerig::render::DocumentRenderRequest req;
        req.width = 1280;
        req.height = 720;
        req.document = &doc;
        req.evaluateAnimation = true;
        req.timeSeconds = static_cast<double>(f) / 30.0;
        REQUIRE(aerig::render::RenderDocumentToRgba(req, rgba, err));
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        std::cout << "  frame=" << f << " t=" << req.timeSeconds << "s -> " << ms << " ms\n";
    }
}
