#include "ArapDeformer.h"

#include "AnimationChannel.h"
#include "PoseEvaluator.h"

#include <Eigen/SparseCholesky>
#include <Eigen/SparseCore>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/mat2x2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace aerig
{
namespace
{
constexpr double kMinCotangentWeight = 0.05;
constexpr double kPinPenaltyScale = 1e4;
constexpr double kRegularizationScale = 1e-7;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

struct EdgeEntry
{
    std::size_t neighbor = 0;
    double weight = 0.0;
};

struct BoundPin
{
    std::size_t pinIndex = 0;
    std::array<std::size_t, 3> vertices{};
    std::array<double, 3> weights{};
    Vec2 restPosition;
    bool allowMove = true;
    bool hasRotation = false;
    bool hasScale = false;
};

struct ClosestPointResult
{
    Vec2 closest;
    std::array<double, 3> barycentric{1.0, 0.0, 0.0};
    double distSq = std::numeric_limits<double>::infinity();
};

double Dot2(Vec2 a, Vec2 b) noexcept
{
    return static_cast<double>(a.x) * b.x + static_cast<double>(a.y) * b.y;
}

Vec2 Sub2(Vec2 a, Vec2 b) noexcept
{
    return {a.x - b.x, a.y - b.y};
}

// Closest point on triangle (a, b, c) to query point p (Ericson's algorithm).
ClosestPointResult ClosestPointOnTriangle(Vec2 p, Vec2 a, Vec2 b, Vec2 c) noexcept
{
    const Vec2 ab = Sub2(b, a);
    const Vec2 ac = Sub2(c, a);
    const Vec2 ap = Sub2(p, a);

    const double d1 = Dot2(ab, ap);
    const double d2 = Dot2(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0)
    {
        const Vec2 diff = Sub2(p, a);
        return {a, {1.0, 0.0, 0.0}, Dot2(diff, diff)};
    }

    const Vec2 bp = Sub2(p, b);
    const double d3 = Dot2(ab, bp);
    const double d4 = Dot2(ac, bp);
    if (d3 >= 0.0 && d4 <= d3)
    {
        const Vec2 diff = Sub2(p, b);
        return {b, {0.0, 1.0, 0.0}, Dot2(diff, diff)};
    }

    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0)
    {
        const double denom = d1 - d3;
        const double v = denom > 0.0 ? d1 / denom : 0.0;
        const Vec2 q{static_cast<float>(a.x + v * ab.x), static_cast<float>(a.y + v * ab.y)};
        const Vec2 diff = Sub2(p, q);
        return {q, {1.0 - v, v, 0.0}, Dot2(diff, diff)};
    }

    const Vec2 cp = Sub2(p, c);
    const double d5 = Dot2(ab, cp);
    const double d6 = Dot2(ac, cp);
    if (d6 >= 0.0 && d5 <= d6)
    {
        const Vec2 diff = Sub2(p, c);
        return {c, {0.0, 0.0, 1.0}, Dot2(diff, diff)};
    }

    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0)
    {
        const double denom = d2 - d6;
        const double w = denom > 0.0 ? d2 / denom : 0.0;
        const Vec2 q{static_cast<float>(a.x + w * ac.x), static_cast<float>(a.y + w * ac.y)};
        const Vec2 diff = Sub2(p, q);
        return {q, {1.0 - w, 0.0, w}, Dot2(diff, diff)};
    }

    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0)
    {
        const double denom = (d4 - d3) + (d5 - d6);
        const double w = denom > 0.0 ? (d4 - d3) / denom : 0.0;
        const Vec2 bc = Sub2(c, b);
        const Vec2 q{static_cast<float>(b.x + w * bc.x), static_cast<float>(b.y + w * bc.y)};
        const Vec2 diff = Sub2(p, q);
        return {q, {0.0, 1.0 - w, w}, Dot2(diff, diff)};
    }

    const double denom = 1.0 / (va + vb + vc);
    const double v = vb * denom;
    const double w = vc * denom;
    const double u = 1.0 - v - w;
    const Vec2 q{
        static_cast<float>(u * a.x + v * b.x + w * c.x),
        static_cast<float>(u * a.y + v * b.y + w * c.y),
    };
    const Vec2 diff = Sub2(p, q);
    return {q, {u, v, w}, Dot2(diff, diff)};
}

std::uint64_t MakeEdgeKey(std::size_t a, std::size_t b) noexcept
{
    const auto lo = static_cast<std::uint32_t>(std::min(a, b));
    const auto hi = static_cast<std::uint32_t>(std::max(a, b));
    return (static_cast<std::uint64_t>(lo) << 32) | hi;
}

double ComputeCotangentHalf(Vec2 p0, Vec2 p1, Vec2 opp) noexcept
{
    const double ux = static_cast<double>(p0.x) - opp.x;
    const double uy = static_cast<double>(p0.y) - opp.y;
    const double vx = static_cast<double>(p1.x) - opp.x;
    const double vy = static_cast<double>(p1.y) - opp.y;
    const double dot = ux * vx + uy * vy;
    const double cross = std::abs(ux * vy - uy * vx);
    if (cross <= 1e-10)
    {
        return kMinCotangentWeight;
    }
    return 0.5 * (dot / cross);
}

bool IsDeformingPinKind(PinKind kind) noexcept
{
    return kind == PinKind::Position || kind == PinKind::Bend || kind == PinKind::Rotate || kind == PinKind::Scale;
}

bool HasActiveDeformingPin(std::span<const Pin> pins) noexcept
{
    return std::ranges::any_of(pins, [](const Pin& p) {
        return p.enabled && IsDeformingPinKind(p.kind);
    });
}
} // namespace

struct ArapMeshDeformer::State
{
    std::vector<Vec2> restPositions;
    std::vector<std::vector<EdgeEntry>> adjacency;
    std::vector<BoundPin> boundPins;
    double pinPenaltyWeight = kPinPenaltyScale;
    double regularizationWeight = kRegularizationScale;
    Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> solver;
};

ArapMeshDeformer::ArapMeshDeformer(std::unique_ptr<State> state) : state_(std::move(state)) {}
ArapMeshDeformer::~ArapMeshDeformer() = default;
ArapMeshDeformer::ArapMeshDeformer(ArapMeshDeformer&&) noexcept = default;
ArapMeshDeformer& ArapMeshDeformer::operator=(ArapMeshDeformer&&) noexcept = default;

std::optional<ArapMeshDeformer> ArapMeshDeformer::Create(
    std::span<const Vec2> restPositions,
    std::span<const std::uint32_t> triangleIndices,
    std::span<const Pin> pins,
    std::span<const float> vertexStiffness)
{
    const std::size_t n = restPositions.size();
    if (n < 3 || triangleIndices.size() < 3 || triangleIndices.size() % 3 != 0)
    {
        return std::nullopt;
    }
    for (const Vec2& p : restPositions)
    {
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
        {
            return std::nullopt;
        }
    }

    std::unordered_map<std::uint64_t, double> edgeWeights;
    edgeWeights.reserve(triangleIndices.size());

    const auto addEdgeWeight = [&](std::size_t i, std::size_t j, double w) {
        if (i == j)
        {
            return;
        }
        edgeWeights[MakeEdgeKey(i, j)] += w;
    };

    const std::size_t triCount = triangleIndices.size() / 3;
    std::size_t validTriangles = 0;
    for (std::size_t t = 0; t < triCount; ++t)
    {
        const std::size_t i0 = triangleIndices[t * 3 + 0];
        const std::size_t i1 = triangleIndices[t * 3 + 1];
        const std::size_t i2 = triangleIndices[t * 3 + 2];
        if (i0 >= n || i1 >= n || i2 >= n || i0 == i1 || i1 == i2 || i2 == i0)
        {
            continue;
        }
        ++validTriangles;
        addEdgeWeight(i0, i1, ComputeCotangentHalf(restPositions[i0], restPositions[i1], restPositions[i2]));
        addEdgeWeight(i1, i2, ComputeCotangentHalf(restPositions[i1], restPositions[i2], restPositions[i0]));
        addEdgeWeight(i2, i0, ComputeCotangentHalf(restPositions[i2], restPositions[i0], restPositions[i1]));
    }
    if (validTriangles == 0 || edgeWeights.empty())
    {
        return std::nullopt;
    }

    auto state = std::make_unique<State>();
    state->restPositions.assign(restPositions.begin(), restPositions.end());
    state->adjacency.resize(n);

    const bool hasVertexStiffness = vertexStiffness.size() == n;
    std::vector<const Pin*> starchPins;
    for (const Pin& pin : pins)
    {
        if (pin.enabled && pin.kind == PinKind::Starch &&
            std::isfinite(pin.position.x) && std::isfinite(pin.position.y) &&
            std::isfinite(pin.stiffness) && pin.stiffness > 0.0f &&
            std::isfinite(pin.radius) && pin.radius > 0.0f)
        {
            starchPins.push_back(&pin);
        }
    }

    double sumWeights = 0.0;
    for (const auto& [key, rawWeight] : edgeWeights)
    {
        const auto i = static_cast<std::size_t>(key >> 32);
        const auto j = static_cast<std::size_t>(key & 0xffffffffu);
        double w = std::max(kMinCotangentWeight, rawWeight);

        double extraStiffness = 0.0;
        if (hasVertexStiffness)
        {
            const double si = std::isfinite(vertexStiffness[i]) ? std::max(0.0, static_cast<double>(vertexStiffness[i])) : 0.0;
            const double sj = std::isfinite(vertexStiffness[j]) ? std::max(0.0, static_cast<double>(vertexStiffness[j])) : 0.0;
            extraStiffness += 0.5 * (si + sj);
        }
        if (!starchPins.empty())
        {
            const double mx = 0.5 * (static_cast<double>(restPositions[i].x) + restPositions[j].x);
            const double my = 0.5 * (static_cast<double>(restPositions[i].y) + restPositions[j].y);
            for (const Pin* sp : starchPins)
            {
                const double dist = std::hypot(mx - sp->position.x, my - sp->position.y);
                if (dist < static_cast<double>(sp->radius))
                {
                    const double u = 1.0 - dist / static_cast<double>(sp->radius);
                    extraStiffness += static_cast<double>(sp->stiffness) * u * u;
                }
            }
        }
        w *= (1.0 + extraStiffness);
        state->adjacency[i].push_back({j, w});
        state->adjacency[j].push_back({i, w});
        sumWeights += w;
    }

    const double meanWeight = std::max(1.0, sumWeights / static_cast<double>(edgeWeights.size()));
    state->pinPenaltyWeight = kPinPenaltyScale * meanWeight;
    state->regularizationWeight = kRegularizationScale * meanWeight;

    // Bind active Position/Bend/Rotate/Scale pins using barycentric coordinates on the closest triangle.
    for (std::size_t pinIdx = 0; pinIdx < pins.size(); ++pinIdx)
    {
        const Pin& pin = pins[pinIdx];
        if (!pin.enabled || !IsDeformingPinKind(pin.kind) ||
            !std::isfinite(pin.position.x) || !std::isfinite(pin.position.y))
        {
            continue;
        }
        ClosestPointResult best;
        std::array<std::size_t, 3> bestTris{0, 0, 0};
        for (std::size_t t = 0; t < triCount; ++t)
        {
            const std::size_t i0 = triangleIndices[t * 3 + 0];
            const std::size_t i1 = triangleIndices[t * 3 + 1];
            const std::size_t i2 = triangleIndices[t * 3 + 2];
            if (i0 >= n || i1 >= n || i2 >= n || i0 == i1 || i1 == i2 || i2 == i0)
            {
                continue;
            }
            const auto res = ClosestPointOnTriangle(
                pin.position, restPositions[i0], restPositions[i1], restPositions[i2]);
            if (res.distSq < best.distSq)
            {
                best = res;
                bestTris = {i0, i1, i2};
                if (res.distSq == 0.0)
                {
                    break;
                }
            }
        }
        if (std::isfinite(best.distSq))
        {
            state->boundPins.push_back(BoundPin{
                .pinIndex = pinIdx,
                .vertices = bestTris,
                .weights = best.barycentric,
                .restPosition = pin.position,
                .allowMove = (pin.kind == PinKind::Position || pin.kind == PinKind::Bend),
                .hasRotation = (pin.kind == PinKind::Bend || pin.kind == PinKind::Rotate),
                .hasScale = (pin.kind == PinKind::Bend || pin.kind == PinKind::Scale),
            });
        }
    }

    std::vector<Eigen::Triplet<double>> triplets;
    triplets.reserve(edgeWeights.size() * 4 + state->boundPins.size() * 9 + n);
    for (std::size_t i = 0; i < n; ++i)
    {
        double diag = state->regularizationWeight;
        for (const auto& edge : state->adjacency[i])
        {
            diag += edge.weight;
            triplets.emplace_back(static_cast<int>(i), static_cast<int>(edge.neighbor), -edge.weight);
        }
        triplets.emplace_back(static_cast<int>(i), static_cast<int>(i), diag);
    }

    for (const BoundPin& bp : state->boundPins)
    {
        for (int a = 0; a < 3; ++a)
        {
            for (int b = 0; b < 3; ++b)
            {
                const double coeff = state->pinPenaltyWeight * bp.weights[a] * bp.weights[b];
                if (coeff != 0.0)
                {
                    triplets.emplace_back(
                        static_cast<int>(bp.vertices[a]), static_cast<int>(bp.vertices[b]), coeff);
                }
            }
        }
    }

    Eigen::SparseMatrix<double> system(static_cast<int>(n), static_cast<int>(n));
    system.setFromTriplets(triplets.begin(), triplets.end());
    state->solver.compute(system);
    if (state->solver.info() != Eigen::Success)
    {
        return std::nullopt;
    }

    return ArapMeshDeformer(std::move(state));
}

std::vector<Vec2> ArapMeshDeformer::Solve(std::span<const Pin> posedPins, int iterations) const
{
    const auto& s = *state_;
    const std::size_t n = s.restPositions.size();
    if (s.boundPins.empty())
    {
        return s.restPositions;
    }

    struct Mat2x2
    {
        double m00 = 1.0, m01 = 0.0;
        double m10 = 0.0, m11 = 1.0;
    };

    const auto applyBendOverrides = [&](std::vector<Mat2x2>& rotations,
                                        std::vector<double>& vertexAngles,
                                        std::vector<double>& vertexScales) {
        std::vector<double> rotWeightSum(n, 0.0);
        std::vector<double> rotAngleDelta(n, 0.0);
        std::vector<double> scaleWeightSum(n, 0.0);
        std::vector<double> scaleAccum(n, 0.0);

        for (const BoundPin& bp : s.boundPins)
        {
            if ((!bp.hasRotation && !bp.hasScale) || bp.pinIndex >= posedPins.size())
            {
                continue;
            }
            const Pin& pin = posedPins[bp.pinIndex];
            if (!pin.enabled || !std::isfinite(pin.radius) || pin.radius <= 0.0f)
            {
                continue;
            }
            const bool applyRot = bp.hasRotation && std::isfinite(pin.rotationRadians);
            const bool applyScale = bp.hasScale && std::isfinite(pin.scale);
            if (!applyRot && !applyScale)
            {
                continue;
            }
            const double targetAngle = applyRot ? static_cast<double>(pin.rotationRadians) : 0.0;
            const double targetScale = applyScale ? std::clamp(static_cast<double>(pin.scale), 0.1, 5.0) : 1.0;
            const double radius = static_cast<double>(pin.radius);
            for (std::size_t i = 0; i < n; ++i)
            {
                const double dist = std::hypot(
                    static_cast<double>(s.restPositions[i].x) - bp.restPosition.x,
                    static_cast<double>(s.restPositions[i].y) - bp.restPosition.y);
                if (dist < radius)
                {
                    const double u = 1.0 - dist / radius;
                    const double w = u * u;
                    if (applyRot)
                    {
                        const double diff = std::remainder(targetAngle - vertexAngles[i], kTwoPi);
                        rotWeightSum[i] += w;
                        rotAngleDelta[i] += w * diff;
                    }
                    if (applyScale)
                    {
                        scaleWeightSum[i] += w;
                        scaleAccum[i] += w * targetScale;
                    }
                }
            }
        }

        for (std::size_t i = 0; i < n; ++i)
        {
            if (rotWeightSum[i] > 0.0 || scaleWeightSum[i] > 0.0)
            {
                if (rotWeightSum[i] > 0.0)
                {
                    const double alpha = std::clamp(rotWeightSum[i], 0.0, 1.0);
                    const double avgDelta = rotAngleDelta[i] / rotWeightSum[i];
                    vertexAngles[i] += alpha * avgDelta;
                }
                if (scaleWeightSum[i] > 0.0)
                {
                    const double alpha = std::clamp(scaleWeightSum[i], 0.0, 1.0);
                    const double avgScale = scaleAccum[i] / scaleWeightSum[i];
                    vertexScales[i] = std::lerp(vertexScales[i], avgScale, alpha);
                }
                const double c = std::cos(vertexAngles[i]) * vertexScales[i];
                const double sn = std::sin(vertexAngles[i]) * vertexScales[i];
                rotations[i] = {c, -sn, sn, c};
            }
        }
    };

    const auto solveGlobal = [&](const std::vector<Mat2x2>& rotations,
                                 Eigen::VectorXd& outX,
                                 Eigen::VectorXd& outY) -> bool {
        Eigen::VectorXd bx(static_cast<int>(n));
        Eigen::VectorXd by(static_cast<int>(n));
        for (std::size_t i = 0; i < n; ++i)
        {
            double rhsX = s.regularizationWeight * static_cast<double>(s.restPositions[i].x);
            double rhsY = s.regularizationWeight * static_cast<double>(s.restPositions[i].y);
            const Mat2x2& ri = rotations[i];
            const Vec2& pi = s.restPositions[i];
            for (const auto& edge : s.adjacency[i])
            {
                const std::size_t j = edge.neighbor;
                const Mat2x2& rj = rotations[j];
                const Vec2& pj = s.restPositions[j];
                const double dx = static_cast<double>(pi.x) - pj.x;
                const double dy = static_cast<double>(pi.y) - pj.y;
                const double rx = 0.5 * ((ri.m00 + rj.m00) * dx + (ri.m01 + rj.m01) * dy);
                const double ry = 0.5 * ((ri.m10 + rj.m10) * dx + (ri.m11 + rj.m11) * dy);
                rhsX += edge.weight * rx;
                rhsY += edge.weight * ry;
            }
            bx[static_cast<int>(i)] = rhsX;
            by[static_cast<int>(i)] = rhsY;
        }

        for (const BoundPin& bp : s.boundPins)
        {
            Vec2 target = bp.restPosition;
            if (bp.allowMove && bp.pinIndex < posedPins.size() &&
                std::isfinite(posedPins[bp.pinIndex].targetPosition.x) &&
                std::isfinite(posedPins[bp.pinIndex].targetPosition.y))
            {
                target = posedPins[bp.pinIndex].targetPosition;
            }
            for (int a = 0; a < 3; ++a)
            {
                const int idx = static_cast<int>(bp.vertices[a]);
                const double coeff = s.pinPenaltyWeight * bp.weights[a];
                bx[idx] += coeff * static_cast<double>(target.x);
                by[idx] += coeff * static_cast<double>(target.y);
            }
        }

        outX = s.solver.solve(bx);
        outY = s.solver.solve(by);
        return s.solver.info() == Eigen::Success;
    };

    std::vector<Mat2x2> rotations(n);
    std::vector<double> vertexAngles(n, 0.0);
    std::vector<double> vertexScales(n, 1.0);
    applyBendOverrides(rotations, vertexAngles, vertexScales);

    Eigen::VectorXd curX(static_cast<int>(n));
    Eigen::VectorXd curY(static_cast<int>(n));
    if (!solveGlobal(rotations, curX, curY))
    {
        return s.restPositions;
    }

    const int clampedIterations = std::clamp(iterations, 1, 32);
    for (int iter = 0; iter < clampedIterations; ++iter)
    {
        for (std::size_t i = 0; i < n; ++i)
        {
            double m00 = 0.0;
            double m01 = 0.0;
            double m10 = 0.0;
            double m11 = 0.0;
            const double xi = curX[static_cast<int>(i)];
            const double yi = curY[static_cast<int>(i)];
            const Vec2& pi = s.restPositions[i];
            for (const auto& edge : s.adjacency[i])
            {
                const std::size_t j = edge.neighbor;
                const double ex = xi - curX[static_cast<int>(j)];
                const double ey = yi - curY[static_cast<int>(j)];
                const double px = static_cast<double>(pi.x) - s.restPositions[j].x;
                const double py = static_cast<double>(pi.y) - s.restPositions[j].y;
                m00 += edge.weight * ex * px;
                m01 += edge.weight * ex * py;
                m10 += edge.weight * ey * px;
                m11 += edge.weight * ey * py;
            }
            const double trace = m00 + m11;
            const double skew = m10 - m01;
            const double norm = std::hypot(skew, trace);
            const double theta = norm > 1e-12 ? std::atan2(skew, trace) : 0.0;
            vertexAngles[i] = theta;
            vertexScales[i] = 1.0;
            const double c = std::cos(theta);
            const double sn = std::sin(theta);
            rotations[i] = {c, -sn, sn, c};
        }

        applyBendOverrides(rotations, vertexAngles, vertexScales);
        if (!solveGlobal(rotations, curX, curY))
        {
            return s.restPositions;
        }
    }

    std::vector<Vec2> result(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const double vx = curX[static_cast<int>(i)];
        const double vy = curY[static_cast<int>(i)];
        if (!std::isfinite(vx) || !std::isfinite(vy))
        {
            return s.restPositions;
        }
        result[i] = {static_cast<float>(vx), static_cast<float>(vy)};
    }
    return result;
}

std::vector<Vec2> DeformMeshWithPins(
    const Mesh& mesh,
    std::span<const Vec2> basePositions,
    std::span<const Pin> pins,
    int iterations)
{
    std::vector<Vec2> fallback(basePositions.begin(), basePositions.end());
    if (basePositions.size() != mesh.vertices.size() || !HasActiveDeformingPin(pins))
    {
        return fallback;
    }
    const auto deformer = ArapMeshDeformer::Create(
        basePositions, mesh.triangleIndices, pins, mesh.vertexStiffness);
    if (!deformer)
    {
        return fallback;
    }
    return deformer->Solve(pins, iterations);
}

std::vector<Pin> EvaluateMeshPinsAtTime(
    const RigDocument& doc,
    std::size_t meshIndex,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback,
    bool applySway,
    bool applyCachedPhysics)
{
    if (meshIndex >= doc.meshes.size())
    {
        return {};
    }
    std::vector<Pin> result = doc.meshes[meshIndex].pins;
    if (result.empty() || !std::isfinite(timeSeconds))
    {
        return result;
    }

    std::optional<double> clipDuration;
    double evalTime = timeSeconds;
    if (activeClipIndex.has_value() && *activeClipIndex < doc.animations.size())
    {
        const AnimationClip& clip = doc.animations[*activeClipIndex];
        if (std::isfinite(clip.durationSeconds) && clip.durationSeconds >= 0.0)
        {
            clipDuration = clip.durationSeconds;
            if (playback == AnimationPlayback::Clamp)
            {
                evalTime = std::clamp(timeSeconds, 0.0, clip.durationSeconds);
            }
            else if (clip.durationSeconds == 0.0)
            {
                evalTime = 0.0;
            }
            else
            {
                const double rem = std::fmod(timeSeconds, clip.durationSeconds);
                evalTime = rem < 0.0
                               ? std::min(rem + clip.durationSeconds, std::nextafter(clip.durationSeconds, 0.0))
                               : rem;
            }

            for (const PinAnimationTrack& track : clip.pinTracks)
            {
                if (track.meshIndex != meshIndex || track.pinId == kNoPin)
                {
                    continue;
                }
                auto pinIt = std::ranges::find(result, track.pinId, &Pin::id);
                if (pinIt == result.end())
                {
                    continue;
                }
                if (!track.targetPosition.x.empty() &&
                    detail::ValidateAnimationChannel(track.targetPosition.x, clip.durationSeconds))
                {
                    if (const auto sx = detail::SampleAnimationChannel(
                            track.targetPosition.x, evalTime, pinIt->targetPosition.x))
                    {
                        pinIt->targetPosition.x = *sx;
                    }
                }
                if (!track.targetPosition.y.empty() &&
                    detail::ValidateAnimationChannel(track.targetPosition.y, clip.durationSeconds))
                {
                    if (const auto sy = detail::SampleAnimationChannel(
                            track.targetPosition.y, evalTime, pinIt->targetPosition.y))
                    {
                        pinIt->targetPosition.y = *sy;
                    }
                }
                if (!track.rotationRadians.empty() &&
                    detail::ValidateAnimationChannel(track.rotationRadians, clip.durationSeconds))
                {
                    if (const auto sr = detail::SampleAnimationChannel(
                            track.rotationRadians, evalTime, pinIt->rotationRadians))
                    {
                        pinIt->rotationRadians = *sr;
                    }
                }
                if (!track.scale.empty() &&
                    detail::ValidateAnimationChannel(track.scale, clip.durationSeconds))
                {
                    if (const auto ss = detail::SampleAnimationChannel(
                            track.scale, evalTime, pinIt->scale))
                    {
                        pinIt->scale = std::clamp(*ss, 0.1f, 5.0f);
                    }
                }
            }
        }
    }

    if (applySway)
    {
        const double swayTime = (playback == AnimationPlayback::Clamp && clipDuration && *clipDuration > 0.0)
                                    ? std::clamp(timeSeconds, 0.0, *clipDuration)
                                    : evalTime;
        for (Pin& pin : result)
        {
            if (!pin.enabled || pin.kind == PinKind::Starch || !pin.sway.enabled ||
                !std::isfinite(pin.sway.frequencyHz) || pin.sway.frequencyHz < 0.0f ||
                !std::isfinite(pin.sway.amplitudePx) || pin.sway.amplitudePx <= 0.0f ||
                !std::isfinite(pin.sway.angleRadians) || !std::isfinite(pin.sway.phaseRadians) ||
                !std::isfinite(pin.sway.noiseStrength))
            {
                continue;
            }
            double freq = static_cast<double>(pin.sway.frequencyHz);
            if (pin.sway.alignToClipLoop && clipDuration && *clipDuration > 0.0 && freq > 0.0)
            {
                const double cycles = std::max(1.0, std::round(freq * (*clipDuration)));
                freq = cycles / (*clipDuration);
            }
            const double phase = static_cast<double>(pin.sway.phaseRadians);
            const double primary = std::sin(kTwoPi * freq * swayTime + phase);
            const double noiseAmp = std::clamp(static_cast<double>(pin.sway.noiseStrength), 0.0, 1.0) * 0.35;
            const double noise = noiseAmp * std::sin(kTwoPi * (2.0 * freq) * swayTime + phase * 2.0 +
                                                     static_cast<double>(pin.id) * 1.17);
            const double disp = static_cast<double>(pin.sway.amplitudePx) * (primary + noise);
            pin.targetPosition.x += static_cast<float>(disp * std::cos(pin.sway.angleRadians));
            pin.targetPosition.y += static_cast<float>(disp * std::sin(pin.sway.angleRadians));
        }
    }

    if (applyCachedPhysics && activeClipIndex.has_value() && clipDuration && *clipDuration > 0.0)
    {
        if (const PinPhysicsClipCache* cache = FindPinPhysicsCache(doc, *activeClipIndex, playback))
        {
            double cTime = timeSeconds;
            if (playback == AnimationPlayback::Loop)
            {
                cTime = std::fmod(cTime, cache->durationSeconds);
                if (cTime < 0.0)
                {
                    cTime += cache->durationSeconds;
                }
            }
            const double progress = std::clamp(cTime / cache->durationSeconds, 0.0, 1.0);
            for (const PinPhysicsCacheTrack& track : cache->tracks)
            {
                if (track.meshIndex != meshIndex || track.offsets.size() < 2)
                {
                    continue;
                }
                auto pinIt = std::ranges::find(result, track.pinId, &Pin::id);
                if (pinIt == result.end())
                {
                    continue;
                }
                const auto last = track.offsets.size() - 1;
                const double pos = progress * static_cast<double>(last);
                const auto lo = static_cast<std::size_t>(pos);
                const auto hi = std::min(lo + 1, last);
                const float blend = static_cast<float>(pos - static_cast<double>(lo));
                pinIt->targetPosition.x += std::lerp(track.offsets[lo].x, track.offsets[hi].x, blend);
                pinIt->targetPosition.y += std::lerp(track.offsets[lo].y, track.offsets[hi].y, blend);
            }
        }
    }

    return result;
}

const PinPhysicsClipCache* FindPinPhysicsCache(
    const RigDocument& doc, std::size_t clipIndex, AnimationPlayback playback)
{
    if (clipIndex >= doc.animations.size())
    {
        return nullptr;
    }
    const auto it = std::ranges::find_if(doc.pinPhysicsCaches, [&](const auto& entry) {
        return entry && entry->clipIndex == clipIndex &&
               entry->durationSeconds == doc.animations[clipIndex].durationSeconds &&
               (playback == AnimationPlayback::Clamp || entry->looping);
    });
    return it == doc.pinPhysicsCaches.end() ? nullptr : it->get();
}

std::optional<PinPhysicsClipCache> BakePinPhysicsClip(
    const RigDocument& doc, std::size_t clipIndex, PhysicsBakeSettings settings)
{
    if (settings.stop.stop_requested() || clipIndex >= doc.animations.size() || !std::in_range<std::uint32_t>(clipIndex) ||
        settings.stepsPerSecond == 0 || (settings.looping && settings.warmupCycles > 16))
    {
        return std::nullopt;
    }
    const AnimationClip& clip = doc.animations[clipIndex];
    const double duration = clip.durationSeconds;
    const double requestedSteps = std::max(1.0, std::ceil(duration * settings.stepsPerSecond));
    if (!std::isfinite(duration) || duration <= 0.0 || requestedSteps >= 1'000'000.0)
    {
        return std::nullopt;
    }
    const auto steps = static_cast<std::size_t>(requestedSteps);

    struct ActivePinState
    {
        std::size_t meshIndex = 0;
        std::size_t pinIndex = 0;
        PinId pinId = kNoPin;
        BoneId boneId = kNoBone;
        PinPhysicsParams params;
        glm::dvec2 driver{0.0};
        glm::dvec2 offset{0.0};
        glm::dvec2 velocity{0.0};
        bool primed = false;
    };

    std::vector<ActivePinState> activePins;
    for (std::size_t mi = 0; mi < doc.meshes.size(); ++mi)
    {
        const Mesh& m = doc.meshes[mi];
        for (std::size_t pi = 0; pi < m.pins.size(); ++pi)
        {
            const Pin& p = m.pins[pi];
            if (!p.enabled || p.kind == PinKind::Starch || !p.physics.enabled || p.physics.mix <= 0.0f)
            {
                continue;
            }
            const auto& ph = p.physics;
            if (!std::isfinite(ph.inertia) || ph.inertia < 0.0f || ph.inertia > 1.0f ||
                !std::isfinite(ph.strength) || ph.strength < 0.0f ||
                !std::isfinite(ph.damping) || ph.damping < 0.0f ||
                !std::isfinite(ph.mass) || ph.mass <= 0.0f ||
                !std::isfinite(ph.wind) || !std::isfinite(ph.gravity) ||
                !std::isfinite(ph.speedLimit) || ph.speedLimit < 0.0f ||
                !std::isfinite(ph.mix) || ph.mix < 0.0f || ph.mix > 1.0f)
            {
                return std::nullopt;
            }
            activePins.push_back(ActivePinState{
                .meshIndex = mi,
                .pinIndex = pi,
                .pinId = p.id,
                .boneId = p.boneId,
                .params = ph,
            });
        }
    }
    if (activePins.empty())
    {
        return std::nullopt;
    }

    PinPhysicsClipCache cache{static_cast<std::uint32_t>(clipIndex), duration, settings.looping, {}};
    cache.tracks.reserve(activePins.size());
    for (const auto& ap : activePins)
    {
        cache.tracks.push_back({static_cast<std::uint32_t>(ap.meshIndex), ap.pinId, std::vector<Vec2>(steps + 1)});
    }

    std::vector<Vec2> currentOffsets(activePins.size());
    const double dt = duration / static_cast<double>(steps);
    const auto warmup = settings.looping ? settings.warmupCycles : 0u;
    const AnimationPlayback playback = settings.looping ? AnimationPlayback::Loop : AnimationPlayback::Clamp;

    const auto evaluateStep = [&](double sampleTime, double stepDt) -> bool {
        if (settings.stop.stop_requested())
        {
            return false;
        }
        const auto palette = EvaluateDocumentSkinningAtTime(doc, clipIndex, sampleTime, playback, false);
        std::vector<std::vector<Pin>> perMeshPins(doc.meshes.size());
        for (const auto& ap : activePins)
        {
            if (perMeshPins[ap.meshIndex].empty())
            {
                perMeshPins[ap.meshIndex] = EvaluateMeshPinsAtTime(
                    doc, ap.meshIndex, clipIndex, sampleTime, playback, true, false);
            }
        }
        for (std::size_t i = 0; i < activePins.size(); ++i)
        {
            auto& ap = activePins[i];
            const Pin& p = perMeshPins[ap.meshIndex][ap.pinIndex];
            glm::dvec2 driver(p.targetPosition.x, p.targetPosition.y);
            std::optional<glm::dmat2> invLinear;
            if (ap.boneId != kNoBone && palette.has_value())
            {
                const auto it = palette->find(ap.boneId);
                if (it != palette->end())
                {
                    const glm::dvec3 world3 = it->second * glm::dvec3(driver.x, driver.y, 1.0);
                    if (std::isfinite(world3.x) && std::isfinite(world3.y))
                    {
                        driver = {world3.x, world3.y};
                    }
                    const glm::dmat2 linear(it->second);
                    const double det = glm::determinant(linear);
                    if (std::isfinite(det) && std::abs(det) > 1e-10)
                    {
                        invLinear = glm::inverse(linear);
                    }
                }
            }
            if (ap.primed && stepDt > 0.0)
            {
                glm::dvec2 movement = driver - ap.driver;
                const double dist = std::hypot(movement.x, movement.y);
                const double limit = stepDt * static_cast<double>(ap.params.speedLimit);
                if (dist > limit && dist > 0.0)
                {
                    movement *= limit / dist;
                }
                ap.offset -= movement * static_cast<double>(ap.params.inertia);
                const glm::dvec2 force(ap.params.wind, ap.params.gravity);
                const double invMass = 1.0 / static_cast<double>(ap.params.mass);
                const double stiffness = static_cast<double>(ap.params.strength) * invMass;
                ap.velocity = (ap.velocity + stepDt * (force * invMass - stiffness * ap.offset)) /
                              (1.0 + stepDt * static_cast<double>(ap.params.damping) + stepDt * stepDt * stiffness);
                ap.offset += stepDt * ap.velocity;
            }
            ap.driver = driver;
            ap.primed = true;

            glm::dvec2 mixedOffset = ap.offset * static_cast<double>(ap.params.mix);
            if (invLinear.has_value())
            {
                mixedOffset = (*invLinear) * mixedOffset;
            }
            if (!std::isfinite(mixedOffset.x) || !std::isfinite(mixedOffset.y))
            {
                return false;
            }
            currentOffsets[i] = {static_cast<float>(mixedOffset.x), static_cast<float>(mixedOffset.y)};
        }
        return true;
    };

    if (!evaluateStep(0.0, 0.0))
    {
        return std::nullopt;
    }
    const auto save = [&](std::size_t sample) {
        for (std::size_t i = 0; i < cache.tracks.size(); ++i)
        {
            cache.tracks[i].offsets[sample] = currentOffsets[i];
        }
    };
    for (std::uint32_t cycle = 0; cycle <= warmup; ++cycle)
    {
        const bool saveCycle = cycle == warmup;
        if (saveCycle)
        {
            save(0);
        }
        for (std::size_t step = 1; step <= steps; ++step)
        {
            const double sampleTime =
                step == steps ? (settings.looping ? 0.0 : duration) : dt * static_cast<double>(step);
            if (!evaluateStep(sampleTime, dt))
            {
                return std::nullopt;
            }
            if (saveCycle)
            {
                save(step);
            }
        }
    }
    if (settings.looping)
    {
        for (auto& track : cache.tracks)
        {
            const Vec2 first = track.offsets.front();
            const Vec2 last = track.offsets.back();
            for (std::size_t idx = 1; idx + 1 < track.offsets.size(); ++idx)
            {
                const double u = static_cast<double>(idx) / static_cast<double>(track.offsets.size() - 1);
                const double blend = u * u * (3.0 - 2.0 * u);
                track.offsets[idx].x = static_cast<float>(
                    track.offsets[idx].x + (static_cast<double>(first.x) - last.x) * blend);
                track.offsets[idx].y = static_cast<float>(
                    track.offsets[idx].y + (static_cast<double>(first.y) - last.y) * blend);
            }
            track.offsets.back() = first;
        }
    }
    return cache;
}

std::vector<Vec2> DeformMesh(
    const Mesh& mesh,
    const SkinningPalette& palette,
    std::span<const Pin> posedPins,
    int arapIterations)
{
    if (mesh.deformationMode == DeformationMode::BonesOnly)
    {
        return SkinMesh(mesh, palette);
    }

    if (mesh.deformationMode == DeformationMode::PinsOnly)
    {
        std::vector<Vec2> restPositions;
        restPositions.reserve(mesh.vertices.size());
        for (const Vertex& v : mesh.vertices)
        {
            restPositions.push_back(v.position);
        }
        return DeformMeshWithPins(mesh, restPositions, posedPins, arapIterations);
    }

    // DeformationMode::BonesThenPins
    const std::vector<Vec2> skinned = SkinMesh(mesh, palette);
    if (!HasActiveDeformingPin(posedPins))
    {
        return skinned;
    }

    std::vector<Pin> transformedPins(posedPins.begin(), posedPins.end());
    for (Pin& pin : transformedPins)
    {
        if (pin.boneId != kNoBone)
        {
            const auto it = palette.find(pin.boneId);
            if (it != palette.end())
            {
                const glm::dvec3 rest3(pin.position.x, pin.position.y, 1.0);
                const glm::dvec3 target3(pin.targetPosition.x, pin.targetPosition.y, 1.0);
                const glm::dvec3 restTransformed = it->second * rest3;
                const glm::dvec3 targetTransformed = it->second * target3;
                if (std::isfinite(restTransformed.x) && std::isfinite(restTransformed.y) &&
                    std::isfinite(targetTransformed.x) && std::isfinite(targetTransformed.y))
                {
                    pin.position = {static_cast<float>(restTransformed.x), static_cast<float>(restTransformed.y)};
                    pin.targetPosition = {
                        static_cast<float>(targetTransformed.x), static_cast<float>(targetTransformed.y)};
                }
            }
        }
    }
    return DeformMeshWithPins(mesh, skinned, transformedPins, arapIterations);
}

std::vector<Vec2> DeformMesh(
    const Mesh& mesh,
    const SkinningPalette& palette,
    int arapIterations)
{
    return DeformMesh(mesh, palette, mesh.pins, arapIterations);
}

std::vector<std::size_t> SortMeshTrianglesByOverlap(const Mesh& mesh)
{
    const std::size_t triCount = mesh.triangleIndices.size() / 3;
    std::vector<std::size_t> order(triCount);
    for (std::size_t t = 0; t < triCount; ++t)
    {
        order[t] = t;
    }
    if (triCount <= 1 || mesh.vertexOverlapDepth.size() != mesh.vertices.size())
    {
        return order;
    }
    const bool anyNonZero = std::ranges::any_of(mesh.vertexOverlapDepth, [](float d) {
        return std::isfinite(d) && d != 0.0f;
    });
    if (!anyNonZero)
    {
        return order;
    }

    const auto triDepth = [&](std::size_t triIdx) {
        const std::size_t vCount = mesh.vertices.size();
        const std::uint32_t i0 = mesh.triangleIndices[triIdx * 3 + 0];
        const std::uint32_t i1 = mesh.triangleIndices[triIdx * 3 + 1];
        const std::uint32_t i2 = mesh.triangleIndices[triIdx * 3 + 2];
        const float d0 = (i0 < vCount && std::isfinite(mesh.vertexOverlapDepth[i0])) ? mesh.vertexOverlapDepth[i0] : 0.0f;
        const float d1 = (i1 < vCount && std::isfinite(mesh.vertexOverlapDepth[i1])) ? mesh.vertexOverlapDepth[i1] : 0.0f;
        const float d2 = (i2 < vCount && std::isfinite(mesh.vertexOverlapDepth[i2])) ? mesh.vertexOverlapDepth[i2] : 0.0f;
        return (d0 + d1 + d2) / 3.0f;
    };
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
        return triDepth(a) < triDepth(b);
    });
    return order;
}
} // namespace aerig
