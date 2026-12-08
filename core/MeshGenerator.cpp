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

double Cross2D(Point2D o, Point2D a, Point2D b) noexcept
{
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

// Felzenszwalb & Huttenlocher 一维精确平方欧氏距离变换，O(n)。
void DistanceTransform1D(const double* f, int n, double* d, std::vector<int>& v, std::vector<double>& z)
{
    int k = 0;
    v[0] = 0;
    z[0] = -1e30;
    z[1] = 1e30;
    for (int q = 1; q < n; ++q)
    {
        double s = ((f[q] + static_cast<double>(q) * q) - (f[v[k]] + static_cast<double>(v[k]) * v[k])) /
                   (2.0 * static_cast<double>(q - v[k]));
        while (s <= z[k])
        {
            --k;
            s = ((f[q] + static_cast<double>(q) * q) - (f[v[k]] + static_cast<double>(v[k]) * v[k])) /
                (2.0 * static_cast<double>(q - v[k]));
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e30;
    }
    k = 0;
    for (int q = 0; q < n; ++q)
    {
        while (z[k + 1] < static_cast<double>(q))
        {
            ++k;
        }
        const double dq = static_cast<double>(q - v[k]);
        d[q] = dq * dq + f[v[k]];
    }
}

// 计算到目标值 targetVal 的精确二维平方欧氏距离场，O(w*h)。
std::vector<double> ComputeSquaredDistanceToValue(const std::vector<std::uint8_t>& mask,
                                                  int w,
                                                  int h,
                                                  std::uint8_t targetVal)
{
    constexpr double kInf = 1e18;
    const int maxDim = std::max(w, h);
    std::vector<double> tmp(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), kInf);
    std::vector<double> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), kInf);
    std::vector<double> f(static_cast<std::size_t>(maxDim), kInf);
    std::vector<double> d(static_cast<std::size_t>(maxDim), kInf);
    std::vector<int> v(static_cast<std::size_t>(maxDim), 0);
    std::vector<double> z(static_cast<std::size_t>(maxDim) + 1u, 0.0);

    // 沿列变换
    for (int x = 0; x < w; ++x)
    {
        for (int y = 0; y < h; ++y)
        {
            const std::uint8_t m = mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
            f[y] = (m == targetVal) ? 0.0 : kInf;
        }
        DistanceTransform1D(f.data(), h, d.data(), v, z);
        for (int y = 0; y < h; ++y)
        {
            tmp[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x] = d[y];
        }
    }

    // 沿行变换
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            f[x] = tmp[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x];
        }
        DistanceTransform1D(f.data(), w, d.data(), v, z);
        for (int x = 0; x < w; ++x)
        {
            out[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x] = d[x];
        }
    }
    return out;
}

double SignedPolygonArea(const std::vector<Point2D>& poly) noexcept
{
    double area2 = 0.0;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        const Point2D& a = poly[i];
        const Point2D& b = poly[(i + 1) % n];
        area2 += (a.x * b.y - b.x * a.y);
    }
    return 0.5 * area2;
}

// Andrew 单调链求凸包，返回按原始轮廓索引升序排列的凸包顶点索引。
std::vector<std::size_t> ComputeConvexHullRingIndices(const std::vector<Point2D>& ring)
{
    const std::size_t n = ring.size();
    if (n <= 3)
    {
        std::vector<std::size_t> idxs(n);
        for (std::size_t i = 0; i < n; ++i)
        {
            idxs[i] = i;
        }
        return idxs;
    }

    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (ring[a].x != ring[b].x)
        {
            return ring[a].x < ring[b].x;
        }
        if (ring[a].y != ring[b].y)
        {
            return ring[a].y < ring[b].y;
        }
        return a < b;
    });

    std::vector<std::size_t> lower;
    std::vector<std::size_t> upper;
    lower.reserve(n);
    upper.reserve(n);

    for (std::size_t idx : order)
    {
        while (lower.size() >= 2 && Cross2D(ring[lower[lower.size() - 2]], ring[lower.back()], ring[idx]) <= 1e-9)
        {
            lower.pop_back();
        }
        lower.push_back(idx);
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it)
    {
        const std::size_t idx = *it;
        while (upper.size() >= 2 && Cross2D(ring[upper[upper.size() - 2]], ring[upper.back()], ring[idx]) <= 1e-9)
        {
            upper.pop_back();
        }
        upper.push_back(idx);
    }

    lower.pop_back();
    upper.pop_back();
    lower.insert(lower.end(), upper.begin(), upper.end());

    std::sort(lower.begin(), lower.end());
    lower.erase(std::unique(lower.begin(), lower.end()), lower.end());
    return lower;
}

// 在顺时针原始轮廓环上，安全雕刻凹陷：优先切出凸出于弦外侧的轮廓点（保证绝不裁切图像），再按凹度阈值刻入凹角。
void CarveConcaveArcSafe(const std::vector<Point2D>& ring,
                         std::size_t idxA,
                         std::size_t idxB,
                         double concaveThreshold,
                         double maxClipTol,
                         int depth,
                         std::vector<std::size_t>& outIndices)
{
    const std::size_t n = ring.size();
    const std::size_t arcSteps = (idxB >= idxA) ? (idxB - idxA) : (n - idxA + idxB);
    if (arcSteps <= 1 || depth >= 18)
    {
        return;
    }

    const Point2D& a = ring[idxA];
    const Point2D& b = ring[idxB];
    const double chordLen = std::hypot(b.x - a.x, b.y - a.y);
    if (chordLen <= 1e-6)
    {
        return;
    }

    // 1) 检查是否有轮廓点凸出到弦外侧（顺时针 y 向下时 Cross2D(a, b, p) < 0 为外侧）。
    double worstOutDist = 0.0;
    std::size_t worstOutIdx = idxA;
    double bestInDepth = -1.0;
    std::size_t bestInIdx = idxA;
    for (std::size_t s = 1; s < arcSteps; ++s)
    {
        const std::size_t idx = (idxA + s) % n;
        const double signedDist = Cross2D(a, b, ring[idx]) / chordLen;
        if (signedDist < -worstOutDist)
        {
            worstOutDist = -signedDist;
            worstOutIdx = idx;
        }
        if (signedDist > bestInDepth)
        {
            bestInDepth = signedDist;
            bestInIdx = idx;
        }
    }

    if (worstOutDist > maxClipTol && worstOutIdx != idxA && worstOutIdx != idxB)
    {
        CarveConcaveArcSafe(ring, idxA, worstOutIdx, concaveThreshold, maxClipTol, depth + 1, outIndices);
        outIndices.push_back(worstOutIdx);
        CarveConcaveArcSafe(ring, worstOutIdx, idxB, concaveThreshold, maxClipTol, depth + 1, outIndices);
        return;
    }

    if (bestInDepth > concaveThreshold && bestInIdx != idxA && bestInIdx != idxB)
    {
        CarveConcaveArcSafe(ring, idxA, bestInIdx, concaveThreshold, maxClipTol, depth + 1, outIndices);
        outIndices.push_back(bestInIdx);
        CarveConcaveArcSafe(ring, bestInIdx, idxB, concaveThreshold, maxClipTol, depth + 1, outIndices);
    }
}

struct IndexedPoint2D
{
    Point2D pt;
    std::size_t rawIdx = 0;
    bool hasRawIdx = true;
};

bool SegmentsProperlyIntersect(Point2D a, Point2D b, Point2D c, Point2D d) noexcept
{
    const double d1 = Cross2D(a, b, c);
    const double d2 = Cross2D(a, b, d);
    const double d3 = Cross2D(c, d, a);
    const double d4 = Cross2D(c, d, b);
    constexpr double kEps = 1e-7;
    return (((d1 > kEps && d2 < -kEps) || (d1 < -kEps && d2 > kEps)) &&
            ((d3 > kEps && d4 < -kEps) || (d3 < -kEps && d4 > kEps)));
}

bool PolygonSelfIntersectsPts(const std::vector<Point2D>& poly) noexcept
{
    const std::size_t n = poly.size();
    if (n < 4)
    {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        const std::size_t iNext = (i + 1) % n;
        for (std::size_t j = i + 2; j < n; ++j)
        {
            if (i == 0 && j == n - 1)
            {
                continue;
            }
            const std::size_t jNext = (j + 1) % n;
            if (SegmentsProperlyIntersect(poly[i], poly[iNext], poly[j], poly[jNext]))
            {
                return true;
            }
        }
    }
    return false;
}

bool PolygonSelfIntersects(const std::vector<IndexedPoint2D>& poly) noexcept
{
    const std::size_t n = poly.size();
    if (n < 4)
    {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        const std::size_t iNext = (i + 1) % n;
        for (std::size_t j = i + 2; j < n; ++j)
        {
            if (i == 0 && j == n - 1)
            {
                continue;
            }
            const std::size_t jNext = (j + 1) % n;
            if (SegmentsProperlyIntersect(poly[i].pt, poly[iNext].pt, poly[j].pt, poly[jNext].pt))
            {
                return true;
            }
        }
    }
    return false;
}

// Sutherland-Hodgman 裁剪多边形至矩形 [0, srcW] x [0, srcH]，保持外包性质且确保 UV 在 [0, 1] 内。
std::vector<Point2D> ClipPolygonToRect(const std::vector<Point2D>& input, double srcW, double srcH)
{
    auto clipHalfPlane = [](const std::vector<Point2D>& poly, auto isInside, auto intersect) {
        std::vector<Point2D> out;
        if (poly.empty())
        {
            return out;
        }
        out.reserve(poly.size() + 2u);
        Point2D prev = poly.back();
        bool prevIn = isInside(prev);
        for (const Point2D& cur : poly)
        {
            const bool curIn = isInside(cur);
            if (curIn)
            {
                if (!prevIn)
                {
                    out.push_back(intersect(prev, cur));
                }
                out.push_back(cur);
            }
            else if (prevIn)
            {
                out.push_back(intersect(prev, cur));
            }
            prev = cur;
            prevIn = curIn;
        }
        return out;
    };

    std::vector<Point2D> p = input;
    p = clipHalfPlane(
        p,
        [](Point2D pt) { return pt.x >= 0.0; },
        [](Point2D a, Point2D b) {
            const double t = (0.0 - a.x) / ((b.x - a.x) + 1e-18);
            return Point2D{0.0, a.y + t * (b.y - a.y)};
        });
    p = clipHalfPlane(
        p,
        [srcW](Point2D pt) { return pt.x <= srcW; },
        [srcW](Point2D a, Point2D b) {
            const double t = (srcW - a.x) / ((b.x - a.x) + 1e-18);
            return Point2D{srcW, a.y + t * (b.y - a.y)};
        });
    p = clipHalfPlane(
        p,
        [](Point2D pt) { return pt.y >= 0.0; },
        [](Point2D a, Point2D b) {
            const double t = (0.0 - a.y) / ((b.y - a.y) + 1e-18);
            return Point2D{a.x + t * (b.x - a.x), 0.0};
        });
    p = clipHalfPlane(
        p,
        [srcH](Point2D pt) { return pt.y <= srcH; },
        [srcH](Point2D a, Point2D b) {
            const double t = (srcH - a.y) / ((b.y - a.y) + 1e-18);
            return Point2D{a.x + t * (b.x - a.x), srcH};
        });
    return p;
}

// 计算相邻两边 (prev->a) 与 (next->b) 向外延伸的交点 P（顺时针 y 向下坐标系下，a/b 均为凸拐点）。
bool ComputeOuterEdgeCollapsePoint(Point2D prev,
                                   Point2D a,
                                   Point2D b,
                                   Point2D next,
                                   double maxBoundMargin,
                                   double srcW,
                                   double srcH,
                                   Point2D& outP,
                                   double& outAddedArea) noexcept
{
    // 要求 a 与 b 处均为凸转折（顺时针 y 向下：Cross2D > 0）。
    if (Cross2D(prev, a, b) <= 1e-5 || Cross2D(a, b, next) <= 1e-5)
    {
        return false;
    }
    const double d1x = a.x - prev.x;
    const double d1y = a.y - prev.y;
    const double d2x = b.x - next.x; // 从 next 反向沿边指向 b
    const double d2y = b.y - next.y;

    // 求解 a + t1 * d1 = b + t2 * d2 -> t1 * d1 - t2 * d2 = b - a
    const double det = -d1x * d2y + d1y * d2x;
    if (std::abs(det) <= 1e-7)
    {
        return false;
    }
    const double rhsX = b.x - a.x;
    const double rhsY = b.y - a.y;
    const double t1 = (-rhsX * d2y + rhsY * d2x) / det;
    const double t2 = (d1x * rhsY - d1y * rhsX) / det;
    if (t1 <= 1e-6 || t2 <= 1e-6)
    {
        return false;
    }

    const Point2D p{a.x + t1 * d1x, a.y + t1 * d1y};
    if (!std::isfinite(p.x) || !std::isfinite(p.y))
    {
        return false;
    }
    if (p.x < -maxBoundMargin || p.x > srcW + maxBoundMargin || p.y < -maxBoundMargin || p.y > srcH + maxBoundMargin)
    {
        return false;
    }
    // 确认 P 确实位于弦 (a -> b) 外侧（Cross2D(a, b, p) < 0）。
    const double crossOut = Cross2D(a, b, p);
    if (crossOut >= -1e-6)
    {
        return false;
    }
    outP = p;
    outAddedArea = 0.5 * (-crossOut);
    return true;
}

// 严格外包简化（零裁切）：每一步选择新增透明面积最小的操作——
//   1) 移除内凹顶点（弦外移，绝不裁切）；或
//   2) 将凸边替换为两侧邻边向外延伸的交点 P（多边形严格外扩，绝不裁切）。
void SimplifyOuterEnclosing(std::vector<IndexedPoint2D>& poly,
                            double maxAddedArea,
                            std::size_t minVerts,
                            double srcW,
                            double srcH)
{
    const double maxBoundMargin = std::max(srcW, srcH) * 0.35 + 32.0;

    while (poly.size() > minVerts)
    {
        const std::size_t n = poly.size();
        enum class OpKind
        {
            None,
            RemoveConcaveVertex,
            CollapseConvexEdge,
        };
        OpKind bestOp = OpKind::None;
        std::size_t bestIdx = 0;
        double bestArea = maxAddedArea;
        Point2D bestCollapsePt{};

        for (std::size_t i = 0; i < n; ++i)
        {
            const std::size_t iPrev = (i + n - 1) % n;
            const std::size_t iNext = (i + 1) % n;
            const std::size_t iNext2 = (i + 2) % n;

            // 候选 1：移除内凹/共线顶点 i（顺时针 y 向下，Cross2D(prev, i, next) <= 0 时移除 i 会向外扩张，绝不裁切）。
            const double turn = Cross2D(poly[iPrev].pt, poly[i].pt, poly[iNext].pt);
            if (turn <= 1e-6)
            {
                const double addedArea = 0.5 * std::abs(turn);
                if (addedArea < bestArea)
                {
                    bestArea = addedArea;
                    bestOp = OpKind::RemoveConcaveVertex;
                    bestIdx = i;
                }
            }

            // 候选 2：将凸边 (i -> iNext) 替换为外延伸交点 P（多边形严格外扩，绝不裁切）。
            if (n >= 4)
            {
                Point2D collapsePt{};
                double addedArea = 0.0;
                if (ComputeOuterEdgeCollapsePoint(poly[iPrev].pt,
                                                  poly[i].pt,
                                                  poly[iNext].pt,
                                                  poly[iNext2].pt,
                                                  maxBoundMargin,
                                                  srcW,
                                                  srcH,
                                                  collapsePt,
                                                  addedArea))
                {
                    if (addedArea < bestArea)
                    {
                        bestArea = addedArea;
                        bestOp = OpKind::CollapseConvexEdge;
                        bestIdx = i;
                        bestCollapsePt = collapsePt;
                    }
                }
            }
        }

        if (bestOp == OpKind::None)
        {
            break;
        }

        if (bestOp == OpKind::RemoveConcaveVertex)
        {
            std::vector<IndexedPoint2D> candidate = poly;
            candidate.erase(candidate.begin() + static_cast<std::ptrdiff_t>(bestIdx));
            if (candidate.size() >= 3 && !PolygonSelfIntersects(candidate))
            {
                poly.swap(candidate);
            }
            else
            {
                break;
            }
        }
        else if (bestOp == OpKind::CollapseConvexEdge)
        {
            std::vector<IndexedPoint2D> candidate = poly;
            const std::size_t nextIdx = (bestIdx + 1) % n;
            const std::size_t keepRawIdx = candidate[bestIdx].rawIdx;
            if (nextIdx > bestIdx)
            {
                candidate[bestIdx] = IndexedPoint2D{bestCollapsePt, keepRawIdx, false};
                candidate.erase(candidate.begin() + static_cast<std::ptrdiff_t>(nextIdx));
            }
            else
            {
                // bestIdx == n - 1, nextIdx == 0
                candidate[bestIdx] = IndexedPoint2D{bestCollapsePt, keepRawIdx, false};
                candidate.erase(candidate.begin());
            }
            if (candidate.size() >= 3 && !PolygonSelfIntersects(candidate))
            {
                poly.swap(candidate);
            }
            else
            {
                break;
            }
        }
    }
}

// 高细节（Detail -> 100）时细分过长的外轮廓边，使大段边缘或曲线上也有充足顶点便于骨骼弯曲。
void SubdivideLongHullEdges(std::vector<IndexedPoint2D>& poly,
                            const std::vector<Point2D>& rawContour,
                            double maxEdgeLen)
{
    if (poly.size() < 3 || maxEdgeLen < 4.0)
    {
        return;
    }
    const std::size_t rawN = rawContour.size();
    std::vector<IndexedPoint2D> out;
    out.reserve(poly.size() * 2u);

    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        const IndexedPoint2D& a = poly[i];
        const IndexedPoint2D& b = poly[(i + 1) % n];
        out.push_back(a);

        const double len = std::hypot(b.pt.x - a.pt.x, b.pt.y - a.pt.y);
        if (len <= maxEdgeLen)
        {
            continue;
        }
        const int segs = std::min(32, static_cast<int>(std::ceil(len / maxEdgeLen)));
        if (segs <= 1)
        {
            continue;
        }

        // 若两端均绑定在原始轮廓上且弧段较短贴合，优先按线性插值并外推覆盖，确保不向内凹陷裁切图像。
        const std::size_t arcSteps =
            (a.hasRawIdx && b.hasRawIdx && rawN > 0)
                ? ((b.rawIdx >= a.rawIdx) ? (b.rawIdx - a.rawIdx) : (rawN - a.rawIdx + b.rawIdx))
                : 0u;
        for (int s = 1; s < segs; ++s)
        {
            const double t = static_cast<double>(s) / static_cast<double>(segs);
            Point2D pt{a.pt.x + (b.pt.x - a.pt.x) * t, a.pt.y + (b.pt.y - a.pt.y) * t};
            std::size_t rawIdx = a.rawIdx;
            bool hasRaw = false;
            if (arcSteps > static_cast<std::size_t>(segs) && rawN > 0)
            {
                const std::size_t candIdx = (a.rawIdx + static_cast<std::size_t>(std::round(t * arcSteps))) % rawN;
                const Point2D& rawPt = rawContour[candIdx];
                // 仅当原始轮廓点位于线段外侧或紧贴线段时采纳，绝不向内缩进裁切或偏离外包。
                const double distToEdge = DistanceToSegment(rawPt, a.pt, b.pt);
                if (distToEdge <= 2.5 || Cross2D(a.pt, b.pt, rawPt) < 0.0)
                {
                    pt = rawPt;
                    rawIdx = candIdx;
                    hasRaw = true;
                }
            }
            out.push_back(IndexedPoint2D{pt, rawIdx, hasRaw});
        }
    }
    if (out.size() >= 3 && !PolygonSelfIntersects(out))
    {
        poly.swap(out);
    }
}

// 精致度（Refinement）优化：在严格零裁切的前提下微调顶点位置与分布，减少锯齿并保持完整包覆。
void RefineTracedPolygon(std::vector<Point2D>& poly,
                         const std::vector<Point2D>& rawContour,
                         float refinement,
                         bool enforceZeroClip,
                         double srcW,
                         double srcH)
{
    if (poly.size() < 3 || rawContour.size() < 3)
    {
        return;
    }

    // 1) 强制零裁切检查：若裁剪到图像边界后仍有极少数原始轮廓点落在多边形外，向外推开或插入凸出点。
    if (enforceZeroClip)
    {
        const std::size_t stride = std::max<std::size_t>(1, rawContour.size() / 256u);
        for (int guardPass = 0; guardPass < 8; ++guardPass)
        {
            double worstDist = 0.0;
            Point2D worstPt{};
            std::size_t worstEdge = 0;
            for (std::size_t ri = 0; ri < rawContour.size(); ri += stride)
            {
                const Point2D& p = rawContour[ri];
                if (PointInPolygon(p, poly))
                {
                    continue;
                }
                double bestEdgeDist = 1e18;
                std::size_t bestEdgeIdx = 0;
                for (std::size_t ei = 0; ei < poly.size(); ++ei)
                {
                    const double d = DistanceToSegment(p, poly[ei], poly[(ei + 1) % poly.size()]);
                    if (d < bestEdgeDist)
                    {
                        bestEdgeDist = d;
                        bestEdgeIdx = ei;
                    }
                }
                if (bestEdgeDist > worstDist)
                {
                    worstDist = bestEdgeDist;
                    worstPt = p;
                    worstEdge = bestEdgeIdx;
                }
            }
            if (worstDist <= 1.25)
            {
                break;
            }
            // 将最远未包住的轮廓点插入对应边（若不引起自交）或外推该边两端点。
            std::vector<Point2D> candidate = poly;
            candidate.insert(candidate.begin() + static_cast<std::ptrdiff_t>(worstEdge + 1), worstPt);
            if (!PolygonSelfIntersectsPts(candidate))
            {
                poly.swap(candidate);
            }
            else
            {
                break;
            }
        }
    }

    const double ref01 = std::clamp(static_cast<double>(refinement) / 100.0, 0.0, 1.0);
    if (ref01 <= 1e-4)
    {
        return;
    }

    // 2) 切向均匀化：仅在完全不造成任何轮廓裁切、不破坏锐角的前提下轻度平滑顶点分布。
    const int iterations = std::max(1, static_cast<int>(std::round(ref01 * 8.0)));
    const double relaxWeight = 0.08 * ref01;
    const std::size_t sampleStride = std::max<std::size_t>(1, rawContour.size() / 160u);

    auto enclosesAllSamples = [&](const std::vector<Point2D>& testPoly) {
        if (!enforceZeroClip)
        {
            return true;
        }
        for (std::size_t ri = 0; ri < rawContour.size(); ri += sampleStride)
        {
            const Point2D& p = rawContour[ri];
            if (!PointInPolygon(p, testPoly) && MinDistanceToPolygonEdges(p, testPoly) > 1.25)
            {
                return false;
            }
        }
        return true;
    };

    for (int iter = 0; iter < iterations; ++iter)
    {
        bool anyMoved = false;
        const std::size_t n = poly.size();
        for (std::size_t i = 0; i < n; ++i)
        {
            const Point2D& prev = poly[(i + n - 1) % n];
            const Point2D& cur = poly[i];
            const Point2D& next = poly[(i + 1) % n];
            const double v1x = cur.x - prev.x;
            const double v1y = cur.y - prev.y;
            const double v2x = next.x - cur.x;
            const double v2y = next.y - cur.y;
            const double l1 = std::hypot(v1x, v1y);
            const double l2 = std::hypot(v2x, v2y);
            if (l1 <= 1e-4 || l2 <= 1e-4)
            {
                continue;
            }
            const double cosAng = std::clamp((v1x * v2x + v1y * v2y) / (l1 * l2), -1.0, 1.0);
            if (cosAng <= 0.7)
            {
                continue;
            }
            const double tx = next.x - prev.x;
            const double ty = next.y - prev.y;
            const double tLen = std::hypot(tx, ty);
            if (tLen <= 1e-4)
            {
                continue;
            }
            const double midX = 0.5 * (prev.x + next.x);
            const double midY = 0.5 * (prev.y + next.y);
            const double proj = ((midX - cur.x) * tx + (midY - cur.y) * ty) / (tLen * tLen);
            const Point2D nextPt{
                std::clamp(cur.x + tx * proj * relaxWeight, 0.0, srcW),
                std::clamp(cur.y + ty * proj * relaxWeight, 0.0, srcH),
            };
            if (std::hypot(nextPt.x - cur.x, nextPt.y - cur.y) < 0.1)
            {
                continue;
            }
            const Point2D oldPt = poly[i];
            poly[i] = nextPt;
            if (PolygonSelfIntersectsPts(poly) || !enclosesAllSamples(poly))
            {
                poly[i] = oldPt;
            }
            else
            {
                anyMoved = true;
            }
        }
        if (!anyMoved)
        {
            break;
        }
    }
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

std::optional<Mesh> TraceMeshFromImageLayer(const ImageLayer& layer, const SpineTraceParams& params)
{
    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    if (layer.width == 0 || layer.height == 0 || expectedBytes != static_cast<std::uint64_t>(layer.rgbaPixels.size()))
    {
        return std::nullopt;
    }

    const int srcW = static_cast<int>(layer.width);
    const int srcH = static_cast<int>(layer.height);

    // 1) 构建高响应二值掩码（最大 512px，兼顾高细节/凹角精度与滑块实时拖拽流畅度）。
    constexpr int kMaxMaskDim = 512;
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
                    const std::size_t aIdx =
                        (static_cast<std::size_t>(sy) * static_cast<std::size_t>(srcW) + static_cast<std::size_t>(sx)) *
                            4u +
                        3u;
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

    // 2) 精确欧氏距离场实现圆形填充（正值外扩 / 负值内缩）。
    if (anyOpaque && params.paddingPx != 0)
    {
        const double radiusMask = std::abs(static_cast<double>(params.paddingPx)) * scaleDown;
        if (params.paddingPx > 0)
        {
            const auto dist2 = ComputeSquaredDistanceToValue(mask, maskW, maskH, 1);
            const double r2 = radiusMask * radiusMask;
            for (std::size_t i = 0; i < mask.size(); ++i)
            {
                if (dist2[i] <= r2)
                {
                    mask[i] = 1;
                }
            }
        }
        else
        {
            // 加 1px 透明外框，使贴近图边的不透明像素也能正确向内收缩。
            const int padW = maskW + 2;
            const int padH = maskH + 2;
            std::vector<std::uint8_t> padded(static_cast<std::size_t>(padW) * static_cast<std::size_t>(padH), 0);
            for (int y = 0; y < maskH; ++y)
            {
                for (int x = 0; x < maskW; ++x)
                {
                    padded[static_cast<std::size_t>(y + 1) * static_cast<std::size_t>(padW) +
                           static_cast<std::size_t>(x + 1)] =
                        mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(maskW) + static_cast<std::size_t>(x)];
                }
            }
            const auto dist2 = ComputeSquaredDistanceToValue(padded, padW, padH, 0);
            double maxDist2 = 0.0;
            for (int y = 0; y < maskH; ++y)
            {
                for (int x = 0; x < maskW; ++x)
                {
                    const double d2 = dist2[static_cast<std::size_t>(y + 1) * static_cast<std::size_t>(padW) +
                                            static_cast<std::size_t>(x + 1)];
                    maxDist2 = std::max(maxDist2, d2);
                }
            }
            // 防止过大负填充把细长图案彻底腐蚀消失，至少保留核心区域。
            const double maxAllowedR = std::max(0.0, std::sqrt(maxDist2) - 0.5);
            const double effR = std::min(radiusMask, maxAllowedR);
            const double effR2 = effR * effR;
            for (int y = 0; y < maskH; ++y)
            {
                for (int x = 0; x < maskW; ++x)
                {
                    const double d2 = dist2[static_cast<std::size_t>(y + 1) * static_cast<std::size_t>(padW) +
                                            static_cast<std::size_t>(x + 1)];
                    mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(maskW) + static_cast<std::size_t>(x)] =
                        (d2 > effR2) ? 1 : 0;
                }
            }
        }
    }

    // 3) 连通悬浮碎片 + Moore 外轮廓追踪 + 凹度雕刻 + 细节简化 + 精致度优化。
    std::vector<Point2D> polygon;
    if (anyOpaque)
    {
        ConnectMaskComponents(mask, maskW, maskH);
        std::vector<Point2D> rawMaskContour = TraceOuterContour(mask, maskW, maskH);
        if (rawMaskContour.size() >= 3)
        {
            std::vector<Point2D> rawContour;
            rawContour.reserve(rawMaskContour.size());
            for (const Point2D& pt : rawMaskContour)
            {
                rawContour.push_back(Point2D{
                    std::clamp(pt.x * static_cast<double>(srcW) / static_cast<double>(maskW), 0.0, static_cast<double>(srcW)),
                    std::clamp(pt.y * static_cast<double>(srcH) / static_cast<double>(maskH), 0.0, static_cast<double>(srcH)),
                });
            }

            // 统一为顺时针（屏幕 y 向下坐标系中 SignedPolygonArea > 0）。
            if (SignedPolygonArea(rawContour) < 0.0)
            {
                std::reverse(rawContour.begin(), rawContour.end());
            }

            const double bboxW = std::max(1.0, static_cast<double>(maxOpaqueX - minOpaqueX + 1));
            const double bboxH = std::max(1.0, static_cast<double>(maxOpaqueY - minOpaqueY + 1));
            const double bboxArea = std::max(16.0, bboxW * bboxH);
            const double diag = std::max(8.0, std::hypot(bboxW, bboxH));
            const double detail01 = std::clamp(static_cast<double>(params.detail) / 100.0, 0.0, 1.0);
            const double conc01 = std::clamp(static_cast<double>(params.concavity) / 100.0, 0.0, 1.0);

            // 3a) 从凸包出发，按凹度安全雕刻内凹区域（优先保外包，绝不裁切凸起像素）。
            const std::vector<std::size_t> hullIndices = ComputeConvexHullRingIndices(rawContour);

            std::vector<IndexedPoint2D> carved;
            if (hullIndices.size() >= 3)
            {
                carved.reserve(hullIndices.size() * 2u);
                const bool allowConcave = (conc01 > 1e-4 && detail01 > 0.02);
                const double concaveThreshold =
                    !allowConcave
                        ? 1e18
                        : std::max(0.6, diag * 0.26 * std::pow(1.0 - conc01, 2.2));
                const double maxClipTol = std::max(0.35, 0.75 * (1.0 - detail01) + 0.25);

                for (std::size_t i = 0; i < hullIndices.size(); ++i)
                {
                    const std::size_t idxA = hullIndices[i];
                    const std::size_t idxB = hullIndices[(i + 1) % hullIndices.size()];
                    carved.push_back(IndexedPoint2D{rawContour[idxA], idxA, true});
                    if (allowConcave)
                    {
                        std::vector<std::size_t> inserted;
                        CarveConcaveArcSafe(rawContour, idxA, idxB, concaveThreshold, maxClipTol, 0, inserted);
                        for (std::size_t k : inserted)
                        {
                            carved.push_back(IndexedPoint2D{rawContour[k], k, true});
                        }
                    }
                }
            }
            else
            {
                carved.reserve(rawContour.size());
                for (std::size_t i = 0; i < rawContour.size(); ++i)
                {
                    carved.push_back(IndexedPoint2D{rawContour[i], i, true});
                }
            }

            // 3b) 严格外包简化（零裁切）：即便细节=0，也将凸边外推合并为紧贴的最小外包多边形，绝不裁切图像。
            const double maxAddedArea =
                (detail01 <= 0.005)
                    ? 1e18
                    : (bboxArea * 0.09 * std::pow(1.0 - detail01, 4.2) + 0.25);
            const std::size_t minVerts = (detail01 <= 0.05) ? 3u : 4u;
            SimplifyOuterEnclosing(carved, maxAddedArea, minVerts, static_cast<double>(srcW), static_cast<double>(srcH));

            // 3c) 中高细节细分长边：确保拉满细节（100）时外轮廓顶点充足密集，便于骨骼柔顺弯曲。
            if (detail01 > 0.35)
            {
                const double subT = (detail01 - 0.35) / 0.65; // 0..1
                const double maxEdgeLen = std::max(5.0, diag * (0.022 + 0.28 * std::pow(1.0 - subT, 2.2)));
                SubdivideLongHullEdges(carved, rawContour, maxEdgeLen);
            }

            polygon.reserve(carved.size());
            for (const IndexedPoint2D& ip : carved)
            {
                polygon.push_back(ip.pt);
            }

            // 3d) 裁剪到图像矩形 [0, srcW] x [0, srcH]（既保持 UV 合法，又完全包住图内全部不透明像素）。
            polygon = ClipPolygonToRect(polygon, static_cast<double>(srcW), static_cast<double>(srcH));

            // 3e) 精致度优化 + 零裁切兜底检查（paddingPx >= 0 时保证不漏掉任何不透明轮廓点）。
            RefineTracedPolygon(polygon,
                                rawContour,
                                params.refinement,
                                params.paddingPx >= 0,
                                static_cast<double>(srcW),
                                static_cast<double>(srcH));
        }
    }

    if (polygon.size() < 3)
    {
        const double pad = static_cast<double>(std::max(0, params.paddingPx));
        const double x0 = anyOpaque ? std::max(0.0, static_cast<double>(minOpaqueX) - pad) : 0.0;
        const double y0 = anyOpaque ? std::max(0.0, static_cast<double>(minOpaqueY) - pad) : 0.0;
        const double x1 =
            anyOpaque ? std::min(static_cast<double>(srcW), static_cast<double>(maxOpaqueX + 1) + pad) : static_cast<double>(srcW);
        const double y1 =
            anyOpaque ? std::min(static_cast<double>(srcH), static_cast<double>(maxOpaqueY + 1) + pad) : static_cast<double>(srcH);
        polygon = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    }

    // 去重过近相邻顶点，防止 CDT 零长度边。
    {
        std::vector<Point2D> cleaned;
        cleaned.reserve(polygon.size());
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

    // 4) CDT 约束三角剖分（Spine Trace 默认仅输出外轮廓 Hull）。
    std::vector<CDT::V2d<double>> cdtVerts;
    std::vector<CDT::Edge> cdtEdges;
    cdtVerts.reserve(polygon.size());
    cdtEdges.reserve(polygon.size());
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        cdtVerts.push_back(CDT::V2d<double>{polygon[i].x, polygon[i].y});
        cdtEdges.emplace_back(static_cast<CDT::VertInd>(i), static_cast<CDT::VertInd>((i + 1) % polygon.size()));
    }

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
