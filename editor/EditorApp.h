#pragma once

// Rig 编辑器窗口（第 2 阶段：停靠式编辑器框架）。
//
// 这一层刻意不包含任何 After Effects SDK 头文件：
//   - 插件（ae/）负责和 AE 打交道、读写 Sequence Data；
//   - 编辑器（editor/）基于 core/ 文档与 DocumentHistory（撤销/重做）运行模态窗口，
//     并将用户编辑后的文档返回给调用方（AE 插件或 tools/standalone 独立程序）。
//
// 实现是「模态」的：调用 RunDocumentEditor() / RunColorEditor() 会阻塞，
// 独立线程运行消息循环，关闭窗口后返回。

#include "RigDocument.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace aerig
{
// 编辑器里使用的颜色（RGBA，范围 0..1；保留给旧接口与测试兼容）。
struct EditorColor
{
    float r = kDefaultColor.r;
    float g = kDefaultColor.g;
    float b = kDefaultColor.b;
    float a = kDefaultColor.a;
};

struct HostPrecompInfo
{
    std::int32_t compItemId = 0;
    std::string name;
    int width = 0;
    int height = 0;
    int layerCount = 0;
};

struct DocumentEditorRequest
{
    RigDocument initialDocument;
    // 窗口标题（宽字符，直接给 Win32 用）。
    const wchar_t* windowTitle = L"RainDoll 编辑器";
    std::string docTitle; // UTF-8 name of the host composition, when available.
    // 目标画布尺寸、帧率与图层时长（在 AE 中打开时自动与 AE 合成帧率、图层时长、当前时间对齐）。
    int canvasWidth = 1920;
    int canvasHeight = 1080;
    double fps = 30.0;
    double hostDurationSeconds = 0.0; // > 0 时表示来自 AE 图层的实际时长
    double initialTimeSeconds = 0.0;  // 打开编辑器时定位到 AE 当前时间点
    bool lockHostTiming = false;      // true 表示在 AE 中运行，帧率与时间线长度跟随 AE 图层
    bool startInAnimationMode = false;
    BoneId initialBoneSelection = kNoBone;
    float fitPadding = 32.0f;

    // 可选：在宿主线程保存快照。失败时保留未保存状态以便重试。
    std::function<bool(RigDocument)> saveDocument;

    // 可选：AE 宿主提供的预合成枚举与按层渲染回调（仅在 AE 效果插件内打开编辑器时注入）。
    std::function<std::vector<HostPrecompInfo>(std::string& outDiagnostic)> listHostPrecomps;
    std::function<bool(std::int32_t compItemId,
                       double timeSeconds,
                       std::vector<ImageLayer>& outLayers,
                       std::string& outError,
                       const std::function<void(int done, int total, const std::string& layerName)>& onProgress,
                       const std::atomic<bool>* cancelFlag)>
        importHostPrecompLayers;

    // ---- 以下字段只用于自动化测试，正常使用保持默认值 ----
    // 大于 0 时：窗口显示指定毫秒后自动关闭。
    int autoCloseAfterMs = 0;
    // 自动关闭前执行保存（否则放弃未保存修改）。
    bool autoCloseAsApply = false;
    // 自动关闭前若提供该颜色，则先通过命令系统修改背景色（供自动化测试使用）。
    std::optional<ColorRgba> autoCloseColor;
};

struct DocumentEditorResult
{
    // 本次打开期间至少成功保存过一次。
    bool applied = false;
    // 关闭时没有成功保存过。
    bool cancelled = false;
    // 窗口是否成功显示并渲染过至少一帧（用于自动测试）。
    bool windowShown = false;
    // 对于未提供宿主回调的调用方，保存后的最新快照。
    RigDocument document;
};

// 打开模态文档编辑器窗口并阻塞到关闭。
// 成功返回 true（包括用户取消）；创建设备/窗口失败返回 false，并在 errorMessage 里给出原因。
bool RunDocumentEditor(const DocumentEditorRequest& request,
                       DocumentEditorResult& result,
                       std::wstring& errorMessage);

// ---- 兼容接口（保留供旧测试调用） ----
struct EditorRequest
{
    EditorColor initialColor;
    const wchar_t* windowTitle = L"RainDoll 编辑器";

    int autoCloseAfterMs = 0;
    bool autoCloseAsApply = false;
    EditorColor autoCloseColor;
};

struct EditorResult
{
    bool applied = false;
    bool cancelled = false;
    bool windowShown = false;
    EditorColor color;
};

bool RunColorEditor(const EditorRequest& request, EditorResult& result, std::wstring& errorMessage);

} // namespace aerig
