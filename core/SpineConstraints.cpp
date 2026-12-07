#include "SpineConstraints.h"

#include "AffineTransform.h"
#include "BoneTransforms.h"
#include "SlotEvaluator.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace aerig
{
namespace
{
constexpr double kPi = std::numbers::pi;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

double WrapAngle(double rad) noexcept
{
    while (rad > kPi)
    {
        rad -= kTwoPi;
    }
    while (rad < -kPi)
    {
        rad += kTwoPi;
    }
    return rad;
}

double WrapAnimTime(double timeSeconds, double durationSeconds, AnimationPlayback playback)
{
    if (!std::isfinite(timeSeconds) || durationSeconds <= 0.0)
    {
        return 0.0;
    }
    if (playback == AnimationPlayback::Loop)
    {
        double w = std::fmod(timeSeconds, durationSeconds);
        if (w < 0.0)
        {
            w += durationSeconds;
        }
        return w;
    }
    return std::clamp(timeSeconds, 0.0, durationSeconds);
}

// Decomposes a 2D affine matrix into translation, rotation, scaleX, scaleY, shearY.
struct Decomposed2D
{
    double tx = 0.0;
    double ty = 0.0;
    double rotation = 0.0;
    double scaleX = 1.0;
    double scaleY = 1.0;
    double shearY = 0.0;
};

Decomposed2D DecomposeMatrix(const glm::dmat3& m) noexcept
{
    Decomposed2D d;
    d.tx = m[2][0];
    d.ty = m[2][1];
    const double a = m[0][0];
    const double c = m[0][1];
    const double b = m[1][0];
    const double dd = m[1][1];
    d.rotation = std::atan2(c, a);
    d.scaleX = std::hypot(a, c);
    d.scaleY = std::hypot(b, dd);
    if (a * dd - b * c < 0.0)
    {
        d.scaleY = -d.scaleY;
    }
    if (std::fabs(d.scaleY) > 1e-8)
    {
        const double yAngle = std::atan2(-b / d.scaleY, dd / d.scaleY);
        d.shearY = WrapAngle(yAngle - d.rotation);
    }
    return d;
}

// Rewrites a bone's local Transform2D so that `parentWorld * MakeLocalMatrix(local) == desiredWorld`.
void WriteWorldToLocal(
    const RigDocument& doc,
    std::size_t boneIndex,
    const std::unordered_map<BoneId, std::size_t>& boneIndices,
    const std::vector<glm::dmat3>& worlds,
    const glm::dmat3& desiredWorld,
    std::vector<Transform2D>& pose)
{
    glm::dmat3 localM = desiredWorld;
    const BoneId parentId = doc.bones[boneIndex].parentId;
    if (parentId != kNoBone)
    {
        const auto pIt = boneIndices.find(parentId);
        if (pIt != boneIndices.end() && pIt->second < worlds.size())
        {
            const glm::dmat3& pm = worlds[pIt->second];
            if (std::fabs(glm::determinant(pm)) > 1e-10)
            {
                localM = glm::inverse(pm) * desiredWorld;
            }
        }
    }
    const Decomposed2D d = DecomposeMatrix(localM);
    Transform2D& t = pose[boneIndex];
    t.translation = {static_cast<float>(d.tx), static_cast<float>(d.ty)};
    t.rotationRadians = static_cast<float>(d.rotation);
    t.scale = {static_cast<float>(d.scaleX), static_cast<float>(d.scaleY)};
    t.shearRadians = {0.0f, static_cast<float>(d.shearY)};
}

Vec2 EvalCubicBezier(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, double t) noexcept
{
    const double u = 1.0 - t;
    const double b0 = u * u * u;
    const double b1 = 3.0 * u * u * t;
    const double b2 = 3.0 * u * t * t;
    const double b3 = t * t * t;
    return {
        static_cast<float>(b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x),
        static_cast<float>(b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y),
    };
}

Vec2 EvalCubicBezierTangent(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, double t) noexcept
{
    const double u = 1.0 - t;
    const double d0 = 3.0 * u * u;
    const double d1 = 6.0 * u * t;
    const double d2 = 3.0 * t * t;
    return {
        static_cast<float>(d0 * (p1.x - p0.x) + d1 * (p2.x - p1.x) + d2 * (p3.x - p2.x)),
        static_cast<float>(d0 * (p1.y - p0.y) + d1 * (p2.y - p1.y) + d2 * (p3.y - p2.y)),
    };
}

struct PathSample
{
    Vec2 pos;
    double angle = 0.0;
};

struct SampledPolyline
{
    std::vector<Vec2> points;
    std::vector<double> cumLengths;
    double totalLength = 0.0;
    bool closed = false;

    PathSample SampleAtDistance(double dist) const noexcept
    {
        if (points.empty())
        {
            return {};
        }
        if (points.size() == 1 || totalLength <= 1e-8)
        {
            return {points.front(), 0.0};
        }
        if (closed)
        {
            dist = std::fmod(dist, totalLength);
            if (dist < 0.0)
            {
                dist += totalLength;
            }
        }
        else
        {
            if (dist <= 0.0)
            {
                const double dx = points[1].x - points[0].x;
                const double dy = points[1].y - points[0].y;
                const double ang = std::atan2(dy, dx);
                return {
                    {static_cast<float>(points[0].x + std::cos(ang) * dist),
                     static_cast<float>(points[0].y + std::sin(ang) * dist)},
                    ang,
                };
            }
            if (dist >= totalLength)
            {
                const std::size_t last = points.size() - 1;
                const double dx = points[last].x - points[last - 1].x;
                const double dy = points[last].y - points[last - 1].y;
                const double ang = std::atan2(dy, dx);
                const double extra = dist - totalLength;
                return {
                    {static_cast<float>(points[last].x + std::cos(ang) * extra),
                     static_cast<float>(points[last].y + std::sin(ang) * extra)},
                    ang,
                };
            }
        }

        const auto it = std::upper_bound(cumLengths.begin(), cumLengths.end(), dist);
        std::size_t seg = (it == cumLengths.begin()) ? 0 : static_cast<std::size_t>(it - cumLengths.begin() - 1);
        if (seg + 1 >= points.size())
        {
            seg = points.size() - 2;
        }
        const double l0 = cumLengths[seg];
        const double l1 = cumLengths[seg + 1];
        const double span = std::max(1e-9, l1 - l0);
        const double alpha = std::clamp((dist - l0) / span, 0.0, 1.0);
        const Vec2 p0 = points[seg];
        const Vec2 p1 = points[seg + 1];
        return {
            {static_cast<float>(p0.x + (p1.x - p0.x) * alpha),
             static_cast<float>(p0.y + (p1.y - p0.y) * alpha)},
            std::atan2(p1.y - p0.y, p1.x - p0.x),
        };
    }
};

// Spine PathAttachment vertex layout: triplets of (handleIn, knot, handleOut) per knot.
// If vertex count is not a multiple of 3 (or < 6), falls back to a simple polyline of knots.
SampledPolyline BuildPathPolyline(const std::vector<Vec2>& worldVerts, bool closed)
{
    SampledPolyline poly;
    poly.closed = closed;
    if (worldVerts.size() < 2)
    {
        poly.points = worldVerts;
        poly.cumLengths.assign(worldVerts.size(), 0.0);
        return poly;
    }

    constexpr int kSubdivs = 16;
    if (worldVerts.size() >= 6 && (worldVerts.size() % 3 == 0))
    {
        const std::size_t knotCount = worldVerts.size() / 3;
        const std::size_t segCount = closed ? knotCount : (knotCount - 1);
        poly.points.reserve(segCount * kSubdivs + 1);
        for (std::size_t s = 0; s < segCount; ++s)
        {
            const std::size_t next = (s + 1) % knotCount;
            const Vec2 p0 = worldVerts[s * 3 + 1];
            const Vec2 p1 = worldVerts[s * 3 + 2];
            const Vec2 p2 = worldVerts[next * 3 + 0];
            const Vec2 p3 = worldVerts[next * 3 + 1];
            const int startStep = (s == 0) ? 0 : 1;
            for (int step = startStep; step <= kSubdivs; ++step)
            {
                const double t = static_cast<double>(step) / static_cast<double>(kSubdivs);
                poly.points.push_back(EvalCubicBezier(p0, p1, p2, p3, t));
            }
        }
    }
    else
    {
        poly.points = worldVerts;
        if (closed)
        {
            poly.points.push_back(worldVerts.front());
        }
    }

    poly.cumLengths.resize(poly.points.size(), 0.0);
    double acc = 0.0;
    for (std::size_t i = 1; i < poly.points.size(); ++i)
    {
        acc += std::hypot(
            static_cast<double>(poly.points[i].x - poly.points[i - 1].x),
            static_cast<double>(poly.points[i].y - poly.points[i - 1].y));
        poly.cumLengths[i] = acc;
    }
    poly.totalLength = acc;
    return poly;
}

float EvaluateCurveProgress(const AnimationCurve& curve, double u) noexcept
{
    u = std::clamp(u, 0.0, 1.0);
    if (curve.interpolation == AnimationInterpolation::Hold)
    {
        return 0.0f;
    }
    if (curve.interpolation == AnimationInterpolation::Linear)
    {
        return static_cast<float>(u);
    }
    // Solve cubic Bezier x(t) = u via Newton/bisection, then return y(t).
    const double x1 = std::clamp(static_cast<double>(curve.x1), 0.0, 1.0);
    const double y1 = static_cast<double>(curve.y1);
    const double x2 = std::clamp(static_cast<double>(curve.x2), 0.0, 1.0);
    const double y2 = static_cast<double>(curve.y2);
    double lo = 0.0;
    double hi = 1.0;
    for (int iter = 0; iter < 16; ++iter)
    {
        const double mid = 0.5 * (lo + hi);
        const double inv = 1.0 - mid;
        const double bx = 3.0 * inv * inv * mid * x1 + 3.0 * inv * mid * mid * x2 + mid * mid * mid;
        if (bx < u)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    const double t = 0.5 * (lo + hi);
    const double inv = 1.0 - t;
    const double by = 3.0 * inv * inv * t * y1 + 3.0 * inv * t * t * y2 + t * t * t;
    return static_cast<float>(by);
}
} // namespace

void ApplyTransformConstraint(
    const RigDocument& doc,
    const TransformConstraint& constraint,
    const std::unordered_map<BoneId, std::size_t>& boneIndices,
    std::vector<Transform2D>& pose)
{
    if (!constraint.enabled || constraint.boneIds.empty() || constraint.targetBoneId == kNoBone)
    {
        return;
    }
    const auto targetIt = boneIndices.find(constraint.targetBoneId);
    if (targetIt == boneIndices.end() || targetIt->second >= pose.size())
    {
        return;
    }
    const std::size_t targetIdx = targetIt->second;

    const float mixRotate = constraint.mixRotate;
    const float mixX = constraint.mixX;
    const float mixY = constraint.mixY;
    const float mixScaleX = constraint.mixScaleX;
    const float mixScaleY = constraint.mixScaleY;
    const float mixShearY = constraint.mixShearY;

    if (constraint.local)
    {
        const Transform2D targetLocal = pose[targetIdx];
        for (const BoneId bid : constraint.boneIds)
        {
            const auto bIt = boneIndices.find(bid);
            if (bIt == boneIndices.end() || bIt->second >= pose.size())
            {
                continue;
            }
            Transform2D& b = pose[bIt->second];
            if (constraint.relative)
            {
                b.rotationRadians += (targetLocal.rotationRadians + constraint.offsetRotationRadians) * mixRotate;
                b.translation.x += (targetLocal.translation.x + constraint.offsetTranslation.x) * mixX;
                b.translation.y += (targetLocal.translation.y + constraint.offsetTranslation.y) * mixY;
                b.scale.x *= 1.0f + (targetLocal.scale.x - 1.0f + constraint.offsetScale.x) * mixScaleX;
                b.scale.y *= 1.0f + (targetLocal.scale.y - 1.0f + constraint.offsetScale.y) * mixScaleY;
                b.shearRadians.y += (targetLocal.shearRadians.y + constraint.offsetShearYRadians) * mixShearY;
            }
            else
            {
                const float dr = static_cast<float>(WrapAngle(
                    static_cast<double>(targetLocal.rotationRadians + constraint.offsetRotationRadians - b.rotationRadians)));
                b.rotationRadians += dr * mixRotate;
                b.translation.x += (targetLocal.translation.x + constraint.offsetTranslation.x - b.translation.x) * mixX;
                b.translation.y += (targetLocal.translation.y + constraint.offsetTranslation.y - b.translation.y) * mixY;
                b.scale.x += (targetLocal.scale.x + constraint.offsetScale.x - b.scale.x) * mixScaleX;
                b.scale.y += (targetLocal.scale.y + constraint.offsetScale.y - b.scale.y) * mixScaleY;
                b.shearRadians.y += (targetLocal.shearRadians.y + constraint.offsetShearYRadians - b.shearRadians.y) * mixShearY;
            }
        }
        return;
    }

    // World mode: solve world matrices, apply target world transform, then write back to local pose.
    for (const BoneId bid : constraint.boneIds)
    {
        const auto bIt = boneIndices.find(bid);
        if (bIt == boneIndices.end() || bIt->second >= pose.size())
        {
            continue;
        }
        thread_local std::vector<glm::dmat3> worlds;
        if (!SolveBoneWorldTransformsFast(doc.bones, pose, boneIndices, worlds))
        {
            return;
        }
        const glm::dmat3& targetM = worlds[targetIdx];
        const Decomposed2D targetW = DecomposeMatrix(targetM);
        const Decomposed2D boneW = DecomposeMatrix(worlds[bIt->second]);

        // Spine world-space offsetTranslation is rotated/scaled by target's 2x2 basis.
        const double ox = static_cast<double>(constraint.offsetTranslation.x);
        const double oy = static_cast<double>(constraint.offsetTranslation.y);
        const double worldOffX = ox * targetM[0][0] + oy * targetM[1][0];
        const double worldOffY = ox * targetM[0][1] + oy * targetM[1][1];

        Decomposed2D outW = boneW;
        if (constraint.relative)
        {
            outW.rotation = boneW.rotation + (targetW.rotation + constraint.offsetRotationRadians) * mixRotate;
            outW.tx = boneW.tx + (targetW.tx + worldOffX) * mixX;
            outW.ty = boneW.ty + (targetW.ty + worldOffY) * mixY;
            outW.scaleX = boneW.scaleX * (1.0 + (targetW.scaleX - 1.0 + constraint.offsetScale.x) * mixScaleX);
            outW.scaleY = boneW.scaleY * (1.0 + (targetW.scaleY - 1.0 + constraint.offsetScale.y) * mixScaleY);
            outW.shearY = boneW.shearY + (targetW.shearY + constraint.offsetShearYRadians) * mixShearY;
        }
        else
        {
            outW.rotation = boneW.rotation +
                            WrapAngle(targetW.rotation + constraint.offsetRotationRadians - boneW.rotation) * mixRotate;
            outW.tx = boneW.tx + (targetW.tx + worldOffX - boneW.tx) * mixX;
            outW.ty = boneW.ty + (targetW.ty + worldOffY - boneW.ty) * mixY;
            outW.scaleX = boneW.scaleX + (targetW.scaleX + constraint.offsetScale.x - boneW.scaleX) * mixScaleX;
            outW.scaleY = boneW.scaleY + (targetW.scaleY + constraint.offsetScale.y - boneW.scaleY) * mixScaleY;
            outW.shearY = boneW.shearY + (targetW.shearY + constraint.offsetShearYRadians - boneW.shearY) * mixShearY;
        }

        const Transform2D worldT{
            {static_cast<float>(outW.tx), static_cast<float>(outW.ty)},
            static_cast<float>(outW.rotation),
            {static_cast<float>(outW.scaleX), static_cast<float>(outW.scaleY)},
            {0.0f, static_cast<float>(outW.shearY)},
        };
        WriteWorldToLocal(doc, bIt->second, boneIndices, worlds, detail::MakeLocalMatrix(worldT), pose);
    }
}

void ApplyPathConstraint(
    const RigDocument& doc,
    const PathConstraint& constraint,
    const std::unordered_map<BoneId, std::size_t>& boneIndices,
    std::vector<Transform2D>& pose)
{
    if (!constraint.enabled || constraint.boneIds.empty() || constraint.targetSlotId == kNoSlot)
    {
        return;
    }
    const Slot* targetSlot = FindSlot(doc, constraint.targetSlotId);
    if (targetSlot == nullptr || targetSlot->attachmentName.empty())
    {
        return;
    }
    const ResolvedAttachment resolved = ResolveSlotAttachment(doc, targetSlot->id, targetSlot->attachmentName);
    if (resolved.attachment == nullptr || resolved.attachment->type != AttachmentType::Path ||
        resolved.attachment->vertices.size() < 2)
    {
        return;
    }

    thread_local std::vector<glm::dmat3> worlds;
    if (!SolveBoneWorldTransformsFast(doc.bones, pose, boneIndices, worlds))
    {
        return;
    }
    const auto skinPaletteOpt = BuildSkinningPalette(doc.bones, pose);

    glm::dmat3 slotBoneWorld(1.0);
    if (targetSlot->boneId != kNoBone)
    {
        const auto sbIt = boneIndices.find(targetSlot->boneId);
        if (sbIt != boneIndices.end() && sbIt->second < worlds.size())
        {
            slotBoneWorld = worlds[sbIt->second];
        }
    }

    // Evaluate path vertices into world space.
    const std::vector<Vec2> pathVerts = EvaluateClippingPolygon(
        *resolved.attachment, slotBoneWorld, skinPaletteOpt.has_value() ? &*skinPaletteOpt : nullptr);
    const SampledPolyline poly = BuildPathPolyline(pathVerts, resolved.attachment->pathClosed);
    if (poly.totalLength <= 1e-6)
    {
        return;
    }

    // Gather valid bone indices and their world lengths.
    std::vector<std::size_t> chain;
    std::vector<double> boneLengths;
    chain.reserve(constraint.boneIds.size());
    boneLengths.reserve(constraint.boneIds.size());
    double sumLengths = 0.0;
    for (const BoneId bid : constraint.boneIds)
    {
        const auto it = boneIndices.find(bid);
        if (it == boneIndices.end() || it->second >= pose.size())
        {
            continue;
        }
        chain.push_back(it->second);
        const Decomposed2D bw = DecomposeMatrix(worlds[it->second]);
        const double len = std::max(0.0, static_cast<double>(doc.bones[it->second].length) * std::fabs(bw.scaleX));
        boneLengths.push_back(len);
        sumLengths += len;
    }
    if (chain.empty())
    {
        return;
    }

    const double baseDist =
        (constraint.positionMode == PathPositionMode::Percent)
            ? static_cast<double>(constraint.position) * poly.totalLength
            : static_cast<double>(constraint.position);

    const float mixX = std::clamp(constraint.mixX, 0.0f, 1.0f);
    const float mixY = std::clamp(constraint.mixY, 0.0f, 1.0f);
    const float mixRotate = std::clamp(constraint.mixRotate, 0.0f, 1.0f);

    // Pass 1: compute every constrained bone's desired world matrix along the path
    // without mutating `pose` yet (handles reverse-order or out-of-hierarchy chains like mix-and-match!).
    std::vector<glm::dmat3> targetWorlds = worlds;
    std::vector<bool> constrained(doc.bones.size(), false);

    double cursorDist = baseDist;
    for (std::size_t i = 0; i < chain.size(); ++i)
    {
        const std::size_t bIdx = chain[i];
        const Decomposed2D boneW = DecomposeMatrix(worlds[bIdx]);

        const PathSample s0 = poly.SampleAtDistance(cursorDist);
        double advance = 0.0;
        switch (constraint.spacingMode)
        {
            case PathSpacingMode::Length:
                advance = boneLengths[i] + static_cast<double>(constraint.spacing);
                break;
            case PathSpacingMode::Fixed:
                advance = static_cast<double>(constraint.spacing);
                break;
            case PathSpacingMode::Percent:
                advance = static_cast<double>(constraint.spacing) * poly.totalLength;
                break;
            case PathSpacingMode::Proportional:
                advance = (sumLengths > 1e-6) ? (boneLengths[i] / sumLengths) * poly.totalLength : 0.0;
                break;
        }

        double targetAngle = s0.angle + static_cast<double>(constraint.offsetRotationRadians);
        double targetScaleX = boneW.scaleX;
        if (constraint.rotateMode == PathRotateMode::Chain || constraint.rotateMode == PathRotateMode::ChainScale)
        {
            const PathSample s1 = poly.SampleAtDistance(cursorDist + std::max(1e-4, advance));
            const double dx = static_cast<double>(s1.pos.x - s0.pos.x);
            const double dy = static_cast<double>(s1.pos.y - s0.pos.y);
            const double chord = std::hypot(dx, dy);
            if (chord > 1e-6)
            {
                targetAngle = std::atan2(dy, dx) + static_cast<double>(constraint.offsetRotationRadians);
                if (constraint.rotateMode == PathRotateMode::ChainScale && doc.bones[bIdx].length > 1e-4f)
                {
                    targetScaleX = chord / static_cast<double>(doc.bones[bIdx].length);
                }
            }
        }

        Decomposed2D outW = boneW;
        outW.tx = boneW.tx + (static_cast<double>(s0.pos.x) - boneW.tx) * mixX;
        outW.ty = boneW.ty + (static_cast<double>(s0.pos.y) - boneW.ty) * mixY;
        outW.rotation = boneW.rotation + WrapAngle(targetAngle - boneW.rotation) * mixRotate;
        outW.scaleX = boneW.scaleX + (targetScaleX - boneW.scaleX) * mixRotate;

        const Transform2D worldT{
            {static_cast<float>(outW.tx), static_cast<float>(outW.ty)},
            static_cast<float>(outW.rotation),
            {static_cast<float>(outW.scaleX), static_cast<float>(outW.scaleY)},
            {0.0f, static_cast<float>(outW.shearY)},
        };
        targetWorlds[bIdx] = detail::MakeLocalMatrix(worldT);
        constrained[bIdx] = true;
        cursorDist += advance;
    }

    // Pass 2: write back to local `pose` using `targetWorlds` (so parent-child order inside `chain` never corrupts children!).
    for (std::size_t bIdx = 0; bIdx < doc.bones.size(); ++bIdx)
    {
        if (constrained[bIdx])
        {
            WriteWorldToLocal(doc, bIdx, boneIndices, targetWorlds, targetWorlds[bIdx], pose);
        }
    }
}

std::vector<Vec2> EvaluateDeformOffsets(
    const RigDocument& doc,
    const std::string& skinName,
    SlotId slotId,
    const std::string& attachmentName,
    std::size_t vertexCount,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback)
{
    if (vertexCount == 0 || !activeClipIndex.has_value() || *activeClipIndex >= doc.animations.size())
    {
        return {};
    }
    const AnimationClip& clip = doc.animations[*activeClipIndex];
    const DeformAnimationTrack* matched = nullptr;
    for (const DeformAnimationTrack& track : clip.deformTracks)
    {
        if (track.slotId == slotId && track.attachmentName == attachmentName &&
            (track.skinName == skinName || track.skinName.empty() || skinName.empty()))
        {
            matched = &track;
            if (track.skinName == skinName)
            {
                break;
            }
        }
    }
    if (matched == nullptr || matched->keys.empty())
    {
        return {};
    }

    const double t = WrapAnimTime(timeSeconds, clip.durationSeconds, playback);
    const auto& keys = matched->keys;
    std::vector<Vec2> out(vertexCount, Vec2{0.0f, 0.0f});

    auto copyClamped = [&](const DeformKeyframe& kf) {
        const std::size_t count = std::min(vertexCount, kf.offsets.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            out[i] = kf.offsets[i];
        }
    };

    if (t <= keys.front().timeSeconds)
    {
        copyClamped(keys.front());
        return out;
    }
    if (t >= keys.back().timeSeconds)
    {
        copyClamped(keys.back());
        return out;
    }

    for (std::size_t i = 0; i + 1 < keys.size(); ++i)
    {
        const DeformKeyframe& k0 = keys[i];
        const DeformKeyframe& k1 = keys[i + 1];
        if (t >= k0.timeSeconds && t <= k1.timeSeconds)
        {
            const double span = k1.timeSeconds - k0.timeSeconds;
            const double u = (span > 1e-9) ? (t - k0.timeSeconds) / span : 0.0;
            const float alpha = EvaluateCurveProgress(k0.outgoing, u);
            for (std::size_t vi = 0; vi < vertexCount; ++vi)
            {
                const Vec2 v0 = (vi < k0.offsets.size()) ? k0.offsets[vi] : Vec2{};
                const Vec2 v1 = (vi < k1.offsets.size()) ? k1.offsets[vi] : Vec2{};
                out[vi] = {v0.x + (v1.x - v0.x) * alpha, v0.y + (v1.y - v0.y) * alpha};
            }
            return out;
        }
    }
    return out;
}

std::vector<Vec2> EvaluateClippingPolygon(
    const Attachment& attachment,
    const glm::dmat3& boneWorld,
    const SkinningPalette* skinPalette) noexcept
{
    std::vector<Vec2> out;
    out.reserve(attachment.vertices.size());
    for (const Vertex& v : attachment.vertices)
    {
        bool hasWeights = false;
        for (const VertexWeight& w : v.weights)
        {
            if (w.boneId != kNoBone && w.weight > 0.0f)
            {
                hasWeights = true;
                break;
            }
        }
        if (hasWeights && skinPalette != nullptr)
        {
            // Weighted vertex (document space deformed by skinning palette).
            Mesh tmp;
            tmp.vertices = {v};
            const auto skinned = SkinMesh(tmp, *skinPalette);
            out.push_back(skinned.empty() ? v.position : skinned.front());
        }
        else
        {
            const glm::dvec3 p = boneWorld * glm::dvec3(v.position.x, v.position.y, 1.0);
            out.push_back({static_cast<float>(p.x), static_cast<float>(p.y)});
        }
    }
    return out;
}

std::vector<EventKeyframe> CollectTriggeredEvents(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double prevTimeSeconds,
    double currentTimeSeconds,
    AnimationPlayback playback)
{
    std::vector<EventKeyframe> fired;
    if (!activeClipIndex.has_value() || *activeClipIndex >= doc.animations.size())
    {
        return fired;
    }
    const AnimationClip& clip = doc.animations[*activeClipIndex];
    if (clip.eventKeys.empty() || clip.durationSeconds <= 0.0)
    {
        return fired;
    }

    const double prevT = WrapAnimTime(prevTimeSeconds, clip.durationSeconds, playback);
    const double curT = WrapAnimTime(currentTimeSeconds, clip.durationSeconds, playback);
    const bool wrapped = (playback == AnimationPlayback::Loop && curT < prevT);

    for (const EventKeyframe& ev : clip.eventKeys)
    {
        const double et = ev.timeSeconds;
        if (!wrapped)
        {
            if (et > prevT && et <= curT)
            {
                fired.push_back(ev);
            }
        }
        else
        {
            if (et > prevT || et <= curT)
            {
                fired.push_back(ev);
            }
        }
    }
    return fired;
}
} // namespace aerig
