#pragma once

#include "AnimationSampler.h"
#include "RigDocument.h"

#include <glm/mat3x3.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace aerig
{
struct ResolvedAttachment
{
    // Active attachment in the winning skin (or default skin).
    const Attachment* attachment = nullptr;
    // Geometry source: equals `attachment` for normal attachments, or points to
    // the parent Mesh attachment when `attachment->type == AttachmentType::LinkedMesh`.
    const Attachment* geometrySource = nullptr;
};

struct EvaluatedSlot
{
    SlotId slotId = kNoSlot;
    std::size_t setupIndex = 0;
    BoneId boneId = kNoBone;
    std::string attachmentName;
    ColorRgba color{1.0f, 1.0f, 1.0f, 1.0f};
    ColorRgb darkColor{0.0f, 0.0f, 0.0f};
    bool hasDarkColor = false;
    BlendMode blendMode = BlendMode::Normal;
    bool visible = true;
    bool operator==(const EvaluatedSlot&) const = default;
};

struct EvaluatedSlotState
{
    // Indexed by setup slot index (same size and order as doc.slots).
    std::vector<EvaluatedSlot> slots;
    // Effective draw order: indices into `slots`, from bottom-most to top-most.
    std::vector<std::size_t> drawOrder;
};

// Finds a skin by exact name, or nullptr if not found.
const Skin* FindSkin(const RigDocument& doc, const std::string& skinName) noexcept;

// Finds a slot by ID, or nullptr if not found.
const Slot* FindSlot(const RigDocument& doc, SlotId slotId) noexcept;

// Resolves `attachmentName` on `slotId` using `doc.activeSkinNames` (last active skin wins),
// falling back to the "default" skin. For LinkedMesh attachments, also resolves `geometrySource`.
ResolvedAttachment ResolveSlotAttachment(
    const RigDocument& doc, SlotId slotId, const std::string& attachmentName) noexcept;

// Evaluates all slots' active attachments, colors, darkColors, and draw order at `timeSeconds`.
// When `activeClipIndex` is nullopt or out of range, returns the setup slot state and setup draw order.
EvaluatedSlotState EvaluateSlotsAtTime(
    const RigDocument& doc,
    std::optional<std::size_t> activeClipIndex,
    double timeSeconds,
    AnimationPlayback playback = AnimationPlayback::Loop);

// Applies Spine-style draw order offsets to `slotCount` setup slots.
// Returns a permutation of [0 .. slotCount - 1] from bottom-most to top-most.
std::vector<std::size_t> ApplyDrawOrderOffsets(
    const std::vector<Slot>& setupSlots,
    const std::vector<DrawOrderOffset>& offsets);

// Lists unique attachment placeholder names available for `slotId` across active skins + "default" skin.
std::vector<std::string> ListSlotAttachmentNames(const RigDocument& doc, SlotId slotId);

// Returns true if `boneId` is not restricted to any skin, or is included in "default" or any active skin.
bool IsBoneActiveInSkins(const RigDocument& doc, BoneId boneId) noexcept;

// Computes the 4 world-space corners of a RegionAttachment:
// [0] = top-left (u=0, v=0), [1] = top-right (u=1, v=0),
// [2] = bottom-right (u=1, v=1), [3] = bottom-left (u=0, v=1).
// `boneWorld` should be the slot bone's world transform, or identity if unparented.
std::array<Vec2, 4> ComputeRegionAttachmentCorners(
    const Attachment& attachment, const glm::dmat3& boneWorld) noexcept;

// Creates a RegionAttachment (or MeshAttachment if a bound Mesh exists) from an ImageLayer.
Attachment BuildAttachmentFromLayer(
    const RigDocument& doc,
    const ImageLayer& layer,
    const glm::dmat3& boneWorldInverse);
} // namespace aerig
