#include "EditorSession.h"

#include "BoneTransforms.h"
#include "SlotEvaluator.h"

#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace aerig
{
namespace
{
constexpr double kSlotKeyEpsilon = 1e-4;

SlotId AllocateSlotId(const RigDocument& doc) noexcept
{
    SlotId maxId = 0;
    for (const Slot& slot : doc.slots)
    {
        if (slot.id > maxId)
        {
            maxId = slot.id;
        }
    }
    return maxId + 1;
}

Skin& FindOrCreateSkin(RigDocument& doc, const std::string& skinName)
{
    for (Skin& skin : doc.skins)
    {
        if (skin.name == skinName)
        {
            return skin;
        }
    }
    Skin skin;
    skin.name = skinName;
    doc.skins.push_back(std::move(skin));
    return doc.skins.back();
}

SlotAnimationTrack& FindOrCreateSlotTrack(AnimationClip& clip, SlotId slotId)
{
    for (SlotAnimationTrack& track : clip.slotTracks)
    {
        if (track.slotId == slotId)
        {
            return track;
        }
    }
    SlotAnimationTrack track;
    track.slotId = slotId;
    clip.slotTracks.push_back(std::move(track));
    return clip.slotTracks.back();
}

void UpsertChannelKeyframe(AnimationChannel& channel, double timeSeconds, float value)
{
    for (AnimationKeyframe& kf : channel)
    {
        if (std::fabs(kf.timeSeconds - timeSeconds) <= kSlotKeyEpsilon)
        {
            kf.value = value;
            return;
        }
    }
    channel.push_back(AnimationKeyframe{timeSeconds, value, AnimationCurve{}});
    std::sort(channel.begin(), channel.end(), [](const AnimationKeyframe& a, const AnimationKeyframe& b) {
        return a.timeSeconds < b.timeSeconds;
    });
}

template<class Fn>
CommandResult ApplySlotEdit(EditorSession& session, std::string label, Fn&& fn)
{
    return session.Execute(DocumentCommand{
        .label = std::move(label),
        .apply = [fn = std::forward<Fn>(fn)](RigDocument& doc) mutable -> CommandResult {
            return fn(doc) ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}
} // namespace

void EditorSession::SelectSlot(SlotId slotId) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::Slot;
    selection_.slotId = slotId;
    SanitizeSelection();
}

SlotId EditorSession::CreateSlot(std::string name, BoneId boneId)
{
    SlotId createdId = kNoSlot;
    const CommandResult result = ApplySlotEdit(*this, "新建插槽", [&](RigDocument& doc) {
        createdId = AllocateSlotId(doc);
        Slot slot;
        slot.id = createdId;
        slot.name = name.empty() ? ("插槽 " + std::to_string(createdId)) : std::move(name);
        slot.boneId = boneId;
        doc.slots.push_back(std::move(slot));
        // Ensure "default" skin exists.
        (void)FindOrCreateSkin(doc, "default");
        return true;
    });
    if (result == CommandResult::Applied && createdId != kNoSlot)
    {
        SelectSlot(createdId);
        return createdId;
    }
    return kNoSlot;
}

SlotId EditorSession::CreateSlotFromLayer(LayerId layerId, BoneId boneId, std::string skinName)
{
    if (layerId == kNoLayer)
    {
        return kNoSlot;
    }
    if (skinName.empty())
    {
        skinName = "default";
    }

    SlotId createdId = kNoSlot;
    const CommandResult result = ApplySlotEdit(*this, "从图层创建插槽", [&](RigDocument& doc) {
        const ImageLayer* layer = nullptr;
        for (const ImageLayer& candidate : doc.layers)
        {
            if (candidate.id == layerId)
            {
                layer = &candidate;
                break;
            }
        }
        if (layer == nullptr)
        {
            return false;
        }

        glm::dmat3 boneWorldInv(1.0);
        if (boneId != kNoBone && !doc.bones.empty())
        {
            if (const auto worlds = SolveBoneWorldTransforms(doc.bones))
            {
                for (std::size_t i = 0; i < doc.bones.size(); ++i)
                {
                    if (doc.bones[i].id == boneId && i < worlds->size())
                    {
                        const double det = glm::determinant((*worlds)[i]);
                        if (std::fabs(det) > 1e-8)
                        {
                            boneWorldInv = glm::inverse((*worlds)[i]);
                        }
                        break;
                    }
                }
            }
        }

        createdId = AllocateSlotId(doc);
        Attachment att = BuildAttachmentFromLayer(doc, *layer, boneWorldInv);
        const std::string attKey = att.name.empty() ? ("attachment_" + std::to_string(createdId)) : att.name;

        Slot slot;
        slot.id = createdId;
        slot.name = layer->name.empty() ? ("插槽 " + std::to_string(createdId)) : layer->name;
        slot.boneId = boneId;
        slot.attachmentName = attKey;
        slot.visible = layer->visible;
        doc.slots.push_back(std::move(slot));

        Skin& targetSkin = FindOrCreateSkin(doc, skinName);
        targetSkin.entries.push_back(SkinEntry{createdId, attKey, std::move(att)});
        return true;
    });
    if (result == CommandResult::Applied && createdId != kNoSlot)
    {
        SelectSlot(createdId);
        return createdId;
    }
    return kNoSlot;
}

CommandResult EditorSession::DeleteSlot(SlotId slotId)
{
    if (slotId == kNoSlot)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除插槽", [&](RigDocument& doc) {
        const auto it = std::find_if(doc.slots.begin(), doc.slots.end(), [&](const Slot& s) {
            return s.id == slotId;
        });
        if (it == doc.slots.end())
        {
            return false;
        }
        doc.slots.erase(it);
        for (Skin& skin : doc.skins)
        {
            std::erase_if(skin.entries, [&](const SkinEntry& e) { return e.slotId == slotId; });
        }
        for (AnimationClip& clip : doc.animations)
        {
            std::erase_if(clip.slotTracks, [&](const SlotAnimationTrack& t) { return t.slotId == slotId; });
            for (DrawOrderKeyframe& kf : clip.drawOrderKeys)
            {
                std::erase_if(kf.offsets, [&](const DrawOrderOffset& o) { return o.slotId == slotId; });
            }
        }
        return true;
    });
}

CommandResult EditorSession::UpdateSlot(const Slot& updated, std::string label)
{
    if (updated.id == kNoSlot)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, std::move(label), [&](RigDocument& doc) {
        for (Slot& slot : doc.slots)
        {
            if (slot.id == updated.id)
            {
                if (slot == updated)
                {
                    return false;
                }
                slot = updated;
                return true;
            }
        }
        return false;
    });
}

CommandResult EditorSession::MoveSlotOrder(SlotId slotId, int delta)
{
    if (slotId == kNoSlot || delta == 0)
    {
        return CommandResult::NoChange;
    }
    return ApplySlotEdit(*this, "调整插槽绘制顺序", [&](RigDocument& doc) {
        std::size_t idx = doc.slots.size();
        for (std::size_t i = 0; i < doc.slots.size(); ++i)
        {
            if (doc.slots[i].id == slotId)
            {
                idx = i;
                break;
            }
        }
        if (idx >= doc.slots.size())
        {
            return false;
        }
        const std::int64_t targetSigned = static_cast<std::int64_t>(idx) + static_cast<std::int64_t>(delta);
        const std::size_t target = static_cast<std::size_t>(
            std::clamp<std::int64_t>(targetSigned, 0, static_cast<std::int64_t>(doc.slots.size() - 1)));
        if (target == idx)
        {
            return false;
        }
        Slot moved = std::move(doc.slots[idx]);
        doc.slots.erase(doc.slots.begin() + static_cast<std::ptrdiff_t>(idx));
        doc.slots.insert(doc.slots.begin() + static_cast<std::ptrdiff_t>(target), std::move(moved));
        return true;
    });
}

CommandResult EditorSession::CreateSkin(std::string name)
{
    if (name.empty())
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "新建皮肤", [&](RigDocument& doc) {
        if (FindSkin(doc, name) != nullptr)
        {
            return false;
        }
        Skin skin;
        skin.name = std::move(name);
        doc.skins.push_back(std::move(skin));
        return true;
    });
}

CommandResult EditorSession::DeleteSkin(std::string name)
{
    if (name.empty() || name == "default")
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除皮肤", [&](RigDocument& doc) {
        const auto it = std::find_if(doc.skins.begin(), doc.skins.end(), [&](const Skin& s) {
            return s.name == name;
        });
        if (it == doc.skins.end())
        {
            return false;
        }
        doc.skins.erase(it);
        std::erase(doc.activeSkinNames, name);
        return true;
    });
}

CommandResult EditorSession::SetActiveSkins(std::vector<std::string> skinNames)
{
    return ApplySlotEdit(*this, "切换激活皮肤", [&](RigDocument& doc) {
        if (doc.activeSkinNames == skinNames)
        {
            return false;
        }
        doc.activeSkinNames = std::move(skinNames);
        return true;
    });
}

CommandResult EditorSession::SetSkinAttachment(
    const std::string& skinName,
    SlotId slotId,
    std::string attachmentName,
    Attachment attachment)
{
    if (skinName.empty() || slotId == kNoSlot || attachmentName.empty())
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "设置皮肤附件", [&](RigDocument& doc) {
        if (FindSlot(doc, slotId) == nullptr)
        {
            return false;
        }
        Skin& skin = FindOrCreateSkin(doc, skinName);
        for (SkinEntry& entry : skin.entries)
        {
            if (entry.slotId == slotId && entry.attachmentName == attachmentName)
            {
                if (entry.attachment == attachment)
                {
                    return false;
                }
                entry.attachment = std::move(attachment);
                return true;
            }
        }
        skin.entries.push_back(SkinEntry{slotId, std::move(attachmentName), std::move(attachment)});
        return true;
    });
}

CommandResult EditorSession::RemoveSkinAttachment(
    const std::string& skinName,
    SlotId slotId,
    const std::string& attachmentName)
{
    if (skinName.empty() || slotId == kNoSlot || attachmentName.empty())
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "移除皮肤附件", [&](RigDocument& doc) {
        for (Skin& skin : doc.skins)
        {
            if (skin.name == skinName)
            {
                const std::size_t before = skin.entries.size();
                std::erase_if(skin.entries, [&](const SkinEntry& e) {
                    return e.slotId == slotId && e.attachmentName == attachmentName;
                });
                return skin.entries.size() != before;
            }
        }
        return false;
    });
}

CommandResult EditorSession::SetSlotAttachmentKeyframe(
    std::size_t clipIndex,
    SlotId slotId,
    double timeSeconds,
    std::string attachmentName)
{
    if (slotId == kNoSlot || !std::isfinite(timeSeconds) || timeSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "插槽附件关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size() || FindSlot(doc, slotId) == nullptr)
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        if (timeSeconds > clip.durationSeconds)
        {
            clip.durationSeconds = timeSeconds;
        }
        SlotAnimationTrack& track = FindOrCreateSlotTrack(clip, slotId);
        for (SlotAttachmentKeyframe& kf : track.attachmentKeys)
        {
            if (std::fabs(kf.timeSeconds - timeSeconds) <= kSlotKeyEpsilon)
            {
                kf.attachmentName = std::move(attachmentName);
                return true;
            }
        }
        track.attachmentKeys.push_back(SlotAttachmentKeyframe{timeSeconds, std::move(attachmentName)});
        std::sort(track.attachmentKeys.begin(), track.attachmentKeys.end(),
                  [](const SlotAttachmentKeyframe& a, const SlotAttachmentKeyframe& b) {
                      return a.timeSeconds < b.timeSeconds;
                  });
        return true;
    });
}

CommandResult EditorSession::DeleteSlotAttachmentKeyframe(
    std::size_t clipIndex,
    SlotId slotId,
    double timeSeconds)
{
    if (slotId == kNoSlot || !std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除插槽附件关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size())
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        for (SlotAnimationTrack& track : clip.slotTracks)
        {
            if (track.slotId == slotId)
            {
                const std::size_t before = track.attachmentKeys.size();
                std::erase_if(track.attachmentKeys, [&](const SlotAttachmentKeyframe& kf) {
                    return std::fabs(kf.timeSeconds - timeSeconds) <= kSlotKeyEpsilon;
                });
                return track.attachmentKeys.size() != before;
            }
        }
        return false;
    });
}

CommandResult EditorSession::SetSlotColorKeyframe(
    std::size_t clipIndex,
    SlotId slotId,
    double timeSeconds,
    ColorRgba color,
    std::optional<ColorRgb> darkColor)
{
    if (slotId == kNoSlot || !std::isfinite(timeSeconds) || timeSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "插槽颜色关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size() || FindSlot(doc, slotId) == nullptr)
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        if (timeSeconds > clip.durationSeconds)
        {
            clip.durationSeconds = timeSeconds;
        }
        SlotAnimationTrack& track = FindOrCreateSlotTrack(clip, slotId);
        UpsertChannelKeyframe(track.color.r, timeSeconds, std::clamp(color.r, 0.0f, 1.0f));
        UpsertChannelKeyframe(track.color.g, timeSeconds, std::clamp(color.g, 0.0f, 1.0f));
        UpsertChannelKeyframe(track.color.b, timeSeconds, std::clamp(color.b, 0.0f, 1.0f));
        UpsertChannelKeyframe(track.color.a, timeSeconds, std::clamp(color.a, 0.0f, 1.0f));
        if (darkColor.has_value())
        {
            UpsertChannelKeyframe(track.darkColor.r, timeSeconds, std::clamp(darkColor->r, 0.0f, 1.0f));
            UpsertChannelKeyframe(track.darkColor.g, timeSeconds, std::clamp(darkColor->g, 0.0f, 1.0f));
            UpsertChannelKeyframe(track.darkColor.b, timeSeconds, std::clamp(darkColor->b, 0.0f, 1.0f));
        }
        return true;
    });
}

CommandResult EditorSession::SetDrawOrderKeyframe(
    std::size_t clipIndex,
    double timeSeconds,
    std::vector<DrawOrderOffset> offsets)
{
    if (!std::isfinite(timeSeconds) || timeSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "绘制顺序关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size())
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        if (timeSeconds > clip.durationSeconds)
        {
            clip.durationSeconds = timeSeconds;
        }
        for (DrawOrderKeyframe& kf : clip.drawOrderKeys)
        {
            if (std::fabs(kf.timeSeconds - timeSeconds) <= kSlotKeyEpsilon)
            {
                kf.offsets = std::move(offsets);
                return true;
            }
        }
        clip.drawOrderKeys.push_back(DrawOrderKeyframe{timeSeconds, std::move(offsets)});
        std::sort(clip.drawOrderKeys.begin(), clip.drawOrderKeys.end(),
                  [](const DrawOrderKeyframe& a, const DrawOrderKeyframe& b) {
                      return a.timeSeconds < b.timeSeconds;
                  });
        return true;
    });
}

CommandResult EditorSession::DeleteDrawOrderKeyframe(std::size_t clipIndex, double timeSeconds)
{
    if (!std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除绘制顺序关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size())
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        const std::size_t before = clip.drawOrderKeys.size();
        std::erase_if(clip.drawOrderKeys, [&](const DrawOrderKeyframe& kf) {
            return std::fabs(kf.timeSeconds - timeSeconds) <= kSlotKeyEpsilon;
        });
        return clip.drawOrderKeys.size() != before;
    });
}

CommandResult EditorSession::SetBoneTransformMode(BoneId boneId, BoneTransformMode mode)
{
    if (boneId == kNoBone)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "修改骨骼继承模式", [&](RigDocument& doc) {
        for (Bone& b : doc.bones)
        {
            if (b.id == boneId)
            {
                if (b.transformMode == mode)
                {
                    return false;
                }
                b.transformMode = mode;
                return true;
            }
        }
        return false;
    });
}

std::uint32_t EditorSession::CreateTransformConstraint(
    std::string name, std::vector<BoneId> boneIds, BoneId targetBoneId)
{
    if (boneIds.empty() || targetBoneId == kNoBone)
    {
        return 0;
    }
    std::uint32_t createdId = 0;
    const CommandResult res = ApplySlotEdit(*this, "新建变换约束", [&](RigDocument& doc) {
        std::uint32_t maxId = 0;
        for (const auto& tc : doc.transformConstraints)
        {
            maxId = std::max(maxId, tc.id);
        }
        createdId = maxId + 1;
        TransformConstraint tc;
        tc.id = createdId;
        tc.name = name.empty() ? ("变换约束 " + std::to_string(createdId)) : std::move(name);
        tc.boneIds = std::move(boneIds);
        tc.targetBoneId = targetBoneId;
        doc.transformConstraints.push_back(std::move(tc));
        doc.constraintOrder.push_back({ConstraintKind::Transform, createdId});
        return true;
    });
    return res == CommandResult::Applied ? createdId : 0;
}

CommandResult EditorSession::UpdateTransformConstraint(const TransformConstraint& updated)
{
    if (updated.id == 0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "编辑变换约束", [&](RigDocument& doc) {
        for (auto& tc : doc.transformConstraints)
        {
            if (tc.id == updated.id)
            {
                if (tc == updated)
                {
                    return false;
                }
                tc = updated;
                return true;
            }
        }
        return false;
    });
}

CommandResult EditorSession::DeleteTransformConstraint(std::uint32_t id)
{
    if (id == 0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除变换约束", [&](RigDocument& doc) {
        const std::size_t before = doc.transformConstraints.size();
        std::erase_if(doc.transformConstraints, [&](const TransformConstraint& tc) { return tc.id == id; });
        if (doc.transformConstraints.size() == before)
        {
            return false;
        }
        std::erase_if(doc.constraintOrder, [&](const ConstraintOrderItem& item) {
            return item.kind == ConstraintKind::Transform && item.targetId == id;
        });
        return true;
    });
}

std::uint32_t EditorSession::CreatePathConstraint(
    std::string name, std::vector<BoneId> boneIds, SlotId targetSlotId)
{
    if (boneIds.empty() || targetSlotId == kNoSlot)
    {
        return 0;
    }
    std::uint32_t createdId = 0;
    const CommandResult res = ApplySlotEdit(*this, "新建路径约束", [&](RigDocument& doc) {
        std::uint32_t maxId = 0;
        for (const auto& pc : doc.pathConstraints)
        {
            maxId = std::max(maxId, pc.id);
        }
        createdId = maxId + 1;
        PathConstraint pc;
        pc.id = createdId;
        pc.name = name.empty() ? ("路径约束 " + std::to_string(createdId)) : std::move(name);
        pc.boneIds = std::move(boneIds);
        pc.targetSlotId = targetSlotId;
        doc.pathConstraints.push_back(std::move(pc));
        doc.constraintOrder.push_back({ConstraintKind::Path, createdId});
        return true;
    });
    return res == CommandResult::Applied ? createdId : 0;
}

CommandResult EditorSession::UpdatePathConstraint(const PathConstraint& updated)
{
    if (updated.id == 0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "编辑路径约束", [&](RigDocument& doc) {
        for (auto& pc : doc.pathConstraints)
        {
            if (pc.id == updated.id)
            {
                if (pc == updated)
                {
                    return false;
                }
                pc = updated;
                return true;
            }
        }
        return false;
    });
}

CommandResult EditorSession::DeletePathConstraint(std::uint32_t id)
{
    if (id == 0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除路径约束", [&](RigDocument& doc) {
        const std::size_t before = doc.pathConstraints.size();
        std::erase_if(doc.pathConstraints, [&](const PathConstraint& pc) { return pc.id == id; });
        if (doc.pathConstraints.size() == before)
        {
            return false;
        }
        std::erase_if(doc.constraintOrder, [&](const ConstraintOrderItem& item) {
            return item.kind == ConstraintKind::Path && item.targetId == id;
        });
        return true;
    });
}

CommandResult EditorSession::AddEvent(EventData ev)
{
    if (ev.name.empty())
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "新建事件", [&](RigDocument& doc) {
        for (const auto& existing : doc.events)
        {
            if (existing.name == ev.name)
            {
                return false;
            }
        }
        doc.events.push_back(std::move(ev));
        return true;
    });
}

CommandResult EditorSession::DeleteEvent(const std::string& name)
{
    if (name.empty())
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除事件", [&](RigDocument& doc) {
        const std::size_t before = doc.events.size();
        std::erase_if(doc.events, [&](const EventData& e) { return e.name == name; });
        if (doc.events.size() == before)
        {
            return false;
        }
        for (AnimationClip& clip : doc.animations)
        {
            std::erase_if(clip.eventKeys, [&](const EventKeyframe& kf) { return kf.eventName == name; });
        }
        return true;
    });
}

CommandResult EditorSession::SetEventKeyframe(std::size_t clipIndex, EventKeyframe keyframe)
{
    if (keyframe.eventName.empty() || !std::isfinite(keyframe.timeSeconds) || keyframe.timeSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "添加事件关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size())
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        if (keyframe.timeSeconds > clip.durationSeconds)
        {
            clip.durationSeconds = keyframe.timeSeconds;
        }
        for (EventKeyframe& existing : clip.eventKeys)
        {
            if (existing.eventName == keyframe.eventName &&
                std::fabs(existing.timeSeconds - keyframe.timeSeconds) <= kSlotKeyEpsilon)
            {
                existing = std::move(keyframe);
                return true;
            }
        }
        clip.eventKeys.push_back(std::move(keyframe));
        std::sort(clip.eventKeys.begin(), clip.eventKeys.end(),
                  [](const EventKeyframe& a, const EventKeyframe& b) {
                      return a.timeSeconds < b.timeSeconds;
                  });
        return true;
    });
}

CommandResult EditorSession::DeleteEventKeyframe(
    std::size_t clipIndex, const std::string& eventName, double timeSeconds)
{
    if (eventName.empty() || !std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "删除事件关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size())
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        const std::size_t before = clip.eventKeys.size();
        std::erase_if(clip.eventKeys, [&](const EventKeyframe& kf) {
            return kf.eventName == eventName && std::fabs(kf.timeSeconds - timeSeconds) <= kSlotKeyEpsilon;
        });
        return clip.eventKeys.size() != before;
    });
}

CommandResult EditorSession::SetDeformKeyframe(
    std::size_t clipIndex,
    std::string skinName,
    SlotId slotId,
    std::string attachmentName,
    DeformKeyframe keyframe)
{
    if (slotId == kNoSlot || attachmentName.empty() || !std::isfinite(keyframe.timeSeconds) ||
        keyframe.timeSeconds < 0.0)
    {
        return CommandResult::Rejected;
    }
    return ApplySlotEdit(*this, "网格变形关键帧", [&](RigDocument& doc) {
        if (clipIndex >= doc.animations.size())
        {
            return false;
        }
        AnimationClip& clip = doc.animations[clipIndex];
        if (keyframe.timeSeconds > clip.durationSeconds)
        {
            clip.durationSeconds = keyframe.timeSeconds;
        }
        DeformAnimationTrack* track = nullptr;
        for (DeformAnimationTrack& t : clip.deformTracks)
        {
            if (t.skinName == skinName && t.slotId == slotId && t.attachmentName == attachmentName)
            {
                track = &t;
                break;
            }
        }
        if (track == nullptr)
        {
            clip.deformTracks.push_back(DeformAnimationTrack{
                std::move(skinName), slotId, std::move(attachmentName), {}});
            track = &clip.deformTracks.back();
        }
        for (DeformKeyframe& existing : track->keys)
        {
            if (std::fabs(existing.timeSeconds - keyframe.timeSeconds) <= kSlotKeyEpsilon)
            {
                existing = std::move(keyframe);
                return true;
            }
        }
        track->keys.push_back(std::move(keyframe));
        std::sort(track->keys.begin(), track->keys.end(),
                  [](const DeformKeyframe& a, const DeformKeyframe& b) {
                      return a.timeSeconds < b.timeSeconds;
                  });
        return true;
    });
}
} // namespace aerig
