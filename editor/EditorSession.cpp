#include "EditorSession.h"

#include "ArapDeformer.h"
#include "BoneTransforms.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace aerig
{
namespace
{
constexpr float kColorEpsilon = 1e-5f;
constexpr float kTransformEpsilon = 1e-4f;
constexpr double kPi = 3.14159265358979323846;

bool TransformNearlyEqual(const Transform2D& a, const Transform2D& b) noexcept
{
    return std::fabs(a.translation.x - b.translation.x) <= kTransformEpsilon &&
           std::fabs(a.translation.y - b.translation.y) <= kTransformEpsilon &&
           std::fabs(a.rotationRadians - b.rotationRadians) <= kTransformEpsilon &&
           std::fabs(a.scale.x - b.scale.x) <= kTransformEpsilon &&
           std::fabs(a.scale.y - b.scale.y) <= kTransformEpsilon &&
           std::fabs(a.shearRadians.x - b.shearRadians.x) <= kTransformEpsilon &&
           std::fabs(a.shearRadians.y - b.shearRadians.y) <= kTransformEpsilon;
}

bool TransformIsFinite(const Transform2D& t) noexcept
{
    return std::isfinite(t.translation.x) && std::isfinite(t.translation.y) &&
           std::isfinite(t.rotationRadians) && std::isfinite(t.scale.x) && std::isfinite(t.scale.y) &&
           std::isfinite(t.shearRadians.x) && std::isfinite(t.shearRadians.y);
}

double WrapAnglePi(double angle) noexcept
{
    while (angle > kPi)
    {
        angle -= 2.0 * kPi;
    }
    while (angle < -kPi)
    {
        angle += 2.0 * kPi;
    }
    return angle;
}

Transform2D DecomposeLocalMatrix(const glm::dmat3& m) noexcept
{
    Transform2D out;
    out.translation.x = static_cast<float>(m[2][0]);
    out.translation.y = static_cast<float>(m[2][1]);

    const double ax = m[0][0];
    const double ay = m[0][1];
    const double bx = m[1][0];
    const double by = m[1][1];

    const double sx = std::hypot(ax, ay);
    const double syMag = std::hypot(bx, by);
    const double det = ax * by - ay * bx;
    const double sy = (det < 0.0) ? -syMag : syMag;

    const double rot = (sx > 1e-8) ? std::atan2(ay, ax) : 0.0;
    double shearY = 0.0;
    if (syMag > 1e-8)
    {
        const double yAngle = std::atan2(by, bx);
        const double expectedY = rot + (sy < 0.0 ? -0.5 * kPi : 0.5 * kPi);
        shearY = WrapAnglePi(yAngle - expectedY);
    }

    out.rotationRadians = static_cast<float>(rot);
    out.scale.x = static_cast<float>(sx);
    out.scale.y = static_cast<float>(sy);
    out.shearRadians.x = 0.0f;
    out.shearRadians.y = static_cast<float>(shearY);
    return out;
}

bool IsDescendantInList(const std::vector<Bone>& bones, BoneId candidateId, BoneId ancestorId) noexcept
{
    if (candidateId == kNoBone || ancestorId == kNoBone)
    {
        return false;
    }
    BoneId current = candidateId;
    for (std::size_t steps = 0; steps <= bones.size() && current != kNoBone; ++steps)
    {
        if (current == ancestorId)
        {
            return true;
        }
        BoneId parent = kNoBone;
        for (const Bone& b : bones)
        {
            if (b.id == current)
            {
                parent = b.parentId;
                break;
            }
        }
        current = parent;
    }
    return false;
}

bool ColorNearlyEqual(const ColorRgba& a, const ColorRgba& b) noexcept
{
    return std::fabs(a.r - b.r) <= kColorEpsilon && std::fabs(a.g - b.g) <= kColorEpsilon &&
           std::fabs(a.b - b.b) <= kColorEpsilon && std::fabs(a.a - b.a) <= kColorEpsilon;
}

float Clamp01(float value) noexcept
{
    if (!std::isfinite(value))
    {
        return 0.0f;
    }
    return std::clamp(value, 0.0f, 1.0f);
}

ColorRgba SanitizeColor(const ColorRgba& color) noexcept
{
    return ColorRgba{
        Clamp01(color.r),
        Clamp01(color.g),
        Clamp01(color.b),
        Clamp01(color.a),
    };
}
} // namespace

EditorSession::EditorSession(RigDocument initialDocument, std::size_t undoLimit)
    : history_(std::move(initialDocument), undoLimit)
{
    SanitizeSelection();
}

const RigDocument& EditorSession::Document() const noexcept
{
    return batchDraft_ ? *batchDraft_ : history_.Document();
}

EditorMode EditorSession::Mode() const noexcept
{
    return mode_;
}

void EditorSession::SetMode(EditorMode mode) noexcept
{
    mode_ = mode;
}

void EditorSession::ToggleMode() noexcept
{
    mode_ = (mode_ == EditorMode::Setup) ? EditorMode::Animate : EditorMode::Setup;
}

ViewportTool EditorSession::Tool() const noexcept
{
    return tool_;
}

void EditorSession::SetTool(ViewportTool tool) noexcept
{
    tool_ = tool;
}

const EditorSelection& EditorSession::Selection() const noexcept
{
    return selection_;
}

void EditorSession::SelectDocument() noexcept
{
    selection_ = EditorSelection{};
}

void EditorSession::SelectLayer(LayerId layerId) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::Layer;
    selection_.layerId = layerId;
    SanitizeSelection();
}

void EditorSession::SelectBone(BoneId boneId) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::Bone;
    selection_.boneId = boneId;
    SanitizeSelection();
}

void EditorSession::SelectMesh(std::size_t meshIndex) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::Mesh;
    selection_.index = meshIndex;
    SanitizeSelection();
}

void EditorSession::SelectAnimation(std::size_t animationIndex) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::Animation;
    selection_.index = animationIndex;
    SanitizeSelection();
}

void EditorSession::SelectIkConstraint(std::uint32_t ikId) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::IkConstraint;
    selection_.ikId = ikId;
    SanitizeSelection();
}

const ImageLayer* EditorSession::FindLayer(LayerId layerId) const noexcept
{
    const auto& layers = Document().layers;
    for (const ImageLayer& layer : layers)
    {
        if (layer.id != kNoLayer && layer.id == layerId)
        {
            return &layer;
        }
    }
    return nullptr;
}

std::optional<std::size_t> EditorSession::FindMeshIndexForLayer(LayerId layerId) const noexcept
{
    if (layerId == kNoLayer)
    {
        return std::nullopt;
    }
    const auto& meshes = Document().meshes;
    for (std::size_t i = 0; i < meshes.size(); ++i)
    {
        if (meshes[i].layerId == layerId)
        {
            return i;
        }
    }
    return std::nullopt;
}

const Bone* EditorSession::FindBone(BoneId boneId) const noexcept
{
    const auto& bones = Document().bones;
    for (const Bone& bone : bones)
    {
        if (bone.id != kNoBone && bone.id == boneId)
        {
            return &bone;
        }
    }
    return nullptr;
}

const IkConstraint* EditorSession::FindIkConstraint(std::uint32_t ikId) const noexcept
{
    if (ikId == 0)
    {
        return nullptr;
    }
    const auto& iks = Document().ikConstraints;
    for (const IkConstraint& ik : iks)
    {
        if (ik.id == ikId)
        {
            return &ik;
        }
    }
    return nullptr;
}

bool EditorSession::IsBoneDescendant(BoneId candidateId, BoneId ancestorId) const noexcept
{
    return IsDescendantInList(Document().bones, candidateId, ancestorId);
}

EditorPanelVisibility& EditorSession::Panels() noexcept
{
    return panels_;
}

const EditorPanelVisibility& EditorSession::Panels() const noexcept
{
    return panels_;
}

void EditorSession::ResetPanelVisibility() noexcept
{
    panels_ = EditorPanelVisibility{};
}

bool EditorSession::CanUndo() const noexcept
{
    return history_.CanUndo();
}

bool EditorSession::CanRedo() const noexcept
{
    return history_.CanRedo();
}

std::string_view EditorSession::UndoLabel() const noexcept
{
    return history_.UndoLabel();
}

std::string_view EditorSession::RedoLabel() const noexcept
{
    return history_.RedoLabel();
}

bool EditorSession::HasUnsavedChanges() const noexcept
{
    return !stepsFromSave_.has_value() || *stepsFromSave_ != 0;
}

void EditorSession::MarkSaved() noexcept
{
    stepsFromSave_ = 0;
}

std::uint64_t EditorSession::DocumentGeneration() const noexcept
{
    return documentGeneration_;
}

CommandResult EditorSession::ExecuteBatch(std::string label, const std::function<CommandResult(EditorSession&)>& apply)
{
    if (batchDraft_ || !apply)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{std::move(label), [&](RigDocument& draft) {
        EditorSession staged;
        staged.batchDraft_ = &draft;
        staged.mode_ = mode_;
        return apply(staged);
    }});
}

namespace
{
constexpr double kLayerKeyEpsilon = 1e-4;

AnimationChannel& LayerChannelRef(LayerAnimationTrack& track, LayerChannelKind channel) noexcept
{
    switch (channel)
    {
        case LayerChannelKind::PositionX: return track.position.x;
        case LayerChannelKind::PositionY: return track.position.y;
        case LayerChannelKind::Rotation: return track.rotationRadians;
        case LayerChannelKind::ScaleX: return track.scale.x;
        case LayerChannelKind::ScaleY: return track.scale.y;
    }
    return track.position.x;
}

void UpsertLayerChannelKey(AnimationChannel& ch, double timeSeconds, float value, AnimationInterpolation interp)
{
    for (AnimationKeyframe& key : ch)
    {
        if (std::abs(key.timeSeconds - timeSeconds) <= kLayerKeyEpsilon)
        {
            key.value = value;
            key.outgoing.interpolation = interp;
            return;
        }
    }
    AnimationCurve curve;
    curve.interpolation = interp;
    ch.push_back({timeSeconds, value, curve});
    std::ranges::sort(ch, {}, &AnimationKeyframe::timeSeconds);
}

bool EraseLayerChannelKey(AnimationChannel& ch, double timeSeconds)
{
    const auto removed = std::erase_if(ch, [timeSeconds](const AnimationKeyframe& k) {
        return std::abs(k.timeSeconds - timeSeconds) <= kLayerKeyEpsilon;
    });
    return removed > 0;
}

bool IsLayerTrackEmpty(const LayerAnimationTrack& t) noexcept
{
    return t.position.x.empty() && t.position.y.empty() && t.rotationRadians.empty() &&
           t.scale.x.empty() && t.scale.y.empty();
}
} // namespace

CommandResult EditorSession::SetLayerKeyframe(std::size_t clipIndex,
                                              LayerId layerId,
                                              LayerChannelKind channel,
                                              double timeSeconds,
                                              float value,
                                              AnimationInterpolation interpolation)
{
    const auto& doc = Document();
    if (clipIndex >= doc.animations.size() || FindLayer(layerId) == nullptr ||
        !std::isfinite(timeSeconds) || timeSeconds < 0.0 ||
        timeSeconds > doc.animations[clipIndex].durationSeconds || !std::isfinite(value))
    {
        return CommandResult::Rejected;
    }
    if ((channel == LayerChannelKind::ScaleX || channel == LayerChannelKind::ScaleY) && value <= 0.0f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "图层关键帧",
        .apply = [clipIndex, layerId, channel, timeSeconds, value, interpolation](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].layerTracks;
            auto it = std::ranges::find_if(tracks, [layerId](const LayerAnimationTrack& t) {
                return t.layerId == layerId;
            });
            if (it == tracks.end())
            {
                tracks.push_back({.layerId = layerId});
                it = tracks.end() - 1;
            }
            const auto before = *it;
            UpsertLayerChannelKey(LayerChannelRef(*it, channel), timeSeconds, value, interpolation);
            return (*it == before) ? CommandResult::NoChange : CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetLayerTransformKeyframes(std::size_t clipIndex,
                                                        LayerId layerId,
                                                        double timeSeconds,
                                                        Vec2 position,
                                                        float rotationRadians,
                                                        Vec2 scale,
                                                        bool keyPosition,
                                                        bool keyRotation,
                                                        bool keyScale,
                                                        AnimationInterpolation interpolation)
{
    const auto& doc = Document();
    if ((!keyPosition && !keyRotation && !keyScale) || clipIndex >= doc.animations.size() ||
        FindLayer(layerId) == nullptr || !std::isfinite(timeSeconds) || timeSeconds < 0.0 ||
        timeSeconds > doc.animations[clipIndex].durationSeconds ||
        !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(rotationRadians) ||
        !std::isfinite(scale.x) || !std::isfinite(scale.y) || scale.x <= 0.0f || scale.y <= 0.0f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "图层变换关键帧",
        .apply = [clipIndex, layerId, timeSeconds, position, rotationRadians, scale, keyPosition, keyRotation,
                  keyScale, interpolation](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].layerTracks;
            auto it = std::ranges::find_if(tracks, [layerId](const LayerAnimationTrack& t) {
                return t.layerId == layerId;
            });
            if (it == tracks.end())
            {
                tracks.push_back({.layerId = layerId});
                it = tracks.end() - 1;
            }
            const auto before = *it;
            if (keyPosition)
            {
                UpsertLayerChannelKey(it->position.x, timeSeconds, position.x, interpolation);
                UpsertLayerChannelKey(it->position.y, timeSeconds, position.y, interpolation);
            }
            if (keyRotation)
            {
                UpsertLayerChannelKey(it->rotationRadians, timeSeconds, rotationRadians, interpolation);
            }
            if (keyScale)
            {
                UpsertLayerChannelKey(it->scale.x, timeSeconds, scale.x, interpolation);
                UpsertLayerChannelKey(it->scale.y, timeSeconds, scale.y, interpolation);
            }
            return (*it == before) ? CommandResult::NoChange : CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteLayerKeyframe(std::size_t clipIndex,
                                                 LayerId layerId,
                                                 LayerChannelKind channel,
                                                 double timeSeconds)
{
    if (clipIndex >= Document().animations.size() || !std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除图层关键帧",
        .apply = [clipIndex, layerId, channel, timeSeconds](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].layerTracks;
            auto it = std::ranges::find_if(tracks, [layerId](const LayerAnimationTrack& t) {
                return t.layerId == layerId;
            });
            if (it == tracks.end())
            {
                return CommandResult::NoChange;
            }
            if (!EraseLayerChannelKey(LayerChannelRef(*it, channel), timeSeconds))
            {
                return CommandResult::NoChange;
            }
            if (IsLayerTrackEmpty(*it))
            {
                tracks.erase(it);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteAllLayerKeyframesAtTime(std::size_t clipIndex, LayerId layerId, double timeSeconds)
{
    if (clipIndex >= Document().animations.size() || !std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除图层关键帧",
        .apply = [clipIndex, layerId, timeSeconds](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].layerTracks;
            auto it = std::ranges::find_if(tracks, [layerId](const LayerAnimationTrack& t) {
                return t.layerId == layerId;
            });
            if (it == tracks.end())
            {
                return CommandResult::NoChange;
            }
            bool changed = false;
            changed |= EraseLayerChannelKey(it->position.x, timeSeconds);
            changed |= EraseLayerChannelKey(it->position.y, timeSeconds);
            changed |= EraseLayerChannelKey(it->rotationRadians, timeSeconds);
            changed |= EraseLayerChannelKey(it->scale.x, timeSeconds);
            changed |= EraseLayerChannelKey(it->scale.y, timeSeconds);
            if (!changed)
            {
                return CommandResult::NoChange;
            }
            if (IsLayerTrackEmpty(*it))
            {
                tracks.erase(it);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::ReplaceDocumentFromBackup(RigDocument restoredDoc, std::string label)
{
    return Execute(DocumentCommand{std::move(label), [doc = std::move(restoredDoc)](RigDocument& draft) mutable {
        draft = std::move(doc);
        return CommandResult::Applied;
    }});
}

CommandResult EditorSession::Execute(DocumentCommand command)
{
    if (batchDraft_)
    {
        return command.apply ? command.apply(*batchDraft_) : CommandResult::Rejected;
    }
    if ((!Document().physicsCaches.empty() || !Document().pinPhysicsCaches.empty()) && command.apply)
    {
        command.apply = [apply = std::move(command.apply), &before = Document()](RigDocument& draft) {
            const auto result = apply(draft);
            if (result == CommandResult::Applied)
            {
                const bool rigChanged =
                    draft.bones != before.bones || draft.swayConstraints != before.swayConstraints ||
                    draft.ikConstraints != before.ikConstraints ||
                    draft.physicsConstraints != before.physicsConstraints ||
                    draft.physicsGlobals != before.physicsGlobals ||
                    draft.constraintOrder != before.constraintOrder;
                if (!draft.physicsCaches.empty())
                {
                    if (rigChanged)
                    {
                        draft.physicsCaches.clear();
                    }
                    else
                    {
                        std::erase_if(draft.physicsCaches, [&](const auto& cache) {
                            if (!cache)
                            {
                                return true;
                            }
                            const auto i = cache->clipIndex;
                            return i >= draft.animations.size() || i >= before.animations.size() ||
                                   draft.animations[i] != before.animations[i];
                        });
                    }
                }
                if (!draft.pinPhysicsCaches.empty())
                {
                    if (rigChanged || draft.meshes != before.meshes)
                    {
                        draft.pinPhysicsCaches.clear();
                    }
                    else
                    {
                        std::erase_if(draft.pinPhysicsCaches, [&](const auto& cache) {
                            if (!cache)
                            {
                                return true;
                            }
                            const auto i = cache->clipIndex;
                            return i >= draft.animations.size() || i >= before.animations.size() ||
                                   draft.animations[i] != before.animations[i];
                        });
                    }
                }
            }
            return result;
        };
    }
    const CommandResult result = history_.Execute(std::move(command));
    if (result == CommandResult::Applied)
    {
        if (stepsFromSave_.has_value())
        {
            if (*stepsFromSave_ < 0)
            {
                stepsFromSave_.reset();
            }
            else
            {
                *stepsFromSave_ += 1;
            }
        }
        ++documentGeneration_;
        SanitizeSelection();
    }
    return result;
}

CommandResult EditorSession::SetBackgroundColor(const ColorRgba& color)
{
    const ColorRgba sanitized = SanitizeColor(color);
    return Execute(DocumentCommand{
        .label = "修改背景颜色",
        .apply = [sanitized](RigDocument& draft) -> CommandResult {
            if (ColorNearlyEqual(draft.color, sanitized))
            {
                return CommandResult::NoChange;
            }
            draft.color = sanitized;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::AddImageLayer(ImageLayer layer)
{
    const std::uint64_t expectedBytes =
        static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
    if (layer.width == 0 || layer.height == 0 || expectedBytes != static_cast<std::uint64_t>(layer.rgbaPixels.size()))
    {
        return CommandResult::Rejected;
    }

    layer.opacity = Clamp01(layer.opacity);
    if (!std::isfinite(layer.position.x) || !std::isfinite(layer.position.y))
    {
        layer.position = Vec2{};
    }

    LayerId assignedId = layer.id;
    const CommandResult res = Execute(DocumentCommand{
        .label = "导入图像图层",
        .apply = [layer = std::move(layer), &assignedId](RigDocument& draft) mutable -> CommandResult {
            if (layer.id == kNoLayer)
            {
                LayerId maxId = 0;
                for (const ImageLayer& existing : draft.layers)
                {
                    maxId = std::max(maxId, existing.id);
                }
                layer.id = maxId + 1;
            }
            else
            {
                const bool duplicate = std::any_of(draft.layers.begin(), draft.layers.end(), [&](const ImageLayer& e) {
                    return e.id == layer.id;
                });
                if (duplicate)
                {
                    return CommandResult::Rejected;
                }
            }
            assignedId = layer.id;
            draft.layers.push_back(std::move(layer));
            return CommandResult::Applied;
        },
    });
    if (res == CommandResult::Applied && assignedId != kNoLayer)
    {
        SelectLayer(assignedId);
    }
    return res;
}

CommandResult EditorSession::ImportPsdLayers(std::vector<ImageLayer> importedLayers,
                                             bool updateExistingByName,
                                             PsdApplySummary* summary)
{
    if (summary != nullptr)
    {
        *summary = PsdApplySummary{};
    }
    if (importedLayers.empty())
    {
        return CommandResult::NoChange;
    }

    for (ImageLayer& layer : importedLayers)
    {
        const std::uint64_t expectedBytes =
            static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
        if (layer.width == 0 || layer.height == 0 ||
            expectedBytes != static_cast<std::uint64_t>(layer.rgbaPixels.size()))
        {
            return CommandResult::Rejected;
        }
        layer.opacity = Clamp01(layer.opacity);
        if (!std::isfinite(layer.position.x) || !std::isfinite(layer.position.y))
        {
            layer.position = Vec2{};
        }
    }

    LayerId lastTouchedId = kNoLayer;
    PsdApplySummary localSummary;

    const CommandResult res = Execute(DocumentCommand{
        .label = updateExistingByName ? "重新导入 PSD" : "导入 PSD",
        .apply = [imported = std::move(importedLayers),
                  updateExistingByName,
                  &lastTouchedId,
                  &localSummary](RigDocument& draft) mutable -> CommandResult {
            LayerId maxId = 0;
            for (const ImageLayer& existing : draft.layers)
            {
                maxId = std::max(maxId, existing.id);
            }

            std::vector<bool> matchedExisting(draft.layers.size(), false);
            for (ImageLayer& incoming : imported)
            {
                bool updated = false;
                if (updateExistingByName && !incoming.name.empty())
                {
                    for (std::size_t i = 0; i < draft.layers.size(); ++i)
                    {
                        if (!matchedExisting[i] && draft.layers[i].name == incoming.name)
                        {
                            // 按名称匹配更新像素与尺寸，保留用户已调整的位置、可见性、不透明度与顺序。
                            draft.layers[i].width = incoming.width;
                            draft.layers[i].height = incoming.height;
                            draft.layers[i].rgbaPixels = std::move(incoming.rgbaPixels);
                            matchedExisting[i] = true;
                            lastTouchedId = draft.layers[i].id;
                            ++localSummary.updatedCount;
                            updated = true;
                            break;
                        }
                    }
                }

                if (!updated)
                {
                    incoming.id = ++maxId;
                    lastTouchedId = incoming.id;
                    draft.layers.push_back(std::move(incoming));
                    ++localSummary.addedCount;
                }
            }

            if (localSummary.addedCount == 0 && localSummary.updatedCount == 0)
            {
                return CommandResult::NoChange;
            }
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied)
    {
        if (summary != nullptr)
        {
            *summary = localSummary;
        }
        if (lastTouchedId != kNoLayer)
        {
            SelectLayer(lastTouchedId);
        }
    }
    return res;
}

CommandResult EditorSession::ApplyHostLayers(std::vector<ImageLayer> importedLayers,
                                             bool updateExistingByName,
                                             const std::string& label,
                                             PsdApplySummary* summary,
                                             std::vector<LayerId>* outAddedLayerIds)
{
    if (summary != nullptr)
    {
        *summary = PsdApplySummary{};
    }
    if (outAddedLayerIds != nullptr)
    {
        outAddedLayerIds->clear();
    }
    if (importedLayers.empty())
    {
        return CommandResult::NoChange;
    }

    for (ImageLayer& layer : importedLayers)
    {
        const std::uint64_t expectedBytes =
            static_cast<std::uint64_t>(layer.width) * static_cast<std::uint64_t>(layer.height) * 4ull;
        if (layer.width == 0 || layer.height == 0 ||
            expectedBytes != static_cast<std::uint64_t>(layer.rgbaPixels.size()))
        {
            return CommandResult::Rejected;
        }
        layer.opacity = Clamp01(layer.opacity);
        if (!std::isfinite(layer.position.x) || !std::isfinite(layer.position.y))
        {
            layer.position = Vec2{};
        }
        if (!std::isfinite(layer.scale.x) || !std::isfinite(layer.scale.y) ||
            layer.scale.x <= 1e-4f || layer.scale.y <= 1e-4f)
        {
            layer.scale = Vec2{1.0f, 1.0f};
        }
        if (!std::isfinite(layer.rotationRadians))
        {
            layer.rotationRadians = 0.0f;
        }
    }

    LayerId lastTouchedId = kNoLayer;
    PsdApplySummary localSummary;
    std::vector<LayerId> addedIds;
    const std::string cmdLabel =
        !label.empty() ? label : (updateExistingByName ? "刷新 AE 预合成图层" : "导入 AE 预合成图层");

    const CommandResult res = Execute(DocumentCommand{
        .label = cmdLabel,
        .apply = [imported = std::move(importedLayers),
                  updateExistingByName,
                  &lastTouchedId,
                  &localSummary,
                  &addedIds](RigDocument& draft) mutable -> CommandResult {
            LayerId maxId = 0;
            for (const ImageLayer& existing : draft.layers)
            {
                maxId = std::max(maxId, existing.id);
            }

            const std::size_t existingLayerCount = draft.layers.size();
            std::vector<bool> matchedExisting(existingLayerCount, false);
            for (ImageLayer& incoming : imported)
            {
                bool updated = false;
                if (updateExistingByName && !incoming.name.empty())
                {
                    for (std::size_t i = 0; i < existingLayerCount; ++i)
                    {
                        if (!matchedExisting[i] && draft.layers[i].name == incoming.name)
                        {
                            ImageLayer& existing = draft.layers[i];
                            const std::uint32_t oldW = existing.width;
                            const std::uint32_t oldH = existing.height;
                            const Vec2 oldPos = existing.position;
                            const Vec2 oldScale = existing.scale;
                            const bool boundsChanged =
                                (oldW != incoming.width || oldH != incoming.height ||
                                 std::fabs(oldPos.x - incoming.position.x) > 0.5f ||
                                 std::fabs(oldPos.y - incoming.position.y) > 0.5f);

                            existing.width = incoming.width;
                            existing.height = incoming.height;
                            existing.rgbaPixels = std::move(incoming.rgbaPixels);

                            if (boundsChanged)
                            {
                                // 若用户未手动改过图层缩放，直接对齐 AE 画布坐标；否则按中心对齐，避免加发光/阴影后画面偏移。
                                if (std::fabs(oldScale.x - incoming.scale.x) < 1e-3f &&
                                    std::fabs(oldScale.y - incoming.scale.y) < 1e-3f)
                                {
                                    existing.position = incoming.position;
                                }
                                else
                                {
                                    const float oldCenterX = oldPos.x + static_cast<float>(oldW) * oldScale.x * 0.5f;
                                    const float oldCenterY = oldPos.y + static_cast<float>(oldH) * oldScale.y * 0.5f;
                                    existing.position.x =
                                        oldCenterX - static_cast<float>(existing.width) * oldScale.x * 0.5f;
                                    existing.position.y =
                                        oldCenterY - static_cast<float>(existing.height) * oldScale.y * 0.5f;
                                }

                                // 若该图层已绑定网格：自动按新像素范围（含发光/描边/投影光晕）重建外扩网格，
                                // 并将原网格的骨骼权重、刚度、重叠深度及全部图钉无损迁移到新网格上。
                                for (Mesh& boundMesh : draft.meshes)
                                {
                                    if (boundMesh.layerId != existing.id || boundMesh.vertices.empty())
                                    {
                                        continue;
                                    }
                                    const Mesh oldMesh = boundMesh;
                                    std::optional<Mesh> regen;
                                    if (oldMesh.vertices.size() == 4u && oldMesh.hullVertexCount == 4u)
                                    {
                                        regen = CreateQuadMeshForImageLayer(existing);
                                    }
                                    else
                                    {
                                        MeshGenParams params;
                                        params.alphaThreshold = 4; // 低阈值确保半透明发光光晕被完整包进网格
                                        params.generateInteriorPoints =
                                            (oldMesh.vertices.size() > oldMesh.hullVertexCount);
                                        regen = GenerateMeshFromImageLayer(existing, params);
                                    }

                                    if (regen.has_value() && !regen->vertices.empty())
                                    {
                                        Mesh newMesh = std::move(*regen);
                                        newMesh.name = oldMesh.name;
                                        newMesh.layerId = oldMesh.layerId;
                                        newMesh.deformationMode = oldMesh.deformationMode;
                                        newMesh.pins = oldMesh.pins;

                                        // 空间最近 3 点反距离加权迁移骨骼权重、刚度与重叠深度
                                        const bool hasOldStiff = oldMesh.vertexStiffness.size() == oldMesh.vertices.size();
                                        const bool hasOldOverlap = oldMesh.vertexOverlapDepth.size() == oldMesh.vertices.size();
                                        if (hasOldStiff) newMesh.vertexStiffness.assign(newMesh.vertices.size(), 1.0f);
                                        if (hasOldOverlap) newMesh.vertexOverlapDepth.assign(newMesh.vertices.size(), 0.0f);
                                        for (std::size_t ni = 0; ni < newMesh.vertices.size(); ++ni)
                                        {
                                            Vertex& nv = newMesh.vertices[ni];
                                            struct Neighbor
                                            {
                                                std::size_t idx = 0;
                                                float distSq = std::numeric_limits<float>::infinity();
                                            };
                                            Neighbor best[3];
                                            for (std::size_t oi = 0; oi < oldMesh.vertices.size(); ++oi)
                                            {
                                                const float dx = nv.position.x - oldMesh.vertices[oi].position.x;
                                                const float dy = nv.position.y - oldMesh.vertices[oi].position.y;
                                                const float d2 = dx * dx + dy * dy;
                                                if (d2 < best[2].distSq)
                                                {
                                                    best[2] = Neighbor{oi, d2};
                                                    if (best[2].distSq < best[1].distSq) std::swap(best[2], best[1]);
                                                    if (best[1].distSq < best[0].distSq) std::swap(best[1], best[0]);
                                                }
                                            }
                                            if (best[0].distSq < 1e-4f)
                                            {
                                                const std::size_t oi = best[0].idx;
                                                nv.weights = oldMesh.vertices[oi].weights;
                                                if (hasOldStiff) newMesh.vertexStiffness[ni] = oldMesh.vertexStiffness[oi];
                                                if (hasOldOverlap) newMesh.vertexOverlapDepth[ni] = oldMesh.vertexOverlapDepth[oi];
                                            }
                                            else
                                            {
                                                float wSum = 0.0f;
                                                float stiffAcc = 0.0f;
                                                float overlapAcc = 0.0f;
                                                std::vector<std::pair<BoneId, float>> boneAcc;
                                                for (const Neighbor& nb : best)
                                                {
                                                    if (!std::isfinite(nb.distSq))
                                                    {
                                                        continue;
                                                    }
                                                    const float invW = 1.0f / (std::sqrt(nb.distSq) + 1.0f);
                                                    wSum += invW;
                                                    const Vertex& src = oldMesh.vertices[nb.idx];
                                                    if (hasOldStiff) stiffAcc += oldMesh.vertexStiffness[nb.idx] * invW;
                                                    if (hasOldOverlap) overlapAcc += oldMesh.vertexOverlapDepth[nb.idx] * invW;
                                                    for (const VertexWeight& vw : src.weights)
                                                    {
                                                        if (vw.boneId == kNoBone || vw.weight <= 0.0f)
                                                        {
                                                            continue;
                                                        }
                                                        auto it = std::ranges::find(
                                                            boneAcc, vw.boneId, &std::pair<BoneId, float>::first);
                                                        if (it != boneAcc.end())
                                                        {
                                                            it->second += vw.weight * invW;
                                                        }
                                                        else
                                                        {
                                                            boneAcc.emplace_back(vw.boneId, vw.weight * invW);
                                                        }
                                                    }
                                                }
                                                if (wSum > 0.0f)
                                                {
                                                    if (hasOldStiff) newMesh.vertexStiffness[ni] = stiffAcc / wSum;
                                                    if (hasOldOverlap) newMesh.vertexOverlapDepth[ni] = overlapAcc / wSum;
                                                }
                                                std::sort(boneAcc.begin(), boneAcc.end(),
                                                          [](const auto& a, const auto& b) { return a.second > b.second; });
                                                nv.weights = {};
                                                float totalBoneW = 0.0f;
                                                const std::size_t take = std::min(boneAcc.size(), kMaxVertexWeights);
                                                for (std::size_t k = 0; k < take; ++k)
                                                {
                                                    totalBoneW += boneAcc[k].second;
                                                }
                                                if (totalBoneW > 1e-6f)
                                                {
                                                    for (std::size_t k = 0; k < take; ++k)
                                                    {
                                                        nv.weights[k] = VertexWeight{
                                                            boneAcc[k].first, boneAcc[k].second / totalBoneW};
                                                    }
                                                }
                                            }
                                        }
                                        boundMesh = std::move(newMesh);
                                    }
                                    else
                                    {
                                        // 兜底：至少重投影 UV，避免原角色本体缩小错位
                                        for (Vertex& v : boundMesh.vertices)
                                        {
                                            v.uv = ComputeVertexUvForLayer(v.position, existing);
                                        }
                                    }
                                }
                            }

                            matchedExisting[i] = true;
                            lastTouchedId = existing.id;
                            ++localSummary.updatedCount;
                            updated = true;
                            break;
                        }
                    }
                }

                if (!updated)
                {
                    incoming.id = ++maxId;
                    lastTouchedId = incoming.id;
                    addedIds.push_back(incoming.id);
                    draft.layers.push_back(std::move(incoming));
                    ++localSummary.addedCount;
                }
            }

            if (localSummary.addedCount == 0 && localSummary.updatedCount == 0)
            {
                return CommandResult::NoChange;
            }
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied)
    {
        if (summary != nullptr)
        {
            *summary = localSummary;
        }
        if (outAddedLayerIds != nullptr)
        {
            *outAddedLayerIds = std::move(addedIds);
        }
        if (lastTouchedId != kNoLayer)
        {
            SelectLayer(lastTouchedId);
        }
    }
    return res;
}

CommandResult EditorSession::RemoveImageLayer(LayerId layerId)
{
    return Execute(DocumentCommand{
        .label = "删除图像图层",
        .apply = [layerId](RigDocument& draft) -> CommandResult {
            const auto it = std::find_if(draft.layers.begin(), draft.layers.end(), [layerId](const ImageLayer& l) {
                return l.id == layerId;
            });
            if (it == draft.layers.end())
            {
                return CommandResult::NoChange;
            }
            draft.layers.erase(it);
            for (ImageLayer& remaining : draft.layers)
            {
                if (remaining.matteLayerId == layerId)
                {
                    remaining.matteLayerId = kNoLayer;
                    remaining.matteMode = TrackMatteMode::None;
                }
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetLayerVisibility(LayerId layerId, bool visible)
{
    return Execute(DocumentCommand{
        .label = visible ? "显示图层" : "隐藏图层",
        .apply = [layerId, visible](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (layer.visible == visible)
                    {
                        return CommandResult::NoChange;
                    }
                    layer.visible = visible;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetLayerSolo(LayerId layerId, bool solo)
{
    return Execute(DocumentCommand{
        .label = solo ? "独显图层" : "取消独显图层",
        .apply = [layerId, solo](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (layer.solo == solo)
                    {
                        return CommandResult::NoChange;
                    }
                    layer.solo = solo;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::ClearAllLayerSolo()
{
    return Execute(DocumentCommand{
        .label = "取消全部独显",
        .apply = [](RigDocument& draft) -> CommandResult {
            bool changed = false;
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.solo)
                {
                    layer.solo = false;
                    changed = true;
                }
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::SetWorkspaceMode(WorkspaceMode mode)
{
    return Execute(DocumentCommand{
        .label = (mode == WorkspaceMode::PinOnly) ? "切换到人偶图钉模式" : "切换到完整骨骼模式",
        .apply = [mode](RigDocument& draft) -> CommandResult {
            if (draft.workspaceMode == mode)
            {
                return CommandResult::NoChange;
            }
            draft.workspaceMode = mode;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetLayerTrackMatte(LayerId layerId, LayerId matteLayerId, TrackMatteMode mode)
{
    if (mode == TrackMatteMode::None || matteLayerId == kNoLayer)
    {
        matteLayerId = kNoLayer;
        mode = TrackMatteMode::None;
    }
    if (matteLayerId == layerId && matteLayerId != kNoLayer)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = (mode == TrackMatteMode::None) ? "清除图层遮罩" : "设置图层遮罩",
        .apply = [layerId, matteLayerId, mode](RigDocument& draft) -> CommandResult {
            if (matteLayerId != kNoLayer)
            {
                const bool matteExists = std::ranges::any_of(
                    draft.layers, [&](const ImageLayer& l) { return l.id == matteLayerId; });
                if (!matteExists)
                {
                    return CommandResult::Rejected;
                }
            }
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (layer.matteLayerId == matteLayerId && layer.matteMode == mode)
                    {
                        return CommandResult::NoChange;
                    }
                    layer.matteLayerId = matteLayerId;
                    layer.matteMode = mode;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetLayerMeshWarp(LayerId layerId, MeshWarpGrid grid, std::string label)
{
    return Execute(DocumentCommand{
        .label = label.empty() ? "网格变形" : std::move(label),
        .apply = [layerId, grid = std::move(grid)](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (layer.meshWarp == grid)
                    {
                        return CommandResult::NoChange;
                    }
                    const bool dimsChanged =
                        (layer.meshWarp.rows != grid.rows || layer.meshWarp.columns != grid.columns);
                    layer.meshWarp = grid;
                    if (dimsChanged)
                    {
                        // 网格行列数变化后，清除旧尺寸的网格变形关键帧以防点数不匹配。
                        for (AnimationClip& clip : draft.animations)
                        {
                            for (LayerAnimationTrack& tr : clip.layerTracks)
                            {
                                if (tr.layerId == layerId)
                                {
                                    tr.meshWarpKeys.clear();
                                }
                            }
                        }
                    }
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetLayerMeshWarpKeyframe(std::size_t clipIndex,
                                                      LayerId layerId,
                                                      double timeSeconds,
                                                      std::vector<MeshWarpPoint> points,
                                                      AnimationInterpolation interpolation)
{
    if (!std::isfinite(timeSeconds) || timeSeconds < 0.0 || points.empty())
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "网格变形关键帧",
        .apply = [clipIndex, layerId, timeSeconds, points = std::move(points),
                  interpolation](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            const ImageLayer* layer = nullptr;
            for (const ImageLayer& l : draft.layers)
            {
                if (l.id == layerId)
                {
                    layer = &l;
                    break;
                }
            }
            if (layer == nullptr)
            {
                return CommandResult::Rejected;
            }
            AnimationClip& clip = draft.animations[clipIndex];
            LayerAnimationTrack* track = nullptr;
            for (LayerAnimationTrack& tr : clip.layerTracks)
            {
                if (tr.layerId == layerId)
                {
                    track = &tr;
                    break;
                }
            }
            if (track == nullptr)
            {
                clip.layerTracks.push_back(LayerAnimationTrack{.layerId = layerId});
                track = &clip.layerTracks.back();
            }
            for (MeshWarpKeyframe& kf : track->meshWarpKeys)
            {
                if (std::fabs(kf.timeSeconds - timeSeconds) <= 1e-4)
                {
                    kf.timeSeconds = timeSeconds;
                    kf.points = points;
                    kf.interpolation = interpolation;
                    return CommandResult::Applied;
                }
            }
            track->meshWarpKeys.push_back(MeshWarpKeyframe{timeSeconds, points, interpolation});
            std::sort(track->meshWarpKeys.begin(), track->meshWarpKeys.end(),
                      [](const MeshWarpKeyframe& a, const MeshWarpKeyframe& b) {
                          return a.timeSeconds < b.timeSeconds;
                      });
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteLayerMeshWarpKeyframe(std::size_t clipIndex, LayerId layerId, double timeSeconds)
{
    return Execute(DocumentCommand{
        .label = "删除网格变形关键帧",
        .apply = [clipIndex, layerId, timeSeconds](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            for (LayerAnimationTrack& tr : draft.animations[clipIndex].layerTracks)
            {
                if (tr.layerId == layerId)
                {
                    const auto oldSize = tr.meshWarpKeys.size();
                    std::erase_if(tr.meshWarpKeys, [&](const MeshWarpKeyframe& kf) {
                        return std::fabs(kf.timeSeconds - timeSeconds) <= 1e-4;
                    });
                    return tr.meshWarpKeys.size() != oldSize ? CommandResult::Applied : CommandResult::NoChange;
                }
            }
            return CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::SetLayerPosition(LayerId layerId, Vec2 position)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "移动图层位置",
        .apply = [layerId, position](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (std::fabs(layer.position.x - position.x) <= 1e-4f &&
                        std::fabs(layer.position.y - position.y) <= 1e-4f)
                    {
                        return CommandResult::NoChange;
                    }
                    const float dx = position.x - layer.position.x;
                    const float dy = position.y - layer.position.y;
                    layer.position = position;
                    for (Mesh& mesh : draft.meshes)
                    {
                        if (mesh.layerId == layerId)
                        {
                            for (Vertex& v : mesh.vertices)
                            {
                                v.position.x += dx;
                                v.position.y += dy;
                            }
                        }
                    }
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetLayerScale(LayerId layerId, Vec2 scale)
{
    if (!std::isfinite(scale.x) || !std::isfinite(scale.y) || scale.x <= 1e-4f || scale.y <= 1e-4f)
    {
        return CommandResult::Rejected;
    }
    const ImageLayer* existing = FindLayer(layerId);
    if (existing == nullptr)
    {
        return CommandResult::Rejected;
    }
    return SetLayerTransform(layerId, existing->position, scale);
}

CommandResult EditorSession::SetLayerRotation(LayerId layerId, float rotationRadians)
{
    if (!std::isfinite(rotationRadians))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "旋转图层",
        .apply = [layerId, rotationRadians](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (std::fabs(layer.rotationRadians - rotationRadians) <= 1e-4f)
                    {
                        return CommandResult::NoChange;
                    }
                    const float delta = rotationRadians - layer.rotationRadians;
                    const float scaledW = static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
                    const float scaledH = static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
                    const float cx = layer.position.x + scaledW * 0.5f;
                    const float cy = layer.position.y + scaledH * 0.5f;
                    const float cosD = std::cos(delta);
                    const float sinD = std::sin(delta);
                    layer.rotationRadians = rotationRadians;

                    for (Mesh& mesh : draft.meshes)
                    {
                        if (mesh.layerId == layerId)
                        {
                            for (Vertex& v : mesh.vertices)
                            {
                                const float dx = v.position.x - cx;
                                const float dy = v.position.y - cy;
                                v.position.x = cx + dx * cosD - dy * sinD;
                                v.position.y = cy + dx * sinD + dy * cosD;
                            }
                        }
                    }
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetLayerTransform(LayerId layerId, Vec2 position, Vec2 scale)
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(scale.x) ||
        !std::isfinite(scale.y) || scale.x <= 1e-4f || scale.y <= 1e-4f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "变换图层位置/缩放",
        .apply = [layerId, position, scale](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (std::fabs(layer.position.x - position.x) <= 1e-4f &&
                        std::fabs(layer.position.y - position.y) <= 1e-4f &&
                        std::fabs(layer.scale.x - scale.x) <= 1e-4f &&
                        std::fabs(layer.scale.y - scale.y) <= 1e-4f)
                    {
                        return CommandResult::NoChange;
                    }
                    const Vec2 oldPos = layer.position;
                    const float oldSx = std::max(1e-4f, layer.scale.x);
                    const float oldSy = std::max(1e-4f, layer.scale.y);
                    const float ratioX = scale.x / oldSx;
                    const float ratioY = scale.y / oldSy;
                    layer.position = position;
                    layer.scale = scale;

                    for (Mesh& mesh : draft.meshes)
                    {
                        if (mesh.layerId == layerId)
                        {
                            for (Vertex& v : mesh.vertices)
                            {
                                v.position.x = position.x + (v.position.x - oldPos.x) * ratioX;
                                v.position.y = position.y + (v.position.y - oldPos.y) * ratioY;
                            }
                        }
                    }
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::FitLayersToCanvas(std::vector<LayerId> layerIds, float canvasWidth, float canvasHeight)
{
    if (layerIds.empty() || !std::isfinite(canvasWidth) || !std::isfinite(canvasHeight) || canvasWidth <= 1.0f ||
        canvasHeight <= 1.0f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "图层自适应画布",
        .apply = [layerIds = std::move(layerIds), canvasWidth, canvasHeight](RigDocument& draft) -> CommandResult {
            bool anyFound = false;
            float minX = std::numeric_limits<float>::max();
            float minY = std::numeric_limits<float>::max();
            float maxX = std::numeric_limits<float>::lowest();
            float maxY = std::numeric_limits<float>::lowest();

            auto contains = [&layerIds](LayerId id) {
                return std::find(layerIds.begin(), layerIds.end(), id) != layerIds.end();
            };

            for (const ImageLayer& layer : draft.layers)
            {
                if (!contains(layer.id) || layer.width == 0 || layer.height == 0)
                {
                    continue;
                }
                const float x0 = layer.position.x;
                const float y0 = layer.position.y;
                const float x1 = x0 + static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
                const float y1 = y0 + static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
                minX = std::min(minX, x0);
                minY = std::min(minY, y0);
                maxX = std::max(maxX, x1);
                maxY = std::max(maxY, y1);
                anyFound = true;
            }

            if (!anyFound)
            {
                return CommandResult::Rejected;
            }

            const float groupW = maxX - minX;
            const float groupH = maxY - minY;
            if (groupW <= 1e-4f || groupH <= 1e-4f)
            {
                return CommandResult::NoChange;
            }

            const float factor = std::min(canvasWidth / groupW, canvasHeight / groupH);
            const float newGroupW = groupW * factor;
            const float newGroupH = groupH * factor;
            const float dstOriginX = (canvasWidth - newGroupW) * 0.5f;
            const float dstOriginY = (canvasHeight - newGroupH) * 0.5f;

            for (ImageLayer& layer : draft.layers)
            {
                if (!contains(layer.id))
                {
                    continue;
                }
                const Vec2 oldPos = layer.position;
                const Vec2 newPos{
                    dstOriginX + (layer.position.x - minX) * factor,
                    dstOriginY + (layer.position.y - minY) * factor,
                };
                const Vec2 newScale{
                    std::max(1e-4f, layer.scale.x * factor),
                    std::max(1e-4f, layer.scale.y * factor),
                };
                layer.position = newPos;
                layer.scale = newScale;

                for (Mesh& mesh : draft.meshes)
                {
                    if (mesh.layerId == layer.id)
                    {
                        for (Vertex& v : mesh.vertices)
                        {
                            v.position.x = newPos.x + (v.position.x - oldPos.x) * factor;
                            v.position.y = newPos.y + (v.position.y - oldPos.y) * factor;
                        }
                    }
                }
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetLayerOpacity(LayerId layerId, float opacity)
{
    const float clamped = Clamp01(opacity);
    return Execute(DocumentCommand{
        .label = "修改图层不透明度",
        .apply = [layerId, clamped](RigDocument& draft) -> CommandResult {
            for (ImageLayer& layer : draft.layers)
            {
                if (layer.id == layerId)
                {
                    if (std::fabs(layer.opacity - clamped) <= 1e-4f)
                    {
                        return CommandResult::NoChange;
                    }
                    layer.opacity = clamped;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::MoveLayerOrder(LayerId layerId, int delta)
{
    if (delta == 0)
    {
        return CommandResult::NoChange;
    }

    return Execute(DocumentCommand{
        .label = "调整图层顺序",
        .apply = [layerId, delta](RigDocument& draft) -> CommandResult {
            std::size_t index = draft.layers.size();
            for (std::size_t i = 0; i < draft.layers.size(); ++i)
            {
                if (draft.layers[i].id == layerId)
                {
                    index = i;
                    break;
                }
            }
            if (index >= draft.layers.size())
            {
                return CommandResult::Rejected;
            }

            const int targetInt = std::clamp(
                static_cast<int>(index) + delta, 0, static_cast<int>(draft.layers.size()) - 1);
            const std::size_t target = static_cast<std::size_t>(targetInt);
            if (target == index)
            {
                return CommandResult::NoChange;
            }

            ImageLayer moved = std::move(draft.layers[index]);
            draft.layers.erase(draft.layers.begin() + static_cast<std::ptrdiff_t>(index));
            draft.layers.insert(draft.layers.begin() + static_cast<std::ptrdiff_t>(target), std::move(moved));
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::CreateBone(std::string name,
                                        BoneId parentId,
                                        Transform2D bindTransform,
                                        float length,
                                        BoneId* createdId)
{
    if (!TransformIsFinite(bindTransform) || !std::isfinite(length) || length < 0.0f)
    {
        return CommandResult::Rejected;
    }

    BoneId assignedId = kNoBone;
    const CommandResult res = Execute(DocumentCommand{
        .label = "创建骨骼",
        .apply = [name = std::move(name), parentId, bindTransform, length, &assignedId](RigDocument& draft) mutable {
            if (parentId != kNoBone)
            {
                const bool parentExists = std::any_of(draft.bones.begin(), draft.bones.end(), [parentId](const Bone& b) {
                    return b.id == parentId;
                });
                if (!parentExists)
                {
                    return CommandResult::Rejected;
                }
            }

            BoneId maxId = 0;
            for (const Bone& b : draft.bones)
            {
                maxId = std::max(maxId, b.id);
            }
            assignedId = maxId + 1;

            Bone bone;
            bone.id = assignedId;
            bone.name = name.empty() ? ("bone_" + std::to_string(assignedId)) : std::move(name);
            bone.parentId = parentId;
            bone.bindTransform = bindTransform;
            bone.length = length;
            draft.bones.push_back(std::move(bone));
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied && assignedId != kNoBone)
    {
        if (createdId != nullptr)
        {
            *createdId = assignedId;
        }
        SelectBone(assignedId);
    }
    return res;
}

CommandResult EditorSession::RenameBone(BoneId boneId, std::string newName)
{
    if (boneId == kNoBone || newName.empty())
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "重命名骨骼",
        .apply = [boneId, newName = std::move(newName)](RigDocument& draft) mutable -> CommandResult {
            for (Bone& b : draft.bones)
            {
                if (b.id == boneId)
                {
                    if (b.name == newName)
                    {
                        return CommandResult::NoChange;
                    }
                    b.name = std::move(newName);
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetBoneTransform(BoneId boneId, Transform2D bindTransform)
{
    if (boneId == kNoBone || !TransformIsFinite(bindTransform))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "变换骨骼",
        .apply = [boneId, bindTransform](RigDocument& draft) -> CommandResult {
            for (Bone& b : draft.bones)
            {
                if (b.id == boneId)
                {
                    if (TransformNearlyEqual(b.bindTransform, bindTransform))
                    {
                        return CommandResult::NoChange;
                    }
                    b.bindTransform = bindTransform;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetBoneLength(BoneId boneId, float length)
{
    if (boneId == kNoBone || !std::isfinite(length) || length < 0.0f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "调整骨骼长度",
        .apply = [boneId, length](RigDocument& draft) -> CommandResult {
            for (Bone& b : draft.bones)
            {
                if (b.id == boneId)
                {
                    if (std::fabs(b.length - length) <= kTransformEpsilon)
                    {
                        return CommandResult::NoChange;
                    }
                    b.length = length;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::ReparentBone(BoneId boneId, BoneId newParentId)
{
    if (boneId == kNoBone)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "调整骨骼父级",
        .apply = [boneId, newParentId](RigDocument& draft) -> CommandResult {
            std::size_t boneIdx = draft.bones.size();
            std::size_t newParentIdx = draft.bones.size();
            for (std::size_t i = 0; i < draft.bones.size(); ++i)
            {
                if (draft.bones[i].id == boneId)
                {
                    boneIdx = i;
                }
                if (newParentId != kNoBone && draft.bones[i].id == newParentId)
                {
                    newParentIdx = i;
                }
            }
            if (boneIdx >= draft.bones.size())
            {
                return CommandResult::Rejected;
            }
            if (draft.bones[boneIdx].parentId == newParentId)
            {
                return CommandResult::NoChange;
            }
            if (newParentId != kNoBone)
            {
                if (newParentIdx >= draft.bones.size() || IsDescendantInList(draft.bones, newParentId, boneId))
                {
                    return CommandResult::Rejected;
                }
            }

            // 保持骨骼当前的世界变换不发生跳动。
            const auto worlds = SolveBoneWorldTransforms(draft.bones);
            if (worlds.has_value())
            {
                const glm::dmat3 oldWorld = (*worlds)[boneIdx];
                glm::dmat3 localMat = oldWorld;
                if (newParentId != kNoBone)
                {
                    const glm::dmat3 parentWorld = (*worlds)[newParentIdx];
                    const double det = parentWorld[0][0] * parentWorld[1][1] - parentWorld[0][1] * parentWorld[1][0];
                    if (std::fabs(det) > 1e-8)
                    {
                        localMat = glm::inverse(parentWorld) * oldWorld;
                    }
                }
                draft.bones[boneIdx].bindTransform = DecomposeLocalMatrix(localMat);
            }
            draft.bones[boneIdx].parentId = newParentId;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteBone(BoneId boneId)
{
    if (boneId == kNoBone)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "删除骨骼",
        .apply = [boneId](RigDocument& draft) -> CommandResult {
            std::size_t boneIdx = draft.bones.size();
            for (std::size_t i = 0; i < draft.bones.size(); ++i)
            {
                if (draft.bones[i].id == boneId)
                {
                    boneIdx = i;
                    break;
                }
            }
            if (boneIdx >= draft.bones.size())
            {
                return CommandResult::NoChange;
            }

            // 收集当前骨骼及其全部子孙骨骼，删除父级时一并级联删除。
            std::vector<BoneId> toDelete;
            toDelete.push_back(boneId);
            for (const Bone& b : draft.bones)
            {
                if (b.id != boneId && IsDescendantInList(draft.bones, b.id, boneId))
                {
                    toDelete.push_back(b.id);
                }
            }
            auto isDeleted = [&toDelete](BoneId id) -> bool {
                return std::find(toDelete.begin(), toDelete.end(), id) != toDelete.end();
            };

            draft.bones.erase(
                std::remove_if(draft.bones.begin(),
                               draft.bones.end(),
                               [&isDeleted](const Bone& b) { return isDeleted(b.id); }),
                draft.bones.end());

            // 清理网格权重、图钉、动画轨道、当前姿态与 IK 约束对所有已删骨骼的引用。
            for (Mesh& mesh : draft.meshes)
            {
                for (BoneId delId : toDelete)
                {
                    RemoveBoneFromMeshWeights(mesh, delId);
                }
                for (Pin& pin : mesh.pins)
                {
                    if (isDeleted(pin.boneId))
                    {
                        pin.boneId = kNoBone;
                    }
                }
            }
            for (AnimationClip& clip : draft.animations)
            {
                clip.boneTracks.erase(
                    std::remove_if(clip.boneTracks.begin(),
                                   clip.boneTracks.end(),
                                   [&isDeleted](const BoneAnimationTrack& t) { return isDeleted(t.boneId); }),
                    clip.boneTracks.end());
                std::erase_if(clip.physicsTracks, [&isDeleted](const PhysicsAnimationTrack& t) {
                    return t.boneId != kNoBone && isDeleted(t.boneId);
                });
            }
            draft.currentPose.erase(
                std::remove_if(draft.currentPose.begin(),
                               draft.currentPose.end(),
                               [&isDeleted](const BonePose& p) { return isDeleted(p.boneId); }),
                draft.currentPose.end());
            std::erase_if(draft.physicsConstraints, [&isDeleted](const PhysicsConstraint& constraint) {
                return isDeleted(constraint.boneId);
            });
            std::vector<std::uint32_t> deletedIkIds;
            draft.ikConstraints.erase(
                std::remove_if(draft.ikConstraints.begin(),
                               draft.ikConstraints.end(),
                               [&isDeleted, &deletedIkIds](const IkConstraint& ik) {
                                   const bool match = std::any_of(ik.boneIds.begin(), ik.boneIds.end(), isDeleted);
                                   if (match)
                                   {
                                       deletedIkIds.push_back(ik.id);
                                   }
                                   return match;
                               }),
                draft.ikConstraints.end());
            std::erase_if(draft.constraintOrder, [&](const ConstraintOrderItem& item) {
                if (item.kind == ConstraintKind::Physics)
                {
                    return isDeleted(item.targetId);
                }
                return std::ranges::find(deletedIkIds, item.targetId) != deletedIkIds.end();
            });

            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::GenerateMeshForLayer(LayerId layerId,
                                                  const MeshGenParams& params,
                                                  std::size_t* outMeshIndex)
{
    const ImageLayer* layer = FindLayer(layerId);
    if (layer == nullptr)
    {
        return CommandResult::Rejected;
    }

    auto generated = GenerateMeshFromImageLayer(*layer, params);
    if (!generated.has_value())
    {
        return CommandResult::Rejected;
    }

    std::size_t targetIndex = 0;
    const CommandResult res = Execute(DocumentCommand{
        .label = "生成网格",
        .apply = [mesh = std::move(*generated), layerId, &targetIndex](RigDocument& draft) mutable -> CommandResult {
            for (std::size_t i = 0; i < draft.meshes.size(); ++i)
            {
                if (draft.meshes[i].layerId == layerId)
                {
                    mesh.deformationMode = draft.meshes[i].deformationMode;
                    draft.meshes[i] = std::move(mesh);
                    targetIndex = i;
                    return CommandResult::Applied;
                }
            }
            targetIndex = draft.meshes.size();
            draft.meshes.push_back(std::move(mesh));
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied)
    {
        if (outMeshIndex != nullptr)
        {
            *outMeshIndex = targetIndex;
        }
        SelectMesh(targetIndex);
    }
    return res;
}

CommandResult EditorSession::TraceMeshForLayer(LayerId layerId,
                                               const SpineTraceParams& params,
                                               std::size_t* outMeshIndex)
{
    const ImageLayer* layer = FindLayer(layerId);
    if (layer == nullptr)
    {
        return CommandResult::Rejected;
    }

    auto traced = TraceMeshFromImageLayer(*layer, params);
    if (!traced.has_value())
    {
        return CommandResult::Rejected;
    }

    std::size_t targetIndex = 0;
    const CommandResult res = Execute(DocumentCommand{
        .label = "描绘网格",
        .apply = [mesh = std::move(*traced), layerId, &targetIndex](RigDocument& draft) mutable -> CommandResult {
            for (std::size_t i = 0; i < draft.meshes.size(); ++i)
            {
                if (draft.meshes[i].layerId == layerId)
                {
                    mesh.deformationMode = draft.meshes[i].deformationMode;
                    draft.meshes[i] = std::move(mesh);
                    targetIndex = i;
                    return CommandResult::Applied;
                }
            }
            targetIndex = draft.meshes.size();
            draft.meshes.push_back(std::move(mesh));
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied)
    {
        if (outMeshIndex != nullptr)
        {
            *outMeshIndex = targetIndex;
        }
        SelectMesh(targetIndex);
    }
    return res;
}

CommandResult EditorSession::ResetMeshToQuadForLayer(LayerId layerId, std::size_t* outMeshIndex)
{
    const ImageLayer* layer = FindLayer(layerId);
    if (layer == nullptr)
    {
        return CommandResult::Rejected;
    }

    auto quad = CreateQuadMeshForImageLayer(*layer);
    if (!quad.has_value())
    {
        return CommandResult::Rejected;
    }

    std::size_t targetIndex = 0;
    const CommandResult res = Execute(DocumentCommand{
        .label = "重置为矩形网格",
        .apply = [mesh = std::move(*quad), layerId, &targetIndex](RigDocument& draft) mutable -> CommandResult {
            for (std::size_t i = 0; i < draft.meshes.size(); ++i)
            {
                if (draft.meshes[i].layerId == layerId)
                {
                    mesh.deformationMode = draft.meshes[i].deformationMode;
                    draft.meshes[i] = std::move(mesh);
                    targetIndex = i;
                    return CommandResult::Applied;
                }
            }
            targetIndex = draft.meshes.size();
            draft.meshes.push_back(std::move(mesh));
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied)
    {
        if (outMeshIndex != nullptr)
        {
            *outMeshIndex = targetIndex;
        }
        SelectMesh(targetIndex);
    }
    return res;
}

CommandResult EditorSession::GenerateInteriorMeshVertices(std::size_t meshIndex, float spacingPx)
{
    if (!std::isfinite(spacingPx) || spacingPx <= 4.0f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "自动生成内部网格点",
        .apply = [meshIndex, spacingPx](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            const ImageLayer* layer = nullptr;
            for (const ImageLayer& candidate : draft.layers)
            {
                if (candidate.id != kNoLayer && candidate.id == mesh.layerId)
                {
                    layer = &candidate;
                    break;
                }
            }
            if (!PopulateInteriorVertices(mesh, layer, spacingPx))
            {
                return CommandResult::NoChange;
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::InsertHullVertex(std::size_t meshIndex, std::size_t edgeIndex, Vec2 canvasPos)
{
    if (!std::isfinite(canvasPos.x) || !std::isfinite(canvasPos.y))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "插入外轮廓顶点",
        .apply = [meshIndex, edgeIndex, canvasPos](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            const std::size_t hullN = std::min<std::size_t>(mesh.hullVertexCount, mesh.vertices.size());
            if (hullN < 3 || edgeIndex >= hullN)
            {
                return CommandResult::Rejected;
            }
            for (const Vertex& existing : mesh.vertices)
            {
                if (std::hypot(existing.position.x - canvasPos.x, existing.position.y - canvasPos.y) <= 1.0f)
                {
                    return CommandResult::NoChange;
                }
            }

            Vertex v;
            v.position = canvasPos;
            for (const ImageLayer& layer : draft.layers)
            {
                if (layer.id != kNoLayer && layer.id == mesh.layerId)
                {
                    v.uv = ComputeVertexUvForLayer(canvasPos, layer);
                    break;
                }
            }

            const std::size_t insertPos = edgeIndex + 1;
            mesh.vertices.insert(mesh.vertices.begin() + static_cast<std::ptrdiff_t>(insertPos), v);
            mesh.hullVertexCount = static_cast<std::uint32_t>(hullN + 1);
            auto newTris = RetriangulateMeshVertices(mesh.vertices, mesh.hullVertexCount);
            if (!newTris.empty())
            {
                mesh.triangleIndices = std::move(newTris);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::AddMeshVertex(std::size_t meshIndex, Vec2 canvasPos)
{
    if (!std::isfinite(canvasPos.x) || !std::isfinite(canvasPos.y))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "添加网格顶点",
        .apply = [meshIndex, canvasPos](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            for (const Vertex& existing : mesh.vertices)
            {
                if (std::hypot(existing.position.x - canvasPos.x, existing.position.y - canvasPos.y) <= 1.0f)
                {
                    return CommandResult::NoChange;
                }
            }

            Vertex v;
            v.position = canvasPos;
            for (const ImageLayer& layer : draft.layers)
            {
                if (layer.id != kNoLayer && layer.id == mesh.layerId)
                {
                    v.uv = ComputeVertexUvForLayer(canvasPos, layer);
                    break;
                }
            }
            mesh.vertices.push_back(v);
            auto newTris = RetriangulateMeshVertices(mesh.vertices, mesh.hullVertexCount);
            if (!newTris.empty())
            {
                mesh.triangleIndices = std::move(newTris);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::MoveMeshVertex(std::size_t meshIndex, std::size_t vertexIndex, Vec2 newCanvasPos)
{
    if (!std::isfinite(newCanvasPos.x) || !std::isfinite(newCanvasPos.y))
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "移动网格顶点",
        .apply = [meshIndex, vertexIndex, newCanvasPos](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size() || vertexIndex >= draft.meshes[meshIndex].vertices.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            Vertex& v = mesh.vertices[vertexIndex];
            if (std::fabs(v.position.x - newCanvasPos.x) <= kTransformEpsilon &&
                std::fabs(v.position.y - newCanvasPos.y) <= kTransformEpsilon)
            {
                return CommandResult::NoChange;
            }
            v.position = newCanvasPos;
            for (const ImageLayer& layer : draft.layers)
            {
                if (layer.id != kNoLayer && layer.id == mesh.layerId)
                {
                    v.uv = ComputeVertexUvForLayer(newCanvasPos, layer);
                    break;
                }
            }
            auto newTris = RetriangulateMeshVertices(mesh.vertices, mesh.hullVertexCount);
            if (!newTris.empty())
            {
                mesh.triangleIndices = std::move(newTris);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::MoveMeshVerticesDelta(
    std::size_t meshIndex, std::vector<std::size_t> vertexIndices, Vec2 deltaCanvas)
{
    if (vertexIndices.empty() || !std::isfinite(deltaCanvas.x) || !std::isfinite(deltaCanvas.y))
    {
        return CommandResult::Rejected;
    }
    if (std::fabs(deltaCanvas.x) <= kTransformEpsilon && std::fabs(deltaCanvas.y) <= kTransformEpsilon)
    {
        return CommandResult::NoChange;
    }
    return Execute(DocumentCommand{
        .label = "批量移动网格顶点",
        .apply = [meshIndex, vertexIndices = std::move(vertexIndices), deltaCanvas](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            const ImageLayer* layer = nullptr;
            for (const ImageLayer& l : draft.layers)
            {
                if (l.id != kNoLayer && l.id == mesh.layerId)
                {
                    layer = &l;
                    break;
                }
            }
            bool anyMoved = false;
            for (std::size_t vi : vertexIndices)
            {
                if (vi < mesh.vertices.size())
                {
                    mesh.vertices[vi].position.x += deltaCanvas.x;
                    mesh.vertices[vi].position.y += deltaCanvas.y;
                    if (layer != nullptr)
                    {
                        mesh.vertices[vi].uv = ComputeVertexUvForLayer(mesh.vertices[vi].position, *layer);
                    }
                    anyMoved = true;
                }
            }
            if (!anyMoved)
            {
                return CommandResult::NoChange;
            }
            auto newTris = RetriangulateMeshVertices(mesh.vertices, mesh.hullVertexCount);
            if (!newTris.empty())
            {
                mesh.triangleIndices = std::move(newTris);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::RemoveMeshVertex(std::size_t meshIndex, std::size_t vertexIndex)
{
    return Execute(DocumentCommand{
        .label = "删除网格顶点",
        .apply = [meshIndex, vertexIndex](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size() || vertexIndex >= draft.meshes[meshIndex].vertices.size() ||
                draft.meshes[meshIndex].vertices.size() <= 3)
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            const std::size_t hullN = std::min<std::size_t>(mesh.hullVertexCount, mesh.vertices.size());
            if (hullN >= 3 && vertexIndex < hullN)
            {
                if (hullN <= 3)
                {
                    // 外轮廓至少保留 3 个点以维持闭合三角形。
                    return CommandResult::Rejected;
                }
                mesh.hullVertexCount = static_cast<std::uint32_t>(hullN - 1);
            }
            mesh.vertices.erase(mesh.vertices.begin() + static_cast<std::ptrdiff_t>(vertexIndex));
            auto newTris = RetriangulateMeshVertices(mesh.vertices, mesh.hullVertexCount);
            if (!newTris.empty())
            {
                mesh.triangleIndices = std::move(newTris);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetMeshDeformationMode(std::size_t meshIndex, DeformationMode mode)
{
    return Execute(DocumentCommand{
        .label = "切换网格变形模式",
        .apply = [meshIndex, mode](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            if (draft.meshes[meshIndex].deformationMode == mode)
            {
                return CommandResult::NoChange;
            }
            draft.meshes[meshIndex].deformationMode = mode;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteMesh(std::size_t meshIndex)
{
    return Execute(DocumentCommand{
        .label = "删除网格",
        .apply = [meshIndex](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::NoChange;
            }
            draft.meshes.erase(draft.meshes.begin() + static_cast<std::ptrdiff_t>(meshIndex));
            for (AnimationClip& clip : draft.animations)
            {
                std::erase_if(clip.pinTracks, [meshIndex](const PinAnimationTrack& t) {
                    return t.meshIndex == meshIndex;
                });
                for (PinAnimationTrack& t : clip.pinTracks)
                {
                    if (t.meshIndex > meshIndex)
                    {
                        --t.meshIndex;
                    }
                }
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::AutoWeightLayer(LayerId layerId, std::vector<BoneId> boneIds,
                                             const AutoWeightParams& params, bool subdivide)
{
    const ImageLayer* layer = FindLayer(layerId);
    if (mode_ != EditorMode::Setup || layer == nullptr || boneIds.empty())
    {
        return CommandResult::Rejected;
    }
    const auto meshIndex = FindMeshIndexForLayer(layerId);
    if (meshIndex && !subdivide)
    {
        return AutoWeightMesh(*meshIndex, std::move(boneIds), params);
    }

    const auto segments = static_cast<std::uint32_t>(3 * std::clamp<std::size_t>(boneIds.size(), 4, 16));
    auto mesh = CreateQuadMeshForImageLayer(*layer, segments);
    if (!mesh || !ComputeAutoWeights(*mesh, Document().bones, boneIds, params))
    {
        return CommandResult::Rejected;
    }
    if (meshIndex)
    {
        const Mesh& original = Document().meshes[*meshIndex];
        mesh->name = original.name;
        mesh->deformationMode = original.deformationMode;
        mesh->pins = original.pins;
    }
    return Execute(DocumentCommand{
        .label = "绑定并自动分配权重",
        .apply = [mesh = std::move(*mesh), meshIndex](RigDocument& draft) mutable {
            if (meshIndex)
            {
                draft.meshes[*meshIndex] = std::move(mesh);
            }
            else
            {
                draft.meshes.push_back(std::move(mesh));
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::AutoWeightMesh(std::size_t meshIndex,
                                            std::vector<BoneId> boundBoneIds,
                                            const AutoWeightParams& params)
{
    if (mode_ != EditorMode::Setup || boundBoneIds.empty())
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "自动权重",
        .apply = [meshIndex, boundBoneIds = std::move(boundBoneIds), params](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            if (!ComputeAutoWeights(mesh, draft.bones, boundBoneIds, params))
            {
                return CommandResult::Rejected;
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetMeshVertexWeights(
    std::size_t meshIndex,
    std::vector<std::array<VertexWeight, kMaxVertexWeights>> newWeights,
    std::string label)
{
    if (label.empty())
    {
        label = "权重笔刷";
    }
    return Execute(DocumentCommand{
        .label = std::move(label),
        .apply = [meshIndex, newWeights = std::move(newWeights)](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            if (newWeights.size() != mesh.vertices.size())
            {
                return CommandResult::Rejected;
            }
            bool anyChanged = false;
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
            {
                Vertex temp = mesh.vertices[i];
                temp.weights = newWeights[i];
                NormalizeVertexWeights(temp);
                for (std::size_t k = 0; k < kMaxVertexWeights; ++k)
                {
                    if (mesh.vertices[i].weights[k].boneId != temp.weights[k].boneId ||
                        std::fabs(mesh.vertices[i].weights[k].weight - temp.weights[k].weight) > 1e-6f)
                    {
                        anyChanged = true;
                        break;
                    }
                }
                mesh.vertices[i].weights = temp.weights;
            }
            return anyChanged ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::SmoothMeshWeights(std::size_t meshIndex, float strength)
{
    if (!std::isfinite(strength) || strength <= 0.0f)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "平滑权重",
        .apply = [meshIndex, strength](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            if (!SmoothAllMeshWeights(draft.meshes[meshIndex], strength))
            {
                return CommandResult::NoChange;
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::UnbindBoneFromMesh(std::size_t meshIndex, BoneId boneId)
{
    if (boneId == kNoBone)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "解除绑定骨骼",
        .apply = [meshIndex, boneId](RigDocument& draft) -> CommandResult {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            if (!RemoveBoneFromMeshWeights(draft.meshes[meshIndex], boneId))
            {
                return CommandResult::NoChange;
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetBonePose(BoneId boneId, Transform2D localTransform)
{
    if (boneId == kNoBone || !TransformIsFinite(localTransform))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "调整骨骼姿态",
        .apply = [boneId, localTransform](RigDocument& draft) -> CommandResult {
            const auto boneIt = std::find_if(
                draft.bones.begin(), draft.bones.end(), [boneId](const Bone& b) { return b.id == boneId; });
            if (boneIt == draft.bones.end())
            {
                return CommandResult::Rejected;
            }
            for (BonePose& p : draft.currentPose)
            {
                if (p.boneId == boneId)
                {
                    if (TransformNearlyEqual(p.localTransform, localTransform))
                    {
                        return CommandResult::NoChange;
                    }
                    p.localTransform = localTransform;
                    return CommandResult::Applied;
                }
            }
            if (TransformNearlyEqual(boneIt->bindTransform, localTransform))
            {
                return CommandResult::NoChange;
            }
            draft.currentPose.push_back(BonePose{boneId, localTransform});
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::ResetPose()
{
    return Execute(DocumentCommand{
        .label = "重置姿态",
        .apply = [](RigDocument& draft) -> CommandResult {
            bool changed = !draft.currentPose.empty();
            draft.currentPose.clear();

            // 将所有 IK 目标复位到绑定姿态下的链末端位置。
            const auto bindWorlds = SolveBoneWorldTransforms(draft.bones);
            if (bindWorlds.has_value())
            {
                for (IkConstraint& ik : draft.ikConstraints)
                {
                    if (ik.boneIds.empty())
                    {
                        continue;
                    }
                    const BoneId tipId = ik.boneIds.back();
                    for (std::size_t i = 0; i < draft.bones.size(); ++i)
                    {
                        if (draft.bones[i].id == tipId)
                        {
                            const glm::dvec3 tip =
                                (*bindWorlds)[i] *
                                glm::dvec3(std::max(0.0, static_cast<double>(draft.bones[i].length)), 0.0, 1.0);
                            const Vec2 bindTip{static_cast<float>(tip.x), static_cast<float>(tip.y)};
                            if (std::fabs(ik.targetPosition.x - bindTip.x) > kTransformEpsilon ||
                                std::fabs(ik.targetPosition.y - bindTip.y) > kTransformEpsilon)
                            {
                                ik.targetPosition = bindTip;
                                changed = true;
                            }
                            break;
                        }
                    }
                }
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::CreateIkConstraint(std::string name,
                                                std::vector<BoneId> boneIds,
                                                Vec2 targetPosition,
                                                bool bendPositive,
                                                std::uint32_t* outId)
{
    if (boneIds.empty() || !std::isfinite(targetPosition.x) || !std::isfinite(targetPosition.y))
    {
        return CommandResult::Rejected;
    }

    std::uint32_t assignedId = 0;
    const CommandResult res = Execute(DocumentCommand{
        .label = "创建 IK 约束",
        .apply = [name = std::move(name),
                  boneIds = std::move(boneIds),
                  targetPosition,
                  bendPositive,
                  &assignedId](RigDocument& draft) mutable -> CommandResult {
            for (BoneId id : boneIds)
            {
                const bool exists = std::any_of(
                    draft.bones.begin(), draft.bones.end(), [id](const Bone& b) { return b.id == id; });
                if (!exists)
                {
                    return CommandResult::Rejected;
                }
            }
            std::uint32_t maxId = 0;
            for (const IkConstraint& ik : draft.ikConstraints)
            {
                maxId = std::max(maxId, ik.id);
            }
            assignedId = maxId + 1;

            IkConstraint ik;
            ik.id = assignedId;
            ik.name = name.empty() ? ("IK_" + std::to_string(assignedId)) : std::move(name);
            ik.boneIds = std::move(boneIds);
            ik.targetPosition = targetPosition;
            ik.bendPositive = bendPositive;
            ik.mix = 1.0f;
            ik.enabled = true;
            draft.ikConstraints.push_back(std::move(ik));
            return CommandResult::Applied;
        },
    });

    if (res == CommandResult::Applied && assignedId != 0)
    {
        if (outId != nullptr)
        {
            *outId = assignedId;
        }
        SelectIkConstraint(assignedId);
    }
    return res;
}

CommandResult EditorSession::SetIkTargetPosition(std::uint32_t ikId, Vec2 targetPosition)
{
    if (ikId == 0 || !std::isfinite(targetPosition.x) || !std::isfinite(targetPosition.y))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "移动 IK 目标",
        .apply = [ikId, targetPosition](RigDocument& draft) -> CommandResult {
            for (IkConstraint& ik : draft.ikConstraints)
            {
                if (ik.id == ikId)
                {
                    if (std::fabs(ik.targetPosition.x - targetPosition.x) <= kTransformEpsilon &&
                        std::fabs(ik.targetPosition.y - targetPosition.y) <= kTransformEpsilon)
                    {
                        return CommandResult::NoChange;
                    }
                    ik.targetPosition = targetPosition;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetIkBendDirection(std::uint32_t ikId, bool bendPositive)
{
    if (ikId == 0)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "切换 IK 弯曲方向",
        .apply = [ikId, bendPositive](RigDocument& draft) -> CommandResult {
            for (IkConstraint& ik : draft.ikConstraints)
            {
                if (ik.id == ikId)
                {
                    if (ik.bendPositive == bendPositive)
                    {
                        return CommandResult::NoChange;
                    }
                    ik.bendPositive = bendPositive;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetIkMix(std::uint32_t ikId, float mix)
{
    if (ikId == 0 || !std::isfinite(mix))
    {
        return CommandResult::Rejected;
    }
    const float clamped = std::clamp(mix, 0.0f, 1.0f);
    return Execute(DocumentCommand{
        .label = "调整 IK 混合度",
        .apply = [ikId, clamped](RigDocument& draft) -> CommandResult {
            for (IkConstraint& ik : draft.ikConstraints)
            {
                if (ik.id == ikId)
                {
                    if (std::fabs(ik.mix - clamped) <= kTransformEpsilon)
                    {
                        return CommandResult::NoChange;
                    }
                    ik.mix = clamped;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::SetIkEnabled(std::uint32_t ikId, bool enabled)
{
    if (ikId == 0)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "开关 IK 约束",
        .apply = [ikId, enabled](RigDocument& draft) -> CommandResult {
            for (IkConstraint& ik : draft.ikConstraints)
            {
                if (ik.id == ikId)
                {
                    if (ik.enabled == enabled)
                    {
                        return CommandResult::NoChange;
                    }
                    ik.enabled = enabled;
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::DeleteIkConstraint(std::uint32_t ikId)
{
    if (ikId == 0)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除 IK 约束",
        .apply = [ikId](RigDocument& draft) -> CommandResult {
            const auto oldSize = draft.ikConstraints.size();
            draft.ikConstraints.erase(
                std::remove_if(draft.ikConstraints.begin(),
                               draft.ikConstraints.end(),
                               [ikId](const IkConstraint& ik) { return ik.id == ikId; }),
                draft.ikConstraints.end());
            std::erase_if(draft.constraintOrder, [ikId](const ConstraintOrderItem& item) {
                return item.kind == ConstraintKind::Ik && item.targetId == ikId;
            });
            return (draft.ikConstraints.size() != oldSize) ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::AddPhysicsConstraint(BoneId boneId)
{
    return AddPhysicsConstraints({boneId});
}

CommandResult EditorSession::AddPhysicsConstraints(const std::vector<BoneId>& boneIds)
{
    if (mode_ != EditorMode::Setup || boneIds.empty())
    {
        return CommandResult::Rejected;
    }
    auto requested = std::unordered_set<BoneId>(boneIds.begin(), boneIds.end());
    if (requested.contains(kNoBone))
    {
        return CommandResult::Rejected;
    }

    const auto& doc = Document();
    std::unordered_set<BoneId> existing;
    for (const auto& constraint : doc.physicsConstraints)
    {
        existing.insert(constraint.boneId);
    }
    std::vector<PhysicsConstraint> additions;
    for (const auto& bone : doc.bones)
    {
        if (requested.erase(bone.id) != 0 && !existing.contains(bone.id))
        {
            additions.push_back({.boneId = bone.id});
        }
    }
    if (!requested.empty() || additions.empty())
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "添加骨骼物理",
        .apply = [additions = std::move(additions)](RigDocument& draft) {
            draft.physicsConstraints.insert(draft.physicsConstraints.end(), additions.begin(), additions.end());
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::RemovePhysicsConstraint(BoneId boneId)
{
    if (mode_ != EditorMode::Setup)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "移除骨骼物理",
        .apply = [boneId](RigDocument& draft) {
            const auto removed = std::erase_if(draft.physicsConstraints, [boneId](const PhysicsConstraint& constraint) {
                return constraint.boneId == boneId;
            });
            if (removed)
            {
                std::erase_if(draft.constraintOrder, [boneId](const ConstraintOrderItem& item) {
                    return item.kind == ConstraintKind::Physics && item.targetId == boneId;
                });
                for (auto& clip : draft.animations)
                {
                    std::erase_if(clip.physicsTracks, [boneId](const PhysicsAnimationTrack& t) {
                        return t.boneId == boneId;
                    });
                }
            }
            return removed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::RebuildPhysicsCache(std::size_t clipIndex, PhysicsBakeSettings settings)
{
    auto cache = BakePhysicsClip(Document(), clipIndex, settings);
    if (!cache)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "预模拟骨骼物理",
        .apply = [cache = std::make_shared<const PhysicsClipCache>(std::move(*cache))](RigDocument& draft) {
            auto entry = std::ranges::find_if(draft.physicsCaches, [&](const auto& current) {
                return current && current->clipIndex == cache->clipIndex;
            });
            if (entry == draft.physicsCaches.end())
            {
                draft.physicsCaches.push_back(cache);
            }
            else if (**entry != *cache)
            {
                *entry = cache;
            }
            else
            {
                return CommandResult::NoChange;
            }
            return CommandResult::Applied;
        },
    });
}

std::size_t EditorSession::BakePhysicsCaches(RigDocument& doc, bool looping)
{
    const bool enabledBone = std::ranges::any_of(doc.physicsConstraints, [](const PhysicsConstraint& physics) {
        return physics.enabled && physics.mix > 0.0f;
    });
    const bool enabledPin = std::ranges::any_of(doc.meshes, [](const Mesh& m) {
        return std::ranges::any_of(m.pins, [](const Pin& p) {
            return p.enabled && p.kind != PinKind::Starch && p.physics.enabled && p.physics.mix > 0.0f;
        });
    });
    if ((!enabledBone && !enabledPin) || doc.animations.empty())
    {
        return 0;
    }

    std::vector<std::shared_ptr<const PhysicsClipCache>> prepared;
    std::vector<std::shared_ptr<const PinPhysicsClipCache>> preparedPins;
    std::size_t failures = 0;

    if (enabledBone)
    {
        prepared.reserve(doc.animations.size());
        for (std::size_t i = 0; i < doc.animations.size(); ++i)
        {
            if (doc.animations[i].durationSeconds <= 0.0)
            {
                continue;
            }
            const auto cache = std::ranges::find_if(doc.physicsCaches, [&](const auto& entry) {
                return entry && entry->clipIndex == i && entry->looping == looping &&
                       entry->durationSeconds == doc.animations[i].durationSeconds;
            });
            if (cache != doc.physicsCaches.end())
            {
                prepared.push_back(*cache);
            }
            else if (auto baked = BakePhysicsClip(doc, i, {.looping = looping}))
            {
                prepared.push_back(std::make_shared<const PhysicsClipCache>(std::move(*baked)));
            }
            else
            {
                ++failures;
            }
        }
    }

    if (enabledPin)
    {
        RigDocument evalDoc = doc;
        evalDoc.physicsCaches = prepared;
        preparedPins.reserve(doc.animations.size());
        for (std::size_t i = 0; i < doc.animations.size(); ++i)
        {
            if (doc.animations[i].durationSeconds <= 0.0)
            {
                continue;
            }
            const auto cache = std::ranges::find_if(doc.pinPhysicsCaches, [&](const auto& entry) {
                return entry && entry->clipIndex == i && entry->looping == looping &&
                       entry->durationSeconds == doc.animations[i].durationSeconds;
            });
            if (cache != doc.pinPhysicsCaches.end())
            {
                preparedPins.push_back(*cache);
            }
            else if (auto baked = BakePinPhysicsClip(evalDoc, i, {.looping = looping}))
            {
                preparedPins.push_back(std::make_shared<const PinPhysicsClipCache>(std::move(*baked)));
            }
            else
            {
                ++failures;
            }
        }
    }

    doc.physicsCaches = std::move(prepared);
    doc.pinPhysicsCaches = std::move(preparedPins);
    return failures;
}

std::size_t EditorSession::PreparePhysicsCachesForApply(bool looping)
{
    const auto& doc = Document();
    RigDocument snapshot = doc;
    const auto failures = BakePhysicsCaches(snapshot, looping);
    if (snapshot.physicsCaches != doc.physicsCaches || snapshot.pinPhysicsCaches != doc.pinPhysicsCaches)
    {
        Execute(DocumentCommand{
            .label = "保存动画物理缓存",
            .apply = [caches = std::move(snapshot.physicsCaches),
                      pinCaches = std::move(snapshot.pinPhysicsCaches)](RigDocument& draft) mutable {
                draft.physicsCaches = std::move(caches);
                draft.pinPhysicsCaches = std::move(pinCaches);
                return CommandResult::Applied;
            },
        });
    }
    return failures;
}

namespace
{
constexpr double kKeyTimeEpsilon = 1e-4;

AnimationChannel& GetOrSelectChannel(BoneAnimationTrack& track, BoneChannelKind kind) noexcept
{
    switch (kind)
    {
    case BoneChannelKind::TranslateX:
        return track.translation.x;
    case BoneChannelKind::TranslateY:
        return track.translation.y;
    case BoneChannelKind::Rotate:
        return track.rotationRadians;
    case BoneChannelKind::ScaleX:
        return track.scale.x;
    case BoneChannelKind::ScaleY:
        return track.scale.y;
    case BoneChannelKind::ShearX:
        return track.shearRadians.x;
    case BoneChannelKind::ShearY:
        return track.shearRadians.y;
    }
    return track.rotationRadians;
}

BoneAnimationTrack& GetOrCreateBoneTrack(AnimationClip& clip, BoneId boneId)
{
    for (BoneAnimationTrack& track : clip.boneTracks)
    {
        if (track.boneId == boneId)
        {
            return track;
        }
    }
    BoneAnimationTrack track;
    track.boneId = boneId;
    clip.boneTracks.push_back(std::move(track));
    return clip.boneTracks.back();
}

bool UpsertChannelKeyframe(AnimationChannel& channel,
                           double timeSeconds,
                           float value,
                           AnimationInterpolation interpolation)
{
    for (AnimationKeyframe& kf : channel)
    {
        if (std::fabs(kf.timeSeconds - timeSeconds) <= kKeyTimeEpsilon)
        {
            if (std::fabs(kf.value - value) <= 1e-5f)
            {
                return false;
            }
            kf.value = value;
            return true;
        }
    }
    AnimationKeyframe kf;
    kf.timeSeconds = timeSeconds;
    kf.value = value;
    kf.outgoing.interpolation = interpolation;
    if (interpolation == AnimationInterpolation::CubicBezier)
    {
        // Blender/Spine 默认平滑缓入缓出贝塞尔曲线
        kf.outgoing.x1 = 0.35f;
        kf.outgoing.y1 = 0.0f;
        kf.outgoing.x2 = 0.65f;
        kf.outgoing.y2 = 1.0f;
    }
    channel.push_back(kf);
    std::sort(channel.begin(), channel.end(), [](const AnimationKeyframe& a, const AnimationKeyframe& b) {
        return a.timeSeconds < b.timeSeconds;
    });
    return true;
}

bool EraseChannelKeyframe(AnimationChannel& channel, double timeSeconds)
{
    const auto oldSize = channel.size();
    channel.erase(
        std::remove_if(channel.begin(),
                       channel.end(),
                       [timeSeconds](const AnimationKeyframe& kf) {
                           return std::fabs(kf.timeSeconds - timeSeconds) <= kKeyTimeEpsilon;
                       }),
        channel.end());
    return channel.size() != oldSize;
}
} // namespace

CommandResult EditorSession::CreateAnimationClip(std::string name, double durationSeconds, std::size_t* outIndex)
{
    if (!std::isfinite(durationSeconds) || durationSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    std::size_t createdIdx = 0;
    const CommandResult res = Execute(DocumentCommand{
        .label = "新建动画段",
        .apply = [name = std::move(name), durationSeconds, &createdIdx](RigDocument& draft) mutable -> CommandResult {
            AnimationClip clip;
            clip.name = name.empty() ? ("animation_" + std::to_string(draft.animations.size() + 1)) : std::move(name);
            clip.durationSeconds = durationSeconds;
            createdIdx = draft.animations.size();
            draft.animations.push_back(std::move(clip));
            return CommandResult::Applied;
        },
    });
    if (res == CommandResult::Applied && outIndex != nullptr)
    {
        *outIndex = createdIdx;
    }
    return res;
}

CommandResult EditorSession::RenameAnimationClip(std::size_t clipIndex, std::string newName)
{
    if (newName.empty())
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "重命名动画段",
        .apply = [clipIndex, newName = std::move(newName)](RigDocument& draft) mutable -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            if (draft.animations[clipIndex].name == newName)
            {
                return CommandResult::NoChange;
            }
            draft.animations[clipIndex].name = std::move(newName);
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetAnimationDuration(std::size_t clipIndex, double durationSeconds)
{
    if (!std::isfinite(durationSeconds) || durationSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "调整动画时长",
        .apply = [clipIndex, durationSeconds](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            if (std::fabs(draft.animations[clipIndex].durationSeconds - durationSeconds) <= 1e-6)
            {
                return CommandResult::NoChange;
            }
            draft.animations[clipIndex].durationSeconds = durationSeconds;
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeleteAnimationClip(std::size_t clipIndex)
{
    return Execute(DocumentCommand{
        .label = "删除动画段",
        .apply = [clipIndex](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::NoChange;
            }
            draft.animations.erase(draft.animations.begin() + static_cast<std::ptrdiff_t>(clipIndex));
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetBoneKeyframe(std::size_t clipIndex,
                                             BoneId boneId,
                                             BoneChannelKind channel,
                                             double timeSeconds,
                                             float value,
                                             AnimationInterpolation interpolation)
{
    if (boneId == kNoBone || !std::isfinite(timeSeconds) || timeSeconds < 0.0 || !std::isfinite(value))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "设置关键帧",
        .apply = [clipIndex, boneId, channel, timeSeconds, value, interpolation](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            const bool boneExists = std::any_of(
                draft.bones.begin(), draft.bones.end(), [boneId](const Bone& b) { return b.id == boneId; });
            if (!boneExists)
            {
                return CommandResult::Rejected;
            }
            AnimationClip& clip = draft.animations[clipIndex];
            BoneAnimationTrack& track = GetOrCreateBoneTrack(clip, boneId);
            const bool changed = UpsertChannelKeyframe(GetOrSelectChannel(track, channel), timeSeconds, value, interpolation);
            if (timeSeconds > clip.durationSeconds)
            {
                clip.durationSeconds = timeSeconds;
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

void EraseBonePoseOverride(RigDocument& draft, BoneId boneId)
{
    draft.currentPose.erase(
        std::remove_if(draft.currentPose.begin(),
                       draft.currentPose.end(),
                       [boneId](const BonePose& p) { return p.boneId == boneId; }),
        draft.currentPose.end());
}

CommandResult EditorSession::SetBoneTransformKeyframes(std::size_t clipIndex,
                                                       BoneId boneId,
                                                       double timeSeconds,
                                                       const Transform2D& transform,
                                                       bool keyTranslate,
                                                       bool keyRotate,
                                                       bool keyScale,
                                                       AnimationInterpolation interpolation)
{
    if (boneId == kNoBone || !std::isfinite(timeSeconds) || timeSeconds < 0.0 || !TransformIsFinite(transform) ||
        (!keyTranslate && !keyRotate && !keyScale))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "记录骨骼关键帧",
        .apply = [clipIndex, boneId, timeSeconds, transform, keyTranslate, keyRotate, keyScale, interpolation](
                     RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            const bool boneExists = std::any_of(
                draft.bones.begin(), draft.bones.end(), [boneId](const Bone& b) { return b.id == boneId; });
            if (!boneExists)
            {
                return CommandResult::Rejected;
            }
            AnimationClip& clip = draft.animations[clipIndex];
            BoneAnimationTrack& track = GetOrCreateBoneTrack(clip, boneId);
            bool anyChanged = false;
            if (keyTranslate)
            {
                anyChanged |= UpsertChannelKeyframe(track.translation.x, timeSeconds, transform.translation.x, interpolation);
                anyChanged |= UpsertChannelKeyframe(track.translation.y, timeSeconds, transform.translation.y, interpolation);
            }
            if (keyRotate)
            {
                anyChanged |= UpsertChannelKeyframe(track.rotationRadians, timeSeconds, transform.rotationRadians, interpolation);
            }
            if (keyScale)
            {
                anyChanged |= UpsertChannelKeyframe(track.scale.x, timeSeconds, transform.scale.x, interpolation);
                anyChanged |= UpsertChannelKeyframe(track.scale.y, timeSeconds, transform.scale.y, interpolation);
            }
            if (timeSeconds > clip.durationSeconds)
            {
                clip.durationSeconds = timeSeconds;
                anyChanged = true;
            }
            const std::size_t prevPoseCount = draft.currentPose.size();
            EraseBonePoseOverride(draft, boneId);
            if (draft.currentPose.size() != prevPoseCount)
            {
                anyChanged = true;
            }
            return anyChanged ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::SetBoneKeyframeCurve(std::size_t clipIndex,
                                                  BoneId boneId,
                                                  BoneChannelKind channel,
                                                  double timeSeconds,
                                                  AnimationCurve curve)
{
    if (boneId == kNoBone || !std::isfinite(timeSeconds) || !std::isfinite(curve.x1) || !std::isfinite(curve.y1) ||
        !std::isfinite(curve.x2) || !std::isfinite(curve.y2))
    {
        return CommandResult::Rejected;
    }
    curve.x1 = std::clamp(curve.x1, 0.0f, 1.0f);
    curve.x2 = std::clamp(curve.x2, 0.0f, 1.0f);

    return Execute(DocumentCommand{
        .label = "调整关键帧曲线",
        .apply = [clipIndex, boneId, channel, timeSeconds, curve](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            AnimationClip& clip = draft.animations[clipIndex];
            for (BoneAnimationTrack& track : clip.boneTracks)
            {
                if (track.boneId == boneId)
                {
                    AnimationChannel& ch = GetOrSelectChannel(track, channel);
                    for (AnimationKeyframe& kf : ch)
                    {
                        if (std::fabs(kf.timeSeconds - timeSeconds) <= kKeyTimeEpsilon)
                        {
                            kf.outgoing = curve;
                            return CommandResult::Applied;
                        }
                    }
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::MoveBoneKeyframeTime(std::size_t clipIndex,
                                                  BoneId boneId,
                                                  BoneChannelKind channel,
                                                  double oldTimeSeconds,
                                                  double newTimeSeconds)
{
    if (boneId == kNoBone || !std::isfinite(oldTimeSeconds) || !std::isfinite(newTimeSeconds) || newTimeSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    if (std::fabs(oldTimeSeconds - newTimeSeconds) <= kKeyTimeEpsilon)
    {
        return CommandResult::NoChange;
    }
    return Execute(DocumentCommand{
        .label = "移动关键帧时间",
        .apply = [clipIndex, boneId, channel, oldTimeSeconds, newTimeSeconds](RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            AnimationClip& clip = draft.animations[clipIndex];
            for (BoneAnimationTrack& track : clip.boneTracks)
            {
                if (track.boneId == boneId)
                {
                    AnimationChannel& ch = GetOrSelectChannel(track, channel);
                    std::size_t foundIdx = ch.size();
                    for (std::size_t i = 0; i < ch.size(); ++i)
                    {
                        if (std::fabs(ch[i].timeSeconds - oldTimeSeconds) <= kKeyTimeEpsilon)
                        {
                            foundIdx = i;
                            break;
                        }
                    }
                    if (foundIdx >= ch.size())
                    {
                        return CommandResult::Rejected;
                    }
                    AnimationKeyframe moved = ch[foundIdx];
                    ch.erase(ch.begin() + static_cast<std::ptrdiff_t>(foundIdx));
                    EraseChannelKeyframe(ch, newTimeSeconds);
                    moved.timeSeconds = newTimeSeconds;
                    ch.push_back(moved);
                    std::sort(ch.begin(), ch.end(), [](const AnimationKeyframe& a, const AnimationKeyframe& b) {
                        return a.timeSeconds < b.timeSeconds;
                    });
                    if (newTimeSeconds > clip.durationSeconds)
                    {
                        clip.durationSeconds = newTimeSeconds;
                    }
                    EraseBonePoseOverride(draft, boneId);
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::EditBoneKeyframe2D(std::size_t clipIndex,
                                                BoneId boneId,
                                                BoneChannelKind channel,
                                                double oldTimeSeconds,
                                                double newTimeSeconds,
                                                float newValue)
{
    if (boneId == kNoBone || !std::isfinite(oldTimeSeconds) || !std::isfinite(newTimeSeconds) ||
        newTimeSeconds < 0.0 || !std::isfinite(newValue))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "编辑关键帧（曲线）",
        .apply = [clipIndex, boneId, channel, oldTimeSeconds, newTimeSeconds, newValue](
                     RigDocument& draft) -> CommandResult {
            if (clipIndex >= draft.animations.size())
            {
                return CommandResult::Rejected;
            }
            AnimationClip& clip = draft.animations[clipIndex];
            for (BoneAnimationTrack& track : clip.boneTracks)
            {
                if (track.boneId == boneId)
                {
                    AnimationChannel& ch = GetOrSelectChannel(track, channel);
                    std::size_t foundIdx = ch.size();
                    for (std::size_t i = 0; i < ch.size(); ++i)
                    {
                        if (std::fabs(ch[i].timeSeconds - oldTimeSeconds) <= kKeyTimeEpsilon)
                        {
                            foundIdx = i;
                            break;
                        }
                    }
                    if (foundIdx >= ch.size())
                    {
                        return CommandResult::Rejected;
                    }
                    if (std::fabs(ch[foundIdx].timeSeconds - newTimeSeconds) <= kKeyTimeEpsilon &&
                        std::fabs(ch[foundIdx].value - newValue) <= 1e-5f)
                    {
                        return CommandResult::NoChange;
                    }
                    AnimationKeyframe moved = ch[foundIdx];
                    ch.erase(ch.begin() + static_cast<std::ptrdiff_t>(foundIdx));
                    if (std::fabs(oldTimeSeconds - newTimeSeconds) > kKeyTimeEpsilon)
                    {
                        EraseChannelKeyframe(ch, newTimeSeconds);
                    }
                    moved.timeSeconds = newTimeSeconds;
                    moved.value = newValue;
                    ch.push_back(moved);
                    std::sort(ch.begin(), ch.end(), [](const AnimationKeyframe& a, const AnimationKeyframe& b) {
                        return a.timeSeconds < b.timeSeconds;
                    });
                    if (newTimeSeconds > clip.durationSeconds)
                    {
                        clip.durationSeconds = newTimeSeconds;
                    }
                    EraseBonePoseOverride(draft, boneId);
                    return CommandResult::Applied;
                }
            }
            return CommandResult::Rejected;
        },
    });
}

CommandResult EditorSession::DeleteBoneKeyframe(std::size_t clipIndex,
                                                BoneId boneId,
                                                BoneChannelKind channel,
                                                double timeSeconds)
{
    return DeleteBoneKeyframes(clipIndex, {{boneId, timeSeconds, channel}});
}

CommandResult EditorSession::DeleteAllBoneKeyframesAtTime(std::size_t clipIndex, BoneId boneId, double timeSeconds)
{
    return DeleteBoneKeyframes(clipIndex, {{boneId, timeSeconds, std::nullopt}});
}

CommandResult EditorSession::DeleteBoneKeyframes(std::size_t clipIndex, std::vector<BoneKeyframeTarget> keys)
{
    if (clipIndex >= Document().animations.size() ||
        std::ranges::any_of(keys, [](const BoneKeyframeTarget& key) {
            return key.boneId == kNoBone || !std::isfinite(key.timeSeconds);
        }))
    {
        return CommandResult::Rejected;
    }
    if (keys.empty())
    {
        return CommandResult::NoChange;
    }
    return Execute(DocumentCommand{
        .label = "删除关键帧",
        .apply = [clipIndex, keys = std::move(keys)](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].boneTracks;
            bool changed = false;
            for (const auto& key : keys)
            {
                const auto track = std::ranges::find(tracks, key.boneId, &BoneAnimationTrack::boneId);
                if (track == tracks.end())
                {
                    continue;
                }
                if (key.channel)
                {
                    changed |= EraseChannelKeyframe(GetOrSelectChannel(*track, *key.channel), key.timeSeconds);
                    continue;
                }
                changed |= EraseChannelKeyframe(track->translation.x, key.timeSeconds);
                changed |= EraseChannelKeyframe(track->translation.y, key.timeSeconds);
                changed |= EraseChannelKeyframe(track->rotationRadians, key.timeSeconds);
                changed |= EraseChannelKeyframe(track->scale.x, key.timeSeconds);
                changed |= EraseChannelKeyframe(track->scale.y, key.timeSeconds);
                changed |= EraseChannelKeyframe(track->shearRadians.x, key.timeSeconds);
                changed |= EraseChannelKeyframe(track->shearRadians.y, key.timeSeconds);
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

bool EditorSession::Undo() noexcept
{
    if (!history_.Undo())
    {
        return false;
    }
    if (stepsFromSave_.has_value())
    {
        *stepsFromSave_ -= 1;
    }
    ++documentGeneration_;
    SanitizeSelection();
    return true;
}

bool EditorSession::Redo() noexcept
{
    if (!history_.Redo())
    {
        return false;
    }
    if (stepsFromSave_.has_value())
    {
        *stepsFromSave_ += 1;
    }
    ++documentGeneration_;
    SanitizeSelection();
    return true;
}

void EditorSession::SanitizeSelection() noexcept
{
    const RigDocument& doc = Document();
    switch (selection_.kind)
    {
    case SelectionKind::Document:
        return;

    case SelectionKind::Layer:
        if (FindLayer(selection_.layerId) == nullptr)
        {
            selection_ = EditorSelection{};
        }
        return;

    case SelectionKind::Bone:
    {
        const bool exists = std::any_of(doc.bones.begin(), doc.bones.end(), [this](const Bone& bone) {
            return bone.id != kNoBone && bone.id == selection_.boneId;
        });
        if (!exists)
        {
            selection_ = EditorSelection{};
        }
        return;
    }

    case SelectionKind::Mesh:
        if (selection_.index >= doc.meshes.size())
        {
            selection_ = EditorSelection{};
        }
        return;

    case SelectionKind::Animation:
        if (selection_.index >= doc.animations.size())
        {
            selection_ = EditorSelection{};
        }
        return;

    case SelectionKind::IkConstraint:
        if (FindIkConstraint(selection_.ikId) == nullptr)
        {
            selection_ = EditorSelection{};
        }
        return;

    case SelectionKind::SwayConstraint:
        if (FindSwayConstraint(selection_.swayId) == nullptr)
        {
            selection_ = EditorSelection{};
        }
        return;

    case SelectionKind::Pin:
        if (FindPin(selection_.index, selection_.pinId) == nullptr)
        {
            if (selection_.index < doc.meshes.size())
            {
                const std::size_t meshIdx = selection_.index;
                selection_ = EditorSelection{};
                selection_.kind = SelectionKind::Mesh;
                selection_.index = meshIdx;
            }
            else
            {
                selection_ = EditorSelection{};
            }
        }
        return;

    case SelectionKind::Slot:
    {
        const bool exists = std::any_of(doc.slots.begin(), doc.slots.end(), [this](const Slot& slot) {
            return slot.id != kNoSlot && slot.id == selection_.slotId;
        });
        if (!exists)
        {
            selection_ = EditorSelection{};
        }
        return;
    }
    }

    selection_ = EditorSelection{};
}
} // namespace aerig
