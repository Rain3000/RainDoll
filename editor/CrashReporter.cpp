#include "CrashReporter.h"

#include "DocumentSerialization.h"
#include "nlohmann/json.hpp"

#if __has_include("CrashReporterDefaults.local.h")
#include "CrashReporterDefaults.local.h"
#endif

#include <windows.h>

#include <bcrypt.h>
#include <dbghelp.h>
#include <dxgi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <random>
#include <sstream>

namespace aerig::crash
{
namespace
{

constexpr const char* kRainDollVersionString = "RainDoll 0.3.0 (build 1)";
constexpr std::size_t kMaxBreadcrumbs = 64;
constexpr std::size_t kMaxEditorLogTailBytes = 12 * 1024;

std::mutex g_breadcrumbMutex;
std::deque<std::string> g_breadcrumbs;

std::mutex g_dbgHelpMutex;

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

std::string GetEnvUtf8(const wchar_t* name)
{
    if (name == nullptr)
    {
        return {};
    }
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0)
    {
        return {};
    }
    std::wstring buf(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0)
    {
        return {};
    }
    buf.resize(written);
    return WideToUtf8(buf);
}

std::string FormatUtcNowIso()
{
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[64]{};
    std::snprintf(buf,
                  sizeof(buf),
                  "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                  st.wYear,
                  st.wMonth,
                  st.wDay,
                  st.wHour,
                  st.wMinute,
                  st.wSecond,
                  st.wMilliseconds);
    return buf;
}

std::string FormatLocalTimeShort()
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::filesystem::path GetLocalAppDataRainDollDir()
{
    PWSTR knownPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &knownPath)) && knownPath != nullptr)
    {
        std::filesystem::path dir(knownPath);
        CoTaskMemFree(knownPath);
        return dir / L"RainDoll";
    }
    wchar_t tempPath[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, tempPath);
    if (len > 0 && len < MAX_PATH)
    {
        return std::filesystem::path(tempPath) / L"RainDoll";
    }
    return std::filesystem::current_path() / L"RainDoll";
}

std::string QueryWindowsVersion()
{
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr)
    {
        const auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn != nullptr)
        {
            OSVERSIONINFOEXW info{};
            info.dwOSVersionInfoSize = sizeof(info);
            if (fn(&info) == 0)
            {
                const char* family = "Windows";
                if (info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000)
                {
                    family = "Windows 11";
                }
                else if (info.dwMajorVersion == 10)
                {
                    family = "Windows 10";
                }
                char buf[96]{};
                std::snprintf(buf,
                              sizeof(buf),
                              "%s (%lu.%lu.%lu x64)",
                              family,
                              static_cast<unsigned long>(info.dwMajorVersion),
                              static_cast<unsigned long>(info.dwMinorVersion),
                              static_cast<unsigned long>(info.dwBuildNumber));
                return buf;
            }
        }
    }
    return "Windows x64";
}

std::string QueryPrimaryGpuDescription()
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || factory == nullptr)
    {
        return "未知 GPU";
    }
    std::string result = "未知 GPU";
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)))
        {
            const bool isSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            std::string name = WideToUtf8(desc.Description);
            const std::uint64_t vramMb = static_cast<std::uint64_t>(desc.DedicatedVideoMemory) / (1024ull * 1024ull);
            char buf[256]{};
            std::snprintf(buf, sizeof(buf), "%s (%llu MB VRAM)", name.c_str(), static_cast<unsigned long long>(vramMb));
            if (!isSoftware)
            {
                result = buf;
                adapter->Release();
                break;
            }
            if (result == "未知 GPU")
            {
                result = buf;
            }
        }
        adapter->Release();
        adapter = nullptr;
    }
    factory->Release();
    return result;
}

std::string ReadEditorLogTail()
{
    wchar_t tempPath[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, tempPath);
    if (len == 0 || len >= MAX_PATH)
    {
        return {};
    }
    const std::filesystem::path logPath = std::filesystem::path(tempPath) / L"ae_rig_editor.log";
    std::ifstream file(logPath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return {};
    }
    const std::streamoff totalSize = file.tellg();
    if (totalSize <= 0)
    {
        return {};
    }
    const std::size_t toRead = static_cast<std::size_t>(
        std::min<std::streamoff>(totalSize, static_cast<std::streamoff>(kMaxEditorLogTailBytes)));
    file.seekg(totalSize - static_cast<std::streamoff>(toRead), std::ios::beg);
    std::string content(toRead, '\0');
    file.read(content.data(), static_cast<std::streamsize>(toRead));
    content.resize(static_cast<std::size_t>(file.gcount()));
    return content;
}

const char* ExceptionCodeToName(std::uint32_t code)
{
    switch (code)
    {
    case EXCEPTION_ACCESS_VIOLATION:
        return "EXCEPTION_ACCESS_VIOLATION";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case EXCEPTION_DATATYPE_MISALIGNMENT:
        return "EXCEPTION_DATATYPE_MISALIGNMENT";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case EXCEPTION_FLT_INVALID_OPERATION:
        return "EXCEPTION_FLT_INVALID_OPERATION";
    case EXCEPTION_ILLEGAL_INSTRUCTION:
        return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case EXCEPTION_IN_PAGE_ERROR:
        return "EXCEPTION_IN_PAGE_ERROR";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
        return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case EXCEPTION_NONCONTINUABLE_EXCEPTION:
        return "EXCEPTION_NONCONTINUABLE_EXCEPTION";
    case EXCEPTION_PRIV_INSTRUCTION:
        return "EXCEPTION_PRIV_INSTRUCTION";
    case EXCEPTION_STACK_OVERFLOW:
        return "EXCEPTION_STACK_OVERFLOW";
    default:
        return "EXCEPTION_UNKNOWN";
    }
}

std::string FormatAddressWithModule(std::uint64_t address)
{
    HMODULE mod = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(static_cast<std::uintptr_t>(address)),
                           &mod) &&
        mod != nullptr)
    {
        wchar_t modPath[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(mod, modPath, MAX_PATH);
        std::string modName = "unknown";
        if (len > 0 && len < MAX_PATH)
        {
            modName = WideToUtf8(std::filesystem::path(modPath).filename().wstring());
        }
        const std::uint64_t rva = address - reinterpret_cast<std::uint64_t>(mod);
        char buf[256]{};
        std::snprintf(buf,
                      sizeof(buf),
                      "%s+0x%llX (0x%016llX)",
                      modName.c_str(),
                      static_cast<unsigned long long>(rva),
                      static_cast<unsigned long long>(address));
        return buf;
    }
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(address));
    return buf;
}

std::string CaptureCurrentStackTrace(USHORT framesToSkip)
{
    void* frames[32]{};
    const USHORT count = CaptureStackBackTrace(framesToSkip, 32, frames, nullptr);
    std::ostringstream oss;
    for (USHORT i = 0; i < count; ++i)
    {
        oss << "#" << std::setw(2) << std::setfill('0') << i << " "
            << FormatAddressWithModule(reinterpret_cast<std::uint64_t>(frames[i])) << "\n";
    }
    return oss.str();
}

std::string CaptureExceptionStackTrace(EXCEPTION_POINTERS* ep)
{
    if (ep == nullptr || ep->ContextRecord == nullptr)
    {
        return CaptureCurrentStackTrace(2);
    }

    std::lock_guard<std::mutex> lock(g_dbgHelpMutex);
    const HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
    if (dbghelp == nullptr)
    {
        return FormatAddressWithModule(ep->ContextRecord->Rip) + "\n";
    }

    using StackWalk64Fn = BOOL(WINAPI*)(DWORD,
                                        HANDLE,
                                        HANDLE,
                                        LPSTACKFRAME64,
                                        PVOID,
                                        PREAD_PROCESS_MEMORY_ROUTINE64,
                                        PFUNCTION_TABLE_ACCESS_ROUTINE64,
                                        PGET_MODULE_BASE_ROUTINE64,
                                        PTRANSLATE_ADDRESS_ROUTINE64);
    using SymFunctionTableAccess64Fn = PVOID(WINAPI*)(HANDLE, DWORD64);
    using SymGetModuleBase64Fn = DWORD64(WINAPI*)(HANDLE, DWORD64);

    const auto stackWalk = reinterpret_cast<StackWalk64Fn>(GetProcAddress(dbghelp, "StackWalk64"));
    const auto tableAccess =
        reinterpret_cast<SymFunctionTableAccess64Fn>(GetProcAddress(dbghelp, "SymFunctionTableAccess64"));
    const auto moduleBase = reinterpret_cast<SymGetModuleBase64Fn>(GetProcAddress(dbghelp, "SymGetModuleBase64"));

    std::ostringstream oss;
    if (stackWalk != nullptr && tableAccess != nullptr && moduleBase != nullptr)
    {
        CONTEXT ctx = *ep->ContextRecord;
        STACKFRAME64 frame{};
        frame.AddrPC.Offset = ctx.Rip;
        frame.AddrPC.Mode = AddrModeFlat;
        frame.AddrFrame.Offset = ctx.Rbp;
        frame.AddrFrame.Mode = AddrModeFlat;
        frame.AddrStack.Offset = ctx.Rsp;
        frame.AddrStack.Mode = AddrModeFlat;

        const HANDLE proc = GetCurrentProcess();
        const HANDLE thread = GetCurrentThread();
        for (int i = 0; i < 32; ++i)
        {
            if (!stackWalk(IMAGE_FILE_MACHINE_AMD64,
                           proc,
                           thread,
                           &frame,
                           &ctx,
                           nullptr,
                           tableAccess,
                           moduleBase,
                           nullptr) ||
                frame.AddrPC.Offset == 0)
            {
                break;
            }
            oss << "#" << std::setw(2) << std::setfill('0') << i << " "
                << FormatAddressWithModule(frame.AddrPC.Offset) << "\n";
        }
    }
    else
    {
        oss << "#00 " << FormatAddressWithModule(ep->ContextRecord->Rip) << "\n";
    }

    FreeLibrary(dbghelp);
    return oss.str();
}

std::string WriteMiniDumpFile(EXCEPTION_POINTERS* ep, std::string_view reportId)
{
    if (ep == nullptr)
    {
        return {};
    }

    std::lock_guard<std::mutex> lock(g_dbgHelpMutex);
    const HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
    if (dbghelp == nullptr)
    {
        return {};
    }

    using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE,
                                              DWORD,
                                              HANDLE,
                                              MINIDUMP_TYPE,
                                              PMINIDUMP_EXCEPTION_INFORMATION,
                                              PMINIDUMP_USER_STREAM_INFORMATION,
                                              PMINIDUMP_CALLBACK_INFORMATION);
    const auto writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    if (writeDump == nullptr)
    {
        FreeLibrary(dbghelp);
        return {};
    }

    std::error_code ec;
    const std::filesystem::path reportDir = GetCrashReportsRootDir() / Utf8ToWide(reportId);
    std::filesystem::create_directories(reportDir, ec);
    const std::filesystem::path dumpPath = reportDir / L"crash.dmp";

    const HANDLE file =
        CreateFileW(dumpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        FreeLibrary(dbghelp);
        return {};
    }

    MINIDUMP_EXCEPTION_INFORMATION mei{};
    mei.ThreadId = GetCurrentThreadId();
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;

    const MINIDUMP_TYPE dumpType = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo);
    const BOOL ok = writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, dumpType, &mei, nullptr, nullptr);
    CloseHandle(file);
    FreeLibrary(dbghelp);

    if (!ok)
    {
        std::filesystem::remove(dumpPath, ec);
        return {};
    }
    return WideToUtf8(dumpPath.wstring());
}

// IEEE 802.3 CRC32 (标准 ZIP 校验算法)
std::uint32_t ComputeCrc32(const std::uint8_t* data, std::size_t size)
{
    static const std::array<std::uint32_t, 256> kTable = []() {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i)
        {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
            {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
            }
            t[i] = c;
        }
        return t;
    }();

    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i)
    {
        crc = kTable[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8u);
    }
    return crc ^ 0xFFFFFFFFu;
}

void AppendLe16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
}

void AppendLe32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
}

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open())
    {
        return {};
    }
    const std::streamoff size = in.tellg();
    if (size <= 0)
    {
        return {};
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(bytes.data()), size);
    bytes.resize(static_cast<std::size_t>(in.gcount()));
    return bytes;
}

struct SehCaptureState
{
    bool caughtSeh = false;
    std::uint32_t exceptionCode = 0;
    std::string reportId;
    std::string stackTrace;
    std::string minidumpPath;
};

DWORD FilterSehException(EXCEPTION_POINTERS* ep, SehCaptureState* state)
{
    if (state != nullptr && ep != nullptr && ep->ExceptionRecord != nullptr)
    {
        state->caughtSeh = true;
        state->exceptionCode = ep->ExceptionRecord->ExceptionCode;
        state->stackTrace = CaptureExceptionStackTrace(ep);
        state->minidumpPath = WriteMiniDumpFile(ep, state->reportId);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// 单独的 C 风格帧：不包含带析构函数的局部对象，使 MSVC /EHsc 下可合法使用 __try/__except。
using RawCallbackFn = void (*)(void*);

void InvokeWithSehFrame(RawCallbackFn fn, void* userData, SehCaptureState* state)
{
    __try
    {
        fn(userData);
    }
    __except (FilterSehException(GetExceptionInformation(), state))
    {
    }
}

std::string Base64Encode(const std::uint8_t* data, std::size_t len)
{
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (std::size_t i = 0; i < len; i += 3)
    {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
        const std::uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
        const std::uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
        out.push_back(kAlphabet[(triple >> 18u) & 0x3Fu]);
        out.push_back(kAlphabet[(triple >> 12u) & 0x3Fu]);
        out.push_back((i + 1 < len) ? kAlphabet[(triple >> 6u) & 0x3Fu] : '=');
        out.push_back((i + 2 < len) ? kAlphabet[triple & 0x3Fu] : '=');
    }
    return out;
}

// 飞书自定义机器人签名算法：base64(HMAC-SHA256(key = timestamp + "\n" + secret, msg = ""))
std::string ComputeFeishuSignature(std::string_view timestampSec, std::string_view secret)
{
    std::string key;
    key.reserve(timestampSec.size() + 1 + secret.size());
    key.append(timestampSec);
    key.push_back('\n');
    key.append(secret);

    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0)
    {
        return {};
    }

    BCRYPT_HASH_HANDLE hash = nullptr;
    std::array<std::uint8_t, 32> digest{};
    bool ok = false;
    if (BCryptCreateHash(alg,
                         &hash,
                         nullptr,
                         0,
                         reinterpret_cast<PUCHAR>(key.data()),
                         static_cast<ULONG>(key.size()),
                         0) == 0)
    {
        if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0)
        {
            ok = true;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok ? Base64Encode(digest.data(), digest.size()) : std::string{};
}

std::string TruncateUtf8Safe(const std::string& text, std::size_t maxBytes)
{
    if (text.size() <= maxBytes)
    {
        return text;
    }
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0u) == 0x80u)
    {
        --cut;
    }
    return text.substr(0, cut) + "\n...(已截断，完整内容见诊断包)";
}

std::string BuildFeishuCardPayload(const CrashReportData& report, std::string_view secret)
{
    const bool isCrash = (report.severity == ReportSeverity::Crash);
    const std::string headerTitle =
        (isCrash ? "RainDoll 崩溃报告 | " : "RainDoll 错误报告 | ") + report.reportId;

    std::ostringstream md;
    md << "**错误标题**：" << report.title << "\n";
    md << "**错误详情**：" << report.message << "\n";
    md << "**来源模块**：`" << report.source << "` | **时间 (UTC)**：" << report.timestampUtc << "\n";
    if (report.exceptionCode != 0)
    {
        char hex[32]{};
        std::snprintf(hex, sizeof(hex), "0x%08X", report.exceptionCode);
        md << "**异常代码**：`" << hex << "` (" << report.exceptionName << ")\n";
    }
    if (!report.userDescription.empty())
    {
        md << "\n**用户描述**：\n" << report.userDescription << "\n";
    }
    if (!report.userContact.empty())
    {
        md << "**联系方式**：" << report.userContact << "\n";
    }

    md << "\n**运行环境**：\n";
    md << "- 版本：" << report.env.rainDollVersion << "（" << report.env.hostMode << " / " << report.env.renderBackend
       << "）\n";
    md << "- 系统：" << report.env.osVersion << "\n";
    md << "- 显卡：" << report.env.gpuInfo << "\n";

    if (report.docSummary.canvasWidth > 0 || report.docSummary.layerCount > 0 || report.docSummary.boneCount > 0)
    {
        md << "- 文档：" << report.docSummary.canvasWidth << "x" << report.docSummary.canvasHeight
           << "，图层 " << report.docSummary.layerCount << " / 骨骼 " << report.docSummary.boneCount
           << " / 网格 " << report.docSummary.meshCount << " / 图钉 " << report.docSummary.pinCount
           << " / 动画 " << report.docSummary.animationCount << "\n";
    }

    if (!report.stackTrace.empty())
    {
        md << "\n**调用堆栈**：\n```\n" << TruncateUtf8Safe(report.stackTrace, 1400) << "\n```";
    }
    if (report.includeLogs && !report.recentBreadcrumbs.empty())
    {
        md << "\n**最近操作**：\n```\n" << TruncateUtf8Safe(report.recentBreadcrumbs, 800) << "\n```";
    }

    nlohmann::json payload = {
        {"msg_type", "interactive"},
        {"card",
         {
             {"config", {{"wide_screen_mode", true}}},
             {"header",
              {
                  {"template", isCrash ? "red" : "orange"},
                  {"title", {{"tag", "plain_text"}, {"content", headerTitle}}},
              }},
             {"elements",
              nlohmann::json::array({
                  {{"tag", "markdown"}, {"content", md.str()}},
              })},
         }},
    };

    if (!secret.empty())
    {
        const auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                                std::chrono::system_clock::now().time_since_epoch())
                                .count();
        const std::string ts = std::to_string(nowSec);
        const std::string sign = ComputeFeishuSignature(ts, secret);
        if (!sign.empty())
        {
            payload["timestamp"] = ts;
            payload["sign"] = sign;
        }
    }

    return payload.dump();
}

bool IsFeishuWebhookUrl(std::string_view url)
{
    return url.find("open.feishu.cn/open-apis/bot/v2/hook/") != std::string_view::npos ||
           url.find("open.larksuite.com/open-apis/bot/v2/hook/") != std::string_view::npos;
}

bool BuildSentryEnvelope(const CrashReportData& report,
                         std::string_view dsn,
                         std::string& outUrl,
                         std::string& outAuthHeader,
                         std::string& outBody,
                         std::string& outError)
{
    // 解析 https://<public_key>@<host[:port]>/<project_id>
    const std::size_t schemeEnd = dsn.find("://");
    if (schemeEnd == std::string_view::npos)
    {
        outError = "Sentry DSN 缺少协议头（https://）。";
        return false;
    }
    const std::string scheme(dsn.substr(0, schemeEnd));
    const std::string_view rest = dsn.substr(schemeEnd + 3);
    const std::size_t atPos = rest.find('@');
    const std::size_t slashPos = rest.rfind('/');
    if (atPos == std::string_view::npos || slashPos == std::string_view::npos || slashPos <= atPos + 1)
    {
        outError = "Sentry DSN 格式无效。";
        return false;
    }
    const std::string publicKey(rest.substr(0, atPos));
    const std::string host(rest.substr(atPos + 1, slashPos - atPos - 1));
    const std::string projectId(rest.substr(slashPos + 1));
    if (publicKey.empty() || host.empty() || projectId.empty())
    {
        outError = "Sentry DSN 缺少 key、主机或项目 ID。";
        return false;
    }

    outUrl = scheme + "://" + host + "/api/" + projectId + "/envelope/";
    outAuthHeader = "Sentry sentry_version=7, sentry_client=raindoll/0.3.0, sentry_key=" + publicKey;

    // 构造 32 位十六进制 event_id
    std::string eventId;
    {
        std::random_device rd;
        std::mt19937_64 gen(rd());
        std::uniform_int_distribution<std::uint64_t> dist;
        char hex[33]{};
        std::snprintf(hex,
                      sizeof(hex),
                      "%016llx%016llx",
                      static_cast<unsigned long long>(dist(gen)),
                      static_cast<unsigned long long>(dist(gen)));
        eventId = hex;
    }

    nlohmann::json eventPayload = {
        {"event_id", eventId},
        {"timestamp", report.timestampUtc},
        {"platform", "native"},
        {"level", report.severity == ReportSeverity::Crash ? "fatal" : "error"},
        {"release", report.env.rainDollVersion},
        {"message", report.title + ": " + report.message},
        {"tags",
         {
             {"source", report.source},
             {"host_mode", report.env.hostMode},
             {"render_backend", report.env.renderBackend},
             {"report_id", report.reportId},
         }},
        {"extra", nlohmann::json::parse(SerializeReportJson(report))},
    };
    const std::string eventStr = eventPayload.dump();
    nlohmann::json envHeader = {
        {"event_id", eventId},
        {"dsn", std::string(dsn)},
    };
    nlohmann::json itemHeader = {
        {"type", "event"},
        {"length", eventStr.size()},
    };
    outBody = envHeader.dump() + "\n" + itemHeader.dump() + "\n" + eventStr + "\n";
    return true;
}

} // namespace

void RecordBreadcrumb(std::string_view category, std::string_view detail)
{
    std::string entry = "[" + FormatLocalTimeShort() + "] ";
    if (!category.empty())
    {
        entry.append(category);
        entry.append(": ");
    }
    entry.append(detail);

    std::lock_guard<std::mutex> lock(g_breadcrumbMutex);
    if (g_breadcrumbs.size() >= kMaxBreadcrumbs)
    {
        g_breadcrumbs.pop_front();
    }
    g_breadcrumbs.push_back(std::move(entry));
}

std::string FormatRecentBreadcrumbs()
{
    std::lock_guard<std::mutex> lock(g_breadcrumbMutex);
    std::ostringstream oss;
    for (const auto& line : g_breadcrumbs)
    {
        oss << line << "\n";
    }
    return oss.str();
}

void ClearBreadcrumbsForTest()
{
    std::lock_guard<std::mutex> lock(g_breadcrumbMutex);
    g_breadcrumbs.clear();
}

std::string GenerateReportId()
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::random_device rd;
    const std::uint32_t rnd = rd() & 0xFFFFu;
    char buf[64]{};
    std::snprintf(buf,
                  sizeof(buf),
                  "RD-%04u%02u%02u-%02u%02u%02u-%04X",
                  st.wYear,
                  st.wMonth,
                  st.wDay,
                  st.wHour,
                  st.wMinute,
                  st.wSecond,
                  rnd);
    return buf;
}

SystemEnvironment CollectSystemEnvironment(std::string_view hostMode, std::string_view renderBackend)
{
    SystemEnvironment env;
    env.rainDollVersion = kRainDollVersionString;
    env.hostMode = hostMode.empty() ? "Unknown" : std::string(hostMode);
    env.osVersion = QueryWindowsVersion();
    env.gpuInfo = QueryPrimaryGpuDescription();
    env.renderBackend = renderBackend.empty() ? "Default" : std::string(renderBackend);
    env.processId = GetCurrentProcessId();
    env.threadId = GetCurrentThreadId();
    return env;
}

DocumentSummary SummarizeDocument(const RigDocument& doc,
                                  int canvasWidth,
                                  int canvasHeight,
                                  std::string_view docTitle)
{
    DocumentSummary s;
    s.docTitle = std::string(docTitle);
    s.canvasWidth = canvasWidth;
    s.canvasHeight = canvasHeight;
    s.layerCount = doc.layers.size();
    s.boneCount = doc.bones.size();
    s.meshCount = doc.meshes.size();
    s.pinCount = 0;
    for (const auto& mesh : doc.meshes)
    {
        s.pinCount += mesh.pins.size();
    }
    s.animationCount = doc.animations.size();
    return s;
}

CrashReportData BuildErrorReport(std::string_view source,
                                 std::string_view title,
                                 std::string_view message,
                                 std::string_view hostMode,
                                 const DocumentSummary* docSummary,
                                 std::string_view renderBackend)
{
    CrashReportData report;
    report.reportId = GenerateReportId();
    report.timestampUtc = FormatUtcNowIso();
    report.severity = ReportSeverity::Error;
    report.source = std::string(source);
    report.title = std::string(title);
    report.message = std::string(message);
    report.stackTrace = CaptureCurrentStackTrace(2);
    report.env = CollectSystemEnvironment(hostMode, renderBackend);
    if (docSummary != nullptr)
    {
        report.docSummary = *docSummary;
    }
    report.recentBreadcrumbs = FormatRecentBreadcrumbs();
    report.editorLogTail = ReadEditorLogTail();
    return report;
}

std::string FormatReportSummaryText(const CrashReportData& report)
{
    std::ostringstream oss;
    oss << "=== RainDoll " << (report.severity == ReportSeverity::Crash ? "崩溃报告" : "错误报告") << " ===\r\n";
    oss << "报告编号: " << report.reportId << "\r\n";
    oss << "发生时间 (UTC): " << report.timestampUtc << "\r\n";
    oss << "严重级别: " << (report.severity == ReportSeverity::Crash ? "严重崩溃 (Crash)" : "运行错误 (Error)")
        << "\r\n";
    oss << "来源模块: " << report.source << "\r\n";
    oss << "错误标题: " << report.title << "\r\n";
    oss << "错误详情: " << report.message << "\r\n";
    if (report.exceptionCode != 0)
    {
        char hex[32]{};
        std::snprintf(hex, sizeof(hex), "0x%08X", report.exceptionCode);
        oss << "异常代码: " << hex << " (" << report.exceptionName << ")\r\n";
    }

    oss << "\r\n--- 运行环境 ---\r\n";
    oss << "插件版本: " << report.env.rainDollVersion << "\r\n";
    oss << "宿主模式: " << report.env.hostMode << "\r\n";
    oss << "操作系统: " << report.env.osVersion << "\r\n";
    oss << "显卡信息: " << report.env.gpuInfo << "\r\n";
    oss << "渲染后端: " << report.env.renderBackend << "\r\n";
    oss << "进程/线程: PID=" << report.env.processId << " TID=" << report.env.threadId << "\r\n";

    if (report.docSummary.canvasWidth > 0 || report.docSummary.layerCount > 0 || report.docSummary.boneCount > 0)
    {
        oss << "\r\n--- 当前文档摘要（不含图像像素）---\r\n";
        if (!report.docSummary.docTitle.empty())
        {
            oss << "合成/文档: " << report.docSummary.docTitle << "\r\n";
        }
        oss << "画布尺寸: " << report.docSummary.canvasWidth << " x " << report.docSummary.canvasHeight << "\r\n";
        oss << "图层: " << report.docSummary.layerCount << " | 骨骼: " << report.docSummary.boneCount
            << " | 网格: " << report.docSummary.meshCount << " | 图钉: " << report.docSummary.pinCount
            << " | 动画段: " << report.docSummary.animationCount << "\r\n";
    }

    if (!report.backupDocumentPath.empty())
    {
        oss << "\r\n--- 紧急文档备份 ---\r\n";
        oss << "备份路径: " << report.backupDocumentPath << "\r\n";
    }

    if (!report.minidumpPath.empty() && report.includeDump)
    {
        oss << "\r\n--- 崩溃转储 ---\r\n";
        oss << "Dump 文件: " << report.minidumpPath << "\r\n";
    }

    if (!report.userDescription.empty() || !report.userContact.empty())
    {
        oss << "\r\n--- 用户补充说明 ---\r\n";
        if (!report.userDescription.empty())
        {
            oss << "复现步骤: " << report.userDescription << "\r\n";
        }
        if (!report.userContact.empty())
        {
            oss << "联系方式: " << report.userContact << "\r\n";
        }
    }

    if (!report.stackTrace.empty())
    {
        oss << "\r\n--- 调用堆栈 ---\r\n";
        oss << report.stackTrace;
    }

    if (report.includeLogs && !report.recentBreadcrumbs.empty())
    {
        oss << "\r\n--- 最近操作记录 ---\r\n";
        oss << report.recentBreadcrumbs;
    }

    return oss.str();
}

std::string SerializeReportJson(const CrashReportData& report)
{
    nlohmann::json j = {
        {"schemaVersion", 1},
        {"reportId", report.reportId},
        {"timestampUtc", report.timestampUtc},
        {"severity", report.severity == ReportSeverity::Crash ? "crash" : "error"},
        {"source", report.source},
        {"title", report.title},
        {"message", report.message},
        {"exceptionCode", report.exceptionCode},
        {"exceptionName", report.exceptionName},
        {"stackTrace", report.stackTrace},
        {"environment",
         {
             {"rainDollVersion", report.env.rainDollVersion},
             {"hostMode", report.env.hostMode},
             {"osVersion", report.env.osVersion},
             {"gpuInfo", report.env.gpuInfo},
             {"renderBackend", report.env.renderBackend},
             {"processId", report.env.processId},
             {"threadId", report.env.threadId},
         }},
        {"documentSummary",
         {
             {"docTitle", report.docSummary.docTitle},
             {"canvasWidth", report.docSummary.canvasWidth},
             {"canvasHeight", report.docSummary.canvasHeight},
             {"layerCount", report.docSummary.layerCount},
             {"boneCount", report.docSummary.boneCount},
             {"meshCount", report.docSummary.meshCount},
             {"pinCount", report.docSummary.pinCount},
             {"animationCount", report.docSummary.animationCount},
         }},
        {"userDescription", report.userDescription},
        {"userContact", report.userContact},
        {"includeLogs", report.includeLogs},
        {"includeDump", report.includeDump},
        {"backupDocumentPath", report.backupDocumentPath},
        {"minidumpPath", report.includeDump ? report.minidumpPath : ""},
        {"recentBreadcrumbs", report.includeLogs ? report.recentBreadcrumbs : ""},
    };
    return j.dump(2);
}

std::filesystem::path GetCrashReportsRootDir()
{
    const std::string overrideDir = GetEnvUtf8(L"RAINDOLL_CRASH_DIR");
    if (!overrideDir.empty())
    {
        return std::filesystem::path(Utf8ToWide(overrideDir));
    }
    return GetLocalAppDataRainDollDir() / L"CrashReports";
}

std::filesystem::path GetCrashBackupsDir()
{
    const std::string overrideDir = GetEnvUtf8(L"RAINDOLL_CRASH_DIR");
    if (!overrideDir.empty())
    {
        return std::filesystem::path(Utf8ToWide(overrideDir)) / L"CrashBackups";
    }
    return GetLocalAppDataRainDollDir() / L"CrashBackups";
}

std::string SaveEmergencyDocumentBackup(const RigDocument& doc, std::string_view reportId)
{
    try
    {
        const auto bytes = SerializeDocument(doc);
        if (!bytes.has_value() || bytes->empty())
        {
            return {};
        }
        std::error_code ec;
        const std::filesystem::path dir = GetCrashBackupsDir();
        std::filesystem::create_directories(dir, ec);
        const std::string fileName = (reportId.empty() ? GenerateReportId() : std::string(reportId)) + ".arig";
        const std::filesystem::path fullPath = dir / Utf8ToWide(fileName);
        std::ofstream out(fullPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
        {
            return {};
        }
        out.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        out.flush();
        if (!out.good())
        {
            return {};
        }

        // 记录待提示恢复标记，下次打开编辑器时提示用户一次
        try
        {
            const std::filesystem::path markerPath = dir / L"latest_unprompted_backup.txt";
            std::ofstream marker(markerPath, std::ios::binary | std::ios::trunc);
            if (marker.is_open())
            {
                const std::string utf8Path = WideToUtf8(fullPath.wstring());
                marker.write(utf8Path.data(), static_cast<std::streamsize>(utf8Path.size()));
            }
        }
        catch (...)
        {
        }

        return WideToUtf8(fullPath.wstring());
    }
    catch (...)
    {
        return {};
    }
}

namespace
{
std::string FormatFileTimeLocal(const std::filesystem::path& filePath)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &data))
    {
        return {};
    }
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&data.ftLastWriteTime, &localFt) || !FileTimeToSystemTime(&localFt, &st))
    {
        return {};
    }
    char buf[64]{};
    std::snprintf(buf,
                  sizeof(buf),
                  "%04u-%02u-%02u %02u:%02u:%02u",
                  st.wYear,
                  st.wMonth,
                  st.wDay,
                  st.wHour,
                  st.wMinute,
                  st.wSecond);
    return buf;
}

CrashBackupInfo BuildBackupInfo(const std::filesystem::path& filePath)
{
    CrashBackupInfo info;
    info.filePath = filePath;
    info.fileName = WideToUtf8(filePath.filename().wstring());
    info.displayTime = FormatFileTimeLocal(filePath);
    std::error_code ec;
    const auto sz = std::filesystem::file_size(filePath, ec);
    info.fileSizeBytes = ec ? 0 : static_cast<std::uint64_t>(sz);
    return info;
}
} // namespace

std::vector<CrashBackupInfo> ListCrashBackups()
{
    std::vector<std::pair<std::filesystem::file_time_type, CrashBackupInfo>> found;
    std::error_code ec;
    const std::filesystem::path dir = GetCrashBackupsDir();
    if (!std::filesystem::exists(dir, ec))
    {
        return {};
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (!entry.is_regular_file(ec))
        {
            continue;
        }
        const auto ext = entry.path().extension().wstring();
        if (_wcsicmp(ext.c_str(), L".arig") != 0)
        {
            continue;
        }
        const auto writeTime = entry.last_write_time(ec);
        found.emplace_back(writeTime, BuildBackupInfo(entry.path()));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<CrashBackupInfo> result;
    result.reserve(found.size());
    for (auto& item : found)
    {
        result.push_back(std::move(item.second));
    }
    return result;
}

std::optional<CrashBackupInfo> PeekPendingCrashBackup()
{
    try
    {
        const std::filesystem::path markerPath = GetCrashBackupsDir() / L"latest_unprompted_backup.txt";
        std::ifstream in(markerPath, std::ios::binary);
        if (!in.is_open())
        {
            return std::nullopt;
        }
        std::string utf8Path((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        while (!utf8Path.empty() && (utf8Path.back() == '\r' || utf8Path.back() == '\n' || utf8Path.back() == ' '))
        {
            utf8Path.pop_back();
        }
        if (utf8Path.empty())
        {
            return std::nullopt;
        }
        const std::filesystem::path backupPath(Utf8ToWide(utf8Path));
        std::error_code ec;
        if (!std::filesystem::is_regular_file(backupPath, ec))
        {
            return std::nullopt;
        }
        return BuildBackupInfo(backupPath);
    }
    catch (...)
    {
        return std::nullopt;
    }
}

void ClearPendingCrashBackup()
{
    std::error_code ec;
    std::filesystem::remove(GetCrashBackupsDir() / L"latest_unprompted_backup.txt", ec);
}

std::optional<RigDocument> LoadEmergencyDocumentBackup(const std::filesystem::path& filePath, std::string& outError)
{
    try
    {
        std::ifstream in(filePath, std::ios::binary | std::ios::ate);
        if (!in.is_open())
        {
            outError = "无法打开备份文件。";
            return std::nullopt;
        }
        const std::streamoff size = in.tellg();
        if (size <= 0)
        {
            outError = "备份文件为空。";
            return std::nullopt;
        }
        in.seekg(0, std::ios::beg);
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        in.read(reinterpret_cast<char*>(bytes.data()), size);
        bytes.resize(static_cast<std::size_t>(in.gcount()));

        const auto parsed = DeserializeDocument(bytes);
        if (!parsed.document.has_value())
        {
            outError = "备份文件格式无效或已损坏。";
            return std::nullopt;
        }
        return std::move(*parsed.document);
    }
    catch (const std::exception& ex)
    {
        outError = ex.what();
        return std::nullopt;
    }
}

bool DeleteCrashBackup(const std::filesystem::path& filePath)
{
    std::error_code ec;
    return std::filesystem::remove(filePath, ec);
}

bool WriteZipFile(const std::filesystem::path& zipPath,
                  const std::vector<ZipEntry>& entries,
                  std::string& outError)
{
    try
    {
        std::error_code ec;
        if (zipPath.has_parent_path())
        {
            std::filesystem::create_directories(zipPath.parent_path(), ec);
        }

        std::vector<std::uint8_t> archive;
        struct CentralEntry
        {
            std::string name;
            std::uint32_t crc = 0;
            std::uint32_t size = 0;
            std::uint32_t localHeaderOffset = 0;
        };
        std::vector<CentralEntry> centralEntries;
        centralEntries.reserve(entries.size());

        constexpr std::uint16_t kUtf8Flag = 0x0800u;

        for (const ZipEntry& entry : entries)
        {
            const std::uint32_t crc = ComputeCrc32(entry.data.data(), entry.data.size());
            const std::uint32_t size = static_cast<std::uint32_t>(entry.data.size());
            const std::uint32_t localOffset = static_cast<std::uint32_t>(archive.size());
            const std::uint16_t nameLen = static_cast<std::uint16_t>(entry.archiveName.size());

            // Local file header (30 bytes + name + data)
            AppendLe32(archive, 0x04034B50u);
            AppendLe16(archive, 20u);      // version needed
            AppendLe16(archive, kUtf8Flag); // UTF-8 filename flag
            AppendLe16(archive, 0u);       // compression method: Store (0)
            AppendLe16(archive, 0u);       // mod time
            AppendLe16(archive, 0u);       // mod date
            AppendLe32(archive, crc);
            AppendLe32(archive, size);
            AppendLe32(archive, size);
            AppendLe16(archive, nameLen);
            AppendLe16(archive, 0u); // extra len
            archive.insert(archive.end(), entry.archiveName.begin(), entry.archiveName.end());
            archive.insert(archive.end(), entry.data.begin(), entry.data.end());

            centralEntries.push_back(CentralEntry{
                .name = entry.archiveName,
                .crc = crc,
                .size = size,
                .localHeaderOffset = localOffset,
            });
        }

        const std::uint32_t centralDirOffset = static_cast<std::uint32_t>(archive.size());
        for (const CentralEntry& ce : centralEntries)
        {
            const std::uint16_t nameLen = static_cast<std::uint16_t>(ce.name.size());
            AppendLe32(archive, 0x02014B50u);
            AppendLe16(archive, 20u); // version made by
            AppendLe16(archive, 20u); // version needed
            AppendLe16(archive, kUtf8Flag);
            AppendLe16(archive, 0u); // Store
            AppendLe16(archive, 0u);
            AppendLe16(archive, 0u);
            AppendLe32(archive, ce.crc);
            AppendLe32(archive, ce.size);
            AppendLe32(archive, ce.size);
            AppendLe16(archive, nameLen);
            AppendLe16(archive, 0u); // extra
            AppendLe16(archive, 0u); // comment
            AppendLe16(archive, 0u); // disk start
            AppendLe16(archive, 0u); // internal attr
            AppendLe32(archive, 0u); // external attr
            AppendLe32(archive, ce.localHeaderOffset);
            archive.insert(archive.end(), ce.name.begin(), ce.name.end());
        }
        const std::uint32_t centralDirSize = static_cast<std::uint32_t>(archive.size()) - centralDirOffset;

        // End of central directory record (22 bytes)
        AppendLe32(archive, 0x06054B50u);
        AppendLe16(archive, 0u);
        AppendLe16(archive, 0u);
        AppendLe16(archive, static_cast<std::uint16_t>(centralEntries.size()));
        AppendLe16(archive, static_cast<std::uint16_t>(centralEntries.size()));
        AppendLe32(archive, centralDirSize);
        AppendLe32(archive, centralDirOffset);
        AppendLe16(archive, 0u);

        std::ofstream out(zipPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
        {
            outError = "无法创建诊断压缩包文件。";
            return false;
        }
        out.write(reinterpret_cast<const char*>(archive.data()), static_cast<std::streamsize>(archive.size()));
        out.flush();
        if (!out.good())
        {
            outError = "写入诊断压缩包失败。";
            return false;
        }
        return true;
    }
    catch (const std::exception& ex)
    {
        outError = ex.what();
        return false;
    }
}

ExportBundleResult ExportDiagnosticBundle(const CrashReportData& report, const std::filesystem::path& targetZipPath)
{
    ExportBundleResult result;
    try
    {
        const std::string id = report.reportId.empty() ? GenerateReportId() : report.reportId;
        const std::filesystem::path rootDir = GetCrashReportsRootDir();
        const std::filesystem::path folderDir = rootDir / Utf8ToWide(id);
        std::error_code ec;
        std::filesystem::create_directories(folderDir, ec);

        const std::string summaryText = FormatReportSummaryText(report);
        const std::string jsonText = SerializeReportJson(report);

        auto writeTextFile = [](const std::filesystem::path& p, const std::string& content) {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (f.is_open())
            {
                f.write(content.data(), static_cast<std::streamsize>(content.size()));
            }
        };

        writeTextFile(folderDir / L"summary.txt", summaryText);
        writeTextFile(folderDir / L"report.json", jsonText);

        std::vector<ZipEntry> entries;
        entries.push_back(ZipEntry{
            .archiveName = id + "/summary.txt",
            .data = std::vector<std::uint8_t>(summaryText.begin(), summaryText.end()),
        });
        entries.push_back(ZipEntry{
            .archiveName = id + "/report.json",
            .data = std::vector<std::uint8_t>(jsonText.begin(), jsonText.end()),
        });

        if (report.includeLogs && !report.editorLogTail.empty())
        {
            writeTextFile(folderDir / L"editor.log", report.editorLogTail);
            entries.push_back(ZipEntry{
                .archiveName = id + "/editor.log",
                .data = std::vector<std::uint8_t>(report.editorLogTail.begin(), report.editorLogTail.end()),
            });
        }

        if (report.includeDump && !report.minidumpPath.empty())
        {
            const std::filesystem::path dmpPath(Utf8ToWide(report.minidumpPath));
            std::vector<std::uint8_t> dmpBytes = ReadFileBytes(dmpPath);
            if (!dmpBytes.empty())
            {
                entries.push_back(ZipEntry{
                    .archiveName = id + "/crash.dmp",
                    .data = std::move(dmpBytes),
                });
            }
        }

        const std::filesystem::path zipPath =
            targetZipPath.empty() ? (rootDir / Utf8ToWide(id + ".zip")) : targetZipPath;
        if (!WriteZipFile(zipPath, entries, result.errorMessage))
        {
            return result;
        }

        result.ok = true;
        result.folderPath = folderDir;
        result.zipPath = zipPath;
        return result;
    }
    catch (const std::exception& ex)
    {
        result.errorMessage = ex.what();
        return result;
    }
}

UploadConfig LoadUploadConfig()
{
    UploadConfig cfg;

    // 0. 本地编译期内置默认地址（来自未入库的 CrashReporterDefaults.local.h）
#ifdef RAINDOLL_DEFAULT_REPORT_ENDPOINT
    cfg.endpointUrl = RAINDOLL_DEFAULT_REPORT_ENDPOINT;
#endif
#ifdef RAINDOLL_DEFAULT_REPORT_MODE
    cfg.mode = RAINDOLL_DEFAULT_REPORT_MODE;
#endif
#ifdef RAINDOLL_DEFAULT_REPORT_TOKEN
    cfg.authToken = RAINDOLL_DEFAULT_REPORT_TOKEN;
#endif

    // 1. 先尝试从 %LOCALAPPDATA%\RainDoll\crash_reporter.json 读取覆盖配置
    const std::filesystem::path cfgPath = GetLocalAppDataRainDollDir() / L"crash_reporter.json";
    try
    {
        std::ifstream in(cfgPath, std::ios::binary);
        if (in.is_open())
        {
            const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
            if (j.is_object())
            {
                if (j.contains("endpointUrl") && j["endpointUrl"].is_string())
                {
                    cfg.endpointUrl = j["endpointUrl"].get<std::string>();
                }
                if (j.contains("mode") && j["mode"].is_string())
                {
                    cfg.mode = j["mode"].get<std::string>();
                }
                if (j.contains("authToken") && j["authToken"].is_string())
                {
                    cfg.authToken = j["authToken"].get<std::string>();
                }
                if (j.contains("feedbackUrl") && j["feedbackUrl"].is_string())
                {
                    cfg.feedbackUrl = j["feedbackUrl"].get<std::string>();
                }
            }
        }
    }
    catch (...)
    {
    }

    // 2. 环境变量优先覆盖（便于开发测试与部署）
    const std::string envEndpoint = GetEnvUtf8(L"RAINDOLL_REPORT_ENDPOINT");
    if (!envEndpoint.empty())
    {
        cfg.endpointUrl = envEndpoint;
    }
    const std::string envMode = GetEnvUtf8(L"RAINDOLL_REPORT_MODE");
    if (!envMode.empty())
    {
        cfg.mode = envMode;
    }
    const std::string envToken = GetEnvUtf8(L"RAINDOLL_REPORT_TOKEN");
    if (!envToken.empty())
    {
        cfg.authToken = envToken;
    }
    return cfg;
}

UploadResult UploadCrashReport(const CrashReportData& report, const UploadConfig& config)
{
    UploadResult result;
    if (config.endpointUrl.empty())
    {
        result.configured = false;
        result.ok = false;
        result.message = "尚未配置在线上报地址（endpointUrl），请使用「导出诊断包 (.zip)」手动发送给开发者。";
        return result;
    }
    result.configured = true;

    std::string targetUrl = config.endpointUrl;
    std::string body;
    std::wstring extraHeaders;

    const bool useFeishu = (config.mode == "feishu") || IsFeishuWebhookUrl(config.endpointUrl);
    if (config.mode == "sentry")
    {
        std::string sentryAuth;
        std::string parseErr;
        if (!BuildSentryEnvelope(report, config.endpointUrl, targetUrl, sentryAuth, body, parseErr))
        {
            result.message = parseErr;
            return result;
        }
        extraHeaders = L"Content-Type: application/x-sentry-envelope\r\nX-Sentry-Auth: " + Utf8ToWide(sentryAuth) + L"\r\n";
    }
    else if (useFeishu)
    {
        body = BuildFeishuCardPayload(report, config.authToken);
        extraHeaders = L"Content-Type: application/json; charset=utf-8\r\n";
    }
    else
    {
        body = SerializeReportJson(report);
        extraHeaders = L"Content-Type: application/json; charset=utf-8\r\n";
        if (!config.authToken.empty())
        {
            extraHeaders += L"Authorization: Bearer " + Utf8ToWide(config.authToken) + L"\r\n";
        }
    }

    const std::wstring wideUrl = Utf8ToWide(targetUrl);
    URL_COMPONENTSW comps{};
    comps.dwStructSize = sizeof(comps);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[1024]{};
    comps.lpszHostName = hostBuf;
    comps.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    comps.lpszUrlPath = pathBuf;
    comps.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

    if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &comps))
    {
        result.message = "上报地址 URL 解析失败。";
        return result;
    }

    const HINTERNET session = WinHttpOpen(L"RainDoll-CrashReporter/0.2",
                                          WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                          WINHTTP_NO_PROXY_NAME,
                                          WINHTTP_NO_PROXY_BYPASS,
                                          0);
    if (session == nullptr)
    {
        result.message = "无法初始化 Windows 网络组件（WinHttpOpen 失败）。";
        return result;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);

    const HINTERNET connect = WinHttpConnect(session, comps.lpszHostName, comps.nPort, 0);
    if (connect == nullptr)
    {
        WinHttpCloseHandle(session);
        result.message = "无法连接到上报服务器。";
        return result;
    }

    const DWORD flags = (comps.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const HINTERNET request = WinHttpOpenRequest(connect,
                                                 L"POST",
                                                 comps.lpszUrlPath,
                                                 nullptr,
                                                 WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                 flags);
    if (request == nullptr)
    {
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        result.message = "无法创建 HTTP 请求。";
        return result;
    }

    const BOOL sent = WinHttpSendRequest(request,
                                         extraHeaders.c_str(),
                                         static_cast<DWORD>(extraHeaders.size()),
                                         body.empty() ? WINHTTP_NO_REQUEST_DATA : body.data(),
                                         static_cast<DWORD>(body.size()),
                                         static_cast<DWORD>(body.size()),
                                         0);
    if (sent && WinHttpReceiveResponse(request, nullptr))
    {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (WinHttpQueryHeaders(request,
                                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX,
                                &statusCode,
                                &statusSize,
                                WINHTTP_NO_HEADER_INDEX))
        {
            result.httpStatus = static_cast<int>(statusCode);
            result.ok = (statusCode >= 200 && statusCode < 300);

            std::string responseBody;
            for (;;)
            {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0)
                {
                    break;
                }
                std::string chunk(avail, '\0');
                DWORD readBytes = 0;
                if (!WinHttpReadData(request, chunk.data(), avail, &readBytes) || readBytes == 0)
                {
                    break;
                }
                responseBody.append(chunk.data(), readBytes);
                if (responseBody.size() > 8192)
                {
                    break;
                }
            }

            if (result.ok && useFeishu && !responseBody.empty())
            {
                const auto respJson = nlohmann::json::parse(responseBody, nullptr, false);
                if (respJson.is_object() && respJson.contains("code") && respJson["code"].is_number_integer())
                {
                    const int feishuCode = respJson["code"].get<int>();
                    if (feishuCode != 0)
                    {
                        result.ok = false;
                        const std::string feishuMsg =
                            (respJson.contains("msg") && respJson["msg"].is_string())
                                ? respJson["msg"].get<std::string>()
                                : "飞书机器人拒收";
                        result.message = "飞书发送失败（code=" + std::to_string(feishuCode) + ": " + feishuMsg +
                                         "），请改用「导出诊断包」。";
                    }
                }
            }

            if (result.ok)
            {
                result.message = "报告已成功发送给开发者（编号 " + report.reportId + "）。";
            }
            else if (result.message.empty())
            {
                result.message = "服务器返回 HTTP " + std::to_string(result.httpStatus) + "，请改用「导出诊断包」。";
            }
        }
        else
        {
            result.message = "无法读取服务器响应状态码。";
        }
    }
    else
    {
        result.message = "网络发送失败（错误码 " + std::to_string(GetLastError()) + "），请改用「导出诊断包」。";
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
}

GuardedCallResult ExecuteWithCrashGuard(std::string_view source,
                                        std::string_view hostMode,
                                        const std::function<void()>& fn,
                                        const std::function<std::optional<RigDocument>()>& backupProvider,
                                        const std::function<DocumentSummary()>& summaryProvider,
                                        std::string_view renderBackend)
{
    GuardedCallResult out;
    struct InnerContext
    {
        const std::function<void()>* fn = nullptr;
        bool caughtCppException = false;
        std::string cppMessage;
        std::string cppStack;
    };

    InnerContext inner;
    inner.fn = &fn;

    SehCaptureState sehState;
    sehState.reportId = GenerateReportId();

    auto thunk = [](void* raw) {
        auto* ctx = static_cast<InnerContext*>(raw);
        try
        {
            if (ctx->fn && *ctx->fn)
            {
                (*ctx->fn)();
            }
        }
        catch (const std::exception& ex)
        {
            ctx->caughtCppException = true;
            ctx->cppMessage = ex.what() != nullptr ? ex.what() : "std::exception";
            ctx->cppStack = CaptureCurrentStackTrace(1);
        }
        catch (...)
        {
            ctx->caughtCppException = true;
            ctx->cppMessage = "未知 C++ 异常";
            ctx->cppStack = CaptureCurrentStackTrace(1);
        }
    };

    InvokeWithSehFrame(thunk, &inner, &sehState);

    if (!sehState.caughtSeh && !inner.caughtCppException)
    {
        out.ok = true;
        out.crashed = false;
        return out;
    }

    out.ok = false;
    out.crashed = true;

    CrashReportData& r = out.report;
    r.reportId = sehState.reportId;
    r.timestampUtc = FormatUtcNowIso();
    r.severity = ReportSeverity::Crash;
    r.source = std::string(source);
    r.env = CollectSystemEnvironment(hostMode, renderBackend);
    r.recentBreadcrumbs = FormatRecentBreadcrumbs();
    r.editorLogTail = ReadEditorLogTail();

    if (sehState.caughtSeh)
    {
        r.exceptionCode = sehState.exceptionCode;
        r.exceptionName = ExceptionCodeToName(sehState.exceptionCode);
        r.title = "RainDoll 发生意外崩溃";
        char buf[160]{};
        std::snprintf(buf,
                      sizeof(buf),
                      "模块 %s 触发系统异常 %s (0x%08X)。",
                      r.source.c_str(),
                      r.exceptionName.c_str(),
                      r.exceptionCode);
        r.message = buf;
        r.stackTrace = std::move(sehState.stackTrace);
        r.minidumpPath = std::move(sehState.minidumpPath);
    }
    else
    {
        r.title = "RainDoll 发生未处理异常";
        r.message = inner.cppMessage;
        r.stackTrace = std::move(inner.cppStack);
    }

    if (summaryProvider)
    {
        try
        {
            r.docSummary = summaryProvider();
        }
        catch (...)
        {
        }
    }

    if (backupProvider)
    {
        try
        {
            if (auto doc = backupProvider(); doc.has_value())
            {
                r.backupDocumentPath = SaveEmergencyDocumentBackup(*doc, r.reportId);
                if (r.docSummary.layerCount == 0 && r.docSummary.boneCount == 0 && r.docSummary.meshCount == 0)
                {
                    r.docSummary = SummarizeDocument(*doc, r.docSummary.canvasWidth, r.docSummary.canvasHeight,
                                                     r.docSummary.docTitle);
                }
            }
        }
        catch (...)
        {
        }
    }

    return out;
}

bool RevealFileInExplorer(const std::filesystem::path& filePath)
{
    if (filePath.empty())
    {
        return false;
    }
    const std::wstring args = L"/select,\"" + filePath.wstring() + L"\"";
    const HINSTANCE res = ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<std::uintptr_t>(res) > 32;
}

bool CopyUtf8ToClipboard(std::string_view text)
{
    const std::wstring wide = Utf8ToWide(text);
    if (!OpenClipboard(nullptr))
    {
        return false;
    }
    EmptyClipboard();
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    const HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem == nullptr)
    {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(mem);
    if (dst != nullptr)
    {
        std::memcpy(dst, wide.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    else
    {
        GlobalFree(mem);
    }
    CloseClipboard();
    return true;
}

} // namespace aerig::crash
