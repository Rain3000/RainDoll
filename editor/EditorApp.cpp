// Rig 编辑器窗口实现：Win32 + D3D11 + Dear ImGui Docking（T2.1 编辑器框架）。
//
// 结构：
//   EditorWindow::Run()     创建窗口 / D3D11 / ImGui，跑模态消息循环，返回编辑后的文档
//   EditorWindow::DrawUI()  顶部菜单栏 + 工具栏 + DockSpace（视口 / 层级 / 属性 / 时间线）
//
// 不包含 AE SDK 头文件。所有修改文档的操作统一经 EditorSession -> DocumentHistory 执行。

#include "EditorApp.h"
#include "AiBridgeApi.h"
#include "AnimationChannel.h"
#include "ArapDeformer.h"
#include "BoneTransforms.h"
#include "CrashDialog.h"
#include "CrashReporter.h"
#include "EditorSession.h"
#include "EditorStyle.h"
#include "FrameCache.h"
#include "ImageImport.h"
#include "MeshWarp.h"
#include "PhysicsPresets.h"
#include "PoseEvaluator.h"
#include "PngOutput.h"
#include "PsdImport.h"
#include "Skinning.h"
#include "SlotEvaluator.h"
#include "SpineBinary.h"
#include "SpineConstraints.h"
#include "SpineJson.h"
#include "SpineProject.h"
#include "SwayPresets.h"
#include "ViewportCamera.h"
#include "WeightPaint.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <imgui_internal.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <memory>
#include <utility>
#include <mutex>
#include <stdexcept>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ImGui 的 Win32 backend 需要转发窗口消息。
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace aerig
{
namespace
{
const wchar_t* kWindowClassName = L"AeRigEditorWindow";
std::int32_t g_lastPrecompId = 0;
std::string g_lastPrecompName;

// 将需要在 AE 主 UI 线程执行的 AEGP 调用从独立编辑器线程安全转发到 AE 主线程，
// 避免编辑器线程直接调 AEGP_RenderAndCheckoutLayerFrame 时与阻塞等待的 AE 主线程互相死锁。
struct HostThreadDispatcher
{
    HANDLE doneEvent = nullptr;
    HANDLE taskReadyEvent = nullptr;
    std::mutex mutex;
    std::queue<std::function<void()>> tasks;

    void Post(std::function<void()> task)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            tasks.push(std::move(task));
        }
        if (taskReadyEvent != nullptr)
        {
            SetEvent(taskReadyEvent);
        }
    }

    void InvokeSync(std::function<void()> task)
    {
        std::mutex waitMutex;
        std::condition_variable waitCv;
        bool finished = false;
        Post([&]() {
            if (task)
            {
                task();
            }
            {
                std::lock_guard<std::mutex> lock(waitMutex);
                finished = true;
                waitCv.notify_one();
            }
        });
        std::unique_lock<std::mutex> lock(waitMutex);
        waitCv.wait(lock, [&]() { return finished; });
    }
};

const char* kPanelViewport = "视口###Viewport";
const char* kPanelHierarchy = "层级###Hierarchy";
const char* kPanelInspector = "属性###Inspector";
const char* kPanelTimeline = "时间线###Timeline";

constexpr float kRadToDeg = 57.29577951308232f;
constexpr float kDegToRad = 0.017453292519943295f;

float DistancePointToSegment(ImVec2 p, ImVec2 a, ImVec2 b)
{
    const float abx = b.x - a.x;
    const float aby = b.y - a.y;
    const float lenSq = abx * abx + aby * aby;
    if (lenSq <= 1e-6f)
    {
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    const float t = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / lenSq, 0.0f, 1.0f);
    const float cx = a.x + t * abx;
    const float cy = a.y + t * aby;
    return std::hypot(p.x - cx, p.y - cy);
}

bool IsShiftHeld(const ImGuiIO& io) noexcept
{
    return io.KeyShift || ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
}

bool IsAltHeld(const ImGuiIO& io) noexcept
{
    return io.KeyAlt || ((GetKeyState(VK_MENU) & 0x8000) != 0);
}

enum class GizmoAxis
{
    None = 0,
    X = 1,
    Y = 2,
    XY = 3,
    Rotate = 4,
};

enum class GizmoSpace
{
    Local = 0,
    Parent = 1,
    World = 2,
};

enum class MeshEditSubTool
{
    Modify = 0, // 移动顶点
    Create = 1, // 点击轮廓边插入轮廓点 / 点击内部加内部点
    Delete = 2, // 左键直接点击顶点删除
};

enum class WeightViewMode
{
    PieMultiBone = 0, // Spine 多骨彩色饼图 + 混合着色
    Heatmap = 1,      // 当前选中骨骼单骨热力图
};

enum class PinSubTool
{
    Select = 0,
    PlacePosition = 1,
    PlaceBend = 2,
    PlaceStarch = 3,
    PaintStarch = 4,
    PaintOverlap = 5,
    PlaceRotate = 6,
    PlaceScale = 7,
};

ImVec4 BoneWeightColor(BoneId boneId)
{
    static constexpr ImVec4 kPalette[12] = {
        ImVec4(1.00f, 0.54f, 0.16f, 1.0f), // 橙
        ImVec4(0.14f, 0.84f, 0.96f, 1.0f), // 青
        ImVec4(0.38f, 0.88f, 0.30f, 1.0f), // 绿
        ImVec4(0.95f, 0.30f, 0.78f, 1.0f), // 洋红
        ImVec4(1.00f, 0.84f, 0.20f, 1.0f), // 金黄
        ImVec4(0.35f, 0.62f, 1.00f, 1.0f), // 天蓝
        ImVec4(0.98f, 0.36f, 0.36f, 1.0f), // 珊瑚红
        ImVec4(0.68f, 0.42f, 1.00f, 1.0f), // 紫罗兰
        ImVec4(0.22f, 0.92f, 0.68f, 1.0f), // 薄荷绿
        ImVec4(1.00f, 0.66f, 0.50f, 1.0f), // 桃橙
        ImVec4(0.24f, 0.76f, 1.00f, 1.0f), // 蔚蓝
        ImVec4(1.00f, 0.52f, 0.72f, 1.0f), // 粉红
    };
    const std::size_t idx = (boneId > 0) ? static_cast<std::size_t>((boneId - 1) % 12u) : 0u;
    return kPalette[idx];
}

ImU32 BoneWeightColorU32(BoneId boneId, int alpha = 255)
{
    const ImVec4 c = BoneWeightColor(boneId);
    return IM_COL32(static_cast<int>(c.x * 255.0f + 0.5f),
                    static_cast<int>(c.y * 255.0f + 0.5f),
                    static_cast<int>(c.z * 255.0f + 0.5f),
                    std::clamp(alpha, 0, 255));
}

ImU32 HeatmapColorU32(float weight, int alpha = 150)
{
    const float w = std::clamp(weight, 0.0f, 1.0f);
    if (w <= 0.002f)
    {
        return IM_COL32(30, 45, 80, alpha / 3);
    }
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    if (w < 0.25f)
    {
        const float t = w / 0.25f;
        r = 0.10f;
        g = 0.25f + 0.65f * t;
        b = 0.95f;
    }
    else if (w < 0.5f)
    {
        const float t = (w - 0.25f) / 0.25f;
        r = 0.10f + 0.25f * t;
        g = 0.90f;
        b = 0.95f * (1.0f - t);
    }
    else if (w < 0.75f)
    {
        const float t = (w - 0.5f) / 0.25f;
        r = 0.35f + 0.65f * t;
        g = 0.90f;
        b = 0.05f;
    }
    else
    {
        const float t = (w - 0.75f) / 0.25f;
        r = 1.0f;
        g = 0.90f * (1.0f - 0.75f * t);
        b = 0.05f;
    }
    return IM_COL32(static_cast<int>(r * 255.0f + 0.5f),
                    static_cast<int>(g * 255.0f + 0.5f),
                    static_cast<int>(b * 255.0f + 0.5f),
                    std::clamp(alpha, 0, 255));
}

ImU32 BlendedVertexWeightColorU32(const Vertex& vertex, int alpha)
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float total = 0.0f;
    for (const auto& entry : vertex.weights)
    {
        if (entry.boneId != kNoBone && entry.weight > 1e-5f)
        {
            const ImVec4 c = BoneWeightColor(entry.boneId);
            r += c.x * entry.weight;
            g += c.y * entry.weight;
            b += c.z * entry.weight;
            total += entry.weight;
        }
    }
    if (total <= 1e-5f)
    {
        return IM_COL32(140, 150, 165, alpha / 3);
    }
    r /= total;
    g /= total;
    b /= total;
    return IM_COL32(static_cast<int>(std::clamp(r, 0.0f, 1.0f) * 255.0f + 0.5f),
                    static_cast<int>(std::clamp(g, 0.0f, 1.0f) * 255.0f + 0.5f),
                    static_cast<int>(std::clamp(b, 0.0f, 1.0f) * 255.0f + 0.5f),
                    std::clamp(alpha, 0, 255));
}

void DrawVertexWeightPie(ImDrawList* drawList, ImVec2 center, float radius, const Vertex& vertex)
{
    float total = 0.0f;
    for (const auto& entry : vertex.weights)
    {
        if (entry.boneId != kNoBone && entry.weight > 1e-5f)
        {
            total += entry.weight;
        }
    }

    if (total <= 1e-5f)
    {
        drawList->AddCircleFilled(center, radius * 0.72f, IM_COL32(60, 65, 75, 210), 12);
        drawList->AddCircle(center, radius * 0.72f, IM_COL32(210, 215, 225, 220), 12, 1.2f);
        return;
    }

    constexpr float kTwoPi = 6.2831853071795864769f;
    float startAngle = -1.5707963267948966f; // 从 12 点方向开始
    for (const auto& entry : vertex.weights)
    {
        if (entry.boneId == kNoBone || entry.weight <= 1e-5f)
        {
            continue;
        }
        const float frac = entry.weight / total;
        const ImU32 col = BoneWeightColorU32(entry.boneId, 255);
        if (frac >= 0.995f)
        {
            drawList->AddCircleFilled(center, radius, col, 16);
            break;
        }
        const float endAngle = startAngle + frac * kTwoPi;
        const int segs = std::max(3, static_cast<int>(std::ceil(frac * 18.0f)));
        drawList->PathClear();
        drawList->PathLineTo(center);
        drawList->PathArcTo(center, radius, startAngle, endAngle, segs);
        drawList->PathFillConvex(col);
        startAngle = endAngle;
    }
    drawList->AddCircle(center, radius, IM_COL32(15, 18, 24, 240), 16, 1.3f);
}

void DrawArrowHead(ImDrawList* drawList, ImVec2 tip, ImVec2 dir, float size, ImU32 color)
{
    const ImVec2 perp(-dir.y, dir.x);
    const ImVec2 base(tip.x - dir.x * size, tip.y - dir.y * size);
    const ImVec2 left(base.x + perp.x * (size * 0.45f), base.y + perp.y * (size * 0.45f));
    const ImVec2 right(base.x - perp.x * (size * 0.45f), base.y - perp.y * (size * 0.45f));
    drawList->AddTriangleFilled(tip, left, right, color);
}

void DrawTexturedMesh(ImDrawList* drawList,
                      ID3D11ShaderResourceView* srv,
                      const std::vector<ImVec2>& screenPositions,
                      const Mesh& mesh,
                      ImU32 tintColor)
{
    if (srv == nullptr || screenPositions.size() != mesh.vertices.size() || mesh.triangleIndices.size() < 3)
    {
        return;
    }

    const std::size_t triCount = mesh.triangleIndices.size() / 3;
    int validTriCount = 0;
    for (std::size_t t = 0; t < triCount; ++t)
    {
        const std::uint32_t i0 = mesh.triangleIndices[t * 3 + 0];
        const std::uint32_t i1 = mesh.triangleIndices[t * 3 + 1];
        const std::uint32_t i2 = mesh.triangleIndices[t * 3 + 2];
        if (i0 < mesh.vertices.size() && i1 < mesh.vertices.size() && i2 < mesh.vertices.size())
        {
            ++validTriCount;
        }
    }
    if (validTriCount <= 0)
    {
        return;
    }

    const std::vector<std::size_t> triOrder = SortMeshTrianglesByOverlap(mesh);
    drawList->PushTextureID(reinterpret_cast<ImTextureID>(srv));
    drawList->PrimReserve(validTriCount * 3, validTriCount * 3);
    for (const std::size_t t : triOrder)
    {
        const std::uint32_t i0 = mesh.triangleIndices[t * 3 + 0];
        const std::uint32_t i1 = mesh.triangleIndices[t * 3 + 1];
        const std::uint32_t i2 = mesh.triangleIndices[t * 3 + 2];
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size())
        {
            continue;
        }
        const ImDrawIdx baseIdx = static_cast<ImDrawIdx>(drawList->_VtxCurrentIdx);
        drawList->PrimWriteVtx(screenPositions[i0], ImVec2(mesh.vertices[i0].uv.x, mesh.vertices[i0].uv.y), tintColor);
        drawList->PrimWriteVtx(screenPositions[i1], ImVec2(mesh.vertices[i1].uv.x, mesh.vertices[i1].uv.y), tintColor);
        drawList->PrimWriteVtx(screenPositions[i2], ImVec2(mesh.vertices[i2].uv.x, mesh.vertices[i2].uv.y), tintColor);
        drawList->PrimWriteIdx(baseIdx);
        drawList->PrimWriteIdx(static_cast<ImDrawIdx>(baseIdx + 1));
        drawList->PrimWriteIdx(static_cast<ImDrawIdx>(baseIdx + 2));
    }
    drawList->PopTextureID();
}

void DrawMeshWarpTriangles(ImDrawList* drawList,
                           ID3D11ShaderResourceView* srv,
                           const std::vector<MeshWarpTriVert>& verts,
                           const ViewportCamera& camera,
                           ImVec2 origin,
                           ImVec2 viewportSize,
                           ImU32 tintColor)
{
    if (srv == nullptr || verts.size() < 3)
    {
        return;
    }
    const std::size_t triCount = verts.size() / 3;
    drawList->PushTextureID(reinterpret_cast<ImTextureID>(srv));
    drawList->PrimReserve(static_cast<int>(triCount * 3), static_cast<int>(triCount * 3));
    for (std::size_t t = 0; t < triCount; ++t)
    {
        const ImDrawIdx baseIdx = static_cast<ImDrawIdx>(drawList->_VtxCurrentIdx);
        for (std::size_t k = 0; k < 3; ++k)
        {
            const MeshWarpTriVert& v = verts[t * 3 + k];
            const Vec2 vp = camera.CanvasToViewport(v.canvasPos, viewportSize.x, viewportSize.y);
            drawList->PrimWriteVtx(ImVec2(origin.x + vp.x, origin.y + vp.y), ImVec2(v.uv.x, v.uv.y), tintColor);
        }
        drawList->PrimWriteIdx(baseIdx);
        drawList->PrimWriteIdx(static_cast<ImDrawIdx>(baseIdx + 1));
        drawList->PrimWriteIdx(static_cast<ImDrawIdx>(baseIdx + 2));
    }
    drawList->PopTextureID();
}

void DrawIkTargetHandle(ImDrawList* drawList, ImVec2 pos, bool selected, bool hovered, bool enabled)
{
    const float r = (selected || hovered) ? 10.5f : 8.5f;
    const ImU32 col = !enabled
                          ? IM_COL32(150, 155, 165, 180)
                          : ((selected || hovered) ? IM_COL32(255, 225, 75, 255) : IM_COL32(245, 115, 220, 240));
    const ImU32 fill = !enabled ? IM_COL32(80, 85, 95, 90) : IM_COL32(255, 180, 70, (selected || hovered) ? 140 : 80);

    const ImVec2 diamond[4] = {
        ImVec2(pos.x, pos.y - r),
        ImVec2(pos.x + r, pos.y),
        ImVec2(pos.x, pos.y + r),
        ImVec2(pos.x - r, pos.y),
    };
    drawList->AddConvexPolyFilled(diamond, 4, fill);
    drawList->AddPolyline(diamond, 4, col, ImDrawFlags_Closed, (selected || hovered) ? 2.4f : 1.8f);

    const float cross = r + 5.0f;
    drawList->AddLine(ImVec2(pos.x - cross, pos.y), ImVec2(pos.x + cross, pos.y), col, 1.4f);
    drawList->AddLine(ImVec2(pos.x, pos.y - cross), ImVec2(pos.x, pos.y + cross), col, 1.4f);
}

void DrawSpineBoneShape(ImDrawList* drawList,
                        ImVec2 origin,
                        ImVec2 tip,
                        ImU32 fillCol,
                        ImU32 borderCol,
                        bool selected)
{
    const float dx = tip.x - origin.x;
    const float dy = tip.y - origin.y;
    const float len = std::hypot(dx, dy);

    const float jointRadius = selected ? 6.5f : 5.0f;
    if (len < 10.0f)
    {
        // 短骨骼/零长骨骼：画菱形控制点
        const float r = selected ? 9.0f : 7.0f;
        const ImVec2 pts[4] = {
            ImVec2(origin.x, origin.y - r),
            ImVec2(origin.x + r, origin.y),
            ImVec2(origin.x, origin.y + r),
            ImVec2(origin.x - r, origin.y),
        };
        drawList->AddConvexPolyFilled(pts, 4, fillCol);
        drawList->AddPolyline(pts, 4, borderCol, ImDrawFlags_Closed, selected ? 2.0f : 1.5f);
        return;
    }

    const float ux = dx / len;
    const float uy = dy / len;
    const float px = -uy;
    const float py = ux;

    const float baseOffset = std::min(len * 0.22f, 16.0f);
    const float halfWidth = std::clamp(len * 0.08f, 3.0f, 8.0f);

    const ImVec2 neck(origin.x + ux * baseOffset, origin.y + uy * baseOffset);
    const ImVec2 leftWing(neck.x + px * halfWidth, neck.y + py * halfWidth);
    const ImVec2 rightWing(neck.x - px * halfWidth, neck.y - py * halfWidth);

    const ImVec2 poly[4] = {origin, leftWing, tip, rightWing};
    drawList->AddConvexPolyFilled(poly, 4, fillCol);
    drawList->AddPolyline(poly, 4, borderCol, ImDrawFlags_Closed, selected ? 2.0f : 1.5f);

    drawList->AddCircleFilled(origin, jointRadius, borderCol);
    drawList->AddCircleFilled(origin, jointRadius * 0.55f, IM_COL32(25, 28, 34, 255));
}

// ---------------------------------------------------------------------------
// 诊断日志 + 卡住检测（写入 %TEMP%\ae_rig_editor.log）
// ---------------------------------------------------------------------------
FILE* g_logFile = nullptr;
std::atomic<unsigned long long> g_lastPumpTick{0};
std::atomic<unsigned int> g_lastMessage{0};
std::atomic<unsigned long long> g_framesRendered{0};
std::atomic<bool> g_watchdogStop{false};
// 0=消息循环空闲 1=DispatchMessage 2=ImGui NewFrame 3=DrawUI 4=ImGui::Render
// 5=DX11 RenderDrawData 6=Present
std::atomic<int> g_phase{0};

void LogLine(const char* format, ...)
{
    if (g_logFile == nullptr)
    {
        return;
    }
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    std::fprintf(g_logFile,
                 "[%02u:%02u:%02u.%03u] ",
                 static_cast<unsigned>(now.wHour),
                 static_cast<unsigned>(now.wMinute),
                 static_cast<unsigned>(now.wSecond),
                 static_cast<unsigned>(now.wMilliseconds));
    va_list args;
    va_start(args, format);
    std::vfprintf(g_logFile, format, args);
    va_end(args);
    std::fputc('\n', g_logFile);
    std::fflush(g_logFile);
}

void OpenLog()
{
    wchar_t tempPath[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tempPath) == 0)
    {
        return;
    }
    const std::wstring path = std::wstring(tempPath) + L"ae_rig_editor.log";
    g_logFile = _wfopen(path.c_str(), L"w");
}

void CloseLog()
{
    if (g_logFile != nullptr)
    {
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

// 编辑器跑在独立线程上，用 AttachThreadInput 临时附加到前台线程以确保首下点击与键盘焦点正常。
void ForceForegroundWindow(HWND hwnd)
{
    HWND foregroundWindow = GetForegroundWindow();
    const DWORD foregroundThread =
        foregroundWindow != nullptr ? GetWindowThreadProcessId(foregroundWindow, nullptr) : 0;
    const DWORD currentThread = GetCurrentThreadId();
    const bool attached = foregroundThread != 0 && foregroundThread != currentThread &&
                          AttachThreadInput(currentThread, foregroundThread, TRUE) != 0;

    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    if (attached)
    {
        AttachThreadInput(currentThread, foregroundThread, FALSE);
    }
}

void WatchdogThreadProc()
{
    while (!g_watchdogStop.load())
    {
        Sleep(500);
        const unsigned long long now = GetTickCount64();
        const unsigned long long last = g_lastPumpTick.load();
        if (last != 0 && now - last > 5000)
        {
            LogLine("WATCHDOG: UI thread stuck for %llu ms (lastMsg=0x%04X frames=%llu phase=%d)",
                    now - last,
                    g_lastMessage.load(),
                    g_framesRendered.load(),
                    g_phase.load());
        }
    }
}

void LoadChineseFont()
{
    ImGuiIO& io = ImGui::GetIO();

    const wchar_t* candidates[] = {
        L"C:\\Windows\\Fonts\\msyh.ttc",
        L"C:\\Windows\\Fonts\\msyh.ttf",
        L"C:\\Windows\\Fonts\\simhei.ttf",
        L"C:\\Windows\\Fonts\\simsun.ttc",
    };

    for (const wchar_t* path : candidates)
    {
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        {
            continue;
        }

        ImFontConfig config;
        config.OversampleH = 2;
        config.OversampleV = 1;
        config.PixelSnapH = false;

        char utf8Path[MAX_PATH * 4] = {};
        const int utf8Length = WideCharToMultiByte(
            CP_UTF8, 0, path, -1, utf8Path, static_cast<int>(sizeof(utf8Path)), nullptr, nullptr);
        if (utf8Length <= 0)
        {
            continue;
        }

        ImFont* font = io.Fonts->AddFontFromFileTTF(
            utf8Path, 17.0f, &config, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
        if (font != nullptr)
        {
            return;
        }
    }

    io.Fonts->AddFontDefault();
}

const char* DeformationModeName(DeformationMode mode)
{
    switch (mode)
    {
    case DeformationMode::BonesOnly:
        return "仅骨骼";
    case DeformationMode::PinsOnly:
        return "仅图钉";
    case DeformationMode::BonesThenPins:
        return "骨骼 + 图钉叠加";
    }
    return "未知";
}

class EditorWindow
{
public:
    bool Run(const DocumentEditorRequest& request,
             DocumentEditorResult& result,
             std::wstring& errorMessage,
             HostThreadDispatcher* hostDispatcher = nullptr);
    std::optional<RigDocument> SnapshotDocumentForBackup() const;
    crash::DocumentSummary BuildDocumentSummary() const;

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool CreateWindowAndDevice(const DocumentEditorRequest& request, std::wstring& errorMessage);
    bool InitImGui(std::wstring& errorMessage);
    void ResizeSwapChain(UINT width, UINT height);
    void RenderFrame();
    void DrawUI();
    void HandleShortcuts();
    void BuildDefaultDockLayout(ImGuiID dockspaceId, ImVec2 dockspaceSize);
    bool IsPinOnlyMode() const noexcept { return Session().Document().workspaceMode == WorkspaceMode::PinOnly; }
    void ApplyWorkspaceMode(WorkspaceMode mode);
    void DrawWorkspaceModePickerModal();
    void OpenMeshTraceDialog(LayerId layerId);
    void CloseMeshTraceDialog();
    void DrawMeshTraceDialog();
    void TriggerRefreshPrecomp();
    void DrawMainMenuBar();
    void DrawStatusBar();
    void DrawViewportPanel();
    void DrawHierarchyPanel();
    void DrawBoneTreeRecursive(BoneId boneId,
                               std::vector<bool>& visited,
                               const std::unordered_map<BoneId, std::size_t>& boneIndexById,
                               const std::unordered_map<BoneId, std::vector<BoneId>>& childrenByParent);
    void ActivateHierarchyBone(BoneId boneId);
    void DrawInspectorPanel();
    void DrawSwayInspector(const SwayConstraint& constraint);
    void DrawPhysicsInspector(const PhysicsConstraint& constraint);
    void DrawGlobalPhysicsInspector();
    void DrawPinInspector(std::size_t meshIndex, const Pin& pin);
    const PhysicsClipCache* ResolvePhysicsPreview(RigDocument& preview, std::size_t clip, bool seek);
    void ResolvePinPhysicsPreview(RigDocument& preview, std::size_t clip);
    bool UpdateLivePhysics(const RigDocument& preview, std::vector<Transform2D>& pose, bool playLive);
    void DrawTimelinePanel();
    void DrawGraphEditor(std::size_t clipIdx);
    void SwitchMode(EditorMode mode);
    void TogglePlayback();
    void SelectBoneWithModifiers(BoneId boneId, bool shiftHeld, bool altHeld);
    std::vector<BoneId> SelectedBones() const;
    void PrepareBindingSelection(bool keepBones);
    LayerId SelectedBindingLayer() const;
    void DrawAutoBindButton(LayerId layerId, bool compact = false);
    void SyncDraftColorFromSession();
    void SyncDraftLayerFromSession();
    void SyncDraftBoneFromSession();
    void SyncLayerTextures();
    void ReleaseLayerTextures();
    void ImportPngViaDialog();
    void ImportPsdViaDialog(bool updateExistingByName);
    void ReimportLastPsd();
    void ApplyPsdFromFile(const std::filesystem::path& filePath, bool updateExistingByName);
    void FitViewportToCanvas();
    void ResetViewportZoom100();
    std::vector<BoneId> GetBoundBonesForMesh(std::size_t meshIndex) const;
    void BindBoneToMeshUi(std::size_t meshIndex, BoneId boneId);
    void ToggleBindBoneToMeshUi(std::size_t meshIndex, BoneId boneId, bool includeDescendants, bool forceAddOnly = false);
    bool AutoWeightBoundBonesForMesh(std::size_t meshIndex);
    void FinishBoneBindPickMode();
    void EnterWeightEditMode(std::size_t meshIndex);
    std::optional<std::size_t> ActiveClipIndex() const noexcept;
    std::size_t EnsureActiveClip();
    double SnapTimeToFrame(double timeSeconds) const noexcept;
    void KeyBoneTransformAtCurrentTime(BoneId boneId, const Transform2D& transform, bool keyT, bool keyR, bool keyS);
    void KeySelectedBoneAtCurrentTime();
    std::size_t CountSelectedKeyableTargets() const;
    void SelectAllInActiveList();
    void DeleteSelectedKeyframes();
    void ClearTimelineKeySelection();
    void RefreshFrameCacheInspection();
    void StartPreRenderClip(render::FrameCacheFormat format = render::FrameCacheFormat::PngSequence);
    void CancelAndJoinPreRender();
    void StartPngExport();
    void DrawPngExportModal();
    void CancelAndJoinPngExport();
    bool RestoreCrashBackupFromFile(const std::filesystem::path& filePath);
    void RestoreCrashBackupViaDialog();
    void DrawCrashRecoveryModal();
    void ImportPrecompById(std::int32_t compItemId, const std::string& compName, bool updateExistingByName);
    void CancelAndWaitPrecompImport();
    void StepHistory(bool redo);
    bool HasUnsavedChanges() const;
    bool IsLayerEffectivelyVisible(const ImageLayer& layer) const;
    bool SaveDocument(bool force = false);
    void CloseEditor();
    void DrawSaveCloseActions();
    void OpenDiagnosticReportDialog(const char* source,
                                    const char* title,
                                    const char* message,
                                    bool simulateCrashBackup = false);
    void Cleanup();

    struct CachedLayerTexture
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        const std::uint8_t* pixelsPtr = nullptr;
        std::uint64_t pixelsHash = 0;
    };

    HWND hwnd_ = nullptr;
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    IDXGISwapChain* swapChain_ = nullptr;
    ID3D11RenderTargetView* renderTargetView_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    bool imguiContextCreated_ = false;
    bool imguiBackendsReady_ = false;
    bool closeRequested_ = false;
    bool savePending_ = false;
    bool closePending_ = false;
    bool layoutInitialized_ = false;
    bool resetLayoutRequested_ = false;
    int canvasWidth_ = 1920;
    int canvasHeight_ = 1080;

    ViewportCamera camera_;
    bool cameraFollowsCanvasFit_ = true;
    LONG captionStart_ = 0;
    LONG captionEnd_ = 0;
    LONG menuHeight_ = 0;
    float cameraFitPadding_ = 32.0f;
    bool showGrid_ = false;
    bool showCheckerboard_ = false;
    bool showCanvasOutline_ = false;
    ImGuiTextFilter hierarchyBoneFilter_;
    bool showBones_ = true;
    bool showMeshes_ = false;
    bool showIkTargets_ = true;
    bool showWeightsOverlay_ = false;
    bool showWeightPies_ = true;           // Spine 权重视图「Pie 饼图」开关
    bool showWeightSurfaceOverlay_ = true; // Spine 权重视图「Overlay 彩色叠加」开关
    bool draggingIkTarget_ = false;
    std::uint32_t draggingIkId_ = 0;
    Vec2 draftIkTargetPos_{};
    EditorMode lastSyncedMode_ = EditorMode::Setup;

    // 动画时间线、摄影表、播放与洋葱皮状态（T4.1）
    std::size_t activeClipIndex_ = 0;
    std::size_t savedClipIndex_ = 0;
    double currentTimeSeconds_ = 0.0;
    double poseOverrideTimeSeconds_ = -1.0;
    float timelineFps_ = 30.0f;
    double hostTimelineFps_ = 30.0;
    double hostDurationSeconds_ = 0.0;
    bool lockHostTiming_ = false;
    bool isPlaying_ = false;
    bool loopPlayback_ = true;
    bool savedLoopPlayback_ = true;
    bool autoKeyEnabled_ = true;
    bool showOnionSkin_ = false;
    std::chrono::steady_clock::time_point lastPlayTick_{};
    float timelinePixelsPerSec_ = 160.0f;
    bool fitTimelineRequested_ = true;
    bool showUnkeyedTracks_ = false;
    bool showDopesheetChannels_ = true;
    bool scrubbingTimeline_ = false;
    std::optional<BonePhysicsSimulation> livePhysics_;
    std::vector<Transform2D> lastPhysicsDriver_;
    double livePhysicsTime_ = 0.0;
    double livePhysicsRemainder_ = 0.0;
    double livePhysicsRecovering_ = 0.0;
    bool livePhysicsPlaying_ = false;
    std::shared_ptr<const PhysicsClipCache> previewPhysicsCache_;
    std::optional<std::size_t> previewPhysicsClip_;
    std::uint64_t previewPhysicsGeneration_ = 0;
    bool previewPhysicsLoop_ = false;
    std::shared_ptr<const PinPhysicsClipCache> previewPinPhysicsCache_;
    std::optional<std::size_t> previewPinPhysicsClip_;
    std::uint64_t previewPinPhysicsGeneration_ = 0;
    bool previewPinPhysicsLoop_ = false;
    bool draggingTimelineKey_ = false;
    BoneId dragKeyBoneId_ = kNoBone;
    double dragKeyOldTime_ = 0.0;
    double dragKeyCurTime_ = 0.0;
    std::vector<std::pair<BoneId, double>> selectedDopesheetKeys_;
    std::optional<std::size_t> keySelectionClip_;
    bool showWorkspaceModePicker_ = false;
    bool openWorkspaceModePickerModal_ = false;
    bool timelineFocused_ = false;
    bool hierarchyFocused_ = false;
    enum class ActiveListFocus
    {
        None = 0,
        Layers = 1,
        Timeline = 2,
    };
    ActiveListFocus activeListFocus_ = ActiveListFocus::None;
    struct PinRef
    {
        std::size_t meshIndex = 0;
        PinId pinId = kNoPin;
        bool operator==(const PinRef&) const = default;
    };
    struct PinRefHash
    {
        std::size_t operator()(const PinRef& p) const noexcept
        {
            return (p.meshIndex * 1315423911ull) ^ static_cast<std::size_t>(p.pinId);
        }
    };
    enum class TimelineRowKind
    {
        Bone = 0,
        Pin = 1,
        Layer = 2,
    };
    struct TimelineRowItem
    {
        TimelineRowKind kind = TimelineRowKind::Bone;
        BoneId boneId = kNoBone;
        std::size_t meshIndex = 0;
        PinId pinId = kNoPin;
        LayerId layerId = kNoLayer;
        bool operator==(const TimelineRowItem&) const = default;
    };
    void SelectTimelineRowWithModifiers(const TimelineRowItem& item, bool ctrlHeld, bool shiftHeld);
    void TogglePinInSelection(std::size_t meshIndex, PinId pinId, bool multiMod);
    std::vector<PinId> SelectedPinIdsForMesh(std::size_t meshIndex) const;
    bool dopesheetBoxSelecting_ = false;
    ImVec2 dopesheetBoxStart_{0.0f, 0.0f};
    ImVec2 dopesheetBoxEnd_{0.0f, 0.0f};

    // Blender 风格曲线编辑器（Graph Editor）状态（T4.2）
    struct GraphKeyRef
    {
        BoneId boneId = kNoBone;
        BoneChannelKind channel = BoneChannelKind::Rotate;
        double time = 0.0;
    };
    bool showGraphEditor_ = false;
    bool graphOnlySelectedBone_ = false;
    bool graphChannelVisible_[5] = {true, true, true, true, true}; // TX, TY, Rot, SX, SY
    double graphTimeMin_ = -0.1;
    double graphTimeMax_ = 2.2;
    float graphValMin_ = -95.0f;
    float graphValMax_ = 95.0f;
    bool graphFramedOnce_ = false;
    bool graphHasSelection_ = false;
    BoneId graphSelBoneId_ = kNoBone;
    BoneChannelKind graphSelChannel_ = BoneChannelKind::Rotate;
    double graphSelKeyTime_ = 0.0;
    std::vector<GraphKeyRef> selectedGraphKeys_;
    bool graphBoxSelecting_ = false;
    ImVec2 graphBoxStart_{0.0f, 0.0f};
    ImVec2 graphBoxEnd_{0.0f, 0.0f};
    int graphDragMode_ = 0; // 0=无, 1=拖动关键帧2D, 2=拖动右贝塞尔手柄(x1,y1), 3=拖动左贝塞尔手柄(x2,y2), 4=中键平移
    double graphDragOrigTime_ = 0.0;
    float graphDragOrigVal_ = 0.0f;
    double graphDragCurTime_ = 0.0;
    float graphDragCurVal_ = 0.0f;
    AnimationCurve graphDragOrigCurve_{};
    AnimationCurve graphDragCurCurve_{};
    bool editingMeshVertices_ = false;
    bool editingWeights_ = false;
    bool editingMeshWarp_ = false;
    LayerId editingMeshWarpLayerId_ = kNoLayer;
    int selectedWarpPointIdx_ = -1;
    int draggingWarpPointIdx_ = -1;
    int draggingWarpHandle_ = 0; // 0=Point, 1=Right, 2=Left, 3=Down, 4=Up
    std::optional<MeshWarpGrid> draftMeshWarp_;
    MeshWarpGrid ResolveViewportLayerWarp(const ImageLayer& layer,
                                          bool isAnimateMode,
                                          std::optional<std::size_t> activeClipOpt) const;

    bool editingPins_ = false;
    std::size_t editingPinMeshIndex_ = 0;
    PinSubTool pinSubTool_ = PinSubTool::PlacePosition;
    float pinBrushRadius_ = 55.0f;
    float pinBrushStrength_ = 2.0f;
    bool pinBrushErase_ = false;
    bool paintingPinBrush_ = false;
    std::vector<float> draftPinBrushValues_;
    bool draggingPin_ = false;
    bool pinDragMoved_ = false;
    int draggingPinMode_ = 0; // 0=位置, 1=仅旋转, 2=仅缩放, 3=旋转+缩放
    std::size_t draggingPinMeshIndex_ = 0;
    PinId draggingPinId_ = kNoPin;
    ImVec2 dragPinStartMouseScr_{0.0f, 0.0f};
    Vec2 dragPinStartCanvas_{};
    Vec2 dragPinStartPos_{};
    float dragPinStartRot_ = 0.0f;
    float dragPinStartScale_ = 1.0f;
    float dragPinStartMouseAngle_ = 0.0f;
    float dragPinStartMouseDist_ = 20.0f;
    Vec2 draftPinPos_{};
    float draftPinRot_ = 0.0f;
    float draftPinScale_ = 1.0f;
    std::optional<Pin> draftPin_;
    std::size_t draftPinMeshIndex_ = 0;
    std::uint64_t draftPinGeneration_ = 0;
    PinChainSwayConfig pinChainSwayDraft_{};
    bool weightBindPickMode_ = false;
    bool weightSelectSubMode_ = false;
    std::unordered_set<BoneId> selectedBoneIds_;
    std::unordered_set<PinRef, PinRefHash> selectedPinRefs_;
    std::vector<PinRef> selectedPinOrder_;
    std::unordered_set<LayerId> selectedLayerIds_;
    LayerId layerSelectionAnchor_ = kNoLayer;
    std::optional<TimelineRowItem> timelineSelectionAnchor_;
    std::vector<TimelineRowItem> lastTimelineRowOrder_;
    std::vector<LayerId> lastLayerPanelOrder_;
    std::optional<SwayConstraint> draftSway_;
    std::uint64_t draftSwayGeneration_ = 0;
    std::optional<PhysicsConstraint> draftPhysics_;
    std::uint64_t draftPhysicsGeneration_ = 0;
    std::optional<PhysicsGlobalSettings> draftPhysicsGlobals_;
    std::uint64_t draftPhysicsGlobalsGeneration_ = 0;
    std::unordered_set<std::size_t> selectedMeshVertices_;
    std::unordered_set<std::size_t> selectedWeightVertices_;
    int vpBoxSelectMode_ = 0; // 0=无, 1=框选骨骼, 2=框选网格点, 3=框选权重点, 4=绑定模式框选骨骼, 5=框选图钉
    ImVec2 vpBoxStart_{0.0f, 0.0f};
    ImVec2 vpBoxEnd_{0.0f, 0.0f};
    std::chrono::steady_clock::time_point lastFramePresent_{};
    Vec2 dragMeshStartCanvas_{};
    MeshEditSubTool meshEditTool_ = MeshEditSubTool::Modify;
    WeightBrushMode weightBrushMode_ = WeightBrushMode::Add;
    WeightViewMode weightViewMode_ = WeightViewMode::PieMultiBone;
    BoneId activeWeightBoneId_ = kNoBone;
    float weightBrushRadius_ = 65.0f;
    float weightBrushStrength_ = 0.35f;
    float weightReplaceValue_ = 1.0f;
    bool weightBrushSoftFalloff_ = true;
    AutoWeightParams autoWeightParams_{};
    std::unordered_map<std::size_t, std::vector<BoneId>> meshBoundBonesUi_;
    bool paintingWeightsDrag_ = false;
    std::size_t paintingMeshIndex_ = 0;
    Mesh weightPaintPreviewMesh_{};
    bool weightPaintDirty_ = false;
    MeshGenParams meshGenParams_{};
    bool meshTraceDialogOpen_ = false;
    LayerId meshTraceLayerId_ = kNoLayer;
    SpineTraceParams meshTraceParams_{};
    std::optional<Mesh> meshTracePreview_;
    bool meshTracePreviewDirty_ = false;
    bool draggingMeshVertex_ = false;
    std::size_t draggingMeshIndex_ = 0;
    std::size_t draggingVertexIndex_ = 0;
    Vec2 draftVertexPos_{};
    GizmoSpace gizmoSpace_ = GizmoSpace::Local;
    GizmoAxis hoveredGizmoAxis_ = GizmoAxis::None;
    GizmoAxis activeGizmoAxis_ = GizmoAxis::None;
    Vec2 dragGizmoAxisXWorld_{1.0f, 0.0f};
    Vec2 dragGizmoAxisYWorld_{0.0f, 1.0f};
    float dragRotateDeltaRad_ = 0.0f;
    std::vector<UINT> pendingScancodeVks_;
    bool isPanning_ = false;
    bool spaceUsedForPan_ = false;
    bool hasMouseCanvasPos_ = false;
    Vec2 mouseCanvasPos_{};
    ImVec2 lastViewportSize_{0.0f, 0.0f};

    // 视口骨骼创建与直接变换拖拽状态
    bool creatingBoneDrag_ = false;
    Vec2 createBoneStartCanvas_{};
    Vec2 createBoneEndCanvas_{};
    ImVec2 createBoneStartScreen_{0.0f, 0.0f};
    BoneId createBoneClickBoneId_ = kNoBone;
    bool transformingBoneDrag_ = false;
    BoneId draggingBoneId_ = kNoBone;
    Vec2 dragStartCanvas_{};
    Transform2D dragStartLocalTransform_{};
    glm::dmat3 dragParentWorldInv_{1.0};
    float dragParentDetSign_ = 1.0f;
    bool dragScaleCenterHandle_ = false;
    Vec2 dragBoneOriginCanvas_{};
    float dragStartAngle_ = 0.0f;
    float dragStartDist_ = 1.0f;

    BoneId draftBoneId_ = kNoBone;
    Transform2D draftBoneTransform_{};
    float draftBoneLength_ = 0.0f;
    char draftBoneName_[128] = {};

    struct ViewportMatteRt
    {
        ID3D11Texture2D* tex = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        int width = 0;
        int height = 0;

        void Release()
        {
            if (srv != nullptr) { srv->Release(); srv = nullptr; }
            if (rtv != nullptr) { rtv->Release(); rtv = nullptr; }
            if (tex != nullptr) { tex->Release(); tex = nullptr; }
            width = 0;
            height = 0;
        }
    };
    struct ViewportMatteVert
    {
        float x = 0.0f;
        float y = 0.0f;
        float u = 0.0f;
        float v = 0.0f;
    };
    struct ViewportMatteCb
    {
        float tint[4];
        float matteParams[4];
    };
    struct ViewportMatteState
    {
        bool initialized = false;
        bool initFailed = false;
        ID3D11VertexShader* vs = nullptr;
        ID3D11PixelShader* ps = nullptr;
        ID3D11InputLayout* layout = nullptr;
        ID3D11Buffer* vb = nullptr;
        std::size_t vbCap = 0;
        ID3D11Buffer* cb = nullptr;
        ID3D11BlendState* alphaBlend = nullptr;
        ID3D11SamplerState* sampler = nullptr;
        ID3D11RasterizerState* rasterizer = nullptr;
        ViewportMatteRt matteRt;
        std::vector<ViewportMatteRt> maskedPool;

        void Release()
        {
            matteRt.Release();
            for (auto& rt : maskedPool) { rt.Release(); }
            maskedPool.clear();
            if (rasterizer != nullptr) { rasterizer->Release(); rasterizer = nullptr; }
            if (sampler != nullptr) { sampler->Release(); sampler = nullptr; }
            if (alphaBlend != nullptr) { alphaBlend->Release(); alphaBlend = nullptr; }
            if (cb != nullptr) { cb->Release(); cb = nullptr; }
            if (vb != nullptr) { vb->Release(); vb = nullptr; }
            vbCap = 0;
            if (layout != nullptr) { layout->Release(); layout = nullptr; }
            if (ps != nullptr) { ps->Release(); ps = nullptr; }
            if (vs != nullptr) { vs->Release(); vs = nullptr; }
            initialized = false;
            initFailed = false;
        }
    };
    ViewportMatteState viewportMatte_;
    bool EnsureViewportMattePipeline();
    bool EnsureViewportMatteRt(ViewportMatteRt& rt, int w, int h);
    ID3D11ShaderResourceView* RenderViewportMaskedLayer(
        const ImageLayer& targetLayer,
        const std::vector<ViewportMatteVert>& targetVerts,
        float targetOpacity,
        const ImageLayer& matteLayer,
        const std::vector<ViewportMatteVert>& matteVerts,
        float matteOpacity,
        std::size_t poolSlot);

    std::unordered_map<LayerId, CachedLayerTexture> layerTextures_;
    std::uint64_t textureCacheGeneration_ = std::numeric_limits<std::uint64_t>::max();
    LayerId draftLayerId_ = kNoLayer;
    Vec2 draftLayerPos_{};
    Vec2 draftLayerScale_{1.0f, 1.0f};
    float draftLayerRotation_ = 0.0f;
    float draftLayerOpacity_ = 1.0f;
    bool lockLayerAspect_ = true;
    // 视口图层直接移动、四角缩放与顶部旋转手柄拖拽状态
    int draggingLayerHandle_ = -1; // -1=无, 0=移动, 1=左上, 2=右上, 3=右下, 4=左下, 5=旋转
    LayerId draggingLayerId_ = kNoLayer;
    Vec2 dragLayerStartMouse_{};
    Vec2 dragLayerStartPos_{};
    Vec2 dragLayerStartScale_{1.0f, 1.0f};
    float dragLayerStartRotation_ = 0.0f;
    float dragLayerStartAngle_ = 0.0f;
    // 导入图像超过画布尺寸时的自适应询问弹窗状态
    bool openFitOversizedModal_ = false;
    bool oversizedIsSpine_ = false;
    std::filesystem::path pendingOversizedSpinePath_;
    std::optional<crash::CrashBackupInfo> pendingCrashBackup_;
    bool openCrashRecoveryModal_ = false;
    std::vector<LayerId> oversizedImportedLayerIds_;
    int oversizedImportW_ = 0;

    // T9.1 预渲染磁盘缓存状态与后台进度控制
    std::optional<std::uint64_t> lastPreRenderedHash_;
    std::uint64_t cachedInspectGen_ = std::numeric_limits<std::uint64_t>::max();
    std::size_t cachedInspectClip_ = 0;
    int cachedInspectW_ = 0;
    int cachedInspectH_ = 0;
    double cachedInspectFps_ = 0.0;
    bool cachedInspectLoop_ = true;
    render::FrameCacheSpec cachedFrameCacheSpec_{};
    render::FrameCacheInfo cachedFrameCacheInfo_{};

    std::thread preRenderThread_;
    std::atomic<bool> preRenderRunning_{false};
    std::atomic<bool> preRenderCancel_{false};
    std::atomic<bool> preRenderFinished_{false};
    std::atomic<std::uint32_t> preRenderDone_{0};
    std::atomic<std::uint32_t> preRenderTotal_{0};
    bool preRenderFinishedOk_ = false;
    std::string preRenderError_;
    std::uint64_t preRenderTargetHash_ = 0;
    render::FrameCacheFormat preRenderActiveFormat_ = render::FrameCacheFormat::PngSequence;
    bool openPreRenderModal_ = false;

    bool openPngExportModal_ = false;
    render::PngSequenceResult pngExportResult_;
    std::atomic<std::uint32_t> pngExportDone_{0};
    std::atomic<std::uint32_t> pngExportTotal_{0};
    std::atomic<bool> pngExportFinished_{false};
    std::jthread pngExportThread_;

    // T9.2 AE 预合成导入（含图层效果）状态
    HostThreadDispatcher* hostDispatcher_ = nullptr;
    std::function<bool(RigDocument)> saveHostDocument_;
    std::function<std::vector<HostPrecompInfo>(std::string& outDiagnostic)> listHostPrecomps_;
    std::function<bool(std::int32_t,
                       double,
                       std::vector<ImageLayer>&,
                       std::string&,
                       const std::function<void(int done, int total, const std::string& layerName)>&,
                       const std::atomic<bool>*)>
        importHostPrecompLayers_;
    std::vector<HostPrecompInfo> precompListCache_;
    std::string precompListDiagnostic_;
    std::size_t selectedPrecompIndex_ = 0;
    std::int32_t lastPrecompId_ = 0;
    std::string lastPrecompName_;
    double precompImportTimeSeconds_ = 0.0;
    bool precompUpdateByName_ = true;
    bool openPrecompPickerModal_ = false;
    std::atomic<bool> precompImportRunning_{false};
    std::atomic<bool> precompImportCancel_{false};
    std::atomic<bool> precompImportFinished_{false};
    std::atomic<int> precompImportDone_{0};
    std::atomic<int> precompImportTotal_{0};
    std::mutex precompImportMutex_;
    std::condition_variable precompImportCv_;
    std::string precompImportCurrentLayer_;
    std::vector<ImageLayer> precompImportResultLayers_;
    bool precompImportResultOk_ = false;
    std::string precompImportResultError_;
    std::int32_t pendingPrecompId_ = 0;
    std::string pendingPrecompName_;
    bool pendingPrecompUpdateByName_ = true;
    bool openPrecompImportModal_ = false;
    int oversizedImportH_ = 0;
    std::filesystem::path lastPsdPath_;
    std::string statusNotice_;
    bool statusIsError_ = false;

    std::optional<EditorSession> session_;
    AiBridgeServer aiBridge_;
    std::uint64_t syncedGeneration_ = 0;
    float draftColor_[4] = {kDefaultColor.r, kDefaultColor.g, kDefaultColor.b, kDefaultColor.a};
    DocumentEditorResult* result_ = nullptr;

    EditorSession& Session() noexcept
    {
        return *session_;
    }
    const EditorSession& Session() const noexcept
    {
        return *session_;
    }
};

bool EditorWindow::Run(const DocumentEditorRequest& request,
                       DocumentEditorResult& result,
                       std::wstring& errorMessage,
                       HostThreadDispatcher* hostDispatcher)
{
    OpenLog();
    LogLine("edit request: autoCloseMs=%d canvas=%dx%d",
            request.autoCloseAfterMs,
            request.canvasWidth,
            request.canvasHeight);

    hostDispatcher_ = hostDispatcher;
    result_ = &result;
    result = {};
    saveHostDocument_ = request.saveDocument;
    canvasWidth_ = request.canvasWidth > 0 ? request.canvasWidth : 1920;
    canvasHeight_ = request.canvasHeight > 0 ? request.canvasHeight : 1080;
    hostTimelineFps_ = std::clamp(request.fps, 1.0, 240.0);
    timelineFps_ = static_cast<float>(hostTimelineFps_);
    hostDurationSeconds_ = request.hostDurationSeconds > 0.0 ? request.hostDurationSeconds : 0.0;
    lockHostTiming_ = request.lockHostTiming && hostDurationSeconds_ > 0.0;
    listHostPrecomps_ = request.listHostPrecomps;
    importHostPrecompLayers_ = request.importHostPrecompLayers;

    RigDocument initDoc = request.initialDocument;
    if (lockHostTiming_)
    {
        for (AnimationClip& clip : initDoc.animations)
        {
            double maxKeyTime = 0.0;
            for (const BoneAnimationTrack& track : clip.boneTracks)
            {
                const AnimationChannel* chs[] = {
                    &track.translation.x, &track.translation.y, &track.rotationRadians,
                    &track.scale.x, &track.scale.y, &track.shearRadians.x, &track.shearRadians.y,
                };
                for (const AnimationChannel* ch : chs)
                {
                    if (!ch->empty())
                    {
                        maxKeyTime = std::max(maxKeyTime, ch->back().timeSeconds);
                    }
                }
            }
            clip.durationSeconds = std::max(hostDurationSeconds_, maxKeyTime);
        }
        std::erase_if(initDoc.physicsCaches, [&](const auto& cache) {
            return !cache || cache->clipIndex >= initDoc.animations.size() ||
                   initDoc.animations[cache->clipIndex].durationSeconds != cache->durationSeconds;
        });
    }
    savedClipIndex_ = activeClipIndex_ = initDoc.activeAnimationIndex;
    savedLoopPlayback_ = loopPlayback_ = initDoc.loopAnimation;
    currentTimeSeconds_ = std::max(0.0, request.initialTimeSeconds);
    if (lockHostTiming_ && currentTimeSeconds_ > hostDurationSeconds_)
    {
        currentTimeSeconds_ = std::fmod(currentTimeSeconds_, hostDurationSeconds_);
    }

    session_.emplace(std::move(initDoc));
    cameraFitPadding_ = std::clamp(request.fitPadding, 0.0f, 128.0f);
    if (request.startInAnimationMode)
    {
        Session().SetMode(EditorMode::Animate);
        autoKeyEnabled_ = false;
    }
    if (request.initialBoneSelection != kNoBone)
    {
        Session().SelectBone(request.initialBoneSelection);
    }
    lastPrecompId_ = g_lastPrecompId;
    lastPrecompName_ = g_lastPrecompName;
    SyncDraftColorFromSession();
    SyncDraftBoneFromSession();
    if (Session().Document().workspaceMode == WorkspaceMode::Unselected && request.autoCloseAfterMs == 0)
    {
        showWorkspaceModePicker_ = true;
        openWorkspaceModePickerModal_ = true;
    }
    else if (Session().Document().workspaceMode == WorkspaceMode::PinOnly)
    {
        SwitchMode(EditorMode::Animate);
        autoKeyEnabled_ = true;
        pinSubTool_ = PinSubTool::PlacePosition;
    }
    if (!saveHostDocument_)
    {
        result.document = Session().Document();
    }

    if (!CreateWindowAndDevice(request, errorMessage))
    {
        Cleanup();
        CloseLog();
        return false;
    }

    if (!InitImGui(errorMessage))
    {
        Cleanup();
        CloseLog();
        return false;
    }

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    ForceForegroundWindow(hwnd_);

    if (request.autoCloseAfterMs == 0)
    {
        if (auto backup = crash::PeekPendingCrashBackup(); backup.has_value())
        {
            pendingCrashBackup_ = std::move(*backup);
            openCrashRecoveryModal_ = true;
        }
    }

    LogLine("editor opened: hwnd=0x%p dpi=%u", reinterpret_cast<void*>(hwnd_), GetDpiForWindow(hwnd_));
    if (!aiBridge_.Start(AiBridgeServer::DefaultEndpointPath(), request.windowTitle, request.docTitle))
    {
        LogLine("AI bridge unavailable (another editor may already own the endpoint)");
    }

    g_lastPumpTick.store(GetTickCount64());
    g_watchdogStop.store(false);
    g_framesRendered.store(0);
    std::thread watchdog(&WatchdogThreadProc);

    const auto startTime = std::chrono::steady_clock::now();
    bool quit = false;

    while (!quit)
    {
        // 只处理我们自己窗口的消息，避免重入 AE 主窗口导致死锁。
        MSG msg;
        while (PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                quit = true;
                break;
            }
            const bool wantText = imguiBackendsReady_ && ImGui::GetIO().WantTextInput;
            if (wantText || (msg.message != WM_KEYDOWN && msg.message != WM_KEYUP &&
                             msg.message != WM_SYSKEYDOWN && msg.message != WM_SYSKEYUP))
            {
                TranslateMessage(&msg);
            }
            g_phase.store(1);
            DispatchMessageW(&msg);
            g_phase.store(0);
        }

        g_lastPumpTick.store(GetTickCount64());

        if (quit || closeRequested_)
        {
            break;
        }

        // 自动化测试用：到时间自动关闭。正常使用时 autoCloseAfterMs == 0。
        if (request.autoCloseAfterMs > 0)
        {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - startTime)
                                     .count();
            if (elapsed >= request.autoCloseAfterMs)
            {
                if (request.autoCloseAsApply)
                {
                    if (request.autoCloseColor.has_value())
                    {
                        Session().SetBackgroundColor(*request.autoCloseColor);
                        lastPrecompId_ = g_lastPrecompId;
    lastPrecompName_ = g_lastPrecompName;
    SyncDraftColorFromSession();
                    }
                    LogLine("auto-close as APPLY color=(%.3f,%.3f,%.3f,%.3f)",
                            Session().Document().color.r,
                            Session().Document().color.g,
                            Session().Document().color.b,
                            Session().Document().color.a);
                    SaveDocument(true);
                }
                CloseEditor();
                break;
            }
        }

        if (IsIconic(hwnd_))
        {
            Sleep(10);
            continue;
        }

        RenderFrame();
        result.windowShown = true;
        g_framesRendered.fetch_add(1);
    }

    aiBridge_.Stop();
    LogLine("editor closing: cancelled=%d applied=%d frames=%llu",
            result.cancelled ? 1 : 0,
            result.applied ? 1 : 0,
            g_framesRendered.load());

    g_watchdogStop.store(true);
    watchdog.join();
    CloseLog();

    Cleanup();
    return true;
}

bool EditorWindow::CreateWindowAndDevice(const DocumentEditorRequest& request, std::wstring& errorMessage)
{
    const HINSTANCE instance = GetModuleHandleW(nullptr);

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_CLASSDC;
    windowClass.lpfnWndProc = &EditorWindow::StaticWndProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&windowClass) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        errorMessage = L"注册窗口类失败（RegisterClassExW）。";
        return false;
    }

    const UINT dpi = GetDpiForSystem();
    const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;

    // 默认 1280x800（按 DPI 缩放），并限制在主屏幕工作区内。
    RECT workArea = {0, 0, 1920, 1080};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const LONG maxClientWidth = std::max<LONG>(800, (workArea.right - workArea.left) - 80);
    const LONG maxClientHeight = std::max<LONG>(600, (workArea.bottom - workArea.top) - 80);

    RECT rect = {
        0,
        0,
        std::min<LONG>(static_cast<LONG>(1280.0f * scale), maxClientWidth),
        std::min<LONG>(static_cast<LONG>(800.0f * scale), maxClientHeight),
    };
    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    const int windowWidth = rect.right - rect.left;
    const int windowHeight = rect.bottom - rect.top;
    const int windowX = workArea.left + std::max(0L, (workArea.right - workArea.left - windowWidth) / 2);
    const int windowY = workArea.top + std::max(0L, (workArea.bottom - workArea.top - windowHeight) / 2);

    hwnd_ = CreateWindowExW(0,
                            kWindowClassName,
                            request.windowTitle != nullptr ? request.windowTitle : L"RainDoll 编辑器",
                            style,
                            windowX,
                            windowY,
                            windowWidth,
                            windowHeight,
                            nullptr,
                            nullptr,
                            instance,
                            this);
    if (hwnd_ == nullptr)
    {
        errorMessage = L"创建窗口失败（CreateWindowExW）。";
        return false;
    }

    const BOOL darkCaption = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkCaption, sizeof(darkCaption));

    RECT clientRect = {};
    GetClientRect(hwnd_, &clientRect);
    width_ = static_cast<UINT>(clientRect.right - clientRect.left);
    height_ = static_cast<UINT>(clientRect.bottom - clientRect.top);

    DXGI_SWAP_CHAIN_DESC swapChainDesc = {};
    swapChainDesc.BufferCount = 2;
    swapChainDesc.BufferDesc.Width = width_;
    swapChainDesc.BufferDesc.Height = height_;
    swapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapChainDesc.BufferDesc.RefreshRate.Numerator = 60;
    swapChainDesc.BufferDesc.RefreshRate.Denominator = 1;
    swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapChainDesc.OutputWindow = hwnd_;
    swapChainDesc.SampleDesc.Count = 1;
    swapChainDesc.Windowed = TRUE;
    swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL featureLevels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};

    // 在 AE 进程内硬件 D3D11 Present 会死锁（详见 HANDOFF.md 坑 1），默认走 WARP；
    // 设 AE_RIG_EDITOR_HW=1 可临时切换硬件排查。
    D3D_DRIVER_TYPE driverType = D3D_DRIVER_TYPE_WARP;
    {
        char hwSetting[16] = {};
        if (GetEnvironmentVariableA("AE_RIG_EDITOR_HW", hwSetting, sizeof(hwSetting)) > 0 &&
            std::atoi(hwSetting) != 0)
        {
            driverType = D3D_DRIVER_TYPE_HARDWARE;
        }
        LogLine("editor driver: %s", driverType == D3D_DRIVER_TYPE_WARP ? "WARP" : "HARDWARE");
    }

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr,
                                               driverType,
                                               nullptr,
                                               0,
                                               featureLevels,
                                               static_cast<UINT>(std::size(featureLevels)),
                                               D3D11_SDK_VERSION,
                                               &swapChainDesc,
                                               &swapChain_,
                                               &device_,
                                               nullptr,
                                               &context_);
    if (FAILED(hr))
    {
        hr = D3D11CreateDeviceAndSwapChain(nullptr,
                                           D3D_DRIVER_TYPE_WARP,
                                           nullptr,
                                           0,
                                           featureLevels,
                                           static_cast<UINT>(std::size(featureLevels)),
                                           D3D11_SDK_VERSION,
                                           &swapChainDesc,
                                           &swapChain_,
                                           &device_,
                                           nullptr,
                                           &context_);
    }
    if (FAILED(hr))
    {
        wchar_t buffer[256] = {};
        swprintf_s(buffer, L"创建 D3D11 设备失败（HRESULT=0x%08X）。请确认显卡驱动正常，或者不是远程桌面环境。", hr);
        errorMessage = buffer;
        return false;
    }

    ID3D11Texture2D* backBuffer = nullptr;
    if (FAILED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))) ||
        backBuffer == nullptr)
    {
        errorMessage = L"获取交换链后台缓冲失败。";
        return false;
    }
    const HRESULT rtvResult = device_->CreateRenderTargetView(backBuffer, nullptr, &renderTargetView_);
    backBuffer->Release();
    if (FAILED(rtvResult))
    {
        errorMessage = L"创建渲染目标失败。";
        return false;
    }

    SetForegroundWindow(hwnd_);
    return true;
}

bool EditorWindow::InitImGui(std::wstring& errorMessage)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    imguiContextCreated_ = true;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // 不要把 imgui.ini 写进 AE 的工作目录（保持工程干净）。
    io.IniFilename = nullptr;

    ui::ApplyStyle();

    LoadChineseFont();

    if (!ImGui_ImplWin32_Init(hwnd_))
    {
        errorMessage = L"ImGui Win32 backend 初始化失败。";
        return false;
    }
    if (!ImGui_ImplDX11_Init(device_, context_))
    {
        errorMessage = L"ImGui DX11 backend 初始化失败。";
        return false;
    }
    imguiBackendsReady_ = true;
    return true;
}

void EditorWindow::ResizeSwapChain(UINT width, UINT height)
{
    if (swapChain_ == nullptr || width == 0 || height == 0)
    {
        return;
    }
    if (renderTargetView_ != nullptr)
    {
        renderTargetView_->Release();
        renderTargetView_ = nullptr;
    }

    if (FAILED(swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)))
    {
        return;
    }

    width_ = width;
    height_ = height;

    ID3D11Texture2D* backBuffer = nullptr;
    if (SUCCEEDED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))) &&
        backBuffer != nullptr)
    {
        device_->CreateRenderTargetView(backBuffer, nullptr, &renderTargetView_);
        backBuffer->Release();
    }
}

void EditorWindow::RenderFrame()
{
    g_phase.store(2);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    g_phase.store(3);
    DrawUI();

    g_phase.store(4);
    ImGui::Render();

    g_phase.store(5);
    const float clearColor[4] = {0.09f, 0.09f, 0.10f, 1.0f};
    context_->OMSetRenderTargets(1, &renderTargetView_, nullptr);
    context_->ClearRenderTargetView(renderTargetView_, clearColor);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    g_phase.store(6);
    swapChain_->Present(1, 0);
    g_phase.store(0);
    const auto now = std::chrono::steady_clock::now();
    if (lastFramePresent_.time_since_epoch().count() != 0)
    {
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFramePresent_).count();
        if (elapsedMs < 15)
        {
            Sleep(static_cast<DWORD>(15 - elapsedMs));
        }
    }
    lastFramePresent_ = std::chrono::steady_clock::now();
}

void EditorWindow::SyncDraftColorFromSession()
{
    const ColorRgba& color = Session().Document().color;
    draftColor_[0] = color.r;
    draftColor_[1] = color.g;
    draftColor_[2] = color.b;
    draftColor_[3] = color.a;
    syncedGeneration_ = Session().DocumentGeneration();
}

void EditorWindow::SyncDraftLayerFromSession()
{
    const EditorSelection& sel = Session().Selection();
    if (sel.kind != SelectionKind::Layer)
    {
        draftLayerId_ = kNoLayer;
        return;
    }
    const ImageLayer* layer = Session().FindLayer(sel.layerId);
    if (layer == nullptr)
    {
        draftLayerId_ = kNoLayer;
        return;
    }
    draftLayerId_ = layer->id;
    draftLayerPos_ = layer->position;
    draftLayerScale_ = layer->scale;
    draftLayerRotation_ = layer->rotationRadians;
    draftLayerOpacity_ = layer->opacity;
}

MeshWarpGrid EditorWindow::ResolveViewportLayerWarp(const ImageLayer& layer,
                                                    bool isAnimateMode,
                                                    std::optional<std::size_t> activeClipOpt) const
{
    if (editingMeshWarp_ && editingMeshWarpLayerId_ == layer.id && draftMeshWarp_.has_value())
    {
        return *draftMeshWarp_;
    }
    if (isAnimateMode)
    {
        return EvaluateLayerMeshWarpAtTime(
            Session().Document(),
            layer,
            activeClipOpt,
            currentTimeSeconds_,
            loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp);
    }
    return layer.meshWarp;
}

void EditorWindow::SyncDraftBoneFromSession()
{
    lastSyncedMode_ = Session().Mode();
    const EditorSelection& sel = Session().Selection();
    if (sel.kind != SelectionKind::Bone)
    {
        draftBoneId_ = kNoBone;
        return;
    }
    const Bone* bone = Session().FindBone(sel.boneId);
    if (bone == nullptr)
    {
        draftBoneId_ = kNoBone;
        return;
    }
    draftBoneId_ = bone->id;
    draftBoneTransform_ = bone->bindTransform;
    if (Session().Mode() == EditorMode::Animate)
    {
        const auto& doc = Session().Document();
        const AnimationPlayback evalPlayback =
            (isPlaying_ && loopPlayback_) ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
        const auto evaluated = EvaluateDocumentPoseAtTime(
            doc,
            ActiveClipIndex(),
            currentTimeSeconds_,
            evalPlayback,
            true,
            /*applySway=*/false,
            /*applyPhysics=*/false);
        for (std::size_t i = 0; i < doc.bones.size() && i < evaluated.size(); ++i)
        {
            if (doc.bones[i].id == bone->id)
            {
                draftBoneTransform_ = evaluated[i];
                break;
            }
        }
    }
    draftBoneLength_ = bone->length;
    std::snprintf(draftBoneName_, sizeof(draftBoneName_), "%s", bone->name.c_str());
    lastSyncedMode_ = Session().Mode();
}

void EditorWindow::ReleaseLayerTextures()
{
    viewportMatte_.Release();
    for (auto& [id, cached] : layerTextures_)
    {
        if (cached.srv != nullptr)
        {
            cached.srv->Release();
        }
        if (cached.texture != nullptr)
        {
            cached.texture->Release();
        }
    }
    layerTextures_.clear();
    textureCacheGeneration_ = std::numeric_limits<std::uint64_t>::max();
}

bool EditorWindow::EnsureViewportMattePipeline()
{
    if (viewportMatte_.initialized)
    {
        return true;
    }
    if (viewportMatte_.initFailed || device_ == nullptr || context_ == nullptr)
    {
        return false;
    }

    static const char* kVsSrc = R"(
struct VsIn { float2 pos : POSITION; float2 uv : TEXCOORD0; };
struct VsOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VsOut main(VsIn input)
{
    VsOut o;
    o.pos = float4(input.pos, 0.0, 1.0);
    o.uv = input.uv;
    return o;
}
)";
    static const char* kPsSrc = R"(
cbuffer MatteCb : register(b0)
{
    float4 gTint;
    float4 gMatteParams; // x=mode(0..4), y=invW, z=invH, w=0
};
Texture2D gTex : register(t0);
Texture2D gMatteTex : register(t1);
SamplerState gSampler : register(s0);
float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    float4 col = gTex.Sample(gSampler, uv) * gTint;
    int mode = (int)(gMatteParams.x + 0.5);
    if (mode > 0)
    {
        float2 suv = pos.xy * gMatteParams.yz;
        float4 m = gMatteTex.Sample(gSampler, suv);
        float factor = 1.0;
        if (mode == 1)      factor = m.a;
        else if (mode == 2) factor = 1.0 - m.a;
        else if (mode == 3) factor = dot(m.rgb, float3(0.2126, 0.7152, 0.0722));
        else if (mode == 4) factor = 1.0 - dot(m.rgb, float3(0.2126, 0.7152, 0.0722));
        col.a *= saturate(factor);
    }
    return col;
}
)";

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    if (FAILED(D3DCompile(kVsSrc, std::strlen(kVsSrc), nullptr, nullptr, nullptr, "main", "vs_4_0", 0, 0, &vsBlob, nullptr)) ||
        FAILED(D3DCompile(kPsSrc, std::strlen(kPsSrc), nullptr, nullptr, nullptr, "main", "ps_4_0", 0, 0, &psBlob, nullptr)))
    {
        if (vsBlob) vsBlob->Release();
        if (psBlob) psBlob->Release();
        viewportMatte_.initFailed = true;
        return false;
    }

    bool ok = SUCCEEDED(device_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &viewportMatte_.vs)) &&
              SUCCEEDED(device_->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &viewportMatte_.ps));
    if (ok)
    {
        const D3D11_INPUT_ELEMENT_DESC elems[2] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        ok = SUCCEEDED(device_->CreateInputLayout(elems, 2, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &viewportMatte_.layout));
    }
    vsBlob->Release();
    psBlob->Release();

    if (ok)
    {
        D3D11_BUFFER_DESC cbDesc = {};
        cbDesc.ByteWidth = sizeof(ViewportMatteCb);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ok = SUCCEEDED(device_->CreateBuffer(&cbDesc, nullptr, &viewportMatte_.cb));
    }
    if (ok)
    {
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ok = SUCCEEDED(device_->CreateBlendState(&bd, &viewportMatte_.alphaBlend));
    }
    if (ok)
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(device_->CreateSamplerState(&sd, &viewportMatte_.sampler));
    }
    if (ok)
    {
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.ScissorEnable = FALSE;
        ok = SUCCEEDED(device_->CreateRasterizerState(&rd, &viewportMatte_.rasterizer));
    }

    if (!ok)
    {
        viewportMatte_.Release();
        viewportMatte_.initFailed = true;
        return false;
    }
    viewportMatte_.initialized = true;
    return true;
}

bool EditorWindow::EnsureViewportMatteRt(ViewportMatteRt& rt, int w, int h)
{
    if (w <= 0 || h <= 0 || device_ == nullptr)
    {
        return false;
    }
    if (rt.tex != nullptr && rt.rtv != nullptr && rt.srv != nullptr && rt.width == w && rt.height == h)
    {
        return true;
    }
    rt.Release();
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &rt.tex)) || rt.tex == nullptr)
    {
        return false;
    }
    if (FAILED(device_->CreateRenderTargetView(rt.tex, nullptr, &rt.rtv)) || rt.rtv == nullptr ||
        FAILED(device_->CreateShaderResourceView(rt.tex, nullptr, &rt.srv)) || rt.srv == nullptr)
    {
        rt.Release();
        return false;
    }
    rt.width = w;
    rt.height = h;
    return true;
}

ID3D11ShaderResourceView* EditorWindow::RenderViewportMaskedLayer(
    const ImageLayer& targetLayer,
    const std::vector<ViewportMatteVert>& targetVerts,
    float targetOpacity,
    const ImageLayer& matteLayer,
    const std::vector<ViewportMatteVert>& matteVerts,
    float matteOpacity,
    std::size_t poolSlot)
{
    if (targetVerts.empty() || matteVerts.empty() || !EnsureViewportMattePipeline())
    {
        return nullptr;
    }
    const auto targetTexIt = layerTextures_.find(targetLayer.id);
    const auto matteTexIt = layerTextures_.find(matteLayer.id);
    if (targetTexIt == layerTextures_.end() || targetTexIt->second.srv == nullptr ||
        matteTexIt == layerTextures_.end() || matteTexIt->second.srv == nullptr)
    {
        return nullptr;
    }
    const int rtW = std::max(1, static_cast<int>(canvasWidth_));
    const int rtH = std::max(1, static_cast<int>(canvasHeight_));
    if (!EnsureViewportMatteRt(viewportMatte_.matteRt, rtW, rtH))
    {
        return nullptr;
    }
    if (viewportMatte_.maskedPool.size() <= poolSlot)
    {
        viewportMatte_.maskedPool.resize(poolSlot + 1);
    }
    ViewportMatteRt& outRt = viewportMatte_.maskedPool[poolSlot];
    if (!EnsureViewportMatteRt(outRt, rtW, rtH))
    {
        return nullptr;
    }

    auto uploadVerts = [&](const std::vector<ViewportMatteVert>& verts) -> bool {
        if (viewportMatte_.vbCap < verts.size())
        {
            if (viewportMatte_.vb != nullptr)
            {
                viewportMatte_.vb->Release();
                viewportMatte_.vb = nullptr;
            }
            viewportMatte_.vbCap = std::max<std::size_t>(verts.size(), 256);
            D3D11_BUFFER_DESC vbd = {};
            vbd.ByteWidth = static_cast<UINT>(viewportMatte_.vbCap * sizeof(ViewportMatteVert));
            vbd.Usage = D3D11_USAGE_DYNAMIC;
            vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(device_->CreateBuffer(&vbd, nullptr, &viewportMatte_.vb)))
            {
                viewportMatte_.vbCap = 0;
                return false;
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(context_->Map(viewportMatte_.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            return false;
        }
        std::memcpy(mapped.pData, verts.data(), verts.size() * sizeof(ViewportMatteVert));
        context_->Unmap(viewportMatte_.vb, 0);
        return true;
    };

    const float clearZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float invW = 1.0f / static_cast<float>(rtW);
    const float invH = 1.0f / static_cast<float>(rtH);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(rtW), static_cast<float>(rtH), 0.0f, 1.0f};
    const UINT stride = sizeof(ViewportMatteVert);
    const UINT offset = 0;
    ID3D11ShaderResourceView* nullSrv = nullptr;

    context_->RSSetViewports(1, &vp);
    context_->RSSetState(viewportMatte_.rasterizer);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->IASetInputLayout(viewportMatte_.layout);
    context_->VSSetShader(viewportMatte_.vs, nullptr, 0);
    context_->PSSetShader(viewportMatte_.ps, nullptr, 0);
    context_->PSSetSamplers(0, 1, &viewportMatte_.sampler);
    context_->PSSetConstantBuffers(0, 1, &viewportMatte_.cb);

    // Pass 1: render matte source layer into matteRt (with alpha blend so overlapping mesh tris accumulate).
    context_->PSSetShaderResources(1, 1, &nullSrv);
    context_->OMSetRenderTargets(1, &viewportMatte_.matteRt.rtv, nullptr);
    context_->ClearRenderTargetView(viewportMatte_.matteRt.rtv, clearZero);
    const float blendFactor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    context_->OMSetBlendState(viewportMatte_.alphaBlend, blendFactor, 0xFFFFFFFFu);
    if (uploadVerts(matteVerts))
    {
        D3D11_MAPPED_SUBRESOURCE cbMapped = {};
        if (SUCCEEDED(context_->Map(viewportMatte_.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
        {
            auto* cb = static_cast<ViewportMatteCb*>(cbMapped.pData);
            cb->tint[0] = cb->tint[1] = cb->tint[2] = 1.0f;
            cb->tint[3] = std::clamp(matteOpacity, 0.0f, 1.0f);
            cb->matteParams[0] = 0.0f;
            cb->matteParams[1] = invW;
            cb->matteParams[2] = invH;
            cb->matteParams[3] = 0.0f;
            context_->Unmap(viewportMatte_.cb, 0);
        }
        context_->IASetVertexBuffers(0, 1, &viewportMatte_.vb, &stride, &offset);
        context_->PSSetShaderResources(0, 1, &matteTexIt->second.srv);
        context_->Draw(static_cast<UINT>(matteVerts.size()), 0);
    }

    // Pass 2: render target layer into outRt with matte applied (straight alpha write for crisp ImGui display).
    context_->OMSetRenderTargets(1, &outRt.rtv, nullptr);
    context_->ClearRenderTargetView(outRt.rtv, clearZero);
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    if (uploadVerts(targetVerts))
    {
        D3D11_MAPPED_SUBRESOURCE cbMapped = {};
        if (SUCCEEDED(context_->Map(viewportMatte_.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMapped)))
        {
            auto* cb = static_cast<ViewportMatteCb*>(cbMapped.pData);
            cb->tint[0] = cb->tint[1] = cb->tint[2] = 1.0f;
            cb->tint[3] = std::clamp(targetOpacity, 0.0f, 1.0f);
            cb->matteParams[0] = static_cast<float>(static_cast<int>(targetLayer.matteMode));
            cb->matteParams[1] = invW;
            cb->matteParams[2] = invH;
            cb->matteParams[3] = 0.0f;
            context_->Unmap(viewportMatte_.cb, 0);
        }
        context_->IASetVertexBuffers(0, 1, &viewportMatte_.vb, &stride, &offset);
        context_->PSSetShaderResources(0, 1, &targetTexIt->second.srv);
        context_->PSSetShaderResources(1, 1, &viewportMatte_.matteRt.srv);
        context_->Draw(static_cast<UINT>(targetVerts.size()), 0);
    }

    ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
    context_->PSSetShaderResources(0, 2, nullSrvs);
    context_->OMSetRenderTargets(1, &renderTargetView_, nullptr);
    return outRt.srv;
}

void EditorWindow::SyncLayerTextures()
{
    if (device_ == nullptr)
    {
        return;
    }

    const std::uint64_t gen = Session().DocumentGeneration();
    if (textureCacheGeneration_ == gen)
    {
        return;
    }

    const auto& layers = Session().Document().layers;
    std::unordered_set<LayerId> activeIds;
    activeIds.reserve(layers.size());
    for (const ImageLayer& layer : layers)
    {
        activeIds.insert(layer.id);
    }

    // 释放已被删除或撤销掉的图层纹理。
    for (auto it = layerTextures_.begin(); it != layerTextures_.end();)
    {
        if (activeIds.find(it->first) == activeIds.end())
        {
            if (it->second.srv != nullptr)
            {
                it->second.srv->Release();
            }
            if (it->second.texture != nullptr)
            {
                it->second.texture->Release();
            }
            it = layerTextures_.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // 为新增或像素已变更的图层创建 D3D11 纹理。
    auto computePixelsHash = [](const std::vector<std::uint8_t>& pixels) -> std::uint64_t {
        std::uint64_t h = 14695981039346656037ull ^ static_cast<std::uint64_t>(pixels.size());
        const std::size_t step = std::max<std::size_t>(1, pixels.size() / 4096);
        for (std::size_t i = 0; i < pixels.size(); i += step)
        {
            h ^= pixels[i];
            h *= 1099511628211ull;
        }
        if (!pixels.empty())
        {
            h ^= pixels.back();
            h *= 1099511628211ull;
        }
        return h;
    };

    for (const ImageLayer& layer : layers)
    {
        if (layer.width == 0 || layer.height == 0 ||
            layer.rgbaPixels.size() < static_cast<std::size_t>(layer.width) * static_cast<std::size_t>(layer.height) * 4)
        {
            continue;
        }

        auto existing = layerTextures_.find(layer.id);
        if (existing != layerTextures_.end() && existing->second.width == layer.width &&
            existing->second.height == layer.height)
        {
            if (existing->second.pixelsPtr == layer.rgbaPixels.data())
            {
                continue;
            }
            const std::uint64_t newHash = computePixelsHash(layer.rgbaPixels);
            if (existing->second.pixelsHash == newHash)
            {
                // 仅显隐/位置/不透明度改变导致快照深拷贝，像素未变，复用已有 GPU 纹理。
                existing->second.pixelsPtr = layer.rgbaPixels.data();
                continue;
            }
        }

        if (existing != layerTextures_.end())
        {
            if (existing->second.srv != nullptr)
            {
                existing->second.srv->Release();
            }
            if (existing->second.texture != nullptr)
            {
                existing->second.texture->Release();
            }
            layerTextures_.erase(existing);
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
        if (FAILED(device_->CreateTexture2D(&desc, &initData, &tex)) || tex == nullptr)
        {
            continue;
        }

        ID3D11ShaderResourceView* srv = nullptr;
        if (FAILED(device_->CreateShaderResourceView(tex, nullptr, &srv)) || srv == nullptr)
        {
            tex->Release();
            continue;
        }

        const std::uint64_t pixelsHash = computePixelsHash(layer.rgbaPixels);
        layerTextures_.emplace(
            layer.id,
            CachedLayerTexture{tex, srv, layer.width, layer.height, layer.rgbaPixels.data(), pixelsHash});
    }

    textureCacheGeneration_ = gen;
}

void EditorWindow::ImportPngViaDialog()
{
    wchar_t filePath[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter =
        L"图像文件 (*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.tif;*.tiff\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = static_cast<DWORD>(std::size(filePath));
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = L"导入 PNG 图像";

    // 打开系统文件对话框期间暂停看门狗，避免浏览文件时误报卡住。
    g_lastPumpTick.store(0);
    const BOOL picked = GetOpenFileNameW(&ofn);
    g_lastPumpTick.store(GetTickCount64());
    ForceForegroundWindow(hwnd_);

    if (!picked)
    {
        return;
    }

    ImageImportResult imported = LoadPngFile(std::filesystem::path(filePath));
    if (!imported.layer.has_value())
    {
        statusNotice_ = imported.errorMessage.empty() ? "导入 PNG 失败。" : imported.errorMessage;
        statusIsError_ = true;
        OpenDiagnosticReportDialog("PngImport", "导入 PNG 失败", statusNotice_.c_str(), false);
        return;
    }
    crash::RecordBreadcrumb("ImportPng", "Imported PNG layer");

    ImageLayer layer = std::move(*imported.layer);
    if (static_cast<int>(layer.width) == canvasWidth_ && static_cast<int>(layer.height) == canvasHeight_)
    {
        layer.position = Vec2{0.0f, 0.0f};
    }
    else
    {
        layer.position = Vec2{
            (static_cast<float>(canvasWidth_) - static_cast<float>(layer.width)) * 0.5f,
            (static_cast<float>(canvasHeight_) - static_cast<float>(layer.height)) * 0.5f,
        };
    }

    const int importedW = static_cast<int>(layer.width);
    const int importedH = static_cast<int>(layer.height);
    if (Session().AddImageLayer(std::move(layer)) == CommandResult::Applied)
    {
        statusNotice_ = "已导入 PNG 图层";
        statusIsError_ = false;
        SyncDraftLayerFromSession();
        if (importedW > canvasWidth_ || importedH > canvasHeight_)
        {
            oversizedImportedLayerIds_.clear();
            if (Session().Selection().kind == SelectionKind::Layer && Session().Selection().layerId != kNoLayer)
            {
                oversizedImportedLayerIds_.push_back(Session().Selection().layerId);
            }
            if (!oversizedImportedLayerIds_.empty())
            {
                oversizedIsSpine_ = false;
                oversizedImportW_ = importedW;
                oversizedImportH_ = importedH;
                openFitOversizedModal_ = true;
            }
        }
    }
    else
    {
        statusNotice_ = "添加 PNG 图层失败。";
        statusIsError_ = true;
    }
}

void EditorWindow::ApplyPsdFromFile(const std::filesystem::path& filePath, bool updateExistingByName)
{
    PsdImportResult imported = LoadPsdFile(filePath);
    if (!imported.Ok())
    {
        statusNotice_ = imported.errorMessage.empty() ? "导入 PSD 失败。" : imported.errorMessage;
        statusIsError_ = true;
        OpenDiagnosticReportDialog("PsdImport", "导入 PSD 失败", statusNotice_.c_str(), false);
        return;
    }
    crash::RecordBreadcrumb("ImportPsd", updateExistingByName ? "Reimport PSD" : "Import PSD");

    // 若 PSD 尺寸与当前画布尺寸不同，整体居中摆放并保持各图层之间的原始相对位置。
    const float offsetX = (static_cast<int>(imported.canvasWidth) == canvasWidth_)
                              ? 0.0f
                              : (static_cast<float>(canvasWidth_) - static_cast<float>(imported.canvasWidth)) * 0.5f;
    const float offsetY = (static_cast<int>(imported.canvasHeight) == canvasHeight_)
                              ? 0.0f
                              : (static_cast<float>(canvasHeight_) - static_cast<float>(imported.canvasHeight)) * 0.5f;
    if (offsetX != 0.0f || offsetY != 0.0f)
    {
        for (ImageLayer& layer : imported.layers)
        {
            layer.position.x += offsetX;
            layer.position.y += offsetY;
        }
    }

    std::unordered_set<LayerId> existingIdsBefore;
    for (const ImageLayer& existing : Session().Document().layers)
    {
        existingIdsBefore.insert(existing.id);
    }
    const int psdW = static_cast<int>(imported.canvasWidth);
    const int psdH = static_cast<int>(imported.canvasHeight);

    PsdApplySummary summary;
    if (Session().ImportPsdLayers(std::move(imported.layers), updateExistingByName, &summary) == CommandResult::Applied)
    {
        lastPsdPath_ = filePath;
        if (updateExistingByName)
        {
            statusNotice_ = "重新导入 PSD：更新 " + std::to_string(summary.updatedCount) + " 层，新增 " +
                            std::to_string(summary.addedCount) + " 层";
        }
        else
        {
            statusNotice_ = "已导入 PSD：" + std::to_string(summary.addedCount) + " 个图层";
            std::vector<LayerId> newlyAddedIds;
            for (const ImageLayer& l : Session().Document().layers)
            {
                if (existingIdsBefore.find(l.id) == existingIdsBefore.end())
                {
                    newlyAddedIds.push_back(l.id);
                }
            }
            if (!newlyAddedIds.empty() && (psdW > canvasWidth_ || psdH > canvasHeight_))
            {
                oversizedIsSpine_ = false;
                oversizedImportedLayerIds_ = std::move(newlyAddedIds);
                oversizedImportW_ = psdW;
                oversizedImportH_ = psdH;
                openFitOversizedModal_ = true;
            }
        }
        statusIsError_ = false;
        SyncDraftLayerFromSession();
    }
    else
    {
        statusNotice_ = "PSD 图层未发生变化。";
        statusIsError_ = false;
    }
}

void EditorWindow::ImportPsdViaDialog(bool updateExistingByName)
{
    wchar_t filePath[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Photoshop PSD (*.psd)\0*.psd\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = static_cast<DWORD>(std::size(filePath));
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = updateExistingByName ? L"选择 PSD 重新导入（更新图片）" : L"导入 PSD 文件";

    g_lastPumpTick.store(0);
    const BOOL picked = GetOpenFileNameW(&ofn);
    g_lastPumpTick.store(GetTickCount64());
    ForceForegroundWindow(hwnd_);

    if (!picked)
    {
        return;
    }

    ApplyPsdFromFile(std::filesystem::path(filePath), updateExistingByName);
}

void EditorWindow::ReimportLastPsd()
{
    if (!lastPsdPath_.empty() && std::filesystem::exists(lastPsdPath_))
    {
        ApplyPsdFromFile(lastPsdPath_, true);
    }
    else
    {
        ImportPsdViaDialog(true);
    }
}

void EditorWindow::FitViewportToCanvas()
{
    if (lastViewportSize_.x > 32.0f && lastViewportSize_.y > 32.0f)
    {
        camera_.FitCanvas(static_cast<float>(canvasWidth_),
                          static_cast<float>(canvasHeight_),
                          lastViewportSize_.x,
                          lastViewportSize_.y,
                          cameraFitPadding_);
        cameraFollowsCanvasFit_ = true;
    }
}

void EditorWindow::ResetViewportZoom100()
{
    camera_.ResetZoom100(static_cast<float>(canvasWidth_), static_cast<float>(canvasHeight_));
    cameraFollowsCanvasFit_ = false;
}

std::vector<BoneId> EditorWindow::GetBoundBonesForMesh(std::size_t meshIndex) const
{
    const auto& doc = Session().Document();
    if (meshIndex >= doc.meshes.size())
    {
        return {};
    }
    std::unordered_set<BoneId> validBones;
    for (const Bone& b : doc.bones)
    {
        if (b.id != kNoBone)
        {
            validBones.insert(b.id);
        }
    }

    std::unordered_set<BoneId> bound;
    for (BoneId id : CollectMeshBoundBones(doc.meshes[meshIndex]))
    {
        if (validBones.find(id) != validBones.end())
        {
            bound.insert(id);
        }
    }
    auto it = meshBoundBonesUi_.find(meshIndex);
    if (it != meshBoundBonesUi_.end())
    {
        for (BoneId id : it->second)
        {
            if (validBones.find(id) != validBones.end())
            {
                bound.insert(id);
            }
        }
    }

    // 按文档骨骼顺序输出，视觉上更符合层级树习惯。
    std::vector<BoneId> result;
    result.reserve(bound.size());
    for (const Bone& b : doc.bones)
    {
        if (bound.find(b.id) != bound.end())
        {
            result.push_back(b.id);
        }
    }
    return result;
}

void EditorWindow::BindBoneToMeshUi(std::size_t meshIndex, BoneId boneId)
{
    if (boneId == kNoBone || meshIndex >= Session().Document().meshes.size())
    {
        return;
    }
    auto& list = meshBoundBonesUi_[meshIndex];
    if (std::find(list.begin(), list.end(), boneId) == list.end())
    {
        list.push_back(boneId);
    }
    activeWeightBoneId_ = boneId;
}

void EditorWindow::ToggleBindBoneToMeshUi(std::size_t meshIndex,
                                          BoneId boneId,
                                          bool includeDescendants,
                                          bool forceAddOnly)
{
    if (boneId == kNoBone || meshIndex >= Session().Document().meshes.size())
    {
        return;
    }
    std::vector<BoneId> targets;
    targets.push_back(boneId);
    if (includeDescendants)
    {
        for (const Bone& b : Session().Document().bones)
        {
            if (b.id != boneId && Session().IsBoneDescendant(b.id, boneId))
            {
                targets.push_back(b.id);
            }
        }
    }

    const auto existingBound = GetBoundBonesForMesh(meshIndex);
    const bool allBound = std::ranges::all_of(targets, [&](BoneId id) {
        return std::find(existingBound.begin(), existingBound.end(), id) != existingBound.end();
    });

    if (!forceAddOnly && allBound)
    {
        auto& uiList = meshBoundBonesUi_[meshIndex];
        for (BoneId id : targets)
        {
            uiList.erase(std::remove(uiList.begin(), uiList.end(), id), uiList.end());
            if (activeWeightBoneId_ == id)
            {
                activeWeightBoneId_ = kNoBone;
            }
        }
        const auto weightBound = CollectMeshBoundBones(Session().Document().meshes[meshIndex]);
        for (BoneId id : targets)
        {
            if (std::find(weightBound.begin(), weightBound.end(), id) != weightBound.end())
            {
                Session().UnbindBoneFromMesh(meshIndex, id);
            }
        }
        if (activeWeightBoneId_ == kNoBone)
        {
            const auto remaining = GetBoundBonesForMesh(meshIndex);
            if (!remaining.empty())
            {
                activeWeightBoneId_ = remaining.front();
            }
        }
        statusNotice_ = "已取消绑定 " + std::to_string(targets.size()) + " 根骨骼（剩余已绑 " +
                        std::to_string(GetBoundBonesForMesh(meshIndex).size()) + " 根）";
        statusIsError_ = false;
    }
    else
    {
        for (BoneId id : targets)
        {
            BindBoneToMeshUi(meshIndex, id);
        }
        statusNotice_ = "已绑定 " + std::to_string(targets.size()) + " 根骨骼到当前网格（共已绑 " +
                        std::to_string(GetBoundBonesForMesh(meshIndex).size()) + " 根）";
        statusIsError_ = false;
    }
}

bool EditorWindow::AutoWeightBoundBonesForMesh(std::size_t meshIndex)
{
    if (meshIndex >= Session().Document().meshes.size())
    {
        return false;
    }
    const auto bound = GetBoundBonesForMesh(meshIndex);
    if (bound.empty())
    {
        statusNotice_ = "请先绑定至少一根骨骼。";
        statusIsError_ = true;
        return false;
    }
    const CommandResult res = Session().AutoWeightMesh(meshIndex, bound, autoWeightParams_);
    if (res == CommandResult::Applied || res == CommandResult::NoChange)
    {
        activeWeightBoneId_ = bound.front();
        showMeshes_ = true;
        statusNotice_ = "已为 " + std::to_string(bound.size()) +
                        " 根绑定骨骼自动分配权重（切至 Animate 模式移动骨骼即可变形）";
        statusIsError_ = false;
        return true;
    }
    statusNotice_ = "自动分配权重失败，请检查是否在 Setup 模式下且网格包含有效顶点。";
    statusIsError_ = true;
    return false;
}

void EditorWindow::FinishBoneBindPickMode()
{
    const bool wasPicking = weightBindPickMode_;
    weightBindPickMode_ = false;
    if (!wasPicking || Session().Mode() != EditorMode::Setup ||
        Session().Selection().kind != SelectionKind::Mesh ||
        Session().Selection().index >= Session().Document().meshes.size())
    {
        return;
    }
    const std::size_t meshIdx = Session().Selection().index;
    if (CollectMeshBoundBones(Session().Document().meshes[meshIdx]).empty() &&
        !GetBoundBonesForMesh(meshIdx).empty())
    {
        AutoWeightBoundBonesForMesh(meshIdx);
    }
}

void EditorWindow::EnterWeightEditMode(std::size_t meshIndex)
{
    if (meshIndex >= Session().Document().meshes.size())
    {
        return;
    }
    Session().SelectMesh(meshIndex);
    editingMeshVertices_ = false;
    draggingMeshVertex_ = false;
    editingPins_ = false;
    paintingPinBrush_ = false;
    editingWeights_ = true;
    weightBindPickMode_ = false;
    showMeshes_ = true;

    const auto bound = GetBoundBonesForMesh(meshIndex);
    if (!bound.empty())
    {
        if (std::find(bound.begin(), bound.end(), activeWeightBoneId_) == bound.end())
        {
            activeWeightBoneId_ = bound.front();
        }
    }
    else if (!Session().Document().bones.empty())
    {
        activeWeightBoneId_ = Session().Document().bones.front().id;
    }
    else
    {
        activeWeightBoneId_ = kNoBone;
    }
}

std::optional<std::size_t> EditorWindow::ActiveClipIndex() const noexcept
{
    const auto& clips = Session().Document().animations;
    if (clips.empty())
    {
        return std::nullopt;
    }
    return std::min(activeClipIndex_, clips.size() - 1);
}

std::size_t EditorWindow::EnsureActiveClip()
{
    if (Session().Document().animations.empty())
    {
        std::size_t created = 0;
        const double defaultDur = (lockHostTiming_ && hostDurationSeconds_ > 0.0) ? hostDurationSeconds_ : 2.0;
        Session().CreateAnimationClip("anim_1", defaultDur, &created);
        activeClipIndex_ = created;
        return activeClipIndex_;
    }
    if (activeClipIndex_ >= Session().Document().animations.size())
    {
        activeClipIndex_ = Session().Document().animations.size() - 1;
    }
    return activeClipIndex_;
}

double EditorWindow::SnapTimeToFrame(double timeSeconds) const noexcept
{
    const double fps = std::max(1.0, static_cast<double>(timelineFps_));
    const double frame = std::round(std::max(0.0, timeSeconds) * fps);
    return frame / fps;
}

void EditorWindow::SwitchMode(EditorMode mode)
{
    if (mode == EditorMode::Animate)
    {
        FinishBoneBindPickMode();
    }
    Session().SetMode(mode);
    if (mode == EditorMode::Animate)
    {
        editingMeshVertices_ = false;
        editingWeights_ = false;
        editingPins_ = false;
        paintingPinBrush_ = false;
        weightBindPickMode_ = false;
        creatingBoneDrag_ = false;
        draggingLayerHandle_ = -1;
        if (Session().Tool() == ViewportTool::CreateBone)
        {
            Session().SetTool(ViewportTool::Rotate);
        }
    }
    else
    {
        isPlaying_ = false;
    }
    SyncDraftBoneFromSession();
}

void EditorWindow::KeyBoneTransformAtCurrentTime(
    BoneId boneId, const Transform2D& transform, bool keyT, bool keyR, bool keyS)
{
    if (boneId == kNoBone)
    {
        return;
    }
    const std::size_t clipIdx = EnsureActiveClip();
    double t = SnapTimeToFrame(currentTimeSeconds_);
    if (lockHostTiming_ && hostDurationSeconds_ > 0.0)
    {
        t = std::clamp(t, 0.0, hostDurationSeconds_);
    }
    currentTimeSeconds_ = t;
    poseOverrideTimeSeconds_ = -1.0;
    if (Session().SetBoneTransformKeyframes(
            clipIdx, boneId, t, transform, keyT, keyR, keyS, AnimationInterpolation::CubicBezier) ==
        CommandResult::Applied)
    {
        statusNotice_ = "已在第 " + std::to_string(static_cast<int>(std::round(t * timelineFps_))) + " 帧记录关键帧";
        statusIsError_ = false;
    }
}

void EditorWindow::TogglePlayback()
{
    if (!isPlaying_)
    {
        if (Session().Mode() != EditorMode::Animate)
        {
            SwitchMode(EditorMode::Animate);
        }
        EnsureActiveClip();
        lastPlayTick_ = std::chrono::steady_clock::now();
    }
    isPlaying_ = !isPlaying_;
}

void EditorWindow::SelectBoneWithModifiers(BoneId boneId, bool shiftHeld, bool altHeld)
{
    if (boneId == kNoBone)
    {
        return;
    }
    if (!shiftHeld)
    {
        selectedPinRefs_.clear();
        selectedLayerIds_.clear();
    }
    if (shiftHeld && selectedBoneIds_.empty() && Session().Selection().kind == SelectionKind::Bone &&
        Session().Selection().boneId != kNoBone)
    {
        selectedBoneIds_.insert(Session().Selection().boneId);
    }

    std::vector<BoneId> targets;
    targets.push_back(boneId);
    if (altHeld)
    {
        for (const Bone& b : Session().Document().bones)
        {
            if (b.id != boneId && Session().IsBoneDescendant(b.id, boneId))
            {
                targets.push_back(b.id);
            }
        }
    }

    if (shiftHeld && SelectedBindingLayer() != kNoLayer)
    {
        const bool allSelected = std::ranges::all_of(
            targets, [&](BoneId id) { return selectedBoneIds_.find(id) != selectedBoneIds_.end(); });
        if (allSelected)
        {
            for (BoneId id : targets)
            {
                selectedBoneIds_.erase(id);
            }
        }
        else
        {
            selectedBoneIds_.insert(targets.begin(), targets.end());
        }
        return;
    }

    if (!shiftHeld)
    {
        selectedBoneIds_.clear();
        for (BoneId id : targets)
        {
            selectedBoneIds_.insert(id);
        }
        Session().SelectBone(boneId);
        SyncDraftBoneFromSession();
    }
    else
    {
        const bool allSelected = std::ranges::all_of(
            targets, [&](BoneId id) { return selectedBoneIds_.find(id) != selectedBoneIds_.end(); });
        if (allSelected)
        {
            for (BoneId id : targets)
            {
                selectedBoneIds_.erase(id);
            }
            if (!selectedBoneIds_.empty())
            {
                if (Session().Selection().kind != SelectionKind::Bone ||
                    !selectedBoneIds_.contains(Session().Selection().boneId))
                {
                    Session().SelectBone(*selectedBoneIds_.begin());
                    SyncDraftBoneFromSession();
                }
            }
            else if (Session().Selection().kind == SelectionKind::Bone)
            {
                Session().SelectDocument();
            }
        }
        else
        {
            for (BoneId id : targets)
            {
                selectedBoneIds_.insert(id);
            }
            Session().SelectBone(boneId);
            SyncDraftBoneFromSession();
        }
    }
}

std::vector<BoneId> EditorWindow::SelectedBones() const
{
    const auto& selection = Session().Selection();
    if (selection.kind != SelectionKind::Bone)
    {
        return {};
    }
    if (!selectedBoneIds_.contains(selection.boneId))
    {
        return {selection.boneId};
    }
    std::vector<BoneId> selected;
    selected.reserve(selectedBoneIds_.size());
    for (const auto& bone : Session().Document().bones)
    {
        if (selectedBoneIds_.contains(bone.id))
        {
            selected.push_back(bone.id);
        }
    }
    return selected;
}

void EditorWindow::PrepareBindingSelection(bool keepBones)
{
    if (!keepBones)
    {
        selectedBoneIds_.clear();
    }
    else if (Session().Selection().kind == SelectionKind::Bone)
    {
        selectedBoneIds_.insert(Session().Selection().boneId);
    }
}

LayerId EditorWindow::SelectedBindingLayer() const
{
    if (Session().Mode() == EditorMode::Setup)
    {
        const auto& selection = Session().Selection();
        if (selection.kind == SelectionKind::Layer)
        {
            return selection.layerId;
        }
        const auto& meshes = Session().Document().meshes;
        if (selection.kind == SelectionKind::Mesh && selection.index < meshes.size())
        {
            return meshes[selection.index].layerId;
        }
    }
    return kNoLayer;
}

void EditorWindow::DrawAutoBindButton(LayerId layerId, bool compact)
{
    std::vector<BoneId> boneIds;
    for (const Bone& bone : Session().Document().bones)
    {
        if (selectedBoneIds_.contains(bone.id))
        {
            boneIds.push_back(bone.id);
        }
    }
    const auto layerMesh = Session().FindMeshIndexForLayer(layerId);
    bool useMeshBoundBones = false;
    if (boneIds.empty() && layerMesh.has_value())
    {
        boneIds = GetBoundBonesForMesh(*layerMesh);
        useMeshBoundBones = !boneIds.empty();
    }
    const bool layerOrMeshMatch =
        layerId != kNoLayer &&
        (layerId == SelectedBindingLayer() ||
         (useMeshBoundBones && Session().Selection().kind == SelectionKind::Mesh &&
          Session().Selection().index == *layerMesh));
    const bool canBind = layerOrMeshMatch && !boneIds.empty();
    ImGui::BeginDisabled(!canBind);
    const char* label = "绑定并自动分配权重";
    const bool clicked = compact ? ImGui::SmallButton(label) : ImGui::Button(label);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::SetTooltip("按当前已绑定的骨骼（或 Shift 选中的骨骼）自动计算蒙皮权重。");
    }
    bool subdivide = false;
    if (!compact && layerMesh && Session().Document().meshes[*layerMesh].vertices.size() == 4)
    {
        ImGui::BeginDisabled(!canBind);
        subdivide = ImGui::Button("细分并重新绑定");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("用细分矩形网格替换当前四点网格，并按所选骨骼重新分配权重。");
        }
    }
    if (clicked || subdivide)
    {
        const BoneId firstBoneId = boneIds.front();
        if (Session().AutoWeightLayer(layerId, std::move(boneIds), autoWeightParams_, subdivide) ==
            CommandResult::Applied)
        {
            if (const auto meshIndex = Session().FindMeshIndexForLayer(layerId))
            {
                meshBoundBonesUi_.erase(*meshIndex);
            }
            showMeshes_ = true;
            activeWeightBoneId_ = firstBoneId;
            statusNotice_ = "已为所选图层绑定所选骨骼并分配权重";
            statusIsError_ = false;
        }
        else
        {
            statusNotice_ = "无法为所选图层和骨骼分配权重。";
            statusIsError_ = true;
        }
    }
}

std::size_t EditorWindow::CountSelectedKeyableTargets() const
{
    const EditorSelection sel = Session().Selection();
    const bool anyMulti = !selectedBoneIds_.empty() || !selectedPinRefs_.empty() || !selectedLayerIds_.empty();
    std::size_t count = 0;

    if (anyMulti)
    {
        for (BoneId bid : selectedBoneIds_)
        {
            if (Session().FindBone(bid) != nullptr)
            {
                ++count;
            }
        }
        for (const PinRef& pref : selectedPinRefs_)
        {
            const Pin* pin = Session().FindPin(pref.meshIndex, pref.pinId);
            if (pin != nullptr && pin->kind != PinKind::Starch)
            {
                ++count;
            }
        }
        for (LayerId lid : selectedLayerIds_)
        {
            if (Session().FindLayer(lid) != nullptr)
            {
                ++count;
            }
        }
        return count;
    }

    if (sel.kind == SelectionKind::Bone && Session().FindBone(sel.boneId) != nullptr)
    {
        return 1;
    }
    if (sel.kind == SelectionKind::Pin)
    {
        const Pin* pin = Session().FindPin(sel.index, sel.pinId);
        return (pin != nullptr && pin->kind != PinKind::Starch) ? 1 : 0;
    }
    if (sel.kind == SelectionKind::Layer && Session().FindLayer(sel.layerId) != nullptr)
    {
        return 1;
    }
    return 0;
}

void EditorWindow::TogglePinInSelection(std::size_t meshIndex, PinId pinId, bool multiMod)
{
    const PinRef ref{meshIndex, pinId};
    if (multiMod)
    {
        const EditorSelection sel = Session().Selection();
        if (selectedPinRefs_.empty() && sel.kind == SelectionKind::Pin && sel.pinId != kNoPin)
        {
            const PinRef prev{sel.index, sel.pinId};
            selectedPinRefs_.insert(prev);
            selectedPinOrder_.push_back(prev);
        }
        selectedBoneIds_.clear();
        selectedLayerIds_.clear();
        if (selectedPinRefs_.contains(ref))
        {
            selectedPinRefs_.erase(ref);
            std::erase(selectedPinOrder_, ref);
            if (!selectedPinOrder_.empty())
            {
                const PinRef& last = selectedPinOrder_.back();
                Session().SelectPin(last.meshIndex, last.pinId);
            }
        }
        else
        {
            selectedPinRefs_.insert(ref);
            if (std::ranges::find(selectedPinOrder_, ref) == selectedPinOrder_.end())
            {
                selectedPinOrder_.push_back(ref);
            }
            Session().SelectPin(meshIndex, pinId);
        }
        if (selectedPinOrder_.size() > 1)
        {
            statusNotice_ = "已选中 " + std::to_string(selectedPinOrder_.size()) +
                            " 个图钉（可按 K 批量打帧，或在右侧仅对选中图钉应用自动飘动）";
            statusIsError_ = false;
        }
        return;
    }

    selectedBoneIds_.clear();
    selectedLayerIds_.clear();
    selectedPinRefs_.clear();
    selectedPinOrder_.clear();
    selectedPinRefs_.insert(ref);
    selectedPinOrder_.push_back(ref);
    Session().SelectPin(meshIndex, pinId);
}

std::vector<PinId> EditorWindow::SelectedPinIdsForMesh(std::size_t meshIndex) const
{
    std::vector<PinId> out;
    auto pushUnique = [&](PinId pid) {
        if (pid == kNoPin)
        {
            return;
        }
        const Pin* p = Session().FindPin(meshIndex, pid);
        if (p == nullptr || !p->enabled || p->kind == PinKind::Starch)
        {
            return;
        }
        if (std::ranges::find(out, pid) == out.end())
        {
            out.push_back(pid);
        }
    };
    for (const PinRef& ref : selectedPinOrder_)
    {
        if (ref.meshIndex == meshIndex && selectedPinRefs_.contains(ref))
        {
            pushUnique(ref.pinId);
        }
    }
    for (const PinRef& ref : selectedPinRefs_)
    {
        if (ref.meshIndex == meshIndex)
        {
            pushUnique(ref.pinId);
        }
    }
    return out;
}

void EditorWindow::SelectTimelineRowWithModifiers(const TimelineRowItem& item, bool ctrlHeld, bool shiftHeld)
{
    activeListFocus_ = ActiveListFocus::Timeline;
    const EditorSelection sel = Session().Selection();

    // 若多选集合为空且用户按住 Ctrl/Shift，则先将当前主选中项纳入集合，便于延续 Windows 多选习惯。
    if ((ctrlHeld || shiftHeld) && selectedBoneIds_.empty() && selectedPinRefs_.empty() && selectedLayerIds_.empty())
    {
        if (sel.kind == SelectionKind::Bone && sel.boneId != kNoBone)
        {
            selectedBoneIds_.insert(sel.boneId);
            if (!timelineSelectionAnchor_.has_value())
            {
                timelineSelectionAnchor_ = TimelineRowItem{.kind = TimelineRowKind::Bone, .boneId = sel.boneId};
            }
        }
        else if (sel.kind == SelectionKind::Pin && sel.pinId != kNoPin)
        {
            selectedPinRefs_.insert(PinRef{sel.index, sel.pinId});
            if (!timelineSelectionAnchor_.has_value())
            {
                timelineSelectionAnchor_ =
                    TimelineRowItem{.kind = TimelineRowKind::Pin, .meshIndex = sel.index, .pinId = sel.pinId};
            }
        }
        else if (sel.kind == SelectionKind::Layer && sel.layerId != kNoLayer)
        {
            selectedLayerIds_.insert(sel.layerId);
            if (!timelineSelectionAnchor_.has_value())
            {
                timelineSelectionAnchor_ = TimelineRowItem{.kind = TimelineRowKind::Layer, .layerId = sel.layerId};
            }
        }
    }

    auto clearAllSets = [&]() {
        selectedBoneIds_.clear();
        selectedPinRefs_.clear();
        selectedPinOrder_.clear();
        selectedLayerIds_.clear();
    };
    auto addItem = [&](const TimelineRowItem& it) {
        if (it.kind == TimelineRowKind::Bone)
        {
            selectedBoneIds_.insert(it.boneId);
        }
        else if (it.kind == TimelineRowKind::Pin)
        {
            const PinRef ref{it.meshIndex, it.pinId};
            if (selectedPinRefs_.insert(ref).second)
            {
                selectedPinOrder_.push_back(ref);
            }
        }
        else if (it.kind == TimelineRowKind::Layer)
        {
            selectedLayerIds_.insert(it.layerId);
        }
    };
    auto removeItem = [&](const TimelineRowItem& it) {
        if (it.kind == TimelineRowKind::Bone)
        {
            selectedBoneIds_.erase(it.boneId);
        }
        else if (it.kind == TimelineRowKind::Pin)
        {
            const PinRef ref{it.meshIndex, it.pinId};
            selectedPinRefs_.erase(ref);
            std::erase(selectedPinOrder_, ref);
        }
        else if (it.kind == TimelineRowKind::Layer)
        {
            selectedLayerIds_.erase(it.layerId);
        }
    };
    auto containsItem = [&](const TimelineRowItem& it) -> bool {
        if (it.kind == TimelineRowKind::Bone)
        {
            return selectedBoneIds_.contains(it.boneId);
        }
        if (it.kind == TimelineRowKind::Pin)
        {
            return selectedPinRefs_.contains(PinRef{it.meshIndex, it.pinId});
        }
        return selectedLayerIds_.contains(it.layerId);
    };
    auto selectPrimary = [&](const TimelineRowItem& it) {
        if (it.kind == TimelineRowKind::Bone)
        {
            Session().SelectBone(it.boneId);
            SyncDraftBoneFromSession();
        }
        else if (it.kind == TimelineRowKind::Pin)
        {
            Session().SelectPin(it.meshIndex, it.pinId);
        }
        else if (it.kind == TimelineRowKind::Layer)
        {
            Session().SelectLayer(it.layerId);
            SyncDraftLayerFromSession();
        }
    };

    if (shiftHeld)
    {
        auto findIndex = [&](const TimelineRowItem& target) -> std::optional<std::size_t> {
            for (std::size_t i = 0; i < lastTimelineRowOrder_.size(); ++i)
            {
                if (lastTimelineRowOrder_[i] == target)
                {
                    return i;
                }
            }
            return std::nullopt;
        };
        const auto clickIdx = findIndex(item);
        const auto anchorIdx = timelineSelectionAnchor_.has_value() ? findIndex(*timelineSelectionAnchor_) : std::nullopt;
        if (!ctrlHeld)
        {
            clearAllSets();
        }
        if (clickIdx.has_value() && anchorIdx.has_value())
        {
            const std::size_t lo = std::min(*anchorIdx, *clickIdx);
            const std::size_t hi = std::max(*anchorIdx, *clickIdx);
            for (std::size_t i = lo; i <= hi; ++i)
            {
                addItem(lastTimelineRowOrder_[i]);
            }
        }
        else
        {
            addItem(item);
            timelineSelectionAnchor_ = item;
        }
        selectPrimary(item);
        return;
    }

    if (ctrlHeld)
    {
        if (containsItem(item))
        {
            removeItem(item);
            if (!selectedBoneIds_.empty())
            {
                Session().SelectBone(*selectedBoneIds_.begin());
                SyncDraftBoneFromSession();
            }
            else if (!selectedPinRefs_.empty())
            {
                const PinRef firstPin = *selectedPinRefs_.begin();
                Session().SelectPin(firstPin.meshIndex, firstPin.pinId);
            }
            else if (!selectedLayerIds_.empty())
            {
                Session().SelectLayer(*selectedLayerIds_.begin());
                SyncDraftLayerFromSession();
            }
        }
        else
        {
            addItem(item);
            selectPrimary(item);
        }
        timelineSelectionAnchor_ = item;
        return;
    }

    clearAllSets();
    addItem(item);
    timelineSelectionAnchor_ = item;
    selectPrimary(item);
}

void EditorWindow::SelectAllInActiveList()
{
    const bool preferTimeline =
        timelineFocused_ || activeListFocus_ == ActiveListFocus::Timeline ||
        (!hierarchyFocused_ && activeListFocus_ != ActiveListFocus::Layers && Session().Mode() == EditorMode::Animate &&
         !lastTimelineRowOrder_.empty());

    if (preferTimeline && !lastTimelineRowOrder_.empty())
    {
        selectedBoneIds_.clear();
        selectedPinRefs_.clear();
        selectedPinOrder_.clear();
        selectedLayerIds_.clear();
        for (const TimelineRowItem& it : lastTimelineRowOrder_)
        {
            if (it.kind == TimelineRowKind::Bone)
            {
                selectedBoneIds_.insert(it.boneId);
            }
            else if (it.kind == TimelineRowKind::Pin)
            {
                const PinRef ref{it.meshIndex, it.pinId};
                if (selectedPinRefs_.insert(ref).second)
                {
                    selectedPinOrder_.push_back(ref);
                }
            }
            else if (it.kind == TimelineRowKind::Layer)
            {
                selectedLayerIds_.insert(it.layerId);
            }
        }
        timelineSelectionAnchor_ = lastTimelineRowOrder_.front();
        const TimelineRowItem& first = lastTimelineRowOrder_.front();
        if (first.kind == TimelineRowKind::Bone)
        {
            Session().SelectBone(first.boneId);
            SyncDraftBoneFromSession();
        }
        else if (first.kind == TimelineRowKind::Pin)
        {
            Session().SelectPin(first.meshIndex, first.pinId);
        }
        else if (first.kind == TimelineRowKind::Layer)
        {
            Session().SelectLayer(first.layerId);
            SyncDraftLayerFromSession();
        }
        statusNotice_ = "已全选时间轴中的 " + std::to_string(lastTimelineRowOrder_.size()) + " 项（按 K 批量打关键帧）。";
        statusIsError_ = false;
        return;
    }

    if (!lastLayerPanelOrder_.empty())
    {
        selectedBoneIds_.clear();
        selectedPinRefs_.clear();
        selectedLayerIds_.clear();
        for (LayerId lid : lastLayerPanelOrder_)
        {
            selectedLayerIds_.insert(lid);
        }
        layerSelectionAnchor_ = lastLayerPanelOrder_.front();
        Session().SelectLayer(lastLayerPanelOrder_.front());
        SyncDraftLayerFromSession();
        activeListFocus_ = ActiveListFocus::Layers;
        statusNotice_ = "已全选 " + std::to_string(lastLayerPanelOrder_.size()) + " 个图层。";
        statusIsError_ = false;
    }
}

void EditorWindow::KeySelectedBoneAtCurrentTime()
{
    const EditorSelection sel = Session().Selection();
    const bool anyMulti = !selectedBoneIds_.empty() || !selectedPinRefs_.empty() || !selectedLayerIds_.empty();

    std::vector<BoneId> targetBones;
    std::vector<PinRef> targetPins;
    std::vector<LayerId> targetLayers;

    if (anyMulti)
    {
        for (const Bone& b : Session().Document().bones)
        {
            if (selectedBoneIds_.contains(b.id))
            {
                targetBones.push_back(b.id);
            }
        }
        for (const PinRef& pref : selectedPinRefs_)
        {
            const Pin* pin = Session().FindPin(pref.meshIndex, pref.pinId);
            if (pin != nullptr && pin->kind != PinKind::Starch)
            {
                targetPins.push_back(pref);
            }
        }
        for (const ImageLayer& layer : Session().Document().layers)
        {
            if (selectedLayerIds_.contains(layer.id))
            {
                targetLayers.push_back(layer.id);
            }
        }
    }
    else if (sel.kind == SelectionKind::Bone && Session().FindBone(sel.boneId) != nullptr)
    {
        targetBones.push_back(sel.boneId);
    }
    else if (sel.kind == SelectionKind::Pin)
    {
        const Pin* pin = Session().FindPin(sel.index, sel.pinId);
        if (pin == nullptr || pin->kind == PinKind::Starch)
        {
            statusNotice_ = "固定图钉无需打关键帧，请选中位置/旋转/缩放/旋缩图钉。";
            statusIsError_ = true;
            return;
        }
        targetPins.push_back(PinRef{sel.index, sel.pinId});
    }
    else if (sel.kind == SelectionKind::Layer && Session().FindLayer(sel.layerId) != nullptr)
    {
        targetLayers.push_back(sel.layerId);
    }

    const std::size_t totalTargets = targetBones.size() + targetPins.size() + targetLayers.size();
    if (totalTargets == 0)
    {
        statusNotice_ = "请先选中骨骼、图钉或图层再按 K 打关键帧。";
        statusIsError_ = true;
        return;
    }

    if (Session().Mode() != EditorMode::Animate)
    {
        SwitchMode(EditorMode::Animate);
    }

    // 单选单根骨骼时保留草稿变换，确保刚拖动但未自动K帧的姿态立即写入。
    if (targetBones.size() == 1 && targetPins.empty() && targetLayers.empty())
    {
        const BoneId boneId = targetBones.front();
        if (draftBoneId_ != boneId)
        {
            SyncDraftBoneFromSession();
        }
        KeyBoneTransformAtCurrentTime(boneId, draftBoneTransform_, true, true, true);
        return;
    }

    const std::size_t clipIdx = EnsureActiveClip();
    const double kt = SnapTimeToFrame(currentTimeSeconds_);
    const AnimationPlayback playback = loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
    const RigDocument& doc = Session().Document();

    struct PendingBoneKey
    {
        BoneId id = kNoBone;
        Transform2D tf;
    };
    std::vector<PendingBoneKey> boneKeys;
    if (!targetBones.empty())
    {
        const auto evaluated = EvaluateDocumentPoseAtTime(
            doc, clipIdx, kt, AnimationPlayback::Clamp, true, /*applySway=*/false, /*applyPhysics=*/false);
        for (BoneId bid : targetBones)
        {
            for (std::size_t i = 0; i < doc.bones.size() && i < evaluated.size(); ++i)
            {
                if (doc.bones[i].id == bid)
                {
                    boneKeys.push_back(PendingBoneKey{bid, evaluated[i]});
                    break;
                }
            }
        }
    }

    struct PendingPinKey
    {
        std::size_t meshIndex = 0;
        PinId pinId = kNoPin;
        Vec2 targetPosition;
        float rotationRadians = 0.0f;
        float scale = 1.0f;
    };
    std::vector<PendingPinKey> pinKeys;
    if (!targetPins.empty())
    {
        std::unordered_map<std::size_t, std::vector<Pin>> evalByMesh;
        for (const PinRef& pref : targetPins)
        {
            const Pin* basePin = Session().FindPin(pref.meshIndex, pref.pinId);
            if (basePin == nullptr || basePin->kind == PinKind::Starch)
            {
                continue;
            }
            auto it = evalByMesh.find(pref.meshIndex);
            if (it == evalByMesh.end())
            {
                it = evalByMesh
                         .emplace(pref.meshIndex,
                                  EvaluateMeshPinsAtTime(doc, pref.meshIndex, clipIdx, kt, playback, false, false))
                         .first;
            }
            auto pit = std::ranges::find(it->second, pref.pinId, &Pin::id);
            const Pin& src = (pit != it->second.end()) ? *pit : *basePin;
            pinKeys.push_back(PendingPinKey{pref.meshIndex, pref.pinId, src.targetPosition, src.rotationRadians, src.scale});
        }
    }

    struct PendingLayerKey
    {
        LayerId layerId = kNoLayer;
        EvaluatedLayerTransform tf;
    };
    std::vector<PendingLayerKey> layerKeys;
    for (LayerId lid : targetLayers)
    {
        if (const ImageLayer* layer = Session().FindLayer(lid))
        {
            const auto eval = EvaluateLayerTransformAtTime(doc, *layer, clipIdx, kt, playback);
            layerKeys.push_back(PendingLayerKey{lid, eval});
        }
    }

    const std::string batchLabel = totalTargets > 1 ? "批量打关键帧" : "打关键帧";
    Session().ExecuteBatch(batchLabel, [&](EditorSession& batch) -> CommandResult {
        CommandResult overall = CommandResult::NoChange;
        auto merge = [&](CommandResult r) {
            if (r == CommandResult::Applied)
            {
                overall = CommandResult::Applied;
            }
        };
        for (const auto& bk : boneKeys)
        {
            merge(batch.SetBoneTransformKeyframes(
                clipIdx, bk.id, kt, bk.tf, true, true, true, AnimationInterpolation::CubicBezier));
        }
        for (const auto& pk : pinKeys)
        {
            merge(batch.SetPinKeyframe(clipIdx, pk.meshIndex, pk.pinId, kt, pk.targetPosition, pk.rotationRadians, pk.scale));
        }
        for (const auto& lk : layerKeys)
        {
            merge(batch.SetLayerTransformKeyframes(
                clipIdx, lk.layerId, kt, lk.tf.position, lk.tf.rotationRadians, lk.tf.scale, true, true, true));
            if (const ImageLayer* l = batch.FindLayer(lk.layerId))
            {
                if (IsMeshWarpValid(l->meshWarp))
                {
                    const MeshWarpGrid curWarp = EvaluateLayerMeshWarpAtTime(
                        batch.Document(), *l, clipIdx, kt, playback);
                    merge(batch.SetLayerMeshWarpKeyframe(clipIdx, lk.layerId, kt, curWarp.points));
                }
            }
        }
        return overall;
    });

    if (totalTargets == 1)
    {
        if (!pinKeys.empty())
        {
            statusNotice_ = "已在当前帧为图钉打关键帧。";
        }
        else if (!layerKeys.empty())
        {
            statusNotice_ = "已在当前帧为图层打关键帧。";
        }
        else
        {
            statusNotice_ = "已在当前帧为骨骼打关键帧。";
        }
    }
    else
    {
        std::string msg = "已在当前帧批量打关键帧（";
        bool needSep = false;
        if (!boneKeys.empty())
        {
            msg += "骨骼 " + std::to_string(boneKeys.size());
            needSep = true;
        }
        if (!pinKeys.empty())
        {
            if (needSep) msg += "、";
            msg += "图钉 " + std::to_string(pinKeys.size());
            needSep = true;
        }
        if (!layerKeys.empty())
        {
            if (needSep) msg += "、";
            msg += "图层 " + std::to_string(layerKeys.size());
        }
        msg += "）。";
        statusNotice_ = std::move(msg);
    }
    statusIsError_ = false;
}

void EditorWindow::ClearTimelineKeySelection()
{
    selectedDopesheetKeys_.clear();
    selectedGraphKeys_.clear();
    graphHasSelection_ = false;
    draggingTimelineKey_ = false;
    dopesheetBoxSelecting_ = false;
    graphDragMode_ = 0;
    graphBoxSelecting_ = false;
}

void EditorWindow::StepHistory(bool redo)
{
    if (redo ? Session().Redo() : Session().Undo())
    {
        ClearTimelineKeySelection();
    }
}

void EditorWindow::DeleteSelectedKeyframes()
{
    const auto clip = ActiveClipIndex();
    if (!clip || clip != keySelectionClip_ ||
        (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
         (draggingTimelineKey_ || dopesheetBoxSelecting_ || graphDragMode_ != 0 || graphBoxSelecting_)))
    {
        return;
    }

    std::vector<BoneKeyframeTarget> keys;
    if (showGraphEditor_)
    {
        keys.reserve(selectedGraphKeys_.size());
        for (const auto& key : selectedGraphKeys_)
        {
            keys.push_back({key.boneId, key.time, key.channel});
        }
    }
    else
    {
        keys.reserve(selectedDopesheetKeys_.size());
        for (const auto& [bone, time] : selectedDopesheetKeys_)
        {
            keys.push_back({bone, time, std::nullopt});
        }
    }
    if (!keys.empty())
    {
        const auto result = Session().DeleteBoneKeyframes(*clip, std::move(keys));
        ClearTimelineKeySelection();
        if (result == CommandResult::Applied)
        {
            SyncDraftBoneFromSession();
            statusNotice_ = "已删除所选关键帧";
            statusIsError_ = false;
        }
    }
}

void EditorWindow::RefreshFrameCacheInspection()
{
    const auto clipOpt = ActiveClipIndex();
    const std::size_t clipIdx = clipOpt.value_or(0);
    const auto gen = Session().DocumentGeneration();
    const double effectiveFps = lockHostTiming_ ? hostTimelineFps_ : static_cast<double>(timelineFps_);
    if (cachedInspectGen_ == gen && cachedInspectClip_ == clipIdx &&
        cachedInspectW_ == canvasWidth_ && cachedInspectH_ == canvasHeight_ &&
        std::abs(cachedInspectFps_ - effectiveFps) <= 1e-4 &&
        cachedInspectLoop_ == loopPlayback_)
    {
        return;
    }

    RigDocument snapDoc = Session().Document();
    snapDoc.loopAnimation = loopPlayback_;
    snapDoc.activeAnimationIndex = static_cast<std::uint32_t>(clipIdx);
    EditorSession::BakePhysicsCaches(snapDoc, loopPlayback_);

    cachedFrameCacheSpec_ = render::BuildFrameCacheSpec(
        snapDoc, clipIdx, canvasWidth_, canvasHeight_, effectiveFps);
    cachedFrameCacheInfo_ = render::InspectFrameCache(cachedFrameCacheSpec_, lastPreRenderedHash_);
    if (cachedFrameCacheInfo_.status == render::FrameCacheStatus::Valid)
    {
        lastPreRenderedHash_ = cachedFrameCacheSpec_.docHash;
    }
    cachedInspectGen_ = gen;
    cachedInspectClip_ = clipIdx;
    cachedInspectW_ = canvasWidth_;
    cachedInspectH_ = canvasHeight_;
    cachedInspectFps_ = effectiveFps;
    cachedInspectLoop_ = loopPlayback_;
}

void EditorWindow::StartPreRenderClip(render::FrameCacheFormat format)
{
    if (preRenderRunning_.load(std::memory_order_acquire) || pngExportThread_.joinable())
    {
        return;
    }
    if (preRenderThread_.joinable())
    {
        preRenderThread_.join();
    }

    Session().SetBackgroundColor(ColorRgba{draftColor_[0], draftColor_[1], draftColor_[2], draftColor_[3]});
    Session().PreparePhysicsCachesForApply(loopPlayback_);

    const auto clipOpt = ActiveClipIndex();
    const std::size_t clipIdx = clipOpt.value_or(0);
    const double effectiveFps = lockHostTiming_ ? hostTimelineFps_ : static_cast<double>(timelineFps_);

    RigDocument docSnapshot = Session().Document();
    docSnapshot.loopAnimation = loopPlayback_;
    docSnapshot.activeAnimationIndex = static_cast<std::uint32_t>(clipIdx);
    EditorSession::BakePhysicsCaches(docSnapshot, loopPlayback_);

    const render::FrameCacheSpec spec = render::BuildFrameCacheSpec(
        docSnapshot, clipIdx, canvasWidth_, canvasHeight_, effectiveFps, format);

    preRenderCancel_.store(false, std::memory_order_release);
    preRenderFinished_.store(false, std::memory_order_release);
    preRenderDone_.store(0, std::memory_order_release);
    preRenderTotal_.store(1, std::memory_order_release);
    preRenderFinishedOk_ = false;
    preRenderError_.clear();
    preRenderTargetHash_ = spec.docHash;
    preRenderActiveFormat_ = format;
    preRenderRunning_.store(true, std::memory_order_release);
    openPreRenderModal_ = true;

    preRenderThread_ = std::thread([this, docSnapshot = std::move(docSnapshot), spec]() {
        std::string err;
        const bool ok = render::PreRenderClipToCache(
            docSnapshot,
            spec,
            [this](std::uint32_t done, std::uint32_t total) {
                preRenderDone_.store(done, std::memory_order_release);
                preRenderTotal_.store(total, std::memory_order_release);
            },
            &preRenderCancel_,
            &err);
        preRenderFinishedOk_ = ok;
        preRenderError_ = std::move(err);
        preRenderRunning_.store(false, std::memory_order_release);
        preRenderFinished_.store(true, std::memory_order_release);
    });
}

void EditorWindow::CancelAndJoinPreRender()
{
    preRenderCancel_.store(true, std::memory_order_release);
    if (preRenderThread_.joinable())
    {
        preRenderThread_.join();
    }
    preRenderRunning_.store(false, std::memory_order_release);
    preRenderFinished_.store(false, std::memory_order_release);
}

void EditorWindow::StartPngExport()
{
    if (preRenderRunning_.load(std::memory_order_acquire) || pngExportThread_.joinable())
    {
        return;
    }
    try
    {
        struct DialogApartment
        {
            HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            ~DialogApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
        } apartment;
        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        FILEOPENDIALOGOPTIONS options{};
        if (FAILED(apartment.result) ||
            FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
            FAILED(dialog->GetOptions(&options)) ||
            FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST)))
        {
            throw std::runtime_error("无法打开导出文件夹选择器。");
        }
        dialog->SetTitle(L"选择保存 PNG 序列的文件夹");
        const HRESULT shown = dialog->Show(hwnd_);
        if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            return;
        }
        Microsoft::WRL::ComPtr<IShellItem> selection;
        PWSTR path = nullptr;
        if (FAILED(shown) || FAILED(dialog->GetResult(&selection)) ||
            FAILED(selection->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        {
            throw std::runtime_error("无法读取所选导出文件夹。");
        }
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> picked(path, CoTaskMemFree);
        const render::PngSequenceRequest request{.parentFolder = picked.get(),
                                                  .width = canvasWidth_, .height = canvasHeight_,
                                                  .fps = lockHostTiming_ ? hostTimelineFps_ : timelineFps_,
                                                  .durationWithoutClip = hostDurationSeconds_};
        RigDocument snapshot = Session().Document();
        snapshot.activeAnimationIndex = static_cast<std::uint32_t>(ActiveClipIndex().value_or(0));
        snapshot.loopAnimation = loopPlayback_;
        snapshot.color = {draftColor_[0], draftColor_[1], draftColor_[2], draftColor_[3]};
        pngExportDone_.store(0);
        pngExportTotal_.store(0);
        pngExportFinished_.store(false);
        pngExportResult_ = {};
        pngExportThread_ = std::jthread([this, snapshot = std::move(snapshot), request](std::stop_token stop) mutable {
            pngExportResult_ = render::ExportPngSequence(std::move(snapshot), request, stop,
                [this](std::uint32_t done, std::uint32_t total) {
                    pngExportTotal_.store(total);
                    pngExportDone_.store(done);
                });
            pngExportFinished_.store(true, std::memory_order_release);
        });
        openPngExportModal_ = true;
    }
    catch (const std::exception& e)
    {
        statusNotice_ = e.what();
        statusIsError_ = true;
    }
}

void EditorWindow::DrawPngExportModal()
{
    constexpr const char* title = "导出 PNG 序列";
    if (openPngExportModal_)
    {
        ImGui::OpenPopup(title);
        openPngExportModal_ = false;
    }
    const bool finished = pngExportFinished_.load(std::memory_order_acquire);
    if (finished && pngExportThread_.joinable())
    {
        pngExportThread_.join();
    }
    const auto center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return;
    }
    if (finished)
    {
        const auto& result = pngExportResult_;
        if (result.status == render::PngSequenceStatus::Completed)
        {
            ImGui::Text("已导出 %u 帧。", result.frameCount);
            const auto path = result.folder.u8string();
            ImGui::TextWrapped("%s", reinterpret_cast<const char*>(path.c_str()));
            if (ImGui::Button("打开文件夹"))
            {
                ShellExecuteW(hwnd_, L"open", result.folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::SameLine();
        }
        else if (result.status == render::PngSequenceStatus::Cancelled)
        {
            ImGui::TextUnformatted("已取消 PNG 序列导出。");
        }
        else
        {
            const std::string errText = result.error.empty() ? "PNG 序列导出失败。" : result.error;
            ImGui::TextWrapped("%s", errText.c_str());
            if (ImGui::Button("报告错误 / 导出诊断包"))
            {
                OpenDiagnosticReportDialog("PngExport", "导出 PNG 序列失败", errText.c_str(), false);
            }
            ImGui::SameLine();
        }
        if (ImGui::Button("关闭"))
        {
            ImGui::CloseCurrentPopup();
        }
    }
    else
    {
        const auto total = pngExportTotal_.load();
        const auto done = pngExportDone_.load();
        if (total == 0)
        {
            ImGui::TextUnformatted("正在准备动画和物理缓存…");
        }
        else
        {
            ImGui::Text("已写入 %u / %u 帧", done, total);
            ImGui::ProgressBar(static_cast<float>(done) / total, ImVec2(320.0f, 0.0f));
        }
        const bool cancelling = pngExportThread_.get_stop_token().stop_requested();
        ImGui::BeginDisabled(cancelling);
        if (ImGui::Button(cancelling ? "正在取消…" : "取消"))
        {
            pngExportThread_.request_stop();
        }
        ImGui::EndDisabled();
    }
    ImGui::EndPopup();
}

void EditorWindow::CancelAndJoinPngExport()
{
    if (pngExportThread_.joinable())
    {
        pngExportThread_.request_stop();
        pngExportThread_.join();
    }
}

void EditorWindow::CancelAndWaitPrecompImport()
{
    precompImportCancel_.store(true, std::memory_order_release);
    std::unique_lock<std::mutex> lock(precompImportMutex_);
    precompImportCv_.wait(lock, [this]() { return !precompImportRunning_.load(std::memory_order_acquire); });
    precompImportFinished_.store(false, std::memory_order_release);
}

void EditorWindow::ImportPrecompById(
    std::int32_t compItemId, const std::string& compName, bool updateExistingByName)
{
    if (!importHostPrecompLayers_)
    {
        statusNotice_ = "请在 After Effects 中打开编辑器以导入 AE 预合成。";
        statusIsError_ = true;
        return;
    }
    if (precompImportRunning_.load(std::memory_order_acquire))
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(precompImportMutex_);
        precompImportCurrentLayer_.clear();
        precompImportResultLayers_.clear();
        precompImportResultError_.clear();
        precompImportResultOk_ = false;
    }
    pendingPrecompId_ = compItemId;
    pendingPrecompName_ = compName;
    pendingPrecompUpdateByName_ = updateExistingByName;
    precompImportCancel_.store(false, std::memory_order_release);
    precompImportFinished_.store(false, std::memory_order_release);
    precompImportDone_.store(0, std::memory_order_release);
    precompImportTotal_.store(0, std::memory_order_release);
    precompImportRunning_.store(true, std::memory_order_release);
    openPrecompImportModal_ = true;

    const double sampleTime = precompImportTimeSeconds_;
    auto importFn = importHostPrecompLayers_;
    auto task = [this, compItemId, sampleTime, importFn = std::move(importFn)]() mutable {
        std::vector<ImageLayer> importedLayers;
        std::string err;
        auto progressCb = [this](int done, int total, const std::string& layerName) {
            precompImportDone_.store(done, std::memory_order_release);
            precompImportTotal_.store(total, std::memory_order_release);
            if (!layerName.empty())
            {
                std::lock_guard<std::mutex> lock(precompImportMutex_);
                precompImportCurrentLayer_ = layerName;
            }
        };
        const bool ok =
            importFn(compItemId, sampleTime, importedLayers, err, progressCb, &precompImportCancel_);
        {
            std::lock_guard<std::mutex> lock(precompImportMutex_);
            precompImportResultOk_ = ok;
            precompImportResultLayers_ = std::move(importedLayers);
            precompImportResultError_ = std::move(err);
            precompImportFinished_.store(true, std::memory_order_release);
            precompImportRunning_.store(false, std::memory_order_release);
            precompImportCv_.notify_all();
        }
    };

    if (hostDispatcher_ != nullptr)
    {
        hostDispatcher_->Post(std::move(task));
    }
    else
    {
        task();
    }
}

bool EditorWindow::IsLayerEffectivelyVisible(const ImageLayer& layer) const
{
    return aerig::IsLayerEffectivelyVisible(Session().Document(), layer);
}

bool EditorWindow::HasUnsavedChanges() const
{
    const auto& color = Session().Document().color;
    const bool editingColor = syncedGeneration_ == Session().DocumentGeneration() &&
        (draftColor_[0] != color.r || draftColor_[1] != color.g ||
         draftColor_[2] != color.b || draftColor_[3] != color.a);
    return Session().HasUnsavedChanges() || editingColor ||
           activeClipIndex_ != savedClipIndex_ || loopPlayback_ != savedLoopPlayback_;
}

bool EditorWindow::SaveDocument(bool force)
{
    if (syncedGeneration_ == Session().DocumentGeneration())
    {
        Session().SetBackgroundColor(ColorRgba{draftColor_[0], draftColor_[1], draftColor_[2], draftColor_[3]});
    }
    if (!force && !HasUnsavedChanges())
    {
        statusNotice_ = "没有需要保存的修改。";
        statusIsError_ = false;
        return true;
    }

    bool saved = false;
    try
    {
        RigDocument snapshot = Session().Document();
        snapshot.activeAnimationIndex = static_cast<std::uint32_t>(activeClipIndex_);
        snapshot.loopAnimation = loopPlayback_;
        const auto uncachedClips = EditorSession::BakePhysicsCaches(snapshot, loopPlayback_);
        if (uncachedClips > 0)
        {
            LogLine("physics cache unavailable for %zu clip(s)", uncachedClips);
        }
        if (saveHostDocument_)
        {
            hostDispatcher_->InvokeSync([&]() {
                try
                {
                    saved = saveHostDocument_(std::move(snapshot));
                }
                catch (...)
                {
                    LogLine("host failed to save the document");
                }
            });
        }
        else
        {
            result_->document = std::move(snapshot);
            saved = true;
        }
    }
    catch (...)
    {
        LogLine("failed to prepare the document for saving");
    }

    statusIsError_ = !saved;
    statusNotice_ = saved ? "已保存。" : "保存失败，修改仍保留在编辑器中。";
    if (saved)
    {
        crash::RecordBreadcrumb("Save", "Document saved");
        Session().MarkSaved();
        savedClipIndex_ = activeClipIndex_;
        savedLoopPlayback_ = loopPlayback_;
        result_->applied = true;
    }
    else
    {
        OpenDiagnosticReportDialog("SaveDocument", "保存 RainDoll 文档失败", statusNotice_.c_str(), false);
    }
    return saved;
}

std::optional<RigDocument> EditorWindow::SnapshotDocumentForBackup() const
{
    if (!session_)
    {
        return std::nullopt;
    }
    return session_->Document();
}

crash::DocumentSummary EditorWindow::BuildDocumentSummary() const
{
    if (!session_)
    {
        crash::DocumentSummary s;
        s.canvasWidth = canvasWidth_;
        s.canvasHeight = canvasHeight_;
        return s;
    }
    return crash::SummarizeDocument(session_->Document(), canvasWidth_, canvasHeight_, "");
}

void EditorWindow::OpenDiagnosticReportDialog(const char* source,
                                              const char* title,
                                              const char* message,
                                              bool simulateCrashBackup)
{
    const char* hostMode = lockHostTiming_ ? "After Effects" : "Standalone";
    const char* backend = (GetEnvironmentVariableA("AE_RIG_EDITOR_HW", nullptr, 0) > 0) ? "D3D11 Hardware" : "WARP";
    const crash::DocumentSummary summary = BuildDocumentSummary();
    crash::CrashReportData report =
        crash::BuildErrorReport(source != nullptr ? source : "Editor",
                                title != nullptr ? title : "RainDoll 发生错误",
                                message != nullptr ? message : "",
                                hostMode,
                                &summary,
                                backend);
    if (simulateCrashBackup)
    {
        report.severity = crash::ReportSeverity::Crash;
        if (auto doc = SnapshotDocumentForBackup(); doc.has_value())
        {
            report.backupDocumentPath = crash::SaveEmergencyDocumentBackup(*doc, report.reportId);
        }
    }
    // 弹窗期间暂停看门狗，避免浏览/输入报告时误报 UI 卡死。
    g_lastPumpTick.store(0);
    crash::CrashDialogOptions opts;
    opts.ownerHwnd = hwnd_;
    crash::ShowCrashReportDialog(report, opts);
    g_lastPumpTick.store(GetTickCount64());
    ForceForegroundWindow(hwnd_);
}

bool EditorWindow::RestoreCrashBackupFromFile(const std::filesystem::path& filePath)
{
    std::string err;
    auto restored = crash::LoadEmergencyDocumentBackup(filePath, err);
    if (!restored.has_value())
    {
        statusNotice_ = err.empty() ? "恢复崩溃备份失败。" : err;
        statusIsError_ = true;
        OpenDiagnosticReportDialog("BackupRestore", "恢复崩溃备份失败", statusNotice_.c_str(), false);
        return false;
    }

    if (Session().ReplaceDocumentFromBackup(std::move(*restored)) == CommandResult::Applied)
    {
        crash::RecordBreadcrumb("Recovery", "Restored crash backup");
        activeClipIndex_ = 0;
        currentTimeSeconds_ = 0.0;
        lastPrecompId_ = g_lastPrecompId;
    lastPrecompName_ = g_lastPrecompName;
    SyncDraftColorFromSession();
        SyncDraftLayerFromSession();
        SyncDraftBoneFromSession();
        SyncLayerTextures();
        statusNotice_ = "已恢复崩溃备份（可按 Ctrl+Z 撤销）。";
        statusIsError_ = false;
        return true;
    }
    statusNotice_ = "恢复崩溃备份失败。";
    statusIsError_ = true;
    return false;
}

void EditorWindow::RestoreCrashBackupViaDialog()
{
    const std::filesystem::path backupDir = crash::GetCrashBackupsDir();
    std::error_code ec;
    std::filesystem::create_directories(backupDir, ec);
    const std::wstring initialDir = backupDir.wstring();

    wchar_t filePath[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"RainDoll 崩溃备份 (*.arig)\0*.arig\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = static_cast<DWORD>(std::size(filePath));
    ofn.lpstrInitialDir = initialDir.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = L"选择要恢复的 RainDoll 崩溃备份";

    g_lastPumpTick.store(0);
    const BOOL picked = GetOpenFileNameW(&ofn);
    g_lastPumpTick.store(GetTickCount64());
    ForceForegroundWindow(hwnd_);

    if (!picked)
    {
        return;
    }
    RestoreCrashBackupFromFile(std::filesystem::path(filePath));
}

void EditorWindow::DrawCrashRecoveryModal()
{
    constexpr const char* kTitle = "发现上次崩溃备份";
    if (openCrashRecoveryModal_)
    {
        ImGui::OpenPopup(kTitle);
        openCrashRecoveryModal_ = false;
    }
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return;
    }
    if (!pendingCrashBackup_.has_value())
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    const auto& info = *pendingCrashBackup_;
    ImGui::TextUnformatted("检测到上次异常退出前自动保存的 RainDoll 文档备份：");
    ImGui::Spacing();
    ImGui::Text("文件：%s", info.fileName.c_str());
    if (!info.displayTime.empty())
    {
        ImGui::Text("时间：%s", info.displayTime.c_str());
    }
    ImGui::Text("大小：%.1f KB", static_cast<double>(info.fileSizeBytes) / 1024.0);
    ImGui::Spacing();
    ImGui::TextDisabled("提示：恢复后支持 Ctrl+Z 一步撤销，也可随时通过「文件 → 恢复崩溃备份...」手动载入。");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ui::EmphasisButton("恢复此备份", {120.0f, 0.0f}, true))
    {
        const std::filesystem::path path = info.filePath;
        crash::ClearPendingCrashBackup();
        pendingCrashBackup_.reset();
        RestoreCrashBackupFromFile(path);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("保留稍后处理", {120.0f, 0.0f}))
    {
        crash::ClearPendingCrashBackup();
        pendingCrashBackup_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("删除此备份", {110.0f, 0.0f}))
    {
        crash::DeleteCrashBackup(info.filePath);
        crash::ClearPendingCrashBackup();
        pendingCrashBackup_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

const PhysicsClipCache* EditorWindow::ResolvePhysicsPreview(RigDocument& preview, std::size_t clip, bool seek)
{
    const auto playback = loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
    if (const auto* saved = FindPhysicsCache(preview, clip, playback); saved && saved->looping == loopPlayback_)
    {
        return saved;
    }
    const auto generation = Session().DocumentGeneration();
    if (previewPhysicsClip_ != clip || previewPhysicsGeneration_ != generation || previewPhysicsLoop_ != loopPlayback_)
    {
        if (!seek)
        {
            return nullptr;
        }
        previewPhysicsClip_ = clip;
        previewPhysicsGeneration_ = generation;
        previewPhysicsLoop_ = loopPlayback_;
        auto cache = BakePhysicsClip(preview, clip, {.looping = loopPlayback_});
        previewPhysicsCache_ = cache ? std::make_shared<const PhysicsClipCache>(std::move(*cache)) : nullptr;
    }
    if (previewPhysicsCache_)
    {
        std::erase_if(preview.physicsCaches, [clip](const auto& entry) {
            return entry && entry->clipIndex == clip;
        });
        preview.physicsCaches.push_back(previewPhysicsCache_);
    }
    return previewPhysicsCache_.get();
}

void EditorWindow::ResolvePinPhysicsPreview(RigDocument& preview, std::size_t clip)
{
    const bool anyEnabled = std::ranges::any_of(preview.meshes, [](const Mesh& m) {
        return std::ranges::any_of(m.pins, [](const Pin& p) {
            return p.enabled && p.kind != PinKind::Starch && p.physics.enabled && p.physics.mix > 0.0f;
        });
    });
    if (!anyEnabled)
    {
        previewPinPhysicsCache_.reset();
        return;
    }
    const auto playback = loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
    if (const auto* saved = FindPinPhysicsCache(preview, clip, playback); saved && saved->looping == loopPlayback_)
    {
        return;
    }
    const auto generation = Session().DocumentGeneration();
    if (previewPinPhysicsClip_ != clip || previewPinPhysicsGeneration_ != generation ||
        previewPinPhysicsLoop_ != loopPlayback_)
    {
        previewPinPhysicsClip_ = clip;
        previewPinPhysicsGeneration_ = generation;
        previewPinPhysicsLoop_ = loopPlayback_;
        auto cache = BakePinPhysicsClip(preview, clip, {.looping = loopPlayback_});
        previewPinPhysicsCache_ =
            cache ? std::make_shared<const PinPhysicsClipCache>(std::move(*cache)) : nullptr;
    }
    if (previewPinPhysicsCache_)
    {
        std::erase_if(preview.pinPhysicsCaches, [clip](const auto& entry) {
            return entry && entry->clipIndex == clip;
        });
        preview.pinPhysicsCaches.push_back(previewPinPhysicsCache_);
    }
}

bool EditorWindow::UpdateLivePhysics(const RigDocument& preview, std::vector<Transform2D>& pose, bool playLive)
{
    const bool driving = transformingBoneDrag_ || draggingIkTarget_;
    const bool wasPlayingLive = livePhysicsPlaying_;
    livePhysicsPlaying_ = playLive;
    const bool timelineControlsPhysics = (isPlaying_ && !playLive) || scrubbingTimeline_;
    if (timelineControlsPhysics ||
        (!playLive && !wasPlayingLive && !driving && livePhysicsTime_ != currentTimeSeconds_))
    {
        livePhysics_.reset();
        livePhysicsRecovering_ = 0.0;
        livePhysicsTime_ = currentTimeSeconds_;
        if (timelineControlsPhysics)
        {
            return false;
        }
    }
    if (!livePhysics_ || !livePhysics_->Matches(preview.bones, preview.physicsConstraints, preview.physicsGlobals))
    {
        livePhysics_ = BonePhysicsSimulation::Create(preview.bones, preview.physicsConstraints, preview.physicsGlobals);
        livePhysicsRemainder_ = 0.0;
        lastPhysicsDriver_ = pose;
        if (!livePhysics_ || !livePhysics_->Step(pose, 0.0))
        {
            livePhysics_.reset();
            return false;
        }
    }
    livePhysicsTime_ = currentTimeSeconds_;
    const double elapsed = std::clamp<double>(ImGui::GetIO().DeltaTime, 0.0, 0.1);
    if (playLive || driving || pose != lastPhysicsDriver_)
    {
        livePhysicsRecovering_ = 2.0;
    }
    else if (livePhysicsRecovering_ <= elapsed)
    {
        if (livePhysicsRecovering_ > 0.0)
        {
            livePhysics_.reset();
        }
        livePhysicsRecovering_ = 0.0;
        return false;
    }
    else
    {
        livePhysicsRecovering_ -= elapsed;
    }

    constexpr double stepSeconds = 1.0 / 60.0;
    livePhysicsRemainder_ += elapsed;
    const auto steps = static_cast<int>(livePhysicsRemainder_ / stepSeconds);
    if (steps > 0)
    {
        std::vector<Transform2D> driver = pose;
        const auto blendVec = [](Vec2 from, Vec2 to, float t) {
            return Vec2{std::lerp(from.x, to.x, t), std::lerp(from.y, to.y, t)};
        };
        for (int step = 1; step <= steps; ++step)
        {
            const float t = static_cast<float>(step) / static_cast<float>(steps);
            for (std::size_t i = 0; i < driver.size(); ++i)
            {
                const auto& from = lastPhysicsDriver_[i];
                const auto& to = pose[i];
                driver[i] = {blendVec(from.translation, to.translation, t),
                             std::lerp(from.rotationRadians, to.rotationRadians, t),
                             blendVec(from.scale, to.scale, t), blendVec(from.shearRadians, to.shearRadians, t)};
            }
            if (!livePhysics_->Step(driver, stepSeconds))
            {
                livePhysics_.reset();
                return false;
            }
        }
        lastPhysicsDriver_ = pose;
        livePhysicsRemainder_ -= stepSeconds * steps;
    }
    livePhysics_->Apply(pose);
    return true;
}

void EditorWindow::CloseEditor()
{
    CancelAndJoinPreRender();
    CancelAndJoinPngExport();
    CancelAndWaitPrecompImport();
    result_->cancelled = !result_->applied;
    closeRequested_ = true;
}

void EditorWindow::HandleShortcuts()
{
    const ImGuiIO& io = ImGui::GetIO();
    const bool textInputActive = io.WantTextInput;
    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);

    // 合并 ImGui 按键与 Win32 硬件扫描码还原的物理虚拟键（防止中文输入法拦截 V/N/W/E/R/F/0 等快捷键）。
    std::vector<UINT> scancodeKeys;
    scancodeKeys.swap(pendingScancodeVks_);
    auto keyTriggered = [&](ImGuiKey imguiKey, UINT vk) -> bool {
        if (ImGui::IsKeyPressed(imguiKey, false))
        {
            return true;
        }
        return std::find(scancodeKeys.begin(), scancodeKeys.end(), vk) != scancodeKeys.end();
    };

    const bool ctrlDown = io.KeyCtrl || ((GetKeyState(VK_CONTROL) & 0x8000) != 0);
    const bool shiftDown = io.KeyShift || ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
    const bool altDown = io.KeyAlt || ((GetKeyState(VK_MENU) & 0x8000) != 0);

    if (!popupOpen && ctrlDown && !shiftDown && !altDown && keyTriggered(ImGuiKey_S, 'S'))
    {
        savePending_ = true;
    }

    if (!textInputActive && ctrlDown)
    {
        if (keyTriggered(ImGuiKey_Z, 'Z'))
        {
            StepHistory(shiftDown);
        }
        else if (keyTriggered(ImGuiKey_Y, 'Y'))
        {
            StepHistory(true);
        }
        else if (keyTriggered(ImGuiKey_I, 'I'))
        {
            if (shiftDown)
            {
                ImportPsdViaDialog(false);
            }
            else
            {
                ImportPngViaDialog();
            }
        }
        else if (keyTriggered(ImGuiKey_Equal, VK_OEM_PLUS) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd, false))
        {
            if (lastViewportSize_.x > 32.0f && lastViewportSize_.y > 32.0f)
            {
                cameraFollowsCanvasFit_ = false;
                camera_.ZoomAtViewportPoint(1.25f,
                                            Vec2{lastViewportSize_.x * 0.5f, lastViewportSize_.y * 0.5f},
                                            lastViewportSize_.x,
                                            lastViewportSize_.y);
            }
        }
        else if (keyTriggered(ImGuiKey_Minus, VK_OEM_MINUS) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract, false))
        {
            if (lastViewportSize_.x > 32.0f && lastViewportSize_.y > 32.0f)
            {
                cameraFollowsCanvasFit_ = false;
                camera_.ZoomAtViewportPoint(0.8f,
                                            Vec2{lastViewportSize_.x * 0.5f, lastViewportSize_.y * 0.5f},
                                            lastViewportSize_.x,
                                            lastViewportSize_.y);
            }
        }
        else if (keyTriggered(ImGuiKey_A, 'A'))
        {
            SelectAllInActiveList();
        }
        else if (keyTriggered(ImGuiKey_0, '0') || ImGui::IsKeyPressed(ImGuiKey_Keypad0, false))
        {
            ResetViewportZoom100();
        }
    }

    if (!textInputActive && !popupOpen && !ctrlDown && !altDown)
    {
        if (keyTriggered(ImGuiKey_Tab, VK_TAB))
        {
            if (!IsPinOnlyMode())
            {
                SwitchMode(Session().Mode() == EditorMode::Setup ? EditorMode::Animate : EditorMode::Setup);
            }
        }
        else if (keyTriggered(ImGuiKey_F, 'F'))
        {
            FitViewportToCanvas();
        }
        else if (keyTriggered(ImGuiKey_A, 'A'))
        {
            SelectAllInActiveList();
        }
        else if (keyTriggered(ImGuiKey_0, '0') || ImGui::IsKeyPressed(ImGuiKey_Keypad0, false))
        {
            ResetViewportZoom100();
        }
        else if (keyTriggered(ImGuiKey_V, 'V'))
        {
            FinishBoneBindPickMode();
            editingMeshVertices_ = false;
            editingWeights_ = false;
            Session().SetTool(ViewportTool::Select);
        }
        else if (keyTriggered(ImGuiKey_N, 'N'))
        {
            if (Session().Mode() == EditorMode::Animate)
            {
                statusNotice_ = "动画模式下不能创建骨骼，请先切换到「Setup 绑定」模式（Tab）";
                statusIsError_ = false;
            }
            else
            {
                FinishBoneBindPickMode();
                editingMeshVertices_ = false;
                editingWeights_ = false;
                Session().SetTool(ViewportTool::CreateBone);
            }
        }
        else if (keyTriggered(ImGuiKey_W, 'W'))
        {
            FinishBoneBindPickMode();
            editingMeshVertices_ = false;
            editingWeights_ = false;
            Session().SetTool(ViewportTool::Translate);
        }
        else if (keyTriggered(ImGuiKey_E, 'E'))
        {
            FinishBoneBindPickMode();
            editingMeshVertices_ = false;
            editingWeights_ = false;
            Session().SetTool(ViewportTool::Rotate);
        }
        else if (keyTriggered(ImGuiKey_R, 'R'))
        {
            FinishBoneBindPickMode();
            editingMeshVertices_ = false;
            editingWeights_ = false;
            Session().SetTool(ViewportTool::Scale);
        }
        else if (keyTriggered(ImGuiKey_K, 'K'))
        {
            KeySelectedBoneAtCurrentTime();
        }
        else if (keyTriggered(ImGuiKey_Space, VK_SPACE))
        {
            spaceUsedForPan_ = false;
        }
        else if (ImGui::IsKeyReleased(ImGuiKey_Space) && !spaceUsedForPan_)
        {
            TogglePlayback();
        }
        else if (keyTriggered(ImGuiKey_LeftBracket, VK_OEM_4))
        {
            if (editingWeights_)
            {
                weightBrushRadius_ = std::max(8.0f, weightBrushRadius_ * 0.85f);
            }
        }
        else if (keyTriggered(ImGuiKey_RightBracket, VK_OEM_6))
        {
            if (editingWeights_)
            {
                weightBrushRadius_ = std::min(400.0f, weightBrushRadius_ * 1.18f);
            }
        }
        else if (keyTriggered(ImGuiKey_Delete, VK_DELETE))
        {
            if (timelineFocused_ && Session().Panels().timeline)
            {
                DeleteSelectedKeyframes();
            }
            else if (Session().Mode() == EditorMode::Animate && !IsPinOnlyMode())
            {
                statusNotice_ = "动画模式下不能删除骨骼/图层/约束，请先切换到「Setup 绑定」模式（Tab）";
                statusIsError_ = false;
            }
            else if (editingMeshVertices_ && Session().Selection().kind == SelectionKind::Mesh &&
                !selectedMeshVertices_.empty())
            {
                std::vector<std::size_t> toDel(selectedMeshVertices_.begin(), selectedMeshVertices_.end());
                std::sort(toDel.begin(), toDel.end(), std::greater<std::size_t>());
                for (std::size_t vi : toDel)
                {
                    Session().RemoveMeshVertex(Session().Selection().index, vi);
                }
                selectedMeshVertices_.clear();
            }
            else if (Session().Selection().kind == SelectionKind::Pin)
            {
                std::vector<PinRef> toDel;
                for (const PinRef& pref : selectedPinOrder_)
                {
                    if (selectedPinRefs_.contains(pref) && Session().FindPin(pref.meshIndex, pref.pinId) != nullptr)
                    {
                        toDel.push_back(pref);
                    }
                }
                for (const PinRef& pref : selectedPinRefs_)
                {
                    if (std::ranges::find(toDel, pref) == toDel.end() &&
                        Session().FindPin(pref.meshIndex, pref.pinId) != nullptr)
                    {
                        toDel.push_back(pref);
                    }
                }
                if (toDel.empty())
                {
                    toDel.push_back(PinRef{Session().Selection().index, Session().Selection().pinId});
                }
                CommandResult delRes = CommandResult::NoChange;
                if (toDel.size() > 1)
                {
                    delRes = Session().ExecuteBatch("批量删除图钉", [&](EditorSession& batch) -> CommandResult {
                        CommandResult overall = CommandResult::NoChange;
                        for (const PinRef& pref : toDel)
                        {
                            if (batch.DeletePin(pref.meshIndex, pref.pinId) == CommandResult::Applied)
                            {
                                overall = CommandResult::Applied;
                            }
                        }
                        return overall;
                    });
                }
                else
                {
                    delRes = Session().DeletePin(toDel.front().meshIndex, toDel.front().pinId);
                }
                if (delRes == CommandResult::Applied)
                {
                    draftPin_.reset();
                    selectedPinRefs_.clear();
                    selectedPinOrder_.clear();
                    statusNotice_ = toDel.size() > 1
                                        ? ("已批量删除 " + std::to_string(toDel.size()) + " 个图钉（可按 Ctrl+Z 撤销）。")
                                        : "已删除选中的图钉（可按 Ctrl+Z 撤销）。";
                    statusIsError_ = false;
                }
            }
            else if (Session().Selection().kind == SelectionKind::Bone)
            {
                std::vector<BoneId> toDel(selectedBoneIds_.begin(), selectedBoneIds_.end());
                if (toDel.empty())
                {
                    toDel.push_back(Session().Selection().boneId);
                }
                for (BoneId bid : toDel)
                {
                    if (Session().FindBone(bid) != nullptr)
                    {
                        Session().DeleteBone(bid);
                    }
                }
                selectedBoneIds_.clear();
            }
            else if (Session().Selection().kind == SelectionKind::Layer)
            {
                std::vector<LayerId> toDel(selectedLayerIds_.begin(), selectedLayerIds_.end());
                if (toDel.empty() && Session().Selection().layerId != kNoLayer)
                {
                    toDel.push_back(Session().Selection().layerId);
                }
                if (toDel.size() > 1)
                {
                    Session().ExecuteBatch("批量删除图层", [&](EditorSession& batch) -> CommandResult {
                        CommandResult overall = CommandResult::NoChange;
                        for (LayerId lid : toDel)
                        {
                            if (batch.RemoveImageLayer(lid) == CommandResult::Applied)
                            {
                                overall = CommandResult::Applied;
                            }
                        }
                        return overall;
                    });
                }
                else if (toDel.size() == 1)
                {
                    Session().RemoveImageLayer(toDel.front());
                }
                selectedLayerIds_.clear();
                layerSelectionAnchor_ = kNoLayer;
            }
            else if (Session().Selection().kind == SelectionKind::IkConstraint)
            {
                Session().DeleteIkConstraint(Session().Selection().ikId);
            }
            else if (Session().Selection().kind == SelectionKind::Pin)
            {
                Session().DeletePin(Session().Selection().index, Session().Selection().pinId);
            }
        }
    }

    if (!popupOpen && keyTriggered(ImGuiKey_Escape, VK_ESCAPE))
    {
        if (weightBindPickMode_)
        {
            FinishBoneBindPickMode();
        }
        else if (editingWeights_)
        {
            editingWeights_ = false;
            paintingWeightsDrag_ = false;
        }
        else if (editingMeshWarp_)
        {
            editingMeshWarp_ = false;
            draggingWarpPointIdx_ = -1;
            draftMeshWarp_.reset();
        }
        else if (editingPins_)
        {
            editingPins_ = false;
            paintingPinBrush_ = false;
            draggingPin_ = false;
        }
        else if (meshTraceDialogOpen_)
        {
            CloseMeshTraceDialog();
        }
        else if (editingMeshVertices_)
        {
            editingMeshVertices_ = false;
            draggingMeshVertex_ = false;
        }
        else
        {
            closePending_ = true;
        }
    }
}

void PanelHeading(const char* title, float hitWidth)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const auto p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight() + 5.0f;
    const float available = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float inset = ImGui::GetStyle().WindowPadding.x;
    draw->AddRectFilled({p.x - inset, p.y - ImGui::GetStyle().WindowPadding.y},
                        {p.x + available + inset, p.y + h}, IM_COL32(40, 42, 43, 255));
    draw->AddLine({p.x - inset, p.y + h}, {p.x + available + inset, p.y + h},
                  IM_COL32(54, 56, 57, 255));
    ImGui::InvisibleButton("##panel-title", {std::max(1.0f, hitWidth), h});
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
    {
        ImGui::StartMouseMovingWindowOrNode(window, window->DockNode, true);
    }
    const float titleSize = ImGui::GetFontSize() + 3.0f;
    draw->AddText(ImGui::GetFont(), titleSize, {p.x + 3.0f, p.y + (h - titleSize) * 0.5f},
                  ImGui::GetColorU32(ImGuiCol_Text), title);
    if (window->DockNode && window->DockNode->Windows.Size > 1)
    {
        window->DockNode->LocalFlags &= ~ImGuiDockNodeFlags_NoTabBar;
    }
}

void EditorWindow::BuildDefaultDockLayout(ImGuiID dockspaceId, ImVec2 dockspaceSize)
{
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, dockspaceSize);

    ImGuiID dockMain = dockspaceId;
    ImGuiID dockLeft = 0;
    ImGuiID dockRight = 0;
    ImGuiID dockBottom = 0;

    ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down, 0.30f, &dockBottom, &dockMain);
    ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left, 0.18f, &dockLeft, &dockMain);
    ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.27f, &dockRight, &dockMain);

    for (const ImGuiID nodeId : {dockLeft, dockRight, dockBottom, dockMain})
    {
        auto* node = ImGui::DockBuilderGetNode(nodeId);
        node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoCloseButton |
                            ImGuiDockNodeFlags_NoWindowMenuButton;
    }
    ImGui::DockBuilderDockWindow(kPanelHierarchy, dockLeft);
    ImGui::DockBuilderDockWindow(kPanelInspector, dockRight);
    ImGui::DockBuilderDockWindow(kPanelTimeline, dockBottom);
    ImGui::DockBuilderDockWindow(kPanelViewport, dockMain);
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorWindow::ApplyWorkspaceMode(WorkspaceMode mode)
{
    Session().SetWorkspaceMode(mode);
    showWorkspaceModePicker_ = false;
    openWorkspaceModePickerModal_ = false;
    if (mode == WorkspaceMode::PinOnly)
    {
        editingMeshVertices_ = false;
        editingWeights_ = false;
        weightBindPickMode_ = false;
        editingPins_ = false;
        SwitchMode(EditorMode::Animate);
        autoKeyEnabled_ = true;
        pinSubTool_ = PinSubTool::PlacePosition;
        statusNotice_ = "已进入「人偶图钉模式」：导入图层后直接在画面上点放图钉，拖拽即自动变形并打关键帧！";
        statusIsError_ = false;
    }
    else
    {
        SwitchMode(EditorMode::Setup);
        statusNotice_ = "已进入「完整骨骼模式」：支持骨骼、权重、IK、物理与图钉全部功能。";
        statusIsError_ = false;
    }
}

void EditorWindow::DrawWorkspaceModePickerModal()
{
    if (!showWorkspaceModePicker_)
    {
        return;
    }
    if (openWorkspaceModePickerModal_)
    {
        ImGui::OpenPopup("选择工作模式##workspace-mode-picker");
        openWorkspaceModePickerModal_ = false;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(660.0f, 340.0f), ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal("选择工作模式##workspace-mode-picker", nullptr, flags))
    {
        ImGui::TextWrapped("欢迎使用 RainDoll！请选择本次编辑的工作模式（后续随时可在顶部「视图」菜单切换）：");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float gap = 14.0f;
        const float cardW = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
        const float cardH = 215.0f;

        // 左侧卡片：AE 人偶图钉模式
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.15f, 0.17f, 0.14f, 1.0f));
        ImGui::BeginChild("##mode-card-pin", ImVec2(cardW, cardH), ImGuiChildFlags_Borders);
        ImGui::TextColored(ui::kAccent, "人偶图钉模式（AE 图钉风格）");
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextWrapped("• 零骨骼门槛，操作与 AE 人偶图钉一致");
        ImGui::TextWrapped("• 导入素材后直接在画面点放图钉，自动建网格");
        ImGui::TextWrapped("• 拖动图钉实时变形并自动打关键帧");
        ImGui::TextWrapped("• 支持 5 种图钉、多选飘动与轨道遮罩");
        ImGui::SetCursorPosY(cardH - 42.0f);
        if (ui::EmphasisButton("使用人偶图钉模式##pick-pin", ImVec2(-1.0f, 32.0f), true))
        {
            ApplyWorkspaceMode(WorkspaceMode::PinOnly);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::SameLine(0.0f, gap);

        // 右侧卡片：完整骨骼模式
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.14f, 0.16f, 0.18f, 1.0f));
        ImGui::BeginChild("##mode-card-full", ImVec2(cardW, cardH), ImGuiChildFlags_Borders);
        ImGui::TextColored(ImVec4(0.56f, 0.80f, 1.0f, 1.0f), "完整骨骼模式（Spine 骨骼 + 图钉）");
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextWrapped("• 完整 Spine 风格骨骼树、权重笔刷与网格编辑");
        ImGui::TextWrapped("• 支持 2 骨 IK、骨骼自动飘动与物理模拟");
        ImGui::TextWrapped("• 支持骨骼 + 人偶图钉混合变形");
        ImGui::TextWrapped("• 适合复杂角色绑定与全身动画制作");
        ImGui::SetCursorPosY(cardH - 42.0f);
        if (ui::EmphasisButton("使用完整骨骼模式##pick-full", ImVec2(-1.0f, 32.0f), false))
        {
            ApplyWorkspaceMode(WorkspaceMode::FullRig);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::EndPopup();
    }
}

void EditorWindow::OpenMeshTraceDialog(LayerId layerId)
{
    if (layerId == kNoLayer || Session().FindLayer(layerId) == nullptr)
    {
        return;
    }
    meshTraceDialogOpen_ = true;
    meshTraceLayerId_ = layerId;
    meshTracePreviewDirty_ = true;
    showMeshes_ = true;
}

void EditorWindow::CloseMeshTraceDialog()
{
    meshTraceDialogOpen_ = false;
    meshTraceLayerId_ = kNoLayer;
    meshTracePreview_.reset();
    meshTracePreviewDirty_ = false;
}

void EditorWindow::DrawMeshTraceDialog()
{
    if (!meshTraceDialogOpen_)
    {
        return;
    }

    const ImageLayer* layer = Session().FindLayer(meshTraceLayerId_);
    if (layer == nullptr)
    {
        CloseMeshTraceDialog();
        return;
    }

    if (meshTracePreviewDirty_ || !meshTracePreview_.has_value())
    {
        meshTracePreview_ = TraceMeshFromImageLayer(*layer, meshTraceParams_);
        meshTracePreviewDirty_ = false;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 initPos(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 84.0f);
    ImGui::SetNextWindowPos(initPos, ImGuiCond_Appearing, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(430.0f, 0.0f), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 9.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.20f, 0.21f, 0.22f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_TitleBg, ImVec4(0.16f, 0.17f, 0.18f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImVec4(0.22f, 0.23f, 0.24f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.08f, 0.09f, 0.10f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.12f, 0.13f, 0.14f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.14f, 0.16f, 0.17f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.84f, 0.90f, 0.92f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.95f, 0.98f, 1.00f, 1.0f));

    bool keepOpen = true;
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking;

    bool applyClicked = false;
    bool cancelClicked = false;

    if (ImGui::Begin("编辑网格: 描绘##mesh-trace-dialog", &keepOpen, flags))
    {
        auto drawFullSliderRow = [&](const char* label, const char* id, float* value, const char* tip) {
            constexpr float kLabelW = 72.0f;
            constexpr float kValW = 44.0f;
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            if (tip != nullptr && ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s", tip);
            }
            ImGui::SameLine(kLabelW);
            ImGui::Text("%5.1f", *value);
            ImGui::SameLine(kLabelW + kValW);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderFloat(id, value, 0.0f, 100.0f, ""))
            {
                meshTracePreviewDirty_ = true;
            }
            if (tip != nullptr && ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s", tip);
            }
        };

        drawFullSliderRow("细节", "##trace-detail", &meshTraceParams_.detail,
                          "控制外轮廓顶点数量与细节贴合度（0 极简 ~ 100 高精度）");
        drawFullSliderRow("凹度", "##trace-concavity", &meshTraceParams_.concavity,
                          "控制对内凹区域的贴合敏感度（0 趋近凸包 ~ 100 深度贴合凹角）");
        drawFullSliderRow("精致度", "##trace-refinement", &meshTraceParams_.refinement,
                          "控制外包修正与顶点均匀优化强度（减少切边并使顶点分布更整洁）");

        // 第四行：左半「Alpha阈值」+ 右半「填充」
        {
            const float availW = ImGui::GetContentRegionAvail().x;
            const float halfW = (availW - 8.0f) * 0.5f;

            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Alpha阈值");
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("低于该 Alpha 值的像素视为透明区域（0..255）");
            }
            ImGui::SameLine(72.0f);
            int alphaVal = static_cast<int>(meshTraceParams_.alphaThreshold);
            ImGui::Text("%3d", alphaVal);
            ImGui::SameLine(104.0f);
            ImGui::SetNextItemWidth(std::max(60.0f, halfW - 104.0f));
            if (ImGui::SliderInt("##trace-alpha", &alphaVal, 0, 255, ""))
            {
                meshTraceParams_.alphaThreshold = static_cast<std::uint8_t>(std::clamp(alphaVal, 0, 255));
                meshTracePreviewDirty_ = true;
            }

            ImGui::SameLine(halfW + 8.0f);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("填充");
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("外轮廓留白像素：正值向外扩张防裁切，负值向内收缩（-10..30 px）");
            }
            ImGui::SameLine(halfW + 46.0f);
            ImGui::Text("%3d", meshTraceParams_.paddingPx);
            ImGui::SameLine(halfW + 76.0f);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderInt("##trace-padding", &meshTraceParams_.paddingPx, -10, 30, ""))
            {
                meshTracePreviewDirty_ = true;
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 底部栏：左「刷新」+「顶点: N」，右「取消」+「确定」
        if (ImGui::Button("刷新##trace-reset", ImVec2(64.0f, 0.0f)))
        {
            meshTraceParams_ = SpineTraceParams{};
            meshTracePreviewDirty_ = true;
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("恢复 Spine 默认描绘参数并重新计算");
        }

        const std::size_t previewVertCount =
            meshTracePreview_.has_value() ? meshTracePreview_->vertices.size() : 0u;
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("顶点: %zu", previewVertCount);

        const float rightButtonsW = 66.0f + 6.0f + 66.0f;
        const float rightStartX = ImGui::GetWindowContentRegionMax().x - rightButtonsW;
        if (rightStartX > ImGui::GetCursorPosX() + 10.0f)
        {
            ImGui::SameLine(rightStartX);
        }
        else
        {
            ImGui::SameLine();
        }

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.22f, 0.22f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.45f, 0.26f, 0.26f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.54f, 0.28f, 0.28f, 1.0f));
        if (ImGui::Button("取消##trace-cancel", ImVec2(66.0f, 0.0f)))
        {
            cancelClicked = true;
        }
        ImGui::PopStyleColor(3);

        ImGui::SameLine(0.0f, 6.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.42f, 0.25f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.52f, 0.31f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.30f, 0.60f, 0.36f, 1.0f));
        if (ImGui::Button("确定##trace-ok", ImVec2(66.0f, 0.0f)))
        {
            applyClicked = true;
        }
        ImGui::PopStyleColor(3);
    }
    ImGui::End();

    ImGui::PopStyleColor(8);
    ImGui::PopStyleVar(3);

    if (applyClicked)
    {
        const LayerId targetLayerId = meshTraceLayerId_;
        const SpineTraceParams committedParams = meshTraceParams_;
        CloseMeshTraceDialog();
        Session().TraceMeshForLayer(targetLayerId, committedParams);
    }
    else if (cancelClicked || !keepOpen)
    {
        CloseMeshTraceDialog();
    }
}

void EditorWindow::TriggerRefreshPrecomp()
{
    if (!importHostPrecompLayers_ || precompImportRunning_.load(std::memory_order_acquire))
    {
        return;
    }
    if (lastPrecompId_ != 0)
    {
        ImportPrecompById(lastPrecompId_, lastPrecompName_, true);
        return;
    }
    if (!listHostPrecomps_)
    {
        statusNotice_ = "请在 After Effects 中打开编辑器以刷新 AE 预合成。";
        statusIsError_ = true;
        return;
    }
    precompListDiagnostic_.clear();
    if (hostDispatcher_ != nullptr)
    {
        hostDispatcher_->InvokeSync([this]() {
            precompListCache_ = listHostPrecomps_(precompListDiagnostic_);
        });
    }
    else
    {
        precompListCache_ = listHostPrecomps_(precompListDiagnostic_);
    }
    selectedPrecompIndex_ = 0;
    precompImportTimeSeconds_ = 0.0;
    precompUpdateByName_ = true;
    openPrecompPickerModal_ = true;
}

void EditorWindow::DrawMainMenuBar()
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{11.0f, 9.0f});
    ImGui::PushFont(nullptr, ImGui::GetFontSize() + 2.0f);
    if (!ImGui::BeginMainMenuBar())
    {
        ImGui::PopFont();
        ImGui::PopStyleVar();
        return;
    }
    menuHeight_ = static_cast<LONG>(ImGui::GetWindowHeight());

    ui::DrawRigMark();
    if (ImGui::GetWindowWidth() >= 610.0f)
    {
        ImGui::TextUnformatted("RainDoll 编辑器");
    }
    const auto mainMenu = [](const char* label) {
        const ImVec2 position = ImGui::GetCursorScreenPos();
        const float labelWidth = ImGui::CalcTextSize(label).x;
        auto* draw = ImGui::GetWindowDrawList();
        const float y = position.y + ImGui::GetFrameHeight() * 0.5f;
        const bool open = ImGui::BeginMenu(label);
        ui::DownChevron(draw, {position.x + labelWidth - 2.0f, y});
        return open;
    };
    if (mainMenu("文件    "))
    {
        if (ImGui::MenuItem("导入 PSD...", "Ctrl+Shift+I"))
        {
            ImportPsdViaDialog(false);
        }
        if (ImGui::MenuItem("重新导入 PSD（更新图片）", nullptr, false, !Session().Document().layers.empty()))
        {
            ReimportLastPsd();
        }
        if (ImGui::MenuItem("选择 PSD 重新导入...", nullptr, false, !Session().Document().layers.empty()))
        {
            ImportPsdViaDialog(true);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("导入 PNG...", "Ctrl+I"))
        {
            ImportPngViaDialog();
        }
        ImGui::Separator();
        const bool canImportPrecomp = !precompImportRunning_.load(std::memory_order_acquire);
        ImGui::BeginDisabled(!canImportPrecomp);
        if (ImGui::MenuItem("导入 AE 预合成..."))
        {
            if (!listHostPrecomps_ || !importHostPrecompLayers_)
            {
                statusNotice_ = "请在 After Effects 中打开编辑器以选择并导入 AE 预合成图层。";
                statusIsError_ = true;
            }
            else
            {
                precompListDiagnostic_.clear();
                if (hostDispatcher_ != nullptr)
                {
                    hostDispatcher_->InvokeSync([this]() {
                        precompListCache_ = listHostPrecomps_(precompListDiagnostic_);
                    });
                }
                else
                {
                    precompListCache_ = listHostPrecomps_(precompListDiagnostic_);
                }
                selectedPrecompIndex_ = 0;
                precompImportTimeSeconds_ = 0.0; // 默认渲染首帧，速度最快
                openPrecompPickerModal_ = true;
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("从当前 AE 工程选择预合成，逐层渲染首帧（自动包含各图层添加的 AE 效果）并导入编辑器");
        }
        ImGui::BeginDisabled(!canImportPrecomp || !importHostPrecompLayers_);
        if (ImGui::MenuItem("刷新预合成"))
        {
            TriggerRefreshPrecomp();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("重新读取上次导入的 AE 预合成图层像素（含发光/描边等最新 AE 效果），自动外扩网格并保留骨骼/权重/图钉/动画");
        }
        ImGui::Separator();
        const bool canExport = !preRenderRunning_.load(std::memory_order_acquire) && !pngExportThread_.joinable();
        if (ImGui::MenuItem("导出 PNG 序列...", nullptr, false, canExport))
        {
            StartPngExport();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("导入 Spine (.json / .skel / .spine)..."))
        {
            wchar_t fileBuf[MAX_PATH] = {};
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"Spine Files (*.json;*.skel;*.spine)\0*.json;*.skel;*.spine\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrTitle = L"导入 Spine 工程 / JSON / Binary（自动加载同目录 .atlas 与纹理）";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn))
            {
                SpineImportOptions opts;
                opts.originX = static_cast<float>(canvasWidth_) * 0.5f;
                opts.originY = static_cast<float>(canvasHeight_) * 0.75f;
                opts.autoFitCanvas = false;
                opts.canvasWidth = static_cast<float>(canvasWidth_);
                opts.canvasHeight = static_cast<float>(canvasHeight_);
                const std::filesystem::path spineFilePath(fileBuf);
                SpineImportResult imported = ImportSpineAnyFile(spineFilePath, opts);
                if (imported.document.has_value())
                {
                    // 多皮肤工程（如 mix-and-match）若 default 皮肤视觉附件较少，自动激活最完整的皮肤（优先 full-skins/*）以便立即预览完整角色
                    RigDocument& importedDoc = *imported.document;
                    if (importedDoc.activeSkinNames.empty() && importedDoc.skins.size() > 1)
                    {
                        auto countVisual = [](const Skin& sk) -> std::size_t {
                            std::size_t n = 0;
                            for (const SkinEntry& e : sk.entries)
                            {
                                if (e.attachment.layerId != kNoLayer) ++n;
                            }
                            return n;
                        };
                        std::size_t defVisual = 0;
                        if (const Skin* defSk = FindSkin(importedDoc, "default"))
                        {
                            defVisual = countVisual(*defSk);
                        }
                        const Skin* bestSkin = nullptr;
                        std::size_t bestScore = 0;
                        for (const Skin& sk : importedDoc.skins)
                        {
                            if (sk.name == "default") continue;
                            const std::size_t vc = countVisual(sk);
                            const bool isFull = sk.name.rfind("full-skins/", 0) == 0 || sk.name.rfind("full/", 0) == 0;
                            const std::size_t score = vc + (isFull ? 1000u : 0u);
                            if (vc > 0 && score > bestScore)
                            {
                                bestScore = score;
                                bestSkin = &sk;
                            }
                        }
                        if (bestSkin != nullptr && defVisual * 2 < countVisual(*bestSkin))
                        {
                            importedDoc.activeSkinNames.push_back(bestSkin->name);
                        }
                    }
                    const bool hasSpineRig = !importedDoc.slots.empty() || !importedDoc.animations.empty();
                    Session().ReplaceDocumentFromBackup(std::move(importedDoc), "导入 Spine JSON");
                    if (hasSpineRig && Session().Mode() != EditorMode::Animate)
                    {
                        Session().SetMode(EditorMode::Animate);
                    }
                    const int skW = static_cast<int>(std::lround(imported.report.skeletonWidth));
                    const int skH = static_cast<int>(std::lround(imported.report.skeletonHeight));
                    if (skW > canvasWidth_ || skH > canvasHeight_)
                    {
                        oversizedIsSpine_ = true;
                        pendingOversizedSpinePath_ = spineFilePath;
                        oversizedImportedLayerIds_.clear();
                        oversizedImportW_ = skW;
                        oversizedImportH_ = skH;
                        openFitOversizedModal_ = true;
                    }
                    statusNotice_ = "已导入 Spine " + imported.report.spineVersion + "：" +
                                    std::to_string(imported.report.boneCount) + " 骨骼、" +
                                    std::to_string(imported.report.slotCount) + " 插槽、" +
                                    std::to_string(imported.report.skinCount) + " 皮肤、" +
                                    std::to_string(imported.report.textureCount) + " 图集切片、" +
                                    std::to_string(imported.report.animationCount) + " 段动画";
                    statusIsError_ = false;
                }
                else
                {
                    statusNotice_ = imported.errorMessage.empty() ? "导入 Spine JSON 失败" : imported.errorMessage;
                    statusIsError_ = true;
                }
            }
        }
        if (ImGui::MenuItem("导出 Spine 4.2 JSON..."))
        {
            wchar_t fileBuf[MAX_PATH] = L"export.json";
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"Spine JSON (*.json)\0*.json\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"json";
            ofn.lpstrTitle = L"导出 Spine 4.2 JSON";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn))
            {
                std::string exportErr;
                if (ExportSpineJsonFile(Session().Document(),
                                        std::filesystem::path(fileBuf),
                                        exportErr,
                                        static_cast<float>(canvasWidth_) * 0.5f,
                                        static_cast<float>(canvasHeight_) * 0.75f))
                {
                    statusNotice_ = "已导出 Spine 4.2 JSON。";
                    statusIsError_ = false;
                }
                else
                {
                    statusNotice_ = exportErr.empty() ? "导出 Spine JSON 失败" : exportErr;
                    statusIsError_ = true;
                }
            }
        }
        if (ImGui::MenuItem("导出 Spine 4.2 二进制 (.skel)..."))
        {
            wchar_t fileBuf[MAX_PATH] = L"export.skel";
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"Spine Binary (*.skel)\0*.skel\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"skel";
            ofn.lpstrTitle = L"导出 Spine 4.2 二进制 (.skel)";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn))
            {
                std::string exportErr;
                if (ExportSpineBinaryFile(Session().Document(),
                                          std::filesystem::path(fileBuf),
                                          exportErr,
                                          static_cast<float>(canvasWidth_) * 0.5f,
                                          static_cast<float>(canvasHeight_) * 0.75f))
                {
                    statusNotice_ = "已导出 Spine 4.2 二进制 (.skel)。";
                    statusIsError_ = false;
                }
                else
                {
                    statusNotice_ = exportErr.empty() ? "导出 Spine .skel 失败" : exportErr;
                    statusIsError_ = true;
                }
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("恢复崩溃备份..."))
        {
            RestoreCrashBackupViaDialog();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("保存", "Ctrl+S"))
        {
            savePending_ = true;
        }
        if (ImGui::MenuItem("关闭", "Esc"))
        {
            closePending_ = true;
        }
        ImGui::EndMenu();
    }

    if (mainMenu("编辑    "))
    {
        std::string undoText = "撤销";
        if (Session().CanUndo() && !Session().UndoLabel().empty())
        {
            undoText += "（";
            undoText += Session().UndoLabel();
            undoText += "）";
        }
        if (ImGui::MenuItem(undoText.c_str(), "Ctrl+Z", false, Session().CanUndo()))
        {
            StepHistory(false);
        }

        std::string redoText = "重做";
        if (Session().CanRedo() && !Session().RedoLabel().empty())
        {
            redoText += "（";
            redoText += Session().RedoLabel();
            redoText += "）";
        }
        if (ImGui::MenuItem(redoText.c_str(), "Ctrl+Y", false, Session().CanRedo()))
        {
            StepHistory(true);
        }

        ImGui::Separator();
        const bool isSetup = Session().Mode() == EditorMode::Setup;
        if (ImGui::MenuItem("切换到 Setup（绑定）模式", "Tab", isSetup))
        {
            SwitchMode(EditorMode::Setup);
        }
        if (ImGui::MenuItem("切换到 Animate（动画）模式", "Tab", !isSetup))
        {
            SwitchMode(EditorMode::Animate);
        }
        if (ImGui::MenuItem("重置姿态", nullptr, false, !isSetup))
        {
            Session().ResetPose();
            SyncDraftBoneFromSession();
        }
        ImGui::EndMenu();
    }

    if (mainMenu("视图    "))
    {
        if (ImGui::MenuItem("切换工作模式（人偶图钉 / 完整骨骼）..."))
        {
            showWorkspaceModePicker_ = true;
            openWorkspaceModePickerModal_ = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("文档设置"))
        {
            Session().Panels().inspector = true;
            selectedBoneIds_.clear();
            Session().SelectDocument();
        }
        ImGui::Separator();
        EditorPanelVisibility& panels = Session().Panels();
        ImGui::MenuItem("视口", nullptr, &panels.viewport);
        ImGui::MenuItem("层级", nullptr, &panels.hierarchy);
        ImGui::MenuItem("属性", nullptr, &panels.inspector);
        ImGui::MenuItem("时间线", nullptr, &panels.timeline);
        ImGui::Separator();
        if (ImGui::MenuItem("重置默认布局"))
        {
            Session().ResetPanelVisibility();
            resetLayoutRequested_ = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("适应画布", "F"))
        {
            FitViewportToCanvas();
        }
        if (ImGui::MenuItem("100% 缩放", "0"))
        {
            ResetViewportZoom100();
        }
        ImGui::MenuItem("显示网格", nullptr, &showGrid_);
        ImGui::MenuItem("显示透明棋盘格", nullptr, &showCheckerboard_);
        ImGui::MenuItem("显示画布边界", nullptr, &showCanvasOutline_);
        ImGui::MenuItem("显示骨骼", nullptr, &showBones_);
        ImGui::MenuItem("显示网格线框", nullptr, &showMeshes_);
        ImGui::MenuItem("显示权重", nullptr, &showWeightsOverlay_);
        if (ImGui::BeginMenu("变换坐标系"))
        {
            const char* spaces[] = {"本地", "父级", "世界"};
            for (int i = 0; i < IM_ARRAYSIZE(spaces); ++i)
            {
                if (ImGui::MenuItem(spaces[i], nullptr, static_cast<int>(gizmoSpace_) == i))
                {
                    gizmoSpace_ = static_cast<GizmoSpace>(i);
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(IsZoomed(hwnd_) ? "还原窗口" : "最大化窗口"))
        {
            ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
        }
        if (ImGui::MenuItem("最小化窗口"))
        {
            ShowWindow(hwnd_, SW_MINIMIZE);
        }
        ImGui::EndMenu();
    }

    if (mainMenu("帮助    "))
    {
        if (ImGui::MenuItem("报告问题 / 导出诊断包..."))
        {
            OpenDiagnosticReportDialog("ManualFeedback",
                                       "提交 RainDoll 问题反馈",
                                       "用户手动打开诊断与反馈窗口，可补充问题描述并导出诊断包。",
                                       false);
        }
        ImGui::EndMenu();
    }

    const float width = ImGui::GetWindowWidth();
    const float itemSpacing = ImGui::GetStyle().ItemSpacing.x;
    const float iconSize = ImGui::GetFrameHeight();
    const float modeWidth = width >= 1440.0f ? 112.0f : 91.0f;
    const float modesWidth = 2 * modeWidth + itemSpacing;
    const float commandWidth = ImGui::CalcTextSize("保存").x + 2 * ImGui::GetStyle().FramePadding.x + 4.0f;
    const float exportWidth = ImGui::CalcTextSize("导出    ").x + 2 * ImGui::GetStyle().FramePadding.x;
    const bool showHistoryButtons = width >= 780.0f;
    const float actionsWidth = 2 * commandWidth + exportWidth + 2 * itemSpacing +
                               (showHistoryButtons ? 2 * (iconSize + itemSpacing) : 0);
    const float actionStart = width - actionsWidth - 8.0f;
    const float preferredModeStart = std::min((width - modesWidth) * 0.5f, actionStart - modesWidth - itemSpacing);
    captionStart_ = static_cast<LONG>(ImGui::GetCursorPosX() + 8.0f);
    captionEnd_ = static_cast<LONG>(preferredModeStart - 8.0f);
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
    {
        captionEnd_ = captionStart_;
    }
    if (width >= 500.0f)
    {
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), preferredModeStart));
        if (IsPinOnlyMode())
        {
            if (ui::EmphasisButton("人偶图钉模式", {modesWidth, 0}, true))
            {
                showWorkspaceModePicker_ = true;
                openWorkspaceModePickerModal_ = true;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("当前为 AE 人偶图钉模式（点击可切换到完整骨骼模式）");
            }
        }
        else
        {
            const bool binding = Session().Mode() == EditorMode::Setup;
            if (ui::EmphasisButton("绑定", {modeWidth, 0}, binding))
            {
                SwitchMode(EditorMode::Setup);
            }
            if (ui::EmphasisButton("动画", {modeWidth, 0}, !binding))
            {
                SwitchMode(EditorMode::Animate);
            }
        }
    }

    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), actionStart));
    if (showHistoryButtons)
    {
        ImGui::BeginDisabled(!Session().CanUndo());
        if (ui::IconButton("##undo", "撤销 (Ctrl+Z)", ui::Icon::Undo, iconSize))
        {
            StepHistory(false);
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!Session().CanRedo());
        if (ui::IconButton("##redo", "重做 (Ctrl+Y)", ui::Icon::Redo, iconSize))
        {
            StepHistory(true);
        }
        ImGui::EndDisabled();
    }
    const bool openExport = ImGui::Button("导出    ");
    ui::DownChevron(ImGui::GetWindowDrawList(),
                    {ImGui::GetItemRectMax().x - 11.0f, ImGui::GetItemRectMin().y + iconSize * 0.5f});
    if (openExport)
    {
        const auto p = ImGui::GetItemRectMin();
        ImGui::SetNextWindowPos({p.x, ImGui::GetItemRectMax().y + 2.0f});
        ImGui::OpenPopup("##export-commands");
    }
    if (ImGui::BeginPopup("##export-commands"))
    {
        const bool busy = preRenderRunning_.load(std::memory_order_acquire) || pngExportThread_.joinable();
        if (ImGui::MenuItem("导出 PNG 序列...", nullptr, false, !busy))
        {
            StartPngExport();
        }
        if (ImGui::MenuItem("预渲染 PNG 序列缓存 (省空间)", nullptr, false, !busy))
        {
            StartPreRenderClip(render::FrameCacheFormat::PngSequence);
        }
        if (ImGui::MenuItem("预渲染 LZ4 极速缓存", nullptr, false, !busy))
        {
            StartPreRenderClip(render::FrameCacheFormat::Lz4);
        }
        ImGui::EndPopup();
    }
    if (ui::EmphasisButton("保存", {commandWidth, 0}, true))
    {
        savePending_ = true;
    }
    ImGui::SetItemTooltip("Ctrl+S");
    if (ImGui::Button("关闭", {commandWidth, 0}))
    {
        closePending_ = true;
    }
    ImGui::EndMainMenuBar();
    ImGui::PopFont();
    ImGui::PopStyleVar();
}

void EditorWindow::DrawStatusBar()
{
    const bool dirty = HasUnsavedChanges();
    const bool showNotice = !statusNotice_.empty() && !(dirty && statusNotice_ == "已保存。");
    const char* message = showNotice ? statusNotice_.c_str() : (dirty ? "有未保存修改" : "未修改");
    const ImVec4 muted = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    const ImVec4 color = statusIsError_ && showNotice ? ImVec4{0.99f, 0.55f, 0.49f, 1} :
                         (dirty ? ui::kAccent : muted);
    char timing[80]{};
    std::snprintf(timing, sizeof(timing), "%d × %d  /  %.3g fps", canvasWidth_, canvasHeight_, timelineFps_);
    const auto pos = ImGui::GetCursorScreenPos();
    const float available = ImGui::GetContentRegionAvail().x;
    const float infoWidth = ImGui::CalcTextSize(timing).x;
    const float messageWidth = std::max(10.0f, available - infoWidth - 16.0f);
    ImGui::PushClipRect(pos, {pos.x + messageWidth, pos.y + ImGui::GetTextLineHeight()}, true);
    ImGui::TextColored(color, "%s", message);
    ImGui::PopClipRect();
    if (ImGui::CalcTextSize(message).x > messageWidth && ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("%s", message);
    }
    ImGui::SameLine();
    ImGui::SetCursorScreenPos({pos.x + available - infoWidth, pos.y});
    ImGui::TextDisabled("%s", timing);
}

void EditorWindow::DrawViewportPanel()
{
    if (!Session().Panels().viewport)
    {
        return;
    }

    if (ImGui::Begin(kPanelViewport, nullptr, ImGuiWindowFlags_NoTitleBar))
    {
        const bool vpIsSetup = Session().Mode() == EditorMode::Setup;
        PanelHeading("视口", ImGui::GetContentRegionAvail().x - 86.0f);
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
        char zoom[32]{};
        std::snprintf(zoom, sizeof(zoom), "%d%%", static_cast<int>(std::round(camera_.Zoom() * 100.0f)));
        ImGui::SetNextItemWidth(78.0f);
        if (ImGui::BeginCombo("##viewport-zoom", zoom))
        {
            if (ImGui::Selectable("适应画布 (F)"))
            {
                FitViewportToCanvas();
            }
            if (ImGui::Selectable("100% (0)"))
            {
                ResetViewportZoom100();
            }
            ImGui::Separator();
            ImGui::MenuItem("骨骼", nullptr, &showBones_);
            ImGui::MenuItem("网格线框", nullptr, &showMeshes_);
            ImGui::MenuItem("权重", nullptr, &showWeightsOverlay_);
            ImGui::MenuItem("参考网格", nullptr, &showGrid_);
            ImGui::MenuItem("透明棋盘格", nullptr, &showCheckerboard_);
            ImGui::MenuItem("画布边界", nullptr, &showCanvasOutline_);
            ImGui::MenuItem("洋葱皮 (前后帧残影)", nullptr, &showOnionSkin_);
            ImGui::EndCombo();
        }

        // Spine 风格：当处于「编辑网格」模式时，在视口顶部显示专属网格编辑工具条
        const bool showMeshSubBar = editingMeshVertices_ && Session().Selection().kind == SelectionKind::Mesh &&
                                    Session().Selection().index < Session().Document().meshes.size();
        const bool showWeightSubBar = !showMeshSubBar && editingWeights_ &&
                                      Session().Selection().kind == SelectionKind::Mesh &&
                                      Session().Selection().index < Session().Document().meshes.size();
        if (showMeshSubBar)
        {
            ImGui::Separator();
            const std::size_t editMeshIdx = Session().Selection().index;
            const LayerId editLayerId = Session().Document().meshes[editMeshIdx].layerId;
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.30f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.66f, 0.38f, 1.0f));
            if (ImGui::SmallButton("完成编辑 (Esc)"))
            {
                FinishBoneBindPickMode();
                editingMeshVertices_ = false;
                draggingMeshVertex_ = false;
            }
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "编辑网格:");
            auto meshSubBtn = [&](const char* label, MeshEditSubTool sub) {
                ImGui::SameLine(0.0f, 4.0f);
                const bool active = (!weightBindPickMode_ && meshEditTool_ == sub);
                if (active)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.45f, 0.14f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.52f, 0.20f, 1.0f));
                }
                if (ImGui::SmallButton(label))
                {
                    FinishBoneBindPickMode();
                    meshEditTool_ = sub;
                }
                if (active)
                {
                    ImGui::PopStyleColor(2);
                }
            };
            meshSubBtn("修改", MeshEditSubTool::Modify);
            meshSubBtn("创建", MeshEditSubTool::Create);
            meshSubBtn("删除", MeshEditSubTool::Delete);

            if (editLayerId != kNoLayer)
            {
                ImGui::SameLine(0.0f, 10.0f);
                const bool traceOpenHere = (meshTraceDialogOpen_ && meshTraceLayerId_ == editLayerId);
                if (traceOpenHere)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.45f, 0.14f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.52f, 0.20f, 1.0f));
                }
                if (ImGui::SmallButton("描绘 (Trace)..."))
                {
                    if (traceOpenHere)
                    {
                        CloseMeshTraceDialog();
                    }
                    else
                    {
                        OpenMeshTraceDialog(editLayerId);
                    }
                }
                if (traceOpenHere)
                {
                    ImGui::PopStyleColor(2);
                }
                ImGui::SameLine(0.0f, 4.0f);
                if (ImGui::SmallButton("重置矩形 (Reset)"))
                {
                    CloseMeshTraceDialog();
                    Session().ResetMeshToQuadForLayer(editLayerId);
                }
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::SmallButton("生成内部点 (Generate)"))
            {
                Session().GenerateInteriorMeshVertices(editMeshIdx, meshGenParams_.interiorGridSpacingPx);
            }

            const auto meshBoundBones = GetBoundBonesForMesh(editMeshIdx);
            ImGui::SameLine(0.0f, 8.0f);
            if (weightBindPickMode_)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.82f, 0.52f, 0.16f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.60f, 0.22f, 1.0f));
            }
            if (ImGui::SmallButton(weightBindPickMode_ ? "绑定骨骼中..." : "绑定骨骼 (Bind)"))
            {
                if (weightBindPickMode_)
                {
                    FinishBoneBindPickMode();
                }
                else
                {
                    weightBindPickMode_ = true;
                }
            }
            if (weightBindPickMode_)
            {
                ImGui::PopStyleColor(2);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Spine 式绑骨：左键点选/框选骨骼绑定或解绑（Alt+左键含全部子骨），右键或 Esc 完成并自动计算初始权重");
            }
            if (!meshBoundBones.empty())
            {
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextDisabled("已绑 %zu", meshBoundBones.size());
            }
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::BeginDisabled(meshBoundBones.empty());
            if (!meshBoundBones.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.56f, 0.62f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.66f, 0.72f, 1.0f));
            }
            if (ImGui::SmallButton("自动权重 (Auto)"))
            {
                AutoWeightBoundBonesForMesh(editMeshIdx);
            }
            if (!meshBoundBones.empty())
            {
                ImGui::PopStyleColor(2);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                ImGui::SetTooltip(meshBoundBones.empty() ? "请先用「绑定骨骼 (Bind)」点选或框选要绑定的骨骼"
                                                         : "按当前已绑定的骨骼自动计算蒙皮权重");
            }
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::SmallButton("编辑权重"))
            {
                EnterWeightEditMode(editMeshIdx);
            }
            if (!selectedMeshVertices_.empty())
            {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.92f, 0.35f, 1.0f),
                                   "已选 %zu 个顶点",
                                   selectedMeshVertices_.size());
            }
        }
        else if (showWeightSubBar)
        {
            ImGui::Separator();
            const std::size_t editMeshIdx = Session().Selection().index;
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.30f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.66f, 0.38f, 1.0f));
            if (ImGui::SmallButton("完成编辑 (Esc)"))
            {
                FinishBoneBindPickMode();
                editingWeights_ = false;
                paintingWeightsDrag_ = false;
            }
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.32f, 0.85f, 0.96f, 1.0f), "编辑权重:");
            auto brushBtn = [&](const char* label, WeightBrushMode mode) {
                ImGui::SameLine(0.0f, 4.0f);
                const bool active = (!weightBindPickMode_ && !weightSelectSubMode_ && weightBrushMode_ == mode);
                if (active)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.78f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.65f, 0.88f, 1.0f));
                }
                if (ImGui::SmallButton(label))
                {
                    FinishBoneBindPickMode();
                    weightSelectSubMode_ = false;
                    weightBrushMode_ = mode;
                }
                if (active)
                {
                    ImGui::PopStyleColor(2);
                }
            };
            brushBtn("叠加", WeightBrushMode::Add);
            brushBtn("减去", WeightBrushMode::Subtract);
            brushBtn("替换", WeightBrushMode::Replace);
            brushBtn("平滑", WeightBrushMode::Smooth);

            ImGui::SameLine(0.0f, 6.0f);
            if (weightSelectSubMode_)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ui::kAccentSurface);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::kAccentHover);
            }
            if (ImGui::SmallButton("框选顶点"))
            {
                weightSelectSubMode_ = !weightSelectSubMode_;
                if (weightSelectSubMode_)
                {
                    FinishBoneBindPickMode();
                }
            }
            if (weightSelectSubMode_)
            {
                ImGui::PopStyleColor(2);
            }

            const auto weightBoundBones = GetBoundBonesForMesh(editMeshIdx);
            ImGui::SameLine(0.0f, 8.0f);
            if (weightBindPickMode_)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.82f, 0.52f, 0.16f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.60f, 0.22f, 1.0f));
            }
            if (ImGui::SmallButton(weightBindPickMode_ ? "绑定骨骼中..." : "点选骨骼绑定"))
            {
                if (weightBindPickMode_)
                {
                    FinishBoneBindPickMode();
                }
                else
                {
                    weightBindPickMode_ = true;
                }
            }
            if (weightBindPickMode_)
            {
                ImGui::PopStyleColor(2);
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Spine 式绑骨：左键点选/框选骨骼绑定或解绑（Alt+左键含全部子骨），右键或 Esc 完成并自动计算初始权重");
            }
            if (!weightBoundBones.empty())
            {
                ImGui::SameLine(0.0f, 4.0f);
                ImGui::TextDisabled("已绑 %zu", weightBoundBones.size());
            }
            ImGui::SameLine(0.0f, 4.0f);
            ImGui::BeginDisabled(weightBoundBones.empty());
            if (!weightBoundBones.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.56f, 0.62f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.66f, 0.72f, 1.0f));
            }
            if (ImGui::SmallButton("自动权重 (Auto)"))
            {
                AutoWeightBoundBonesForMesh(editMeshIdx);
            }
            if (!weightBoundBones.empty())
            {
                ImGui::PopStyleColor(2);
            }
            ImGui::EndDisabled();

            // 第二行：笔刷参数、视图切换与自动权重
            ImGui::SetNextItemWidth(76.0f);
            ImGui::DragFloat("半径##wb", &weightBrushRadius_, 1.0f, 8.0f, 400.0f, "%.0fpx");
            ImGui::SameLine(0.0f, 8.0f);
            float strPct = weightBrushStrength_ * 100.0f;
            ImGui::SetNextItemWidth(64.0f);
            if (ImGui::DragFloat("强度##wb", &strPct, 1.0f, 2.0f, 100.0f, "%.0f%%"))
            {
                weightBrushStrength_ = std::clamp(strPct / 100.0f, 0.02f, 1.0f);
            }

            ImGui::SameLine(0.0f, 8.0f);
            ImGui::Checkbox("饼图", &showWeightPies_);
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::Checkbox("叠加", &showWeightSurfaceOverlay_);

            ImGui::SameLine(0.0f, 8.0f);
            const bool isPie = (weightViewMode_ == WeightViewMode::PieMultiBone);
            if (ImGui::SmallButton(isPie ? "模式: 多骨" : "模式: 热力图"))
            {
                weightViewMode_ = isPie ? WeightViewMode::Heatmap : WeightViewMode::PieMultiBone;
            }

            ImGui::SameLine(0.0f, 8.0f);
            DrawAutoBindButton(Session().Document().meshes[editMeshIdx].layerId, true);
            ImGui::SameLine(0.0f, 4.0f);
            if (ImGui::SmallButton("平滑全部"))
            {
                Session().SmoothMeshWeights(editMeshIdx, 0.5f);
            }
        }
        else if (IsPinOnlyMode() ||
                 (editingPins_ && Session().Mode() == EditorMode::Setup &&
                  editingPinMeshIndex_ < Session().Document().meshes.size()))
        {
            const bool pinOnly = IsPinOnlyMode();
            ImGui::Separator();
            if (!pinOnly)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.30f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.66f, 0.38f, 1.0f));
                if (ImGui::SmallButton("完成编辑 (Esc)"))
                {
                    editingPins_ = false;
                    paintingPinBrush_ = false;
                    draggingPin_ = false;
                }
                ImGui::PopStyleColor(2);
                ImGui::SameLine(0.0f, 8.0f);
            }
            ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.24f, 1.0f), pinOnly ? "人偶图钉:" : "编辑图钉:");
            auto pinToolBtn = [&](const char* label, PinSubTool sub) {
                ImGui::SameLine(0.0f, 4.0f);
                const bool active = (pinSubTool_ == sub);
                if (active)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.82f, 0.56f, 0.14f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.65f, 0.22f, 1.0f));
                }
                if (ImGui::SmallButton(label))
                {
                    pinSubTool_ = sub;
                }
                if (active)
                {
                    ImGui::PopStyleColor(2);
                }
            };
            pinToolBtn("位置图钉", PinSubTool::PlacePosition);
            pinToolBtn("旋转图钉", PinSubTool::PlaceRotate);
            pinToolBtn("缩放图钉", PinSubTool::PlaceScale);
            pinToolBtn("旋缩图钉", PinSubTool::PlaceBend);
            pinToolBtn("固定图钉", PinSubTool::PlaceStarch);
            if (!pinOnly)
            {
                pinToolBtn("固定刷", PinSubTool::PaintStarch);
                pinToolBtn("重叠刷", PinSubTool::PaintOverlap);
            }
            pinToolBtn("选择/移动", PinSubTool::Select);
            if (pinOnly)
            {
                ImGui::SameLine(0.0f, 10.0f);
                ImGui::Checkbox("显示网格##pinonly-mesh", &showMeshes_);
            }

            if (pinSubTool_ == PinSubTool::PaintStarch || pinSubTool_ == PinSubTool::PaintOverlap)
            {
                ImGui::SetNextItemWidth(76.0f);
                ImGui::DragFloat("半径##pb", &pinBrushRadius_, 1.0f, 8.0f, 400.0f, "%.0fpx");
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::SetNextItemWidth(76.0f);
                const bool isOverlap = (pinSubTool_ == PinSubTool::PaintOverlap);
                ImGui::DragFloat(isOverlap ? "深度##pb" : "刚度##pb",
                                 &pinBrushStrength_,
                                 0.1f,
                                 isOverlap ? -20.0f : 0.2f,
                                 30.0f,
                                 "%.1f");
                ImGui::SameLine(0.0f, 8.0f);
                ImGui::Checkbox("擦除##pb", &pinBrushErase_);
            }
        }
        ImGui::Separator();

        const auto start = ImGui::GetCursorScreenPos();
        const auto region = ImGui::GetContentRegionAvail();
        const bool showBoneRail = !IsPinOnlyMode();
        const float railWidth = showBoneRail ? 39.0f : 0.0f;
        const float statusBarHeight = 0.0f;
        const ImVec2 size(std::max(1.0f, region.x - railWidth), std::max(1.0f, region.y - statusBarHeight));
        const ImVec2 origin(start.x + railWidth, start.y);
        if (showBoneRail)
        {
            auto* rail = ImGui::GetWindowDrawList();
            const float railHeight = vpIsSetup ? 166.0f : 133.0f;
            rail->AddRectFilled({start.x, start.y + 2.0f}, {origin.x - 6.0f, start.y + railHeight},
                                IM_COL32(37, 39, 40, 255), 4.0f);
            rail->AddRect({start.x, start.y + 2.0f}, {origin.x - 6.0f, start.y + railHeight},
                          IM_COL32(58, 61, 61, 255), 4.0f);
            ImGui::SetCursorScreenPos({start.x + 2.0f, start.y + 3.0f});
            auto toolButton = [&](const char* id, const char* label, ViewportTool tool, ui::Icon icon) {
                if (ui::IconButton(id, label, icon, 29.0f, Session().Tool() == tool))
                {
                    editingMeshVertices_ = false;
                    editingWeights_ = false;
                    weightBindPickMode_ = false;
                    Session().SetTool(tool);
                }
                const float nextY = ImGui::GetItemRectMax().y + 4.0f;
                ImGui::SetCursorScreenPos({start.x + 2.0f, nextY});
            };
            toolButton("##select", "选择 (V)", ViewportTool::Select, ui::Icon::Select);
            if (vpIsSetup)
            {
                toolButton("##bone", "创建骨骼 (N)", ViewportTool::CreateBone, ui::Icon::Bone);
            }
            toolButton("##move", "移动 (W)", ViewportTool::Translate, ui::Icon::Move);
            toolButton("##rotate", "旋转 (E)", ViewportTool::Rotate, ui::Icon::Rotate);
            toolButton("##scale", "缩放 (R)", ViewportTool::Scale, ui::Icon::Scale);
        }
        ImGui::SetCursorScreenPos(origin);
        const bool viewportResized = size.x != lastViewportSize_.x || size.y != lastViewportSize_.y;
        lastViewportSize_ = size;

        if (cameraFollowsCanvasFit_ && viewportResized)
        {
            FitViewportToCanvas();
        }

        // 用 InvisibleButton 捕获画布交互，避免在视口里拖动时误拖窗口。
        ImGui::InvisibleButton("##viewport-canvas",
                               size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle |
                                   ImGuiButtonFlags_MouseButtonRight);
        const bool hovered = ImGui::IsItemHovered();
        const ImGuiIO& io = ImGui::GetIO();

        // 实时记录鼠标对应的画布坐标。
        if (hovered)
        {
            const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
            mouseCanvasPos_ = camera_.ViewportToCanvas(localMouse, size.x, size.y);
            hasMouseCanvasPos_ = true;
        }
        else
        {
            hasMouseCanvasPos_ = false;
        }

        // 平移：中键拖动，或空格 + 左键拖动。
        const bool spaceHeld = ImGui::IsKeyDown(ImGuiKey_Space) && !io.WantTextInput;
        const bool panTrigger =
            (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) ||
            (hovered && spaceHeld && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
        if (panTrigger)
        {
            isPanning_ = true;
            if (spaceHeld)
            {
                spaceUsedForPan_ = true;
            }
        }
        if (isPanning_)
        {
            const bool stillDown =
                ImGui::IsMouseDown(ImGuiMouseButton_Middle) || (spaceHeld && ImGui::IsMouseDown(ImGuiMouseButton_Left));
            if (!stillDown)
            {
                isPanning_ = false;
            }
            else
            {
                cameraFollowsCanvasFit_ = false;
                camera_.PanByScreenDelta(Vec2{io.MouseDelta.x, io.MouseDelta.y});
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
        }
        else if (hovered && spaceHeld)
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }

        // 滚轮缩放（以鼠标指针为中心）。
        if (hovered && std::fabs(io.MouseWheel) > 1e-4f)
        {
            const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
            const float factor = std::pow(1.15f, io.MouseWheel);
            cameraFollowsCanvasFit_ = false;
            camera_.ZoomAtViewportPoint(factor, localMouse, size.x, size.y);
        }

        // 计算当前骨骼姿态与世界矩阵（Setup 模式用绑定姿态；Animate 模式叠加 currentPose 与 IK 约束并实时蒙皮）。
        // 无草稿覆盖时直接复用 srcDoc，避免每帧深拷贝网格与动画轨道导致多选骨骼时掉帧。
        const bool isAnimateMode = (Session().Mode() == EditorMode::Animate);
        const RigDocument& srcDoc = Session().Document();
        const bool hasDraftSway = draftSway_ && Session().Selection().kind == SelectionKind::SwayConstraint &&
                                  draftSway_->id == Session().Selection().swayId &&
                                  draftSwayGeneration_ == Session().DocumentGeneration();
        const bool hasDraftPhysics = draftPhysics_ && Session().Selection().kind == SelectionKind::Bone &&
                                     draftPhysics_->boneId == Session().Selection().boneId &&
                                     draftPhysicsGeneration_ == Session().DocumentGeneration();
        const bool hasDraftPhysicsGlobals = draftPhysicsGlobals_ &&
                                            draftPhysicsGlobalsGeneration_ == Session().DocumentGeneration() &&
                                            srcDoc.physicsGlobals != *draftPhysicsGlobals_;
        bool hasDraftBoneOverride = false;
        if (draftBoneId_ != kNoBone)
        {
            if (transformingBoneDrag_)
            {
                hasDraftBoneOverride = true;
            }
            else if (const Bone* sb = Session().FindBone(draftBoneId_))
            {
                if (sb->length != draftBoneLength_)
                {
                    hasDraftBoneOverride = true;
                }
                else if (!isAnimateMode)
                {
                    hasDraftBoneOverride =
                        (sb->bindTransform.translation.x != draftBoneTransform_.translation.x ||
                         sb->bindTransform.translation.y != draftBoneTransform_.translation.y ||
                         sb->bindTransform.rotationRadians != draftBoneTransform_.rotationRadians ||
                         sb->bindTransform.scale.x != draftBoneTransform_.scale.x ||
                         sb->bindTransform.scale.y != draftBoneTransform_.scale.y ||
                         sb->bindTransform.shearRadians.x != draftBoneTransform_.shearRadians.x ||
                         sb->bindTransform.shearRadians.y != draftBoneTransform_.shearRadians.y);
                }
            }
        }
        const bool needsPreviewCopy = hasDraftSway || hasDraftPhysics || hasDraftPhysicsGlobals ||
                                      hasDraftBoneOverride || (draggingIkTarget_ && draggingIkId_ != 0);
        RigDocument previewDocOwned;
        bool hasOwnedPreviewDoc = false;
        auto ensurePreviewDocOwned = [&]() -> RigDocument& {
            if (!hasOwnedPreviewDoc)
            {
                previewDocOwned.version = srcDoc.version;
                previewDocOwned.color = srcDoc.color;
                previewDocOwned.bones = srcDoc.bones;
                previewDocOwned.meshes = srcDoc.meshes;
                previewDocOwned.animations = srcDoc.animations;
                previewDocOwned.ikConstraints = srcDoc.ikConstraints;
                previewDocOwned.currentPose = srcDoc.currentPose;
                previewDocOwned.activeAnimationIndex = srcDoc.activeAnimationIndex;
                previewDocOwned.loopAnimation = srcDoc.loopAnimation;
                previewDocOwned.swayConstraints = srcDoc.swayConstraints;
                previewDocOwned.physicsConstraints = srcDoc.physicsConstraints;
                previewDocOwned.physicsCaches = srcDoc.physicsCaches;
                previewDocOwned.physicsGlobals = srcDoc.physicsGlobals;
                previewDocOwned.constraintOrder = srcDoc.constraintOrder;
                previewDocOwned.pinPhysicsCaches = srcDoc.pinPhysicsCaches;
                previewDocOwned.slots = srcDoc.slots;
                previewDocOwned.skins = srcDoc.skins;
                previewDocOwned.activeSkinNames = srcDoc.activeSkinNames;
                previewDocOwned.transformConstraints = srcDoc.transformConstraints;
                previewDocOwned.pathConstraints = srcDoc.pathConstraints;
                previewDocOwned.events = srcDoc.events;
                hasOwnedPreviewDoc = true;
            }
            return previewDocOwned;
        };
        bool draftSwayChangesDriver = false;
        bool draftPhysicsChanged = false;
        if (needsPreviewCopy)
        {
            ensurePreviewDocOwned();
            if (hasDraftSway)
            {
                auto sway = std::ranges::find(previewDocOwned.swayConstraints, draftSway_->id, &SwayConstraint::id);
                if (sway != previewDocOwned.swayConstraints.end() && *sway != *draftSway_)
                {
                    *sway = *draftSway_;
                    previewDocOwned.physicsCaches.clear();
                    draftSwayChangesDriver = true;
                }
            }
            if (hasDraftPhysics)
            {
                auto physics = std::ranges::find(
                    previewDocOwned.physicsConstraints, draftPhysics_->boneId, &PhysicsConstraint::boneId);
                if (physics != previewDocOwned.physicsConstraints.end() && *physics != *draftPhysics_)
                {
                    *physics = *draftPhysics_;
                    previewDocOwned.physicsCaches.clear();
                    draftPhysicsChanged = true;
                }
            }
            if (hasDraftPhysicsGlobals)
            {
                previewDocOwned.physicsGlobals = *draftPhysicsGlobals_;
                previewDocOwned.physicsCaches.clear();
                draftPhysicsChanged = true;
            }
            if (hasDraftBoneOverride && draftBoneId_ != kNoBone)
            {
                for (Bone& b : previewDocOwned.bones)
                {
                    if (b.id == draftBoneId_)
                    {
                        b.length = draftBoneLength_;
                        if (!isAnimateMode)
                        {
                            b.bindTransform = draftBoneTransform_;
                        }
                        break;
                    }
                }
                if (isAnimateMode)
                {
                    bool foundPose = false;
                    for (BonePose& p : previewDocOwned.currentPose)
                    {
                        if (p.boneId == draftBoneId_)
                        {
                            p.localTransform = draftBoneTransform_;
                            foundPose = true;
                            break;
                        }
                    }
                    if (!foundPose)
                    {
                        previewDocOwned.currentPose.push_back(BonePose{draftBoneId_, draftBoneTransform_});
                    }
                }
            }
            if (draggingIkTarget_ && draggingIkId_ != 0)
            {
                for (IkConstraint& ik : previewDocOwned.ikConstraints)
                {
                    if (ik.id == draggingIkId_)
                    {
                        ik.targetPosition = draftIkTargetPos_;
                        break;
                    }
                }
            }
        }
        const RigDocument& previewDoc = hasOwnedPreviewDoc ? previewDocOwned : srcDoc;

        // 仅按值拷贝极小的 bones 列表（每根骨骼 80 字节），确保帧内增删网格/图钉/骨骼导致 DocumentHistory 扩容时绝不悬垂。
        const std::vector<Bone> previewBones = previewDoc.bones;
        const auto activeClipOpt = isAnimateMode ? ActiveClipIndex() : std::nullopt;
        const AnimationPlayback playbackMode =
            (isPlaying_ && loopPlayback_) ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
        const bool allowPoseOverrides =
            transformingBoneDrag_ ||
            (!isPlaying_ && !scrubbingTimeline_ &&
             (poseOverrideTimeSeconds_ < 0.0 || std::fabs(currentTimeSeconds_ - poseOverrideTimeSeconds_) <= 1e-3));
        auto livePose =
            isAnimateMode
                ? EvaluateDocumentPoseAtTime(
                      previewDoc, activeClipOpt, currentTimeSeconds_, playbackMode,
                      allowPoseOverrides, true, /*applyPhysics=*/false)
                : EvaluateDocumentPose(previewDoc, false);
        bool usePhysicsCache = false;
        if (isAnimateMode && !previewDoc.physicsConstraints.empty())
        {
            const bool draggingPhysicsDriver = transformingBoneDrag_ || draggingIkTarget_;
            const bool cacheInvalidated =
                previewPhysicsGeneration_ != Session().DocumentGeneration() || previewPhysicsLoop_ != loopPlayback_;
            const bool seekingPhysics = scrubbingTimeline_ ||
                (!draggingPhysicsDriver && !isPlaying_ && !livePhysicsPlaying_ &&
                 (currentTimeSeconds_ != livePhysicsTime_ || cacheInvalidated));
            const auto* cache = activeClipOpt && !draftSwayChangesDriver && !draftPhysicsChanged
                ? ResolvePhysicsPreview(ensurePreviewDocOwned(), *activeClipOpt, seekingPhysics) : nullptr;
            const bool usingLivePhysics = UpdateLivePhysics(previewDoc, livePose, isPlaying_ && !cache);
            if (!usingLivePhysics && cache)
            {
                std::unordered_map<BoneId, std::size_t> boneIndices;
                boneIndices.reserve(previewBones.size());
                for (std::size_t i = 0; i < previewBones.size(); ++i)
                {
                    boneIndices.emplace(previewBones[i].id, i);
                }
                ApplyCachedPhysics(*cache, currentTimeSeconds_, playbackMode, boneIndices, livePose);
                usePhysicsCache = true;
            }
        }
        else
        {
            livePhysics_.reset();
            livePhysicsRecovering_ = 0.0;
            livePhysicsPlaying_ = false;
        }
        const auto worldMatsOpt = SolveBoneWorldTransforms(previewBones, livePose);
        const auto skinPaletteOpt = isAnimateMode ? BuildSkinningPalette(previewBones, livePose) : std::nullopt;
        if (isAnimateMode && activeClipOpt.has_value())
        {
            bool anyPinPhysics = false;
            for (const Mesh& m : previewDoc.meshes)
            {
                for (const Pin& p : m.pins)
                {
                    if (p.enabled && p.physics.enabled)
                    {
                        anyPinPhysics = true;
                        break;
                    }
                }
                if (anyPinPhysics)
                {
                    break;
                }
            }
            if (anyPinPhysics)
            {
                ResolvePinPhysicsPreview(ensurePreviewDocOwned(), *activeClipOpt);
            }
        }

        auto boneOriginAndTipScreen = [&](std::size_t idx) -> std::pair<ImVec2, ImVec2> {
            const glm::dmat3& m = (*worldMatsOpt)[idx];
            const Vec2 oCanvas{static_cast<float>(m[2][0]), static_cast<float>(m[2][1])};
            const glm::dvec3 tipWorld = m * glm::dvec3(static_cast<double>(previewBones[idx].length), 0.0, 1.0);
            const Vec2 tCanvas{static_cast<float>(tipWorld.x), static_cast<float>(tipWorld.y)};
            const Vec2 oVp = camera_.CanvasToViewport(oCanvas, size.x, size.y);
            const Vec2 tVp = camera_.CanvasToViewport(tCanvas, size.x, size.y);
            return {ImVec2(origin.x + oVp.x, origin.y + oVp.y), ImVec2(origin.x + tVp.x, origin.y + tVp.y)};
        };

        // 计算当前选中骨骼的 Gizmo 屏幕原点与 X/Y 单位轴方向
        bool hasSelectedBoneGizmo = false;
        std::size_t selectedBoneIdx = previewBones.size();
        ImVec2 gizmoOriginScr(0.0f, 0.0f);
        ImVec2 gizmoAxisXDir(1.0f, 0.0f);
        ImVec2 gizmoAxisYDir(0.0f, 1.0f);
        constexpr float kGizmoAxisLen = 68.0f;
        constexpr float kGizmoRotateRadius = 64.0f;
        constexpr float kGizmoCenterHalf = 9.0f;

        if (showBones_ && worldMatsOpt.has_value() && Session().Selection().kind == SelectionKind::Bone)
        {
            const BoneId selId = Session().Selection().boneId;
            for (std::size_t i = 0; i < previewBones.size(); ++i)
            {
                if (previewBones[i].id == selId)
                {
                    selectedBoneIdx = i;
                    hasSelectedBoneGizmo = true;
                    break;
                }
            }
            if (hasSelectedBoneGizmo)
            {
                const glm::dmat3& bm = (*worldMatsOpt)[selectedBoneIdx];
                const Vec2 oCanvas{static_cast<float>(bm[2][0]), static_cast<float>(bm[2][1])};
                const Vec2 oVp = camera_.CanvasToViewport(oCanvas, size.x, size.y);
                gizmoOriginScr = ImVec2(origin.x + oVp.x, origin.y + oVp.y);

                if (gizmoSpace_ == GizmoSpace::Local || Session().Tool() == ViewportTool::Scale)
                {
                    const float axLen = static_cast<float>(std::hypot(bm[0][0], bm[0][1]));
                    const float ayLen = static_cast<float>(std::hypot(bm[1][0], bm[1][1]));
                    if (axLen > 1e-5f)
                    {
                        gizmoAxisXDir = ImVec2(static_cast<float>(bm[0][0]) / axLen, static_cast<float>(bm[0][1]) / axLen);
                    }
                    if (ayLen > 1e-5f)
                    {
                        gizmoAxisYDir = ImVec2(static_cast<float>(bm[1][0]) / ayLen, static_cast<float>(bm[1][1]) / ayLen);
                    }
                }
                else if (gizmoSpace_ == GizmoSpace::Parent)
                {
                    const BoneId pid = previewBones[selectedBoneIdx].parentId;
                    if (pid != kNoBone)
                    {
                        for (std::size_t pi = 0; pi < previewBones.size(); ++pi)
                        {
                            if (previewBones[pi].id == pid)
                            {
                                const glm::dmat3& pm = (*worldMatsOpt)[pi];
                                const float axLen = static_cast<float>(std::hypot(pm[0][0], pm[0][1]));
                                const float ayLen = static_cast<float>(std::hypot(pm[1][0], pm[1][1]));
                                if (axLen > 1e-5f)
                                {
                                    gizmoAxisXDir = ImVec2(static_cast<float>(pm[0][0]) / axLen,
                                                           static_cast<float>(pm[0][1]) / axLen);
                                }
                                if (ayLen > 1e-5f)
                                {
                                    gizmoAxisYDir = ImVec2(static_cast<float>(pm[1][0]) / ayLen,
                                                           static_cast<float>(pm[1][1]) / ayLen);
                                }
                                break;
                            }
                        }
                    }
                }
            }
        }

        // Gizmo 悬停命中检测（优先于骨骼选择命中，确保拖拽轴手柄时不会误选别的骨骼）
        hoveredGizmoAxis_ = GizmoAxis::None;
        if (hovered && hasSelectedBoneGizmo && !isPanning_ && !creatingBoneDrag_ && !transformingBoneDrag_)
        {
            const ViewportTool tool = Session().Tool();
            const ImVec2 mp = io.MousePos;
            const float distToCenter = std::hypot(mp.x - gizmoOriginScr.x, mp.y - gizmoOriginScr.y);

            if (tool == ViewportTool::Translate || tool == ViewportTool::Scale)
            {
                const ImVec2 xTip(gizmoOriginScr.x + gizmoAxisXDir.x * kGizmoAxisLen,
                                  gizmoOriginScr.y + gizmoAxisXDir.y * kGizmoAxisLen);
                const ImVec2 yTip(gizmoOriginScr.x + gizmoAxisYDir.x * kGizmoAxisLen,
                                  gizmoOriginScr.y + gizmoAxisYDir.y * kGizmoAxisLen);
                const float dX = DistancePointToSegment(mp, gizmoOriginScr, xTip);
                const float dY = DistancePointToSegment(mp, gizmoOriginScr, yTip);

                if (distToCenter <= kGizmoCenterHalf + 5.0f)
                {
                    hoveredGizmoAxis_ = GizmoAxis::XY;
                }
                else if (dX <= 11.0f && dX <= dY)
                {
                    hoveredGizmoAxis_ = GizmoAxis::X;
                }
                else if (dY <= 11.0f)
                {
                    hoveredGizmoAxis_ = GizmoAxis::Y;
                }
            }
            else if (tool == ViewportTool::Rotate)
            {
                if (std::fabs(distToCenter - kGizmoRotateRadius) <= 12.0f)
                {
                    hoveredGizmoAxis_ = GizmoAxis::Rotate;
                }
            }
        }

        // 查找鼠标悬停的骨骼（用于高亮与点击选中；按住 Alt 或 Shift 时优先命中骨骼以便多选/选子孙）。
        const bool shiftHeldVp = IsShiftHeld(io);
        const bool altHeldVp = IsAltHeld(io);
        BoneId hoveredBoneId = kNoBone;
        if (hovered && showBones_ && worldMatsOpt.has_value() &&
            (hoveredGizmoAxis_ == GizmoAxis::None || shiftHeldVp || altHeldVp) &&
            !isPanning_ && !creatingBoneDrag_ && !transformingBoneDrag_)
        {
            float bestDist = 14.0f;
            for (std::size_t i = 0; i < previewBones.size(); ++i)
            {
                const auto [oScr, tScr] = boneOriginAndTipScreen(i);
                const float dist = DistancePointToSegment(io.MousePos, oScr, tScr);
                if (dist < bestDist)
                {
                    bestDist = dist;
                    hoveredBoneId = previewBones[i].id;
                }
            }
        }

        // 视口 Spine 风格点选/框选绑定骨骼（编辑网格或编辑权重下开启「绑定骨骼」时优先接管骨骼拾取）
        const bool meshEditActive = editingMeshVertices_ && Session().Selection().kind == SelectionKind::Mesh &&
                                    Session().Selection().index < Session().Document().meshes.size();
        const bool bindPickActive = weightBindPickMode_ && Session().Selection().kind == SelectionKind::Mesh &&
                                    Session().Selection().index < Session().Document().meshes.size();
        if (bindPickActive && hovered && !isPanning_ && !spaceHeld)
        {
            const std::size_t meshIdx = Session().Selection().index;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            {
                FinishBoneBindPickMode();
            }
            else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                if (hoveredBoneId != kNoBone)
                {
                    ToggleBindBoneToMeshUi(meshIdx, hoveredBoneId, altHeldVp, false);
                }
                else
                {
                    vpBoxSelectMode_ = 4;
                    vpBoxStart_ = io.MousePos;
                    vpBoxEnd_ = io.MousePos;
                }
            }
        }

        // 视口左键网格顶点编辑（Spine 风格：修改 / 创建 / 删除子工具）
        std::size_t hoveredMeshVertexIdx = std::numeric_limits<std::size_t>::max();
        std::size_t hoveredHullEdgeIdx = std::numeric_limits<std::size_t>::max();
        if (meshEditActive && !bindPickActive && hovered && !isPanning_ && !spaceHeld)
        {
            const std::size_t meshIdx = Session().Selection().index;
            const Mesh& mesh = Session().Document().meshes[meshIdx];
            float bestDist = 11.0f;
            for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
            {
                const Vec2 vPos = (draggingMeshVertex_ && draggingMeshIndex_ == meshIdx && draggingVertexIndex_ == vi)
                                      ? draftVertexPos_
                                      : mesh.vertices[vi].position;
                const Vec2 vVp = camera_.CanvasToViewport(vPos, size.x, size.y);
                const float d = std::hypot(io.MousePos.x - (origin.x + vVp.x), io.MousePos.y - (origin.y + vVp.y));
                if (d < bestDist)
                {
                    bestDist = d;
                    hoveredMeshVertexIdx = vi;
                }
            }

            // 创建模式下检测是否悬停在某条外轮廓边上（支持在轮廓边上直接插入轮廓顶点）
            const std::size_t hullN = std::min<std::size_t>(mesh.hullVertexCount, mesh.vertices.size());
            if (meshEditTool_ == MeshEditSubTool::Create && hoveredMeshVertexIdx >= mesh.vertices.size() && hullN >= 3)
            {
                float bestEdgeDist = 10.0f;
                for (std::size_t ei = 0; ei < hullN; ++ei)
                {
                    const Vec2 aVp = camera_.CanvasToViewport(mesh.vertices[ei].position, size.x, size.y);
                    const Vec2 bVp = camera_.CanvasToViewport(mesh.vertices[(ei + 1) % hullN].position, size.x, size.y);
                    const float d = DistancePointToSegment(
                        io.MousePos, ImVec2(origin.x + aVp.x, origin.y + aVp.y), ImVec2(origin.x + bVp.x, origin.y + bVp.y));
                    if (d < bestEdgeDist)
                    {
                        bestEdgeDist = d;
                        hoveredHullEdgeIdx = ei;
                    }
                }
            }

            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                if (meshEditTool_ == MeshEditSubTool::Delete)
                {
                    if (hoveredMeshVertexIdx < mesh.vertices.size())
                    {
                        Session().RemoveMeshVertex(meshIdx, hoveredMeshVertexIdx);
                        hoveredMeshVertexIdx = std::numeric_limits<std::size_t>::max();
                    }
                }
                else if (meshEditTool_ == MeshEditSubTool::Create)
                {
                    if (hoveredHullEdgeIdx < hullN && hasMouseCanvasPos_)
                    {
                        Session().InsertHullVertex(meshIdx, hoveredHullEdgeIdx, mouseCanvasPos_);
                        hoveredHullEdgeIdx = std::numeric_limits<std::size_t>::max();
                    }
                    else if (hoveredMeshVertexIdx >= mesh.vertices.size() && hasMouseCanvasPos_)
                    {
                        Session().AddMeshVertex(meshIdx, mouseCanvasPos_);
                    }
                }
                else // MeshEditSubTool::Modify
                {
                    if (hoveredMeshVertexIdx < mesh.vertices.size())
                    {
                        if (shiftHeldVp)
                        {
                            if (selectedMeshVertices_.find(hoveredMeshVertexIdx) != selectedMeshVertices_.end())
                            {
                                selectedMeshVertices_.erase(hoveredMeshVertexIdx);
                            }
                            else
                            {
                                selectedMeshVertices_.insert(hoveredMeshVertexIdx);
                            }
                        }
                        else
                        {
                            if (selectedMeshVertices_.find(hoveredMeshVertexIdx) == selectedMeshVertices_.end())
                            {
                                selectedMeshVertices_.clear();
                                selectedMeshVertices_.insert(hoveredMeshVertexIdx);
                            }
                            draggingMeshVertex_ = true;
                            draggingMeshIndex_ = meshIdx;
                            draggingVertexIndex_ = hoveredMeshVertexIdx;
                            dragMeshStartCanvas_ = mesh.vertices[hoveredMeshVertexIdx].position;
                            draftVertexPos_ = dragMeshStartCanvas_;
                        }
                    }
                    else
                    {
                        // 空白处左键拖动启动框选网格顶点
                        vpBoxSelectMode_ = 2;
                        vpBoxStart_ = io.MousePos;
                        vpBoxEnd_ = io.MousePos;
                    }
                }
            }
            else if (hoveredMeshVertexIdx < mesh.vertices.size() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            {
                Session().RemoveMeshVertex(meshIdx, hoveredMeshVertexIdx);
                selectedMeshVertices_.erase(hoveredMeshVertexIdx);
                hoveredMeshVertexIdx = std::numeric_limits<std::size_t>::max();
            }
        }
        if (draggingMeshVertex_)
        {
            const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
            draftVertexPos_ = camera_.ViewportToCanvas(localMouse, size.x, size.y);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                draggingMeshVertex_ = false;
                if (selectedMeshVertices_.size() > 1 &&
                    selectedMeshVertices_.find(draggingVertexIndex_) != selectedMeshVertices_.end())
                {
                    const Vec2 delta{draftVertexPos_.x - dragMeshStartCanvas_.x,
                                     draftVertexPos_.y - dragMeshStartCanvas_.y};
                    std::vector<std::size_t> indices(selectedMeshVertices_.begin(), selectedMeshVertices_.end());
                    Session().MoveMeshVerticesDelta(draggingMeshIndex_, std::move(indices), delta);
                }
                else
                {
                    Session().MoveMeshVertex(draggingMeshIndex_, draggingVertexIndex_, draftVertexPos_);
                }
            }
        }

        // 视口权重编辑交互（Spine 风格：点选绑定骨骼 + 权重笔刷实时预览与单步撤销提交）
        const bool weightEditActive = !meshEditActive && editingWeights_ &&
                                      Session().Selection().kind == SelectionKind::Mesh &&
                                      Session().Selection().index < Session().Document().meshes.size();
        if (weightEditActive && !bindPickActive && hovered && !isPanning_ && !spaceHeld)
        {
            const std::size_t meshIdx = Session().Selection().index;
            if (weightSelectSubMode_)
            {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    vpBoxSelectMode_ = 3;
                    vpBoxStart_ = io.MousePos;
                    vpBoxEnd_ = io.MousePos;
                }
            }
            else if ((io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ||
                     ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            {
                if (hoveredBoneId != kNoBone)
                {
                    BindBoneToMeshUi(meshIdx, hoveredBoneId);
                }
            }
            else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hasMouseCanvasPos_)
            {
                if (weightBrushMode_ == WeightBrushMode::Smooth || activeWeightBoneId_ != kNoBone)
                {
                    if (activeWeightBoneId_ != kNoBone)
                    {
                        BindBoneToMeshUi(meshIdx, activeWeightBoneId_);
                    }
                    paintingWeightsDrag_ = true;
                    paintingMeshIndex_ = meshIdx;
                    weightPaintPreviewMesh_ = Session().Document().meshes[meshIdx];
                    weightPaintDirty_ = false;

                    WeightBrushParams bp;
                    bp.mode = weightBrushMode_;
                    bp.targetBoneId = activeWeightBoneId_;
                    bp.center = mouseCanvasPos_;
                    bp.radius = weightBrushRadius_;
                    bp.strength = weightBrushStrength_;
                    bp.replaceValue = weightReplaceValue_;
                    bp.useSoftFalloff = weightBrushSoftFalloff_;
                    if (ApplyWeightBrush(weightPaintPreviewMesh_, bp))
                    {
                        weightPaintDirty_ = true;
                    }
                }
                else
                {
                    statusNotice_ = "请先在右侧属性栏绑定并选择一根骨骼，再刷权重。";
                    statusIsError_ = true;
                }
            }
        }
        if (paintingWeightsDrag_)
        {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                if (std::hypot(io.MouseDelta.x, io.MouseDelta.y) > 0.5f)
                {
                    const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                    const Vec2 canvasMouse = camera_.ViewportToCanvas(localMouse, size.x, size.y);
                    WeightBrushParams bp;
                    bp.mode = weightBrushMode_;
                    bp.targetBoneId = activeWeightBoneId_;
                    bp.center = canvasMouse;
                    bp.radius = weightBrushRadius_;
                    bp.strength = weightBrushStrength_ * 0.45f; // 拖动连续刷涂时平滑累积
                    bp.replaceValue = weightReplaceValue_;
                    bp.useSoftFalloff = weightBrushSoftFalloff_;
                    if (ApplyWeightBrush(weightPaintPreviewMesh_, bp))
                    {
                        weightPaintDirty_ = true;
                    }
                }
            }
            else
            {
                paintingWeightsDrag_ = false;
                if (weightPaintDirty_ && paintingMeshIndex_ < Session().Document().meshes.size() &&
                    weightPaintPreviewMesh_.vertices.size() == Session().Document().meshes[paintingMeshIndex_].vertices.size())
                {
                    std::vector<std::array<VertexWeight, kMaxVertexWeights>> newWeights;
                    newWeights.reserve(weightPaintPreviewMesh_.vertices.size());
                    for (const Vertex& v : weightPaintPreviewMesh_.vertices)
                    {
                        newWeights.push_back(v.weights);
                    }
                    Session().SetMeshVertexWeights(paintingMeshIndex_, std::move(newWeights), "权重笔刷");
                }
                weightPaintDirty_ = false;
            }
        }

        // 视口图钉编辑交互（Setup 放钉/固定刷/重叠刷 + Animate 直接拖拽变形）
        const bool pinEditActive = !meshEditActive && !weightEditActive && editingPins_ &&
                                   Session().Mode() == EditorMode::Setup &&
                                   editingPinMeshIndex_ < Session().Document().meshes.size();
        if (editingMeshWarp_)
        {
            const ImageLayer* warpLayerCheck = Session().FindLayer(editingMeshWarpLayerId_);
            if (warpLayerCheck == nullptr || !warpLayerCheck->meshWarp.enabled)
            {
                editingMeshWarp_ = false;
                editingMeshWarpLayerId_ = kNoLayer;
                selectedWarpPointIdx_ = -1;
                draggingWarpPointIdx_ = -1;
                draggingWarpHandle_ = 0;
                draftMeshWarp_.reset();
            }
        }
        const bool meshWarpEditActive =
            editingMeshWarp_ && editingMeshWarpLayerId_ != kNoLayer &&
            !meshEditActive && !weightEditActive && !pinEditActive && !bindPickActive;
        if (!pinEditActive && paintingPinBrush_)
        {
            paintingPinBrush_ = false;
            draftPinBrushValues_.clear();
        }
        std::size_t hoveredPinMeshIdx = std::numeric_limits<std::size_t>::max();
        PinId hoveredPinId = kNoPin;
        std::vector<std::vector<Pin>> posedPinsPerMesh(previewDoc.meshes.size());
        for (std::size_t mi = 0; mi < previewDoc.meshes.size(); ++mi)
        {
            if (isAnimateMode)
            {
                posedPinsPerMesh[mi] = EvaluateMeshPinsAtTime(
                    previewDoc, mi, activeClipOpt, currentTimeSeconds_, playbackMode);
                if (draftPin_ && Session().Selection().kind == SelectionKind::Pin &&
                    draftPinMeshIndex_ == mi &&
                    draftPinGeneration_ == Session().DocumentGeneration())
                {
                    auto pit = std::ranges::find(posedPinsPerMesh[mi], draftPin_->id, &Pin::id);
                    if (pit != posedPinsPerMesh[mi].end())
                    {
                        *pit = *draftPin_;
                    }
                }
                if (draggingPin_ && pinDragMoved_ && draggingPinMeshIndex_ == mi)
                {
                    auto pit = std::ranges::find(posedPinsPerMesh[mi], draggingPinId_, &Pin::id);
                    if (pit != posedPinsPerMesh[mi].end())
                    {
                        if (draggingPinMode_ == 0)
                        {
                            pit->targetPosition = draftPinPos_;
                        }
                        if (draggingPinMode_ == 1 || draggingPinMode_ == 3)
                        {
                            pit->rotationRadians = draftPinRot_;
                        }
                        if (draggingPinMode_ == 2 || draggingPinMode_ == 3)
                        {
                            pit->scale = draftPinScale_;
                        }
                    }
                }
            }
            else
            {
                posedPinsPerMesh[mi] = previewDoc.meshes[mi].pins;
                if (draggingPin_ && pinDragMoved_ && draggingPinMeshIndex_ == mi)
                {
                    auto pit = std::ranges::find(posedPinsPerMesh[mi], draggingPinId_, &Pin::id);
                    if (pit != posedPinsPerMesh[mi].end())
                    {
                        pit->position = draftPinPos_;
                        pit->targetPosition = draftPinPos_;
                    }
                }
            }
        }

        const auto pinDisplayCanvasPos = [&](const Pin& pin, bool useTarget) -> Vec2 {
            Vec2 pos = useTarget ? pin.targetPosition : pin.position;
            if (isAnimateMode && pin.boneId != kNoBone && skinPaletteOpt.has_value())
            {
                const auto it = skinPaletteOpt->find(pin.boneId);
                if (it != skinPaletteOpt->end())
                {
                    const glm::dvec3 p3 = it->second * glm::dvec3(pos.x, pos.y, 1.0);
                    if (std::isfinite(p3.x) && std::isfinite(p3.y))
                    {
                        pos = {static_cast<float>(p3.x), static_cast<float>(p3.y)};
                    }
                }
            }
            return pos;
        };

        if (hovered && !isPanning_ && !spaceHeld && !creatingBoneDrag_ && !transformingBoneDrag_ &&
            !draggingIkTarget_ && !meshEditActive && !weightEditActive && !meshWarpEditActive && !draggingPin_)
        {
            const bool canHitPins =
                (pinEditActive && pinSubTool_ != PinSubTool::PaintStarch && pinSubTool_ != PinSubTool::PaintOverlap) ||
                (!pinEditActive && isAnimateMode);
            if (canHitPins)
            {
                float bestPinDist = 14.0f;
                for (std::size_t mi = 0; mi < previewDoc.meshes.size(); ++mi)
                {
                    if (pinEditActive && mi != editingPinMeshIndex_)
                    {
                        continue;
                    }
                    const Mesh& m = previewDoc.meshes[mi];
                    if (!pinEditActive && m.deformationMode == DeformationMode::BonesOnly)
                    {
                        continue;
                    }
                    for (const Pin& pin : posedPinsPerMesh[mi])
                    {
                        if (!pin.enabled)
                        {
                            continue;
                        }
                        if (!pinEditActive && pin.kind == PinKind::Starch)
                        {
                            continue;
                        }
                        const Vec2 pCanvas = pinDisplayCanvasPos(pin, isAnimateMode && (pin.kind == PinKind::Position || pin.kind == PinKind::Bend));
                        const Vec2 pVp = camera_.CanvasToViewport(pCanvas, size.x, size.y);
                        const ImVec2 pScr(origin.x + pVp.x, origin.y + pVp.y);
                        float d = std::hypot(io.MousePos.x - pScr.x, io.MousePos.y - pScr.y);
                        if (isAnimateMode && (pin.kind == PinKind::Rotate || pin.kind == PinKind::Scale || pin.kind == PinKind::Bend))
                        {
                            const float rayLen = (pin.kind == PinKind::Rotate)
                                                     ? 24.0f
                                                     : (20.0f * std::clamp(pin.scale, 0.3f, 2.5f));
                            const float rayAngle = (pin.kind == PinKind::Scale) ? 0.0f : pin.rotationRadians;
                            const ImVec2 handleScr(pScr.x + std::cos(rayAngle) * rayLen,
                                                   pScr.y + std::sin(rayAngle) * rayLen);
                            d = std::min(d, std::hypot(io.MousePos.x - handleScr.x, io.MousePos.y - handleScr.y));
                        }
                        if (d < bestPinDist)
                        {
                            bestPinDist = d;
                            hoveredPinMeshIdx = mi;
                            hoveredPinId = pin.id;
                        }
                    }
                }
            }
        }

        if (pinEditActive && hovered && !isPanning_ && !spaceHeld && hasMouseCanvasPos_)
        {
            const std::size_t pMeshIdx = editingPinMeshIndex_;
            const Mesh& pMesh = Session().Document().meshes[pMeshIdx];
            if (pinSubTool_ == PinSubTool::PaintStarch || pinSubTool_ == PinSubTool::PaintOverlap)
            {
                const bool isOverlap = (pinSubTool_ == PinSubTool::PaintOverlap);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    paintingPinBrush_ = true;
                    const auto& src = isOverlap ? pMesh.vertexOverlapDepth : pMesh.vertexStiffness;
                    draftPinBrushValues_.assign(pMesh.vertices.size(), 0.0f);
                    if (src.size() == pMesh.vertices.size())
                    {
                        draftPinBrushValues_ = src;
                    }
                }
                if (paintingPinBrush_ && draftPinBrushValues_.size() == pMesh.vertices.size())
                {
                    const float radius = std::max(1.0f, pinBrushRadius_);
                    for (std::size_t vi = 0; vi < pMesh.vertices.size(); ++vi)
                    {
                        const float dist = std::hypot(
                            pMesh.vertices[vi].position.x - mouseCanvasPos_.x,
                            pMesh.vertices[vi].position.y - mouseCanvasPos_.y);
                        if (dist < radius)
                        {
                            const float u = 1.0f - dist / radius;
                            const float falloff = u * u;
                            if (pinBrushErase_)
                            {
                                draftPinBrushValues_[vi] = std::lerp(draftPinBrushValues_[vi], 0.0f, 0.35f * falloff);
                            }
                            else if (isOverlap)
                            {
                                draftPinBrushValues_[vi] = std::lerp(
                                    draftPinBrushValues_[vi], pinBrushStrength_, 0.35f * falloff);
                            }
                            else
                            {
                                draftPinBrushValues_[vi] = std::max(
                                    draftPinBrushValues_[vi], pinBrushStrength_ * falloff);
                            }
                        }
                    }
                    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                    {
                        paintingPinBrush_ = false;
                        if (isOverlap)
                        {
                            Session().SetMeshVertexOverlapDepth(pMeshIdx, std::move(draftPinBrushValues_));
                        }
                        else
                        {
                            Session().SetMeshVertexStiffness(pMeshIdx, std::move(draftPinBrushValues_));
                        }
                        draftPinBrushValues_.clear();
                    }
                }
            }
            else if (hoveredPinId != kNoPin && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                // 无论当前处于「选择/移动」还是任意放钉子工具，点击已有图钉都优先选中（Ctrl/Shift 支持多选，已选中再拖拽可微调位置）
                const bool multiMod = io.KeyCtrl || IsShiftHeld(io);
                const bool wasSelected = !multiMod &&
                                         (Session().Selection().kind == SelectionKind::Pin &&
                                          Session().Selection().index == hoveredPinMeshIdx &&
                                          Session().Selection().pinId == hoveredPinId);
                TogglePinInSelection(hoveredPinMeshIdx, hoveredPinId, multiMod);
                if (wasSelected)
                {
                    if (const Pin* p = Session().FindPin(hoveredPinMeshIdx, hoveredPinId))
                    {
                        draggingPin_ = true;
                        pinDragMoved_ = false;
                        draggingPinMode_ = 0;
                        draggingPinMeshIndex_ = hoveredPinMeshIdx;
                        draggingPinId_ = hoveredPinId;
                        dragPinStartMouseScr_ = io.MousePos;
                        const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                        dragPinStartCanvas_ = camera_.ViewportToCanvas(localMouse, size.x, size.y);
                        dragPinStartPos_ = p->position;
                        draftPinPos_ = p->position;
                        draftPinRot_ = p->rotationRadians;
                        draftPinScale_ = p->scale;
                    }
                }
            }
            else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                const bool multiMod = io.KeyCtrl || IsShiftHeld(io);
                if (pinSubTool_ == PinSubTool::Select || multiMod)
                {
                    // 在「选择/移动」工具下或按住 Ctrl/Shift 在空白处拖动可框选多个图钉
                    vpBoxSelectMode_ = 5;
                    vpBoxStart_ = io.MousePos;
                    vpBoxEnd_ = io.MousePos;
                }
                else
                {
                    PinKind kind = PinKind::Position;
                    if (pinSubTool_ == PinSubTool::PlaceBend)
                    {
                        kind = PinKind::Bend;
                    }
                    else if (pinSubTool_ == PinSubTool::PlaceRotate)
                    {
                        kind = PinKind::Rotate;
                    }
                    else if (pinSubTool_ == PinSubTool::PlaceScale)
                    {
                        kind = PinKind::Scale;
                    }
                    else if (pinSubTool_ == PinSubTool::PlaceStarch)
                    {
                        kind = PinKind::Starch;
                    }
                    PinId newPinId = kNoPin;
                    if (Session().AddPin(pMeshIdx, kind, mouseCanvasPos_, &newPinId) == CommandResult::Applied &&
                        newPinId != kNoPin)
                    {
                        TogglePinInSelection(pMeshIdx, newPinId, false);
                    }
                }
            }
        }
        else if (!pinEditActive && isAnimateMode && hoveredPinId != kNoPin && !isPanning_ && !spaceHeld &&
                 ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const bool multiMod = io.KeyCtrl || IsShiftHeld(io);
            const bool wasSelected = !multiMod &&
                                     (Session().Selection().kind == SelectionKind::Pin &&
                                      Session().Selection().index == hoveredPinMeshIdx &&
                                      Session().Selection().pinId == hoveredPinId);
            const bool startDragNow = !multiMod && (wasSelected || IsPinOnlyMode());
            TogglePinInSelection(hoveredPinMeshIdx, hoveredPinId, multiMod);
            if (startDragNow)
            {
                auto pit = std::ranges::find(posedPinsPerMesh[hoveredPinMeshIdx], hoveredPinId, &Pin::id);
                if (pit != posedPinsPerMesh[hoveredPinMeshIdx].end())
                {
                    draggingPin_ = true;
                    pinDragMoved_ = false;
                    draggingPinMeshIndex_ = hoveredPinMeshIdx;
                    draggingPinId_ = hoveredPinId;
                    dragPinStartMouseScr_ = io.MousePos;
                    const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                    Vec2 startCanvas = camera_.ViewportToCanvas(localMouse, size.x, size.y);
                    if (pit->boneId != kNoBone && skinPaletteOpt.has_value())
                    {
                        const auto it = skinPaletteOpt->find(pit->boneId);
                        if (it != skinPaletteOpt->end())
                        {
                            const glm::dvec3 local3 = glm::affineInverse(it->second) *
                                                      glm::dvec3(startCanvas.x, startCanvas.y, 1.0);
                            if (std::isfinite(local3.x) && std::isfinite(local3.y))
                            {
                                startCanvas = {static_cast<float>(local3.x), static_cast<float>(local3.y)};
                            }
                        }
                    }
                    dragPinStartCanvas_ = startCanvas;
                    dragPinStartPos_ = pit->targetPosition;
                    dragPinStartRot_ = pit->rotationRadians;
                    dragPinStartScale_ = pit->scale;
                    draftPinPos_ = pit->targetPosition;
                    draftPinRot_ = pit->rotationRadians;
                    draftPinScale_ = pit->scale;

                    const Vec2 anchorCanvas =
                        pinDisplayCanvasPos(*pit, pit->kind == PinKind::Position || pit->kind == PinKind::Bend);
                    const Vec2 anchorVp = camera_.CanvasToViewport(anchorCanvas, size.x, size.y);
                    const ImVec2 pScr(origin.x + anchorVp.x, origin.y + anchorVp.y);
                    const float startDx = io.MousePos.x - pScr.x;
                    const float startDy = io.MousePos.y - pScr.y;
                    dragPinStartMouseAngle_ = std::atan2(startDy, startDx);
                    dragPinStartMouseDist_ = std::max(8.0f, std::hypot(startDx, startDy));

                    if (pit->kind == PinKind::Rotate)
                    {
                        draggingPinMode_ = 1;
                    }
                    else if (pit->kind == PinKind::Scale)
                    {
                        draggingPinMode_ = 2;
                    }
                    else if (pit->kind == PinKind::Bend)
                    {
                        const float rayLen = 20.0f * std::clamp(pit->scale, 0.3f, 2.5f);
                        const ImVec2 handleScr(pScr.x + std::cos(pit->rotationRadians) * rayLen,
                                               pScr.y + std::sin(pit->rotationRadians) * rayLen);
                        const float distCenter = std::hypot(io.MousePos.x - pScr.x, io.MousePos.y - pScr.y);
                        const float distHandle = std::hypot(io.MousePos.x - handleScr.x, io.MousePos.y - handleScr.y);
                        draggingPinMode_ = (distHandle < distCenter && distHandle <= 14.0f) ? 3 : 0;
                    }
                    else
                    {
                        draggingPinMode_ = 0;
                    }
                }
            }
        }
        else if (!pinEditActive && !meshWarpEditActive && IsPinOnlyMode() && hovered && !isPanning_ && !spaceHeld &&
                 !draggingPin_ && !paintingPinBrush_ && hasMouseCanvasPos_ &&
                 ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const bool multiMod = io.KeyCtrl || IsShiftHeld(io);
            if (pinSubTool_ == PinSubTool::Select || multiMod)
            {
                vpBoxSelectMode_ = 5;
                vpBoxStart_ = io.MousePos;
                vpBoxEnd_ = io.MousePos;
            }
            else if (pinSubTool_ != PinSubTool::PaintStarch && pinSubTool_ != PinSubTool::PaintOverlap)
            {
                // AE 人偶图钉工作流：点击图层直接自动生成网格 + 放置图钉 + 在当前帧记录初始关键帧。
                LayerId targetLayerId = kNoLayer;
                const auto& docLayers = Session().Document().layers;
                for (std::size_t rev = docLayers.size(); rev-- > 0;)
                {
                    const ImageLayer& l = docLayers[rev];
                    if (!IsLayerEffectivelyVisible(l) || l.width == 0 || l.height == 0)
                    {
                        continue;
                    }
                    const float sw = static_cast<float>(l.width) * std::max(1e-4f, l.scale.x);
                    const float sh = static_cast<float>(l.height) * std::max(1e-4f, l.scale.y);
                    if (mouseCanvasPos_.x >= l.position.x && mouseCanvasPos_.x <= l.position.x + sw &&
                        mouseCanvasPos_.y >= l.position.y && mouseCanvasPos_.y <= l.position.y + sh)
                    {
                        const int px = std::clamp(
                            static_cast<int>((mouseCanvasPos_.x - l.position.x) / std::max(1e-4f, l.scale.x)),
                            0, static_cast<int>(l.width) - 1);
                        const int py = std::clamp(
                            static_cast<int>((mouseCanvasPos_.y - l.position.y) / std::max(1e-4f, l.scale.y)),
                            0, static_cast<int>(l.height) - 1);
                        const std::size_t aIdx = (static_cast<std::size_t>(py) * l.width + static_cast<std::size_t>(px)) * 4u + 3u;
                        if (aIdx < l.rgbaPixels.size() && l.rgbaPixels[aIdx] > 8)
                        {
                            targetLayerId = l.id;
                            break;
                        }
                    }
                }
                if (targetLayerId == kNoLayer)
                {
                    if (Session().Selection().kind == SelectionKind::Layer &&
                        Session().FindLayer(Session().Selection().layerId) != nullptr)
                    {
                        targetLayerId = Session().Selection().layerId;
                    }
                    else if (Session().Selection().kind == SelectionKind::Pin &&
                             Session().Selection().index < Session().Document().meshes.size())
                    {
                        targetLayerId = Session().Document().meshes[Session().Selection().index].layerId;
                    }
                    else
                    {
                        for (std::size_t rev = docLayers.size(); rev-- > 0;)
                        {
                            if (IsLayerEffectivelyVisible(docLayers[rev]))
                            {
                                targetLayerId = docLayers[rev].id;
                                break;
                            }
                        }
                    }
                }

                if (targetLayerId != kNoLayer)
                {
                    auto meshIdxOpt = Session().FindMeshIndexForLayer(targetLayerId);
                    std::size_t meshIdx = 0;
                    if (!meshIdxOpt.has_value())
                    {
                        if (Session().GenerateMeshForLayer(targetLayerId, {}, &meshIdx) == CommandResult::Applied)
                        {
                            meshIdxOpt = meshIdx;
                        }
                    }
                    if (meshIdxOpt.has_value())
                    {
                        meshIdx = *meshIdxOpt;
                        PinKind kind = PinKind::Position;
                        if (pinSubTool_ == PinSubTool::PlaceBend) kind = PinKind::Bend;
                        else if (pinSubTool_ == PinSubTool::PlaceRotate) kind = PinKind::Rotate;
                        else if (pinSubTool_ == PinSubTool::PlaceScale) kind = PinKind::Scale;
                        else if (pinSubTool_ == PinSubTool::PlaceStarch) kind = PinKind::Starch;

                        PinId newPinId = kNoPin;
                        if (Session().AddPin(meshIdx, kind, mouseCanvasPos_, &newPinId) == CommandResult::Applied &&
                            newPinId != kNoPin)
                        {
                            TogglePinInSelection(meshIdx, newPinId, false);
                            if (kind != PinKind::Starch)
                            {
                                const std::size_t clipIdx = EnsureActiveClip();
                                const double kt = SnapTimeToFrame(currentTimeSeconds_);
                                Session().SetPinKeyframe(clipIdx, meshIdx, newPinId, kt, mouseCanvasPos_, 0.0f, 1.0f);
                            }
                            statusNotice_ = "已放置图钉并自动打帧；移动时间线后直接拖动图钉即可变形动画。";
                            statusIsError_ = false;
                        }
                    }
                }
                else
                {
                    statusNotice_ = "请先从「文件」菜单导入 PNG / PSD 或 AE 预合成素材后再放置图钉。";
                    statusIsError_ = true;
                }
            }
        }

        if (draggingPin_)
        {
            if (!pinDragMoved_ &&
                std::hypot(io.MousePos.x - dragPinStartMouseScr_.x, io.MousePos.y - dragPinStartMouseScr_.y) >= 4.0f)
            {
                pinDragMoved_ = true;
            }
            if (pinDragMoved_)
            {
                const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                Vec2 targetCanvas = camera_.ViewportToCanvas(localMouse, size.x, size.y);
                if (isAnimateMode && draggingPinMode_ > 0)
                {
                    auto pit = std::ranges::find(posedPinsPerMesh[draggingPinMeshIndex_], draggingPinId_, &Pin::id);
                    if (pit != posedPinsPerMesh[draggingPinMeshIndex_].end())
                    {
                        const Vec2 anchorCanvas = pinDisplayCanvasPos(*pit, pit->kind == PinKind::Bend);
                        const Vec2 anchorVp = camera_.CanvasToViewport(anchorCanvas, size.x, size.y);
                        const float dx = localMouse.x - anchorVp.x;
                        const float dy = localMouse.y - anchorVp.y;
                        const float distPx = std::hypot(dx, dy);
                        if ((draggingPinMode_ == 1 || draggingPinMode_ == 3) && distPx > 3.0f)
                        {
                            const float curAngle = std::atan2(dy, dx);
                            const float delta =
                                std::remainder(curAngle - dragPinStartMouseAngle_, 2.0f * 3.14159265f);
                            draftPinRot_ = dragPinStartRot_ + delta;
                        }
                        if (draggingPinMode_ == 2 || draggingPinMode_ == 3)
                        {
                            draftPinScale_ =
                                std::clamp(dragPinStartScale_ * (distPx / std::max(8.0f, dragPinStartMouseDist_)),
                                           0.2f,
                                           3.0f);
                        }
                    }
                }
                else
                {
                    if (isAnimateMode)
                    {
                        if (const Pin* origPin = Session().FindPin(draggingPinMeshIndex_, draggingPinId_))
                        {
                            if (origPin->boneId != kNoBone && skinPaletteOpt.has_value())
                            {
                                const auto it = skinPaletteOpt->find(origPin->boneId);
                                if (it != skinPaletteOpt->end())
                                {
                                    const glm::dvec3 local3 = glm::affineInverse(it->second) *
                                                              glm::dvec3(targetCanvas.x, targetCanvas.y, 1.0);
                                    if (std::isfinite(local3.x) && std::isfinite(local3.y))
                                    {
                                        targetCanvas = {static_cast<float>(local3.x), static_cast<float>(local3.y)};
                                    }
                                }
                            }
                        }
                    }
                    draftPinPos_ = {
                        dragPinStartPos_.x + (targetCanvas.x - dragPinStartCanvas_.x),
                        dragPinStartPos_.y + (targetCanvas.y - dragPinStartCanvas_.y),
                    };
                }
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                const bool didMove = pinDragMoved_;
                draggingPin_ = false;
                pinDragMoved_ = false;
                if (didMove)
                {
                    if (const Pin* origPin = Session().FindPin(draggingPinMeshIndex_, draggingPinId_))
                    {
                        Pin updated = *origPin;
                        if (isAnimateMode)
                        {
                            if (draggingPinMode_ == 0)
                            {
                                updated.targetPosition = draftPinPos_;
                            }
                            if (draggingPinMode_ == 1 || draggingPinMode_ == 3)
                            {
                                updated.rotationRadians = draftPinRot_;
                            }
                            if (draggingPinMode_ == 2 || draggingPinMode_ == 3)
                            {
                                updated.scale = draftPinScale_;
                            }
                        }
                        else
                        {
                            updated.position = draftPinPos_;
                            updated.targetPosition = draftPinPos_;
                        }
                        Session().SetPinProperties(draggingPinMeshIndex_, updated);
                        if (isAnimateMode && autoKeyEnabled_)
                        {
                            const std::size_t clipIdx = EnsureActiveClip();
                            Session().SetPinKeyframe(clipIdx, draggingPinMeshIndex_, draggingPinId_,
                                                     SnapTimeToFrame(currentTimeSeconds_), updated.targetPosition,
                                                     updated.rotationRadians, updated.scale);
                        }
                    }
                }
                draggingPinId_ = kNoPin;
                draggingPinMode_ = 0;
            }
        }

        // 检测悬停的 IK 目标手柄（优先级高于骨骼选择，拖动 IK 目标时自动切换 Animate 实时弯曲）
        std::uint32_t hoveredIkId = 0;
        if (hovered && showIkTargets_ && !isPanning_ && !creatingBoneDrag_ && !transformingBoneDrag_ &&
            !draggingIkTarget_ && !editingMeshVertices_ && !editingWeights_ && !meshWarpEditActive &&
            !pinEditActive && !draggingPin_ && hoveredPinId == kNoPin)
        {
            float bestIkDist = 15.0f;
            const RigDocument& ikDoc = hasOwnedPreviewDoc ? previewDocOwned : Session().Document();
            for (const IkConstraint& ik : ikDoc.ikConstraints)
            {
                const Vec2 tVp = camera_.CanvasToViewport(ik.targetPosition, size.x, size.y);
                const float d = std::hypot(io.MousePos.x - (origin.x + tVp.x), io.MousePos.y - (origin.y + tVp.y));
                if (d < bestIkDist)
                {
                    bestIkDist = d;
                    hoveredIkId = ik.id;
                }
            }
        }
        if (hovered && hoveredIkId != 0 && !isPanning_ && !spaceHeld && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            Session().SelectIkConstraint(hoveredIkId);
            if (Session().Mode() != EditorMode::Animate)
            {
                SwitchMode(EditorMode::Animate);
                SyncDraftBoneFromSession();
            }
            if (const IkConstraint* ik = Session().FindIkConstraint(hoveredIkId))
            {
                draggingIkTarget_ = true;
                draggingIkId_ = hoveredIkId;
                draftIkTargetPos_ = ik->targetPosition;
            }
        }
        if (draggingIkTarget_)
        {
            const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
            draftIkTargetPos_ = camera_.ViewportToCanvas(localMouse, size.x, size.y);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                draggingIkTarget_ = false;
                Session().SetIkTargetPosition(draggingIkId_, draftIkTargetPos_);
                draggingIkId_ = 0;
            }
        }

        // 视口网格变形（Mesh Warp）控制点与贝塞尔切线手柄交互
        int hoveredWarpPointIdx = -1;
        int hoveredWarpHandle = 0; // 0=Point, 1=Right, 2=Left, 3=Down, 4=Up
        if (meshWarpEditActive)
        {
            const ImageLayer* wLayer = Session().FindLayer(editingMeshWarpLayerId_);
            if (wLayer != nullptr && wLayer->width > 0 && wLayer->height > 0)
            {
                const EvaluatedLayerTransform wTf =
                    isAnimateMode
                        ? EvaluateLayerTransformAtTime(Session().Document(),
                                                       *wLayer,
                                                       activeClipOpt,
                                                       currentTimeSeconds_,
                                                       loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp)
                        : EvaluatedLayerTransform{wLayer->position, wLayer->scale, wLayer->rotationRadians};
                const float wSw = static_cast<float>(wLayer->width) * std::max(1e-4f, wTf.scale.x);
                const float wSh = static_cast<float>(wLayer->height) * std::max(1e-4f, wTf.scale.y);
                const float wCx = wTf.position.x + wSw * 0.5f;
                const float wCy = wTf.position.y + wSh * 0.5f;
                const float wCos = std::cos(wTf.rotationRadians);
                const float wSin = std::sin(wTf.rotationRadians);

                auto uvToScr = [&](Vec2 uv) -> ImVec2 {
                    const float lx = (uv.x - 0.5f) * wSw;
                    const float ly = (uv.y - 0.5f) * wSh;
                    const Vec2 cPos{wCx + lx * wCos - ly * wSin, wCy + lx * wSin + ly * wCos};
                    const Vec2 vp = camera_.CanvasToViewport(cPos, size.x, size.y);
                    return ImVec2(origin.x + vp.x, origin.y + vp.y);
                };
                auto scrToUv = [&](ImVec2 scr) -> Vec2 {
                    const Vec2 cPos = camera_.ViewportToCanvas(Vec2{scr.x - origin.x, scr.y - origin.y}, size.x, size.y);
                    const float dx = cPos.x - wCx;
                    const float dy = cPos.y - wCy;
                    const float lx = dx * wCos + dy * wSin;
                    const float ly = -dx * wSin + dy * wCos;
                    return Vec2{lx / wSw + 0.5f, ly / wSh + 0.5f};
                };

                const MeshWarpGrid curGrid = ResolveViewportLayerWarp(*wLayer, isAnimateMode, activeClipOpt);
                if (IsMeshWarpValid(curGrid))
                {
                    const std::uint32_t cols1 = curGrid.columns + 1;
                    if (hovered && draggingWarpPointIdx_ < 0 && !isPanning_ && !spaceHeld)
                    {
                        float bestDist = 11.0f;
                        // 优先检测当前选中控制点的 4 个贝塞尔切线手柄
                        if (selectedWarpPointIdx_ >= 0 &&
                            static_cast<std::size_t>(selectedWarpPointIdx_) < curGrid.points.size())
                        {
                            const std::uint32_t pr = static_cast<std::uint32_t>(selectedWarpPointIdx_) / cols1;
                            const std::uint32_t pc = static_cast<std::uint32_t>(selectedWarpPointIdx_) % cols1;
                            const MeshWarpPoint& sp = curGrid.points[static_cast<std::size_t>(selectedWarpPointIdx_)];
                            auto tryHandle = [&](bool cond, Vec2 delta, int hKind) {
                                if (!cond) return;
                                const ImVec2 hs = uvToScr(Vec2{sp.position.x + delta.x, sp.position.y + delta.y});
                                const float d = std::hypot(io.MousePos.x - hs.x, io.MousePos.y - hs.y);
                                if (d < bestDist)
                                {
                                    bestDist = d;
                                    hoveredWarpPointIdx = selectedWarpPointIdx_;
                                    hoveredWarpHandle = hKind;
                                }
                            };
                            tryHandle(pc < curGrid.columns, sp.tangentRight, 1);
                            tryHandle(pc > 0, sp.tangentLeft, 2);
                            tryHandle(pr < curGrid.rows, sp.tangentDown, 3);
                            tryHandle(pr > 0, sp.tangentUp, 4);
                        }
                        if (hoveredWarpPointIdx < 0)
                        {
                            bestDist = 12.0f;
                            for (std::size_t pi = 0; pi < curGrid.points.size(); ++pi)
                            {
                                const ImVec2 ps = uvToScr(curGrid.points[pi].position);
                                const float d = std::hypot(io.MousePos.x - ps.x, io.MousePos.y - ps.y);
                                if (d < bestDist)
                                {
                                    bestDist = d;
                                    hoveredWarpPointIdx = static_cast<int>(pi);
                                    hoveredWarpHandle = 0;
                                }
                            }
                        }

                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            if (hoveredWarpPointIdx >= 0)
                            {
                                selectedWarpPointIdx_ = hoveredWarpPointIdx;
                                draggingWarpPointIdx_ = hoveredWarpPointIdx;
                                draggingWarpHandle_ = hoveredWarpHandle;
                                draftMeshWarp_ = curGrid;
                            }
                            else
                            {
                                selectedWarpPointIdx_ = -1;
                            }
                        }
                    }

                    if (draggingWarpPointIdx_ >= 0 && draftMeshWarp_.has_value())
                    {
                        if (static_cast<std::size_t>(draggingWarpPointIdx_) < draftMeshWarp_->points.size())
                        {
                            const Vec2 mouseUv = scrToUv(io.MousePos);
                            MeshWarpPoint& pt = draftMeshWarp_->points[static_cast<std::size_t>(draggingWarpPointIdx_)];
                            const bool breakSym = io.KeyAlt;
                            if (draggingWarpHandle_ == 0)
                            {
                                pt.position = mouseUv;
                            }
                            else if (draggingWarpHandle_ == 1)
                            {
                                pt.tangentRight = Vec2{mouseUv.x - pt.position.x, mouseUv.y - pt.position.y};
                                if (!breakSym) pt.tangentLeft = Vec2{-pt.tangentRight.x, -pt.tangentRight.y};
                            }
                            else if (draggingWarpHandle_ == 2)
                            {
                                pt.tangentLeft = Vec2{mouseUv.x - pt.position.x, mouseUv.y - pt.position.y};
                                if (!breakSym) pt.tangentRight = Vec2{-pt.tangentLeft.x, -pt.tangentLeft.y};
                            }
                            else if (draggingWarpHandle_ == 3)
                            {
                                pt.tangentDown = Vec2{mouseUv.x - pt.position.x, mouseUv.y - pt.position.y};
                                if (!breakSym) pt.tangentUp = Vec2{-pt.tangentDown.x, -pt.tangentDown.y};
                            }
                            else if (draggingWarpHandle_ == 4)
                            {
                                pt.tangentUp = Vec2{mouseUv.x - pt.position.x, mouseUv.y - pt.position.y};
                                if (!breakSym) pt.tangentDown = Vec2{-pt.tangentUp.x, -pt.tangentUp.y};
                            }
                        }

                        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        {
                            const MeshWarpGrid committedGrid = *draftMeshWarp_;
                            const LayerId targetLayerId = editingMeshWarpLayerId_;
                            draggingWarpPointIdx_ = -1;
                            draggingWarpHandle_ = 0;
                            draftMeshWarp_.reset();
                            if (isAnimateMode)
                            {
                                const std::size_t clipIdx = EnsureActiveClip();
                                Session().SetLayerMeshWarpKeyframe(
                                    clipIdx, targetLayerId, SnapTimeToFrame(currentTimeSeconds_), committedGrid.points);
                            }
                            else
                            {
                                Session().SetLayerMeshWarp(targetLayerId, committedGrid);
                            }
                        }
                    }
                }
            }
        }

        // 视口图层直接移动、旋转与四角缩放交互（Setup 改基准变换，Animate 自动打关键帧）
        int hoveredLayerHandle = -1; // -1=无, 0=内部移动, 1=左上, 2=右上, 3=右下, 4=左下, 5=旋转棒
        const bool layerManipAllowed =
            Session().Selection().kind == SelectionKind::Layer && !isPanning_ && !spaceHeld && !meshEditActive &&
            !draggingMeshVertex_ && !weightEditActive && !paintingWeightsDrag_ && !pinEditActive &&
            !meshWarpEditActive && !draggingPin_ && !paintingPinBrush_ && !draggingIkTarget_ &&
            hoveredIkId == 0 && !creatingBoneDrag_ && !transformingBoneDrag_ &&
            Session().Tool() != ViewportTool::CreateBone && hoveredBoneId == kNoBone;
        if (layerManipAllowed)
        {
            const ImageLayer* selLayer = Session().FindLayer(Session().Selection().layerId);
            if (selLayer != nullptr && IsLayerEffectivelyVisible(*selLayer) && selLayer->width > 0 &&
                selLayer->height > 0)
            {
                if (draggingLayerHandle_ < 0)
                {
                    if (isAnimateMode)
                    {
                        const auto animTf = EvaluateLayerTransformAtTime(
                            Session().Document(),
                            *selLayer,
                            activeClipOpt,
                            currentTimeSeconds_,
                            loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp);
                        draftLayerId_ = selLayer->id;
                        draftLayerPos_ = animTf.position;
                        draftLayerScale_ = animTf.scale;
                        draftLayerRotation_ = animTf.rotationRadians;
                        draftLayerOpacity_ = selLayer->opacity;
                    }
                    else if (draftLayerId_ != selLayer->id)
                    {
                        SyncDraftLayerFromSession();
                    }
                }
                const Vec2 lp = (draftLayerId_ == selLayer->id) ? draftLayerPos_ : selLayer->position;
                const Vec2 ls = (draftLayerId_ == selLayer->id) ? draftLayerScale_ : selLayer->scale;
                const float lr = (draftLayerId_ == selLayer->id) ? draftLayerRotation_ : selLayer->rotationRadians;
                const float sw = static_cast<float>(selLayer->width) * std::max(1e-4f, ls.x);
                const float sh = static_cast<float>(selLayer->height) * std::max(1e-4f, ls.y);
                const float cx = lp.x + sw * 0.5f;
                const float cy = lp.y + sh * 0.5f;
                const float hw = sw * 0.5f;
                const float hh = sh * 0.5f;
                const float cosR = std::cos(lr);
                const float sinR = std::sin(lr);
                auto layerPtScr = [&](float lx, float ly) -> ImVec2 {
                    const Vec2 cPos{cx + lx * cosR - ly * sinR, cy + lx * sinR + ly * cosR};
                    const Vec2 vp = camera_.CanvasToViewport(cPos, size.x, size.y);
                    return ImVec2(origin.x + vp.x, origin.y + vp.y);
                };
                const ImVec2 corners[4] = {
                    layerPtScr(-hw, -hh),
                    layerPtScr(+hw, -hh),
                    layerPtScr(+hw, +hh),
                    layerPtScr(-hw, +hh),
                };
                const ImVec2 topMid = layerPtScr(0.0f, -hh);
                // 旋转棒手柄位于顶边中点外侧 24px（沿旋转后的 -Y 方向）
                const ImVec2 rotHandleScr(topMid.x + sinR * 24.0f, topMid.y - cosR * 24.0f);

                if (hovered && draggingLayerHandle_ < 0)
                {
                    if (std::hypot(io.MousePos.x - rotHandleScr.x, io.MousePos.y - rotHandleScr.y) <= 11.0f)
                    {
                        hoveredLayerHandle = 5;
                    }
                    else
                    {
                        for (int ci = 0; ci < 4; ++ci)
                        {
                            if (std::hypot(io.MousePos.x - corners[ci].x, io.MousePos.y - corners[ci].y) <= 10.0f)
                            {
                                hoveredLayerHandle = ci + 1;
                                break;
                            }
                        }
                    }
                    if (hoveredLayerHandle < 0 && hasMouseCanvasPos_)
                    {
                        // 把鼠标画布坐标旋回图层局部空间判断是否在图层矩形内
                        const float dx = mouseCanvasPos_.x - cx;
                        const float dy = mouseCanvasPos_.y - cy;
                        const float locX = dx * cosR + dy * sinR;
                        const float locY = -dx * sinR + dy * cosR;
                        if (std::fabs(locX) <= hw && std::fabs(locY) <= hh)
                        {
                            hoveredLayerHandle = (Session().Tool() == ViewportTool::Rotate) ? 5 : 0;
                        }
                    }
                    if (hoveredLayerHandle == 5)
                    {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    }
                    else if (hoveredLayerHandle >= 1)
                    {
                        ImGui::SetMouseCursor((hoveredLayerHandle == 1 || hoveredLayerHandle == 3)
                                                  ? ImGuiMouseCursor_ResizeNWSE
                                                  : ImGuiMouseCursor_ResizeNESW);
                    }
                    else if (hoveredLayerHandle == 0)
                    {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    }

                    if (hoveredLayerHandle >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hasMouseCanvasPos_)
                    {
                        draggingLayerHandle_ = hoveredLayerHandle;
                        draggingLayerId_ = selLayer->id;
                        dragLayerStartMouse_ = mouseCanvasPos_;
                        dragLayerStartPos_ = lp;
                        dragLayerStartScale_ = ls;
                        dragLayerStartRotation_ = lr;
                        dragLayerStartAngle_ = std::atan2(mouseCanvasPos_.y - cy, mouseCanvasPos_.x - cx);
                    }
                }
            }
        }
        if (draggingLayerHandle_ >= 0)
        {
            const ImageLayer* dragLayer = Session().FindLayer(draggingLayerId_);
            if (dragLayer == nullptr)
            {
                draggingLayerHandle_ = -1;
                draggingLayerId_ = kNoLayer;
            }
            else
            {
                const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                const Vec2 curCanvas = camera_.ViewportToCanvas(localMouse, size.x, size.y);
                const float baseW = static_cast<float>(std::max<std::uint32_t>(1, dragLayer->width));
                const float baseH = static_cast<float>(std::max<std::uint32_t>(1, dragLayer->height));

                if (draggingLayerHandle_ == 0)
                {
                    draftLayerPos_ = Vec2{
                        dragLayerStartPos_.x + (curCanvas.x - dragLayerStartMouse_.x),
                        dragLayerStartPos_.y + (curCanvas.y - dragLayerStartMouse_.y),
                    };
                }
                else if (draggingLayerHandle_ == 5)
                {
                    const float startW = baseW * std::max(1e-4f, dragLayerStartScale_.x);
                    const float startH = baseH * std::max(1e-4f, dragLayerStartScale_.y);
                    const float cx = dragLayerStartPos_.x + startW * 0.5f;
                    const float cy = dragLayerStartPos_.y + startH * 0.5f;
                    const float curAngle = std::atan2(curCanvas.y - cy, curCanvas.x - cx);
                    float delta = curAngle - dragLayerStartAngle_;
                    constexpr float kPiF = 3.14159265358979323846f;
                    while (delta > kPiF) { delta -= 2.0f * kPiF; }
                    while (delta < -kPiF) { delta += 2.0f * kPiF; }
                    draftLayerRotation_ = dragLayerStartRotation_ + delta;
                }
                else
                {
                    const float startW = baseW * std::max(1e-4f, dragLayerStartScale_.x);
                    const float startH = baseH * std::max(1e-4f, dragLayerStartScale_.y);
                    // 以对角顶点为锚点缩放
                    const bool leftEdge = (draggingLayerHandle_ == 1 || draggingLayerHandle_ == 4);
                    const bool topEdge = (draggingLayerHandle_ == 1 || draggingLayerHandle_ == 2);
                    const float anchorX = leftEdge ? (dragLayerStartPos_.x + startW) : dragLayerStartPos_.x;
                    const float anchorY = topEdge ? (dragLayerStartPos_.y + startH) : dragLayerStartPos_.y;

                    float newW = std::max(8.0f, leftEdge ? (anchorX - curCanvas.x) : (curCanvas.x - anchorX));
                    float newH = std::max(8.0f, topEdge ? (anchorY - curCanvas.y) : (curCanvas.y - anchorY));
                    float newSx = newW / baseW;
                    float newSy = newH / baseH;

                    const bool uniform = lockLayerAspect_ && !io.KeyShift;
                    if (uniform)
                    {
                        const float ratioX = newSx / std::max(1e-4f, dragLayerStartScale_.x);
                        const float ratioY = newSy / std::max(1e-4f, dragLayerStartScale_.y);
                        const float uniRatio = std::max(0.02f, (std::fabs(ratioX - 1.0f) >= std::fabs(ratioY - 1.0f))
                                                                   ? ratioX
                                                                   : ratioY);
                        newSx = std::max(0.01f, dragLayerStartScale_.x * uniRatio);
                        newSy = std::max(0.01f, dragLayerStartScale_.y * uniRatio);
                        newW = baseW * newSx;
                        newH = baseH * newSy;
                    }

                    draftLayerScale_ = Vec2{newSx, newSy};
                    draftLayerPos_ = Vec2{
                        leftEdge ? (anchorX - newW) : anchorX,
                        topEdge ? (anchorY - newH) : anchorY,
                    };
                }

                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    const int finishedHandle = draggingLayerHandle_;
                    const LayerId finishedId = draggingLayerId_;
                    draggingLayerHandle_ = -1;
                    draggingLayerId_ = kNoLayer;
                    if (isAnimateMode)
                    {
                        const std::size_t clipIdx = EnsureActiveClip();
                        const double kt = SnapTimeToFrame(currentTimeSeconds_);
                        const bool keyPos = (finishedHandle == 0 || (finishedHandle >= 1 && finishedHandle <= 4));
                        const bool keyRot = (finishedHandle == 5);
                        const bool keyScale = (finishedHandle >= 1 && finishedHandle <= 4);
                        Session().SetLayerTransformKeyframes(
                            clipIdx, finishedId, kt, draftLayerPos_, draftLayerRotation_, draftLayerScale_,
                            keyPos, keyRot, keyScale);
                    }
                    else if (finishedHandle == 0)
                    {
                        Session().SetLayerPosition(finishedId, draftLayerPos_);
                    }
                    else if (finishedHandle == 5)
                    {
                        Session().SetLayerRotation(finishedId, draftLayerRotation_);
                    }
                    else
                    {
                        Session().SetLayerTransform(finishedId, draftLayerPos_, draftLayerScale_);
                    }
                }
            }
        }

        // 视口左键骨骼交互（非空格平移且非网格顶点/绑骨/权重/图钉/IK/图层拖拽时）
        if (!isPanning_ && !spaceHeld && !bindPickActive && !meshEditActive && !draggingMeshVertex_ && !weightEditActive &&
            !paintingWeightsDrag_ && !pinEditActive && !meshWarpEditActive && !draggingPin_ && !paintingPinBrush_ &&
            hoveredPinId == kNoPin && !draggingIkTarget_ && hoveredIkId == 0 && draggingLayerHandle_ < 0 &&
            hoveredLayerHandle < 0)
        {
            const ViewportTool tool = Session().Tool();

            if (!isAnimateMode && tool == ViewportTool::CreateBone)
            {
                if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hoveredBoneId == kNoBone)
                {
                    // 右键空白处取消当前父骨骼选中，方便直接拉出新的根骨骼
                    Session().SelectDocument();
                    selectedBoneIds_.clear();
                    statusNotice_ = "已取消父骨骼选中，接下来拖动将创建新的根骨骼。";
                    statusIsError_ = false;
                }
                if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hasMouseCanvasPos_)
                {
                    creatingBoneDrag_ = true;
                    createBoneStartCanvas_ = mouseCanvasPos_;
                    createBoneEndCanvas_ = mouseCanvasPos_;
                    createBoneStartScreen_ = io.MousePos;
                    createBoneClickBoneId_ = hoveredBoneId;
                }
                if (creatingBoneDrag_)
                {
                    const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                    createBoneEndCanvas_ = camera_.ViewportToCanvas(localMouse, size.x, size.y);
                    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                    {
                        creatingBoneDrag_ = false;
                        const float dragPx = std::hypot(io.MousePos.x - createBoneStartScreen_.x,
                                                        io.MousePos.y - createBoneStartScreen_.y);
                        if (dragPx < 5.0f && createBoneClickBoneId_ != kNoBone)
                        {
                            // Spine 工作流：创建骨骼模式下单击已有骨骼即可切换选中的父骨骼，再拖动拉出新的子骨骼。
                            SelectBoneWithModifiers(createBoneClickBoneId_, false, false);
                            statusNotice_ = "已选中父骨骼，拖动即可创建其子骨骼（右键空白处取消父级）。";
                            statusIsError_ = false;
                            createBoneClickBoneId_ = kNoBone;
                        }
                        else
                        {
                            createBoneClickBoneId_ = kNoBone;
                            const float dx = createBoneEndCanvas_.x - createBoneStartCanvas_.x;
                            const float dy = createBoneEndCanvas_.y - createBoneStartCanvas_.y;
                            const float worldLen = std::hypot(dx, dy);
                            const float worldAngle = (worldLen > 1e-3f) ? std::atan2(dy, dx) : 0.0f;

                            // 若当前已选中某根骨骼，新建骨骼自动成为其子骨骼（Spine 工作流）。
                            BoneId parentId = kNoBone;
                            glm::dmat3 parentInv(1.0);
                            if (Session().Selection().kind == SelectionKind::Bone && worldMatsOpt.has_value())
                            {
                                parentId = Session().Selection().boneId;
                                for (std::size_t i = 0; i < previewBones.size(); ++i)
                                {
                                    if (previewBones[i].id == parentId)
                                    {
                                        const glm::dmat3& pw = (*worldMatsOpt)[i];
                                        const double det = pw[0][0] * pw[1][1] - pw[0][1] * pw[1][0];
                                        if (std::fabs(det) > 1e-8)
                                        {
                                            parentInv = glm::inverse(pw);
                                        }
                                        break;
                                    }
                                }
                            }

                            const glm::dvec3 startLocal =
                                parentInv * glm::dvec3(createBoneStartCanvas_.x, createBoneStartCanvas_.y, 1.0);
                            const glm::dvec3 endLocal =
                                parentInv * glm::dvec3(createBoneEndCanvas_.x, createBoneEndCanvas_.y, 1.0);
                            const double ldx = endLocal.x - startLocal.x;
                            const double ldy = endLocal.y - startLocal.y;
                            const float localLen = static_cast<float>(std::hypot(ldx, ldy));
                            const float localAngle = (localLen > 1e-3f) ? static_cast<float>(std::atan2(ldy, ldx)) : worldAngle;

                            Transform2D localT;
                            localT.translation = Vec2{static_cast<float>(startLocal.x), static_cast<float>(startLocal.y)};
                            localT.rotationRadians = localAngle;
                            Session().CreateBone({}, parentId, localT, localLen < 2.0f ? 0.0f : localLen);
                            SyncDraftBoneFromSession();
                        }
                    }
                }
            }
            else
            {
                if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    if (tool == ViewportTool::Select)
                    {
                        if (hoveredBoneId != kNoBone)
                        {
                            SelectBoneWithModifiers(hoveredBoneId, shiftHeldVp, altHeldVp);
                        }
                        else
                        {
                            vpBoxSelectMode_ = 1;
                            vpBoxStart_ = io.MousePos;
                            vpBoxEnd_ = io.MousePos;
                        }
                    }
                    else if (hoveredBoneId != kNoBone &&
                             (shiftHeldVp || altHeldVp || Session().Selection().kind != SelectionKind::Bone ||
                              Session().Selection().boneId != hoveredBoneId))
                    {
                        SelectBoneWithModifiers(hoveredBoneId, shiftHeldVp, altHeldVp);
                    }

                    // 若处于移动/旋转/缩放工具且有选中骨骼（且未按 Shift/Alt 多选），启动视口拖拽变换。
                    if (!shiftHeldVp && !altHeldVp &&
                        (tool == ViewportTool::Translate || tool == ViewportTool::Rotate ||
                         tool == ViewportTool::Scale) &&
                        Session().Selection().kind == SelectionKind::Bone && worldMatsOpt.has_value() &&
                        hasMouseCanvasPos_)
                    {
                        const BoneId targetId = Session().Selection().boneId;
                        std::size_t targetIdx = previewBones.size();
                        for (std::size_t i = 0; i < previewBones.size(); ++i)
                        {
                            if (previewBones[i].id == targetId)
                            {
                                targetIdx = i;
                                break;
                            }
                        }
                        if (targetIdx < previewBones.size())
                        {
                            SyncDraftBoneFromSession();
                            transformingBoneDrag_ = true;
                            draggingBoneId_ = targetId;
                            dragStartCanvas_ = mouseCanvasPos_;
                            dragStartLocalTransform_ = draftBoneTransform_;
                            dragParentWorldInv_ = glm::dmat3(1.0);
                            dragParentDetSign_ = 1.0f;
                            dragRotateDeltaRad_ = 0.0f;

                            const glm::dmat3& bm = (*worldMatsOpt)[targetIdx];
                            dragGizmoAxisXWorld_ = Vec2{1.0f, 0.0f};
                            dragGizmoAxisYWorld_ = Vec2{0.0f, 1.0f};

                            if (hoveredGizmoAxis_ != GizmoAxis::None)
                            {
                                activeGizmoAxis_ = hoveredGizmoAxis_;
                            }
                            else if (tool == ViewportTool::Rotate)
                            {
                                activeGizmoAxis_ = GizmoAxis::Rotate;
                            }
                            else
                            {
                                activeGizmoAxis_ = GizmoAxis::XY;
                            }

                            const BoneId pid = previewBones[targetIdx].parentId;
                            std::size_t parentIdx = previewBones.size();
                            if (pid != kNoBone)
                            {
                                for (std::size_t i = 0; i < previewBones.size(); ++i)
                                {
                                    if (previewBones[i].id == pid)
                                    {
                                        parentIdx = i;
                                        const glm::dmat3& pw = (*worldMatsOpt)[i];
                                        const double det = pw[0][0] * pw[1][1] - pw[0][1] * pw[1][0];
                                        if (std::fabs(det) > 1e-8)
                                        {
                                            dragParentWorldInv_ = glm::inverse(pw);
                                        }
                                        const BoneTransformMode tmode = previewBones[targetIdx].transformMode;
                                        const bool inheritsReflection =
                                            (tmode == BoneTransformMode::Normal || tmode == BoneTransformMode::NoScale);
                                        if (inheritsReflection && det < 0.0)
                                        {
                                            dragParentDetSign_ = -1.0f;
                                        }
                                        break;
                                    }
                                }
                            }

                            // 按当前目标骨骼重新计算 Gizmo 轴方向（避免点击切换新骨骼首帧沿用旧骨骼轴向）
                            if (gizmoSpace_ == GizmoSpace::Local || tool == ViewportTool::Scale)
                            {
                                const float axLen = static_cast<float>(std::hypot(bm[0][0], bm[0][1]));
                                const float ayLen = static_cast<float>(std::hypot(bm[1][0], bm[1][1]));
                                if (axLen > 1e-5f)
                                {
                                    dragGizmoAxisXWorld_ = Vec2{static_cast<float>(bm[0][0]) / axLen,
                                                                static_cast<float>(bm[0][1]) / axLen};
                                }
                                if (ayLen > 1e-5f)
                                {
                                    dragGizmoAxisYWorld_ = Vec2{static_cast<float>(bm[1][0]) / ayLen,
                                                                static_cast<float>(bm[1][1]) / ayLen};
                                }
                            }
                            else if (gizmoSpace_ == GizmoSpace::Parent && parentIdx < previewBones.size())
                            {
                                const glm::dmat3& pm = (*worldMatsOpt)[parentIdx];
                                const float axLen = static_cast<float>(std::hypot(pm[0][0], pm[0][1]));
                                const float ayLen = static_cast<float>(std::hypot(pm[1][0], pm[1][1]));
                                if (axLen > 1e-5f)
                                {
                                    dragGizmoAxisXWorld_ = Vec2{static_cast<float>(pm[0][0]) / axLen,
                                                                static_cast<float>(pm[0][1]) / axLen};
                                }
                                if (ayLen > 1e-5f)
                                {
                                    dragGizmoAxisYWorld_ = Vec2{static_cast<float>(pm[1][0]) / ayLen,
                                                                static_cast<float>(pm[1][1]) / ayLen};
                                }
                            }

                            dragBoneOriginCanvas_ = Vec2{static_cast<float>(bm[2][0]), static_cast<float>(bm[2][1])};
                            const float rawStartDist = std::hypot(dragStartCanvas_.x - dragBoneOriginCanvas_.x,
                                                                  dragStartCanvas_.y - dragBoneOriginCanvas_.y);
                            dragScaleCenterHandle_ =
                                (activeGizmoAxis_ == GizmoAxis::XY) &&
                                (hoveredGizmoAxis_ == GizmoAxis::XY ||
                                 rawStartDist < 18.0f / std::max(0.1f, camera_.Zoom()));
                            dragStartAngle_ = std::atan2(dragStartCanvas_.y - dragBoneOriginCanvas_.y,
                                                         dragStartCanvas_.x - dragBoneOriginCanvas_.x);
                            dragStartDist_ = std::max(10.0f, rawStartDist);
                        }
                    }
                }

                if (transformingBoneDrag_)
                {
                    const Vec2 localMouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
                    const Vec2 curCanvas = camera_.ViewportToCanvas(localMouse, size.x, size.y);

                    if (tool == ViewportTool::Translate)
                    {
                        Vec2 deltaWorld{curCanvas.x - dragStartCanvas_.x, curCanvas.y - dragStartCanvas_.y};
                        if (activeGizmoAxis_ == GizmoAxis::X)
                        {
                            const float proj = deltaWorld.x * dragGizmoAxisXWorld_.x + deltaWorld.y * dragGizmoAxisXWorld_.y;
                            deltaWorld = Vec2{dragGizmoAxisXWorld_.x * proj, dragGizmoAxisXWorld_.y * proj};
                        }
                        else if (activeGizmoAxis_ == GizmoAxis::Y)
                        {
                            const float proj = deltaWorld.x * dragGizmoAxisYWorld_.x + deltaWorld.y * dragGizmoAxisYWorld_.y;
                            deltaWorld = Vec2{dragGizmoAxisYWorld_.x * proj, dragGizmoAxisYWorld_.y * proj};
                        }
                        const glm::dvec3 p0 = dragParentWorldInv_ * glm::dvec3(dragStartCanvas_.x, dragStartCanvas_.y, 1.0);
                        const glm::dvec3 p1 = dragParentWorldInv_ *
                                              glm::dvec3(dragStartCanvas_.x + deltaWorld.x, dragStartCanvas_.y + deltaWorld.y, 1.0);
                        draftBoneTransform_ = dragStartLocalTransform_;
                        draftBoneTransform_.translation.x += static_cast<float>(p1.x - p0.x);
                        draftBoneTransform_.translation.y += static_cast<float>(p1.y - p0.y);
                    }
                    else if (tool == ViewportTool::Rotate)
                    {
                        const float curAngle = std::atan2(curCanvas.y - dragBoneOriginCanvas_.y,
                                                          curCanvas.x - dragBoneOriginCanvas_.x);
                        float delta = curAngle - dragStartAngle_;
                        constexpr float kPiF = 3.14159265358979323846f;
                        while (delta > kPiF) { delta -= 2.0f * kPiF; }
                        while (delta < -kPiF) { delta += 2.0f * kPiF; }
                        dragRotateDeltaRad_ = delta;
                        draftBoneTransform_ = dragStartLocalTransform_;
                        draftBoneTransform_.rotationRadians += delta * dragParentDetSign_;
                    }
                    else if (tool == ViewportTool::Scale)
                    {
                        const Vec2 deltaWorld{curCanvas.x - dragStartCanvas_.x, curCanvas.y - dragStartCanvas_.y};
                        const float refLen = std::max(24.0f, kGizmoAxisLen / camera_.Zoom());
                        draftBoneTransform_ = dragStartLocalTransform_;
                        if (activeGizmoAxis_ == GizmoAxis::X)
                        {
                            const float proj = deltaWorld.x * dragGizmoAxisXWorld_.x + deltaWorld.y * dragGizmoAxisXWorld_.y;
                            const float factor = std::max(0.05f, 1.0f + proj / refLen);
                            draftBoneTransform_.scale.x = dragStartLocalTransform_.scale.x * factor;
                        }
                        else if (activeGizmoAxis_ == GizmoAxis::Y)
                        {
                            const float proj = deltaWorld.x * dragGizmoAxisYWorld_.x + deltaWorld.y * dragGizmoAxisYWorld_.y;
                            const float factor = std::max(0.05f, 1.0f + proj / refLen);
                            draftBoneTransform_.scale.y = dragStartLocalTransform_.scale.y * factor;
                        }
                        else if (dragScaleCenterHandle_)
                        {
                            const float proj = (deltaWorld.x - deltaWorld.y) * 0.70710678f;
                            const float ratio = std::max(0.05f, 1.0f + proj / refLen);
                            draftBoneTransform_.scale.x = dragStartLocalTransform_.scale.x * ratio;
                            draftBoneTransform_.scale.y = dragStartLocalTransform_.scale.y * ratio;
                        }
                        else
                        {
                            const float curDist = std::max(
                                1.0f, std::hypot(curCanvas.x - dragBoneOriginCanvas_.x, curCanvas.y - dragBoneOriginCanvas_.y));
                            const float ratio = std::max(0.05f, curDist / dragStartDist_);
                            draftBoneTransform_.scale.x = dragStartLocalTransform_.scale.x * ratio;
                            draftBoneTransform_.scale.y = dragStartLocalTransform_.scale.y * ratio;
                        }
                    }

                    if (isAnimateMode)
                    {
                        bool warnedConstraint = false;
                        if (tool == ViewportTool::Rotate)
                        {
                            for (const IkConstraint& ik : Session().Document().ikConstraints)
                            {
                                if (ik.enabled && ik.mix > 0.01f &&
                                    std::find(ik.boneIds.begin(), ik.boneIds.end(), draggingBoneId_) != ik.boneIds.end())
                                {
                                    statusNotice_ =
                                        "提示：该骨骼当前受 IK 约束控制，请直接拖动视口中的洋红/黄色十字 IK 目标（或在 IK 属性中取消勾选「启用 IK」）";
                                    statusIsError_ = false;
                                    warnedConstraint = true;
                                    break;
                                }
                            }
                        }
                        if (!warnedConstraint)
                        {
                            for (const PathConstraint& pc : Session().Document().pathConstraints)
                            {
                                if (pc.enabled && (pc.mixX > 0.01f || pc.mixY > 0.01f || pc.mixRotate > 0.01f) &&
                                    std::find(pc.boneIds.begin(), pc.boneIds.end(), draggingBoneId_) != pc.boneIds.end())
                                {
                                    statusNotice_ = "提示：该骨骼受路径约束「" + pc.name + "」控制，请拖动路径控制骨骼或目标骨骼";
                                    statusIsError_ = false;
                                    warnedConstraint = true;
                                    break;
                                }
                            }
                        }
                        if (!warnedConstraint)
                        {
                            for (const TransformConstraint& tc : Session().Document().transformConstraints)
                            {
                                if (tc.enabled &&
                                    (std::fabs(tc.mixX) > 0.01f || std::fabs(tc.mixY) > 0.01f ||
                                     std::fabs(tc.mixRotate) > 0.01f || std::fabs(tc.mixScaleX) > 0.01f ||
                                     std::fabs(tc.mixScaleY) > 0.01f) &&
                                    std::find(tc.boneIds.begin(), tc.boneIds.end(), draggingBoneId_) != tc.boneIds.end())
                                {
                                    statusNotice_ = "提示：该骨骼受变换约束「" + tc.name + "」控制，请拖动其目标控制骨骼";
                                    statusIsError_ = false;
                                    break;
                                }
                            }
                        }
                    }

                    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                    {
                        transformingBoneDrag_ = false;
                        activeGizmoAxis_ = GizmoAxis::None;
                        if (isAnimateMode)
                        {
                            if (autoKeyEnabled_)
                            {
                                KeyBoneTransformAtCurrentTime(draggingBoneId_,
                                                              draftBoneTransform_,
                                                              tool == ViewportTool::Translate,
                                                              tool == ViewportTool::Rotate,
                                                              tool == ViewportTool::Scale);
                            }
                            else
                            {
                                poseOverrideTimeSeconds_ = currentTimeSeconds_;
                                Session().SetBonePose(draggingBoneId_, draftBoneTransform_);
                            }
                        }
                        else
                        {
                            Session().SetBoneTransform(draggingBoneId_, draftBoneTransform_);
                        }
                        draggingBoneId_ = kNoBone;
                    }
                }
            }
        }

        // 视口框选更新与结算（1=骨骼，2=网格顶点，3=权重点）
        if (vpBoxSelectMode_ != 0)
        {
            vpBoxEnd_ = io.MousePos;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                const float x0 = std::min(vpBoxStart_.x, vpBoxEnd_.x);
                const float y0 = std::min(vpBoxStart_.y, vpBoxEnd_.y);
                const float x1 = std::max(vpBoxStart_.x, vpBoxEnd_.x);
                const float y1 = std::max(vpBoxStart_.y, vpBoxEnd_.y);
                const bool isClick = std::hypot(vpBoxEnd_.x - vpBoxStart_.x, vpBoxEnd_.y - vpBoxStart_.y) < 4.0f;
                const bool addMode = shiftHeldVp;

                if (vpBoxSelectMode_ == 1 && worldMatsOpt.has_value())
                {
                    if (!addMode)
                    {
                        selectedBoneIds_.clear();
                    }
                    else if (selectedBoneIds_.empty() && Session().Selection().kind == SelectionKind::Bone &&
                             Session().Selection().boneId != kNoBone)
                    {
                        selectedBoneIds_.insert(Session().Selection().boneId);
                    }
                    if (!isClick)
                    {
                        for (std::size_t i = 0; i < previewBones.size(); ++i)
                        {
                            const auto [oScr, tScr] = boneOriginAndTipScreen(i);
                            const ImVec2 mid((oScr.x + tScr.x) * 0.5f, (oScr.y + tScr.y) * 0.5f);
                            const bool inBox =
                                (oScr.x >= x0 && oScr.x <= x1 && oScr.y >= y0 && oScr.y <= y1) ||
                                (mid.x >= x0 && mid.x <= x1 && mid.y >= y0 && mid.y <= y1);
                            if (inBox)
                            {
                                const BoneId bid = previewBones[i].id;
                                if (addMode && selectedBoneIds_.contains(bid))
                                {
                                    selectedBoneIds_.erase(bid);
                                }
                                else
                                {
                                    selectedBoneIds_.insert(bid);
                                }
                            }
                        }
                        if (!(addMode && SelectedBindingLayer() != kNoLayer))
                        {
                            if (!selectedBoneIds_.empty())
                            {
                                if (Session().Selection().kind != SelectionKind::Bone ||
                                    !selectedBoneIds_.contains(Session().Selection().boneId))
                                {
                                    Session().SelectBone(*selectedBoneIds_.begin());
                                    SyncDraftBoneFromSession();
                                }
                            }
                            else
                            {
                                Session().SelectDocument();
                            }
                        }
                    }
                    else if (!addMode)
                    {
                        Session().SelectDocument();
                    }
                }
                else if ((vpBoxSelectMode_ == 2 || vpBoxSelectMode_ == 3) &&
                         Session().Selection().kind == SelectionKind::Mesh &&
                         Session().Selection().index < Session().Document().meshes.size())
                {
                    auto& targetSet = (vpBoxSelectMode_ == 2) ? selectedMeshVertices_ : selectedWeightVertices_;
                    if (!addMode)
                    {
                        targetSet.clear();
                    }
                    const Mesh& m = Session().Document().meshes[Session().Selection().index];
                    for (std::size_t vi = 0; vi < m.vertices.size(); ++vi)
                    {
                        const Vec2 vVp = camera_.CanvasToViewport(m.vertices[vi].position, size.x, size.y);
                        const ImVec2 p(origin.x + vVp.x, origin.y + vVp.y);
                        const bool hit = isClick ? (std::hypot(p.x - vpBoxEnd_.x, p.y - vpBoxEnd_.y) <= 10.0f)
                                                 : (p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1);
                        if (hit)
                        {
                            if (addMode && targetSet.find(vi) != targetSet.end())
                            {
                                targetSet.erase(vi);
                            }
                            else
                            {
                                targetSet.insert(vi);
                            }
                            if (isClick)
                            {
                                break;
                            }
                        }
                    }
                }
                else if (vpBoxSelectMode_ == 4 && worldMatsOpt.has_value() &&
                         Session().Selection().kind == SelectionKind::Mesh &&
                         Session().Selection().index < Session().Document().meshes.size())
                {
                    if (!isClick)
                    {
                        const std::size_t meshIdx = Session().Selection().index;
                        std::size_t touched = 0;
                        for (std::size_t i = 0; i < previewBones.size(); ++i)
                        {
                            const auto [oScr, tScr] = boneOriginAndTipScreen(i);
                            const ImVec2 mid((oScr.x + tScr.x) * 0.5f, (oScr.y + tScr.y) * 0.5f);
                            const bool inBox =
                                (oScr.x >= x0 && oScr.x <= x1 && oScr.y >= y0 && oScr.y <= y1) ||
                                (mid.x >= x0 && mid.x <= x1 && mid.y >= y0 && mid.y <= y1);
                            if (inBox)
                            {
                                ToggleBindBoneToMeshUi(meshIdx, previewBones[i].id, false, !addMode);
                                ++touched;
                            }
                        }
                        if (touched > 0)
                        {
                            statusNotice_ = "已框选更新网格绑定骨骼（共已绑 " +
                                            std::to_string(GetBoundBonesForMesh(meshIdx).size()) + " 根）";
                            statusIsError_ = false;
                        }
                    }
                }
                else if (vpBoxSelectMode_ == 5)
                {
                    const bool appendPins = io.KeyCtrl || addMode;
                    if (!appendPins)
                    {
                        selectedBoneIds_.clear();
                        selectedLayerIds_.clear();
                        selectedPinRefs_.clear();
                        selectedPinOrder_.clear();
                    }
                    if (!isClick)
                    {
                        const auto& meshes = Session().Document().meshes;
                        for (std::size_t mi = 0; mi < meshes.size(); ++mi)
                        {
                            if (pinEditActive && mi != editingPinMeshIndex_)
                            {
                                continue;
                            }
                            const auto& pinsToCheck = mi < posedPinsPerMesh.size() ? posedPinsPerMesh[mi] : meshes[mi].pins;
                            for (const Pin& pin : pinsToCheck)
                            {
                                const Vec2 posCanvas = pinDisplayCanvasPos(
                                    pin, isAnimateMode && (pin.kind == PinKind::Position || pin.kind == PinKind::Bend));
                                const Vec2 posVp = camera_.CanvasToViewport(posCanvas, size.x, size.y);
                                const ImVec2 posScr(origin.x + posVp.x, origin.y + posVp.y);
                                if (posScr.x >= x0 && posScr.x <= x1 && posScr.y >= y0 && posScr.y <= y1)
                                {
                                    const PinRef ref{mi, pin.id};
                                    if (selectedPinRefs_.insert(ref).second)
                                    {
                                        selectedPinOrder_.push_back(ref);
                                    }
                                }
                            }
                        }
                        if (!selectedPinOrder_.empty())
                        {
                            const PinRef& first = selectedPinOrder_.front();
                            Session().SelectPin(first.meshIndex, first.pinId);
                            statusNotice_ = "已框选 " + std::to_string(selectedPinOrder_.size()) +
                                            " 个图钉（可按 K 批量打帧，或在右侧仅对选中图钉应用自动飘动）";
                            statusIsError_ = false;
                        }
                    }
                }
                vpBoxSelectMode_ = 0;
            }
        }

        // 绘制视口内容（严格裁剪在视口矩形内）。
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 pMax(origin.x + size.x, origin.y + size.y);
        drawList->PushClipRect(origin, pMax, true);

        // 1) 工作区深色背景
        drawList->AddRectFilled(origin, pMax, IM_COL32(31, 32, 34, 255));

        // 2) 自适应工作区网格与原点参考线
        if (showGrid_)
        {
            const Vec2 visMin = camera_.ViewportToCanvas(Vec2{0.0f, 0.0f}, size.x, size.y);
            const Vec2 visMax = camera_.ViewportToCanvas(Vec2{size.x, size.y}, size.x, size.y);
            const float step = ViewportCamera::ComputeGridStep(camera_.Zoom(), 28.0f);

            const int startX = static_cast<int>(std::floor(visMin.x / step));
            const int endX = static_cast<int>(std::ceil(visMax.x / step));
            const int startY = static_cast<int>(std::floor(visMin.y / step));
            const int endY = static_cast<int>(std::ceil(visMax.y / step));

            const ImU32 minorCol = IM_COL32(255, 255, 255, 16);
            const ImU32 majorCol = IM_COL32(255, 255, 255, 34);
            const ImU32 axisXCol = IM_COL32(210, 85, 85, 120);
            const ImU32 axisYCol = IM_COL32(85, 185, 110, 120);

            for (int ix = startX; ix <= endX; ++ix)
            {
                const float cx = static_cast<float>(ix) * step;
                const Vec2 vp = camera_.CanvasToViewport(Vec2{cx, 0.0f}, size.x, size.y);
                const float sx = origin.x + vp.x;
                const ImU32 col = (ix == 0) ? axisYCol : ((ix % 5 == 0) ? majorCol : minorCol);
                drawList->AddLine(ImVec2(sx, origin.y), ImVec2(sx, pMax.y), col, ix == 0 ? 1.5f : 1.0f);
            }

            for (int iy = startY; iy <= endY; ++iy)
            {
                const float cy = static_cast<float>(iy) * step;
                const Vec2 vp = camera_.CanvasToViewport(Vec2{0.0f, cy}, size.x, size.y);
                const float sy = origin.y + vp.y;
                const ImU32 col = (iy == 0) ? axisXCol : ((iy % 5 == 0) ? majorCol : minorCol);
                drawList->AddLine(ImVec2(origin.x, sy), ImVec2(pMax.x, sy), col, iy == 0 ? 1.5f : 1.0f);
            }
        }

        // 3) 画布矩形（0,0 .. canvasWidth, canvasHeight）
        const Vec2 cMinVp = camera_.CanvasToViewport(Vec2{0.0f, 0.0f}, size.x, size.y);
        const Vec2 cMaxVp = camera_.CanvasToViewport(
            Vec2{static_cast<float>(canvasWidth_), static_cast<float>(canvasHeight_)}, size.x, size.y);
        const ImVec2 canvasMin(origin.x + cMinVp.x, origin.y + cMinVp.y);
        const ImVec2 canvasMax(origin.x + cMaxVp.x, origin.y + cMaxVp.y);

        drawList->AddRectFilled(canvasMin, canvasMax, IM_COL32(31, 32, 34, 255));

        // 画布透明棋盘格（仅绘制视口与画布交集部分，避免缩放过大时循环过多）。
        if (showCheckerboard_)
        {
            const ImVec2 clipMin(std::max(origin.x, canvasMin.x), std::max(origin.y, canvasMin.y));
            const ImVec2 clipMax(std::min(pMax.x, canvasMax.x), std::min(pMax.y, canvasMax.y));
            if (clipMax.x > clipMin.x && clipMax.y > clipMin.y)
            {
                drawList->PushClipRect(clipMin, clipMax, true);
                constexpr float tile = 12.0f;
                const ImU32 lightCol = IM_COL32(53, 55, 55, 255);
                const ImU32 darkCol = IM_COL32(40, 42, 42, 255);
                drawList->AddRectFilled(clipMin, clipMax, darkCol);
                const int colStart = static_cast<int>(std::floor((clipMin.x - canvasMin.x) / tile));
                const int colEnd = static_cast<int>(std::ceil((clipMax.x - canvasMin.x) / tile));
                const int rowStart = static_cast<int>(std::floor((clipMin.y - canvasMin.y) / tile));
                const int rowEnd = static_cast<int>(std::ceil((clipMax.y - canvasMin.y) / tile));
                for (int r = rowStart; r < rowEnd; ++r)
                {
                    for (int c = colStart; c < colEnd; ++c)
                    {
                        if (((r + c) & 1) == 0)
                        {
                            const ImVec2 tMin(canvasMin.x + static_cast<float>(c) * tile,
                                              canvasMin.y + static_cast<float>(r) * tile);
                            drawList->AddRectFilled(tMin, ImVec2(tMin.x + tile, tMin.y + tile), lightCol);
                        }
                    }
                }
                drawList->PopClipRect();
            }
        }

        // 画布背景色填充与边框
        const ImU32 bgCol = ImGui::ColorConvertFloat4ToU32(
            ImVec4(draftColor_[0], draftColor_[1], draftColor_[2], draftColor_[3]));
        drawList->AddRectFilled(canvasMin, canvasMax, bgCol);
        if (!showGrid_ && !showCheckerboard_)
        {
            const ImVec2 center{(canvasMin.x + canvasMax.x) * 0.5f, (canvasMin.y + canvasMax.y) * 0.5f};
            const ImU32 guide = IM_COL32(159, 164, 160, 54);
            drawList->AddLine({origin.x + 18.0f, center.y}, {pMax.x - 18.0f, center.y}, guide);
            drawList->AddLine({center.x, origin.y + 12.0f}, {center.x, pMax.y - 12.0f}, guide);
        }

        // 预先计算所有网格的当前显示顶点坐标（Animate 模式下实时蒙皮 + ARAP 图钉变形，Setup 模式下保持绑定位置）
        const auto& docMeshes = Session().Document().meshes;
        std::vector<std::vector<Vec2>> meshDisplayPositions(docMeshes.size());
        for (std::size_t mi = 0; mi < docMeshes.size(); ++mi)
        {
            const Mesh& m = docMeshes[mi];
            if (isAnimateMode)
            {
                const std::span<const Pin> posedPins =
                    mi < posedPinsPerMesh.size() ? std::span<const Pin>(posedPinsPerMesh[mi])
                                                 : std::span<const Pin>(m.pins);
                meshDisplayPositions[mi] = DeformMesh(
                    m, skinPaletteOpt.has_value() ? *skinPaletteOpt : SkinningPalette{}, posedPins);
            }
            if (meshDisplayPositions[mi].size() != m.vertices.size())
            {
                meshDisplayPositions[mi].resize(m.vertices.size());
                for (std::size_t vi = 0; vi < m.vertices.size(); ++vi)
                {
                    meshDisplayPositions[mi][vi] = m.vertices[vi].position;
                }
            }
            if (draggingMeshVertex_ && draggingMeshIndex_ == mi)
            {
                if (selectedMeshVertices_.size() > 1 &&
                    selectedMeshVertices_.find(draggingVertexIndex_) != selectedMeshVertices_.end())
                {
                    const Vec2 delta{draftVertexPos_.x - dragMeshStartCanvas_.x,
                                     draftVertexPos_.y - dragMeshStartCanvas_.y};
                    for (std::size_t vi : selectedMeshVertices_)
                    {
                        if (vi < meshDisplayPositions[mi].size())
                        {
                            meshDisplayPositions[mi][vi].x += delta.x;
                            meshDisplayPositions[mi][vi].y += delta.y;
                        }
                    }
                }
                else if (draggingVertexIndex_ < meshDisplayPositions[mi].size())
                {
                    meshDisplayPositions[mi][draggingVertexIndex_] = draftVertexPos_;
                }
            }
        }

        // 4) 按画家顺序（底 -> 顶）绘制所有可见图像图层；绑定了网格的图层按蒙皮三角形实时变形绘制，支持轨道遮罩（Track Matte）
        const auto& layers = Session().Document().layers;
        const EditorSelection& sel = Session().Selection();
        std::size_t maskedPoolSlot = 0;

        auto buildLayerNdcVerts = [&](const ImageLayer& targetLayer,
                                      std::vector<ViewportMatteVert>& outVerts,
                                      float& outOpacity) {
            outVerts.clear();
            const EvaluatedLayerTransform evalTf =
                isAnimateMode
                    ? EvaluateLayerTransformAtTime(Session().Document(),
                                                   targetLayer,
                                                   activeClipOpt,
                                                   currentTimeSeconds_,
                                                   loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp)
                    : EvaluatedLayerTransform{targetLayer.position, targetLayer.scale, targetLayer.rotationRadians};
            const bool useDraft =
                (sel.kind == SelectionKind::Layer && sel.layerId == targetLayer.id && draftLayerId_ == targetLayer.id &&
                 (!isAnimateMode || (draggingLayerHandle_ >= 0 && draggingLayerId_ == targetLayer.id)));
            const Vec2 pos = useDraft ? draftLayerPos_ : evalTf.position;
            const Vec2 sc = useDraft ? draftLayerScale_ : evalTf.scale;
            const float rot = useDraft ? draftLayerRotation_ : evalTf.rotationRadians;
            outOpacity = (sel.kind == SelectionKind::Layer && sel.layerId == targetLayer.id &&
                          draftLayerId_ == targetLayer.id)
                             ? draftLayerOpacity_
                             : targetLayer.opacity;
            const float invCw = 2.0f / std::max(1.0f, static_cast<float>(canvasWidth_));
            const float invCh = 2.0f / std::max(1.0f, static_cast<float>(canvasHeight_));
            auto toNdcX = [&](float x) { return x * invCw - 1.0f; };
            auto toNdcY = [&](float y) { return 1.0f - y * invCh; };

            const float sw = static_cast<float>(targetLayer.width) * std::max(1e-4f, sc.x);
            const float sh = static_cast<float>(targetLayer.height) * std::max(1e-4f, sc.y);
            const float cx = pos.x + sw * 0.5f;
            const float cy = pos.y + sh * 0.5f;

            const MeshWarpGrid targetWarp = ResolveViewportLayerWarp(targetLayer, isAnimateMode, activeClipOpt);
            const bool hasTargetWarp = IsMeshWarpValid(targetWarp);

            const auto bMeshIdx = Session().FindMeshIndexForLayer(targetLayer.id);
            if (bMeshIdx.has_value() && *bMeshIdx < docMeshes.size() &&
                !docMeshes[*bMeshIdx].vertices.empty() && docMeshes[*bMeshIdx].triangleIndices.size() >= 3)
            {
                const Mesh& bm = docMeshes[*bMeshIdx];
                const auto& dp = meshDisplayPositions[*bMeshIdx];
                const float baseSw = static_cast<float>(targetLayer.width) * std::max(1e-4f, targetLayer.scale.x);
                const float baseSh = static_cast<float>(targetLayer.height) * std::max(1e-4f, targetLayer.scale.y);
                const float rx = sw / std::max(1e-4f, baseSw);
                const float ry = sh / std::max(1e-4f, baseSh);
                const float dRot = rot - targetLayer.rotationRadians;
                const float bcx = targetLayer.position.x + baseSw * 0.5f;
                const float bcy = targetLayer.position.y + baseSh * 0.5f;
                const bool hasDelta = std::fabs(cx - bcx) > 1e-4f || std::fabs(cy - bcy) > 1e-4f ||
                                      std::fabs(dRot) > 1e-5f || std::fabs(rx - 1.0f) > 1e-4f ||
                                      std::fabs(ry - 1.0f) > 1e-4f;
                const float cBase = std::cos(targetLayer.rotationRadians);
                const float sBase = std::sin(targetLayer.rotationRadians);
                const float dCos = std::cos(dRot);
                const float dSin = std::sin(dRot);
                const std::vector<std::size_t> triOrder = SortMeshTrianglesByOverlap(bm);
                outVerts.reserve(triOrder.size() * 3);
                for (std::size_t t : triOrder)
                {
                    const std::uint32_t ids[3] = {
                        bm.triangleIndices[t * 3 + 0],
                        bm.triangleIndices[t * 3 + 1],
                        bm.triangleIndices[t * 3 + 2],
                    };
                    if (ids[0] >= bm.vertices.size() || ids[1] >= bm.vertices.size() || ids[2] >= bm.vertices.size())
                    {
                        continue;
                    }
                    for (std::uint32_t vi : ids)
                    {
                        Vec2 p = dp[vi];
                        if (hasTargetWarp)
                        {
                            const Vec2 uv = bm.vertices[vi].uv;
                            const Vec2 warpedUv = EvaluateMeshWarpUv(targetWarp, uv);
                            const float duPx = (warpedUv.x - uv.x) * baseSw;
                            const float dvPx = (warpedUv.y - uv.y) * baseSh;
                            p.x += duPx * cBase - dvPx * sBase;
                            p.y += duPx * sBase + dvPx * cBase;
                        }
                        if (hasDelta)
                        {
                            const float lx = (p.x - bcx) * rx;
                            const float ly = (p.y - bcy) * ry;
                            p.x = cx + lx * dCos - ly * dSin;
                            p.y = cy + lx * dSin + ly * dCos;
                        }
                        outVerts.push_back(ViewportMatteVert{toNdcX(p.x), toNdcY(p.y), bm.vertices[vi].uv.x, bm.vertices[vi].uv.y});
                    }
                }
                return;
            }

            if (hasTargetWarp)
            {
                std::vector<MeshWarpTriVert> warpTris;
                BuildMeshWarpTriangles(targetLayer, targetWarp, EvaluatedLayerTransform{pos, sc, rot}, warpTris);
                outVerts.reserve(warpTris.size());
                for (const MeshWarpTriVert& wv : warpTris)
                {
                    outVerts.push_back(ViewportMatteVert{toNdcX(wv.canvasPos.x), toNdcY(wv.canvasPos.y), wv.uv.x, wv.uv.y});
                }
                return;
            }

            const float hw = sw * 0.5f;
            const float hh = sh * 0.5f;
            const float cR = std::cos(rot);
            const float sR = std::sin(rot);
            auto corner = [&](float lx, float ly, float u, float v) -> ViewportMatteVert {
                return ViewportMatteVert{toNdcX(cx + lx * cR - ly * sR), toNdcY(cy + lx * sR + ly * cR), u, v};
            };
            const ViewportMatteVert tl = corner(-hw, -hh, 0.0f, 0.0f);
            const ViewportMatteVert tr = corner(+hw, -hh, 1.0f, 0.0f);
            const ViewportMatteVert br = corner(+hw, +hh, 1.0f, 1.0f);
            const ViewportMatteVert bl = corner(-hw, +hh, 0.0f, 1.0f);
            outVerts = {tl, tr, br, tl, br, bl};
        };

        std::unordered_set<LayerId> slotManagedLayers;
        if (!Session().Document().slots.empty())
        {
            for (const Skin& sk : Session().Document().skins)
            {
                for (const SkinEntry& entry : sk.entries)
                {
                    if (entry.attachment.layerId != kNoLayer)
                    {
                        slotManagedLayers.insert(entry.attachment.layerId);
                    }
                }
            }
        }

        for (const ImageLayer& layer : layers)
        {
            if (!slotManagedLayers.empty() && slotManagedLayers.contains(layer.id))
            {
                continue;
            }
            if (!IsLayerEffectivelyVisible(layer))
            {
                continue;
            }
            const auto texIt = layerTextures_.find(layer.id);
            if (texIt == layerTextures_.end() || texIt->second.srv == nullptr)
            {
                continue;
            }

            const EvaluatedLayerTransform evalLayerTf =
                isAnimateMode
                    ? EvaluateLayerTransformAtTime(Session().Document(),
                                                   layer,
                                                   activeClipOpt,
                                                   currentTimeSeconds_,
                                                   loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp)
                    : EvaluatedLayerTransform{layer.position, layer.scale, layer.rotationRadians};
            const bool useDraftLayer =
                (sel.kind == SelectionKind::Layer && sel.layerId == layer.id && draftLayerId_ == layer.id &&
                 (!isAnimateMode || (draggingLayerHandle_ >= 0 && draggingLayerId_ == layer.id)));
            const Vec2 layerPos = useDraftLayer ? draftLayerPos_ : evalLayerTf.position;
            const Vec2 layerScale = useDraftLayer ? draftLayerScale_ : evalLayerTf.scale;
            const float layerRot = useDraftLayer ? draftLayerRotation_ : evalLayerTf.rotationRadians;
            const float layerOpacity = (sel.kind == SelectionKind::Layer && sel.layerId == layer.id &&
                                        draftLayerId_ == layer.id)
                                           ? draftLayerOpacity_
                                           : layer.opacity;
            const int alphaByte = static_cast<int>(std::clamp(layerOpacity, 0.0f, 1.0f) * 255.0f + 0.5f);

            const float scaledW = static_cast<float>(layer.width) * std::max(1e-4f, layerScale.x);
            const float scaledH = static_cast<float>(layer.height) * std::max(1e-4f, layerScale.y);
            const float lcx = layerPos.x + scaledW * 0.5f;
            const float lcy = layerPos.y + scaledH * 0.5f;
            const float lhw = scaledW * 0.5f;
            const float lhh = scaledH * 0.5f;
            const float lCos = std::cos(layerRot);
            const float lSin = std::sin(layerRot);
            auto layerQuadPtScr = [&](float lx, float ly) -> ImVec2 {
                const Vec2 cPos{lcx + lx * lCos - ly * lSin, lcy + lx * lSin + ly * lCos};
                const Vec2 vp = camera_.CanvasToViewport(cPos, size.x, size.y);
                return ImVec2(origin.x + vp.x, origin.y + vp.y);
            };
            const ImVec2 lCorners[4] = {
                layerQuadPtScr(-lhw, -lhh),
                layerQuadPtScr(+lhw, -lhh),
                layerQuadPtScr(+lhw, +lhh),
                layerQuadPtScr(-lhw, +lhh),
            };

            const ImageLayer* matteLayer = nullptr;
            if (layer.matteMode != TrackMatteMode::None && layer.matteLayerId != kNoLayer &&
                layer.matteLayerId != layer.id)
            {
                matteLayer = Session().FindLayer(layer.matteLayerId);
            }

            if (matteLayer != nullptr)
            {
                std::vector<ViewportMatteVert> targetVerts;
                std::vector<ViewportMatteVert> matteVerts;
                float tOp = layerOpacity;
                float mOp = matteLayer->opacity;
                buildLayerNdcVerts(layer, targetVerts, tOp);
                buildLayerNdcVerts(*matteLayer, matteVerts, mOp);
                ID3D11ShaderResourceView* maskedSrv = RenderViewportMaskedLayer(
                    layer, targetVerts, tOp, *matteLayer, matteVerts, mOp, maskedPoolSlot);
                if (maskedSrv != nullptr)
                {
                    ++maskedPoolSlot;
                    const Vec2 cTL = camera_.CanvasToViewport(Vec2{0.0f, 0.0f}, size.x, size.y);
                    const Vec2 cTR = camera_.CanvasToViewport(Vec2{static_cast<float>(canvasWidth_), 0.0f}, size.x, size.y);
                    const Vec2 cBR = camera_.CanvasToViewport(
                        Vec2{static_cast<float>(canvasWidth_), static_cast<float>(canvasHeight_)}, size.x, size.y);
                    const Vec2 cBL = camera_.CanvasToViewport(Vec2{0.0f, static_cast<float>(canvasHeight_)}, size.x, size.y);
                    drawList->AddImageQuad(reinterpret_cast<ImTextureID>(maskedSrv),
                                           ImVec2(origin.x + cTL.x, origin.y + cTL.y),
                                           ImVec2(origin.x + cTR.x, origin.y + cTR.y),
                                           ImVec2(origin.x + cBR.x, origin.y + cBR.y),
                                           ImVec2(origin.x + cBL.x, origin.y + cBL.y),
                                           ImVec2(0.0f, 0.0f),
                                           ImVec2(1.0f, 0.0f),
                                           ImVec2(1.0f, 1.0f),
                                           ImVec2(0.0f, 1.0f),
                                           IM_COL32(255, 255, 255, 255));
                }
            }
            else
            {
                const MeshWarpGrid activeWarp = ResolveViewportLayerWarp(layer, isAnimateMode, activeClipOpt);
                const bool hasValidWarp = IsMeshWarpValid(activeWarp);
                const auto boundMeshIdx = Session().FindMeshIndexForLayer(layer.id);
                if (boundMeshIdx.has_value() && *boundMeshIdx < docMeshes.size() &&
                    !docMeshes[*boundMeshIdx].vertices.empty() && docMeshes[*boundMeshIdx].triangleIndices.size() >= 3)
                {
                    const Mesh& boundMesh = docMeshes[*boundMeshIdx];
                    const auto& dispPos = meshDisplayPositions[*boundMeshIdx];
                    const float baseScaledW = static_cast<float>(layer.width) * std::max(1e-4f, layer.scale.x);
                    const float baseScaledH = static_cast<float>(layer.height) * std::max(1e-4f, layer.scale.y);
                    const float ratioX = scaledW / std::max(1e-4f, baseScaledW);
                    const float ratioY = scaledH / std::max(1e-4f, baseScaledH);
                    const float deltaRot = layerRot - layer.rotationRadians;
                    const float baseCx = layer.position.x + baseScaledW * 0.5f;
                    const float baseCy = layer.position.y + baseScaledH * 0.5f;
                    const bool hasLayerDelta =
                        std::fabs(lcx - baseCx) > 1e-4f || std::fabs(lcy - baseCy) > 1e-4f ||
                        std::fabs(deltaRot) > 1e-5f || std::fabs(ratioX - 1.0f) > 1e-4f ||
                        std::fabs(ratioY - 1.0f) > 1e-4f;
                    const float cBase = std::cos(layer.rotationRadians);
                    const float sBase = std::sin(layer.rotationRadians);
                    const float dCos = std::cos(deltaRot);
                    const float dSin = std::sin(deltaRot);
                    std::vector<ImVec2> scrVerts;
                    scrVerts.reserve(dispPos.size());
                    for (std::size_t vi = 0; vi < dispPos.size(); ++vi)
                    {
                        Vec2 p = dispPos[vi];
                        if (hasValidWarp && vi < boundMesh.vertices.size())
                        {
                            const Vec2 uv = boundMesh.vertices[vi].uv;
                            const Vec2 warpedUv = EvaluateMeshWarpUv(activeWarp, uv);
                            const float duPx = (warpedUv.x - uv.x) * baseScaledW;
                            const float dvPx = (warpedUv.y - uv.y) * baseScaledH;
                            p.x += duPx * cBase - dvPx * sBase;
                            p.y += duPx * sBase + dvPx * cBase;
                        }
                        if (hasLayerDelta)
                        {
                            const float lx = (p.x - baseCx) * ratioX;
                            const float ly = (p.y - baseCy) * ratioY;
                            p.x = lcx + lx * dCos - ly * dSin;
                            p.y = lcy + lx * dSin + ly * dCos;
                        }
                        const Vec2 vp = camera_.CanvasToViewport(p, size.x, size.y);
                        scrVerts.emplace_back(origin.x + vp.x, origin.y + vp.y);
                    }
                    DrawTexturedMesh(
                        drawList, texIt->second.srv, scrVerts, boundMesh, IM_COL32(255, 255, 255, alphaByte));
                }
                else if (hasValidWarp)
                {
                    std::vector<MeshWarpTriVert> warpTris;
                    BuildMeshWarpTriangles(
                        layer, activeWarp, EvaluatedLayerTransform{layerPos, layerScale, layerRot}, warpTris);
                    DrawMeshWarpTriangles(drawList,
                                          texIt->second.srv,
                                          warpTris,
                                          camera_,
                                          origin,
                                          size,
                                          IM_COL32(255, 255, 255, alphaByte));
                }
                else
                {
                    drawList->AddImageQuad(reinterpret_cast<ImTextureID>(texIt->second.srv),
                                           lCorners[0],
                                           lCorners[1],
                                           lCorners[2],
                                           lCorners[3],
                                           ImVec2(0.0f, 0.0f),
                                           ImVec2(1.0f, 0.0f),
                                           ImVec2(1.0f, 1.0f),
                                           ImVec2(0.0f, 1.0f),
                                           IM_COL32(255, 255, 255, alphaByte));
                }
            }

            if (sel.kind == SelectionKind::Layer && sel.layerId == layer.id)
            {
                drawList->AddPolyline(lCorners, 4, IM_COL32(80, 210, 255, 235), ImDrawFlags_Closed, 1.8f);

                // 顶部旋转手柄（PS/Figma 风格小圆柄 + 实时角度提示）
                const ImVec2 topMid = layerQuadPtScr(0.0f, -lhh);
                const ImVec2 rotHandleScr(topMid.x + lSin * 24.0f, topMid.y - lCos * 24.0f);
                const bool rotHi = (hoveredLayerHandle == 5 || draggingLayerHandle_ == 5);
                drawList->AddLine(topMid, rotHandleScr, IM_COL32(80, 210, 255, 220), 1.5f);
                drawList->AddCircleFilled(
                    rotHandleScr, rotHi ? 6.5f : 5.0f, rotHi ? IM_COL32(255, 230, 80, 255) : IM_COL32(245, 250, 255, 255));
                drawList->AddCircle(rotHandleScr, rotHi ? 6.5f : 5.0f, IM_COL32(20, 140, 210, 255), 16, 1.5f);
                if (draggingLayerHandle_ == 5)
                {
                    char rotBuf[32] = {};
                    std::snprintf(rotBuf, sizeof(rotBuf), "%.1f°", layerRot * kRadToDeg);
                    drawList->AddText(ImVec2(rotHandleScr.x + 10.0f, rotHandleScr.y - 8.0f),
                                      IM_COL32(255, 240, 120, 255),
                                      rotBuf);
                }

                // 绘制 AE/PS 风格四角缩放控制点
                for (int ci = 0; ci < 4; ++ci)
                {
                    const bool hi = (hoveredLayerHandle == ci + 1 || draggingLayerHandle_ == ci + 1);
                    const float hs = hi ? 6.0f : 4.5f;
                    drawList->AddRectFilled(ImVec2(lCorners[ci].x - hs, lCorners[ci].y - hs),
                                            ImVec2(lCorners[ci].x + hs, lCorners[ci].y + hs),
                                            hi ? IM_COL32(255, 230, 80, 255) : IM_COL32(245, 250, 255, 255));
                    drawList->AddRect(ImVec2(lCorners[ci].x - hs, lCorners[ci].y - hs),
                                      ImVec2(lCorners[ci].x + hs, lCorners[ci].y + hs),
                                      IM_COL32(20, 140, 210, 255),
                                      0.0f,
                                      0,
                                      1.4f);
                }
            }
        }

        // 4.2) 绘制 Spine 插槽（Slots：按 DrawOrder、激活皮肤、Region/Mesh/LinkedMesh 与着色）
        // 直接复用视口主循环已算好的实时骨骼矩阵（worldMatsOpt / skinPaletteOpt，含实时拖拽草稿、
        // Animate 姿态覆盖、IK、变换/路径约束、飘动与物理），保证拖动骨骼时插槽与网格实时跟随！
        if (!Session().Document().slots.empty())
        {
            const RigDocument& slotDoc = Session().Document();
            const AnimationPlayback slotPlayback =
                loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
            const EvaluatedSlotState slotState = EvaluateSlotsAtTime(
                slotDoc, isAnimateMode ? activeClipOpt : std::nullopt, currentTimeSeconds_, slotPlayback);

            const bool canReuseLiveMats =
                worldMatsOpt.has_value() && worldMatsOpt->size() == slotDoc.bones.size();
            std::optional<std::vector<glm::dmat3>> fallbackWorlds;
            if (!canReuseLiveMats && !slotDoc.bones.empty())
            {
                fallbackWorlds = SolveBoneWorldTransforms(
                    slotDoc.bones,
                    livePose.size() == slotDoc.bones.size() ? std::span<const Transform2D>(livePose)
                                                            : std::span<const Transform2D>{});
            }
            const std::vector<glm::dmat3>* activeBoneWorlds =
                canReuseLiveMats ? &*worldMatsOpt : (fallbackWorlds.has_value() ? &*fallbackWorlds : nullptr);

            const bool canReuseSkin =
                skinPaletteOpt.has_value() && canReuseLiveMats;
            std::optional<SkinningPalette> fallbackSkin;
            if (!canReuseSkin && isAnimateMode && !slotDoc.bones.empty() && livePose.size() == slotDoc.bones.size())
            {
                fallbackSkin = BuildSkinningPalette(slotDoc.bones, livePose);
            }
            const SkinningPalette* activeSkinPalette =
                canReuseSkin ? &*skinPaletteOpt : (fallbackSkin.has_value() ? &*fallbackSkin : nullptr);

            std::unordered_map<BoneId, std::size_t> slotBoneIdx;
            slotBoneIdx.reserve(slotDoc.bones.size());
            for (std::size_t bi = 0; bi < slotDoc.bones.size(); ++bi)
            {
                slotBoneIdx[slotDoc.bones[bi].id] = bi;
            }

            for (const std::size_t sIdx : slotState.drawOrder)
            {
                if (sIdx >= slotState.slots.size())
                {
                    continue;
                }
                const EvaluatedSlot& evSlot = slotState.slots[sIdx];
                if (!evSlot.visible || evSlot.attachmentName.empty() || evSlot.color.a <= 0.0f)
                {
                    continue;
                }
                const ResolvedAttachment resolved =
                    ResolveSlotAttachment(slotDoc, evSlot.slotId, evSlot.attachmentName);
                if (resolved.attachment == nullptr)
                {
                    continue;
                }
                const Attachment& att = *resolved.attachment;
                if (att.type != AttachmentType::Region &&
                    att.type != AttachmentType::Mesh &&
                    att.type != AttachmentType::LinkedMesh)
                {
                    continue;
                }
                const auto texIt = layerTextures_.find(att.layerId);
                if (texIt == layerTextures_.end() || texIt->second.srv == nullptr)
                {
                    continue;
                }

                const int tintR = static_cast<int>(std::clamp(evSlot.color.r * att.color.r, 0.0f, 1.0f) * 255.0f + 0.5f);
                const int tintG = static_cast<int>(std::clamp(evSlot.color.g * att.color.g, 0.0f, 1.0f) * 255.0f + 0.5f);
                const int tintB = static_cast<int>(std::clamp(evSlot.color.b * att.color.b, 0.0f, 1.0f) * 255.0f + 0.5f);
                const int tintA = static_cast<int>(std::clamp(evSlot.color.a * att.color.a, 0.0f, 1.0f) * 255.0f + 0.5f);
                const ImU32 tintCol = IM_COL32(tintR, tintG, tintB, tintA);

                glm::dmat3 boneWorld(1.0);
                if (activeBoneWorlds != nullptr && evSlot.boneId != kNoBone)
                {
                    const auto bIt = slotBoneIdx.find(evSlot.boneId);
                    if (bIt != slotBoneIdx.end() && bIt->second < activeBoneWorlds->size())
                    {
                        boneWorld = (*activeBoneWorlds)[bIt->second];
                    }
                }

                if (att.type == AttachmentType::Region)
                {
                    const auto corners = ComputeRegionAttachmentCorners(att, boneWorld);
                    ImVec2 sc[4];
                    for (int ci = 0; ci < 4; ++ci)
                    {
                        const Vec2 vp = camera_.CanvasToViewport(corners[ci], size.x, size.y);
                        sc[ci] = ImVec2(origin.x + vp.x, origin.y + vp.y);
                    }
                    drawList->AddImageQuad(reinterpret_cast<ImTextureID>(texIt->second.srv),
                                           sc[0], sc[1], sc[2], sc[3],
                                           ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f),
                                           ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f),
                                           tintCol);
                    if (sel.kind == SelectionKind::Slot && sel.slotId == evSlot.slotId)
                    {
                        drawList->AddPolyline(sc, 4, IM_COL32(160, 235, 90, 240), ImDrawFlags_Closed, 1.8f);
                    }
                }
                else
                {
                    const Attachment* geom = resolved.geometrySource != nullptr ? resolved.geometrySource : &att;
                    if (geom->vertices.empty() || geom->triangleIndices.size() < 3)
                    {
                        continue;
                    }
                    Mesh tmpMesh;
                    tmpMesh.vertices = geom->vertices;
                    tmpMesh.triangleIndices = geom->triangleIndices;
                    tmpMesh.deformationMode = DeformationMode::BonesOnly;
                    if (isAnimateMode && activeClipOpt.has_value())
                    {
                        const std::string primarySkin =
                            slotDoc.activeSkinNames.empty() ? std::string("default") : slotDoc.activeSkinNames.back();
                        const std::vector<Vec2> deformOffsets = EvaluateDeformOffsets(
                            slotDoc, primarySkin, evSlot.slotId, evSlot.attachmentName,
                            tmpMesh.vertices.size(), activeClipOpt, currentTimeSeconds_, slotPlayback);
                        for (std::size_t vi = 0; vi < deformOffsets.size() && vi < tmpMesh.vertices.size(); ++vi)
                        {
                            tmpMesh.vertices[vi].position.x += deformOffsets[vi].x;
                            tmpMesh.vertices[vi].position.y += deformOffsets[vi].y;
                        }
                    }
                    std::vector<Vec2> deformed = DeformMesh(
                        tmpMesh, activeSkinPalette != nullptr ? *activeSkinPalette : SkinningPalette{}, {});
                    if (deformed.size() != geom->vertices.size())
                    {
                        deformed.resize(geom->vertices.size());
                        for (std::size_t vi = 0; vi < geom->vertices.size(); ++vi)
                        {
                            deformed[vi] = geom->vertices[vi].position;
                        }
                    }
                    const std::size_t triCount = geom->triangleIndices.size() / 3;
                    drawList->PushTextureID(reinterpret_cast<ImTextureID>(texIt->second.srv));
                    for (std::size_t t = 0; t < triCount; ++t)
                    {
                        const std::uint32_t i0 = geom->triangleIndices[t * 3 + 0];
                        const std::uint32_t i1 = geom->triangleIndices[t * 3 + 1];
                        const std::uint32_t i2 = geom->triangleIndices[t * 3 + 2];
                        if (i0 >= deformed.size() || i1 >= deformed.size() || i2 >= deformed.size())
                        {
                            continue;
                        }
                        const Vec2 v0 = camera_.CanvasToViewport(deformed[i0], size.x, size.y);
                        const Vec2 v1 = camera_.CanvasToViewport(deformed[i1], size.x, size.y);
                        const Vec2 v2 = camera_.CanvasToViewport(deformed[i2], size.x, size.y);
                        drawList->PrimReserve(3, 3);
                        drawList->PrimVtx(ImVec2(origin.x + v0.x, origin.y + v0.y),
                                          ImVec2(geom->vertices[i0].uv.x, geom->vertices[i0].uv.y), tintCol);
                        drawList->PrimVtx(ImVec2(origin.x + v1.x, origin.y + v1.y),
                                          ImVec2(geom->vertices[i1].uv.x, geom->vertices[i1].uv.y), tintCol);
                        drawList->PrimVtx(ImVec2(origin.x + v2.x, origin.y + v2.y),
                                          ImVec2(geom->vertices[i2].uv.x, geom->vertices[i2].uv.y), tintCol);
                    }
                    drawList->PopTextureID();
                }
            }
        }

        if (showCanvasOutline_)
        {
            drawList->AddRect(canvasMin, canvasMax, IM_COL32(171, 174, 179, 185));
        }

        // 4.3) 洋葱皮（Ghosting / Onion Skinning）：在 Animate 模式下绘制前/后帧骨骼残影
        if (showOnionSkin_ && isAnimateMode && activeClipOpt.has_value() &&
            !Session().Document().bones.empty())
        {
            const RigDocument& ghostDoc = Session().Document();
            const double frameStep = 1.0 / std::max<double>(1.0, timelineFps_);
            const AnimationPlayback ghostPlayback =
                loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp;
            const std::pair<double, ImU32> ghosts[2] = {
                {currentTimeSeconds_ - frameStep, IM_COL32(70, 230, 175, 130)}, // 前一帧：青绿色
                {currentTimeSeconds_ + frameStep, IM_COL32(235, 95, 210, 130)}, // 后一帧：洋红色
            };
            for (const auto& [gt, gCol] : ghosts)
            {
                const auto gPose = EvaluateDocumentPoseAtTime(
                    ghostDoc, activeClipOpt, gt, ghostPlayback, false);
                const auto gWorlds = SolveBoneWorldTransforms(ghostDoc.bones, gPose);
                if (!gWorlds.has_value())
                {
                    continue;
                }
                for (std::size_t bi = 0; bi < ghostDoc.bones.size(); ++bi)
                {
                    const glm::dmat3& m = (*gWorlds)[bi];
                    const Vec2 p0{static_cast<float>(m[2][0]), static_cast<float>(m[2][1])};
                    const float len = std::max(12.0f, ghostDoc.bones[bi].length);
                    const glm::dvec3 tipW = m * glm::dvec3(len, 0.0, 1.0);
                    const Vec2 p1{static_cast<float>(tipW.x), static_cast<float>(tipW.y)};
                    const Vec2 vp0 = camera_.CanvasToViewport(p0, size.x, size.y);
                    const Vec2 vp1 = camera_.CanvasToViewport(p1, size.x, size.y);
                    const ImVec2 s0(origin.x + vp0.x, origin.y + vp0.y);
                    const ImVec2 s1(origin.x + vp1.x, origin.y + vp1.y);
                    drawList->AddLine(s0, s1, gCol, 2.0f);
                    drawList->AddCircleFilled(s0, 3.0f, gCol);
                }
            }
        }

        // 4.5) 绘制网格三角线框、权重热力图/饼图与顶点
        if (showMeshes_ || showWeightsOverlay_ || weightEditActive || meshTraceDialogOpen_)
        {
            const auto& meshes = Session().Document().meshes;
            bool drewTracePreview = false;
            for (std::size_t mi = 0; mi < meshes.size(); ++mi)
            {
                const bool useTracePreview =
                    (meshTraceDialogOpen_ && meshTracePreview_.has_value() && meshes[mi].layerId == meshTraceLayerId_);
                if (useTracePreview)
                {
                    drewTracePreview = true;
                }
                const bool usePaintPreview = (!useTracePreview && paintingWeightsDrag_ && paintingMeshIndex_ == mi &&
                                              weightPaintPreviewMesh_.vertices.size() == meshes[mi].vertices.size());
                const Mesh& mesh =
                    useTracePreview ? *meshTracePreview_ : (usePaintPreview ? weightPaintPreviewMesh_ : meshes[mi]);
                const bool isSelectedMesh =
                    useTracePreview ||
                    (Session().Selection().kind == SelectionKind::Mesh && Session().Selection().index == mi);
                const bool drawWeightsForThisMesh =
                    !useTracePreview &&
                    ((weightEditActive && isSelectedMesh) || (showWeightsOverlay_ && (isSelectedMesh || !weightEditActive)));

                auto vertexScreenPos = [&](std::size_t vi) -> ImVec2 {
                    const Vec2 pos = (!useTracePreview && mi < meshDisplayPositions.size() &&
                                      vi < meshDisplayPositions[mi].size())
                                         ? meshDisplayPositions[mi][vi]
                                         : mesh.vertices[vi].position;
                    const Vec2 vp = camera_.CanvasToViewport(pos, size.x, size.y);
                    return ImVec2(origin.x + vp.x, origin.y + vp.y);
                };

                // 权重彩色底纹 / 单骨热力图填充（受 Spine 风格「叠加 Overlay」开关控制）
                if (drawWeightsForThisMesh && showWeightSurfaceOverlay_)
                {
                    for (std::size_t ti = 0; ti + 2 < mesh.triangleIndices.size(); ti += 3)
                    {
                        const std::uint32_t i0 = mesh.triangleIndices[ti + 0];
                        const std::uint32_t i1 = mesh.triangleIndices[ti + 1];
                        const std::uint32_t i2 = mesh.triangleIndices[ti + 2];
                        if (i0 < mesh.vertices.size() && i1 < mesh.vertices.size() && i2 < mesh.vertices.size())
                        {
                            ImU32 fillTriCol = 0;
                            if (weightViewMode_ == WeightViewMode::Heatmap && activeWeightBoneId_ != kNoBone)
                            {
                                const float avgW = (GetVertexBoneWeight(mesh.vertices[i0], activeWeightBoneId_) +
                                                    GetVertexBoneWeight(mesh.vertices[i1], activeWeightBoneId_) +
                                                    GetVertexBoneWeight(mesh.vertices[i2], activeWeightBoneId_)) /
                                                   3.0f;
                                fillTriCol = HeatmapColorU32(avgW, 135);
                            }
                            else
                            {
                                // 多骨模式：将三角形三顶点按各自骨骼颜色混合后的平均色半透明叠加
                                const ImU32 c0 = BlendedVertexWeightColorU32(mesh.vertices[i0], 78);
                                const ImU32 c1 = BlendedVertexWeightColorU32(mesh.vertices[i1], 78);
                                const ImU32 c2 = BlendedVertexWeightColorU32(mesh.vertices[i2], 78);
                                const int r = ((c0 & 0xFF) + (c1 & 0xFF) + (c2 & 0xFF)) / 3;
                                const int g = (((c0 >> 8) & 0xFF) + ((c1 >> 8) & 0xFF) + ((c2 >> 8) & 0xFF)) / 3;
                                const int b = (((c0 >> 16) & 0xFF) + ((c1 >> 16) & 0xFF) + ((c2 >> 16) & 0xFF)) / 3;
                                const int a = (((c0 >> 24) & 0xFF) + ((c1 >> 24) & 0xFF) + ((c2 >> 24) & 0xFF)) / 3;
                                fillTriCol = IM_COL32(r, g, b, a);
                            }
                            drawList->AddTriangleFilled(
                                vertexScreenPos(i0), vertexScreenPos(i1), vertexScreenPos(i2), fillTriCol);
                        }
                    }
                }

                if (showMeshes_ || drawWeightsForThisMesh)
                {
                    const ImU32 wireCol =
                        isSelectedMesh ? IM_COL32(70, 235, 165, 215) : IM_COL32(110, 195, 210, 115);

                    for (std::size_t ti = 0; ti + 2 < mesh.triangleIndices.size(); ti += 3)
                    {
                        const std::uint32_t i0 = mesh.triangleIndices[ti + 0];
                        const std::uint32_t i1 = mesh.triangleIndices[ti + 1];
                        const std::uint32_t i2 = mesh.triangleIndices[ti + 2];
                        if (i0 < mesh.vertices.size() && i1 < mesh.vertices.size() && i2 < mesh.vertices.size())
                        {
                            drawList->AddTriangle(vertexScreenPos(i0),
                                                  vertexScreenPos(i1),
                                                  vertexScreenPos(i2),
                                                  wireCol,
                                                  isSelectedMesh ? 1.1f : 0.9f);
                        }
                    }

                    // Spine 风格：用醒目橙色粗线标出外轮廓边（Hull），区分外轮廓与内部三角边
                    const std::size_t hullN = std::min<std::size_t>(mesh.hullVertexCount, mesh.vertices.size());
                    if (hullN >= 3)
                    {
                        for (std::size_t ei = 0; ei < hullN; ++ei)
                        {
                            const bool isHoveredEdge = (isSelectedMesh && meshEditActive && hoveredHullEdgeIdx == ei);
                            const ImU32 hullCol =
                                isHoveredEdge
                                    ? IM_COL32(255, 240, 80, 255)
                                    : (isSelectedMesh ? IM_COL32(255, 145, 45, 245) : IM_COL32(235, 145, 60, 150));
                            drawList->AddLine(vertexScreenPos(ei),
                                              vertexScreenPos((ei + 1) % hullN),
                                              hullCol,
                                              isHoveredEdge ? 3.0f : (isSelectedMesh ? 2.2f : 1.4f));
                        }
                    }

                    if (drawWeightsForThisMesh && showWeightPies_)
                    {
                        for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
                        {
                            const ImVec2 p = vertexScreenPos(vi);
                            if (weightViewMode_ == WeightViewMode::Heatmap && activeWeightBoneId_ != kNoBone)
                            {
                                const float w = GetVertexBoneWeight(mesh.vertices[vi], activeWeightBoneId_);
                                drawList->AddCircleFilled(p, 4.8f, HeatmapColorU32(w, 255), 12);
                                drawList->AddCircle(p, 4.8f, IM_COL32(15, 18, 24, 230), 12, 1.1f);
                            }
                            else
                            {
                                DrawVertexWeightPie(drawList, p, isSelectedMesh ? 6.2f : 4.6f, mesh.vertices[vi]);
                            }
                            if (isSelectedMesh && selectedWeightVertices_.find(vi) != selectedWeightVertices_.end())
                            {
                                drawList->AddCircle(p, 8.2f, IM_COL32(255, 235, 70, 255), 16, 2.0f);
                            }
                        }
                    }
                    else if (isSelectedMesh && !drawWeightsForThisMesh)
                    {
                        const bool boxPreviewMesh = (vpBoxSelectMode_ == 2);
                        const float bx0 = std::min(vpBoxStart_.x, vpBoxEnd_.x);
                        const float by0 = std::min(vpBoxStart_.y, vpBoxEnd_.y);
                        const float bx1 = std::max(vpBoxStart_.x, vpBoxEnd_.x);
                        const float by1 = std::max(vpBoxStart_.y, vpBoxEnd_.y);
                        for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
                        {
                            const bool isHull = (vi < hullN);
                            const bool isHov = (meshEditActive && hoveredMeshVertexIdx == vi);
                            const bool isSelPt = (selectedMeshVertices_.find(vi) != selectedMeshVertices_.end());
                            const ImVec2 p = vertexScreenPos(vi);
                            const bool inBoxPreview =
                                boxPreviewMesh && (p.x >= bx0 && p.x <= bx1 && p.y >= by0 && p.y <= by1);
                            if (isSelPt)
                            {
                                drawList->AddCircle(p, 9.0f, IM_COL32(12, 14, 18, 245), 12, 2.4f);
                                drawList->AddCircle(p, 7.4f, IM_COL32(255, 245, 70, 255), 12, 2.4f);
                                drawList->AddCircleFilled(p, 5.0f, IM_COL32(255, 55, 130, 255), 8);
                            }
                            else
                            {
                                const ImU32 ptCol = isHov
                                                        ? IM_COL32(255, 240, 80, 255)
                                                        : (isHull ? IM_COL32(255, 165, 55, 255)
                                                                  : IM_COL32(85, 235, 200, 245));
                                drawList->AddCircleFilled(p, isHov ? 5.6f : (isHull ? 4.2f : 3.4f), ptCol, 8);
                                drawList->AddCircle(p, isHov ? 6.4f : (isHull ? 4.8f : 4.0f),
                                                    IM_COL32(15, 18, 24, 210), 8, 1.1f);
                            }
                            if (inBoxPreview)
                            {
                                drawList->AddCircle(p, 8.2f, IM_COL32(115, 235, 255, 245), 12, 2.0f);
                            }
                        }
                    }
                }
            }

            // 若目标图层尚未有网格，打开描绘弹窗时仍实时绘制预览线框与顶点
            if (!drewTracePreview && meshTraceDialogOpen_ && meshTracePreview_.has_value())
            {
                const Mesh& mesh = *meshTracePreview_;
                auto previewScreenPos = [&](std::size_t vi) -> ImVec2 {
                    const Vec2 vp = camera_.CanvasToViewport(mesh.vertices[vi].position, size.x, size.y);
                    return ImVec2(origin.x + vp.x, origin.y + vp.y);
                };
                for (std::size_t ti = 0; ti + 2 < mesh.triangleIndices.size(); ti += 3)
                {
                    const std::uint32_t i0 = mesh.triangleIndices[ti + 0];
                    const std::uint32_t i1 = mesh.triangleIndices[ti + 1];
                    const std::uint32_t i2 = mesh.triangleIndices[ti + 2];
                    if (i0 < mesh.vertices.size() && i1 < mesh.vertices.size() && i2 < mesh.vertices.size())
                    {
                        drawList->AddTriangle(previewScreenPos(i0),
                                              previewScreenPos(i1),
                                              previewScreenPos(i2),
                                              IM_COL32(70, 235, 165, 215),
                                              1.1f);
                    }
                }
                const std::size_t hullN = std::min<std::size_t>(mesh.hullVertexCount, mesh.vertices.size());
                if (hullN >= 3)
                {
                    for (std::size_t ei = 0; ei < hullN; ++ei)
                    {
                        drawList->AddLine(previewScreenPos(ei),
                                          previewScreenPos((ei + 1) % hullN),
                                          IM_COL32(255, 145, 45, 245),
                                          2.2f);
                    }
                }
                for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi)
                {
                    const ImVec2 p = previewScreenPos(vi);
                    drawList->AddCircleFilled(p, 4.2f, IM_COL32(255, 165, 55, 255), 8);
                    drawList->AddCircle(p, 4.8f, IM_COL32(15, 18, 24, 210), 8, 1.1f);
                }
            }
        }

        // 5) 绘制骨骼骨架（含洋葱皮前后帧残影 + Spine 风格渐细菱形骨骼 + 父子连线 + 选中/悬停高亮）
        if (showBones_ && showOnionSkin_ && isAnimateMode && activeClipOpt.has_value())
        {
            const double dtFrame = 1.0 / std::max(1.0, static_cast<double>(timelineFps_));
            auto drawGhostSkeleton = [&](double ghostTime, ImU32 fillCol, ImU32 borderCol) {
                const RigDocument& onionDoc = hasOwnedPreviewDoc ? previewDocOwned : Session().Document();
                const auto ghostPose = EvaluateDocumentPoseAtTime(
                    onionDoc, activeClipOpt, ghostTime, playbackMode, false, true, usePhysicsCache);
                const auto ghostMats = SolveBoneWorldTransforms(Session().Document().bones, ghostPose);
                if (!ghostMats.has_value())
                {
                    return;
                }
                const auto& docBones = Session().Document().bones;
                for (std::size_t i = 0; i < docBones.size(); ++i)
                {
                    const glm::dmat3& m = (*ghostMats)[i];
                    const Vec2 oCanvas{static_cast<float>(m[2][0]), static_cast<float>(m[2][1])};
                    const glm::dvec3 tipW = m * glm::dvec3(static_cast<double>(docBones[i].length), 0.0, 1.0);
                    const Vec2 tCanvas{static_cast<float>(tipW.x), static_cast<float>(tipW.y)};
                    const Vec2 oVp = camera_.CanvasToViewport(oCanvas, size.x, size.y);
                    const Vec2 tVp = camera_.CanvasToViewport(tCanvas, size.x, size.y);
                    DrawSpineBoneShape(drawList,
                                       ImVec2(origin.x + oVp.x, origin.y + oVp.y),
                                       ImVec2(origin.x + tVp.x, origin.y + tVp.y),
                                       fillCol,
                                       borderCol,
                                       false);
                }
            };
            if (currentTimeSeconds_ >= dtFrame * 0.5)
            {
                drawGhostSkeleton(
                    currentTimeSeconds_ - dtFrame, IM_COL32(255, 110, 75, 55), IM_COL32(255, 130, 90, 120));
            }
            drawGhostSkeleton(currentTimeSeconds_ + dtFrame, IM_COL32(75, 195, 255, 55), IM_COL32(95, 215, 255, 120));
        }

        if (showBones_ && worldMatsOpt.has_value())
        {
            // 先画父子虚线连接
            for (std::size_t i = 0; i < previewBones.size(); ++i)
            {
                const Bone& b = previewBones[i];
                if (b.parentId == kNoBone)
                {
                    continue;
                }
                for (std::size_t p = 0; p < previewBones.size(); ++p)
                {
                    if (previewBones[p].id == b.parentId)
                    {
                        const auto [pOrigin, pTip] = boneOriginAndTipScreen(p);
                        const auto [cOrigin, cTip] = boneOriginAndTipScreen(i);
                        (void)pOrigin;
                        (void)cTip;
                        drawList->AddLine(pTip, cOrigin, IM_COL32(180, 200, 225, 110), 1.0f);
                        break;
                    }
                }
            }

            // 再画每根骨骼本体（网格/绑骨/权重显示模式下，已绑定骨骼直接按对应权重配色高亮）
            std::unordered_set<BoneId> activeBoundBoneSet;
            if ((weightEditActive || meshEditActive || bindPickActive || showWeightsOverlay_) &&
                Session().Selection().kind == SelectionKind::Mesh &&
                Session().Selection().index < Session().Document().meshes.size())
            {
                for (BoneId bid : GetBoundBonesForMesh(Session().Selection().index))
                {
                    activeBoundBoneSet.insert(bid);
                }
            }

            for (std::size_t i = 0; i < previewBones.size(); ++i)
            {
                const Bone& b = previewBones[i];
                const bool isSelected =
                    (Session().Selection().kind == SelectionKind::Bone && Session().Selection().boneId == b.id) ||
                    (selectedBoneIds_.find(b.id) != selectedBoneIds_.end());
                const bool isActiveWeightBone = (weightEditActive && activeWeightBoneId_ == b.id);
                const bool isBoundBone = (activeBoundBoneSet.find(b.id) != activeBoundBoneSet.end());
                const bool isHovered = (hoveredBoneId == b.id);
                const auto [oScr, tScr] = boneOriginAndTipScreen(i);

                ImU32 fillCol = IM_COL32(175, 195, 220, 130);
                ImU32 borderCol = IM_COL32(225, 235, 248, 220);
                if (isActiveWeightBone)
                {
                    fillCol = BoneWeightColorU32(b.id, 225);
                    borderCol = IM_COL32(255, 255, 255, 255);
                }
                else if (isBoundBone)
                {
                    fillCol = BoneWeightColorU32(b.id, 175);
                    borderCol = BoneWeightColorU32(b.id, 255);
                }
                else if (isSelected)
                {
                    fillCol = IM_COL32(161, 190, 83, 180);
                    borderCol = ui::kAccentInk;
                }
                else if (isHovered)
                {
                    fillCol = IM_COL32(110, 215, 255, 175);
                    borderCol = IM_COL32(200, 245, 255, 255);
                }
                if (isActiveWeightBone || isBoundBone || isHovered)
                {
                    DrawSpineBoneShape(drawList, oScr, tScr, fillCol, borderCol, isSelected || isActiveWeightBone);
                }
                else
                {
                    drawList->AddLine(oScr, tScr, IM_COL32(32, 34, 34, 215), isSelected ? 6.5f : 3.8f);
                    drawList->AddLine(oScr, tScr, borderCol, isSelected ? 4.2f : 2.3f);
                    for (const auto joint : {oScr, tScr})
                    {
                        drawList->AddCircleFilled(joint, 4.5f, IM_COL32(29, 31, 31, 255));
                        drawList->AddCircle(joint, 4.5f, borderCol, 16, 1.5f);
                    }
                }
            }

            // 6) 绘制选中骨骼的 Spine 风格操控轴（移动轴 / 旋转环 / 缩放轴）
            if (hasSelectedBoneGizmo)
            {
                const ViewportTool tool = Session().Tool();
                const GizmoAxis hi = transformingBoneDrag_ ? activeGizmoAxis_ : hoveredGizmoAxis_;
                const ImU32 colX = (hi == GizmoAxis::X) ? IM_COL32(255, 235, 90, 255) : IM_COL32(240, 75, 75, 255);
                const ImU32 colY = (hi == GizmoAxis::Y) ? IM_COL32(255, 235, 90, 255) : IM_COL32(80, 220, 110, 255);
                const ImU32 colXY = (hi == GizmoAxis::XY) ? IM_COL32(255, 240, 120, 255) : IM_COL32(235, 235, 245, 210);

                if (tool == ViewportTool::Translate)
                {
                    const ImVec2 xTip(gizmoOriginScr.x + gizmoAxisXDir.x * kGizmoAxisLen,
                                      gizmoOriginScr.y + gizmoAxisXDir.y * kGizmoAxisLen);
                    const ImVec2 yTip(gizmoOriginScr.x + gizmoAxisYDir.x * kGizmoAxisLen,
                                      gizmoOriginScr.y + gizmoAxisYDir.y * kGizmoAxisLen);
                    drawList->AddLine(gizmoOriginScr, xTip, colX, hi == GizmoAxis::X ? 3.5f : 2.5f);
                    DrawArrowHead(drawList, xTip, gizmoAxisXDir, 12.0f, colX);
                    drawList->AddText(ImVec2(xTip.x + 6.0f, xTip.y - 8.0f), colX, "X");

                    drawList->AddLine(gizmoOriginScr, yTip, colY, hi == GizmoAxis::Y ? 3.5f : 2.5f);
                    DrawArrowHead(drawList, yTip, gizmoAxisYDir, 12.0f, colY);
                    drawList->AddText(ImVec2(yTip.x + 6.0f, yTip.y - 8.0f), colY, "Y");

                    drawList->AddRectFilled(
                        ImVec2(gizmoOriginScr.x - kGizmoCenterHalf, gizmoOriginScr.y - kGizmoCenterHalf),
                        ImVec2(gizmoOriginScr.x + kGizmoCenterHalf, gizmoOriginScr.y + kGizmoCenterHalf),
                        IM_COL32(255, 220, 90, hi == GizmoAxis::XY ? 190 : 90));
                    drawList->AddRect(
                        ImVec2(gizmoOriginScr.x - kGizmoCenterHalf, gizmoOriginScr.y - kGizmoCenterHalf),
                        ImVec2(gizmoOriginScr.x + kGizmoCenterHalf, gizmoOriginScr.y + kGizmoCenterHalf),
                        colXY,
                        0.0f,
                        0,
                        1.5f);
                }
                else if (tool == ViewportTool::Rotate)
                {
                    const ImU32 ringCol =
                        (hi == GizmoAxis::Rotate) ? IM_COL32(255, 235, 90, 255) : IM_COL32(90, 200, 255, 225);
                    drawList->AddCircle(gizmoOriginScr, kGizmoRotateRadius, ringCol, 64,
                                        hi == GizmoAxis::Rotate ? 3.0f : 2.0f);
                    const ImVec2 handlePos(gizmoOriginScr.x + gizmoAxisXDir.x * kGizmoRotateRadius,
                                           gizmoOriginScr.y + gizmoAxisXDir.y * kGizmoRotateRadius);
                    drawList->AddLine(gizmoOriginScr, handlePos, ringCol, 1.5f);
                    drawList->AddCircleFilled(handlePos, 5.5f, ringCol);

                    if (transformingBoneDrag_)
                    {
                        char degBuf[32] = {};
                        std::snprintf(degBuf, sizeof(degBuf), "%+.1f°", dragRotateDeltaRad_ * kRadToDeg);
                        drawList->AddText(ImVec2(gizmoOriginScr.x + kGizmoRotateRadius + 10.0f, gizmoOriginScr.y - 10.0f),
                                          IM_COL32(255, 240, 120, 255),
                                          degBuf);
                    }
                }
                else if (tool == ViewportTool::Scale)
                {
                    const ImVec2 xTip(gizmoOriginScr.x + gizmoAxisXDir.x * kGizmoAxisLen,
                                      gizmoOriginScr.y + gizmoAxisXDir.y * kGizmoAxisLen);
                    const ImVec2 yTip(gizmoOriginScr.x + gizmoAxisYDir.x * kGizmoAxisLen,
                                      gizmoOriginScr.y + gizmoAxisYDir.y * kGizmoAxisLen);
                    drawList->AddLine(gizmoOriginScr, xTip, colX, hi == GizmoAxis::X ? 3.5f : 2.5f);
                    drawList->AddRectFilled(ImVec2(xTip.x - 5.0f, xTip.y - 5.0f), ImVec2(xTip.x + 5.0f, xTip.y + 5.0f), colX);
                    drawList->AddText(ImVec2(xTip.x + 8.0f, xTip.y - 8.0f), colX, "SX");

                    drawList->AddLine(gizmoOriginScr, yTip, colY, hi == GizmoAxis::Y ? 3.5f : 2.5f);
                    drawList->AddRectFilled(ImVec2(yTip.x - 5.0f, yTip.y - 5.0f), ImVec2(yTip.x + 5.0f, yTip.y + 5.0f), colY);
                    drawList->AddText(ImVec2(yTip.x + 8.0f, yTip.y - 8.0f), colY, "SY");

                    drawList->AddRectFilled(
                        ImVec2(gizmoOriginScr.x - kGizmoCenterHalf, gizmoOriginScr.y - kGizmoCenterHalf),
                        ImVec2(gizmoOriginScr.x + kGizmoCenterHalf, gizmoOriginScr.y + kGizmoCenterHalf),
                        IM_COL32(255, 220, 90, hi == GizmoAxis::XY ? 190 : 90));
                    drawList->AddRect(
                        ImVec2(gizmoOriginScr.x - kGizmoCenterHalf, gizmoOriginScr.y - kGizmoCenterHalf),
                        ImVec2(gizmoOriginScr.x + kGizmoCenterHalf, gizmoOriginScr.y + kGizmoCenterHalf),
                        colXY,
                        0.0f,
                        0,
                        1.5f);

                    if (transformingBoneDrag_)
                    {
                        char sclBuf[48] = {};
                        std::snprintf(sclBuf, sizeof(sclBuf), "X:%.2f Y:%.2f",
                                      draftBoneTransform_.scale.x, draftBoneTransform_.scale.y);
                        drawList->AddText(ImVec2(gizmoOriginScr.x + 14.0f, gizmoOriginScr.y - 26.0f),
                                          IM_COL32(255, 240, 120, 255),
                                          sclBuf);
                    }
                }
                else if (tool == ViewportTool::Select)
                {
                    const float mini = 26.0f;
                    drawList->AddLine(gizmoOriginScr,
                                      ImVec2(gizmoOriginScr.x + gizmoAxisXDir.x * mini, gizmoOriginScr.y + gizmoAxisXDir.y * mini),
                                      IM_COL32(240, 85, 85, 190),
                                      1.5f);
                    drawList->AddLine(gizmoOriginScr,
                                      ImVec2(gizmoOriginScr.x + gizmoAxisYDir.x * mini, gizmoOriginScr.y + gizmoAxisYDir.y * mini),
                                      IM_COL32(85, 215, 115, 190),
                                      1.5f);
                }
            }
        }

        // 6.5) 绘制 Spine 风格 IK 目标手柄与辅助引导线
        const RigDocument& overlayDoc = hasOwnedPreviewDoc ? previewDocOwned : Session().Document();
        if (showIkTargets_ && !overlayDoc.ikConstraints.empty())
        {
            for (const IkConstraint& ik : overlayDoc.ikConstraints)
            {
                const Vec2 tVp = camera_.CanvasToViewport(ik.targetPosition, size.x, size.y);
                const ImVec2 tScr(origin.x + tVp.x, origin.y + tVp.y);
                const bool isSel = (Session().Selection().kind == SelectionKind::IkConstraint &&
                                    Session().Selection().ikId == ik.id);
                const bool isHov = (hoveredIkId == ik.id || (draggingIkTarget_ && draggingIkId_ == ik.id));

                // 从 IK 链根骨骼画一条细辅助线指向目标手柄
                if (worldMatsOpt.has_value() && !ik.boneIds.empty())
                {
                    for (std::size_t bi = 0; bi < previewBones.size(); ++bi)
                    {
                        if (previewBones[bi].id == ik.boneIds.front())
                        {
                            const auto [rootScr, _] = boneOriginAndTipScreen(bi);
                            drawList->AddLine(rootScr, tScr, IM_COL32(245, 130, 225, 115), 1.2f);
                            break;
                        }
                    }
                }
                DrawIkTargetHandle(drawList, tScr, isSel, isHov, ik.enabled);
                if (!ik.name.empty())
                {
                    drawList->AddText(ImVec2(tScr.x + 13.0f, tScr.y - 8.0f),
                                      isSel ? IM_COL32(255, 235, 110, 255) : IM_COL32(245, 165, 235, 220),
                                      ik.name.c_str());
                }
            }
        }

        // 创建骨骼时的实时幽灵预览
        if (creatingBoneDrag_ &&
            (createBoneClickBoneId_ == kNoBone ||
             std::hypot(io.MousePos.x - createBoneStartScreen_.x, io.MousePos.y - createBoneStartScreen_.y) >= 5.0f))
        {
            const Vec2 sVp = camera_.CanvasToViewport(createBoneStartCanvas_, size.x, size.y);
            const Vec2 eVp = camera_.CanvasToViewport(createBoneEndCanvas_, size.x, size.y);
            DrawSpineBoneShape(drawList,
                               ImVec2(origin.x + sVp.x, origin.y + sVp.y),
                               ImVec2(origin.x + eVp.x, origin.y + eVp.y),
                               IM_COL32(95, 220, 145, 165),
                               IM_COL32(170, 255, 200, 255),
                               true);
        }

        // 视口框选蓝色半透明矩形
        if (vpBoxSelectMode_ != 0)
        {
            const ImVec2 bMin(std::min(vpBoxStart_.x, vpBoxEnd_.x), std::min(vpBoxStart_.y, vpBoxEnd_.y));
            const ImVec2 bMax(std::max(vpBoxStart_.x, vpBoxEnd_.x), std::max(vpBoxStart_.y, vpBoxEnd_.y));
            drawList->AddRectFilled(bMin, bMax, IM_COL32(75, 165, 255, 48));
            drawList->AddRect(bMin, bMax, IM_COL32(110, 200, 255, 235), 0.0f, 0, 1.5f);
        }

        // 权重笔刷光圈光标（跟随鼠标实时显示笔刷半径与当前骨骼配色）
        if (weightEditActive && hovered && !weightBindPickMode_ && !weightSelectSubMode_ && !isPanning_ && !spaceHeld)
        {
            const float screenRadius = std::max(4.0f, weightBrushRadius_ * camera_.Zoom());
            const ImU32 brushCol = (weightBrushMode_ == WeightBrushMode::Smooth)
                                       ? IM_COL32(140, 235, 255, 235)
                                       : (activeWeightBoneId_ != kNoBone ? BoneWeightColorU32(activeWeightBoneId_, 235)
                                                                         : IM_COL32(230, 230, 235, 210));
            drawList->AddCircle(io.MousePos, screenRadius, IM_COL32(10, 12, 16, 180), 48, 3.0f);
            drawList->AddCircle(io.MousePos, screenRadius, brushCol, 48, 1.6f);
        }

        // 固定/重叠笔刷顶点预览与光圈光标
        if (pinEditActive && (pinSubTool_ == PinSubTool::PaintStarch || pinSubTool_ == PinSubTool::PaintOverlap))
        {
            const Mesh& pMesh = Session().Document().meshes[editingPinMeshIndex_];
            const bool isOverlap = (pinSubTool_ == PinSubTool::PaintOverlap);
            const std::vector<float>& values =
                paintingPinBrush_ && draftPinBrushValues_.size() == pMesh.vertices.size()
                    ? draftPinBrushValues_
                    : (isOverlap ? pMesh.vertexOverlapDepth : pMesh.vertexStiffness);
            for (std::size_t vi = 0; vi < pMesh.vertices.size(); ++vi)
            {
                const float val = vi < values.size() ? values[vi] : 0.0f;
                if (std::abs(val) <= 1e-4f)
                {
                    continue;
                }
                const Vec2 vp = camera_.CanvasToViewport(pMesh.vertices[vi].position, size.x, size.y);
                const ImVec2 pt(origin.x + vp.x, origin.y + vp.y);
                const float t = std::clamp(std::abs(val) / 10.0f, 0.2f, 1.0f);
                const int alpha = static_cast<int>(90 + 165 * t);
                const ImU32 col = isOverlap
                                      ? (val >= 0.0f ? IM_COL32(75, 195, 255, alpha) : IM_COL32(240, 105, 215, alpha))
                                      : IM_COL32(255, 155, 45, alpha);
                drawList->AddCircleFilled(pt, 4.5f + 2.5f * t, col, 12);
            }
            if (hovered && !isPanning_ && !spaceHeld)
            {
                const float screenRadius = std::max(4.0f, pinBrushRadius_ * camera_.Zoom());
                const ImU32 brushCol = pinBrushErase_
                                           ? IM_COL32(235, 95, 95, 235)
                                           : (isOverlap ? IM_COL32(85, 200, 255, 235) : IM_COL32(255, 165, 55, 235));
                drawList->AddCircle(io.MousePos, screenRadius, IM_COL32(10, 12, 16, 180), 48, 3.0f);
                drawList->AddCircle(io.MousePos, screenRadius, brushCol, 48, 1.6f);
            }
        }

        // 6.7) 绘制图钉（Position 金色圆点 / Bend 青色圆环+朝向线 / Starch 橙色菱形）
        const RigDocument& pinOverlayDoc = hasOwnedPreviewDoc ? previewDocOwned : Session().Document();
        for (std::size_t mi = 0; mi < pinOverlayDoc.meshes.size(); ++mi)
        {
            const Mesh& m = pinOverlayDoc.meshes[mi];
            const bool editingThisMesh = (pinEditActive && editingPinMeshIndex_ == mi);
            if (!editingThisMesh && m.deformationMode == DeformationMode::BonesOnly && !showMeshes_)
            {
                continue;
            }
            const auto& drawPins = mi < posedPinsPerMesh.size() ? posedPinsPerMesh[mi] : m.pins;
            for (const Pin& pin : drawPins)
            {
                if (!editingThisMesh && !pin.enabled)
                {
                    continue;
                }
                const PinRef curPinRef{mi, pin.id};
                const bool isPrimarySel = (Session().Selection().kind == SelectionKind::Pin &&
                                           Session().Selection().index == mi &&
                                           Session().Selection().pinId == pin.id);
                const bool isMultiSel = selectedPinRefs_.contains(curPinRef);
                const bool isSel = isPrimarySel || isMultiSel;
                const bool isHov = (hoveredPinMeshIdx == mi && hoveredPinId == pin.id) ||
                                   (draggingPin_ && draggingPinMeshIndex_ == mi && draggingPinId_ == pin.id);
                const Vec2 restCanvas = pinDisplayCanvasPos(pin, false);
                const Vec2 posCanvas = pinDisplayCanvasPos(
                    pin, isAnimateMode && (pin.kind == PinKind::Position || pin.kind == PinKind::Bend));
                const Vec2 restVp = camera_.CanvasToViewport(restCanvas, size.x, size.y);
                const Vec2 posVp = camera_.CanvasToViewport(posCanvas, size.x, size.y);
                const ImVec2 restScr(origin.x + restVp.x, origin.y + restVp.y);
                const ImVec2 posScr(origin.x + posVp.x, origin.y + posVp.y);

                if (isAnimateMode && std::hypot(posScr.x - restScr.x, posScr.y - restScr.y) > 2.0f)
                {
                    drawList->AddLine(restScr, posScr, IM_COL32(255, 220, 90, 130), 1.2f);
                    drawList->AddCircle(restScr, 3.5f, IM_COL32(255, 220, 90, 120), 12, 1.0f);
                }

                const float r = isSel || isHov ? 7.5f : 6.0f;
                const ImU32 outlineCol = isSel ? IM_COL32(255, 255, 255, 255) : IM_COL32(15, 18, 24, 240);
                if (pin.kind == PinKind::Starch)
                {
                    const ImU32 fillCol = pin.enabled ? IM_COL32(255, 148, 45, 240) : IM_COL32(140, 140, 150, 160);
                    const ImVec2 pts[4] = {
                        ImVec2(posScr.x, posScr.y - r),
                        ImVec2(posScr.x + r, posScr.y),
                        ImVec2(posScr.x, posScr.y + r),
                        ImVec2(posScr.x - r, posScr.y),
                    };
                    drawList->AddQuadFilled(pts[0], pts[1], pts[2], pts[3], fillCol);
                    drawList->AddQuad(pts[0], pts[1], pts[2], pts[3], outlineCol, isSel ? 2.0f : 1.3f);
                }
                else if (pin.kind == PinKind::Rotate)
                {
                    const ImU32 fillCol = pin.enabled ? IM_COL32(190, 115, 255, 245) : IM_COL32(140, 140, 150, 160);
                    drawList->AddCircleFilled(posScr, r, fillCol, 16);
                    drawList->AddCircle(posScr, r, outlineCol, 16, isSel ? 2.2f : 1.4f);
                    const ImVec2 rayEnd(posScr.x + std::cos(pin.rotationRadians) * 24.0f,
                                        posScr.y + std::sin(pin.rotationRadians) * 24.0f);
                    drawList->AddLine(posScr, rayEnd, IM_COL32(230, 190, 255, 240), 2.0f);
                    drawList->AddCircleFilled(rayEnd, 4.0f, fillCol, 12);
                    drawList->AddCircle(rayEnd, 4.0f, outlineCol, 12, 1.1f);
                }
                else if (pin.kind == PinKind::Scale)
                {
                    const ImU32 fillCol = pin.enabled ? IM_COL32(95, 230, 140, 245) : IM_COL32(140, 140, 150, 160);
                    drawList->AddCircleFilled(posScr, r, fillCol, 16);
                    drawList->AddCircle(posScr, r, outlineCol, 16, isSel ? 2.2f : 1.4f);
                    const float rayLen = 20.0f * std::clamp(pin.scale, 0.3f, 2.5f);
                    const ImVec2 rayEnd(posScr.x + rayLen, posScr.y);
                    drawList->AddLine(posScr, rayEnd, IM_COL32(180, 255, 205, 240), 2.0f);
                    drawList->AddRectFilled(ImVec2(rayEnd.x - 3.5f, rayEnd.y - 3.5f),
                                            ImVec2(rayEnd.x + 3.5f, rayEnd.y + 3.5f), fillCol);
                    drawList->AddRect(ImVec2(rayEnd.x - 3.5f, rayEnd.y - 3.5f),
                                      ImVec2(rayEnd.x + 3.5f, rayEnd.y + 3.5f), outlineCol, 0.0f, 0, 1.1f);
                }
                else if (pin.kind == PinKind::Bend)
                {
                    const ImU32 fillCol = pin.enabled ? IM_COL32(55, 215, 245, 240) : IM_COL32(140, 140, 150, 160);
                    drawList->AddCircleFilled(posScr, r, fillCol, 16);
                    drawList->AddCircle(posScr, r, outlineCol, 16, isSel ? 2.2f : 1.4f);
                    const float rayLen = 20.0f * std::clamp(pin.scale, 0.3f, 2.5f);
                    const ImVec2 rayEnd(posScr.x + std::cos(pin.rotationRadians) * rayLen,
                                        posScr.y + std::sin(pin.rotationRadians) * rayLen);
                    drawList->AddLine(posScr, rayEnd, IM_COL32(220, 250, 255, 240), 2.0f);
                    drawList->AddCircleFilled(rayEnd, 4.0f, fillCol, 12);
                    drawList->AddCircle(rayEnd, 4.0f, outlineCol, 12, 1.1f);
                }
                else
                {
                    const ImU32 fillCol = pin.enabled ? IM_COL32(255, 212, 60, 245) : IM_COL32(140, 140, 150, 160);
                    drawList->AddCircleFilled(posScr, r, fillCol, 16);
                    drawList->AddCircle(posScr, r, outlineCol, 16, isSel ? 2.2f : 1.4f);
                    drawList->AddLine(ImVec2(posScr.x - 3.5f, posScr.y), ImVec2(posScr.x + 3.5f, posScr.y), outlineCol, 1.2f);
                    drawList->AddLine(ImVec2(posScr.x, posScr.y - 3.5f), ImVec2(posScr.x, posScr.y + 3.5f), outlineCol, 1.2f);
                }

                if (isMultiSel && selectedPinOrder_.size() > 1)
                {
                    drawList->AddCircle(posScr, r + 4.0f, ImGui::ColorConvertFloat4ToU32(ui::kAccent), 20, 1.8f);
                    auto ordIt = std::ranges::find(selectedPinOrder_, curPinRef);
                    if (ordIt != selectedPinOrder_.end())
                    {
                        const std::size_t ordNum = static_cast<std::size_t>(std::distance(selectedPinOrder_.begin(), ordIt)) + 1;
                        char badge[16]{};
                        std::snprintf(badge, sizeof(badge), "%zu", ordNum);
                        const ImVec2 bPos(posScr.x + r + 3.0f, posScr.y - r - 9.0f);
                        const ImVec2 bSz = ImGui::CalcTextSize(badge);
                        drawList->AddRectFilled(ImVec2(bPos.x - 3.0f, bPos.y - 1.0f),
                                                ImVec2(bPos.x + bSz.x + 3.0f, bPos.y + bSz.y + 1.0f),
                                                ImGui::ColorConvertFloat4ToU32(ui::kAccent), 3.0f);
                        drawList->AddText(bPos, IM_COL32(20, 24, 16, 255), badge);
                    }
                }

                if ((isSel || isHov) &&
                    (pin.kind == PinKind::Bend || pin.kind == PinKind::Rotate || pin.kind == PinKind::Scale ||
                     pin.kind == PinKind::Starch) &&
                    pin.radius > 0.0f)
                {
                    const ImU32 radCol =
                        pin.kind == PinKind::Rotate   ? IM_COL32(190, 115, 255, 110)
                        : pin.kind == PinKind::Scale  ? IM_COL32(95, 230, 140, 110)
                        : pin.kind == PinKind::Bend   ? IM_COL32(55, 215, 245, 110)
                                                      : IM_COL32(255, 148, 45, 110);
                    drawList->AddCircle(posScr, pin.radius * camera_.Zoom(), radCol, 36, 1.2f);
                }
            }
        }

        // 绘制网格变形（Mesh Warp）贝塞尔曲线网、控制点与切线手柄覆盖层
        if (meshWarpEditActive)
        {
            const ImageLayer* wLayer = Session().FindLayer(editingMeshWarpLayerId_);
            if (wLayer != nullptr && wLayer->width > 0 && wLayer->height > 0)
            {
                const MeshWarpGrid dispGrid = ResolveViewportLayerWarp(*wLayer, isAnimateMode, activeClipOpt);
                if (IsMeshWarpValid(dispGrid))
                {
                    const EvaluatedLayerTransform wTf =
                        isAnimateMode
                            ? EvaluateLayerTransformAtTime(Session().Document(),
                                                           *wLayer,
                                                           activeClipOpt,
                                                           currentTimeSeconds_,
                                                           loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp)
                            : EvaluatedLayerTransform{wLayer->position, wLayer->scale, wLayer->rotationRadians};
                    const float wSw = static_cast<float>(wLayer->width) * std::max(1e-4f, wTf.scale.x);
                    const float wSh = static_cast<float>(wLayer->height) * std::max(1e-4f, wTf.scale.y);
                    const float wCx = wTf.position.x + wSw * 0.5f;
                    const float wCy = wTf.position.y + wSh * 0.5f;
                    const float wCos = std::cos(wTf.rotationRadians);
                    const float wSin = std::sin(wTf.rotationRadians);
                    auto uvToScr = [&](Vec2 uv) -> ImVec2 {
                        const float lx = (uv.x - 0.5f) * wSw;
                        const float ly = (uv.y - 0.5f) * wSh;
                        const Vec2 cPos{wCx + lx * wCos - ly * wSin, wCy + lx * wSin + ly * wCos};
                        const Vec2 vp = camera_.CanvasToViewport(cPos, size.x, size.y);
                        return ImVec2(origin.x + vp.x, origin.y + vp.y);
                    };

                    const std::uint32_t rows = dispGrid.rows;
                    const std::uint32_t cols = dispGrid.columns;
                    const std::uint32_t cols1 = cols + 1;
                    constexpr int kCurveSegs = 16;
                    const ImU32 gridCol = IM_COL32(75, 225, 255, 220);
                    const ImU32 borderCol = IM_COL32(120, 240, 255, 245);

                    // 水平贝塞尔曲线
                    for (std::uint32_t r = 0; r <= rows; ++r)
                    {
                        const bool isEdge = (r == 0 || r == rows);
                        for (std::uint32_t c = 0; c < cols; ++c)
                        {
                            const MeshWarpPoint& a = dispGrid.points[r * cols1 + c];
                            const MeshWarpPoint& b = dispGrid.points[r * cols1 + c + 1];
                            const Vec2 p0 = a.position;
                            const Vec2 p1{a.position.x + a.tangentRight.x, a.position.y + a.tangentRight.y};
                            const Vec2 p2{b.position.x + b.tangentLeft.x, b.position.y + b.tangentLeft.y};
                            const Vec2 p3 = b.position;
                            ImVec2 prev = uvToScr(p0);
                            for (int s = 1; s <= kCurveSegs; ++s)
                            {
                                const float t = static_cast<float>(s) / static_cast<float>(kCurveSegs);
                                const ImVec2 cur = uvToScr(EvalCubicBezier2D(p0, p1, p2, p3, t));
                                drawList->AddLine(prev, cur, isEdge ? borderCol : gridCol, isEdge ? 2.0f : 1.4f);
                                prev = cur;
                            }
                        }
                    }

                    // 垂直贝塞尔曲线
                    for (std::uint32_t c = 0; c <= cols; ++c)
                    {
                        const bool isEdge = (c == 0 || c == cols);
                        for (std::uint32_t r = 0; r < rows; ++r)
                        {
                            const MeshWarpPoint& a = dispGrid.points[r * cols1 + c];
                            const MeshWarpPoint& b = dispGrid.points[(r + 1) * cols1 + c];
                            const Vec2 p0 = a.position;
                            const Vec2 p1{a.position.x + a.tangentDown.x, a.position.y + a.tangentDown.y};
                            const Vec2 p2{b.position.x + b.tangentUp.x, b.position.y + b.tangentUp.y};
                            const Vec2 p3 = b.position;
                            ImVec2 prev = uvToScr(p0);
                            for (int s = 1; s <= kCurveSegs; ++s)
                            {
                                const float t = static_cast<float>(s) / static_cast<float>(kCurveSegs);
                                const ImVec2 cur = uvToScr(EvalCubicBezier2D(p0, p1, p2, p3, t));
                                drawList->AddLine(prev, cur, isEdge ? borderCol : gridCol, isEdge ? 2.0f : 1.4f);
                                prev = cur;
                            }
                        }
                    }

                    // 选中控制点的切线手柄
                    if (selectedWarpPointIdx_ >= 0 &&
                        static_cast<std::size_t>(selectedWarpPointIdx_) < dispGrid.points.size())
                    {
                        const std::uint32_t pr = static_cast<std::uint32_t>(selectedWarpPointIdx_) / cols1;
                        const std::uint32_t pc = static_cast<std::uint32_t>(selectedWarpPointIdx_) % cols1;
                        const MeshWarpPoint& sp = dispGrid.points[static_cast<std::size_t>(selectedWarpPointIdx_)];
                        const ImVec2 pScr = uvToScr(sp.position);
                        auto drawHandle = [&](bool cond, Vec2 delta, int hKind) {
                            if (!cond) return;
                            const ImVec2 hScr = uvToScr(Vec2{sp.position.x + delta.x, sp.position.y + delta.y});
                            const bool hi = (draggingWarpPointIdx_ == selectedWarpPointIdx_ && draggingWarpHandle_ == hKind) ||
                                            (hoveredWarpPointIdx == selectedWarpPointIdx_ && hoveredWarpHandle == hKind);
                            drawList->AddLine(pScr, hScr, IM_COL32(255, 195, 70, 225), 1.5f);
                            drawList->AddCircleFilled(hScr, hi ? 5.5f : 4.2f, hi ? IM_COL32(255, 240, 120, 255) : IM_COL32(255, 175, 50, 255), 12);
                            drawList->AddCircle(hScr, hi ? 5.5f : 4.2f, IM_COL32(30, 35, 40, 240), 12, 1.2f);
                        };
                        drawHandle(pc < cols, sp.tangentRight, 1);
                        drawHandle(pc > 0, sp.tangentLeft, 2);
                        drawHandle(pr < rows, sp.tangentDown, 3);
                        drawHandle(pr > 0, sp.tangentUp, 4);
                    }

                    // 网格控制点
                    for (std::size_t pi = 0; pi < dispGrid.points.size(); ++pi)
                    {
                        const ImVec2 ps = uvToScr(dispGrid.points[pi].position);
                        const bool isSel = (static_cast<int>(pi) == selectedWarpPointIdx_);
                        const bool isHov = (static_cast<int>(pi) == hoveredWarpPointIdx && hoveredWarpHandle == 0);
                        const float hs = (isSel || isHov) ? 5.5f : 4.2f;
                        const ImU32 fill = isSel ? IM_COL32(255, 220, 70, 255)
                                                 : (isHov ? IM_COL32(170, 245, 255, 255) : IM_COL32(245, 252, 255, 245));
                        drawList->AddRectFilled(ImVec2(ps.x - hs, ps.y - hs), ImVec2(ps.x + hs, ps.y + hs), fill, 2.0f);
                        drawList->AddRect(
                            ImVec2(ps.x - hs, ps.y - hs), ImVec2(ps.x + hs, ps.y + hs), IM_COL32(20, 110, 155, 255), 2.0f, 0, 1.5f);
                    }

                    // 视口左上角网格变形提示条
                    const char* hint = "网格变形编辑中：拖动控制点/切线变形 | 按住 Alt 断开对称切线 | Esc 退出";
                    const ImVec2 hSz = ImGui::CalcTextSize(hint);
                    const ImVec2 bMin(origin.x + 12.0f, origin.y + 12.0f);
                    const ImVec2 bMax(bMin.x + hSz.x + 18.0f, bMin.y + hSz.y + 10.0f);
                    drawList->AddRectFilled(bMin, bMax, IM_COL32(18, 28, 38, 215), 6.0f);
                    drawList->AddRect(bMin, bMax, IM_COL32(75, 225, 255, 210), 6.0f, 0, 1.2f);
                    drawList->AddText(ImVec2(bMin.x + 9.0f, bMin.y + 5.0f), IM_COL32(225, 245, 255, 255), hint);
                }
            }
        }

        drawList->PopClipRect();

    }
    ImGui::End();
}

void EditorWindow::DrawBoneTreeRecursive(
    BoneId boneId,
    std::vector<bool>& visited,
    const std::unordered_map<BoneId, std::size_t>& boneIndexById,
    const std::unordered_map<BoneId, std::vector<BoneId>>& childrenByParent)
{
    const auto& bones = Session().Document().bones;
    const auto idxIt = boneIndexById.find(boneId);
    if (idxIt == boneIndexById.end())
    {
        return;
    }
    const std::size_t boneIndex = idxIt->second;
    if (boneIndex >= bones.size() || visited[boneIndex])
    {
        return;
    }
    visited[boneIndex] = true;

    const Bone& bone = bones[boneIndex];
    const auto chIt = childrenByParent.find(bone.id);
    const bool hasChildren = (chIt != childrenByParent.end() && !chIt->second.empty());

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_DrawLinesFull;
    if (!hasChildren)
    {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if ((Session().Selection().kind == SelectionKind::Bone && Session().Selection().boneId == bone.id) ||
        selectedBoneIds_.find(bone.id) != selectedBoneIds_.end())
    {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    const std::string displayName = bone.name.empty() ? ("骨骼 #" + std::to_string(bone.id)) : bone.name;
    const bool open = ImGui::TreeNodeEx(
        reinterpret_cast<void*>(static_cast<std::uintptr_t>(bone.id)), flags, "%s", displayName.c_str());
    ui::SelectionEdge((flags & ImGuiTreeNodeFlags_Selected) != 0);
    if (ImGui::IsItemClicked())
    {
        ActivateHierarchyBone(bone.id);
    }

    if (hasChildren && open)
    {
        for (BoneId childId : chIt->second)
        {
            DrawBoneTreeRecursive(childId, visited, boneIndexById, childrenByParent);
        }
        ImGui::TreePop();
    }
}

void EditorWindow::ActivateHierarchyBone(BoneId boneId)
{
    const ImGuiIO& io = ImGui::GetIO();
    const bool multiMod = IsShiftHeld(io) || io.KeyCtrl;
    if (weightBindPickMode_ && Session().Selection().kind == SelectionKind::Mesh &&
        Session().Selection().index < Session().Document().meshes.size())
    {
        ToggleBindBoneToMeshUi(Session().Selection().index, boneId, IsAltHeld(io), false);
    }
    else
    {
        SelectBoneWithModifiers(boneId, multiMod, IsAltHeld(io));
    }
}

void EditorWindow::DrawHierarchyPanel()
{
    hierarchyFocused_ = false;
    if (!Session().Panels().hierarchy)
    {
        return;
    }

    if (ImGui::Begin(kPanelHierarchy, nullptr, ImGuiWindowFlags_NoTitleBar))
    {
        hierarchyFocused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        PanelHeading("层级", ImGui::GetContentRegionAvail().x);
        const RigDocument& doc = Session().Document();
        const EditorSelection& sel = Session().Selection();

        ImGui::PushStyleColor(ImGuiCol_Header, ui::kAccentSurface);
        bool showBonesTab = false;
        bool showLayersTab = false;
        ImGui::PushStyleVar(ImGuiStyleVar_TabMinWidthBase, 82.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_TabBarOverlineSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_Tab, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        ImGui::PushStyleColor(ImGuiCol_TabSelected, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        const auto underlineTab = [] {
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddLine({min.x, max.y - 1.0f}, {max.x, max.y - 1.0f},
                                                ImGui::ColorConvertFloat4ToU32(ui::kAccent), 2.0f);
        };
        if (IsPinOnlyMode())
        {
            showLayersTab = true;
            showBonesTab = false;
        }
        else if (ImGui::BeginTabBar("##hierarchy-views"))
        {
            if (ImGui::BeginTabItem("骨骼"))
            {
                underlineTab();
                showBonesTab = true;
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("图层"))
            {
                underlineTab();
                showLayersTab = true;
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar(2);
        if (showBonesTab)
        {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextWithHint("##bone-filter", "搜索骨骼", hierarchyBoneFilter_.InputBuf,
                                         IM_ARRAYSIZE(hierarchyBoneFilter_.InputBuf)))
            {
                hierarchyBoneFilter_.Build();
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("按名称筛选骨骼");
            }
        }

        // 图像图层（按 Photoshop / AE 习惯从顶层到底层显示）
        // 注意：遍历 doc.layers 期间禁止直接提交文档命令（DocumentHistory 扩容会使 doc/layer 引用失效），
        // 统一在循环结束后再执行。
        std::optional<std::pair<LayerId, bool>> pendingVisibilityToggle;
        std::optional<std::pair<LayerId, bool>> pendingSoloToggle;
        bool pendingClearAllSolo = false;
        bool pendingImportPsd = false;
        bool pendingImportPng = false;
        lastLayerPanelOrder_.clear();
        lastLayerPanelOrder_.reserve(doc.layers.size());
        for (std::size_t rev = doc.layers.size(); rev-- > 0;)
        {
            lastLayerPanelOrder_.push_back(doc.layers[rev].id);
        }
        std::erase_if(selectedLayerIds_, [&](LayerId id) { return Session().FindLayer(id) == nullptr; });
        if (showLayersTab && ImGui::TreeNodeEx("图像图层", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (doc.layers.empty())
            {
                ImGui::TextDisabled("（暂无图像图层）");
                if (ImGui::SmallButton("导入 PSD..."))
                {
                    pendingImportPsd = true;
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (ImGui::SmallButton("导入 PNG..."))
                {
                    pendingImportPng = true;
                }
            }
            else
            {
                std::size_t soloCount = 0;
                for (const ImageLayer& l : doc.layers)
                {
                    if (l.solo)
                    {
                        ++soloCount;
                    }
                }
                const bool anySolo = soloCount > 0;
                if (anySolo)
                {
                    ImGui::TextColored(ui::kAccent, "独显中 (%zu)", soloCount);
                    ImGui::SameLine(0.0f, 8.0f);
                    if (ImGui::SmallButton("全部取消"))
                    {
                        pendingClearAllSolo = true;
                    }
                    ImGui::Spacing();
                }
                if (importHostPrecompLayers_)
                {
                    const bool canRefresh = !precompImportRunning_.load(std::memory_order_acquire);
                    ImGui::BeginDisabled(!canRefresh);
                    if (ImGui::SmallButton("刷新预合成"))
                    {
                        TriggerRefreshPrecomp();
                    }
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    {
                        ImGui::SetTooltip("同步 AE 预合成内最新效果（加发光/描边等会自动外扩网格并保留骨骼权重与图钉）");
                    }
                    ImGui::Spacing();
                }
                if (selectedLayerIds_.size() > 1)
                {
                    ImGui::TextDisabled("已选中 %zu 个图层（Ctrl 多选 / Shift 连选 / Ctrl+A 全选）",
                                        selectedLayerIds_.size());
                }

                // AE 风格图层开关绘制：左侧眼睛（显隐）+ 右侧圆点（独奏/Solo）
                auto drawAeEyeSwitch = [&](const char* id, bool visible, bool dimmedBySolo) -> bool {
                    constexpr float kSz = 19.0f;
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const bool clicked = ImGui::InvisibleButton(id, ImVec2(kSz, kSz));
                    const bool hov = ImGui::IsItemHovered();
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 pMax(p.x + kSz, p.y + kSz);
                    dl->AddRectFilled(p, pMax, hov ? IM_COL32(62, 66, 65, 220) : IM_COL32(34, 36, 38, 220), 3.0f);
                    dl->AddRect(p, pMax, hov ? IM_COL32(115, 120, 118, 220) : IM_COL32(62, 65, 64, 180), 3.0f);

                    if (visible || hov)
                    {
                        const ImU32 col = visible
                                              ? (dimmedBySolo ? IM_COL32(130, 134, 132, 160) : IM_COL32(232, 234, 226, 245))
                                              : IM_COL32(120, 124, 122, 110);
                        const float cx = p.x + kSz * 0.5f;
                        const float cy = p.y + kSz * 0.5f;
                        const ImVec2 left(cx - 6.2f, cy);
                        const ImVec2 right(cx + 6.2f, cy);
                        dl->AddBezierCubic(left, ImVec2(cx - 3.0f, cy - 5.2f), ImVec2(cx + 3.0f, cy - 5.2f), right, col, 1.35f);
                        dl->AddBezierCubic(left, ImVec2(cx - 3.0f, cy + 5.2f), ImVec2(cx + 3.0f, cy + 5.2f), right, col, 1.35f);
                        if (visible)
                        {
                            dl->AddCircleFilled(ImVec2(cx, cy), 2.3f, col, 12);
                        }
                    }
                    if (hov)
                    {
                        ImGui::SetTooltip(visible ? "隐藏图层" : "显示图层");
                    }
                    return clicked;
                };

                auto drawAeSoloSwitch = [&](const char* id, bool soloed) -> bool {
                    constexpr float kSz = 19.0f;
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const bool clicked = ImGui::InvisibleButton(id, ImVec2(kSz, kSz));
                    const bool hov = ImGui::IsItemHovered();
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 pMax(p.x + kSz, p.y + kSz);
                    dl->AddRectFilled(p, pMax,
                                      soloed ? IM_COL32(58, 72, 36, 235)
                                             : (hov ? IM_COL32(62, 66, 65, 220) : IM_COL32(34, 36, 38, 220)),
                                      3.0f);
                    dl->AddRect(p, pMax,
                                soloed ? ImGui::ColorConvertFloat4ToU32(ui::kAccent)
                                       : (hov ? IM_COL32(115, 120, 118, 220) : IM_COL32(62, 65, 64, 180)),
                                3.0f);

                    const ImVec2 c(p.x + kSz * 0.5f, p.y + kSz * 0.5f);
                    if (soloed)
                    {
                        dl->AddCircleFilled(c, 4.4f, ImGui::ColorConvertFloat4ToU32(ui::kAccent), 16);
                    }
                    else if (hov)
                    {
                        dl->AddCircle(c, 3.8f, IM_COL32(170, 178, 165, 160), 16, 1.3f);
                    }
                    if (hov)
                    {
                        ImGui::SetTooltip(soloed ? "取消单独显示（Solo）" : "单独显示此图层（Solo）");
                    }
                    return clicked;
                };

                for (std::size_t rev = doc.layers.size(); rev-- > 0;)
                {
                    const ImageLayer& layer = doc.layers[rev];
                    const LayerId layerId = layer.id;
                    const bool isSolo = layer.solo;
                    ImGui::PushID(static_cast<int>(layerId));
                    if (drawAeEyeSwitch("##eye", layer.visible, anySolo && !isSolo))
                    {
                        pendingVisibilityToggle = std::make_pair(layerId, !layer.visible);
                    }
                    ImGui::SameLine(0.0f, 3.0f);
                    if (drawAeSoloSwitch("##solo", isSolo))
                    {
                        pendingSoloToggle = std::make_pair(layerId, !isSolo);
                    }
                    ImGui::SameLine(0.0f, 6.0f);
                    const bool selected = (sel.kind == SelectionKind::Layer && sel.layerId == layerId) ||
                                          selectedLayerIds_.contains(layerId) ||
                                          SelectedBindingLayer() == layerId;
                    const std::string baseLabel =
                        layer.name.empty() ? ("图层 #" + std::to_string(layerId)) : layer.name;
                    const bool hasMatte =
                        layer.matteMode != TrackMatteMode::None && layer.matteLayerId != kNoLayer;
                    const std::string label =
                        hasMatte ? (baseLabel + ((layer.matteMode == TrackMatteMode::AlphaInverted ||
                                                  layer.matteMode == TrackMatteMode::LumaInverted)
                                                     ? " [反遮]"
                                                     : " [遮]"))
                                 : baseLabel;
                    if (ImGui::Selectable(label.c_str(), selected))
                    {
                        const ImGuiIO& io = ImGui::GetIO();
                        const bool ctrl = io.KeyCtrl;
                        const bool shift = IsShiftHeld(io);
                        activeListFocus_ = ActiveListFocus::Layers;
                        if (shift)
                        {
                            if (layerSelectionAnchor_ == kNoLayer && sel.kind == SelectionKind::Layer &&
                                sel.layerId != kNoLayer)
                            {
                                layerSelectionAnchor_ = sel.layerId;
                            }
                            auto findLayerIdx = [&](LayerId target) -> std::optional<std::size_t> {
                                for (std::size_t i = 0; i < lastLayerPanelOrder_.size(); ++i)
                                {
                                    if (lastLayerPanelOrder_[i] == target)
                                    {
                                        return i;
                                    }
                                }
                                return std::nullopt;
                            };
                            const auto aIdx = findLayerIdx(layerSelectionAnchor_);
                            const auto cIdx = findLayerIdx(layerId);
                            if (!ctrl)
                            {
                                selectedBoneIds_.clear();
                                selectedPinRefs_.clear();
                                selectedLayerIds_.clear();
                            }
                            if (aIdx.has_value() && cIdx.has_value())
                            {
                                const std::size_t lo = std::min(*aIdx, *cIdx);
                                const std::size_t hi = std::max(*aIdx, *cIdx);
                                for (std::size_t i = lo; i <= hi; ++i)
                                {
                                    selectedLayerIds_.insert(lastLayerPanelOrder_[i]);
                                }
                            }
                            else
                            {
                                selectedLayerIds_.insert(layerId);
                                layerSelectionAnchor_ = layerId;
                            }
                            Session().SelectLayer(layerId);
                            SyncDraftLayerFromSession();
                        }
                        else if (ctrl)
                        {
                            if (selectedLayerIds_.empty() && sel.kind == SelectionKind::Layer &&
                                sel.layerId != kNoLayer)
                            {
                                selectedLayerIds_.insert(sel.layerId);
                            }
                            selectedBoneIds_.clear();
                            selectedPinRefs_.clear();
                            if (selectedLayerIds_.contains(layerId))
                            {
                                selectedLayerIds_.erase(layerId);
                                if (!selectedLayerIds_.empty())
                                {
                                    Session().SelectLayer(*selectedLayerIds_.begin());
                                    SyncDraftLayerFromSession();
                                }
                            }
                            else
                            {
                                selectedLayerIds_.insert(layerId);
                                Session().SelectLayer(layerId);
                                SyncDraftLayerFromSession();
                            }
                            layerSelectionAnchor_ = layerId;
                        }
                        else
                        {
                            PrepareBindingSelection(false);
                            selectedBoneIds_.clear();
                            selectedPinRefs_.clear();
                            selectedLayerIds_.clear();
                            selectedLayerIds_.insert(layerId);
                            layerSelectionAnchor_ = layerId;
                            Session().SelectLayer(layerId);
                            SyncDraftLayerFromSession();
                        }
                    }
                    ui::SelectionEdge(selected);
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }

        // 骨骼树
        bool pendingCreateRootBone = false;
        bool pendingCreateChildBone = false;
        if (showBonesTab)
        {
            if (doc.bones.empty())
            {
                ImGui::TextDisabled("（暂无骨骼，按 N 在视口拖动即可绘制）");
            }
            else if (hierarchyBoneFilter_.IsActive())
            {
                bool matched = false;
                for (const Bone& bone : doc.bones)
                {
                    const std::string name = bone.name.empty() ? ("骨骼 #" + std::to_string(bone.id)) : bone.name;
                    if (!hierarchyBoneFilter_.PassFilter(name.c_str()))
                    {
                        continue;
                    }
                    matched = true;
                    const bool selected = (sel.kind == SelectionKind::Bone && sel.boneId == bone.id) ||
                                          selectedBoneIds_.contains(bone.id);
                    ImGui::PushID(reinterpret_cast<void*>(static_cast<std::uintptr_t>(bone.id)));
                    if (ImGui::Selectable(name.c_str(), selected))
                    {
                        ActivateHierarchyBone(bone.id);
                    }
                    ui::SelectionEdge(selected);
                    ImGui::PopID();
                }
                if (!matched)
                {
                    ImGui::TextDisabled("无匹配骨骼");
                }
            }
            else
            {
                std::unordered_map<BoneId, std::size_t> boneIndexById;
                boneIndexById.reserve(doc.bones.size());
                std::unordered_map<BoneId, std::vector<BoneId>> childrenByParent;
                childrenByParent.reserve(doc.bones.size());
                for (std::size_t i = 0; i < doc.bones.size(); ++i)
                {
                    boneIndexById.emplace(doc.bones[i].id, i);
                    if (doc.bones[i].parentId != kNoBone && doc.bones[i].parentId != doc.bones[i].id)
                    {
                        childrenByParent[doc.bones[i].parentId].push_back(doc.bones[i].id);
                    }
                }
                std::vector<bool> visited(doc.bones.size(), false);
                for (std::size_t i = 0; i < doc.bones.size(); ++i)
                {
                    if (doc.bones[i].parentId == kNoBone)
                    {
                        DrawBoneTreeRecursive(doc.bones[i].id, visited, boneIndexById, childrenByParent);
                    }
                }
                for (std::size_t i = 0; i < doc.bones.size(); ++i)
                {
                    if (!visited[i])
                    {
                        DrawBoneTreeRecursive(doc.bones[i].id, visited, boneIndexById, childrenByParent);
                    }
                }
            }
        }

        // 网格列表
        if (showLayersTab && ImGui::TreeNode("网格"))
        {
            if (doc.meshes.empty())
            {
                ImGui::TextDisabled("（暂无网格）");
            }
            else
            {
                for (std::size_t i = 0; i < doc.meshes.size(); ++i)
                {
                    const bool selected = sel.kind == SelectionKind::Mesh && sel.index == i;
                    const std::string label =
                        doc.meshes[i].name.empty() ? ("网格 #" + std::to_string(i + 1)) : doc.meshes[i].name;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(label.c_str(), selected))
                    {
                        PrepareBindingSelection(ImGui::GetIO().KeyShift);
                        Session().SelectMesh(i);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }

        const bool showExtras = showBonesTab && ImGui::TreeNode("约束与动画");
        if (showExtras)
        {
            if (ImGui::SmallButton("+ 根骨骼"))
            {
                pendingCreateRootBone = true;
            }
            if (sel.kind == SelectionKind::Bone)
            {
                ImGui::SameLine(0.0f, 6.0f);
                if (ImGui::SmallButton("+ 子骨骼"))
                {
                    pendingCreateChildBone = true;
                }
            }
        }

        // IK 约束列表
        if (showExtras && ImGui::TreeNode("IK 约束"))
        {
            if (doc.ikConstraints.empty())
            {
                ImGui::TextDisabled("（暂无 IK；选中子骨骼在属性栏一键创建 2 骨 IK）");
            }
            else
            {
                for (const IkConstraint& ik : doc.ikConstraints)
                {
                    const bool selected = sel.kind == SelectionKind::IkConstraint && sel.ikId == ik.id;
                    const std::string label =
                        ik.name.empty() ? ("IK #" + std::to_string(ik.id)) : ik.name;
                    ImGui::PushID(static_cast<int>(ik.id));
                    if (ImGui::Selectable(label.c_str(), selected))
                    {
                        Session().SelectIkConstraint(ik.id);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }

        bool pendingCreateSway = false;
        if (showExtras && ImGui::TreeNode("自动飘动"))
        {
            if (Session().Mode() == EditorMode::Setup)
            {
                ImGui::BeginDisabled(sel.kind != SelectionKind::Bone);
                pendingCreateSway = ImGui::SmallButton("添加自动飘动");
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                {
                    ImGui::SetTooltip("选中一根骨骼，或按住 Shift 选中一条连续骨骼链。");
                }
            }
            for (const auto& sway : doc.swayConstraints)
            {
                ImGui::PushID(static_cast<int>(sway.id));
                const bool selected = sel.kind == SelectionKind::SwayConstraint && sel.swayId == sway.id;
                if (ImGui::Selectable(sway.name.c_str(), selected))
                {
                    Session().SelectSwayConstraint(sway.id);
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }

        std::vector<BoneId> pendingAddPhysics;
        std::vector<BoneId> pendingPhysicsPresetBones;
        std::optional<std::size_t> pendingPhysicsPresetIndex;
        BoneId pendingRemovePhysics = kNoBone;
        if (showExtras && ImGui::TreeNode("骨骼物理"))
        {
            auto selectedBones = SelectedBones();
            if (Session().Mode() == EditorMode::Setup)
            {
                auto targets = selectedBones;
                const BoneId singleBone = targets.size() == 1 ? targets.front() : kNoBone;
                std::erase_if(targets, [&](BoneId boneId) {
                    return std::ranges::find(doc.physicsConstraints, boneId, &PhysicsConstraint::boneId) !=
                           doc.physicsConstraints.end();
                });
                const bool canRemove = singleBone != kNoBone && targets.empty();
                ImGui::BeginDisabled(!canRemove && targets.empty());
                if (ImGui::SmallButton(canRemove ? "移除所选骨骼的物理" : "给所选骨骼添加物理"))
                {
                    if (canRemove)
                    {
                        pendingRemovePhysics = singleBone;
                    }
                    else
                    {
                        pendingAddPhysics = std::move(targets);
                    }
                }
                ImGui::EndDisabled();
            }
            const bool canApplyChainPreset =
                !selectedBones.empty() &&
                (Session().Mode() == EditorMode::Setup ||
                 std::ranges::all_of(selectedBones, [&](BoneId boneId) {
                     return Session().FindPhysicsConstraint(boneId) != nullptr;
                 }));
            ImGui::BeginDisabled(!canApplyChainPreset);
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::BeginCombo("##physics-chain-preset", "一键应用骨链预设…"))
            {
                const auto presets = PhysicsPresets();
                for (std::size_t i = 0; i < presets.size(); ++i)
                {
                    if (ImGui::Selectable(presets[i].name))
                    {
                        pendingPhysicsPresetBones = selectedBones;
                        pendingPhysicsPresetIndex = i;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            {
                ImGui::SetTooltip("为选中的单根骨骼或连续骨链一键配置物理，参数从根部到尖端自动渐变。");
            }
            for (const auto& constraint : doc.physicsConstraints)
            {
                if (const Bone* bone = Session().FindBone(constraint.boneId))
                {
                    const auto id = std::to_string(bone->id);
                    const auto label = (bone->name.empty() ? "骨骼 #" + id : bone->name) + "##physics" + id;
                    const bool selected = sel.kind == SelectionKind::Bone && sel.boneId == bone->id;
                    if (ImGui::Selectable(label.c_str(), selected))
                    {
                        SelectBoneWithModifiers(bone->id, false, false);
                    }
                }
            }
            if (!doc.physicsConstraints.empty())
            {
                ImGui::TextDisabled("Animate 中拖动或播放即可预览");
            }
            ImGui::TreePop();
        }

        std::optional<std::tuple<ConstraintKind, std::uint32_t, int>> pendingMoveConstraint;
        if ((!doc.ikConstraints.empty() || !doc.physicsConstraints.empty()) &&
            showExtras && ImGui::TreeNode("约束顺序"))
        {
            const auto order = ResolveConstraintOrder(doc);
            const bool canReorder = (Session().Mode() == EditorMode::Setup);
            for (std::size_t i = 0; i < order.size(); ++i)
            {
                const auto& item = order[i];
                ImGui::PushID(static_cast<int>(i));
                std::string label;
                if (item.kind == ConstraintKind::Ik)
                {
                    const auto* ik = Session().FindIkConstraint(item.targetId);
                    label = "[IK] " + (ik && !ik->name.empty() ? ik->name : ("#" + std::to_string(item.targetId)));
                }
                else
                {
                    const auto* bone = Session().FindBone(item.targetId);
                    label = "[物理] " + (bone && !bone->name.empty() ? bone->name : ("#" + std::to_string(item.targetId)));
                }
                if (canReorder)
                {
                    ImGui::BeginDisabled(i == 0);
                    if (ImGui::SmallButton("↑"))
                    {
                        pendingMoveConstraint = {item.kind, item.targetId, -1};
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine(0.0f, 2.0f);
                    ImGui::BeginDisabled(i + 1 >= order.size());
                    if (ImGui::SmallButton("↓"))
                    {
                        pendingMoveConstraint = {item.kind, item.targetId, 1};
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                }
                ImGui::TextUnformatted(label.c_str());
                ImGui::PopID();
            }
            if (!canReorder)
            {
                ImGui::TextDisabled("切到 Setup 模式可调整顺序");
            }
            ImGui::TreePop();
        }

        std::optional<std::pair<std::size_t, PinId>> pendingSelectPin;
        bool hasAnyPins = false;
        for (const Mesh& m : doc.meshes)
        {
            if (!m.pins.empty())
            {
                hasAnyPins = true;
                break;
            }
        }
        if (showLayersTab && hasAnyPins && ImGui::TreeNode("图钉"))
        {
            for (std::size_t mi = 0; mi < doc.meshes.size(); ++mi)
            {
                const Mesh& m = doc.meshes[mi];
                for (const Pin& pin : m.pins)
                {
                    ImGui::PushID(static_cast<int>(mi * 10000 + pin.id));
                    const char* badge = pin.kind == PinKind::Bend
                                            ? "[旋缩] "
                                            : (pin.kind == PinKind::Rotate
                                                   ? "[旋转] "
                                                   : (pin.kind == PinKind::Scale
                                                          ? "[缩放] "
                                                          : (pin.kind == PinKind::Starch ? "[固定] " : "[位置] ")));
                    const std::string pName = pin.name.empty() ? ("图钉 #" + std::to_string(pin.id)) : pin.name;
                    const std::string label = std::string(badge) + pName;
                    const bool selected = sel.kind == SelectionKind::Pin && sel.index == mi && sel.pinId == pin.id;
                    if (ImGui::Selectable(label.c_str(), selected))
                    {
                        pendingSelectPin = {mi, pin.id};
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }

        // 动画段列表
        if (showExtras && ImGui::TreeNode("动画"))
        {
            if (doc.animations.empty())
            {
                ImGui::TextDisabled("（暂无动画）");
            }
            else
            {
                for (std::size_t i = 0; i < doc.animations.size(); ++i)
                {
                    const bool selected = sel.kind == SelectionKind::Animation && sel.index == i;
                    const std::string label =
                        doc.animations[i].name.empty() ? ("动画 #" + std::to_string(i + 1)) : doc.animations[i].name;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(label.c_str(), selected))
                    {
                        Session().SelectAnimation(i);
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }

        if (showExtras)
        {
            ImGui::TreePop();
        }

        ImGui::Separator();
        if (ImGui::Selectable("文档设置", sel.kind == SelectionKind::Document))
        {
            selectedBoneIds_.clear();
            Session().SelectDocument();
        }
        ui::SelectionEdge(sel.kind == SelectionKind::Document);

        ImGui::PopStyleColor();

        // 在所有对 doc 引用的遍历完全结束后，再执行延迟的文档修改命令。
        if (pendingVisibilityToggle.has_value())
        {
            const auto [targetId, newVisible] = *pendingVisibilityToggle;
            if (selectedLayerIds_.size() > 1 && selectedLayerIds_.contains(targetId))
            {
                std::vector<LayerId> ids(selectedLayerIds_.begin(), selectedLayerIds_.end());
                Session().ExecuteBatch(newVisible ? "批量显示图层" : "批量隐藏图层",
                                       [&](EditorSession& batch) -> CommandResult {
                                           CommandResult overall = CommandResult::NoChange;
                                           for (LayerId lid : ids)
                                           {
                                               if (batch.SetLayerVisibility(lid, newVisible) == CommandResult::Applied)
                                               {
                                                   overall = CommandResult::Applied;
                                               }
                                           }
                                           return overall;
                                       });
            }
            else
            {
                Session().SetLayerVisibility(targetId, newVisible);
            }
        }
        else if (pendingSoloToggle.has_value())
        {
            const auto [targetId, newSolo] = *pendingSoloToggle;
            if (selectedLayerIds_.size() > 1 && selectedLayerIds_.contains(targetId))
            {
                std::vector<LayerId> ids(selectedLayerIds_.begin(), selectedLayerIds_.end());
                Session().ExecuteBatch(newSolo ? "批量独显图层" : "批量取消独显",
                                       [&](EditorSession& batch) -> CommandResult {
                                           CommandResult overall = CommandResult::NoChange;
                                           for (LayerId lid : ids)
                                           {
                                               if (batch.SetLayerSolo(lid, newSolo) == CommandResult::Applied)
                                               {
                                                   overall = CommandResult::Applied;
                                               }
                                           }
                                           return overall;
                                       });
            }
            else
            {
                Session().SetLayerSolo(targetId, newSolo);
            }
        }
        else if (pendingClearAllSolo)
        {
            Session().ClearAllLayerSolo();
        }
        else if (pendingImportPsd)
        {
            ImportPsdViaDialog(false);
        }
        else if (pendingImportPng)
        {
            ImportPngViaDialog();
        }
        else if (pendingCreateRootBone)
        {
            Transform2D t;
            t.translation = Vec2{static_cast<float>(canvasWidth_) * 0.5f, static_cast<float>(canvasHeight_) * 0.5f};
            Session().CreateBone({}, kNoBone, t, 120.0f);
            SyncDraftBoneFromSession();
        }
        else if (pendingCreateChildBone && Session().Selection().kind == SelectionKind::Bone)
        {
            const Bone* parent = Session().FindBone(Session().Selection().boneId);
            Transform2D t;
            if (parent != nullptr)
            {
                t.translation = Vec2{parent->length, 0.0f};
            }
            Session().CreateBone({}, Session().Selection().boneId, t, 100.0f);
            SyncDraftBoneFromSession();
        }
        else if (pendingCreateSway && Session().Selection().kind == SelectionKind::Bone)
        {
            if (Session().CreateSwayConstraint(SelectedBones()) == CommandResult::Applied)
            {
                statusNotice_ = "已添加自动飘动（切换到动画模式后按空格即可播放预览）。";
                statusIsError_ = false;
            }
            else
            {
                statusNotice_ = "请选择单根骨骼或一条连续、无分叉的骨骼链。";
                statusIsError_ = true;
            }
        }
        else if (!pendingAddPhysics.empty())
        {
            if (Session().AddPhysicsConstraints(pendingAddPhysics) == CommandResult::Applied)
            {
                statusNotice_ = "已为 " + std::to_string(pendingAddPhysics.size()) +
                                " 根骨骼添加物理。切到 Animate 后拖动父骨骼即可预览。";
                statusIsError_ = false;
            }
        }
        else if (pendingPhysicsPresetIndex.has_value() && !pendingPhysicsPresetBones.empty())
        {
            const auto result = Session().ApplyPhysicsChainPreset(
                pendingPhysicsPresetBones, *pendingPhysicsPresetIndex);
            if (result == CommandResult::Applied)
            {
                const auto& preset = PhysicsPresets()[*pendingPhysicsPresetIndex];
                statusNotice_ = std::string("已应用「") + preset.name + "」骨链预设到 " +
                                std::to_string(pendingPhysicsPresetBones.size()) + " 根骨骼。";
                statusIsError_ = false;
            }
            else if (result == CommandResult::NoChange)
            {
                statusNotice_ = "所选骨链已使用该预设参数。";
                statusIsError_ = false;
            }
            else
            {
                statusNotice_ = "请选择单根骨骼或一条连续、无分叉的骨骼链。";
                statusIsError_ = true;
            }
        }
        else if (pendingRemovePhysics != kNoBone)
        {
            Session().RemovePhysicsConstraint(pendingRemovePhysics);
        }
        else if (pendingMoveConstraint.has_value())
        {
            const auto [kind, targetId, delta] = *pendingMoveConstraint;
            Session().MoveConstraintOrder(kind, targetId, delta);
        }
        else if (pendingSelectPin.has_value())
        {
            Session().SelectPin(pendingSelectPin->first, pendingSelectPin->second);
        }

        // Spine 插槽与皮肤（Slots & Skins）
        ImGui::Separator();
        if (ImGui::CollapsingHeader("插槽与皮肤 (Spine Slots & Skins)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const EditorSelection curSel = Session().Selection();
            const bool layerSelected = (curSel.kind == SelectionKind::Layer && curSel.layerId != kNoLayer);
            if (ImGui::SmallButton("+ 空插槽"))
            {
                const BoneId bindBone = (curSel.kind == SelectionKind::Bone) ? curSel.boneId : kNoBone;
                Session().CreateSlot("", bindBone);
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!layerSelected);
            if (ImGui::SmallButton("+ 从选中图层建插槽"))
            {
                Session().CreateSlotFromLayer(curSel.layerId, kNoBone, "default");
            }
            ImGui::EndDisabled();

            if (Session().Mode() == EditorMode::Animate && ActiveClipIndex().has_value() &&
                !Session().Document().slots.empty())
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("重置绘制顺序帧"))
                {
                    Session().SetDrawOrderKeyframe(*ActiveClipIndex(), currentTimeSeconds_, {});
                }
            }

            // 收集插槽列表副本避免迭代期间悬空引用
            const std::vector<Slot> slotsCopy = Session().Document().slots;
            SlotId pendingSelectSlot = kNoSlot;
            SlotId pendingToggleSlotVis = kNoSlot;
            std::optional<std::pair<SlotId, int>> pendingMoveSlot;

            if (slotsCopy.empty())
            {
                ImGui::TextDisabled("暂无插槽（可选中图层点「+ 从选中图层建插槽」体验 Spine 插槽与皮肤）");
            }
            else
            {
                // 顶层在前显示（与图层面板一致）
                for (std::size_t rev = slotsCopy.size(); rev > 0; --rev)
                {
                    const std::size_t idx = rev - 1;
                    const Slot& s = slotsCopy[idx];
                    ImGui::PushID(static_cast<int>(s.id));
                    const bool isSel = (curSel.kind == SelectionKind::Slot && curSel.slotId == s.id);
                    if (ImGui::SmallButton(s.visible ? "显" : "隐"))
                    {
                        pendingToggleSlotVis = s.id;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("↑") && idx + 1 < slotsCopy.size())
                    {
                        pendingMoveSlot = {s.id, 1};
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("↓") && idx > 0)
                    {
                        pendingMoveSlot = {s.id, -1};
                    }
                    ImGui::SameLine();
                    std::string label = s.name + (s.attachmentName.empty() ? " [空]" : (" [" + s.attachmentName + "]"));
                    if (ImGui::Selectable(label.c_str(), isSel))
                    {
                        pendingSelectSlot = s.id;
                    }
                    ImGui::PopID();
                }
            }

            if (pendingSelectSlot != kNoSlot)
            {
                Session().SelectSlot(pendingSelectSlot);
            }
            if (pendingToggleSlotVis != kNoSlot)
            {
                if (const Slot* s = FindSlot(Session().Document(), pendingToggleSlotVis))
                {
                    Slot updated = *s;
                    updated.visible = !updated.visible;
                    Session().UpdateSlot(updated, "切换插槽可见性");
                }
            }
            if (pendingMoveSlot.has_value())
            {
                Session().MoveSlotOrder(pendingMoveSlot->first, pendingMoveSlot->second);
            }

            // 皮肤（Skins）多皮肤组合预览
            ImGui::Spacing();
            ImGui::TextUnformatted("皮肤组合 (Skins)");
            static char newSkinNameBuf[64] = {};
            ImGui::SetNextItemWidth(130.0f);
            ImGui::InputTextWithHint("##new_skin_name", "新皮肤名称", newSkinNameBuf, sizeof(newSkinNameBuf));
            ImGui::SameLine();
            if (ImGui::SmallButton("+ 皮肤") && newSkinNameBuf[0] != '\0')
            {
                if (Session().CreateSkin(newSkinNameBuf) == CommandResult::Applied)
                {
                    newSkinNameBuf[0] = '\0';
                }
            }

            const std::vector<Skin> skinsCopy = Session().Document().skins;
            std::vector<std::string> activeSkinsCopy = Session().Document().activeSkinNames;
            bool activeSkinsChanged = false;
            std::string pendingDeleteSkin;
            for (const Skin& sk : skinsCopy)
            {
                if (sk.name == "default")
                {
                    ImGui::BulletText("default（基础皮肤，%zu 附件）", sk.entries.size());
                    continue;
                }
                ImGui::PushID(sk.name.c_str());
                auto it = std::find(activeSkinsCopy.begin(), activeSkinsCopy.end(), sk.name);
                bool active = (it != activeSkinsCopy.end());
                std::string skLabel = sk.name + " (" + std::to_string(sk.entries.size()) + ")";
                if (ImGui::Checkbox(skLabel.c_str(), &active))
                {
                    if (active)
                    {
                        activeSkinsCopy.push_back(sk.name);
                    }
                    else if (it != activeSkinsCopy.end())
                    {
                        activeSkinsCopy.erase(it);
                    }
                    activeSkinsChanged = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删"))
                {
                    pendingDeleteSkin = sk.name;
                }
                ImGui::PopID();
            }
            if (activeSkinsChanged)
            {
                Session().SetActiveSkins(std::move(activeSkinsCopy));
            }
            if (!pendingDeleteSkin.empty())
            {
                Session().DeleteSkin(std::move(pendingDeleteSkin));
            }
        }

        // Spine 4.2 变换约束、路径约束与事件（Transform / Path / Events）
        if (ImGui::CollapsingHeader("约束与事件 (Transform / Path / Events)"))
        {
            const std::vector<Bone> bonesCopy = Session().Document().bones;
            const std::vector<Slot> slotsCopy = Session().Document().slots;

            // 1) 变换约束
            ImGui::TextUnformatted("变换约束 (Transform Constraints)");
            if (bonesCopy.size() >= 2)
            {
                static int tcSrcIdx = 0;
                static int tcDstIdx = 1;
                if (tcSrcIdx >= static_cast<int>(bonesCopy.size())) { tcSrcIdx = 0; }
                if (tcDstIdx >= static_cast<int>(bonesCopy.size())) { tcDstIdx = 0; }
                ImGui::SetNextItemWidth(95.0f);
                if (ImGui::BeginCombo("##tc_src", bonesCopy[tcSrcIdx].name.c_str()))
                {
                    for (int i = 0; i < static_cast<int>(bonesCopy.size()); ++i)
                    {
                        if (ImGui::Selectable(bonesCopy[i].name.c_str(), i == tcSrcIdx)) { tcSrcIdx = i; }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::TextUnformatted("→");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(95.0f);
                if (ImGui::BeginCombo("##tc_dst", bonesCopy[tcDstIdx].name.c_str()))
                {
                    for (int i = 0; i < static_cast<int>(bonesCopy.size()); ++i)
                    {
                        if (ImGui::Selectable(bonesCopy[i].name.c_str(), i == tcDstIdx)) { tcDstIdx = i; }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("+ 变换约束") && tcSrcIdx != tcDstIdx)
                {
                    Session().CreateTransformConstraint("", {bonesCopy[tcSrcIdx].id}, bonesCopy[tcDstIdx].id);
                }
            }
            const std::vector<TransformConstraint> tcsCopy = Session().Document().transformConstraints;
            std::uint32_t pendingDelTc = 0;
            for (const TransformConstraint& tc : tcsCopy)
            {
                ImGui::PushID(static_cast<int>(tc.id + 10000));
                TransformConstraint edited = tc;
                bool tcChanged = ImGui::Checkbox("##en", &edited.enabled);
                ImGui::SameLine();
                ImGui::TextUnformatted(tc.name.c_str());
                ImGui::SameLine();
                tcChanged |= ImGui::Checkbox("局部", &edited.local);
                ImGui::SameLine();
                tcChanged |= ImGui::Checkbox("相对", &edited.relative);
                ImGui::SameLine();
                if (ImGui::SmallButton("删")) { pendingDelTc = tc.id; }
                if (tcChanged) { Session().UpdateTransformConstraint(edited); }
                ImGui::PopID();
            }
            if (pendingDelTc != 0) { Session().DeleteTransformConstraint(pendingDelTc); }

            // 2) 路径约束
            ImGui::Separator();
            ImGui::TextUnformatted("路径约束 (Path Constraints)");
            const std::vector<PathConstraint> pcsCopy = Session().Document().pathConstraints;
            std::uint32_t pendingDelPc = 0;
            for (const PathConstraint& pc : pcsCopy)
            {
                ImGui::PushID(static_cast<int>(pc.id + 20000));
                PathConstraint edited = pc;
                bool pcChanged = ImGui::Checkbox("##en", &edited.enabled);
                ImGui::SameLine();
                ImGui::TextUnformatted(pc.name.c_str());
                ImGui::SameLine();
                ImGui::SetNextItemWidth(70.0f);
                pcChanged |= ImGui::DragFloat("位置##pos", &edited.position, 0.01f);
                ImGui::SameLine();
                if (ImGui::SmallButton("删")) { pendingDelPc = pc.id; }
                if (pcChanged) { Session().UpdatePathConstraint(edited); }
                ImGui::PopID();
            }
            if (pendingDelPc != 0) { Session().DeletePathConstraint(pendingDelPc); }

            // 3) 事件 (Events)
            ImGui::Separator();
            ImGui::TextUnformatted("事件 (Events)");
            static char newEvName[64] = {};
            ImGui::SetNextItemWidth(130.0f);
            ImGui::InputTextWithHint("##new_ev_name", "新事件名称", newEvName, sizeof(newEvName));
            ImGui::SameLine();
            if (ImGui::SmallButton("+ 事件") && newEvName[0] != '\0')
            {
                EventData ev;
                ev.name = newEvName;
                if (Session().AddEvent(std::move(ev)) == CommandResult::Applied)
                {
                    newEvName[0] = '\0';
                }
            }
            const std::vector<EventData> evsCopy = Session().Document().events;
            std::string pendingDelEv;
            for (const EventData& ev : evsCopy)
            {
                ImGui::PushID(ev.name.c_str());
                ImGui::BulletText("%s", ev.name.c_str());
                if (Session().Mode() == EditorMode::Animate && ActiveClipIndex().has_value())
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("打事件帧"))
                    {
                        EventKeyframe kf;
                        kf.timeSeconds = currentTimeSeconds_;
                        kf.eventName = ev.name;
                        kf.intValue = ev.intValue;
                        kf.floatValue = ev.floatValue;
                        kf.stringValue = ev.stringValue;
                        kf.volume = ev.volume;
                        kf.balance = ev.balance;
                        Session().SetEventKeyframe(*ActiveClipIndex(), std::move(kf));
                    }
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删")) { pendingDelEv = ev.name; }
                ImGui::PopID();
            }
            if (!pendingDelEv.empty()) { Session().DeleteEvent(pendingDelEv); }
        }
    }
    ImGui::End();
}

void EditorWindow::DrawInspectorPanel()
{
    if (!Session().Panels().inspector)
    {
        return;
    }

    if (ImGui::Begin(kPanelInspector, nullptr, ImGuiWindowFlags_NoTitleBar))
    {
        PanelHeading("属性", ImGui::GetContentRegionAvail().x);
        const RigDocument& doc = Session().Document();
        const EditorSelection& sel = Session().Selection();

        switch (sel.kind)
        {
        case SelectionKind::Document:
            ImGui::TextUnformatted("文档");
            ImGui::TextDisabled("图层 %zu  /  骨骼 %zu", doc.layers.size(), doc.bones.size());
            ImGui::TextDisabled("网格 %zu  /  动画 %zu", doc.meshes.size(), doc.animations.size());
            ImGui::Spacing();
            if (ImGui::CollapsingHeader("画布背景"))
            {
                ImGui::ColorPicker4("##doc-bg-color",
                                    draftColor_,
                                    ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_DisplayRGB |
                                        ImGuiColorEditFlags_PickerHueBar | ImGuiColorEditFlags_AlphaPreviewHalf);
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    Session().SetBackgroundColor(
                        ColorRgba{draftColor_[0], draftColor_[1], draftColor_[2], draftColor_[3]});
                }
                if (ImGui::Button("画布设为透明"))
                {
                    Session().SetBackgroundColor(kDefaultColor);
                    lastPrecompId_ = g_lastPrecompId;
    lastPrecompName_ = g_lastPrecompName;
    SyncDraftColorFromSession();
                }
            }
            if (ImGui::CollapsingHeader("全局物理设置"))
            {
                DrawGlobalPhysicsInspector();
            }
            if (ImGui::CollapsingHeader("预渲染缓存 (LZ4)"))
            {
                RefreshFrameCacheInspection();
                const char* statusText = "未生成";
                ImVec4 statusCol(0.68f, 0.72f, 0.78f, 1.0f);
                if (cachedFrameCacheInfo_.status == render::FrameCacheStatus::Valid)
                {
                    statusText = cachedFrameCacheInfo_.enabled ? "有效（已启用）" : "有效（已停用）";
                    statusCol = cachedFrameCacheInfo_.enabled ? ImVec4(0.35f, 0.90f, 0.48f, 1.0f)
                                                              : ImVec4(0.65f, 0.80f, 0.95f, 1.0f);
                }
                else if (cachedFrameCacheInfo_.status == render::FrameCacheStatus::Stale)
                {
                    statusText = "已过期（工程或参数已修改，AE 将自动实时渲染）";
                    statusCol = ImVec4(0.96f, 0.72f, 0.25f, 1.0f);
                }
                ImGui::TextUnformatted("缓存状态：");
                ImGui::SameLine();
                ImGui::TextColored(statusCol, "%s", statusText);
                ImGui::Text("目标规格：%d x %d  |  %.2f fps", canvasWidth_, canvasHeight_, timelineFps_);
                if (cachedFrameCacheInfo_.frameCount > 0)
                {
                    const double sizeMb = static_cast<double>(cachedFrameCacheInfo_.totalBytes) / (1024.0 * 1024.0);
                    const char* fmtLabel =
                        cachedFrameCacheInfo_.format == render::FrameCacheFormat::PngSequence ? "PNG 序列" : "LZ4";
                    ImGui::Text("已缓存帧：%u 帧 (%s)  |  占用：%.2f MB",
                                cachedFrameCacheInfo_.frameCount,
                                fmtLabel,
                                sizeMb);
                }
                if (cachedFrameCacheInfo_.status == render::FrameCacheStatus::Valid)
                {
                    bool cacheEnabled = cachedFrameCacheInfo_.enabled;
                    if (ImGui::Checkbox("AE 优先使用预渲染缓存", &cacheEnabled))
                    {
                        if (render::SetFrameCacheEnabled(cachedFrameCacheSpec_, cacheEnabled))
                        {
                            cachedFrameCacheInfo_.enabled = cacheEnabled;
                        }
                    }
                }
                ImGui::BeginDisabled(preRenderRunning_.load(std::memory_order_acquire));
                if (ImGui::Button("预渲染 (PNG 序列)"))
                {
                    StartPreRenderClip(render::FrameCacheFormat::PngSequence);
                }
                ImGui::SameLine();
                if (ImGui::Button("预渲染 (LZ4)"))
                {
                    StartPreRenderClip(render::FrameCacheFormat::Lz4);
                }
                ImGui::EndDisabled();
                if (cachedFrameCacheInfo_.frameCount > 0 && !cachedFrameCacheInfo_.cacheDir.empty())
                {
                    ImGui::SameLine();
                    if (ImGui::Button("打开缓存目录"))
                    {
                        ShellExecuteW(hwnd_, L"open", cachedFrameCacheInfo_.cacheDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("清理缓存"))
                {
                    const std::uint64_t freed = render::ClearAllFrameCaches();
                    lastPreRenderedHash_.reset();
                    cachedInspectGen_ = std::numeric_limits<std::uint64_t>::max();
                    const double freedMb = static_cast<double>(freed) / (1024.0 * 1024.0);
                    char msgBuf[128] = {};
                    std::snprintf(msgBuf, sizeof(msgBuf), "已清理预渲染缓存（释放 %.2f MB）", freedMb);
                    statusNotice_ = msgBuf;
                    statusIsError_ = false;
                }
            }
            break;

        case SelectionKind::Layer:
        {
            const ImageLayer* layer = Session().FindLayer(sel.layerId);
            if (layer != nullptr)
            {
                // 提前拷贝标量字段，避免后续提交文档命令导致 layer 指针悬空。
                const LayerId layerId = layer->id;
                const std::string layerName = layer->name;
                const std::uint32_t layerWidth = layer->width;
                const std::uint32_t layerHeight = layer->height;
                bool visible = layer->visible;

                if (draftLayerId_ != layerId)
                {
                    SyncDraftLayerFromSession();
                }

                ImGui::Text("图像图层：%s", layerName.empty() ? "(未命名)" : layerName.c_str());
                ImGui::Separator();
                ImGui::Text("ID：%u  |  尺寸：%u x %u", layerId, layerWidth, layerHeight);

                if (ImGui::Checkbox("显示图层", &visible))
                {
                    Session().SetLayerVisibility(layerId, visible);
                }

                // 轨道遮罩（AE 2024+ 风格：可指定任意上下方图层作为遮罩来源）
                {
                    static constexpr const char* kMatteModeNames[5] = {
                        "无",
                        "Alpha 遮罩",
                        "Alpha 反转遮罩",
                        "亮度遮罩",
                        "亮度反转遮罩",
                    };
                    const TrackMatteMode curMatteMode = layer->matteMode;
                    const LayerId curMatteLayerId = layer->matteLayerId;
                    std::vector<std::pair<LayerId, std::string>> matteCandidates;
                    for (std::size_t rev = doc.layers.size(); rev-- > 0;)
                    {
                        const ImageLayer& cand = doc.layers[rev];
                        if (cand.id != layerId)
                        {
                            matteCandidates.emplace_back(
                                cand.id, cand.name.empty() ? ("图层 #" + std::to_string(cand.id)) : cand.name);
                        }
                    }

                    ImGui::Spacing();
                    if (ImGui::CollapsingHeader("轨道遮罩 (Track Matte)", ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        int modeIdx = static_cast<int>(curMatteMode);
                        if (modeIdx < 0 || modeIdx > 4) modeIdx = 0;
                        if (ImGui::Combo("遮罩模式", &modeIdx, kMatteModeNames, 5))
                        {
                            const auto newMode = static_cast<TrackMatteMode>(modeIdx);
                            LayerId targetMatteId = curMatteLayerId;
                            if (newMode == TrackMatteMode::None)
                            {
                                targetMatteId = kNoLayer;
                            }
                            else if (targetMatteId == kNoLayer && !matteCandidates.empty())
                            {
                                targetMatteId = matteCandidates.front().first;
                            }
                            Session().SetLayerTrackMatte(layerId, targetMatteId, newMode);
                        }

                        std::string matteSrcLabel = "（无）";
                        for (const auto& [cid, cname] : matteCandidates)
                        {
                            if (cid == curMatteLayerId)
                            {
                                matteSrcLabel = cname;
                                break;
                            }
                        }
                        if (ImGui::BeginCombo("遮罩来源图层", matteSrcLabel.c_str()))
                        {
                            if (ImGui::Selectable("（无）", curMatteLayerId == kNoLayer))
                            {
                                Session().SetLayerTrackMatte(layerId, kNoLayer, TrackMatteMode::None);
                            }
                            for (const auto& [cid, cname] : matteCandidates)
                            {
                                const bool isCur = (cid == curMatteLayerId);
                                ImGui::PushID(static_cast<int>(cid));
                                if (ImGui::Selectable(cname.c_str(), isCur))
                                {
                                    const TrackMatteMode effectiveMode =
                                        (curMatteMode == TrackMatteMode::None) ? TrackMatteMode::Alpha : curMatteMode;
                                    Session().SetLayerTrackMatte(layerId, cid, effectiveMode);
                                }
                                ImGui::PopID();
                                if (isCur)
                                {
                                    ImGui::SetItemDefaultFocus();
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::TextDisabled("支持任意上下方图层作为遮罩；关闭遮罩层眼睛后遮罩依然生效。");
                    }
                }

                // 网格变形（AE Mesh Warp 风格：可调行列数贝塞尔曲面网格，支持动画关键帧）
                {
                    const ImageLayer* warpLayerNow = Session().FindLayer(layerId);
                    if (warpLayerNow != nullptr)
                    {
                        const auto activeClipWarp = ActiveClipIndex();
                        const bool isAnimWarp = (Session().Mode() == EditorMode::Animate);
                        MeshWarpGrid curWarp = ResolveViewportLayerWarp(*warpLayerNow, isAnimWarp, activeClipWarp);
                        bool warpEnabled = warpLayerNow->meshWarp.enabled;
                        int warpRows = static_cast<int>(
                            std::clamp(curWarp.rows == 0 ? 3u : curWarp.rows, kMinMeshWarpGridDim, 12u));
                        int warpCols = static_cast<int>(
                            std::clamp(curWarp.columns == 0 ? 3u : curWarp.columns, kMinMeshWarpGridDim, 12u));
                        int warpQuality = static_cast<int>(
                            std::clamp(curWarp.quality == 0 ? 8u : curWarp.quality, kMinMeshWarpQuality, kMaxMeshWarpQuality));

                        ImGui::Spacing();
                        if (ImGui::CollapsingHeader("网格变形 (Mesh Warp)", ImGuiTreeNodeFlags_DefaultOpen))
                        {
                            if (ImGui::Checkbox("启用网格变形", &warpEnabled))
                            {
                                MeshWarpGrid nextGrid = warpLayerNow->meshWarp;
                                if (warpEnabled)
                                {
                                    if (!IsMeshWarpValid(nextGrid))
                                    {
                                        nextGrid = CreateDefaultMeshWarpGrid(
                                            static_cast<std::uint32_t>(warpRows),
                                            static_cast<std::uint32_t>(warpCols),
                                            true,
                                            static_cast<std::uint32_t>(warpQuality));
                                    }
                                    else
                                    {
                                        nextGrid.enabled = true;
                                    }
                                }
                                else
                                {
                                    nextGrid.enabled = false;
                                    if (editingMeshWarp_ && editingMeshWarpLayerId_ == layerId)
                                    {
                                        editingMeshWarp_ = false;
                                        editingMeshWarpLayerId_ = kNoLayer;
                                        selectedWarpPointIdx_ = -1;
                                        draggingWarpPointIdx_ = -1;
                                        draftMeshWarp_.reset();
                                    }
                                }
                                Session().SetLayerMeshWarp(layerId, nextGrid);
                            }

                            if (warpEnabled)
                            {
                                const bool isEditingThisWarp =
                                    editingMeshWarp_ && editingMeshWarpLayerId_ == layerId;
                                ImGui::SameLine();
                                if (isEditingThisWarp)
                                {
                                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.72f, 1.0f));
                                }
                                if (ImGui::Button(isEditingThisWarp ? "完成网格变形" : "编辑变形网格"))
                                {
                                    if (isEditingThisWarp)
                                    {
                                        editingMeshWarp_ = false;
                                        editingMeshWarpLayerId_ = kNoLayer;
                                        selectedWarpPointIdx_ = -1;
                                        draggingWarpPointIdx_ = -1;
                                        draftMeshWarp_.reset();
                                    }
                                    else
                                    {
                                        editingMeshVertices_ = false;
                                        editingWeights_ = false;
                                        editingPins_ = false;
                                        weightBindPickMode_ = false;
                                        editingMeshWarp_ = true;
                                        editingMeshWarpLayerId_ = layerId;
                                        selectedWarpPointIdx_ = -1;
                                        draggingWarpPointIdx_ = -1;
                                        draftMeshWarp_.reset();
                                    }
                                }
                                if (isEditingThisWarp)
                                {
                                    ImGui::PopStyleColor();
                                }

                                bool dimChanged = false;
                                if (ImGui::SliderInt("行数 (Rows)", &warpRows, 1, 12))
                                {
                                    dimChanged = true;
                                }
                                if (ImGui::SliderInt("列数 (Columns)", &warpCols, 1, 12))
                                {
                                    dimChanged = true;
                                }
                                if (dimChanged)
                                {
                                    const MeshWarpGrid rebuilt = CreateDefaultMeshWarpGrid(
                                        static_cast<std::uint32_t>(warpRows),
                                        static_cast<std::uint32_t>(warpCols),
                                        true,
                                        static_cast<std::uint32_t>(warpQuality));
                                    selectedWarpPointIdx_ = -1;
                                    draggingWarpPointIdx_ = -1;
                                    draftMeshWarp_.reset();
                                    Session().SetLayerMeshWarp(layerId, rebuilt);
                                }

                                if (ImGui::SliderInt("细分质量 (Quality)", &warpQuality, 2, 16))
                                {
                                    const ImageLayer* lq = Session().FindLayer(layerId);
                                    if (lq != nullptr)
                                    {
                                        MeshWarpGrid updated = lq->meshWarp;
                                        if (!IsMeshWarpValid(updated))
                                        {
                                            updated = CreateDefaultMeshWarpGrid(
                                                static_cast<std::uint32_t>(warpRows),
                                                static_cast<std::uint32_t>(warpCols),
                                                true,
                                                static_cast<std::uint32_t>(warpQuality));
                                        }
                                        else
                                        {
                                            updated.quality = static_cast<std::uint32_t>(warpQuality);
                                        }
                                        Session().SetLayerMeshWarp(layerId, updated);
                                    }
                                }

                                if (ImGui::Button("重置网格"))
                                {
                                    const MeshWarpGrid resetGrid = CreateDefaultMeshWarpGrid(
                                        static_cast<std::uint32_t>(warpRows),
                                        static_cast<std::uint32_t>(warpCols),
                                        true,
                                        static_cast<std::uint32_t>(warpQuality));
                                    selectedWarpPointIdx_ = -1;
                                    draggingWarpPointIdx_ = -1;
                                    draftMeshWarp_.reset();
                                    if (isAnimWarp)
                                    {
                                        const std::size_t clipIdx = EnsureActiveClip();
                                        Session().SetLayerMeshWarpKeyframe(
                                            clipIdx, layerId, SnapTimeToFrame(currentTimeSeconds_), resetGrid.points);
                                    }
                                    else
                                    {
                                        Session().SetLayerMeshWarp(layerId, resetGrid);
                                    }
                                }
                                ImGui::SameLine();
                                if (ImGui::Button("打变形关键帧 ◆"))
                                {
                                    const ImageLayer* lk = Session().FindLayer(layerId);
                                    if (lk != nullptr)
                                    {
                                        const std::size_t clipIdx = EnsureActiveClip();
                                        const MeshWarpGrid snapGrid =
                                            ResolveViewportLayerWarp(*lk, isAnimWarp, std::optional<std::size_t>{clipIdx});
                                        if (IsMeshWarpValid(snapGrid))
                                        {
                                            Session().SetLayerMeshWarpKeyframe(
                                                clipIdx, layerId, SnapTimeToFrame(currentTimeSeconds_), snapGrid.points);
                                        }
                                    }
                                }
                                ImGui::TextDisabled("点击「编辑变形网格」后可在视口拖动控制点与贝塞尔切线；动画模式下拖动自动打帧。");
                            }
                        }
                    }
                }

                layer = Session().FindLayer(layerId);
                if (layer == nullptr)
                {
                    break;
                }
                const bool isAnimLayer = (Session().Mode() == EditorMode::Animate);
                if (isAnimLayer)
                {
                    const auto activeClip = ActiveClipIndex();
                    const double kt = SnapTimeToFrame(currentTimeSeconds_);
                    const auto evalTf = EvaluateLayerTransformAtTime(
                        Session().Document(),
                        *layer,
                        activeClip,
                        currentTimeSeconds_,
                        loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp);

                    auto hasLayerKeyAt = [&](LayerChannelKind ch) -> bool {
                        if (!activeClip.has_value() || *activeClip >= Session().Document().animations.size())
                        {
                            return false;
                        }
                        for (const LayerAnimationTrack& tr : Session().Document().animations[*activeClip].layerTracks)
                        {
                            if (tr.layerId != layerId)
                            {
                                continue;
                            }
                            const AnimationChannel* chan = nullptr;
                            switch (ch)
                            {
                            case LayerChannelKind::PositionX: chan = &tr.position.x; break;
                            case LayerChannelKind::PositionY: chan = &tr.position.y; break;
                            case LayerChannelKind::Rotation: chan = &tr.rotationRadians; break;
                            case LayerChannelKind::ScaleX: chan = &tr.scale.x; break;
                            case LayerChannelKind::ScaleY: chan = &tr.scale.y; break;
                            }
                            if (chan != nullptr)
                            {
                                for (const AnimationKeyframe& k : *chan)
                                {
                                    if (std::fabs(k.timeSeconds - kt) <= 1e-4)
                                    {
                                        return true;
                                    }
                                }
                            }
                        }
                        return false;
                    };

                    auto drawKeyDiamondBtn = [&](const char* id, bool hasKey, const auto& onSet, const auto& onDel) {
                        if (hasKey)
                        {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.25f, 1.0f));
                        }
                        if (ImGui::SmallButton(id))
                        {
                            onSet();
                        }
                        if (hasKey)
                        {
                            ImGui::PopStyleColor();
                        }
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                        {
                            onDel();
                        }
                        if (ImGui::IsItemHovered())
                        {
                            ImGui::SetTooltip("左键打关键帧 / 右键删除当前帧关键帧");
                        }
                    };

                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.66f, 0.86f, 0.44f, 1.0f), "图层动画变换（可直接在视口拖拽或打关键帧）");

                    Vec2 editPos = evalTf.position;
                    float editRot = evalTf.rotationRadians;
                    Vec2 editScale = evalTf.scale;

                    const bool hasPosKey = hasLayerKeyAt(LayerChannelKind::PositionX) || hasLayerKeyAt(LayerChannelKind::PositionY);
                    drawKeyDiamondBtn("◆##lpos",
                                      hasPosKey,
                                      [&]() {
                                          Session().SetLayerTransformKeyframes(
                                              EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, true, false, false);
                                      },
                                      [&]() {
                                          if (activeClip.has_value())
                                          {
                                              Session().DeleteLayerKeyframe(*activeClip, layerId, LayerChannelKind::PositionX, kt);
                                              Session().DeleteLayerKeyframe(*activeClip, layerId, LayerChannelKind::PositionY, kt);
                                          }
                                      });
                    ImGui::SameLine();
                    float pos[2] = {editPos.x, editPos.y};
                    if (ImGui::DragFloat2("位置 (X, Y)", pos, 1.0f, -10000.0f, 10000.0f, "%.1f"))
                    {
                        editPos = {pos[0], pos[1]};
                        Session().SetLayerTransformKeyframes(
                            EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, true, false, false);
                    }

                    const bool hasScaleKey = hasLayerKeyAt(LayerChannelKind::ScaleX) || hasLayerKeyAt(LayerChannelKind::ScaleY);
                    drawKeyDiamondBtn("◆##lscale",
                                      hasScaleKey,
                                      [&]() {
                                          Session().SetLayerTransformKeyframes(
                                              EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, false, false, true);
                                      },
                                      [&]() {
                                          if (activeClip.has_value())
                                          {
                                              Session().DeleteLayerKeyframe(*activeClip, layerId, LayerChannelKind::ScaleX, kt);
                                              Session().DeleteLayerKeyframe(*activeClip, layerId, LayerChannelKind::ScaleY, kt);
                                          }
                                      });
                    ImGui::SameLine();
                    float scalePct[2] = {editScale.x * 100.0f, editScale.y * 100.0f};
                    const float prevSx = editScale.x;
                    const float prevSy = editScale.y;
                    if (ImGui::DragFloat2("缩放 (%)", scalePct, 0.5f, 1.0f, 2000.0f, "%.1f%%"))
                    {
                        float newSx = std::max(0.01f, scalePct[0] / 100.0f);
                        float newSy = std::max(0.01f, scalePct[1] / 100.0f);
                        if (lockLayerAspect_)
                        {
                            if (std::fabs(newSx - prevSx) > 1e-5f && prevSx > 1e-4f)
                            {
                                newSy = std::max(0.01f, prevSy * (newSx / prevSx));
                            }
                            else if (std::fabs(newSy - prevSy) > 1e-5f && prevSy > 1e-4f)
                            {
                                newSx = std::max(0.01f, prevSx * (newSy / prevSy));
                            }
                        }
                        editScale = {newSx, newSy};
                        Session().SetLayerTransformKeyframes(
                            EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, false, false, true);
                    }

                    const bool hasRotKey = hasLayerKeyAt(LayerChannelKind::Rotation);
                    drawKeyDiamondBtn("◆##lrot",
                                      hasRotKey,
                                      [&]() {
                                          Session().SetLayerTransformKeyframes(
                                              EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, false, true, false);
                                      },
                                      [&]() {
                                          if (activeClip.has_value())
                                          {
                                              Session().DeleteLayerKeyframe(*activeClip, layerId, LayerChannelKind::Rotation, kt);
                                          }
                                      });
                    ImGui::SameLine();
                    float layerRotDeg = editRot * kRadToDeg;
                    if (ImGui::DragFloat("旋转 (°)", &layerRotDeg, 0.5f, -3600.0f, 3600.0f, "%.1f°"))
                    {
                        editRot = layerRotDeg * kDegToRad;
                        Session().SetLayerTransformKeyframes(
                            EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, false, true, false);
                    }

                    ImGui::Checkbox("等比缩放锁定", &lockLayerAspect_);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("全打帧 ◆"))
                    {
                        Session().SetLayerTransformKeyframes(
                            EnsureActiveClip(), layerId, kt, editPos, editRot, editScale, true, true, true);
                    }
                    ImGui::Spacing();
                    ImGui::TextDisabled("如需编辑网格/权重，请切换到「绑定」模式。");
                    break;
                }

                float pos[2] = {draftLayerPos_.x, draftLayerPos_.y};
                if (ImGui::DragFloat2("位置 (X, Y)", pos, 1.0f, -10000.0f, 10000.0f, "%.1f"))
                {
                    draftLayerPos_ = Vec2{pos[0], pos[1]};
                }
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    Session().SetLayerPosition(layerId, draftLayerPos_);
                }

                float scalePct[2] = {draftLayerScale_.x * 100.0f, draftLayerScale_.y * 100.0f};
                const float prevSx = draftLayerScale_.x;
                const float prevSy = draftLayerScale_.y;
                if (ImGui::DragFloat2("缩放 (%)", scalePct, 0.5f, 1.0f, 2000.0f, "%.1f%%"))
                {
                    float newSx = std::max(0.01f, scalePct[0] / 100.0f);
                    float newSy = std::max(0.01f, scalePct[1] / 100.0f);
                    if (lockLayerAspect_)
                    {
                        if (std::fabs(newSx - prevSx) > 1e-5f && prevSx > 1e-4f)
                        {
                            newSy = std::max(0.01f, prevSy * (newSx / prevSx));
                        }
                        else if (std::fabs(newSy - prevSy) > 1e-5f && prevSy > 1e-4f)
                        {
                            newSx = std::max(0.01f, prevSx * (newSy / prevSy));
                        }
                    }
                    draftLayerScale_ = Vec2{newSx, newSy};
                }
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    Session().SetLayerScale(layerId, draftLayerScale_);
                }

                float layerRotDeg = draftLayerRotation_ * kRadToDeg;
                if (ImGui::DragFloat("旋转 (°)", &layerRotDeg, 0.5f, -3600.0f, 3600.0f, "%.1f°"))
                {
                    draftLayerRotation_ = layerRotDeg * kDegToRad;
                }
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    Session().SetLayerRotation(layerId, draftLayerRotation_);
                }

                ImGui::Checkbox("等比缩放锁定（拖拽四角时按 Shift 可自由缩放）", &lockLayerAspect_);
                if (ImGui::SmallButton("自适应画布"))
                {
                    if (Session().FitLayersToCanvas({layerId},
                                                    static_cast<float>(canvasWidth_),
                                                    static_cast<float>(canvasHeight_)) == CommandResult::Applied)
                    {
                        SyncDraftLayerFromSession();
                    }
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("重置 100%"))
                {
                    draftLayerScale_ = Vec2{1.0f, 1.0f};
                    Session().SetLayerScale(layerId, draftLayerScale_);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("全部图层适应画布"))
                {
                    std::vector<LayerId> allIds;
                    for (const ImageLayer& l : Session().Document().layers)
                    {
                        allIds.push_back(l.id);
                    }
                    if (Session().FitLayersToCanvas(allIds,
                                                    static_cast<float>(canvasWidth_),
                                                    static_cast<float>(canvasHeight_)) == CommandResult::Applied)
                    {
                        SyncDraftLayerFromSession();
                    }
                }

                float opacityPct = draftLayerOpacity_ * 100.0f;
                if (ImGui::SliderFloat("不透明度", &opacityPct, 0.0f, 100.0f, "%.0f%%"))
                {
                    draftLayerOpacity_ = opacityPct / 100.0f;
                }
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    Session().SetLayerOpacity(layerId, draftLayerOpacity_);
                }

                ImGui::Spacing();
                if (ImGui::Button("上移一层"))
                {
                    Session().MoveLayerOrder(layerId, +1);
                }
                ImGui::SameLine();
                if (ImGui::Button("下移一层"))
                {
                    Session().MoveLayerOrder(layerId, -1);
                }
                ImGui::Spacing();
                ImGui::Separator();
                // Spine 风格：直接在图层属性上开关「网格 (Mesh)」并一键进入「编辑网格」
                const auto existingMeshIdx = Session().FindMeshIndexForLayer(layerId);
                bool meshEnabled = existingMeshIdx.has_value();
                if (ImGui::Checkbox("网格 (Mesh)", &meshEnabled))
                {
                    if (meshEnabled)
                    {
                        if (Session().ResetMeshToQuadForLayer(layerId) == CommandResult::Applied)
                        {
                            showMeshes_ = true;
                            editingMeshVertices_ = true;
                            meshEditTool_ = MeshEditSubTool::Modify;
                        }
                    }
                    else if (existingMeshIdx.has_value())
                    {
                        editingMeshVertices_ = false;
                        Session().DeleteMesh(*existingMeshIdx);
                    }
                }
                if (existingMeshIdx.has_value())
                {
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.45f, 0.14f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.52f, 0.20f, 1.0f));
                    if (ImGui::Button("编辑网格"))
                    {
                        Session().SelectMesh(*existingMeshIdx);
                        showMeshes_ = true;
                        editingMeshVertices_ = true;
                        editingWeights_ = false;
                    }
                    ImGui::PopStyleColor(2);
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.78f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.65f, 0.88f, 1.0f));
                    if (ImGui::Button("编辑权重"))
                    {
                        EnterWeightEditMode(*existingMeshIdx);
                    }
                    ImGui::PopStyleColor(2);
                }

                ImGui::Spacing();
                DrawAutoBindButton(layerId);
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.20f, 0.20f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.26f, 1.0f));
                if (ImGui::Button("删除图层"))
                {
                    Session().RemoveImageLayer(layerId);
                }
                ImGui::PopStyleColor(2);
            }
            break;
        }

        case SelectionKind::Bone:
        {
            const Bone* bone = Session().FindBone(sel.boneId);
            if (bone != nullptr)
            {
                // 提前拷贝所需标量字段，避免提交命令导致指针悬空。
                const BoneId boneId = bone->id;
                const BoneId currentParentId = bone->parentId;
                const BoneTransformMode currentTransformMode = bone->transformMode;

                if (draftBoneId_ != boneId)
                {
                    SyncDraftBoneFromSession();
                }

                const bool isAnimBone = (Session().Mode() == EditorMode::Animate);
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4{0.20f, 0.21f, 0.22f, 1});
                ImGui::PushFont(nullptr, ImGui::GetFontSize() + 2.0f);
                const auto card = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddRectFilled(card,
                    {card.x + ImGui::GetContentRegionAvail().x, card.y + ImGui::GetFrameHeight()},
                    IM_COL32(50, 52, 54, 255), 4.0f);
                ImGui::Indent(9.0f);
                ImGui::AlignTextToFramePadding();
                ImGui::TextWrapped("%s", bone->name.empty() ? "未命名骨骼" : bone->name.c_str());
                ImGui::Unindent(9.0f);
                ImGui::PopFont();
                ImGui::PopStyleColor();

                // Spine 4.2 骨骼变换继承模式（TransformMode）
                const char* tfModes[] = {
                    "正常 (Normal)",
                    "仅位移 (OnlyTranslation)",
                    "不继承旋转/镜像 (NoRotationOrReflection)",
                    "不继承缩放 (NoScale)",
                    "不继承缩放/镜像 (NoScaleOrReflection)",
                };
                int tfModeIdx = static_cast<int>(currentTransformMode);
                if (ImGui::Combo("继承模式##bone_tf_mode", &tfModeIdx, tfModes, IM_ARRAYSIZE(tfModes)))
                {
                    Session().SetBoneTransformMode(boneId, static_cast<BoneTransformMode>(tfModeIdx));
                }

                auto commitBoneTransform = [&](bool keyT, bool keyR, bool keyS) {
                    if (isAnimBone)
                    {
                        if (autoKeyEnabled_)
                        {
                            KeyBoneTransformAtCurrentTime(boneId, draftBoneTransform_, keyT, keyR, keyS);
                        }
                        else
                        {
                            poseOverrideTimeSeconds_ = currentTimeSeconds_;
                            Session().SetBonePose(boneId, draftBoneTransform_);
                        }
                    }
                    else
                    {
                        Session().SetBoneTransform(boneId, draftBoneTransform_);
                    }
                };

                if (ImGui::CollapsingHeader("变换", ImGuiTreeNodeFlags_DefaultOpen) &&
                    ImGui::BeginTable("##bone-transform", 2, ImGuiTableFlags_SizingStretchProp))
                {
                    ImGui::TableSetupColumn("字段", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                    ImGui::TableSetupColumn("数值", ImGuiTableColumnFlags_WidthStretch);
                    const auto field = [](const char* label) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(label);
                        ImGui::TableNextColumn();
                        ImGui::SetNextItemWidth(-1.0f);
                    };
                    const auto axes = [](const char* group, Vec2& values, float speed, float min, float max) {
                        ImGui::PushID(group);
                        const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
                        const float width = std::max(1.0f, (ImGui::GetContentRegionAvail().x - gap) * 0.5f);
                        ImGui::SetNextItemWidth(width);
                        ImGui::DragFloat("##horizontal", &values.x, speed, min, max, "X %.2f");
                        const bool editedX = ImGui::IsItemDeactivatedAfterEdit();
                        ImGui::SameLine(0.0f, gap);
                        ImGui::SetNextItemWidth(width);
                        ImGui::DragFloat("##vertical", &values.y, speed, min, max, "Y %.2f");
                        const bool editedY = ImGui::IsItemDeactivatedAfterEdit();
                        ImGui::PopID();
                        return editedX || editedY;
                    };
                    field("位置");
                    if (axes("位置", draftBoneTransform_.translation, 1.0f, -10000.0f, 10000.0f))
                    {
                        commitBoneTransform(true, false, false);
                    }

                    float rotDeg = draftBoneTransform_.rotationRadians * kRadToDeg;
                    field("旋转");
                    if (ImGui::DragFloat("##rotation", &rotDeg, 0.5f, -3600.0f, 3600.0f, "%.1f°"))
                    {
                        draftBoneTransform_.rotationRadians = rotDeg * kDegToRad;
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit())
                    {
                        commitBoneTransform(false, true, false);
                    }

                    field("缩放");
                    if (axes("缩放", draftBoneTransform_.scale, 0.02f, -100.0f, 100.0f))
                    {
                        commitBoneTransform(false, false, true);
                    }

                    ImGui::EndTable();
                }

                if (ImGui::CollapsingHeader("IK"))
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ui::kAccentSurface);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::kAccentHover);
                    bool hasIk = false;
                    for (const auto& ik : Session().Document().ikConstraints)
                    {
                        if (std::ranges::find(ik.boneIds, boneId) != ik.boneIds.end())
                        {
                            hasIk = true;
                            if (ImGui::Selectable(ik.name.c_str()))
                            {
                                Session().SelectIkConstraint(ik.id);
                            }
                        }
                    }
                    if (isAnimBone && !hasIk)
                    {
                        ImGui::TextDisabled("此骨骼没有 IK 约束");
                    }
                    ImGui::BeginDisabled(isAnimBone);
                    const char* ikBtnLabel = (currentParentId != kNoBone) ? "创建 2 骨 IK 约束" : "创建单骨 IK 约束";
                    if (ImGui::Button(ikBtnLabel))
                    {
                        std::vector<BoneId> chain;
                        if (currentParentId != kNoBone)
                        {
                            chain.push_back(currentParentId);
                        }
                        chain.push_back(boneId);

                        Vec2 tipCanvas{0.0f, 0.0f};
                        const auto worlds = SolveBoneWorldTransforms(Session().Document().bones);
                        if (worlds.has_value())
                        {
                            const auto& bonesList = Session().Document().bones;
                            for (std::size_t i = 0; i < bonesList.size(); ++i)
                            {
                                if (bonesList[i].id == boneId)
                                {
                                    const glm::dvec3 tip =
                                        (*worlds)[i] *
                                        glm::dvec3(std::max(0.0, static_cast<double>(bonesList[i].length)), 0.0, 1.0);
                                    tipCanvas = Vec2{static_cast<float>(tip.x), static_cast<float>(tip.y)};
                                    break;
                                }
                            }
                        }

                        const std::string ikName = std::string(draftBoneName_[0] != '\0' ? draftBoneName_ : "arm") + "_IK";
                        if (Session().CreateIkConstraint(ikName, std::move(chain), tipCanvas, true) ==
                            CommandResult::Applied)
                        {
                            SwitchMode(EditorMode::Animate);
                            statusNotice_ = "已创建 IK 约束并切至 Animate 模式，可直接拖动视口洋红/黄色十字目标！";
                            statusIsError_ = false;
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::PopStyleColor(2);
                }

                if (ImGui::CollapsingHeader("飘动"))
                {
                    bool hasSway = false;
                    for (const auto& sway : Session().Document().swayConstraints)
                    {
                        if (std::ranges::find(sway.boneIds, boneId) != sway.boneIds.end())
                        {
                            hasSway = true;
                            if (ImGui::Selectable(sway.name.c_str()))
                            {
                                Session().SelectSwayConstraint(sway.id);
                            }
                        }
                    }
                    if (!hasSway)
                    {
                        ImGui::TextDisabled("此骨骼没有飘动约束");
                    }
                }

                if (ImGui::CollapsingHeader("物理"))
                {
                    if (const PhysicsConstraint* physics = Session().FindPhysicsConstraint(boneId))
                    {
                        const PhysicsConstraint physicsCopy = *physics;
                        DrawPhysicsInspector(physicsCopy);
                    }
                    else
                    {
                        ImGui::TextDisabled("此骨骼没有物理约束");
                    }
                }

                if (ImGui::CollapsingHeader("高级变换"))
                {
                    float shearDeg[2] = {
                        draftBoneTransform_.shearRadians.x * kRadToDeg,
                        draftBoneTransform_.shearRadians.y * kRadToDeg,
                    };
                    if (ImGui::DragFloat2("斜切", shearDeg, 0.5f, -89.0f, 89.0f, "%.1f°"))
                    {
                        draftBoneTransform_.shearRadians = Vec2{shearDeg[0] * kDegToRad, shearDeg[1] * kDegToRad};
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit())
                    {
                        commitBoneTransform(true, true, true);
                    }
                }

                if (!isAnimBone && ImGui::CollapsingHeader("骨骼结构"))
                {
                    ImGui::InputText("名称", draftBoneName_, sizeof(draftBoneName_));
                    if (ImGui::IsItemDeactivatedAfterEdit() && draftBoneName_[0] != '\0')
                    {
                        Session().RenameBone(boneId, std::string(draftBoneName_));
                    }

                    // 父级切换下拉框（仅在展开时才构建候选列表，避免每帧 O(B²) 遍历）
                    std::string currentParentLabel = "（无父级 / 根骨骼）";
                    if (currentParentId != kNoBone)
                    {
                        if (const Bone* parentBone = Session().FindBone(currentParentId))
                        {
                            currentParentLabel = parentBone->name.empty()
                                                     ? ("骨骼 #" + std::to_string(parentBone->id))
                                                     : parentBone->name;
                        }
                    }
                    BoneId pendingReparent = currentParentId;
                    bool reparentRequested = false;
                    if (ImGui::BeginCombo("父级骨骼", currentParentLabel.c_str()))
                    {
                        std::vector<std::pair<BoneId, std::string>> candidateParents;
                        candidateParents.emplace_back(kNoBone, "（无父级 / 根骨骼）");
                        for (const Bone& candidate : doc.bones)
                        {
                            if (candidate.id != boneId && !Session().IsBoneDescendant(candidate.id, boneId))
                            {
                                candidateParents.emplace_back(
                                    candidate.id,
                                    candidate.name.empty() ? ("骨骼 #" + std::to_string(candidate.id)) : candidate.name);
                            }
                        }
                        for (const auto& [pid, pname] : candidateParents)
                        {
                            const bool isCur = (pid == currentParentId);
                            if (ImGui::Selectable(pname.c_str(), isCur))
                            {
                                pendingReparent = pid;
                                reparentRequested = true;
                            }
                            if (isCur)
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (reparentRequested)
                    {
                        Session().ReparentBone(boneId, pendingReparent);
                        SyncDraftBoneFromSession();
                    }

                    if (ImGui::DragFloat("长度", &draftBoneLength_, 1.0f, 0.0f, 10000.0f, "%.1f"))
                    {
                        draftBoneLength_ = std::max(0.0f, draftBoneLength_);
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit())
                    {
                        Session().SetBoneLength(boneId, draftBoneLength_);
                    }
                }

                if (!isAnimBone && ImGui::CollapsingHeader("骨骼操作"))
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.20f, 0.20f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.26f, 1.0f));
                    if (ImGui::Button("删除骨骼 (Delete)"))
                    {
                        Session().DeleteBone(boneId);
                    }
                    ImGui::PopStyleColor(2);
                }
            }
            break;
        }

        case SelectionKind::Mesh:
            if (sel.index < doc.meshes.size())
            {
                const std::size_t meshIdx = sel.index;
                const Mesh& mesh = doc.meshes[meshIdx];
                const std::string meshName = mesh.name;
                const LayerId boundLayerId = mesh.layerId;
                const DeformationMode currentMode = mesh.deformationMode;
                const std::size_t vertCount = mesh.vertices.size();
                const std::size_t triCount = mesh.triangleIndices.size() / 3;
                const std::size_t pinCount = mesh.pins.size();

                std::string boundLayerName = "（未绑定图层）";
                if (boundLayerId != kNoLayer)
                {
                    if (const ImageLayer* l = Session().FindLayer(boundLayerId))
                    {
                        boundLayerName = l->name.empty() ? ("图层 #" + std::to_string(l->id)) : l->name;
                    }
                }

                ImGui::Text("网格：%s", meshName.empty() ? "(未命名)" : meshName.c_str());
                ImGui::Separator();
                ImGui::Text("绑定图层：%s", boundLayerName.c_str());
                ImGui::Text("顶点数：%zu  |  三角形：%zu  |  图钉：%zu", vertCount, triCount, pinCount);

                int modeIdx = static_cast<int>(currentMode);
                const char* modeItems[] = {"仅骨骼", "仅图钉", "骨骼 + 图钉叠加"};
                if (ImGui::Combo("变形模式", &modeIdx, modeItems, 3))
                {
                    Session().SetMeshDeformationMode(meshIdx, static_cast<DeformationMode>(modeIdx));
                }

                ImGui::Spacing();
                if (ImGui::Checkbox("编辑网格模式 (Edit Mesh)", &editingMeshVertices_))
                {
                    if (editingMeshVertices_)
                    {
                        editingWeights_ = false;
                        editingPins_ = false;
                        paintingPinBrush_ = false;
                        weightBindPickMode_ = false;
                        showMeshes_ = true;
                    }
                }
                if (Session().Mode() == EditorMode::Setup)
                {
                    bool pinModeHere = editingPins_ && editingPinMeshIndex_ == meshIdx;
                    if (pinModeHere)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.82f, 0.56f, 0.14f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.65f, 0.22f, 1.0f));
                    }
                    if (ImGui::Button(pinModeHere ? "退出图钉编辑 (Esc)" : "编辑图钉 (Pin)"))
                    {
                        if (pinModeHere)
                        {
                            editingPins_ = false;
                            paintingPinBrush_ = false;
                            draggingPin_ = false;
                        }
                        else
                        {
                            editingMeshVertices_ = false;
                            editingWeights_ = false;
                            weightBindPickMode_ = false;
                            editingPins_ = true;
                            editingPinMeshIndex_ = meshIdx;
                            showMeshes_ = true;
                        }
                    }
                    if (pinModeHere)
                    {
                        ImGui::PopStyleColor(2);
                    }
                }
                else if (pinCount > 0)
                {
                    if (ImGui::Button("重置所有图钉姿态"))
                    {
                        Session().ResetMeshPinTargets(meshIdx);
                    }
                }
                if (editingMeshVertices_)
                {
                    ImGui::TextDisabled("橙色=外轮廓边/点，青色=内部点");
                    ImGui::TextDisabled("可在视口顶部切换 修改/创建/删除/追踪/重置");
                }

                if (boundLayerId != kNoLayer)
                {
                    ImGui::Spacing();
                    if (ImGui::Button("描绘轮廓 (Trace)..."))
                    {
                        OpenMeshTraceDialog(boundLayerId);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("重置矩形 (Reset)"))
                    {
                        CloseMeshTraceDialog();
                        Session().ResetMeshToQuadForLayer(boundLayerId);
                    }
                    ImGui::SliderFloat("内部点间距 (px)", &meshGenParams_.interiorGridSpacingPx, 16.0f, 160.0f, "%.0f");
                    if (ImGui::Button("自动加内部点（保留外轮廓）"))
                    {
                        Session().GenerateInteriorMeshVertices(meshIdx, meshGenParams_.interiorGridSpacingPx);
                    }
                }

                // Spine 风格 Weights 面板区域（绑定骨骼列表 + 自动权重 + 权重笔刷）
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextColored(ImVec4(0.32f, 0.85f, 0.96f, 1.0f), "权重 (Weights)");

                if (editingWeights_)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.78f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.65f, 0.88f, 1.0f));
                }
                if (ImGui::Button(editingWeights_ ? "退出权重笔刷" : "编辑权重 (笔刷)"))
                {
                    if (editingWeights_)
                    {
                        editingWeights_ = false;
                        weightBindPickMode_ = false;
                        paintingWeightsDrag_ = false;
                    }
                    else
                    {
                        EnterWeightEditMode(meshIdx);
                    }
                }
                if (editingWeights_)
                {
                    ImGui::PopStyleColor(2);
                }

                const auto boundBones = GetBoundBonesForMesh(meshIdx);
                // 提前拷贝骨骼名称与未绑定骨骼列表，避免后续提交命令导致 doc 引用悬空。
                std::vector<std::pair<BoneId, std::string>> boundBoneRows;
                std::vector<std::pair<BoneId, std::string>> unboundBoneRows;
                std::unordered_set<BoneId> boundSet(boundBones.begin(), boundBones.end());
                for (const Bone& b : Session().Document().bones)
                {
                    const std::string bName = b.name.empty() ? ("骨骼 #" + std::to_string(b.id)) : b.name;
                    if (boundSet.find(b.id) != boundSet.end())
                    {
                        boundBoneRows.emplace_back(b.id, bName);
                    }
                    else
                    {
                        unboundBoneRows.emplace_back(b.id, bName);
                    }
                }

                ImGui::SameLine();
                DrawAutoBindButton(boundLayerId);

                ImGui::BeginDisabled(boundBones.empty());
                if (!boundBones.empty())
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.56f, 0.62f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.66f, 0.72f, 1.0f));
                }
                if (ImGui::Button("按已绑骨骼自动权重 (Auto)"))
                {
                    AutoWeightBoundBonesForMesh(meshIdx);
                }
                if (!boundBones.empty())
                {
                    ImGui::PopStyleColor(2);
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("平滑全部 (Smooth)"))
                {
                    Session().SmoothMeshWeights(meshIdx, 0.5f);
                }
                ImGui::SameLine();
                if (ImGui::Button("绑定全部骨骼") && !unboundBoneRows.empty())
                {
                    for (const auto& [bid, _] : unboundBoneRows)
                    {
                        BindBoneToMeshUi(meshIdx, bid);
                    }
                }

                if (!unboundBoneRows.empty())
                {
                    if (ImGui::BeginCombo("添加绑定骨骼", "选择要绑定的骨骼..."))
                    {
                        for (const auto& [bid, bName] : unboundBoneRows)
                        {
                            ImGui::PushID(static_cast<int>(bid));
                            if (ImGui::Selectable(bName.c_str(), false))
                            {
                                BindBoneToMeshUi(meshIdx, bid);
                            }
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                }

                ImGui::Text("已绑定骨骼（%zu）：", boundBoneRows.size());
                if (boundBoneRows.empty())
                {
                    ImGui::TextDisabled("按住 Shift 选中要绑定的骨骼。");
                }
                else
                {
                    BoneId pendingUnbindBone = kNoBone;
                    for (const auto& [bid, bName] : boundBoneRows)
                    {
                        ImGui::PushID(static_cast<int>(bid));
                        const ImVec4 c = BoneWeightColor(bid);
                        ImGui::ColorButton("##bc", c, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker,
                                           ImVec2(14.0f, 14.0f));
                        ImGui::SameLine(0.0f, 6.0f);
                        const bool isAct = (activeWeightBoneId_ == bid);
                        if (ImGui::Selectable(bName.c_str(), isAct, ImGuiSelectableFlags_AllowOverlap, ImVec2(150.0f, 0.0f)))
                        {
                            activeWeightBoneId_ = bid;
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("解绑"))
                        {
                            pendingUnbindBone = bid;
                        }
                        ImGui::PopID();
                    }
                    if (pendingUnbindBone != kNoBone)
                    {
                        auto& uiList = meshBoundBonesUi_[meshIdx];
                        uiList.erase(std::remove(uiList.begin(), uiList.end(), pendingUnbindBone), uiList.end());
                        if (activeWeightBoneId_ == pendingUnbindBone)
                        {
                            activeWeightBoneId_ = kNoBone;
                        }
                        Session().UnbindBoneFromMesh(meshIdx, pendingUnbindBone);
                    }
                }

                if (editingWeights_)
                {
                    ImGui::Spacing();
                    ImGui::Checkbox("显示权重点 (Pie 饼图)", &showWeightPies_);
                    ImGui::SameLine();
                    ImGui::Checkbox("显示彩色叠加 (Overlay)", &showWeightSurfaceOverlay_);
                    ImGui::SliderFloat("笔刷半径 (px)", &weightBrushRadius_, 8.0f, 400.0f, "%.0f");
                    ImGui::SliderFloat("笔刷强度", &weightBrushStrength_, 0.02f, 1.0f, "%.2f");
                    if (weightBrushMode_ == WeightBrushMode::Replace)
                    {
                        ImGui::SliderFloat("替换目标值", &weightReplaceValue_, 0.0f, 1.0f, "%.2f");
                    }
                    ImGui::Checkbox("笔刷柔和衰减", &weightBrushSoftFalloff_);
                    ImGui::TextDisabled("快捷键：[ / ] 调笔刷大小  |  右键骨骼快速切换绘制骨");
                }

                ImGui::Spacing();
                ImGui::SliderFloat("自动权重衰减指数", &autoWeightParams_.falloffPower, 1.0f, 4.0f, "%.1f");
                ImGui::SliderFloat("关节柔化半径 (px)", &autoWeightParams_.smoothRadius, 2.0f, 80.0f, "%.0f");

                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.20f, 0.20f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.26f, 1.0f));
                if (ImGui::Button("删除网格"))
                {
                    editingMeshVertices_ = false;
                    editingWeights_ = false;
                    editingPins_ = false;
                    paintingPinBrush_ = false;
                    weightBindPickMode_ = false;
                    meshBoundBonesUi_.erase(meshIdx);
                    Session().DeleteMesh(meshIdx);
                }
                ImGui::PopStyleColor(2);
            }
            break;

        case SelectionKind::Animation:
            if (sel.index < doc.animations.size())
            {
                const AnimationClip& clip = doc.animations[sel.index];
                ImGui::Text("动画：%s", clip.name.empty() ? "(未命名)" : clip.name.c_str());
                ImGui::Separator();
                ImGui::Text("时长：%.3f 秒", clip.durationSeconds);
                ImGui::Text("骨骼轨道数：%zu", clip.boneTracks.size());
            }
            break;

        case SelectionKind::IkConstraint:
        {
            const IkConstraint* ik = Session().FindIkConstraint(sel.ikId);
            if (ik != nullptr)
            {
                const std::uint32_t ikId = ik->id;
                const std::string ikName = ik->name;
                bool enabled = ik->enabled;
                bool bendPos = ik->bendPositive;
                float mixPct = ik->mix * 100.0f;
                Vec2 targetPos = ik->targetPosition;
                std::string chainLabel;
                for (std::size_t i = 0; i < ik->boneIds.size(); ++i)
                {
                    if (i > 0)
                    {
                        chainLabel += " -> ";
                    }
                    const Bone* b = Session().FindBone(ik->boneIds[i]);
                    chainLabel += (b != nullptr && !b->name.empty()) ? b->name : ("#" + std::to_string(ik->boneIds[i]));
                }

                ImGui::Text("IK 约束：%s", ikName.empty() ? "(未命名)" : ikName.c_str());
                ImGui::Separator();
                ImGui::TextWrapped("约束骨链：%s", chainLabel.c_str());
                ImGui::Spacing();

                if (ImGui::Checkbox("启用 IK", &enabled))
                {
                    Session().SetIkEnabled(ikId, enabled);
                }
                if (ImGui::Checkbox("正向弯曲 (Positive)", &bendPos))
                {
                    Session().SetIkBendDirection(ikId, bendPos);
                }
                if (ImGui::SliderFloat("混合度 (Mix)", &mixPct, 0.0f, 100.0f, "%.0f%%"))
                {
                    Session().SetIkMix(ikId, mixPct / 100.0f);
                }
                float tpos[2] = {targetPos.x, targetPos.y};
                if (ImGui::DragFloat2("目标位置 (X, Y)", tpos, 1.0f, -10000.0f, 10000.0f, "%.1f"))
                {
                    Session().SetIkTargetPosition(ikId, Vec2{tpos[0], tpos[1]});
                }

                ImGui::Spacing();
                ImGui::TextDisabled("提示：在视口直接拖动洋红/黄色十字目标即可实时弯曲骨链与蒙皮。");
                if (Session().Mode() == EditorMode::Setup)
                {
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.20f, 0.20f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.26f, 1.0f));
                    if (ImGui::Button("删除 IK 约束 (Delete)"))
                    {
                        Session().DeleteIkConstraint(ikId);
                    }
                    ImGui::PopStyleColor(2);
                }
            }
            break;
        }
        case SelectionKind::SwayConstraint:
            if (const auto* sway = Session().FindSwayConstraint(sel.swayId))
            {
                DrawSwayInspector(*sway);
            }
            break;

        case SelectionKind::Pin:
            if (const Pin* pin = Session().FindPin(sel.index, sel.pinId))
            {
                const Pin pinCopy = *pin;
                DrawPinInspector(sel.index, pinCopy);
            }
            break;

        case SelectionKind::Slot:
            if (const Slot* slot = FindSlot(Session().Document(), sel.slotId))
            {
                Slot slotCopy = *slot;
                const std::vector<Bone> bonesCopy = Session().Document().bones;
                const std::vector<ImageLayer> layersCopy = Session().Document().layers;
                const std::vector<Skin> skinsCopy = Session().Document().skins;
                const std::vector<std::string> availAtts =
                    ListSlotAttachmentNames(Session().Document(), slotCopy.id);

                ImGui::Text("插槽 (Slot #%u)", slotCopy.id);
                ImGui::Separator();

                bool changed = false;
                char nameBuf[128] = {};
                std::strncpy(nameBuf, slotCopy.name.c_str(), sizeof(nameBuf) - 1);
                if (ImGui::InputText("名称##slot_name", nameBuf, sizeof(nameBuf), ImGuiInputTextFlags_EnterReturnsTrue))
                {
                    slotCopy.name = nameBuf;
                    changed = true;
                }
                changed |= ImGui::Checkbox("可见##slot_vis", &slotCopy.visible);

                // 绑定骨骼
                std::string currentBoneLabel = "无（画布空间）";
                for (const Bone& b : bonesCopy)
                {
                    if (b.id == slotCopy.boneId)
                    {
                        currentBoneLabel = b.name;
                        break;
                    }
                }
                if (ImGui::BeginCombo("绑定骨骼##slot_bone", currentBoneLabel.c_str()))
                {
                    if (ImGui::Selectable("无（画布空间）", slotCopy.boneId == kNoBone))
                    {
                        slotCopy.boneId = kNoBone;
                        changed = true;
                    }
                    for (const Bone& b : bonesCopy)
                    {
                        if (ImGui::Selectable(b.name.c_str(), slotCopy.boneId == b.id))
                        {
                            slotCopy.boneId = b.id;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }

                // 混合模式
                const char* blendLabels[] = {"正常 (Normal)", "叠加 (Additive)", "正片叠底 (Multiply)", "滤色 (Screen)"};
                int blendIdx = static_cast<int>(slotCopy.blendMode);
                if (ImGui::Combo("混合模式##slot_blend", &blendIdx, blendLabels, IM_ARRAYSIZE(blendLabels)))
                {
                    slotCopy.blendMode = static_cast<BlendMode>(blendIdx);
                    changed = true;
                }

                // 亮色着色（RGBA）
                float lightCol[4] = {slotCopy.color.r, slotCopy.color.g, slotCopy.color.b, slotCopy.color.a};
                if (ImGui::ColorEdit4("着色 (Tint)##slot_col", lightCol))
                {
                    slotCopy.color = {lightCol[0], lightCol[1], lightCol[2], lightCol[3]};
                    changed = true;
                }

                // 双色着色（Tint-Black）
                changed |= ImGui::Checkbox("启用双色着色 (Tint-Black)##slot_has_dark", &slotCopy.hasDarkColor);
                if (slotCopy.hasDarkColor)
                {
                    float darkCol[3] = {slotCopy.darkColor.r, slotCopy.darkColor.g, slotCopy.darkColor.b};
                    if (ImGui::ColorEdit3("暗色 (Dark)##slot_dark", darkCol))
                    {
                        slotCopy.darkColor = {darkCol[0], darkCol[1], darkCol[2]};
                        changed = true;
                    }
                }

                // 当前激活附件
                const char* curAttLabel = slotCopy.attachmentName.empty() ? "<空 / 隐藏>" : slotCopy.attachmentName.c_str();
                if (ImGui::BeginCombo("激活附件##slot_att", curAttLabel))
                {
                    if (ImGui::Selectable("<空 / 隐藏>", slotCopy.attachmentName.empty()))
                    {
                        slotCopy.attachmentName.clear();
                        changed = true;
                    }
                    for (const std::string& attName : availAtts)
                    {
                        if (ImGui::Selectable(attName.c_str(), slotCopy.attachmentName == attName))
                        {
                            slotCopy.attachmentName = attName;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }

                if (changed)
                {
                    Session().UpdateSlot(slotCopy);
                }

                // Animate 模式打帧按钮
                if (Session().Mode() == EditorMode::Animate && ActiveClipIndex().has_value())
                {
                    ImGui::Separator();
                    ImGui::TextUnformatted("插槽动画关键帧");
                    if (ImGui::Button("打附件关键帧"))
                    {
                        Session().SetSlotAttachmentKeyframe(
                            *ActiveClipIndex(), slotCopy.id, currentTimeSeconds_, slotCopy.attachmentName);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("打颜色关键帧"))
                    {
                        Session().SetSlotColorKeyframe(
                            *ActiveClipIndex(),
                            slotCopy.id,
                            currentTimeSeconds_,
                            slotCopy.color,
                            slotCopy.hasDarkColor ? std::optional<ColorRgb>(slotCopy.darkColor) : std::nullopt);
                    }
                }

                // 快速为当前插槽添加图层附件（换装/多附件工作流）
                if (!layersCopy.empty())
                {
                    ImGui::Separator();
                    ImGui::TextUnformatted("添加附件到皮肤");
                    static int targetSkinIdx = 0;
                    static int targetLayerIdx = 0;
                    static char attKeyBuf[64] = "variant";
                    if (targetSkinIdx >= static_cast<int>(skinsCopy.size()))
                    {
                        targetSkinIdx = 0;
                    }
                    if (targetLayerIdx >= static_cast<int>(layersCopy.size()))
                    {
                        targetLayerIdx = 0;
                    }
                    const std::string targetSkinName =
                        skinsCopy.empty() ? std::string("default") : skinsCopy[targetSkinIdx].name;
                    if (ImGui::BeginCombo("目标皮肤##add_att_skin", targetSkinName.c_str()))
                    {
                        for (int si = 0; si < static_cast<int>(skinsCopy.size()); ++si)
                        {
                            if (ImGui::Selectable(skinsCopy[si].name.c_str(), si == targetSkinIdx))
                            {
                                targetSkinIdx = si;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (ImGui::BeginCombo("来源图层##add_att_layer", layersCopy[targetLayerIdx].name.c_str()))
                    {
                        for (int li = 0; li < static_cast<int>(layersCopy.size()); ++li)
                        {
                            if (ImGui::Selectable(layersCopy[li].name.c_str(), li == targetLayerIdx))
                            {
                                targetLayerIdx = li;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::InputText("附件槽位名##add_att_key", attKeyBuf, sizeof(attKeyBuf));
                    if (ImGui::Button("绑定附件到插槽") && attKeyBuf[0] != '\0')
                    {
                        glm::dmat3 boneWorldInv(1.0);
                        if (slotCopy.boneId != kNoBone && !bonesCopy.empty())
                        {
                            if (const auto worlds = SolveBoneWorldTransforms(bonesCopy))
                            {
                                for (std::size_t bi = 0; bi < bonesCopy.size(); ++bi)
                                {
                                    if (bonesCopy[bi].id == slotCopy.boneId && bi < worlds->size())
                                    {
                                        if (std::fabs(glm::determinant((*worlds)[bi])) > 1e-8)
                                        {
                                            boneWorldInv = glm::inverse((*worlds)[bi]);
                                        }
                                        break;
                                    }
                                }
                            }
                        }
                        Attachment att = BuildAttachmentFromLayer(
                            Session().Document(), layersCopy[targetLayerIdx], boneWorldInv);
                        Session().SetSkinAttachment(targetSkinName, slotCopy.id, attKeyBuf, std::move(att));
                    }
                }

                ImGui::Separator();
                if (ImGui::Button("删除插槽"))
                {
                    Session().DeleteSlot(slotCopy.id);
                }
            }
            break;
        }
    }
    ImGui::End();
}

void EditorWindow::DrawSwayInspector(const SwayConstraint& constraint)
{
    if (!draftSway_ || draftSway_->id != constraint.id ||
        draftSwayGeneration_ != Session().DocumentGeneration())
    {
        draftSway_ = constraint;
        draftSwayGeneration_ = Session().DocumentGeneration();
    }
    auto& sway = *draftSway_;
    ImGui::TextUnformatted(sway.name.c_str());
    std::string chain;
    for (const BoneId id : sway.boneIds)
    {
        if (!chain.empty())
        {
            chain += " → ";
        }
        const Bone* bone = Session().FindBone(id);
        chain += (bone != nullptr && !bone->name.empty()) ? bone->name : ("#" + std::to_string(id));
    }
    ImGui::TextWrapped("%s", chain.c_str());
    ImGui::Separator();
    if (Session().Mode() == EditorMode::Setup && ImGui::Button("切换到 Animate 预览"))
    {
        SwitchMode(EditorMode::Animate);
    }

    bool commit = false;
    if (ImGui::BeginCombo("预设", "应用预设…"))
    {
        for (const auto& preset : kSwayPresets)
        {
            if (ImGui::Selectable(preset.name))
            {
                ApplySwayPreset(sway, preset);
                commit = true;
            }
        }
        ImGui::EndCombo();
    }
    commit |= ImGui::Checkbox("启用飘动", &sway.enabled);
    const char* motionNames[] = {"骨节轨迹", "骨骼摆角"};
    int motion = sway.motion == SwayMotion::JointOrbit ? 0 : 1;
    if (ImGui::Combo("运动方式", &motion, motionNames, IM_ARRAYSIZE(motionNames)))
    {
        sway.motion = motion == 0 ? SwayMotion::JointOrbit : SwayMotion::Angular;
        commit = true;
    }
    const bool orbit = sway.motion == SwayMotion::JointOrbit;
    const auto slider = [&](const char* label, float& field, float min, float max, const char* format,
                            float displayScale = 1.0f) {
        float displayed = field * displayScale;
        if (ImGui::SliderFloat(label, &displayed, min, max, format, ImGuiSliderFlags_AlwaysClamp))
        {
            field = displayed / displayScale;
        }
        commit |= ImGui::IsItemDeactivatedAfterEdit();
    };
    slider("频率", sway.frequencyHz, 0.0f, 12.0f, "%.2f Hz");
    if (orbit)
    {
        slider("末端摆幅", sway.distanceRatio, 0.0f, 50.0f, "%.1f%%", 100.0f);
        ImGui::SetItemTooltip("以骨链长度的百分比控制末端横向移动距离。");
        slider("轨迹圆度", sway.roundness, 0.0f, 100.0f, "%.0f%%", 100.0f);
        ImGui::SetItemTooltip("从往返直线到椭圆轨迹，改变末端回程的路径。");
    }
    else
    {
        slider("弯曲强度", sway.amplitudeRadians, 0.0f, 180.0f, "%.1f°", kRadToDeg);
        ImGui::SetItemTooltip("控制各关节的弯曲量，弯曲会沿骨链累积。");
    }
    ImGui::BeginDisabled(orbit && sway.fixRoot);
    slider("根部幅度", sway.rootAmplitudeRatio, 0.0f, 100.0f, "%.0f%%", 100.0f);
    ImGui::EndDisabled();
    slider("幅度曲线", sway.falloffExponent, 0.1f, 4.0f, "%.2f");
    slider("每节延迟", sway.delaySecondsPerBone, 0.0f, 0.6f, "%.3f 秒");
    ImGui::SetItemTooltip("每往后经过一节骨骼，波峰就晚这么多秒到达。");
    slider("链首尾相位差", sway.phaseLagRadians, -360.0f, 360.0f, "%.1f°", kRadToDeg);
    ImGui::SetItemTooltip("在每节延迟之外，为整条链增加一段相位差。");
    slider("起始相位", sway.startPhaseRadians, -180.0f, 180.0f, "%.1f°", kRadToDeg);
    ImGui::SetItemTooltip("改变整条链从波形的哪个位置开始。暂停在同一帧即可对照。");
    slider("噪声强度", sway.noiseStrength, 0.0f, 100.0f, "%.0f%%", 100.0f);
    ImGui::InputScalar("噪声种子", ImGuiDataType_U32, &sway.noiseSeed);
    commit |= ImGui::IsItemDeactivatedAfterEdit();
    slider(orbit ? "轨迹方向" : "局部风向", sway.windAngleRadians, -180.0f, 180.0f, "%.1f°", kRadToDeg);
    slider("混合度", sway.mix, 0.0f, 100.0f, "%.0f%%", 100.0f);
    commit |= ImGui::Checkbox("固定根部", &sway.fixRoot);
    ImGui::SameLine();
    commit |= ImGui::Checkbox("固定末端", &sway.fixTip);
    commit |= ImGui::Checkbox("对齐动画循环", &sway.alignToClipLoop);

    if (Session().Mode() == EditorMode::Setup && sway.boneIds.size() > 1 &&
        ImGui::Button("反转飘动方向"))
    {
        std::ranges::reverse(sway.boneIds);
        commit = true;
    }
    if (commit)
    {
        if (Session().SetSwayConstraint(sway) == CommandResult::Rejected)
        {
            draftSway_.reset();
            statusNotice_ = "无法更新飘动约束，请检查骨骼链。";
            statusIsError_ = true;
            return;
        }
    }

    ImGui::Spacing();
    const auto lockedPoints = static_cast<std::size_t>(sway.fixRoot) + static_cast<std::size_t>(sway.fixTip);
    const bool anyMovingBone = sway.boneIds.size() + static_cast<std::size_t>(orbit) > lockedPoints;
    if (sway.boneIds.size() + static_cast<std::size_t>(orbit) < 2u + lockedPoints)
    {
        ImGui::TextWrapped("至少两节可动骨骼才能看到波浪沿链传播。");
    }
    ImGui::BeginDisabled(!sway.enabled || !anyMovingBone || sway.mix <= 0.0f);
    const bool bake = ImGui::Button("烘焙为关键帧");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::SetTooltip("在所有动画段按当前帧率记录该约束。可用 Ctrl+Z 恢复参数控制。");
    }
    if (bake)
    {
        const double duration = lockHostTiming_ && hostDurationSeconds_ > 0.0 ? hostDurationSeconds_ : 2.0;
        const bool baked = Session().BakeSwayConstraint(sway.id, timelineFps_, duration) == CommandResult::Applied;
        statusNotice_ = baked ? "已烘焙飘动并关闭实时约束，可按 Ctrl+Z 撤销。"
                              : "无法烘焙，请检查骨骼链和动画时长。";
        statusIsError_ = !baked;
    }
    if (Session().Mode() == EditorMode::Setup && ImGui::Button("删除飘动约束"))
    {
        Session().DeleteSwayConstraint(sway.id);
        draftSway_.reset();
    }
}

void EditorWindow::DrawPhysicsInspector(const PhysicsConstraint& constraint)
{
    if (!draftPhysics_ || draftPhysics_->boneId != constraint.boneId ||
        draftPhysicsGeneration_ != Session().DocumentGeneration())
    {
        draftPhysics_ = constraint;
        draftPhysicsGeneration_ = Session().DocumentGeneration();
    }
    auto& physics = *draftPhysics_;
    const RigDocument& doc = Session().Document();
    const PhysicsGlobalSettings& globals =
        (draftPhysicsGlobals_ && draftPhysicsGlobalsGeneration_ == Session().DocumentGeneration())
            ? *draftPhysicsGlobals_
            : doc.physicsGlobals;
    const bool isAnimate = (Session().Mode() == EditorMode::Animate);
    const auto activeClip = isAnimate ? ActiveClipIndex() : std::nullopt;
    const PhysicsAnimationTrack* boneTrack = nullptr;
    if (activeClip.has_value())
    {
        const auto& tracks = doc.animations[*activeClip].physicsTracks;
        const auto it = std::ranges::find(tracks, physics.boneId, &PhysicsAnimationTrack::boneId);
        if (it != tracks.end())
        {
            boneTrack = &*it;
        }
    }
    bool commit = false;

    if (ImGui::BeginCombo("预设##physics", "应用预设…"))
    {
        for (const auto& preset : PhysicsPresets())
        {
            if (ImGui::Selectable(preset.name))
            {
                physics = BuildPhysicsConstraintFromPreset(physics.boneId, preset, 0.5f);
                commit = true;
            }
        }
        ImGui::EndCombo();
    }

    commit |= ImGui::Checkbox("启用物理", &physics.enabled);

    ImGui::TextUnformatted("作用通道");
    commit |= ImGui::Checkbox("位移 X", &physics.translateX);
    ImGui::SameLine();
    commit |= ImGui::Checkbox("位移 Y", &physics.translateY);
    ImGui::SameLine();
    commit |= ImGui::Checkbox("旋转##phys-rot", &physics.rotate);
    commit |= ImGui::Checkbox("缩放 X", &physics.scaleX);
    ImGui::SameLine();
    commit |= ImGui::Checkbox("斜切 X", &physics.shearX);

    constexpr double kKeyEps = 1e-4;
    const auto hasParamKeyAt = [&](const AnimationChannel* ch) -> bool {
        if (!ch)
        {
            return false;
        }
        return std::ranges::any_of(*ch, [&](const AnimationKeyframe& k) {
            return std::abs(k.timeSeconds - currentTimeSeconds_) <= kKeyEps;
        });
    };

    std::optional<std::pair<PhysicsParamChannel, float>> pendingKeySet;
    std::optional<PhysicsParamChannel> pendingKeyDel;

    const auto animSlider = [&](const char* label,
                                const char* idSuffix,
                                float& field,
                                bool& useGlobal,
                                float globalVal,
                                PhysicsParamChannel channel,
                                const AnimationChannel* chPtr,
                                float min,
                                float max,
                                const char* format,
                                const char* tooltip,
                                float displayScale = 1.0f) {
        ImGui::PushID(idSuffix);
        if (ImGui::Checkbox("全局", &useGlobal))
        {
            commit = true;
        }
        ImGui::SetItemTooltip("勾选后继承「全局物理设置」的值（可共用风力/重力等）。");
        ImGui::SameLine();
        if (activeClip.has_value())
        {
            ImGui::BeginDisabled(useGlobal);
            const bool keyed = !useGlobal && hasParamKeyAt(chPtr);
            if (keyed)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.12f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.10f, 0.10f, 0.10f, 1.0f));
            }
            if (ImGui::SmallButton("◆"))
            {
                pendingKeySet = {channel, field};
            }
            if (keyed)
            {
                ImGui::PopStyleColor(2);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !useGlobal)
            {
                pendingKeyDel = channel;
            }
            ImGui::SetItemTooltip("左键：在当前帧打物理参数关键帧\n右键：删除当前帧物理参数关键帧");
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(useGlobal);
        float displayed = (useGlobal ? globalVal : field) * displayScale;
        if (ImGui::SliderFloat(label, &displayed, min, max, format, ImGuiSliderFlags_AlwaysClamp) && !useGlobal)
        {
            field = displayed / displayScale;
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && !useGlobal)
        {
            commit = true;
            if (autoKeyEnabled_ && activeClip.has_value())
            {
                pendingKeySet = {channel, field};
            }
        }
        ImGui::EndDisabled();
        if (tooltip != nullptr)
        {
            ImGui::SetItemTooltip("%s", tooltip);
        }
        ImGui::PopID();
    };

    animSlider("惯性", "inertia", physics.inertia, physics.useGlobalInertia, globals.inertia,
               PhysicsParamChannel::Inertia, boneTrack ? &boneTrack->inertia : nullptr,
               0.0f, 100.0f, "%.0f%%", "移动时抵抗跟随的比例。越高滞后拖尾越明显。", 100.0f);
    animSlider("强度", "strength", physics.strength, physics.useGlobalStrength, globals.strength,
               PhysicsParamChannel::Strength, boneTrack ? &boneTrack->strength : nullptr,
               0.0f, 600.0f, "%.1f", "弹簧把骨骼拉回基准姿态的力度。");
    animSlider("阻尼", "damping", physics.damping, physics.useGlobalDamping, globals.damping,
               PhysicsParamChannel::Damping, boneTrack ? &boneTrack->damping : nullptr,
               0.0f, 30.0f, "%.2f", "衰减回弹振荡的速度。");
    animSlider("质量", "mass", physics.mass, physics.useGlobalMass, globals.mass,
               PhysicsParamChannel::Mass, boneTrack ? &boneTrack->mass : nullptr,
               0.1f, 10.0f, "%.2f", "质量越大越沉，启动与回弹更慢。");
    animSlider("风力", "wind", physics.wind, physics.useGlobalWind, globals.wind,
               PhysicsParamChannel::Wind, boneTrack ? &boneTrack->wind : nullptr,
               -2000.0f, 2000.0f, "%.0f", "持续施加在世界 X 方向的力。");
    animSlider("重力", "gravity", physics.gravity, physics.useGlobalGravity, globals.gravity,
               PhysicsParamChannel::Gravity, boneTrack ? &boneTrack->gravity : nullptr,
               -2000.0f, 2000.0f, "%.0f", "持续施加在世界 Y 方向的力（正值向下）。");

    const auto plainSlider = [&](const char* label, float& field, float min, float max, const char* format,
                                 const char* tooltip, float displayScale = 1.0f) {
        float displayed = field * displayScale;
        if (ImGui::SliderFloat(label, &displayed, min, max, format, ImGuiSliderFlags_AlwaysClamp))
        {
            field = displayed / displayScale;
        }
        commit |= ImGui::IsItemDeactivatedAfterEdit();
        if (tooltip != nullptr)
        {
            ImGui::SetItemTooltip("%s", tooltip);
        }
    };
    plainSlider("速度限制", physics.speedLimit, 0.0f, 10000.0f, "%.0f px/s",
                "限制驱动运动的最大速度，防止瞬移炸飞。");
    plainSlider("角度限制", physics.angleLimitRadians, 0.0f, 180.0f, "%.1f°",
                "物理摆动允许的最大偏转角度。", kRadToDeg);

    animSlider("混合度", "mix", physics.mix, physics.useGlobalMix, globals.mix,
               PhysicsParamChannel::Mix, boneTrack ? &boneTrack->mix : nullptr,
               0.0f, 100.0f, "%.0f%%", nullptr, 100.0f);

    if (commit)
    {
        if (Session().SetPhysicsConstraint(physics) == CommandResult::Rejected)
        {
            draftPhysics_.reset();
            statusNotice_ = "无法更新物理约束，请检查参数范围。";
            statusIsError_ = true;
            return;
        }
    }
    if (pendingKeySet.has_value() && activeClip.has_value())
    {
        Session().SetPhysicsParamKeyframe(*activeClip, physics.boneId, pendingKeySet->first,
                                          currentTimeSeconds_, pendingKeySet->second);
    }
    else if (pendingKeyDel.has_value() && activeClip.has_value())
    {
        Session().DeletePhysicsParamKeyframe(*activeClip, physics.boneId, pendingKeyDel.value(),
                                             currentTimeSeconds_);
    }

    if (activeClip.has_value())
    {
        const bool hasResetHere = boneTrack != nullptr &&
            std::ranges::any_of(boneTrack->resetTimesSeconds, [&](double t) {
                return std::abs(t - currentTimeSeconds_) <= kKeyEps;
            });
        if (hasResetHere)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.55f, 0.15f, 1.0f));
        }
        if (ImGui::Button("重置物理 (Reset) ◆"))
        {
            Session().TogglePhysicsResetKeyframe(*activeClip, physics.boneId, currentTimeSeconds_);
        }
        if (hasResetHere)
        {
            ImGui::PopStyleColor();
        }
        ImGui::SetItemTooltip("在当前帧标记/取消物理重置：清空速度与偏移（用于切镜头或瞬移）。");
        if (boneTrack != nullptr && !boneTrack->resetTimesSeconds.empty())
        {
            std::string timesStr = "重置时刻：";
            for (std::size_t i = 0; i < boneTrack->resetTimesSeconds.size(); ++i)
            {
                if (i > 0)
                {
                    timesStr += ", ";
                }
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.2fs", boneTrack->resetTimesSeconds[i]);
                timesStr += buf;
            }
            ImGui::TextDisabled("%s", timesStr.c_str());
        }
    }

    if (Session().Mode() == EditorMode::Setup)
    {
        if (ImGui::Button("切换到 Animate 预览##physics"))
        {
            SwitchMode(EditorMode::Animate);
        }
        ImGui::SameLine();
        if (ImGui::Button("移除物理约束"))
        {
            Session().RemovePhysicsConstraint(physics.boneId);
            draftPhysics_.reset();
            return;
        }
    }

    ImGui::Spacing();
    if (ImGui::TreeNode("全局物理设置"))
    {
        DrawGlobalPhysicsInspector();
        ImGui::TreePop();
    }
}

void EditorWindow::DrawGlobalPhysicsInspector()
{
    if (!draftPhysicsGlobals_ || draftPhysicsGlobalsGeneration_ != Session().DocumentGeneration())
    {
        draftPhysicsGlobals_ = Session().Document().physicsGlobals;
        draftPhysicsGlobalsGeneration_ = Session().DocumentGeneration();
    }
    auto& globals = *draftPhysicsGlobals_;
    const RigDocument& doc = Session().Document();
    const bool isAnimate = (Session().Mode() == EditorMode::Animate);
    const auto activeClip = isAnimate ? ActiveClipIndex() : std::nullopt;
    const PhysicsAnimationTrack* globalTrack = nullptr;
    if (activeClip.has_value())
    {
        const auto& tracks = doc.animations[*activeClip].physicsTracks;
        const auto it = std::ranges::find(tracks, kNoBone, &PhysicsAnimationTrack::boneId);
        if (it != tracks.end())
        {
            globalTrack = &*it;
        }
    }

    constexpr double kKeyEps = 1e-4;
    const auto hasKeyAt = [&](const AnimationChannel* ch) -> bool {
        return ch != nullptr && std::ranges::any_of(*ch, [&](const AnimationKeyframe& k) {
            return std::abs(k.timeSeconds - currentTimeSeconds_) <= kKeyEps;
        });
    };

    bool commit = false;
    std::optional<std::pair<PhysicsParamChannel, float>> pendingKeySet;
    std::optional<PhysicsParamChannel> pendingKeyDel;

    const auto globalSlider = [&](const char* label,
                                  const char* idSuffix,
                                  float& field,
                                  PhysicsParamChannel channel,
                                  const AnimationChannel* chPtr,
                                  float min,
                                  float max,
                                  const char* format,
                                  float displayScale = 1.0f) {
        ImGui::PushID(idSuffix);
        if (activeClip.has_value())
        {
            const bool keyed = hasKeyAt(chPtr);
            if (keyed)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.12f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.10f, 0.10f, 0.10f, 1.0f));
            }
            if (ImGui::SmallButton("◆"))
            {
                pendingKeySet = {channel, field};
            }
            if (keyed)
            {
                ImGui::PopStyleColor(2);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            {
                pendingKeyDel = channel;
            }
            ImGui::SetItemTooltip("左键：在当前帧打全局参数关键帧\n右键：删除当前帧关键帧");
            ImGui::SameLine();
        }
        float displayed = field * displayScale;
        if (ImGui::SliderFloat(label, &displayed, min, max, format, ImGuiSliderFlags_AlwaysClamp))
        {
            field = displayed / displayScale;
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            commit = true;
            if (autoKeyEnabled_ && activeClip.has_value())
            {
                pendingKeySet = {channel, field};
            }
        }
        ImGui::PopID();
    };

    globalSlider("惯性##glob", "g_inertia", globals.inertia, PhysicsParamChannel::Inertia,
                 globalTrack ? &globalTrack->inertia : nullptr, 0.0f, 100.0f, "%.0f%%", 100.0f);
    globalSlider("强度##glob", "g_strength", globals.strength, PhysicsParamChannel::Strength,
                 globalTrack ? &globalTrack->strength : nullptr, 0.0f, 600.0f, "%.1f");
    globalSlider("阻尼##glob", "g_damping", globals.damping, PhysicsParamChannel::Damping,
                 globalTrack ? &globalTrack->damping : nullptr, 0.0f, 30.0f, "%.2f");
    globalSlider("质量##glob", "g_mass", globals.mass, PhysicsParamChannel::Mass,
                 globalTrack ? &globalTrack->mass : nullptr, 0.1f, 10.0f, "%.2f");
    globalSlider("风力##glob", "g_wind", globals.wind, PhysicsParamChannel::Wind,
                 globalTrack ? &globalTrack->wind : nullptr, -2000.0f, 2000.0f, "%.0f");
    globalSlider("重力##glob", "g_gravity", globals.gravity, PhysicsParamChannel::Gravity,
                 globalTrack ? &globalTrack->gravity : nullptr, -2000.0f, 2000.0f, "%.0f");
    globalSlider("混合度##glob", "g_mix", globals.mix, PhysicsParamChannel::Mix,
                 globalTrack ? &globalTrack->mix : nullptr, 0.0f, 100.0f, "%.0f%%", 100.0f);

    if (commit)
    {
        if (Session().SetPhysicsGlobalSettings(globals) == CommandResult::Rejected)
        {
            draftPhysicsGlobals_.reset();
            statusNotice_ = "无法更新全局物理参数，请检查参数范围。";
            statusIsError_ = true;
            return;
        }
    }
    if (pendingKeySet.has_value() && activeClip.has_value())
    {
        Session().SetPhysicsParamKeyframe(*activeClip, kNoBone, pendingKeySet->first,
                                          currentTimeSeconds_, pendingKeySet->second);
    }
    else if (pendingKeyDel.has_value() && activeClip.has_value())
    {
        Session().DeletePhysicsParamKeyframe(*activeClip, kNoBone, pendingKeyDel.value(),
                                             currentTimeSeconds_);
    }

    if (activeClip.has_value())
    {
        const bool hasResetHere = globalTrack != nullptr &&
            std::ranges::any_of(globalTrack->resetTimesSeconds, [&](double t) {
                return std::abs(t - currentTimeSeconds_) <= kKeyEps;
            });
        if (hasResetHere)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.55f, 0.15f, 1.0f));
        }
        if (ImGui::Button("全局重置 (Reset) ◆"))
        {
            Session().TogglePhysicsResetKeyframe(*activeClip, kNoBone, currentTimeSeconds_);
        }
        if (hasResetHere)
        {
            ImGui::PopStyleColor();
        }
        ImGui::SetItemTooltip("在当前帧重置所有物理约束的速度与偏移。");
    }
}

void EditorWindow::DrawPinInspector(std::size_t meshIndex, const Pin& pin)
{
    if (!draftPin_ || draftPinMeshIndex_ != meshIndex || draftPin_->id != pin.id ||
        draftPinGeneration_ != Session().DocumentGeneration())
    {
        draftPin_ = pin;
        draftPinMeshIndex_ = meshIndex;
        draftPinGeneration_ = Session().DocumentGeneration();
    }
    Pin& p = *draftPin_;
    const bool isSetup = (Session().Mode() == EditorMode::Setup);
    const auto activeClip = !isSetup ? ActiveClipIndex() : std::nullopt;
    if (activeClip.has_value() && !ImGui::IsAnyItemActive())
    {
        const auto evaluated = EvaluateMeshPinsAtTime(
            Session().Document(), meshIndex, activeClip, currentTimeSeconds_,
            loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp, false, false);
        const auto it = std::ranges::find(evaluated, p.id, &Pin::id);
        if (it != evaluated.end())
        {
            p.targetPosition = it->targetPosition;
            p.rotationRadians = it->rotationRadians;
            p.scale = it->scale;
        }
    }

    ImGui::Text("图钉 #%u", p.id);
    ImGui::Separator();

    bool commit = false;
    char nameBuf[128] = {};
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", p.name.c_str());
    if (ImGui::InputText("名称##pin", nameBuf, sizeof(nameBuf)))
    {
        p.name = nameBuf;
    }
    commit |= ImGui::IsItemDeactivatedAfterEdit();

    commit |= ImGui::Checkbox("启用图钉", &p.enabled);

    if (isSetup)
    {
        const char* kindNames[] = {"位置图钉 (Position)", "弯曲图钉 (Bend)", "固定图钉 (Starch)"};
        int kindIdx = static_cast<int>(p.kind);
        if (ImGui::Combo("类型", &kindIdx, kindNames, IM_ARRAYSIZE(kindNames)))
        {
            p.kind = static_cast<PinKind>(kindIdx);
            commit = true;
        }

        float restPos[2] = {p.position.x, p.position.y};
        if (ImGui::DragFloat2("绑定位置 (X, Y)", restPos, 1.0f, -10000.0f, 10000.0f, "%.1f"))
        {
            p.position = {restPos[0], restPos[1]};
            p.targetPosition = p.position;
        }
        commit |= ImGui::IsItemDeactivatedAfterEdit();

        std::string boneLabel = "（未绑定骨骼）";
        if (p.boneId != kNoBone)
        {
            if (const Bone* b = Session().FindBone(p.boneId))
            {
                boneLabel = b->name.empty() ? ("骨骼 #" + std::to_string(b->id)) : b->name;
            }
        }
        if (ImGui::BeginCombo("绑定骨骼", boneLabel.c_str()))
        {
            if (ImGui::Selectable("（未绑定骨骼）", p.boneId == kNoBone))
            {
                p.boneId = kNoBone;
                commit = true;
            }
            for (const Bone& b : Session().Document().bones)
            {
                const std::string bName = b.name.empty() ? ("骨骼 #" + std::to_string(b.id)) : b.name;
                if (ImGui::Selectable(bName.c_str(), p.boneId == b.id))
                {
                    p.boneId = b.id;
                    commit = true;
                }
            }
            ImGui::EndCombo();
        }
    }

    if (isSetup)
    {
        static constexpr PinKind kKinds[] = {
            PinKind::Position, PinKind::Rotate, PinKind::Scale, PinKind::Bend, PinKind::Starch};
        static constexpr const char* kKindLabels[] = {
            "位置图钉（仅位置）", "旋转图钉（仅旋转）", "缩放图钉（仅缩放）", "旋缩图钉（位置+旋转+缩放）", "固定图钉（刚度区域）"};
        int currentKindIdx = 0;
        for (int ki = 0; ki < 5; ++ki)
        {
            if (kKinds[ki] == p.kind)
            {
                currentKindIdx = ki;
                break;
            }
        }
        if (ImGui::Combo("图钉类型", &currentKindIdx, kKindLabels, 5))
        {
            p.kind = kKinds[currentKindIdx];
            commit = true;
        }
    }

    if (p.kind == PinKind::Position || p.kind == PinKind::Bend)
    {
        float tgtPos[2] = {p.targetPosition.x, p.targetPosition.y};
        if (ImGui::DragFloat2("目标位置 (X, Y)", tgtPos, 1.0f, -10000.0f, 10000.0f, "%.1f"))
        {
            p.targetPosition = {tgtPos[0], tgtPos[1]};
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            commit = true;
            if (!isSetup && autoKeyEnabled_)
            {
                const std::size_t clipIdx = EnsureActiveClip();
                Session().SetPinKeyframe(clipIdx, meshIndex, p.id, SnapTimeToFrame(currentTimeSeconds_),
                                         p.targetPosition, p.rotationRadians, p.scale);
            }
        }
    }

    if (p.kind == PinKind::Bend || p.kind == PinKind::Rotate)
    {
        float rotDeg = p.rotationRadians * kRadToDeg;
        if (ImGui::SliderFloat("局部旋转", &rotDeg, -180.0f, 180.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp))
        {
            p.rotationRadians = rotDeg * kDegToRad;
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            commit = true;
            if (!isSetup && autoKeyEnabled_)
            {
                const std::size_t clipIdx = EnsureActiveClip();
                Session().SetPinKeyframe(clipIdx, meshIndex, p.id, SnapTimeToFrame(currentTimeSeconds_),
                                         p.targetPosition, p.rotationRadians, p.scale);
            }
        }
    }

    if (p.kind == PinKind::Bend || p.kind == PinKind::Scale)
    {
        if (ImGui::SliderFloat("局部缩放", &p.scale, 0.2f, 3.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp))
        {
            p.scale = std::clamp(p.scale, 0.2f, 3.0f);
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
        {
            commit = true;
            if (!isSetup && autoKeyEnabled_)
            {
                const std::size_t clipIdx = EnsureActiveClip();
                Session().SetPinKeyframe(clipIdx, meshIndex, p.id, SnapTimeToFrame(currentTimeSeconds_),
                                         p.targetPosition, p.rotationRadians, p.scale);
            }
        }
    }

    if (p.kind == PinKind::Bend || p.kind == PinKind::Rotate || p.kind == PinKind::Scale ||
        p.kind == PinKind::Starch)
    {
        if (ImGui::SliderFloat("影响半径", &p.radius, 5.0f, 400.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp))
        {
            p.radius = std::max(5.0f, p.radius);
        }
        commit |= ImGui::IsItemDeactivatedAfterEdit();
    }
    if (p.kind == PinKind::Starch)
    {
        if (ImGui::SliderFloat("刚度倍率", &p.stiffness, 0.0f, 50.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp))
        {
            p.stiffness = std::max(0.0f, p.stiffness);
        }
        commit |= ImGui::IsItemDeactivatedAfterEdit();
    }

    if (p.kind != PinKind::Starch)
    {
        if (ImGui::TreeNode("图钉自动飘动"))
        {
            const std::vector<PinId> meshSelectedPins = SelectedPinIdsForMesh(meshIndex);
            const bool hasMultiSelectedPins = meshSelectedPins.size() >= 2;
            if (hasMultiSelectedPins)
            {
                ImGui::TextColored(ui::kAccent,
                                   "已选中 %zu 个图钉：仅对这 %zu 个图钉生成自动飘动（按选中顺序 1→%zu），其余图钉不受影响",
                                   meshSelectedPins.size(), meshSelectedPins.size(), meshSelectedPins.size());
            }
            else
            {
                ImGui::TextDisabled("AutoSway 风格图钉链飘动（默认以当前图钉为起点；Ctrl/Shift 多选图钉可仅对选中项生效）:");
            }
            auto applySwayNow = [&](const PinChainSwayConfig& cfg) {
                const PinId rootId = hasMultiSelectedPins ? meshSelectedPins.front() : p.id;
                const std::vector<PinId> subset = hasMultiSelectedPins ? meshSelectedPins : std::vector<PinId>{};
                if (Session().ApplyPinChainAutoSway(meshIndex, rootId, cfg, subset) == CommandResult::Applied)
                {
                    if (const Pin* refreshed = Session().FindPin(meshIndex, p.id))
                    {
                        p = *refreshed;
                        draftPinGeneration_ = Session().DocumentGeneration();
                    }
                    statusNotice_ = hasMultiSelectedPins
                                        ? ("已仅对选中的 " + std::to_string(meshSelectedPins.size()) + " 个图钉应用自动飘动。")
                                        : "已应用图钉链自动飘动。";
                    statusIsError_ = false;
                }
            };
            auto applyChainPreset = [&](const char* label, const PinChainSwayConfig& cfg) {
                if (ImGui::SmallButton(label))
                {
                    pinChainSwayDraft_ = cfg;
                    applySwayNow(pinChainSwayDraft_);
                }
            };
            for (std::size_t i = 0; i < kPinSwayPresets.size(); ++i)
            {
                if (i % 3 != 0)
                {
                    ImGui::SameLine();
                }
                const auto& preset = kPinSwayPresets[i];
                applyChainPreset(preset.name, preset.config);
            }

            if (ImGui::SliderFloat("链频率##pchain", &pinChainSwayDraft_.frequencyHz, 0.0f, 10.0f, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp))
            {
                pinChainSwayDraft_.frequencyHz = std::max(0.0f, pinChainSwayDraft_.frequencyHz);
            }
            if (ImGui::SliderFloat("尖端振幅##pchain", &pinChainSwayDraft_.tipAmplitudePx, 0.0f, 120.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp))
            {
                pinChainSwayDraft_.tipAmplitudePx = std::max(0.0f, pinChainSwayDraft_.tipAmplitudePx);
            }
            float chainDelayDeg = pinChainSwayDraft_.delayRadiansPerStep * kRadToDeg;
            if (ImGui::SliderFloat("逐钉延迟##pchain", &chainDelayDeg, -180.0f, 180.0f, "%.0f°", ImGuiSliderFlags_AlwaysClamp))
            {
                pinChainSwayDraft_.delayRadiansPerStep = chainDelayDeg * kDegToRad;
            }
            if (ImGui::SliderFloat("衰减曲线##pchain", &pinChainSwayDraft_.falloffExponent, 0.5f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
            {
                pinChainSwayDraft_.falloffExponent = std::max(0.1f, pinChainSwayDraft_.falloffExponent);
            }
            float chainWindDeg = pinChainSwayDraft_.windAngleOffsetRadians * kRadToDeg;
            if (ImGui::SliderFloat("风向偏移##pchain", &chainWindDeg, -180.0f, 180.0f, "%.0f°", ImGuiSliderFlags_AlwaysClamp))
            {
                pinChainSwayDraft_.windAngleOffsetRadians = chainWindDeg * kDegToRad;
            }
            float chainNoisePct = pinChainSwayDraft_.noiseStrength * 100.0f;
            if (ImGui::SliderFloat("链噪声##pchain", &chainNoisePct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            {
                pinChainSwayDraft_.noiseStrength = std::clamp(chainNoisePct / 100.0f, 0.0f, 1.0f);
            }
            ImGui::Checkbox("固定起点##pchain", &pinChainSwayDraft_.fixRoot);
            ImGui::SameLine();
            ImGui::Checkbox("对齐循环##pchain", &pinChainSwayDraft_.alignToClipLoop);

            char applyBtnLabel[64]{};
            if (hasMultiSelectedPins)
            {
                std::snprintf(applyBtnLabel, sizeof(applyBtnLabel), "应用到选中的 %zu 个图钉###apply-pin-sway",
                              meshSelectedPins.size());
            }
            else
            {
                std::snprintf(applyBtnLabel, sizeof(applyBtnLabel), "应用到图钉链###apply-pin-sway");
            }
            if (ImGui::Button(applyBtnLabel))
            {
                applySwayNow(pinChainSwayDraft_);
            }
            ImGui::SameLine();
            if (ImGui::Button("清除本网格图钉飘动"))
            {
                if (Session().ClearMeshPinSway(meshIndex) == CommandResult::Applied)
                {
                    if (const Pin* refreshed = Session().FindPin(meshIndex, p.id))
                    {
                        p = *refreshed;
                        draftPinGeneration_ = Session().DocumentGeneration();
                    }
                }
            }

            ImGui::Separator();
            ImGui::TextDisabled("当前图钉单点微调:");
            commit |= ImGui::Checkbox("启用图钉飘动", &p.sway.enabled);
            if (ImGui::SliderFloat("频率##psway", &p.sway.frequencyHz, 0.0f, 10.0f, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp))
            {
                p.sway.frequencyHz = std::max(0.0f, p.sway.frequencyHz);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("摆动幅度##psway", &p.sway.amplitudePx, 0.0f, 120.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp))
            {
                p.sway.amplitudePx = std::max(0.0f, p.sway.amplitudePx);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            float angleDeg = p.sway.angleRadians * kRadToDeg;
            if (ImGui::SliderFloat("摆动方向##psway", &angleDeg, -180.0f, 180.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp))
            {
                p.sway.angleRadians = angleDeg * kDegToRad;
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            float phaseDeg = p.sway.phaseRadians * kRadToDeg;
            if (ImGui::SliderFloat("起始相位##psway", &phaseDeg, -180.0f, 180.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp))
            {
                p.sway.phaseRadians = phaseDeg * kDegToRad;
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            float noisePct = p.sway.noiseStrength * 100.0f;
            if (ImGui::SliderFloat("噪声强度##psway", &noisePct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            {
                p.sway.noiseStrength = std::clamp(noisePct / 100.0f, 0.0f, 1.0f);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            commit |= ImGui::Checkbox("对齐动画循环##psway", &p.sway.alignToClipLoop);
            ImGui::TreePop();
        }

        if (ImGui::TreeNode("图钉物理"))
        {
            commit |= ImGui::Checkbox("启用图钉物理", &p.physics.enabled);
            float inertiaPct = p.physics.inertia * 100.0f;
            if (ImGui::SliderFloat("惯性##pphys", &inertiaPct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            {
                p.physics.inertia = std::clamp(inertiaPct / 100.0f, 0.0f, 1.0f);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("强度##pphys", &p.physics.strength, 0.0f, 600.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp))
            {
                p.physics.strength = std::max(0.0f, p.physics.strength);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("阻尼##pphys", &p.physics.damping, 0.0f, 30.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
            {
                p.physics.damping = std::max(0.0f, p.physics.damping);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("质量##pphys", &p.physics.mass, 0.1f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
            {
                p.physics.mass = std::max(0.1f, p.physics.mass);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("风力##pphys", &p.physics.wind, -2000.0f, 2000.0f, "%.0f"))
            {
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("重力##pphys", &p.physics.gravity, -2000.0f, 2000.0f, "%.0f"))
            {
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderFloat("速度限制##pphys", &p.physics.speedLimit, 0.0f, 10000.0f, "%.0f px/s", ImGuiSliderFlags_AlwaysClamp))
            {
                p.physics.speedLimit = std::max(0.0f, p.physics.speedLimit);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            float mixPct = p.physics.mix * 100.0f;
            if (ImGui::SliderFloat("混合度##pphys", &mixPct, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
            {
                p.physics.mix = std::clamp(mixPct / 100.0f, 0.0f, 1.0f);
            }
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::TreePop();
        }
    }

    if (commit)
    {
        if (Session().SetPinProperties(meshIndex, p) == CommandResult::Rejected)
        {
            draftPin_.reset();
            statusNotice_ = "无法更新图钉属性，请检查参数。";
            statusIsError_ = true;
            return;
        }
    }

    const RigDocument& latestDoc = Session().Document();
    if (!isSetup && p.kind != PinKind::Starch)
    {
        ImGui::Spacing();
        ImGui::Separator();
        bool keyedHere = false;
        if (activeClip.has_value() && *activeClip < latestDoc.animations.size())
        {
            const auto& tracks = latestDoc.animations[*activeClip].pinTracks;
            const auto trackIt = std::ranges::find_if(tracks, [&](const PinAnimationTrack& t) {
                return t.meshIndex == meshIndex && t.pinId == p.id;
            });
            if (trackIt != tracks.end())
            {
                keyedHere = std::ranges::any_of(trackIt->targetPosition.x, [&](const AnimationKeyframe& k) {
                    return std::abs(k.timeSeconds - SnapTimeToFrame(currentTimeSeconds_)) <= 1e-4;
                });
            }
        }
        if (keyedHere)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.12f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.10f, 0.10f, 0.10f, 1.0f));
        }
        if (ImGui::Button("◆ 在当前帧打图钉关键帧 (K)"))
        {
            const std::size_t clipIdx = EnsureActiveClip();
            Session().SetPinKeyframe(clipIdx, meshIndex, p.id, SnapTimeToFrame(currentTimeSeconds_),
                                     p.targetPosition, p.rotationRadians, p.scale);
        }
        if (keyedHere)
        {
            ImGui::PopStyleColor(2);
        }
        if (keyedHere && activeClip.has_value())
        {
            ImGui::SameLine();
            if (ImGui::Button("删帧"))
            {
                Session().DeletePinKeyframe(*activeClip, meshIndex, p.id, SnapTimeToFrame(currentTimeSeconds_));
            }
        }
    }

    if (isSetup)
    {
        ImGui::Spacing();
        if (ImGui::Button("切换到 Animate 拖动变形##pin"))
        {
            SwitchMode(EditorMode::Animate);
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.20f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.26f, 0.26f, 1.0f));
        if (ImGui::Button("删除图钉 (Delete)"))
        {
            Session().DeletePin(meshIndex, p.id);
            draftPin_.reset();
        }
        ImGui::PopStyleColor(2);
    }
}

void EditorWindow::DrawTimelinePanel()
{
    timelineFocused_ = false;
    if (!Session().Panels().timeline)
    {
        return;
    }

    if (ImGui::Begin(kPanelTimeline, nullptr, ImGuiWindowFlags_NoTitleBar))
    {
        const RigDocument& doc = Session().Document();
        const auto activeClipOpt = ActiveClipIndex();

        PanelHeading("时间线", 100.0f);
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
        // 顶部控制栏：动画段管理 + 播放控制 + 自动 K 帧 + 洋葱皮
        if (!doc.animations.empty() && activeClipOpt.has_value())
        {
            const std::size_t clipIdx = *activeClipOpt;
            const std::string curClipName =
                doc.animations[clipIdx].name.empty() ? ("动画 #" + std::to_string(clipIdx + 1)) : doc.animations[clipIdx].name;
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::BeginCombo("##clip-select", curClipName.c_str()))
            {
                for (std::size_t i = 0; i < doc.animations.size(); ++i)
                {
                    const std::string n =
                        doc.animations[i].name.empty() ? ("动画 #" + std::to_string(i + 1)) : doc.animations[i].name;
                    if (ImGui::Selectable(n.c_str(), i == clipIdx))
                    {
                        if (i != clipIdx)
                        {
                            ClearTimelineKeySelection();
                        }
                        activeClipIndex_ = i;
                        currentTimeSeconds_ = 0.0;
                        isPlaying_ = false;
                        SyncDraftBoneFromSession();
                    }
                }
                ImGui::EndCombo();
            }
        }
        else
        {
            ImGui::TextDisabled("（无动画段）");
        }

        const float controlSize = ImGui::GetFrameHeight();
        const double duration = activeClipOpt ? doc.animations[*activeClipOpt].durationSeconds : 0.0;
        const double step = 1.0 / std::max(1.0, static_cast<double>(timelineFps_));
        const double lastFrameTime = std::max(0.0, (std::ceil(duration / step - 1e-6) - 1.0) * step);
        const auto seek = [&](double time) {
            currentTimeSeconds_ = std::clamp(SnapTimeToFrame(time), 0.0, lastFrameTime);
            isPlaying_ = false;
            SyncDraftBoneFromSession();
        };
        const auto transport = [&](const char* id, const char* label, ui::Icon icon, double time) {
            ImGui::SameLine(0.0f, 3.0f);
            if (ui::IconButton(id, label, icon, controlSize))
            {
                seek(time);
            }
        };
        ImGui::BeginDisabled(!activeClipOpt);
        transport("##first", "返回首帧", ui::Icon::FirstFrame, 0.0);
        transport("##prev", "上一帧", ui::Icon::PreviousFrame, std::max(0.0, currentTimeSeconds_ - step));
        ImGui::SameLine(0.0f, 3.0f);
        if (ui::IconButton("##play", isPlaying_ ? "暂停 (Space)" : "播放 (Space)",
                           isPlaying_ ? ui::Icon::Pause : ui::Icon::Play, controlSize, true))
        {
            TogglePlayback();
        }
        transport("##next", "下一帧", ui::Icon::NextFrame, currentTimeSeconds_ + step);
        transport("##last", "前往末帧", ui::Icon::LastFrame, lastFrameTime);
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, 11.0f);
        if (ui::LabeledSwitch("曲线", showGraphEditor_))
        {
            showGraphEditor_ = !showGraphEditor_;
            graphFramedOnce_ = false;
        }
        const std::size_t keyableCount = CountSelectedKeyableTargets();
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::BeginDisabled(keyableCount == 0);
        char keyBtnLabel[48]{};
        if (keyableCount > 1)
        {
            std::snprintf(keyBtnLabel, sizeof(keyBtnLabel), "批量打帧 (%zu)###timeline-batch-key", keyableCount);
        }
        else
        {
            std::snprintf(keyBtnLabel, sizeof(keyBtnLabel), "打帧 (K)###timeline-batch-key");
        }
        if (ui::EmphasisButton(keyBtnLabel, {0, 0}, keyableCount > 1))
        {
            KeySelectedBoneAtCurrentTime();
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            ImGui::SetTooltip("在当前帧为所有选中的骨骼/图钉/图层打关键帧 (K)\n支持 Ctrl 多选、Shift 连选、Ctrl+A 全选");
        }
        ImGui::SameLine();
        char optionsLabel[45]{};
        std::snprintf(optionsLabel, sizeof(optionsLabel), "%.3g fps    ###timeline-settings", timelineFps_);
        const bool openSettings = ui::EmphasisButton(optionsLabel, {0, 0}, autoKeyEnabled_);
        const auto settingsMin = ImGui::GetItemRectMin();
        ui::DownChevron(ImGui::GetWindowDrawList(), {ImGui::GetItemRectMax().x - 11.0f, settingsMin.y + controlSize * 0.5f});
        if (openSettings)
        {
            ImGui::OpenPopup("##timeline-clip-settings");
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("片段、帧率和关键帧设置");
        }
        if (ImGui::BeginPopup("##timeline-clip-settings"))
        {
            ImGui::MenuItem("自动关键帧", nullptr, &autoKeyEnabled_);
            const bool canKey = CountSelectedKeyableTargets() > 0;
            if (ImGui::MenuItem("在当前帧打关键帧", "K", false, canKey))
            {
                KeySelectedBoneAtCurrentTime();
            }
            ImGui::MenuItem("洋葱皮", nullptr, &showOnionSkin_);
            ImGui::MenuItem("显示未打帧轨道", nullptr, &showUnkeyedTracks_);
            ImGui::Separator();
            if (ImGui::MenuItem("新建动画段"))
            {
                std::size_t newIdx = 0;
                const double newDur = lockHostTiming_ ? hostDurationSeconds_ : 2.0;
                if (Session().CreateAnimationClip({}, newDur, &newIdx) == CommandResult::Applied)
                {
                    activeClipIndex_ = newIdx;
                    currentTimeSeconds_ = 0.0;
                    SwitchMode(EditorMode::Animate);
                }
            }
            if (ImGui::MenuItem("删除当前动画段", nullptr, false, activeClipOpt.has_value()))
            {
                isPlaying_ = false;
                if (Session().DeleteAnimationClip(*activeClipOpt) == CommandResult::Applied)
                {
                    ClearTimelineKeySelection();
                    if (activeClipIndex_ >= Session().Document().animations.size() && activeClipIndex_ > 0)
                    {
                        --activeClipIndex_;
                    }
                }
            }
            ImGui::Separator();
            ImGui::MenuItem("循环播放", nullptr, &loopPlayback_);
            if (ImGui::MenuItem("适应时间线", nullptr, false, activeClipOpt.has_value()))
            {
                fitTimelineRequested_ = true;
            }
            if (lockHostTiming_)
            {
                ImGui::TextDisabled("AE 同步  %.3g fps  /  %.2fs", timelineFps_, hostDurationSeconds_);
            }
            else
            {
                if (activeClipOpt && *activeClipOpt < Session().Document().animations.size())
                {
                    float selectedDuration = static_cast<float>(Session().Document().animations[*activeClipOpt].durationSeconds);
                    ImGui::SetNextItemWidth(80.0f);
                    if (ImGui::DragFloat("时长", &selectedDuration, 0.05f, 0.1f, 60.0f, "%.2fs"))
                    {
                        Session().SetAnimationDuration(*activeClipOpt,
                                                       std::max(0.1, static_cast<double>(selectedDuration)));
                    }
                }
                ImGui::SetNextItemWidth(80.0f);
                ImGui::DragFloat("帧率", &timelineFps_, 1.0f, 12.0f, 120.0f, "%.0f fps");
            }
            ImGui::EndPopup();
        }

        // 摄影表 / 曲线编辑器主区域
        const auto curClipOpt = ActiveClipIndex();
        if (curClipOpt != keySelectionClip_)
        {
            ClearTimelineKeySelection();
            keySelectionClip_ = curClipOpt;
            fitTimelineRequested_ = true;
        }
        if (!curClipOpt.has_value() || *curClipOpt >= Session().Document().animations.size())
        {
            ImGui::TextDisabled("展开帧率菜单新建片段，或选中骨骼按 K 设置关键帧。");
        }
        else if (showGraphEditor_)
        {
            DrawGraphEditor(*curClipOpt);
        }
        else
        {
            const std::size_t clipIdx = *curClipOpt;
            // 提前拷贝本帧所需的骨骼列表与关键帧时间点，避免绘制期间提交命令导致引用失效。
            const double clipDuration = std::max(0.5, Session().Document().animations[clipIdx].durationSeconds);
            struct BoneTrackSummary
            {
                BoneId boneId = kNoBone;
                std::string name;
                std::vector<double> keyTimes;
                std::vector<double> rotationTimes;
                std::vector<double> positionTimes;
                std::size_t lane = 0;
                bool expandable = false;
                bool expanded = false;
            };
            std::vector<BoneTrackSummary> rows;
            const auto selection = Session().Selection();
            std::size_t boneLaneCount = 0;
            const auto& curDoc = Session().Document();
            std::unordered_map<BoneId, const BoneAnimationTrack*> boneTrackById;
            boneTrackById.reserve(curDoc.animations[clipIdx].boneTracks.size());
            for (const BoneAnimationTrack& tr : curDoc.animations[clipIdx].boneTracks)
            {
                boneTrackById.emplace(tr.boneId, &tr);
            }
            rows.reserve(curDoc.bones.size());
            for (const Bone& b : curDoc.bones)
            {
                if (IsPinOnlyMode())
                {
                    break;
                }
                const bool selected = (selection.kind == SelectionKind::Bone && selection.boneId == b.id) ||
                                      selectedBoneIds_.contains(b.id);
                const auto trIt = boneTrackById.find(b.id);
                const BoneAnimationTrack* trPtr = (trIt != boneTrackById.end()) ? trIt->second : nullptr;
                if (!showUnkeyedTracks_ && !selected && trPtr == nullptr)
                {
                    continue;
                }
                BoneTrackSummary row;
                row.boneId = b.id;
                row.name = b.name.empty() ? ("骨骼 #" + std::to_string(b.id)) : b.name;
                if (trPtr != nullptr)
                {
                    const BoneAnimationTrack& tr = *trPtr;
                    const auto collect = [](std::vector<double>& times, const AnimationChannel& ch) {
                        for (const AnimationKeyframe& kf : ch)
                        {
                            const bool duplicate = std::ranges::any_of(times, [&](double existing) {
                                return std::fabs(existing - kf.timeSeconds) <= 1e-4;
                            });
                            if (!duplicate)
                            {
                                times.push_back(kf.timeSeconds);
                            }
                        }
                    };
                    collect(row.keyTimes, tr.translation.x);
                    collect(row.keyTimes, tr.translation.y);
                    collect(row.keyTimes, tr.rotationRadians);
                    collect(row.keyTimes, tr.scale.x);
                    collect(row.keyTimes, tr.scale.y);
                    collect(row.keyTimes, tr.shearRadians.x);
                    collect(row.keyTimes, tr.shearRadians.y);
                    if (selection.kind == SelectionKind::Bone && selection.boneId == b.id)
                    {
                        collect(row.rotationTimes, tr.rotationRadians);
                        collect(row.positionTimes, tr.translation.x);
                        collect(row.positionTimes, tr.translation.y);
                    }
                    std::sort(row.keyTimes.begin(), row.keyTimes.end());
                }
                if (!showUnkeyedTracks_ && !selected && row.keyTimes.empty())
                {
                    continue;
                }
                row.lane = boneLaneCount++;
                row.expandable = !row.rotationTimes.empty() || !row.positionTimes.empty();
                row.expanded = row.expandable && showDopesheetChannels_;
                if (row.expanded)
                {
                    boneLaneCount += static_cast<std::size_t>(!row.rotationTimes.empty()) +
                                     static_cast<std::size_t>(!row.positionTimes.empty());
                }
                rows.push_back(std::move(row));
            }

            struct PinTrackSummary
            {
                std::size_t meshIndex = 0;
                PinId pinId = kNoPin;
                std::string name;
                std::vector<double> keyTimes;
            };
            std::vector<PinTrackSummary> pinRows;
            for (std::size_t mi = 0; mi < curDoc.meshes.size(); ++mi)
            {
                for (const Pin& pin : curDoc.meshes[mi].pins)
                {
                    if (pin.kind == PinKind::Starch)
                    {
                        continue;
                    }
                    PinTrackSummary prow;
                    prow.meshIndex = mi;
                    prow.pinId = pin.id;
                    prow.name = "[图钉] " + (pin.name.empty() ? ("#" + std::to_string(pin.id)) : pin.name);
                    for (const PinAnimationTrack& tr : curDoc.animations[clipIdx].pinTracks)
                    {
                        if (tr.meshIndex == mi && tr.pinId == pin.id)
                        {
                            auto collectPin = [&](const AnimationChannel& ch) {
                                for (const AnimationKeyframe& kf : ch)
                                {
                                    const bool dup = std::any_of(
                                        prow.keyTimes.begin(), prow.keyTimes.end(), [&](double existing) {
                                            return std::fabs(existing - kf.timeSeconds) <= 1e-4;
                                        });
                                    if (!dup)
                                    {
                                        prow.keyTimes.push_back(kf.timeSeconds);
                                    }
                                }
                            };
                            collectPin(tr.targetPosition.x);
                            collectPin(tr.targetPosition.y);
                            collectPin(tr.rotationRadians);
                            collectPin(tr.scale);
                            std::sort(prow.keyTimes.begin(), prow.keyTimes.end());
                            break;
                        }
                    }
                    pinRows.push_back(std::move(prow));
                }
            }

            struct LayerTrackSummary
            {
                LayerId layerId = kNoLayer;
                std::string name;
                std::vector<double> keyTimes;
            };
            std::vector<LayerTrackSummary> layerRows;
            for (const ImageLayer& layer : curDoc.layers)
            {
                LayerTrackSummary lrow;
                lrow.layerId = layer.id;
                lrow.name = "[图层] " + (layer.name.empty() ? ("#" + std::to_string(layer.id)) : layer.name);
                for (const LayerAnimationTrack& tr : curDoc.animations[clipIdx].layerTracks)
                {
                    if (tr.layerId == layer.id)
                    {
                        auto collectLayer = [&](const AnimationChannel& ch) {
                            for (const AnimationKeyframe& kf : ch)
                            {
                                const bool dup = std::any_of(
                                    lrow.keyTimes.begin(), lrow.keyTimes.end(), [&](double existing) {
                                        return std::fabs(existing - kf.timeSeconds) <= 1e-4;
                                    });
                                if (!dup)
                                {
                                    lrow.keyTimes.push_back(kf.timeSeconds);
                                }
                            }
                        };
                        collectLayer(tr.position.x);
                        collectLayer(tr.position.y);
                        collectLayer(tr.rotationRadians);
                        collectLayer(tr.scale.x);
                        collectLayer(tr.scale.y);
                        for (const MeshWarpKeyframe& wkf : tr.meshWarpKeys)
                        {
                            const bool dup = std::any_of(
                                lrow.keyTimes.begin(), lrow.keyTimes.end(), [&](double existing) {
                                    return std::fabs(existing - wkf.timeSeconds) <= 1e-4;
                                });
                            if (!dup)
                            {
                                lrow.keyTimes.push_back(wkf.timeSeconds);
                            }
                        }
                        std::sort(lrow.keyTimes.begin(), lrow.keyTimes.end());
                        break;
                    }
                }
                const bool isSelectedLayer =
                    (Session().Selection().kind == SelectionKind::Layer && Session().Selection().layerId == layer.id) ||
                    selectedLayerIds_.contains(layer.id);
                if (showUnkeyedTracks_ || !lrow.keyTimes.empty() || isSelectedLayer)
                {
                    layerRows.push_back(std::move(lrow));
                }
            }

            // 记录当前时间轴的完整行顺序（骨骼 -> 图钉 -> 图层），供 Shift 连选与 Ctrl+A 全选使用。
            lastTimelineRowOrder_.clear();
            lastTimelineRowOrder_.reserve(rows.size() + pinRows.size() + layerRows.size());
            for (const auto& br : rows)
            {
                lastTimelineRowOrder_.push_back(TimelineRowItem{.kind = TimelineRowKind::Bone, .boneId = br.boneId});
            }
            for (const auto& pr : pinRows)
            {
                lastTimelineRowOrder_.push_back(
                    TimelineRowItem{.kind = TimelineRowKind::Pin, .meshIndex = pr.meshIndex, .pinId = pr.pinId});
            }
            for (const auto& lr : layerRows)
            {
                lastTimelineRowOrder_.push_back(TimelineRowItem{.kind = TimelineRowKind::Layer, .layerId = lr.layerId});
            }

            constexpr float kLeftColWidth = 176.0f;
            constexpr float kRulerHeight = 35.0f;
            constexpr float kRowHeight = 34.0f;
            const std::size_t totalRows = boneLaneCount + pinRows.size() + layerRows.size();
            const ImVec2 avail = ImGui::GetContentRegionAvail();
            const float totalHeight = std::max(avail.y, kRulerHeight + static_cast<float>(totalRows) * kRowHeight + 8.0f);
            const float trackWidth = std::max(200.0f, avail.x - kLeftColWidth - 4.0f);
            const double fps = std::max(1.0, static_cast<double>(timelineFps_));
            if (fitTimelineRequested_)
            {
                timelinePixelsPerSec_ = std::clamp((trackWidth - 30.0f) / static_cast<float>(clipDuration),
                                                    4.0f, 2400.0f);
                ImGui::SetNextWindowScroll({0, -1});
                fitTimelineRequested_ = false;
            }

            ImGui::BeginChild("##dopesheet-scroll", ImVec2(avail.x, std::max(60.0f, avail.y)), false,
                              ImGuiWindowFlags_HorizontalScrollbar);
            const ImVec2 basePos = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            // 右侧时间标尺 + 轨道背景
            const float trackX0 = basePos.x + kLeftColWidth;
            const float totalTrackW = std::max(trackWidth, static_cast<float>((clipDuration + 1.0 / fps) * timelinePixelsPerSec_));

            // 背景与有效时长区
            dl->AddRectFilled(
                ImVec2(trackX0, basePos.y), ImVec2(trackX0 + totalTrackW, basePos.y + totalHeight), IM_COL32(25, 27, 27, 255));
            const float durX = trackX0 + static_cast<float>(clipDuration * timelinePixelsPerSec_);
            dl->AddRectFilled(
                ImVec2(trackX0, basePos.y + kRulerHeight),
                ImVec2(durX, basePos.y + totalHeight),
                IM_COL32(34, 36, 36, 255));
            dl->AddRectFilled(
                ImVec2(trackX0, basePos.y), ImVec2(trackX0 + totalTrackW, basePos.y + kRulerHeight), IM_COL32(42, 44, 43, 255));

            const double pxPerFrame = timelinePixelsPerSec_ / fps;
            const auto frameAt = [&](float x) {
                return static_cast<std::int64_t>(std::clamp((x - trackX0) / pxPerFrame, 0.0, 2147483647.0));
            };
            const int majorStep = std::max(10, static_cast<int>(std::ceil(48.0 / (10 * pxPerFrame))) * 10);
            const int tickStep = std::max(1, majorStep / 10);
            const auto firstVisible = frameAt(dl->GetClipRectMin().x);
            const auto lastVisible = std::min(frameAt(trackX0 + totalTrackW),
                                              frameAt(dl->GetClipRectMax().x) + tickStep);
            for (auto f = firstVisible - firstVisible % tickStep; f <= lastVisible; f += tickStep)
            {
                const float x = trackX0 + static_cast<float>(f * pxPerFrame);
                const bool major = f % majorStep == 0;
                dl->AddLine({x, basePos.y + (major ? 13.0f : 18.0f)}, {x, basePos.y + kRulerHeight},
                            major ? IM_COL32(163, 169, 159, 220) : IM_COL32(105, 110, 104, 145));
                if (major)
                {
                    dl->AddLine({x, basePos.y + kRulerHeight}, {x, basePos.y + totalHeight},
                                IM_COL32(68, 74, 65, 148));
                    char label[24]{};
                    std::snprintf(label, sizeof(label), "%lld", static_cast<long long>(f));
                    dl->AddText({x + 3.0f, basePos.y + 1.0f}, IM_COL32(208, 213, 199, 225), label);
                }
            }
            dl->AddLine({durX, basePos.y}, {durX, basePos.y + totalHeight}, IM_COL32(152, 160, 135, 160), 1.25f);

            // 标尺点击/拖动擦洗时间线
            ImGui::SetCursorScreenPos(ImVec2(trackX0, basePos.y));
            ImGui::InvisibleButton("##timeline-ruler", ImVec2(totalTrackW, kRulerHeight));
            if (ImGui::IsItemActive() || (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
            {
                scrubbingTimeline_ = true;
                isPlaying_ = false;
                if (Session().Mode() != EditorMode::Animate)
                {
                    SwitchMode(EditorMode::Animate);
                }
            }
            if (scrubbingTimeline_)
            {
                const float relX = std::max(0.0f, ImGui::GetIO().MousePos.x - trackX0);
                currentTimeSeconds_ = SnapTimeToFrame(static_cast<double>(relX / timelinePixelsPerSec_));
                SyncDraftBoneFromSession();
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    scrubbingTimeline_ = false;
                }
            }

            // 骨骼行 + 菱形关键帧绘制与交互（支持 Shift 多选、框选与批量拖动/删除）
            BoneId pendingKeyBone = kNoBone;
            std::optional<std::pair<BoneId, double>> pendingDeleteKey;
            std::optional<std::pair<std::size_t, PinId>> pendingKeyPin;
            std::optional<std::tuple<std::size_t, PinId, double>> pendingDeletePinKey;
            bool clickedAnyDopeKey = false;
            auto isDopeKeySelected = [&](BoneId bid, double t) -> bool {
                for (const auto& [sb, st] : selectedDopesheetKeys_)
                {
                    if (sb == bid && std::fabs(st - t) <= 1e-4)
                    {
                        return true;
                    }
                }
                return false;
            };
            const double dopeDragDelta = draggingTimelineKey_ ? (dragKeyCurTime_ - dragKeyOldTime_) : 0.0;
            const float clipMinY = dl->GetClipRectMin().y;
            const float clipMaxY = dl->GetClipRectMax().y;

            // 预留滚动区完整高度，配合行级裁剪大幅降低多选几十根骨骼时的 UI 提交开销。
            ImGui::SetCursorScreenPos(ImVec2(basePos.x, basePos.y + totalHeight - 1.0f));
            ImGui::Dummy(ImVec2(kLeftColWidth + totalTrackW, 1.0f));

            for (std::size_t r = 0; r < rows.size(); ++r)
            {
                const float rowY = basePos.y + kRulerHeight + static_cast<float>(rows[r].lane) * kRowHeight;
                if (rowY + kRowHeight < clipMinY || rowY > clipMaxY)
                {
                    continue;
                }
                const bool isSelBone =
                    (Session().Selection().kind == SelectionKind::Bone && Session().Selection().boneId == rows[r].boneId) ||
                    (selectedBoneIds_.find(rows[r].boneId) != selectedBoneIds_.end());
                if (isSelBone)
                {
                    dl->AddRectFilled(ImVec2(basePos.x, rowY),
                                      ImVec2(trackX0 + totalTrackW, rowY + kRowHeight),
                                      ui::kTrackSelected);
                }
                dl->AddLine(ImVec2(basePos.x, rowY + kRowHeight),
                            ImVec2(trackX0 + totalTrackW, rowY + kRowHeight),
                            IM_COL32(50, 54, 64, 150),
                            1.0f);

                // 左侧骨骼名称与快捷打帧按钮
                ImGui::PushID(static_cast<int>(rows[r].boneId));
                ImGui::SetCursorScreenPos(ImVec2(basePos.x + 4.0f, rowY + 2.0f));
                if (rows[r].expandable)
                {
                    if (ImGui::ArrowButtonEx("##show-channels", rows[r].expanded ? ImGuiDir_Down : ImGuiDir_Right, ImVec2(18.0f, 18.0f)))
                    {
                        showDopesheetChannels_ = !showDopesheetChannels_;
                    }
                }
                else if (ImGui::SmallButton("◆"))
                {
                    pendingKeyBone = rows[r].boneId;
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (ImGui::Selectable(rows[r].name.c_str(), isSelBone, 0, ImVec2(kLeftColWidth - 36.0f, kRowHeight - 4.0f)))
                {
                    const ImGuiIO& io = ImGui::GetIO();
                    SelectTimelineRowWithModifiers(
                        TimelineRowItem{.kind = TimelineRowKind::Bone, .boneId = rows[r].boneId},
                        io.KeyCtrl,
                        IsShiftHeld(io));
                }

                // 右侧该骨骼的关键帧菱形点
                const ImVec2 mouse = ImGui::GetIO().MousePos;
                for (double kt : rows[r].keyTimes)
                {
                    const bool isSelK = isDopeKeySelected(rows[r].boneId, kt);
                    const bool isDraggingThis =
                        draggingTimelineKey_ &&
                        (isSelK || (dragKeyBoneId_ == rows[r].boneId && std::fabs(dragKeyOldTime_ - kt) <= 1e-4));
                    const double displayT = isDraggingThis ? std::max(0.0, kt + dopeDragDelta) : kt;
                    const float kx = trackX0 + static_cast<float>(displayT * timelinePixelsPerSec_);
                    const float ky = rowY + kRowHeight * 0.5f;
                    const bool hov = std::hypot(mouse.x - kx, mouse.y - ky) <= 7.5f;
                    const float dr = (hov || isDraggingThis || isSelK) ? 6.2f : 5.0f;
                    const ImVec2 pts[4] = {
                        ImVec2(kx, ky - dr),
                        ImVec2(kx + dr, ky),
                        ImVec2(kx, ky + dr),
                        ImVec2(kx - dr, ky),
                    };
                    const bool current = std::fabs(displayT - currentTimeSeconds_) < 0.5 / fps;
                    const ImU32 fillCol = (hov || isDraggingThis || isSelK || current) ?
                        ui::kAccentInk : IM_COL32(217, 220, 210, 240);
                    dl->AddConvexPolyFilled(pts, 4, fillCol);
                    dl->AddPolyline(pts, 4, isSelK ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 22, 28, 255),
                                    ImDrawFlags_Closed, isSelK ? 1.6f : 1.2f);

                    if (hov && !draggingTimelineKey_ && !scrubbingTimeline_ && !dopesheetBoxSelecting_)
                    {
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            ImGui::SetWindowFocus();
                            clickedAnyDopeKey = true;
                            if (ImGui::GetIO().KeyShift)
                            {
                                if (isSelK)
                                {
                                    selectedDopesheetKeys_.erase(
                                        std::remove_if(selectedDopesheetKeys_.begin(),
                                                       selectedDopesheetKeys_.end(),
                                                       [&](const auto& p) {
                                                           return p.first == rows[r].boneId &&
                                                                  std::fabs(p.second - kt) <= 1e-4;
                                                       }),
                                        selectedDopesheetKeys_.end());
                                }
                                else
                                {
                                    selectedDopesheetKeys_.emplace_back(rows[r].boneId, kt);
                                }
                            }
                            else
                            {
                                if (!isSelK)
                                {
                                    selectedDopesheetKeys_.clear();
                                    selectedDopesheetKeys_.emplace_back(rows[r].boneId, kt);
                                }
                                draggingTimelineKey_ = true;
                                dragKeyBoneId_ = rows[r].boneId;
                                dragKeyOldTime_ = kt;
                                dragKeyCurTime_ = kt;
                            }
                            Session().SelectBone(rows[r].boneId);
                        }
                        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                        {
                            clickedAnyDopeKey = true;
                            pendingDeleteKey = std::make_pair(rows[r].boneId, kt);
                        }
                    }
                }
                ImGui::PopID();
            }

            // 图钉关键帧行
            for (const auto& row : rows)
            {
                if (!row.expanded)
                {
                    continue;
                }
                auto lane = row.lane;
                const auto drawComponent = [&](const char* name, const std::vector<double>& times) {
                    if (times.empty())
                    {
                        return;
                    }
                    const float y = basePos.y + kRulerHeight + static_cast<float>(++lane) * kRowHeight;
                    dl->AddLine({basePos.x, y + kRowHeight}, {trackX0 + totalTrackW, y + kRowHeight},
                                IM_COL32(48, 51, 51, 155));
                    dl->AddText({basePos.x + 43.0f, y + 3.0f}, IM_COL32(211, 215, 207, 245), name);
                    for (const auto time : times)
                    {
                        const float x = trackX0 + static_cast<float>(time * timelinePixelsPerSec_);
                        const float mid = y + kRowHeight * 0.5f;
                        const ImVec2 diamond[]{{x, mid - 5}, {x + 5, mid}, {x, mid + 5}, {x - 5, mid}};
                        const bool current = std::fabs(time - currentTimeSeconds_) < 0.5 / fps;
                        dl->AddConvexPolyFilled(diamond, 4, current ? ui::kAccentInk : IM_COL32(214, 217, 211, 255));
                    }
                };
                drawComponent("旋转", row.rotationTimes);
                drawComponent("位置", row.positionTimes);
            }

            for (std::size_t pr = 0; pr < pinRows.size(); ++pr)
            {
                const float rowY = basePos.y + kRulerHeight + static_cast<float>(boneLaneCount + pr) * kRowHeight;
                if (rowY + kRowHeight < clipMinY || rowY > clipMaxY)
                {
                    continue;
                }
                const auto& prow = pinRows[pr];
                const bool isSelPin =
                    (Session().Selection().kind == SelectionKind::Pin &&
                     Session().Selection().index == prow.meshIndex &&
                     Session().Selection().pinId == prow.pinId) ||
                    selectedPinRefs_.contains(PinRef{prow.meshIndex, prow.pinId});
                if (isSelPin)
                {
                    dl->AddRectFilled(ImVec2(basePos.x, rowY),
                                      ImVec2(trackX0 + totalTrackW, rowY + kRowHeight),
                                      IM_COL32(140, 110, 40, 70));
                }
                dl->AddLine(ImVec2(basePos.x, rowY + kRowHeight),
                            ImVec2(trackX0 + totalTrackW, rowY + kRowHeight),
                            IM_COL32(50, 54, 64, 150),
                            1.0f);

                ImGui::PushID(static_cast<int>(100000 + prow.meshIndex * 10000 + prow.pinId));
                ImGui::SetCursorScreenPos(ImVec2(basePos.x + 4.0f, rowY + 2.0f));
                if (ImGui::SmallButton("◆"))
                {
                    pendingKeyPin = {prow.meshIndex, prow.pinId};
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (ImGui::Selectable(prow.name.c_str(), isSelPin, 0, ImVec2(kLeftColWidth - 36.0f, kRowHeight - 4.0f)))
                {
                    const ImGuiIO& io = ImGui::GetIO();
                    SelectTimelineRowWithModifiers(
                        TimelineRowItem{.kind = TimelineRowKind::Pin, .meshIndex = prow.meshIndex, .pinId = prow.pinId},
                        io.KeyCtrl,
                        IsShiftHeld(io));
                }

                const ImVec2 mouse = ImGui::GetIO().MousePos;
                for (double kt : prow.keyTimes)
                {
                    const float kx = trackX0 + static_cast<float>(kt * timelinePixelsPerSec_);
                    const float ky = rowY + kRowHeight * 0.5f;
                    const bool hov = std::hypot(mouse.x - kx, mouse.y - ky) <= 7.5f;
                    const float dr = hov ? 6.2f : 5.0f;
                    const ImVec2 pts[4] = {
                        ImVec2(kx, ky - dr),
                        ImVec2(kx + dr, ky),
                        ImVec2(kx, ky + dr),
                        ImVec2(kx - dr, ky),
                    };
                    const ImU32 fillCol = hov ? IM_COL32(255, 240, 110, 255) : IM_COL32(255, 212, 60, 240);
                    dl->AddConvexPolyFilled(pts, 4, fillCol);
                    dl->AddPolyline(pts, 4, IM_COL32(20, 22, 28, 255), ImDrawFlags_Closed, 1.2f);
                    if (hov && !draggingTimelineKey_ && !scrubbingTimeline_ && !dopesheetBoxSelecting_)
                    {
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            ImGui::SetWindowFocus();
                            clickedAnyDopeKey = true;
                            currentTimeSeconds_ = kt;
                            isPlaying_ = false;
                            Session().SelectPin(prow.meshIndex, prow.pinId);
                        }
                        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                        {
                            clickedAnyDopeKey = true;
                            pendingDeletePinKey = {prow.meshIndex, prow.pinId, kt};
                        }
                    }
                }
                ImGui::PopID();
            }

            LayerId pendingKeyLayer = kNoLayer;
            std::optional<std::pair<LayerId, double>> pendingDeleteLayerKey;
            for (std::size_t lr = 0; lr < layerRows.size(); ++lr)
            {
                const float rowY =
                    basePos.y + kRulerHeight + static_cast<float>(boneLaneCount + pinRows.size() + lr) * kRowHeight;
                if (rowY + kRowHeight < clipMinY || rowY > clipMaxY)
                {
                    continue;
                }
                const auto& lrow = layerRows[lr];
                const bool isSelLayer =
                    (Session().Selection().kind == SelectionKind::Layer &&
                     Session().Selection().layerId == lrow.layerId) ||
                    selectedLayerIds_.contains(lrow.layerId);
                if (isSelLayer)
                {
                    dl->AddRectFilled(ImVec2(basePos.x, rowY),
                                      ImVec2(trackX0 + totalTrackW, rowY + kRowHeight),
                                      IM_COL32(60, 125, 110, 70));
                }
                dl->AddLine(ImVec2(basePos.x, rowY + kRowHeight),
                            ImVec2(trackX0 + totalTrackW, rowY + kRowHeight),
                            IM_COL32(50, 54, 64, 150),
                            1.0f);

                ImGui::PushID(static_cast<int>(500000 + lrow.layerId));
                ImGui::SetCursorScreenPos(ImVec2(basePos.x + 4.0f, rowY + 2.0f));
                if (ImGui::SmallButton("◆"))
                {
                    pendingKeyLayer = lrow.layerId;
                }
                ImGui::SameLine(0.0f, 6.0f);
                if (ImGui::Selectable(lrow.name.c_str(), isSelLayer, 0, ImVec2(kLeftColWidth - 36.0f, kRowHeight - 4.0f)))
                {
                    const ImGuiIO& io = ImGui::GetIO();
                    SelectTimelineRowWithModifiers(
                        TimelineRowItem{.kind = TimelineRowKind::Layer, .layerId = lrow.layerId},
                        io.KeyCtrl,
                        IsShiftHeld(io));
                }

                const ImVec2 mouse = ImGui::GetIO().MousePos;
                for (double kt : lrow.keyTimes)
                {
                    const float kx = trackX0 + static_cast<float>(kt * timelinePixelsPerSec_);
                    const float ky = rowY + kRowHeight * 0.5f;
                    const bool hov = std::hypot(mouse.x - kx, mouse.y - ky) <= 7.5f;
                    const float dr = hov ? 6.2f : 5.0f;
                    const ImVec2 pts[4] = {
                        ImVec2(kx, ky - dr),
                        ImVec2(kx + dr, ky),
                        ImVec2(kx, ky + dr),
                        ImVec2(kx - dr, ky),
                    };
                    const ImU32 fillCol = hov ? IM_COL32(130, 245, 210, 255) : IM_COL32(95, 210, 175, 240);
                    dl->AddConvexPolyFilled(pts, 4, fillCol);
                    dl->AddPolyline(pts, 4, IM_COL32(20, 22, 28, 255), ImDrawFlags_Closed, 1.2f);
                    if (hov && !draggingTimelineKey_ && !scrubbingTimeline_ && !dopesheetBoxSelecting_)
                    {
                        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                        {
                            ImGui::SetWindowFocus();
                            clickedAnyDopeKey = true;
                            currentTimeSeconds_ = kt;
                            isPlaying_ = false;
                            Session().SelectLayer(lrow.layerId);
                        }
                        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                        {
                            clickedAnyDopeKey = true;
                            pendingDeleteLayerKey = {lrow.layerId, kt};
                        }
                    }
                }
                ImGui::PopID();
            }

            // 摄影表轨道空白处左键拖动启动框选关键帧
            const ImVec2 mouseNow = ImGui::GetIO().MousePos;
            const bool inTrackRect = mouseNow.x >= trackX0 && mouseNow.x <= trackX0 + totalTrackW &&
                                     mouseNow.y >= basePos.y + kRulerHeight && mouseNow.y <= basePos.y + totalHeight;
            if (!clickedAnyDopeKey && !draggingTimelineKey_ && !scrubbingTimeline_ && !dopesheetBoxSelecting_ &&
                inTrackRect && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                ImGui::SetWindowFocus();
                dopesheetBoxSelecting_ = true;
                dopesheetBoxStart_ = mouseNow;
                dopesheetBoxEnd_ = mouseNow;
            }
            if (dopesheetBoxSelecting_)
            {
                dopesheetBoxEnd_ = mouseNow;
                const float x0 = std::min(dopesheetBoxStart_.x, dopesheetBoxEnd_.x);
                const float y0 = std::min(dopesheetBoxStart_.y, dopesheetBoxEnd_.y);
                const float x1 = std::max(dopesheetBoxStart_.x, dopesheetBoxEnd_.x);
                const float y1 = std::max(dopesheetBoxStart_.y, dopesheetBoxEnd_.y);
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(75, 165, 255, 48));
                dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(110, 200, 255, 235), 0.0f, 0, 1.4f);
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    dopesheetBoxSelecting_ = false;
                    if (!ImGui::GetIO().KeyShift)
                    {
                        selectedDopesheetKeys_.clear();
                    }
                    for (std::size_t r = 0; r < rows.size(); ++r)
                    {
                        const float ky = basePos.y + kRulerHeight + static_cast<float>(rows[r].lane) * kRowHeight + kRowHeight * 0.5f;
                        for (double kt : rows[r].keyTimes)
                        {
                            const float kx = trackX0 + static_cast<float>(kt * timelinePixelsPerSec_);
                            if (kx >= x0 && kx <= x1 && ky >= y0 && ky <= y1 && !isDopeKeySelected(rows[r].boneId, kt))
                            {
                                selectedDopesheetKeys_.emplace_back(rows[r].boneId, kt);
                            }
                        }
                    }
                }
            }

            if (draggingTimelineKey_)
            {
                const float relX = std::max(0.0f, ImGui::GetIO().MousePos.x - trackX0);
                dragKeyCurTime_ = SnapTimeToFrame(static_cast<double>(relX / timelinePixelsPerSec_));
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    draggingTimelineKey_ = false;
                    const double deltaT = dragKeyCurTime_ - dragKeyOldTime_;
                    if (std::fabs(deltaT) > 1e-4)
                    {
                        const BoneChannelKind allCh[7] = {
                            BoneChannelKind::TranslateX,
                            BoneChannelKind::TranslateY,
                            BoneChannelKind::Rotate,
                            BoneChannelKind::ScaleX,
                            BoneChannelKind::ScaleY,
                            BoneChannelKind::ShearX,
                            BoneChannelKind::ShearY,
                        };
                        auto keysToMove = selectedDopesheetKeys_;
                        if (keysToMove.empty())
                        {
                            keysToMove.emplace_back(dragKeyBoneId_, dragKeyOldTime_);
                        }
                        // 按移动方向排序，防止批量移动时互相覆盖相邻帧
                        std::sort(keysToMove.begin(), keysToMove.end(), [&](const auto& a, const auto& b) {
                            return deltaT > 0.0 ? (a.second > b.second) : (a.second < b.second);
                        });
                        selectedDopesheetKeys_.clear();
                        for (const auto& [bid, oldT] : keysToMove)
                        {
                            const double newT = SnapTimeToFrame(std::max(0.0, oldT + deltaT));
                            for (BoneChannelKind ch : allCh)
                            {
                                Session().MoveBoneKeyframeTime(clipIdx, bid, ch, oldT, newT);
                            }
                            selectedDopesheetKeys_.emplace_back(bid, newT);
                        }
                    }
                }
            }

            // 当前时间指示线（Playhead）
            const float playX = trackX0 + static_cast<float>(currentTimeSeconds_ * timelinePixelsPerSec_);
            char frameLabel[32]{};
            std::snprintf(frameLabel, sizeof(frameLabel), "%d",
                          static_cast<int>(std::round(currentTimeSeconds_ * fps)));
            const auto labelSize = ImGui::CalcTextSize(frameLabel);
            const float badgeWidth = labelSize.x + 10.0f;
            const float badgeX = std::max(trackX0, playX - badgeWidth * 0.5f);
            const float badgeY = basePos.y + 1.0f;
            dl->AddLine({playX, badgeY + labelSize.y}, {playX, basePos.y + totalHeight}, ui::kAccentInk, 1.5f);
            dl->AddRectFilled({badgeX, badgeY}, {badgeX + badgeWidth, badgeY + labelSize.y + 2.0f},
                              ui::kAccentInk, 4.0f);
            dl->AddText({badgeX + 5.0f, badgeY + 1.0f}, IM_COL32(29, 34, 20, 255), frameLabel);

            ImGui::EndChild();

            if (pendingKeyBone != kNoBone)
            {
                Session().SelectBone(pendingKeyBone);
                SyncDraftBoneFromSession();
                KeyBoneTransformAtCurrentTime(pendingKeyBone, draftBoneTransform_, true, true, true);
            }
            else if (pendingDeleteKey.has_value())
            {
                Session().DeleteAllBoneKeyframesAtTime(clipIdx, pendingDeleteKey->first, pendingDeleteKey->second);
            }
            else if (pendingKeyPin.has_value())
            {
                const auto [pmi, pid] = *pendingKeyPin;
                Session().SelectPin(pmi, pid);
                if (const Pin* pin = Session().FindPin(pmi, pid))
                {
                    const auto eval = EvaluateMeshPinsAtTime(
                        Session().Document(), pmi, clipIdx, currentTimeSeconds_,
                        loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp, false, false);
                    auto pit = std::ranges::find(eval, pid, &Pin::id);
                    const Pin& src = pit != eval.end() ? *pit : *pin;
                    Session().SetPinKeyframe(clipIdx, pmi, pid, currentTimeSeconds_,
                                             src.targetPosition, src.rotationRadians, src.scale);
                }
            }
            else if (pendingDeletePinKey.has_value())
            {
                const auto [pmi, pid, kt] = *pendingDeletePinKey;
                Session().DeletePinKeyframe(clipIdx, pmi, pid, kt);
            }
            else if (pendingKeyLayer != kNoLayer)
            {
                Session().SelectLayer(pendingKeyLayer);
                if (const ImageLayer* layer = Session().FindLayer(pendingKeyLayer))
                {
                    const auto eval = EvaluateLayerTransformAtTime(
                        Session().Document(),
                        *layer,
                        clipIdx,
                        currentTimeSeconds_,
                        loopPlayback_ ? AnimationPlayback::Loop : AnimationPlayback::Clamp);
                    Session().SetLayerTransformKeyframes(
                        clipIdx, pendingKeyLayer, SnapTimeToFrame(currentTimeSeconds_), eval.position,
                        eval.rotationRadians, eval.scale, true, true, true);
                }
            }
            else if (pendingDeleteLayerKey.has_value())
            {
                Session().DeleteAllLayerKeyframesAtTime(
                    clipIdx, pendingDeleteLayerKey->first, pendingDeleteLayerKey->second);
            }
        }
        timelineFocused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    }
    ImGui::End();
}

void EditorWindow::DrawGraphEditor(std::size_t clipIdx)
{
    if (clipIdx >= Session().Document().animations.size())
    {
        return;
    }

    // 拷贝当前动画段与骨骼列表，避免绘制期间提交命令导致引用悬空。
    const AnimationClip clipCopy = Session().Document().animations[clipIdx];
    const std::vector<Bone> bonesCopy = Session().Document().bones;
    const double clipDuration = std::max(0.5, clipCopy.durationSeconds);

    struct ChannelMeta
    {
        BoneChannelKind kind;
        const char* label;
        ImU32 color;
        float displayScale; // 旋转转为角度显示，更直观
    };
    static constexpr ChannelMeta kChannels[5] = {
        {BoneChannelKind::TranslateX, "位移 X", IM_COL32(240, 82, 82, 255), 1.0f},
        {BoneChannelKind::TranslateY, "位移 Y", IM_COL32(80, 218, 108, 255), 1.0f},
        {BoneChannelKind::Rotate, "旋转 (°)", IM_COL32(78, 158, 255, 255), kRadToDeg},
        {BoneChannelKind::ScaleX, "缩放 X", IM_COL32(255, 156, 68, 255), 1.0f},
        {BoneChannelKind::ScaleY, "缩放 Y", IM_COL32(60, 220, 180, 255), 1.0f},
    };

    auto getChannelConst = [](const BoneAnimationTrack& tr, BoneChannelKind kind) -> const AnimationChannel& {
        switch (kind)
        {
        case BoneChannelKind::TranslateX:
            return tr.translation.x;
        case BoneChannelKind::TranslateY:
            return tr.translation.y;
        case BoneChannelKind::Rotate:
            return tr.rotationRadians;
        case BoneChannelKind::ScaleX:
            return tr.scale.x;
        case BoneChannelKind::ScaleY:
            return tr.scale.y;
        default:
            return tr.rotationRadians;
        }
    };

    struct VisibleCurve
    {
        BoneId boneId = kNoBone;
        std::string boneName;
        int channelIdx = 0;
        const AnimationChannel* channel = nullptr;
    };

    std::vector<VisibleCurve> visibleCurves;
    const BoneId selBoneFilter =
        (Session().Selection().kind == SelectionKind::Bone) ? Session().Selection().boneId : kNoBone;

    for (const BoneAnimationTrack& tr : clipCopy.boneTracks)
    {
        if (graphOnlySelectedBone_ && selBoneFilter != kNoBone && tr.boneId != selBoneFilter)
        {
            continue;
        }
        std::string bName = "骨骼 #" + std::to_string(tr.boneId);
        for (const Bone& b : bonesCopy)
        {
            if (b.id == tr.boneId && !b.name.empty())
            {
                bName = b.name;
                break;
            }
        }
        for (int ci = 0; ci < 5; ++ci)
        {
            if (!graphChannelVisible_[ci])
            {
                continue;
            }
            const AnimationChannel& ch = getChannelConst(tr, kChannels[ci].kind);
            if (!ch.empty())
            {
                visibleCurves.push_back(VisibleCurve{tr.boneId, bName, ci, &ch});
            }
        }
    }

    auto frameAll = [&]() {
        double tMin = 0.0;
        double tMax = clipDuration;
        float vMin = std::numeric_limits<float>::max();
        float vMax = std::numeric_limits<float>::lowest();
        bool anyVal = false;
        for (const VisibleCurve& vc : visibleCurves)
        {
            const float dScale = kChannels[vc.channelIdx].displayScale;
            for (const AnimationKeyframe& kf : *vc.channel)
            {
                tMin = std::min(tMin, kf.timeSeconds);
                tMax = std::max(tMax, kf.timeSeconds);
                const float v = kf.value * dScale;
                vMin = std::min(vMin, v);
                vMax = std::max(vMax, v);
                anyVal = true;
            }
        }
        const double tPad = std::max(0.1, (tMax - tMin) * 0.12);
        graphTimeMin_ = tMin - tPad;
        graphTimeMax_ = tMax + tPad;
        if (!anyVal)
        {
            graphValMin_ = -95.0f;
            graphValMax_ = 95.0f;
        }
        else
        {
            const float span = std::max(10.0f, vMax - vMin);
            graphValMin_ = vMin - span * 0.22f;
            graphValMax_ = vMax + span * 0.22f;
        }
        graphFramedOnce_ = true;
    };

    if (!graphFramedOnce_)
    {
        frameAll();
    }

    // 曲线编辑器顶部工具栏（Blender 风格：插值类型 T / 缓动预设 / 适应曲线）
    if (ImGui::SmallButton("适应曲线 (Frame)"))
    {
        frameAll();
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::Checkbox("仅选中骨骼", &graphOnlySelectedBone_);

    // 查找当前选中的关键帧（用于显示插值模式与缓动预设按钮）
    const AnimationKeyframe* selectedKf = nullptr;
    for (const VisibleCurve& vc : visibleCurves)
    {
        if (graphHasSelection_ && vc.boneId == graphSelBoneId_ && kChannels[vc.channelIdx].kind == graphSelChannel_)
        {
            for (const AnimationKeyframe& kf : *vc.channel)
            {
                if (std::fabs(kf.timeSeconds - graphSelKeyTime_) <= 1e-4)
                {
                    selectedKf = &kf;
                    break;
                }
            }
        }
    }

    if (selectedKf != nullptr || !selectedGraphKeys_.empty())
    {
        const AnimationInterpolation curInterp =
            (selectedKf != nullptr) ? selectedKf->outgoing.interpolation : AnimationInterpolation::CubicBezier;
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::TextDisabled("插值:");
        auto applyCurveToSelected = [&](auto&& updater) {
            if (!selectedGraphKeys_.empty())
            {
                for (const GraphKeyRef& gk : selectedGraphKeys_)
                {
                    AnimationCurve next = (selectedKf != nullptr) ? selectedKf->outgoing : AnimationCurve{};
                    updater(next);
                    Session().SetBoneKeyframeCurve(clipIdx, gk.boneId, gk.channel, gk.time, next);
                }
            }
            else if (selectedKf != nullptr)
            {
                AnimationCurve next = selectedKf->outgoing;
                updater(next);
                Session().SetBoneKeyframeCurve(clipIdx, graphSelBoneId_, graphSelChannel_, graphSelKeyTime_, next);
            }
        };
        auto interpBtn = [&](const char* label, AnimationInterpolation mode) {
            ImGui::SameLine(0.0f, 3.0f);
            const bool act = (curInterp == mode);
            if (act)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.80f, 0.45f, 0.14f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.52f, 0.20f, 1.0f));
            }
            if (ImGui::SmallButton(label))
            {
                applyCurveToSelected([mode](AnimationCurve& c) { c.interpolation = mode; });
            }
            if (act)
            {
                ImGui::PopStyleColor(2);
            }
        };
        interpBtn("贝塞尔", AnimationInterpolation::CubicBezier);
        interpBtn("线性", AnimationInterpolation::Linear);
        interpBtn("阶梯", AnimationInterpolation::Hold);

        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextDisabled("预设:");
        auto presetBtn = [&](const char* label, float x1, float y1, float x2, float y2) {
            ImGui::SameLine(0.0f, 3.0f);
            if (ImGui::SmallButton(label))
            {
                applyCurveToSelected([=](AnimationCurve& c) {
                    c = AnimationCurve{AnimationInterpolation::CubicBezier, x1, y1, x2, y2};
                });
            }
        };
        presetBtn("缓入缓出", 0.35f, 0.0f, 0.65f, 1.0f);
        presetBtn("缓出", 0.0f, 0.0f, 0.35f, 1.0f);
        presetBtn("缓入", 0.65f, 0.0f, 1.0f, 1.0f);
        presetBtn("回弹", 0.30f, 0.0f, 0.55f, 1.35f);
    }
    else
    {
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::TextDisabled("点击关键帧显示 Blender 黄色贝塞尔手柄；中键平移，滚轮缩放（Shift+滚轮纵轴缩放）");
    }

    ImGui::Separator();

    // 主体：左通道过滤栏 + 右侧 Blender F-Curve 画布
    constexpr float kLeftWidth = 148.0f;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float canvasH = std::max(90.0f, avail.y);

    ImGui::BeginChild("##graph-left", ImVec2(kLeftWidth, canvasH), true);
    ImGui::TextDisabled("F-Curve 通道");
    ImGui::Separator();
    for (int ci = 0; ci < 5; ++ci)
    {
        ImGui::PushID(ci);
        const ImVec4 c4 = ImGui::ColorConvertU32ToFloat4(kChannels[ci].color);
        ImGui::Checkbox("##vis", &graphChannelVisible_[ci]);
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::ColorButton("##sw", c4, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(10.0f, 10.0f));
        ImGui::SameLine(0.0f, 5.0f);
        ImGui::TextUnformatted(kChannels[ci].label);
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine(0.0f, 4.0f);
    const float canvasW = std::max(160.0f, avail.x - kLeftWidth - 6.0f);
    const ImVec2 gOrigin = ImGui::GetCursorScreenPos();
    const ImVec2 gMax(gOrigin.x + canvasW, gOrigin.y + canvasH);

    ImGui::InvisibleButton("##graph-canvas",
                           ImVec2(canvasW, canvasH),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle |
                               ImGuiButtonFlags_MouseButtonRight);
    const bool gHovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();

    const double tSpan = std::max(0.05, graphTimeMax_ - graphTimeMin_);
    const float vSpan = std::max(1.0f, graphValMax_ - graphValMin_);
    auto toScreen = [&](double t, float v) -> ImVec2 {
        const float nx = static_cast<float>((t - graphTimeMin_) / tSpan);
        const float ny = (v - graphValMin_) / vSpan;
        return ImVec2(gOrigin.x + nx * canvasW, gMax.y - ny * canvasH);
    };
    auto fromScreen = [&](ImVec2 p) -> std::pair<double, float> {
        const double t = graphTimeMin_ + static_cast<double>((p.x - gOrigin.x) / canvasW) * tSpan;
        const float v = graphValMin_ + ((gMax.y - p.y) / canvasH) * vSpan;
        return {t, v};
    };

    // 中键平移与滚轮缩放（Blender 手感）
    if (gHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
    {
        graphDragMode_ = 4;
    }
    if (graphDragMode_ == 4)
    {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle))
        {
            const double dt = -static_cast<double>(io.MouseDelta.x / canvasW) * tSpan;
            const float dv = (io.MouseDelta.y / canvasH) * vSpan;
            graphTimeMin_ += dt;
            graphTimeMax_ += dt;
            graphValMin_ += dv;
            graphValMax_ += dv;
        }
        else
        {
            graphDragMode_ = 0;
        }
    }
    if (gHovered && std::fabs(io.MouseWheel) > 1e-4f)
    {
        const auto [mt, mv] = fromScreen(io.MousePos);
        const double zFactor = std::pow(0.86, static_cast<double>(io.MouseWheel));
        const bool zoomY = io.KeyShift || io.KeyCtrl;
        const bool zoomX = !io.KeyShift || io.KeyCtrl;
        if (zoomX)
        {
            graphTimeMin_ = mt + (graphTimeMin_ - mt) * zFactor;
            graphTimeMax_ = mt + (graphTimeMax_ - mt) * zFactor;
        }
        if (zoomY)
        {
            graphValMin_ = mv + static_cast<float>((graphValMin_ - mv) * zFactor);
            graphValMax_ = mv + static_cast<float>((graphValMax_ - mv) * zFactor);
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(gOrigin, gMax, true);

    // Blender 深灰画布背景 + 0 值基线 + 网格线
    dl->AddRectFilled(gOrigin, gMax, IM_COL32(25, 27, 32, 255));
    const ImVec2 durMinP = toScreen(0.0, graphValMax_);
    const ImVec2 durMaxP = toScreen(clipDuration, graphValMin_);
    dl->AddRectFilled(ImVec2(durMinP.x, gOrigin.y), ImVec2(durMaxP.x, gMax.y), IM_COL32(32, 35, 42, 255));

    // 水平数值网格线
    const float rawVStep = vSpan / 5.0f;
    const float magV = std::pow(10.0f, std::floor(std::log10(std::max(1e-3f, rawVStep))));
    const float niceVStep = (rawVStep / magV < 2.0f) ? magV : ((rawVStep / magV < 5.0f) ? 2.0f * magV : 5.0f * magV);
    const float firstV = std::floor(graphValMin_ / niceVStep) * niceVStep;
    for (float v = firstV; v <= graphValMax_; v += niceVStep)
    {
        const float y = toScreen(0.0, v).y;
        const bool isZero = std::fabs(v) < niceVStep * 0.01f;
        dl->AddLine(ImVec2(gOrigin.x, y),
                    ImVec2(gMax.x, y),
                    isZero ? IM_COL32(110, 120, 138, 200) : IM_COL32(48, 52, 62, 140),
                    isZero ? 1.5f : 1.0f);
        char vBuf[24] = {};
        std::snprintf(vBuf, sizeof(vBuf), "%.0f", v);
        dl->AddText(ImVec2(gOrigin.x + 4.0f, y - 14.0f), IM_COL32(145, 155, 170, 185), vBuf);
    }

    // 垂直帧网格线
    const double fps = std::max(1.0, static_cast<double>(timelineFps_));
    const int fStart = static_cast<int>(std::floor(graphTimeMin_ * fps));
    const int fEnd = static_cast<int>(std::ceil(graphTimeMax_ * fps));
    const int fStep = std::max(1, static_cast<int>(std::ceil((fEnd - fStart) / 14.0)));
    for (int f = fStart - (fStart % fStep); f <= fEnd; f += fStep)
    {
        const float x = toScreen(static_cast<double>(f) / fps, 0.0f).x;
        dl->AddLine(ImVec2(x, gOrigin.y), ImVec2(x, gMax.y), IM_COL32(48, 52, 62, 130), 1.0f);
        char fBuf[16] = {};
        std::snprintf(fBuf, sizeof(fBuf), "%df", f);
        dl->AddText(ImVec2(x + 3.0f, gOrigin.y + 3.0f), IM_COL32(150, 160, 175, 195), fBuf);
    }

    // 拖动关键帧或贝塞尔手柄的交互更新
    if (graphDragMode_ == 1 || graphDragMode_ == 2 || graphDragMode_ == 3)
    {
        const auto [mt, mv] = fromScreen(io.MousePos);
        if (graphDragMode_ == 1)
        {
            graphDragCurTime_ = io.KeyShift ? std::max(0.0, mt) : SnapTimeToFrame(mt);
            graphDragCurVal_ = mv;
        }
        else
        {
            // 查找选中段 (t0, v0) -> (t1, v1) 以将鼠标映射为归一化控制点
            for (const VisibleCurve& vc : visibleCurves)
            {
                if (vc.boneId == graphSelBoneId_ && kChannels[vc.channelIdx].kind == graphSelChannel_)
                {
                    const float dScale = kChannels[vc.channelIdx].displayScale;
                    const auto& ch = *vc.channel;
                    for (std::size_t i = 0; i + 1 < ch.size(); ++i)
                    {
                        if (std::fabs(ch[i].timeSeconds - graphSelKeyTime_) <= 1e-4)
                        {
                            const double dt = std::max(1e-4, ch[i + 1].timeSeconds - ch[i].timeSeconds);
                            const float v0 = ch[i].value * dScale;
                            const float v1 = ch[i + 1].value * dScale;
                            const float dv = v1 - v0;
                            const float nx = std::clamp(static_cast<float>((mt - ch[i].timeSeconds) / dt), 0.0f, 1.0f);
                            const float ny = (std::fabs(dv) > 1e-4f) ? std::clamp((mv - v0) / dv, -1.5f, 2.5f) : 0.5f;
                            if (graphDragMode_ == 2)
                            {
                                graphDragCurCurve_.x1 = nx;
                                graphDragCurCurve_.y1 = ny;
                            }
                            else
                            {
                                graphDragCurCurve_.x2 = nx;
                                graphDragCurCurve_.y2 = ny;
                            }
                            break;
                        }
                    }
                }
            }
        }

        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (graphDragMode_ == 1)
            {
                const double deltaT = graphDragCurTime_ - graphDragOrigTime_;
                const float deltaVDisp = graphDragCurVal_ - graphDragOrigVal_;
                if (selectedGraphKeys_.size() > 1)
                {
                    auto keysToMove = selectedGraphKeys_;
                    std::sort(keysToMove.begin(), keysToMove.end(), [&](const GraphKeyRef& a, const GraphKeyRef& b) {
                        return deltaT > 0.0 ? (a.time > b.time) : (a.time < b.time);
                    });
                    selectedGraphKeys_.clear();
                    for (const GraphKeyRef& gk : keysToMove)
                    {
                        float dScale = 1.0f;
                        for (int ci = 0; ci < 5; ++ci)
                        {
                            if (kChannels[ci].kind == gk.channel)
                            {
                                dScale = kChannels[ci].displayScale;
                                break;
                            }
                        }
                        // 找到原关键帧的值并同步偏移 (deltaT, deltaVDisp)
                        float origRawVal = 0.0f;
                        bool foundOrig = false;
                        for (const VisibleCurve& vc : visibleCurves)
                        {
                            if (vc.boneId == gk.boneId && kChannels[vc.channelIdx].kind == gk.channel)
                            {
                                for (const AnimationKeyframe& kf : *vc.channel)
                                {
                                    if (std::fabs(kf.timeSeconds - gk.time) <= 1e-4)
                                    {
                                        origRawVal = kf.value;
                                        foundOrig = true;
                                        break;
                                    }
                                }
                            }
                        }
                        if (foundOrig)
                        {
                            const double newT = io.KeyShift ? std::max(0.0, gk.time + deltaT)
                                                            : SnapTimeToFrame(std::max(0.0, gk.time + deltaT));
                            const float newRawVal = origRawVal + (deltaVDisp / dScale);
                            Session().EditBoneKeyframe2D(clipIdx, gk.boneId, gk.channel, gk.time, newT, newRawVal);
                            selectedGraphKeys_.push_back(GraphKeyRef{gk.boneId, gk.channel, newT});
                        }
                    }
                    graphSelKeyTime_ = graphDragCurTime_;
                }
                else
                {
                    float dScale = 1.0f;
                    for (int ci = 0; ci < 5; ++ci)
                    {
                        if (kChannels[ci].kind == graphSelChannel_)
                        {
                            dScale = kChannels[ci].displayScale;
                            break;
                        }
                    }
                    const float rawVal = graphDragCurVal_ / dScale;
                    if (Session().EditBoneKeyframe2D(
                            clipIdx, graphSelBoneId_, graphSelChannel_, graphDragOrigTime_, graphDragCurTime_, rawVal) ==
                        CommandResult::Applied)
                    {
                        graphSelKeyTime_ = graphDragCurTime_;
                        if (!selectedGraphKeys_.empty())
                        {
                            selectedGraphKeys_[0].time = graphDragCurTime_;
                        }
                    }
                }
            }
            else if (graphDragMode_ == 2 || graphDragMode_ == 3)
            {
                // Blender 同步手柄：把本次手柄的相对变化量 (dx, dy) 同步应用到所有选中关键帧的对应切线手柄
                const float dx = (graphDragMode_ == 2) ? (graphDragCurCurve_.x1 - graphDragOrigCurve_.x1)
                                                       : (graphDragCurCurve_.x2 - graphDragOrigCurve_.x2);
                const float dy = (graphDragMode_ == 2) ? (graphDragCurCurve_.y1 - graphDragOrigCurve_.y1)
                                                       : (graphDragCurCurve_.y2 - graphDragOrigCurve_.y2);
                if (selectedGraphKeys_.size() > 1)
                {
                    for (const VisibleCurve& vc : visibleCurves)
                    {
                        const BoneChannelKind chK = kChannels[vc.channelIdx].kind;
                        const auto& ch = *vc.channel;
                        for (std::size_t i = 0; i + 1 < ch.size(); ++i)
                        {
                            if (ch[i].outgoing.interpolation != AnimationInterpolation::CubicBezier)
                            {
                                continue;
                            }
                            const double matchTime = (graphDragMode_ == 2) ? ch[i].timeSeconds : ch[i + 1].timeSeconds;
                            const bool isSel = std::any_of(
                                selectedGraphKeys_.begin(), selectedGraphKeys_.end(), [&](const GraphKeyRef& gk) {
                                    return gk.boneId == vc.boneId && gk.channel == chK &&
                                           std::fabs(gk.time - matchTime) <= 1e-4;
                                });
                            if (!isSel)
                            {
                                continue;
                            }
                            AnimationCurve next = ch[i].outgoing;
                            if (graphDragMode_ == 2)
                            {
                                next.x1 = std::clamp(next.x1 + dx, 0.0f, 1.0f);
                                next.y1 = std::clamp(next.y1 + dy, -1.5f, 2.5f);
                            }
                            else
                            {
                                next.x2 = std::clamp(next.x2 + dx, 0.0f, 1.0f);
                                next.y2 = std::clamp(next.y2 + dy, -1.5f, 2.5f);
                            }
                            Session().SetBoneKeyframeCurve(clipIdx, vc.boneId, chK, ch[i].timeSeconds, next);
                        }
                    }
                }
                else
                {
                    Session().SetBoneKeyframeCurve(
                        clipIdx, graphSelBoneId_, graphSelChannel_, graphSelKeyTime_, graphDragCurCurve_);
                }
            }
            graphDragMode_ = 0;
        }
    }

    // 绘制所有可见 F-Curve、关键帧与选中关键帧的 Blender 贝塞尔手柄
    bool clickedSomething = false;
    for (const VisibleCurve& vc : visibleCurves)
    {
        const float dScale = kChannels[vc.channelIdx].displayScale;
        const ImU32 curveCol = kChannels[vc.channelIdx].color;
        const bool isSelCurve =
            graphHasSelection_ && vc.boneId == graphSelBoneId_ && kChannels[vc.channelIdx].kind == graphSelChannel_;
        const auto& ch = *vc.channel;

        const BoneChannelKind chKindForLoop = kChannels[vc.channelIdx].kind;
        auto isKfInSelection = [&](std::size_t idx) -> bool {
            if (isSelCurve && std::fabs(ch[idx].timeSeconds - graphSelKeyTime_) <= 1e-4)
            {
                return true;
            }
            for (const GraphKeyRef& gk : selectedGraphKeys_)
            {
                if (gk.boneId == vc.boneId && gk.channel == chKindForLoop &&
                    std::fabs(gk.time - ch[idx].timeSeconds) <= 1e-4)
                {
                    return true;
                }
            }
            return false;
        };

        auto kfTimeAndVal = [&](std::size_t idx) -> std::pair<double, float> {
            double t = ch[idx].timeSeconds;
            float v = ch[idx].value * dScale;
            if (graphDragMode_ == 1 && isKfInSelection(idx))
            {
                t = std::max(0.0, t + (graphDragCurTime_ - graphDragOrigTime_));
                v = v + (graphDragCurVal_ - graphDragOrigVal_);
            }
            return {t, v};
        };

        auto liveSegCurve = [&](std::size_t i) -> AnimationCurve {
            AnimationCurve segCurve = ch[i].outgoing;
            if (segCurve.interpolation != AnimationInterpolation::CubicBezier)
            {
                return segCurve;
            }
            if (graphDragMode_ == 2 && isKfInSelection(i))
            {
                const float dx = graphDragCurCurve_.x1 - graphDragOrigCurve_.x1;
                const float dy = graphDragCurCurve_.y1 - graphDragOrigCurve_.y1;
                segCurve.x1 = std::clamp(segCurve.x1 + dx, 0.0f, 1.0f);
                segCurve.y1 = std::clamp(segCurve.y1 + dy, -1.5f, 2.5f);
            }
            else if (graphDragMode_ == 3 && isKfInSelection(i + 1))
            {
                const float dx = graphDragCurCurve_.x2 - graphDragOrigCurve_.x2;
                const float dy = graphDragCurCurve_.y2 - graphDragOrigCurve_.y2;
                segCurve.x2 = std::clamp(segCurve.x2 + dx, 0.0f, 1.0f);
                segCurve.y2 = std::clamp(segCurve.y2 + dy, -1.5f, 2.5f);
            }
            return segCurve;
        };

        // 绘制曲线段
        for (std::size_t i = 0; i + 1 < ch.size(); ++i)
        {
            const auto [t0, v0] = kfTimeAndVal(i);
            const auto [t1, v1] = kfTimeAndVal(i + 1);
            const AnimationCurve segCurve = liveSegCurve(i);

            const float thickness = isSelCurve ? 2.4f : 1.5f;
            if (segCurve.interpolation == AnimationInterpolation::Hold)
            {
                const ImVec2 p0 = toScreen(t0, v0);
                const ImVec2 pMid = toScreen(t1, v0);
                const ImVec2 p1 = toScreen(t1, v1);
                dl->AddLine(p0, pMid, curveCol, thickness);
                dl->AddLine(pMid, p1, curveCol, thickness);
            }
            else if (segCurve.interpolation == AnimationInterpolation::Linear)
            {
                dl->AddLine(toScreen(t0, v0), toScreen(t1, v1), curveCol, thickness);
            }
            else
            {
                constexpr int kSamples = 32;
                ImVec2 prev = toScreen(t0, v0);
                for (int s = 1; s <= kSamples; ++s)
                {
                    const float u = static_cast<float>(s) / static_cast<float>(kSamples);
                    const float inv = 1.0f - u;
                    const float bx = 3.0f * inv * inv * u * segCurve.x1 + 3.0f * inv * u * u * segCurve.x2 + u * u * u;
                    const float by = 3.0f * inv * inv * u * segCurve.y1 + 3.0f * inv * u * u * segCurve.y2 + u * u * u;
                    const ImVec2 cur = toScreen(t0 + static_cast<double>(bx) * (t1 - t0), v0 + by * (v1 - v0));
                    dl->AddLine(prev, cur, curveCol, thickness);
                    prev = cur;
                }
            }
        }

        // 绘制所有选中关键帧的 Blender 贝塞尔手柄（含多选/框选/首尾关键帧，均显示左右切线手柄并可直接拖拽）
        const BoneChannelKind chKindForHandles = kChannels[vc.channelIdx].kind;
        auto isKfSelectedHere = [&](std::size_t idx) -> bool {
            if (isSelCurve && std::fabs(ch[idx].timeSeconds - graphSelKeyTime_) <= 1e-4)
            {
                return true;
            }
            for (const GraphKeyRef& gk : selectedGraphKeys_)
            {
                if (gk.boneId == vc.boneId && gk.channel == chKindForHandles &&
                    std::fabs(gk.time - ch[idx].timeSeconds) <= 1e-4)
                {
                    return true;
                }
            }
            return false;
        };

        for (std::size_t i = 0; i + 1 < ch.size(); ++i)
        {
            const bool selLeft = isKfSelectedHere(i);
            const bool selRight = isKfSelectedHere(i + 1);
            if (!selLeft && !selRight)
            {
                continue;
            }
            const AnimationCurve c = liveSegCurve(i);
            if (c.interpolation != AnimationInterpolation::CubicBezier)
            {
                continue;
            }
            const auto [t0, v0] = kfTimeAndVal(i);
            const auto [t1, v1] = kfTimeAndVal(i + 1);
            const ImVec2 p0 = toScreen(t0, v0);
            const ImVec2 p1 = toScreen(t1, v1);
            const ImU32 handleCol = IM_COL32(255, 200, 55, 245);

            if (selLeft)
            {
                const ImVec2 h1 = toScreen(t0 + static_cast<double>(c.x1) * (t1 - t0), v0 + c.y1 * (v1 - v0));
                dl->AddLine(p0, h1, handleCol, 1.5f);
                dl->AddCircleFilled(h1, 5.2f, handleCol);
                dl->AddCircle(h1, 5.2f, IM_COL32(20, 22, 28, 255), 12, 1.2f);
                if (gHovered && !clickedSomething && graphDragMode_ == 0 && !graphBoxSelecting_ &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    std::hypot(io.MousePos.x - h1.x, io.MousePos.y - h1.y) <= 9.0f)
                {
                    graphHasSelection_ = true;
                    graphSelBoneId_ = vc.boneId;
                    graphSelChannel_ = chKindForHandles;
                    graphSelKeyTime_ = ch[i].timeSeconds;
                    graphDragMode_ = 2;
                    graphDragOrigCurve_ = ch[i].outgoing;
                    graphDragCurCurve_ = ch[i].outgoing;
                    clickedSomething = true;
                }
            }
            if (selRight)
            {
                const ImVec2 h2 = toScreen(t0 + static_cast<double>(c.x2) * (t1 - t0), v0 + c.y2 * (v1 - v0));
                dl->AddLine(p1, h2, handleCol, 1.5f);
                dl->AddCircleFilled(h2, 5.2f, handleCol);
                dl->AddCircle(h2, 5.2f, IM_COL32(20, 22, 28, 255), 12, 1.2f);
                if (gHovered && !clickedSomething && graphDragMode_ == 0 && !graphBoxSelecting_ &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    std::hypot(io.MousePos.x - h2.x, io.MousePos.y - h2.y) <= 9.0f)
                {
                    graphHasSelection_ = true;
                    graphSelBoneId_ = vc.boneId;
                    graphSelChannel_ = chKindForHandles;
                    graphSelKeyTime_ = ch[i].timeSeconds;
                    graphDragMode_ = 3;
                    graphDragOrigCurve_ = ch[i].outgoing;
                    graphDragCurCurve_ = ch[i].outgoing;
                    clickedSomething = true;
                }
            }
        }

        // 绘制关键帧控制点（支持 Shift 多选与框选高亮）
        auto isGraphKeySelected = [&](BoneId bid, BoneChannelKind chKind, double t) -> bool {
            for (const GraphKeyRef& gk : selectedGraphKeys_)
            {
                if (gk.boneId == bid && gk.channel == chKind && std::fabs(gk.time - t) <= 1e-4)
                {
                    return true;
                }
            }
            return false;
        };

        for (std::size_t i = 0; i < ch.size(); ++i)
        {
            const auto [t, v] = kfTimeAndVal(i);
            const ImVec2 pt = toScreen(t, v);
            const bool isPrimaryKf = isSelCurve && std::fabs(ch[i].timeSeconds - graphSelKeyTime_) <= 1e-4;
            const bool isMultiKf = isGraphKeySelected(vc.boneId, kChannels[vc.channelIdx].kind, ch[i].timeSeconds);
            const bool isSelKf = isPrimaryKf || isMultiKf;
            const float r = isSelKf ? 5.8f : 4.4f;
            dl->AddCircleFilled(pt, r, isSelKf ? IM_COL32(255, 225, 70, 255) : curveCol);
            dl->AddCircle(pt, r, isSelKf ? IM_COL32(255, 255, 255, 255) : IM_COL32(18, 20, 26, 255), 12, 1.3f);

            if (gHovered && !clickedSomething && graphDragMode_ == 0 && !graphBoxSelecting_ &&
                std::hypot(io.MousePos.x - pt.x, io.MousePos.y - pt.y) <= 8.5f)
            {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    ImGui::SetWindowFocus();
                    const BoneChannelKind chKind = kChannels[vc.channelIdx].kind;
                    if (io.KeyShift)
                    {
                        if (isMultiKf)
                        {
                            selectedGraphKeys_.erase(
                                std::remove_if(selectedGraphKeys_.begin(),
                                               selectedGraphKeys_.end(),
                                               [&](const GraphKeyRef& gk) {
                                                   return gk.boneId == vc.boneId && gk.channel == chKind &&
                                                          std::fabs(gk.time - ch[i].timeSeconds) <= 1e-4;
                                               }),
                                selectedGraphKeys_.end());
                        }
                        else
                        {
                            selectedGraphKeys_.push_back(GraphKeyRef{vc.boneId, chKind, ch[i].timeSeconds});
                        }
                    }
                    else
                    {
                        if (!isMultiKf)
                        {
                            selectedGraphKeys_.clear();
                            selectedGraphKeys_.push_back(GraphKeyRef{vc.boneId, chKind, ch[i].timeSeconds});
                        }
                        graphDragMode_ = 1;
                        graphDragOrigTime_ = ch[i].timeSeconds;
                        graphDragOrigVal_ = v;
                        graphDragCurTime_ = ch[i].timeSeconds;
                        graphDragCurVal_ = v;
                    }
                    graphHasSelection_ = !selectedGraphKeys_.empty();
                    if (graphHasSelection_)
                    {
                        const GraphKeyRef primary = io.KeyShift ? selectedGraphKeys_.back()
                                                               : GraphKeyRef{vc.boneId, chKind, ch[i].timeSeconds};
                        graphSelBoneId_ = primary.boneId;
                        graphSelChannel_ = primary.channel;
                        graphSelKeyTime_ = primary.time;
                    }
                    Session().SelectBone(vc.boneId);
                    clickedSomething = true;
                }
                else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                {
                    Session().DeleteBoneKeyframe(clipIdx, vc.boneId, kChannels[vc.channelIdx].kind, ch[i].timeSeconds);
                    clickedSomething = true;
                }
            }
        }
    }

    // 空白处左键：拖动则框选曲线关键帧，单击则移动 Playhead
    if (gHovered && !clickedSomething && graphDragMode_ == 0 && !graphBoxSelecting_ &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        ImGui::SetWindowFocus();
        graphBoxSelecting_ = true;
        graphBoxStart_ = io.MousePos;
        graphBoxEnd_ = io.MousePos;
    }
    if (graphBoxSelecting_)
    {
        graphBoxEnd_ = io.MousePos;
        const float x0 = std::min(graphBoxStart_.x, graphBoxEnd_.x);
        const float y0 = std::min(graphBoxStart_.y, graphBoxEnd_.y);
        const float x1 = std::max(graphBoxStart_.x, graphBoxEnd_.x);
        const float y1 = std::max(graphBoxStart_.y, graphBoxEnd_.y);
        const bool isDrag = std::hypot(graphBoxEnd_.x - graphBoxStart_.x, graphBoxEnd_.y - graphBoxStart_.y) >= 4.0f;
        if (isDrag)
        {
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(75, 165, 255, 48));
            dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(110, 200, 255, 235), 0.0f, 0, 1.4f);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            graphBoxSelecting_ = false;
            if (isDrag)
            {
                if (!io.KeyShift)
                {
                    selectedGraphKeys_.clear();
                }
                for (const VisibleCurve& vc : visibleCurves)
                {
                    const float dScale = kChannels[vc.channelIdx].displayScale;
                    const BoneChannelKind chKind = kChannels[vc.channelIdx].kind;
                    for (const AnimationKeyframe& kf : *vc.channel)
                    {
                        const ImVec2 pt = toScreen(kf.timeSeconds, kf.value * dScale);
                        if (pt.x >= x0 && pt.x <= x1 && pt.y >= y0 && pt.y <= y1)
                        {
                            const bool dup = std::any_of(
                                selectedGraphKeys_.begin(), selectedGraphKeys_.end(), [&](const GraphKeyRef& g) {
                                    return g.boneId == vc.boneId && g.channel == chKind &&
                                           std::fabs(g.time - kf.timeSeconds) <= 1e-4;
                                });
                            if (!dup)
                            {
                                selectedGraphKeys_.push_back(GraphKeyRef{vc.boneId, chKind, kf.timeSeconds});
                            }
                        }
                    }
                }
                if (!selectedGraphKeys_.empty())
                {
                    graphHasSelection_ = true;
                    graphSelBoneId_ = selectedGraphKeys_.back().boneId;
                    graphSelChannel_ = selectedGraphKeys_.back().channel;
                    graphSelKeyTime_ = selectedGraphKeys_.back().time;
                }
                else if (!io.KeyShift)
                {
                    graphHasSelection_ = false;
                }
            }
            else
            {
                const auto [mt, _] = fromScreen(io.MousePos);
                currentTimeSeconds_ = SnapTimeToFrame(mt);
                isPlaying_ = false;
                if (Session().Mode() != EditorMode::Animate)
                {
                    SwitchMode(EditorMode::Animate);
                }
                SyncDraftBoneFromSession();
            }
        }
    }

    // 当前时间指示线（Playhead）
    const float playX = toScreen(currentTimeSeconds_, 0.0f).x;
    dl->AddLine(ImVec2(playX, gOrigin.y), ImVec2(playX, gMax.y), ui::kAccentInk, 1.8f);

    dl->PopClipRect();
}

void EditorWindow::DrawUI()
{
    if (!ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1) && !ImGui::IsMouseDown(2))
    {
        aiBridge_.Pump([&](const AiBridgeRequest& request) {
            const auto generation = Session().DocumentGeneration();
            const AiBridgeView view{canvasWidth_, canvasHeight_, timelineFps_, currentTimeSeconds_,
                                    ActiveClipIndex(), lockHostTiming_ ? hostDurationSeconds_ : 0.0, loopPlayback_};
            auto response = HandleAiBridgeRequest(Session(), view, request);
            if (generation != Session().DocumentGeneration())
            {
                ClearTimelineKeySelection();
                statusNotice_ = "已通过 AI 接口修改文档";
                statusIsError_ = false;
            }
            return response;
        });
    }
    HandleShortcuts();

    // 实时播放推进时间线（按真实经过时间步进，支持循环与停尾）
    if (isPlaying_)
    {
        const auto activeClip = ActiveClipIndex();
        if (Session().Mode() != EditorMode::Animate || !activeClip.has_value())
        {
            isPlaying_ = false;
        }
        else
        {
            const auto now = std::chrono::steady_clock::now();
            const double dt = std::clamp(
                std::chrono::duration<double>(now - lastPlayTick_).count(), 0.0, 0.1);
            lastPlayTick_ = now;
            const double dur = Session().Document().animations[*activeClip].durationSeconds;
            currentTimeSeconds_ += dt;
            if (dur > 1e-4)
            {
                if (loopPlayback_)
                {
                    currentTimeSeconds_ = std::fmod(currentTimeSeconds_, dur);
                }
                else if (currentTimeSeconds_ >= dur)
                {
                    currentTimeSeconds_ = dur;
                    isPlaying_ = false;
                }
            }
        }
    }

    if (!transformingBoneDrag_ &&
        (syncedGeneration_ != Session().DocumentGeneration() || lastSyncedMode_ != Session().Mode()))
    {
        lastPrecompId_ = g_lastPrecompId;
    lastPrecompName_ = g_lastPrecompName;
    SyncDraftColorFromSession();
        SyncDraftLayerFromSession();
        SyncDraftBoneFromSession();
    }
    SyncLayerTextures();

    DrawMainMenuBar();

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);

    const ImGuiWindowFlags hostFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                                       ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
    ImGui::Begin("##RigEditorHost", nullptr, hostFlags);
    ImGui::PopStyleVar(3);

    ImVec2 dockspaceSize = ImGui::GetContentRegionAvail();
    const bool showStatus = !statusNotice_.empty() || HasUnsavedChanges();
    if (showStatus)
    {
        dockspaceSize.y = std::max(1.0f, dockspaceSize.y - ImGui::GetTextLineHeightWithSpacing() - 4.0f);
    }
    const ImGuiID dockspaceId = ImGui::GetID("RigEditorDockSpace");
    if (!layoutInitialized_ || resetLayoutRequested_)
    {
        BuildDefaultDockLayout(dockspaceId, dockspaceSize);
        layoutInitialized_ = true;
        resetLayoutRequested_ = false;
    }
    ImGui::DockSpace(dockspaceId, dockspaceSize, ImGuiDockNodeFlags_None);
    if (showStatus)
    {
        ImGui::Separator();
        DrawStatusBar();
    }

    ImGui::End();

    DrawViewportPanel();
    DrawHierarchyPanel();
    DrawWorkspaceModePickerModal();
    DrawMeshTraceDialog();
    if (Session().Selection().kind != SelectionKind::SwayConstraint)
    {
        draftSway_.reset();
    }
    if (Session().Selection().kind != SelectionKind::Bone ||
        !Session().FindPhysicsConstraint(Session().Selection().boneId))
    {
        draftPhysics_.reset();
    }
    if (Session().Selection().kind != SelectionKind::Document &&
        (Session().Selection().kind != SelectionKind::Bone ||
         !Session().FindPhysicsConstraint(Session().Selection().boneId)))
    {
        draftPhysicsGlobals_.reset();
    }
    if (Session().Selection().kind != SelectionKind::Pin ||
        Session().FindPin(Session().Selection().index, Session().Selection().pinId) == nullptr)
    {
        draftPin_.reset();
    }
    if (editingPins_ && editingPinMeshIndex_ >= Session().Document().meshes.size())
    {
        editingPins_ = false;
        paintingPinBrush_ = false;
    }
    DrawInspectorPanel();
    DrawTimelinePanel();

    if (preRenderFinished_.exchange(false, std::memory_order_acquire))
    {
        if (preRenderThread_.joinable())
        {
            preRenderThread_.join();
        }
        cachedInspectGen_ = std::numeric_limits<std::uint64_t>::max();
        if (preRenderFinishedOk_)
        {
            lastPreRenderedHash_ = preRenderTargetHash_;
            // 强制将当前文档同步写回 AE 并刷新版本号，确保关窗后 AE 立即命中新生成的磁盘缓存！
            SaveDocument(true);
            statusNotice_ = preRenderActiveFormat_ == render::FrameCacheFormat::PngSequence
                                ? "已完成 PNG 序列预渲染并同步，AE 渲染将直接读取 PNG 缓存。"
                                : "已完成 LZ4 预渲染并同步，AE 渲染将直接读取磁盘缓存。";
            statusIsError_ = false;
        }
        else if (preRenderCancel_.load(std::memory_order_acquire))
        {
            statusNotice_ = "已取消预渲染。";
            statusIsError_ = false;
        }
        else
        {
            statusNotice_ = preRenderError_.empty() ? "预渲染失败。" : preRenderError_;
            statusIsError_ = true;
        }
    }

    if (openPreRenderModal_)
    {
        ImGui::OpenPopup("预渲染中...");
        openPreRenderModal_ = false;
    }

    if (precompImportFinished_.exchange(false, std::memory_order_acquire))
    {
        std::vector<ImageLayer> importedLayers;
        bool importOk = false;
        std::string err;
        {
            std::lock_guard<std::mutex> lock(precompImportMutex_);
            importOk = precompImportResultOk_;
            importedLayers = std::move(precompImportResultLayers_);
            err = std::move(precompImportResultError_);
        }
        if (importOk)
        {
            PsdApplySummary summary;
            std::vector<LayerId> addedIds;
            const std::string cmdLabel = pendingPrecompUpdateByName_ ? "刷新 AE 预合成图层" : "导入 AE 预合成图层";
            const CommandResult res = Session().ApplyHostLayers(
                std::move(importedLayers), pendingPrecompUpdateByName_, cmdLabel, &summary, &addedIds);
            if (res == CommandResult::Applied)
            {
                lastPrecompId_ = pendingPrecompId_;
                lastPrecompName_ = pendingPrecompName_;
                g_lastPrecompId = pendingPrecompId_;
                g_lastPrecompName = pendingPrecompName_;
                FitViewportToCanvas();
                statusNotice_ = (pendingPrecompName_.empty() ? "预合成" : ("「" + pendingPrecompName_ + "」")) +
                                "：新增 " + std::to_string(summary.addedCount) + " 层，更新 " +
                                std::to_string(summary.updatedCount) + " 层（已包含 AE 效果）";
                statusIsError_ = false;
                SyncDraftLayerFromSession();

                if (!addedIds.empty())
                {
                    int precompW = 0;
                    int precompH = 0;
                    for (const HostPrecompInfo& info : precompListCache_)
                    {
                        if (info.compItemId == pendingPrecompId_)
                        {
                            precompW = info.width;
                            precompH = info.height;
                            break;
                        }
                    }

                    float minX = std::numeric_limits<float>::max();
                    float minY = std::numeric_limits<float>::max();
                    float maxX = std::numeric_limits<float>::lowest();
                    float maxY = std::numeric_limits<float>::lowest();
                    bool anyAddedBounds = false;
                    for (const ImageLayer& layer : Session().Document().layers)
                    {
                        if (std::find(addedIds.begin(), addedIds.end(), layer.id) == addedIds.end() ||
                            layer.width == 0 || layer.height == 0)
                        {
                            continue;
                        }
                        const float x0 = layer.position.x;
                        const float y0 = layer.position.y;
                        const float x1 = x0 + static_cast<float>(layer.width) * std::max(1e-4f, std::fabs(layer.scale.x));
                        const float y1 = y0 + static_cast<float>(layer.height) * std::max(1e-4f, std::fabs(layer.scale.y));
                        minX = std::min(minX, x0);
                        minY = std::min(minY, y0);
                        maxX = std::max(maxX, x1);
                        maxY = std::max(maxY, y1);
                        anyAddedBounds = true;
                    }

                    const int boundsW = anyAddedBounds ? static_cast<int>(std::ceil(std::max(0.0f, maxX - minX))) : 0;
                    const int boundsH = anyAddedBounds ? static_cast<int>(std::ceil(std::max(0.0f, maxY - minY))) : 0;
                    const int importW = std::max(precompW, boundsW);
                    const int importH = std::max(precompH, boundsH);
                    const bool exceedsBounds =
                        anyAddedBounds &&
                        (minX < -1.0f || minY < -1.0f || maxX > static_cast<float>(canvasWidth_) + 1.0f ||
                         maxY > static_cast<float>(canvasHeight_) + 1.0f);

                    if (importW > canvasWidth_ || importH > canvasHeight_ || exceedsBounds)
                    {
                        oversizedIsSpine_ = false;
                        oversizedImportedLayerIds_ = std::move(addedIds);
                        oversizedImportW_ = importW > 0 ? importW : boundsW;
                        oversizedImportH_ = importH > 0 ? importH : boundsH;
                        openFitOversizedModal_ = true;
                    }
                }
            }
            else
            {
                statusNotice_ = "未能写入导入的预合成图层（可能内容与当前一致）。";
                statusIsError_ = (res == CommandResult::Rejected);
            }
        }
        else if (precompImportCancel_.load(std::memory_order_acquire))
        {
            statusNotice_ = "已取消导入 AE 预合成。";
            statusIsError_ = false;
        }
        else
        {
            statusNotice_ = err.empty() ? "导入 AE 预合成失败。" : err;
            statusIsError_ = true;
            OpenDiagnosticReportDialog("PrecompImport", "导入 AE 预合成失败", statusNotice_.c_str(), false);
        }
    }

    if (openPrecompImportModal_)
    {
        ImGui::OpenPopup("正在导入 AE 预合成...");
        openPrecompImportModal_ = false;
    }
    const ImVec2 importModalCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(importModalCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("正在导入 AE 预合成...", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        const int done = precompImportDone_.load(std::memory_order_acquire);
        const int total = precompImportTotal_.load(std::memory_order_acquire);
        std::string currentLayer;
        {
            std::lock_guard<std::mutex> lock(precompImportMutex_);
            currentLayer = precompImportCurrentLayer_;
        }
        ImGui::TextUnformatted("正在从 AE 渲染单个采样帧（默认首帧，不渲染整条时间线）…");
        if (total > 0)
        {
            ImGui::Text("进度：%d / %d 层", std::min(done, total), total);
            const float progress = std::clamp(static_cast<float>(done) / static_cast<float>(total), 0.0f, 1.0f);
            ImGui::ProgressBar(progress, ImVec2(340.0f, 0.0f));
        }
        else
        {
            ImGui::TextUnformatted("正在初始化并扫描预合成图层…");
            ImGui::ProgressBar(0.0f, ImVec2(340.0f, 0.0f));
        }
        if (!currentLayer.empty())
        {
            ImGui::TextDisabled("当前图层：%s", currentLayer.c_str());
        }
        ImGui::Spacing();
        if (!precompImportRunning_.load(std::memory_order_acquire))
        {
            ImGui::CloseCurrentPopup();
        }
        else if (ImGui::Button("取消", ImVec2(110.0f, 0.0f)))
        {
            precompImportCancel_.store(true, std::memory_order_release);
        }
        ImGui::EndPopup();
    }

    if (openPrecompPickerModal_)
    {
        ImGui::OpenPopup("选择 AE 预合成");
        openPrecompPickerModal_ = false;
    }
    const ImVec2 precompModalCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(precompModalCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("选择 AE 预合成", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        if (precompListCache_.empty())
        {
            ImGui::TextWrapped(
                "当前 AE 工程中没有可供导入的其他预合成。\n请先在 AE 项目中新建一个包含素材/效果的预合成后再打开此窗口。");
            if (!precompListDiagnostic_.empty())
            {
                ImGui::Spacing();
                ImGui::TextDisabled("诊断信息: %s", precompListDiagnostic_.c_str());
                ImGui::TextDisabled("日志文件: %%LOCALAPPDATA%%\\AeRig\\precomp_debug.log");
            }
            ImGui::Spacing();
            if (ImGui::Button("关闭", ImVec2(100.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }
        }
        else
        {
            ImGui::TextUnformatted("选择要导入的 AE 预合成（自动逐层读取图层及已添加的效果）：");
            ImGui::BeginChild("##precomp-list", ImVec2(420.0f, 180.0f), true);
            for (std::size_t i = 0; i < precompListCache_.size(); ++i)
            {
                const auto& item = precompListCache_[i];
                char rowLabel[256] = {};
                std::snprintf(rowLabel,
                              sizeof(rowLabel),
                              "%s  (%d x %d, %d 层)##pc_%d",
                              item.name.c_str(),
                              item.width,
                              item.height,
                              item.layerCount,
                              item.compItemId);
                if (ImGui::Selectable(rowLabel, selectedPrecompIndex_ == i))
                {
                    selectedPrecompIndex_ = i;
                }
            }
            ImGui::EndChild();

            ImGui::TextDisabled("说明：仅渲染所选时间点的各层静态图像（默认首帧 0.00s），不会渲染整条时间线。");
            float sampleSec = static_cast<float>(precompImportTimeSeconds_);
            ImGui::SetNextItemWidth(140.0f);
            if (ImGui::DragFloat("采样时间 (秒)", &sampleSec, 0.02f, 0.0f, 3600.0f, "%.2f s"))
            {
                precompImportTimeSeconds_ = std::max(0.0, static_cast<double>(sampleSec));
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("首帧 (0s)"))
            {
                precompImportTimeSeconds_ = 0.0;
            }
            ImGui::SameLine(0.0f, 6.0f);
            if (ImGui::Button("当前时间"))
            {
                precompImportTimeSeconds_ = currentTimeSeconds_;
            }
            ImGui::Checkbox("按同名更新已有图层（保留骨骼与权重）", &precompUpdateByName_);
            ImGui::Spacing();

            if (ImGui::Button("导入并渲染图层", ImVec2(150.0f, 0.0f)))
            {
                if (selectedPrecompIndex_ < precompListCache_.size())
                {
                    const auto chosen = precompListCache_[selectedPrecompIndex_];
                    ImportPrecompById(chosen.compItemId, chosen.name, precompUpdateByName_);
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine(0.0f, 12.0f);
            if (ImGui::Button("取消", ImVec2(100.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    const ImVec2 preModalCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(preModalCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("预渲染中...", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        const std::uint32_t done = preRenderDone_.load(std::memory_order_acquire);
        const std::uint32_t total = std::max<std::uint32_t>(1, preRenderTotal_.load(std::memory_order_acquire));
        const float progress = std::clamp(static_cast<float>(done) / static_cast<float>(total), 0.0f, 1.0f);
        const char* fmtName =
            preRenderActiveFormat_ == render::FrameCacheFormat::PngSequence ? "PNG 序列" : "LZ4";
        ImGui::Text("正在渲染并写入 %s 缓存帧：%u / %u", fmtName, done, total);
        ImGui::ProgressBar(progress, ImVec2(320.0f, 0.0f));
        if (!preRenderRunning_.load(std::memory_order_acquire))
        {
            ImGui::CloseCurrentPopup();
        }
        else if (ImGui::Button("取消", ImVec2(110.0f, 0.0f)))
        {
            preRenderCancel_.store(true, std::memory_order_release);
        }
        ImGui::EndPopup();
    }

    DrawPngExportModal();
    DrawCrashRecoveryModal();

    // 导入图像超过画布尺寸时弹出自适应询问对话框
    if (openFitOversizedModal_)
    {
        ImGui::OpenPopup("导入图像超过画布尺寸");
        openFitOversizedModal_ = false;
    }
    const ImVec2 modalCenter = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(modalCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("导入图像超过画布尺寸", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        if (oversizedIsSpine_)
        {
            ImGui::Text("导入的 Spine 动画尺寸为 %d x %d，超过了当前画布（%d x %d）。",
                        oversizedImportW_,
                        oversizedImportH_,
                        canvasWidth_,
                        canvasHeight_);
            ImGui::TextUnformatted("是否自动将 Spine 骨架等比缩放并居中自适应画布？");
        }
        else
        {
            ImGui::Text("导入的图像尺寸为 %d x %d，超过了当前画布（%d x %d）。",
                        oversizedImportW_,
                        oversizedImportH_,
                        canvasWidth_,
                        canvasHeight_);
            ImGui::TextUnformatted("是否自动将导入的图层等比缩放并居中自适应画布？");
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.30f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.66f, 0.38f, 1.0f));
        if (ImGui::Button("是，自适应画布", ImVec2(148.0f, 0.0f)))
        {
            if (oversizedIsSpine_ && !pendingOversizedSpinePath_.empty())
            {
                SpineImportOptions opts;
                opts.originX = static_cast<float>(canvasWidth_) * 0.5f;
                opts.originY = static_cast<float>(canvasHeight_) * 0.75f;
                opts.autoFitCanvas = true;
                opts.canvasWidth = static_cast<float>(canvasWidth_);
                opts.canvasHeight = static_cast<float>(canvasHeight_);
                SpineImportResult refit = ImportSpineAnyFile(pendingOversizedSpinePath_, opts);
                if (refit.document.has_value())
                {
                    RigDocument& refitDoc = *refit.document;
                    if (refitDoc.activeSkinNames.empty() && refitDoc.skins.size() > 1)
                    {
                        auto countVisual = [](const Skin& sk) -> std::size_t {
                            std::size_t n = 0;
                            for (const SkinEntry& e : sk.entries)
                            {
                                if (e.attachment.layerId != kNoLayer) ++n;
                            }
                            return n;
                        };
                        std::size_t defVisual = 0;
                        if (const Skin* defSk = FindSkin(refitDoc, "default"))
                        {
                            defVisual = countVisual(*defSk);
                        }
                        const Skin* bestSkin = nullptr;
                        std::size_t bestScore = 0;
                        for (const Skin& sk : refitDoc.skins)
                        {
                            if (sk.name == "default") continue;
                            const std::size_t vc = countVisual(sk);
                            const bool isFull = sk.name.rfind("full-skins/", 0) == 0 || sk.name.rfind("full/", 0) == 0;
                            const std::size_t score = vc + (isFull ? 1000u : 0u);
                            if (vc > 0 && score > bestScore)
                            {
                                bestScore = score;
                                bestSkin = &sk;
                            }
                        }
                        if (bestSkin != nullptr && defVisual * 2 < countVisual(*bestSkin))
                        {
                            refitDoc.activeSkinNames.push_back(bestSkin->name);
                        }
                    }
                    const bool hasSpineRig = !refitDoc.slots.empty() || !refitDoc.animations.empty();
                    Session().ReplaceDocumentFromBackup(std::move(refitDoc), "Spine 自适应画布");
                    if (hasSpineRig && Session().Mode() != EditorMode::Animate)
                    {
                        Session().SetMode(EditorMode::Animate);
                    }
                    statusNotice_ = "已将导入的 Spine 动画自适应缩放到画布内";
                    statusIsError_ = false;
                }
            }
            else if (Session().FitLayersToCanvas(oversizedImportedLayerIds_,
                                                 static_cast<float>(canvasWidth_),
                                                 static_cast<float>(canvasHeight_)) == CommandResult::Applied)
            {
                SyncDraftLayerFromSession();
                statusNotice_ = "已将导入图层自适应缩放到画布内";
                statusIsError_ = false;
            }
            oversizedIsSpine_ = false;
            pendingOversizedSpinePath_.clear();
            oversizedImportedLayerIds_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, 12.0f);
        if (ImGui::Button("保持原始尺寸", ImVec2(128.0f, 0.0f)))
        {
            oversizedIsSpine_ = false;
            pendingOversizedSpinePath_.clear();
            oversizedImportedLayerIds_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    DrawSaveCloseActions();
}

void EditorWindow::DrawSaveCloseActions()
{
    constexpr char kConfirmTitle[] = "未保存的修改";
    if (std::exchange(savePending_, false))
    {
        SaveDocument();
    }
    if (std::exchange(closePending_, false))
    {
        if (!HasUnsavedChanges())
        {
            CloseEditor();
            return;
        }
        if (!ImGui::IsPopupOpen(kConfirmTitle))
        {
            ImGui::OpenPopup(kConfirmTitle);
        }
    }

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    if (!ImGui::BeginPopupModal(kConfirmTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return;
    }
    ImGui::TextUnformatted("当前文档有未保存的修改。关闭前要保存吗？");
    ImGui::Spacing();
    if (ui::EmphasisButton("保存并关闭", {}, true) && SaveDocument())
    {
        CloseEditor();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("不保存"))
    {
        CloseEditor();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("取消") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        ImGui::CloseCurrentPopup();
    }
    if (statusIsError_)
    {
        ImGui::TextColored({0.99f, 0.55f, 0.49f, 1}, "%s", statusNotice_.c_str());
    }
    ImGui::EndPopup();
}

LRESULT CALLBACK EditorWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    EditorWindow* self = reinterpret_cast<EditorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE)
    {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<EditorWindow*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    }

    if (self != nullptr)
    {
        return self->HandleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT EditorWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    g_lastMessage.store(msg);

    switch (msg)
    {
    case WM_MOUSEMOVE:
    case WM_NCMOUSEMOVE:
    case WM_PAINT:
    case WM_TIMER:
    case WM_SETCURSOR:
    case WM_NCHITTEST:
    case WM_GETMINMAXINFO:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MOUSEWHEEL:
    case WM_INPUT:
    case WM_CAPTURECHANGED:
    case WM_IME_NOTIFY:
    case WM_IME_SETCONTEXT:
    case WM_IME_REQUEST:
    case WM_IME_CONTROL:
    case WM_IME_COMPOSITION:
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_ENDCOMPOSITION:
    case WM_GETOBJECT:
        break;
    default:
        LogLine("msg 0x%04X wParam=0x%llX", static_cast<unsigned>(msg), static_cast<unsigned long long>(wParam));
        break;
    }

    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
    {
        // 只取首次按下（忽略长按重复），并通过硬件扫描码还原真实物理按键，
        // 避免 Windows 中文输入法把 V/N/W/E/R/F/0 等快捷键拦截成 VK_PROCESSKEY(0xE5)。
        const bool isRepeat = (lParam & (1 << 30)) != 0;
        if (!isRepeat)
        {
            const UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
            UINT vk = static_cast<UINT>(wParam);
            if (vk == VK_PROCESSKEY || vk == 0)
            {
                vk = MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK);
            }
            if (vk != 0)
            {
                pendingScancodeVks_.push_back(vk);
            }
        }
    }

    if (imguiBackendsReady_ && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
    {
        return 1;
    }

    switch (msg)
    {
    case WM_NCCALCSIZE:
        if (wParam && IsZoomed(hwnd))
        {
            auto* rect = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                rect->rgrc[0] = monitor.rcWork;
            }
        }
        return 0;

    case WM_NCHITTEST:
    {
        const POINT screen{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT bounds{};
        GetWindowRect(hwnd, &bounds);
        if (!IsZoomed(hwnd))
        {
            const UINT dpi = GetDpiForWindow(hwnd);
            const LONG edge = std::max<LONG>(4, GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi));
            const bool left = screen.x < bounds.left + edge;
            const bool right = screen.x >= bounds.right - edge;
            const bool top = screen.y < bounds.top + edge;
            const bool bottom = screen.y >= bounds.bottom - edge;
            if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
        }
        POINT client = screen;
        ScreenToClient(hwnd, &client);
        if (client.y >= 0 && client.y < menuHeight_ &&
            client.x >= captionStart_ && client.x < captionEnd_)
        {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_GETMINMAXINFO:
    {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = 740;
        limits->ptMinTrackSize.y = 480;
        return 0;
    }

    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED)
        {
            ResizeSwapChain(LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU)
        {
            return 0;
        }
        break;

    case WM_CLOSE:
        closePending_ = true;
        if (IsIconic(hwnd))
        {
            ShowWindow(hwnd, SW_RESTORE);
        }
        return 0;

    case WM_DESTROY:
        // 绝对不能调用 PostQuitMessage()，避免向 AE 主线程消息队列泄漏 WM_QUIT。
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EditorWindow::Cleanup()
{
    CancelAndJoinPreRender();
    CancelAndJoinPngExport();
    CancelAndWaitPrecompImport();
    ReleaseLayerTextures();
    if (imguiBackendsReady_)
    {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        imguiBackendsReady_ = false;
    }
    if (imguiContextCreated_)
    {
        ImGui::DestroyContext();
        imguiContextCreated_ = false;
    }
    if (renderTargetView_ != nullptr)
    {
        renderTargetView_->Release();
        renderTargetView_ = nullptr;
    }
    if (swapChain_ != nullptr)
    {
        swapChain_->Release();
        swapChain_ = nullptr;
    }
    if (context_ != nullptr)
    {
        context_->Release();
        context_ = nullptr;
    }
    if (device_ != nullptr)
    {
        device_->Release();
        device_ = nullptr;
    }
    if (hwnd_ != nullptr)
    {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    closeRequested_ = false;
}

} // namespace

bool RunDocumentEditor(const DocumentEditorRequest& request,
                       DocumentEditorResult& result,
                       std::wstring& errorMessage)
{
    // 在独立线程里跑编辑器：AE 的 UI 线程处理来自编辑器的宿主 AEGP 调度队列并在空闲时等待结束，
    // 彻底隔离消息队列与 GPU 上下文的同时防止跨线程调 AEGP 导致死锁或项目查询失败。
    struct Context
    {
        const DocumentEditorRequest* request = nullptr;
        DocumentEditorResult* result = nullptr;
        std::wstring* errorMessage = nullptr;
        HostThreadDispatcher* dispatcher = nullptr;
        bool success = false;
    };

    HostThreadDispatcher dispatcher;
    dispatcher.doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    dispatcher.taskReadyEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (dispatcher.doneEvent == nullptr || dispatcher.taskReadyEvent == nullptr)
    {
        if (dispatcher.doneEvent != nullptr)
        {
            CloseHandle(dispatcher.doneEvent);
        }
        if (dispatcher.taskReadyEvent != nullptr)
        {
            CloseHandle(dispatcher.taskReadyEvent);
        }
        errorMessage = L"CreateEventW 失败，无法启动编辑器线程。";
        return false;
    }

    Context context;
    context.request = &request;
    context.result = &result;
    context.errorMessage = &errorMessage;
    context.dispatcher = &dispatcher;

    std::thread worker([&context]() {
        const char* hostMode = context.request->lockHostTiming ? "After Effects" : "Standalone";
        const char* backend = (GetEnvironmentVariableA("AE_RIG_EDITOR_HW", nullptr, 0) > 0) ? "D3D11 Hardware" : "WARP";
        crash::RecordBreadcrumb("Editor", "Start RunDocumentEditor");

        EditorWindow* activeWindow = nullptr;
        const auto guarded = crash::ExecuteWithCrashGuard(
            "EditorThread",
            hostMode,
            [&]() {
                EditorWindow window;
                activeWindow = &window;
                context.success = window.Run(*context.request, *context.result, *context.errorMessage, context.dispatcher);
                activeWindow = nullptr;
            },
            [&]() -> std::optional<RigDocument> {
                if (activeWindow != nullptr)
                {
                    if (auto snap = activeWindow->SnapshotDocumentForBackup(); snap.has_value())
                    {
                        return snap;
                    }
                }
                return context.request->initialDocument;
            },
            [&]() {
                if (activeWindow != nullptr)
                {
                    return activeWindow->BuildDocumentSummary();
                }
                return crash::SummarizeDocument(context.request->initialDocument,
                                                context.request->canvasWidth,
                                                context.request->canvasHeight,
                                                context.request->docTitle);
            },
            backend);

        if (guarded.crashed)
        {
            context.success = false;
            *context.errorMessage = L"RainDoll 编辑器发生未处理崩溃。";
            crash::CrashReportData report = guarded.report;
            if (context.request->autoCloseAfterMs == 0)
            {
                crash::ShowCrashReportDialog(report);
            }
            else
            {
                crash::ExportDiagnosticBundle(report);
            }
        }
        else if (!context.success && !context.errorMessage->empty() && context.request->autoCloseAfterMs == 0)
        {
            const int needed = WideCharToMultiByte(CP_UTF8, 0, context.errorMessage->c_str(), -1, nullptr, 0, nullptr, nullptr);
            std::string utf8Err;
            if (needed > 1)
            {
                utf8Err.resize(static_cast<std::size_t>(needed - 1));
                WideCharToMultiByte(CP_UTF8, 0, context.errorMessage->c_str(), -1, utf8Err.data(), needed, nullptr, nullptr);
            }
            const crash::DocumentSummary summary = crash::SummarizeDocument(
                context.request->initialDocument, context.request->canvasWidth, context.request->canvasHeight,
                context.request->docTitle);
            crash::CrashReportData report =
                crash::BuildErrorReport("EditorStartup", "RainDoll 编辑器启动失败", utf8Err, hostMode, &summary, backend);
            crash::ShowCrashReportDialog(report);
        }
        SetEvent(context.dispatcher->doneEvent);
    });

    HANDLE handles[2] = {dispatcher.doneEvent, dispatcher.taskReadyEvent};
    for (;;)
    {
        const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        for (;;)
        {
            std::function<void()> task;
            {
                std::lock_guard<std::mutex> lock(dispatcher.mutex);
                if (dispatcher.tasks.empty())
                {
                    break;
                }
                task = std::move(dispatcher.tasks.front());
                dispatcher.tasks.pop();
            }
            if (task)
            {
                task();
            }
        }
        if (wait == WAIT_OBJECT_0 || WaitForSingleObject(dispatcher.doneEvent, 0) == WAIT_OBJECT_0)
        {
            break;
        }
    }

    worker.join();
    CloseHandle(dispatcher.doneEvent);
    CloseHandle(dispatcher.taskReadyEvent);
    return context.success;
}

bool RunColorEditor(const EditorRequest& request, EditorResult& result, std::wstring& errorMessage)
{
    DocumentEditorRequest docRequest;
    docRequest.initialDocument.color = ColorRgba{
        request.initialColor.r,
        request.initialColor.g,
        request.initialColor.b,
        request.initialColor.a,
    };
    docRequest.windowTitle = request.windowTitle;
    docRequest.autoCloseAfterMs = request.autoCloseAfterMs;
    docRequest.autoCloseAsApply = request.autoCloseAsApply;
    if (request.autoCloseAsApply)
    {
        docRequest.autoCloseColor = ColorRgba{
            request.autoCloseColor.r,
            request.autoCloseColor.g,
            request.autoCloseColor.b,
            request.autoCloseColor.a,
        };
    }

    DocumentEditorResult docResult;
    const bool ok = RunDocumentEditor(docRequest, docResult, errorMessage);
    result.applied = docResult.applied;
    result.cancelled = docResult.cancelled;
    result.windowShown = docResult.windowShown;
    result.color.r = docResult.document.color.r;
    result.color.g = docResult.document.color.g;
    result.color.b = docResult.document.color.b;
    result.color.a = docResult.document.color.a;
    return ok;
}

} // namespace aerig
