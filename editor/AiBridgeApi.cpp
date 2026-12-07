#include "AiBridgeApi.h"

#include "BoneTransforms.h"
#include "EditorSession.h"
#include "OffscreenRenderer.h"
#include "PhysicsPresets.h"
#include "PngOutput.h"
#include "SwayPresets.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace aerig
{
namespace
{
using Json = nlohmann::json;

AiBridgeResponse Reply(Json value, int status = 200)
{
    return {status, "application/json", value.dump(-1, ' ', false, Json::error_handler_t::replace)};
}

struct Rejected : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

void Require(bool condition, const char* message)
{
    if (!condition)
    {
        throw std::invalid_argument(message);
    }
}

double Number(const Json& value, double min = -1e6, double max = 1e6)
{
    Require(value.is_number(), "Expected a number");
    const double number = value.get<double>();
    Require(std::isfinite(number) && number >= min && number <= max, "Number out of range");
    return number;
}

std::uint32_t Index(const Json& value, std::uint32_t min = 0)
{
    Require(value.is_number_integer(), "Expected an integer ID or index");
    return static_cast<std::uint32_t>(Number(value, min, std::numeric_limits<std::uint32_t>::max()));
}

std::string Name(const Json& value)
{
    auto name = value.get<std::string>();
    Require(!name.empty() && name.size() <= 128 && name.find('\0') == name.npos, "Invalid name");
    return name;
}

Vec2 Vector(const Json& value)
{
    Require(value.is_array() && value.size() == 2, "Expected an [x, y] pair");
    return {static_cast<float>(Number(value[0])), static_cast<float>(Number(value[1]))};
}

const Json& Array(const Json& object, const char* field)
{
    const auto& values = object.at(field);
    Require(values.is_array() && !values.empty() && values.size() <= 256,
            "Expected an array with 1 to 256 items");
    return values;
}

std::vector<BoneId> BoneIds(const Json& object)
{
    std::vector<BoneId> result;
    for (const auto& id : Array(object, "boneIds"))
    {
        result.push_back(Index(id, 1));
    }
    return result;
}

void SetFloat(const Json& object, const char* key, float& destination, float min = -1e6f, float max = 1e6f)
{
    if (object.contains(key))
    {
        destination = static_cast<float>(Number(object.at(key), min, max));
    }
}

void CheckResult(CommandResult result, bool& changed, const char* context)
{
    if (result == CommandResult::Rejected)
    {
        throw Rejected(context);
    }
    changed |= result == CommandResult::Applied;
}

CommandResult Result(bool changed)
{
    return changed ? CommandResult::Applied : CommandResult::NoChange;
}

Json ChangeResponse(const EditorSession& session, CommandResult result)
{
    bool changed = false;
    CheckResult(result, changed, "The editor rejected the operation; check mode, IDs and document state");
    return {{"changed", changed}, {"generation", session.DocumentGeneration()}};
}

Json Pair(Vec2 p)
{
    return Json::array({p.x, p.y});
}

Json LayerBounds(const ImageLayer& layer)
{
    const float w = std::abs(static_cast<float>(layer.width) * layer.scale.x);
    const float h = std::abs(static_cast<float>(layer.height) * layer.scale.y);
    const float c = std::abs(std::cos(layer.rotationRadians));
    const float s = std::abs(std::sin(layer.rotationRadians));
    const float bw = w * c + h * s;
    const float bh = w * s + h * c;
    return {{"x", layer.position.x + (w - bw) / 2}, {"y", layer.position.y + (h - bh) / 2},
            {"width", bw}, {"height", bh}};
}

Json Times(const AnimationChannel& keys)
{
    Json times = Json::array();
    for (const auto& key : keys)
    {
        times.push_back(key.timeSeconds);
    }
    return times;
}

Json PresetNames(const auto& presets)
{
    Json list = Json::array();
    for (const auto& item : presets)
    {
        list.push_back({{"index", list.size()}, {"name", item.name}});
    }
    return list;
}

Json GetState(const EditorSession& session, const AiBridgeView& view)
{
    const auto& doc = session.Document();
    Json result = {{"canvas", {{"width", view.width}, {"height", view.height}, {"fps", view.fps}}},
                   {"timeSeconds", view.timeSeconds}, {"loop", view.loop},
                   {"activeClip", view.activeClip ? Json(*view.activeClip) : Json(nullptr)},
                   {"mode", session.Mode() == EditorMode::Setup ? "setup" : "animate"},
                   {"generation", session.DocumentGeneration()},
                   {"canUndo", session.CanUndo()}, {"canRedo", session.CanRedo()}};
    auto& layers = result["layers"] = Json::array();
    for (const auto& layer : doc.layers)
    {
        layers.push_back({{"id", layer.id}, {"name", layer.name}, {"position", Pair(layer.position)},
                          {"width", layer.width}, {"height", layer.height}, {"scale", Pair(layer.scale)},
                          {"rotation", layer.rotationRadians}, {"bounds", LayerBounds(layer)},
                          {"opacity", layer.opacity}, {"visible", layer.visible}});
    }
    const auto world = SolveBoneWorldTransforms(doc.bones);
    auto& bones = result["bones"] = Json::array();
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        const auto& bone = doc.bones[i];
        const auto& local = bone.bindTransform;
        Json item = {{"id", bone.id}, {"name", bone.name}, {"parentId", bone.parentId}, {"length", bone.length},
                     {"translation", Pair(local.translation)}, {"rotation", local.rotationRadians},
                     {"scale", Pair(local.scale)}, {"shear", Pair(local.shearRadians)}};
        if (world)
        {
            const auto& m = (*world)[i];
            item["worldOrigin"] = {m[2].x, m[2].y};
            item["worldTip"] = {m[2].x + m[0].x * bone.length, m[2].y + m[0].y * bone.length};
        }
        bones.push_back(std::move(item));
    }
    auto& meshes = result["meshes"] = Json::array();
    for (std::size_t i = 0; i < doc.meshes.size(); ++i)
    {
        const auto& mesh = doc.meshes[i];
        Json pins = Json::array();
        for (const auto& pin : mesh.pins)
        {
            pins.push_back({{"id", pin.id}, {"name", pin.name}, {"kind", static_cast<int>(pin.kind)},
                            {"position", Pair(pin.position)}, {"target", Pair(pin.targetPosition)},
                            {"boneId", pin.boneId}, {"enabled", pin.enabled},
                            {"swayEnabled", pin.sway.enabled}, {"physicsEnabled", pin.physics.enabled}});
        }
        const auto weighted = std::ranges::count_if(mesh.vertices, [](const Vertex& v) {
            return std::ranges::any_of(v.weights, [](const VertexWeight& weight) { return weight.weight > 0; });
        });
        meshes.push_back({{"index", i}, {"layerId", mesh.layerId}, {"name", mesh.name},
                          {"vertices", mesh.vertices.size()}, {"triangles", mesh.triangleIndices.size() / 3},
                          {"weightedVertices", weighted}, {"boundBoneIds", CollectMeshBoundBones(mesh)},
                          {"deformationMode", static_cast<int>(mesh.deformationMode)}, {"pins", std::move(pins)}});
    }
    auto& clips = result["animations"] = Json::array();
    for (std::size_t i = 0; i < doc.animations.size(); ++i)
    {
        const auto& clip = doc.animations[i];
        Json boneTracks = Json::array();
        for (const auto& track : clip.boneTracks)
        {
            boneTracks.push_back({{"boneId", track.boneId},
                                  {"keyTimes", {{"x", Times(track.translation.x)}, {"y", Times(track.translation.y)},
                                                {"rotation", Times(track.rotationRadians)},
                                                {"scaleX", Times(track.scale.x)}, {"scaleY", Times(track.scale.y)},
                                                {"shearX", Times(track.shearRadians.x)},
                                                {"shearY", Times(track.shearRadians.y)}}}});
        }
        Json pinTracks = Json::array();
        for (const auto& track : clip.pinTracks)
        {
            pinTracks.push_back({{"meshIndex", track.meshIndex}, {"pinId", track.pinId},
                                 {"keyTimes", {{"x", Times(track.targetPosition.x)},
                                               {"y", Times(track.targetPosition.y)},
                                               {"rotation", Times(track.rotationRadians)},
                                               {"scale", Times(track.scale)}}}});
        }
        clips.push_back({{"index", i}, {"name", clip.name}, {"duration", clip.durationSeconds},
                         {"boneTracks", std::move(boneTracks)}, {"pinTracks", std::move(pinTracks)}});
    }
    auto& ik = result["ik"] = Json::array();
    for (const auto& item : doc.ikConstraints)
    {
        ik.push_back({{"id", item.id}, {"name", item.name}, {"boneIds", item.boneIds},
                      {"target", Pair(item.targetPosition)}, {"mix", item.mix},
                      {"bendPositive", item.bendPositive}, {"enabled", item.enabled}});
    }
    auto& sway = result["sway"] = Json::array();
    for (const auto& item : doc.swayConstraints)
    {
        sway.push_back({{"id", item.id}, {"name", item.name}, {"boneIds", item.boneIds},
                        {"frequencyHz", item.frequencyHz}, {"amplitudeRadians", item.amplitudeRadians},
                        {"mix", item.mix}, {"enabled", item.enabled}});
    }
    auto& physics = result["physics"] = Json::array();
    for (const auto& item : doc.physicsConstraints)
    {
        physics.push_back({{"boneId", item.boneId}, {"enabled", item.enabled}, {"strength", item.strength},
                           {"damping", item.damping}, {"mix", item.mix}});
    }
    result["physicsPresets"] = PresetNames(PhysicsPresets());
    result["swayPresets"] = PresetNames(kSwayPresets);
    result["pinSwayPresets"] = PresetNames(kPinSwayPresets);
    return result;
}

Transform2D Transform(const Json& input, Transform2D value = {})
{
    if (input.contains("translation"))
    {
        value.translation = Vector(input.at("translation"));
    }
    if (input.contains("scale"))
    {
        value.scale = Vector(input.at("scale"));
        Require(std::abs(value.scale.x) >= 1e-4f && std::abs(value.scale.y) >= 1e-4f, "Bone scale is too small");
    }
    if (input.contains("shear"))
    {
        value.shearRadians = Vector(input.at("shear"));
    }
    SetFloat(input, "rotation", value.rotationRadians);
    return value;
}

Json EditBones(EditorSession& session, const Json& body)
{
    const auto& operations = Array(body, "operations");
    std::unordered_map<std::string, BoneId> references;
    std::vector<BoneId> created;
    const auto resolve = [&](const Json& value) -> BoneId {
        if (value.is_string())
        {
            const auto found = references.find(value.get<std::string>());
            Require(found != references.end(), "Unknown bone reference; create it earlier in the batch");
            return found->second;
        }
        return Index(value);
    };
    const auto committed = session.ExecuteBatch("AI 批量编辑骨骼", [&](EditorSession& draft) {
        bool changed = false;
        for (const auto& op : operations)
        {
            const auto action = op.at("op").get<std::string>();
            if (action == "create")
            {
                BoneId id = 0;
                const auto parent = op.contains("parent") ? resolve(op.at("parent")) : kNoBone;
                const auto length = static_cast<float>(Number(op.value("length", Json(0)), 0));
                CheckResult(draft.CreateBone(Name(op.at("name")), parent, Transform(op), length, &id),
                            changed, "Bone creation failed");
                Require(id != kNoBone, "No more bone IDs");
                if (op.contains("ref"))
                {
                    Require(references.emplace(Name(op.at("ref")), id).second, "Duplicate bone reference");
                }
                created.push_back(id);
                continue;
            }

            const auto id = resolve(op.at("id"));
            if (!draft.FindBone(id))
            {
                throw Rejected("Bone ID was not found");
            }
            if (action == "delete")
            {
                CheckResult(draft.DeleteBone(id), changed, "Bone deletion failed");
                std::erase_if(references, [&](const auto& entry) { return !draft.FindBone(entry.second); });
                continue;
            }
            Require(action == "update", "Expected a create, update or delete bone operation");
            if (op.contains("parent"))
            {
                CheckResult(draft.ReparentBone(id, resolve(op.at("parent"))), changed, "Invalid bone hierarchy");
            }
            if (op.contains("name"))
            {
                CheckResult(draft.RenameBone(id, Name(op.at("name"))), changed, "Bone rename failed");
            }
            if (op.contains("length"))
            {
                CheckResult(draft.SetBoneLength(id, static_cast<float>(Number(op.at("length"), 0))), changed,
                            "Invalid bone length");
            }
            if (op.contains("translation") || op.contains("rotation") || op.contains("scale") || op.contains("shear"))
            {
                const auto local = Transform(op, draft.FindBone(id)->bindTransform);
                CheckResult(draft.SetBoneTransform(id, local), changed, "Invalid bone transform");
            }
        }
        return Result(changed);
    });
    auto result = ChangeResponse(session, committed);
    result["createdIds"] = created;
    result["references"] = references;
    return result;
}

Json AutoWeight(EditorSession& session, const Json& body)
{
    const LayerId layer = Index(body.at("layerId"), 1);
    const auto bones = BoneIds(body);
    for (BoneId bone : bones)
    {
        if (!session.FindBone(bone))
        {
            throw Rejected("Bone ID was not found");
        }
    }
    AutoWeightParams weights;
    SetFloat(body, "falloffPower", weights.falloffPower, 0.01f, 16);
    SetFloat(body, "smoothRadius", weights.smoothRadius, 0.001f);
    auto meshIndex = session.FindMeshIndexForLayer(layer);
    const auto committed = session.ExecuteBatch("AI 自动网格与权重", [&](EditorSession& draft) {
        bool changed = false;
        if (!meshIndex)
        {
            std::size_t generated = 0;
            MeshGenParams params;
            params.generateInteriorPoints = true;
            SetFloat(body, "interiorSpacing", params.interiorGridSpacingPx, 4);
            if (draft.GenerateMeshForLayer(layer, params, &generated) == CommandResult::Rejected)
            {
                // Solid or degenerate alpha contours can still be rigged with the editor's subdivided quad.
                CheckResult(draft.AutoWeightLayer(layer, bones, weights, true), changed,
                            "Layer mesh generation and quad binding failed");
                meshIndex = draft.FindMeshIndexForLayer(layer);
                return Result(changed);
            }
            meshIndex = generated;
            changed = true;
        }
        CheckResult(draft.AutoWeightMesh(*meshIndex, bones, weights), changed, "Automatic weight assignment failed");
        return Result(changed);
    });
    auto result = ChangeResponse(session, committed);
    result["meshIndex"] = *meshIndex;
    return result;
}

AnimationInterpolation Interpolation(const Json& item)
{
    const auto kind = item.value("interpolation", std::string("bezier"));
    if (kind == "hold") return AnimationInterpolation::Hold;
    if (kind == "linear") return AnimationInterpolation::Linear;
    Require(kind == "bezier", "Expected hold, linear or bezier interpolation");
    return AnimationInterpolation::CubicBezier;
}

BoneChannelKind BoneChannel(const Json& value)
{
    const auto channel = value.get<std::string>();
    constexpr std::string_view names[] = {"x", "y", "rotation", "scaleX", "scaleY", "shearX", "shearY"};
    const auto found = std::ranges::find(names, channel);
    Require(found != std::end(names), "Unknown bone animation channel");
    return static_cast<BoneChannelKind>(found - std::begin(names));
}

Json Keys(EditorSession& session, const AiBridgeView& view, const Json& body)
{
    const auto& keys = Array(body, "keys");
    Require(!(body.contains("clip") && body.contains("newClip")), "Provide clip or newClip");
    std::size_t clip = body.contains("clip") ? Index(body.at("clip")) : view.activeClip.value_or(0);
    const auto committed = session.ExecuteBatch("AI 批量关键帧", [&](EditorSession& draft) {
        bool changed = false;
        if (body.contains("newClip"))
        {
            const auto& item = body.at("newClip");
            const double duration = view.hostDurationSeconds > 0 ? view.hostDurationSeconds
                : Number(item.value("duration", Json(2)), 0.001, 3600);
            CheckResult(draft.CreateAnimationClip(Name(item.at("name")), duration, &clip), changed,
                        "Animation clip creation failed");
        }
        if (clip >= draft.Document().animations.size())
        {
            throw Rejected("Animation clip index was not found; provide newClip to create one");
        }
        for (const auto& key : keys)
        {
            const auto time = Number(key.at("time"), 0, 3600);
            Require(view.hostDurationSeconds <= 0 || time <= view.hostDurationSeconds, "Key exceeds AE layer duration");
            const auto interpolation = Interpolation(key);
            if (key.contains("boneId"))
            {
                CheckResult(draft.SetBoneKeyframe(clip, Index(key.at("boneId"), 1), BoneChannel(key.at("channel")),
                                                 time, static_cast<float>(Number(key.at("value"))), interpolation),
                            changed, "Bone keyframe could not be set");
            }
            else
            {
                const auto mesh = Index(key.at("meshIndex"));
                const auto id = Index(key.at("pinId"), 1);
                const auto target = Vector(key.at("target"));
                const auto rotation = static_cast<float>(Number(key.value("rotation", Json(0))));
                const auto scale = static_cast<float>(Number(key.value("scale", Json(1)), 0.001, 1000));
                CheckResult(draft.SetPinKeyframe(clip, mesh, id, time, target, rotation, scale, interpolation),
                            changed, "Pin keyframe could not be set; check mesh, pin and clip duration");
            }
        }
        return Result(changed);
    });
    auto result = ChangeResponse(session, committed);
    result["clip"] = clip;
    return result;
}

Json Ik(EditorSession& session, const Json& body)
{
    std::uint32_t id = body.contains("id") ? Index(body.at("id"), 1) : 0;
    const auto committed = session.ExecuteBatch("AI 配置 IK", [&](EditorSession& draft) {
        bool changed = false;
        if (id == 0)
        {
            const auto name = body.contains("name") ? Name(body.at("name")) : "AI IK";
            CheckResult(draft.CreateIkConstraint(name, BoneIds(body), Vector(body.at("target")),
                                                 body.value("bendPositive", true), &id),
                        changed, "IK creation failed; choose one or two connected bones");
        }
        else if (!draft.FindIkConstraint(id))
        {
            throw Rejected("IK ID was not found");
        }
        if (body.contains("target"))
        {
            CheckResult(draft.SetIkTargetPosition(id, Vector(body.at("target"))), changed, "Invalid IK target");
        }
        if (body.contains("mix"))
        {
            CheckResult(draft.SetIkMix(id, static_cast<float>(Number(body.at("mix"), 0, 1))), changed, "Invalid IK mix");
        }
        if (body.contains("enabled"))
        {
            CheckResult(draft.SetIkEnabled(id, body.at("enabled").get<bool>()), changed, "IK enable failed");
        }
        if (body.contains("bendPositive"))
        {
            CheckResult(draft.SetIkBendDirection(id, body.at("bendPositive").get<bool>()), changed, "IK bend failed");
        }
        return Result(changed);
    });
    auto result = ChangeResponse(session, committed);
    result["id"] = id;
    return result;
}

Pin ReadPin(const EditorSession& session, const Json& body, std::size_t mesh)
{
    const auto id = Index(body.at("pinId"), 1);
    const auto* pin = session.FindPin(mesh, id);
    if (!pin || pin->kind == PinKind::Starch)
    {
        throw Rejected("Choose a position or bend pin in the specified mesh");
    }
    return *pin;
}

Json Sway(EditorSession& session, const Json& body)
{
    if (body.contains("pinId"))
    {
        const auto mesh = Index(body.at("meshIndex"));
        auto pin = ReadPin(session, body, mesh);
        if (body.contains("preset"))
        {
            const auto i = Index(body.at("preset"));
            Require(i < kPinSwayPresets.size() && pin.enabled, "Choose a valid pin preset and enabled root pin");
            auto config = kPinSwayPresets[i].config;
            config.fixRoot = body.value("fixRoot", config.fixRoot);
            config.alignToClipLoop = body.value("alignToClipLoop", config.alignToClipLoop);
            SetFloat(body, "frequencyHz", config.frequencyHz, 0, 60);
            SetFloat(body, "amplitudePx", config.tipAmplitudePx, 0);
            SetFloat(body, "phaseRadians", config.startPhaseRadians);
            SetFloat(body, "angleRadians", config.windAngleOffsetRadians);
            SetFloat(body, "noiseStrength", config.noiseStrength, 0, 1);
            return ChangeResponse(session, session.ApplyPinChainAutoSway(mesh, pin.id, config));
        }
        auto& p = pin.sway;
        p.enabled = body.value("enabled", true);
        p.alignToClipLoop = body.value("alignToClipLoop", p.alignToClipLoop);
        SetFloat(body, "frequencyHz", p.frequencyHz, 0, 60);
        SetFloat(body, "amplitudePx", p.amplitudePx, 0);
        SetFloat(body, "angleRadians", p.angleRadians);
        SetFloat(body, "phaseRadians", p.phaseRadians);
        SetFloat(body, "noiseStrength", p.noiseStrength, 0, 1);
        return ChangeResponse(session, session.SetPinProperties(mesh, std::move(pin)));
    }

    auto id = body.contains("id") ? Index(body.at("id"), 1) : 0;
    const auto committed = session.ExecuteBatch("AI 配置自动飘动", [&](EditorSession& draft) {
        bool changed = false;
        if (id == 0)
        {
            CheckResult(draft.CreateSwayConstraint(BoneIds(body)), changed, "Choose a continuous bone chain");
            id = draft.Document().swayConstraints.back().id;
        }
        const auto* original = draft.FindSwayConstraint(id);
        if (!original)
        {
            throw Rejected("AutoSway ID was not found");
        }
        auto item = *original;
        if (body.contains("preset"))
        {
            const auto i = Index(body.at("preset"));
            Require(i < kSwayPresets.size(), "Invalid bone sway preset index");
            ApplySwayPreset(item, kSwayPresets[i]);
        }
        if (body.contains("name")) item.name = Name(body.at("name"));
        if (body.contains("boneIds")) item.boneIds = BoneIds(body);
        if (body.contains("motion"))
        {
            const auto motion = body.at("motion").get<std::string>();
            Require(motion == "angular" || motion == "orbit", "Expected angular or orbit sway");
            item.motion = motion == "angular" ? SwayMotion::Angular : SwayMotion::JointOrbit;
        }
        item.enabled = body.value("enabled", item.enabled);
        item.fixRoot = body.value("fixRoot", item.fixRoot);
        item.fixTip = body.value("fixTip", item.fixTip);
        item.alignToClipLoop = body.value("alignToClipLoop", item.alignToClipLoop);
        SetFloat(body, "frequencyHz", item.frequencyHz, 0, 60);
        SetFloat(body, "amplitudeRadians", item.amplitudeRadians, 0);
        SetFloat(body, "distanceRatio", item.distanceRatio, 0, 5);
        SetFloat(body, "roundness", item.roundness, 0, 1);
        SetFloat(body, "phaseLagRadians", item.phaseLagRadians);
        SetFloat(body, "delaySecondsPerBone", item.delaySecondsPerBone, 0, 60);
        SetFloat(body, "noiseStrength", item.noiseStrength, 0, 1);
        SetFloat(body, "mix", item.mix, 0, 1);
        CheckResult(draft.SetSwayConstraint(std::move(item)), changed, "Invalid AutoSway parameters or bone chain");
        return Result(changed);
    });
    auto result = ChangeResponse(session, committed);
    result["id"] = id;
    return result;
}

template <typename Params>
void PhysicsParams(const Json& body, Params& p)
{
    p.enabled = body.value("enabled", p.enabled);
    SetFloat(body, "inertia", p.inertia, 0, 1);
    SetFloat(body, "strength", p.strength, 0);
    SetFloat(body, "damping", p.damping, 0);
    SetFloat(body, "mass", p.mass, 0.001f);
    SetFloat(body, "wind", p.wind);
    SetFloat(body, "gravity", p.gravity);
    SetFloat(body, "speedLimit", p.speedLimit, 0);
    SetFloat(body, "mix", p.mix, 0, 1);
}

Json Physics(EditorSession& session, const Json& body)
{
    if (body.contains("pinId"))
    {
        const auto mesh = Index(body.at("meshIndex"));
        auto pin = ReadPin(session, body, mesh);
        if (body.contains("preset"))
        {
            const auto i = Index(body.at("preset"));
            Require(i < PhysicsPresets().size(), "Invalid physics preset index");
            const auto& p = PhysicsPresets()[i];
            pin.physics = {true, p.inertiaTip, p.strengthTip, p.dampingTip, p.massTip,
                           p.wind, p.gravity, p.speedLimit, p.mix};
        }
        pin.physics.enabled = true;
        PhysicsParams(body, pin.physics);
        return ChangeResponse(session, session.SetPinProperties(mesh, std::move(pin)));
    }
    if (body.contains("preset"))
    {
        return ChangeResponse(session, session.ApplyPhysicsChainPreset(BoneIds(body), Index(body.at("preset"))));
    }
    const auto id = Index(body.at("boneId"), 1);
    const auto committed = session.ExecuteBatch("AI 配置骨骼物理", [&](EditorSession& draft) {
        bool changed = false;
        if (!draft.FindPhysicsConstraint(id))
        {
            CheckResult(draft.AddPhysicsConstraint(id), changed, "Unable to add bone physics");
        }
        auto p = *draft.FindPhysicsConstraint(id);
        PhysicsParams(body, p);
        p.translateX = body.value("translateX", p.translateX);
        p.translateY = body.value("translateY", p.translateY);
        p.rotate = body.value("rotate", p.rotate);
        p.scaleX = body.value("scaleX", p.scaleX);
        p.shearX = body.value("shearX", p.shearX);
        SetFloat(body, "angleLimitRadians", p.angleLimitRadians, 0);
        CheckResult(draft.SetPhysicsConstraint(p), changed, "Invalid bone physics parameters");
        return Result(changed);
    });
    return ChangeResponse(session, committed);
}

template <typename T>
T QueryNumber(std::string_view value)
{
    T parsed{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    Require(error == std::errc{} && end == value.data() + value.size(), "Invalid preview query value");
    return parsed;
}

AiBridgeResponse Preview(const EditorSession& session, const AiBridgeView& view, std::string_view query)
{
    std::optional<std::size_t> clip = view.activeClip;
    double time = view.timeSeconds;
    bool animate = session.Mode() == EditorMode::Animate;
    while (!query.empty())
    {
        const auto separator = query.find('&');
        const auto item = query.substr(0, separator);
        const auto equal = item.find('=');
        Require(equal != item.npos && equal + 1 < item.size(), "Invalid preview query");
        const auto key = item.substr(0, equal);
        if (key == "time")
        {
            time = QueryNumber<double>(item.substr(equal + 1));
            Require(std::isfinite(time) && time >= 0 && time <= 3600, "Preview time out of range");
        }
        else
        {
            Require(key == "clip", "Unexpected preview query field");
            clip = QueryNumber<std::uint32_t>(item.substr(equal + 1));
        }
        animate = true;
        query.remove_prefix(separator == query.npos ? query.size() : separator + 1);
    }
    RigDocument snapshot = session.Document();
    if (clip && *clip >= snapshot.animations.size())
    {
        throw Rejected("Preview clip index was not found");
    }
    if (!animate)
    {
        snapshot.currentPose.clear();
        snapshot.ikConstraints.clear();
    }
    snapshot.activeAnimationIndex = static_cast<std::uint32_t>(clip.value_or(0));
    snapshot.loopAnimation = view.loop;
    snapshot.color.r *= snapshot.color.a;
    snapshot.color.g *= snapshot.color.a;
    snapshot.color.b *= snapshot.color.a;
    const double ratio = std::min(1.0, 1024.0 / std::max(view.width, view.height));
    const int width = std::max(1, static_cast<int>(std::round(view.width * ratio)));
    const int height = std::max(1, static_cast<int>(std::round(view.height * ratio)));
    const render::DocumentRenderRequest request{.width = width, .height = height,
                                                .canvasWidth = view.width, .canvasHeight = view.height,
                                                .document = &snapshot, .timeSeconds = time,
                                                .evaluateAnimation = animate};
    std::vector<std::uint8_t> rgba;
    std::string error;
    if (!render::RenderDocumentToRgba(request, rgba, error))
    {
        throw std::runtime_error("Viewport render failed: " + error);
    }
    return {200, "image/png", render::EncodePng(width, height, rgba)};
}
} // namespace

AiBridgeResponse HandleAiBridgeRequest(EditorSession& session, const AiBridgeView& view,
                                       const AiBridgeRequest& request)
{
    try
    {
        const std::string_view target = request.target;
        if (request.method == "GET")
        {
            if (target == "/v1/state") return Reply(GetState(session, view));
            if (target == "/v1/viewport.png" || target.starts_with("/v1/viewport.png?"))
            {
                const auto query = target.find('?');
                return Preview(session, view, query == target.npos ? std::string_view{} : target.substr(query + 1));
            }
            return Reply({{"error", "Unknown route"}}, 404);
        }
        auto body = Json::parse(request.body, [](int depth, Json::parse_event_t, Json&) {
            Require(depth <= 24, "JSON nesting exceeds 24 levels");
            return true;
        });
        Require(body.is_object(), "Expected a JSON object");
        if (target == "/v1/history/undo" || target == "/v1/history/redo")
        {
            const bool changed = target.ends_with("/undo") ? session.Undo() : session.Redo();
            return Reply(ChangeResponse(session, Result(changed)));
        }
        if (target == "/v1/keyframes/batch") return Reply(Keys(session, view, body));
        const bool rigEdit = target == "/v1/bones/batch" || target == "/v1/rig/auto_mesh_weight" ||
                             target == "/v1/ik" || target == "/v1/sway" || target == "/v1/physics";
        if (!rigEdit) return Reply({{"error", "Unknown route"}}, 404);
        if (session.Mode() != EditorMode::Setup)
        {
            return Reply({{"error", "Switch the Rig editor to Setup before editing the rig"}}, 409);
        }
        if (target == "/v1/bones/batch") return Reply(EditBones(session, body));
        if (target == "/v1/rig/auto_mesh_weight") return Reply(AutoWeight(session, body));
        if (target == "/v1/ik") return Reply(Ik(session, body));
        if (target == "/v1/sway") return Reply(Sway(session, body));
        return Reply(Physics(session, body));
    }
    catch (const Json::exception&)
    {
        return Reply({{"error", "Missing or invalid JSON fields; check the route's input schema"}}, 400);
    }
    catch (const std::invalid_argument& e)
    {
        return Reply({{"error", e.what()}}, 400);
    }
    catch (const Rejected& e)
    {
        return Reply({{"error", e.what()}}, 422);
    }
    catch (const std::runtime_error& e)
    {
        return Reply({{"error", e.what()}}, 500);
    }
}
} // namespace aerig
