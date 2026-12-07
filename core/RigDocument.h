#pragma once

#include "BoneId.h"
#include "RigAnimation.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace aerig
{
// Version of the core model. AE Sequence Data has its own format version.
inline constexpr std::uint32_t kDocumentVersion = 18;

using LayerId = std::uint32_t;
inline constexpr LayerId kNoLayer = 0;

struct ColorRgba
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
    bool operator==(const ColorRgba&) const = default;
};

struct ColorRgb
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    bool operator==(const ColorRgb&) const = default;
};

inline constexpr ColorRgba kDefaultColor{};

struct Transform2D
{
    Vec2 translation;
    float rotationRadians = 0.0f;
    Vec2 scale{1.0f, 1.0f};
    Vec2 shearRadians;
    bool operator==(const Transform2D&) const = default;
};

enum class BoneTransformMode : std::uint8_t
{
    Normal = 0,
    OnlyTranslation = 1,
    NoRotationOrReflection = 2,
    NoScale = 3,
    NoScaleOrReflection = 4,
};

struct Bone
{
    BoneId id = kNoBone;
    std::string name;
    BoneId parentId = kNoBone;
    Transform2D bindTransform; // Local to the parent, or document space for a root.
    float length = 0.0f;
    BoneTransformMode transformMode = BoneTransformMode::Normal;
    bool operator==(const Bone&) const = default;
};

inline constexpr std::size_t kMaxVertexWeights = 4;

struct VertexWeight
{
    BoneId boneId = kNoBone;
    float weight = 0.0f;
    bool operator==(const VertexWeight&) const = default;
};

struct Vertex
{
    Vec2 position;
    Vec2 uv;
    std::array<VertexWeight, kMaxVertexWeights> weights{};
    bool operator==(const Vertex&) const = default;
};

using PinId = std::uint32_t;
inline constexpr PinId kNoPin = 0;

enum class PinKind
{
    Position = 0, // 普通位置图钉（仅位置）
    Bend = 1,     // 旋缩/高级图钉（位置 + 旋转 + 缩放）
    Starch = 2,   // 固定图钉（区域刚度）
    Rotate = 3,   // 旋转图钉（仅旋转，锚定位置）
    Scale = 4,    // 缩放图钉（仅缩放，锚定位置）
};

struct PinSwayParams
{
    bool enabled = false;
    float frequencyHz = 1.0f;
    float amplitudePx = 14.0f;
    float angleRadians = 0.0f;
    float phaseRadians = 0.0f;
    float noiseStrength = 0.15f;
    bool alignToClipLoop = true;
    bool operator==(const PinSwayParams&) const = default;
};

struct PinPhysicsParams
{
    bool enabled = false;
    float inertia = 0.75f;
    float strength = 120.0f;
    float damping = 7.0f;
    float mass = 1.0f;
    float wind = 0.0f;
    float gravity = 0.0f;
    float speedLimit = 1800.0f;
    float mix = 1.0f;
    bool operator==(const PinPhysicsParams&) const = default;
};

struct Pin
{
    PinId id = kNoPin;
    std::string name;
    PinKind kind = PinKind::Position;
    Vec2 position; // Position in the undeformed mesh.
    Vec2 targetPosition;
    float rotationRadians = 0.0f;
    float scale = 1.0f;
    float stiffness = 1.0f;
    float radius = 60.0f;
    BoneId boneId = kNoBone;
    bool enabled = true;
    PinSwayParams sway;
    PinPhysicsParams physics;
    bool operator==(const Pin&) const = default;
};

enum class DeformationMode
{
    BonesOnly = 0,
    PinsOnly = 1,
    BonesThenPins = 2,
};

struct Mesh
{
    std::string name;
    LayerId layerId = kNoLayer; // Bound ImageLayer texture (kNoLayer if unbound).
    DeformationMode deformationMode = DeformationMode::BonesOnly;
    // Spine 风格外轮廓顶点数：vertices[0 .. hullVertexCount-1] 按顺/逆时针构成闭合外轮廓，
    // 其余顶点为内部顶点。CDT 剖分时始终保留外轮廓边并剔除轮廓外三角形，不破坏凹形剪影。
    std::uint32_t hullVertexCount = 0;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> triangleIndices; // Groups of three indices into vertices.
    std::vector<Pin> pins;
    std::vector<float> vertexStiffness;
    std::vector<float> vertexOverlapDepth;
    bool operator==(const Mesh&) const = default;
};

enum class TrackMatteMode : std::uint8_t
{
    None = 0,
    Alpha = 1,
    AlphaInverted = 2,
    Luma = 3,
    LumaInverted = 4,
};

struct ImageLayer
{
    LayerId id = kNoLayer;
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Vec2 position; // Top-left position in canvas pixels (matches AE & PSD coordinates).
    Vec2 scale{1.0f, 1.0f};
    float rotationRadians = 0.0f; // Clockwise rotation around layer center in canvas space.
    float opacity = 1.0f; // 0..1
    bool visible = true;
    bool solo = false;
    // AE 2024+ style Track Matte: any other layer can act as this layer's alpha/luma matte.
    LayerId matteLayerId = kNoLayer;
    TrackMatteMode matteMode = TrackMatteMode::None;
    // AE Mesh Warp style bicubic Bezier distortion grid.
    MeshWarpGrid meshWarp;
    // Straight-alpha RGBA8 pixels (width * height * 4 bytes, top-to-bottom).
    std::vector<std::uint8_t> rgbaPixels;
};

struct IkConstraint
{
    std::uint32_t id = 0;
    std::string name;
    std::vector<BoneId> boneIds; // Ordered root -> tip (e.g. upper_arm, forearm).
    Vec2 targetPosition;         // Target position in canvas / document space.
    bool bendPositive = true;    // Spine "Positive" bend direction.
    float mix = 1.0f;            // [0, 1] blend weight between FK and IK.
    bool enabled = true;
    BoneId targetBoneId = kNoBone; // Optional Spine target bone; when set, live world pos overrides targetPosition.
    bool compress = false;
    bool stretch = false;
    bool uniform = false;
    bool operator==(const IkConstraint&) const = default;
};

struct BonePose
{
    BoneId boneId = kNoBone;
    Transform2D localTransform;
};

enum class SwayMotion
{
    Angular = 0,
    JointOrbit = 1,
};

struct SwayConstraint
{
    std::uint32_t id = 0;
    std::string name;
    std::vector<BoneId> boneIds; // Ordered in the direction of the wave along a continuous chain.
    float frequencyHz = 1.0f;
    float amplitudeRadians = 0.35f; // Curvature strength in angular mode.
    float rootAmplitudeRatio = 0.2f; // [0, 1], relative to the tip.
    float falloffExponent = 1.0f; // Positive. 1 makes the amplitude ramp linear.
    float phaseLagRadians = 0.6f; // Additional phase difference from first bone to last.
    float noiseStrength = 0.15f; // [0, 1], relative to the sine amplitude.
    std::uint32_t noiseSeed = 0;
    float windAngleRadians = 0.0f; // Signed local angular bias, weighted along the chain.
    bool fixRoot = true; // Anchor the first orbit point or preserve its local angle in angular mode.
    bool fixTip = false; // Anchor the last orbit point or preserve its local angle in angular mode.
    bool alignToClipLoop = true; // Fit whole wave cycles in a positive-duration clip.
    float mix = 1.0f; // [0, 1]
    bool enabled = true;
    float delaySecondsPerBone = 0.14f;
    float startPhaseRadians = 0.0f;
    SwayMotion motion = SwayMotion::JointOrbit;
    float distanceRatio = 0.16f; // Tip orbit radius relative to the chain's bind length.
    float roundness = 0.34f; // Longitudinal radius relative to the transverse radius.
    bool operator==(const SwayConstraint&) const = default;
};

struct PhysicsGlobalSettings
{
    float inertia = 0.75f;
    float strength = 120.0f;
    float damping = 8.0f;
    float mass = 1.0f;
    float wind = 0.0f;
    float gravity = 0.0f;
    float mix = 1.0f;
    bool operator==(const PhysicsGlobalSettings&) const = default;
};

struct PhysicsConstraint
{
    BoneId boneId = kNoBone;
    bool enabled = true;
    bool translateX = false;
    bool translateY = false;
    bool rotate = true;
    bool scaleX = false;
    bool shearX = false;
    float inertia = 0.75f;        // Fraction of driver motion initially resisted.
    float strength = 120.0f;     // Spring force per canvas pixel of offset.
    float damping = 8.0f;        // Velocity damping per second.
    float mass = 1.0f;
    float wind = 0.0f;           // World X force.
    float gravity = 0.0f;        // World Y force (positive down).
    float speedLimit = 1800.0f;  // Maximum driver movement in canvas pixels per second.
    float angleLimitRadians = 0.7f;
    float mix = 1.0f;
    bool useGlobalInertia = false;
    bool useGlobalStrength = false;
    bool useGlobalDamping = false;
    bool useGlobalMass = false;
    bool useGlobalWind = false;
    bool useGlobalGravity = false;
    bool useGlobalMix = false;
    bool operator==(const PhysicsConstraint&) const = default;
};

enum class ConstraintKind
{
    Ik = 0,
    Physics = 1,
    Transform = 2,
    Path = 3,
};

struct TransformConstraint
{
    std::uint32_t id = 0;
    std::string name;
    std::vector<BoneId> boneIds;
    BoneId targetBoneId = kNoBone;
    float offsetRotationRadians = 0.0f;
    Vec2 offsetTranslation;
    Vec2 offsetScale;
    float offsetShearYRadians = 0.0f;
    float mixRotate = 1.0f;
    float mixX = 1.0f;
    float mixY = 1.0f;
    float mixScaleX = 1.0f;
    float mixScaleY = 1.0f;
    float mixShearY = 1.0f;
    bool local = false;
    bool relative = false;
    bool enabled = true;
    bool operator==(const TransformConstraint&) const = default;
};

enum class PathPositionMode : std::uint8_t
{
    Fixed = 0,
    Percent = 1,
};

enum class PathSpacingMode : std::uint8_t
{
    Length = 0,
    Fixed = 1,
    Percent = 2,
    Proportional = 3,
};

enum class PathRotateMode : std::uint8_t
{
    Tangent = 0,
    Chain = 1,
    ChainScale = 2,
};

struct PathConstraint
{
    std::uint32_t id = 0;
    std::string name;
    std::vector<BoneId> boneIds;
    SlotId targetSlotId = kNoSlot;
    PathPositionMode positionMode = PathPositionMode::Percent;
    PathSpacingMode spacingMode = PathSpacingMode::Length;
    PathRotateMode rotateMode = PathRotateMode::Tangent;
    float offsetRotationRadians = 0.0f;
    float position = 0.0f;
    float spacing = 0.0f;
    float mixRotate = 1.0f;
    float mixX = 1.0f;
    float mixY = 1.0f;
    bool enabled = true;
    bool operator==(const PathConstraint&) const = default;
};

struct EventData
{
    std::string name;
    std::int32_t intValue = 0;
    float floatValue = 0.0f;
    std::string stringValue;
    std::string audioPath;
    float volume = 1.0f;
    float balance = 0.0f;
    bool operator==(const EventData&) const = default;
};

struct ConstraintOrderItem
{
    ConstraintKind kind = ConstraintKind::Ik;
    std::uint32_t targetId = 0; // IkConstraint::id or PhysicsConstraint::boneId.
    bool operator==(const ConstraintOrderItem&) const = default;
};

struct PhysicsOffset
{
    Vec2 translation;
    float rotationRadians = 0.0f;
    float scaleX = 0.0f; // Fraction relative to the animated X scale.
    float shearXRadians = 0.0f;
    bool operator==(const PhysicsOffset&) const = default;
};

struct PhysicsCacheTrack
{
    BoneId boneId = kNoBone;
    std::vector<PhysicsOffset> samples; // Includes both endpoints of the clip.
    bool operator==(const PhysicsCacheTrack&) const = default;
};

struct PhysicsClipCache
{
    std::uint32_t clipIndex = 0;
    double durationSeconds = 0.0;
    bool looping = false;
    std::vector<PhysicsCacheTrack> tracks;
    bool operator==(const PhysicsClipCache&) const = default;
};

struct PinPhysicsCacheTrack
{
    std::uint32_t meshIndex = 0;
    PinId pinId = kNoPin;
    std::vector<Vec2> offsets;
    bool operator==(const PinPhysicsCacheTrack&) const = default;
};

struct PinPhysicsClipCache
{
    std::uint32_t clipIndex = 0;
    double durationSeconds = 0.0;
    bool looping = false;
    std::vector<PinPhysicsCacheTrack> tracks;
    bool operator==(const PinPhysicsClipCache&) const = default;
};

enum class WorkspaceMode : std::uint8_t
{
    Unselected = 0,
    FullRig = 1,
    PinOnly = 2,
};

enum class BlendMode : std::uint8_t
{
    Normal = 0,
    Additive = 1,
    Multiply = 2,
    Screen = 3,
};

struct Slot
{
    SlotId id = kNoSlot;
    std::string name;
    BoneId boneId = kNoBone;
    ColorRgba color{1.0f, 1.0f, 1.0f, 1.0f};
    ColorRgb darkColor{0.0f, 0.0f, 0.0f};
    bool hasDarkColor = false;
    BlendMode blendMode = BlendMode::Normal;
    std::string attachmentName; // Active setup attachment name (empty = none)
    bool visible = true;
    bool operator==(const Slot&) const = default;
};

enum class AttachmentType : std::uint8_t
{
    Region = 0,
    Mesh = 1,
    LinkedMesh = 2,
    Clipping = 3,
    Path = 4,
    Point = 5,
    BoundingBox = 6,
};

struct Attachment
{
    std::string name;
    AttachmentType type = AttachmentType::Region;
    // Shared texture / visual properties (Region, Mesh, LinkedMesh)
    LayerId layerId = kNoLayer; // Reference to ImageLayer texture in RigDocument::layers
    std::string path;           // Optional image/atlas region name
    ColorRgba color{1.0f, 1.0f, 1.0f, 1.0f};
    // Region / Point local transform (in slot bone local space, or canvas space if boneId == kNoBone)
    Vec2 position;
    float rotationRadians = 0.0f;
    Vec2 scale{1.0f, 1.0f};
    float width = 0.0f;
    float height = 0.0f;
    // Mesh / Clipping / Path / BoundingBox geometry
    std::uint32_t hullVertexCount = 0;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> triangleIndices;
    std::vector<std::uint32_t> edges; // Pairs of vertex indices (Spine mesh edges)
    // LinkedMesh reference
    std::string parentSkinName;
    std::string parentAttachmentName;
    bool inheritTimelines = true;
    // Clipping attachment
    SlotId clipEndSlotId = kNoSlot;
    // Path attachment
    bool pathClosed = false;
    bool pathConstantSpeed = true;
    std::vector<float> pathLengths;
    bool operator==(const Attachment&) const = default;
};

struct SkinEntry
{
    SlotId slotId = kNoSlot;
    std::string attachmentName; // Placeholder / key name on the slot
    Attachment attachment;
    bool operator==(const SkinEntry&) const = default;
};

struct Skin
{
    std::string name; // "default" for the base skin
    std::vector<SkinEntry> entries;
    std::vector<BoneId> boneIds;
    std::vector<std::uint32_t> ikConstraintIds;
    std::vector<BoneId> physicsConstraintBoneIds;
    bool operator==(const Skin&) const = default;
};

struct RigDocument
{
    std::uint32_t version = kDocumentVersion;
    ColorRgba color = kDefaultColor;
    std::vector<Bone> bones;
    std::vector<Mesh> meshes;
    std::vector<AnimationClip> animations;
    // Painter's order: layers[0] is bottom-most, layers.back() is top-most.
    std::vector<ImageLayer> layers;
    std::vector<IkConstraint> ikConstraints;
    // Current working pose overrides (used in Animate mode and AE rendering).
    std::vector<BonePose> currentPose;
    // Active animation playback settings (synced with AE timeline).
    std::uint32_t activeAnimationIndex = 0;
    bool loopAnimation = true;
    std::vector<SwayConstraint> swayConstraints;
    std::vector<PhysicsConstraint> physicsConstraints;
    // Preview copies, undo snapshots and AE renders share read-only frames.
    std::vector<std::shared_ptr<const PhysicsClipCache>> physicsCaches;
    PhysicsGlobalSettings physicsGlobals;
    std::vector<ConstraintOrderItem> constraintOrder;
    std::vector<std::shared_ptr<const PinPhysicsClipCache>> pinPhysicsCaches;
    WorkspaceMode workspaceMode = WorkspaceMode::Unselected;
    // Spine-compatible Slot / Skin / Attachment model (ARIG v23+).
    // Setup draw order: slots[0] is bottom-most, slots.back() is top-most.
    std::vector<Slot> slots;
    std::vector<Skin> skins;
    // Active skin names (layered in order on top of "default" skin; supports multi-skin mix & match).
    std::vector<std::string> activeSkinNames;
    // Spine 4.2 constraints & events (ARIG v24+).
    std::vector<TransformConstraint> transformConstraints;
    std::vector<PathConstraint> pathConstraints;
    std::vector<EventData> events;
};

[[nodiscard]] inline bool HasAnySoloLayer(const RigDocument& document) noexcept
{
    for (const ImageLayer& layer : document.layers)
    {
        if (layer.solo)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool IsLayerEffectivelyVisible(const RigDocument& document, const ImageLayer& layer) noexcept
{
    if (!layer.visible)
    {
        return false;
    }
    if (HasAnySoloLayer(document))
    {
        return layer.solo;
    }
    return true;
}
} // namespace aerig
