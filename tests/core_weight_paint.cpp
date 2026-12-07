#include "doctest.h"

#include "PoseEvaluator.h"
#include "WeightPaint.h"

#include <cmath>
#include <vector>

namespace
{
aerig::Mesh MakeGridMesh(int cols, int rows, float spacing)
{
    aerig::Mesh mesh;
    mesh.name = "grid";
    for (int r = 0; r <= rows; ++r)
    {
        for (int c = 0; c <= cols; ++c)
        {
            aerig::Vertex v;
            v.position = {static_cast<float>(c) * spacing, static_cast<float>(r) * spacing};
            v.uv = {static_cast<float>(c) / static_cast<float>(cols), static_cast<float>(r) / static_cast<float>(rows)};
            mesh.vertices.push_back(v);
        }
    }
    const std::uint32_t stride = static_cast<std::uint32_t>(cols + 1);
    for (int r = 0; r < rows; ++r)
    {
        for (int c = 0; c < cols; ++c)
        {
            const std::uint32_t i0 = static_cast<std::uint32_t>(r) * stride + static_cast<std::uint32_t>(c);
            const std::uint32_t i1 = i0 + 1;
            const std::uint32_t i2 = i0 + stride;
            const std::uint32_t i3 = i2 + 1;
            mesh.triangleIndices.push_back(i0);
            mesh.triangleIndices.push_back(i1);
            mesh.triangleIndices.push_back(i3);
            mesh.triangleIndices.push_back(i0);
            mesh.triangleIndices.push_back(i3);
            mesh.triangleIndices.push_back(i2);
        }
    }
    return mesh;
}
} // namespace

TEST_CASE("T3.3 ComputeAutoWeights assigns normalized smooth weights along two-bone arm")
{
    aerig::Mesh mesh = MakeGridMesh(4, 2, 50.0f); // x in [0, 200], y in [0, 100]

    aerig::Bone upper;
    upper.id = 1;
    upper.name = "upper";
    upper.parentId = aerig::kNoBone;
    upper.bindTransform.translation = {0.0f, 50.0f};
    upper.length = 100.0f;

    aerig::Bone lower;
    lower.id = 2;
    lower.name = "lower";
    lower.parentId = 1;
    lower.bindTransform.translation = {100.0f, 0.0f};
    lower.length = 100.0f;

    const std::vector<aerig::Bone> bones = {upper, lower};
    REQUIRE(aerig::ComputeAutoWeights(mesh, bones));

    // Every vertex's weights must sum to 1.0.
    for (const auto& v : mesh.vertices)
    {
        float sum = 0.0f;
        for (const auto& w : v.weights)
        {
            CHECK(w.weight >= 0.0f);
            sum += w.weight;
        }
        CHECK(sum == doctest::Approx(1.0f).epsilon(1e-4f));
    }

    // Left-most vertex (x=0, y=50) should be strongly dominated by upper bone (id=1).
    const std::size_t leftMidIdx = 1 * 5 + 0;
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[leftMidIdx], 1) > 0.75f);

    // Right-most vertex (x=200, y=50) should be strongly dominated by lower bone (id=2).
    const std::size_t rightMidIdx = 1 * 5 + 4;
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[rightMidIdx], 2) > 0.75f);

    // Joint vertex (x=100, y=50) is equidistant to both segments, so ~50/50 blend.
    const std::size_t jointIdx = 1 * 5 + 2;
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[jointIdx], 1) == doctest::Approx(0.5f).epsilon(0.05f));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[jointIdx], 2) == doctest::Approx(0.5f).epsilon(0.05f));

    const auto bound = aerig::CollectMeshBoundBones(mesh);
    REQUIRE(bound.size() == 2u);
    CHECK(bound[0] == 1);
    CHECK(bound[1] == 2);
}

TEST_CASE("T3.3 ApplyWeightBrush supports Add, Subtract, Replace, Smooth and Unbind")
{
    aerig::Mesh mesh = MakeGridMesh(2, 2, 50.0f); // 9 vertices, center at (50, 50) -> index 4

    // Start with 100% bone 1 on all vertices.
    for (auto& v : mesh.vertices)
    {
        v.weights[0] = {1, 1.0f};
    }

    // Add bone 2 at center (50, 50) with tight radius so only center vertex is affected.
    aerig::WeightBrushParams addBrush;
    addBrush.mode = aerig::WeightBrushMode::Add;
    addBrush.targetBoneId = 2;
    addBrush.center = {50.0f, 50.0f};
    addBrush.radius = 25.0f;
    addBrush.strength = 0.6f;
    addBrush.useSoftFalloff = false;
    REQUIRE(aerig::ApplyWeightBrush(mesh, addBrush));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 2) == doctest::Approx(0.6f).epsilon(1e-4f));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 1) == doctest::Approx(0.4f).epsilon(1e-4f));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[0], 2) == doctest::Approx(0.0f));

    // Subtract bone 2 at center.
    aerig::WeightBrushParams subBrush = addBrush;
    subBrush.mode = aerig::WeightBrushMode::Subtract;
    subBrush.strength = 0.25f;
    REQUIRE(aerig::ApplyWeightBrush(mesh, subBrush));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 2) == doctest::Approx(0.35f).epsilon(1e-4f));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 1) == doctest::Approx(0.65f).epsilon(1e-4f));

    // Replace bone 2 to 1.0 at center.
    aerig::WeightBrushParams repBrush = addBrush;
    repBrush.mode = aerig::WeightBrushMode::Replace;
    repBrush.replaceValue = 1.0f;
    repBrush.strength = 1.0f;
    REQUIRE(aerig::ApplyWeightBrush(mesh, repBrush));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 2) == doctest::Approx(1.0f).epsilon(1e-4f));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 1) == doctest::Approx(0.0f).epsilon(1e-4f));

    // Smooth spreads bone 2 from center to its triangle neighbors.
    REQUIRE(aerig::SmoothAllMeshWeights(mesh, 0.5f));
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[4], 2) < 0.99f);
    CHECK(aerig::GetVertexBoneWeight(mesh.vertices[1], 2) > 0.01f);

    // Removing bone 2 restores 100% bone 1 on all remaining vertices.
    REQUIRE(aerig::RemoveBoneFromMeshWeights(mesh, 2));
    CHECK(aerig::CollectMeshBoundBones(mesh) == std::vector<aerig::BoneId>{1});
}

TEST_CASE("T3.4 EvaluateDocumentSkinning bends a two-bone arm mesh via IK constraint")
{
    aerig::RigDocument doc;
    aerig::Bone upper;
    upper.id = 1;
    upper.name = "upper";
    upper.parentId = aerig::kNoBone;
    upper.bindTransform.translation = {0.0f, 50.0f};
    upper.length = 100.0f;

    aerig::Bone lower;
    lower.id = 2;
    lower.name = "lower";
    lower.parentId = 1;
    lower.bindTransform.translation = {100.0f, 0.0f};
    lower.length = 100.0f;
    doc.bones = {upper, lower};

    aerig::Mesh mesh = MakeGridMesh(4, 2, 50.0f);
    REQUIRE(aerig::ComputeAutoWeights(mesh, doc.bones));
    doc.meshes.push_back(mesh);

    // Add 2-bone IK pulling the arm tip from (200, 50) to (100, 150) — a 90-degree bend!
    aerig::IkConstraint ik;
    ik.id = 1;
    ik.name = "arm_IK";
    ik.boneIds = {1, 2};
    ik.targetPosition = {100.0f, 150.0f};
    ik.bendPositive = true;
    ik.mix = 1.0f;
    ik.enabled = true;
    doc.ikConstraints.push_back(ik);

    const auto palette = aerig::EvaluateDocumentSkinning(doc, true);
    REQUIRE(palette.has_value());
    const auto deformed = aerig::SkinMesh(doc.meshes[0], *palette);
    REQUIRE(deformed.size() == doc.meshes[0].vertices.size());

    // Tip vertex originally at (200, 50) must move significantly toward (100, 150).
    const std::size_t tipIdx = 1 * 5 + 4;
    CHECK(deformed[tipIdx].y > 110.0f);
    CHECK(deformed[tipIdx].x < 140.0f);

    // Setup mode (applyPoseAndIk = false) keeps the mesh undeformed.
    const auto setupPalette = aerig::EvaluateDocumentSkinning(doc, false);
    REQUIRE(setupPalette.has_value());
    const auto undeformed = aerig::SkinMesh(doc.meshes[0], *setupPalette);
    CHECK(undeformed[tipIdx].x == doctest::Approx(200.0f).epsilon(1e-3f));
    CHECK(undeformed[tipIdx].y == doctest::Approx(50.0f).epsilon(1e-3f));
}
