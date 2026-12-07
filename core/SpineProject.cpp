#include "SpineProject.h"

#include "SpineBinary.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <fstream>
#include <string>

namespace aerig
{
namespace
{
std::string ToLowerAscii(std::string s)
{
    for (char& c : s)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}
} // namespace

std::optional<std::filesystem::path> FindLocalSpineCli()
{
    // 1) Explicit environment override
    wchar_t envBuf[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"SPINE_CLI_PATH", envBuf, MAX_PATH) > 0)
    {
        std::filesystem::path p(envBuf);
        if (std::filesystem::exists(p))
        {
            return p;
        }
    }

    // 2) Standard Windows Spine installation paths
    const wchar_t* candidates[] = {
        L"C:\\Program Files\\Spine\\Spine.exe",
        L"C:\\Program Files (x86)\\Spine\\Spine.exe",
        L"C:\\Program Files\\Spine\\Spine.com",
    };
    for (const wchar_t* c : candidates)
    {
        std::filesystem::path p(c);
        if (std::filesystem::exists(p))
        {
            return p;
        }
    }
    return std::nullopt;
}

SpineImportResult ImportSpineProjectFile(
    const std::filesystem::path& spinePath,
    const SpineImportOptions& options)
{
    SpineImportResult res;
    if (!std::filesystem::exists(spinePath))
    {
        res.errorMessage = "找不到 .spine 工程文件: " + spinePath.string();
        return res;
    }

    const auto cliOpt = FindLocalSpineCli();
    if (!cliOpt.has_value())
    {
        // 若本机未装 Spine CLI，优先自动查找同目录或 export/ 子目录下的同名 .json / .skel 导出文件。
        const auto dir = spinePath.parent_path();
        const std::string stem = spinePath.stem().string();
        const std::filesystem::path fallbacks[] = {
            dir / (stem + ".json"),
            dir / "export" / (stem + ".json"),
            dir / (stem + ".skel"),
            dir / "export" / (stem + ".skel"),
        };
        for (const auto& candidate : fallbacks)
        {
            if (std::filesystem::exists(candidate))
            {
                res = ImportSpineAnyFile(candidate, options);
                res.report.warnings.push_back("未检测到 Spine CLI，已自动加载伴随导出文件: " + candidate.filename().string());
                return res;
            }
        }

        res.errorMessage =
            "未检测到本机 Spine CLI（未找到 C:\\Program Files\\Spine\\Spine.exe，也未设置 SPINE_CLI_PATH），"
            "且同目录下没有同名 .json / .skel 导出文件。\n"
            "请先在 Spine 中将工程导出为「JSON (.json) 或 Binary (.skel) + 图集 (.atlas)」，再导入 RainDoll；"
            "或安装 Spine 后重试即可自动无损转换 .spine 工程。";
        return res;
    }

    // Create a temporary export directory & Spine 4.2 export settings JSON
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() / ("raindoll_spine_import_" + std::to_string(ticks));
    std::error_code ec;
    std::filesystem::create_directories(tempDir, ec);
    const std::filesystem::path exportSettingsPath = tempDir / "export_settings.json";
    {
        std::ofstream out(exportSettingsPath, std::ios::binary | std::ios::trunc);
        out << R"({
            "class": "export-json",
            "extension": ".json",
            "format": "JSON",
            "prettyPrint": false,
            "nonessential": true,
            "cleanUp": true,
            "packAtlas": {
                "pot": false,
                "maxWidth": 4096,
                "maxHeight": 4096,
                "bleed": true,
                "premultiplyAlpha": false,
                "flattenPaths": false
            }
        })";
    }

    std::wstring cmd = L"\"" + cliOpt->wstring() + L"\" -i \"" + spinePath.wstring() +
                       L"\" -o \"" + tempDir.wstring() + L"\" -e \"" + exportSettingsPath.wstring() + L"\"";
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
    {
        std::filesystem::remove_all(tempDir, ec);
        res.errorMessage = "启动 Spine CLI 失败，请检查 Spine 安装或改用 .json / .skel 导入。";
        return res;
    }

    const DWORD waitRes = WaitForSingleObject(pi.hProcess, 60000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (waitRes != WAIT_OBJECT_0 || exitCode != 0)
    {
        std::filesystem::remove_all(tempDir, ec);
        res.errorMessage = "Spine CLI 转换 .spine 工程失败（退出码 " + std::to_string(exitCode) + "）。";
        return res;
    }

    // Find exported .json in tempDir
    std::filesystem::path exportedJson;
    for (const auto& entry : std::filesystem::directory_iterator(tempDir, ec))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".json" &&
            entry.path().filename() != "export_settings.json")
        {
            exportedJson = entry.path();
            break;
        }
    }

    if (exportedJson.empty())
    {
        std::filesystem::remove_all(tempDir, ec);
        res.errorMessage = "Spine CLI 未生成 JSON 导出文件。";
        return res;
    }

    res = ImportSpineJsonFile(exportedJson, options);
    std::filesystem::remove_all(tempDir, ec);
    return res;
}

SpineImportResult ImportSpineAnyFile(
    const std::filesystem::path& path,
    const SpineImportOptions& options)
{
    const std::string ext = ToLowerAscii(path.extension().string());
    if (ext == ".skel")
    {
        return ImportSpineBinaryFile(path, options);
    }
    if (ext == ".spine")
    {
        return ImportSpineProjectFile(path, options);
    }
    return ImportSpineJsonFile(path, options);
}
} // namespace aerig
