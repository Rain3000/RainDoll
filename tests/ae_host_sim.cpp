// 不启动 After Effects 的"假宿主"测试（T0.2 起）。
//
// 做法：用 LoadLibrary 加载编译好的 Rig.aex，拿到 EffectMain，然后自己伪造
// AE 传给插件的 PF_InData / PF_OutData / 参数数组 / 图像缓冲区，依次调用
// GLOBAL_SETUP -> PARAMS_SETUP -> SEQUENCE_SETUP -> RENDER，
// 检查：
//   1. 参数表：按钮（打开编辑器）+ 隐藏版本号参数，数量正确；
//   2. 文档数据：Sequence Data 被创建、默认颜色正确、版本号正确；
//   3. 渲染：8bpc / 16bpc 都按文档里的颜色填满画面；
//   4. 改文档颜色后渲染跟着变；版本号不认识时安全回退默认色；
//   5. RESETUP 能接管 AE 传进来的数据；SETDOWN 会把句柄释放干净。
//
// 说明：这不是要替代真实 AE，而是把插件里与 AE 无关的逻辑离线验证一遍，
// 让每次编译都能马上发现问题，不用反复手动开 AE。

#include <windows.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "AEConfig.h"
#include "AE_Effect.h"
#include "AE_EffectCB.h"

#include "DocumentSerialization.h"
#include "FrameCache.h"
#include "PhysicsSimulator.h"
#include "RigDocument.h"

namespace
{
int g_failures = 0;
std::mutex g_testMutex;

void Check(bool condition, const char* description)
{
    std::lock_guard<std::mutex> lock(g_testMutex);
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", description);
    if (!condition)
    {
        ++g_failures;
    }
}

// ---------------------------------------------------------------------------
// 伪造 AE 的句柄系统（PF_Handle 是 void**，*handle 指向数据）
// ---------------------------------------------------------------------------
std::map<PF_Handle, size_t> g_handleSizes;

PF_Handle FakeNewHandle(A_u_longlong size)
{
    void** handle = new void*[1];
    handle[0] = ::operator new(static_cast<size_t>(size));
    std::lock_guard<std::mutex> lock(g_testMutex);
    g_handleSizes[handle] = static_cast<size_t>(size);
    return handle;
}

void* FakeLockHandle(PF_Handle handle)
{
    return handle != nullptr ? handle[0] : nullptr;
}

void FakeUnlockHandle(PF_Handle /*handle*/) {}

void FakeDisposeHandle(PF_Handle handle)
{
    if (handle == nullptr)
    {
        return;
    }
    ::operator delete(handle[0]);
    {
        std::lock_guard<std::mutex> lock(g_testMutex);
        g_handleSizes.erase(handle);
    }
    delete[] handle;
}

A_u_longlong FakeGetHandleSize(PF_Handle handle)
{
    std::lock_guard<std::mutex> lock(g_testMutex);
    const auto it = g_handleSizes.find(handle);
    return it == g_handleSizes.end() ? 0 : static_cast<A_u_longlong>(it->second);
}

PF_Err FakeResizeHandle(A_u_longlong newSize, PF_Handle* handlePtr)
{
    if (handlePtr == nullptr || *handlePtr == nullptr)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }
    PF_Handle handle = *handlePtr;
    const size_t oldSize = static_cast<size_t>(FakeGetHandleSize(handle));
    void* newMem = ::operator new(static_cast<size_t>(newSize));
    if (oldSize > 0 && handle[0] != nullptr)
    {
        const size_t copySize = oldSize < static_cast<size_t>(newSize) ? oldSize : static_cast<size_t>(newSize);
        std::memcpy(newMem, handle[0], copySize);
    }
    ::operator delete(handle[0]);
    handle[0] = newMem;
    {
        std::lock_guard<std::mutex> lock(g_testMutex);
        g_handleSizes[handle] = static_cast<size_t>(newSize);
    }
    return PF_Err_NONE;
}

// ---------------------------------------------------------------------------
// 伪造 iterate / iterate16：对每个输出像素调用插件给的像素函数
// ---------------------------------------------------------------------------
PF_Err FakeIterate8(PF_InData* /*in_data*/,
                    A_long /*progress_base*/,
                    A_long /*progress_final*/,
                    PF_EffectWorld* /*src*/,
                    const PF_Rect* /*area*/,
                    void* refcon,
                    PF_IteratePixel8Func pixelFunc,
                    PF_EffectWorld* dst)
{
    for (A_long y = 0; y < dst->height; ++y)
    {
        auto* row = reinterpret_cast<PF_Pixel*>(reinterpret_cast<char*>(dst->data) + static_cast<size_t>(y) * dst->rowbytes);
        for (A_long x = 0; x < dst->width; ++x)
        {
            const PF_Err err = pixelFunc(refcon, x, y, &row[x], &row[x]);
            if (err != PF_Err_NONE)
            {
                return err;
            }
        }
    }
    return PF_Err_NONE;
}

PF_Err FakeIterate16(PF_InData* /*in_data*/,
                     A_long /*progress_base*/,
                     A_long /*progress_final*/,
                     PF_EffectWorld* /*src*/,
                     const PF_Rect* /*area*/,
                     void* refcon,
                     PF_IteratePixel16Func pixelFunc,
                     PF_EffectWorld* dst)
{
    for (A_long y = 0; y < dst->height; ++y)
    {
        auto* row = reinterpret_cast<PF_Pixel16*>(reinterpret_cast<char*>(dst->data) + static_cast<size_t>(y) * dst->rowbytes);
        for (A_long x = 0; x < dst->width; ++x)
        {
            const PF_Err err = pixelFunc(refcon, x, y, &row[x], &row[x]);
            if (err != PF_Err_NONE)
            {
                return err;
            }
        }
    }
    return PF_Err_NONE;
}

// ---------------------------------------------------------------------------
// 伪造参数注册：把插件 add_param 的内容收集起来
// ---------------------------------------------------------------------------
std::vector<PF_ParamDef> g_addedParams;

PF_Err FakeAddParam(PF_ProgPtr /*effect_ref*/, PF_ParamIndex /*index*/, PF_ParamDefPtr def)
{
    g_addedParams.push_back(*def);
    return PF_Err_NONE;
}

// ---------------------------------------------------------------------------
// 假宿主
// ---------------------------------------------------------------------------
using EffectMainFn = PF_Err (*)(PF_Cmd, PF_InData*, PF_OutData*, PF_ParamDef*[], PF_LayerDef*, void*);

struct FakeHost
{
    PF_UtilCallbacks utils{};
    PF_InData in{};
    PF_OutData out{};
    PF_ParamDef params[3]{};
    PF_LayerDef inputWorld{};
    PF_LayerDef outputWorld{};
    EffectMainFn effectMain = nullptr;

    FakeHost()
    {
        utils.host_new_handle = &FakeNewHandle;
        utils.host_lock_handle = &FakeLockHandle;
        utils.host_unlock_handle = &FakeUnlockHandle;
        utils.host_dispose_handle = &FakeDisposeHandle;
        utils.host_get_handle_size = &FakeGetHandleSize;
        utils.host_resize_handle = &FakeResizeHandle;
        utils.iterate = &FakeIterate8;
        utils.iterate16 = &FakeIterate16;

        in.inter.add_param = &FakeAddParam;
        in.utils = &utils;

        // 输入层参数（params[0] 是 AE 的隐含输入层）
        params[0].u.ld = inputWorld;
    }

    // 每次发命令前把输出块清零（模拟 AE 的新一次调用）
    void ResetOut() { std::memset(&out, 0, sizeof(out)); }
    void ResetInOut() { std::memset(&out, 0, sizeof(out)); }

    PF_Err Call(PF_Cmd cmd, void* extra = nullptr)
    {
        PF_ParamDef* paramList[3] = {&params[0], &params[1], &params[2]};
        return effectMain(cmd, &in, &out, paramList, &outputWorld, extra);
    }
};

// 用颜色填满 8bpc 输出世界
struct PixelBuffer8
{
    std::vector<PF_Pixel> pixels;
    PF_LayerDef world{};
};

void PrepareWorld8(PixelBuffer8& buffer, A_long width, A_long height)
{
    buffer.pixels.assign(static_cast<size_t>(width) * height, PF_Pixel{0, 0, 0, 0});
    buffer.world = PF_LayerDef{};
    buffer.world.data = reinterpret_cast<PF_PixelPtr>(buffer.pixels.data());
    buffer.world.width = width;
    buffer.world.height = height;
    buffer.world.rowbytes = width * static_cast<A_long>(sizeof(PF_Pixel));
    buffer.world.extent_hint.left = 0;
    buffer.world.extent_hint.top = 0;
    buffer.world.extent_hint.right = width;
    buffer.world.extent_hint.bottom = height;
    buffer.world.world_flags = 0;
}

struct PixelBuffer16
{
    std::vector<PF_Pixel16> pixels;
    PF_LayerDef world{};
};

void PrepareWorld16(PixelBuffer16& buffer, A_long width, A_long height)
{
    buffer.pixels.assign(static_cast<size_t>(width) * height, PF_Pixel16{0, 0, 0, 0});
    buffer.world = PF_LayerDef{};
    buffer.world.data = reinterpret_cast<PF_PixelPtr>(buffer.pixels.data());
    buffer.world.width = width;
    buffer.world.height = height;
    buffer.world.rowbytes = width * static_cast<A_long>(sizeof(PF_Pixel16));
    buffer.world.extent_hint.left = 0;
    buffer.world.extent_hint.top = 0;
    buffer.world.extent_hint.right = width;
    buffer.world.extent_hint.bottom = height;
    buffer.world.world_flags = PF_WorldFlag_DEEP;
}

struct PixelBuffer32
{
    std::vector<PF_PixelFloat> pixels;
    PF_LayerDef world{};
};

void PrepareWorld32(
    PixelBuffer32& buffer, A_long width, A_long height, A_long originX = 0, A_long originY = 0)
{
    buffer.pixels.assign(static_cast<size_t>(width) * height, PF_PixelFloat{0.0f, 0.0f, 0.0f, 0.0f});
    buffer.world = PF_LayerDef{};
    buffer.world.data = reinterpret_cast<PF_PixelPtr>(buffer.pixels.data());
    buffer.world.width = width;
    buffer.world.height = height;
    buffer.world.rowbytes = width * static_cast<A_long>(sizeof(PF_PixelFloat));
    buffer.world.extent_hint.left = 0;
    buffer.world.extent_hint.top = 0;
    buffer.world.extent_hint.right = width;
    buffer.world.extent_hint.bottom = height;
    buffer.world.origin_x = originX;
    buffer.world.origin_y = originY;
    buffer.world.world_flags = PF_WorldFlag_DEEP;
}

thread_local PF_CheckoutResult g_smartCheckoutResult{};
thread_local PF_EffectWorld* g_smartOutputWorld = nullptr;

PF_Err FakeSmartCheckoutLayer(PF_ProgPtr /*effect_ref*/,
                              PF_ParamIndex /*index*/,
                              A_long /*checkout_idL*/,
                              const PF_RenderRequest* /*req*/,
                              A_long /*what_time*/,
                              A_long /*time_step*/,
                              A_u_long /*time_scale*/,
                              PF_CheckoutResult* checkoutResult)
{
    if (checkoutResult == nullptr)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }
    *checkoutResult = g_smartCheckoutResult;
    return PF_Err_NONE;
}

PF_Err FakeSmartCheckoutLayerPixels(PF_ProgPtr /*effect_ref*/,
                                    A_long /*checkout_idL*/,
                                    PF_EffectWorld** pixels)
{
    if (pixels != nullptr)
    {
        *pixels = nullptr;
    }
    return PF_Err_NONE;
}

PF_Err FakeSmartCheckinLayerPixels(PF_ProgPtr /*effect_ref*/, A_long /*checkout_idL*/)
{
    return PF_Err_NONE;
}

PF_Err FakeSmartCheckoutOutput(PF_ProgPtr /*effect_ref*/, PF_EffectWorld** output)
{
    if (output == nullptr || g_smartOutputWorld == nullptr)
    {
        return PF_Err_INTERNAL_STRUCT_DAMAGED;
    }
    *output = g_smartOutputWorld;
    return PF_Err_NONE;
}

// 独立记录已发布的 AE Sequence Data v1 格式（24 字节，用于测试旧工程迁移）。
struct FakeLegacyDoc
{
    A_u_long version = 1;
    A_u_long reserved0 = 0;
    float color[4] = {0.95f, 0.42f, 0.12f, 1.0f};
};
static_assert(sizeof(FakeLegacyDoc) == 24);

void WriteBytesToHandle(PF_Handle& handle, const void* data, size_t size)
{
    FakeResizeHandle(static_cast<A_u_longlong>(size), &handle);
    void* raw = FakeLockHandle(handle);
    if (raw != nullptr && size > 0)
    {
        std::memcpy(raw, data, size);
    }
    FakeUnlockHandle(handle);
}

void WriteCoreDoc(PF_Handle& handle, const aerig::RigDocument& doc)
{
    const auto bytes = aerig::SerializeDocument(doc);
    if (bytes.has_value())
    {
        WriteBytesToHandle(handle, bytes->data(), bytes->size());
    }
}

aerig::DocumentReadResult ReadCoreDoc(PF_Handle handle)
{
    if (handle == nullptr)
    {
        return {};
    }
    const size_t size = static_cast<size_t>(FakeGetHandleSize(handle));
    const void* raw = FakeLockHandle(handle);
    aerig::DocumentReadResult result;
    if (raw != nullptr && size > 0)
    {
        result = aerig::DeserializeDocument(
            std::span<const std::byte>(static_cast<const std::byte*>(raw), size));
    }
    FakeUnlockHandle(handle);
    return result;
}

const char* ParamName(const PF_ParamDef& def)
{
    return def.PF_DEF_NAME;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("用法: RigHostSim <Rig.aex 路径>\n");
        return 1;
    }

    std::printf("加载插件: %s\n\n", argv[1]);

    HMODULE module = LoadLibraryA(argv[1]);
    if (module == nullptr)
    {
        std::printf("[FAIL] 无法加载插件（GetLastError=%lu）\n", GetLastError());
        return 1;
    }

    FakeHost host;
    host.effectMain = reinterpret_cast<EffectMainFn>(GetProcAddress(module, "EffectMain"));
    Check(host.effectMain != nullptr, "找到 EffectMain");
    if (host.effectMain == nullptr)
    {
        return 1;
    }

    // ---- GLOBAL_SETUP：版本 + 全局标志 ----
    host.ResetInOut();
    Check(host.Call(PF_Cmd_GLOBAL_SETUP) == PF_Err_NONE, "GLOBAL_SETUP 返回成功");
    Check(host.out.my_version != 0, "GLOBAL_SETUP 设置了插件版本");
    Check((host.out.out_flags & PF_OutFlag_DEEP_COLOR_AWARE) != 0, "声明了 16bpc（deep color）支持");
    Check((host.out.out_flags & PF_OutFlag_SEQUENCE_DATA_NEEDS_FLATTENING) != 0,
          "声明了非扁平变长 Sequence Data（PF_OutFlag_SEQUENCE_DATA_NEEDS_FLATTENING）");
    Check((host.out.out_flags2 & PF_OutFlag2_STRINGS_ARE_UTF8) != 0, "声明字符串为 UTF-8（中文参数名）");
    Check((host.out.out_flags2 & PF_OutFlag2_SUPPORTS_THREADED_RENDERING) != 0,
          "声明支持多帧渲染（PF_OutFlag2_SUPPORTS_THREADED_RENDERING）");
    Check((host.out.out_flags2 & PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA) != 0,
          "声明支持 MFR 扁平化接口（PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA）");
    Check((host.out.out_flags2 & PF_OutFlag2_FLOAT_COLOR_AWARE) != 0,
          "声明支持 32bpc 浮点色深（PF_OutFlag2_FLOAT_COLOR_AWARE）");
    Check((host.out.out_flags2 & PF_OutFlag2_SUPPORTS_SMART_RENDER) != 0,
          "声明支持 SmartFX 管线（PF_OutFlag2_SUPPORTS_SMART_RENDER）");

    // ---- PARAMS_SETUP：按钮 + 隐藏版本号 ----
    g_addedParams.clear();
    host.ResetInOut();
    Check(host.Call(PF_Cmd_PARAMS_SETUP) == PF_Err_NONE, "PARAMS_SETUP 返回成功");
    Check(host.out.num_params == 3, "参数总数 = 3（输入层 + 按钮 + 版本号）");
    Check(g_addedParams.size() == 2, "注册了 2 个参数");
    if (g_addedParams.size() == 2)
    {
        const PF_ParamDef& button = g_addedParams[0];
        Check(button.param_type == PF_Param_BUTTON, "参数 1 是按钮");
        Check((button.flags & PF_ParamFlag_SUPERVISE) != 0, "按钮带 SUPERVISE（点击会回调）");
        Check(std::strcmp(ParamName(button), "Open Editor") == 0, "按钮名字是「Open Editor」(纯 ASCII，全版本 AE 兼容)");

        const PF_ParamDef& version = g_addedParams[1];
        Check(version.param_type == PF_Param_SLIDER, "参数 2 是滑块");
        Check((version.ui_flags & PF_PUI_INVISIBLE) != 0, "参数 2 是隐藏参数（PF_PUI_INVISIBLE）");
        Check(version.u.sd.dephault == 0, "版本号默认值 = 0");
    }

    // ---- SEQUENCE_SETUP：创建文档数据 ----
    host.ResetInOut();
    host.in.sequence_data = nullptr;
    Check(host.Call(PF_Cmd_SEQUENCE_SETUP) == PF_Err_NONE, "SEQUENCE_SETUP 返回成功");
    PF_Handle sequenceHandle = host.out.sequence_data;
    Check(sequenceHandle != nullptr, "SEQUENCE_SETUP 创建了 Sequence Data");
    if (sequenceHandle == nullptr)
    {
        std::printf("\n结果: 无法继续（没有文档数据）\n");
        return 1;
    }

    // 校验通过 GET_FLATTENED_SEQUENCE_DATA 导出的扁平句柄是合法的 ARIG v2（40 字节）。
    {
        host.ResetInOut();
        host.in.sequence_data = sequenceHandle;
        Check(host.Call(PF_Cmd_GET_FLATTENED_SEQUENCE_DATA) == PF_Err_NONE,
              "GET_FLATTENED_SEQUENCE_DATA 返回成功");
        PF_Handle flatDefault = host.out.sequence_data;
        Check(flatDefault != nullptr && flatDefault != sequenceHandle,
              "GET_FLATTENED_SEQUENCE_DATA 返回独立的扁平句柄");
        const auto defaultDocResult = ReadCoreDoc(flatDefault);
        Check(defaultDocResult.document.has_value(), "扁平化结果为合法的 ARIG v2 核心文档");
        Check(defaultDocResult.document.has_value() && defaultDocResult.document->version == aerig::kDocumentVersion,
              "核心文档版本号 = 当前版本");
        Check(g_handleSizes[flatDefault] == 132, "空 ARIG v24 文档大小为 132 字节");
        FakeDisposeHandle(flatDefault);
    }

    // ---- RENDER：8bpc（空文档 -> 与编辑器一致输出文档背景色）----
    host.in.sequence_data = sequenceHandle;
    host.out.sequence_data = sequenceHandle;

    PixelBuffer8 render8;
    PrepareWorld8(render8, 8, 8);
    host.outputWorld = render8.world;
    host.ResetInOut();
    host.out.sequence_data = sequenceHandle;
    Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "RENDER 8bpc 返回成功");

    const PF_Pixel& bg8 = render8.pixels[0];
    Check(bg8.red == 0 && bg8.green == 0 && bg8.blue == 0 && bg8.alpha == 0,
          "8bpc 空文档输出透明背景");

    // ---- RENDER：16bpc（空文档背景色）----
    PixelBuffer16 render16;
    PrepareWorld16(render16, 8, 8);
    host.outputWorld = render16.world;
    host.ResetInOut();
    host.out.sequence_data = sequenceHandle;
    Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "RENDER 16bpc 返回成功");

    const PF_Pixel16& bg16 = render16.pixels[0];
    Check(bg16.red == 0 && bg16.green == 0 && bg16.blue == 0 && bg16.alpha == 0,
          "16bpc 空文档输出透明背景");

    // ---- T2.5：多图层文档渲染（背景 + 底层红 + 顶层绿 + 隐藏层黄）----
    {
        aerig::RigDocument layeredDoc;
        layeredDoc.color = {0.0f, 0.0f, 1.0f, 1.0f}; // 纯蓝背景

        aerig::ImageLayer redLayer;
        redLayer.id = 1;
        redLayer.name = "red_bottom";
        redLayer.width = 4;
        redLayer.height = 4;
        redLayer.position = {1.0f, 1.0f}; // 覆盖 x=1..4, y=1..4
        redLayer.visible = true;
        redLayer.opacity = 1.0f;
        redLayer.rgbaPixels.resize(4u * 4u * 4u);
        for (size_t i = 0; i < 16; ++i)
        {
            redLayer.rgbaPixels[i * 4 + 0] = 255;
            redLayer.rgbaPixels[i * 4 + 1] = 0;
            redLayer.rgbaPixels[i * 4 + 2] = 0;
            redLayer.rgbaPixels[i * 4 + 3] = 255;
        }

        aerig::ImageLayer greenLayer;
        greenLayer.id = 2;
        greenLayer.name = "green_top";
        greenLayer.width = 4;
        greenLayer.height = 4;
        greenLayer.position = {3.0f, 3.0f}; // 覆盖 x=3..6, y=3..6（与红层在 (3..4, 3..4) 重叠）
        greenLayer.visible = true;
        greenLayer.opacity = 1.0f;
        greenLayer.rgbaPixels.resize(4u * 4u * 4u);
        for (size_t i = 0; i < 16; ++i)
        {
            greenLayer.rgbaPixels[i * 4 + 0] = 0;
            greenLayer.rgbaPixels[i * 4 + 1] = 255;
            greenLayer.rgbaPixels[i * 4 + 2] = 0;
            greenLayer.rgbaPixels[i * 4 + 3] = 255;
        }

        aerig::ImageLayer hiddenLayer;
        hiddenLayer.id = 3;
        hiddenLayer.name = "hidden_yellow";
        hiddenLayer.width = 8;
        hiddenLayer.height = 8;
        hiddenLayer.position = {0.0f, 0.0f};
        hiddenLayer.visible = false; // 隐藏层不应渲染
        hiddenLayer.opacity = 1.0f;
        hiddenLayer.rgbaPixels.assign(8u * 8u * 4u, 255);

        layeredDoc.layers = {redLayer, greenLayer, hiddenLayer};
        const auto serializedLayered = aerig::SerializeDocument(layeredDoc);
        Check(serializedLayered.has_value(), "多图层核心文档序列化成功");
        PF_Handle flatLayered = FakeNewHandle(static_cast<A_u_longlong>(serializedLayered->size()));
        WriteBytesToHandle(flatLayered, serializedLayered->data(), serializedLayered->size());

        // 模拟 AE 打开/同步多图层工程：SEQUENCE_RESETUP 把扁平数据解包为非扁平句柄
        host.ResetInOut();
        host.in.sequence_data = flatLayered;
        Check(host.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "多图层文档 SEQUENCE_RESETUP 成功");
        PF_Handle unflatLayered = host.out.sequence_data;
        Check(unflatLayered != nullptr && unflatLayered != flatLayered, "SEQUENCE_RESETUP 生成非扁平句柄");
        FakeDisposeHandle(flatLayered);

        PixelBuffer8 renderLayered;
        PrepareWorld8(renderLayered, 8, 8);
        host.outputWorld = renderLayered.world;
        host.ResetInOut();
        host.in.sequence_data = unflatLayered;
        host.out.sequence_data = unflatLayered;
        Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "多图层文档 RENDER 返回成功");

        const PF_Pixel& pBg = renderLayered.pixels[0 * 8 + 0];       // (0,0) 纯蓝背景
        const PF_Pixel& pRed = renderLayered.pixels[2 * 8 + 2];      // (2,2) 仅红层
        const PF_Pixel& pOverlap = renderLayered.pixels[3 * 8 + 3];  // (3,3) 绿层盖在红层之上
        const PF_Pixel& pGreen = renderLayered.pixels[5 * 8 + 5];    // (5,5) 仅绿层
        Check(pBg.red == 0 && pBg.green == 0 && pBg.blue == 255, "多图层渲染：背景为蓝色且隐藏层未绘制");
        Check(pRed.red == 255 && pRed.green == 0 && pRed.blue == 0, "多图层渲染：底层红色图层位置准确");
        Check(pOverlap.red == 0 && pOverlap.green == 255 && pOverlap.blue == 0, "多图层渲染：顶层绿色正确遮挡底层红色");
        Check(pGreen.red == 0 && pGreen.green == 255 && pGreen.blue == 0, "多图层渲染：顶层绿色图层位置准确");

        host.ResetInOut();
        host.in.sequence_data = unflatLayered;
        Check(host.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "多图层文档句柄释放成功");
    }

    // ---- T4.3 AE 时间轴同步播放：t=0.0s 与 t=0.5s 渲染出随骨骼动画位移的蒙皮图层 ----
    {
        aerig::RigDocument animDoc;
        animDoc.color = {0.0f, 0.0f, 0.0f, 1.0f}; // 纯黑背景
        aerig::ImageLayer redBox;
        redBox.id = 1;
        redBox.name = "moving_red";
        redBox.width = 4;
        redBox.height = 4;
        redBox.position = {0.0f, 2.0f};
        redBox.rgbaPixels.resize(4u * 4u * 4u);
        for (std::size_t i = 0; i < 16; ++i)
        {
            redBox.rgbaPixels[i * 4 + 0] = 255;
            redBox.rgbaPixels[i * 4 + 1] = 0;
            redBox.rgbaPixels[i * 4 + 2] = 0;
            redBox.rgbaPixels[i * 4 + 3] = 255;
        }
        animDoc.layers = {redBox};

        aerig::Bone mover;
        mover.id = 1;
        mover.name = "mover";
        mover.bindTransform.translation = {0.0f, 0.0f};
        mover.length = 4.0f;
        animDoc.bones = {mover};

        aerig::Mesh m;
        m.name = "box_mesh";
        m.layerId = 1;
        m.hullVertexCount = 4;
        m.vertices.resize(4);
        m.vertices[0] = {{0.0f, 2.0f}, {0.0f, 0.0f}, {{{1, 1.0f}}}};
        m.vertices[1] = {{4.0f, 2.0f}, {1.0f, 0.0f}, {{{1, 1.0f}}}};
        m.vertices[2] = {{4.0f, 6.0f}, {1.0f, 1.0f}, {{{1, 1.0f}}}};
        m.vertices[3] = {{0.0f, 6.0f}, {0.0f, 1.0f}, {{{1, 1.0f}}}};
        m.triangleIndices = {0, 1, 2, 0, 2, 3};
        animDoc.meshes = {m};

        aerig::AnimationClip clip;
        clip.name = "slide";
        clip.durationSeconds = 1.0;
        aerig::BoneAnimationTrack tr;
        tr.boneId = 1;
        tr.translation.x = {
            {0.0, 0.0f, {aerig::AnimationInterpolation::Linear}},
            {0.5, 8.0f, {aerig::AnimationInterpolation::Linear}},
        };
        clip.boneTracks = {tr};
        animDoc.animations = {clip};
        animDoc.activeAnimationIndex = 0;
        animDoc.loopAnimation = true;

        const auto serAnim = aerig::SerializeDocument(animDoc);
        Check(serAnim.has_value(), "T4.3 动画文档序列化成功");
        PF_Handle flatAnim = FakeNewHandle(static_cast<A_u_longlong>(serAnim->size()));
        WriteBytesToHandle(flatAnim, serAnim->data(), serAnim->size());
        host.ResetInOut();
        host.in.sequence_data = flatAnim;
        Check(host.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "T4.3 动画文档 RESETUP 成功");
        PF_Handle unflatAnim = host.out.sequence_data;
        FakeDisposeHandle(flatAnim);

        // 帧 0 (t=0.0s)：红色方块在 x=[0..4]
        PixelBuffer8 frame0;
        PrepareWorld8(frame0, 16, 8);
        host.outputWorld = frame0.world;
        host.ResetInOut();
        host.in.sequence_data = unflatAnim;
        host.out.sequence_data = unflatAnim;
        host.in.current_time = 0;
        host.in.time_scale = 30;
        Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "T4.3 帧 0 渲染成功");
        Check(frame0.pixels[4 * 16 + 2].red == 255 && frame0.pixels[4 * 16 + 10].red == 0,
              "T4.3 帧 0：红色蒙皮方块位于左侧 (x=2)");

        // 帧 15 (t=0.5s)：红色方块向右平移 8px -> x=[8..12]
        PixelBuffer8 frame15;
        PrepareWorld8(frame15, 16, 8);
        host.outputWorld = frame15.world;
        host.ResetInOut();
        host.in.sequence_data = unflatAnim;
        host.out.sequence_data = unflatAnim;
        host.in.current_time = 15;
        host.in.time_scale = 30;
        Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "T4.3 帧 15 (0.5s) 渲染成功");
        Check(frame15.pixels[4 * 16 + 2].red == 0 && frame15.pixels[4 * 16 + 10].red == 255,
              "T4.3 帧 15 (0.5s)：红色蒙皮方块随 AE 时间轴同步移动至右侧 (x=10)");

        host.ResetInOut();
        host.in.sequence_data = unflatAnim;
        Check(host.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "T4.3 动画文档句柄释放成功");

        // Bake a quick translation before handing the document to the AE render entry point.
        auto physicsDoc = animDoc;
        physicsDoc.loopAnimation = false;
        physicsDoc.animations[0].boneTracks[0].translation.x[0].outgoing.interpolation =
            aerig::AnimationInterpolation::Hold;
        physicsDoc.physicsConstraints = {{.boneId = 1, .translateX = true, .rotate = false, .inertia = 1.0f}};
        const auto physicsCache = aerig::BakePhysicsClip(physicsDoc, 0);
        Check(physicsCache.has_value(), "T6.1 预模拟骨骼物理成功");
        physicsDoc.physicsCaches = {std::make_shared<const aerig::PhysicsClipCache>(*physicsCache)};
        const auto serPhysics = aerig::SerializeDocument(physicsDoc);
        Check(serPhysics.has_value(), "T6.1 物理缓存序列化成功");
        PF_Handle flatPhysics = FakeNewHandle(static_cast<A_u_longlong>(serPhysics->size()));
        WriteBytesToHandle(flatPhysics, serPhysics->data(), serPhysics->size());
        host.ResetInOut();
        host.in.sequence_data = flatPhysics;
        Check(host.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "T6.1 物理文档 RESETUP 成功");
        PF_Handle unflatPhysics = host.out.sequence_data;
        FakeDisposeHandle(flatPhysics);
        PixelBuffer8 physicsFrame;
        PrepareWorld8(physicsFrame, 16, 8);
        host.outputWorld = physicsFrame.world;
        for (const int frame : {29, 15, 29})
        {
            host.ResetInOut();
            host.in.sequence_data = unflatPhysics;
            host.out.sequence_data = unflatPhysics;
            host.in.current_time = frame;
            host.in.time_scale = 30;
            Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "T6.1 物理帧渲染成功");
            Check(physicsFrame.pixels[4 * 16 + 2].red == (frame == 15 ? 255 : 0) &&
                      physicsFrame.pixels[4 * 16 + 10].red == (frame == 15 ? 0 : 255),
                  "T6.1 缓存重现惯性拖尾和回弹，结果与 AE 取帧顺序无关");
        }
        host.ResetInOut();
        host.in.sequence_data = unflatPhysics;
        Check(host.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "T6.1 物理文档句柄释放成功");

        // A sway-only rig still advances with AE time, even when frames are requested out of order.
        animDoc.animations.clear();
        animDoc.bones[0].bindTransform.translation = {4.0f, 4.0f};
        auto& sway = animDoc.swayConstraints.emplace_back();
        sway.boneIds = {1};
        sway.frequencyHz = 0.5f;
        sway.motion = aerig::SwayMotion::JointOrbit;
        sway.distanceRatio = 0.5f;
        sway.roundness = 0.0f;
        sway.rootAmplitudeRatio = 1.0f;
        sway.fixRoot = false;
        sway.phaseLagRadians = 0.0f;
        sway.noiseStrength = 0.0f;
        sway.delaySecondsPerBone = 0.0f;
        const auto serSway = aerig::SerializeDocument(animDoc);
        Check(serSway.has_value(), "T5.1 飘动文档序列化成功");
        PF_Handle flatSway = FakeNewHandle(static_cast<A_u_longlong>(serSway->size()));
        WriteBytesToHandle(flatSway, serSway->data(), serSway->size());
        host.ResetInOut();
        host.in.sequence_data = flatSway;
        Check(host.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "T5.1 飘动文档 RESETUP 成功");
        PF_Handle unflatSway = host.out.sequence_data;
        FakeDisposeHandle(flatSway);

        PixelBuffer8 swayFrame;
        PrepareWorld8(swayFrame, 16, 8);
        host.outputWorld = swayFrame.world;
        for (const int frame : {15, 0, 15})
        {
            host.ResetInOut();
            host.in.sequence_data = unflatSway;
            host.out.sequence_data = unflatSway;
            host.in.current_time = frame;
            host.in.time_scale = 30;
            Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "T5.1 飘动帧渲染成功");
            Check(swayFrame.pixels[3 * 16 + 2].red == (frame == 0 ? 255 : 0) &&
                      swayFrame.pixels[7 * 16 + 2].red == (frame == 0 ? 0 : 255),
                  "T5.1 无动画段时蒙皮随 AE 时间摆动，且与渲染顺序无关");
        }
        host.ResetInOut();
        host.in.sequence_data = unflatSway;
        Check(host.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "T5.1 飘动文档句柄释放成功");
    }

    // ---- T8.2：SmartFX（PreRender + SmartRender）、32bpc 浮点输出、1/2 降分辨率、ROI 分块与并发 MFR ----
    {
        aerig::RigDocument smartDoc;
        aerig::ImageLayer rectLayer;
        rectLayer.id = 1;
        rectLayer.name = "RightHalfRed";
        rectLayer.width = 4;
        rectLayer.height = 4;
        rectLayer.position = {8.0f, 0.0f}; // 在 16x8 画布中覆盖 x=[8..12), y=[0..4)
        rectLayer.rgbaPixels.resize(4u * 4u * 4u);
        for (size_t i = 0; i < 16; ++i)
        {
            rectLayer.rgbaPixels[i * 4 + 0] = 255;
            rectLayer.rgbaPixels[i * 4 + 1] = 0;
            rectLayer.rgbaPixels[i * 4 + 2] = 0;
            rectLayer.rgbaPixels[i * 4 + 3] = 255;
        }
        smartDoc.layers.push_back(std::move(rectLayer));

        // 挂一个带动画/飘动的数据检查 MFR 并发 32bpc SmartRender 安全性
        smartDoc.bones = {{1, "Root", aerig::kNoBone, {{8.0f, 2.0f}}, 4.0f}};
        aerig::AnimationClip clip;
        clip.name = "idle";
        clip.durationSeconds = 1.0;
        smartDoc.animations = {clip};

        PF_Handle flatSmart = FakeNewHandle(0);
        WriteCoreDoc(flatSmart, smartDoc);
        host.ResetInOut();
        host.in.sequence_data = flatSmart;
        Check(host.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "T8.2 SmartFX 文档 RESETUP 成功");
        PF_Handle unflatSmart = host.out.sequence_data;
        FakeDisposeHandle(flatSmart);

        // 1) 8bpc / 16bpc / 32bpc 全幅 SmartRender (16x8)
        auto runSmartFrame = [&](short bitdepth,
                                 A_long canvasW,
                                 A_long canvasH,
                                 A_long maxW,
                                 A_long maxH,
                                 PF_LRect resRect,
                                 PF_EffectWorld* outWorld,
                                 double timeSec) -> PF_Err {
            FakeHost h = host;
            h.ResetInOut();
            h.in.sequence_data = unflatSmart;
            h.in.width = canvasW;
            h.in.height = canvasH;
            h.in.downsample_x = {maxW, static_cast<A_u_long>(canvasW)};
            h.in.downsample_y = {maxH, static_cast<A_u_long>(canvasH)};
            h.in.time_scale = 1000;
            h.in.current_time = static_cast<A_long>(std::llround(timeSec * 1000.0));

            g_smartCheckoutResult = PF_CheckoutResult{};
            g_smartCheckoutResult.result_rect = resRect;
            g_smartCheckoutResult.max_result_rect = {0, 0, maxW, maxH};
            g_smartCheckoutResult.ref_width = canvasW;
            g_smartCheckoutResult.ref_height = canvasH;

            PF_PreRenderInput preIn{};
            preIn.output_request.rect = resRect;
            preIn.bitdepth = bitdepth;
            PF_PreRenderOutput preOut{};
            PF_PreRenderCallbacks preCb{};
            preCb.checkout_layer = &FakeSmartCheckoutLayer;
            PF_PreRenderExtra preExtra{&preIn, &preOut, &preCb};

            PF_Err err = h.Call(PF_Cmd_SMART_PRE_RENDER, &preExtra);
            if (err != PF_Err_NONE)
            {
                return err;
            }

            g_smartOutputWorld = outWorld;
            PF_SmartRenderInput srIn{};
            srIn.output_request.rect = resRect;
            srIn.bitdepth = bitdepth;
            srIn.pre_render_data = preOut.pre_render_data;
            PF_SmartRenderCallbacks srCb{
                &FakeSmartCheckoutLayerPixels,
                &FakeSmartCheckinLayerPixels,
                &FakeSmartCheckoutOutput,
            };
            PF_SmartRenderExtra srExtra{&srIn, &srCb};
            err = h.Call(PF_Cmd_SMART_RENDER, &srExtra);
            if (preOut.delete_pre_render_data_func != nullptr && preOut.pre_render_data != nullptr)
            {
                preOut.delete_pre_render_data_func(preOut.pre_render_data);
            }
            return err;
        };

        PixelBuffer8 smart8;
        PrepareWorld8(smart8, 16, 8);
        Check(runSmartFrame(8, 16, 8, 16, 8, {0, 0, 16, 8}, &smart8.world, 0.0) == PF_Err_NONE,
              "T8.2 SmartRender 8bpc 成功");
        Check(smart8.pixels[1 * 16 + 10].red == 255 && smart8.pixels[1 * 16 + 10].alpha == 255 &&
                  smart8.pixels[1 * 16 + 2].alpha == 0,
              "T8.2 SmartRender 8bpc 输出坐标与透明通道正确");

        PixelBuffer16 smart16;
        PrepareWorld16(smart16, 16, 8);
        Check(runSmartFrame(16, 16, 8, 16, 8, {0, 0, 16, 8}, &smart16.world, 0.0) == PF_Err_NONE,
              "T8.2 SmartRender 16bpc 成功");
        Check(smart16.pixels[1 * 16 + 10].red == PF_MAX_CHAN16 && smart16.pixels[1 * 16 + 2].alpha == 0,
              "T8.2 SmartRender 16bpc 输出值精确");

        PixelBuffer32 smart32;
        PrepareWorld32(smart32, 16, 8);
        Check(runSmartFrame(32, 16, 8, 16, 8, {0, 0, 16, 8}, &smart32.world, 0.0) == PF_Err_NONE,
              "T8.2 SmartRender 32bpc 浮点成功");
        Check(std::fabs(smart32.pixels[1 * 16 + 10].red - 1.0f) < 1e-4f &&
                  std::fabs(smart32.pixels[1 * 16 + 10].alpha - 1.0f) < 1e-4f &&
                  std::fabs(smart32.pixels[1 * 16 + 2].alpha) < 1e-6f,
              "T8.2 SmartRender 32bpc 浮点像素值精确为 1.0/0.0");

        // 2) 1/2 降分辨率（16x8 -> 8x4）：画布 x=[8..12), y=[0..4) 应缩放落到 x=[4..6), y=[0..2)
        PixelBuffer32 ds32;
        PrepareWorld32(ds32, 8, 4);
        Check(runSmartFrame(32, 16, 8, 8, 4, {0, 0, 8, 4}, &ds32.world, 0.0) == PF_Err_NONE,
              "T8.2 1/2 降分辨率 32bpc SmartRender 成功");
        Check(std::fabs(ds32.pixels[0 * 8 + 5].red - 1.0f) < 1e-4f &&
                  std::fabs(ds32.pixels[0 * 8 + 1].alpha) < 1e-6f,
              "T8.2 1/2 降分辨率缩放映射位置准确");

        // 3) 局部 ROI 裁切块（右半 4x4，origin_x=4）：红色区域在局部 ROI x=1 处
        PixelBuffer32 roi32;
        PrepareWorld32(roi32, 4, 4, 4, 0);
        Check(runSmartFrame(32, 16, 8, 8, 4, {4, 0, 8, 4}, &roi32.world, 0.0) == PF_Err_NONE,
              "T8.2 SmartFX 局部 ROI 分块渲染成功");
        Check(std::fabs(roi32.pixels[0 * 4 + 1].red - 1.0f) < 1e-4f &&
                  std::fabs(roi32.pixels[3 * 4 + 1].alpha) < 1e-6f,
              "T8.2 SmartFX 局部 ROI 分块偏移映射与完整帧严格一致");

        // 4) 4 线程并发 MFR SmartRender (32bpc)
        bool mfrAllOk = true;
        std::mutex mfrOkMutex;
        std::vector<std::thread> workers;
        workers.reserve(4);
        for (int tid = 0; tid < 4; ++tid)
        {
            workers.emplace_back([&, tid]() {
                PixelBuffer32 buf;
                PrepareWorld32(buf, 16, 8);
                const PF_Err err =
                    runSmartFrame(32, 16, 8, 16, 8, {0, 0, 16, 8}, &buf.world, tid * 0.25);
                const bool pxOk = (err == PF_Err_NONE) &&
                                  (std::fabs(buf.pixels[1 * 16 + 10].red - 1.0f) < 1e-4f) &&
                                  (std::fabs(buf.pixels[1 * 16 + 2].alpha) < 1e-6f);
                if (!pxOk)
                {
                    std::lock_guard<std::mutex> lock(mfrOkMutex);
                    mfrAllOk = false;
                }
            });
        }
        for (auto& t : workers)
        {
            t.join();
        }
        Check(mfrAllOk, "T8.2 4 线程并发 MFR SmartRender (32bpc) 无竞争且结果一致");

        // 5) T9.1：启用临时 LZ4 预渲染磁盘缓存后，验证 SmartRender 在 32bpc / 1/2 降采样与子帧回退均输出准确
        {
            const std::filesystem::path simCacheDir =
                std::filesystem::temp_directory_path() / "ae_rig_host_sim_cache";
            aerig::render::ClearAllFrameCaches(simCacheDir);
            SetEnvironmentVariableA("AE_RIG_CACHE_DIR", simCacheDir.string().c_str());

            const aerig::render::FrameCacheSpec simSpec =
                aerig::render::BuildFrameCacheSpec(smartDoc, 0, 16, 8, 10.0);
            std::string preErr;
            const bool bakedCache =
                aerig::render::PreRenderClipToCache(smartDoc, simSpec, {}, nullptr, &preErr, simCacheDir);
            Check(bakedCache, "T9.1 预渲染 LZ4 缓存成功写入");
            Check(aerig::render::InspectFrameCache(simSpec, std::nullopt, simCacheDir).status ==
                      aerig::render::FrameCacheStatus::Valid,
                  "T9.1 预渲染缓存校验为 Valid");

            // FakeHost time_scale=1000, time_step=100 -> 10 fps 整帧命中缓存
            auto runSmartWithFps = [&](A_long curTime, A_long step, A_long scale, short bpc,
                                       A_long outW, A_long outH, PF_EffectWorld* w) -> PF_Err {
                FakeHost h = host;
                h.ResetInOut();
                h.in.sequence_data = unflatSmart;
                h.in.width = 16;
                h.in.height = 8;
                h.in.downsample_x = {outW, 16u};
                h.in.downsample_y = {outH, 8u};
                h.in.time_scale = scale;
                h.in.time_step = step;
                h.in.current_time = curTime;

                g_smartCheckoutResult = PF_CheckoutResult{};
                g_smartCheckoutResult.result_rect = {0, 0, outW, outH};
                g_smartCheckoutResult.max_result_rect = {0, 0, outW, outH};
                g_smartCheckoutResult.ref_width = 16;
                g_smartCheckoutResult.ref_height = 8;

                PF_PreRenderInput preIn{};
                preIn.output_request.rect = {0, 0, outW, outH};
                preIn.bitdepth = bpc;
                PF_PreRenderOutput preOut{};
                PF_PreRenderCallbacks preCb{&FakeSmartCheckoutLayer, nullptr};
                PF_PreRenderExtra preExtra{&preIn, &preOut, &preCb};
                if (h.Call(PF_Cmd_SMART_PRE_RENDER, &preExtra) != PF_Err_NONE)
                {
                    return PF_Err_INTERNAL_STRUCT_DAMAGED;
                }
                g_smartOutputWorld = w;
                PF_SmartRenderInput srIn{};
                srIn.output_request.rect = {0, 0, outW, outH};
                srIn.bitdepth = bpc;
                srIn.pre_render_data = preOut.pre_render_data;
                PF_SmartRenderCallbacks srCb{
                    &FakeSmartCheckoutLayerPixels, &FakeSmartCheckinLayerPixels, &FakeSmartCheckoutOutput};
                PF_SmartRenderExtra srExtra{&srIn, &srCb};
                const PF_Err err = h.Call(PF_Cmd_SMART_RENDER, &srExtra);
                if (preOut.delete_pre_render_data_func != nullptr && preOut.pre_render_data != nullptr)
                {
                    preOut.delete_pre_render_data_func(preOut.pre_render_data);
                }
                return err;
            };

            PixelBuffer32 cacheFull32;
            PrepareWorld32(cacheFull32, 16, 8);
            Check(runSmartWithFps(200, 100, 1000, 32, 16, 8, &cacheFull32.world) == PF_Err_NONE,
                  "T9.1 命中 LZ4 缓存全幅 32bpc SmartRender 成功");
            Check(std::fabs(cacheFull32.pixels[1 * 16 + 10].red - 1.0f) < 1e-4f &&
                      std::fabs(cacheFull32.pixels[1 * 16 + 2].alpha) < 1e-6f,
                  "T9.1 命中 LZ4 缓存全幅 32bpc 输出精确");

            PixelBuffer32 cacheDs32;
            PrepareWorld32(cacheDs32, 8, 4);
            Check(runSmartWithFps(200, 100, 1000, 32, 8, 4, &cacheDs32.world) == PF_Err_NONE,
                  "T9.1 命中 LZ4 缓存 1/2 降分辨率 SmartRender 成功");
            Check(std::fabs(cacheDs32.pixels[0 * 8 + 5].red - 1.0f) < 1e-4f &&
                      std::fabs(cacheDs32.pixels[0 * 8 + 1].alpha) < 1e-6f,
                  "T9.1 命中 LZ4 缓存 1/2 降分辨率缩放出图精确");

            // 运动模糊子帧（t = 0.05s @ 10 fps -> 第 0.5 帧）自动回退实时渲染
            PixelBuffer32 cacheSub32;
            PrepareWorld32(cacheSub32, 16, 8);
            Check(runSmartWithFps(50, 100, 1000, 32, 16, 8, &cacheSub32.world) == PF_Err_NONE,
                  "T9.1 运动模糊子帧回退实时 SmartRender 成功");
            Check(std::fabs(cacheSub32.pixels[1 * 16 + 10].red - 1.0f) < 1e-4f,
                  "T9.1 运动模糊子帧回退实时渲染输出正确");

            SetEnvironmentVariableA("AE_RIG_CACHE_DIR", nullptr);
            Check(aerig::render::ClearAllFrameCaches(simCacheDir) > 0u, "T9.1 清理临时缓存释放字节 > 0");
        }

        host.ResetInOut();
        host.in.sequence_data = unflatSmart;
        Check(host.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "T8.2 SmartFX 文档句柄释放成功");
    }

    // ---- 未知版本 -> 安全回退默认色 ----
    {
        FakeLegacyDoc futureDoc;
        futureDoc.version = 999;
        futureDoc.color[0] = 0.0f;
        futureDoc.color[1] = 1.0f;
        futureDoc.color[2] = 0.0f;
        PF_Handle futureHandle = FakeNewHandle(sizeof(futureDoc));
        WriteBytesToHandle(futureHandle, &futureDoc, sizeof(futureDoc));

        PixelBuffer8 renderFuture;
        PrepareWorld8(renderFuture, 8, 8);
        host.outputWorld = renderFuture.world;
        host.ResetInOut();
        host.in.sequence_data = futureHandle;
        host.out.sequence_data = futureHandle;
        Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "版本号不认识时 RENDER 不报错");
        Check(renderFuture.pixels[0].alpha == 0, "版本号不认识时安全回退透明背景");
        FakeDisposeHandle(futureHandle);
    }

    // ---- 按钮点击路径：打开编辑器的模态窗口 ----
    {
        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_MS", "900");

        PF_UserChangedParamExtra extra = {};
        extra.param_index = 1; // ae/RigPlugin.h 里的 RIG_OPEN_EDITOR

        host.ResetInOut();
        host.in.sequence_data = sequenceHandle;
        host.out.sequence_data = sequenceHandle;

        const auto started = std::chrono::steady_clock::now();
        const PF_Err buttonErr = host.Call(PF_Cmd_USER_CHANGED_PARAM, &extra);
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - started)
                                   .count();

        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_MS", nullptr);

        Check(buttonErr == PF_Err_NONE, "按钮点击（USER_CHANGED_PARAM）返回成功");
        Check(elapsedMs >= 700, "编辑器窗口确实打开过（耗时 >= 0.7 秒）");

        MSG quitMessage = {};
        const bool hasPendingQuit = PeekMessageW(&quitMessage, nullptr, WM_QUIT, WM_QUIT, PM_NOREMOVE) != FALSE;
        Check(!hasPendingQuit, "编辑器关闭后没有残留 WM_QUIT（否则宿主 AE 会直接退出）");
    }

    // ---- T0.4 + T2.5：保存并关闭 → 写回 ARIG v2 + 版本号 +1 + 请求重渲染 ----
    {
        host.params[2].u.sd.value = 7;
        host.params[2].uu.change_flags = 0;

        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_MS", "700");
        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_APPLY", "1");
        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_COLOR", "0,1,0,1");

        PF_UserChangedParamExtra extra = {};
        extra.param_index = 1;

        host.ResetInOut();
        host.in.sequence_data = sequenceHandle;
        host.out.sequence_data = sequenceHandle;

        const PF_Err applyErr = host.Call(PF_Cmd_USER_CHANGED_PARAM, &extra);

        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_MS", nullptr);
        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_APPLY", nullptr);
        SetEnvironmentVariableA("AE_RIG_EDITOR_AUTOCLOSE_COLOR", nullptr);

        Check(applyErr == PF_Err_NONE, "保存并关闭返回成功");
        Check((host.out.out_flags & PF_OutFlag_FORCE_RERENDER) != 0, "保存后请求 AE 重渲染");

        // 通过 GET_FLATTENED_SEQUENCE_DATA 验证原地写回的结果
        host.ResetInOut();
        host.in.sequence_data = sequenceHandle;
        Check(host.Call(PF_Cmd_GET_FLATTENED_SEQUENCE_DATA) == PF_Err_NONE, "应用后扁平化成功");
        PF_Handle flatApplied = host.out.sequence_data;
        const auto afterApply = ReadCoreDoc(flatApplied);
        FakeDisposeHandle(flatApplied);

        Check(afterApply.document.has_value() && afterApply.document->color.r == 0.0f &&
                  afterApply.document->color.g == 1.0f && afterApply.document->color.b == 0.0f,
              "编辑器的颜色被原地写回非扁平文档（绿色）");
        Check(host.params[2].u.sd.value == 8, "隐藏版本号 +1（7 -> 8）");
        Check((host.params[2].uu.change_flags & PF_ChangeFlag_CHANGED_VALUE) != 0,
              "版本号参数被标记为已改变（AE 会重渲染）");
        PixelBuffer8 rendered;
        PrepareWorld8(rendered, 8, 8);
        host.outputWorld = rendered.world;
        host.ResetInOut();
        host.in.sequence_data = sequenceHandle;
        host.out.sequence_data = sequenceHandle;
        Check(host.Call(PF_Cmd_RENDER) == PF_Err_NONE, "应用后 RENDER 返回成功");
        const PF_Pixel& appliedBg = rendered.pixels[0];
        Check(appliedBg.red == 0 && appliedBg.green == 255 && appliedBg.blue == 0,
              "应用后渲染背景变成新颜色（绿色）");
    }

    // ---- T0.5 + T2.5：文档持久化往返（GET_FLATTENED -> 保存字节 -> 新宿主 SEQUENCE_RESETUP -> RENDER）----
    {
        host.ResetInOut();
        host.in.sequence_data = sequenceHandle;
        Check(host.Call(PF_Cmd_GET_FLATTENED_SEQUENCE_DATA) == PF_Err_NONE, "保存前 GET_FLATTENED_SEQUENCE_DATA 成功");
        PF_Handle savedFlat = host.out.sequence_data;
        const size_t savedSize = static_cast<size_t>(FakeGetHandleSize(savedFlat));
        std::vector<unsigned char> savedBytes(savedSize);
        if (savedSize > 0)
        {
            std::memcpy(savedBytes.data(), FakeLockHandle(savedFlat), savedSize);
        }
        FakeUnlockHandle(savedFlat);
        FakeDisposeHandle(savedFlat);

        Check(savedSize == 132 && savedBytes[0] == 'A' && savedBytes[1] == 'R' && savedBytes[2] == 'I' &&
                  savedBytes[3] == 'G' && savedBytes[4] == aerig::kDocumentFormatVersion,
              "导出的扁平 Sequence Data 为 ARIG v24 格式");

        FakeHost host2;
        host2.effectMain = host.effectMain;
        PF_Handle incomingFlat = FakeNewHandle(static_cast<A_u_longlong>(savedSize));
        WriteBytesToHandle(incomingFlat, savedBytes.data(), savedSize);

        host2.ResetInOut();
        host2.in.sequence_data = incomingFlat;
        Check(host2.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "重开工程后 SEQUENCE_RESETUP 成功");
        PF_Handle reloaded = host2.out.sequence_data;
        FakeDisposeHandle(incomingFlat);

        PixelBuffer8 reloadedPixels;
        PrepareWorld8(reloadedPixels, 8, 8);
        host2.outputWorld = reloadedPixels.world;
        host2.ResetInOut();
        host2.in.sequence_data = reloaded;
        host2.out.sequence_data = reloaded;
        Check(host2.Call(PF_Cmd_RENDER) == PF_Err_NONE, "重开工程后 RENDER 成功");
        const PF_Pixel& reloadedBg = reloadedPixels.pixels[0];
        Check(reloadedBg.red == 0 && reloadedBg.green == 255 && reloadedBg.blue == 0,
              "重开工程后渲染出保存的颜色（绿色背景）");
        Check(g_handleSizes.count(reloaded) == 1, "重开工程的文档句柄独立存在");

        host2.ResetInOut();
        host2.in.sequence_data = reloaded;
        Check(host2.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "重开工程的文档句柄被正确释放");
    }

    // ---- T0.5 + T2.5：旧版 24 字节 v0/v1 数据在 RESETUP 自动解包并升级到 ARIG v2 ----
    {
        FakeHost hostOld;
        hostOld.effectMain = host.effectMain;

        // 旧版 24 字节 v1（保留紫色）
        FakeLegacyDoc legacyV1;
        legacyV1.version = 1;
        legacyV1.color[0] = 0.5f;
        legacyV1.color[1] = 0.0f;
        legacyV1.color[2] = 0.5f;
        legacyV1.color[3] = 1.0f;
        PF_Handle oldV1Flat = FakeNewHandle(sizeof(legacyV1));
        WriteBytesToHandle(oldV1Flat, &legacyV1, sizeof(legacyV1));

        hostOld.ResetInOut();
        hostOld.in.sequence_data = oldV1Flat;
        Check(hostOld.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "旧版 24 字节 v1 RESETUP 成功");
        PF_Handle oldV1Unflat = hostOld.out.sequence_data;
        FakeDisposeHandle(oldV1Flat);

        hostOld.ResetInOut();
        hostOld.in.sequence_data = oldV1Unflat;
        Check(hostOld.Call(PF_Cmd_GET_FLATTENED_SEQUENCE_DATA) == PF_Err_NONE, "旧版 v1 升级后扁平化成功");
        PF_Handle upgradedV1Flat = hostOld.out.sequence_data;
        const auto upgradedV1 = ReadCoreDoc(upgradedV1Flat);
        FakeDisposeHandle(upgradedV1Flat);

        Check(upgradedV1.document.has_value() && upgradedV1.document->color.r == 0.5f &&
                  upgradedV1.document->color.g == 0.0f && upgradedV1.document->color.b == 0.5f,
              "旧版 24 字节 v1 升级到 ARIG v2 且保留原有颜色");

        hostOld.ResetInOut();
        hostOld.in.sequence_data = oldV1Unflat;
        Check(hostOld.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "旧版 v1 句柄释放成功");

        // 旧版 24 字节 v0（没有可保留的颜色，恢复默认透明背景）
        FakeLegacyDoc legacyV0;
        legacyV0.version = 0;
        PF_Handle oldV0Flat = FakeNewHandle(sizeof(legacyV0));
        WriteBytesToHandle(oldV0Flat, &legacyV0, sizeof(legacyV0));

        hostOld.ResetInOut();
        hostOld.in.sequence_data = oldV0Flat;
        Check(hostOld.Call(PF_Cmd_SEQUENCE_RESETUP) == PF_Err_NONE, "旧版 24 字节 v0 RESETUP 成功");
        PF_Handle oldV0Unflat = hostOld.out.sequence_data;
        FakeDisposeHandle(oldV0Flat);

        hostOld.ResetInOut();
        hostOld.in.sequence_data = oldV0Unflat;
        Check(hostOld.Call(PF_Cmd_GET_FLATTENED_SEQUENCE_DATA) == PF_Err_NONE, "旧版 v0 升级后扁平化成功");
        PF_Handle upgradedV0Flat = hostOld.out.sequence_data;
        const auto upgradedV0 = ReadCoreDoc(upgradedV0Flat);
        FakeDisposeHandle(upgradedV0Flat);

        Check(upgradedV0.document.has_value() && upgradedV0.document->version == aerig::kDocumentVersion,
              "旧版 24 字节 v0 升级到当前 ARIG v2");

        hostOld.ResetInOut();
        hostOld.in.sequence_data = oldV0Unflat;
        Check(hostOld.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "旧版 v0 句柄释放成功");
    }
    // ---- SEQUENCE_SETDOWN：释放句柄 ----
    host.ResetInOut();
    host.in.sequence_data = sequenceHandle;
    Check(host.Call(PF_Cmd_SEQUENCE_SETDOWN) == PF_Err_NONE, "SEQUENCE_SETDOWN 返回成功");
    Check(g_handleSizes.empty(), "SEQUENCE_SETDOWN 释放了文档句柄（无泄漏）");

    if (g_failures > 0)
    {
        std::printf("\n结果: %d 项失败\n", g_failures);
        return 1;
    }

    std::printf("\n结果: 全部通过\n");
    return 0;
}
