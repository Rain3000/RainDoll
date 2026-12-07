#include <doctest.h>

#include "MeshGenerator.h"

#include <cstdint>
#include <vector>

using namespace aerig;

TEST_CASE("MeshGenerator builds CDT triangulated mesh from alpha silhouette and preserves layer position/UVs")
{
    ImageLayer layer;
    layer.id = 5;
    layer.name = "arm";
    layer.width = 128;
    layer.height = 128;
    layer.position = {300.0f, 150.0f};
    layer.rgbaPixels.assign(128u * 128u * 4u, 0);

    // Draw an opaque L-shape inside the 128x128 transparent canvas.
    for (std::uint32_t y = 16; y < 112; ++y)
    {
        for (std::uint32_t x = 16; x < 112; ++x)
        {
            const bool inL = (x < 56) || (y >= 72);
            if (inL)
            {
                const std::size_t idx = (static_cast<std::size_t>(y) * 128u + x) * 4u;
                layer.rgbaPixels[idx + 0] = 200;
                layer.rgbaPixels[idx + 1] = 140;
                layer.rgbaPixels[idx + 2] = 90;
                layer.rgbaPixels[idx + 3] = 255;
            }
        }
    }

    MeshGenParams params;
    params.contourSimplifyPx = 4.0f;
    params.interiorGridSpacingPx = 32.0f;

    const auto meshOpt = GenerateMeshFromImageLayer(layer, params);
    REQUIRE(meshOpt.has_value());
    const Mesh& mesh = *meshOpt;
    CHECK(mesh.layerId == 5u);
    CHECK(mesh.vertices.size() >= 6u);
    CHECK(mesh.triangleIndices.size() >= 12u);
    CHECK(mesh.triangleIndices.size() % 3u == 0u);

    for (const Vertex& v : mesh.vertices)
    {
        CHECK(v.position.x >= 300.0f - 1e-3f);
        CHECK(v.position.x <= 428.0f + 1e-3f);
        CHECK(v.position.y >= 150.0f - 1e-3f);
        CHECK(v.position.y <= 278.0f + 1e-3f);
        CHECK(v.uv.x >= 0.0f);
        CHECK(v.uv.x <= 1.0f);
        CHECK(v.uv.y >= 0.0f);
        CHECK(v.uv.y <= 1.0f);
    }

    for (std::uint32_t idx : mesh.triangleIndices)
    {
        CHECK(idx < mesh.vertices.size());
    }

    // Retriangulating with an extra vertex produces valid triangles.
    std::vector<Vertex> verts = mesh.vertices;
    Vertex extra;
    extra.position = {336.0f, 200.0f};
    extra.uv = ComputeVertexUvForLayer(extra.position, layer);
    verts.push_back(extra);
    const auto retri = RetriangulateMeshVertices(verts);
    CHECK(retri.size() >= 3u);
    CHECK(retri.size() % 3u == 0u);
    for (std::uint32_t idx : retri)
    {
        CHECK(idx < verts.size());
    }
}

TEST_CASE("GenerateMeshFromImageLayer covers disconnected floating islands and main body together")
{
    using namespace aerig;

    ImageLayer layer;
    layer.id = 2;
    layer.name = "DisconnectedIslands";
    layer.width = 200;
    layer.height = 200;
    layer.position = {0.0f, 0.0f};
    layer.rgbaPixels.assign(200u * 200u * 4u, 0u);

    auto fillRect = [&](int x0, int y0, int x1, int y1) {
        for (int y = y0; y < y1; ++y)
        {
            for (int x = x0; x < x1; ++x)
            {
                const std::size_t off = (static_cast<std::size_t>(y) * 200u + static_cast<std::size_t>(x)) * 4u;
                layer.rgbaPixels[off + 0] = 255;
                layer.rgbaPixels[off + 1] = 255;
                layer.rgbaPixels[off + 2] = 255;
                layer.rgbaPixels[off + 3] = 255;
            }
        }
    };

    // 顶部左侧小碎片（如果按旧算法从上往下扫，会只追踪这一小块而丢掉下方主体！）
    fillRect(60, 18, 72, 34);
    // 顶部右侧小碎片
    fillRect(140, 24, 156, 46);
    // 下方大主体（手掌）
    fillRect(30, 100, 175, 190);

    MeshGenParams params;
    params.outsetPx = 2.0f;
    params.contourSimplifyPx = 3.0f;

    const auto meshOpt = GenerateMeshFromImageLayer(layer, params);
    REQUIRE(meshOpt.has_value());
    const Mesh& mesh = *meshOpt;
    REQUIRE(mesh.vertices.size() >= 8u);
    REQUIRE(mesh.triangleIndices.size() >= 12u);

    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (const Vertex& v : mesh.vertices)
    {
        minX = std::min(minX, v.position.x);
        minY = std::min(minY, v.position.y);
        maxX = std::max(maxX, v.position.x);
        maxY = std::max(maxY, v.position.y);
    }

    // 网格必须同时覆盖顶部碎片（y<=22）、右侧碎片（x>=150）和下方主体（x<=35, y>=185）
    CHECK(minY <= 22.0f);
    CHECK(maxY >= 185.0f);
    CHECK(minX <= 35.0f);
    CHECK(maxX >= 170.0f);
}
