#include "SlotEvaluator.h"

#include "AffineTransform.h"
#include "AnimationChannel.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace aerig
{
namespace
{
double WrapSlotTime(double timeSeconds, double durationSeconds, AnimationPlayback playback)
{
    if (!std::isfinite(timeSeconds) || durationSeconds <= 0.0)
    {
        return 0.0;
    }
    if (playback == AnimationPlayback::Loop)
    {
        double wrapped = std::fmod(timeSeconds, durationSeconds);
        if (wrapped < 0.0)
        {
            wrapped += durationSeconds;
        }
        return wrapped;
    }
    return std::clamp(timeSeconds, 0.0, durationSeconds);
}

const Attachment* FindAttachmentInSkin(
    const Skin& skin, SlotId slotId, const std::string& attachmentName) noexcept
{
    for (const SkinEntry& entry : skin.entries)
    {
        if (entry.slotId == slotId && entry.attachmentName == attachmentName)
        {
            return &entry.attachment;
        }
    }
    return nullptr;
}

const Attachment* FindAttachmentInSkinByName(
    const Skin& skin, const std::string& attachmentName) noexcept
{
    for (const SkinEntry& entry : skin.entries)
    {
        if (entry.attachmentName == attachmentName || entry.attachment.name == attachmentName)
        {
            return &entry.attachment;
        }
    }
    return nullptr;
}

float SampleChannelOrDefault(const AnimationChannel& channel, double timeSeconds, float fallback)
{
    if (channel.empty())
    {
        return fallback;
    }
    const auto sampled = detail::SampleAnimationChannel(channel, timeSeconds, fallback);
    return sampled.value_or(fallback);
}
} // namespace

const Skin* FindSkin(const RigDocument& doc, const std::string& skinName) noexcept
{
    for (const Skin& skin : doc.skins)
    {
        if (skin.name == skinName)
        {
            return &skin;
        }
    }
    return nullptr;
}

const Slot* FindSlot(const RigDocument& doc, SlotId slotId) noexcept
{
    for (const Slot& slot : doc.slots)
    {
        if (slot.id == slotId)
        {
            return &slot;
        }
    }
    return nullptr;
}

ResolvedAttachment ResolveSlotAttachment(
    const RigDocument& doc, SlotId slotId, const std::string& attachmentName) noexcept
{
    ResolvedAttachment result{};
    if (slotId == kNoSlot || attachmentName.empty())
    {
        return result;
    }

    const Attachment* found = nullptr;

    // Active skins in reverse order so later active skins override earlier ones.
    for (auto it = doc.activeSkinNames.rbegin(); it != doc.activeSkinNames.rend(); ++it)
    {
        if (const Skin* skin = FindSkin(doc, *it))
        {
            if (const Attachment* att = FindAttachmentInSkin(*skin, slotId, attachmentName))
            {
                found = att;
                break;
            }
        }
    }

    // Fallback to "default" skin.
    if (found == nullptr)
    {
        if (const Skin* defaultSkin = FindSkin(doc, "default"))
        {
            found = FindAttachmentInSkin(*defaultSkin, slotId, attachmentName);
        }
    }

    if (found == nullptr)
    {
        return result;
    }

    result.attachment = found;
    result.geometrySource = found;

    // Resolve LinkedMesh parent geometry (with cycle guard).
    const Attachment* current = found;
    for (int depth = 0; depth < 8 && current != nullptr && current->type == AttachmentType::LinkedMesh; ++depth)
    {
        const Attachment* parent = nullptr;
        const std::string& targetSkinName =
            current->parentSkinName.empty() ? std::string("default") : current->parentSkinName;
        if (const Skin* parentSkin = FindSkin(doc, targetSkinName))
        {
            parent = FindAttachmentInSkin(*parentSkin, slotId, current->parentAttachmentName);
            if (parent == nullptr)
            {
                parent = FindAttachmentInSkinByName(*parentSkin, current->parentAttachmentName);
            }
        }
        if (parent == nullptr)
        {
            // Fallback search across all skins.
            for (const Skin& skin : doc.skins)
            {
                parent = FindAttachmentInSkin(skin, slotId, current->parentAttachmentName);
                if (parent != nullptr)
                {
                    break;
                }
            }
        }
        if (parent == nullptr || parent == current)
        {
            break;
        }
        current = parent;
        result.geometrySource = current;
    }

    return result;
}

std::vector<std::size_t> ApplyDrawOrderOffsets(
    const std::vector<Slot>& setupSlots,
    const std::vector<DrawOrderOffset>& offsets)
{
    const std::size_t n = setupSlots.size();
    std::vector<std::size_t> order(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        order[i] = i;
    }
    if (n == 0 || offsets.empty())
    {
        return order;
    }

    constexpr std::size_t kUnassigned = static_cast<std::size_t>(-1);
    std::vector<std::size_t> result(n, kUnassigned);
    std::vector<bool> moved(n, false);

    // Place offset slots at their target positions first.
    for (const DrawOrderOffset& off : offsets)
    {
        std::size_t setupIndex = kUnassigned;
        for (std::size_t i = 0; i < n; ++i)
        {
            if (setupSlots[i].id == off.slotId)
            {
                setupIndex = i;
                break;
            }
        }
        if (setupIndex == kUnassigned || moved[setupIndex])
        {
            continue;
        }
        const std::int64_t targetSigned = static_cast<std::int64_t>(setupIndex) + static_cast<std::int64_t>(off.offset);
        std::size_t target = static_cast<std::size_t>(
            std::clamp<std::int64_t>(targetSigned, 0, static_cast<std::int64_t>(n - 1)));
        // If target slot is already occupied by another offset, find nearest free slot.
        if (result[target] != kUnassigned)
        {
            bool placed = false;
            for (std::size_t d = 1; d < n; ++d)
            {
                if (target + d < n && result[target + d] == kUnassigned)
                {
                    target = target + d;
                    placed = true;
                    break;
                }
                if (target >= d && result[target - d] == kUnassigned)
                {
                    target = target - d;
                    placed = true;
                    break;
                }
            }
            if (!placed)
            {
                continue;
            }
        }
        result[target] = setupIndex;
        moved[setupIndex] = true;
    }

    // Fill remaining slots with unmoved setup slots in original relative order.
    std::size_t writePos = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        if (moved[i])
        {
            continue;
        }
        while (writePos < n && result[writePos] != kUnassigned)
        {
            ++writePos;
        }
        if (writePos < n)
        {
            result[writePos++] = i;
        }
    }

    return result;
}

EvaluatedSlotState EvaluateSlotsAtTime(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback)
{
    EvaluatedSlotState state;
    const std::size_t n = doc.slots.size();
    state.slots.resize(n);
    state.drawOrder.resize(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        const Slot& slot = doc.slots[i];
        EvaluatedSlot& eval = state.slots[i];
        eval.slotId = slot.id;
        eval.setupIndex = i;
        eval.boneId = slot.boneId;
        eval.attachmentName = slot.attachmentName;
        eval.color = slot.color;
        eval.darkColor = slot.darkColor;
        eval.hasDarkColor = slot.hasDarkColor;
        eval.blendMode = slot.blendMode;
        eval.visible = slot.visible;
        state.drawOrder[i] = i;
    }

    if (!activeClipIndex.has_value() || *activeClipIndex >= doc.animations.size())
    {
        return state;
    }

    const AnimationClip& clip = doc.animations[*activeClipIndex];
    const double sampleTime = WrapSlotTime(timeSeconds, clip.durationSeconds, playback);

    // Evaluate per-slot tracks.
    for (const SlotAnimationTrack& track : clip.slotTracks)
    {
        std::size_t slotIndex = n;
        for (std::size_t i = 0; i < n; ++i)
        {
            if (doc.slots[i].id == track.slotId)
            {
                slotIndex = i;
                break;
            }
        }
        if (slotIndex >= n)
        {
            continue;
        }

        EvaluatedSlot& eval = state.slots[slotIndex];

        // Stepped attachment keyframe: pick latest key with timeSeconds <= sampleTime.
        if (!track.attachmentKeys.empty())
        {
            const SlotAttachmentKeyframe* best = nullptr;
            for (const SlotAttachmentKeyframe& kf : track.attachmentKeys)
            {
                if (kf.timeSeconds <= sampleTime + 1e-9)
                {
                    if (best == nullptr || kf.timeSeconds >= best->timeSeconds)
                    {
                        best = &kf;
                    }
                }
            }
            if (best != nullptr)
            {
                eval.attachmentName = best->attachmentName;
            }
        }

        // Color channels (clamped to [0, 1]).
        eval.color.r = std::clamp(SampleChannelOrDefault(track.color.r, sampleTime, eval.color.r), 0.0f, 1.0f);
        eval.color.g = std::clamp(SampleChannelOrDefault(track.color.g, sampleTime, eval.color.g), 0.0f, 1.0f);
        eval.color.b = std::clamp(SampleChannelOrDefault(track.color.b, sampleTime, eval.color.b), 0.0f, 1.0f);
        eval.color.a = std::clamp(SampleChannelOrDefault(track.color.a, sampleTime, eval.color.a), 0.0f, 1.0f);

        // Dark color channels.
        const bool hasDarkKeys = !track.darkColor.r.empty() || !track.darkColor.g.empty() || !track.darkColor.b.empty();
        if (hasDarkKeys)
        {
            eval.hasDarkColor = true;
            eval.darkColor.r = std::clamp(SampleChannelOrDefault(track.darkColor.r, sampleTime, eval.darkColor.r), 0.0f, 1.0f);
            eval.darkColor.g = std::clamp(SampleChannelOrDefault(track.darkColor.g, sampleTime, eval.darkColor.g), 0.0f, 1.0f);
            eval.darkColor.b = std::clamp(SampleChannelOrDefault(track.darkColor.b, sampleTime, eval.darkColor.b), 0.0f, 1.0f);
        }
    }

    // Evaluate DrawOrder stepped keyframes.
    if (!clip.drawOrderKeys.empty())
    {
        const DrawOrderKeyframe* best = nullptr;
        for (const DrawOrderKeyframe& kf : clip.drawOrderKeys)
        {
            if (kf.timeSeconds <= sampleTime + 1e-9)
            {
                if (best == nullptr || kf.timeSeconds >= best->timeSeconds)
                {
                    best = &kf;
                }
            }
        }
        if (best != nullptr)
        {
            state.drawOrder = ApplyDrawOrderOffsets(doc.slots, best->offsets);
        }
    }

    return state;
}

std::vector<std::string> ListSlotAttachmentNames(const RigDocument& doc, SlotId slotId)
{
    std::vector<std::string> names;
    std::unordered_set<std::string> seen;

    auto collect = [&](const Skin& skin) {
        for (const SkinEntry& entry : skin.entries)
        {
            if (entry.slotId == slotId && !entry.attachmentName.empty() && seen.insert(entry.attachmentName).second)
            {
                names.push_back(entry.attachmentName);
            }
        }
    };

    if (const Skin* defaultSkin = FindSkin(doc, "default"))
    {
        collect(*defaultSkin);
    }
    for (const std::string& skinName : doc.activeSkinNames)
    {
        if (const Skin* skin = FindSkin(doc, skinName))
        {
            collect(*skin);
        }
    }
    return names;
}

bool IsBoneActiveInSkins(const RigDocument& doc, BoneId boneId) noexcept
{
    if (boneId == kNoBone)
    {
        return false;
    }

    // Check if any skin restricts this bone.
    bool restrictedToAnySkin = false;
    for (const Skin& skin : doc.skins)
    {
        if (std::find(skin.boneIds.begin(), skin.boneIds.end(), boneId) != skin.boneIds.end())
        {
            restrictedToAnySkin = true;
            break;
        }
    }
    if (!restrictedToAnySkin)
    {
        return true;
    }

    if (const Skin* defaultSkin = FindSkin(doc, "default"))
    {
        if (std::find(defaultSkin->boneIds.begin(), defaultSkin->boneIds.end(), boneId) != defaultSkin->boneIds.end())
        {
            return true;
        }
    }
    for (const std::string& activeName : doc.activeSkinNames)
    {
        if (const Skin* skin = FindSkin(doc, activeName))
        {
            if (std::find(skin->boneIds.begin(), skin->boneIds.end(), boneId) != skin->boneIds.end())
            {
                return true;
            }
        }
    }
    return false;
}

std::array<Vec2, 4> ComputeRegionAttachmentCorners(
    const Attachment& attachment, const glm::dmat3& boneWorld) noexcept
{
    const double halfW = static_cast<double>(attachment.width) * 0.5;
    const double halfH = static_cast<double>(attachment.height) * 0.5;
    const Transform2D localT{
        attachment.position,
        attachment.rotationRadians,
        attachment.scale,
        {0.0f, 0.0f},
    };
    const glm::dmat3 worldM = boneWorld * detail::MakeLocalMatrix(localT);

    const std::array<glm::dvec3, 4> localCorners = {
        glm::dvec3{-halfW, -halfH, 1.0}, // top-left
        glm::dvec3{ halfW, -halfH, 1.0}, // top-right
        glm::dvec3{ halfW,  halfH, 1.0}, // bottom-right
        glm::dvec3{-halfW,  halfH, 1.0}, // bottom-left
    };

    std::array<Vec2, 4> out{};
    for (std::size_t i = 0; i < 4; ++i)
    {
        const glm::dvec3 p = worldM * localCorners[i];
        out[i] = Vec2{static_cast<float>(p.x), static_cast<float>(p.y)};
    }
    return out;
}

Attachment BuildAttachmentFromLayer(
    const RigDocument& doc,
    const ImageLayer& layer,
    const glm::dmat3& boneWorldInverse)
{
    // If a Mesh is already bound to this layer, build a MeshAttachment; otherwise RegionAttachment.
    for (const Mesh& mesh : doc.meshes)
    {
        if (mesh.layerId == layer.id && !mesh.vertices.empty() && !mesh.triangleIndices.empty())
        {
            Attachment att;
            att.name = mesh.name.empty() ? layer.name : mesh.name;
            att.type = AttachmentType::Mesh;
            att.layerId = layer.id;
            att.path = layer.name;
            att.color = {1.0f, 1.0f, 1.0f, layer.opacity};
            att.hullVertexCount = mesh.hullVertexCount;
            att.vertices = mesh.vertices;
            att.triangleIndices = mesh.triangleIndices;
            return att;
        }
    }

    Attachment att;
    att.name = layer.name;
    att.type = AttachmentType::Region;
    att.layerId = layer.id;
    att.path = layer.name;
    att.color = {1.0f, 1.0f, 1.0f, layer.opacity};
    att.width = static_cast<float>(layer.width);
    att.height = static_cast<float>(layer.height);

    // Layer center in canvas space transformed into bone-local space.
    const double cx = static_cast<double>(layer.position.x) + static_cast<double>(layer.width) * 0.5;
    const double cy = static_cast<double>(layer.position.y) + static_cast<double>(layer.height) * 0.5;
    const glm::dvec3 localCenter = boneWorldInverse * glm::dvec3{cx, cy, 1.0};
    att.position = {static_cast<float>(localCenter.x), static_cast<float>(localCenter.y)};

    // Extract rotation/scale delta relative to boneWorldInverse.
    const glm::dvec2 localX = glm::dvec2(boneWorldInverse * glm::dvec3{std::cos(layer.rotationRadians), std::sin(layer.rotationRadians), 0.0});
    const double boneScaleX = std::hypot(localX.x, localX.y);
    const glm::dvec2 localY = glm::dvec2(boneWorldInverse * glm::dvec3{-std::sin(layer.rotationRadians), std::cos(layer.rotationRadians), 0.0});
    const double boneScaleY = std::hypot(localY.x, localY.y);
    att.rotationRadians = static_cast<float>(std::atan2(localX.y, localX.x));
    att.scale = {
        static_cast<float>(static_cast<double>(layer.scale.x) * (boneScaleX > 1e-6 ? boneScaleX : 1.0)),
        static_cast<float>(static_cast<double>(layer.scale.y) * (boneScaleY > 1e-6 ? boneScaleY : 1.0)),
    };
    return att;
}
} // namespace aerig
