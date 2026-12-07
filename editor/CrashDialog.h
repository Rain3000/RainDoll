#pragma once

// RainDoll 独立原生 Win32 崩溃与错误弹窗（类似 AE / PS Crash Reporter）。
//
// 刻意不依赖 D3D11 / ImGui / AE SDK：
//   - 即使 GPU 设备或 ImGui 本身崩溃/初始化失败，弹窗依然可以可靠显示；
//   - 绝不向宿主线程残留 WM_QUIT 消息。

#include "CrashReporter.h"

#include <string>

namespace aerig::crash
{

struct CrashDialogOptions
{
    void* ownerHwnd = nullptr; // 可选父窗口 HWND
    int autoCloseAfterMs = 0;  // 仅自动化测试用；>0 时显示后自动关闭
    UploadConfig uploadConfigOverride;
    bool useUploadConfigOverride = false;
};

struct CrashDialogResult
{
    bool shown = false;
    bool sentOnline = false;
    bool exportedBundle = false;
    bool copiedSummary = false;
    std::string exportedZipPath;
};

// 显示模态崩溃/报错弹窗并等待用户关闭。
// 若环境变量 RAINDOLL_DISABLE_CRASH_DIALOG=1 则直接跳过弹窗并返回 shown=false。
CrashDialogResult ShowCrashReportDialog(CrashReportData& report, const CrashDialogOptions& options = {});

} // namespace aerig::crash
