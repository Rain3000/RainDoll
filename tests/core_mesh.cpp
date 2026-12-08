#include <doctest.h>

#include "MeshGenerator.h"

#include <algorithm>
#include <cmath>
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

TEST_CASE("TraceMeshFromImageLayer honors detail, concavity, refinement, alphaThreshold, and paddingPx")
{
    ImageLayer layer;
    layer.id = 9;
    layer.name = "ConcaveLWithHalo";
    layer.width = 160;
    layer.height = 160;
    layer.position = {100.0f, 50.0f};
    layer.rgbaPixels.assign(160u * 160u * 4u, 0u);

    // 绘制带半透明光晕的 L 形：实体 alpha=255，外圈 10px 半透明光晕 alpha=40。
    for (int y = 0; y < 160; ++y)
    {
        for (int x = 0; x < 160; ++x)
        {
            const bool inCoreL = (x >= 30 && x < 70 && y >= 25 && y < 135) ||
                                 (x >= 30 && x < 135 && y >= 95 && y < 135);
            const bool inHaloL = (x >= 20 && x < 80 && y >= 15 && y < 145) ||
                                 (x >= 20 && x < 145 && y >= 85 && y < 145);
            std::uint8_t alpha = 0;
            if (inCoreL)
            {
                alpha = 255;
            }
            else if (inHaloL)
            {
                alpha = 40;
            }
            if (alpha > 0)
            {
                const std::size_t off = (static_cast<std::size_t>(y) * 160u + static_cast<std::size_t>(x)) * 4u;
                layer.rgbaPixels[off + 0] = 220;
                layer.rgbaPixels[off + 1] = 180;
                layer.rgbaPixels[off + 2] = 140;
                layer.rgbaPixels[off + 3] = alpha;
            }
        }
    }

    // 1) 凹度对比：concavity=0 趋近凸包（不会进入 L 形内凹角），concavity=95 会贴入内凹角 (170, 145) 附近。
    SpineTraceParams convexParams;
    convexParams.detail = 60.0f;
    convexParams.concavity = 0.0f;
    convexParams.refinement = 20.0f;
    convexParams.alphaThreshold = 128;
    convexParams.paddingPx = 0;
    const auto convexMesh = TraceMeshFromImageLayer(layer, convexParams);
    REQUIRE(convexMesh.has_value());
    CHECK(convexMesh->hullVertexCount >= 3u);
    CHECK(convexMesh->triangleIndices.size() % 3u == 0u);

    SpineTraceParams concaveParams = convexParams;
    concaveParams.concavity = 95.0f;
    const auto concaveMesh = TraceMeshFromImageLayer(layer, concaveParams);
    REQUIRE(concaveMesh.has_value());

    // L 形右上角凹口中心约在图层 (102, 60) -> 画布 (202, 110)。
    // 凹度高时应有顶点落在内角 (x in [160, 185], y in [135, 160]) 附近，而纯凸包没有。
    auto hasInnerCornerVertex = [](const Mesh& m) {
        for (const Vertex& v : m.vertices)
        {
            if (v.position.x >= 162.0f && v.position.x <= 182.0f &&
                v.position.y >= 137.0f && v.position.y <= 157.0f)
            {
                return true;
            }
        }
        return false;
    };
    CHECK(!hasInnerCornerVertex(*convexMesh));
    CHECK(hasInnerCornerVertex(*concaveMesh));

    // 2) Alpha 阈值对比：低阈值包含 alpha=40 光晕，高阈值仅包含 alpha=255 实体。
    auto bboxWidth = [](const Mesh& m) {
        float minX = 1e9f;
        float maxX = -1e9f;
        for (const Vertex& v : m.vertices)
        {
            minX = std::min(minX, v.position.x);
            maxX = std::max(maxX, v.position.x);
        }
        return maxX - minX;
    };
    SpineTraceParams lowAlphaParams = concaveParams;
    lowAlphaParams.alphaThreshold = 10;
    const auto lowAlphaMesh = TraceMeshFromImageLayer(layer, lowAlphaParams);
    REQUIRE(lowAlphaMesh.has_value());
    CHECK(bboxWidth(*lowAlphaMesh) > bboxWidth(*concaveMesh) + 8.0f);

    // 3) 填充（Padding）对比：正填充扩大包络，负填充收缩包络且不崩溃。
    SpineTraceParams padPosParams = concaveParams;
    padPosParams.paddingPx = 10;
    const auto padPosMesh = TraceMeshFromImageLayer(layer, padPosParams);
    REQUIRE(padPosMesh.has_value());
    CHECK(bboxWidth(*padPosMesh) > bboxWidth(*concaveMesh) + 10.0f);

    SpineTraceParams padNegParams = concaveParams;
    padNegParams.paddingPx = -8;
    const auto padNegMesh = TraceMeshFromImageLayer(layer, padNegParams);
    REQUIRE(padNegMesh.has_value());
    CHECK(bboxWidth(*padNegMesh) < bboxWidth(*concaveMesh) - 6.0f);

    // 4) 细节（Detail）对比：高细节在复杂形状上不少于极低细节的顶点数。
    SpineTraceParams lowDetailParams = concaveParams;
    lowDetailParams.detail = 5.0f;
    SpineTraceParams highDetailParams = concaveParams;
    highDetailParams.detail = 95.0f;
    const auto lowDetailMesh = TraceMeshFromImageLayer(layer, lowDetailParams);
    const auto highDetailMesh = TraceMeshFromImageLayer(layer, highDetailParams);
    REQUIRE(lowDetailMesh.has_value());
    REQUIRE(highDetailMesh.has_value());
    CHECK(highDetailMesh->vertices.size() >= lowDetailMesh->vertices.size());
    CHECK(highDetailMesh->vertices.size() >= 45u);
}

TEST_CASE("TraceMeshFromImageLayer encloses full circle even at detail=0 and produces dense hull at detail=100")
{
    ImageLayer layer;
    layer.id = 12;
    layer.name = "Circle";
    layer.width = 200;
    layer.height = 200;
    layer.position = {0.0f, 0.0f};
    layer.rgbaPixels.assign(200u * 200u * 4u, 0u);

    // 绘制半径 65px 的圆形（对弦切型简化最具挑战性）
    for (int y = 0; y < 200; ++y)
    {
        for (int x = 0; x < 200; ++x)
        {
            const double dx = (x + 0.5) - 100.0;
            const double dy = (y + 0.5) - 100.0;
            if (dx * dx + dy * dy <= 65.0 * 65.0)
            {
                const std::size_t off = (static_cast<std::size_t>(y) * 200u + static_cast<std::size_t>(x)) * 4u;
                layer.rgbaPixels[off + 0] = 255;
                layer.rgbaPixels[off + 1] = 200;
                layer.rgbaPixels[off + 2] = 100;
                layer.rgbaPixels[off + 3] = 255;
            }
        }
    }

    auto pointInHullOrOnEdge = [](const Mesh& m, float px, float py) {
        const std::size_t n = std::min<std::size_t>(m.hullVertexCount, m.vertices.size());
        bool inside = false;
        float minEdgeDist = 1e9f;
        for (std::size_t i = 0, j = n - 1; i < n; j = i++)
        {
            const Vec2 a = m.vertices[j].position;
            const Vec2 b = m.vertices[i].position;
            if (((b.y > py) != (a.y > py)) && (px < (a.x - b.x) * (py - b.y) / ((a.y - b.y) + 1e-12f) + b.x))
            {
                inside = !inside;
            }
            const float abx = b.x - a.x;
            const float aby = b.y - a.y;
            const float lenSq = abx * abx + aby * aby;
            const float t = (lenSq > 1e-8f) ? std::clamp(((px - a.x) * abx + (py - a.y) * aby) / lenSq, 0.0f, 1.0f) : 0.0f;
            const float d = std::hypot(px - (a.x + t * abx), py - (a.y + t * aby));
            minEdgeDist = std::min(minEdgeDist, d);
        }
        return inside || minEdgeDist <= 1.75f;
    };

    // 1) 最小细节（detail=0, concavity=0, refinement=0）：顶点数极少但必须完整包住整个圆，零裁切！
    SpineTraceParams minParams;
    minParams.detail = 0.0f;
    minParams.concavity = 0.0f;
    minParams.refinement = 0.0f;
    minParams.alphaThreshold = 8;
    minParams.paddingPx = 0;
    const auto minMesh = TraceMeshFromImageLayer(layer, minParams);
    REQUIRE(minMesh.has_value());
    CHECK(minMesh->hullVertexCount >= 3u);
    CHECK(minMesh->hullVertexCount <= 8u);

    // 抽样检查圆周上 72 个边缘不透明点必须全部在多边形内部（不被裁切）
    for (int k = 0; k < 72; ++k)
    {
        const double ang = static_cast<double>(k) * (2.0 * 3.14159265358979323846 / 72.0);
        const float px = static_cast<float>(100.0 + 63.5 * std::cos(ang));
        const float py = static_cast<float>(100.0 + 63.5 * std::sin(ang));
        CHECK(pointInHullOrOnEdge(*minMesh, px, py));
    }

    // 2) 中等细节（50）与最大细节（100）：顶点数递增且最大细节顶点丰富
    SpineTraceParams midParams = minParams;
    midParams.detail = 50.0f;
    midParams.concavity = 50.0f;
    midParams.refinement = 50.0f;
    const auto midMesh = TraceMeshFromImageLayer(layer, midParams);
    REQUIRE(midMesh.has_value());

    SpineTraceParams maxParams = midParams;
    maxParams.detail = 100.0f;
    const auto maxMesh = TraceMeshFromImageLayer(layer, maxParams);
    REQUIRE(maxMesh.has_value());

    CHECK(midMesh->vertices.size() > minMesh->vertices.size());
    CHECK(maxMesh->vertices.size() > midMesh->vertices.size());
    CHECK(maxMesh->vertices.size() >= 60u);
}
