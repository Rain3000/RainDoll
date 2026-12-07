#include "SpineBinary.h"

#include "BoneTransforms.h"
#include "ImageImport.h"
#include "SpineAtlas.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <numbers>
#include <unordered_map>

namespace aerig
{
namespace
{
constexpr float kDegToRad = static_cast<float>(std::numbers::pi / 180.0);
constexpr float kRadToDeg = static_cast<float>(180.0 / std::numbers::pi);

// Big-endian binary reader for Spine 4.2 .skel format.
class SkelReader
{
public:
    explicit SkelReader(std::span<const std::byte> data) : data_(data) {}

    bool Ok() const noexcept { return ok_; }
    std::size_t Pos() const noexcept { return pos_; }
    std::size_t Remaining() const noexcept { return data_.size() - pos_; }

    std::uint8_t ReadByte() noexcept
    {
        if (pos_ >= data_.size())
        {
            ok_ = false;
            return 0;
        }
        return std::to_integer<std::uint8_t>(data_[pos_++]);
    }

    bool ReadBool() noexcept { return ReadByte() != 0; }

    std::int16_t ReadShort() noexcept
    {
        const std::uint16_t hi = ReadByte();
        const std::uint16_t lo = ReadByte();
        return static_cast<std::int16_t>((hi << 8) | lo);
    }

    std::int32_t ReadInt() noexcept
    {
        const std::uint32_t b0 = ReadByte();
        const std::uint32_t b1 = ReadByte();
        const std::uint32_t b2 = ReadByte();
        const std::uint32_t b3 = ReadByte();
        return static_cast<std::int32_t>((b0 << 24) | (b1 << 16) | (b2 << 8) | b3);
    }

    std::uint32_t ReadUInt() noexcept { return static_cast<std::uint32_t>(ReadInt()); }

    std::int32_t ReadVarInt(bool optimizePositive = true) noexcept
    {
        std::uint32_t result = 0;
        for (int shift = 0; shift < 35; shift += 7)
        {
            const std::uint8_t b = ReadByte();
            result |= static_cast<std::uint32_t>(b & 0x7Fu) << shift;
            if ((b & 0x80u) == 0)
            {
                break;
            }
        }
        if (optimizePositive)
        {
            return static_cast<std::int32_t>(result);
        }
        return static_cast<std::int32_t>((result >> 1) ^ -static_cast<std::int32_t>(result & 1u));
    }

    float ReadFloat() noexcept
    {
        const std::uint32_t bits = ReadUInt();
        return std::bit_cast<float>(bits);
    }

    std::string ReadString()
    {
        const std::int32_t byteCount = ReadVarInt(true);
        if (byteCount <= 1 || !ok_)
        {
            return {};
        }
        const std::size_t len = static_cast<std::size_t>(byteCount - 1);
        if (len > Remaining())
        {
            ok_ = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(data_.data() + pos_), len);
        pos_ += len;
        return s;
    }

    std::string ReadStringRef()
    {
        const std::int32_t idx = ReadVarInt(true);
        if (idx <= 0)
        {
            return {};
        }
        const std::size_t i = static_cast<std::size_t>(idx - 1);
        if (i >= strings_.size())
        {
            ok_ = false;
            return {};
        }
        return strings_[i];
    }

    void ReadStringTable()
    {
        const std::int32_t count = ReadVarInt(true);
        if (count < 0 || !ok_)
        {
            ok_ = false;
            return;
        }
        strings_.reserve(static_cast<std::size_t>(count));
        for (std::int32_t i = 0; i < count && ok_; ++i)
        {
            strings_.push_back(ReadString());
        }
    }

    void SkipSequence() noexcept
    {
        (void)ReadVarInt(true); // id
        (void)ReadVarInt(true); // start
        (void)ReadVarInt(true); // digits
        (void)ReadVarInt(true); // setupIndex
    }

private:
    std::span<const std::byte> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
    std::vector<std::string> strings_;
};

// Big-endian binary writer for Spine 4.2 .skel format.
class SkelWriter
{
public:
    void WriteByte(std::uint8_t v) { bytes_.push_back(static_cast<std::byte>(v)); }
    void WriteBool(bool v) { WriteByte(v ? 1u : 0u); }

    void WriteShort(std::int16_t v)
    {
        const auto u = static_cast<std::uint16_t>(v);
        WriteByte(static_cast<std::uint8_t>((u >> 8) & 0xFFu));
        WriteByte(static_cast<std::uint8_t>(u & 0xFFu));
    }

    void WriteInt(std::int32_t v)
    {
        const auto u = static_cast<std::uint32_t>(v);
        WriteByte(static_cast<std::uint8_t>((u >> 24) & 0xFFu));
        WriteByte(static_cast<std::uint8_t>((u >> 16) & 0xFFu));
        WriteByte(static_cast<std::uint8_t>((u >> 8) & 0xFFu));
        WriteByte(static_cast<std::uint8_t>(u & 0xFFu));
    }

    void WriteUInt(std::uint32_t v) { WriteInt(static_cast<std::int32_t>(v)); }

    void WriteVarInt(std::int32_t value, bool optimizePositive = true)
    {
        std::uint32_t u = optimizePositive
            ? static_cast<std::uint32_t>(value)
            : static_cast<std::uint32_t>((value << 1) ^ (value >> 31));
        while (true)
        {
            if ((u & ~0x7Fu) == 0)
            {
                WriteByte(static_cast<std::uint8_t>(u));
                return;
            }
            WriteByte(static_cast<std::uint8_t>((u & 0x7Fu) | 0x80u));
            u >>= 7;
        }
    }

    void WriteFloat(float v) { WriteUInt(std::bit_cast<std::uint32_t>(v)); }

    void WriteString(const std::string& s)
    {
        if (s.empty())
        {
            WriteVarInt(0, true);
            return;
        }
        WriteVarInt(static_cast<std::int32_t>(s.size() + 1), true);
        for (char c : s)
        {
            WriteByte(static_cast<std::uint8_t>(c));
        }
    }

    void RegisterString(const std::string& s)
    {
        if (s.empty()) return;
        if (!stringIndex_.contains(s))
        {
            const std::int32_t idx = static_cast<std::int32_t>(strings_.size() + 1);
            stringIndex_[s] = idx;
            strings_.push_back(s);
        }
    }

    void WriteStringTable()
    {
        WriteVarInt(static_cast<std::int32_t>(strings_.size()), true);
        for (const std::string& s : strings_)
        {
            WriteString(s);
        }
    }

    void WriteStringRef(const std::string& s)
    {
        if (s.empty())
        {
            WriteVarInt(0, true);
            return;
        }
        auto it = stringIndex_.find(s);
        WriteVarInt(it != stringIndex_.end() ? it->second : 0, true);
    }

    std::vector<std::byte> TakeBytes() { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
    std::vector<std::string> strings_;
    std::unordered_map<std::string, std::int32_t> stringIndex_;
};

ColorRgba DecodeRgba32(std::uint32_t v) noexcept
{
    return {
        ((v >> 24) & 0xFFu) / 255.0f,
        ((v >> 16) & 0xFFu) / 255.0f,
        ((v >> 8) & 0xFFu) / 255.0f,
        (v & 0xFFu) / 255.0f,
    };
}

std::uint32_t EncodeRgba32(const ColorRgba& c) noexcept
{
    auto b = [](float v) -> std::uint32_t {
        return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return (b(c.r) << 24) | (b(c.g) << 16) | (b(c.b) << 8) | b(c.a);
}

ColorRgb DecodeRgb24(std::uint32_t v) noexcept
{
    return {
        ((v >> 16) & 0xFFu) / 255.0f,
        ((v >> 8) & 0xFFu) / 255.0f,
        (v & 0xFFu) / 255.0f,
    };
}

std::uint32_t EncodeRgb24(const ColorRgb& c) noexcept
{
    auto b = [](float v) -> std::uint32_t {
        return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return (b(c.r) << 16) | (b(c.g) << 8) | b(c.b);
}

std::vector<Vertex> ReadSkelVertices(
    SkelReader& r,
    int vertexCount,
    bool weighted,
    const std::vector<Bone>& bones,
    const std::vector<glm::dmat3>& bindWorlds,
    BoneId slotBoneId,
    const glm::dmat3& slotBoneWorld,
    float sc)
{
    std::vector<Vertex> out;
    if (vertexCount <= 0 || !r.Ok())
    {
        return out;
    }
    out.reserve(static_cast<std::size_t>(vertexCount));
    if (!weighted)
    {
        for (int i = 0; i < vertexCount && r.Ok(); ++i)
        {
            const double lx = r.ReadFloat() * sc;
            const double ly = -r.ReadFloat() * sc;
            const glm::dvec3 wp = slotBoneWorld * glm::dvec3(lx, ly, 1.0);
            Vertex v;
            v.position = {static_cast<float>(wp.x), static_cast<float>(wp.y)};
            if (slotBoneId != kNoBone)
            {
                v.weights[0] = {slotBoneId, 1.0f};
            }
            out.push_back(v);
        }
        return out;
    }

    for (int i = 0; i < vertexCount && r.Ok(); ++i)
    {
        const int boneCount = r.ReadVarInt(true);
        double wx = 0.0;
        double wy = 0.0;
        std::vector<VertexWeight> infs;
        infs.reserve(static_cast<std::size_t>(std::max(0, boneCount)));
        for (int k = 0; k < boneCount && r.Ok(); ++k)
        {
            const int bIdx = r.ReadVarInt(true);
            const double lx = r.ReadFloat() * sc;
            const double ly = -r.ReadFloat() * sc;
            const double w = r.ReadFloat();
            if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < bindWorlds.size())
            {
                const glm::dvec3 p = bindWorlds[static_cast<std::size_t>(bIdx)] * glm::dvec3(lx, ly, 1.0);
                wx += p.x * w;
                wy += p.y * w;
                infs.push_back({bones[static_cast<std::size_t>(bIdx)].id, static_cast<float>(w)});
            }
        }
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

void SkipBezier(SkelReader& r, int count) noexcept
{
    for (int i = 0; i < count; ++i)
    {
        (void)r.ReadFloat();
        (void)r.ReadFloat();
        (void)r.ReadFloat();
        (void)r.ReadFloat();
    }
}

void ReadCurve1(SkelReader& r, AnimationChannel& ch, double timeScale, float valScale, float valOffset)
{
    const int frameCount = r.ReadVarInt(true);
    const int bezierCount = r.ReadVarInt(true);
    (void)bezierCount;
    if (frameCount <= 0 || !r.Ok()) return;

    double time = static_cast<double>(r.ReadFloat()) * timeScale;
    float value = r.ReadFloat() * valScale + valOffset;
    ch.push_back({time, value, {}});

    for (int f = 1; f < frameCount && r.Ok(); ++f)
    {
        const double nextTime = static_cast<double>(r.ReadFloat()) * timeScale;
        const float nextValue = r.ReadFloat() * valScale + valOffset;
        const std::uint8_t curveType = r.ReadByte();
        if (curveType == 1)
        {
            ch.back().outgoing.interpolation = AnimationInterpolation::Hold;
        }
        else if (curveType == 2)
        {
            const float cx1 = r.ReadFloat();
            const float cy1 = r.ReadFloat() * valScale + valOffset;
            const float cx2 = r.ReadFloat();
            const float cy2 = r.ReadFloat() * valScale + valOffset;
            ch.back().outgoing.interpolation = AnimationInterpolation::CubicBezier;
            const double dt = nextTime - time;
            const double dv = static_cast<double>(nextValue) - static_cast<double>(value);
            if (std::fabs(dt) > 1e-9)
            {
                ch.back().outgoing.x1 = static_cast<float>(std::clamp((cx1 - time) / dt, 0.0, 1.0));
                ch.back().outgoing.x2 = static_cast<float>(std::clamp((cx2 - time) / dt, 0.0, 1.0));
            }
            if (std::fabs(dv) > 1e-7)
            {
                ch.back().outgoing.y1 = static_cast<float>((cy1 - value) / dv);
                ch.back().outgoing.y2 = static_cast<float>((cy2 - value) / dv);
            }
        }
        ch.push_back({nextTime, nextValue, {}});
        time = nextTime;
        value = nextValue;
    }
}

void ReadCurve2(
    SkelReader& r,
    AnimationChannel& chX,
    AnimationChannel& chY,
    float scaleX,
    float offX,
    float scaleY,
    float offY,
    bool multiplyBase = false)
{
    const int frameCount = r.ReadVarInt(true);
    (void)r.ReadVarInt(true); // bezierCount
    if (frameCount <= 0 || !r.Ok()) return;

    auto mapVal = [&](float raw, float s, float o) {
        return multiplyBase ? (o * raw) : (raw * s + o);
    };

    double time = static_cast<double>(r.ReadFloat());
    float vx = mapVal(r.ReadFloat(), scaleX, offX);
    float vy = mapVal(r.ReadFloat(), scaleY, offY);
    chX.push_back({time, vx, {}});
    chY.push_back({time, vy, {}});

    for (int f = 1; f < frameCount && r.Ok(); ++f)
    {
        const double nextTime = static_cast<double>(r.ReadFloat());
        const float nextVx = mapVal(r.ReadFloat(), scaleX, offX);
        const float nextVy = mapVal(r.ReadFloat(), scaleY, offY);
        const std::uint8_t curveType = r.ReadByte();
        if (curveType == 1)
        {
            chX.back().outgoing.interpolation = AnimationInterpolation::Hold;
            chY.back().outgoing.interpolation = AnimationInterpolation::Hold;
        }
        else if (curveType == 2)
        {
            SkipBezier(r, 2);
        }
        chX.push_back({nextTime, nextVx, {}});
        chY.push_back({nextTime, nextVy, {}});
        time = nextTime;
        vx = nextVx;
        vy = nextVy;
    }
}

std::filesystem::path DiscoverAtlasForSkel(const std::filesystem::path& skelPath)
{
    const auto dir = skelPath.parent_path();
    const std::string stem = skelPath.stem().string();
    if (std::filesystem::exists(dir / (stem + ".atlas")))
    {
        return dir / (stem + ".atlas");
    }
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
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".atlas")
        {
            return entry.path();
        }
    }
    return {};
}

SpineImportResult ImportSpineBinaryImpl(
    std::span<const std::byte> bytes,
    const SpineImportOptions& options,
    const std::unordered_map<std::string, LayerId>& regionLayerMap,
    std::vector<ImageLayer> initialLayers)
{
    SpineImportResult res;
    SkelReader r(bytes);
    float sc = std::max(1e-4f, options.scale);
    float originX = options.originX;
    float originY = options.originY;

    // 1) Header (Spine 4.2)
    (void)r.ReadInt(); // hash low
    (void)r.ReadInt(); // hash high
    res.report.spineVersion = r.ReadString();
    if (!r.Ok() || res.report.spineVersion.empty())
    {
        res.errorMessage = "无效的 Spine .skel 二进制文件头";
        return res;
    }
    int verMajor = 4;
    int verMinor = 2;
    {
        const std::size_t dot1 = res.report.spineVersion.find('.');
        if (dot1 != std::string::npos)
        {
            verMajor = std::atoi(res.report.spineVersion.substr(0, dot1).c_str());
            verMinor = std::atoi(res.report.spineVersion.substr(dot1 + 1).c_str());
        }
    }
    const bool is42 = (verMajor > 4) || (verMajor == 4 && verMinor >= 2);
    const bool hasSequence = (verMajor > 4) || (verMajor == 4 && verMinor >= 1);
    const float skX = r.ReadFloat();
    const float skY = r.ReadFloat();
    const float skW = r.ReadFloat();
    const float skH = r.ReadFloat();
    res.report.skeletonWidth = skW;
    res.report.skeletonHeight = skH;
    if (is42)
    {
        (void)r.ReadFloat(); // referenceScale (Spine 4.2+)
    }
    if (options.autoFitCanvas && options.canvasWidth > 1.0f && options.canvasHeight > 1.0f &&
        skW > 1.0f && skH > 1.0f)
    {
        const float fitX = (options.canvasWidth * 0.82f) / skW;
        const float fitY = (options.canvasHeight * 0.82f) / skH;
        sc = std::min(1.0f, std::min(fitX, fitY)) * std::max(1e-4f, options.scale);
        originX = options.canvasWidth * 0.5f - (skX + skW * 0.5f) * sc;
        originY = options.canvasHeight * 0.5f + (skY + skH * 0.5f) * sc;
    }
    const bool nonessential = r.ReadBool();
    if (nonessential)
    {
        (void)r.ReadFloat();  // fps
        (void)r.ReadString(); // imagesPath
        (void)r.ReadString(); // audioPath
    }
    r.ReadStringTable();
    if (!r.Ok())
    {
        res.errorMessage = "读取 Spine .skel 字符串表失败";
        return res;
    }

    RigDocument doc;
    doc.workspaceMode = WorkspaceMode::FullRig;
    doc.layers = std::move(initialLayers);

    // 2) Bones
    const int boneCount = r.ReadVarInt(true);
    if (boneCount < 0 || !r.Ok())
    {
        res.errorMessage = "读取 Spine .skel 骨骼列表失败";
        return res;
    }
    doc.bones.reserve(static_cast<std::size_t>(boneCount));
    for (int i = 0; i < boneCount && r.Ok(); ++i)
    {
        Bone b;
        b.id = static_cast<BoneId>(i + 1);
        b.name = r.ReadString();
        if (i > 0)
        {
            const int parentIdx = r.ReadVarInt(true);
            if (parentIdx >= 0 && parentIdx < i)
            {
                b.parentId = doc.bones[static_cast<std::size_t>(parentIdx)].id;
            }
        }
        const float rotDeg = r.ReadFloat();
        const float x = r.ReadFloat() * sc;
        const float y = r.ReadFloat() * sc;
        const float sx = r.ReadFloat();
        const float sy = r.ReadFloat();
        const float shx = r.ReadFloat();
        const float shy = r.ReadFloat();
        b.length = r.ReadFloat() * sc;
        const int inherit = r.ReadVarInt(true);
        // Spine 4.2 Inherit enum: 0=Normal, 1=OnlyTranslation, 2=NoRotationOrReflection, 3=NoScale, 4=NoScaleOrReflection
        if (inherit >= 0 && inherit <= 4)
        {
            b.transformMode = static_cast<BoneTransformMode>(inherit);
        }
        (void)r.ReadBool(); // skinRequired
        if (nonessential)
        {
            (void)r.ReadInt(); // color
            if (is42)
            {
                (void)r.ReadString(); // icon
                (void)r.ReadBool();   // visible
            }
        }

        if (b.parentId == kNoBone)
        {
            b.bindTransform.translation = {originX + x, originY - y};
        }
        else
        {
            b.bindTransform.translation = {x, -y};
        }
        b.bindTransform.rotationRadians = -rotDeg * kDegToRad;
        b.bindTransform.scale = {sx, sy};
        b.bindTransform.shearRadians = {-shx * kDegToRad, -shy * kDegToRad};
        doc.bones.push_back(std::move(b));
    }
    res.report.boneCount = doc.bones.size();

    std::vector<glm::dmat3> bindWorlds;
    if (const auto wOpt = SolveBoneWorldTransforms(doc.bones))
    {
        bindWorlds = *wOpt;
    }
    else
    {
        bindWorlds.assign(doc.bones.size(), glm::dmat3(1.0));
    }

    // 3) Slots
    const int slotCount = r.ReadVarInt(true);
    doc.slots.reserve(static_cast<std::size_t>(std::max(0, slotCount)));
    for (int i = 0; i < slotCount && r.Ok(); ++i)
    {
        Slot s;
        s.id = static_cast<SlotId>(i + 1);
        s.name = r.ReadString();
        const int bIdx = r.ReadVarInt(true);
        if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < doc.bones.size())
        {
            s.boneId = doc.bones[static_cast<std::size_t>(bIdx)].id;
        }
        s.color = DecodeRgba32(r.ReadUInt());
        const std::uint32_t dark = r.ReadUInt();
        if (dark != 0xFFFFFFFFu)
        {
            s.darkColor = DecodeRgb24(dark);
            s.hasDarkColor = true;
        }
        s.attachmentName = r.ReadStringRef();
        const int blend = r.ReadVarInt(true);
        if (blend >= 0 && blend <= 3)
        {
            s.blendMode = static_cast<BlendMode>(blend);
        }
        if (nonessential && is42)
        {
            s.visible = r.ReadBool();
        }
        doc.slots.push_back(std::move(s));
    }
    res.report.slotCount = doc.slots.size();

    // 4) Constraints (IK, Transform, Path, Physics) with Spine 4.2 bit-packed flags
    struct OrderedC { int order = 0; ConstraintOrderItem item; };
    std::vector<OrderedC> ordered;

    // 4a) IK Constraints
    const int ikCount = r.ReadVarInt(true);
    for (int i = 0; i < ikCount && r.Ok(); ++i)
    {
        IkConstraint ik;
        ik.id = static_cast<std::uint32_t>(i + 1);
        ik.name = r.ReadString();
        const int order = r.ReadVarInt(true);
        if (!is42) (void)r.ReadBool(); // skinRequired (Spine 4.0/4.1)
        const int bCount = r.ReadVarInt(true);
        for (int k = 0; k < bCount; ++k)
        {
            const int bIdx = r.ReadVarInt(true);
            if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < doc.bones.size())
            {
                ik.boneIds.push_back(doc.bones[static_cast<std::size_t>(bIdx)].id);
            }
        }
        const int targetIdx = r.ReadVarInt(true);
        if (targetIdx >= 0 && static_cast<std::size_t>(targetIdx) < bindWorlds.size())
        {
            ik.targetBoneId = doc.bones[static_cast<std::size_t>(targetIdx)].id;
            ik.targetPosition = {
                static_cast<float>(bindWorlds[static_cast<std::size_t>(targetIdx)][2][0]),
                static_cast<float>(bindWorlds[static_cast<std::size_t>(targetIdx)][2][1]),
            };
        }
        if (is42)
        {
            const std::uint8_t flags = r.ReadByte();
            ik.bendPositive = ((flags & 2u) == 0); // Y-flip reverses bendPositive
            ik.compress = (flags & 4u) != 0;
            ik.stretch = (flags & 8u) != 0;
            ik.uniform = (flags & 16u) != 0;
            if ((flags & 96u) == 96u)
            {
                ik.mix = r.ReadFloat();
            }
            else if ((flags & 32u) != 0)
            {
                ik.mix = 1.0f;
            }
            else
            {
                ik.mix = 0.0f;
            }
            if (flags & 128u)
            {
                (void)r.ReadFloat(); // softness
            }
        }
        else
        {
            ik.mix = r.ReadFloat();
            (void)r.ReadFloat(); // softness
            const std::int8_t bendDir = static_cast<std::int8_t>(r.ReadByte());
            ik.bendPositive = (bendDir < 0); // Y-flip reverses bendPositive
            ik.compress = r.ReadBool();
            ik.stretch = r.ReadBool();
            ik.uniform = r.ReadBool();
        }
        ordered.push_back({order, {ConstraintKind::Ik, ik.id}});
        doc.ikConstraints.push_back(std::move(ik));
    }

    // 4b) Transform Constraints
    const int tcCount = r.ReadVarInt(true);
    for (int i = 0; i < tcCount && r.Ok(); ++i)
    {
        TransformConstraint tc;
        tc.id = static_cast<std::uint32_t>(i + 1);
        tc.name = r.ReadString();
        const int order = r.ReadVarInt(true);
        if (!is42) (void)r.ReadBool(); // skinRequired (Spine 4.0/4.1)
        const int bCount = r.ReadVarInt(true);
        for (int k = 0; k < bCount; ++k)
        {
            const int bIdx = r.ReadVarInt(true);
            if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < doc.bones.size())
            {
                tc.boneIds.push_back(doc.bones[static_cast<std::size_t>(bIdx)].id);
            }
        }
        const int targetIdx = r.ReadVarInt(true);
        if (targetIdx >= 0 && static_cast<std::size_t>(targetIdx) < doc.bones.size())
        {
            tc.targetBoneId = doc.bones[static_cast<std::size_t>(targetIdx)].id;
        }
        if (is42)
        {
            const std::uint8_t flags = r.ReadByte();
            tc.local = (flags & 2u) != 0;
            tc.relative = (flags & 4u) != 0;
            if (flags & 8u) tc.offsetRotationRadians = -r.ReadFloat() * kDegToRad;
            if (flags & 16u) tc.offsetTranslation.x = r.ReadFloat() * sc;
            if (flags & 32u) tc.offsetTranslation.y = -r.ReadFloat() * sc;
            if (flags & 64u) tc.offsetScale.x = r.ReadFloat();
            if (flags & 128u) tc.offsetScale.y = r.ReadFloat();
            const std::uint8_t flags2 = r.ReadByte();
            if (flags2 & 1u) tc.offsetShearYRadians = -r.ReadFloat() * kDegToRad;
            tc.mixRotate = (flags2 & 2u) ? r.ReadFloat() : 0.0f;
            tc.mixX = (flags2 & 4u) ? r.ReadFloat() : 0.0f;
            tc.mixY = (flags2 & 8u) ? r.ReadFloat() : 0.0f;
            tc.mixScaleX = (flags2 & 16u) ? r.ReadFloat() : 0.0f;
            tc.mixScaleY = (flags2 & 32u) ? r.ReadFloat() : 0.0f;
            tc.mixShearY = (flags2 & 64u) ? r.ReadFloat() : 0.0f;
        }
        else
        {
            tc.local = r.ReadBool();
            tc.relative = r.ReadBool();
            tc.offsetRotationRadians = -r.ReadFloat() * kDegToRad;
            tc.offsetTranslation.x = r.ReadFloat() * sc;
            tc.offsetTranslation.y = -r.ReadFloat() * sc;
            tc.offsetScale.x = r.ReadFloat();
            tc.offsetScale.y = r.ReadFloat();
            tc.offsetShearYRadians = -r.ReadFloat() * kDegToRad;
            tc.mixRotate = r.ReadFloat();
            tc.mixX = r.ReadFloat();
            tc.mixY = r.ReadFloat();
            tc.mixScaleX = r.ReadFloat();
            tc.mixScaleY = r.ReadFloat();
            tc.mixShearY = r.ReadFloat();
        }
        ordered.push_back({order, {ConstraintKind::Transform, tc.id}});
        doc.transformConstraints.push_back(std::move(tc));
    }

    // 4c) Path Constraints
    const int pcCount = r.ReadVarInt(true);
    for (int i = 0; i < pcCount && r.Ok(); ++i)
    {
        PathConstraint pc;
        pc.id = static_cast<std::uint32_t>(i + 1);
        pc.name = r.ReadString();
        const int order = r.ReadVarInt(true);
        const bool skinRequired = r.ReadBool();
        (void)skinRequired;
        const int bCount = r.ReadVarInt(true);
        for (int k = 0; k < bCount; ++k)
        {
            const int bIdx = r.ReadVarInt(true);
            if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < doc.bones.size())
            {
                pc.boneIds.push_back(doc.bones[static_cast<std::size_t>(bIdx)].id);
            }
        }
        const int targetSlotIdx = r.ReadVarInt(true);
        if (targetSlotIdx >= 0 && static_cast<std::size_t>(targetSlotIdx) < doc.slots.size())
        {
            pc.targetSlotId = doc.slots[static_cast<std::size_t>(targetSlotIdx)].id;
        }
        if (is42)
        {
            const std::uint8_t flags = r.ReadByte();
            pc.positionMode = ((flags & 1u) == 0) ? PathPositionMode::Fixed : PathPositionMode::Percent;
            pc.spacingMode = static_cast<PathSpacingMode>((flags >> 1) & 3u);
            pc.rotateMode = static_cast<PathRotateMode>((flags >> 3) & 3u);
            if (flags & 128u) pc.offsetRotationRadians = -r.ReadFloat() * kDegToRad;
        }
        else
        {
            pc.positionMode = (r.ReadVarInt(true) == 0) ? PathPositionMode::Fixed : PathPositionMode::Percent;
            pc.spacingMode = static_cast<PathSpacingMode>(r.ReadVarInt(true));
            pc.rotateMode = static_cast<PathRotateMode>(r.ReadVarInt(true));
            pc.offsetRotationRadians = -r.ReadFloat() * kDegToRad;
        }
        pc.position = r.ReadFloat() * (pc.positionMode == PathPositionMode::Fixed ? sc : 1.0f);
        pc.spacing = r.ReadFloat() * (pc.spacingMode == PathSpacingMode::Length || pc.spacingMode == PathSpacingMode::Fixed ? sc : 1.0f);
        pc.mixRotate = r.ReadFloat();
        pc.mixX = r.ReadFloat();
        pc.mixY = r.ReadFloat();
        ordered.push_back({order, {ConstraintKind::Path, pc.id}});
        doc.pathConstraints.push_back(std::move(pc));
    }

    // 4d) Physics Constraints (Spine 4.2+)
    if (is42)
    {
        const int physCount = r.ReadVarInt(true);
        for (int i = 0; i < physCount && r.Ok(); ++i)
        {
            (void)r.ReadString();     // name
            (void)r.ReadVarInt(true); // order
            const int bIdx = r.ReadVarInt(true);
            const std::uint8_t flags = r.ReadByte();
            PhysicsConstraint phys;
            if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < doc.bones.size())
            {
                phys.boneId = doc.bones[static_cast<std::size_t>(bIdx)].id;
            }
            phys.translateX = (flags & 2u) != 0;
            phys.translateY = (flags & 4u) != 0;
            phys.rotate = (flags & 8u) != 0;
            phys.scaleX = (flags & 16u) != 0;
            phys.shearX = (flags & 32u) != 0;
            if (flags & 2u) (void)r.ReadFloat();
            if (flags & 4u) (void)r.ReadFloat();
            if (flags & 8u) (void)r.ReadFloat();
            if (flags & 16u) (void)r.ReadFloat();
            if (flags & 32u) (void)r.ReadFloat();
            phys.inertia = (flags & 64u) ? r.ReadFloat() : 0.5f;
            phys.strength = r.ReadFloat();
            phys.damping = r.ReadFloat();
            const float massInv = (flags & 128u) ? r.ReadFloat() : 1.0f;
            phys.mass = (massInv > 1e-5f) ? (1.0f / massInv) : 1.0f;
            phys.wind = r.ReadFloat();
            phys.gravity = r.ReadFloat();
            const std::uint8_t flags2 = r.ReadByte();
            (void)flags2;
            phys.mix = (flags2 & 1u) ? r.ReadFloat() : 1.0f;
            if (phys.boneId != kNoBone)
            {
                doc.physicsConstraints.push_back(phys);
            }
        }
    }

    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const OrderedC& a, const OrderedC& b) { return a.order < b.order; });
    for (const auto& o : ordered) doc.constraintOrder.push_back(o.item);
    res.report.constraintCount = ordered.size();

    // 5) Skins & Attachments
    auto findLayerForPath = [&](const std::string& pathKey, const std::string& fallbackName) -> LayerId {
        if (auto it = regionLayerMap.find(pathKey); it != regionLayerMap.end()) return it->second;
        if (auto it = regionLayerMap.find(fallbackName); it != regionLayerMap.end()) return it->second;
        return kNoLayer;
    };

    auto readSkin = [&](bool defaultSkin) -> Skin {
        Skin skin;
        int slotCountInSkin = 0;
        if (defaultSkin)
        {
            skin.name = "default";
            slotCountInSkin = r.ReadVarInt(true);
        }
        else
        {
            skin.name = is42 ? r.ReadString() : r.ReadStringRef();
            if (is42 && nonessential) (void)r.ReadInt(); // color
            const int sb = r.ReadVarInt(true);
            for (int i = 0; i < sb; ++i)
            {
                const int bIdx = r.ReadVarInt(true);
                if (bIdx >= 0 && static_cast<std::size_t>(bIdx) < doc.bones.size())
                {
                    skin.boneIds.push_back(doc.bones[static_cast<std::size_t>(bIdx)].id);
                }
            }
            const int sik = r.ReadVarInt(true);
            for (int i = 0; i < sik; ++i) (void)r.ReadVarInt(true);
            const int stc = r.ReadVarInt(true);
            for (int i = 0; i < stc; ++i) (void)r.ReadVarInt(true);
            const int spc = r.ReadVarInt(true);
            for (int i = 0; i < spc; ++i) (void)r.ReadVarInt(true);
            if (is42)
            {
                const int sph = r.ReadVarInt(true);
                for (int i = 0; i < sph; ++i) (void)r.ReadVarInt(true);
            }
            slotCountInSkin = r.ReadVarInt(true);
        }

        for (int si = 0; si < slotCountInSkin && r.Ok(); ++si)
        {
            const int slotIdx = r.ReadVarInt(true);
            const int attCount = r.ReadVarInt(true);
            SlotId slotId = kNoSlot;
            BoneId slotBoneId = kNoBone;
            glm::dmat3 slotBoneWorld(1.0);
            if (slotIdx >= 0 && static_cast<std::size_t>(slotIdx) < doc.slots.size())
            {
                slotId = doc.slots[static_cast<std::size_t>(slotIdx)].id;
                slotBoneId = doc.slots[static_cast<std::size_t>(slotIdx)].boneId;
                for (std::size_t bi = 0; bi < doc.bones.size(); ++bi)
                {
                    if (doc.bones[bi].id == slotBoneId && bi < bindWorlds.size())
                    {
                        slotBoneWorld = bindWorlds[bi];
                        break;
                    }
                }
            }

            for (int ai = 0; ai < attCount && r.Ok(); ++ai)
            {
                const std::string placeholder = r.ReadStringRef();
                Attachment att;
                if (is42)
                {
                    const std::uint8_t flags = r.ReadByte();
                    const int type = flags & 0x7u;
                    att.name = (flags & 8u) ? r.ReadStringRef() : placeholder;
                    att.path = att.name;

                    if (type == 0) // Region
                    {
                        att.type = AttachmentType::Region;
                        if (flags & 16u) att.path = r.ReadStringRef();
                        if (flags & 32u) att.color = DecodeRgba32(r.ReadUInt());
                        if (flags & 64u) r.SkipSequence();
                        if (flags & 128u) att.rotationRadians = -r.ReadFloat() * kDegToRad;
                        att.position.x = r.ReadFloat() * sc;
                        att.position.y = -r.ReadFloat() * sc;
                        att.scale.x = r.ReadFloat();
                        att.scale.y = r.ReadFloat();
                        att.width = r.ReadFloat() * sc;
                        att.height = r.ReadFloat() * sc;
                        att.layerId = findLayerForPath(att.path, placeholder);
                    }
                    else if (type == 1) // BoundingBox
                    {
                        att.type = AttachmentType::BoundingBox;
                        const int vCount = r.ReadVarInt(true);
                        att.vertices = ReadSkelVertices(r, vCount, (flags & 16u) != 0, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        if (nonessential) (void)r.ReadInt();
                    }
                    else if (type == 2) // Mesh (Spine 4.2 order: hullLength, vCount, vertices, uvs, triangles[(2*v-2-hull)*3], [edges, w, h])
                    {
                        att.type = AttachmentType::Mesh;
                        if (flags & 16u) att.path = r.ReadStringRef();
                        if (flags & 32u) att.color = DecodeRgba32(r.ReadUInt());
                        if (flags & 64u) r.SkipSequence();
                        const int hullLength = r.ReadVarInt(true);
                        const int vCount = r.ReadVarInt(true);
                        att.hullVertexCount = static_cast<std::uint32_t>(std::max(0, hullLength));
                        att.vertices = ReadSkelVertices(r, vCount, (flags & 128u) != 0, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        for (int vi = 0; vi < vCount && r.Ok(); ++vi)
                        {
                            const float u = r.ReadFloat();
                            const float v = r.ReadFloat();
                            if (static_cast<std::size_t>(vi) < att.vertices.size())
                            {
                                att.vertices[static_cast<std::size_t>(vi)].uv = {u, v};
                            }
                        }
                        const int triCount = std::max(0, (vCount * 2 - 2 - hullLength) * 3);
                        att.triangleIndices.reserve(static_cast<std::size_t>(triCount));
                        for (int ti = 0; ti < triCount && r.Ok(); ++ti)
                        {
                            att.triangleIndices.push_back(static_cast<std::uint32_t>(r.ReadVarInt(true)));
                        }
                        if (nonessential)
                        {
                            const int edgeCount = r.ReadVarInt(true);
                            for (int ei = 0; ei < edgeCount; ++ei) (void)r.ReadVarInt(true);
                            (void)r.ReadFloat(); // width
                            (void)r.ReadFloat(); // height
                        }
                        att.layerId = findLayerForPath(att.path, placeholder);
                    }
                    else if (type == 3) // LinkedMesh
                    {
                        att.type = AttachmentType::LinkedMesh;
                        if (flags & 16u) att.path = r.ReadStringRef();
                        if (flags & 32u) att.color = DecodeRgba32(r.ReadUInt());
                        if (flags & 64u) r.SkipSequence();
                        att.inheritTimelines = (flags & 128u) != 0;
                        const int skinIdx = r.ReadVarInt(true);
                        att.parentSkinName = (skinIdx == 0) ? "default" : ("skin_" + std::to_string(skinIdx));
                        att.parentAttachmentName = r.ReadStringRef();
                        if (nonessential)
                        {
                            (void)r.ReadFloat(); // width
                            (void)r.ReadFloat(); // height
                        }
                        att.layerId = findLayerForPath(att.path, placeholder);
                    }
                    else if (type == 4) // Path
                    {
                        att.type = AttachmentType::Path;
                        att.pathClosed = (flags & 16u) != 0;
                        att.pathConstantSpeed = (flags & 32u) != 0;
                        const int vCount = r.ReadVarInt(true);
                        att.vertices = ReadSkelVertices(r, vCount, (flags & 64u) != 0, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        const int lenCount = vCount / 3;
                        for (int li = 0; li < lenCount && r.Ok(); ++li)
                        {
                            att.pathLengths.push_back(r.ReadFloat() * sc);
                        }
                        if (nonessential) (void)r.ReadInt();
                    }
                    else if (type == 5) // Point
                    {
                        att.type = AttachmentType::Point;
                        att.rotationRadians = -r.ReadFloat() * kDegToRad;
                        att.position.x = r.ReadFloat() * sc;
                        att.position.y = -r.ReadFloat() * sc;
                        if (nonessential) (void)r.ReadInt();
                    }
                    else if (type == 6) // Clipping
                    {
                        att.type = AttachmentType::Clipping;
                        const int endSlotIdx = r.ReadVarInt(true);
                        if (endSlotIdx >= 0 && static_cast<std::size_t>(endSlotIdx) < doc.slots.size())
                        {
                            att.clipEndSlotId = doc.slots[static_cast<std::size_t>(endSlotIdx)].id;
                        }
                        const int vCount = r.ReadVarInt(true);
                        att.vertices = ReadSkelVertices(r, vCount, (flags & 16u) != 0, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        if (nonessential) (void)r.ReadInt();
                    }
                }
                else
                {
                    // Spine 4.0 / 4.1 binary attachment format
                    std::string attName = r.ReadStringRef();
                    if (attName.empty()) attName = placeholder;
                    att.name = attName;
                    att.path = attName;
                    const int type = r.ReadByte();

                    if (type == 0) // Region
                    {
                        att.type = AttachmentType::Region;
                        const std::string p = r.ReadStringRef();
                        if (!p.empty()) att.path = p;
                        att.rotationRadians = -r.ReadFloat() * kDegToRad;
                        att.position.x = r.ReadFloat() * sc;
                        att.position.y = -r.ReadFloat() * sc;
                        att.scale.x = r.ReadFloat();
                        att.scale.y = r.ReadFloat();
                        att.width = r.ReadFloat() * sc;
                        att.height = r.ReadFloat() * sc;
                        att.color = DecodeRgba32(r.ReadUInt());
                        if (hasSequence && r.ReadBool()) r.SkipSequence();
                        att.layerId = findLayerForPath(att.path, placeholder);
                    }
                    else if (type == 1) // BoundingBox
                    {
                        att.type = AttachmentType::BoundingBox;
                        const int vCount = r.ReadVarInt(true);
                        const bool weighted = r.ReadBool();
                        att.vertices = ReadSkelVertices(r, vCount, weighted, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        if (nonessential) (void)r.ReadInt();
                    }
                    else if (type == 2) // Mesh (4.0/4.1 order: path, color, vCount, uvs, triCount, tris[short], weighted+verts, hull, [edges,w,h], [seq])
                    {
                        att.type = AttachmentType::Mesh;
                        const std::string p = r.ReadStringRef();
                        if (!p.empty()) att.path = p;
                        att.color = DecodeRgba32(r.ReadUInt());
                        const int vCount = r.ReadVarInt(true);
                        std::vector<Vec2> uvs(static_cast<std::size_t>(std::max(0, vCount)));
                        for (int vi = 0; vi < vCount && r.Ok(); ++vi)
                        {
                            uvs[static_cast<std::size_t>(vi)] = {r.ReadFloat(), r.ReadFloat()};
                        }
                        const int triCount = r.ReadVarInt(true);
                        att.triangleIndices.reserve(static_cast<std::size_t>(std::max(0, triCount)));
                        for (int ti = 0; ti < triCount && r.Ok(); ++ti)
                        {
                            att.triangleIndices.push_back(static_cast<std::uint32_t>(static_cast<std::uint16_t>(r.ReadShort())));
                        }
                        const bool weighted = r.ReadBool();
                        att.vertices = ReadSkelVertices(r, vCount, weighted, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        for (std::size_t vi = 0; vi < att.vertices.size() && vi < uvs.size(); ++vi)
                        {
                            att.vertices[vi].uv = uvs[vi];
                        }
                        att.hullVertexCount = static_cast<std::uint32_t>(std::max(0, r.ReadVarInt(true)));
                        if (hasSequence && r.ReadBool()) r.SkipSequence();
                        if (nonessential)
                        {
                            const int edgeCount = r.ReadVarInt(true);
                            for (int ei = 0; ei < edgeCount; ++ei) (void)r.ReadShort();
                            (void)r.ReadFloat(); // width
                            (void)r.ReadFloat(); // height
                        }
                        att.layerId = findLayerForPath(att.path, placeholder);
                    }
                    else if (type == 3) // LinkedMesh
                    {
                        att.type = AttachmentType::LinkedMesh;
                        const std::string p = r.ReadStringRef();
                        if (!p.empty()) att.path = p;
                        att.color = DecodeRgba32(r.ReadUInt());
                        att.parentSkinName = r.ReadStringRef();
                        if (att.parentSkinName.empty()) att.parentSkinName = "default";
                        att.parentAttachmentName = r.ReadStringRef();
                        att.inheritTimelines = r.ReadBool();
                        if (hasSequence && r.ReadBool()) r.SkipSequence();
                        if (nonessential)
                        {
                            (void)r.ReadFloat(); // width
                            (void)r.ReadFloat(); // height
                        }
                        att.layerId = findLayerForPath(att.path, placeholder);
                    }
                    else if (type == 4) // Path
                    {
                        att.type = AttachmentType::Path;
                        att.pathClosed = r.ReadBool();
                        att.pathConstantSpeed = r.ReadBool();
                        const int vCount = r.ReadVarInt(true);
                        const bool weighted = r.ReadBool();
                        att.vertices = ReadSkelVertices(r, vCount, weighted, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        const int lenCount = vCount / 3;
                        for (int li = 0; li < lenCount && r.Ok(); ++li)
                        {
                            att.pathLengths.push_back(r.ReadFloat() * sc);
                        }
                        if (nonessential) (void)r.ReadInt();
                    }
                    else if (type == 5) // Point
                    {
                        att.type = AttachmentType::Point;
                        att.rotationRadians = -r.ReadFloat() * kDegToRad;
                        att.position.x = r.ReadFloat() * sc;
                        att.position.y = -r.ReadFloat() * sc;
                        if (nonessential) (void)r.ReadInt();
                    }
                    else if (type == 6) // Clipping
                    {
                        att.type = AttachmentType::Clipping;
                        const int endSlotIdx = r.ReadVarInt(true);
                        if (endSlotIdx >= 0 && static_cast<std::size_t>(endSlotIdx) < doc.slots.size())
                        {
                            att.clipEndSlotId = doc.slots[static_cast<std::size_t>(endSlotIdx)].id;
                        }
                        const int vCount = r.ReadVarInt(true);
                        const bool weighted = r.ReadBool();
                        att.vertices = ReadSkelVertices(r, vCount, weighted, doc.bones, bindWorlds, slotBoneId, slotBoneWorld, sc);
                        if (nonessential) (void)r.ReadInt();
                    }
                }

                if (slotId != kNoSlot)
                {
                    skin.entries.push_back(SkinEntry{slotId, placeholder, std::move(att)});
                    ++res.report.attachmentCount;
                }
            }
        }
        return skin;
    };

    doc.skins.push_back(readSkin(true));
    const int namedSkinCount = r.ReadVarInt(true);
    for (int i = 0; i < namedSkinCount && r.Ok(); ++i)
    {
        doc.skins.push_back(readSkin(false));
    }
    res.report.skinCount = doc.skins.size();

    // 6) Events
    const int eventCount = r.ReadVarInt(true);
    for (int i = 0; i < eventCount && r.Ok(); ++i)
    {
        EventData ev;
        ev.name = is42 ? r.ReadString() : r.ReadStringRef();
        ev.intValue = r.ReadVarInt(false);
        ev.floatValue = r.ReadFloat();
        ev.stringValue = r.ReadString();
        ev.audioPath = r.ReadString();
        if (!ev.audioPath.empty())
        {
            ev.volume = r.ReadFloat();
            ev.balance = r.ReadFloat();
        }
        doc.events.push_back(std::move(ev));
    }

    // 7) Animations (best-effort; stops cleanly on any unsupported timeline without failing geometry import)
    const int animCount = r.ReadVarInt(true);
    for (int ai = 0; ai < animCount && r.Ok(); ++ai)
    {
        AnimationClip clip;
        clip.name = r.ReadString();
        (void)r.ReadVarInt(true); // numTimelines

        // Slot timelines
        const int slotTlCount = r.ReadVarInt(true);
        for (int si = 0; si < slotTlCount && r.Ok(); ++si)
        {
            const int slotIdx = r.ReadVarInt(true);
            const int tlCount = r.ReadVarInt(true);
            SlotAnimationTrack track;
            if (slotIdx >= 0 && static_cast<std::size_t>(slotIdx) < doc.slots.size())
            {
                track.slotId = doc.slots[static_cast<std::size_t>(slotIdx)].id;
            }
            for (int ti = 0; ti < tlCount && r.Ok(); ++ti)
            {
                const std::uint8_t tlType = r.ReadByte();
                const int frameCount = r.ReadVarInt(true);
                if (tlType == 0) // SLOT_ATTACHMENT
                {
                    for (int f = 0; f < frameCount && r.Ok(); ++f)
                    {
                        const double t = r.ReadFloat();
                        track.attachmentKeys.push_back({t, r.ReadStringRef()});
                        clip.durationSeconds = std::max(clip.durationSeconds, t);
                    }
                }
                else if (tlType == 1) // SLOT_RGBA
                {
                    (void)r.ReadVarInt(true); // bezierCount
                    for (int f = 0; f < frameCount && r.Ok(); ++f)
                    {
                        const double t = r.ReadFloat();
                        const float cr = r.ReadByte() / 255.0f;
                        const float cg = r.ReadByte() / 255.0f;
                        const float cb = r.ReadByte() / 255.0f;
                        const float ca = r.ReadByte() / 255.0f;
                        track.color.r.push_back({t, cr, {}});
                        track.color.g.push_back({t, cg, {}});
                        track.color.b.push_back({t, cb, {}});
                        track.color.a.push_back({t, ca, {}});
                        clip.durationSeconds = std::max(clip.durationSeconds, t);
                        if (f > 0)
                        {
                            const std::uint8_t ct = r.ReadByte();
                            if (ct == 2) SkipBezier(r, 4);
                        }
                    }
                }
                else if (tlType == 2) // SLOT_RGB
                {
                    (void)r.ReadVarInt(true);
                    for (int f = 0; f < frameCount && r.Ok(); ++f)
                    {
                        const double t = r.ReadFloat();
                        const float cr = r.ReadByte() / 255.0f;
                        const float cg = r.ReadByte() / 255.0f;
                        const float cb = r.ReadByte() / 255.0f;
                        track.color.r.push_back({t, cr, {}});
                        track.color.g.push_back({t, cg, {}});
                        track.color.b.push_back({t, cb, {}});
                        clip.durationSeconds = std::max(clip.durationSeconds, t);
                        if (f > 0)
                        {
                            const std::uint8_t ct = r.ReadByte();
                            if (ct == 2) SkipBezier(r, 3);
                        }
                    }
                }
                else if (tlType == 3) // SLOT_RGBA2
                {
                    (void)r.ReadVarInt(true);
                    for (int f = 0; f < frameCount && r.Ok(); ++f)
                    {
                        const double t = r.ReadFloat();
                        const float cr = r.ReadByte() / 255.0f;
                        const float cg = r.ReadByte() / 255.0f;
                        const float cb = r.ReadByte() / 255.0f;
                        const float ca = r.ReadByte() / 255.0f;
                        const float dr = r.ReadByte() / 255.0f;
                        const float dg = r.ReadByte() / 255.0f;
                        const float db = r.ReadByte() / 255.0f;
                        track.color.r.push_back({t, cr, {}});
                        track.color.g.push_back({t, cg, {}});
                        track.color.b.push_back({t, cb, {}});
                        track.color.a.push_back({t, ca, {}});
                        track.darkColor.r.push_back({t, dr, {}});
                        track.darkColor.g.push_back({t, dg, {}});
                        track.darkColor.b.push_back({t, db, {}});
                        clip.durationSeconds = std::max(clip.durationSeconds, t);
                        if (f > 0)
                        {
                            const std::uint8_t ct = r.ReadByte();
                            if (ct == 2) SkipBezier(r, 7);
                        }
                    }
                }
                else if (tlType == 4) // SLOT_RGB2
                {
                    (void)r.ReadVarInt(true);
                    for (int f = 0; f < frameCount && r.Ok(); ++f)
                    {
                        const double t = r.ReadFloat();
                        (void)r.ReadByte(); (void)r.ReadByte(); (void)r.ReadByte();
                        (void)r.ReadByte(); (void)r.ReadByte(); (void)r.ReadByte();
                        clip.durationSeconds = std::max(clip.durationSeconds, t);
                        if (f > 0)
                        {
                            const std::uint8_t ct = r.ReadByte();
                            if (ct == 2) SkipBezier(r, 6);
                        }
                    }
                }
                else if (tlType == 5) // SLOT_ALPHA
                {
                    (void)r.ReadVarInt(true);
                    for (int f = 0; f < frameCount && r.Ok(); ++f)
                    {
                        const double t = r.ReadFloat();
                        const float ca = r.ReadByte() / 255.0f;
                        track.color.a.push_back({t, ca, {}});
                        clip.durationSeconds = std::max(clip.durationSeconds, t);
                        if (f > 0)
                        {
                            const std::uint8_t ct = r.ReadByte();
                            if (ct == 2) SkipBezier(r, 1);
                        }
                    }
                }
            }
            if (track.slotId != kNoSlot)
            {
                clip.slotTracks.push_back(std::move(track));
            }
        }

        // Bone timelines
        const int boneTlCount = r.ReadVarInt(true);
        for (int bi = 0; bi < boneTlCount && r.Ok(); ++bi)
        {
            const int boneIdx = r.ReadVarInt(true);
            const int tlCount = r.ReadVarInt(true);
            if (boneIdx < 0 || static_cast<std::size_t>(boneIdx) >= doc.bones.size())
            {
                break;
            }
            const Bone& bone = doc.bones[static_cast<std::size_t>(boneIdx)];
            BoneAnimationTrack track;
            track.boneId = bone.id;
            for (int ti = 0; ti < tlCount && r.Ok(); ++ti)
            {
                const std::uint8_t tlType = r.ReadByte();
                if (tlType == 0) // BONE_ROTATE
                {
                    ReadCurve1(r, track.rotationRadians, 1.0, -kDegToRad, bone.bindTransform.rotationRadians);
                }
                else if (tlType == 1) // BONE_TRANSLATE
                {
                    ReadCurve2(r, track.translation.x, track.translation.y,
                               sc, bone.bindTransform.translation.x, -sc, bone.bindTransform.translation.y, false);
                }
                else if (tlType == 2) // BONE_TRANSLATEX
                {
                    ReadCurve1(r, track.translation.x, 1.0, sc, bone.bindTransform.translation.x);
                }
                else if (tlType == 3) // BONE_TRANSLATEY
                {
                    ReadCurve1(r, track.translation.y, 1.0, -sc, bone.bindTransform.translation.y);
                }
                else if (tlType == 4) // BONE_SCALE
                {
                    ReadCurve2(r, track.scale.x, track.scale.y,
                               1.0f, bone.bindTransform.scale.x, 1.0f, bone.bindTransform.scale.y, true);
                }
                else if (tlType == 5) // BONE_SCALEX
                {
                    ReadCurve1(r, track.scale.x, 1.0, bone.bindTransform.scale.x, 0.0f);
                }
                else if (tlType == 6) // BONE_SCALEY
                {
                    ReadCurve1(r, track.scale.y, 1.0, bone.bindTransform.scale.y, 0.0f);
                }
                else if (tlType == 7) // BONE_SHEAR
                {
                    ReadCurve2(r, track.shearRadians.x, track.shearRadians.y,
                               -kDegToRad, bone.bindTransform.shearRadians.x, -kDegToRad, bone.bindTransform.shearRadians.y, false);
                }
                else if (tlType == 8) // BONE_SHEARX
                {
                    ReadCurve1(r, track.shearRadians.x, 1.0, -kDegToRad, bone.bindTransform.shearRadians.x);
                }
                else if (tlType == 9) // BONE_SHEARY
                {
                    ReadCurve1(r, track.shearRadians.y, 1.0, -kDegToRad, bone.bindTransform.shearRadians.y);
                }
                else if (tlType == 10) // BONE_INHERIT (skip)
                {
                    const int fc = r.ReadVarInt(true);
                    for (int f = 0; f < fc; ++f) { (void)r.ReadFloat(); (void)r.ReadByte(); }
                }
            }
            for (const auto& kf : track.rotationRadians) clip.durationSeconds = std::max(clip.durationSeconds, kf.timeSeconds);
            for (const auto& kf : track.translation.x) clip.durationSeconds = std::max(clip.durationSeconds, kf.timeSeconds);
            for (const auto& kf : track.translation.y) clip.durationSeconds = std::max(clip.durationSeconds, kf.timeSeconds);
            for (const auto& kf : track.scale.x) clip.durationSeconds = std::max(clip.durationSeconds, kf.timeSeconds);
            for (const auto& kf : track.scale.y) clip.durationSeconds = std::max(clip.durationSeconds, kf.timeSeconds);
            clip.boneTracks.push_back(std::move(track));
        }

        // Skip IK / Transform / Path / Physics timelines cleanly if present
        const int ikTlCount = r.ReadVarInt(true);
        for (int i = 0; i < ikTlCount && r.Ok(); ++i)
        {
            (void)r.ReadVarInt(true); // index
            const int fc = r.ReadVarInt(true);
            (void)r.ReadVarInt(true); // bezierCount
            for (int f = 0; f < fc && r.Ok(); ++f)
            {
                if (is42)
                {
                    const std::uint8_t flags = r.ReadByte();
                    (void)r.ReadFloat(); // time
                    if ((flags & 3u) == 3u) (void)r.ReadFloat(); // mix (0/1/2 = constant, 3 = float)
                    if ((flags & 4u) != 0) (void)r.ReadFloat();  // softness
                    if ((flags & 128u) != 0) SkipBezier(r, 2);   // Spine 4.2 IK curve bit7 = BEZIER
                }
                else
                {
                    (void)r.ReadFloat(); // time
                    (void)r.ReadFloat(); // mix
                    (void)r.ReadFloat(); // softness
                    (void)r.ReadByte();  // bendDirection
                    (void)r.ReadBool();  // compress
                    (void)r.ReadBool();  // stretch
                    if (f + 1 < fc && r.ReadByte() == 2) SkipBezier(r, 2);
                }
            }
        }
        const int tcTlCount = r.ReadVarInt(true);
        for (int i = 0; i < tcTlCount && r.Ok(); ++i)
        {
            (void)r.ReadVarInt(true);
            const int fc = r.ReadVarInt(true);
            (void)r.ReadVarInt(true);
            for (int f = 0; f < fc && r.Ok(); ++f)
            {
                for (int k = 0; k < 7; ++k) (void)r.ReadFloat();
                if (f > 0 && r.ReadByte() == 2) SkipBezier(r, 6);
            }
        }
        const int pcTlCount = r.ReadVarInt(true);
        for (int i = 0; i < pcTlCount && r.Ok(); ++i)
        {
            (void)r.ReadVarInt(true);
            const int cnt = r.ReadVarInt(true);
            for (int j = 0; j < cnt && r.Ok(); ++j)
            {
                const std::uint8_t type = r.ReadByte();
                const int fc = r.ReadVarInt(true);
                (void)r.ReadVarInt(true);
                const int vals = (type == 2) ? 3 : 1;
                for (int f = 0; f < fc && r.Ok(); ++f)
                {
                    (void)r.ReadFloat();
                    for (int k = 0; k < vals; ++k) (void)r.ReadFloat();
                    if (f > 0 && r.ReadByte() == 2) SkipBezier(r, vals);
                }
            }
        }
        if (is42)
        {
            const int physTlCount = r.ReadVarInt(true);
            for (int i = 0; i < physTlCount && r.Ok(); ++i)
            {
                (void)r.ReadVarInt(true);
                const int cnt = r.ReadVarInt(true);
                for (int j = 0; j < cnt && r.Ok(); ++j)
                {
                    const std::uint8_t type = r.ReadByte();
                    const int fc = r.ReadVarInt(true);
                    if (type == 7) // PHYSICS_RESET
                    {
                        for (int f = 0; f < fc; ++f) (void)r.ReadFloat();
                    }
                    else
                    {
                        (void)r.ReadVarInt(true);
                        for (int f = 0; f < fc && r.Ok(); ++f)
                        {
                            (void)r.ReadFloat(); (void)r.ReadFloat();
                            if (f > 0 && r.ReadByte() == 2) SkipBezier(r, 1);
                        }
                    }
                }
            }
        }

        // Attachment Deform timelines
        const int attTlCount = r.ReadVarInt(true);
        for (int i = 0; i < attTlCount && r.Ok(); ++i)
        {
            const int skinIdx = r.ReadVarInt(true);
            const std::string skName =
                (skinIdx >= 0 && static_cast<std::size_t>(skinIdx) < doc.skins.size())
                    ? doc.skins[static_cast<std::size_t>(skinIdx)].name
                    : "default";
            const int sCount = r.ReadVarInt(true);
            for (int si = 0; si < sCount && r.Ok(); ++si)
            {
                const int slotIdx = r.ReadVarInt(true);
                const int aCount = r.ReadVarInt(true);
                for (int j = 0; j < aCount && r.Ok(); ++j)
                {
                    const std::string attName = r.ReadStringRef();
                    const std::uint8_t tlType = r.ReadByte();
                    const int fc = r.ReadVarInt(true);
                    if (tlType == 0) // ATTACHMENT_DEFORM
                    {
                        (void)r.ReadVarInt(true); // bezierCount
                        DeformAnimationTrack dt;
                        dt.skinName = skName;
                        if (slotIdx >= 0 && static_cast<std::size_t>(slotIdx) < doc.slots.size())
                        {
                            dt.slotId = doc.slots[static_cast<std::size_t>(slotIdx)].id;
                        }
                        dt.attachmentName = attName;
                        for (int f = 0; f < fc && r.Ok(); ++f)
                        {
                            DeformKeyframe dkf;
                            dkf.timeSeconds = r.ReadFloat();
                            clip.durationSeconds = std::max(clip.durationSeconds, dkf.timeSeconds);
                            if (is42 && f > 0)
                            {
                                const std::uint8_t ct = r.ReadByte();
                                if (ct == 1 && !dt.keys.empty()) dt.keys.back().outgoing.interpolation = AnimationInterpolation::Hold;
                                else if (ct == 2) SkipBezier(r, 1);
                            }
                            const int end = r.ReadVarInt(true);
                            if (end != 0)
                            {
                                const int start = r.ReadVarInt(true);
                                std::vector<float> rawFloats(static_cast<std::size_t>(std::max(0, end)));
                                for (int k = 0; k < end && r.Ok(); ++k)
                                {
                                    rawFloats[static_cast<std::size_t>(k)] = r.ReadFloat();
                                }
                                const std::size_t startV = static_cast<std::size_t>(std::max(0, start)) / 2u;
                                const std::size_t countV = rawFloats.size() / 2u;
                                dkf.offsets.resize(startV + countV, Vec2{0.0f, 0.0f});
                                for (std::size_t v = 0; v < countV; ++v)
                                {
                                    dkf.offsets[startV + v] = {rawFloats[v * 2 + 0] * sc, -rawFloats[v * 2 + 1] * sc};
                                }
                            }
                            if (!is42 && f + 1 < fc)
                            {
                                const std::uint8_t ct = r.ReadByte();
                                if (ct == 1) dkf.outgoing.interpolation = AnimationInterpolation::Hold;
                                else if (ct == 2) SkipBezier(r, 1);
                            }
                            dt.keys.push_back(std::move(dkf));
                        }
                        if (dt.slotId != kNoSlot && !dt.keys.empty())
                        {
                            clip.deformTracks.push_back(std::move(dt));
                        }
                    }
                    else // ATTACHMENT_SEQUENCE (skip)
                    {
                        for (int f = 0; f < fc; ++f)
                        {
                            (void)r.ReadFloat();
                            (void)r.ReadInt();
                            (void)r.ReadFloat();
                        }
                    }
                }
            }
        }

        // DrawOrder timeline
        const int doCount = r.ReadVarInt(true);
        for (int i = 0; i < doCount && r.Ok(); ++i)
        {
            DrawOrderKeyframe dk;
            dk.timeSeconds = r.ReadFloat();
            clip.durationSeconds = std::max(clip.durationSeconds, dk.timeSeconds);
            const int offCount = r.ReadVarInt(true);
            for (int k = 0; k < offCount && r.Ok(); ++k)
            {
                const int sIdx = r.ReadVarInt(true);
                const int off = r.ReadVarInt(true);
                if (sIdx >= 0 && static_cast<std::size_t>(sIdx) < doc.slots.size())
                {
                    dk.offsets.push_back({doc.slots[static_cast<std::size_t>(sIdx)].id, off});
                }
            }
            clip.drawOrderKeys.push_back(std::move(dk));
        }

        // Event timeline
        const int evCount = r.ReadVarInt(true);
        for (int i = 0; i < evCount && r.Ok(); ++i)
        {
            EventKeyframe ek;
            ek.timeSeconds = r.ReadFloat();
            clip.durationSeconds = std::max(clip.durationSeconds, ek.timeSeconds);
            const int evIdx = r.ReadVarInt(true);
            const bool hasAudio = (evIdx >= 0 && static_cast<std::size_t>(evIdx) < doc.events.size() &&
                                   !doc.events[static_cast<std::size_t>(evIdx)].audioPath.empty());
            if (evIdx >= 0 && static_cast<std::size_t>(evIdx) < doc.events.size())
            {
                ek.eventName = doc.events[static_cast<std::size_t>(evIdx)].name;
            }
            ek.intValue = r.ReadVarInt(false);
            ek.floatValue = r.ReadFloat();
            ek.stringValue = r.ReadString();
            if (hasAudio)
            {
                ek.volume = r.ReadFloat();
                ek.balance = r.ReadFloat();
            }
            clip.eventKeys.push_back(std::move(ek));
        }

        doc.animations.push_back(std::move(clip));
    }
    if (!r.Ok())
    {
        res.report.warnings.push_back("skel reader error at byte " + std::to_string(r.Pos()) +
                                      " after " + std::to_string(doc.animations.size()) + " anims");
    }

    res.report.animationCount = doc.animations.size();
    res.report.textureCount = doc.layers.size();
    res.document = std::move(doc);
    return res;
}
} // namespace

SpineImportResult ImportSpineBinaryBytes(
    std::span<const std::byte> bytes,
    const SpineImportOptions& options)
{
    return ImportSpineBinaryImpl(bytes, options, {}, {});
}

SpineImportResult ImportSpineBinaryFile(
    const std::filesystem::path& skelPath,
    const SpineImportOptions& options)
{
    SpineImportResult res;
    std::ifstream in(skelPath, std::ios::binary | std::ios::ate);
    if (!in.is_open())
    {
        res.errorMessage = "无法打开 Spine .skel 文件: " + skelPath.string();
        return res;
    }
    const std::streamsize size = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<std::byte> buf(static_cast<std::size_t>(std::max<std::streamsize>(0, size)));
    if (!buf.empty() && !in.read(reinterpret_cast<char*>(buf.data()), size))
    {
        res.errorMessage = "读取 Spine .skel 文件失败";
        return res;
    }

    std::unordered_map<std::string, LayerId> regionLayerMap;
    std::vector<ImageLayer> layers;
    std::vector<std::string> atlasWarnings;

    const std::filesystem::path atlasPath =
        options.atlasPath.empty() ? DiscoverAtlasForSkel(skelPath) : options.atlasPath;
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
                if (reg.pageIndex >= pageImages.size() || !pageImages[reg.pageIndex].has_value()) continue;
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

    res = ImportSpineBinaryImpl(buf, options, regionLayerMap, std::move(layers));
    res.report.warnings.insert(res.report.warnings.begin(), atlasWarnings.begin(), atlasWarnings.end());
    return res;
}

std::optional<std::vector<std::byte>> ExportSpineBinaryBytes(
    const RigDocument& doc,
    std::string& errorMessage,
    float originX,
    float originY)
{
    (void)errorMessage;
    SkelWriter w;

    // Pre-register all strings referenced via ReadStringRef
    for (const Slot& s : doc.slots) w.RegisterString(s.attachmentName);
    for (const Skin& sk : doc.skins)
    {
        for (const SkinEntry& e : sk.entries)
        {
            w.RegisterString(e.attachmentName);
            w.RegisterString(e.attachment.name);
            w.RegisterString(e.attachment.path);
            w.RegisterString(e.attachment.parentAttachmentName);
        }
    }
    for (const AnimationClip& clip : doc.animations)
    {
        for (const SlotAnimationTrack& t : clip.slotTracks)
        {
            for (const auto& kf : t.attachmentKeys) w.RegisterString(kf.attachmentName);
        }
    }

    // 1) Header (Spine 4.2.0)
    w.WriteInt(0); // hash low
    w.WriteInt(0); // hash high
    w.WriteString("4.2.0");
    w.WriteFloat(0.0f); // x
    w.WriteFloat(0.0f); // y
    w.WriteFloat(0.0f); // width
    w.WriteFloat(0.0f); // height
    w.WriteFloat(100.0f); // referenceScale
    w.WriteBool(false); // nonessential = false
    w.WriteStringTable();

    std::unordered_map<BoneId, int> boneIndexById;
    for (std::size_t i = 0; i < doc.bones.size(); ++i) boneIndexById[doc.bones[i].id] = static_cast<int>(i);
    std::unordered_map<SlotId, int> slotIndexById;
    for (std::size_t i = 0; i < doc.slots.size(); ++i) slotIndexById[doc.slots[i].id] = static_cast<int>(i);

    // 2) Bones
    w.WriteVarInt(static_cast<std::int32_t>(doc.bones.size()), true);
    for (std::size_t i = 0; i < doc.bones.size(); ++i)
    {
        const Bone& b = doc.bones[i];
        w.WriteString(b.name);
        if (i > 0)
        {
            auto pIt = boneIndexById.find(b.parentId);
            w.WriteVarInt(pIt != boneIndexById.end() ? pIt->second : 0, true);
        }
        w.WriteFloat(-b.bindTransform.rotationRadians * kRadToDeg);
        if (b.parentId == kNoBone)
        {
            w.WriteFloat(b.bindTransform.translation.x - originX);
            w.WriteFloat(originY - b.bindTransform.translation.y);
        }
        else
        {
            w.WriteFloat(b.bindTransform.translation.x);
            w.WriteFloat(-b.bindTransform.translation.y);
        }
        w.WriteFloat(b.bindTransform.scale.x);
        w.WriteFloat(b.bindTransform.scale.y);
        w.WriteFloat(-b.bindTransform.shearRadians.x * kRadToDeg);
        w.WriteFloat(-b.bindTransform.shearRadians.y * kRadToDeg);
        w.WriteFloat(b.length);
        w.WriteVarInt(static_cast<std::int32_t>(b.transformMode), true);
        w.WriteBool(false); // skinRequired
    }

    // 3) Slots
    w.WriteVarInt(static_cast<std::int32_t>(doc.slots.size()), true);
    for (const Slot& s : doc.slots)
    {
        w.WriteString(s.name);
        auto bIt = boneIndexById.find(s.boneId);
        w.WriteVarInt(bIt != boneIndexById.end() ? bIt->second : 0, true);
        w.WriteUInt(EncodeRgba32(s.color));
        w.WriteUInt(s.hasDarkColor ? EncodeRgb24(s.darkColor) : 0xFFFFFFFFu);
        w.WriteStringRef(s.attachmentName);
        w.WriteVarInt(static_cast<std::int32_t>(s.blendMode), true);
    }

    // 4) Constraints (IK, Transform, Path, Physics = 0 for clean minimal export)
    w.WriteVarInt(0, true); // IK
    w.WriteVarInt(0, true); // Transform
    w.WriteVarInt(0, true); // Path
    w.WriteVarInt(0, true); // Physics

    // 5) Skins
    auto writeSkinEntries = [&](const Skin* skin) {
        if (skin == nullptr || skin->entries.empty())
        {
            w.WriteVarInt(0, true);
            return;
        }
        std::unordered_map<int, std::vector<const SkinEntry*>> bySlot;
        for (const SkinEntry& e : skin->entries)
        {
            auto sIt = slotIndexById.find(e.slotId);
            if (sIt != slotIndexById.end())
            {
                bySlot[sIt->second].push_back(&e);
            }
        }
        w.WriteVarInt(static_cast<std::int32_t>(bySlot.size()), true);
        for (const auto& [slotIdx, entries] : bySlot)
        {
            w.WriteVarInt(slotIdx, true);
            w.WriteVarInt(static_cast<std::int32_t>(entries.size()), true);
            for (const SkinEntry* e : entries)
            {
                w.WriteStringRef(e->attachmentName);
                const Attachment& a = e->attachment;
                if (a.type == AttachmentType::Region)
                {
                    std::uint8_t flags = 0; // type=0 (Region)
                    if (!a.name.empty() && a.name != e->attachmentName) flags |= 8u;
                    if (!a.path.empty() && a.path != a.name) flags |= 16u;
                    if (a.color != ColorRgba{1.0f, 1.0f, 1.0f, 1.0f}) flags |= 32u;
                    if (a.rotationRadians != 0.0f) flags |= 128u;
                    w.WriteByte(flags);
                    if (flags & 8u) w.WriteStringRef(a.name);
                    if (flags & 16u) w.WriteStringRef(a.path);
                    if (flags & 32u) w.WriteUInt(EncodeRgba32(a.color));
                    if (flags & 128u) w.WriteFloat(-a.rotationRadians * kRadToDeg);
                    w.WriteFloat(a.position.x);
                    w.WriteFloat(-a.position.y);
                    w.WriteFloat(a.scale.x);
                    w.WriteFloat(a.scale.y);
                    w.WriteFloat(a.width);
                    w.WriteFloat(a.height);
                }
                else
                {
                    // Point fallback for non-region minimal export
                    w.WriteByte(5u); // Point
                    w.WriteFloat(-a.rotationRadians * kRadToDeg);
                    w.WriteFloat(a.position.x);
                    w.WriteFloat(-a.position.y);
                }
            }
        }
    };

    const Skin* defaultSkin = nullptr;
    std::vector<const Skin*> namedSkins;
    for (const Skin& sk : doc.skins)
    {
        if (sk.name == "default") defaultSkin = &sk;
        else namedSkins.push_back(&sk);
    }
    writeSkinEntries(defaultSkin);
    w.WriteVarInt(static_cast<std::int32_t>(namedSkins.size()), true);
    for (const Skin* sk : namedSkins)
    {
        w.WriteString(sk->name);
        w.WriteVarInt(0, true); // bones
        w.WriteVarInt(0, true); // ik
        w.WriteVarInt(0, true); // transform
        w.WriteVarInt(0, true); // path
        w.WriteVarInt(0, true); // physics
        writeSkinEntries(sk);
    }

    // 6) Events
    w.WriteVarInt(static_cast<std::int32_t>(doc.events.size()), true);
    for (const EventData& ev : doc.events)
    {
        w.WriteString(ev.name);
        w.WriteVarInt(ev.intValue, false);
        w.WriteFloat(ev.floatValue);
        w.WriteString(ev.stringValue);
        w.WriteString(ev.audioPath);
        if (!ev.audioPath.empty())
        {
            w.WriteFloat(ev.volume);
            w.WriteFloat(ev.balance);
        }
    }

    // 7) Animations (minimal empty-timeline export; full timelines supported via Spine 4.2 JSON)
    w.WriteVarInt(static_cast<std::int32_t>(doc.animations.size()), true);
    for (const AnimationClip& clip : doc.animations)
    {
        w.WriteString(clip.name.empty() ? "animation" : clip.name);
        w.WriteVarInt(0, true); // numTimelines
        w.WriteVarInt(0, true); // slots
        w.WriteVarInt(0, true); // bones
        w.WriteVarInt(0, true); // ik
        w.WriteVarInt(0, true); // transform
        w.WriteVarInt(0, true); // path
        w.WriteVarInt(0, true); // physics
        w.WriteVarInt(0, true); // attachments
        w.WriteVarInt(0, true); // drawOrder
        w.WriteVarInt(0, true); // events
    }

    return w.TakeBytes();
}

bool ExportSpineBinaryFile(
    const RigDocument& doc,
    const std::filesystem::path& outSkelPath,
    std::string& errorMessage,
    float originX,
    float originY)
{
    const auto bytes = ExportSpineBinaryBytes(doc, errorMessage, originX, originY);
    if (!bytes.has_value())
    {
        return false;
    }
    std::ofstream out(outSkelPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open())
    {
        errorMessage = "无法写入 Spine .skel 文件: " + outSkelPath.string();
        return false;
    }
    if (!bytes->empty())
    {
        out.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    }
    return out.good();
}
} // namespace aerig
