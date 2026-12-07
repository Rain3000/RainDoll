// 编辑器窗口冒烟测试（不需要启动 After Effects）。
//
// 直接调用 editor/ 里的 RunColorEditor()，让它打开真正的 Win32 + D3D11 + ImGui
// 窗口，autoCloseAfterMs 到时间后自动关闭，然后检查：
//   - 窗口和 D3D11 设备创建成功；
//   - 至少渲染过一帧（windowShown）。
//
// 运行时屏幕上会短暂闪一个窗口，这是正常的。
// 用法：RigEditorSmoke [自动关闭毫秒数]（默认 1200）

#include "EditorApp.h"

#include <cstdio>
#include <cstdlib>
#include <string>

int main(int argc, char** argv)
{
    aerig::EditorRequest request;
    if (argc > 1)
    {
        request.autoCloseAfterMs = std::atoi(argv[1]);
    }
    else
    {
        request.autoCloseAfterMs = 1200;
    }

    aerig::EditorResult result;
    std::wstring errorMessage;

    const bool opened = aerig::RunColorEditor(request, result, errorMessage);
    if (!opened)
    {
        std::printf("FAIL: editor window failed to open: %ls\n", errorMessage.c_str());
        return 1;
    }

    if (!result.windowShown)
    {
        std::printf("FAIL: editor window never rendered a frame\n");
        return 1;
    }

    std::printf("PASS: editor window opened, rendered and closed (cancelled=%d applied=%d)\n",
                result.cancelled ? 1 : 0,
                result.applied ? 1 : 0);
    return 0;
}
