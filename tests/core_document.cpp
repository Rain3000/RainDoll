#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "ImageImport.h"
#include "RigDocument.h"

#include <cstdint>
#include <filesystem>

using namespace aerig;

TEST_CASE("A new rig document has an empty scene and the original default color")
{
    const RigDocument document;

    CHECK(document.version == kDocumentVersion);
    CHECK(document.color.r == 0.0f);
    CHECK(document.color.g == 0.0f);
    CHECK(document.color.b == 0.0f);
    CHECK(document.color.a == 0.0f);
    CHECK(document.bones.empty());
    CHECK(document.meshes.empty());
    CHECK(document.layers.empty());
}

TEST_CASE("Scene nodes have neutral defaults")
{
    const Bone bone;
    const Vertex vertex;
    const Pin pin;
    const Mesh mesh;

    CHECK(bone.parentId == kNoBone);
    CHECK(bone.bindTransform.translation.x == 0.0f);
    CHECK(bone.bindTransform.translation.y == 0.0f);
    CHECK(bone.bindTransform.rotationRadians == 0.0f);
    CHECK(bone.bindTransform.scale.x == 1.0f);
    CHECK(bone.bindTransform.scale.y == 1.0f);
    CHECK(bone.bindTransform.shearRadians.x == 0.0f);
    CHECK(bone.bindTransform.shearRadians.y == 0.0f);
    CHECK(pin.boneId == kNoBone);
    CHECK(mesh.deformationMode == DeformationMode::BonesOnly);
    REQUIRE(vertex.weights.size() == 4);
    for (const VertexWeight& weight : vertex.weights)
    {
        CHECK(weight.boneId == kNoBone);
        CHECK(weight.weight == 0.0f);
    }
}

TEST_CASE("A copied rig document owns independent mesh and bone data")
{
    constexpr BoneId rootId = 1;
    constexpr BoneId childId = 2;

    RigDocument original;
    Bone& root = original.bones.emplace_back();
    root.id = rootId;
    Bone& child = original.bones.emplace_back();
    child.id = childId;
    child.parentId = rootId;

    Mesh& mesh = original.meshes.emplace_back();
    mesh.name = "Sleeve";
    mesh.deformationMode = DeformationMode::BonesThenPins;
    mesh.vertices.resize(3);
    mesh.vertices[0].weights[0] = {childId, 0.75f};
    mesh.vertices[0].weights[1] = {rootId, 0.25f};
    mesh.triangleIndices = {0, 1, 2};
    mesh.pins.emplace_back().boneId = childId;

    RigDocument copy = original;
    REQUIRE(copy.bones.size() == 2);
    REQUIRE(copy.meshes.size() == 1);
    Mesh& copiedMesh = copy.meshes[0];
    REQUIRE(copiedMesh.vertices.size() == 3);
    REQUIRE(copiedMesh.triangleIndices.size() == 3);
    REQUIRE(copiedMesh.pins.size() == 1);
    CHECK(copy.bones[1].parentId == rootId);
    CHECK(copiedMesh.vertices[0].weights[0].boneId == childId);
    CHECK(copiedMesh.vertices[0].weights[1].boneId == rootId);
    CHECK(copiedMesh.triangleIndices[2] == std::uint32_t{2});
    CHECK(copiedMesh.pins[0].boneId == childId);

    copy.bones[1].parentId = kNoBone;
    copiedMesh.vertices[0].weights[0].weight = 1.0f;
    copiedMesh.pins.clear();

    CHECK(original.bones[1].parentId == rootId);
    CHECK(mesh.vertices[0].weights[0].weight == doctest::Approx(0.75f));
    CHECK(mesh.pins.size() == 1);
}

TEST_CASE("PNG importer decodes bundled test pattern and rejects invalid data")
{
    const std::filesystem::path pngPath = std::filesystem::path(AE_RIG_TEST_ASSET_DIR) / "test_pattern.png";
    const ImageImportResult loaded = LoadPngFile(pngPath);
    REQUIRE(loaded.layer.has_value());
    CHECK(loaded.layer->name == "test_pattern");
    CHECK(loaded.layer->width == 128u);
    CHECK(loaded.layer->height == 128u);
    CHECK(loaded.layer->rgbaPixels.size() == 128u * 128u * 4u);

    // Left interior is red, right interior is green (128x128 test_pattern.png).
    const std::size_t leftIdx = (64u * 128u + 32u) * 4u;
    CHECK(loaded.layer->rgbaPixels[leftIdx + 0] == 255);
    CHECK(loaded.layer->rgbaPixels[leftIdx + 1] == 0);
    CHECK(loaded.layer->rgbaPixels[leftIdx + 2] == 0);

    const std::size_t rightIdx = (64u * 128u + 96u) * 4u;
    CHECK(loaded.layer->rgbaPixels[rightIdx + 0] == 0);
    CHECK(loaded.layer->rgbaPixels[rightIdx + 1] == 255);
    CHECK(loaded.layer->rgbaPixels[rightIdx + 2] == 0);

    // Invalid / empty data fails cleanly.
    const std::vector<std::uint8_t> garbage = {0x01, 0x02, 0x03, 0x04};
    CHECK_FALSE(DecodePngMemory(garbage).layer.has_value());
    CHECK_FALSE(DecodePngMemory({}).layer.has_value());
    CHECK_FALSE(LoadPngFile(std::filesystem::path(AE_RIG_TEST_ASSET_DIR) / "does_not_exist.png").layer.has_value());
}
