#include "WeightPaint.h"

#include "BoneTransforms.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace aerig
{
namespace
{
constexpr float kWeightEpsilon = 1e-5f;

double DistanceToSegment(Vec2 p, Vec2 a, Vec2 b) noexcept
{
    const double abx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double aby = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double apx = static_cast<double>(p.x) - static_cast<double>(a.x);
    const double apy = static_cast<double>(p.y) - static_cast<double>(a.y);
    const double lenSq = abx * abx + aby * aby;
    if (lenSq <= 1e-9)
    {
        return std::hypot(apx, apy);
    }
    const double t = std::clamp((apx * abx + apy * aby) / lenSq, 0.0, 1.0);
    const double cx = static_cast<double>(a.x) + abx * t;
    const double cy = static_cast<double>(a.y) + aby * t;
    return std::hypot(static_cast<double>(p.x) - cx, static_cast<double>(p.y) - cy);
}

void AssignWeightsFromMap(Vertex& vertex, const std::unordered_map<BoneId, float>& weightMap)
{
    std::vector<VertexWeight> entries;
    entries.reserve(weightMap.size());
    for (const auto& [boneId, w] : weightMap)
    {
        if (boneId != kNoBone && std::isfinite(w) && w > kWeightEpsilon)
        {
            entries.push_back(VertexWeight{boneId, w});
        }
    }

    std::sort(entries.begin(), entries.end(), [](const VertexWeight& a, const VertexWeight& b) {
        if (a.weight != b.weight)
        {
            return a.weight > b.weight;
        }
        return a.boneId < b.boneId;
    });

    if (entries.size() > kMaxVertexWeights)
    {
        entries.resize(kMaxVertexWeights);
    }

    float sum = 0.0f;
    for (const auto& e : entries)
    {
        sum += e.weight;
    }

    vertex.weights.fill(VertexWeight{});
    if (sum > kWeightEpsilon)
    {
        const float inv = 1.0f / sum;
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            vertex.weights[i] = VertexWeight{entries[i].boneId, entries[i].weight * inv};
        }
    }
}

std::vector<std::vector<std::size_t>> BuildVertexAdjacency(const Mesh& mesh)
{
    const std::size_t n = mesh.vertices.size();
    std::vector<std::vector<std::size_t>> adj(n);
    const std::size_t triCount = mesh.triangleIndices.size() / 3;
    for (std::size_t t = 0; t < triCount; ++t)
    {
        const std::size_t i0 = mesh.triangleIndices[t * 3 + 0];
        const std::size_t i1 = mesh.triangleIndices[t * 3 + 1];
        const std::size_t i2 = mesh.triangleIndices[t * 3 + 2];
        if (i0 >= n || i1 >= n || i2 >= n)
        {
            continue;
        }
        auto addEdge = [&adj](std::size_t a, std::size_t b) {
            if (a == b)
            {
                return;
            }
            auto& list = adj[a];
            if (std::find(list.begin(), list.end(), b) == list.end())
            {
                list.push_back(b);
            }
        };
        addEdge(i0, i1);
        addEdge(i1, i0);
        addEdge(i1, i2);
        addEdge(i2, i1);
        addEdge(i2, i0);
        addEdge(i0, i2);
    }
    return adj;
}

bool WeightsDiffer(const std::array<VertexWeight, kMaxVertexWeights>& a,
                   const std::array<VertexWeight, kMaxVertexWeights>& b) noexcept
{
    for (std::size_t i = 0; i < kMaxVertexWeights; ++i)
    {
        if (a[i].boneId != b[i].boneId || std::fabs(a[i].weight - b[i].weight) > 1e-6f)
        {
            return true;
        }
    }
    return false;
}
} // namespace

void NormalizeVertexWeights(Vertex& vertex) noexcept
{
    std::array<VertexWeight, kMaxVertexWeights> merged{};
    std::size_t count = 0;

    for (const auto& entry : vertex.weights)
    {
        if (entry.boneId == kNoBone || !std::isfinite(entry.weight) || entry.weight <= kWeightEpsilon)
        {
            continue;
        }
        bool found = false;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (merged[i].boneId == entry.boneId)
            {
                merged[i].weight += entry.weight;
                found = true;
                break;
            }
        }
        if (!found && count < kMaxVertexWeights)
        {
            merged[count++] = entry;
        }
    }

    std::sort(merged.begin(), merged.begin() + static_cast<std::ptrdiff_t>(count),
              [](const VertexWeight& a, const VertexWeight& b) {
                  if (a.weight != b.weight)
                  {
                      return a.weight > b.weight;
                  }
                  return a.boneId < b.boneId;
              });

    float sum = 0.0f;
    for (std::size_t i = 0; i < count; ++i)
    {
        sum += merged[i].weight;
    }

    vertex.weights.fill(VertexWeight{});
    if (sum > kWeightEpsilon)
    {
        const float inv = 1.0f / sum;
        for (std::size_t i = 0; i < count; ++i)
        {
            vertex.weights[i] = VertexWeight{merged[i].boneId, merged[i].weight * inv};
        }
    }
}

float GetVertexBoneWeight(const Vertex& vertex, BoneId boneId) noexcept
{
    if (boneId == kNoBone)
    {
        return 0.0f;
    }
    float total = 0.0f;
    for (const auto& entry : vertex.weights)
    {
        if (entry.boneId == boneId && std::isfinite(entry.weight) && entry.weight > 0.0f)
        {
            total += entry.weight;
        }
    }
    return total;
}

std::vector<BoneId> CollectMeshBoundBones(const Mesh& mesh)
{
    std::unordered_set<BoneId> ids;
    for (const auto& vertex : mesh.vertices)
    {
        for (const auto& entry : vertex.weights)
        {
            if (entry.boneId != kNoBone && std::isfinite(entry.weight) && entry.weight > kWeightEpsilon)
            {
                ids.insert(entry.boneId);
            }
        }
    }
    std::vector<BoneId> result(ids.begin(), ids.end());
    std::sort(result.begin(), result.end());
    return result;
}

bool RemoveBoneFromMeshWeights(Mesh& mesh, BoneId boneId)
{
    if (boneId == kNoBone)
    {
        return false;
    }
    bool changed = false;
    for (auto& vertex : mesh.vertices)
    {
        const auto before = vertex.weights;
        for (auto& entry : vertex.weights)
        {
            if (entry.boneId == boneId)
            {
                entry = VertexWeight{};
            }
        }
        NormalizeVertexWeights(vertex);
        if (WeightsDiffer(before, vertex.weights))
        {
            changed = true;
        }
    }
    return changed;
}

bool ComputeAutoWeights(Mesh& mesh,
                        std::span<const Bone> bones,
                        std::span<const BoneId> boundBoneIds,
                        const AutoWeightParams& params)
{
    if (mesh.vertices.empty() || bones.empty())
    {
        return false;
    }

    const auto worldTransforms = SolveBoneWorldTransforms(bones);
    if (!worldTransforms.has_value() || worldTransforms->size() != bones.size())
    {
        return false;
    }

    std::unordered_set<BoneId> allowed;
    if (!boundBoneIds.empty())
    {
        for (BoneId id : boundBoneIds)
        {
            if (id != kNoBone)
            {
                allowed.insert(id);
            }
        }
        if (allowed.empty())
        {
            return false;
        }
    }

    struct BoneSegment
    {
        BoneId id = kNoBone;
        Vec2 head{};
        Vec2 tail{};
    };
    std::vector<BoneSegment> segments;
    segments.reserve(bones.size());

    for (std::size_t i = 0; i < bones.size(); ++i)
    {
        const Bone& bone = bones[i];
        if (bone.id == kNoBone)
        {
            continue;
        }
        if (!allowed.empty() && allowed.find(bone.id) == allowed.end())
        {
            continue;
        }
        const glm::dmat3& m = (*worldTransforms)[i];
        const glm::dvec3 p0 = m * glm::dvec3(0.0, 0.0, 1.0);
        const double len = std::max(0.0, static_cast<double>(bone.length));
        const glm::dvec3 p1 = m * glm::dvec3(len, 0.0, 1.0);
        segments.push_back(BoneSegment{
            bone.id,
            Vec2{static_cast<float>(p0.x), static_cast<float>(p0.y)},
            Vec2{static_cast<float>(p1.x), static_cast<float>(p1.y)},
        });
    }

    if (segments.empty())
    {
        return false;
    }

    const double power = std::clamp(static_cast<double>(params.falloffPower), 0.5, 6.0);
    const double smoothRadius = std::max(1.0, static_cast<double>(params.smoothRadius));

    std::vector<VertexWeight> candidates;
    candidates.reserve(segments.size());

    for (auto& vertex : mesh.vertices)
    {
        if (segments.size() == 1)
        {
            vertex.weights.fill(VertexWeight{});
            vertex.weights[0] = VertexWeight{segments[0].id, 1.0f};
            continue;
        }

        candidates.clear();
        for (const auto& seg : segments)
        {
            const double dist = DistanceToSegment(vertex.position, seg.head, seg.tail);
            const double influence = 1.0 / std::pow(dist + smoothRadius, power);
            if (std::isfinite(influence) && influence > 0.0)
            {
                candidates.push_back(VertexWeight{seg.id, static_cast<float>(influence)});
            }
        }

        std::sort(candidates.begin(), candidates.end(), [](const VertexWeight& a, const VertexWeight& b) {
            if (a.weight != b.weight)
            {
                return a.weight > b.weight;
            }
            return a.boneId < b.boneId;
        });

        if (candidates.size() > kMaxVertexWeights)
        {
            candidates.resize(kMaxVertexWeights);
        }

        vertex.weights.fill(VertexWeight{});
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            vertex.weights[i] = candidates[i];
        }
        NormalizeVertexWeights(vertex);
    }

    return true;
}

bool ApplyWeightBrush(Mesh& mesh, const WeightBrushParams& params)
{
    if (mesh.vertices.empty() || params.radius <= 0.0f || params.strength <= 0.0f)
    {
        return false;
    }
    if (params.mode != WeightBrushMode::Smooth && params.targetBoneId == kNoBone)
    {
        return false;
    }

    const float radius = params.radius;
    const float radiusSq = radius * radius;
    const float strength = std::clamp(params.strength, 0.0f, 1.0f);
    const float replaceVal = std::clamp(params.replaceValue, 0.0f, 1.0f);

    bool changed = false;

    if (params.mode == WeightBrushMode::Smooth)
    {
        const auto adj = BuildVertexAdjacency(mesh);
        const auto originalVertices = mesh.vertices;

        for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
        {
            const float dx = mesh.vertices[vi].position.x - params.center.x;
            const float dy = mesh.vertices[vi].position.y - params.center.y;
            const float distSq = dx * dx + dy * dy;
            if (distSq >= radiusSq)
            {
                continue;
            }
            const float dist = std::sqrt(distSq);
            float falloff = 1.0f;
            if (params.useSoftFalloff)
            {
                const float t = 1.0f - dist / radius;
                falloff = t * t * (3.0f - 2.0f * t);
            }
            const float alpha = std::clamp(strength * falloff, 0.0f, 1.0f);
            if (alpha <= 1e-6f || adj[vi].empty())
            {
                continue;
            }

            std::unordered_map<BoneId, float> avgMap;
            auto accumulate = [&avgMap](const Vertex& v, float scale) {
                for (const auto& e : v.weights)
                {
                    if (e.boneId != kNoBone && e.weight > kWeightEpsilon)
                    {
                        avgMap[e.boneId] += e.weight * scale;
                    }
                }
            };

            const float denom = static_cast<float>(adj[vi].size() + 1);
            accumulate(originalVertices[vi], 1.0f / denom);
            for (std::size_t nb : adj[vi])
            {
                accumulate(originalVertices[nb], 1.0f / denom);
            }

            std::unordered_map<BoneId, float> blended;
            for (const auto& e : originalVertices[vi].weights)
            {
                if (e.boneId != kNoBone && e.weight > kWeightEpsilon)
                {
                    blended[e.boneId] = e.weight * (1.0f - alpha);
                }
            }
            for (const auto& [boneId, w] : avgMap)
            {
                blended[boneId] += w * alpha;
            }

            const auto before = mesh.vertices[vi].weights;
            AssignWeightsFromMap(mesh.vertices[vi], blended);
            if (WeightsDiffer(before, mesh.vertices[vi].weights))
            {
                changed = true;
            }
        }
        return changed;
    }

    for (auto& vertex : mesh.vertices)
    {
        const float dx = vertex.position.x - params.center.x;
        const float dy = vertex.position.y - params.center.y;
        const float distSq = dx * dx + dy * dy;
        if (distSq >= radiusSq)
        {
            continue;
        }
        const float dist = std::sqrt(distSq);
        float falloff = 1.0f;
        if (params.useSoftFalloff)
        {
            const float t = 1.0f - dist / radius;
            falloff = t * t * (3.0f - 2.0f * t);
        }
        const float alpha = std::clamp(strength * falloff, 0.0f, 1.0f);
        if (alpha <= 1e-6f)
        {
            continue;
        }

        const auto before = vertex.weights;

        std::unordered_map<BoneId, float> otherMap;
        float oldTarget = 0.0f;
        float sumOther = 0.0f;
        for (const auto& e : vertex.weights)
        {
            if (e.boneId == kNoBone || e.weight <= kWeightEpsilon)
            {
                continue;
            }
            if (e.boneId == params.targetBoneId)
            {
                oldTarget += e.weight;
            }
            else
            {
                otherMap[e.boneId] += e.weight;
                sumOther += e.weight;
            }
        }

        float newTarget = oldTarget;
        if (params.mode == WeightBrushMode::Add)
        {
            newTarget = std::clamp(oldTarget + alpha, 0.0f, 1.0f);
        }
        else if (params.mode == WeightBrushMode::Subtract)
        {
            newTarget = std::clamp(oldTarget - alpha, 0.0f, 1.0f);
        }
        else if (params.mode == WeightBrushMode::Replace)
        {
            newTarget = std::clamp(oldTarget + (replaceVal - oldTarget) * alpha, 0.0f, 1.0f);
        }

        std::unordered_map<BoneId, float> nextMap;
        if (sumOther > kWeightEpsilon)
        {
            const float remaining = std::max(0.0f, 1.0f - newTarget);
            const float scale = remaining / sumOther;
            for (const auto& [boneId, w] : otherMap)
            {
                const float scaled = w * scale;
                if (scaled > kWeightEpsilon)
                {
                    nextMap[boneId] = scaled;
                }
            }
            if (newTarget > kWeightEpsilon)
            {
                nextMap[params.targetBoneId] = newTarget;
            }
        }
        else
        {
            // No other bone influences this vertex yet.
            if (newTarget > kWeightEpsilon)
            {
                nextMap[params.targetBoneId] = 1.0f;
            }
        }

        AssignWeightsFromMap(vertex, nextMap);
        if (WeightsDiffer(before, vertex.weights))
        {
            changed = true;
        }
    }

    return changed;
}

bool SmoothAllMeshWeights(Mesh& mesh, float strength)
{
    if (mesh.vertices.empty() || strength <= 0.0f)
    {
        return false;
    }
    const auto adj = BuildVertexAdjacency(mesh);
    const auto originalVertices = mesh.vertices;
    const float alpha = std::clamp(strength, 0.0f, 1.0f);
    bool changed = false;

    for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
    {
        if (adj[vi].empty())
        {
            continue;
        }
        std::unordered_map<BoneId, float> avgMap;
        const float denom = static_cast<float>(adj[vi].size() + 1);
        auto accumulate = [&avgMap](const Vertex& v, float scale) {
            for (const auto& e : v.weights)
            {
                if (e.boneId != kNoBone && e.weight > kWeightEpsilon)
                {
                    avgMap[e.boneId] += e.weight * scale;
                }
            }
        };
        accumulate(originalVertices[vi], 1.0f / denom);
        for (std::size_t nb : adj[vi])
        {
            accumulate(originalVertices[nb], 1.0f / denom);
        }

        std::unordered_map<BoneId, float> blended;
        for (const auto& e : originalVertices[vi].weights)
        {
            if (e.boneId != kNoBone && e.weight > kWeightEpsilon)
            {
                blended[e.boneId] = e.weight * (1.0f - alpha);
            }
        }
        for (const auto& [boneId, w] : avgMap)
        {
            blended[boneId] += w * alpha;
        }

        const auto before = mesh.vertices[vi].weights;
        AssignWeightsFromMap(mesh.vertices[vi], blended);
        if (WeightsDiffer(before, mesh.vertices[vi].weights))
        {
            changed = true;
        }
    }
    return changed;
}
} // namespace aerig
