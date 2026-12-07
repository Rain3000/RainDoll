#include "MeshGenerator.h"

#include "CDT.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace aerig
{
namespace
{
struct Point2D
{
    double x = 0.0;
    double y = 0.0;
};

double DistanceToSegment(Point2D p, Point2D a, Point2D b)
{
    const double abx = b.x - a.x;
    const double aby = b.y - a.y;
    const double lenSq = abx * abx + aby * aby;
    if (lenSq <= 1e-12)
    {
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    const double t = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / lenSq, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * abx), p.y - (a.y + t * aby));
}

void SimplifyRdpRecursive(const std::vector<Point2D>& pts,
                          std::size_t first,
                          std::size_t last,
                          double epsilon,
                          std::vector<bool>& keep)
{
    if (last <= first + 1)
    {
        return;
    }
    double maxDist = -1.0;
    std::size_t maxIdx = first;
    for (std::size_t i = first + 1; i < last; ++i)
    {
        const double d = DistanceToSegment(pts[i], pts[first], pts[last]);
        if (d > maxDist)
        {
            maxDist = d;
            maxIdx = i;
        }
    }
    if (maxDist > epsilon)
    {
        keep[maxIdx] = true;
        SimplifyRdpRecursive(pts, first, maxIdx, epsilon, keep);
        SimplifyRdpRecursive(pts, maxIdx, last, epsilon, keep);
    }
}

std::vector<Point2D> SimplifyClosedPolygon(const std::vector<Point2D>& ring, double epsilon)
{
    if (ring.size() <= 4 || epsilon <= 0.0)
    {
        return ring;
    }

    // 找到距离最远的两个点作为拆分锚点，保证闭合多边形简化对称稳定。
    std::size_t idxA = 0;
    std::size_t idxB = ring.size() / 2;
    double bestDistSq = -1.0;
    for (std::size_t i = 0; i < ring.size(); ++i)
    {
        const double dx = ring[i].x - ring[0].x;
        const double dy = ring[i].y - ring[0].y;
        const double dSq = dx * dx + dy * dy;
        if (dSq > bestDistSq)
        {
            bestDistSq = dSq;
            idxB = i;
        }
    }

    std::vector<Point2D> chain1;
    for (std::size_t i = idxA; i <= idxB; ++i)
    {
        chain1.push_back(ring[i]);
    }
    std::vector<Point2D> chain2;
    for (std::size_t i = idxB; i < ring.size(); ++i)
    {
        chain2.push_back(ring[i]);
    }
    chain2.push_back(ring[idxA]);

    std::vector<bool> keep1(chain1.size(), false);
    keep1.front() = true;
    keep1.back() = true;
    SimplifyRdpRecursive(chain1, 0, chain1.size() - 1, epsilon, keep1);

    std::vector<bool> keep2(chain2.size(), false);
    keep2.front() = true;
    keep2.back() = true;
    SimplifyRdpRecursive(chain2, 0, chain2.size() - 1, epsilon, keep2);

    std::vector<Point2D> out;
    for (std::size_t i = 0; i < chain1.size(); ++i)
    {
        if (keep1[i])
        {
            out.push_back(chain1[i]);
        }
    }
    for (std::size_t i = 1; i + 1 < chain2.size(); ++i)
    {
        if (keep2[i])
        {
            out.push_back(chain2[i]);
        }
    }
    return out;
}

bool PointInPolygon(Point2D p, const std::vector<Point2D>& poly)
{
    bool inside = false;
    const std::size_t n = poly.size();
    for (std::size_t i = 0, j = n - 1; i < n; j = i++)
    {
        const double xi = poly[i].x;
        const double yi = poly[i].y;
        const double xj = poly[j].x;
        const double yj = poly[j].y;
        const bool intersect = ((yi > p.y) != (yj > p.y)) &&
                               (p.x < (xj - xi) * (p.y - yi) / ((yj - yi) + 1e-18) + xi);
        if (intersect)
        {
            inside = !inside;
        }
    }
    return inside;
}

double MinDistanceToPolygonEdges(Point2D p, const std::vector<Point2D>& poly)
{
    double minDist = std::numeric_limits<double>::max();
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        const double d = DistanceToSegment(p, poly[i], poly[(i + 1) % n]);
        if (d < minDist)
        {
            minDist = d;
        }
    }
    return minDist;
}

// 将二值掩码上互不相连的多个不透明孤岛用最小生成树桥接为单一连通区域，
// 使 Moore 外轮廓追踪一次完整包住主体与全部悬浮碎片（透明桥像素在纹理上仍完全不可见）。
void ConnectMaskComponents(std::vector<std::uint8_t>& mask, int w, int h)
{
    if (w <= 0 || h <= 0)
    {
        return;
    }
    const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    std::vector<int> labels(total, -1);

    struct GridPt
    {
        int x = 0;
        int y = 0;
    };
    struct Component
    {
        std::size_t pixelCount = 0;
        std::vector<GridPt> boundary;
    };

    std::vector<Component> components;
    std::vector<GridPt> queue;
    queue.reserve(1024);

    auto isMaskOn = [&](int x, int y) -> bool {
        if (x < 0 || y < 0 || x >= w || y >= h)
        {
            return false;
        }
        return mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] != 0;
    };

    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
            if (mask[idx] == 0 || labels[idx] >= 0)
            {
                continue;
            }
            const int compId = static_cast<int>(components.size());
            Component comp;
            queue.clear();
            queue.push_back({x, y});
            labels[idx] = compId;

            std::size_t head = 0;
            while (head < queue.size())
            {
                const GridPt cur = queue[head++];
                ++comp.pixelCount;

                const bool onBoundary = !isMaskOn(cur.x - 1, cur.y) || !isMaskOn(cur.x + 1, cur.y) ||
                                        !isMaskOn(cur.x, cur.y - 1) || !isMaskOn(cur.x, cur.y + 1);
                if (onBoundary)
                {
                    comp.boundary.push_back(cur);
                }

                for (int dy = -1; dy <= 1; ++dy)
                {
                    for (int dx = -1; dx <= 1; ++dx)
                    {
                        if (dx == 0 && dy == 0)
                        {
                            continue;
                        }
                        const int nx = cur.x + dx;
                        const int ny = cur.y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                        {
                            continue;
                        }
                        const std::size_t nIdx =
                            static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx);
                        if (mask[nIdx] != 0 && labels[nIdx] < 0)
                        {
                            labels[nIdx] = compId;
                            queue.push_back({nx, ny});
                        }
                    }
                }
            }
            if (!comp.boundary.empty())
            {
                components.push_back(std::move(comp));
            }
        }
    }

    if (components.size() <= 1)
    {
        return;
    }

    // 从面积最大的主连通块开始，按 Prim 最小生成树依次桥接最近的孤岛。
    std::size_t rootComp = 0;
    for (std::size_t i = 1; i < components.size(); ++i)
    {
        if (components[i].pixelCount > components[rootComp].pixelCount)
        {
            rootComp = i;
        }
    }

    // 限制每个孤岛参与距离计算的边界采样点数，保证即便有很多碎片也毫秒级完成。
    auto subsampleBoundary = [](const std::vector<GridPt>& pts) {
        constexpr std::size_t kMaxSamples = 256;
        if (pts.size() <= kMaxSamples)
        {
            return pts;
        }
        std::vector<GridPt> sampled;
        sampled.reserve(kMaxSamples);
        for (std::size_t i = 0; i < kMaxSamples; ++i)
        {
            sampled.push_back(pts[(i * pts.size()) / kMaxSamples]);
        }
        return sampled;
    };

    std::vector<std::vector<GridPt>> sampledBounds(components.size());
    for (std::size_t i = 0; i < components.size(); ++i)
    {
        sampledBounds[i] = subsampleBoundary(components[i].boundary);
    }

    std::vector<bool> connected(components.size(), false);
    connected[rootComp] = true;
    std::vector<GridPt> treeBoundary = sampledBounds[rootComp];
    std::size_t connectedCount = 1;

    auto drawBridge = [&](GridPt a, GridPt b) {
        const int steps = std::max(1, std::max(std::abs(b.x - a.x), std::abs(b.y - a.y)));
        for (int s = 0; s <= steps; ++s)
        {
            const double t = static_cast<double>(s) / static_cast<double>(steps);
            const int px = static_cast<int>(std::lround(a.x + (b.x - a.x) * t));
            const int py = static_cast<int>(std::lround(a.y + (b.y - a.y) * t));
            // 半径 1（3x3）桥宽，防止 Moore 轮廓追踪在 1px 细线上出现零宽自交。
            for (int dy = -1; dy <= 1; ++dy)
            {
                const int ny = py + dy;
                if (ny < 0 || ny >= h)
                {
                    continue;
                }
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const int nx = px + dx;
                    if (nx < 0 || nx >= w)
                    {
                        continue;
                    }
                    mask[static_cast<std::size_t>(ny) * static_cast<std::size_t>(w) + static_cast<std::size_t>(nx)] = 1;
                }
            }
        }
    };

    while (connectedCount < components.size())
    {
        std::size_t bestComp = components.size();
        GridPt bestA{};
        GridPt bestB{};
        std::int64_t bestDistSq = std::numeric_limits<std::int64_t>::max();

        for (std::size_t ci = 0; ci < components.size(); ++ci)
        {
            if (connected[ci])
            {
                continue;
            }
            for (const GridPt& q : sampledBounds[ci])
            {
                for (const GridPt& p : treeBoundary)
                {
                    const std::int64_t dx = static_cast<std::int64_t>(p.x) - q.x;
                    const std::int64_t dy = static_cast<std::int64_t>(p.y) - q.y;
                    const std::int64_t d2 = dx * dx + dy * dy;
                    if (d2 < bestDistSq)
                    {
                        bestDistSq = d2;
                        bestComp = ci;
                        bestA = p;
                        bestB = q;
                    }
                }
            }
        }

        if (bestComp >= components.size())
        {
            break;
        }
        drawBridge(bestA, bestB);
        connected[bestComp] = true;
        ++connectedCount;
        treeBoundary.insert(treeBoundary.end(), sampledBounds[bestComp].begin(), sampledBounds[bestComp].end());
    }
}

// 在小网格二值掩码上用 Moore 邻域追踪最大外轮廓。
std::vector<Point2D> TraceOuterContour(const std::vector<std::uint8_t>& mask, int w, int h)
{
    auto at = [&](int x, int y) -> bool {
        if (x < 0 || y < 0 || x >= w || y >= h)
        {
            return false;
        }
        return mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] != 0;
    };

    int startX = -1;
    int startY = -1;
    for (int y = 0; y < h && startX < 0; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            if (at(x, y))
            {
                startX = x;
                startY = y;
                break;
            }
        }
    }
    if (startX < 0)
    {
        return {};
    }

    // 顺时针 8 邻域（从左方开始：W, NW, N, NE, E, SE, S, SW）
    constexpr int dx[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    constexpr int dy[8] = {0, -1, -1, -1, 0, 1, 1, 1};

    std::vector<Point2D> contour;
    int cx = startX;
    int cy = startY;
    int backtrackDir = 0; // 进入起点时左侧为空白（方向 0 = W）

    const std::size_t maxSteps = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u + 64u;
    for (std::size_t step = 0; step < maxSteps; ++step)
    {
        contour.push_back(Point2D{static_cast<double>(cx) + 0.5, static_cast<double>(cy) + 0.5});

        int foundDir = -1;
        for (int k = 0; k < 8; ++k)
        {
            const int dir = (backtrackDir + 1 + k) & 7;
            const int nx = cx + dx[dir];
            const int ny = cy + dy[dir];
            if (at(nx, ny))
            {
                foundDir = dir;
                break;
            }
        }
        if (foundDir < 0)
        {
            break;
        }

        cx += dx[foundDir];
        cy += dy[foundDir];
        backtrackDir = (foundDir + 4) & 7;
        // Jacob's stopping criterion: 回到起点且进入方向一致
        if (cx == startX && cy == startY && contour.size() > 2)
        {
            break;
        }
    }

    return contour;
}
} // namespace

Vec2 ComputeVertexUvForLayer(Vec2 canvasPos, const ImageLayer& layer) noexcept
{
    if (layer.width == 0 || layer.height == 0)
    {
        return Vec2{0.0f, 0.0f};
    }
    const float scaledW = static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
    const float scaledH = static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
    const float cx = layer.position.x + scaledW * 0.5f;
    const float cy = layer.position.y + scaledH * 0.5f;
    const float dx = canvasPos.x - cx;
    const float dy = canvasPos.y - cy;
    const float c = std::cos(-layer.rotationRadians);
    const float s = std::sin(-layer.rotationRadians);
    const float localX = dx * c - dy * s + scaledW * 0.5f;
    const float localY = dx * s + dy * c + scaledH * 0.5f;
    const float u = localX / scaledW;
    const float v = localY / scaledH;
    return Vec2{std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f)};
}

std::optional<Mesh> GenerateMeshFromImageLayer(const ImageLayer& layer, const MeshGenParams& params)
{
    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    if (layer.width == 0 || layer.height == 0 || expectedBytes != static_cast<std::uint64_t>(layer.rgbaPixels.size()))
    {
        return std::nullopt;
    }

    const int srcW = static_cast<int>(layer.width);
    const int srcH = static_cast<int>(layer.height);

    // 1) 在最大 256px 网格上构建二值掩码，确保 4K 大图也能毫秒级生成网格。
    constexpr int kMaxMaskDim = 256;
    const double scaleDown = std::min(1.0, static_cast<double>(kMaxMaskDim) / static_cast<double>(std::max(srcW, srcH)));
    const int maskW = std::max(2, static_cast<int>(std::round(static_cast<double>(srcW) * scaleDown)));
    const int maskH = std::max(2, static_cast<int>(std::round(static_cast<double>(srcH) * scaleDown)));

    std::vector<std::uint8_t> mask(static_cast<std::size_t>(maskW) * static_cast<std::size_t>(maskH), 0);
    bool anyOpaque = false;
    int minOpaqueX = srcW;
    int minOpaqueY = srcH;
    int maxOpaqueX = -1;
    int maxOpaqueY = -1;

    for (int my = 0; my < maskH; ++my)
    {
        const int sy0 = static_cast<int>(std::floor(static_cast<double>(my) * srcH / maskH));
        const int sy1 = std::max(sy0 + 1, static_cast<int>(std::ceil(static_cast<double>(my + 1) * srcH / maskH)));
        for (int mx = 0; mx < maskW; ++mx)
        {
            const int sx0 = static_cast<int>(std::floor(static_cast<double>(mx) * srcW / maskW));
            const int sx1 = std::max(sx0 + 1, static_cast<int>(std::ceil(static_cast<double>(mx + 1) * srcW / maskW)));

            bool cellOpaque = false;
            for (int sy = sy0; sy < std::min(srcH, sy1) && !cellOpaque; ++sy)
            {
                for (int sx = sx0; sx < std::min(srcW, sx1); ++sx)
                {
                    const std::size_t aIdx = (static_cast<std::size_t>(sy) * static_cast<std::size_t>(srcW) +
                                              static_cast<std::size_t>(sx)) * 4u + 3u;
                    if (layer.rgbaPixels[aIdx] >= params.alphaThreshold)
                    {
                        cellOpaque = true;
                        anyOpaque = true;
                        minOpaqueX = std::min(minOpaqueX, sx);
                        minOpaqueY = std::min(minOpaqueY, sy);
                        maxOpaqueX = std::max(maxOpaqueX, sx);
                        maxOpaqueY = std::max(maxOpaqueY, sy);
                        break;
                    }
                }
            }
            if (cellOpaque)
            {
                mask[static_cast<std::size_t>(my) * static_cast<std::size_t>(maskW) + static_cast<std::size_t>(mx)] = 1;
            }
        }
    }

    // 2) 适度向外膨胀掩码，保护抗锯齿半透明边缘不被裁切。
    const int dilateRadius = std::max(0, static_cast<int>(std::ceil(static_cast<double>(params.outsetPx) * scaleDown)));
    if (anyOpaque && dilateRadius > 0)
    {
        std::vector<std::uint8_t> dilated = mask;
        for (int y = 0; y < maskH; ++y)
        {
            for (int x = 0; x < maskW; ++x)
            {
                if (mask[static_cast<std::size_t>(y) * maskW + x] == 0)
                {
                    continue;
                }
                for (int dy = -dilateRadius; dy <= dilateRadius; ++dy)
                {
                    const int ny = y + dy;
                    if (ny < 0 || ny >= maskH) continue;
                    for (int dx = -dilateRadius; dx <= dilateRadius; ++dx)
                    {
                        const int nx = x + dx;
                        if (nx < 0 || nx >= maskW) continue;
                        dilated[static_cast<std::size_t>(ny) * maskW + nx] = 1;
                    }
                }
            }
        }
        mask.swap(dilated);
    }

    // 3) 若图层含多个分离孤岛（如手部 + 悬浮碎片），先桥接连通再追踪统一外轮廓。
    std::vector<Point2D> polygon;
    if (anyOpaque)
    {
        ConnectMaskComponents(mask, maskW, maskH);
        std::vector<Point2D> rawMaskContour = TraceOuterContour(mask, maskW, maskH);
        if (rawMaskContour.size() >= 3)
        {
            std::vector<Point2D> layerContour;
            layerContour.reserve(rawMaskContour.size());
            for (const Point2D& pt : rawMaskContour)
            {
                layerContour.push_back(Point2D{
                    std::clamp(pt.x * static_cast<double>(srcW) / static_cast<double>(maskW), 0.0, static_cast<double>(srcW)),
                    std::clamp(pt.y * static_cast<double>(srcH) / static_cast<double>(maskH), 0.0, static_cast<double>(srcH)),
                });
            }
            const double simplifyTol = std::max(1.0, static_cast<double>(params.contourSimplifyPx));
            polygon = SimplifyClosedPolygon(layerContour, simplifyTol);
        }
    }

    if (polygon.size() < 3)
    {
        const double x0 = anyOpaque ? std::max(0.0, static_cast<double>(minOpaqueX) - params.outsetPx) : 0.0;
        const double y0 = anyOpaque ? std::max(0.0, static_cast<double>(minOpaqueY) - params.outsetPx) : 0.0;
        const double x1 = anyOpaque ? std::min(static_cast<double>(srcW), static_cast<double>(maxOpaqueX + 1) + params.outsetPx)
                                    : static_cast<double>(srcW);
        const double y1 = anyOpaque ? std::min(static_cast<double>(srcH), static_cast<double>(maxOpaqueY + 1) + params.outsetPx)
                                    : static_cast<double>(srcH);
        polygon = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    }

    // 去重过近的相邻轮廓顶点，避免 CDT 零长度边。
    {
        std::vector<Point2D> cleaned;
        for (const Point2D& pt : polygon)
        {
            if (cleaned.empty() || std::hypot(pt.x - cleaned.back().x, pt.y - cleaned.back().y) > 1.0)
            {
                cleaned.push_back(pt);
            }
        }
        while (cleaned.size() >= 3 &&
               std::hypot(cleaned.front().x - cleaned.back().x, cleaned.front().y - cleaned.back().y) <= 1.0)
        {
            cleaned.pop_back();
        }
        if (cleaned.size() >= 3)
        {
            polygon.swap(cleaned);
        }
    }

    // 4) 在轮廓多边形内部生成均匀内部网格点，保证骨骼弯曲时网格柔顺变形。
    std::vector<CDT::V2d<double>> cdtVerts;
    std::vector<CDT::Edge> cdtEdges;
    cdtVerts.reserve(polygon.size() + 64);
    cdtEdges.reserve(polygon.size());

    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        cdtVerts.push_back(CDT::V2d<double>{polygon[i].x, polygon[i].y});
        cdtEdges.emplace_back(static_cast<CDT::VertInd>(i),
                              static_cast<CDT::VertInd>((i + 1) % polygon.size()));
    }

    if (params.generateInteriorPoints && params.interiorGridSpacingPx > 4.0f)
    {
        const double spacing = static_cast<double>(params.interiorGridSpacingPx);
        const double minMargin = spacing * 0.35;
        double bx0 = static_cast<double>(srcW);
        double by0 = static_cast<double>(srcH);
        double bx1 = 0.0;
        double by1 = 0.0;
        for (const Point2D& p : polygon)
        {
            bx0 = std::min(bx0, p.x);
            by0 = std::min(by0, p.y);
            bx1 = std::max(bx1, p.x);
            by1 = std::max(by1, p.y);
        }
        for (double y = by0 + spacing * 0.5; y < by1; y += spacing)
        {
            for (double x = bx0 + spacing * 0.5; x < bx1; x += spacing)
            {
                const Point2D pt{x, y};
                if (PointInPolygon(pt, polygon) && MinDistanceToPolygonEdges(pt, polygon) >= minMargin)
                {
                    cdtVerts.push_back(CDT::V2d<double>{x, y});
                }
            }
        }
    }

    // 5) 执行 CDT 约束三角剖分。
    CDT::Triangulation<double> cdt;
    try
    {
        const auto dupInfo = CDT::RemoveDuplicatesAndRemapEdges(cdtVerts, cdtEdges);
        (void)dupInfo;
        cdt.insertVertices(cdtVerts);
        cdt.insertEdges(cdtEdges);
        cdt.eraseOuterTriangles();
    }
    catch (...)
    {
        // 若轮廓存在极罕见自交，退回到无约束 Delaunay 兜底，保证绝不崩溃。
        cdt = CDT::Triangulation<double>();
        cdt.insertVertices(cdtVerts);
        cdt.eraseSuperTriangle();
    }

    if (cdt.vertices.empty() || cdt.triangles.empty())
    {
        return std::nullopt;
    }

    Mesh mesh;
    mesh.name = layer.name.empty() ? ("mesh_" + std::to_string(layer.id)) : (layer.name + "_mesh");
    mesh.layerId = layer.id;
    mesh.deformationMode = DeformationMode::BonesOnly;
    mesh.hullVertexCount = static_cast<std::uint32_t>(std::min<std::size_t>(polygon.size(), cdt.vertices.size()));
    mesh.vertices.reserve(cdt.vertices.size());
    const float sx = std::max(1e-4f, layer.scale.x);
    const float sy = std::max(1e-4f, layer.scale.y);
    const float scaledW = static_cast<float>(srcW) * sx;
    const float scaledH = static_cast<float>(srcH) * sy;
    const float cx = layer.position.x + scaledW * 0.5f;
    const float cy = layer.position.y + scaledH * 0.5f;
    const float cosR = std::cos(layer.rotationRadians);
    const float sinR = std::sin(layer.rotationRadians);
    for (const auto& v : cdt.vertices)
    {
        const float lx = static_cast<float>(v.x) * sx - scaledW * 0.5f;
        const float ly = static_cast<float>(v.y) * sy - scaledH * 0.5f;
        Vertex outV;
        outV.position = Vec2{
            cx + lx * cosR - ly * sinR,
            cy + lx * sinR + ly * cosR,
        };
        outV.uv = Vec2{
            std::clamp(static_cast<float>(v.x) / static_cast<float>(srcW), 0.0f, 1.0f),
            std::clamp(static_cast<float>(v.y) / static_cast<float>(srcH), 0.0f, 1.0f),
        };
        mesh.vertices.push_back(outV);
    }

    mesh.triangleIndices.reserve(cdt.triangles.size() * 3u);
    for (const auto& tri : cdt.triangles)
    {
        mesh.triangleIndices.push_back(static_cast<std::uint32_t>(tri.vertices[0]));
        mesh.triangleIndices.push_back(static_cast<std::uint32_t>(tri.vertices[1]));
        mesh.triangleIndices.push_back(static_cast<std::uint32_t>(tri.vertices[2]));
    }

    return mesh;
}

std::optional<Mesh> CreateQuadMeshForImageLayer(const ImageLayer& layer, std::uint32_t longAxisSegments)
{
    if (layer.width == 0 || layer.height == 0)
    {
        return std::nullopt;
    }

    const float scaledW = static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
    const float scaledH = static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
    const float cx = layer.position.x + scaledW * 0.5f;
    const float cy = layer.position.y + scaledH * 0.5f;
    const float hw = scaledW * 0.5f;
    const float hh = scaledH * 0.5f;
    const float cosR = std::cos(layer.rotationRadians);
    const float sinR = std::sin(layer.rotationRadians);
    auto rotPt = [&](float lx, float ly) -> Vec2 {
        return Vec2{cx + lx * cosR - ly * sinR, cy + lx * sinR + ly * cosR};
    };

    Mesh mesh;
    mesh.name = layer.name.empty() ? ("mesh_" + std::to_string(layer.id)) : (layer.name + "_mesh");
    mesh.layerId = layer.id;
    mesh.deformationMode = DeformationMode::BonesOnly;
    if (longAxisSegments > 1)
    {
        if (!std::isfinite(scaledW) || !std::isfinite(scaledH))
        {
            return std::nullopt;
        }
        const double scale = static_cast<double>(longAxisSegments) / std::max(scaledW, scaledH);
        const auto cols = std::max(1u, static_cast<std::uint32_t>(std::round(scaledW * scale)));
        const auto rows = std::max(1u, static_cast<std::uint32_t>(std::round(scaledH * scale)));
        const std::size_t stride = static_cast<std::size_t>(cols) + 1;
        std::vector<std::uint32_t> grid((static_cast<std::size_t>(rows) + 1) * stride);
        mesh.vertices.reserve(grid.size());
        const auto addVertex = [&](std::uint32_t col, std::uint32_t row) {
            const float u = static_cast<float>(col) / static_cast<float>(cols);
            const float v = static_cast<float>(row) / static_cast<float>(rows);
            grid[row * stride + col] = static_cast<std::uint32_t>(mesh.vertices.size());
            mesh.vertices.push_back({rotPt((u - 0.5f) * scaledW, (v - 0.5f) * scaledH), {u, v}});
        };
        // Match the four-point mesh's winding, with all boundary vertices first.
        for (std::uint32_t col = 0; col < cols; ++col)
        {
            addVertex(col, 0);
        }
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            addVertex(cols, row);
        }
        for (std::uint32_t col = cols; col > 0; --col)
        {
            addVertex(col, rows);
        }
        for (std::uint32_t row = rows; row > 0; --row)
        {
            addVertex(0, row);
        }
        mesh.hullVertexCount = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::uint32_t row = 1; row < rows; ++row)
        {
            for (std::uint32_t col = 1; col < cols; ++col)
            {
                addVertex(col, row);
            }
        }
        mesh.triangleIndices.reserve(static_cast<std::size_t>(rows) * cols * 6);
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            for (std::uint32_t col = 0; col < cols; ++col)
            {
                const std::size_t i = row * stride + col;
                mesh.triangleIndices.insert(mesh.triangleIndices.end(), {
                    grid[i], grid[i + 1], grid[i + stride + 1],
                    grid[i], grid[i + stride + 1], grid[i + stride],
                });
            }
        }
        return mesh;
    }
    mesh.hullVertexCount = 4;
    mesh.vertices.resize(4);
    mesh.vertices[0].position = rotPt(-hw, -hh);
    mesh.vertices[0].uv = {0.0f, 0.0f};
    mesh.vertices[1].position = rotPt(+hw, -hh);
    mesh.vertices[1].uv = {1.0f, 0.0f};
    mesh.vertices[2].position = rotPt(+hw, +hh);
    mesh.vertices[2].uv = {1.0f, 1.0f};
    mesh.vertices[3].position = rotPt(-hw, +hh);
    mesh.vertices[3].uv = {0.0f, 1.0f};
    mesh.triangleIndices = {0, 1, 2, 0, 2, 3};
    return mesh;
}

bool PopulateInteriorVertices(Mesh& mesh, const ImageLayer* layer, float spacingPx)
{
    const std::size_t hullN = std::min<std::size_t>(mesh.hullVertexCount, mesh.vertices.size());
    if (hullN < 3 || !std::isfinite(spacingPx) || spacingPx <= 4.0f)
    {
        return false;
    }

    std::vector<Point2D> polygon;
    polygon.reserve(hullN);
    double bx0 = static_cast<double>(mesh.vertices[0].position.x);
    double by0 = static_cast<double>(mesh.vertices[0].position.y);
    double bx1 = bx0;
    double by1 = by0;
    for (std::size_t i = 0; i < hullN; ++i)
    {
        const double px = static_cast<double>(mesh.vertices[i].position.x);
        const double py = static_cast<double>(mesh.vertices[i].position.y);
        polygon.push_back(Point2D{px, py});
        bx0 = std::min(bx0, px);
        by0 = std::min(by0, py);
        bx1 = std::max(bx1, px);
        by1 = std::max(by1, py);
    }

    // Spine Generate 风格：不移动已有顶点，按网格步长在轮廓内补充内部点；
    // 若当前密度已被已有顶点占满，自动将步长减半（逐次点击 Generate 逐步加密内部网格）。
    double spacing = (spacingPx > 4.0f)
                         ? static_cast<double>(spacingPx)
                         : std::max(12.0, std::min(bx1 - bx0, by1 - by0) / 3.0);
    std::size_t added = 0;

    for (int pass = 0; pass < 4 && added == 0 && spacing >= 8.0; ++pass)
    {
        const double minMargin = spacing * 0.28;
        const double minExistingDist = spacing * 0.48;
        for (double y = by0 + spacing * 0.5; y < by1 - minMargin; y += spacing)
        {
            for (double x = bx0 + spacing * 0.5; x < bx1 - minMargin; x += spacing)
            {
                const Point2D pt{x, y};
                if (!PointInPolygon(pt, polygon) || MinDistanceToPolygonEdges(pt, polygon) < minMargin)
                {
                    continue;
                }
                bool tooClose = false;
                for (const Vertex& existing : mesh.vertices)
                {
                    if (std::hypot(static_cast<double>(existing.position.x) - x,
                                   static_cast<double>(existing.position.y) - y) < minExistingDist)
                    {
                        tooClose = true;
                        break;
                    }
                }
                if (tooClose)
                {
                    continue;
                }

                Vertex v;
                v.position = Vec2{static_cast<float>(x), static_cast<float>(y)};
                if (layer != nullptr)
                {
                    v.uv = ComputeVertexUvForLayer(v.position, *layer);
                }
                else if (bx1 > bx0 && by1 > by0)
                {
                    v.uv = Vec2{
                        static_cast<float>((x - bx0) / (bx1 - bx0)),
                        static_cast<float>((y - by0) / (by1 - by0)),
                    };
                }
                mesh.vertices.push_back(v);
                ++added;
            }
        }
        spacing *= 0.5;
    }

    if (added == 0)
    {
        return false;
    }

    auto newTris = RetriangulateMeshVertices(mesh.vertices, mesh.hullVertexCount);
    if (!newTris.empty())
    {
        mesh.triangleIndices = std::move(newTris);
    }
    return true;
}

std::vector<std::uint32_t> RetriangulateMeshVertices(std::span<const Vertex> vertices, std::uint32_t hullVertexCount)
{
    if (vertices.size() < 3)
    {
        return {};
    }

    std::vector<CDT::V2d<double>> pts;
    pts.reserve(vertices.size());
    for (const Vertex& v : vertices)
    {
        pts.push_back(CDT::V2d<double>{static_cast<double>(v.position.x), static_cast<double>(v.position.y)});
    }

    const std::size_t hullN = std::min<std::size_t>(hullVertexCount, vertices.size());
    try
    {
        CDT::Triangulation<double> cdt;
        if (hullN >= 3)
        {
            std::vector<CDT::Edge> hullEdges;
            hullEdges.reserve(hullN);
            for (std::size_t i = 0; i < hullN; ++i)
            {
                hullEdges.emplace_back(static_cast<CDT::VertInd>(i),
                                       static_cast<CDT::VertInd>((i + 1) % hullN));
            }
            cdt.insertVertices(pts);
            cdt.insertEdges(hullEdges);
            cdt.eraseOuterTriangles();
        }
        else
        {
            cdt.insertVertices(pts);
            cdt.eraseSuperTriangle();
        }

        std::vector<std::uint32_t> indices;
        indices.reserve(cdt.triangles.size() * 3u);
        for (const auto& tri : cdt.triangles)
        {
            if (tri.vertices[0] < vertices.size() && tri.vertices[1] < vertices.size() &&
                tri.vertices[2] < vertices.size())
            {
                indices.push_back(static_cast<std::uint32_t>(tri.vertices[0]));
                indices.push_back(static_cast<std::uint32_t>(tri.vertices[1]));
                indices.push_back(static_cast<std::uint32_t>(tri.vertices[2]));
            }
        }
        if (!indices.empty())
        {
            return indices;
        }
    }
    catch (...)
    {
        // 若外轮廓被用户拖出临时自交，退回无约束 Delaunay 兜底，保证绝不崩溃。
    }

    try
    {
        CDT::Triangulation<double> cdt;
        cdt.insertVertices(pts);
        cdt.eraseSuperTriangle();
        std::vector<std::uint32_t> indices;
        indices.reserve(cdt.triangles.size() * 3u);
        for (const auto& tri : cdt.triangles)
        {
            if (tri.vertices[0] < vertices.size() && tri.vertices[1] < vertices.size() &&
                tri.vertices[2] < vertices.size())
            {
                indices.push_back(static_cast<std::uint32_t>(tri.vertices[0]));
                indices.push_back(static_cast<std::uint32_t>(tri.vertices[1]));
                indices.push_back(static_cast<std::uint32_t>(tri.vertices[2]));
            }
        }
        return indices;
    }
    catch (...)
    {
        return {};
    }
}
} // namespace aerig
