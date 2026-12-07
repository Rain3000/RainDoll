#include "CrashDialog.h"

#include <windows.h>

#include <commdlg.h>
#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

namespace aerig::crash
{
namespace
{

constexpr const wchar_t* kCrashDialogClass = L"RainDollCrashReportDialogClass";

constexpr int kIdDescEdit = 1001;
constexpr int kIdContactEdit = 1002;
constexpr int kIdChkLogs = 1003;
constexpr int kIdChkDump = 1004;
constexpr int kIdDetailsEdit = 1005;
constexpr int kIdStatusLabel = 1006;
constexpr int kIdBtnSend = 1101;
constexpr int kIdBtnExport = 1102;
constexpr int kIdBtnCopy = 1103;
constexpr int kIdBtnOpenBackup = 1104;
constexpr int kIdBtnClose = 1105;

constexpr UINT kMsgUploadComplete = WM_APP + 42;
constexpr UINT_PTR kAutoCloseTimerId = 1;

// RainDoll 深石墨 + 青柠绿配色
constexpr COLORREF kColBg = RGB(33, 34, 36);
constexpr COLORREF kColHeaderBg = RGB(26, 27, 29);
constexpr COLORREF kColEditBg = RGB(42, 44, 46);
constexpr COLORREF kColBorder = RGB(68, 71, 70);
constexpr COLORREF kColText = RGB(236, 236, 229);
constexpr COLORREF kColMuted = RGB(164, 169, 164);
constexpr COLORREF kColAccent = RGB(181, 212, 107);
constexpr COLORREF kColAccentText = RGB(24, 32, 18);
constexpr COLORREF kColCrashRed = RGB(224, 96, 86);
constexpr COLORREF kColErrorAmber = RGB(232, 174, 78);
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

std::string WideToUtf8(std::wstring_view wide)
{
    if (wide.empty())
    {
        return {};
    }
    const int needed =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
    {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

std::string ReadWindowTextUtf8(HWND hwnd)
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
    return WideToUtf8(buf);
}

int GetEnvInt(const wchar_t* name, int fallback)
{
    wchar_t buf[64]{};
    const DWORD len = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf))
    {
        return fallback;
    }
    return _wtoi(buf);
}

struct DialogState
{
    CrashReportData* report = nullptr;
    UploadConfig uploadConfig;
    CrashDialogResult result;

    HWND hwnd = nullptr;
    HWND descEdit = nullptr;
    HWND contactEdit = nullptr;
    HWND chkLogs = nullptr;
    HWND chkDump = nullptr;
    HWND detailsEdit = nullptr;
    HWND statusLabel = nullptr;
    HWND btnSend = nullptr;
    HWND btnExport = nullptr;
    HWND btnCopy = nullptr;
    HWND btnOpenBackup = nullptr;
    HWND btnClose = nullptr;

    HFONT fontTitle = nullptr;
    HFONT fontBody = nullptr;
    HFONT fontSmall = nullptr;
    HFONT fontMono = nullptr;
    HBRUSH brushBg = nullptr;
    HBRUSH brushEdit = nullptr;
    HBRUSH brushBtn = nullptr;
    HBRUSH brushAccent = nullptr;

    bool closed = false;
    bool uploading = false;
    std::thread uploadThread;
    UploadResult pendingUploadResult;

    ~DialogState()
    {
        if (uploadThread.joinable())
        {
            uploadThread.join();
        }
        if (fontTitle)
            DeleteObject(fontTitle);
        if (fontBody)
            DeleteObject(fontBody);
        if (fontSmall)
            DeleteObject(fontSmall);
        if (fontMono)
            DeleteObject(fontMono);
        if (brushBg)
            DeleteObject(brushBg);
        if (brushEdit)
            DeleteObject(brushEdit);
        if (brushBtn)
            DeleteObject(brushBtn);
        if (brushAccent)
            DeleteObject(brushAccent);
    }

    void SyncInputsToReport()
    {
        if (report == nullptr)
        {
            return;
        }
        report->userDescription = ReadWindowTextUtf8(descEdit);
        report->userContact = ReadWindowTextUtf8(contactEdit);
        if (chkLogs != nullptr)
        {
            report->includeLogs = (SendMessageW(chkLogs, BM_GETCHECK, 0, 0) == BST_CHECKED);
        }
        if (chkDump != nullptr)
        {
            report->includeDump = (SendMessageW(chkDump, BM_GETCHECK, 0, 0) == BST_CHECKED);
        }
    }

    void RefreshDetailsPreview()
    {
        if (report == nullptr || detailsEdit == nullptr)
        {
            return;
        }
        SyncInputsToReport();
        const std::wstring text = Utf8ToWide(FormatReportSummaryText(*report));
        SetWindowTextW(detailsEdit, text.c_str());
    }

    void SetStatus(const std::wstring& msg)
    {
        if (statusLabel != nullptr)
        {
            SetWindowTextW(statusLabel, msg.c_str());
        }
    }

    void HandleCopySummary()
    {
        SyncInputsToReport();
        if (CopyUtf8ToClipboard(FormatReportSummaryText(*report)))
        {
            result.copiedSummary = true;
            SetStatus(L"已将完整错误摘要复制到剪贴板，可直接粘贴发给开发者。");
        }
        else
        {
            SetStatus(L"复制失败：剪贴板当前被其他程序占用。");
        }
    }

    void HandleExportBundle(bool promptSavePath)
    {
        SyncInputsToReport();
        std::filesystem::path targetZip;
        if (promptSavePath)
        {
            wchar_t fileBuf[MAX_PATH]{};
            const std::wstring defName = Utf8ToWide(report->reportId + ".zip");
            wcsncpy_s(fileBuf, defName.c_str(), _TRUNCATE);

            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"RainDoll 诊断包 (*.zip)\0*.zip\0所有文件 (*.*)\0*.*\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
            ofn.lpstrDefExt = L"zip";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            ofn.lpstrTitle = L"保存 RainDoll 诊断包";
            if (!GetSaveFileNameW(&ofn))
            {
                return;
            }
            targetZip = fileBuf;
        }

        const ExportBundleResult exp = ExportDiagnosticBundle(*report, targetZip);
        if (exp.ok)
        {
            result.exportedBundle = true;
            result.exportedZipPath = WideToUtf8(exp.zipPath.wstring());
            RevealFileInExplorer(exp.zipPath);
            if (promptSavePath)
            {
                SetStatus(L"诊断包已保存并打开所在文件夹，可直接将该 .zip 发给开发者。");
            }
            else
            {
                SetStatus(L"暂未配置在线服务器，已自动打包诊断包 (.zip) 并打开文件夹，可直接发给开发者。");
            }
        }
        else
        {
            SetStatus(L"导出诊断包失败：" + Utf8ToWide(exp.errorMessage));
        }
    }

    void HandleSendReport()
    {
        if (uploading)
        {
            return;
        }
        SyncInputsToReport();

        if (uploadConfig.endpointUrl.empty())
        {
            // 未配置在线接收端时，自动导出本地 .zip 并打开文件夹
            HandleExportBundle(false);
            return;
        }

        uploading = true;
        EnableWindow(btnSend, FALSE);
        SetWindowTextW(btnSend, L"正在发送...");
        SetStatus(L"正在将诊断报告发送给开发者，请稍候...");

        if (uploadThread.joinable())
        {
            uploadThread.join();
        }
        const CrashReportData snapshot = *report;
        const UploadConfig cfg = uploadConfig;
        HWND targetHwnd = hwnd;
        uploadThread = std::thread([this, snapshot, cfg, targetHwnd]() {
            pendingUploadResult = UploadCrashReport(snapshot, cfg);
            PostMessageW(targetHwnd, kMsgUploadComplete, 0, 0);
        });
    }
};

void DrawOwnerButton(const DRAWITEMSTRUCT* dis, const DialogState* state)
{
    if (dis == nullptr || state == nullptr)
    {
        return;
    }
    const bool isPrimary = (dis->CtlID == kIdBtnSend);
    const bool isPressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool isDisabled = (dis->itemState & ODS_DISABLED) != 0;

    COLORREF bg = isPrimary ? kColAccent : kColBtnBg;
    COLORREF fg = isPrimary ? kColAccentText : kColText;
    if (isDisabled)
    {
        bg = RGB(44, 46, 46);
        fg = kColMuted;
    }
    else if (isPressed)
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

LRESULT CALLBACK CrashDialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE)
    {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<DialogState*>(cs->lpCreateParams);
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

        // 主背景
        FillRect(hdc, &client, state->brushBg);

        // 顶部深色标题带
        RECT headerRect = {0, 0, client.right, 84};
        HBRUSH headerBrush = CreateSolidBrush(kColHeaderBg);
        FillRect(hdc, &headerRect, headerBrush);
        DeleteObject(headerBrush);

        // 标题带底部分割线
        HPEN sepPen = CreatePen(PS_SOLID, 1, kColBorder);
        HGDIOBJ oldPen = SelectObject(hdc, sepPen);
        MoveToEx(hdc, 0, 84, nullptr);
        LineTo(hdc, client.right, 84);
        SelectObject(hdc, oldPen);
        DeleteObject(sepPen);

        // 左侧警告圆形图标
        const bool isCrash = (state->report != nullptr && state->report->severity == ReportSeverity::Crash);
        const COLORREF badgeCol = isCrash ? kColCrashRed : kColErrorAmber;
        HBRUSH badgeBrush = CreateSolidBrush(badgeCol);
        HPEN badgePen = CreatePen(PS_SOLID, 1, badgeCol);
        HGDIOBJ ob = SelectObject(hdc, badgeBrush);
        HGDIOBJ op = SelectObject(hdc, badgePen);
        Ellipse(hdc, 22, 20, 62, 60);
        SelectObject(hdc, ob);
        SelectObject(hdc, op);
        DeleteObject(badgeBrush);
        DeleteObject(badgePen);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        HGDIOBJ oldFont = SelectObject(hdc, state->fontTitle);
        RECT exclRect = {22, 20, 62, 60};
        DrawTextW(hdc, L"!", -1, &exclRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        // 主标题与副标题
        const std::wstring titleW =
            (state->report != nullptr && !state->report->title.empty())
                ? Utf8ToWide(state->report->title)
                : (isCrash ? L"RainDoll 遇到意外崩溃" : L"RainDoll 发生错误");
        SetTextColor(hdc, kColText);
        RECT titleRect = {76, 16, client.right - 20, 44};
        DrawTextW(hdc, titleW.c_str(), -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        std::wstring subtitleW;
        if (state->report != nullptr && !state->report->backupDocumentPath.empty())
        {
            subtitleW = L"已自动保存当前文档的紧急备份。您可以发送或导出诊断包帮助开发者快速修复。";
        }
        else if (isCrash)
        {
            subtitleW = L"RainDoll 已拦截此次异常并收集了诊断信息（默认不包含您的 PSD/原图素材）。";
        }
        else
        {
            subtitleW = L"您可以查看下方错误详情，并将诊断包或摘要发送给开发者排查。";
        }
        SelectObject(hdc, state->fontSmall);
        SetTextColor(hdc, kColMuted);
        RECT subRect = {76, 46, client.right - 20, 74};
        DrawTextW(hdc, subtitleW.c_str(), -1, &subRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // 表单区块标签
        SetTextColor(hdc, kColText);
        SelectObject(hdc, state->fontBody);
        RECT lbl1 = {22, 96, client.right - 22, 116};
        DrawTextW(hdc, L"发生问题前你在做什么？（选填，有助于复现）", -1, &lbl1, DT_LEFT | DT_SINGLELINE);

        RECT lbl2 = {22, 192, client.right - 22, 212};
        DrawTextW(hdc, L"联系方式（选填，邮箱 / QQ / 微信，方便开发者回复）", -1, &lbl2, DT_LEFT | DT_SINGLELINE);

        RECT lbl3 = {22, 286, client.right - 22, 306};
        DrawTextW(hdc, L"技术详情预览（以下信息将写入诊断包，不含原图）", -1, &lbl3, DT_LEFT | DT_SINGLELINE);

        SelectObject(hdc, oldFont);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLORSTATIC:
    {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        SetBkMode(hdc, OPAQUE);
        if (ctrl == state->detailsEdit)
        {
            SetTextColor(hdc, kColMuted);
            SetBkColor(hdc, kColEditBg);
            return reinterpret_cast<LRESULT>(state->brushEdit);
        }
        if (ctrl == state->statusLabel)
        {
            SetTextColor(hdc, kColAccent);
            SetBkColor(hdc, kColBg);
            return reinterpret_cast<LRESULT>(state->brushBg);
        }
        SetTextColor(hdc, kColText);
        SetBkColor(hdc, kColBg);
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
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        DrawOwnerButton(dis, state);
        return TRUE;
    }

    case WM_COMMAND:
    {
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if (code == BN_CLICKED)
        {
            switch (id)
            {
            case kIdBtnSend:
                state->HandleSendReport();
                return 0;
            case kIdBtnExport:
                state->HandleExportBundle(true);
                return 0;
            case kIdBtnCopy:
                state->HandleCopySummary();
                return 0;
            case kIdBtnOpenBackup:
                if (state->report != nullptr && !state->report->backupDocumentPath.empty())
                {
                    RevealFileInExplorer(std::filesystem::path(Utf8ToWide(state->report->backupDocumentPath)));
                }
                return 0;
            case kIdBtnClose:
            case IDCANCEL:
                state->closed = true;
                DestroyWindow(hwnd);
                return 0;
            case kIdChkLogs:
            case kIdChkDump:
                state->RefreshDetailsPreview();
                return 0;
            default:
                break;
            }
        }
        else if (code == EN_CHANGE && (id == kIdDescEdit || id == kIdContactEdit))
        {
            state->RefreshDetailsPreview();
            return 0;
        }
        break;
    }

    case kMsgUploadComplete:
    {
        state->uploading = false;
        EnableWindow(state->btnSend, TRUE);
        SetWindowTextW(state->btnSend, L"发送报告");
        if (state->pendingUploadResult.ok)
        {
            state->result.sentOnline = true;
            state->SetStatus(Utf8ToWide(state->pendingUploadResult.message));
        }
        else
        {
            state->SetStatus(Utf8ToWide(state->pendingUploadResult.message));
        }
        return 0;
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
        // 严禁调用 PostQuitMessage(0)，防止向 AE 宿主线程泄漏 WM_QUIT！
        state->closed = true;
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

CrashDialogResult ShowCrashReportDialog(CrashReportData& report, const CrashDialogOptions& options)
{
    CrashDialogResult emptyResult;
    if (GetEnvInt(L"RAINDOLL_DISABLE_CRASH_DIALOG", 0) != 0)
    {
        return emptyResult;
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = CrashDialogWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kCrashDialogClass;
    RegisterClassExW(&wc);

    DialogState state;
    state.report = &report;
    state.uploadConfig = options.useUploadConfigOverride ? options.uploadConfigOverride : LoadUploadConfig();

    state.fontTitle = CreateFontW(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    state.fontBody = CreateFontW(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    state.fontSmall = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    state.fontMono = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    state.brushBg = CreateSolidBrush(kColBg);
    state.brushEdit = CreateSolidBrush(kColEditBg);
    state.brushBtn = CreateSolidBrush(kColBtnBg);
    state.brushAccent = CreateSolidBrush(kColAccent);

    constexpr int kWinW = 680;
    constexpr int kWinH = 600;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int posX = std::max(0, (screenW - kWinW) / 2);
    const int posY = std::max(0, (screenH - kWinH) / 2);

    const wchar_t* caption =
        (report.severity == ReportSeverity::Crash) ? L"RainDoll 崩溃报告" : L"RainDoll 错误报告";

    HWND owner = static_cast<HWND>(options.ownerHwnd);
    state.hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
                                 kCrashDialogClass,
                                 caption,
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                 posX,
                                 posY,
                                 kWinW,
                                 kWinH,
                                 owner,
                                 nullptr,
                                 hInst,
                                 &state);
    if (state.hwnd == nullptr)
    {
        return emptyResult;
    }

    // 启用 Windows 10/11 深色标题栏
    const BOOL darkMode = TRUE;
    DwmSetWindowAttribute(state.hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkMode, sizeof(darkMode));

    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int cw = client.right - client.left;

    auto setFont = [](HWND h, HFONT f) {
        if (h != nullptr && f != nullptr)
        {
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
        }
    };

    // 用户描述多行输入框
    state.descEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                     L"EDIT",
                                     Utf8ToWide(report.userDescription).c_str(),
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL |
                                         ES_WANTRETURN,
                                     22,
                                     120,
                                     cw - 44,
                                     62,
                                     state.hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDescEdit)),
                                     hInst,
                                     nullptr);
    setFont(state.descEdit, state.fontBody);

    // 联系方式输入框
    state.contactEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                        L"EDIT",
                                        Utf8ToWide(report.userContact).c_str(),
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                        22,
                                        216,
                                        cw - 44,
                                        26,
                                        state.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdContactEdit)),
                                        hInst,
                                        nullptr);
    setFont(state.contactEdit, state.fontBody);

    // 复选框
    state.chkLogs = CreateWindowExW(0,
                                    L"BUTTON",
                                    L"包含运行日志与操作记录",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                    22,
                                    252,
                                    220,
                                    24,
                                    state.hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkLogs)),
                                    hInst,
                                    nullptr);
    setFont(state.chkLogs, state.fontSmall);
    SendMessageW(state.chkLogs, BM_SETCHECK, report.includeLogs ? BST_CHECKED : BST_UNCHECKED, 0);

    if (!report.minidumpPath.empty())
    {
        state.chkDump = CreateWindowExW(0,
                                        L"BUTTON",
                                        L"包含崩溃堆栈文件 (.dmp)",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                        252,
                                        252,
                                        220,
                                        24,
                                        state.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkDump)),
                                        hInst,
                                        nullptr);
        setFont(state.chkDump, state.fontSmall);
        SendMessageW(state.chkDump, BM_SETCHECK, report.includeDump ? BST_CHECKED : BST_UNCHECKED, 0);
    }

    // 技术详情只读文本框
    state.detailsEdit = CreateWindowExW(WS_EX_CLIENTEDGE,
                                        L"EDIT",
                                        L"",
                                        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
                                            ES_AUTOVSCROLL | ES_AUTOHSCROLL,
                                        22,
                                        310,
                                        cw - 44,
                                        158,
                                        state.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdDetailsEdit)),
                                        hInst,
                                        nullptr);
    setFont(state.detailsEdit, state.fontMono);
    state.RefreshDetailsPreview();

    // 状态提示条
    const std::wstring initialStatus =
        state.uploadConfig.endpointUrl.empty()
            ? L"提示：当前为离线/本地打包模式，点击「发送报告」或「导出诊断包」可生成 .zip 发给开发者。"
            : L"提示：点击「发送报告」将通过加密连接发送给开发者，也可导出本地 .zip 备份。";
    state.statusLabel = CreateWindowExW(0,
                                        L"STATIC",
                                        initialStatus.c_str(),
                                        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
                                        22,
                                        478,
                                        cw - 44,
                                        22,
                                        state.hwnd,
                                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatusLabel)),
                                        hInst,
                                        nullptr);
    setFont(state.statusLabel, state.fontSmall);

    // 底部操作按钮行
    const int btnY = 510;
    const int btnH = 34;

    state.btnSend = CreateWindowExW(0,
                                    L"BUTTON",
                                    L"发送报告",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                    22,
                                    btnY,
                                    118,
                                    btnH,
                                    state.hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnSend)),
                                    hInst,
                                    nullptr);

    state.btnExport = CreateWindowExW(0,
                                      L"BUTTON",
                                      L"导出诊断包 (.zip)",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                      150,
                                      btnY,
                                      146,
                                      btnH,
                                      state.hwnd,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnExport)),
                                      hInst,
                                      nullptr);

    state.btnCopy = CreateWindowExW(0,
                                    L"BUTTON",
                                    L"复制错误摘要",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                    306,
                                    btnY,
                                    118,
                                    btnH,
                                    state.hwnd,
                                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCopy)),
                                    hInst,
                                    nullptr);

    if (!report.backupDocumentPath.empty())
    {
        state.btnOpenBackup = CreateWindowExW(0,
                                              L"BUTTON",
                                              L"打开备份",
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                              434,
                                              btnY,
                                              96,
                                              btnH,
                                              state.hwnd,
                                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenBackup)),
                                              hInst,
                                              nullptr);
    }

    state.btnClose = CreateWindowExW(0,
                                     L"BUTTON",
                                     L"关闭",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                     cw - 22 - 86,
                                     btnY,
                                     86,
                                     btnH,
                                     state.hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnClose)),
                                     hInst,
                                     nullptr);

    ShowWindow(state.hwnd, SW_SHOW);
    UpdateWindow(state.hwnd);
    SetForegroundWindow(state.hwnd);
    state.result.shown = true;

    const int autoCloseMs =
        options.autoCloseAfterMs > 0 ? options.autoCloseAfterMs : GetEnvInt(L"RAINDOLL_CRASH_DIALOG_AUTOCLOSE_MS", 0);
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

    if (state.uploadThread.joinable())
    {
        state.uploadThread.join();
    }
    return state.result;
}

} // namespace aerig::crash
