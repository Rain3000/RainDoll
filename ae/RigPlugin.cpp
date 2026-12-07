// Rig 效果插件入口。
//
// 当前进度：T0.2
//   - 效果面板增加「打开编辑器」按钮（按钮点击的处理留到 T0.3）；
//   - 增加一个隐藏的版本号参数（关闭编辑器时 +1，让 AE 重渲染，T0.4 用）；
//   - 数据存进 Sequence Data（随 AE 工程保存），目前只含一个默认颜色；
//   - 渲染时把纯色层填成文档里的颜色（验收：加效果后纯色层显示默认颜色）。
//
// 后续任务卡会继续扩展：
//   T0.3 按钮打开模态 ImGui 编辑器窗口（颜色选择器）
//   T0.4 点「应用并关闭」写回颜色、版本号 +1、请求 AE 重渲染
//   T0.5 验证保存/读取/复制图层
//   T0.6 改成 D3D11 离屏渲染 + 多帧渲染

#include "RigPlugin.h"

#include "AEFX_SuiteHandlerTemplate.h"

#include "CrashDialog.h"
#include "CrashReporter.h"
#include "DocumentSerialization.h"
#include "EditorApp.h"
#include "FrameCache.h"
#include "OffscreenRenderer.h"
#include "RigDocument.h"
#include "RigPrecompImport.h"
#include "RigSequenceData.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// 编译期检查：PiPL 里的版本号必须和代码里的 my_version 一致，
// 否则 AE 应用效果时会弹「效果版本不匹配」对话框（见 ae/RigVersion.h）。
static_assert(RIG_PIPL_VERSION_NUMBER == PF_VERSION(RIG_MAJOR_VERSION,
                                                    RIG_MINOR_VERSION,
                                                    RIG_BUG_VERSION,
                                                    RIG_STAGE_VERSION,
                                                    RIG_BUILD_VERSION),
              "RIG_PIPL_VERSION_NUMBER 与 RIG_*_VERSION 不一致，请更新 ae/RigVersion.h");

inline constexpr PF_OutFlags kGlobalOutFlags =
    PF_OutFlag_DEEP_COLOR_AWARE | PF_OutFlag_SEQUENCE_DATA_NEEDS_FLATTENING | PF_OutFlag_NON_PARAM_VARY;
inline constexpr PF_OutFlags2 kGlobalOutFlags2 =
    PF_OutFlag2_STRINGS_ARE_UTF8 | PF_OutFlag2_SUPPORTS_THREADED_RENDERING |
    PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA | PF_OutFlag2_FLOAT_COLOR_AWARE |
    PF_OutFlag2_SUPPORTS_SMART_RENDER;

static_assert(static_cast<std::uint32_t>(kGlobalOutFlags) == 0x02000014u,
              "kGlobalOutFlags 与 ae/RigPiPL.r 不一致");
static_assert(static_cast<std::uint32_t>(kGlobalOutFlags2) == 0x48801400u,
              "kGlobalOutFlags2 与 ae/RigPiPL.r 不一致");

namespace
{
using aerig::ae::RigSequenceDataV1;
using aerig::ae::kSequenceDataVersion;

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

float Clamp01(float value)
{
    if (value < 0.0f)
    {
        return 0.0f;
    }
    if (value > 1.0f)
    {
        return 1.0f;
    }
    return value;
}

A_u_char ToChannel8(float value)
{
    // 四舍五入到 0..255
    const float scaled = Clamp01(value) * static_cast<float>(PF_MAX_CHAN8) + 0.5f;
    return static_cast<A_u_char>(scaled);
}

A_u_short ToChannel16(float value)
{
    // 四舍五入到 0..32768
    const float scaled = Clamp01(value) * static_cast<float>(PF_MAX_CHAN16) + 0.5f;
    return static_cast<A_u_short>(scaled);
}

// ---------------------------------------------------------------------------
// 文档数据（遵循 AE SDK 官方 PathMaster 变长 + MFR 扁平化模式）：
//   - 运行期内存句柄（Unflat）：固定大小结构体 RigUnflatSequenceData，持有堆上 RigDocument*；
//     在 PF_Cmd_USER_CHANGED_PARAM 里直接原地更新 *document，绝不移动/resize 句柄，
//     AE 的 UI 线程与 MFR 渲染线程通过 PF_Cmd_GET_FLATTENED_SEQUENCE_DATA / SEQUENCE_RESETUP 同步。
//   - 磁盘保存/传输句柄（Flat）：变长 ARIG v2 字节流（兼容旧版 24 字节 v0/v1 与 ARIG v1）。
// ---------------------------------------------------------------------------

constexpr std::uint32_t kUnflatMagic = 0x55524947u; // "GIRU"（与 "ARIG" 及旧版 0/1 互不冲突）

struct SharedRigDocHolder
{
    std::shared_ptr<const aerig::RigDocument> document;
    std::shared_ptr<const std::vector<std::byte>> flatBytes;
    std::uint64_t documentHash = 0;
    std::uint64_t fastFingerprint = 0;
};

struct RigUnflatSequenceData
{
    std::uint32_t magic = kUnflatMagic;
    std::uint32_t reserved = 0;
    SharedRigDocHolder* holder = nullptr;
    std::uint64_t documentHash = 0;
};

bool IsUnflatSequenceData(const void* raw, std::size_t size)
{
    if (raw == nullptr || size != sizeof(RigUnflatSequenceData))
    {
        return false;
    }
    std::uint32_t magic = 0;
    std::memcpy(&magic, raw, sizeof(magic));
    return magic == kUnflatMagic;
}

std::uint64_t HashFullBytesFnv1a(std::span<const std::byte> bytes) noexcept
{
    std::uint64_t hash = 14695981039346656037ull;
    for (std::byte b : bytes)
    {
        hash ^= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(b));
        hash *= 1099511628211ull;
    }
    return hash == 0 ? 1ull : hash;
}

// 极速抽样指纹（最多读取 32 KB，< 0.01 ms），用于 MFR 克隆 SequenceResetup 快速命中同一份扁平字节流。
std::uint64_t ComputeFastFingerprint(std::span<const std::byte> bytes) noexcept
{
    std::uint64_t h = 14695981039346656037ull ^ static_cast<std::uint64_t>(bytes.size());
    h *= 1099511628211ull;
    if (bytes.empty())
    {
        return h == 0 ? 1ull : h;
    }
    auto mixSlice = [&](std::size_t offset, std::size_t len) {
        const std::size_t end = std::min(bytes.size(), offset + len);
        for (std::size_t i = offset; i < end; ++i)
        {
            h ^= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(bytes[i]));
            h *= 1099511628211ull;
        }
    };
    if (bytes.size() <= 32768u)
    {
        mixSlice(0, bytes.size());
    }
    else
    {
        mixSlice(0, 8192u);
        mixSlice(bytes.size() / 3u, 8192u);
        mixSlice((bytes.size() * 2u) / 3u, 8192u);
        mixSlice(bytes.size() - 8192u, 8192u);
    }
    return h == 0 ? 1ull : h;
}

struct SharedDocRegistryState
{
    std::mutex mutex;
    std::list<SharedRigDocHolder> lru;
    static constexpr std::size_t kMaxEntries = 4;
};

SharedDocRegistryState& GetSharedDocRegistry()
{
    static SharedDocRegistryState reg;
    return reg;
}

SharedRigDocHolder BuildAndRegisterHolder(aerig::RigDocument document)
{
    SharedRigDocHolder holder;
    if (auto serialized = aerig::SerializeDocument(document); serialized.has_value() && !serialized->empty())
    {
        holder.documentHash = HashFullBytesFnv1a(*serialized);
        holder.fastFingerprint = ComputeFastFingerprint(*serialized);
        holder.flatBytes = std::make_shared<const std::vector<std::byte>>(std::move(*serialized));
    }
    holder.document = std::make_shared<const aerig::RigDocument>(std::move(document));
    if (holder.documentHash != 0 && holder.flatBytes != nullptr)
    {
        auto& reg = GetSharedDocRegistry();
        std::lock_guard<std::mutex> lock(reg.mutex);
        for (auto it = reg.lru.begin(); it != reg.lru.end(); ++it)
        {
            if (it->documentHash == holder.documentHash &&
                it->flatBytes != nullptr &&
                it->flatBytes->size() == holder.flatBytes->size())
            {
                if (it != reg.lru.begin())
                {
                    reg.lru.splice(reg.lru.begin(), reg.lru, it);
                }
                return *it;
            }
        }
        reg.lru.push_front(holder);
        while (reg.lru.size() > SharedDocRegistryState::kMaxEntries)
        {
            reg.lru.pop_back();
        }
    }
    return holder;
}

std::optional<SharedRigDocHolder> ResolveHolderFromFlatBytes(std::span<const std::byte> bytes)
{
    if (bytes.empty())
    {
        return BuildAndRegisterHolder(aerig::RigDocument{});
    }
    const std::uint64_t fp = ComputeFastFingerprint(bytes);
    {
        auto& reg = GetSharedDocRegistry();
        std::lock_guard<std::mutex> lock(reg.mutex);
        for (auto it = reg.lru.begin(); it != reg.lru.end(); ++it)
        {
            if (it->flatBytes != nullptr &&
                it->flatBytes->size() == bytes.size() &&
                it->fastFingerprint == fp)
            {
                // Spot-check head/mid/tail to rule out hash collision without memcmp'ing 100+ MB.
                const auto& cached = *it->flatBytes;
                const std::size_t chk = std::min<std::size_t>(256u, bytes.size());
                const std::size_t mid = bytes.size() / 2u;
                const std::size_t midChk = std::min<std::size_t>(256u, bytes.size() - mid);
                if (std::memcmp(cached.data(), bytes.data(), chk) == 0 &&
                    std::memcmp(cached.data() + mid, bytes.data() + mid, midChk) == 0 &&
                    std::memcmp(cached.data() + bytes.size() - chk, bytes.data() + bytes.size() - chk, chk) == 0)
                {
                    if (it != reg.lru.begin())
                    {
                        reg.lru.splice(reg.lru.begin(), reg.lru, it);
                    }
                    return *it;
                }
            }
        }
    }
    const aerig::DocumentReadResult decoded = aerig::DeserializeDocument(bytes);
    if (!decoded.document.has_value())
    {
        return BuildAndRegisterHolder(aerig::RigDocument{});
    }
    return BuildAndRegisterHolder(std::move(*decoded.document));
}

PF_Handle AllocateUnflatHandleFromHolder(PF_InData* in_data, SharedRigDocHolder holder)
{
    PF_Handle handle = PF_NEW_HANDLE(sizeof(RigUnflatSequenceData));
    if (handle == nullptr)
    {
        return nullptr;
    }
    auto* seq = static_cast<RigUnflatSequenceData*>(PF_LOCK_HANDLE(handle));
    if (seq == nullptr)
    {
        PF_DISPOSE_HANDLE(handle);
        return nullptr;
    }
    seq->magic = kUnflatMagic;
    seq->reserved = 0;
    seq->documentHash = holder.documentHash;
    seq->holder = new SharedRigDocHolder(std::move(holder));
    PF_UNLOCK_HANDLE(handle);
    return handle;
}

PF_Handle AllocateUnflatHandle(PF_InData* in_data, aerig::RigDocument document)
{
    return AllocateUnflatHandleFromHolder(in_data, BuildAndRegisterHolder(std::move(document)));
}

aerig::RigDocument DecodeHandleToDocument(PF_InData* in_data, PF_Handle handle)
{
    if (handle == nullptr)
    {
        return {};
    }

    const A_u_longlong handleSize = PF_GET_HANDLE_SIZE(handle);
    if (handleSize == 0)
    {
        return {};
    }

    const void* raw = PF_LOCK_HANDLE(handle);
    if (raw == nullptr)
    {
        return {};
    }

    const std::size_t size = static_cast<std::size_t>(handleSize);
    if (IsUnflatSequenceData(raw, size))
    {
        const auto* seq = static_cast<const RigUnflatSequenceData*>(raw);
        aerig::RigDocument copy =
            (seq->holder != nullptr && seq->holder->document != nullptr) ? *seq->holder->document : aerig::RigDocument{};
        PF_UNLOCK_HANDLE(handle);
        return copy;
    }

    const std::span<const std::byte> bytes(static_cast<const std::byte*>(raw), size);
    auto holderOpt = ResolveHolderFromFlatBytes(bytes);
    PF_UNLOCK_HANDLE(handle);
    return (holderOpt.has_value() && holderOpt->document != nullptr) ? *holderOpt->document : aerig::RigDocument{};
}

// 在 UI 线程原地写回编辑后的文档（不改变 PF_Handle 地址，符合 AE USER_CHANGED_PARAM 约束）。
bool StoreDocumentInPlace(PF_InData* in_data, PF_Handle handle, aerig::RigDocument updatedDoc)
{
    if (handle == nullptr)
    {
        return false;
    }
    SharedRigDocHolder newHolder = BuildAndRegisterHolder(std::move(updatedDoc));
    if (newHolder.documentHash == 0 || newHolder.document == nullptr)
    {
        return false;
    }

    const A_u_longlong handleSize = PF_GET_HANDLE_SIZE(handle);
    void* raw = PF_LOCK_HANDLE(handle);
    if (raw == nullptr)
    {
        return false;
    }

    bool ok = false;
    if (IsUnflatSequenceData(raw, static_cast<std::size_t>(handleSize)))
    {
        auto* seq = static_cast<RigUnflatSequenceData*>(raw);
        seq->documentHash = newHolder.documentHash;
        if (seq->holder == nullptr)
        {
            seq->holder = new SharedRigDocHolder(std::move(newHolder));
        }
        else
        {
            *seq->holder = std::move(newHolder);
        }
        ok = true;
    }
    PF_UNLOCK_HANDLE(handle);
    return ok;
}

PF_Handle CreateFlattenedHandleFromBytes(PF_InData* in_data, std::span<const std::byte> bytes)
{
    if (bytes.empty())
    {
        return nullptr;
    }
    PF_Handle flatHandle = PF_NEW_HANDLE(static_cast<A_u_longlong>(bytes.size()));
    if (flatHandle == nullptr)
    {
        return nullptr;
    }
    void* raw = PF_LOCK_HANDLE(flatHandle);
    if (raw == nullptr)
    {
        PF_DISPOSE_HANDLE(flatHandle);
        return nullptr;
    }
    std::memcpy(raw, bytes.data(), bytes.size());
    PF_UNLOCK_HANDLE(flatHandle);
    return flatHandle;
}

PF_Handle CreateFlattenedHandleFromDocument(PF_InData* in_data, const aerig::RigDocument& doc)
{
    const auto serialized = aerig::SerializeDocument(doc);
    if (!serialized.has_value() || serialized->empty())
    {
        return nullptr;
    }
    return CreateFlattenedHandleFromBytes(in_data, *serialized);
}

// 取“命令处理”（UI 线程）时可用的文档句柄。
PF_Handle GetDocumentHandleForCommand(PF_InData* in_data, PF_OutData* out_data)
{
    if (in_data->sequence_data != nullptr)
    {
        return in_data->sequence_data;
    }
    return out_data->sequence_data;
}

// 取“渲染时”可用的文档句柄。
// 开启多帧渲染（MFR）后，in_data->sequence_data 在渲染时是 NULL，
// 必须通过 PF_EffectSequenceDataSuite 读取只读的 sequence data（见 AE_Effect.h 的说明）。
PF_Handle GetDocumentHandleForRender(PF_InData* in_data, PF_OutData* out_data)
{
    if (in_data->sequence_data != nullptr)
    {
        return in_data->sequence_data;
    }

    AEFX_SuiteScoper<PF_EffectSequenceDataSuite1, true> sequenceDataSuite(
        in_data, kPFEffectSequenceDataSuite, kPFEffectSequenceDataSuiteVersion1, out_data);
    if (sequenceDataSuite.get() == nullptr)
    {
        return nullptr;
    }

    PF_ConstHandle constHandle = nullptr;
    const PF_Err suiteErr = sequenceDataSuite->PF_GetConstSequenceData(in_data->effect_ref, &constHandle);
    if (suiteErr != PF_Err_NONE || constHandle == nullptr)
    {
        return nullptr;
    }

    return (PF_Handle)constHandle; // C 风格转换：去掉 const 并当作句柄使用（只读用途）
}

// 分配并写入一份默认非扁平文档。
PF_Err SequenceSetup(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* /*params*/[], PF_LayerDef* /*output*/)
{
    if (out_data->sequence_data != nullptr)
    {
        const A_u_longlong oldSize = PF_GET_HANDLE_SIZE(out_data->sequence_data);
        void* oldRaw = PF_LOCK_HANDLE(out_data->sequence_data);
        if (IsUnflatSequenceData(oldRaw, static_cast<std::size_t>(oldSize)))
        {
            delete static_cast<RigUnflatSequenceData*>(oldRaw)->holder;
        }
        PF_UNLOCK_HANDLE(out_data->sequence_data);
        PF_DISPOSE_HANDLE(out_data->sequence_data);
        out_data->sequence_data = nullptr;
    }

    out_data->sequence_data = AllocateUnflatHandle(in_data, aerig::RigDocument{});
    if (out_data->sequence_data == nullptr)
    {
        return PF_Err_OUT_OF_MEMORY;
    }
    return PF_Err_NONE;
}

// 工程读取 / MFR 渲染克隆 / 复制图层后会调用：把传入的扁平（或旧版）数据解包为非扁平内存句柄。
// 所有 MFR 克隆直接通过极速指纹共享同一份只读 shared_ptr<const RigDocument>，零反序列化、零重复占用数 GB 内存！
PF_Err SequenceResetup(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* params[], PF_LayerDef* output)
{
    if (in_data->sequence_data == nullptr)
    {
        return SequenceSetup(in_data, out_data, params, output);
    }

    const A_u_longlong handleSize = PF_GET_HANDLE_SIZE(in_data->sequence_data);
    const void* raw = PF_LOCK_HANDLE(in_data->sequence_data);
    if (raw == nullptr)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }

    std::optional<SharedRigDocHolder> holderOpt;
    if (IsUnflatSequenceData(raw, static_cast<std::size_t>(handleSize)))
    {
        const auto* seq = static_cast<const RigUnflatSequenceData*>(raw);
        if (seq->holder != nullptr)
        {
            holderOpt = *seq->holder;
        }
        PF_UNLOCK_HANDLE(in_data->sequence_data);
    }
    else
    {
        const std::span<const std::byte> bytes(
            static_cast<const std::byte*>(raw), static_cast<std::size_t>(handleSize));
        holderOpt = ResolveHolderFromFlatBytes(bytes);
        PF_UNLOCK_HANDLE(in_data->sequence_data);
    }

    if (!holderOpt.has_value())
    {
        holderOpt = BuildAndRegisterHolder(aerig::RigDocument{});
    }

    PF_Handle unflatHandle = AllocateUnflatHandleFromHolder(in_data, std::move(*holderOpt));
    if (unflatHandle == nullptr)
    {
        return PF_Err_OUT_OF_MEMORY;
    }

    out_data->sequence_data = unflatHandle;
    return PF_Err_NONE;
}

// MFR 与保存工程用：直接复用已缓存的扁平字节流（零序列化 CPU 开销），不释放原非扁平数据！
PF_Err GetFlattenedSequenceData(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* /*params*/[], PF_LayerDef* /*output*/)
{
    if (in_data->sequence_data == nullptr)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }

    PF_Handle flatHandle = nullptr;
    const A_u_longlong handleSize = PF_GET_HANDLE_SIZE(in_data->sequence_data);
    const void* raw = PF_LOCK_HANDLE(in_data->sequence_data);
    if (raw != nullptr && IsUnflatSequenceData(raw, static_cast<std::size_t>(handleSize)))
    {
        const auto* seq = static_cast<const RigUnflatSequenceData*>(raw);
        if (seq->holder != nullptr && seq->holder->flatBytes != nullptr && !seq->holder->flatBytes->empty())
        {
            std::shared_ptr<const std::vector<std::byte>> cachedBytes = seq->holder->flatBytes;
            PF_UNLOCK_HANDLE(in_data->sequence_data);
            flatHandle = CreateFlattenedHandleFromBytes(in_data, *cachedBytes);
        }
        else if (seq->holder != nullptr && seq->holder->document != nullptr)
        {
            std::shared_ptr<const aerig::RigDocument> sharedDoc = seq->holder->document;
            PF_UNLOCK_HANDLE(in_data->sequence_data);
            flatHandle = CreateFlattenedHandleFromDocument(in_data, *sharedDoc);
        }
        else
        {
            PF_UNLOCK_HANDLE(in_data->sequence_data);
        }
    }
    else
    {
        if (raw != nullptr)
        {
            PF_UNLOCK_HANDLE(in_data->sequence_data);
        }
        const aerig::RigDocument doc = DecodeHandleToDocument(in_data, in_data->sequence_data);
        flatHandle = CreateFlattenedHandleFromDocument(in_data, doc);
    }
    if (flatHandle == nullptr)
    {
        return PF_Err_OUT_OF_MEMORY;
    }

    out_data->sequence_data = flatHandle;
    return PF_Err_NONE;
}

// 传统扁平化命令：返回扁平句柄，并释放原非扁平内存（与 PathMaster 一致）。
PF_Err SequenceFlatten(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* params[], PF_LayerDef* output)
{
    const PF_Err err = GetFlattenedSequenceData(in_data, out_data, params, output);
    if (err != PF_Err_NONE)
    {
        return err;
    }

    if (in_data->sequence_data != nullptr)
    {
        const A_u_longlong oldSize = PF_GET_HANDLE_SIZE(in_data->sequence_data);
        void* oldRaw = PF_LOCK_HANDLE(in_data->sequence_data);
        if (IsUnflatSequenceData(oldRaw, static_cast<std::size_t>(oldSize)))
        {
            delete static_cast<RigUnflatSequenceData*>(oldRaw)->holder;
        }
        PF_UNLOCK_HANDLE(in_data->sequence_data);
        PF_DISPOSE_HANDLE(in_data->sequence_data);
    }
    return PF_Err_NONE;
}

PF_Err SequenceSetdown(PF_InData* in_data, PF_OutData* /*out_data*/, PF_ParamDef* /*params*/[], PF_LayerDef* /*output*/)
{
    if (in_data->sequence_data != nullptr)
    {
        const A_u_longlong size = PF_GET_HANDLE_SIZE(in_data->sequence_data);
        void* raw = PF_LOCK_HANDLE(in_data->sequence_data);
        if (IsUnflatSequenceData(raw, static_cast<std::size_t>(size)))
        {
            delete static_cast<RigUnflatSequenceData*>(raw)->holder;
        }
        PF_UNLOCK_HANDLE(in_data->sequence_data);
        PF_DISPOSE_HANDLE(in_data->sequence_data);
    }
    return PF_Err_NONE;
}

// ---------------------------------------------------------------------------
// 渲染：把输出填成文档里的颜色
// ---------------------------------------------------------------------------

struct FillPixels
{
    PF_Pixel8 color8;
    PF_Pixel16 color16;
};

FillPixels MakeFillPixels(const aerig::ColorRgba& color)
{
    FillPixels fill{};
    fill.color8.alpha = ToChannel8(color.a);
    fill.color8.red = ToChannel8(color.r);
    fill.color8.green = ToChannel8(color.g);
    fill.color8.blue = ToChannel8(color.b);
    fill.color16.alpha = ToChannel16(color.a);
    fill.color16.red = ToChannel16(color.r);
    fill.color16.green = ToChannel16(color.g);
    fill.color16.blue = ToChannel16(color.b);
    return fill;
}

PF_Err FillPixel8(void* refcon, A_long /*x*/, A_long /*y*/, PF_Pixel* /*in*/, PF_Pixel* out)
{
    const auto* fill = static_cast<const FillPixels*>(refcon);
    *out = fill->color8;
    return PF_Err_NONE;
}

PF_Err FillPixel16(void* refcon, A_long /*x*/, A_long /*y*/, PF_Pixel16* /*in*/, PF_Pixel16* out)
{
    const auto* fill = static_cast<const FillPixels*>(refcon);
    *out = fill->color16;
    return PF_Err_NONE;
}

// ---------------------------------------------------------------------------
// AE 命令处理
// ---------------------------------------------------------------------------

// AE 的「关于」对话框内容。
PF_Err About(PF_InData* /*in_data*/, PF_OutData* out_data, PF_ParamDef* /*params*/[], PF_LayerDef* /*output*/)
{
    std::snprintf(out_data->return_msg,
                  sizeof(out_data->return_msg),
                  "%s v%d.%d\r%s",
                  STR(StrID_Name),
                  RIG_MAJOR_VERSION,
                  RIG_MINOR_VERSION,
                  STR(StrID_Description));
    return PF_Err_NONE;
}

// 插件加载时调用一次：声明版本、全局能力并注册 AEGP。
PF_Err GlobalSetup(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* /*params*/[], PF_LayerDef* /*output*/)
{
    out_data->my_version = PF_VERSION(
        RIG_MAJOR_VERSION, RIG_MINOR_VERSION, RIG_BUG_VERSION, RIG_STAGE_VERSION, RIG_BUILD_VERSION);

    out_data->out_flags = kGlobalOutFlags;
    out_data->out_flags2 = kGlobalOutFlags2;

    aerig::ae::RegisterAegpPlugin(in_data, out_data);

    return PF_Err_NONE;
}

// 声明效果面板上的参数。
// 注意：PF_ADD_* 宏内部会用到名为 in_data 的变量，所以参数名不能省。
PF_Err ParamsSetup(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* /*params*/[], PF_LayerDef* /*output*/)
{
    (void)in_data;
    PF_ParamDef def;

    // 1) 「打开编辑器」按钮。
    //    PF_ParamFlag_SUPERVISE：用户点击时 AE 会发 PF_Cmd_USER_CHANGED_PARAM。
    AEFX_CLR_STRUCT(def);
    PF_ADD_BUTTON(STR(StrID_OpenEditor_Name),
                  STR(StrID_OpenEditor_Label),
                  0, // 不用自定义 UI 标志
                  PF_ParamFlag_SUPERVISE,
                  RIG_OPEN_EDITOR_DISK_ID);

    // 2) 隐藏的版本号参数：不在效果控件面板显示，只用于通知 AE 重渲染。
    AEFX_CLR_STRUCT(def);
    def.ui_flags = PF_PUI_INVISIBLE;
    PF_ADD_SLIDER(STR(StrID_Version_Name),
                  0,       // 有效最小值
                  1000000, // 有效最大值
                  0,       // 滑块最小值
                  1000000, // 滑块最大值
                  0,       // 默认值
                  RIG_VERSION_DISK_ID);

    out_data->num_params = RIG_NUM_PARAMS;
    return PF_Err_NONE;
}

// 用户操作了带 SUPERVISE 的参数时调用（目前只有「打开编辑器」按钮）。
PF_Err UserChangedParam(PF_InData* in_data,
                        PF_OutData* out_data,
                        PF_ParamDef* params[],
                        PF_LayerDef* /*output*/,
                        void* extra)
{
    const auto* changed = static_cast<const PF_UserChangedParamExtra*>(extra);
    if (changed == nullptr || changed->param_index != RIG_OPEN_EDITOR)
    {
        return PF_Err_NONE;
    }

    // 打开编辑器时用完整核心文档和当前图层画布尺寸初始化。
    PF_Handle documentHandle = GetDocumentHandleForCommand(in_data, out_data);
    aerig::DocumentEditorRequest request;
    request.initialDocument = DecodeHandleToDocument(in_data, documentHandle);
    bool savedInSession = false;
    request.saveDocument = [&](aerig::RigDocument document) {
        if (!StoreDocumentInPlace(in_data, documentHandle, std::move(document)))
        {
            return false;
        }
        // AE observes the change flags and refreshes the composition when this modal command returns.
        if (!savedInSession)
        {
            params[RIG_VERSION]->u.sd.value += 1;
            params[RIG_VERSION]->uu.change_flags |= PF_ChangeFlag_CHANGED_VALUE;
            out_data->out_flags |= PF_OutFlag_FORCE_RERENDER;
            savedInSession = true;
        }
        return true;
    };
    request.docTitle = aerig::ae::CurrentRigCompName(in_data, out_data);
    request.canvasWidth = in_data->width > 0 ? static_cast<int>(in_data->width) : 1920;
    request.canvasHeight = in_data->height > 0 ? static_cast<int>(in_data->height) : 1080;
    request.lockHostTiming = true;
    if (in_data->time_scale > 0)
    {
        if (in_data->time_step > 0)
        {
            request.fps = static_cast<double>(in_data->time_scale) / static_cast<double>(in_data->time_step);
        }
        if (in_data->total_time > 0)
        {
            request.hostDurationSeconds =
                static_cast<double>(in_data->total_time) / static_cast<double>(in_data->time_scale);
        }
        if (in_data->current_time >= 0)
        {
            request.initialTimeSeconds =
                static_cast<double>(in_data->current_time) / static_cast<double>(in_data->time_scale);
        }
    }
    if (in_data->pica_basicP != nullptr)
    {
        request.listHostPrecomps = [in_data, out_data](std::string& outDiagnostic) {
            return aerig::ae::ListProjectPrecomps(in_data, out_data, &outDiagnostic);
        };
        request.importHostPrecompLayers =
            [in_data, out_data](std::int32_t compItemId,
                                double timeSeconds,
                                std::vector<aerig::ImageLayer>& outLayers,
                                std::string& outError,
                                const std::function<void(int done, int total, const std::string& layerName)>& onProgress,
                                const std::atomic<bool>* cancelFlag) {
                return aerig::ae::RenderPrecompLayers(
                    in_data, out_data, compItemId, timeSeconds, outLayers, outError, onProgress, cancelFlag);
            };
    }

    // 自动化测试用：设置环境变量 AE_RIG_EDITOR_AUTOCLOSE_MS=<毫秒> 时，
    // 编辑器窗口会在指定时间后自动关闭。正常使用不会设置这个变量。
    // 注意用 Win32 的 GetEnvironmentVariableA 读取（而不是 getenv）：
    // 插件和测试程序各自静态链接 CRT，CRT 的环境变量副本不互通。
    char autoCloseBuffer[128] = {};
    if (GetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_MS", autoCloseBuffer, sizeof(autoCloseBuffer)) > 0)
    {
        request.autoCloseAfterMs = std::atoi(autoCloseBuffer);
    }
    if (GetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_APPLY", autoCloseBuffer, sizeof(autoCloseBuffer)) > 0)
    {
        request.autoCloseAsApply = std::atoi(autoCloseBuffer) != 0;
    }
    if (GetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_COLOR", autoCloseBuffer, sizeof(autoCloseBuffer)) > 0)
    {
        float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
        if (std::sscanf(autoCloseBuffer, "%f,%f,%f,%f", &r, &g, &b, &a) == 4)
        {
            request.autoCloseColor = aerig::ColorRgba{r, g, b, a};
        }
    }

    aerig::DocumentEditorResult editorResult;
    std::wstring errorMessage;

    // 这里会阻塞（模态窗口），AE 在窗口关闭前暂停，和 E3D 的 Scene Setup 一样。
    if (!aerig::RunDocumentEditor(request, editorResult, errorMessage))
    {
        // 打开失败（例如显卡驱动异常）：给 AE 一个错误提示，但不让 AE 崩溃。
        if (!errorMessage.empty())
        {
            WideCharToMultiByte(CP_UTF8,
                                0,
                                errorMessage.c_str(),
                                -1,
                                out_data->return_msg,
                                static_cast<int>(sizeof(out_data->return_msg)),
                                nullptr,
                                nullptr);
        }
        if (out_data->return_msg[0] == '\0')
        {
            std::snprintf(out_data->return_msg, sizeof(out_data->return_msg), "Failed to open RainDoll editor.");
        }
        out_data->out_flags |= PF_OutFlag_DISPLAY_ERROR_MESSAGE;
        return PF_Err_NONE;
    }

    return PF_Err_NONE;
}

// 把 D3D11 渲染出来的 RGBA8 像素写进 AE 输出帧（8bpc / 16bpc / 32bpc 浮点都支持）。
struct MemFrameCacheKey
{
    std::uint64_t docHash = 0;
    std::int64_t timeUs = 0;
    int width = 0;
    int height = 0;
    int canvasW = 0;
    int canvasH = 0;
    int fullW = 0;
    int fullH = 0;
    int roiX = 0;
    int roiY = 0;
    bool operator==(const MemFrameCacheKey&) const = default;
};

struct MemFrameCacheEntry
{
    MemFrameCacheKey key;
    std::vector<std::uint8_t> rgba;
};

struct MemFrameCacheState
{
    std::mutex mutex;
    std::list<MemFrameCacheEntry> lru; // front = most recently used
    std::size_t totalBytes = 0;
    static constexpr std::size_t kMaxEntries = 16;
    static constexpr std::size_t kMaxBytes = 96u * 1024u * 1024u;
};

MemFrameCacheState& GetMemFrameCache()
{
    static MemFrameCacheState cache;
    return cache;
}

bool TryReadMemFrameCache(const MemFrameCacheKey& key, std::vector<std::uint8_t>& outRgba)
{
    if (key.docHash == 0)
    {
        return false;
    }
    auto& cache = GetMemFrameCache();
    std::lock_guard<std::mutex> lock(cache.mutex);
    for (auto it = cache.lru.begin(); it != cache.lru.end(); ++it)
    {
        if (it->key == key)
        {
            outRgba = it->rgba;
            if (it != cache.lru.begin())
            {
                cache.lru.splice(cache.lru.begin(), cache.lru, it);
            }
            return true;
        }
    }
    return false;
}

void StoreMemFrameCache(const MemFrameCacheKey& key, const std::vector<std::uint8_t>& rgba)
{
    if (key.docHash == 0 || rgba.empty() || rgba.size() > MemFrameCacheState::kMaxBytes)
    {
        return;
    }
    auto& cache = GetMemFrameCache();
    std::lock_guard<std::mutex> lock(cache.mutex);
    for (auto it = cache.lru.begin(); it != cache.lru.end(); ++it)
    {
        if (it->key == key)
        {
            cache.totalBytes -= it->rgba.size();
            it->rgba = rgba;
            cache.totalBytes += it->rgba.size();
            if (it != cache.lru.begin())
            {
                cache.lru.splice(cache.lru.begin(), cache.lru, it);
            }
            return;
        }
    }
    cache.lru.push_front(MemFrameCacheEntry{key, rgba});
    cache.totalBytes += rgba.size();
    while (cache.lru.size() > MemFrameCacheState::kMaxEntries ||
           (cache.lru.size() > 1 && cache.totalBytes > MemFrameCacheState::kMaxBytes))
    {
        cache.totalBytes -= cache.lru.back().rgba.size();
        cache.lru.pop_back();
    }
}

PF_Err WriteRgbaToOutput(
    PF_LayerDef* output, int bitdepth, const std::vector<std::uint8_t>& rgba, int width, int height)
{
    if (output == nullptr || output->data == nullptr || width <= 0 || height <= 0 ||
        rgba.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }

    const int effectiveDepth = (bitdepth == 32) ? 32 : ((bitdepth == 16 || PF_WORLD_IS_DEEP(output)) ? 16 : 8);
    for (int y = 0; y < height; ++y)
    {
        const std::uint8_t* sourceRow = rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
        if (effectiveDepth == 32)
        {
            auto* row = reinterpret_cast<PF_PixelFloat*>(
                reinterpret_cast<char*>(output->data) + static_cast<std::size_t>(y) * output->rowbytes);
            for (int x = 0; x < width; ++x)
            {
                row[x].red = static_cast<PF_FpShort>(sourceRow[x * 4 + 0] / 255.0f);
                row[x].green = static_cast<PF_FpShort>(sourceRow[x * 4 + 1] / 255.0f);
                row[x].blue = static_cast<PF_FpShort>(sourceRow[x * 4 + 2] / 255.0f);
                row[x].alpha = static_cast<PF_FpShort>(sourceRow[x * 4 + 3] / 255.0f);
            }
        }
        else if (effectiveDepth == 16)
        {
            auto* row = reinterpret_cast<PF_Pixel16*>(
                reinterpret_cast<char*>(output->data) + static_cast<std::size_t>(y) * output->rowbytes);
            for (int x = 0; x < width; ++x)
            {
                row[x].red = ToChannel16(sourceRow[x * 4 + 0] / 255.0f);
                row[x].green = ToChannel16(sourceRow[x * 4 + 1] / 255.0f);
                row[x].blue = ToChannel16(sourceRow[x * 4 + 2] / 255.0f);
                row[x].alpha = ToChannel16(sourceRow[x * 4 + 3] / 255.0f);
            }
        }
        else
        {
            auto* row = reinterpret_cast<PF_Pixel*>(
                reinterpret_cast<char*>(output->data) + static_cast<std::size_t>(y) * output->rowbytes);
            for (int x = 0; x < width; ++x)
            {
                row[x].red = sourceRow[x * 4 + 0];
                row[x].green = sourceRow[x * 4 + 1];
                row[x].blue = sourceRow[x * 4 + 2];
                row[x].alpha = sourceRow[x * 4 + 3];
            }
        }
    }
    return PF_Err_NONE;
}

void WriteColorFallbackToOutput(PF_LayerDef* output, int bitdepth, const aerig::ColorRgba& color)
{
    if (output == nullptr || output->data == nullptr || output->width <= 0 || output->height <= 0)
    {
        return;
    }
    const int effectiveDepth = (bitdepth == 32) ? 32 : ((bitdepth == 16 || PF_WORLD_IS_DEEP(output)) ? 16 : 8);
    const FillPixels fill = MakeFillPixels(color);
    const PF_PixelFloat pxFloat{
        static_cast<PF_FpShort>(Clamp01(color.a)),
        static_cast<PF_FpShort>(Clamp01(color.r)),
        static_cast<PF_FpShort>(Clamp01(color.g)),
        static_cast<PF_FpShort>(Clamp01(color.b)),
    };
    for (int y = 0; y < output->height; ++y)
    {
        char* rowPtr = reinterpret_cast<char*>(output->data) + static_cast<std::size_t>(y) * output->rowbytes;
        if (effectiveDepth == 32)
        {
            auto* row = reinterpret_cast<PF_PixelFloat*>(rowPtr);
            std::fill(row, row + output->width, pxFloat);
        }
        else if (effectiveDepth == 16)
        {
            auto* row = reinterpret_cast<PF_Pixel16*>(rowPtr);
            std::fill(row, row + output->width, fill.color16);
        }
        else
        {
            auto* row = reinterpret_cast<PF_Pixel*>(rowPtr);
            std::fill(row, row + output->width, fill.color8);
        }
    }
}

struct SmartPreRenderData
{
    int fullCanvasWidth = 0;
    int fullCanvasHeight = 0;
    int fullRenderWidth = 0;
    int fullRenderHeight = 0;
    int resultOriginX = 0;
    int resultOriginY = 0;
    int maxOriginX = 0;
    int maxOriginY = 0;
};

void DeleteSmartPreRenderData(void* preRenderData)
{
    delete static_cast<SmartPreRenderData*>(preRenderData);
}

bool HasAnyAnimatedPin(const aerig::RigDocument* doc) noexcept
{
    if (doc == nullptr)
    {
        return false;
    }
    for (const aerig::Mesh& mesh : doc->meshes)
    {
        for (const aerig::Pin& pin : mesh.pins)
        {
            if (pin.sway.enabled || pin.physics.enabled)
            {
                return true;
            }
        }
    }
    return false;
}

// 渲染一帧到指定的 AE 输出缓冲（支持传统 8/16bpc Render 与 SmartFX 8/16/32bpc + 降分辨率/ROI 渲染）。
PF_Err RenderDocumentToWorld(PF_InData* in_data,
                             PF_OutData* out_data,
                             PF_LayerDef* output,
                             int bitdepth,
                             int canvasWidth,
                             int canvasHeight,
                             int fullRenderWidth,
                             int fullRenderHeight,
                             int roiOffsetX,
                             int roiOffsetY)
{
    if (output == nullptr)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }

    const PF_Handle renderHandle = GetDocumentHandleForRender(in_data, out_data);

    // 快速路径：直接借用非扁平句柄里的只读 RigDocument（零拷贝、零反序列化，MFR 线程安全）；
    // 若 AE MFR 传入扁平化字节流，则通过哈希 LRU 缓存复用只读 shared_ptr<RigDocument>，避免每帧反复反序列化数百 MB！
    aerig::RigDocument fallbackDoc;
    std::shared_ptr<const aerig::RigDocument> sharedDocRef;
    const aerig::RigDocument* docPtr = &fallbackDoc;
    std::uint64_t docHash = 0;
    if (renderHandle != nullptr)
    {
        const A_u_longlong handleSize = PF_GET_HANDLE_SIZE(renderHandle);
        const void* raw = PF_LOCK_HANDLE(renderHandle);
        if (raw != nullptr)
        {
            if (IsUnflatSequenceData(raw, static_cast<std::size_t>(handleSize)))
            {
                const auto* seq = static_cast<const RigUnflatSequenceData*>(raw);
                if (seq->holder != nullptr && seq->holder->document != nullptr)
                {
                    sharedDocRef = seq->holder->document;
                    docPtr = sharedDocRef.get();
                    docHash = seq->documentHash;
                }
                PF_UNLOCK_HANDLE(renderHandle);
            }
            else
            {
                const std::span<const std::byte> bytes(
                    static_cast<const std::byte*>(raw), static_cast<std::size_t>(handleSize));
                auto holderOpt = ResolveHolderFromFlatBytes(bytes);
                PF_UNLOCK_HANDLE(renderHandle);
                if (holderOpt.has_value() && holderOpt->document != nullptr)
                {
                    sharedDocRef = holderOpt->document;
                    docPtr = sharedDocRef.get();
                    docHash = holderOpt->documentHash;
                }
            }
        }
    }
    auto unlockRenderHandle = [&]() {};

    const int width = output->width > 0 ? output->width : in_data->width;
    const int height = output->height > 0 ? output->height : in_data->height;
    const int effCanvasW = canvasWidth > 0 ? canvasWidth : width;
    const int effCanvasH = canvasHeight > 0 ? canvasHeight : height;
    const int effFullW = fullRenderWidth > 0 ? fullRenderWidth : width;
    const int effFullH = fullRenderHeight > 0 ? fullRenderHeight : height;

    // MFR：每个渲染线程各有一份像素缓冲（thread_local，无需加锁）。
    thread_local std::vector<std::uint8_t> rgbaBuffer;

    const double timeSeconds = (in_data->time_scale > 0)
                                   ? (static_cast<double>(in_data->current_time) / static_cast<double>(in_data->time_scale))
                                   : 0.0;

    aerig::render::DocumentRenderRequest request;
    request.width = width;
    request.height = height;
    request.canvasWidth = effCanvasW;
    request.canvasHeight = effCanvasH;
    request.fullRenderWidth = effFullW;
    request.fullRenderHeight = effFullH;
    request.roiOffsetX = roiOffsetX;
    request.roiOffsetY = roiOffsetY;
    request.document = docPtr;
    request.timeSeconds = timeSeconds;
    request.evaluateAnimation = !docPtr->animations.empty() || !docPtr->swayConstraints.empty() ||
                                !docPtr->physicsConstraints.empty() || !docPtr->pinPhysicsCaches.empty() ||
                                HasAnyAnimatedPin(docPtr);
    request.docHash = docHash;

    const double aeFps = (in_data->time_step > 0 && in_data->time_scale > 0)
                             ? (static_cast<double>(in_data->time_scale) / static_cast<double>(in_data->time_step))
                             : 0.0;

    const MemFrameCacheKey memKey{
        docHash,
        request.evaluateAnimation ? static_cast<std::int64_t>(std::llround(timeSeconds * 1000000.0)) : 0,
        width,
        height,
        effCanvasW,
        effCanvasH,
        effFullW,
        effFullH,
        roiOffsetX,
        roiOffsetY,
    };

    char note[256] = {};
    if (width > 0 && height > 0 && TryReadMemFrameCache(memKey, rgbaBuffer))
    {
        unlockRenderHandle();
        if (WriteRgbaToOutput(output, bitdepth, rgbaBuffer, width, height) == PF_Err_NONE)
        {
            return PF_Err_NONE;
        }
    }

    if (width > 0 && height > 0 && aeFps > 0.0 &&
        aerig::render::TryReadCachedFrame(request, aeFps, rgbaBuffer))
    {
        StoreMemFrameCache(memKey, rgbaBuffer);
        std::snprintf(note,
                      sizeof(note),
                      "plugin CacheHit: %dx%d t=%.4f fps=%.2f bpc=%d tid=%lu",
                      width,
                      height,
                      timeSeconds,
                      aeFps,
                      bitdepth,
                      static_cast<unsigned long>(GetCurrentThreadId()));
        aerig::render::LogNote(note);
        unlockRenderHandle();
        if (WriteRgbaToOutput(output, bitdepth, rgbaBuffer, width, height) == PF_Err_NONE)
        {
            return PF_Err_NONE;
        }
    }

    std::snprintf(note,
                  sizeof(note),
                  "plugin Render: %dx%d canvas=%dx%d full=%dx%d roi=(%d,%d) bpc=%d layers=%zu tid=%lu",
                  width,
                  height,
                  effCanvasW,
                  effCanvasH,
                  effFullW,
                  effFullH,
                  roiOffsetX,
                  roiOffsetY,
                  bitdepth,
                  docPtr->layers.size(),
                  static_cast<unsigned long>(GetCurrentThreadId()));
    aerig::render::LogNote(note);

    std::string renderError;
    if (width > 0 && height > 0 && aerig::render::RenderDocumentToRgba(request, rgbaBuffer, renderError))
    {
        StoreMemFrameCache(memKey, rgbaBuffer);
        unlockRenderHandle();
        if (WriteRgbaToOutput(output, bitdepth, rgbaBuffer, width, height) == PF_Err_NONE)
        {
            return PF_Err_NONE;
        }
        aerig::render::LogNote("plugin Render: WriteRgbaToOutput failed, fallback to color");
    }
    else
    {
        std::snprintf(note, sizeof(note), "plugin Render: D3D11 failed (%s), fallback to color", renderError.c_str());
        aerig::render::LogNote(note);
    }

    // 兜底：D3D11 不可用时至少输出纯色（兼容 8/16/32 bpc），保持画面可用。
    const aerig::ColorRgba fallbackColor = docPtr->color;
    unlockRenderHandle();
    WriteColorFallbackToOutput(output, bitdepth, fallbackColor);
    return PF_Err_NONE;
}

PF_Err SmartPreRender(PF_InData* in_data, PF_OutData* /*out_data*/, PF_PreRenderExtra* extra)
{
    if (extra == nullptr || extra->input == nullptr || extra->output == nullptr || extra->cb == nullptr ||
        extra->cb->checkout_layer == nullptr)
    {
        return PF_Err_INVALID_CALLBACK;
    }

    PF_RenderRequest req = extra->input->output_request;
    req.channel_mask |= PF_ChannelMask_ARGB;
    PF_CheckoutResult inResult{};
    const PF_Err err = extra->cb->checkout_layer(in_data->effect_ref,
                                                 RIG_INPUT,
                                                 RIG_INPUT,
                                                 &req,
                                                 in_data->current_time,
                                                 in_data->time_step,
                                                 in_data->time_scale,
                                                 &inResult);
    if (err != PF_Err_NONE)
    {
        return err;
    }

    extra->output->result_rect = inResult.result_rect;
    extra->output->max_result_rect = inResult.max_result_rect;

    const int maxW = std::max(0, static_cast<int>(inResult.max_result_rect.right - inResult.max_result_rect.left));
    const int maxH = std::max(0, static_cast<int>(inResult.max_result_rect.bottom - inResult.max_result_rect.top));
    const int dsNumX = in_data->downsample_x.num > 0 ? in_data->downsample_x.num : 1;
    const int dsDenX = in_data->downsample_x.den > 0 ? in_data->downsample_x.den : 1;
    const int dsNumY = in_data->downsample_y.num > 0 ? in_data->downsample_y.num : 1;
    const int dsDenY = in_data->downsample_y.den > 0 ? in_data->downsample_y.den : 1;
    const int fallbackCanvasW =
        in_data->width > 0 ? static_cast<int>(in_data->width) : (maxW * dsDenX) / dsNumX;
    const int fallbackCanvasH =
        in_data->height > 0 ? static_cast<int>(in_data->height) : (maxH * dsDenY) / dsNumY;

    auto* preData = new SmartPreRenderData{
        .fullCanvasWidth = inResult.ref_width > 0 ? static_cast<int>(inResult.ref_width) : fallbackCanvasW,
        .fullCanvasHeight = inResult.ref_height > 0 ? static_cast<int>(inResult.ref_height) : fallbackCanvasH,
        .fullRenderWidth = maxW > 0 ? maxW : std::max(1, (fallbackCanvasW * dsNumX) / dsDenX),
        .fullRenderHeight = maxH > 0 ? maxH : std::max(1, (fallbackCanvasH * dsNumY) / dsDenY),
        .resultOriginX = static_cast<int>(inResult.result_rect.left),
        .resultOriginY = static_cast<int>(inResult.result_rect.top),
        .maxOriginX = static_cast<int>(inResult.max_result_rect.left),
        .maxOriginY = static_cast<int>(inResult.max_result_rect.top),
    };
    extra->output->pre_render_data = preData;
    extra->output->delete_pre_render_data_func = &DeleteSmartPreRenderData;
    return PF_Err_NONE;
}

PF_Err SmartRender(PF_InData* in_data, PF_OutData* out_data, PF_SmartRenderExtra* extra)
{
    if (extra == nullptr || extra->input == nullptr || extra->cb == nullptr ||
        extra->cb->checkout_output == nullptr)
    {
        return PF_Err_INVALID_CALLBACK;
    }

    PF_EffectWorld* outputWorld = nullptr;
    const PF_Err outErr = extra->cb->checkout_output(in_data->effect_ref, &outputWorld);
    if (outErr != PF_Err_NONE || outputWorld == nullptr)
    {
        return outErr != PF_Err_NONE ? outErr : PF_Err_INTERNAL_STRUCT_DAMAGED;
    }

    const auto* preData = static_cast<const SmartPreRenderData*>(extra->input->pre_render_data);
    const int bitdepth =
        extra->input->bitdepth > 0 ? static_cast<int>(extra->input->bitdepth) : (PF_WORLD_IS_DEEP(outputWorld) ? 16 : 8);
    const int canvasW = preData != nullptr ? preData->fullCanvasWidth : static_cast<int>(in_data->width);
    const int canvasH = preData != nullptr ? preData->fullCanvasHeight : static_cast<int>(in_data->height);
    const int fullW = preData != nullptr ? preData->fullRenderWidth : static_cast<int>(outputWorld->width);
    const int fullH = preData != nullptr ? preData->fullRenderHeight : static_cast<int>(outputWorld->height);
    const int maxOrigX = preData != nullptr ? preData->maxOriginX : 0;
    const int maxOrigY = preData != nullptr ? preData->maxOriginY : 0;
    const int resOrigX = (preData != nullptr && preData->resultOriginX != maxOrigX)
                             ? preData->resultOriginX
                             : static_cast<int>(outputWorld->origin_x);
    const int resOrigY = (preData != nullptr && preData->resultOriginY != maxOrigY)
                             ? preData->resultOriginY
                             : static_cast<int>(outputWorld->origin_y);

    return RenderDocumentToWorld(
        in_data, out_data, outputWorld, bitdepth, canvasW, canvasH, fullW, fullH, resOrigX - maxOrigX, resOrigY - maxOrigY);
}

PF_Err Render(PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* /*params*/[], PF_LayerDef* output)
{
    const int bitdepth = PF_WORLD_IS_DEEP(output) ? 16 : 8;
    const int canvasW = in_data->width > 0 ? static_cast<int>(in_data->width) : static_cast<int>(output->width);
    const int canvasH = in_data->height > 0 ? static_cast<int>(in_data->height) : static_cast<int>(output->height);
    return RenderDocumentToWorld(
        in_data, out_data, output, bitdepth, canvasW, canvasH, output->width, output->height, 0, 0);
}

} // namespace

// AE 2023 之后新增的插件信息入口：AE 用它读取插件名称 / 分类 / 支持网址。
// 名称和分类必须与 RigPiPL.r 里的一致。
extern "C" DllExport PF_Err PluginDataEntryFunction2(PF_PluginDataPtr inPtr,
                                                     PF_PluginDataCB2 inPluginDataCallBackPtr,
                                                     SPBasicSuite* /*inSPBasicSuitePtr*/,
                                                     const char* /*inHostName*/,
                                                     const char* /*inHostVersion*/)
{
    PF_Err result = PF_Err_INVALID_CALLBACK;

    result = PF_REGISTER_EFFECT_EXT2(inPtr,
                                     inPluginDataCallBackPtr,
                                     "RainDoll",       // 效果名（AE 效果菜单里显示）
                                     "AERig",          // 匹配名（AE 内部唯一标识，不能随便改）
                                     "RainDoll",       // 分类（效果菜单中的分组）
                                     AE_RESERVED_INFO, // 固定值，官方模板要求
                                     "EffectMain",     // 入口函数名
                                     "");              // 支持网址（暂空）

    return result;
}

// 所有渲染 / 参数 / 生命周期命令都从这里分发。
extern "C" DllExport PF_Err EffectMain(
    PF_Cmd cmd, PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* params[], PF_LayerDef* output, void* extra)
{
    static std::atomic<bool> s_bgCrashExported{false};
    PF_Err err = PF_Err_NONE;

    const auto guarded = aerig::crash::ExecuteWithCrashGuard(
        "AeEffectMain",
        "After Effects",
        [&]() {
            try
            {
                switch (cmd)
                {
                case PF_Cmd_ABOUT:
                    err = About(in_data, out_data, params, output);
                    break;

                case PF_Cmd_GLOBAL_SETUP:
                    err = GlobalSetup(in_data, out_data, params, output);
                    break;

                case PF_Cmd_PARAMS_SETUP:
                    err = ParamsSetup(in_data, out_data, params, output);
                    break;

                case PF_Cmd_SEQUENCE_SETUP:
                    err = SequenceSetup(in_data, out_data, params, output);
                    break;

                case PF_Cmd_SEQUENCE_RESETUP:
                    err = SequenceResetup(in_data, out_data, params, output);
                    break;

                case PF_Cmd_SEQUENCE_FLATTEN:
                    err = SequenceFlatten(in_data, out_data, params, output);
                    break;

                case PF_Cmd_GET_FLATTENED_SEQUENCE_DATA:
                    err = GetFlattenedSequenceData(in_data, out_data, params, output);
                    break;

                case PF_Cmd_SEQUENCE_SETDOWN:
                    err = SequenceSetdown(in_data, out_data, params, output);
                    break;

                case PF_Cmd_USER_CHANGED_PARAM:
                    err = UserChangedParam(in_data, out_data, params, output, extra);
                    break;

                case PF_Cmd_RENDER:
                    err = Render(in_data, out_data, params, output);
                    break;

                case PF_Cmd_SMART_PRE_RENDER:
                    err = SmartPreRender(in_data, out_data, static_cast<PF_PreRenderExtra*>(extra));
                    break;

                case PF_Cmd_SMART_RENDER:
                    err = SmartRender(in_data, out_data, static_cast<PF_SmartRenderExtra*>(extra));
                    break;

                default:
                    // 其它命令（帧设置、空闲等）暂时不需要处理。
                    break;
                }
            }
            catch (PF_Err& thrown_err)
            {
                err = thrown_err;
            }
        });

    if (guarded.crashed)
    {
        aerig::crash::CrashReportData report = guarded.report;
        if (cmd == PF_Cmd_USER_CHANGED_PARAM)
        {
            aerig::crash::ShowCrashReportDialog(report);
        }
        else if (!s_bgCrashExported.exchange(true))
        {
            // MFR 后台渲染线程不可弹模态窗阻塞渲染池，改为静默落盘诊断包
            aerig::crash::ExportDiagnosticBundle(report);
        }
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }

    return err;
}
