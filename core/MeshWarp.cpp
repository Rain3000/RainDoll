#include "MeshWarp.h"

#include <algorithm>
#include <cmath>

namespace aerig
{
namespace
{
Vec2 LerpVec2(Vec2 a, Vec2 b, float t) noexcept
{
    return Vec2{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

MeshWarpPoint LerpPoint(const MeshWarpPoint& a, const MeshWarpPoint& b, float t) noexcept
{
    return MeshWarpPoint{
        .position = LerpVec2(a.position, b.position, t),
        .tangentRight = LerpVec2(a.tangentRight, b.tangentRight, t),
        .tangentLeft = LerpVec2(a.tangentLeft, b.tangentLeft, t),
        .tangentDown = LerpVec2(a.tangentDown, b.tangentDown, t),
        .tangentUp = LerpVec2(a.tangentUp, b.tangentUp, t),
    };
}

double WrapOrClampTime(double timeSeconds, double duration, AnimationPlayback playback) noexcept
{
    if (!std::isfinite(timeSeconds) || duration <= 0.0)
    {
        return 0.0;
    }
    if (playback == AnimationPlayback::Loop)
    {
        double t = std::fmod(timeSeconds, duration);
        if (t < 0.0)
        {
            t += duration;
        }
        return t;
    }
    return std::clamp(timeSeconds, 0.0, duration);
}
} // namespace

MeshWarpGrid CreateDefaultMeshWarpGrid(std::uint32_t rows,
                                       std::uint32_t columns,
                                       bool enabled,
                                       std::uint32_t quality)
{
    MeshWarpGrid grid;
    grid.enabled = enabled;
    grid.rows = std::clamp(rows, kMinMeshWarpGridDim, kMaxMeshWarpGridDim);
    grid.columns = std::clamp(columns, kMinMeshWarpGridDim, kMaxMeshWarpGridDim);
    grid.quality = std::clamp(quality, kMinMeshWarpQuality, kMaxMeshWarpQuality);

    const float du = 1.0f / static_cast<float>(grid.columns);
    const float dv = 1.0f / static_cast<float>(grid.rows);
    const float hu = du / 3.0f;
    const float hv = dv / 3.0f;

    grid.points.resize(static_cast<std::size_t>(grid.rows + 1u) * static_cast<std::size_t>(grid.columns + 1u));
    for (std::uint32_t r = 0; r <= grid.rows; ++r)
    {
        for (std::uint32_t c = 0; c <= grid.columns; ++c)
        {
            MeshWarpPoint& pt = grid.points[static_cast<std::size_t>(r) * (grid.columns + 1u) + c];
            pt.position = Vec2{static_cast<float>(c) * du, static_cast<float>(r) * dv};
            pt.tangentRight = Vec2{hu, 0.0f};
            pt.tangentLeft = Vec2{-hu, 0.0f};
            pt.tangentDown = Vec2{0.0f, hv};
            pt.tangentUp = Vec2{0.0f, -hv};
        }
    }
    return grid;
}

bool IsMeshWarpValid(const MeshWarpGrid& grid) noexcept
{
    if (!grid.enabled || grid.rows < kMinMeshWarpGridDim || grid.rows > kMaxMeshWarpGridDim ||
        grid.columns < kMinMeshWarpGridDim || grid.columns > kMaxMeshWarpGridDim)
    {
        return false;
    }
    const std::size_t expected =
        static_cast<std::size_t>(grid.rows + 1u) * static_cast<std::size_t>(grid.columns + 1u);
    return grid.points.size() == expected;
}

Vec2 EvalCubicBezier2D(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t) noexcept
{
    const float u = 1.0f - t;
    const float u2 = u * u;
    const float t2 = t * t;
    const float b0 = u2 * u;
    const float b1 = 3.0f * u2 * t;
    const float b2 = 3.0f * u * t2;
    const float b3 = t2 * t;
    return Vec2{
        b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
        b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y,
    };
}

Vec2 EvaluateMeshWarpUv(const MeshWarpGrid& grid, Vec2 uv) noexcept
{
    if (!IsMeshWarpValid(grid))
    {
        return uv;
    }

    const float uClamped = std::clamp(uv.x, 0.0f, 1.0f);
    const float vClamped = std::clamp(uv.y, 0.0f, 1.0f);
    const float fu = uClamped * static_cast<float>(grid.columns);
    const float fv = vClamped * static_cast<float>(grid.rows);
    const std::uint32_t c = std::min<std::uint32_t>(static_cast<std::uint32_t>(std::floor(fu)), grid.columns - 1u);
    const std::uint32_t r = std::min<std::uint32_t>(static_cast<std::uint32_t>(std::floor(fv)), grid.rows - 1u);
    const float s = std::clamp(fu - static_cast<float>(c), 0.0f, 1.0f);
    const float t = std::clamp(fv - static_cast<float>(r), 0.0f, 1.0f);

    const std::size_t stride = static_cast<std::size_t>(grid.columns) + 1u;
    const MeshWarpPoint& p00 = grid.points[static_cast<std::size_t>(r) * stride + c];
    const MeshWarpPoint& p10 = grid.points[static_cast<std::size_t>(r) * stride + (c + 1u)];
    const MeshWarpPoint& p01 = grid.points[static_cast<std::size_t>(r + 1u) * stride + c];
    const MeshWarpPoint& p11 = grid.points[static_cast<std::size_t>(r + 1u) * stride + (c + 1u)];

    auto add = [](Vec2 a, Vec2 b) noexcept { return Vec2{a.x + b.x, a.y + b.y}; };
    const Vec2 top = EvalCubicBezier2D(p00.position, add(p00.position, p00.tangentRight),
                                       add(p10.position, p10.tangentLeft), p10.position, s);
    const Vec2 bot = EvalCubicBezier2D(p01.position, add(p01.position, p01.tangentRight),
                                       add(p11.position, p11.tangentLeft), p11.position, s);
    const Vec2 left = EvalCubicBezier2D(p00.position, add(p00.position, p00.tangentDown),
                                        add(p01.position, p01.tangentUp), p01.position, t);
    const Vec2 right = EvalCubicBezier2D(p10.position, add(p10.position, p10.tangentDown),
                                         add(p11.position, p11.tangentUp), p11.position, t);

    const float oms = 1.0f - s;
    const float omt = 1.0f - t;
    const Vec2 bilin{
        oms * omt * p00.position.x + s * omt * p10.position.x + oms * t * p01.position.x + s * t * p11.position.x,
        oms * omt * p00.position.y + s * omt * p10.position.y + oms * t * p01.position.y + s * t * p11.position.y,
    };

    return Vec2{
        omt * top.x + t * bot.x + oms * left.x + s * right.x - bilin.x,
        omt * top.y + t * bot.y + oms * left.y + s * right.y - bilin.y,
    };
}

MeshWarpGrid EvaluateLayerMeshWarpAtTime(const RigDocument& document,
                                         const ImageLayer& layer,
                                         std::optional<std::size_t> clipIndex,
                                         double timeSeconds,
                                         AnimationPlayback playback)
{
    MeshWarpGrid out = layer.meshWarp;
    if (!IsMeshWarpValid(out) || !clipIndex.has_value() || *clipIndex >= document.animations.size())
    {
        return out;
    }

    const AnimationClip& clip = document.animations[*clipIndex];
    const LayerAnimationTrack* track = nullptr;
    for (const LayerAnimationTrack& tr : clip.layerTracks)
    {
        if (tr.layerId == layer.id)
        {
            track = &tr;
            break;
        }
    }
    if (track == nullptr || track->meshWarpKeys.empty())
    {
        return out;
    }

    const std::size_t expectedPts = out.points.size();
    const double t = WrapOrClampTime(timeSeconds, clip.durationSeconds, playback);
    const auto& keys = track->meshWarpKeys;

    if (keys.size() == 1u || t <= keys.front().timeSeconds)
    {
        if (keys.front().points.size() == expectedPts)
        {
            out.points = keys.front().points;
        }
        return out;
    }
    if (t >= keys.back().timeSeconds)
    {
        if (keys.back().points.size() == expectedPts)
        {
            out.points = keys.back().points;
        }
        return out;
    }

    for (std::size_t i = 0; i + 1u < keys.size(); ++i)
    {
        const MeshWarpKeyframe& k0 = keys[i];
        const MeshWarpKeyframe& k1 = keys[i + 1u];
        if (t >= k0.timeSeconds && t <= k1.timeSeconds)
        {
            if (k0.points.size() != expectedPts || k1.points.size() != expectedPts)
            {
                return out;
            }
            if (k0.interpolation == AnimationInterpolation::Hold || k1.timeSeconds <= k0.timeSeconds + 1e-9)
            {
                out.points = k0.points;
                return out;
            }
            float u = static_cast<float>((t - k0.timeSeconds) / (k1.timeSeconds - k0.timeSeconds));
            u = std::clamp(u, 0.0f, 1.0f);
            if (k0.interpolation == AnimationInterpolation::CubicBezier)
            {
                // Smooth Easy-Ease S-curve (matches AE F9 Easy Ease feel).
                u = u * u * (3.0f - 2.0f * u);
            }
            for (std::size_t p = 0; p < expectedPts; ++p)
            {
                out.points[p] = LerpPoint(k0.points[p], k1.points[p], u);
            }
            return out;
        }
    }
    return out;
}

void BuildMeshWarpTriangles(const ImageLayer& layer,
                            const MeshWarpGrid& grid,
                            const EvaluatedLayerTransform& layerTf,
                            std::vector<MeshWarpTriVert>& outVerts)
{
    outVerts.clear();
    if (!IsMeshWarpValid(grid) || layer.width == 0 || layer.height == 0)
    {
        return;
    }

    const std::uint32_t q = std::clamp(grid.quality, kMinMeshWarpQuality, kMaxMeshWarpQuality);
    const std::uint32_t nx = grid.columns * q;
    const std::uint32_t ny = grid.rows * q;

    const float scaledW = static_cast<float>(layer.width) * std::max(1e-4f, layerTf.scale.x);
    const float scaledH = static_cast<float>(layer.height) * std::max(1e-4f, layerTf.scale.y);
    const float cx = layerTf.position.x + scaledW * 0.5f;
    const float cy = layerTf.position.y + scaledH * 0.5f;
    const float cosR = std::cos(layerTf.rotationRadians);
    const float sinR = std::sin(layerTf.rotationRadians);
    const bool hasRot = std::fabs(layerTf.rotationRadians) > 1e-5f;

    const std::size_t gridW = static_cast<std::size_t>(nx) + 1u;
    const std::size_t gridH = static_cast<std::size_t>(ny) + 1u;
    std::vector<MeshWarpTriVert> lattice(gridW * gridH);

    for (std::uint32_t iy = 0; iy <= ny; ++iy)
    {
        const float v = static_cast<float>(iy) / static_cast<float>(ny);
        for (std::uint32_t ix = 0; ix <= nx; ++ix)
        {
            const float u = static_cast<float>(ix) / static_cast<float>(nx);
            const Vec2 warped = EvaluateMeshWarpUv(grid, Vec2{u, v});
            Vec2 canvasPos{
                layerTf.position.x + warped.x * scaledW,
                layerTf.position.y + warped.y * scaledH,
            };
            if (hasRot)
            {
                const float lx = canvasPos.x - cx;
                const float ly = canvasPos.y - cy;
                canvasPos.x = cx + lx * cosR - ly * sinR;
                canvasPos.y = cy + lx * sinR + ly * cosR;
            }
            lattice[static_cast<std::size_t>(iy) * gridW + ix] = MeshWarpTriVert{canvasPos, Vec2{u, v}};
        }
    }

    outVerts.reserve(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny) * 6u);
    for (std::uint32_t iy = 0; iy < ny; ++iy)
    {
        for (std::uint32_t ix = 0; ix < nx; ++ix)
        {
            const MeshWarpTriVert& tl = lattice[static_cast<std::size_t>(iy) * gridW + ix];
            const MeshWarpTriVert& tr = lattice[static_cast<std::size_t>(iy) * gridW + (ix + 1u)];
            const MeshWarpTriVert& bl = lattice[static_cast<std::size_t>(iy + 1u) * gridW + ix];
            const MeshWarpTriVert& br = lattice[static_cast<std::size_t>(iy + 1u) * gridW + (ix + 1u)];
            outVerts.push_back(tl);
            outVerts.push_back(tr);
            outVerts.push_back(br);
            outVerts.push_back(tl);
            outVerts.push_back(br);
            outVerts.push_back(bl);
        }
    }
}
} // namespace aerig
