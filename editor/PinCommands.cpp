#include "EditorSession.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace aerig
{
namespace
{
constexpr double kPinKeyEpsilon = 1e-4;

bool MeshHasBoneWeights(const Mesh& mesh) noexcept
{
    for (const Vertex& v : mesh.vertices)
    {
        for (const VertexWeight& w : v.weights)
        {
            if (w.boneId != kNoBone && w.weight > 0.0f)
            {
                return true;
            }
        }
    }
    return false;
}

const char* DefaultPinPrefix(PinKind kind) noexcept
{
    switch (kind)
    {
        case PinKind::Position: return "位置图钉 ";
        case PinKind::Bend: return "旋缩图钉 ";
        case PinKind::Starch: return "固定图钉 ";
        case PinKind::Rotate: return "旋转图钉 ";
        case PinKind::Scale: return "缩放图钉 ";
    }
    return "图钉 ";
}

bool ValidPin(const Pin& pin) noexcept
{
    const auto& sw = pin.sway;
    const auto& ph = pin.physics;
    return pin.id != kNoPin &&
           std::isfinite(pin.position.x) && std::isfinite(pin.position.y) &&
           std::isfinite(pin.targetPosition.x) && std::isfinite(pin.targetPosition.y) &&
           std::isfinite(pin.rotationRadians) &&
           std::isfinite(pin.scale) && pin.scale > 0.0f &&
           std::isfinite(pin.stiffness) && pin.stiffness >= 0.0f &&
           std::isfinite(pin.radius) && pin.radius >= 0.0f &&
           std::isfinite(sw.frequencyHz) && sw.frequencyHz >= 0.0f &&
           std::isfinite(sw.amplitudePx) && sw.amplitudePx >= 0.0f &&
           std::isfinite(sw.angleRadians) && std::isfinite(sw.phaseRadians) &&
           std::isfinite(sw.noiseStrength) && sw.noiseStrength >= 0.0f && sw.noiseStrength <= 1.0f &&
           std::isfinite(ph.inertia) && ph.inertia >= 0.0f && ph.inertia <= 1.0f &&
           std::isfinite(ph.strength) && ph.strength >= 0.0f &&
           std::isfinite(ph.damping) && ph.damping >= 0.0f &&
           std::isfinite(ph.mass) && ph.mass > 0.0f &&
           std::isfinite(ph.wind) && std::isfinite(ph.gravity) &&
           std::isfinite(ph.speedLimit) && ph.speedLimit >= 0.0f &&
           std::isfinite(ph.mix) && ph.mix >= 0.0f && ph.mix <= 1.0f;
}

void UpsertChannelKey(AnimationChannel& ch, double timeSeconds, float value, AnimationInterpolation interp)
{
    for (AnimationKeyframe& key : ch)
    {
        if (std::abs(key.timeSeconds - timeSeconds) <= kPinKeyEpsilon)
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

bool EraseChannelKey(AnimationChannel& ch, double timeSeconds)
{
    const auto removed = std::erase_if(ch, [timeSeconds](const AnimationKeyframe& k) {
        return std::abs(k.timeSeconds - timeSeconds) <= kPinKeyEpsilon;
    });
    return removed > 0;
}

bool IsPinTrackEmpty(const PinAnimationTrack& t) noexcept
{
    return t.targetPosition.x.empty() && t.targetPosition.y.empty() &&
           t.rotationRadians.empty() && t.scale.empty();
}
} // namespace

void EditorSession::SelectPin(std::size_t meshIndex, PinId pinId) noexcept
{
    selection_ = EditorSelection{};
    selection_.kind = SelectionKind::Pin;
    selection_.index = meshIndex;
    selection_.pinId = pinId;
    SanitizeSelection();
}

const Pin* EditorSession::FindPin(std::size_t meshIndex, PinId pinId) const noexcept
{
    const auto& meshes = Document().meshes;
    if (meshIndex >= meshes.size() || pinId == kNoPin)
    {
        return nullptr;
    }
    const auto& pins = meshes[meshIndex].pins;
    const auto it = std::ranges::find(pins, pinId, &Pin::id);
    return it == pins.end() ? nullptr : &*it;
}

CommandResult EditorSession::AddPin(std::size_t meshIndex, PinKind kind, Vec2 restPosition, PinId* outId)
{
    const bool allowPinEdit = (mode_ == EditorMode::Setup || Document().workspaceMode == WorkspaceMode::PinOnly);
    if (!allowPinEdit || meshIndex >= Document().meshes.size() ||
        !std::isfinite(restPosition.x) || !std::isfinite(restPosition.y))
    {
        return CommandResult::Rejected;
    }

    PinId createdId = kNoPin;
    const auto result = Execute(DocumentCommand{
        .label = "添加图钉",
        .apply = [meshIndex, kind, restPosition, &createdId](RigDocument& draft) {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            PinId nextId = 1;
            for (const Pin& existing : mesh.pins)
            {
                if (existing.id >= nextId)
                {
                    if (existing.id == std::numeric_limits<PinId>::max())
                    {
                        return CommandResult::Rejected;
                    }
                    nextId = existing.id + 1;
                }
            }
            Pin pin;
            pin.id = nextId;
            pin.name = std::string(DefaultPinPrefix(kind)) + std::to_string(nextId);
            pin.kind = kind;
            pin.position = restPosition;
            pin.targetPosition = restPosition;
            if (kind == PinKind::Starch)
            {
                pin.stiffness = 10.0f;
            }
            createdId = pin.id;
            mesh.pins.push_back(std::move(pin));

            if (mesh.deformationMode == DeformationMode::BonesOnly && kind != PinKind::Starch)
            {
                mesh.deformationMode = MeshHasBoneWeights(mesh)
                                           ? DeformationMode::BonesThenPins
                                           : DeformationMode::PinsOnly;
            }
            return CommandResult::Applied;
        },
    });
    if (result == CommandResult::Applied)
    {
        if (outId != nullptr)
        {
            *outId = createdId;
        }
        SelectPin(meshIndex, createdId);
    }
    return result;
}

CommandResult EditorSession::SetPinProperties(std::size_t meshIndex, Pin pin)
{
    const Pin* original = FindPin(meshIndex, pin.id);
    if (original == nullptr || !ValidPin(pin))
    {
        return CommandResult::Rejected;
    }
    if (pin.boneId != kNoBone && FindBone(pin.boneId) == nullptr)
    {
        return CommandResult::Rejected;
    }

    Pin sanitized = pin;
    if (mode_ != EditorMode::Setup)
    {
        sanitized.position = original->position;
        sanitized.kind = original->kind;
        sanitized.boneId = original->boneId;
    }
    if (*original == sanitized)
    {
        return CommandResult::NoChange;
    }

    return Execute(DocumentCommand{
        .label = "调整图钉",
        .apply = [meshIndex, sanitized = std::move(sanitized)](RigDocument& draft) mutable {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            auto& pins = draft.meshes[meshIndex].pins;
            auto it = std::ranges::find(pins, sanitized.id, &Pin::id);
            if (it == pins.end())
            {
                return CommandResult::Rejected;
            }
            *it = std::move(sanitized);
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeletePin(std::size_t meshIndex, PinId pinId)
{
    const bool allowPinEdit = (mode_ == EditorMode::Setup || Document().workspaceMode == WorkspaceMode::PinOnly);
    if (!allowPinEdit || FindPin(meshIndex, pinId) == nullptr)
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除图钉",
        .apply = [meshIndex, pinId](RigDocument& draft) {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            const auto removed = std::erase_if(draft.meshes[meshIndex].pins, [pinId](const Pin& p) {
                return p.id == pinId;
            });
            if (removed == 0)
            {
                return CommandResult::NoChange;
            }
            for (AnimationClip& clip : draft.animations)
            {
                std::erase_if(clip.pinTracks, [meshIndex, pinId](const PinAnimationTrack& t) {
                    return t.meshIndex == meshIndex && t.pinId == pinId;
                });
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::ResetMeshPinTargets(std::size_t meshIndex)
{
    if (meshIndex >= Document().meshes.size())
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "重置图钉姿态",
        .apply = [meshIndex](RigDocument& draft) {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            bool changed = false;
            for (Pin& pin : draft.meshes[meshIndex].pins)
            {
                if (pin.targetPosition.x != pin.position.x || pin.targetPosition.y != pin.position.y ||
                    pin.rotationRadians != 0.0f || pin.scale != 1.0f)
                {
                    pin.targetPosition = pin.position;
                    pin.rotationRadians = 0.0f;
                    pin.scale = 1.0f;
                    changed = true;
                }
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::SetMeshVertexStiffness(
    std::size_t meshIndex, std::vector<float> stiffness, std::string label)
{
    const bool allowPinEdit = (mode_ == EditorMode::Setup || Document().workspaceMode == WorkspaceMode::PinOnly);
    if (!allowPinEdit || meshIndex >= Document().meshes.size() ||
        stiffness.size() != Document().meshes[meshIndex].vertices.size())
    {
        return CommandResult::Rejected;
    }
    for (float s : stiffness)
    {
        if (!std::isfinite(s) || s < 0.0f)
        {
            return CommandResult::Rejected;
        }
    }
    if (Document().meshes[meshIndex].vertexStiffness == stiffness)
    {
        return CommandResult::NoChange;
    }
    if (label.empty())
    {
        label = "固定区域笔刷";
    }
    return Execute(DocumentCommand{
        .label = std::move(label),
        .apply = [meshIndex, stiffness = std::move(stiffness)](RigDocument& draft) mutable {
            if (meshIndex >= draft.meshes.size() ||
                draft.meshes[meshIndex].vertices.size() != stiffness.size())
            {
                return CommandResult::Rejected;
            }
            draft.meshes[meshIndex].vertexStiffness = std::move(stiffness);
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetMeshVertexOverlapDepth(
    std::size_t meshIndex, std::vector<float> overlapDepth, std::string label)
{
    const bool allowPinEdit = (mode_ == EditorMode::Setup || Document().workspaceMode == WorkspaceMode::PinOnly);
    if (!allowPinEdit || meshIndex >= Document().meshes.size() ||
        overlapDepth.size() != Document().meshes[meshIndex].vertices.size())
    {
        return CommandResult::Rejected;
    }
    for (float d : overlapDepth)
    {
        if (!std::isfinite(d))
        {
            return CommandResult::Rejected;
        }
    }
    if (Document().meshes[meshIndex].vertexOverlapDepth == overlapDepth)
    {
        return CommandResult::NoChange;
    }
    if (label.empty())
    {
        label = "重叠层次笔刷";
    }
    return Execute(DocumentCommand{
        .label = std::move(label),
        .apply = [meshIndex, overlapDepth = std::move(overlapDepth)](RigDocument& draft) mutable {
            if (meshIndex >= draft.meshes.size() ||
                draft.meshes[meshIndex].vertices.size() != overlapDepth.size())
            {
                return CommandResult::Rejected;
            }
            draft.meshes[meshIndex].vertexOverlapDepth = std::move(overlapDepth);
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::SetPinKeyframe(std::size_t clipIndex,
                                          std::size_t meshIndex,
                                          PinId pinId,
                                          double timeSeconds,
                                          Vec2 targetPosition,
                                          float rotationRadians,
                                          float scale,
                                          AnimationInterpolation interpolation)
{
    const auto& doc = Document();
    if (clipIndex >= doc.animations.size() || FindPin(meshIndex, pinId) == nullptr ||
        !std::isfinite(timeSeconds) || timeSeconds < 0.0 ||
        timeSeconds > doc.animations[clipIndex].durationSeconds ||
        !std::isfinite(targetPosition.x) || !std::isfinite(targetPosition.y) ||
        !std::isfinite(rotationRadians) || !std::isfinite(scale) || scale <= 0.0f)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = "图钉关键帧",
        .apply = [clipIndex, meshIndex, pinId, timeSeconds, targetPosition, rotationRadians, scale,
                  interpolation](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].pinTracks;
            const auto meshIdxU32 = static_cast<std::uint32_t>(meshIndex);
            auto it = std::ranges::find_if(tracks, [&](const PinAnimationTrack& t) {
                return t.meshIndex == meshIdxU32 && t.pinId == pinId;
            });
            if (it == tracks.end())
            {
                tracks.push_back({.meshIndex = meshIdxU32, .pinId = pinId});
                it = tracks.end() - 1;
            }
            const auto before = *it;
            UpsertChannelKey(it->targetPosition.x, timeSeconds, targetPosition.x, interpolation);
            UpsertChannelKey(it->targetPosition.y, timeSeconds, targetPosition.y, interpolation);
            UpsertChannelKey(it->rotationRadians, timeSeconds, rotationRadians, interpolation);
            UpsertChannelKey(it->scale, timeSeconds, scale, interpolation);
            return (*it == before) ? CommandResult::NoChange : CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::DeletePinKeyframe(
    std::size_t clipIndex, std::size_t meshIndex, PinId pinId, double timeSeconds)
{
    if (clipIndex >= Document().animations.size() || !std::isfinite(timeSeconds))
    {
        return CommandResult::Rejected;
    }
    return Execute(DocumentCommand{
        .label = "删除图钉关键帧",
        .apply = [clipIndex, meshIndex, pinId, timeSeconds](RigDocument& draft) {
            auto& tracks = draft.animations[clipIndex].pinTracks;
            const auto meshIdxU32 = static_cast<std::uint32_t>(meshIndex);
            auto it = std::ranges::find_if(tracks, [&](const PinAnimationTrack& t) {
                return t.meshIndex == meshIdxU32 && t.pinId == pinId;
            });
            if (it == tracks.end())
            {
                return CommandResult::NoChange;
            }
            bool changed = false;
            changed |= EraseChannelKey(it->targetPosition.x, timeSeconds);
            changed |= EraseChannelKey(it->targetPosition.y, timeSeconds);
            changed |= EraseChannelKey(it->rotationRadians, timeSeconds);
            changed |= EraseChannelKey(it->scale, timeSeconds);
            if (!changed)
            {
                return CommandResult::NoChange;
            }
            if (IsPinTrackEmpty(*it))
            {
                tracks.erase(it);
            }
            return CommandResult::Applied;
        },
    });
}

CommandResult EditorSession::ApplyPinChainAutoSway(std::size_t meshIndex,
                                                   PinId rootPinId,
                                                   const PinChainSwayConfig& config,
                                                   std::vector<PinId> selectedPinIds)
{
    if (meshIndex >= Document().meshes.size() ||
        !std::isfinite(config.frequencyHz) || config.frequencyHz < 0.0f ||
        !std::isfinite(config.tipAmplitudePx) || config.tipAmplitudePx < 0.0f ||
        !std::isfinite(config.delayRadiansPerStep) ||
        !std::isfinite(config.falloffExponent) || config.falloffExponent < 0.1f ||
        !std::isfinite(config.windAngleOffsetRadians) ||
        !std::isfinite(config.startPhaseRadians) ||
        !std::isfinite(config.noiseStrength) || config.noiseStrength < 0.0f || config.noiseStrength > 1.0f)
    {
        return CommandResult::Rejected;
    }

    const bool useExplicitSelection = selectedPinIds.size() >= 2;
    bool hasEligiblePin = false;
    for (const Pin& pin : Document().meshes[meshIndex].pins)
    {
        if (pin.enabled && pin.kind != PinKind::Starch)
        {
            if (!useExplicitSelection ||
                std::ranges::find(selectedPinIds, pin.id) != selectedPinIds.end())
            {
                hasEligiblePin = true;
                break;
            }
        }
    }
    if (!hasEligiblePin)
    {
        return CommandResult::Rejected;
    }

    return Execute(DocumentCommand{
        .label = useExplicitSelection ? "应用选中图钉 AutoSway 飘动" : "应用图钉链 AutoSway 飘动",
        .apply = [meshIndex, rootPinId, config, selectedPinIds = std::move(selectedPinIds),
                  useExplicitSelection](RigDocument& draft) {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            Mesh& mesh = draft.meshes[meshIndex];
            std::vector<std::size_t> chain;

            if (useExplicitSelection)
            {
                // 按用户多选顺序构建飘动链，仅对选中的图钉生效，其余图钉保持不变。
                chain.reserve(selectedPinIds.size());
                for (PinId pid : selectedPinIds)
                {
                    for (std::size_t i = 0; i < mesh.pins.size(); ++i)
                    {
                        if (mesh.pins[i].id == pid && mesh.pins[i].enabled && mesh.pins[i].kind != PinKind::Starch)
                        {
                            if (std::ranges::find(chain, i) == chain.end())
                            {
                                chain.push_back(i);
                            }
                            break;
                        }
                    }
                }
                if (chain.empty())
                {
                    return CommandResult::Rejected;
                }
            }
            else
            {
                std::vector<std::size_t> remaining;
                remaining.reserve(mesh.pins.size());
                for (std::size_t i = 0; i < mesh.pins.size(); ++i)
                {
                    if (mesh.pins[i].enabled && mesh.pins[i].kind != PinKind::Starch)
                    {
                        remaining.push_back(i);
                    }
                }
                if (remaining.empty())
                {
                    return CommandResult::Rejected;
                }

                chain.reserve(remaining.size());
                auto startIt = std::ranges::find_if(remaining, [&](std::size_t idx) {
                    return mesh.pins[idx].id == rootPinId;
                });
                if (startIt == remaining.end())
                {
                    startIt = remaining.begin();
                }
                chain.push_back(*startIt);
                remaining.erase(startIt);

                while (!remaining.empty())
                {
                    const Vec2 curPos = mesh.pins[chain.back()].position;
                    auto bestIt = remaining.begin();
                    double bestDistSq = std::numeric_limits<double>::infinity();
                    for (auto it = remaining.begin(); it != remaining.end(); ++it)
                    {
                        const Vec2 p = mesh.pins[*it].position;
                        const double dx = static_cast<double>(p.x) - curPos.x;
                        const double dy = static_cast<double>(p.y) - curPos.y;
                        const double d2 = dx * dx + dy * dy;
                        if (d2 < bestDistSq)
                        {
                            bestDistSq = d2;
                            bestIt = it;
                        }
                    }
                    chain.push_back(*bestIt);
                    remaining.erase(bestIt);
                }
            }

            std::vector<double> arc(chain.size(), 0.0);
            for (std::size_t k = 1; k < chain.size(); ++k)
            {
                const Vec2 a = mesh.pins[chain[k - 1]].position;
                const Vec2 b = mesh.pins[chain[k]].position;
                arc[k] = arc[k - 1] + std::hypot(static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y);
            }
            const double totalArc = arc.back();

            bool changed = false;
            for (std::size_t k = 0; k < chain.size(); ++k)
            {
                Pin& pin = mesh.pins[chain[k]];
                const PinSwayParams prev = pin.sway;
                if (k == 0 && config.fixRoot && chain.size() > 1)
                {
                    pin.sway.enabled = false;
                    pin.sway.amplitudePx = 0.0f;
                }
                else
                {
                    const double u = totalArc > 1e-4 ? std::clamp(arc[k] / totalArc, 0.0, 1.0) : 1.0;
                    double tx = 1.0;
                    double ty = 0.0;
                    if (chain.size() > 1)
                    {
                        const std::size_t prevK = k > 0 ? k - 1 : 0;
                        const std::size_t nextK = (k + 1 < chain.size()) ? k + 1 : k;
                        const Vec2 p0 = mesh.pins[chain[prevK]].position;
                        const Vec2 p1 = mesh.pins[chain[nextK]].position;
                        const double dx = static_cast<double>(p1.x) - p0.x;
                        const double dy = static_cast<double>(p1.y) - p0.y;
                        if (std::hypot(dx, dy) > 1e-4)
                        {
                            tx = dx;
                            ty = dy;
                        }
                    }
                    const float swayAngle =
                        static_cast<float>(std::atan2(ty, tx)) + std::numbers::pi_v<float> * 0.5f +
                        config.windAngleOffsetRadians;

                    pin.sway.enabled = true;
                    pin.sway.frequencyHz = config.frequencyHz;
                    pin.sway.amplitudePx =
                        config.tipAmplitudePx * static_cast<float>(std::pow(u, config.falloffExponent));
                    pin.sway.angleRadians = swayAngle;
                    pin.sway.phaseRadians =
                        config.startPhaseRadians - static_cast<float>(k) * config.delayRadiansPerStep;
                    pin.sway.noiseStrength = config.noiseStrength;
                    pin.sway.alignToClipLoop = config.alignToClipLoop;
                }
                if (!(pin.sway == prev))
                {
                    changed = true;
                }
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}

CommandResult EditorSession::ClearMeshPinSway(std::size_t meshIndex)
{
    if (meshIndex >= Document().meshes.size())
    {
        return CommandResult::Rejected;
    }
    const bool anyEnabled = std::ranges::any_of(
        Document().meshes[meshIndex].pins, [](const Pin& pin) { return pin.sway.enabled; });
    if (!anyEnabled)
    {
        return CommandResult::NoChange;
    }
    return Execute(DocumentCommand{
        .label = "清除图钉飘动",
        .apply = [meshIndex](RigDocument& draft) {
            if (meshIndex >= draft.meshes.size())
            {
                return CommandResult::Rejected;
            }
            bool changed = false;
            for (Pin& pin : draft.meshes[meshIndex].pins)
            {
                if (pin.sway.enabled)
                {
                    pin.sway.enabled = false;
                    changed = true;
                }
            }
            return changed ? CommandResult::Applied : CommandResult::NoChange;
        },
    });
}
} // namespace aerig
