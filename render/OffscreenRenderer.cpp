// 离屏 D3D11 渲染器实现（T0.6）。
//
// 流程：D3D11 设备（硬件，失败退回 WARP）→ 把内嵌 PNG 解码成纹理 →
// 清屏成背景色 → 在画面中央按比例画一个带纹理的三角形 → CopyResource 到 staging
// 纹理并 Map 读回 RGBA8 → 交给插件写入 AE 的输出帧。
//
// 多帧渲染（MFR）下会被多个线程同时调用：设备/纹理都放在 mutex 保护的
// 进程级单例里，串行执行（当前阶段优先正确性，性能以后再优化）。

#include "OffscreenRenderer.h"
#include "ArapDeformer.h"
#include "BoneTransforms.h"
#include "MeshWarp.h"
#include "PoseEvaluator.h"
#include "Skinning.h"
#include "SlotEvaluator.h"
#include "SpineConstraints.h"

#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aerig::render
{
namespace
{
// ---------------------------------------------------------------------------
// 诊断日志：写到 %TEMP%\ae_rig_render.log（每次进程启动覆盖，记录前几次渲染的详细步骤）。
// 用于排查 AE 渲染线程里 D3D11 离屏渲染的问题；开销很小。
// ---------------------------------------------------------------------------
std::mutex g_logMutex;
FILE* g_logFile = nullptr;
bool g_logOpened = false;
int g_renderCallCount = 0;

void OpenLogIfNeeded()
{
    if (g_logOpened)
    {
        return;
    }
    g_logOpened = true;

    // 默认不写日志，避免在 AE 渲染路径上产生 I/O 开销；
    // 排查渲染问题时设置环境变量 AE_RIG_RENDER_LOG=1 再跑一次。
    char logSetting[16] = {};
    if (GetEnvironmentVariableA("AE_RIG_RENDER_LOG", logSetting, sizeof(logSetting)) == 0 ||
        std::atoi(logSetting) == 0)
    {
        return;
    }

    wchar_t tempPath[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tempPath) == 0)
    {
        return;
    }
    const std::wstring path = std::wstring(tempPath) + L"ae_rig_render.log";
    g_logFile = _wfopen(path.c_str(), L"w");
}

void LogRender(const char* format, ...)
{
    std::lock_guard<std::mutex> logLock(g_logMutex);
    OpenLogIfNeeded();
    if (g_logFile == nullptr)
    {
        return;
    }
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    std::fprintf(g_logFile, "[%02u:%02u:%02u.%03u] ",
                 static_cast<unsigned>(now.wHour), static_cast<unsigned>(now.wMinute),
                 static_cast<unsigned>(now.wSecond), static_cast<unsigned>(now.wMilliseconds));
    va_list args;
    va_start(args, format);
    std::vfprintf(g_logFile, format, args);
    va_end(args);
    std::fputc('\n', g_logFile);
    std::fflush(g_logFile);
}

const char* kVertexShaderSource = R"(
struct VSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(uint vertexId : SV_VertexID)
{
    VSOut output;
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = uv;
    return output;
}
)";

const char* kPixelShaderSource = R"(
Texture2D    gTexture : register(t0);
SamplerState gSampler : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    return gTexture.Sample(gSampler, uv);
}
)";

const char* kLayerVertexShaderSource = R"(
cbuffer LayerParams : register(b0)
{
    float4 gRectNdc;     // x=left, y=top, z=right, w=bottom in NDC
    float4 gTint;        // rgba light multiplier
    float4 gMatteParams; // x=mode(0..4), y=invRtWidth, z=invRtHeight, w=premultiplyRgb(0/1)
    float4 gDarkTint;    // xyz=darkColor(tint-black), w=hasDarkColor(0/1)
};

struct VSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(uint vertexId : SV_VertexID)
{
    static const float2 kCorners[6] = {
        float2(0.0, 0.0),
        float2(1.0, 0.0),
        float2(0.0, 1.0),
        float2(1.0, 0.0),
        float2(1.0, 1.0),
        float2(0.0, 1.0),
    };
    float2 uv = kCorners[vertexId];
    float x = lerp(gRectNdc.x, gRectNdc.z, uv.x);
    float y = lerp(gRectNdc.y, gRectNdc.w, uv.y);

    VSOut output;
    output.pos = float4(x, y, 0.0, 1.0);
    output.uv = uv;
    return output;
}
)";

const char* kLayerPixelShaderSource = R"(
cbuffer LayerParams : register(b0)
{
    float4 gRectNdc;
    float4 gTint;
    float4 gMatteParams;
    float4 gDarkTint;
};

Texture2D    gTexture  : register(t0);
Texture2D    gMatteTex : register(t1);
SamplerState gSampler  : register(s0);

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 tex = gTexture.Sample(gSampler, uv);
    float4 color;
    if (gDarkTint.w > 0.5)
    {
        color.rgb = tex.rgb * gTint.rgb + (1.0 - tex.rgb) * gDarkTint.rgb;
        color.a = tex.a * gTint.a;
    }
    else
    {
        color = tex * gTint;
    }
    int matteMode = (int)(gMatteParams.x + 0.5);
    if (matteMode > 0)
    {
        float2 screenUv = pos.xy * gMatteParams.yz;
        float4 matte = gMatteTex.Sample(gSampler, screenUv);
        float factor = 1.0;
        if (matteMode == 1)
        {
            factor = matte.a;
        }
        else if (matteMode == 2)
        {
            factor = 1.0 - matte.a;
        }
        else if (matteMode == 3)
        {
            factor = dot(matte.rgb, float3(0.2126, 0.7152, 0.0722));
        }
        else if (matteMode == 4)
        {
            factor = 1.0 - dot(matte.rgb, float3(0.2126, 0.7152, 0.0722));
        }
        color.a *= saturate(factor);
    }
    if (gMatteParams.w > 0.5)
    {
        color.rgb *= color.a;
    }
    return color;
}
)";

const char* kMeshVertexShaderSource = R"(
struct VsIn
{
    float2 posNdc : POSITION;
    float2 uv     : TEXCOORD0;
};

struct VsOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VsOut main(VsIn input)
{
    VsOut output;
    output.pos = float4(input.posNdc, 0.0, 1.0);
    output.uv = input.uv;
    return output;
}
)";

struct MeshVertexGpu
{
    float x;
    float y;
    float u;
    float v;
};

struct LayerConstantBuffer
{
    float rectNdc[4];
    float tint[4];
    float matteParams[4];
    float darkTint[4];
};

struct CachedLayerTex
{
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t lastUseTick = 0;
};

std::uint64_t HashLayerPixels(const aerig::ImageLayer& layer)
{
    std::uint64_t h = 14695981039346656037ull;
    auto mix = [&](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(layer.width);
    mix(layer.height);
    mix(layer.rgbaPixels.size());
    const std::size_t step = std::max<std::size_t>(1, layer.rgbaPixels.size() / 4096);
    for (std::size_t i = 0; i < layer.rgbaPixels.size(); i += step)
    {
        mix(layer.rgbaPixels[i]);
    }
    if (!layer.rgbaPixels.empty())
    {
        mix(layer.rgbaPixels.back());
    }
    return h;
}

struct RendererState
{
    std::mutex mutex;
    bool initialized = false;
    bool initFailed = false;
    std::string initError;

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    ID3D11VertexShader* vertexShader = nullptr;
    ID3D11PixelShader* pixelShader = nullptr;
    ID3D11VertexShader* layerVertexShader = nullptr;
    ID3D11PixelShader* layerPixelShader = nullptr;
    ID3D11VertexShader* meshVertexShader = nullptr;
    ID3D11InputLayout* meshInputLayout = nullptr;
    ID3D11Buffer* meshVertexBuffer = nullptr;
    std::size_t meshVertexCapacity = 0;
    ID3D11Buffer* layerConstantBuffer = nullptr;
    ID3D11BlendState* alphaBlendState = nullptr;
    ID3D11BlendState* additiveBlendState = nullptr;
    ID3D11BlendState* multiplyBlendState = nullptr;
    ID3D11BlendState* screenBlendState = nullptr;
    ID3D11BlendState* noColorBlendState = nullptr;
    ID3D11DepthStencilState* clipWriteState = nullptr;
    ID3D11DepthStencilState* clipTestState = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;

    // 内嵌 PNG 上传的纹理（按数据地址+大小缓存，避免每帧重复解码上传）
    const unsigned char* pngKey = nullptr;
    std::size_t pngKeySize = 0;
    ID3D11Texture2D* pngTexture = nullptr;
    ID3D11ShaderResourceView* pngSrv = nullptr;

    // 多图层文档纹理缓存（有上限，避免多合成长期运行显存泄漏）
    std::unordered_map<std::uint64_t, CachedLayerTex> layerCache;
    std::uint64_t cacheTick = 0;

    // 离屏目标（按尺寸缓存）
    int targetWidth = 0;
    int targetHeight = 0;
    ID3D11Texture2D* targetTexture = nullptr;
    ID3D11RenderTargetView* targetRtv = nullptr;
    ID3D11Texture2D* stagingTexture = nullptr;
    ID3D11Texture2D* stencilTexture = nullptr;
    ID3D11DepthStencilView* stencilDsv = nullptr;

    // 轨道遮罩离屏目标（仅当文档使用遮罩时按需分配）
    int matteWidth = 0;
    int matteHeight = 0;
    ID3D11Texture2D* matteTexture = nullptr;
    ID3D11RenderTargetView* matteRtv = nullptr;
    ID3D11ShaderResourceView* matteSrv = nullptr;

    void Release()
    {
        for (auto& [key, entry] : layerCache)
        {
            if (entry.srv != nullptr) { entry.srv->Release(); }
            if (entry.texture != nullptr) { entry.texture->Release(); }
        }
        layerCache.clear();
        if (pngSrv != nullptr) { pngSrv->Release(); pngSrv = nullptr; }
        if (pngTexture != nullptr) { pngTexture->Release(); pngTexture = nullptr; }
        if (matteSrv != nullptr) { matteSrv->Release(); matteSrv = nullptr; }
        if (matteRtv != nullptr) { matteRtv->Release(); matteRtv = nullptr; }
        if (matteTexture != nullptr) { matteTexture->Release(); matteTexture = nullptr; }
        matteWidth = 0;
        matteHeight = 0;
        if (stencilDsv != nullptr) { stencilDsv->Release(); stencilDsv = nullptr; }
        if (stencilTexture != nullptr) { stencilTexture->Release(); stencilTexture = nullptr; }
        if (stagingTexture != nullptr) { stagingTexture->Release(); stagingTexture = nullptr; }
        if (targetRtv != nullptr) { targetRtv->Release(); targetRtv = nullptr; }
        if (targetTexture != nullptr) { targetTexture->Release(); targetTexture = nullptr; }
        if (clipTestState != nullptr) { clipTestState->Release(); clipTestState = nullptr; }
        if (clipWriteState != nullptr) { clipWriteState->Release(); clipWriteState = nullptr; }
        if (noColorBlendState != nullptr) { noColorBlendState->Release(); noColorBlendState = nullptr; }
        if (screenBlendState != nullptr) { screenBlendState->Release(); screenBlendState = nullptr; }
        if (multiplyBlendState != nullptr) { multiplyBlendState->Release(); multiplyBlendState = nullptr; }
        if (additiveBlendState != nullptr) { additiveBlendState->Release(); additiveBlendState = nullptr; }
        if (alphaBlendState != nullptr) { alphaBlendState->Release(); alphaBlendState = nullptr; }
        if (meshVertexBuffer != nullptr) { meshVertexBuffer->Release(); meshVertexBuffer = nullptr; }
        meshVertexCapacity = 0;
        if (meshInputLayout != nullptr) { meshInputLayout->Release(); meshInputLayout = nullptr; }
        if (meshVertexShader != nullptr) { meshVertexShader->Release(); meshVertexShader = nullptr; }
        if (layerConstantBuffer != nullptr) { layerConstantBuffer->Release(); layerConstantBuffer = nullptr; }
        if (layerPixelShader != nullptr) { layerPixelShader->Release(); layerPixelShader = nullptr; }
        if (layerVertexShader != nullptr) { layerVertexShader->Release(); layerVertexShader = nullptr; }
        if (rasterizer != nullptr) { rasterizer->Release(); rasterizer = nullptr; }
        if (sampler != nullptr) { sampler->Release(); sampler = nullptr; }
        if (pixelShader != nullptr) { pixelShader->Release(); pixelShader = nullptr; }
        if (vertexShader != nullptr) { vertexShader->Release(); vertexShader = nullptr; }
        if (context != nullptr) { context->Release(); context = nullptr; }
        if (device != nullptr) { device->Release(); device = nullptr; }
        initialized = false;
        targetWidth = 0;
        targetHeight = 0;
        pngKey = nullptr;
        pngKeySize = 0;
    }
};

RendererState& GetRenderer()
{
    // 进程级单例：所有访问都在 mutex 下，符合"渲染路径不得有无锁的全局可变状态"。
    static RendererState state;
    return state;
}

bool CompileShader(const char* source, const char* entryPoint, const char* target, ID3DBlob** blobOut, std::string& error)
{
    ID3DBlob* errorBlob = nullptr;
    const HRESULT hr = D3DCompile(source,
                                  std::strlen(source),
                                  nullptr,
                                  nullptr,
                                  nullptr,
                                  entryPoint,
                                  target,
                                  0,
                                  0,
                                  blobOut,
                                  &errorBlob);
    if (FAILED(hr))
    {
        if (errorBlob != nullptr)
        {
            error.assign(static_cast<const char*>(errorBlob->GetBufferPointer()), errorBlob->GetBufferSize());
            errorBlob->Release();
        }
        else
        {
            error = "D3DCompile 失败";
        }
        return false;
    }
    if (errorBlob != nullptr)
    {
        errorBlob->Release();
    }
    return true;
}

bool ForceWarpByEnvironment()
{
    char buffer[16] = {};
    if (GetEnvironmentVariableA("AE_RIG_RENDER_WARP", buffer, sizeof(buffer)) > 0)
    {
        return std::atoi(buffer) != 0;
    }
    return false;
}

bool EnsureInitialized(RendererState& state, std::string& error)
{
    if (state.initialized)
    {
        return true;
    }
    if (state.initFailed)
    {
        error = state.initError;
        return false;
    }

    const D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL obtainedLevel = D3D_FEATURE_LEVEL_10_0;

    const bool forceWarp = ForceWarpByEnvironment();
    LogRender("init begin (forceWarp=%d)", forceWarp ? 1 : 0);
    HRESULT hr = E_FAIL;
    if (!forceWarp)
    {
        hr = D3D11CreateDevice(nullptr,
                               D3D_DRIVER_TYPE_HARDWARE,
                               nullptr,
                               0,
                               featureLevels,
                               3,
                               D3D11_SDK_VERSION,
                               &state.device,
                               &obtainedLevel,
                               &state.context);
    }
    if (FAILED(hr))
    {
        // 没有可用显卡 / 远程桌面 / 强制 WARP：退回软件渲染。
        hr = D3D11CreateDevice(nullptr,
                               D3D_DRIVER_TYPE_WARP,
                               nullptr,
                               0,
                               featureLevels,
                               3,
                               D3D11_SDK_VERSION,
                               &state.device,
                               &obtainedLevel,
                               &state.context);
    }
    if (FAILED(hr) || state.device == nullptr || state.context == nullptr)
    {
        LogRender("init FAILED: D3D11CreateDevice hr=0x%08X", static_cast<unsigned>(hr));
        state.initFailed = true;
        state.initError = "创建 D3D11 设备失败";
        error = state.initError;
        return false;
    }
    LogRender("init OK: device=%p context=%p", reinterpret_cast<void*>(state.device), reinterpret_cast<void*>(state.context));

    ID3DBlob* vertexBlob = nullptr;
    ID3DBlob* pixelBlob = nullptr;
    if (!CompileShader(kVertexShaderSource, "main", "vs_5_0", &vertexBlob, error) ||
        !CompileShader(kPixelShaderSource, "main", "ps_5_0", &pixelBlob, error))
    {
        if (vertexBlob != nullptr) { vertexBlob->Release(); }
        if (pixelBlob != nullptr) { pixelBlob->Release(); }
        state.initFailed = true;
        state.initError = error;
        return false;
    }

    hr = state.device->CreateVertexShader(
        vertexBlob->GetBufferPointer(), vertexBlob->GetBufferSize(), nullptr, &state.vertexShader);
    const HRESULT psHr = state.device->CreatePixelShader(
        pixelBlob->GetBufferPointer(), pixelBlob->GetBufferSize(), nullptr, &state.pixelShader);
    vertexBlob->Release();
    pixelBlob->Release();
    if (FAILED(hr) || FAILED(psHr))
    {
        state.initFailed = true;
        state.initError = "创建着色器失败";
        error = state.initError;
        return false;
    }

    D3D11_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(state.device->CreateSamplerState(&samplerDesc, &state.sampler)))
    {
        state.initFailed = true;
        state.initError = "创建采样器失败";
        error = state.initError;
        return false;
    }

    D3D11_RASTERIZER_DESC rasterizerDesc = {};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_NONE;
    rasterizerDesc.DepthClipEnable = TRUE;
    if (FAILED(state.device->CreateRasterizerState(&rasterizerDesc, &state.rasterizer)))
    {
        state.initFailed = true;
        state.initError = "创建光栅化状态失败";
        error = state.initError;
        return false;
    }

    ID3DBlob* layerVsBlob = nullptr;
    ID3DBlob* layerPsBlob = nullptr;
    if (!CompileShader(kLayerVertexShaderSource, "main", "vs_5_0", &layerVsBlob, error) ||
        !CompileShader(kLayerPixelShaderSource, "main", "ps_5_0", &layerPsBlob, error))
    {
        if (layerVsBlob != nullptr) { layerVsBlob->Release(); }
        if (layerPsBlob != nullptr) { layerPsBlob->Release(); }
        state.initFailed = true;
        state.initError = error;
        return false;
    }
    const HRESULT lvsHr = state.device->CreateVertexShader(
        layerVsBlob->GetBufferPointer(), layerVsBlob->GetBufferSize(), nullptr, &state.layerVertexShader);
    const HRESULT lpsHr = state.device->CreatePixelShader(
        layerPsBlob->GetBufferPointer(), layerPsBlob->GetBufferSize(), nullptr, &state.layerPixelShader);
    layerVsBlob->Release();
    layerPsBlob->Release();
    if (FAILED(lvsHr) || FAILED(lpsHr))
    {
        state.initFailed = true;
        state.initError = "创建图层着色器失败";
        error = state.initError;
        return false;
    }

    ID3DBlob* meshVsBlob = nullptr;
    if (!CompileShader(kMeshVertexShaderSource, "main", "vs_5_0", &meshVsBlob, error))
    {
        if (meshVsBlob != nullptr) { meshVsBlob->Release(); }
        state.initFailed = true;
        state.initError = error;
        return false;
    }
    const HRESULT mvsHr = state.device->CreateVertexShader(
        meshVsBlob->GetBufferPointer(), meshVsBlob->GetBufferSize(), nullptr, &state.meshVertexShader);
    const D3D11_INPUT_ELEMENT_DESC meshLayoutDesc[2] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const HRESULT milHr = state.device->CreateInputLayout(
        meshLayoutDesc, 2, meshVsBlob->GetBufferPointer(), meshVsBlob->GetBufferSize(), &state.meshInputLayout);
    meshVsBlob->Release();
    if (FAILED(mvsHr) || FAILED(milHr))
    {
        state.initFailed = true;
        state.initError = "创建蒙皮网格着色器失败";
        error = state.initError;
        return false;
    }

    D3D11_BUFFER_DESC cbDesc = {};
    cbDesc.ByteWidth = sizeof(LayerConstantBuffer);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(state.device->CreateBuffer(&cbDesc, nullptr, &state.layerConstantBuffer)))
    {
        state.initFailed = true;
        state.initError = "创建图层常量缓冲失败";
        error = state.initError;
        return false;
    }

    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(state.device->CreateBlendState(&blendDesc, &state.alphaBlendState)))
    {
        state.initFailed = true;
        state.initError = "创建透明混合状态失败";
        error = state.initError;
        return false;
    }

    D3D11_BLEND_DESC addDesc = blendDesc;
    addDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    addDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    addDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    addDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    if (FAILED(state.device->CreateBlendState(&addDesc, &state.additiveBlendState)))
    {
        state.initFailed = true;
        state.initError = "创建叠加混合状态失败";
        error = state.initError;
        return false;
    }

    D3D11_BLEND_DESC mulDesc = blendDesc;
    mulDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;
    mulDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    mulDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    mulDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    if (FAILED(state.device->CreateBlendState(&mulDesc, &state.multiplyBlendState)))
    {
        state.initFailed = true;
        state.initError = "创建正片叠底混合状态失败";
        error = state.initError;
        return false;
    }

    D3D11_BLEND_DESC screenDesc = blendDesc;
    screenDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    screenDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_COLOR;
    screenDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    screenDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    if (FAILED(state.device->CreateBlendState(&screenDesc, &state.screenBlendState)))
    {
        state.initFailed = true;
        state.initError = "创建滤色混合状态失败";
        error = state.initError;
        return false;
    }

    D3D11_BLEND_DESC noColorDesc = {};
    noColorDesc.RenderTarget[0].BlendEnable = FALSE;
    noColorDesc.RenderTarget[0].RenderTargetWriteMask = 0;
    if (FAILED(state.device->CreateBlendState(&noColorDesc, &state.noColorBlendState)))
    {
        state.initFailed = true;
        state.initError = "创建裁剪遮罩混合状态失败";
        error = state.initError;
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC clipWriteDesc = {};
    clipWriteDesc.DepthEnable = FALSE;
    clipWriteDesc.StencilEnable = TRUE;
    clipWriteDesc.StencilReadMask = 0xFF;
    clipWriteDesc.StencilWriteMask = 0xFF;
    clipWriteDesc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    clipWriteDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
    clipWriteDesc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
    clipWriteDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    clipWriteDesc.BackFace = clipWriteDesc.FrontFace;
    if (FAILED(state.device->CreateDepthStencilState(&clipWriteDesc, &state.clipWriteState)))
    {
        state.initFailed = true;
        state.initError = "创建模板写入状态失败";
        error = state.initError;
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC clipTestDesc = {};
    clipTestDesc.DepthEnable = FALSE;
    clipTestDesc.StencilEnable = TRUE;
    clipTestDesc.StencilReadMask = 0xFF;
    clipTestDesc.StencilWriteMask = 0x00;
    clipTestDesc.FrontFace.StencilFunc = D3D11_COMPARISON_EQUAL;
    clipTestDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    clipTestDesc.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
    clipTestDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    clipTestDesc.BackFace = clipTestDesc.FrontFace;
    if (FAILED(state.device->CreateDepthStencilState(&clipTestDesc, &state.clipTestState)))
    {
        state.initFailed = true;
        state.initError = "创建模板测试状态失败";
        error = state.initError;
        return false;
    }

    state.initialized = true;
    return true;
}

ID3D11ShaderResourceView* GetOrCreateLayerSrv(
    RendererState& state, std::uint64_t docHash, const aerig::ImageLayer& layer)
{
    if (layer.width == 0 || layer.height == 0 ||
        layer.rgbaPixels.size() < static_cast<std::size_t>(layer.width) * static_cast<std::size_t>(layer.height) * 4)
    {
        return nullptr;
    }

    const std::uint64_t key =
        (docHash != 0 && layer.id != aerig::kNoLayer)
            ? (docHash ^ (static_cast<std::uint64_t>(layer.id) * 0x9E3779B97F4A7C15ull) ^
               (static_cast<std::uint64_t>(layer.width) << 32) ^ static_cast<std::uint64_t>(layer.height))
            : HashLayerPixels(layer);
    const std::uint64_t tick = ++state.cacheTick;
    auto it = state.layerCache.find(key);
    if (it != state.layerCache.end() && it->second.width == layer.width && it->second.height == layer.height)
    {
        it->second.lastUseTick = tick;
        return it->second.srv;
    }

    // 限制缓存上限（最多 2048 张纹理，足以容纳多个大型 Spine 多页图集切片避免每帧淘汰重传）。
    constexpr std::size_t kMaxCachedTextures = 2048;
    if (state.layerCache.size() >= kMaxCachedTextures)
    {
        auto oldest = state.layerCache.begin();
        for (auto cur = state.layerCache.begin(); cur != state.layerCache.end(); ++cur)
        {
            if (cur->second.lastUseTick < oldest->second.lastUseTick)
            {
                oldest = cur;
            }
        }
        if (oldest != state.layerCache.end())
        {
            if (oldest->second.srv != nullptr) { oldest->second.srv->Release(); }
            if (oldest->second.texture != nullptr) { oldest->second.texture->Release(); }
            state.layerCache.erase(oldest);
        }
    }

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = layer.width;
    desc.Height = layer.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData = {};
    initData.pSysMem = layer.rgbaPixels.data();
    initData.SysMemPitch = layer.width * 4u;

    ID3D11Texture2D* tex = nullptr;
    if (FAILED(state.device->CreateTexture2D(&desc, &initData, &tex)) || tex == nullptr)
    {
        return nullptr;
    }

    ID3D11ShaderResourceView* srv = nullptr;
    if (FAILED(state.device->CreateShaderResourceView(tex, nullptr, &srv)) || srv == nullptr)
    {
        tex->Release();
        return nullptr;
    }

    if (it != state.layerCache.end())
    {
        if (it->second.srv != nullptr) { it->second.srv->Release(); }
        if (it->second.texture != nullptr) { it->second.texture->Release(); }
        state.layerCache.erase(it);
    }

    state.layerCache.emplace(key, CachedLayerTex{tex, srv, layer.width, layer.height, tick});
    return srv;
}

bool EnsurePngTexture(RendererState& state, const PngRenderRequest& request, std::string& error)
{
    if (state.pngTexture != nullptr && state.pngKey == request.pngBytes && state.pngKeySize == request.pngSize)
    {
        return true;
    }

    if (state.pngSrv != nullptr) { state.pngSrv->Release(); state.pngSrv = nullptr; }
    if (state.pngTexture != nullptr) { state.pngTexture->Release(); state.pngTexture = nullptr; }

    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* decoded = stbi_load_from_memory(
        request.pngBytes, static_cast<int>(request.pngSize), &width, &height, &channels, 4);
    if (decoded == nullptr || width <= 0 || height <= 0)
    {
        error = "解码内嵌 PNG 失败";
        if (decoded != nullptr) { stbi_image_free(decoded); }
        return false;
    }

    D3D11_TEXTURE2D_DESC textureDesc = {};
    textureDesc.Width = static_cast<UINT>(width);
    textureDesc.Height = static_cast<UINT>(height);
    textureDesc.MipLevels = 1;
    textureDesc.ArraySize = 1;
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Usage = D3D11_USAGE_IMMUTABLE;
    textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initialData = {};
    initialData.pSysMem = decoded;
    initialData.SysMemPitch = static_cast<UINT>(width * 4);

    const HRESULT hr = state.device->CreateTexture2D(&textureDesc, &initialData, &state.pngTexture);
    stbi_image_free(decoded);
    if (FAILED(hr) || state.pngTexture == nullptr)
    {
        error = "创建 PNG 纹理失败";
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = textureDesc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    if (FAILED(state.device->CreateShaderResourceView(state.pngTexture, &srvDesc, &state.pngSrv)) ||
        state.pngSrv == nullptr)
    {
        error = "创建 PNG 纹理视图失败";
        return false;
    }

    state.pngKey = request.pngBytes;
    state.pngKeySize = request.pngSize;
    return true;
}

bool EnsureTarget(RendererState& state, int width, int height, std::string& error)
{
    if (state.targetTexture != nullptr && state.targetWidth == width && state.targetHeight == height)
    {
        return true;
    }

    if (state.stencilDsv != nullptr) { state.stencilDsv->Release(); state.stencilDsv = nullptr; }
    if (state.stencilTexture != nullptr) { state.stencilTexture->Release(); state.stencilTexture = nullptr; }
    if (state.stagingTexture != nullptr) { state.stagingTexture->Release(); state.stagingTexture = nullptr; }
    if (state.targetRtv != nullptr) { state.targetRtv->Release(); state.targetRtv = nullptr; }
    if (state.targetTexture != nullptr) { state.targetTexture->Release(); state.targetTexture = nullptr; }

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(state.device->CreateTexture2D(&desc, nullptr, &state.targetTexture)) || state.targetTexture == nullptr)
    {
        error = "创建离屏渲染目标失败";
        return false;
    }
    if (FAILED(state.device->CreateRenderTargetView(state.targetTexture, nullptr, &state.targetRtv)) ||
        state.targetRtv == nullptr)
    {
        error = "创建离屏渲染目标视图失败";
        return false;
    }

    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(state.device->CreateTexture2D(&desc, nullptr, &state.stagingTexture)) || state.stagingTexture == nullptr)
    {
        error = "创建读回纹理失败";
        return false;
    }

    D3D11_TEXTURE2D_DESC dsDesc = {};
    dsDesc.Width = static_cast<UINT>(width);
    dsDesc.Height = static_cast<UINT>(height);
    dsDesc.MipLevels = 1;
    dsDesc.ArraySize = 1;
    dsDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dsDesc.SampleDesc.Count = 1;
    dsDesc.Usage = D3D11_USAGE_DEFAULT;
    dsDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (SUCCEEDED(state.device->CreateTexture2D(&dsDesc, nullptr, &state.stencilTexture)) &&
        state.stencilTexture != nullptr)
    {
        (void)state.device->CreateDepthStencilView(state.stencilTexture, nullptr, &state.stencilDsv);
    }

    state.targetWidth = width;
    state.targetHeight = height;
    return true;
}

} // namespace

bool RenderPngToRgba(const PngRenderRequest& request, std::vector<std::uint8_t>& outRgba, std::string& errorMessage)
{
    errorMessage.clear();

    if (request.width <= 0 || request.height <= 0)
    {
        errorMessage = "输出尺寸无效";
        return false;
    }
    if (request.pngBytes == nullptr || request.pngSize == 0)
    {
        errorMessage = "没有内嵌 PNG 数据";
        return false;
    }

    RendererState& state = GetRenderer();
    std::lock_guard<std::mutex> lock(state.mutex); // MFR 多线程安全

    const int callIndex = g_renderCallCount++;
    const bool verbose = callIndex < 5; // 只详细记录前几次
    if (verbose)
    {
        LogRender("render #%d begin: %dx%d scale=%.2f", callIndex, request.width, request.height, request.imageScale);
    }

    if (!EnsureInitialized(state, errorMessage) || !EnsurePngTexture(state, request, errorMessage) ||
        !EnsureTarget(state, request.width, request.height, errorMessage))
    {
        LogRender("render #%d FAILED: %s", callIndex, errorMessage.c_str());
        return false;
    }

    const float clearColor[4] = {
        request.background[0], request.background[1], request.background[2], request.background[3]};
    state.context->ClearRenderTargetView(state.targetRtv, clearColor);

    ID3D11RenderTargetView* renderTargets[1] = {state.targetRtv};
    state.context->OMSetRenderTargets(1, renderTargets, nullptr);

    // 图案在画面中央，按比例缩放。
    float scale = request.imageScale;
    if (scale <= 0.0f || scale > 1.0f)
    {
        scale = 0.5f;
    }
    int imageWidth = static_cast<int>(static_cast<float>(request.width) * scale);
    int imageHeight = static_cast<int>(static_cast<float>(request.height) * scale);
    if (imageWidth < 1) { imageWidth = 1; }
    if (imageHeight < 1) { imageHeight = 1; }
    if (imageWidth > request.width) { imageWidth = request.width; }
    if (imageHeight > request.height) { imageHeight = request.height; }

    D3D11_VIEWPORT viewport = {};
    viewport.TopLeftX = static_cast<float>((request.width - imageWidth) / 2);
    viewport.TopLeftY = static_cast<float>((request.height - imageHeight) / 2);
    viewport.Width = static_cast<float>(imageWidth);
    viewport.Height = static_cast<float>(imageHeight);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    state.context->RSSetViewports(1, &viewport);
    state.context->RSSetState(state.rasterizer);

    state.context->IASetInputLayout(nullptr);
    state.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    state.context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    state.context->VSSetShader(state.vertexShader, nullptr, 0);
    state.context->PSSetShader(state.pixelShader, nullptr, 0);
    state.context->PSSetShaderResources(0, 1, &state.pngSrv);
    state.context->PSSetSamplers(0, 1, &state.sampler);
    state.context->Draw(3, 0);

    // 读回 CPU。
    state.context->CopyResource(state.stagingTexture, state.targetTexture);

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const HRESULT hr = state.context->Map(state.stagingTexture, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || mapped.pData == nullptr)
    {
        LogRender("render #%d FAILED: map hr=0x%08X", callIndex, static_cast<unsigned>(hr));
        errorMessage = "读回渲染结果失败";
        return false;
    }

    outRgba.resize(static_cast<std::size_t>(request.width) * static_cast<std::size_t>(request.height) * 4);
    const std::size_t rowBytes = static_cast<std::size_t>(request.width) * 4;
    for (int y = 0; y < request.height; ++y)
    {
        std::memcpy(outRgba.data() + static_cast<std::size_t>(y) * rowBytes,
                    static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                    rowBytes);
    }
    state.context->Unmap(state.stagingTexture, 0);

    if (verbose)
    {
        LogRender("render #%d OK", callIndex);
    }
    return true;
}

bool RenderDocumentToRgba(const DocumentRenderRequest& request,
                          std::vector<std::uint8_t>& outRgba,
                          std::string& errorMessage)
{
    errorMessage.clear();
    if (request.width <= 0 || request.height <= 0)
    {
        errorMessage = "输出尺寸无效";
        return false;
    }
    if (request.document == nullptr)
    {
        errorMessage = "文档指针为空";
        return false;
    }

    const aerig::RigDocument& doc = *request.document;

    // 在 GPU 锁之外并行计算所有纯 CPU 姿态、约束、蒙皮矩阵与插槽状态，让 AE MFR 多核线程满载并发！
    std::optional<std::size_t> activeClipOpt;
    const aerig::AnimationPlayback playbackMode =
        doc.loopAnimation ? aerig::AnimationPlayback::Loop : aerig::AnimationPlayback::Clamp;
    std::optional<aerig::SkinningPalette> skinPaletteOpt;
    std::vector<aerig::Transform2D> evaluatedBonePose;
    if (request.evaluateAnimation)
    {
        if (!doc.animations.empty())
        {
            activeClipOpt = std::min<std::size_t>(doc.activeAnimationIndex, doc.animations.size() - 1);
        }
        evaluatedBonePose = aerig::EvaluateDocumentPoseAtTime(
            doc, activeClipOpt, request.timeSeconds, playbackMode, !activeClipOpt.has_value());
        skinPaletteOpt = aerig::BuildSkinningPalette(doc.bones, evaluatedBonePose);
    }
    else
    {
        evaluatedBonePose = aerig::EvaluateDocumentPose(doc, true);
        skinPaletteOpt = aerig::BuildSkinningPalette(doc.bones, evaluatedBonePose);
    }
    const auto boneWorldsOpt = !doc.bones.empty()
        ? aerig::SolveBoneWorldTransforms(doc.bones, evaluatedBonePose)
        : std::optional<std::vector<glm::dmat3>>{};
    std::optional<aerig::EvaluatedSlotState> preevaluatedSlotState;
    if (!doc.slots.empty())
    {
        preevaluatedSlotState = aerig::EvaluateSlotsAtTime(
            doc, request.evaluateAnimation ? activeClipOpt : std::nullopt, request.timeSeconds, playbackMode);
    }

    RendererState& state = GetRenderer();
    std::lock_guard<std::mutex> lock(state.mutex); // 仅在 D3D11 GPU 绘制与回读阶段加锁

    if (!EnsureInitialized(state, errorMessage) || !EnsureTarget(state, request.width, request.height, errorMessage))
    {
        return false;
    }

    const float clearColor[4] = {doc.color.r, doc.color.g, doc.color.b, doc.color.a};
    state.context->ClearRenderTargetView(state.targetRtv, clearColor);

    ID3D11RenderTargetView* renderTargets[1] = {state.targetRtv};
    state.context->OMSetRenderTargets(1, renderTargets, nullptr);

    D3D11_VIEWPORT viewport = {};
    viewport.TopLeftX = 0.0f;
    viewport.TopLeftY = 0.0f;
    viewport.Width = static_cast<float>(request.width);
    viewport.Height = static_cast<float>(request.height);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    state.context->RSSetViewports(1, &viewport);
    state.context->RSSetState(state.rasterizer);

    const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    state.context->OMSetBlendState(state.alphaBlendState, blendFactor, 0xFFFFFFFFu);
    state.context->IASetInputLayout(nullptr);
    state.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    state.context->VSSetShader(state.layerVertexShader, nullptr, 0);
    state.context->PSSetShader(state.layerPixelShader, nullptr, 0);
    state.context->PSSetSamplers(0, 1, &state.sampler);

    const float canvasW = static_cast<float>(request.canvasWidth > 0 ? request.canvasWidth : request.width);
    const float canvasH = static_cast<float>(request.canvasHeight > 0 ? request.canvasHeight : request.height);
    const float fullW = static_cast<float>(request.fullRenderWidth > 0 ? request.fullRenderWidth : request.width);
    const float fullH = static_cast<float>(request.fullRenderHeight > 0 ? request.fullRenderHeight : request.height);
    const float scaleX = fullW / canvasW;
    const float scaleY = fullH / canvasH;
    const float invOutW = 1.0f / static_cast<float>(request.width);
    const float invOutH = 1.0f / static_cast<float>(request.height);
    const float roiX = static_cast<float>(request.roiOffsetX);
    const float roiY = static_cast<float>(request.roiOffsetY);
    auto mapXToNdc = [&](float px) -> float { return ((px * scaleX - roiX) * invOutW) * 2.0f - 1.0f; };
    auto mapYToNdc = [&](float py) -> float { return 1.0f - ((py * scaleY - roiY) * invOutH) * 2.0f; };

    std::vector<MeshVertexGpu> meshGpuVerts;

    auto ensureMatteTarget = [&](int w, int h) -> bool {
        if (state.matteTexture != nullptr && state.matteRtv != nullptr && state.matteSrv != nullptr &&
            state.matteWidth == w && state.matteHeight == h)
        {
            return true;
        }
        if (state.matteSrv != nullptr) { state.matteSrv->Release(); state.matteSrv = nullptr; }
        if (state.matteRtv != nullptr) { state.matteRtv->Release(); state.matteRtv = nullptr; }
        if (state.matteTexture != nullptr) { state.matteTexture->Release(); state.matteTexture = nullptr; }
        state.matteWidth = 0;
        state.matteHeight = 0;

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = static_cast<UINT>(w);
        desc.Height = static_cast<UINT>(h);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(state.device->CreateTexture2D(&desc, nullptr, &state.matteTexture)) || state.matteTexture == nullptr)
        {
            return false;
        }
        if (FAILED(state.device->CreateRenderTargetView(state.matteTexture, nullptr, &state.matteRtv)) ||
            state.matteRtv == nullptr ||
            FAILED(state.device->CreateShaderResourceView(state.matteTexture, nullptr, &state.matteSrv)) ||
            state.matteSrv == nullptr)
        {
            if (state.matteSrv != nullptr) { state.matteSrv->Release(); state.matteSrv = nullptr; }
            if (state.matteRtv != nullptr) { state.matteRtv->Release(); state.matteRtv = nullptr; }
            state.matteTexture->Release();
            state.matteTexture = nullptr;
            return false;
        }
        state.matteWidth = w;
        state.matteHeight = h;
        return true;
    };

    const float invRtW = 1.0f / static_cast<float>(std::max(1, request.width));
    const float invRtH = 1.0f / static_cast<float>(std::max(1, request.height));

    auto drawSingleLayer = [&](const aerig::ImageLayer& layer, int matteModeInt) {
        if (layer.opacity <= 0.0f)
        {
            return;
        }
        ID3D11ShaderResourceView* srv = GetOrCreateLayerSrv(state, request.docHash, layer);
        if (srv == nullptr)
        {
            return;
        }

        const aerig::EvaluatedLayerTransform layerTf =
            request.evaluateAnimation
                ? aerig::EvaluateLayerTransformAtTime(doc, layer, activeClipOpt, request.timeSeconds, playbackMode)
                : aerig::EvaluatedLayerTransform{layer.position, layer.scale, layer.rotationRadians};

        const aerig::Mesh* boundMesh = nullptr;
        std::size_t boundMeshIndex = 0;
        for (std::size_t mi = 0; mi < doc.meshes.size(); ++mi)
        {
            const aerig::Mesh& m = doc.meshes[mi];
            if (m.layerId != aerig::kNoLayer && m.layerId == layer.id && !m.vertices.empty() &&
                m.triangleIndices.size() >= 3)
            {
                boundMesh = &m;
                boundMeshIndex = mi;
                break;
            }
        }

        const aerig::MeshWarpGrid activeWarp =
            request.evaluateAnimation
                ? aerig::EvaluateLayerMeshWarpAtTime(doc, layer, activeClipOpt, request.timeSeconds, playbackMode)
                : layer.meshWarp;
        const bool hasValidWarp = aerig::IsMeshWarpValid(activeWarp);

        if (boundMesh != nullptr)
        {
            const std::vector<aerig::Pin> posedPins = request.evaluateAnimation
                ? aerig::EvaluateMeshPinsAtTime(
                      doc, boundMeshIndex, activeClipOpt, request.timeSeconds, playbackMode)
                : boundMesh->pins;
            std::vector<aerig::Vec2> deformedPositions = aerig::DeformMesh(
                *boundMesh, skinPaletteOpt.has_value() ? *skinPaletteOpt : aerig::SkinningPalette{}, posedPins);
            if (deformedPositions.size() != boundMesh->vertices.size())
            {
                deformedPositions.resize(boundMesh->vertices.size());
                for (std::size_t i = 0; i < boundMesh->vertices.size(); ++i)
                {
                    deformedPositions[i] = boundMesh->vertices[i].position;
                }
            }

            // 若同时启用了网格变形（Mesh Warp），叠加每个顶点在图层 UV 空间的贝塞尔曲面位移。
            if (hasValidWarp)
            {
                const float baseSw = static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
                const float baseSh = static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
                const float cBase = std::cos(layer.rotationRadians);
                const float sBase = std::sin(layer.rotationRadians);
                for (std::size_t i = 0; i < deformedPositions.size() && i < boundMesh->vertices.size(); ++i)
                {
                    const aerig::Vec2 uv = boundMesh->vertices[i].uv;
                    const aerig::Vec2 warpedUv = aerig::EvaluateMeshWarpUv(activeWarp, uv);
                    const float duPx = (warpedUv.x - uv.x) * baseSw;
                    const float dvPx = (warpedUv.y - uv.y) * baseSh;
                    deformedPositions[i].x += duPx * cBase - dvPx * sBase;
                    deformedPositions[i].y += duPx * sBase + dvPx * cBase;
                }
            }

            // 若图层本身打了位移/旋转/缩放关键帧，则对变形后的网格顶点叠加图层增量变换。
            const float baseScaledW = static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
            const float baseScaledH = static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
            const float animScaledW = static_cast<float>(layer.width) * std::max(1e-4f, layerTf.scale.x);
            const float animScaledH = static_cast<float>(layer.height) * std::max(1e-4f, layerTf.scale.y);
            const float ratioX = animScaledW / std::max(1e-4f, baseScaledW);
            const float ratioY = animScaledH / std::max(1e-4f, baseScaledH);
            const float deltaRot = layerTf.rotationRadians - layer.rotationRadians;
            const float baseCx = layer.position.x + baseScaledW * 0.5f;
            const float baseCy = layer.position.y + baseScaledH * 0.5f;
            const float animCx = layerTf.position.x + animScaledW * 0.5f;
            const float animCy = layerTf.position.y + animScaledH * 0.5f;
            if (std::fabs(animCx - baseCx) > 1e-4f || std::fabs(animCy - baseCy) > 1e-4f ||
                std::fabs(deltaRot) > 1e-5f || std::fabs(ratioX - 1.0f) > 1e-4f || std::fabs(ratioY - 1.0f) > 1e-4f)
            {
                const float cosR = std::cos(deltaRot);
                const float sinR = std::sin(deltaRot);
                for (aerig::Vec2& p : deformedPositions)
                {
                    const float lx = (p.x - baseCx) * ratioX;
                    const float ly = (p.y - baseCy) * ratioY;
                    p.x = animCx + lx * cosR - ly * sinR;
                    p.y = animCy + lx * sinR + ly * cosR;
                }
            }

            meshGpuVerts.clear();
            meshGpuVerts.reserve(boundMesh->triangleIndices.size());
            const std::vector<std::size_t> triOrder = aerig::SortMeshTrianglesByOverlap(*boundMesh);
            for (const std::size_t t : triOrder)
            {
                const std::uint32_t i0 = boundMesh->triangleIndices[t * 3 + 0];
                const std::uint32_t i1 = boundMesh->triangleIndices[t * 3 + 1];
                const std::uint32_t i2 = boundMesh->triangleIndices[t * 3 + 2];
                if (i0 >= boundMesh->vertices.size() || i1 >= boundMesh->vertices.size() ||
                    i2 >= boundMesh->vertices.size())
                {
                    continue;
                }
                const std::uint32_t ids[3] = {i0, i1, i2};
                for (std::uint32_t idx : ids)
                {
                    const aerig::Vec2& p = deformedPositions[idx];
                    const aerig::Vec2& uv = boundMesh->vertices[idx].uv;
                    meshGpuVerts.push_back(MeshVertexGpu{
                        mapXToNdc(p.x),
                        mapYToNdc(p.y),
                        uv.x,
                        uv.y,
                    });
                }
            }

            if (!meshGpuVerts.empty())
            {
                if (state.meshVertexCapacity < meshGpuVerts.size())
                {
                    if (state.meshVertexBuffer != nullptr)
                    {
                        state.meshVertexBuffer->Release();
                        state.meshVertexBuffer = nullptr;
                    }
                    state.meshVertexCapacity = std::max<std::size_t>(meshGpuVerts.size(), 256);
                    D3D11_BUFFER_DESC vbDesc = {};
                    vbDesc.ByteWidth = static_cast<UINT>(state.meshVertexCapacity * sizeof(MeshVertexGpu));
                    vbDesc.Usage = D3D11_USAGE_DYNAMIC;
                    vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                    vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    if (FAILED(state.device->CreateBuffer(&vbDesc, nullptr, &state.meshVertexBuffer)))
                    {
                        state.meshVertexCapacity = 0;
                        return;
                    }
                }

                D3D11_MAPPED_SUBRESOURCE vbMapped = {};
                if (SUCCEEDED(state.context->Map(state.meshVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &vbMapped)))
                {
                    std::memcpy(vbMapped.pData, meshGpuVerts.data(), meshGpuVerts.size() * sizeof(MeshVertexGpu));
                    state.context->Unmap(state.meshVertexBuffer, 0);
                }

                D3D11_MAPPED_SUBRESOURCE cbMapped = {};
                if (SUCCEEDED(state.context->Map(state.layerConstantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
                {
                    auto* cb = static_cast<LayerConstantBuffer*>(cbMapped.pData);
                    cb->rectNdc[0] = cb->rectNdc[1] = cb->rectNdc[2] = cb->rectNdc[3] = 0.0f;
                    cb->tint[0] = cb->tint[1] = cb->tint[2] = 1.0f;
                    cb->tint[3] = std::clamp(layer.opacity, 0.0f, 1.0f);
                    cb->matteParams[0] = static_cast<float>(matteModeInt);
                    cb->matteParams[1] = invRtW;
                    cb->matteParams[2] = invRtH;
                    cb->matteParams[3] = 0.0f;
                    cb->darkTint[0] = cb->darkTint[1] = cb->darkTint[2] = cb->darkTint[3] = 0.0f;
                    state.context->Unmap(state.layerConstantBuffer, 0);
                }

                const UINT stride = sizeof(MeshVertexGpu);
                const UINT offset = 0;
                state.context->IASetInputLayout(state.meshInputLayout);
                state.context->IASetVertexBuffers(0, 1, &state.meshVertexBuffer, &stride, &offset);
                state.context->VSSetShader(state.meshVertexShader, nullptr, 0);
                state.context->PSSetConstantBuffers(0, 1, &state.layerConstantBuffer);
                state.context->PSSetShaderResources(0, 1, &srv);
                state.context->Draw(static_cast<UINT>(meshGpuVerts.size()), 0);
                return;
            }
        }

        if (hasValidWarp)
        {
            std::vector<aerig::MeshWarpTriVert> warpTris;
            aerig::BuildMeshWarpTriangles(layer, activeWarp, layerTf, warpTris);
            if (!warpTris.empty())
            {
                meshGpuVerts.clear();
                meshGpuVerts.reserve(warpTris.size());
                for (const aerig::MeshWarpTriVert& v : warpTris)
                {
                    meshGpuVerts.push_back(MeshVertexGpu{
                        mapXToNdc(v.canvasPos.x),
                        mapYToNdc(v.canvasPos.y),
                        v.uv.x,
                        v.uv.y,
                    });
                }
                if (state.meshVertexCapacity < meshGpuVerts.size())
                {
                    if (state.meshVertexBuffer != nullptr)
                    {
                        state.meshVertexBuffer->Release();
                        state.meshVertexBuffer = nullptr;
                    }
                    state.meshVertexCapacity = std::max<std::size_t>(meshGpuVerts.size(), 256);
                    D3D11_BUFFER_DESC vbDesc = {};
                    vbDesc.ByteWidth = static_cast<UINT>(state.meshVertexCapacity * sizeof(MeshVertexGpu));
                    vbDesc.Usage = D3D11_USAGE_DYNAMIC;
                    vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                    vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                    if (FAILED(state.device->CreateBuffer(&vbDesc, nullptr, &state.meshVertexBuffer)))
                    {
                        state.meshVertexCapacity = 0;
                        return;
                    }
                }
                D3D11_MAPPED_SUBRESOURCE vbMapped = {};
                if (SUCCEEDED(state.context->Map(state.meshVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &vbMapped)))
                {
                    std::memcpy(vbMapped.pData, meshGpuVerts.data(), meshGpuVerts.size() * sizeof(MeshVertexGpu));
                    state.context->Unmap(state.meshVertexBuffer, 0);
                }
                D3D11_MAPPED_SUBRESOURCE cbMapped = {};
                if (SUCCEEDED(state.context->Map(state.layerConstantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
                {
                    auto* cb = static_cast<LayerConstantBuffer*>(cbMapped.pData);
                    cb->rectNdc[0] = cb->rectNdc[1] = cb->rectNdc[2] = cb->rectNdc[3] = 0.0f;
                    cb->tint[0] = cb->tint[1] = cb->tint[2] = 1.0f;
                    cb->tint[3] = std::clamp(layer.opacity, 0.0f, 1.0f);
                    cb->matteParams[0] = static_cast<float>(matteModeInt);
                    cb->matteParams[1] = invRtW;
                    cb->matteParams[2] = invRtH;
                    cb->matteParams[3] = 0.0f;
                    cb->darkTint[0] = cb->darkTint[1] = cb->darkTint[2] = cb->darkTint[3] = 0.0f;
                    state.context->Unmap(state.layerConstantBuffer, 0);
                }
                const UINT stride = sizeof(MeshVertexGpu);
                const UINT offset = 0;
                state.context->IASetInputLayout(state.meshInputLayout);
                state.context->IASetVertexBuffers(0, 1, &state.meshVertexBuffer, &stride, &offset);
                state.context->VSSetShader(state.meshVertexShader, nullptr, 0);
                state.context->PSSetConstantBuffers(0, 1, &state.layerConstantBuffer);
                state.context->PSSetShaderResources(0, 1, &srv);
                state.context->Draw(static_cast<UINT>(meshGpuVerts.size()), 0);
                return;
            }
        }

        const float scaledW = static_cast<float>(layer.width) * std::max(1e-4f, layerTf.scale.x);
        const float scaledH = static_cast<float>(layer.height) * std::max(1e-4f, layerTf.scale.y);
        if (std::fabs(layerTf.rotationRadians) > 1e-5f)
        {
            const float cx = layerTf.position.x + scaledW * 0.5f;
            const float cy = layerTf.position.y + scaledH * 0.5f;
            const float hw = scaledW * 0.5f;
            const float hh = scaledH * 0.5f;
            const float cosR = std::cos(layerTf.rotationRadians);
            const float sinR = std::sin(layerTf.rotationRadians);
            auto makeCorner = [&](float lx, float ly, float u, float v) -> MeshVertexGpu {
                const float px = cx + lx * cosR - ly * sinR;
                const float py = cy + lx * sinR + ly * cosR;
                return MeshVertexGpu{mapXToNdc(px), mapYToNdc(py), u, v};
            };
            const MeshVertexGpu tl = makeCorner(-hw, -hh, 0.0f, 0.0f);
            const MeshVertexGpu tr = makeCorner(+hw, -hh, 1.0f, 0.0f);
            const MeshVertexGpu br = makeCorner(+hw, +hh, 1.0f, 1.0f);
            const MeshVertexGpu bl = makeCorner(-hw, +hh, 0.0f, 1.0f);
            meshGpuVerts = {tl, tr, br, tl, br, bl};

            if (state.meshVertexCapacity < 6)
            {
                if (state.meshVertexBuffer != nullptr)
                {
                    state.meshVertexBuffer->Release();
                    state.meshVertexBuffer = nullptr;
                }
                state.meshVertexCapacity = 256;
                D3D11_BUFFER_DESC vbDesc = {};
                vbDesc.ByteWidth = static_cast<UINT>(state.meshVertexCapacity * sizeof(MeshVertexGpu));
                vbDesc.Usage = D3D11_USAGE_DYNAMIC;
                vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (FAILED(state.device->CreateBuffer(&vbDesc, nullptr, &state.meshVertexBuffer)))
                {
                    state.meshVertexCapacity = 0;
                    return;
                }
            }
            D3D11_MAPPED_SUBRESOURCE vbMapped = {};
            if (SUCCEEDED(state.context->Map(state.meshVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &vbMapped)))
            {
                std::memcpy(vbMapped.pData, meshGpuVerts.data(), meshGpuVerts.size() * sizeof(MeshVertexGpu));
                state.context->Unmap(state.meshVertexBuffer, 0);
            }
            D3D11_MAPPED_SUBRESOURCE cbMapped = {};
            if (SUCCEEDED(state.context->Map(state.layerConstantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
            {
                auto* cb = static_cast<LayerConstantBuffer*>(cbMapped.pData);
                cb->rectNdc[0] = cb->rectNdc[1] = cb->rectNdc[2] = cb->rectNdc[3] = 0.0f;
                cb->tint[0] = cb->tint[1] = cb->tint[2] = 1.0f;
                cb->tint[3] = std::clamp(layer.opacity, 0.0f, 1.0f);
                cb->matteParams[0] = static_cast<float>(matteModeInt);
                cb->matteParams[1] = invRtW;
                cb->matteParams[2] = invRtH;
                cb->matteParams[3] = 0.0f;
                state.context->Unmap(state.layerConstantBuffer, 0);
            }
            const UINT stride = sizeof(MeshVertexGpu);
            const UINT offset = 0;
            state.context->IASetInputLayout(state.meshInputLayout);
            state.context->IASetVertexBuffers(0, 1, &state.meshVertexBuffer, &stride, &offset);
            state.context->VSSetShader(state.meshVertexShader, nullptr, 0);
            state.context->PSSetConstantBuffers(0, 1, &state.layerConstantBuffer);
            state.context->PSSetShaderResources(0, 1, &srv);
            state.context->Draw(6, 0);
            return;
        }

        const float leftPx = layerTf.position.x;
        const float topPx = layerTf.position.y;
        const float rightPx = leftPx + scaledW;
        const float bottomPx = topPx + scaledH;

        D3D11_MAPPED_SUBRESOURCE cbMapped = {};
        if (SUCCEEDED(state.context->Map(state.layerConstantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
        {
            auto* cb = static_cast<LayerConstantBuffer*>(cbMapped.pData);
            cb->rectNdc[0] = mapXToNdc(leftPx);
            cb->rectNdc[1] = mapYToNdc(topPx);
            cb->rectNdc[2] = mapXToNdc(rightPx);
            cb->rectNdc[3] = mapYToNdc(bottomPx);
            cb->tint[0] = 1.0f;
            cb->tint[1] = 1.0f;
            cb->tint[2] = 1.0f;
            cb->tint[3] = std::clamp(layer.opacity, 0.0f, 1.0f);
            cb->matteParams[0] = static_cast<float>(matteModeInt);
            cb->matteParams[1] = invRtW;
            cb->matteParams[2] = invRtH;
            cb->matteParams[3] = 0.0f;
            cb->darkTint[0] = cb->darkTint[1] = cb->darkTint[2] = cb->darkTint[3] = 0.0f;
            state.context->Unmap(state.layerConstantBuffer, 0);
        }

        state.context->IASetInputLayout(nullptr);
        state.context->VSSetShader(state.layerVertexShader, nullptr, 0);
        state.context->VSSetConstantBuffers(0, 1, &state.layerConstantBuffer);
        state.context->PSSetConstantBuffers(0, 1, &state.layerConstantBuffer);
        state.context->PSSetShaderResources(0, 1, &srv);
        state.context->Draw(6, 0);
    };

    // 若文档启用了 Spine Slot 模型，则被任意 Skin 附件引用的图层由 Slot 管线接管渲染，
    // 未绑定到 Slot 的普通图层依然按原有图层顺序绘制，确保平滑过渡。
    std::unordered_set<aerig::LayerId> slotManagedLayers;
    if (!doc.slots.empty())
    {
        for (const aerig::Skin& skin : doc.skins)
        {
            for (const aerig::SkinEntry& entry : skin.entries)
            {
                if (entry.attachment.layerId != aerig::kNoLayer)
                {
                    slotManagedLayers.insert(entry.attachment.layerId);
                }
            }
        }
    }

    // 按画家顺序（底 -> 顶）绘制所有可见图像图层；支持任意图层作为轨道遮罩（AE 2024+ 风格）。
    for (const aerig::ImageLayer& layer : doc.layers)
    {
        if (!slotManagedLayers.empty() && slotManagedLayers.contains(layer.id))
        {
            continue;
        }
        if (!aerig::IsLayerEffectivelyVisible(doc, layer) || layer.opacity <= 0.0f)
        {
            continue;
        }

        const aerig::ImageLayer* matteLayer = nullptr;
        if (layer.matteMode != aerig::TrackMatteMode::None && layer.matteLayerId != aerig::kNoLayer &&
            layer.matteLayerId != layer.id)
        {
            for (const aerig::ImageLayer& candidate : doc.layers)
            {
                if (candidate.id == layer.matteLayerId)
                {
                    matteLayer = &candidate;
                    break;
                }
            }
        }

        if (matteLayer != nullptr && ensureMatteTarget(request.width, request.height))
        {
            ID3D11ShaderResourceView* nullMatte = nullptr;
            state.context->PSSetShaderResources(1, 1, &nullMatte);
            const float clearZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            state.context->OMSetRenderTargets(1, &state.matteRtv, nullptr);
            state.context->ClearRenderTargetView(state.matteRtv, clearZero);
            drawSingleLayer(*matteLayer, 0);

            state.context->OMSetRenderTargets(1, &state.targetRtv, nullptr);
            state.context->PSSetShaderResources(1, 1, &state.matteSrv);
            drawSingleLayer(layer, static_cast<int>(layer.matteMode));
            state.context->PSSetShaderResources(1, 1, &nullMatte);
        }
        else
        {
            drawSingleLayer(layer, 0);
        }
    }

    // Spine Slot 管线：按求值后的 DrawOrder、混合模式与双色着色（tint-black）绘制所有可见插槽。
    if (!doc.slots.empty() && preevaluatedSlotState.has_value())
    {
        const aerig::EvaluatedSlotState& slotState = *preevaluatedSlotState;

        std::unordered_map<aerig::LayerId, const aerig::ImageLayer*> layerById;
        layerById.reserve(doc.layers.size());
        for (const aerig::ImageLayer& l : doc.layers)
        {
            layerById[l.id] = &l;
        }
        std::unordered_map<aerig::BoneId, std::size_t> boneIndexById;
        boneIndexById.reserve(doc.bones.size());
        for (std::size_t bi = 0; bi < doc.bones.size(); ++bi)
        {
            boneIndexById[doc.bones[bi].id] = bi;
        }

        auto selectBlendState = [&](aerig::BlendMode mode) -> ID3D11BlendState* {
            switch (mode)
            {
                case aerig::BlendMode::Additive: return state.additiveBlendState;
                case aerig::BlendMode::Multiply: return state.multiplyBlendState;
                case aerig::BlendMode::Screen:   return state.screenBlendState;
                case aerig::BlendMode::Normal:
                default:                         return state.alphaBlendState;
            }
        };

        auto triangulatePolygon = [](const std::vector<aerig::Vec2>& poly) -> std::vector<std::uint32_t> {
            std::vector<std::uint32_t> tris;
            const std::size_t n = poly.size();
            if (n < 3)
            {
                return tris;
            }
            // Compute signed area to normalize winding.
            double area2 = 0.0;
            for (std::size_t i = 0; i < n; ++i)
            {
                const auto& a = poly[i];
                const auto& b = poly[(i + 1) % n];
                area2 += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
            }
            const double winding = (area2 >= 0.0) ? 1.0 : -1.0;

            std::vector<std::uint32_t> idx(n);
            for (std::size_t i = 0; i < n; ++i)
            {
                idx[i] = static_cast<std::uint32_t>(i);
            }
            auto cross2 = [](aerig::Vec2 a, aerig::Vec2 b, aerig::Vec2 c) -> double {
                return (static_cast<double>(b.x - a.x) * (c.y - a.y)) -
                       (static_cast<double>(b.y - a.y) * (c.x - a.x));
            };
            auto pointInTri = [&](aerig::Vec2 p, aerig::Vec2 a, aerig::Vec2 b, aerig::Vec2 c) -> bool {
                const double c1 = cross2(a, b, p) * winding;
                const double c2 = cross2(b, c, p) * winding;
                const double c3 = cross2(c, a, p) * winding;
                return c1 >= -1e-6 && c2 >= -1e-6 && c3 >= -1e-6;
            };

            std::size_t guard = 0;
            while (idx.size() > 3 && guard++ < n * n)
            {
                bool clipped = false;
                for (std::size_t i = 0; i < idx.size(); ++i)
                {
                    const std::uint32_t iPrev = idx[(i + idx.size() - 1) % idx.size()];
                    const std::uint32_t iCurr = idx[i];
                    const std::uint32_t iNext = idx[(i + 1) % idx.size()];
                    const aerig::Vec2 a = poly[iPrev];
                    const aerig::Vec2 b = poly[iCurr];
                    const aerig::Vec2 c = poly[iNext];
                    if (cross2(a, b, c) * winding <= 1e-6)
                    {
                        continue;
                    }
                    bool containsOther = false;
                    for (std::size_t j = 0; j < idx.size(); ++j)
                    {
                        const std::uint32_t ij = idx[j];
                        if (ij == iPrev || ij == iCurr || ij == iNext)
                        {
                            continue;
                        }
                        if (pointInTri(poly[ij], a, b, c))
                        {
                            containsOther = true;
                            break;
                        }
                    }
                    if (!containsOther)
                    {
                        tris.push_back(iPrev);
                        tris.push_back(iCurr);
                        tris.push_back(iNext);
                        idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(i));
                        clipped = true;
                        break;
                    }
                }
                if (!clipped)
                {
                    break;
                }
            }
            if (idx.size() == 3)
            {
                tris.push_back(idx[0]);
                tris.push_back(idx[1]);
                tris.push_back(idx[2]);
            }
            return tris;
        };

        auto uploadMeshVerts = [&](const std::vector<MeshVertexGpu>& verts) -> bool {
            if (verts.empty())
            {
                return false;
            }
            if (state.meshVertexCapacity < verts.size())
            {
                if (state.meshVertexBuffer != nullptr)
                {
                    state.meshVertexBuffer->Release();
                    state.meshVertexBuffer = nullptr;
                }
                state.meshVertexCapacity = std::max<std::size_t>(verts.size(), 256);
                D3D11_BUFFER_DESC vbDesc = {};
                vbDesc.ByteWidth = static_cast<UINT>(state.meshVertexCapacity * sizeof(MeshVertexGpu));
                vbDesc.Usage = D3D11_USAGE_DYNAMIC;
                vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (FAILED(state.device->CreateBuffer(&vbDesc, nullptr, &state.meshVertexBuffer)))
                {
                    state.meshVertexCapacity = 0;
                    return false;
                }
            }
            D3D11_MAPPED_SUBRESOURCE vbMapped = {};
            if (SUCCEEDED(state.context->Map(state.meshVertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &vbMapped)))
            {
                std::memcpy(vbMapped.pData, verts.data(), verts.size() * sizeof(MeshVertexGpu));
                state.context->Unmap(state.meshVertexBuffer, 0);
                return true;
            }
            return false;
        };

        bool clippingActive = false;
        aerig::SlotId clipEndSlotId = aerig::kNoSlot;
        auto endClipping = [&]() {
            if (clippingActive)
            {
                state.context->OMSetDepthStencilState(nullptr, 0);
                state.context->OMSetRenderTargets(1, &state.targetRtv, nullptr);
                clippingActive = false;
                clipEndSlotId = aerig::kNoSlot;
            }
        };

        const std::string primarySkinName =
            doc.activeSkinNames.empty() ? std::string("default") : doc.activeSkinNames.back();

        for (const std::size_t slotIdx : slotState.drawOrder)
        {
            if (slotIdx >= slotState.slots.size())
            {
                continue;
            }
            const aerig::EvaluatedSlot& evalSlot = slotState.slots[slotIdx];
            if (!evalSlot.visible || evalSlot.attachmentName.empty() || evalSlot.color.a <= 0.0f)
            {
                if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                {
                    endClipping();
                }
                continue;
            }
            const aerig::ResolvedAttachment resolved =
                aerig::ResolveSlotAttachment(doc, evalSlot.slotId, evalSlot.attachmentName);
            if (resolved.attachment == nullptr)
            {
                if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                {
                    endClipping();
                }
                continue;
            }
            const aerig::Attachment& att = *resolved.attachment;

            glm::dmat3 boneWorld(1.0);
            if (boneWorldsOpt.has_value() && evalSlot.boneId != aerig::kNoBone)
            {
                const auto bIt = boneIndexById.find(evalSlot.boneId);
                if (bIt != boneIndexById.end() && bIt->second < boneWorldsOpt->size())
                {
                    boneWorld = (*boneWorldsOpt)[bIt->second];
                }
            }

            // Spine ClippingAttachment：将任意多边形写入模板缓冲（stencil=1），后续插槽直到 clipEndSlotId 均被裁剪。
            if (att.type == aerig::AttachmentType::Clipping)
            {
                if (state.stencilDsv != nullptr && state.clipWriteState != nullptr &&
                    state.clipTestState != nullptr && state.noColorBlendState != nullptr)
                {
                    const std::vector<aerig::Vec2> poly = aerig::EvaluateClippingPolygon(
                        att, boneWorld, skinPaletteOpt.has_value() ? &*skinPaletteOpt : nullptr);
                    const std::vector<std::uint32_t> triIdx = triangulatePolygon(poly);
                    meshGpuVerts.clear();
                    meshGpuVerts.reserve(triIdx.size());
                    for (const std::uint32_t idx : triIdx)
                    {
                        if (idx < poly.size())
                        {
                            meshGpuVerts.push_back(MeshVertexGpu{mapXToNdc(poly[idx].x), mapYToNdc(poly[idx].y), 0.0f, 0.0f});
                        }
                    }
                    if (uploadMeshVerts(meshGpuVerts))
                    {
                        state.context->OMSetRenderTargets(1, &state.targetRtv, state.stencilDsv);
                        state.context->ClearDepthStencilView(state.stencilDsv, D3D11_CLEAR_STENCIL, 1.0f, 0);
                        state.context->OMSetDepthStencilState(state.clipWriteState, 1);
                        state.context->OMSetBlendState(state.noColorBlendState, blendFactor, 0xFFFFFFFFu);
                        const UINT stride = sizeof(MeshVertexGpu);
                        const UINT offset = 0;
                        state.context->IASetInputLayout(state.meshInputLayout);
                        state.context->IASetVertexBuffers(0, 1, &state.meshVertexBuffer, &stride, &offset);
                        state.context->VSSetShader(state.meshVertexShader, nullptr, 0);
                        state.context->PSSetShader(state.layerPixelShader, nullptr, 0);
                        state.context->Draw(static_cast<UINT>(meshGpuVerts.size()), 0);
                        state.context->OMSetDepthStencilState(state.clipTestState, 1);
                        clippingActive = true;
                        clipEndSlotId = att.clipEndSlotId;
                    }
                }
                continue;
            }

            if (att.type != aerig::AttachmentType::Region &&
                att.type != aerig::AttachmentType::Mesh &&
                att.type != aerig::AttachmentType::LinkedMesh)
            {
                if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                {
                    endClipping();
                }
                continue;
            }
            const auto layerIt = layerById.find(att.layerId);
            if (layerIt == layerById.end() || layerIt->second == nullptr)
            {
                if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                {
                    endClipping();
                }
                continue;
            }
            ID3D11ShaderResourceView* srv = GetOrCreateLayerSrv(state, request.docHash, *layerIt->second);
            if (srv == nullptr)
            {
                if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                {
                    endClipping();
                }
                continue;
            }

            meshGpuVerts.clear();
            if (att.type == aerig::AttachmentType::Region)
            {
                const auto corners = aerig::ComputeRegionAttachmentCorners(att, boneWorld);
                const MeshVertexGpu tl{mapXToNdc(corners[0].x), mapYToNdc(corners[0].y), 0.0f, 0.0f};
                const MeshVertexGpu tr{mapXToNdc(corners[1].x), mapYToNdc(corners[1].y), 1.0f, 0.0f};
                const MeshVertexGpu br{mapXToNdc(corners[2].x), mapYToNdc(corners[2].y), 1.0f, 1.0f};
                const MeshVertexGpu bl{mapXToNdc(corners[3].x), mapYToNdc(corners[3].y), 0.0f, 1.0f};
                meshGpuVerts = {tl, tr, br, tl, br, bl};
            }
            else
            {
                const aerig::Attachment* geom = resolved.geometrySource != nullptr ? resolved.geometrySource : &att;
                if (geom->vertices.empty() || geom->triangleIndices.size() < 3)
                {
                    if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                    {
                        endClipping();
                    }
                    continue;
                }
                aerig::Mesh tmpMesh;
                tmpMesh.vertices = geom->vertices;
                tmpMesh.triangleIndices = geom->triangleIndices;
                tmpMesh.deformationMode = aerig::DeformationMode::BonesOnly;

                // 叠加 Spine Deform（FFD）顶点位移关键帧
                if (request.evaluateAnimation && activeClipOpt.has_value())
                {
                    const std::vector<aerig::Vec2> deformOffsets = aerig::EvaluateDeformOffsets(
                        doc,
                        primarySkinName,
                        evalSlot.slotId,
                        evalSlot.attachmentName,
                        tmpMesh.vertices.size(),
                        activeClipOpt,
                        request.timeSeconds,
                        playbackMode);
                    for (std::size_t vi = 0; vi < deformOffsets.size() && vi < tmpMesh.vertices.size(); ++vi)
                    {
                        tmpMesh.vertices[vi].position.x += deformOffsets[vi].x;
                        tmpMesh.vertices[vi].position.y += deformOffsets[vi].y;
                    }
                }

                std::vector<aerig::Vec2> deformed = aerig::DeformMesh(
                    tmpMesh, skinPaletteOpt.has_value() ? *skinPaletteOpt : aerig::SkinningPalette{}, {});
                if (deformed.size() != tmpMesh.vertices.size())
                {
                    deformed.resize(tmpMesh.vertices.size());
                    for (std::size_t i = 0; i < tmpMesh.vertices.size(); ++i)
                    {
                        deformed[i] = tmpMesh.vertices[i].position;
                    }
                }
                const std::size_t triCount = geom->triangleIndices.size() / 3;
                meshGpuVerts.reserve(triCount * 3);
                for (std::size_t t = 0; t < triCount; ++t)
                {
                    const std::uint32_t i0 = geom->triangleIndices[t * 3 + 0];
                    const std::uint32_t i1 = geom->triangleIndices[t * 3 + 1];
                    const std::uint32_t i2 = geom->triangleIndices[t * 3 + 2];
                    if (i0 >= deformed.size() || i1 >= deformed.size() || i2 >= deformed.size())
                    {
                        continue;
                    }
                    meshGpuVerts.push_back(MeshVertexGpu{mapXToNdc(deformed[i0].x), mapYToNdc(deformed[i0].y),
                                                         geom->vertices[i0].uv.x, geom->vertices[i0].uv.y});
                    meshGpuVerts.push_back(MeshVertexGpu{mapXToNdc(deformed[i1].x), mapYToNdc(deformed[i1].y),
                                                         geom->vertices[i1].uv.x, geom->vertices[i1].uv.y});
                    meshGpuVerts.push_back(MeshVertexGpu{mapXToNdc(deformed[i2].x), mapYToNdc(deformed[i2].y),
                                                         geom->vertices[i2].uv.x, geom->vertices[i2].uv.y});
                }
            }

            if (!uploadMeshVerts(meshGpuVerts))
            {
                if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
                {
                    endClipping();
                }
                continue;
            }

            const bool premulRgb =
                (evalSlot.blendMode == aerig::BlendMode::Multiply || evalSlot.blendMode == aerig::BlendMode::Screen);
            D3D11_MAPPED_SUBRESOURCE cbMapped = {};
            if (SUCCEEDED(state.context->Map(state.layerConstantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
            {
                auto* cb = static_cast<LayerConstantBuffer*>(cbMapped.pData);
                cb->rectNdc[0] = cb->rectNdc[1] = cb->rectNdc[2] = cb->rectNdc[3] = 0.0f;
                cb->tint[0] = std::clamp(evalSlot.color.r * att.color.r, 0.0f, 1.0f);
                cb->tint[1] = std::clamp(evalSlot.color.g * att.color.g, 0.0f, 1.0f);
                cb->tint[2] = std::clamp(evalSlot.color.b * att.color.b, 0.0f, 1.0f);
                cb->tint[3] = std::clamp(evalSlot.color.a * att.color.a, 0.0f, 1.0f);
                cb->matteParams[0] = 0.0f;
                cb->matteParams[1] = invRtW;
                cb->matteParams[2] = invRtH;
                cb->matteParams[3] = premulRgb ? 1.0f : 0.0f;
                cb->darkTint[0] = std::clamp(evalSlot.darkColor.r, 0.0f, 1.0f);
                cb->darkTint[1] = std::clamp(evalSlot.darkColor.g, 0.0f, 1.0f);
                cb->darkTint[2] = std::clamp(evalSlot.darkColor.b, 0.0f, 1.0f);
                cb->darkTint[3] = evalSlot.hasDarkColor ? 1.0f : 0.0f;
                state.context->Unmap(state.layerConstantBuffer, 0);
            }

            state.context->OMSetBlendState(selectBlendState(evalSlot.blendMode), blendFactor, 0xFFFFFFFFu);
            const UINT stride = sizeof(MeshVertexGpu);
            const UINT offset = 0;
            state.context->IASetInputLayout(state.meshInputLayout);
            state.context->IASetVertexBuffers(0, 1, &state.meshVertexBuffer, &stride, &offset);
            state.context->VSSetShader(state.meshVertexShader, nullptr, 0);
            state.context->PSSetConstantBuffers(0, 1, &state.layerConstantBuffer);
            state.context->PSSetShaderResources(0, 1, &srv);
            state.context->Draw(static_cast<UINT>(meshGpuVerts.size()), 0);

            if (clippingActive && clipEndSlotId != aerig::kNoSlot && evalSlot.slotId == clipEndSlotId)
            {
                endClipping();
            }
        }
        endClipping();
    }

    ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
    state.context->PSSetShaderResources(0, 2, nullSrvs);
    state.context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);

    // 读回 CPU。
    state.context->CopyResource(state.stagingTexture, state.targetTexture);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const HRESULT hr = state.context->Map(state.stagingTexture, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr) || mapped.pData == nullptr)
    {
        errorMessage = "读回渲染结果失败";
        return false;
    }

    outRgba.resize(static_cast<std::size_t>(request.width) * static_cast<std::size_t>(request.height) * 4);
    const std::size_t rowBytes = static_cast<std::size_t>(request.width) * 4;
    for (int y = 0; y < request.height; ++y)
    {
        std::memcpy(outRgba.data() + static_cast<std::size_t>(y) * rowBytes,
                    static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                    rowBytes);
    }
    state.context->Unmap(state.stagingTexture, 0);
    return true;
}

void LogNote(const char* message)
{
    LogRender("%s", message != nullptr ? message : "");
}

void Shutdown()
{
    RendererState& state = GetRenderer();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.Release();
}

} // namespace aerig::render
