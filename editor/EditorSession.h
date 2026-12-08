#pragma once

#include "DocumentHistory.h"
#include "MeshGenerator.h"
#include "PhysicsSimulator.h"
#include "RigDocument.h"
#include "WeightPaint.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace aerig
{
enum class EditorMode
{
    Setup = 0,
    Animate = 1,
};

enum class ViewportTool
{
    Select = 0,
    CreateBone = 1,
    Translate = 2,
    Rotate = 3,
    Scale = 4,
};

enum class SelectionKind
{
    Document = 0,
    Layer = 1,
    Bone = 2,
    Mesh = 3,
    Animation = 4,
    IkConstraint = 5,
    SwayConstraint = 6,
    Pin = 7,
    Slot = 8,
};

enum class BoneChannelKind
{
    TranslateX = 0,
    TranslateY = 1,
    Rotate = 2,
    ScaleX = 3,
    ScaleY = 4,
    ShearX = 5,
    ShearY = 6,
};

struct BoneKeyframeTarget
{
    BoneId boneId = kNoBone;
    double timeSeconds = 0.0;
    std::optional<BoneChannelKind> channel; // Empty for a dope-sheet key.
};

struct EditorSelection
{
    SelectionKind kind = SelectionKind::Document;
    LayerId layerId = kNoLayer;
    BoneId boneId = kNoBone;
    std::uint32_t ikId = 0;
    std::size_t index = 0;
    std::uint32_t swayId = 0;
    PinId pinId = kNoPin;
    SlotId slotId = kNoSlot;
};

struct EditorPanelVisibility
{
    bool viewport = true;
    bool hierarchy = true;
    bool inspector = true;
    bool timeline = true;
};

struct PsdApplySummary
{
    std::size_t addedCount = 0;
    std::size_t updatedCount = 0;
};

struct PinChainSwayConfig
{
    float frequencyHz = 1.0f;
    float tipAmplitudePx = 18.0f;
    float delayRadiansPerStep = 0.65f;
    float falloffExponent = 1.5f;
    float windAngleOffsetRadians = 0.0f;
    float startPhaseRadians = 0.0f;
    float noiseStrength = 0.15f;
    bool fixRoot = true;
    bool alignToClipLoop = true;
};

// 纯 C++ 编辑器会话状态（不依赖 Win32 / D3D11 / ImGui / AE SDK）。
// 负责管理文档命令历史（撤销/重做）、模式切换、选中项与面板状态，便于单元测试。
class EditorSession
{
public:
    explicit EditorSession(RigDocument initialDocument = {}, std::size_t undoLimit = 64);

    const RigDocument& Document() const noexcept;
    EditorMode Mode() const noexcept;
    void SetMode(EditorMode mode) noexcept;
    void ToggleMode() noexcept;

    ViewportTool Tool() const noexcept;
    void SetTool(ViewportTool tool) noexcept;

    const EditorSelection& Selection() const noexcept;
    void SelectDocument() noexcept;
    void SelectLayer(LayerId layerId) noexcept;
    void SelectBone(BoneId boneId) noexcept;
    void SelectMesh(std::size_t meshIndex) noexcept;
    void SelectAnimation(std::size_t animationIndex) noexcept;
    void SelectIkConstraint(std::uint32_t ikId) noexcept;
    void SelectSlot(SlotId slotId) noexcept;
    void SelectSwayConstraint(std::uint32_t swayId) noexcept;
    void SelectPin(std::size_t meshIndex, PinId pinId) noexcept;
    const ImageLayer* FindLayer(LayerId layerId) const noexcept;
    std::optional<std::size_t> FindMeshIndexForLayer(LayerId layerId) const noexcept;
    const Bone* FindBone(BoneId boneId) const noexcept;
    const IkConstraint* FindIkConstraint(std::uint32_t ikId) const noexcept;
    const SwayConstraint* FindSwayConstraint(std::uint32_t swayId) const noexcept;
    const PhysicsConstraint* FindPhysicsConstraint(BoneId boneId) const noexcept;
    const Pin* FindPin(std::size_t meshIndex, PinId pinId) const noexcept;
    bool IsBoneDescendant(BoneId candidateId, BoneId ancestorId) const noexcept;

    EditorPanelVisibility& Panels() noexcept;
    const EditorPanelVisibility& Panels() const noexcept;
    void ResetPanelVisibility() noexcept;

    bool CanUndo() const noexcept;
    bool CanRedo() const noexcept;
    std::string_view UndoLabel() const noexcept;
    std::string_view RedoLabel() const noexcept;
    bool HasUnsavedChanges() const noexcept;
    void MarkSaved() noexcept;
    std::uint64_t DocumentGeneration() const noexcept;

    CommandResult Execute(DocumentCommand command);
    // Reuse normal commands against one draft, then commit the batch as one undo step.
    CommandResult ExecuteBatch(std::string label, const std::function<CommandResult(EditorSession&)>& apply);
    CommandResult SetBackgroundColor(const ColorRgba& color);
    CommandResult SetWorkspaceMode(WorkspaceMode mode);
    CommandResult AddImageLayer(ImageLayer layer);
    CommandResult ImportPsdLayers(std::vector<ImageLayer> importedLayers,
                                  bool updateExistingByName,
                                  PsdApplySummary* summary = nullptr);
    CommandResult ApplyHostLayers(std::vector<ImageLayer> importedLayers,
                                  bool updateExistingByName,
                                  const std::string& label = {},
                                  PsdApplySummary* summary = nullptr,
                                  std::vector<LayerId>* outAddedLayerIds = nullptr);
    CommandResult RemoveImageLayer(LayerId layerId);
    CommandResult SetLayerVisibility(LayerId layerId, bool visible);
    CommandResult SetLayerSolo(LayerId layerId, bool solo);
    CommandResult ClearAllLayerSolo();
    CommandResult SetLayerTrackMatte(LayerId layerId, LayerId matteLayerId, TrackMatteMode mode);
    CommandResult SetLayerMeshWarp(LayerId layerId, MeshWarpGrid grid, std::string label = "网格变形");
    CommandResult SetLayerMeshWarpKeyframe(std::size_t clipIndex,
                                           LayerId layerId,
                                           double timeSeconds,
                                           std::vector<MeshWarpPoint> points,
                                           AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier);
    CommandResult DeleteLayerMeshWarpKeyframe(std::size_t clipIndex, LayerId layerId, double timeSeconds);
    CommandResult SetLayerPosition(LayerId layerId, Vec2 position);
    CommandResult SetLayerScale(LayerId layerId, Vec2 scale);
    CommandResult SetLayerRotation(LayerId layerId, float rotationRadians);
    CommandResult SetLayerTransform(LayerId layerId, Vec2 position, Vec2 scale);
    CommandResult FitLayersToCanvas(std::vector<LayerId> layerIds, float canvasWidth, float canvasHeight);
    CommandResult SetLayerOpacity(LayerId layerId, float opacity);
    CommandResult MoveLayerOrder(LayerId layerId, int delta);
    CommandResult CreateBone(std::string name,
                             BoneId parentId,
                             Transform2D bindTransform,
                             float length,
                             BoneId* createdId = nullptr);
    CommandResult RenameBone(BoneId boneId, std::string newName);
    CommandResult SetBoneTransform(BoneId boneId, Transform2D bindTransform);
    CommandResult SetBoneLength(BoneId boneId, float length);
    CommandResult ReparentBone(BoneId boneId, BoneId newParentId);
    CommandResult DeleteBone(BoneId boneId);
    CommandResult GenerateMeshForLayer(LayerId layerId,
                                       const MeshGenParams& params = {},
                                       std::size_t* outMeshIndex = nullptr);
    CommandResult TraceMeshForLayer(LayerId layerId,
                                    const SpineTraceParams& params = {},
                                    std::size_t* outMeshIndex = nullptr);
    CommandResult ResetMeshToQuadForLayer(LayerId layerId, std::size_t* outMeshIndex = nullptr);
    CommandResult GenerateInteriorMeshVertices(std::size_t meshIndex, float spacingPx = 48.0f);
    CommandResult InsertHullVertex(std::size_t meshIndex, std::size_t edgeIndex, Vec2 canvasPos);
    CommandResult AddMeshVertex(std::size_t meshIndex, Vec2 canvasPos);
    CommandResult MoveMeshVertex(std::size_t meshIndex, std::size_t vertexIndex, Vec2 newCanvasPos);
    CommandResult MoveMeshVerticesDelta(std::size_t meshIndex, std::vector<std::size_t> vertexIndices, Vec2 deltaCanvas);
    CommandResult RemoveMeshVertex(std::size_t meshIndex, std::size_t vertexIndex);
    CommandResult SetMeshDeformationMode(std::size_t meshIndex, DeformationMode mode);
    CommandResult DeleteMesh(std::size_t meshIndex);
    CommandResult AutoWeightLayer(LayerId layerId, std::vector<BoneId> boneIds,
                                  const AutoWeightParams& params = {}, bool subdivide = false);
    CommandResult AutoWeightMesh(std::size_t meshIndex,
                                 std::vector<BoneId> boundBoneIds,
                                 const AutoWeightParams& params = {});
    CommandResult SetMeshVertexWeights(std::size_t meshIndex,
                                       std::vector<std::array<VertexWeight, kMaxVertexWeights>> newWeights,
                                       std::string label = "权重笔刷");
    CommandResult SmoothMeshWeights(std::size_t meshIndex, float strength = 0.5f);
    CommandResult UnbindBoneFromMesh(std::size_t meshIndex, BoneId boneId);
    CommandResult AddPin(std::size_t meshIndex, PinKind kind, Vec2 restPosition, PinId* outId = nullptr);
    CommandResult SetPinProperties(std::size_t meshIndex, Pin pin);
    CommandResult DeletePin(std::size_t meshIndex, PinId pinId);
    CommandResult ResetMeshPinTargets(std::size_t meshIndex);
    CommandResult SetMeshVertexStiffness(std::size_t meshIndex,
                                         std::vector<float> stiffness,
                                         std::string label = "固定区域笔刷");
    CommandResult SetMeshVertexOverlapDepth(std::size_t meshIndex,
                                            std::vector<float> overlapDepth,
                                            std::string label = "重叠层次笔刷");
    CommandResult SetPinKeyframe(std::size_t clipIndex,
                                 std::size_t meshIndex,
                                 PinId pinId,
                                 double timeSeconds,
                                 Vec2 targetPosition,
                                 float rotationRadians,
                                 float scale,
                                 AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier);
    CommandResult DeletePinKeyframe(std::size_t clipIndex,
                                    std::size_t meshIndex,
                                    PinId pinId,
                                    double timeSeconds);
    CommandResult ApplyPinChainAutoSway(std::size_t meshIndex,
                                        PinId rootPinId,
                                        const PinChainSwayConfig& config,
                                        std::vector<PinId> selectedPinIds = {});
    CommandResult ClearMeshPinSway(std::size_t meshIndex);
    CommandResult SetBonePose(BoneId boneId, Transform2D localTransform);
    CommandResult ResetPose();
    CommandResult CreateIkConstraint(std::string name,
                                     std::vector<BoneId> boneIds,
                                     Vec2 targetPosition,
                                     bool bendPositive = true,
                                     std::uint32_t* outId = nullptr);
    CommandResult SetIkTargetPosition(std::uint32_t ikId, Vec2 targetPosition);
    CommandResult SetIkBendDirection(std::uint32_t ikId, bool bendPositive);
    CommandResult SetIkMix(std::uint32_t ikId, float mix);
    CommandResult SetIkEnabled(std::uint32_t ikId, bool enabled);
    CommandResult DeleteIkConstraint(std::uint32_t ikId);
    CommandResult CreateSwayConstraint(std::vector<BoneId> selectedBones);
    CommandResult SetSwayConstraint(SwayConstraint sway);
    CommandResult DeleteSwayConstraint(std::uint32_t swayId);
    CommandResult BakeSwayConstraint(std::uint32_t swayId, double fps, double defaultDuration);
    CommandResult AddPhysicsConstraint(BoneId boneId);
    CommandResult AddPhysicsConstraints(const std::vector<BoneId>& boneIds);
    CommandResult SetPhysicsConstraint(PhysicsConstraint constraint);
    CommandResult ApplyPhysicsChainPreset(const std::vector<BoneId>& boneIds, std::size_t presetIndex);
    CommandResult RemovePhysicsConstraint(BoneId boneId);
    CommandResult SetPhysicsGlobalSettings(PhysicsGlobalSettings globals);
    CommandResult SetPhysicsParamKeyframe(std::size_t clipIndex,
                                          BoneId boneId,
                                          PhysicsParamChannel channel,
                                          double timeSeconds,
                                          float value,
                                          AnimationInterpolation interpolation = AnimationInterpolation::Linear);
    CommandResult DeletePhysicsParamKeyframe(std::size_t clipIndex,
                                             BoneId boneId,
                                             PhysicsParamChannel channel,
                                             double timeSeconds);
    CommandResult TogglePhysicsResetKeyframe(std::size_t clipIndex, BoneId boneId, double timeSeconds);
    CommandResult MoveConstraintOrder(ConstraintKind kind, std::uint32_t targetId, int delta);
    CommandResult RebuildPhysicsCache(std::size_t clipIndex, PhysicsBakeSettings settings);
    static std::size_t BakePhysicsCaches(RigDocument& snapshot, bool looping);
    std::size_t PreparePhysicsCachesForApply(bool looping);
    CommandResult CreateAnimationClip(std::string name,
                                      double durationSeconds = 2.0,
                                      std::size_t* outIndex = nullptr);
    CommandResult RenameAnimationClip(std::size_t clipIndex, std::string newName);
    CommandResult SetAnimationDuration(std::size_t clipIndex, double durationSeconds);
    CommandResult DeleteAnimationClip(std::size_t clipIndex);
    CommandResult SetBoneKeyframe(std::size_t clipIndex,
                                  BoneId boneId,
                                  BoneChannelKind channel,
                                  double timeSeconds,
                                  float value,
                                  AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier);
    CommandResult SetBoneTransformKeyframes(std::size_t clipIndex,
                                            BoneId boneId,
                                            double timeSeconds,
                                            const Transform2D& transform,
                                            bool keyTranslate = true,
                                            bool keyRotate = true,
                                            bool keyScale = true,
                                            AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier);
    CommandResult SetBoneKeyframeCurve(std::size_t clipIndex,
                                       BoneId boneId,
                                       BoneChannelKind channel,
                                       double timeSeconds,
                                       AnimationCurve curve);
    CommandResult MoveBoneKeyframeTime(std::size_t clipIndex,
                                       BoneId boneId,
                                       BoneChannelKind channel,
                                       double oldTimeSeconds,
                                       double newTimeSeconds);
    CommandResult EditBoneKeyframe2D(std::size_t clipIndex,
                                     BoneId boneId,
                                     BoneChannelKind channel,
                                     double oldTimeSeconds,
                                     double newTimeSeconds,
                                     float newValue);
    CommandResult DeleteBoneKeyframe(std::size_t clipIndex,
                                     BoneId boneId,
                                     BoneChannelKind channel,
                                     double timeSeconds);
    CommandResult DeleteAllBoneKeyframesAtTime(std::size_t clipIndex, BoneId boneId, double timeSeconds);
    CommandResult DeleteBoneKeyframes(std::size_t clipIndex, std::vector<BoneKeyframeTarget> keys);
    CommandResult SetLayerKeyframe(std::size_t clipIndex,
                                   LayerId layerId,
                                   LayerChannelKind channel,
                                   double timeSeconds,
                                   float value,
                                   AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier);
    CommandResult SetLayerTransformKeyframes(std::size_t clipIndex,
                                             LayerId layerId,
                                             double timeSeconds,
                                             Vec2 position,
                                             float rotationRadians,
                                             Vec2 scale,
                                             bool keyPosition = true,
                                             bool keyRotation = true,
                                             bool keyScale = true,
                                             AnimationInterpolation interpolation = AnimationInterpolation::CubicBezier);
    CommandResult DeleteLayerKeyframe(std::size_t clipIndex,
                                      LayerId layerId,
                                      LayerChannelKind channel,
                                      double timeSeconds);
    CommandResult DeleteAllLayerKeyframesAtTime(std::size_t clipIndex, LayerId layerId, double timeSeconds);

    // Spine Slot / Skin / Attachment / DrawOrder commands (Undo/Redo supported).
    SlotId CreateSlot(std::string name, BoneId boneId = kNoBone);
    SlotId CreateSlotFromLayer(LayerId layerId, BoneId boneId = kNoBone, std::string skinName = "default");
    CommandResult DeleteSlot(SlotId slotId);
    CommandResult UpdateSlot(const Slot& updated, std::string label = "编辑插槽");
    CommandResult MoveSlotOrder(SlotId slotId, int delta);
    CommandResult CreateSkin(std::string name);
    CommandResult DeleteSkin(std::string name);
    CommandResult SetActiveSkins(std::vector<std::string> skinNames);
    CommandResult SetSkinAttachment(const std::string& skinName,
                                    SlotId slotId,
                                    std::string attachmentName,
                                    Attachment attachment);
    CommandResult RemoveSkinAttachment(const std::string& skinName,
                                       SlotId slotId,
                                       const std::string& attachmentName);
    CommandResult SetSlotAttachmentKeyframe(std::size_t clipIndex,
                                            SlotId slotId,
                                            double timeSeconds,
                                            std::string attachmentName);
    CommandResult DeleteSlotAttachmentKeyframe(std::size_t clipIndex,
                                               SlotId slotId,
                                               double timeSeconds);
    CommandResult SetSlotColorKeyframe(std::size_t clipIndex,
                                       SlotId slotId,
                                       double timeSeconds,
                                       ColorRgba color,
                                       std::optional<ColorRgb> darkColor = std::nullopt);
    CommandResult SetDrawOrderKeyframe(std::size_t clipIndex,
                                       double timeSeconds,
                                       std::vector<DrawOrderOffset> offsets);
    CommandResult DeleteDrawOrderKeyframe(std::size_t clipIndex, double timeSeconds);

    // Spine S2 commands: Bone TransformMode, TransformConstraint, PathConstraint, Events, Deform.
    CommandResult SetBoneTransformMode(BoneId boneId, BoneTransformMode mode);
    std::uint32_t CreateTransformConstraint(std::string name, std::vector<BoneId> boneIds, BoneId targetBoneId);
    CommandResult UpdateTransformConstraint(const TransformConstraint& updated);
    CommandResult DeleteTransformConstraint(std::uint32_t id);
    std::uint32_t CreatePathConstraint(std::string name, std::vector<BoneId> boneIds, SlotId targetSlotId);
    CommandResult UpdatePathConstraint(const PathConstraint& updated);
    CommandResult DeletePathConstraint(std::uint32_t id);
    CommandResult AddEvent(EventData ev);
    CommandResult DeleteEvent(const std::string& name);
    CommandResult SetEventKeyframe(std::size_t clipIndex, EventKeyframe keyframe);
    CommandResult DeleteEventKeyframe(std::size_t clipIndex, const std::string& eventName, double timeSeconds);
    CommandResult SetDeformKeyframe(std::size_t clipIndex,
                                    std::string skinName,
                                    SlotId slotId,
                                    std::string attachmentName,
                                    DeformKeyframe keyframe);

    CommandResult ReplaceDocumentFromBackup(RigDocument restoredDoc, std::string label = "恢复崩溃备份");
    bool Undo() noexcept;
    bool Redo() noexcept;

private:
    void SanitizeSelection() noexcept;

    DocumentHistory history_;
    RigDocument* batchDraft_ = nullptr;
    EditorMode mode_ = EditorMode::Setup;
    ViewportTool tool_ = ViewportTool::Select;
    EditorSelection selection_{};
    EditorPanelVisibility panels_{};
    std::optional<int> stepsFromSave_ = 0;
    std::uint64_t documentGeneration_ = 0;
};
} // namespace aerig
