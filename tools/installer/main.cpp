#include "InstallerCore.h"

#include <windows.h>

#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{

constexpr int kEmbeddedAexResourceId = 201;
constexpr const wchar_t* kInstallerWndClass = L"RainDollSetupWindowClass";

constexpr int kIdTargetCombo = 2001;
constexpr int kIdPathEdit = 2002;
constexpr int kIdBtnBrowse = 2003;
constexpr int kIdBtnRefresh = 2004;
constexpr int kIdStatusText = 2005;
constexpr int kIdAeStatusText = 2006;
constexpr int kIdBtnInstall = 2101;
constexpr int kIdBtnUninstall = 2102;
constexpr int kIdBtnClose = 2103;
constexpr UINT_PTR kAutoCloseTimerId = 1;

constexpr COLORREF kColBg = RGB(33, 34, 36);
constexpr COLORREF kColHeaderBg = RGB(26, 27, 29);
constexpr COLORREF kColEditBg = RGB(42, 44, 46);
constexpr COLORREF kColBorder = RGB(68, 71, 70);
constexpr COLORREF kColText = RGB(236, 236, 229);
constexpr COLORREF kColMuted = RGB(164, 169, 164);
constexpr COLORREF kColAccent = RGB(181, 212, 107);
constexpr COLORREF kColAccentText = RGB(24, 32, 18);
constexpr COLORREF kColWarn = RGB(232, 174, 78);
constexpr COLORREF kColBtnBg = RGB(50, 52, 54);
constexpr COLORREF kColBtnHover = RGB(66, 69, 68);

std::wstring Utf8ToWide(std::string_view utf8)
{
    if (utf8.empty())
    {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
    {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}

std::filesystem::path GetCurrentExePath()
{
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf))
    {
        return {};
    }
    return std::filesystem::path(buf);
}

std::wstring ReadEditText(HWND hwnd)
{
    if (hwnd == nullptr)
    {
        return {};
    }
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0)
    {
        return {};
    }
    std::wstring buf(static_cast<std::size_t>(len + 1), L'\0');
    const int written = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(static_cast<std::size_t>(std::max(0, written)));
    return buf;
}

bool PickFolderDialog(HWND owner, std::filesystem::path& outFolder)
{
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        dialog == nullptr)
    {
        return false;
    }
    DWORD opts = 0;
    dialog->GetOptions(&opts);
    dialog->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(L"选择 After Effects Plug-ins 或 MediaCore 目录");
    bool ok = false;
    if (SUCCEEDED(dialog->Show(owner)))
    {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr)
        {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr)
            {
                outFolder = path;
                CoTaskMemFree(path);
                ok = true;
            }
            item->Release();
        }
    }
    dialog->Release();
    return ok;
}

bool RelaunchElevated(HWND hwnd, const std::wstring& args)
{
    const std::filesystem::path exe = GetCurrentExePath();
    if (exe.empty())
    {
        return false;
    }
    const HINSTANCE res = ShellExecuteW(hwnd, L"runas", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<std::uintptr_t>(res) > 32;
}

struct SetupState
{
    std::vector<aerig::installer::InstallTarget> targets;
    std::vector<std::uint8_t> embeddedAex;
    bool aeRunning = false;
    bool isAdmin = false;
    bool closed = false;

    HWND hwnd = nullptr;
    HWND targetCombo = nullptr;
    HWND pathEdit = nullptr;
    HWND aeStatusText = nullptr;
    HWND statusText = nullptr;
    HWND btnInstall = nullptr;
    HWND btnUninstall = nullptr;

    HFONT fontTitle = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontSmall = nullptr;
    HBRUSH brushBg = nullptr;
    HBRUSH brushEdit = nullptr;

    ~SetupState()
    {
        if (fontTitle)
            DeleteObject(fontTitle);
        if (fontBody)
            DeleteObject(fontBody);
        if (fontSmall)
            DeleteObject(fontSmall);
        if (brushBg)
            DeleteObject(brushBg);
        if (brushEdit)
            DeleteObject(brushEdit);
    }

    void SetStatus(const std::wstring& text)
    {
        if (statusText != nullptr)
        {
            SetWindowTextW(statusText, text.c_str());
        }
    }

    void RefreshAeStatus()
    {
        aeRunning = aerig::installer::IsAfterEffectsRunning();
        if (aeStatusText != nullptr)
        {
            const wchar_t* msg =
                aeRunning
                    ? L"状态：检测到 After Effects 正在运行，请先完全关闭 AE 再点击安装或卸载。"
                    : L"状态：After Effects 未运行，可以安全安装或卸载。";
            SetWindowTextW(aeStatusText, msg);
            InvalidateRect(aeStatusText, nullptr, TRUE);
        }
    }

    void PopulateTargets()
    {
        targets = aerig::installer::DiscoverAeInstallTargets();
        if (targetCombo == nullptr)
        {
            return;
        }
        SendMessageW(targetCombo, CB_RESETCONTENT, 0, 0);
        for (const auto& t : targets)
        {
            std::string display = t.label;
            if (t.alreadyInstalled)
            {
                display += " [已安装]";
            }
            const std::wstring w = Utf8ToWide(display);
            SendMessageW(targetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w.c_str()));
        }
        if (!targets.empty())
        {
            SendMessageW(targetCombo, CB_SETCURSEL, 0, 0);
            SetWindowTextW(pathEdit, targets[0].pluginsRoot.c_str());
        }
        else
        {
            SendMessageW(targetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"未自动检测到 AE，请点击右侧「浏览...」手动选择目录"));
            SendMessageW(targetCombo, CB_SETCURSEL, 0, 0);
        }
    }

    void ExecuteInstall(const std::filesystem::path& targetRoot)
    {
        RefreshAeStatus();
        if (aeRunning)
        {
            SetStatus(L"After Effects 正在运行！请先完全关闭 After Effects，再点击「一键安装 / 更新」。");
            return;
        }
        if (targetRoot.empty())
        {
            SetStatus(L"请先选择一个有效的 After Effects Plug-ins 或 MediaCore 目录。");
            return;
        }
        if (!isAdmin)
        {
            const std::wstring args = L"--auto-install \"" + targetRoot.wstring() + L"\"";
            if (RelaunchElevated(hwnd, args))
            {
                closed = true;
                DestroyWindow(hwnd);
            }
            else
            {
                SetStatus(L"未获得管理员权限，安装已取消。");
            }
            return;
        }

        const auto outcome = aerig::installer::InstallPluginPayload(targetRoot, embeddedAex);
        if (outcome.ok)
        {
            aerig::installer::RegisterWindowsUninstallEntry(GetCurrentExePath(), targetRoot);
            PopulateTargets();
            SetWindowTextW(pathEdit, targetRoot.c_str());
            SetStatus(Utf8ToWide(outcome.message));
        }
        else
        {
            SetStatus(Utf8ToWide(outcome.message));
        }
    }

    void ExecuteUninstall(const std::filesystem::path& targetRoot)
    {
        RefreshAeStatus();
        if (aeRunning)
        {
            SetStatus(L"After Effects 正在运行！请先完全关闭 After Effects，再点击「卸载 RainDoll」。");
            return;
        }
        if (targetRoot.empty())
        {
            SetStatus(L"请先选择要卸载插件的目录。");
            return;
        }
        if (!isAdmin)
        {
            const std::wstring args = L"--auto-uninstall \"" + targetRoot.wstring() + L"\"";
            if (RelaunchElevated(hwnd, args))
            {
                closed = true;
                DestroyWindow(hwnd);
            }
            else
            {
                SetStatus(L"未获得管理员权限，卸载已取消。");
            }
            return;
        }

        const auto outcome = aerig::installer::UninstallPluginFromTarget(targetRoot);
        if (outcome.ok)
        {
            aerig::installer::UnregisterWindowsUninstallEntry();
            PopulateTargets();
            SetWindowTextW(pathEdit, targetRoot.c_str());
            SetStatus(Utf8ToWide(outcome.message));
        }
        else
        {
            SetStatus(Utf8ToWide(outcome.message));
        }
    }
};

void DrawSetupButton(const DRAWITEMSTRUCT* dis, const SetupState* state)
{
    if (dis == nullptr || state == nullptr)
    {
        return;
    }
    const bool isPrimary = (dis->CtlID == kIdBtnInstall);
    const bool isPressed = (dis->itemState & ODS_SELECTED) != 0;

    COLORREF bg = isPrimary ? kColAccent : kColBtnBg;
    COLORREF fg = isPrimary ? kColAccentText : kColText;
    if (isPressed)
    {
        bg = isPrimary ? RGB(154, 184, 86) : kColBtnHover;
    }

    FillRect(dis->hDC, &dis->rcItem, state->brushBg);
    HBRUSH fill = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, isPrimary ? kColAccent : kColBorder);
    HGDIOBJ oldBrush = SelectObject(dis->hDC, fill);
    HGDIOBJ oldPen = SelectObject(dis->hDC, pen);
    RoundRect(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom, 6, 6);
    SelectObject(dis->hDC, oldBrush);
    SelectObject(dis->hDC, oldPen);
    DeleteObject(fill);
    DeleteObject(pen);

    wchar_t text[128]{};
    GetWindowTextW(dis->hwndItem, text, static_cast<int>(std::size(text)));
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, fg);
    HGDIOBJ oldFont = SelectObject(dis->hDC, state->fontBody);
    RECT rc = dis->rcItem;
    DrawTextW(dis->hDC, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dis->hDC, oldFont);
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<SetupState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE)
    {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<SetupState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (state == nullptr)
    {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);

        FillRect(hdc, &client, state->brushBg);

        RECT headerRect = {0, 0, client.right, 88};
        HBRUSH headerBrush = CreateSolidBrush(kColHeaderBg);
        FillRect(hdc, &headerRect, headerBrush);
        DeleteObject(headerBrush);

        HPEN sepPen = CreatePen(PS_SOLID, 1, kColBorder);
        HGDIOBJ oldPen = SelectObject(hdc, sepPen);
        MoveToEx(hdc, 0, 88, nullptr);
        LineTo(hdc, client.right, 88);
        SelectObject(hdc, oldPen);
        DeleteObject(sepPen);

        // 左侧青柠徽标
        HBRUSH badgeBrush = CreateSolidBrush(kColAccent);
        HPEN badgePen = CreatePen(PS_SOLID, 1, kColAccent);
        HGDIOBJ ob = SelectObject(hdc, badgeBrush);
        HGDIOBJ op = SelectObject(hdc, badgePen);
        RoundRect(hdc, 24, 22, 68, 66, 10, 10);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(badgeBrush);
        DeleteObject(badgePen);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, kColAccentText);
        HGDIOBJ oldFont = SelectObject(hdc, state->fontTitle);
        RECT badgeRc = {24, 22, 68, 66};
        DrawTextW(hdc, L"RD", -1, &badgeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SetTextColor(hdc, kColText);
        RECT titleRc = {82, 18, client.right - 20, 46};
        DrawTextW(hdc, L"RainDoll 安装程序  v0.3.1", -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, state->fontSmall);
        SetTextColor(hdc, kColMuted);
        RECT subRc = {82, 48, client.right - 20, 74};
        DrawTextW(hdc, L"After Effects 2D 骨骼与图钉动画插件（Windows x64）", -1, &subRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        SelectObject(hdc, state->fontBody);
        SetTextColor(hdc, kColText);
        RECT lbl1 = {24, 146, client.right - 24, 168};
        DrawTextW(hdc, L"选择安装目标（推荐选择 Adobe 公共 MediaCore，所有 AE 版本共用）", -1, &lbl1, DT_LEFT | DT_SINGLELINE);

        RECT lbl2 = {24, 214, client.right - 24, 236};
        DrawTextW(hdc, L"目标插件目录：", -1, &lbl2, DT_LEFT | DT_SINGLELINE);

        SelectObject(hdc, oldFont);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        SetBkMode(hdc, OPAQUE);
        SetBkColor(hdc, kColBg);
        if (ctrl == state->aeStatusText)
        {
            SetTextColor(hdc, state->aeRunning ? kColWarn : kColAccent);
        }
        else if (ctrl == state->statusText)
        {
            SetTextColor(hdc, kColText);
        }
        else
        {
            SetTextColor(hdc, kColMuted);
        }
        return reinterpret_cast<LRESULT>(state->brushBg);
    }

    case WM_CTLCOLOREDIT:
    {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, kColText);
        SetBkColor(hdc, kColEditBg);
        return reinterpret_cast<LRESULT>(state->brushEdit);
    }

    case WM_DRAWITEM:
    {
        DrawSetupButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), state);
        return TRUE;
    }

    case WM_COMMAND:
    {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if (id == kIdTargetCombo && code == CBN_SELCHANGE)
        {
            const LRESULT idx = SendMessageW(state->targetCombo, CB_GETCURSEL, 0, 0);
            if (idx >= 0 && static_cast<std::size_t>(idx) < state->targets.size())
            {
                SetWindowTextW(state->pathEdit, state->targets[static_cast<std::size_t>(idx)].pluginsRoot.c_str());
            }
            return 0;
        }
        if (code == BN_CLICKED)
        {
            switch (id)
            {
            case kIdBtnRefresh:
                state->RefreshAeStatus();
                state->PopulateTargets();
                state->SetStatus(L"已重新扫描本机 After Effects 目录与运行状态。");
                return 0;
            case kIdBtnBrowse:
            {
                std::filesystem::path picked;
                if (PickFolderDialog(hwnd, picked))
                {
                    SetWindowTextW(state->pathEdit, picked.c_str());
                    state->SetStatus(L"已选择自定义插件目录。");
                }
                return 0;
            }
            case kIdBtnInstall:
                state->ExecuteInstall(std::filesystem::path(ReadEditText(state->pathEdit)));
                return 0;
            case kIdBtnUninstall:
                state->ExecuteUninstall(std::filesystem::path(ReadEditText(state->pathEdit)));
                return 0;
            case kIdBtnClose:
            case IDCANCEL:
                state->closed = true;
                DestroyWindow(hwnd);
                return 0;
            default:
                break;
            }
        }
        break;
    }

    case WM_TIMER:
        if (wParam == kAutoCloseTimerId)
        {
            KillTimer(hwnd, kAutoCloseTimerId);
            state->closed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_CLOSE:
        state->closed = true;
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        state->closed = true;
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int autoCloseMs = 0;
    std::filesystem::path autoInstallDir;
    std::filesystem::path autoUninstallDir;
    bool openForUninstall = false;

    for (int i = 1; i < argc; ++i)
    {
        if (wcscmp(argv[i], L"--autoclose") == 0 && i + 1 < argc)
        {
            autoCloseMs = _wtoi(argv[++i]);
        }
        else if (wcscmp(argv[i], L"--auto-install") == 0 && i + 1 < argc)
        {
            autoInstallDir = argv[++i];
        }
        else if (wcscmp(argv[i], L"--auto-uninstall") == 0 && i + 1 < argc)
        {
            autoUninstallDir = argv[++i];
        }
        else if (wcscmp(argv[i], L"--uninstall") == 0)
        {
            openForUninstall = true;
        }
    }
    if (argv != nullptr)
    {
        LocalFree(argv);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = SetupWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = kInstallerWndClass;
    RegisterClassExW(&wc);

    SetupState state;
    state.isAdmin = aerig::installer::IsRunningAsAdministrator();
    state.embeddedAex = aerig::installer::LoadEmbeddedResourceBytesFromCurrentModule(kEmbeddedAexResourceId);
    state.fontTitle = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    state.fontBody = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    state.fontSmall = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    state.brushBg = CreateSolidBrush(kColBg);
    state.brushEdit = CreateSolidBrush(kColEditBg);

    constexpr int kWinW = 620;
    constexpr int kWinH = 420;
    const int posX = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - kWinW) / 2);
    const int posY = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - kWinH) / 2);

    state.hwnd = CreateWindowExW(0,
                                 kInstallerWndClass,
                                 L"RainDoll 安装程序",
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                                 posX,
                                 posY,
                                 kWinW,
                                 kWinH,
                                 nullptr,
                                 nullptr,
                                 hInst,
                                 &state);
    if (state.hwnd == nullptr)
    {
        CoUninitialize();
        return 1;
    }

    const BOOL darkMode = TRUE;
    DwmSetWindowAttribute(state.hwnd, 20, &darkMode, sizeof(darkMode));

    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int cw = client.right - client.left;

    auto setFont = [](HWND h, HFONT f) {
        if (h != nullptr && f != nullptr)
        {
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
        }
    };

    state.aeStatusText = CreateWindowExW(0,
                                         L"STATIC",
                                         L"",
                                         WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                                         24,
                                         106,
                                         cw - 146,
                                         24,
                                         state.hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAeStatusText)),
                                         hInst,
                                         nullptr);
    setFont(state.aeStatusText, state.fontSmall);

    HWND btnRefresh = CreateWindowExW(0,
                                      L"BUTTON",
                                      L"重新检测",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                      cw - 24 - 92,
                                      100,
                                      92,
                                      30,
                                      state.hwnd,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnRefresh)),
                                      hInst,
                                      nullptr);
    (void)btnRefresh;

    state.targetCombo = CreateWindowExW(0,
                                        L"COMBOBOX",
                                        L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                        24,
                                        172,
                                        cw - 48,
                                        220,
                                        state.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTargetCombo)),
                                        hInst,
                                        nullptr);
    setFont(state.targetCombo, state.fontBody);

    state.pathEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                     L"EDIT",
                                     L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                     24,
                                     240,
                                     cw - 146,
                                     28,
                                     state.hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPathEdit)),
                                     hInst,
                                     nullptr);
    setFont(state.pathEdit, state.fontBody);

    CreateWindowExW(0,
                    L"BUTTON",
                    L"浏览...",
                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                    cw - 24 - 92,
                    239,
                    92,
                    30,
                    state.hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnBrowse)),
                    hInst,
                    nullptr);

    state.statusText = CreateWindowExW(0,
                                       L"STATIC",
                                       L"提示：安装时将自动清理旧版 Rig.aex，防止 After Effects 重复加载。",
                                       WS_CHILD | WS_VISIBLE | SS_LEFT,
                                       24,
                                       282,
                                       cw - 48,
                                       38,
                                       state.hwnd,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatusText)),
                                       hInst,
                                       nullptr);
    setFont(state.statusText, state.fontSmall);

    const int btnY = 330;
    const int btnH = 36;
    state.btnInstall = CreateWindowExW(0,
                                       L"BUTTON",
                                       L"一键安装 / 更新",
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                       24,
                                       btnY,
                                       156,
                                       btnH,
                                       state.hwnd,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnInstall)),
                                       hInst,
                                       nullptr);

    state.btnUninstall = CreateWindowExW(0,
                                         L"BUTTON",
                                         L"卸载 RainDoll",
                                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                         192,
                                         btnY,
                                         130,
                                         btnH,
                                         state.hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnUninstall)),
                                         hInst,
                                         nullptr);

    CreateWindowExW(0,
                    L"BUTTON",
                    L"关闭",
                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                    cw - 24 - 88,
                    btnY,
                    88,
                    btnH,
                    state.hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnClose)),
                    hInst,
                    nullptr);

    state.RefreshAeStatus();
    state.PopulateTargets();

    if (openForUninstall)
    {
        const auto regRoot = aerig::installer::ReadRegisteredInstallRoot();
        if (!regRoot.empty())
        {
            SetWindowTextW(state.pathEdit, regRoot.c_str());
        }
        state.SetStatus(L"请确认下方目录后，点击「卸载 RainDoll」完成卸载。");
    }

    ShowWindow(state.hwnd, SW_SHOW);
    UpdateWindow(state.hwnd);

    if (!autoInstallDir.empty())
    {
        SetWindowTextW(state.pathEdit, autoInstallDir.c_str());
        state.ExecuteInstall(autoInstallDir);
    }
    else if (!autoUninstallDir.empty())
    {
        SetWindowTextW(state.pathEdit, autoUninstallDir.c_str());
        state.ExecuteUninstall(autoUninstallDir);
    }

    if (autoCloseMs > 0)
    {
        SetTimer(state.hwnd, kAutoCloseTimerId, static_cast<UINT>(autoCloseMs), nullptr);
    }

    MSG msg{};
    while (!state.closed && IsWindow(state.hwnd))
    {
        const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret <= 0)
        {
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
        {
            state.closed = true;
            DestroyWindow(state.hwnd);
            break;
        }
        if (!IsDialogMessageW(state.hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    CoUninitialize();
    return 0;
}
