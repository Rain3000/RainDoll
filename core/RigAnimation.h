#pragma once

#include "BoneId.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aerig
{
enum class AnimationInterpolation
{
    Hold = 0,
    Linear = 1,
    CubicBezier = 2,
};

struct AnimationCurve
{
    AnimationInterpolation interpolation = AnimationInterpolation::Linear;
    // Control points between normalized endpoints (0, 0) and (1, 1).
    float x1 = 1.0f / 3.0f;
    float y1 = 1.0f / 3.0f;
    float x2 = 2.0f / 3.0f;
    float y2 = 2.0f / 3.0f;
    bool operator==(const AnimationCurve&) const = default;
};

struct AnimationKeyframe
{
    double timeSeconds = 0.0;
    float value = 0.0f;
    AnimationCurve outgoing;
    bool operator==(const AnimationKeyframe&) const = default;
};

using AnimationChannel = std::vector<AnimationKeyframe>;

struct AnimatedVec2
{
    AnimationChannel x;
    AnimationChannel y;
    bool operator==(const AnimatedVec2&) const = default;
};

struct BoneAnimationTrack
{
    BoneId boneId = kNoBone;
    // Key values are absolute local properties. Angles may extend beyond a turn.
    AnimatedVec2 translation;
    AnimationChannel rotationRadians;
    AnimatedVec2 scale;
    AnimatedVec2 shearRadians;
    bool operator==(const BoneAnimationTrack&) const = default;
};

enum class PhysicsParamChannel
{
    Inertia = 0,
    Strength = 1,
    Damping = 2,
    Mass = 3,
    Wind = 4,
    Gravity = 5,
    Mix = 6,
};

struct PhysicsAnimationTrack
{
    BoneId boneId = kNoBone; // kNoBone = global physics parameters.
    AnimationChannel inertia;
    AnimationChannel strength;
    AnimationChannel damping;
    AnimationChannel mass;
    AnimationChannel wind;
    AnimationChannel gravity;
    AnimationChannel mix;
    std::vector<double> resetTimesSeconds;
    bool operator==(const PhysicsAnimationTrack&) const = default;
};

struct Vec2
{
    float x = 0.0f;
    float y = 0.0f;
    bool operator==(const Vec2&) const = default;
};

struct MeshWarpPoint
{
    Vec2 position;     // Normalized [0..1] in layer local UV space
    Vec2 tangentRight; // Offset from position to +u cubic Bezier handle
    Vec2 tangentLeft;  // Offset from position to -u cubic Bezier handle
    Vec2 tangentDown;  // Offset from position to +v cubic Bezier handle
    Vec2 tangentUp;    // Offset from position to -v cubic Bezier handle
    bool operator==(const MeshWarpPoint&) const = default;
};

struct MeshWarpGrid
{
    bool enabled = false;
    std::uint32_t rows = 3;
    std::uint32_t columns = 3;
    std::uint32_t quality = 8; // Subdivisions per patch (4..16)
    std::vector<MeshWarpPoint> points;
    bool operator==(const MeshWarpGrid&) const = default;
};

struct MeshWarpKeyframe
{
    double timeSeconds = 0.0;
    std::vector<MeshWarpPoint> points;
    AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier;
    bool operator==(const MeshWarpKeyframe&) const = default;
};

using SlotId = std::uint32_t;
inline constexpr SlotId kNoSlot = 0;

struct SlotAttachmentKeyframe
{
    double timeSeconds = 0.0;
    std::string attachmentName; // Empty = hide slot attachment
    bool operator==(const SlotAttachmentKeyframe&) const = default;
};

struct AnimatedColorRgba
{
    AnimationChannel r;
    AnimationChannel g;
    AnimationChannel b;
    AnimationChannel a;
    bool operator==(const AnimatedColorRgba&) const = default;
};

struct AnimatedColorRgb
{
    AnimationChannel r;
    AnimationChannel g;
    AnimationChannel b;
    bool operator==(const AnimatedColorRgb&) const = default;
};

struct SlotAnimationTrack
{
    SlotId slotId = kNoSlot;
    std::vector<SlotAttachmentKeyframe> attachmentKeys;
    AnimatedColorRgba color;
    AnimatedColorRgb darkColor;
    bool operator==(const SlotAnimationTrack&) const = default;
};

struct DrawOrderOffset
{
    SlotId slotId = kNoSlot;
    std::int32_t offset = 0; // Positive = move forward (closer to top), negative = move backward
    bool operator==(const DrawOrderOffset&) const = default;
};

struct DrawOrderKeyframe
{
    double timeSeconds = 0.0;
    std::vector<DrawOrderOffset> offsets; // Empty = restore setup draw order
    bool operator==(const DrawOrderKeyframe&) const = default;
};

struct DeformKeyframe
{
    double timeSeconds = 0.0;
    std::vector<Vec2> offsets; // Per-vertex displacement offsets
    AnimationCurve outgoing;
    bool operator==(const DeformKeyframe&) const = default;
};

struct DeformAnimationTrack
{
    std::string skinName;
    SlotId slotId = kNoSlot;
    std::string attachmentName;
    std::vector<DeformKeyframe> keys;
    bool operator==(const DeformAnimationTrack&) const = default;
};

struct EventKeyframe
{
    double timeSeconds = 0.0;
    std::string eventName;
    std::int32_t intValue = 0;
    float floatValue = 0.0f;
    std::string stringValue;
    float volume = 1.0f;
    float balance = 0.0f;
    bool operator==(const EventKeyframe&) const = default;
};

struct AnimationClip
{
    std::string name;
    double durationSeconds = 0.0;
    std::vector<BoneAnimationTrack> boneTracks;
    std::vector<PhysicsAnimationTrack> physicsTracks;
    struct PinAnimationTrack
    {
        std::uint32_t meshIndex = 0;
        std::uint32_t pinId = 0;
        AnimatedVec2 targetPosition;
        AnimationChannel rotationRadians;
        AnimationChannel scale;
        bool operator==(const PinAnimationTrack&) const = default;
    };
    std::vector<PinAnimationTrack> pinTracks;
    struct LayerAnimationTrack
    {
        std::uint32_t layerId = 0;
        AnimatedVec2 position;
        AnimationChannel rotationRadians;
        AnimatedVec2 scale;
        std::vector<MeshWarpKeyframe> meshWarpKeys;
        bool operator==(const LayerAnimationTrack&) const = default;
    };
    std::vector<LayerAnimationTrack> layerTracks;
    std::vector<SlotAnimationTrack> slotTracks;
    std::vector<DrawOrderKeyframe> drawOrderKeys;
    std::vector<DeformAnimationTrack> deformTracks;
    std::vector<EventKeyframe> eventKeys;
    bool operator==(const AnimationClip&) const = default;
};

using PinAnimationTrack = AnimationClip::PinAnimationTrack;
using LayerAnimationTrack = AnimationClip::LayerAnimationTrack;

enum class PinChannelKind
{
    TargetX = 0,
    TargetY = 1,
    Rotation = 2,
    Scale = 3,
};

enum class LayerChannelKind
{
    PositionX = 0,
    PositionY = 1,
    Rotation = 2,
    ScaleX = 3,
    ScaleY = 4,
};

enum class SlotColorChannel
{
    R = 0,
    G = 1,
    B = 2,
    A = 3,
    DarkR = 4,
    DarkG = 5,
    DarkB = 6,
};
} // namespace aerig
