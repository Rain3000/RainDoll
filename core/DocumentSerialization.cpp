#include "DocumentSerialization.h"

#include "DocumentBinary.h"

#include <algorithm>
#include <utility>

namespace aerig
{
namespace
{
constexpr std::uint32_t kMagic = 0x47495241; // ARIG in little-endian byte order.
constexpr std::size_t kLegacyColorRecordSize = 24;

// Minimum encoded sizes include prefixes for any variable-length fields.
constexpr std::size_t kIndexSize = 4;
constexpr std::size_t kBoneMinimumSize = 44;
constexpr std::size_t kVertexSize = 48;
constexpr std::size_t kPinSize = 12;
constexpr std::size_t kPinMinimumSizeV15 = 52;
constexpr std::size_t kPinMinimumSizeV17 = 116;
constexpr std::size_t kPinTrackMinimumSizeV16 = 24;
constexpr std::size_t kLayerTrackMinimumSizeV18 = 24;
constexpr std::size_t kPinPhysicsTrackMinimumSize = 12;
constexpr std::size_t kPinPhysicsCacheMinimumSize = 20;
constexpr std::size_t kMeshMinimumSizeV1 = 20;
constexpr std::size_t kMeshMinimumSizeV3 = 24;
constexpr std::size_t kMeshMinimumSizeV4 = 28;
constexpr std::size_t kMeshMinimumSizeV15 = 36;
constexpr std::size_t kKeyframeSize = 32;
constexpr std::size_t kTrackMinimumSize = 32;
constexpr std::size_t kClipMinimumSize = 16;
constexpr std::size_t kImageLayerMinimumSize = 36;
constexpr std::size_t kImageLayerMinimumSizeV6 = 44;
constexpr std::size_t kImageLayerMinimumSizeV7 = 48;
constexpr std::size_t kImageLayerMinimumSizeV19 = 49;
constexpr std::size_t kImageLayerMinimumSizeV20 = 54;
constexpr std::size_t kMeshWarpPointSize = 40;
constexpr std::size_t kMeshWarpKeyframeMinimumSize = 16;
constexpr std::size_t kImageLayerMinimumSizeV22 = 71;
constexpr std::size_t kLayerTrackMinimumSizeV22 = 28;
constexpr std::size_t kStringMinimumSize = 4;
constexpr std::size_t kSlotMinimumSize = 56;
constexpr std::size_t kAttachmentMinimumSize = 104;
constexpr std::size_t kSkinEntryMinimumSize = 112;
constexpr std::size_t kSkinMinimumSize = 20;
constexpr std::size_t kSlotAttachmentKeyframeMinimumSize = 12;
constexpr std::size_t kSlotTrackMinimumSize = 36;
constexpr std::size_t kDrawOrderOffsetSize = 8;
constexpr std::size_t kDrawOrderKeyframeMinimumSize = 12;
constexpr std::size_t kVec2Size = 8;
constexpr std::size_t kBoneMinimumSizeV24 = 48;
constexpr std::size_t kDeformKeyframeMinimumSize = 32;
constexpr std::size_t kDeformTrackMinimumSize = 16;
constexpr std::size_t kEventKeyframeMinimumSize = 32;
constexpr std::size_t kTransformConstraintMinimumSize = 76;
constexpr std::size_t kPathConstraintMinimumSize = 56;
constexpr std::size_t kEventDataMinimumSize = 28;
constexpr std::size_t kIkConstraintMinimumSize = 26;
constexpr std::size_t kBonePoseMinimumSize = 32;
constexpr std::size_t kSwayConstraintMinimumSizeV9 = 64;
constexpr std::size_t kSwayConstraintMinimumSizeV10 = 72;
constexpr std::size_t kSwayConstraintMinimumSizeV11 = 84;
constexpr std::size_t kPhysicsConstraintSize = 64;
constexpr std::size_t kPhysicsConstraintSizeV14 = 92;
constexpr std::size_t kPhysicsTrackMinimumSizeV14 = 36;
constexpr std::size_t kConstraintOrderItemSize = 8;
constexpr std::size_t kPhysicsSampleSize = 20;
constexpr std::size_t kPhysicsTrackMinimumSize = 8;
constexpr std::size_t kPhysicsCacheMinimumSize = 20;

// A shared field order keeps the reader and writer for this version in sync.
template<class IO, class Color>
bool VisitColor(IO& io, Color& color)
{
    return io.F32(color.r) && io.F32(color.g) && io.F32(color.b) && io.F32(color.a);
}

template<class IO, class Color>
bool VisitColorRgb(IO& io, Color& color)
{
    return io.F32(color.r) && io.F32(color.g) && io.F32(color.b);
}

template<class IO, class Vector>
bool VisitVec2(IO& io, Vector& vector)
{
    return io.F32(vector.x) && io.F32(vector.y);
}

template<class IO, class Transform>
bool VisitTransform(IO& io, Transform& transform)
{
    return VisitVec2(io, transform.translation) && io.F32(transform.rotationRadians) &&
           VisitVec2(io, transform.scale) && VisitVec2(io, transform.shearRadians);
}

template<class IO, class BoneRecord>
bool VisitBone(IO& io, BoneRecord& bone)
{
    return io.U32(bone.id) && io.String(bone.name) && io.U32(bone.parentId) &&
           VisitTransform(io, bone.bindTransform) && io.F32(bone.length);
}

template<class IO, class BoneRecord>
bool VisitBoneV24(IO& io, BoneRecord& bone)
{
    return VisitBone(io, bone) &&
           io.Enum(bone.transformMode, BoneTransformMode::NoScaleOrReflection);
}

template<class IO, class VertexRecord>
bool VisitVertex(IO& io, VertexRecord& vertex)
{
    if (!VisitVec2(io, vertex.position) || !VisitVec2(io, vertex.uv))
    {
        return false;
    }
    for (auto& weight : vertex.weights)
    {
        if (!io.U32(weight.boneId) || !io.F32(weight.weight))
        {
            return false;
        }
    }
    return true;
}

template<class IO, class MeshRecord>
bool VisitMeshV1(IO& io, MeshRecord& mesh)
{
    return io.String(mesh.name) && io.Enum(mesh.deformationMode, DeformationMode::BonesThenPins) &&
           io.List(mesh.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(mesh.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(mesh.pins, kPinSize, [&](auto& pin) {
               if (!VisitVec2(io, pin.position) || !io.U32(pin.boneId))
               {
                   return false;
               }
               pin.targetPosition = pin.position;
               return true;
           });
}

template<class IO, class MeshRecord>
bool VisitMeshV3(IO& io, MeshRecord& mesh)
{
    return io.String(mesh.name) && io.U32(mesh.layerId) &&
           io.Enum(mesh.deformationMode, DeformationMode::BonesThenPins) &&
           io.List(mesh.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(mesh.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(mesh.pins, kPinSize, [&](auto& pin) {
               if (!VisitVec2(io, pin.position) || !io.U32(pin.boneId))
               {
                   return false;
               }
               pin.targetPosition = pin.position;
               return true;
           });
}

template<class IO, class MeshRecord>
bool VisitMeshV4(IO& io, MeshRecord& mesh)
{
    return io.String(mesh.name) && io.U32(mesh.layerId) &&
           io.Enum(mesh.deformationMode, DeformationMode::BonesThenPins) &&
           io.U32(mesh.hullVertexCount) &&
           io.List(mesh.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(mesh.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(mesh.pins, kPinSize, [&](auto& pin) {
               if (!VisitVec2(io, pin.position) || !io.U32(pin.boneId))
               {
                   return false;
               }
               pin.targetPosition = pin.position;
               return true;
           });
}

template<class IO, class Channel>
bool VisitChannel(IO& io, Channel& channel)
{
    return io.List(channel, kKeyframeSize, [&](auto& key) {
        auto& curve = key.outgoing;
        return io.F64(key.timeSeconds) && io.F32(key.value) &&
               io.Enum(curve.interpolation, AnimationInterpolation::CubicBezier) &&
               io.F32(curve.x1) && io.F32(curve.y1) && io.F32(curve.x2) && io.F32(curve.y2);
    });
}

template<class IO, class TrackRecord>
bool VisitTrack(IO& io, TrackRecord& track)
{
    return io.U32(track.boneId) &&
           VisitChannel(io, track.translation.x) && VisitChannel(io, track.translation.y) &&
           VisitChannel(io, track.rotationRadians) &&
           VisitChannel(io, track.scale.x) && VisitChannel(io, track.scale.y) &&
           VisitChannel(io, track.shearRadians.x) && VisitChannel(io, track.shearRadians.y);
}

template<class IO, class ClipRecord>
bool VisitClip(IO& io, ClipRecord& clip)
{
    return io.String(clip.name) && io.F64(clip.durationSeconds) &&
           io.List(clip.boneTracks, kTrackMinimumSize, [&](auto& track) {
               return VisitTrack(io, track);
           });
}

template<class IO, class LayerRecord>
bool VisitImageLayer(IO& io, LayerRecord& layer)
{
    if (!io.U32(layer.id) || !io.String(layer.name) || !io.U32(layer.width) || !io.U32(layer.height) ||
        !VisitVec2(io, layer.position) || !io.F32(layer.opacity) || !io.Bool(layer.visible) ||
        !io.ByteArray(layer.rgbaPixels))
    {
        return false;
    }

    // Validate pixel buffer size matches width * height * 4 without overflow.
    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    return expectedBytes == static_cast<std::uint64_t>(layer.rgbaPixels.size());
}

template<class IO, class LayerRecord>
bool VisitImageLayerV6(IO& io, LayerRecord& layer)
{
    if (!io.U32(layer.id) || !io.String(layer.name) || !io.U32(layer.width) || !io.U32(layer.height) ||
        !VisitVec2(io, layer.position) || !VisitVec2(io, layer.scale) || !io.F32(layer.opacity) ||
        !io.Bool(layer.visible) || !io.ByteArray(layer.rgbaPixels))
    {
        return false;
    }

    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    return expectedBytes == static_cast<std::uint64_t>(layer.rgbaPixels.size());
}

template<class IO, class LayerRecord>
bool VisitImageLayerV7(IO& io, LayerRecord& layer)
{
    if (!io.U32(layer.id) || !io.String(layer.name) || !io.U32(layer.width) || !io.U32(layer.height) ||
        !VisitVec2(io, layer.position) || !VisitVec2(io, layer.scale) || !io.F32(layer.rotationRadians) ||
        !io.F32(layer.opacity) || !io.Bool(layer.visible) || !io.ByteArray(layer.rgbaPixels))
    {
        return false;
    }

    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    return expectedBytes == static_cast<std::uint64_t>(layer.rgbaPixels.size());
}

template<class IO, class LayerRecord>
bool VisitImageLayerV19(IO& io, LayerRecord& layer)
{
    if (!io.U32(layer.id) || !io.String(layer.name) || !io.U32(layer.width) || !io.U32(layer.height) ||
        !VisitVec2(io, layer.position) || !VisitVec2(io, layer.scale) || !io.F32(layer.rotationRadians) ||
        !io.F32(layer.opacity) || !io.Bool(layer.visible) || !io.Bool(layer.solo) ||
        !io.ByteArray(layer.rgbaPixels))
    {
        return false;
    }

    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    return expectedBytes == static_cast<std::uint64_t>(layer.rgbaPixels.size());
}

template<class IO, class PointRecord>
bool VisitMeshWarpPoint(IO& io, PointRecord& pt)
{
    return VisitVec2(io, pt.position) && VisitVec2(io, pt.tangentRight) && VisitVec2(io, pt.tangentLeft) &&
           VisitVec2(io, pt.tangentDown) && VisitVec2(io, pt.tangentUp);
}

template<class IO, class GridRecord>
bool VisitMeshWarpGrid(IO& io, GridRecord& grid)
{
    return io.Bool(grid.enabled) && io.U32(grid.rows) && io.U32(grid.columns) && io.U32(grid.quality) &&
           io.List(grid.points, kMeshWarpPointSize, [&](auto& pt) {
               return VisitMeshWarpPoint(io, pt);
           });
}

template<class IO, class LayerRecord>
bool VisitImageLayerV22(IO& io, LayerRecord& layer)
{
    if (!io.U32(layer.id) || !io.String(layer.name) || !io.U32(layer.width) || !io.U32(layer.height) ||
        !VisitVec2(io, layer.position) || !VisitVec2(io, layer.scale) || !io.F32(layer.rotationRadians) ||
        !io.F32(layer.opacity) || !io.Bool(layer.visible) || !io.Bool(layer.solo) ||
        !io.U32(layer.matteLayerId) || !io.Enum(layer.matteMode, TrackMatteMode::LumaInverted) ||
        !VisitMeshWarpGrid(io, layer.meshWarp) || !io.ByteArray(layer.rgbaPixels))
    {
        return false;
    }

    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    return expectedBytes == static_cast<std::uint64_t>(layer.rgbaPixels.size());
}

template<class IO, class LayerRecord>
bool VisitImageLayerV20(IO& io, LayerRecord& layer)
{
    if (!io.U32(layer.id) || !io.String(layer.name) || !io.U32(layer.width) || !io.U32(layer.height) ||
        !VisitVec2(io, layer.position) || !VisitVec2(io, layer.scale) || !io.F32(layer.rotationRadians) ||
        !io.F32(layer.opacity) || !io.Bool(layer.visible) || !io.Bool(layer.solo) ||
        !io.U32(layer.matteLayerId) || !io.Enum(layer.matteMode, TrackMatteMode::LumaInverted) ||
        !io.ByteArray(layer.rgbaPixels))
    {
        return false;
    }

    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    return expectedBytes == static_cast<std::uint64_t>(layer.rgbaPixels.size());
}

template<class IO, class Document>
bool VisitDocumentV1(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV1, [&](auto& mesh) {
               return VisitMeshV1(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClip(io, clip);
           });
}

template<class IO, class Document>
bool VisitDocumentV2(IO& io, Document& document)
{
    return VisitDocumentV1(io, document) &&
           io.List(document.layers, kImageLayerMinimumSize, [&](auto& layer) {
               return VisitImageLayer(io, layer);
           });
}

template<class IO, class Document>
bool VisitDocumentV3(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV3, [&](auto& mesh) {
               return VisitMeshV3(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClip(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSize, [&](auto& layer) {
               return VisitImageLayer(io, layer);
           });
}

template<class IO, class IkConstraint>
bool VisitIkConstraint(IO& io, IkConstraint& ik)
{
    return io.U32(ik.id) &&
           io.String(ik.name) &&
           io.List(ik.boneIds, sizeof(std::uint32_t), [&](auto& boneId) { return io.U32(boneId); }) &&
           VisitVec2(io, ik.targetPosition) &&
           io.Bool(ik.bendPositive) &&
           io.F32(ik.mix) &&
           io.Bool(ik.enabled);
}

template<class IO, class BonePose>
bool VisitBonePose(IO& io, BonePose& pose)
{
    return io.U32(pose.boneId) && VisitTransform(io, pose.localTransform);
}

template<class IO, class Document>
bool VisitDocumentV4(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV4, [&](auto& mesh) {
               return VisitMeshV4(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClip(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSize, [&](auto& layer) {
               return VisitImageLayer(io, layer);
           });
}

template<class IO, class Document>
bool VisitDocumentV5(IO& io, Document& document)
{
    return VisitDocumentV4(io, document) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           });
}

template<class IO, class Document>
bool VisitDocumentV6(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV4, [&](auto& mesh) {
               return VisitMeshV4(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClip(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV6, [&](auto& layer) {
               return VisitImageLayerV6(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           });
}

template<class IO, class Document>
bool VisitDocumentV7(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV4, [&](auto& mesh) {
               return VisitMeshV4(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClip(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV7, [&](auto& layer) {
               return VisitImageLayerV7(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           });
}

template<class IO, class Document>
bool VisitDocumentV8(IO& io, Document& document)
{
    return VisitDocumentV7(io, document) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation);
}

template<class IO, class Sway>
bool VisitSwayConstraint(IO& io, Sway& sway)
{
    return io.U32(sway.id) &&
           io.String(sway.name) &&
           io.List(sway.boneIds, kIndexSize, [&](auto& id) { return io.U32(id); }) &&
           io.F32(sway.frequencyHz) && io.F32(sway.amplitudeRadians) &&
           io.F32(sway.rootAmplitudeRatio) && io.F32(sway.falloffExponent) &&
           io.F32(sway.phaseLagRadians) && io.F32(sway.noiseStrength) &&
           io.U32(sway.noiseSeed) && io.F32(sway.windAngleRadians) &&
           io.Bool(sway.fixRoot) && io.Bool(sway.fixTip) &&
           io.Bool(sway.alignToClipLoop) && io.F32(sway.mix) && io.Bool(sway.enabled);
}

template<class IO, class Document>
bool VisitDocumentV9(IO& io, Document& document)
{
    return VisitDocumentV8(io, document) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV9, [&](auto& sway) {
               return VisitSwayConstraint(io, sway);
           });
}

template<class IO, class Sway>
bool VisitSwayConstraintV10(IO& io, Sway& sway)
{
    return VisitSwayConstraint(io, sway) &&
           io.F32(sway.delaySecondsPerBone) && io.F32(sway.startPhaseRadians);
}

template<class IO, class Document>
bool VisitDocumentV10(IO& io, Document& document)
{
    return VisitDocumentV8(io, document) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV10, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway);
           });
}

template<class IO, class Document>
bool VisitDocumentV11(IO& io, Document& document)
{
    return VisitDocumentV8(io, document) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           });
}

template<class IO, class Constraint>
bool VisitPhysicsConstraint(IO& io, Constraint& constraint)
{
    return io.U32(constraint.boneId) && io.Bool(constraint.enabled) &&
           io.Bool(constraint.translateX) && io.Bool(constraint.translateY) &&
           io.Bool(constraint.rotate) && io.Bool(constraint.scaleX) && io.Bool(constraint.shearX) &&
           io.F32(constraint.inertia) && io.F32(constraint.strength) && io.F32(constraint.damping) &&
           io.F32(constraint.mass) && io.F32(constraint.wind) && io.F32(constraint.gravity) &&
           io.F32(constraint.speedLimit) && io.F32(constraint.angleLimitRadians) && io.F32(constraint.mix);
}

template<class IO, class Cache>
bool VisitPhysicsCache(IO& io, Cache& cache)
{
    if (!io.U32(cache.clipIndex) || !io.F64(cache.durationSeconds) || cache.durationSeconds <= 0.0 ||
        !io.Bool(cache.looping) || !io.List(cache.tracks, kPhysicsTrackMinimumSize, [&](auto& track) {
            return io.U32(track.boneId) && track.boneId != kNoBone &&
                   io.List(track.samples, kPhysicsSampleSize, [&](auto& sample) {
                       return VisitVec2(io, sample.translation) && io.F32(sample.rotationRadians) &&
                              io.F32(sample.scaleX) && io.F32(sample.shearXRadians);
                   });
        }) || cache.tracks.empty())
    {
        return false;
    }
    const auto sampleCount = cache.tracks.front().samples.size();
    return sampleCount >= 2 && std::ranges::all_of(cache.tracks, [sampleCount](const auto& track) {
        return track.samples.size() == sampleCount;
    });
}

bool VisitPhysicsCacheEntry(detail::DocumentReader& reader, std::shared_ptr<const PhysicsClipCache>& entry)
{
    PhysicsClipCache cache;
    if (!VisitPhysicsCache(reader, cache))
    {
        return false;
    }
    entry = std::make_shared<const PhysicsClipCache>(std::move(cache));
    return true;
}

bool VisitPhysicsCacheEntry(detail::DocumentWriter& writer, const std::shared_ptr<const PhysicsClipCache>& entry)
{
    return entry && VisitPhysicsCache(writer, *entry);
}

template<class IO, class Document>
bool VisitDocumentV12(IO& io, Document& document)
{
    return VisitDocumentV11(io, document) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSize, [&](auto& constraint) {
               return VisitPhysicsConstraint(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           });
}

template<class IO, class PhysicsTrack>
bool VisitPhysicsAnimationTrack(IO& io, PhysicsTrack& track)
{
    return io.U32(track.boneId) &&
           VisitChannel(io, track.inertia) && VisitChannel(io, track.strength) &&
           VisitChannel(io, track.damping) && VisitChannel(io, track.mass) &&
           VisitChannel(io, track.wind) && VisitChannel(io, track.gravity) &&
           VisitChannel(io, track.mix) &&
           io.List(track.resetTimesSeconds, sizeof(double), [&](auto& time) {
               return io.F64(time);
           });
}

template<class IO, class ClipRecord>
bool VisitClipV14(IO& io, ClipRecord& clip)
{
    return VisitClip(io, clip) &&
           io.List(clip.physicsTracks, kPhysicsTrackMinimumSizeV14, [&](auto& track) {
               return VisitPhysicsAnimationTrack(io, track);
           });
}

template<class IO, class Constraint>
bool VisitPhysicsConstraintV14(IO& io, Constraint& constraint)
{
    return VisitPhysicsConstraint(io, constraint) &&
           io.Bool(constraint.useGlobalInertia) && io.Bool(constraint.useGlobalStrength) &&
           io.Bool(constraint.useGlobalDamping) && io.Bool(constraint.useGlobalMass) &&
           io.Bool(constraint.useGlobalWind) && io.Bool(constraint.useGlobalGravity) &&
           io.Bool(constraint.useGlobalMix);
}

template<class IO, class Globals>
bool VisitPhysicsGlobalSettings(IO& io, Globals& globals)
{
    return io.F32(globals.inertia) && io.F32(globals.strength) && io.F32(globals.damping) &&
           io.F32(globals.mass) && io.F32(globals.wind) && io.F32(globals.gravity) &&
           io.F32(globals.mix);
}

template<class IO, class OrderItem>
bool VisitConstraintOrderItem(IO& io, OrderItem& item)
{
    return io.Enum(item.kind, ConstraintKind::Physics) && io.U32(item.targetId);
}

template<class IO, class Document>
bool VisitDocumentV14(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV4, [&](auto& mesh) {
               return VisitMeshV4(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV14(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV7, [&](auto& layer) {
               return VisitImageLayerV7(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           });
}

template<class IO, class PinRecord>
bool VisitPinV15(IO& io, PinRecord& pin)
{
    return io.U32(pin.id) &&
           io.String(pin.name) &&
           io.Enum(pin.kind, PinKind::Starch) &&
           VisitVec2(io, pin.position) &&
           VisitVec2(io, pin.targetPosition) &&
           io.F32(pin.rotationRadians) &&
           io.F32(pin.scale) &&
           io.F32(pin.stiffness) &&
           io.F32(pin.radius) &&
           io.U32(pin.boneId) &&
           io.Bool(pin.enabled);
}

template<class IO, class MeshRecord>
bool VisitMeshV15(IO& io, MeshRecord& mesh)
{
    return io.String(mesh.name) && io.U32(mesh.layerId) &&
           io.Enum(mesh.deformationMode, DeformationMode::BonesThenPins) &&
           io.U32(mesh.hullVertexCount) &&
           io.List(mesh.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(mesh.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(mesh.pins, kPinMinimumSizeV15, [&](auto& pin) {
               return VisitPinV15(io, pin);
           }) &&
           io.List(mesh.vertexStiffness, sizeof(float), [&](auto& v) {
               return io.F32(v);
           }) &&
           io.List(mesh.vertexOverlapDepth, sizeof(float), [&](auto& v) {
               return io.F32(v);
           });
}

template<class IO, class Document>
bool VisitDocumentV15(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV15(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV14(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV7, [&](auto& layer) {
               return VisitImageLayerV7(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           });
}

template<class IO, class PinTrack>
bool VisitPinAnimationTrack(IO& io, PinTrack& track)
{
    return io.U32(track.meshIndex) &&
           io.U32(track.pinId) &&
           VisitChannel(io, track.targetPosition.x) &&
           VisitChannel(io, track.targetPosition.y) &&
           VisitChannel(io, track.rotationRadians) &&
           VisitChannel(io, track.scale);
}

template<class IO, class ClipRecord>
bool VisitClipV16(IO& io, ClipRecord& clip)
{
    return VisitClipV14(io, clip) &&
           io.List(clip.pinTracks, kPinTrackMinimumSizeV16, [&](auto& track) {
               return VisitPinAnimationTrack(io, track);
           });
}

template<class IO, class Document>
bool VisitDocumentV16(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV15(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV16(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV7, [&](auto& layer) {
               return VisitImageLayerV7(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           });
}

template<class IO, class PinSway>
bool VisitPinSwayParams(IO& io, PinSway& sway)
{
    return io.Bool(sway.enabled) && io.F32(sway.frequencyHz) && io.F32(sway.amplitudePx) &&
           io.F32(sway.angleRadians) && io.F32(sway.phaseRadians) && io.F32(sway.noiseStrength) &&
           io.Bool(sway.alignToClipLoop);
}

template<class IO, class PinPhys>
bool VisitPinPhysicsParams(IO& io, PinPhys& phys)
{
    return io.Bool(phys.enabled) && io.F32(phys.inertia) && io.F32(phys.strength) &&
           io.F32(phys.damping) && io.F32(phys.mass) && io.F32(phys.wind) &&
           io.F32(phys.gravity) && io.F32(phys.speedLimit) && io.F32(phys.mix);
}

template<class IO, class PinRecord>
bool VisitPinV17(IO& io, PinRecord& pin)
{
    return VisitPinV15(io, pin) &&
           VisitPinSwayParams(io, pin.sway) &&
           VisitPinPhysicsParams(io, pin.physics);
}

template<class IO, class MeshRecord>
bool VisitMeshV17(IO& io, MeshRecord& mesh)
{
    return io.String(mesh.name) && io.U32(mesh.layerId) &&
           io.Enum(mesh.deformationMode, DeformationMode::BonesThenPins) &&
           io.U32(mesh.hullVertexCount) &&
           io.List(mesh.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(mesh.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(mesh.pins, kPinMinimumSizeV17, [&](auto& pin) {
               return VisitPinV17(io, pin);
           }) &&
           io.List(mesh.vertexStiffness, sizeof(float), [&](auto& v) {
               return io.F32(v);
           }) &&
           io.List(mesh.vertexOverlapDepth, sizeof(float), [&](auto& v) {
               return io.F32(v);
           });
}

template<class IO, class Cache>
bool VisitPinPhysicsCache(IO& io, Cache& cache)
{
    if (!io.U32(cache.clipIndex) || !io.F64(cache.durationSeconds) || cache.durationSeconds <= 0.0 ||
        !io.Bool(cache.looping) || !io.List(cache.tracks, kPinPhysicsTrackMinimumSize, [&](auto& track) {
            return io.U32(track.meshIndex) && io.U32(track.pinId) && track.pinId != kNoPin &&
                   io.List(track.offsets, sizeof(Vec2), [&](auto& off) {
                       return VisitVec2(io, off);
                   });
        }) || cache.tracks.empty())
    {
        return false;
    }
    const auto sampleCount = cache.tracks.front().offsets.size();
    return sampleCount >= 2 && std::ranges::all_of(cache.tracks, [sampleCount](const auto& track) {
        return track.offsets.size() == sampleCount;
    });
}

bool VisitPinPhysicsCacheEntry(detail::DocumentReader& reader, std::shared_ptr<const PinPhysicsClipCache>& entry)
{
    PinPhysicsClipCache cache;
    if (!VisitPinPhysicsCache(reader, cache))
    {
        return false;
    }
    entry = std::make_shared<const PinPhysicsClipCache>(std::move(cache));
    return true;
}

bool VisitPinPhysicsCacheEntry(detail::DocumentWriter& writer, const std::shared_ptr<const PinPhysicsClipCache>& entry)
{
    return entry && VisitPinPhysicsCache(writer, *entry);
}

template<class IO, class PinRecord>
bool VisitPinV18(IO& io, PinRecord& pin)
{
    return io.U32(pin.id) && io.String(pin.name) && io.Enum(pin.kind, PinKind::Scale) &&
           VisitVec2(io, pin.position) && VisitVec2(io, pin.targetPosition) &&
           io.F32(pin.rotationRadians) && io.F32(pin.scale) &&
           io.F32(pin.stiffness) && io.F32(pin.radius) &&
           io.U32(pin.boneId) && io.Bool(pin.enabled) &&
           VisitPinSwayParams(io, pin.sway) &&
           VisitPinPhysicsParams(io, pin.physics);
}

template<class IO, class MeshRecord>
bool VisitMeshV18(IO& io, MeshRecord& mesh)
{
    return io.String(mesh.name) && io.U32(mesh.layerId) &&
           io.Enum(mesh.deformationMode, DeformationMode::BonesThenPins) &&
           io.U32(mesh.hullVertexCount) &&
           io.List(mesh.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(mesh.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(mesh.pins, kPinMinimumSizeV17, [&](auto& pin) {
               return VisitPinV18(io, pin);
           }) &&
           io.List(mesh.vertexStiffness, sizeof(float), [&](auto& v) {
               return io.F32(v);
           }) &&
           io.List(mesh.vertexOverlapDepth, sizeof(float), [&](auto& v) {
               return io.F32(v);
           });
}

template<class IO, class LayerTrack>
bool VisitLayerAnimationTrack(IO& io, LayerTrack& track)
{
    return io.U32(track.layerId) &&
           VisitChannel(io, track.position.x) &&
           VisitChannel(io, track.position.y) &&
           VisitChannel(io, track.rotationRadians) &&
           VisitChannel(io, track.scale.x) &&
           VisitChannel(io, track.scale.y);
}

template<class IO, class ClipRecord>
bool VisitClipV18(IO& io, ClipRecord& clip)
{
    return VisitClipV16(io, clip) &&
           io.List(clip.layerTracks, kLayerTrackMinimumSizeV18, [&](auto& track) {
               return VisitLayerAnimationTrack(io, track);
           });
}

template<class IO, class Document>
bool VisitDocumentV20(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV18(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV18(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV20, [&](auto& layer) {
               return VisitImageLayerV20(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           });
}

template<class IO, class ClipRecord>
bool VisitClipV22(IO& io, ClipRecord& clip)
{
    return VisitClipV16(io, clip) &&
           io.List(clip.layerTracks, kLayerTrackMinimumSizeV22, [&](auto& track) {
               return VisitLayerAnimationTrack(io, track) &&
                      io.List(track.meshWarpKeys, kMeshWarpKeyframeMinimumSize, [&](auto& kf) {
                          return io.F64(kf.timeSeconds) &&
                                 io.Enum(kf.interpolation, AnimationInterpolation::CubicBezier) &&
                                 io.List(kf.points, kMeshWarpPointSize, [&](auto& pt) {
                                     return VisitMeshWarpPoint(io, pt);
                                 });
                      });
           });
}

template<class IO, class Document>
bool VisitDocumentV22(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV18(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV22(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV22, [&](auto& layer) {
               return VisitImageLayerV22(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           }) &&
           io.Enum(document.workspaceMode, WorkspaceMode::PinOnly);
}

template<class IO, class SlotRecord>
bool VisitSlot(IO& io, SlotRecord& slot)
{
    return io.U32(slot.id) &&
           io.String(slot.name) &&
           io.U32(slot.boneId) &&
           VisitColor(io, slot.color) &&
           VisitColorRgb(io, slot.darkColor) &&
           io.Bool(slot.hasDarkColor) &&
           io.Enum(slot.blendMode, BlendMode::Screen) &&
           io.String(slot.attachmentName) &&
           io.Bool(slot.visible);
}

template<class IO, class AttachmentRecord>
bool VisitAttachment(IO& io, AttachmentRecord& att)
{
    return io.String(att.name) &&
           io.Enum(att.type, AttachmentType::BoundingBox) &&
           io.U32(att.layerId) &&
           io.String(att.path) &&
           VisitColor(io, att.color) &&
           VisitVec2(io, att.position) &&
           io.F32(att.rotationRadians) &&
           VisitVec2(io, att.scale) &&
           io.F32(att.width) &&
           io.F32(att.height) &&
           io.U32(att.hullVertexCount) &&
           io.List(att.vertices, kVertexSize, [&](auto& vertex) {
               return VisitVertex(io, vertex);
           }) &&
           io.List(att.triangleIndices, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.List(att.edges, kIndexSize, [&](auto& index) {
               return io.U32(index);
           }) &&
           io.String(att.parentSkinName) &&
           io.String(att.parentAttachmentName) &&
           io.Bool(att.inheritTimelines) &&
           io.U32(att.clipEndSlotId) &&
           io.Bool(att.pathClosed) &&
           io.Bool(att.pathConstantSpeed) &&
           io.List(att.pathLengths, sizeof(float), [&](auto& len) {
               return io.F32(len);
           });
}

template<class IO, class SkinRecord>
bool VisitSkin(IO& io, SkinRecord& skin)
{
    return io.String(skin.name) &&
           io.List(skin.entries, kSkinEntryMinimumSize, [&](auto& entry) {
               return io.U32(entry.slotId) &&
                      io.String(entry.attachmentName) &&
                      VisitAttachment(io, entry.attachment);
           }) &&
           io.List(skin.boneIds, kIndexSize, [&](auto& id) {
               return io.U32(id);
           }) &&
           io.List(skin.ikConstraintIds, kIndexSize, [&](auto& id) {
               return io.U32(id);
           }) &&
           io.List(skin.physicsConstraintBoneIds, kIndexSize, [&](auto& id) {
               return io.U32(id);
           });
}

template<class IO, class SlotTrack>
bool VisitSlotAnimationTrack(IO& io, SlotTrack& track)
{
    return io.U32(track.slotId) &&
           io.List(track.attachmentKeys, kSlotAttachmentKeyframeMinimumSize, [&](auto& kf) {
               return io.F64(kf.timeSeconds) && io.String(kf.attachmentName);
           }) &&
           VisitChannel(io, track.color.r) &&
           VisitChannel(io, track.color.g) &&
           VisitChannel(io, track.color.b) &&
           VisitChannel(io, track.color.a) &&
           VisitChannel(io, track.darkColor.r) &&
           VisitChannel(io, track.darkColor.g) &&
           VisitChannel(io, track.darkColor.b);
}

template<class IO, class ClipRecord>
bool VisitClipV23(IO& io, ClipRecord& clip)
{
    return VisitClipV22(io, clip) &&
           io.List(clip.slotTracks, kSlotTrackMinimumSize, [&](auto& track) {
               return VisitSlotAnimationTrack(io, track);
           }) &&
           io.List(clip.drawOrderKeys, kDrawOrderKeyframeMinimumSize, [&](auto& kf) {
               return io.F64(kf.timeSeconds) &&
                      io.List(kf.offsets, kDrawOrderOffsetSize, [&](auto& off) {
                          return io.U32(off.slotId) && io.I32(off.offset);
                      });
           });
}

template<class IO, class Document>
bool VisitDocumentV23(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV18(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV23(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV22, [&](auto& layer) {
               return VisitImageLayerV22(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           }) &&
           io.Enum(document.workspaceMode, WorkspaceMode::PinOnly) &&
           io.List(document.slots, kSlotMinimumSize, [&](auto& slot) {
               return VisitSlot(io, slot);
           }) &&
           io.List(document.skins, kSkinMinimumSize, [&](auto& skin) {
               return VisitSkin(io, skin);
           }) &&
           io.List(document.activeSkinNames, kStringMinimumSize, [&](auto& name) {
               return io.String(name);
           });
}

template<class IO, class OrderItem>
bool VisitConstraintOrderItemV24(IO& io, OrderItem& item)
{
    return io.Enum(item.kind, ConstraintKind::Path) && io.U32(item.targetId);
}

template<class IO, class TransformRecord>
bool VisitTransformConstraint(IO& io, TransformRecord& c)
{
    return io.U32(c.id) &&
           io.String(c.name) &&
           io.List(c.boneIds, kIndexSize, [&](auto& id) { return io.U32(id); }) &&
           io.U32(c.targetBoneId) &&
           io.F32(c.offsetRotationRadians) &&
           VisitVec2(io, c.offsetTranslation) &&
           VisitVec2(io, c.offsetScale) &&
           io.F32(c.offsetShearYRadians) &&
           io.F32(c.mixRotate) &&
           io.F32(c.mixX) &&
           io.F32(c.mixY) &&
           io.F32(c.mixScaleX) &&
           io.F32(c.mixScaleY) &&
           io.F32(c.mixShearY) &&
           io.Bool(c.local) &&
           io.Bool(c.relative) &&
           io.Bool(c.enabled);
}

template<class IO, class PathRecord>
bool VisitPathConstraint(IO& io, PathRecord& c)
{
    return io.U32(c.id) &&
           io.String(c.name) &&
           io.List(c.boneIds, kIndexSize, [&](auto& id) { return io.U32(id); }) &&
           io.U32(c.targetSlotId) &&
           io.Enum(c.positionMode, PathPositionMode::Percent) &&
           io.Enum(c.spacingMode, PathSpacingMode::Proportional) &&
           io.Enum(c.rotateMode, PathRotateMode::ChainScale) &&
           io.F32(c.offsetRotationRadians) &&
           io.F32(c.position) &&
           io.F32(c.spacing) &&
           io.F32(c.mixRotate) &&
           io.F32(c.mixX) &&
           io.F32(c.mixY) &&
           io.Bool(c.enabled);
}

template<class IO, class EventRecord>
bool VisitEventData(IO& io, EventRecord& e)
{
    return io.String(e.name) &&
           io.I32(e.intValue) &&
           io.F32(e.floatValue) &&
           io.String(e.stringValue) &&
           io.String(e.audioPath) &&
           io.F32(e.volume) &&
           io.F32(e.balance);
}

template<class IO, class ClipRecord>
bool VisitClipV24(IO& io, ClipRecord& clip)
{
    return VisitClipV23(io, clip) &&
           io.List(clip.deformTracks, kDeformTrackMinimumSize, [&](auto& track) {
               return io.String(track.skinName) &&
                      io.U32(track.slotId) &&
                      io.String(track.attachmentName) &&
                      io.List(track.keys, kDeformKeyframeMinimumSize, [&](auto& kf) {
                          return io.F64(kf.timeSeconds) &&
                                 io.List(kf.offsets, kVec2Size, [&](auto& off) {
                                     return VisitVec2(io, off);
                                 }) &&
                                 io.Enum(kf.outgoing.interpolation, AnimationInterpolation::CubicBezier) &&
                                 io.F32(kf.outgoing.x1) && io.F32(kf.outgoing.y1) &&
                                 io.F32(kf.outgoing.x2) && io.F32(kf.outgoing.y2);
                      });
           }) &&
           io.List(clip.eventKeys, kEventKeyframeMinimumSize, [&](auto& ev) {
               return io.F64(ev.timeSeconds) &&
                      io.String(ev.eventName) &&
                      io.I32(ev.intValue) &&
                      io.F32(ev.floatValue) &&
                      io.String(ev.stringValue) &&
                      io.F32(ev.volume) &&
                      io.F32(ev.balance);
           });
}

template<class IO, class Document>
bool VisitDocumentV24(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV18(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV24(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV22, [&](auto& layer) {
               return VisitImageLayerV22(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItemV24(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           }) &&
           io.Enum(document.workspaceMode, WorkspaceMode::PinOnly) &&
           io.List(document.slots, kSlotMinimumSize, [&](auto& slot) {
               return VisitSlot(io, slot);
           }) &&
           io.List(document.skins, kSkinMinimumSize, [&](auto& skin) {
               return VisitSkin(io, skin);
           }) &&
           io.List(document.activeSkinNames, kStringMinimumSize, [&](auto& name) {
               return io.String(name);
           }) &&
           io.List(document.transformConstraints, kTransformConstraintMinimumSize, [&](auto& tc) {
               return VisitTransformConstraint(io, tc);
           }) &&
           io.List(document.pathConstraints, kPathConstraintMinimumSize, [&](auto& pc) {
               return VisitPathConstraint(io, pc);
           }) &&
           io.List(document.events, kEventDataMinimumSize, [&](auto& ev) {
               return VisitEventData(io, ev);
           }) &&
           [&]() {
               for (auto& bone : document.bones)
               {
                   if (!io.Enum(bone.transformMode, BoneTransformMode::NoScaleOrReflection))
                   {
                       return false;
                   }
               }
               return true;
           }();
}

template<class IO, class Document>
bool VisitDocumentV21(IO& io, Document& document)
{
    return VisitDocumentV20(io, document) && io.Enum(document.workspaceMode, WorkspaceMode::PinOnly);
}

template<class IO, class Document>
bool VisitDocumentV19(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV18(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV18(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV19, [&](auto& layer) {
               return VisitImageLayerV19(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           });
}

template<class IO, class Document>
bool VisitDocumentV18(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV18(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV18(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV7, [&](auto& layer) {
               return VisitImageLayerV7(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           });
}

template<class IO, class Document>
bool VisitDocumentV17(IO& io, Document& document)
{
    return VisitColor(io, document.color) &&
           io.List(document.bones, kBoneMinimumSize, [&](auto& bone) {
               return VisitBone(io, bone);
           }) &&
           io.List(document.meshes, kMeshMinimumSizeV15, [&](auto& mesh) {
               return VisitMeshV17(io, mesh);
           }) &&
           io.List(document.animations, kClipMinimumSize, [&](auto& clip) {
               return VisitClipV16(io, clip);
           }) &&
           io.List(document.layers, kImageLayerMinimumSizeV7, [&](auto& layer) {
               return VisitImageLayerV7(io, layer);
           }) &&
           io.List(document.ikConstraints, kIkConstraintMinimumSize, [&](auto& ik) {
               return VisitIkConstraint(io, ik);
           }) &&
           io.List(document.currentPose, kBonePoseMinimumSize, [&](auto& pose) {
               return VisitBonePose(io, pose);
           }) &&
           io.U32(document.activeAnimationIndex) &&
           io.Bool(document.loopAnimation) &&
           io.List(document.swayConstraints, kSwayConstraintMinimumSizeV11, [&](auto& sway) {
               return VisitSwayConstraintV10(io, sway) && io.Enum(sway.motion, SwayMotion::JointOrbit) &&
                      io.F32(sway.distanceRatio) && io.F32(sway.roundness);
           }) &&
           io.List(document.physicsConstraints, kPhysicsConstraintSizeV14, [&](auto& constraint) {
               return VisitPhysicsConstraintV14(io, constraint);
           }) &&
           io.List(document.physicsCaches, kPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPhysicsCacheEntry(io, cache);
           }) &&
           VisitPhysicsGlobalSettings(io, document.physicsGlobals) &&
           io.List(document.constraintOrder, kConstraintOrderItemSize, [&](auto& item) {
               return VisitConstraintOrderItem(io, item);
           }) &&
           io.List(document.pinPhysicsCaches, kPinPhysicsCacheMinimumSize, [&](auto& cache) {
               return VisitPinPhysicsCacheEntry(io, cache);
           });
}

DocumentReadResult ReadVersionedDocument(detail::DocumentReader& reader)
{
    std::uint32_t version = 0;
    if (!reader.U32(version))
    {
        return {};
    }

    switch (version)
    {
        case 1:
        {
            RigDocument document;
            if (!VisitDocumentV1(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 2:
        {
            RigDocument document;
            if (!VisitDocumentV2(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 3:
        {
            RigDocument document;
            if (!VisitDocumentV3(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 4:
        {
            RigDocument document;
            if (!VisitDocumentV4(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 5:
        {
            RigDocument document;
            if (!VisitDocumentV5(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 6:
        {
            RigDocument document;
            if (!VisitDocumentV6(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 7:
        {
            RigDocument document;
            if (!VisitDocumentV7(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 8:
        {
            RigDocument document;
            if (!VisitDocumentV8(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            document.version = kDocumentVersion;
            return {std::move(document), DocumentReadError::None};
        }
        case 9:
        {
            RigDocument document;
            if (!VisitDocumentV9(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            for (auto& sway : document.swayConstraints)
            {
                sway.delaySecondsPerBone = 0.0f;
                sway.motion = SwayMotion::Angular;
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 10:
        {
            RigDocument document;
            if (!VisitDocumentV10(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            for (auto& sway : document.swayConstraints)
            {
                sway.motion = SwayMotion::Angular;
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 11:
        {
            RigDocument document;
            if (!VisitDocumentV11(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 12:
        {
            RigDocument document;
            if (!VisitDocumentV12(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            // v12 derived offsets use a driver pose from before IK.
            document.physicsCaches.clear();
            return {std::move(document), DocumentReadError::None};
        }
        case 13:
        {
            RigDocument document;
            if (!VisitDocumentV12(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 14:
        {
            RigDocument document;
            if (!VisitDocumentV14(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 15:
        {
            RigDocument document;
            if (!VisitDocumentV15(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 16:
        {
            RigDocument document;
            if (!VisitDocumentV16(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 17:
        {
            RigDocument document;
            if (!VisitDocumentV17(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 18:
        {
            RigDocument document;
            if (!VisitDocumentV18(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 19:
        {
            RigDocument document;
            if (!VisitDocumentV19(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 20:
        {
            RigDocument document;
            if (!VisitDocumentV20(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            if (!document.bones.empty() || !document.layers.empty() || !document.meshes.empty())
            {
                document.workspaceMode = WorkspaceMode::FullRig;
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 21:
        {
            RigDocument document;
            if (!VisitDocumentV21(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 22:
        {
            RigDocument document;
            if (!VisitDocumentV22(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 23:
        {
            RigDocument document;
            if (!VisitDocumentV23(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 24:
        {
            RigDocument document;
            if (!VisitDocumentV24(reader, document) || reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        case 25:
        {
            RigDocument document;
            if (!VisitDocumentV24(reader, document))
            {
                return {};
            }
            for (auto& ik : document.ikConstraints)
            {
                if (!reader.U32(ik.targetBoneId) ||
                    !reader.Bool(ik.compress) ||
                    !reader.Bool(ik.stretch) ||
                    !reader.Bool(ik.uniform))
                {
                    return {};
                }
            }
            if (reader.Remaining() != 0)
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        default:
            return {std::nullopt, DocumentReadError::UnsupportedVersion};
    }
}

DocumentReadResult ReadLegacyColor(detail::DocumentReader& reader, std::uint32_t version)
{
    if (reader.Remaining() != kLegacyColorRecordSize - sizeof(version))
    {
        return {};
    }

    RigDocument document;
    switch (version)
    {
        case 0:
            // The old plug-in replaced v0 data with a default color record.
            return {std::move(document), DocumentReadError::None};
        case 1:
        {
            std::uint32_t reserved = 0;
            if (!reader.U32(reserved) || !VisitColor(reader, document.color))
            {
                return {};
            }
            return {std::move(document), DocumentReadError::None};
        }
        default:
            return {std::nullopt, DocumentReadError::UnsupportedVersion};
    }
}
} // namespace

std::optional<std::vector<std::byte>> SerializeDocument(const RigDocument& document)
{
    detail::DocumentWriter writer;
    if (document.version != kDocumentVersion ||
        !writer.U32(kMagic) || !writer.U32(kDocumentFormatVersion) || !VisitDocumentV24(writer, document))
    {
        return std::nullopt;
    }
    for (const auto& ik : document.ikConstraints)
    {
        if (!writer.U32(ik.targetBoneId) ||
            !writer.Bool(ik.compress) ||
            !writer.Bool(ik.stretch) ||
            !writer.Bool(ik.uniform))
        {
            return std::nullopt;
        }
    }
    return writer.TakeBytes();
}

DocumentReadResult DeserializeDocument(std::span<const std::byte> bytes)
{
    detail::DocumentReader reader(bytes);
    std::uint32_t prefix = 0;
    if (!reader.U32(prefix))
    {
        return {};
    }
    return prefix == kMagic ? ReadVersionedDocument(reader) : ReadLegacyColor(reader, prefix);
}
} // namespace aerig
