#include <doctest.h>

#include "ArapDeformer.h"
#include "BoneTransforms.h"

#include <cmath>
#include <numbers>

using namespace aerig;

namespace
{
Mesh MakeGridMesh(int cols, int rows, float spacing)
{
    Mesh mesh;
    mesh.name = "Grid";
    mesh.deformationMode = DeformationMode::PinsOnly;
    mesh.vertices.reserve(static_cast<std::size_t>((cols + 1) * (rows + 1)));
    for (int r = 0; r <= rows; ++r)
    {
        for (int c = 0; c <= cols; ++c)
        {
            Vertex v;
            v.position = {static_cast<float>(c) * spacing, static_cast<float>(r) * spacing};
            v.uv = {static_cast<float>(c) / static_cast<float>(cols),
                    static_cast<float>(r) / static_cast<float>(rows)};
            mesh.vertices.push_back(v);
        }
    }
    const auto idx = [cols](int c, int r) {
        return static_cast<std::uint32_t>(r * (cols + 1) + c);
    };
    for (int r = 0; r < rows; ++r)
    {
        for (int c = 0; c < cols; ++c)
        {
            const std::uint32_t a = idx(c, r);
            const std::uint32_t b = idx(c + 1, r);
            const std::uint32_t d = idx(c, r + 1);
            const std::uint32_t e = idx(c + 1, r + 1);
            mesh.triangleIndices.insert(mesh.triangleIndices.end(), {a, b, e, a, e, d});
        }
    }
    return mesh;
}

std::vector<Vec2> RestPositions(const Mesh& mesh)
{
    std::vector<Vec2> pos;
    pos.reserve(mesh.vertices.size());
    for (const Vertex& v : mesh.vertices)
    {
        pos.push_back(v.position);
    }
    return pos;
}
} // namespace

TEST_CASE("ARAP preserves rigid translation and rotation of pinned meshes")
{
    const Mesh strip = MakeGridMesh(6, 2, 20.0f);
    const auto rest = RestPositions(strip);

    std::vector<Pin> pins = {
        {.id = 1, .kind = PinKind::Position, .position = {0.0f, 20.0f}, .targetPosition = {50.0f, -10.0f}},
        {.id = 2, .kind = PinKind::Position, .position = {120.0f, 20.0f}, .targetPosition = {170.0f, -10.0f}},
    };
    const auto deformer = ArapMeshDeformer::Create(rest, strip.triangleIndices, pins);
    REQUIRE(deformer.has_value());

    // Rigid translation (+50, -30).
    const auto translated = deformer->Solve(pins, 6);
    REQUIRE(translated.size() == rest.size());
    for (std::size_t i = 0; i < rest.size(); ++i)
    {
        CHECK(translated[i].x == doctest::Approx(rest[i].x + 50.0f).epsilon(1e-2));
        CHECK(translated[i].y == doctest::Approx(rest[i].y - 30.0f).epsilon(1e-2));
    }

    // Rigid 45-degree rotation around (0, 20).
    const float angle = std::numbers::pi_v<float> / 4.0f;
    const float c = std::cos(angle);
    const float s = std::sin(angle);
    pins[0].targetPosition = pins[0].position;
    pins[1].targetPosition = {120.0f * c, 20.0f + 120.0f * s};
    const auto rotated = deformer->Solve(pins, 10);
    REQUIRE(rotated.size() == rest.size());
    for (std::size_t i = 0; i < rest.size(); ++i)
    {
        const float dx = rest[i].x;
        const float dy = rest[i].y - 20.0f;
        const float expX = dx * c - dy * s;
        const float expY = 20.0f + dx * s + dy * c;
        CHECK(rotated[i].x == doctest::Approx(expX).epsilon(0.15));
        CHECK(rotated[i].y == doctest::Approx(expY).epsilon(0.15));
    }
}

TEST_CASE("ARAP binds interior pins barycentrically and bends with Bend pins")
{
    Mesh quad = MakeGridMesh(2, 2, 40.0f);
    const auto rest = RestPositions(quad);

    // Pin 1 anchored at left-middle, Pin 2 inside an interior triangle (not on any vertex).
    std::vector<Pin> pins = {
        {.id = 1, .kind = PinKind::Position, .position = {0.0f, 40.0f}, .targetPosition = {0.0f, 40.0f}},
        {.id = 2, .kind = PinKind::Position, .position = {55.0f, 52.0f}, .targetPosition = {75.0f, 72.0f}},
    };
    const auto deformer = ArapMeshDeformer::Create(rest, quad.triangleIndices, pins);
    REQUIRE(deformer.has_value());
    const auto solved = deformer->Solve(pins, 8);
    // Find triangle containing (55, 52): vertices (1,1)=4, (2,1)=5, (2,2)=8 -> (40,40), (80,40), (80,80).
    // (55, 52) = 0.375*(40,40) + 0.325*(80,40) + 0.3*(80,80) = (15+26+24, 15+13+24)? Wait:
    // w4 = (80 - 55)/40 = 0.625, w8 = (52 - 40)/40 = 0.3, w5 = 1 - 0.625 - 0.3 = 0.075 ->
    // x = 0.625*40 + 0.075*80 + 0.3*80 = 25 + 6 + 24 = 55; y = 0.625*40 + 0.075*40 + 0.3*80 = 25 + 3 + 24 = 52!
    const float movedX = 0.625f * solved[4].x + 0.075f * solved[5].x + 0.3f * solved[8].x;
    const float movedY = 0.625f * solved[4].y + 0.075f * solved[5].y + 0.3f * solved[8].y;
    CHECK(movedX == doctest::Approx(75.0f).epsilon(0.05));
    CHECK(movedY == doctest::Approx(72.0f).epsilon(0.05));

    // Bend pin rotates & scales neighborhood around (80, 40).
    std::vector<Pin> bendPins = {
        {.id = 1, .kind = PinKind::Position, .position = {0.0f, 40.0f}, .targetPosition = {0.0f, 40.0f}},
        {.id = 2,
         .kind = PinKind::Bend,
         .position = {80.0f, 40.0f},
         .targetPosition = {80.0f, 40.0f},
         .rotationRadians = 0.6f,
         .scale = 1.3f,
         .radius = 60.0f},
    };
    const auto bendDeformer = ArapMeshDeformer::Create(rest, quad.triangleIndices, bendPins);
    REQUIRE(bendDeformer.has_value());
    const auto bent = bendDeformer->Solve(bendPins, 8);
    // Vertex (80, 80) is at index 8 (below (80, 40)): positive rotation + scale moves it left and farther.
    CHECK(bent[8].x < 75.0f);
    const float distRest = 40.0f;
    const float distBent = std::hypot(bent[8].x - bent[5].x, bent[8].y - bent[5].y);
    CHECK(distBent > distRest * 1.05f);
}

TEST_CASE("Starch pins and vertex stiffness reduce bending in stiffened regions")
{
    Mesh softStrip = MakeGridMesh(8, 2, 20.0f);
    const auto rest = RestPositions(softStrip);

    // Anchor two root pins so the strip forms a cantilever beam, and pull the tip down.
    std::vector<Pin> basePins = {
        {.id = 1, .kind = PinKind::Position, .position = {0.0f, 20.0f}, .targetPosition = {0.0f, 20.0f}},
        {.id = 2, .kind = PinKind::Position, .position = {20.0f, 20.0f}, .targetPosition = {20.0f, 20.0f}},
        {.id = 3, .kind = PinKind::Position, .position = {160.0f, 20.0f}, .targetPosition = {160.0f, 100.0f}},
    };
    const auto softPos = DeformMeshWithPins(softStrip, rest, basePins, 8);

    // Add a strong Starch pin over the middle region (around x=80, y=20).
    std::vector<Pin> starchPins = basePins;
    starchPins.push_back({
        .id = 4,
        .kind = PinKind::Starch,
        .position = {80.0f, 20.0f},
        .targetPosition = {80.0f, 20.0f},
        .stiffness = 30.0f,
        .radius = 50.0f,
    });
    const auto stiffPos = DeformMeshWithPins(softStrip, rest, starchPins, 8);

    // Measure local angular deviation across the middle segments (indices 11->13->15 along center row r=1).
    const auto angleOf = [](Vec2 a, Vec2 b) {
        return std::atan2(b.y - a.y, b.x - a.x);
    };
    const float softBend = std::abs(angleOf(softPos[13], softPos[15]) - angleOf(softPos[11], softPos[13]));
    const float stiffBend = std::abs(angleOf(stiffPos[13], stiffPos[15]) - angleOf(stiffPos[11], stiffPos[13]));
    REQUIRE(softBend > 0.03f);
    CHECK(stiffBend < softBend * 0.6f);

    // Per-vertex stiffness on the same middle vertices also stiffens the segment.
    softStrip.vertexStiffness.assign(softStrip.vertices.size(), 0.0f);
    for (std::size_t idx : {2u, 3u, 4u, 5u, 6u, 11u, 12u, 13u, 14u, 15u, 20u, 21u, 22u, 23u, 24u})
    {
        softStrip.vertexStiffness[idx] = 30.0f;
    }
    const auto vertexStiffPos = DeformMeshWithPins(softStrip, rest, basePins, 8);
    const float vertexStiffBend = std::abs(
        angleOf(vertexStiffPos[13], vertexStiffPos[15]) - angleOf(vertexStiffPos[11], vertexStiffPos[13]));
    CHECK(vertexStiffBend < softBend * 0.6f);
}

TEST_CASE("DeformMesh handles BonesOnly, PinsOnly, and BonesThenPins with bone-bound pins")
{
    Mesh mesh = MakeGridMesh(4, 1, 25.0f);
    for (Vertex& v : mesh.vertices)
    {
        v.weights[0] = {1, 1.0f};
    }

    std::vector<Bone> bones = {
        {1, "Root", kNoBone, {{0.0f, 0.0f}}, 100.0f},
    };
    std::vector<Transform2D> pose = {
        {{100.0f, 50.0f}, 0.0f, {1.0f, 1.0f}, {}},
    };
    const auto palette = BuildSkinningPalette(bones, pose);
    REQUIRE(palette.has_value());

    mesh.pins = {
        {.id = 1,
         .kind = PinKind::Position,
         .position = {0.0f, 12.5f},
         .targetPosition = {0.0f, 12.5f},
         .boneId = 1},
        {.id = 2,
         .kind = PinKind::Position,
         .position = {100.0f, 12.5f},
         .targetPosition = {100.0f, 42.5f},
         .boneId = kNoBone},
    };

    // BonesOnly ignores pins and translates every vertex by (+100, +50).
    mesh.deformationMode = DeformationMode::BonesOnly;
    const auto bonesOnly = DeformMesh(mesh, *palette);
    CHECK(bonesOnly[0].x == doctest::Approx(100.0f));
    CHECK(bonesOnly[0].y == doctest::Approx(50.0f));
    CHECK(bonesOnly[4].x == doctest::Approx(200.0f));
    CHECK(bonesOnly[4].y == doctest::Approx(50.0f));

    // PinsOnly ignores bones and rotates around pin 1 at (0, 12.5) while pulling tip to (100, 42.5).
    mesh.deformationMode = DeformationMode::PinsOnly;
    const auto pinsOnly = DeformMesh(mesh, *palette);
    CHECK(0.5f * (pinsOnly[0].x + pinsOnly[5].x) == doctest::Approx(0.0f).epsilon(0.1));
    CHECK(0.5f * (pinsOnly[0].y + pinsOnly[5].y) == doctest::Approx(12.5f).epsilon(0.1));
    CHECK(0.5f * (pinsOnly[4].x + pinsOnly[9].x) == doctest::Approx(100.0f).epsilon(0.5));
    CHECK(0.5f * (pinsOnly[4].y + pinsOnly[9].y) == doctest::Approx(42.5f).epsilon(0.5));

    // BonesThenPins skins first (+100, +50), transforms bone-bound pin 1 to (100, 62.5),
    // and pulls unbound pin 2 to its document-space target (100, 42.5).
    mesh.deformationMode = DeformationMode::BonesThenPins;
    const auto combined = DeformMesh(mesh, *palette);
    CHECK(combined[0].x == doctest::Approx(100.0f).epsilon(1.0));
    CHECK(combined[0].y == doctest::Approx(50.0f).epsilon(1.0));
    const float midTipX = 0.5f * (combined[4].x + combined[9].x);
    const float midTipY = 0.5f * (combined[4].y + combined[9].y);
    CHECK(midTipX == doctest::Approx(100.0f).epsilon(0.5));
    CHECK(midTipY == doctest::Approx(42.5f).epsilon(0.5));
}

TEST_CASE("ARAP solves a dense 900-vertex mesh accurately")
{
    const Mesh dense = MakeGridMesh(29, 29, 10.0f); // 30x30 = 900 vertices, 1682 triangles.
    const auto rest = RestPositions(dense);
    std::vector<Pin> pins = {
        {.id = 1, .kind = PinKind::Position, .position = {0.0f, 0.0f}, .targetPosition = {0.0f, 0.0f}},
        {.id = 2, .kind = PinKind::Position, .position = {290.0f, 290.0f}, .targetPosition = {320.0f, 260.0f}},
    };
    const auto deformer = ArapMeshDeformer::Create(rest, dense.triangleIndices, pins);
    REQUIRE(deformer.has_value());
    const auto solved = deformer->Solve(pins, 6);
    REQUIRE(solved.size() == 900);
    CHECK(solved[0].x == doctest::Approx(0.0f).epsilon(0.05));
    CHECK(solved[0].y == doctest::Approx(0.0f).epsilon(0.05));
    CHECK(solved[899].x == doctest::Approx(320.0f).epsilon(0.05));
    CHECK(solved[899].y == doctest::Approx(260.0f).epsilon(0.05));
}

TEST_CASE("EvaluateMeshPinsAtTime samples pin keyframes and SortMeshTrianglesByOverlap orders depth")
{
    RigDocument doc;
    Mesh mesh;
    mesh.name = "Overlap";
    mesh.deformationMode = DeformationMode::PinsOnly;
    mesh.vertices = {
        {{0.0f, 0.0f}, {0.0f, 0.0f}},
        {{10.0f, 0.0f}, {1.0f, 0.0f}},
        {{0.0f, 10.0f}, {0.0f, 1.0f}},
        {{10.0f, 10.0f}, {1.0f, 1.0f}},
    };
    mesh.triangleIndices = {0, 1, 2, 1, 3, 2};
    mesh.vertexOverlapDepth = {2.0f, 2.0f, 2.0f, -1.0f}; // Tri 0 avg = 2.0, Tri 1 avg = 1.0.
    mesh.pins = {
        {.id = 1, .kind = PinKind::Bend, .position = {2.0f, 2.0f}, .targetPosition = {2.0f, 2.0f}},
    };
    doc.meshes.push_back(mesh);

    const auto order = SortMeshTrianglesByOverlap(doc.meshes[0]);
    REQUIRE(order.size() == 2);
    CHECK(order[0] == 1);
    CHECK(order[1] == 0);

    AnimationClip clip{"PinAnim", 2.0, {}};
    PinAnimationTrack track;
    track.meshIndex = 0;
    track.pinId = 1;
    track.targetPosition.x = {{0.0, 2.0f}, {2.0, 22.0f}};
    track.targetPosition.y = {{0.0, 2.0f}, {2.0, 12.0f}};
    track.rotationRadians = {{0.0, 0.0f}, {2.0, 1.0f}};
    track.scale = {{0.0, 1.0f}, {2.0, 2.0f}};
    clip.pinTracks.push_back(track);
    doc.animations.push_back(clip);

    const auto mid = EvaluateMeshPinsAtTime(doc, 0, 0, 1.0, AnimationPlayback::Clamp);
    REQUIRE(mid.size() == 1);
    CHECK(mid[0].targetPosition.x == doctest::Approx(12.0f));
    CHECK(mid[0].targetPosition.y == doctest::Approx(7.0f));
    CHECK(mid[0].rotationRadians == doctest::Approx(0.5f));
    CHECK(mid[0].scale == doctest::Approx(1.5f));

    const auto looped = EvaluateMeshPinsAtTime(doc, 0, 0, 3.0, AnimationPlayback::Loop);
    CHECK(looped[0].targetPosition.x == doctest::Approx(12.0f));
}

TEST_CASE("EvaluateMeshPinsAtTime adds PinSwayParams with clip-loop alignment and respects applySway")
{
    RigDocument doc;
    Mesh mesh;
    mesh.name = "HairRibbon";
    mesh.pins = {
        {.id = 1,
         .name = "Tip",
         .kind = PinKind::Position,
         .position = {50.0f, 30.0f},
         .targetPosition = {50.0f, 30.0f},
         .sway = {.enabled = true,
                  .frequencyHz = 1.37f,
                  .amplitudePx = 16.0f,
                  .angleRadians = 0.0f,
                  .phaseRadians = 0.35f,
                  .noiseStrength = 0.2f,
                  .alignToClipLoop = true}},
    };
    doc.meshes.push_back(mesh);
    doc.animations.push_back(AnimationClip{"Idle", 2.0, {}});

    const auto t0 = EvaluateMeshPinsAtTime(doc, 0, 0, 0.0, AnimationPlayback::Loop, true, false);
    const auto tHalf = EvaluateMeshPinsAtTime(doc, 0, 0, 0.25, AnimationPlayback::Loop, true, false);
    const auto tEnd = EvaluateMeshPinsAtTime(doc, 0, 0, 2.0, AnimationPlayback::Loop, true, false);
    const auto noSway = EvaluateMeshPinsAtTime(doc, 0, 0, 0.25, AnimationPlayback::Loop, false, false);

    REQUIRE(t0.size() == 1);
    CHECK(std::abs(tHalf[0].targetPosition.x - 50.0f) > 1.0f);
    CHECK(tEnd[0].targetPosition.x == doctest::Approx(t0[0].targetPosition.x).epsilon(1e-4));
    CHECK(tEnd[0].targetPosition.y == doctest::Approx(t0[0].targetPosition.y).epsilon(1e-4));
    CHECK(noSway[0].targetPosition.x == doctest::Approx(50.0f));
    CHECK(noSway[0].targetPosition.y == doctest::Approx(30.0f));
}

TEST_CASE("BakePinPhysicsClip simulates bone-driven pin inertia, closes loops, and samples out of order")
{
    RigDocument doc;
    doc.bones = {
        {1, "Head", kNoBone, {{0.0f, 0.0f}}, 60.0f},
    };
    Mesh mesh;
    mesh.name = "Ahoge";
    mesh.deformationMode = DeformationMode::BonesThenPins;
    mesh.pins = {
        {.id = 1,
         .name = "Strand",
         .kind = PinKind::Position,
         .position = {40.0f, 0.0f},
         .targetPosition = {40.0f, 0.0f},
         .boneId = 1,
         .physics = {.enabled = true,
                     .inertia = 0.9f,
                     .strength = 80.0f,
                     .damping = 5.0f,
                     .mass = 1.0f,
                     .wind = 0.0f,
                     .gravity = 0.0f,
                     .speedLimit = 1800.0f,
                     .mix = 1.0f}},
    };
    doc.meshes.push_back(mesh);

    AnimationClip clip{"HeadBob", 1.0, {}};
    BoneAnimationTrack track;
    track.boneId = 1;
    track.translation.x = {{0.0, 0.0f}, {0.4, 80.0f}, {1.0, 0.0f}};
    clip.boneTracks = {track};
    doc.animations.push_back(clip);

    const auto bakedLoop = BakePinPhysicsClip(doc, 0, {60u, true});
    REQUIRE(bakedLoop.has_value());
    REQUIRE(bakedLoop->tracks.size() == 1);
    REQUIRE(bakedLoop->tracks[0].offsets.size() >= 60u);

    float maxAbsOffsetX = 0.0f;
    for (const Vec2& offset : bakedLoop->tracks[0].offsets)
    {
        maxAbsOffsetX = std::max(maxAbsOffsetX, std::abs(offset.x));
    }
    CHECK(maxAbsOffsetX > 2.0f);
    CHECK(bakedLoop->tracks[0].offsets.front().x == doctest::Approx(bakedLoop->tracks[0].offsets.back().x).epsilon(1e-3));
    CHECK(bakedLoop->tracks[0].offsets.front().y == doctest::Approx(bakedLoop->tracks[0].offsets.back().y).epsilon(1e-3));

    doc.pinPhysicsCaches.push_back(std::make_shared<const PinPhysicsClipCache>(*bakedLoop));
    REQUIRE(FindPinPhysicsCache(doc, 0, AnimationPlayback::Loop) != nullptr);
    CHECK(FindPinPhysicsCache(doc, 0, AnimationPlayback::Clamp) != nullptr);
    CHECK(FindPinPhysicsCache(doc, 1, AnimationPlayback::Loop) == nullptr);

    const auto sampleA = EvaluateMeshPinsAtTime(doc, 0, 0, 0.65, AnimationPlayback::Loop, false, true);
    const auto sampleB = EvaluateMeshPinsAtTime(doc, 0, 0, 0.25, AnimationPlayback::Loop, false, true);
    const auto sampleA2 = EvaluateMeshPinsAtTime(doc, 0, 0, 0.65, AnimationPlayback::Loop, false, true);
    CHECK(sampleA[0].targetPosition.x == doctest::Approx(sampleA2[0].targetPosition.x));
    CHECK(sampleA[0].targetPosition.y == doctest::Approx(sampleA2[0].targetPosition.y));
    CHECK(sampleB[0].targetPosition.x != doctest::Approx(40.0f));
}

TEST_CASE("Rotate pin rotates without scaling and Scale pin scales without rotating")
{
    const Mesh mesh = MakeGridMesh(4, 4, 25.0f); // 100x100 square centered at (50, 50)
    const auto rest = RestPositions(mesh);

    // 1. Rotate pin at center (50, 50): 90 deg rotation, targetPosition ignored (anchored at 50, 50)
    std::vector<Pin> rotPins = {
        {.id = 1,
         .kind = PinKind::Rotate,
         .position = {50.0f, 50.0f},
         .targetPosition = {999.0f, 999.0f},
         .rotationRadians = std::numbers::pi_v<float> * 0.5f,
         .scale = 2.5f, // Must be ignored by Rotate pin
         .radius = 200.0f},
    };
    const auto rotDeformer = ArapMeshDeformer::Create(rest, mesh.triangleIndices, rotPins);
    REQUIRE(rotDeformer.has_value());
    const auto rotated = rotDeformer->Solve(rotPins, 8);
    // Center vertex (index 12 = (2,2) at (50,50)) stays anchored at (50, 50)
    CHECK(rotated[12].x == doctest::Approx(50.0f).epsilon(0.5));
    CHECK(rotated[12].y == doctest::Approx(50.0f).epsilon(0.5));
    // Right-mid vertex (index 14 = (4,2) at (100,50)) rotates ~90 deg clockwise toward (50, 100) without 2.5x scaling
    const float rotDist = std::hypot(rotated[14].x - 50.0f, rotated[14].y - 50.0f);
    CHECK(rotDist == doctest::Approx(50.0f).epsilon(6.0));
    CHECK(rotated[14].y > 85.0f);

    // 2. Scale pin at center (50, 50): 1.6x scale, rotationRadians ignored
    std::vector<Pin> scalePins = {
        {.id = 1,
         .kind = PinKind::Scale,
         .position = {50.0f, 50.0f},
         .targetPosition = {999.0f, 999.0f},
         .rotationRadians = 1.5f, // Must be ignored by Scale pin
         .scale = 1.6f,
         .radius = 200.0f},
    };
    const auto scaleDeformer = ArapMeshDeformer::Create(rest, mesh.triangleIndices, scalePins);
    REQUIRE(scaleDeformer.has_value());
    const auto scaled = scaleDeformer->Solve(scalePins, 8);
    CHECK(scaled[12].x == doctest::Approx(50.0f).epsilon(0.5));
    CHECK(scaled[12].y == doctest::Approx(50.0f).epsilon(0.5));
    // Right-mid vertex stays near y=50 (no rotation) and expands outward beyond x=100
    CHECK(scaled[14].y == doctest::Approx(50.0f).epsilon(2.0));
    CHECK(scaled[14].x > 115.0f);
}
