#include "SpineJson.h"

#include "BoneTransforms.h"
#include "ImageImport.h"
#include "SpineAtlas.h"

#include <json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <numbers>
#include <sstream>
#include <unordered_map>

namespace aerig
{
namespace
{
using Json = nlohmann::json;
constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
constexpr float kRadToDeg = static_cast<float>(180.0 / std::numbers::pi);

float GetFloat(const Json& j, const char* key, float fallback = 0.0f)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_number())
    {
        return it->get<float>();
    }
    return fallback;
}

double GetDouble(const Json& j, const char* key, double fallback = 0.0)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_number())
    {
        return it->get<double>();
    }
    return fallback;
}

int GetInt(const Json& j, const char* key, int fallback = 0)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_number_integer())
    {
        return it->get<int>();
    }
    return fallback;
}

bool GetBool(const Json& j, const char* key, bool fallback = false)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_boolean())
    {
        return it->get<bool>();
    }
    return fallback;
}

std::string GetString(const Json& j, const char* key, const std::string& fallback = {})
{
    auto it = j.find(key);
    if (it != j.end() && it->is_string())
    {
        return it->get<std::string>();
    }
    return fallback;
}

std::uint8_t ParseHexByte(const std::string& hex, std::size_t pos) noexcept
{
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return 0;
    };
    if (pos + 1 >= hex.size())
    {
        return 255;
    }
    return static_cast<std::uint8_t>((nibble(hex[pos]) << 4) | nibble(hex[pos + 1]));
}

ColorRgba ParseHexRgba(const std::string& hex, ColorRgba fallback = {1.0f, 1.0f, 1.0f, 1.0f}) noexcept
{
    if (hex.size() < 6)
    {
        return fallback;
    }
    ColorRgba c;
    c.r = ParseHexByte(hex, 0) / 255.0f;
    c.g = ParseHexByte(hex, 2) / 255.0f;
    c.b = ParseHexByte(hex, 4) / 255.0f;
    c.a = (hex.size() >= 8) ? (ParseHexByte(hex, 6) / 255.0f) : 1.0f;
    return c;
}

ColorRgb ParseHexRgb(const std::string& hex, ColorRgb fallback = {0.0f, 0.0f, 0.0f}) noexcept
{
    if (hex.size() < 6)
    {
        return fallback;
    }
    return {
        ParseHexByte(hex, 0) / 255.0f,
        ParseHexByte(hex, 2) / 255.0f,
        ParseHexByte(hex, 4) / 255.0f,
    };
}

std::string FormatHexRgba(const ColorRgba& c)
{
    auto toByte = [](float v) -> unsigned {
        return static_cast<unsigned>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    char buf[16] = {};
    std::snprintf(buf, sizeof(buf), "%02x%02x%02x%02x", toByte(c.r), toByte(c.g), toByte(c.b), toByte(c.a));
    return std::string(buf);
}

std::string FormatHexRgb(const ColorRgb& c)
{
    auto toByte = [](float v) -> unsigned {
        return static_cast<unsigned>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    char buf[16] = {};
    std::snprintf(buf, sizeof(buf), "%02x%02x%02x", toByte(c.r), toByte(c.g), toByte(c.b));
    return std::string(buf);
}

BoneTransformMode ParseTransformMode(const std::string& s) noexcept
{
    if (s == "onlyTranslation") return BoneTransformMode::OnlyTranslation;
    if (s == "noRotationOrReflection") return BoneTransformMode::NoRotationOrReflection;
    if (s == "noScale") return BoneTransformMode::NoScale;
    if (s == "noScaleOrReflection") return BoneTransformMode::NoScaleOrReflection;
    return BoneTransformMode::Normal;
}

const char* FormatTransformMode(BoneTransformMode m) noexcept
{
    switch (m)
    {
        case BoneTransformMode::OnlyTranslation: return "onlyTranslation";
        case BoneTransformMode::NoRotationOrReflection: return "noRotationOrReflection";
        case BoneTransformMode::NoScale: return "noScale";
        case BoneTransformMode::NoScaleOrReflection: return "noScaleOrReflection";
        case BoneTransformMode::Normal:
        default: return "normal";
    }
}

BlendMode ParseBlendMode(const std::string& s) noexcept
{
    if (s == "additive") return BlendMode::Additive;
    if (s == "multiply") return BlendMode::Multiply;
    if (s == "screen") return BlendMode::Screen;
    return BlendMode::Normal;
}

const char* FormatBlendMode(BlendMode m) noexcept
{
    switch (m)
    {
        case BlendMode::Additive: return "additive";
        case BlendMode::Multiply: return "multiply";
        case BlendMode::Screen: return "screen";
        case BlendMode::Normal:
        default: return "normal";
    }
}

AnimationCurve ParseSpineCurve(
    const Json& kf, double t0, double t1, float v0, float v1, std::size_t curveOffset = 0)
{
    AnimationCurve curve;
    auto it = kf.find("curve");
    if (it == kf.end())
    {
        curve.interpolation = AnimationInterpolation::Linear;
        return curve;
    }
    if (it->is_string() && it->get<std::string>() == "stepped")
    {
        curve.interpolation = AnimationInterpolation::Hold;
        return curve;
    }
    if (it->is_array() && it->size() >= curveOffset + 4)
    {
        curve.interpolation = AnimationInterpolation::CubicBezier;
        const double dt = t1 - t0;
        const double dv = static_cast<double>(v1) - static_cast<double>(v0);
        const double cx1 = (*it)[curveOffset + 0].get<double>();
        const double cy1 = (*it)[curveOffset + 1].get<double>();
        const double cx2 = (*it)[curveOffset + 2].get<double>();
        const double cy2 = (*it)[curveOffset + 3].get<double>();
        if (std::fabs(dt) > 1e-9)
        {
            curve.x1 = static_cast<float>(std::clamp((cx1 - t0) / dt, 0.0, 1.0));
            curve.x2 = static_cast<float>(std::clamp((cx2 - t0) / dt, 0.0, 1.0));
        }
        if (std::fabs(dv) > 1e-7)
        {
            curve.y1 = static_cast<float>((cy1 - v0) / dv);
            curve.y2 = static_cast<float>((cy2 - v0) / dv);
        }
        else
        {
            curve.y1 = 1.0f / 3.0f;
            curve.y2 = 2.0f / 3.0f;
        }
    }
    return curve;
}

void FinalizeChannelCurves(AnimationChannel& ch, const std::vector<const Json*>& rawKeys, std::size_t curveOffset = 0)
{
    for (std::size_t i = 0; i + 1 < ch.size() && i < rawKeys.size(); ++i)
    {
        if (rawKeys[i] != nullptr)
        {
            ch[i].outgoing = ParseSpineCurve(
                *rawKeys[i], ch[i].timeSeconds, ch[i + 1].timeSeconds, ch[i].value, ch[i + 1].value, curveOffset);
        }
    }
}

std::filesystem::path DiscoverAtlasForJson(const std::filesystem::path& jsonPath)
{
    const auto dir = jsonPath.parent_path();
    const std::string stem = jsonPath.stem().string();
    // 1) Exact stem match (e.g. spineboy-pro.atlas)
    if (std::filesystem::exists(dir / (stem + ".atlas")))
    {
        return dir / (stem + ".atlas");
    }
    // 2) Prefix before "-pro" / "-ess" (e.g. mix-and-match-pro.json -> mix-and-match.atlas)
    for (const char* suffix : {"-pro", "-ess"})
    {
        const std::string suf(suffix);
        if (stem.size() > suf.size() && stem.ends_with(suf))
        {
            const std::string prefix = stem.substr(0, stem.size() - suf.size());
            if (std::filesystem::exists(dir / (prefix + ".atlas")))
            {
                return dir / (prefix + ".atlas");
            }
            if (std::filesystem::exists(dir / (prefix + "-pma.atlas")))
            {
                return dir / (prefix + "-pma.atlas");
            }
        }
    }
    // 3) Any .atlas in the same directory (preferring non-pma)
    std::filesystem::path fallback;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".atlas")
        {
            if (entry.path().stem().string().find("pma") == std::string::npos)
            {
                return entry.path();
            }
            fallback = entry.path();
        }
    }
    return fallback;
}

// Decodes Spine weighted or unweighted vertex list into RainDoll document-space bind Vertex records.
std::vector<Vertex> DecodeSpineVertices(
    const Json& vertsJson,
    std::size_t expectedVertexCount,
    const std::vector<Bone>& bones,
    const std::vector<glm::dmat3>& bindWorlds,
    BoneId fallbackSlotBoneId,
    const glm::dmat3& fallbackSlotBoneWorld,
    float scale)
{
    std::vector<Vertex> out;
    if (!vertsJson.is_array() || vertsJson.empty())
    {
        return out;
    }

    const std::size_t rawLen = vertsJson.size();
    const bool unweighted = (rawLen == expectedVertexCount * 2);

    if (unweighted)
    {
        out.reserve(expectedVertexCount);
        for (std::size_t i = 0; i < expectedVertexCount; ++i)
        {
            const double lx = vertsJson[i * 2 + 0].get<double>() * scale;
            const double ly = -vertsJson[i * 2 + 1].get<double>() * scale;
            const glm::dvec3 wp = fallbackSlotBoneWorld * glm::dvec3(lx, ly, 1.0);
            Vertex v;
            v.position = {static_cast<float>(wp.x), static_cast<float>(wp.y)};
            if (fallbackSlotBoneId != kNoBone)
            {
                v.weights[0] = {fallbackSlotBoneId, 1.0f};
            }
            out.push_back(v);
        }
        return out;
    }

    // Weighted format: [boneCount, boneIdx, lx, ly, weight, ...]
    std::size_t cursor = 0;
    while (cursor < rawLen)
    {
        const int count = vertsJson[cursor++].get<int>();
        if (count <= 0)
        {
            break;
        }
        double wx = 0.0;
        double wy = 0.0;
        std::vector<VertexWeight> infs;
        infs.reserve(static_cast<std::size_t>(count));
        for (int k = 0; k < count && cursor + 3 < rawLen; ++k)
        {
            const int bIdx = vertsJson[cursor++].get<int>();
            const double lx = vertsJson[cursor++].get<double>() * scale;
            const double ly = -vertsJson[cursor++].get<double>() * scale;
            const double w = vertsJson[cursor++].get<double>();
            if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < bindWorlds.size())
            {
                const glm::dvec3 p = bindWorlds[static_cast<std::size_t>(bIdx)] * glm::dvec3(lx, ly, 1.0);
                wx += p.x * w;
                wy += p.y * w;
                infs.push_back({bones[static_cast<std::size_t>(bIdx)].id, static_cast<float>(w)});
            }
        }
        // Keep top 4 influences normalized
        std::sort(infs.begin(), infs.end(), [](const VertexWeight& a, const VertexWeight& b) {
            return a.weight > b.weight;
        });
        Vertex v;
        v.position = {static_cast<float>(wx), static_cast<float>(wy)};
        float wSum = 0.0f;
        const std::size_t take = std::min(infs.size(), kMaxVertexWeights);
        for (std::size_t k = 0; k < take; ++k)
        {
            v.weights[k] = infs[k];
            wSum += infs[k].weight;
        }
        if (wSum > 1e-6f)
        {
            for (std::size_t k = 0; k < take; ++k)
            {
                v.weights[k].weight /= wSum;
            }
        }
        out.push_back(v);
    }
    return out;
}

SpineImportResult ImportSpineJsonImpl(
    const Json& root,
    const SpineImportOptions& options,
    const std::unordered_map<std::string, LayerId>& regionLayerMap,
    std::vector<ImageLayer> initialLayers)
{
    SpineImportResult res;
    RigDocument doc;
    doc.workspaceMode = WorkspaceMode::FullRig;
    doc.layers = std::move(initialLayers);

    float sc = std::max(1e-4f, options.scale);
    float originX = options.originX;
    float originY = options.originY;
    if (root.contains("skeleton") && root["skeleton"].is_object())
    {
        const Json& jSk = root["skeleton"];
        res.report.spineVersion = GetString(jSk, "spine");
        const float skX = GetFloat(jSk, "x", 0.0f);
        const float skY = GetFloat(jSk, "y", 0.0f);
        const float skW = GetFloat(jSk, "width", 0.0f);
        const float skH = GetFloat(jSk, "height", 0.0f);
        res.report.skeletonWidth = skW;
        res.report.skeletonHeight = skH;
        if (options.autoFitCanvas && options.canvasWidth > 1.0f && options.canvasHeight > 1.0f)
        {
            if (skW > 1.0f && skH > 1.0f)
            {
                const float fitX = (options.canvasWidth * 0.82f) / skW;
                const float fitY = (options.canvasHeight * 0.82f) / skH;
                sc = std::min(1.0f, std::min(fitX, fitY)) * std::max(1e-4f, options.scale);
                const float skCenterX = skX + skW * 0.5f;
                const float skCenterY = skY + skH * 0.5f;
                originX = options.canvasWidth * 0.5f - skCenterX * sc;
                originY = options.canvasHeight * 0.5f + skCenterY * sc;
            }
        }
    }

    // 1) Bones
    std::unordered_map<std::string, std::size_t> boneIndexByName;
    if (root.contains("bones") && root["bones"].is_array())
    {
        const auto& jBones = root["bones"];
        doc.bones.reserve(jBones.size());
        for (std::size_t i = 0; i < jBones.size(); ++i)
        {
            const Json& jb = jBones[i];
            Bone b;
            b.id = static_cast<BoneId>(i + 1);
            b.name = GetString(jb, "name", "bone_" + std::to_string(i + 1));
            const std::string parentName = GetString(jb, "parent");
            if (!parentName.empty())
            {
                auto pIt = boneIndexByName.find(parentName);
                if (pIt != boneIndexByName.end())
                {
                    b.parentId = doc.bones[pIt->second].id;
                }
            }
            const float bx = GetFloat(jb, "x", 0.0f) * sc;
            const float by = GetFloat(jb, "y", 0.0f) * sc;
            if (b.parentId == kNoBone)
            {
                b.bindTransform.translation = {originX + bx, originY - by};
            }
            else
            {
                b.bindTransform.translation = {bx, -by};
            }
            b.bindTransform.rotationRadians = -GetFloat(jb, "rotation", 0.0f) * kDegToRad;
            b.bindTransform.scale = {GetFloat(jb, "scaleX", 1.0f), GetFloat(jb, "scaleY", 1.0f)};
            b.bindTransform.shearRadians = {
                -GetFloat(jb, "shearX", 0.0f) * kDegToRad,
                -GetFloat(jb, "shearY", 0.0f) * kDegToRad,
            };
            b.length = GetFloat(jb, "length", 0.0f) * sc;
            b.transformMode = ParseTransformMode(GetString(jb, "transform", "normal"));
            boneIndexByName[b.name] = doc.bones.size();
            doc.bones.push_back(std::move(b));
        }
    }
    res.report.boneCount = doc.bones.size();

    // Solve bind-pose world matrices for Mesh/Path/Clipping vertex decoding.
    std::vector<glm::dmat3> bindWorlds;
    if (const auto wOpt = SolveBoneWorldTransforms(doc.bones))
    {
        bindWorlds = *wOpt;
    }
    else
    {
        bindWorlds.assign(doc.bones.size(), glm::dmat3(1.0));
    }

    // 2) Slots
    std::unordered_map<std::string, std::size_t> slotIndexByName;
    if (root.contains("slots") && root["slots"].is_array())
    {
        const auto& jSlots = root["slots"];
        doc.slots.reserve(jSlots.size());
        for (std::size_t i = 0; i < jSlots.size(); ++i)
        {
            const Json& js = jSlots[i];
            Slot s;
            s.id = static_cast<SlotId>(i + 1);
            s.name = GetString(js, "name", "slot_" + std::to_string(i + 1));
            const std::string bName = GetString(js, "bone");
            if (auto bIt = boneIndexByName.find(bName); bIt != boneIndexByName.end())
            {
                s.boneId = doc.bones[bIt->second].id;
            }
            if (js.contains("color") && js["color"].is_string())
            {
                s.color = ParseHexRgba(js["color"].get<std::string>());
            }
            if (js.contains("dark") && js["dark"].is_string())
            {
                s.darkColor = ParseHexRgb(js["dark"].get<std::string>());
                s.hasDarkColor = true;
            }
            s.blendMode = ParseBlendMode(GetString(js, "blend", "normal"));
            s.attachmentName = GetString(js, "attachment");
            s.visible = true;
            slotIndexByName[s.name] = doc.slots.size();
            doc.slots.push_back(std::move(s));
        }
    }
    res.report.slotCount = doc.slots.size();

    // 3) Constraints (IK, Transform, Path, Physics) with Spine `order` sorting
    struct OrderedConstraint
    {
        int order = 0;
        ConstraintOrderItem item;
    };
    std::vector<OrderedConstraint> orderedConstraints;

    if (root.contains("ik") && root["ik"].is_array())
    {
        std::uint32_t nextIk = 1;
        for (const Json& jik : root["ik"])
        {
            IkConstraint ik;
            ik.id = nextIk++;
            ik.name = GetString(jik, "name", "ik_" + std::to_string(ik.id));
            if (jik.contains("bones") && jik["bones"].is_array())
            {
                for (const Json& bn : jik["bones"])
                {
                    if (bn.is_string())
                    {
                        if (auto it = boneIndexByName.find(bn.get<std::string>()); it != boneIndexByName.end())
                        {
                            ik.boneIds.push_back(doc.bones[it->second].id);
                        }
                    }
                }
            }
            const std::string targetName = GetString(jik, "target");
            if (auto it = boneIndexByName.find(targetName); it != boneIndexByName.end() && it->second < bindWorlds.size())
            {
                ik.targetBoneId = doc.bones[it->second].id;
                ik.targetPosition = {
                    static_cast<float>(bindWorlds[it->second][2][0]),
                    static_cast<float>(bindWorlds[it->second][2][1]),
                };
            }
            // Note Y-flip reverses bendPositive sign!
            ik.bendPositive = !GetBool(jik, "bendPositive", true);
            ik.compress = GetBool(jik, "compress", false);
            ik.stretch = GetBool(jik, "stretch", false);
            ik.uniform = GetBool(jik, "uniform", false);
            ik.mix = GetFloat(jik, "mix", 1.0f);
            ik.enabled = true;
            orderedConstraints.push_back({GetInt(jik, "order", 0), {ConstraintKind::Ik, ik.id}});
            doc.ikConstraints.push_back(std::move(ik));
        }
    }

    if (root.contains("transform") && root["transform"].is_array())
    {
        std::uint32_t nextTc = 1;
        for (const Json& jtc : root["transform"])
        {
            TransformConstraint tc;
            tc.id = nextTc++;
            tc.name = GetString(jtc, "name", "transform_" + std::to_string(tc.id));
            if (jtc.contains("bones") && jtc["bones"].is_array())
            {
                for (const Json& bn : jtc["bones"])
                {
                    if (bn.is_string())
                    {
                        if (auto it = boneIndexByName.find(bn.get<std::string>()); it != boneIndexByName.end())
                        {
                            tc.boneIds.push_back(doc.bones[it->second].id);
                        }
                    }
                }
            }
            if (auto it = boneIndexByName.find(GetString(jtc, "target")); it != boneIndexByName.end())
            {
                tc.targetBoneId = doc.bones[it->second].id;
            }
            tc.offsetRotationRadians = -GetFloat(jtc, "rotation", 0.0f) * kDegToRad;
            tc.offsetTranslation = {GetFloat(jtc, "x", 0.0f) * sc, -GetFloat(jtc, "y", 0.0f) * sc};
            tc.offsetScale = {GetFloat(jtc, "scaleX", 0.0f), GetFloat(jtc, "scaleY", 0.0f)};
            tc.offsetShearYRadians = -GetFloat(jtc, "shearY", 0.0f) * kDegToRad;
            tc.mixRotate = GetFloat(jtc, "mixRotate", 1.0f);
            tc.mixX = GetFloat(jtc, "mixX", 1.0f);
            tc.mixY = GetFloat(jtc, "mixY", tc.mixX);
            tc.mixScaleX = GetFloat(jtc, "mixScaleX", 1.0f);
            tc.mixScaleY = GetFloat(jtc, "mixScaleY", tc.mixScaleX);
            tc.mixShearY = GetFloat(jtc, "mixShearY", 1.0f);
            tc.local = GetBool(jtc, "local", false);
            tc.relative = GetBool(jtc, "relative", false);
            orderedConstraints.push_back({GetInt(jtc, "order", 0), {ConstraintKind::Transform, tc.id}});
            doc.transformConstraints.push_back(std::move(tc));
        }
    }

    if (root.contains("path") && root["path"].is_array())
    {
        std::uint32_t nextPc = 1;
        for (const Json& jpc : root["path"])
        {
            PathConstraint pc;
            pc.id = nextPc++;
            pc.name = GetString(jpc, "name", "path_" + std::to_string(pc.id));
            if (jpc.contains("bones") && jpc["bones"].is_array())
            {
                for (const Json& bn : jpc["bones"])
                {
                    if (bn.is_string())
                    {
                        if (auto it = boneIndexByName.find(bn.get<std::string>()); it != boneIndexByName.end())
                        {
                            pc.boneIds.push_back(doc.bones[it->second].id);
                        }
                    }
                }
            }
            if (auto it = slotIndexByName.find(GetString(jpc, "target")); it != slotIndexByName.end())
            {
                pc.targetSlotId = doc.slots[it->second].id;
            }
            const std::string posMode = GetString(jpc, "positionMode", "percent");
            pc.positionMode = (posMode == "fixed") ? PathPositionMode::Fixed : PathPositionMode::Percent;
            const std::string spMode = GetString(jpc, "spacingMode", "length");
            if (spMode == "fixed") pc.spacingMode = PathSpacingMode::Fixed;
            else if (spMode == "percent") pc.spacingMode = PathSpacingMode::Percent;
            else if (spMode == "proportional") pc.spacingMode = PathSpacingMode::Proportional;
            else pc.spacingMode = PathSpacingMode::Length;
            const std::string rotMode = GetString(jpc, "rotateMode", "tangent");
            if (rotMode == "chain") pc.rotateMode = PathRotateMode::Chain;
            else if (rotMode == "chainScale") pc.rotateMode = PathRotateMode::ChainScale;
            else pc.rotateMode = PathRotateMode::Tangent;
            pc.offsetRotationRadians = -GetFloat(jpc, "rotation", 0.0f) * kDegToRad;
            pc.position = GetFloat(jpc, "position", 0.0f) * (pc.positionMode == PathPositionMode::Fixed ? sc : 1.0f);
            pc.spacing = GetFloat(jpc, "spacing", 0.0f) * (pc.spacingMode == PathSpacingMode::Length || pc.spacingMode == PathSpacingMode::Fixed ? sc : 1.0f);
            pc.mixRotate = GetFloat(jpc, "mixRotate", 1.0f);
            pc.mixX = GetFloat(jpc, "mixX", 1.0f);
            pc.mixY = GetFloat(jpc, "mixY", pc.mixX);
            orderedConstraints.push_back({GetInt(jpc, "order", 0), {ConstraintKind::Path, pc.id}});
            doc.pathConstraints.push_back(std::move(pc));
        }
    }

    std::stable_sort(orderedConstraints.begin(), orderedConstraints.end(),
                     [](const OrderedConstraint& a, const OrderedConstraint& b) { return a.order < b.order; });
    for (const auto& oc : orderedConstraints)
    {
        doc.constraintOrder.push_back(oc.item);
    }
    res.report.constraintCount = orderedConstraints.size();

    // 4) Skins & Attachments (supports both Spine 4.x array and 3.8 map)
    auto findLayerForPath = [&](const std::string& pathKey, const std::string& fallbackName) -> LayerId {
        if (auto it = regionLayerMap.find(pathKey); it != regionLayerMap.end())
        {
            return it->second;
        }
        if (auto it = regionLayerMap.find(fallbackName); it != regionLayerMap.end())
        {
            return it->second;
        }
        return kNoLayer;
    };

    auto parseSkinAttachments = [&](Skin& skin, const Json& jAtts) {
        if (!jAtts.is_object())
        {
            return;
        }
        for (auto slotIt = jAtts.begin(); slotIt != jAtts.end(); ++slotIt)
        {
            const auto sIdxIt = slotIndexByName.find(slotIt.key());
            if (sIdxIt == slotIndexByName.end() || !slotIt.value().is_object())
            {
                continue;
            }
            const Slot& slot = doc.slots[sIdxIt->second];
            glm::dmat3 slotBoneWorld(1.0);
            if (slot.boneId != kNoBone)
            {
                for (std::size_t bi = 0; bi < doc.bones.size(); ++bi)
                {
                    if (doc.bones[bi].id == slot.boneId && bi < bindWorlds.size())
                    {
                        slotBoneWorld = bindWorlds[bi];
                        break;
                    }
                }
            }

            for (auto attIt = slotIt.value().begin(); attIt != slotIt.value().end(); ++attIt)
            {
                if (!attIt.value().is_object())
                {
                    continue;
                }
                const Json& ja = attIt.value();
                const std::string placeholder = attIt.key();
                Attachment att;
                att.name = GetString(ja, "name", placeholder);
                att.path = GetString(ja, "path", att.name);
                if (ja.contains("color") && ja["color"].is_string())
                {
                    att.color = ParseHexRgba(ja["color"].get<std::string>());
                }

                const std::string typeStr = GetString(ja, "type", "region");
                if (typeStr == "region")
                {
                    att.type = AttachmentType::Region;
                    att.layerId = findLayerForPath(att.path, placeholder);
                    att.position = {GetFloat(ja, "x", 0.0f) * sc, -GetFloat(ja, "y", 0.0f) * sc};
                    att.rotationRadians = -GetFloat(ja, "rotation", 0.0f) * kDegToRad;
                    att.scale = {GetFloat(ja, "scaleX", 1.0f), GetFloat(ja, "scaleY", 1.0f)};
                    att.width = GetFloat(ja, "width", 0.0f) * sc;
                    att.height = GetFloat(ja, "height", 0.0f) * sc;
                }
                else if (typeStr == "mesh")
                {
                    att.type = AttachmentType::Mesh;
                    att.layerId = findLayerForPath(att.path, placeholder);
                    att.hullVertexCount = static_cast<std::uint32_t>(std::max(0, GetInt(ja, "hull", 0)));
                    const std::size_t uvCount = (ja.contains("uvs") && ja["uvs"].is_array()) ? (ja["uvs"].size() / 2) : 0;
                    if (ja.contains("vertices") && uvCount > 0)
                    {
                        att.vertices = DecodeSpineVertices(
                            ja["vertices"], uvCount, doc.bones, bindWorlds, slot.boneId, slotBoneWorld, sc);
                        for (std::size_t vi = 0; vi < att.vertices.size() && vi < uvCount; ++vi)
                        {
                            att.vertices[vi].uv = {
                                ja["uvs"][vi * 2 + 0].get<float>(),
                                ja["uvs"][vi * 2 + 1].get<float>(),
                            };
                        }
                    }
                    if (ja.contains("triangles") && ja["triangles"].is_array())
                    {
                        for (const Json& idx : ja["triangles"])
                        {
                            att.triangleIndices.push_back(idx.get<std::uint32_t>());
                        }
                    }
                    if (ja.contains("edges") && ja["edges"].is_array())
                    {
                        for (const Json& e : ja["edges"])
                        {
                            att.edges.push_back(e.get<std::uint32_t>() / 2u);
                        }
                    }
                }
                else if (typeStr == "linkedmesh")
                {
                    att.type = AttachmentType::LinkedMesh;
                    att.layerId = findLayerForPath(att.path, placeholder);
                    att.parentSkinName = GetString(ja, "skin", "default");
                    att.parentAttachmentName = GetString(ja, "parent");
                    att.inheritTimelines = GetBool(ja, "timelines", true);
                }
                else if (typeStr == "clipping")
                {
                    att.type = AttachmentType::Clipping;
                    const std::string endName = GetString(ja, "end");
                    if (auto eIt = slotIndexByName.find(endName); eIt != slotIndexByName.end())
                    {
                        att.clipEndSlotId = doc.slots[eIt->second].id;
                    }
                    const std::size_t vCount = static_cast<std::size_t>(std::max(0, GetInt(ja, "vertexCount", 0)));
                    if (ja.contains("vertices") && vCount > 0)
                    {
                        att.vertices = DecodeSpineVertices(
                            ja["vertices"], vCount, doc.bones, bindWorlds, slot.boneId, slotBoneWorld, sc);
                    }
                }
                else if (typeStr == "path")
                {
                    att.type = AttachmentType::Path;
                    att.pathClosed = GetBool(ja, "closed", false);
                    att.pathConstantSpeed = GetBool(ja, "constantSpeed", true);
                    const std::size_t vCount = static_cast<std::size_t>(std::max(0, GetInt(ja, "vertexCount", 0)));
                    if (ja.contains("vertices") && vCount > 0)
                    {
                        att.vertices = DecodeSpineVertices(
                            ja["vertices"], vCount, doc.bones, bindWorlds, slot.boneId, slotBoneWorld, sc);
                    }
                    if (ja.contains("lengths") && ja["lengths"].is_array())
                    {
                        for (const Json& l : ja["lengths"])
                        {
                            att.pathLengths.push_back(l.get<float>() * sc);
                        }
                    }
                }
                else if (typeStr == "point")
                {
                    att.type = AttachmentType::Point;
                    att.position = {GetFloat(ja, "x", 0.0f) * sc, -GetFloat(ja, "y", 0.0f) * sc};
                    att.rotationRadians = -GetFloat(ja, "rotation", 0.0f) * kDegToRad;
                }
                else if (typeStr == "boundingbox")
                {
                    att.type = AttachmentType::BoundingBox;
                    const std::size_t vCount = static_cast<std::size_t>(std::max(0, GetInt(ja, "vertexCount", 0)));
                    if (ja.contains("vertices") && vCount > 0)
                    {
                        att.vertices = DecodeSpineVertices(
                            ja["vertices"], vCount, doc.bones, bindWorlds, slot.boneId, slotBoneWorld, sc);
                    }
                }
                else
                {
                    res.report.warnings.push_back("跳过未知附件类型: " + typeStr);
                    continue;
                }

                skin.entries.push_back(SkinEntry{slot.id, placeholder, std::move(att)});
                ++res.report.attachmentCount;
            }
        }
    };

    if (root.contains("skins"))
    {
        if (root["skins"].is_array())
        {
            for (const Json& jSkin : root["skins"])
            {
                Skin skin;
                skin.name = GetString(jSkin, "name", "default");
                if (jSkin.contains("bones") && jSkin["bones"].is_array())
                {
                    for (const Json& bn : jSkin["bones"])
                    {
                        if (bn.is_string())
                        {
                            if (auto it = boneIndexByName.find(bn.get<std::string>()); it != boneIndexByName.end())
                            {
                                skin.boneIds.push_back(doc.bones[it->second].id);
                            }
                        }
                    }
                }
                if (jSkin.contains("attachments"))
                {
                    parseSkinAttachments(skin, jSkin["attachments"]);
                }
                doc.skins.push_back(std::move(skin));
            }
        }
        else if (root["skins"].is_object())
        {
            for (auto skIt = root["skins"].begin(); skIt != root["skins"].end(); ++skIt)
            {
                Skin skin;
                skin.name = skIt.key();
                parseSkinAttachments(skin, skIt.value());
                doc.skins.push_back(std::move(skin));
            }
        }
    }
    res.report.skinCount = doc.skins.size();

    // 5) Events
    if (root.contains("events") && root["events"].is_object())
    {
        for (auto evIt = root["events"].begin(); evIt != root["events"].end(); ++evIt)
        {
            EventData ev;
            ev.name = evIt.key();
            if (evIt.value().is_object())
            {
                ev.intValue = GetInt(evIt.value(), "int", 0);
                ev.floatValue = GetFloat(evIt.value(), "float", 0.0f);
                ev.stringValue = GetString(evIt.value(), "string");
                ev.audioPath = GetString(evIt.value(), "audio");
                ev.volume = GetFloat(evIt.value(), "volume", 1.0f);
                ev.balance = GetFloat(evIt.value(), "balance", 0.0f);
            }
            doc.events.push_back(std::move(ev));
        }
    }

    // 6) Animations
    if (root.contains("animations") && root["animations"].is_object())
    {
        for (auto animIt = root["animations"].begin(); animIt != root["animations"].end(); ++animIt)
        {
            if (!animIt.value().is_object())
            {
                continue;
            }
            const Json& ja = animIt.value();
            AnimationClip clip;
            clip.name = animIt.key();
            double maxTime = 0.0;

            // Bone timelines
            if (ja.contains("bones") && ja["bones"].is_object())
            {
                for (auto bIt = ja["bones"].begin(); bIt != ja["bones"].end(); ++bIt)
                {
                    const auto idxIt = boneIndexByName.find(bIt.key());
                    if (idxIt == boneIndexByName.end() || !bIt.value().is_object())
                    {
                        continue;
                    }
                    const Bone& bone = doc.bones[idxIt->second];
                    BoneAnimationTrack track;
                    track.boneId = bone.id;

                    const Json& jbt = bIt.value();
                    if (jbt.contains("rotate") && jbt["rotate"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["rotate"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            const float val = bone.bindTransform.rotationRadians - GetFloat(kf, "value", GetFloat(kf, "angle", 0.0f)) * kDegToRad;
                            track.rotationRadians.push_back({t, val, {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.rotationRadians, raw, 0);
                    }
                    if (jbt.contains("translate") && jbt["translate"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["translate"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            const float dx = GetFloat(kf, "x", 0.0f) * sc;
                            const float dy = GetFloat(kf, "y", 0.0f) * sc;
                            track.translation.x.push_back({t, bone.bindTransform.translation.x + dx, {}});
                            track.translation.y.push_back({t, bone.bindTransform.translation.y - dy, {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.translation.x, raw, 0);
                        FinalizeChannelCurves(track.translation.y, raw, 4);
                    }
                    if (jbt.contains("translatex") && jbt["translatex"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["translatex"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.translation.x.push_back({t, bone.bindTransform.translation.x + GetFloat(kf, "value", 0.0f) * sc, {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.translation.x, raw, 0);
                    }
                    if (jbt.contains("translatey") && jbt["translatey"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["translatey"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.translation.y.push_back({t, bone.bindTransform.translation.y - GetFloat(kf, "value", 0.0f) * sc, {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.translation.y, raw, 0);
                    }
                    if (jbt.contains("scale") && jbt["scale"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["scale"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.scale.x.push_back({t, bone.bindTransform.scale.x * GetFloat(kf, "x", 1.0f), {}});
                            track.scale.y.push_back({t, bone.bindTransform.scale.y * GetFloat(kf, "y", 1.0f), {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.scale.x, raw, 0);
                        FinalizeChannelCurves(track.scale.y, raw, 4);
                    }
                    if (jbt.contains("scalex") && jbt["scalex"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["scalex"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.scale.x.push_back({t, bone.bindTransform.scale.x * GetFloat(kf, "value", 1.0f), {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.scale.x, raw, 0);
                    }
                    if (jbt.contains("scaley") && jbt["scaley"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["scaley"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.scale.y.push_back({t, bone.bindTransform.scale.y * GetFloat(kf, "value", 1.0f), {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.scale.y, raw, 0);
                    }
                    if (jbt.contains("shear") && jbt["shear"].is_array())
                    {
                        std::vector<const Json*> raw;
                        for (const Json& kf : jbt["shear"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.shearRadians.x.push_back({t, bone.bindTransform.shearRadians.x - GetFloat(kf, "x", 0.0f) * kDegToRad, {}});
                            track.shearRadians.y.push_back({t, bone.bindTransform.shearRadians.y - GetFloat(kf, "y", 0.0f) * kDegToRad, {}});
                            raw.push_back(&kf);
                            maxTime = std::max(maxTime, t);
                        }
                        FinalizeChannelCurves(track.shearRadians.x, raw, 0);
                        FinalizeChannelCurves(track.shearRadians.y, raw, 4);
                    }

                    clip.boneTracks.push_back(std::move(track));
                }
            }

            // Slot timelines
            if (ja.contains("slots") && ja["slots"].is_object())
            {
                for (auto sIt = ja["slots"].begin(); sIt != ja["slots"].end(); ++sIt)
                {
                    const auto idxIt = slotIndexByName.find(sIt.key());
                    if (idxIt == slotIndexByName.end() || !sIt.value().is_object())
                    {
                        continue;
                    }
                    SlotAnimationTrack track;
                    track.slotId = doc.slots[idxIt->second].id;
                    const Json& jst = sIt.value();
                    if (jst.contains("attachment") && jst["attachment"].is_array())
                    {
                        for (const Json& kf : jst["attachment"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            track.attachmentKeys.push_back({t, GetString(kf, "name")});
                            maxTime = std::max(maxTime, t);
                        }
                    }
                    const char* rgbaKey = jst.contains("rgba") ? "rgba" : (jst.contains("color") ? "color" : nullptr);
                    if (rgbaKey != nullptr && jst[rgbaKey].is_array())
                    {
                        for (const Json& kf : jst[rgbaKey])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            const ColorRgba c = ParseHexRgba(GetString(kf, "color", "ffffffff"));
                            track.color.r.push_back({t, c.r, {}});
                            track.color.g.push_back({t, c.g, {}});
                            track.color.b.push_back({t, c.b, {}});
                            track.color.a.push_back({t, c.a, {}});
                            maxTime = std::max(maxTime, t);
                        }
                    }
                    if (jst.contains("rgba2") && jst["rgba2"].is_array())
                    {
                        for (const Json& kf : jst["rgba2"])
                        {
                            const double t = GetDouble(kf, "time", 0.0);
                            const ColorRgba c = ParseHexRgba(GetString(kf, "light", "ffffffff"));
                            const ColorRgb d = ParseHexRgb(GetString(kf, "dark", "000000"));
                            track.color.r.push_back({t, c.r, {}});
                            track.color.g.push_back({t, c.g, {}});
                            track.color.b.push_back({t, c.b, {}});
                            track.color.a.push_back({t, c.a, {}});
                            track.darkColor.r.push_back({t, d.r, {}});
                            track.darkColor.g.push_back({t, d.g, {}});
                            track.darkColor.b.push_back({t, d.b, {}});
                            maxTime = std::max(maxTime, t);
                        }
                    }
                    clip.slotTracks.push_back(std::move(track));
                }
            }

            // DrawOrder timeline
            const char* doKey = ja.contains("drawOrder") ? "drawOrder" : (ja.contains("draworder") ? "draworder" : nullptr);
            if (doKey != nullptr && ja[doKey].is_array())
            {
                for (const Json& kf : ja[doKey])
                {
                    DrawOrderKeyframe dk;
                    dk.timeSeconds = GetDouble(kf, "time", 0.0);
                    maxTime = std::max(maxTime, dk.timeSeconds);
                    if (kf.contains("offsets") && kf["offsets"].is_array())
                    {
                        for (const Json& jo : kf["offsets"])
                        {
                            if (auto sIt = slotIndexByName.find(GetString(jo, "slot")); sIt != slotIndexByName.end())
                            {
                                dk.offsets.push_back({doc.slots[sIt->second].id, GetInt(jo, "offset", 0)});
                            }
                        }
                    }
                    clip.drawOrderKeys.push_back(std::move(dk));
                }
            }

            // Events timeline
            if (ja.contains("events") && ja["events"].is_array())
            {
                for (const Json& kf : ja["events"])
                {
                    EventKeyframe ek;
                    ek.timeSeconds = GetDouble(kf, "time", 0.0);
                    ek.eventName = GetString(kf, "name");
                    ek.intValue = GetInt(kf, "int", 0);
                    ek.floatValue = GetFloat(kf, "float", 0.0f);
                    ek.stringValue = GetString(kf, "string");
                    ek.volume = GetFloat(kf, "volume", 1.0f);
                    ek.balance = GetFloat(kf, "balance", 0.0f);
                    maxTime = std::max(maxTime, ek.timeSeconds);
                    clip.eventKeys.push_back(std::move(ek));
                }
            }

            // Deform timelines (Spine 4.x `attachments.{skin}.{slot}.{att}.deform`)
            if (ja.contains("attachments") && ja["attachments"].is_object())
            {
                for (auto skIt = ja["attachments"].begin(); skIt != ja["attachments"].end(); ++skIt)
                {
                    if (!skIt.value().is_object()) continue;
                    for (auto slIt = skIt.value().begin(); slIt != skIt.value().end(); ++slIt)
                    {
                        const auto sIdxIt = slotIndexByName.find(slIt.key());
                        if (sIdxIt == slotIndexByName.end() || !slIt.value().is_object()) continue;
                        for (auto attIt = slIt.value().begin(); attIt != slIt.value().end(); ++attIt)
                        {
                            if (!attIt.value().is_object() || !attIt.value().contains("deform") ||
                                !attIt.value()["deform"].is_array())
                            {
                                continue;
                            }
                            DeformAnimationTrack dt;
                            dt.skinName = skIt.key();
                            dt.slotId = doc.slots[sIdxIt->second].id;
                            dt.attachmentName = attIt.key();
                            for (const Json& kf : attIt.value()["deform"])
                            {
                                DeformKeyframe dkf;
                                dkf.timeSeconds = GetDouble(kf, "time", 0.0);
                                maxTime = std::max(maxTime, dkf.timeSeconds);
                                const std::size_t startIdx = static_cast<std::size_t>(std::max(0, GetInt(kf, "offset", 0))) / 2u;
                                if (kf.contains("vertices") && kf["vertices"].is_array())
                                {
                                    const auto& vs = kf["vertices"];
                                    const std::size_t pairCount = vs.size() / 2;
                                    dkf.offsets.resize(startIdx + pairCount, Vec2{0.0f, 0.0f});
                                    for (std::size_t p = 0; p < pairCount; ++p)
                                    {
                                        dkf.offsets[startIdx + p] = {
                                            vs[p * 2 + 0].get<float>() * sc,
                                            -vs[p * 2 + 1].get<float>() * sc,
                                        };
                                    }
                                }
                                dt.keys.push_back(std::move(dkf));
                            }
                            if (!dt.keys.empty())
                            {
                                clip.deformTracks.push_back(std::move(dt));
                            }
                        }
                    }
                }
            }

            clip.durationSeconds = maxTime;
            doc.animations.push_back(std::move(clip));
        }
    }
    res.report.animationCount = doc.animations.size();
    res.report.textureCount = doc.layers.size();

    res.document = std::move(doc);
    return res;
}
} // namespace

SpineImportResult ImportSpineJsonText(const std::string& jsonText, const SpineImportOptions& options)
{
    SpineImportResult res;
    Json root;
    try
    {
        root = Json::parse(jsonText);
    }
    catch (const std::exception& ex)
    {
        res.errorMessage = std::string("Spine JSON 解析失败: ") + ex.what();
        return res;
    }
    if (!root.is_object())
    {
        res.errorMessage = "Spine JSON 根节点不是对象";
        return res;
    }
    return ImportSpineJsonImpl(root, options, {}, {});
}

SpineImportResult ImportSpineJsonFile(const std::filesystem::path& jsonPath, const SpineImportOptions& options)
{
    SpineImportResult res;
    std::ifstream in(jsonPath, std::ios::binary);
    if (!in.is_open())
    {
        res.errorMessage = "无法打开 Spine JSON 文件: " + jsonPath.string();
        return res;
    }
    std::ostringstream oss;
    oss << in.rdbuf();

    Json root;
    try
    {
        root = Json::parse(oss.str());
    }
    catch (const std::exception& ex)
    {
        res.errorMessage = std::string("Spine JSON 解析失败: ") + ex.what();
        return res;
    }
    if (!root.is_object())
    {
        res.errorMessage = "Spine JSON 根节点不是对象";
        return res;
    }

    // Load companion .atlas if present (either explicit or auto-discovered)
    std::unordered_map<std::string, LayerId> regionLayerMap;
    std::vector<ImageLayer> layers;
    std::vector<std::string> atlasWarnings;

    const std::filesystem::path atlasPath =
        options.atlasPath.empty() ? DiscoverAtlasForJson(jsonPath) : options.atlasPath;
    if (!atlasPath.empty() && std::filesystem::exists(atlasPath))
    {
        std::string atlasErr;
        if (const auto atlasOpt = LoadSpineAtlasFile(atlasPath, atlasErr))
        {
            const auto atlasDir = atlasPath.parent_path();
            std::vector<std::optional<ImageLayer>> pageImages(atlasOpt->pages.size());
            for (std::size_t pi = 0; pi < atlasOpt->pages.size(); ++pi)
            {
                const auto imgPath = atlasDir / atlasOpt->pages[pi].imageName;
                const auto loaded = LoadPngFile(imgPath);
                if (loaded.layer.has_value())
                {
                    pageImages[pi] = loaded.layer;
                }
                else
                {
                    atlasWarnings.push_back("未能加载图集纹理: " + imgPath.string());
                }
            }

            LayerId nextLayerId = 1;
            for (const SpineAtlasRegion& reg : atlasOpt->regions)
            {
                if (reg.pageIndex >= pageImages.size() || !pageImages[reg.pageIndex].has_value())
                {
                    continue;
                }
                ImageLayer layer = ExtractAtlasRegionToLayer(
                    reg, atlasOpt->pages[reg.pageIndex], *pageImages[reg.pageIndex], nextLayerId++);
                if (layer.width > 0 && layer.height > 0)
                {
                    regionLayerMap[reg.name] = layer.id;
                    layers.push_back(std::move(layer));
                }
            }
        }
        else
        {
            atlasWarnings.push_back("图集解析失败: " + atlasErr);
        }
    }

    res = ImportSpineJsonImpl(root, options, regionLayerMap, std::move(layers));
    res.report.warnings.insert(res.report.warnings.begin(), atlasWarnings.begin(), atlasWarnings.end());
    return res;
}

std::optional<std::string> ExportSpineJsonText(
    const RigDocument& doc,
    std::string& errorMessage,
    float originX,
    float originY)
{
    try
    {
        Json root = Json::object();
        root["skeleton"] = {
            {"spine", "4.2.0"},
            {"x", 0.0f},
            {"y", 0.0f},
            {"width", 0.0f},
            {"height", 0.0f},
        };

        std::unordered_map<BoneId, std::string> boneNameById;
        std::unordered_map<BoneId, std::size_t> boneIndexById;
        for (std::size_t i = 0; i < doc.bones.size(); ++i)
        {
            boneNameById[doc.bones[i].id] = doc.bones[i].name;
            boneIndexById[doc.bones[i].id] = i;
        }
        std::unordered_map<SlotId, std::string> slotNameById;
        for (const Slot& s : doc.slots)
        {
            slotNameById[s.id] = s.name;
        }

        // Bones
        Json jBones = Json::array();
        for (const Bone& b : doc.bones)
        {
            Json jb = Json::object();
            jb["name"] = b.name;
            if (b.parentId != kNoBone)
            {
                if (auto it = boneNameById.find(b.parentId); it != boneNameById.end())
                {
                    jb["parent"] = it->second;
                }
                jb["x"] = b.bindTransform.translation.x;
                jb["y"] = -b.bindTransform.translation.y;
            }
            else
            {
                jb["x"] = b.bindTransform.translation.x - originX;
                jb["y"] = originY - b.bindTransform.translation.y;
            }
            if (b.length != 0.0f) jb["length"] = b.length;
            if (b.bindTransform.rotationRadians != 0.0f) jb["rotation"] = -b.bindTransform.rotationRadians * kRadToDeg;
            if (b.bindTransform.scale.x != 1.0f) jb["scaleX"] = b.bindTransform.scale.x;
            if (b.bindTransform.scale.y != 1.0f) jb["scaleY"] = b.bindTransform.scale.y;
            if (b.bindTransform.shearRadians.x != 0.0f) jb["shearX"] = -b.bindTransform.shearRadians.x * kRadToDeg;
            if (b.bindTransform.shearRadians.y != 0.0f) jb["shearY"] = -b.bindTransform.shearRadians.y * kRadToDeg;
            if (b.transformMode != BoneTransformMode::Normal) jb["transform"] = FormatTransformMode(b.transformMode);
            jBones.push_back(std::move(jb));
        }
        root["bones"] = std::move(jBones);

        // Slots
        Json jSlots = Json::array();
        for (const Slot& s : doc.slots)
        {
            Json js = Json::object();
            js["name"] = s.name;
            if (auto it = boneNameById.find(s.boneId); it != boneNameById.end())
            {
                js["bone"] = it->second;
            }
            if (s.color != ColorRgba{1.0f, 1.0f, 1.0f, 1.0f})
            {
                js["color"] = FormatHexRgba(s.color);
            }
            if (s.hasDarkColor)
            {
                js["dark"] = FormatHexRgb(s.darkColor);
            }
            if (!s.attachmentName.empty())
            {
                js["attachment"] = s.attachmentName;
            }
            if (s.blendMode != BlendMode::Normal)
            {
                js["blend"] = FormatBlendMode(s.blendMode);
            }
            jSlots.push_back(std::move(js));
        }
        root["slots"] = std::move(jSlots);

        // Skins
        Json jSkins = Json::array();
        for (const Skin& skin : doc.skins)
        {
            Json jSkin = Json::object();
            jSkin["name"] = skin.name;
            if (!skin.boneIds.empty())
            {
                Json sb = Json::array();
                for (BoneId bid : skin.boneIds)
                {
                    if (auto it = boneNameById.find(bid); it != boneNameById.end())
                    {
                        sb.push_back(it->second);
                    }
                }
                jSkin["bones"] = std::move(sb);
            }
            Json jAtts = Json::object();
            for (const SkinEntry& entry : skin.entries)
            {
                auto sIt = slotNameById.find(entry.slotId);
                if (sIt == slotNameById.end())
                {
                    continue;
                }
                const Attachment& a = entry.attachment;
                Json ja = Json::object();
                if (!a.path.empty() && a.path != entry.attachmentName) ja["path"] = a.path;
                if (a.color != ColorRgba{1.0f, 1.0f, 1.0f, 1.0f}) ja["color"] = FormatHexRgba(a.color);
                if (a.type == AttachmentType::Region)
                {
                    ja["x"] = a.position.x;
                    ja["y"] = -a.position.y;
                    if (a.rotationRadians != 0.0f) ja["rotation"] = -a.rotationRadians * kRadToDeg;
                    if (a.scale.x != 1.0f) ja["scaleX"] = a.scale.x;
                    if (a.scale.y != 1.0f) ja["scaleY"] = a.scale.y;
                    ja["width"] = a.width;
                    ja["height"] = a.height;
                }
                else if (a.type == AttachmentType::LinkedMesh)
                {
                    ja["type"] = "linkedmesh";
                    ja["skin"] = a.parentSkinName;
                    ja["parent"] = a.parentAttachmentName;
                    ja["timelines"] = a.inheritTimelines;
                }
                else if (a.type == AttachmentType::Point)
                {
                    ja["type"] = "point";
                    ja["x"] = a.position.x;
                    ja["y"] = -a.position.y;
                    ja["rotation"] = -a.rotationRadians * kRadToDeg;
                }
                jAtts[sIt->second][entry.attachmentName] = std::move(ja);
            }
            jSkin["attachments"] = std::move(jAtts);
            jSkins.push_back(std::move(jSkin));
        }
        root["skins"] = std::move(jSkins);

        // Events
        if (!doc.events.empty())
        {
            Json jEvents = Json::object();
            for (const EventData& ev : doc.events)
            {
                Json je = Json::object();
                if (ev.intValue != 0) je["int"] = ev.intValue;
                if (ev.floatValue != 0.0f) je["float"] = ev.floatValue;
                if (!ev.stringValue.empty()) je["string"] = ev.stringValue;
                if (!ev.audioPath.empty()) je["audio"] = ev.audioPath;
                if (ev.volume != 1.0f) je["volume"] = ev.volume;
                if (ev.balance != 0.0f) je["balance"] = ev.balance;
                jEvents[ev.name] = std::move(je);
            }
            root["events"] = std::move(jEvents);
        }

        // Animations
        Json jAnims = Json::object();
        for (const AnimationClip& clip : doc.animations)
        {
            Json ja = Json::object();
            if (!clip.boneTracks.empty())
            {
                Json jbAll = Json::object();
                for (const BoneAnimationTrack& t : clip.boneTracks)
                {
                    auto bIt = boneIndexById.find(t.boneId);
                    if (bIt == boneIndexById.end()) continue;
                    const Bone& bone = doc.bones[bIt->second];
                    Json jbt = Json::object();
                    if (!t.rotationRadians.empty())
                    {
                        Json arr = Json::array();
                        for (const AnimationKeyframe& kf : t.rotationRadians)
                        {
                            arr.push_back({
                                {"time", kf.timeSeconds},
                                {"value", -(kf.value - bone.bindTransform.rotationRadians) * kRadToDeg},
                            });
                        }
                        jbt["rotate"] = std::move(arr);
                    }
                    if (!t.translation.x.empty())
                    {
                        Json arr = Json::array();
                        for (const AnimationKeyframe& kf : t.translation.x)
                        {
                            arr.push_back({{"time", kf.timeSeconds}, {"value", kf.value - bone.bindTransform.translation.x}});
                        }
                        jbt["translatex"] = std::move(arr);
                    }
                    if (!t.translation.y.empty())
                    {
                        Json arr = Json::array();
                        for (const AnimationKeyframe& kf : t.translation.y)
                        {
                            arr.push_back({{"time", kf.timeSeconds}, {"value", -(kf.value - bone.bindTransform.translation.y)}});
                        }
                        jbt["translatey"] = std::move(arr);
                    }
                    if (!jbt.empty()) jbAll[bone.name] = std::move(jbt);
                }
                if (!jbAll.empty()) ja["bones"] = std::move(jbAll);
            }
            if (!clip.slotTracks.empty())
            {
                Json jsAll = Json::object();
                for (const SlotAnimationTrack& t : clip.slotTracks)
                {
                    auto sIt = slotNameById.find(t.slotId);
                    if (sIt == slotNameById.end()) continue;
                    Json jst = Json::object();
                    if (!t.attachmentKeys.empty())
                    {
                        Json arr = Json::array();
                        for (const auto& kf : t.attachmentKeys)
                        {
                            Json jk = {{"time", kf.timeSeconds}};
                            if (!kf.attachmentName.empty()) jk["name"] = kf.attachmentName;
                            arr.push_back(std::move(jk));
                        }
                        jst["attachment"] = std::move(arr);
                    }
                    if (!jst.empty()) jsAll[sIt->second] = std::move(jst);
                }
                if (!jsAll.empty()) ja["slots"] = std::move(jsAll);
            }
            if (!clip.drawOrderKeys.empty())
            {
                Json arr = Json::array();
                for (const DrawOrderKeyframe& dk : clip.drawOrderKeys)
                {
                    Json jOffsets = Json::array();
                    for (const DrawOrderOffset& o : dk.offsets)
                    {
                        if (auto sIt = slotNameById.find(o.slotId); sIt != slotNameById.end())
                        {
                            jOffsets.push_back({{"slot", sIt->second}, {"offset", o.offset}});
                        }
                    }
                    arr.push_back({{"time", dk.timeSeconds}, {"offsets", std::move(jOffsets)}});
                }
                ja["drawOrder"] = std::move(arr);
            }
            if (!clip.eventKeys.empty())
            {
                Json arr = Json::array();
                for (const EventKeyframe& ek : clip.eventKeys)
                {
                    arr.push_back({
                        {"time", ek.timeSeconds},
                        {"name", ek.eventName},
                        {"int", ek.intValue},
                        {"float", ek.floatValue},
                        {"string", ek.stringValue},
                    });
                }
                ja["events"] = std::move(arr);
            }
            jAnims[clip.name.empty() ? "animation" : clip.name] = std::move(ja);
        }
        root["animations"] = std::move(jAnims);

        return root.dump(2);
    }
    catch (const std::exception& ex)
    {
        errorMessage = std::string("导出 Spine JSON 失败: ") + ex.what();
        return std::nullopt;
    }
}

bool ExportSpineJsonFile(
    const RigDocument& doc,
    const std::filesystem::path& outJsonPath,
    std::string& errorMessage,
    float originX,
    float originY)
{
    const auto text = ExportSpineJsonText(doc, errorMessage, originX, originY);
    if (!text.has_value())
    {
        return false;
    }
    std::ofstream out(outJsonPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        errorMessage = "无法写入 Spine JSON 文件: " + outJsonPath.string();
        return false;
    }
    out.write(text->data(), static_cast<std::streamsize>(text->size()));
    return out.good();
}
} // namespace aerig
