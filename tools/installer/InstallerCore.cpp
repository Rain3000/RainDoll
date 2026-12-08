#include "InstallerCore.h"

#include <windows.h>

#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>

namespace aerig::installer
{
namespace
{

constexpr const wchar_t* kUninstallRegKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RainDoll";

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

std::wstring NormalizeLowerPath(const std::filesystem::path& p)
{
    std::error_code ec;
    std::wstring s = std::filesystem::weakly_canonical(p, ec).wstring();
    if (ec || s.empty())
    {
        s = p.lexically_normal().wstring();
    }
    for (wchar_t& ch : s)
    {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return s;
}

bool HasInstalledPluginAt(const std::filesystem::path& pluginsRoot)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(pluginsRoot / kPluginSubDir / kPluginFileName, ec) ||
           std::filesystem::is_regular_file(pluginsRoot / kLegacySubDir / kPluginFileName, ec);
}

std::vector<std::filesystem::path> QueryRegistryAeInstallDirs()
{
    std::vector<std::filesystem::path> dirs;
    HKEY aeRoot = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Adobe\\After Effects", 0, KEY_READ | KEY_WOW64_64KEY, &aeRoot) !=
        ERROR_SUCCESS)
    {
        return dirs;
    }

    DWORD index = 0;
    wchar_t subKeyName[128]{};
    for (;;)
    {
        DWORD nameLen = static_cast<DWORD>(std::size(subKeyName));
        if (RegEnumKeyExW(aeRoot, index++, subKeyName, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
        {
            break;
        }
        HKEY verKey = nullptr;
        if (RegOpenKeyExW(aeRoot, subKeyName, 0, KEY_READ | KEY_WOW64_64KEY, &verKey) == ERROR_SUCCESS)
        {
            wchar_t pathBuf[MAX_PATH]{};
            DWORD bufBytes = sizeof(pathBuf);
            DWORD type = 0;
            if (RegQueryValueExW(verKey, L"InstallPath", nullptr, &type, reinterpret_cast<LPBYTE>(pathBuf), &bufBytes) ==
                    ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ))
            {
                std::filesystem::path installPath(pathBuf);
                if (installPath.filename() == L"Support Files" ||
                    _wcsicmp(installPath.filename().c_str(), L"Support Files") == 0)
                {
                    dirs.push_back(installPath.parent_path());
                }
                else
                {
                    dirs.push_back(installPath);
                }
            }
            RegCloseKey(verKey);
        }
    }
    RegCloseKey(aeRoot);
    return dirs;
}

} // namespace

bool IsRunningAsAdministrator()
{
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    PSID adminGroup = nullptr;
    if (!AllocateAndInitializeSid(&ntAuthority,
                                  2,
                                  SECURITY_BUILTIN_DOMAIN_RID,
                                  DOMAIN_ALIAS_RID_ADMINS,
                                  0,
                                  0,
                                  0,
                                  0,
                                  0,
                                  0,
                                  &adminGroup))
    {
        return false;
    }
    BOOL isMember = FALSE;
    const BOOL ok = CheckTokenMembership(nullptr, adminGroup, &isMember);
    FreeSid(adminGroup);
    return ok && isMember;
}

bool IsAfterEffectsRunning()
{
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool running = false;
    if (Process32FirstW(snap, &entry))
    {
        do
        {
            if (_wcsicmp(entry.szExeFile, L"AfterFX.exe") == 0)
            {
                running = true;
                break;
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return running;
}

std::vector<InstallTarget> DiscoverAeInstallTargetsInRoots(const std::vector<std::filesystem::path>& adobeRoots,
                                                           const std::vector<std::filesystem::path>& extraAeInstallDirs)
{
    std::vector<InstallTarget> targets;
    std::set<std::wstring> seen;

    auto tryAdd = [&](const std::string& label, const std::filesystem::path& root, bool isMediaCore) {
        const std::wstring key = NormalizeLowerPath(root);
        if (seen.insert(key).second)
        {
            targets.push_back(InstallTarget{
                .label = label,
                .pluginsRoot = root,
                .isMediaCore = isMediaCore,
                .alreadyInstalled = HasInstalledPluginAt(root),
            });
        }
    };

    // 1. 优先扫描 Adobe 公共 MediaCore 目录（所有 AE 版本共用）
    for (const auto& adobeRoot : adobeRoots)
    {
        std::error_code ec;
        const std::filesystem::path mediaCore = adobeRoot / L"Common" / L"Plug-ins" / L"7.0" / L"MediaCore";
        if (std::filesystem::is_directory(mediaCore, ec) || std::filesystem::is_directory(adobeRoot, ec))
        {
            tryAdd("Adobe 公共 MediaCore（推荐，所有 AE 版本通用）", mediaCore, true);
            break;
        }
    }

    // 2. 扫描每个独立安装的 After Effects 版本目录（按版本号从新到旧排序）
    std::vector<std::filesystem::path> aeDirs;
    for (const auto& adobeRoot : adobeRoots)
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(adobeRoot, ec))
        {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(adobeRoot, ec))
        {
            if (!entry.is_directory(ec))
            {
                continue;
            }
            const std::wstring name = entry.path().filename().wstring();
            if (name.rfind(L"Adobe After Effects", 0) == 0)
            {
                aeDirs.push_back(entry.path());
            }
        }
    }
    for (const auto& extra : extraAeInstallDirs)
    {
        aeDirs.push_back(extra);
    }

    std::sort(aeDirs.begin(), aeDirs.end(), [](const auto& a, const auto& b) {
        return a.filename().wstring() > b.filename().wstring();
    });

    for (const auto& aeDir : aeDirs)
    {
        std::error_code ec;
        const std::filesystem::path plugins = aeDir / L"Support Files" / L"Plug-ins";
        if (std::filesystem::is_directory(plugins, ec))
        {
            const std::string name = WideToUtf8(aeDir.filename().wstring());
            tryAdd(name + "（仅此版本）", plugins, false);
        }
    }

    return targets;
}

std::vector<InstallTarget> DiscoverAeInstallTargets()
{
    std::vector<std::filesystem::path> adobeRoots;
    wchar_t pfBuf[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"ProgramFiles", pfBuf, static_cast<DWORD>(std::size(pfBuf))) > 0)
    {
        adobeRoots.push_back(std::filesystem::path(pfBuf) / L"Adobe");
    }
    if (GetEnvironmentVariableW(L"ProgramFiles(x86)", pfBuf, static_cast<DWORD>(std::size(pfBuf))) > 0)
    {
        adobeRoots.push_back(std::filesystem::path(pfBuf) / L"Adobe");
    }
    return DiscoverAeInstallTargetsInRoots(adobeRoots, QueryRegistryAeInstallDirs());
}

InstallOutcome InstallPluginPayload(const std::filesystem::path& pluginsRoot,
                                    std::span<const std::uint8_t> aexBytes)
{
    InstallOutcome out;
    if (pluginsRoot.empty())
    {
        out.message = "安装目录为空。";
        return out;
    }
    if (aexBytes.empty())
    {
        out.message = "安装包内未找到 RainDoll.aex 插件数据。";
        return out;
    }

    try
    {
        std::error_code ec;
        const std::filesystem::path targetDir = pluginsRoot / kPluginSubDir;
        std::filesystem::create_directories(targetDir, ec);
        if (ec)
        {
            out.message = "无法创建插件目录（可能需要管理员权限）：" + ec.message();
            return out;
        }

        const std::filesystem::path targetFile = targetDir / kPluginFileName;
        {
            std::ofstream f(targetFile, std::ios::binary | std::ios::trunc);
            if (!f.is_open())
            {
                out.message = "无法写入 RainDoll.aex（请确认已关闭 After Effects 并具备管理员权限）。";
                return out;
            }
            f.write(reinterpret_cast<const char*>(aexBytes.data()), static_cast<std::streamsize>(aexBytes.size()));
            f.flush();
            if (!f.good())
            {
                out.message = "写入 RainDoll.aex 时发生磁盘错误。";
                return out;
            }
        }

        // 校验写入文件字节完全一致
        std::ifstream verify(targetFile, std::ios::binary | std::ios::ate);
        if (!verify.is_open() || static_cast<std::size_t>(verify.tellg()) != aexBytes.size())
        {
            out.message = "安装后文件大小校验失败。";
            return out;
        }
        verify.seekg(0, std::ios::beg);
        std::vector<std::uint8_t> diskBytes(aexBytes.size());
        verify.read(reinterpret_cast<char*>(diskBytes.data()), static_cast<std::streamsize>(diskBytes.size()));
        if (std::memcmp(diskBytes.data(), aexBytes.data(), aexBytes.size()) != 0)
        {
            out.message = "安装后文件完整性校验失败。";
            return out;
        }

        // 清理旧版 Rig\Rig.aex / Rig\RainDoll.aex，避免 AE 因相同匹配名 AERig 冲突
        const std::filesystem::path legacyDir = pluginsRoot / kLegacySubDir;
        for (const wchar_t* legacyName : {kLegacyFileName, kPluginFileName})
        {
            const std::filesystem::path p = legacyDir / legacyName;
            if (std::filesystem::is_regular_file(p, ec))
            {
                if (std::filesystem::remove(p, ec))
                {
                    ++out.removedLegacyCount;
                }
            }
        }
        if (std::filesystem::is_directory(legacyDir, ec) && std::filesystem::is_empty(legacyDir, ec))
        {
            std::filesystem::remove(legacyDir, ec);
        }

        out.ok = true;
        out.installedPath = targetFile;
        out.message = "RainDoll 已成功安装！请重启 After Effects，在「效果 → RainDoll → RainDoll」中即可使用。";
        return out;
    }
    catch (const std::exception& ex)
    {
        out.message = std::string("安装异常：") + ex.what();
        return out;
    }
}

InstallOutcome UninstallPluginFromTarget(const std::filesystem::path& pluginsRoot)
{
    InstallOutcome out;
    if (pluginsRoot.empty())
    {
        out.message = "卸载目录为空。";
        return out;
    }

    try
    {
        std::error_code ec;
        int removed = 0;
        const std::filesystem::path dirs[] = {pluginsRoot / kPluginSubDir, pluginsRoot / kLegacySubDir};
        for (const auto& dir : dirs)
        {
            for (const wchar_t* name : {kPluginFileName, kLegacyFileName})
            {
                const std::filesystem::path file = dir / name;
                if (std::filesystem::is_regular_file(file, ec))
                {
                    if (!std::filesystem::remove(file, ec))
                    {
                        out.message = "无法删除插件文件（请先关闭 After Effects 并以管理员权限运行）。";
                        return out;
                    }
                    ++removed;
                }
            }
            if (std::filesystem::is_directory(dir, ec) && std::filesystem::is_empty(dir, ec))
            {
                std::filesystem::remove(dir, ec);
            }
        }

        out.ok = true;
        out.removedLegacyCount = removed;
        out.message = (removed > 0) ? "RainDoll 已成功卸载，重启 After Effects 后生效。"
                                    : "该目录下未检测到已安装的 RainDoll 插件。";
        return out;
    }
    catch (const std::exception& ex)
    {
        out.message = std::string("卸载异常：") + ex.what();
        return out;
    }
}

bool RegisterWindowsUninstallEntry(const std::filesystem::path& setupExeSourcePath,
                                   const std::filesystem::path& installedPluginsRoot)
{
    std::filesystem::path uninstallerPath = setupExeSourcePath;
    PWSTR programData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &programData)) && programData != nullptr)
    {
        const std::filesystem::path appDir = std::filesystem::path(programData) / L"RainDoll";
        CoTaskMemFree(programData);
        std::error_code ec;
        std::filesystem::create_directories(appDir, ec);
        const std::filesystem::path copied = appDir / L"RainDollSetup.exe";
        if (!setupExeSourcePath.empty() && std::filesystem::is_regular_file(setupExeSourcePath, ec))
        {
            if (NormalizeLowerPath(setupExeSourcePath) != NormalizeLowerPath(copied))
            {
                std::filesystem::copy_file(setupExeSourcePath, copied, std::filesystem::copy_options::overwrite_existing, ec);
            }
            if (std::filesystem::is_regular_file(copied, ec))
            {
                uninstallerPath = copied;
            }
        }
    }

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        kUninstallRegKey,
                        0,
                        nullptr,
                        0,
                        KEY_WRITE | KEY_WOW64_64KEY,
                        nullptr,
                        &key,
                        nullptr) != ERROR_SUCCESS)
    {
        return false;
    }

    auto setStr = [key](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(key,
                       name,
                       0,
                       REG_SZ,
                       reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    auto setDword = [key](const wchar_t* name, DWORD val) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    const std::wstring uninstallCmd = L"\"" + uninstallerPath.wstring() + L"\" --uninstall";
    setStr(L"DisplayName", L"RainDoll for After Effects");
    setStr(L"DisplayVersion", L"0.3.1");
    setStr(L"Publisher", L"RainDoll");
    setStr(L"InstallLocation", installedPluginsRoot.wstring());
    setStr(L"UninstallString", uninstallCmd);
    setDword(L"NoModify", 1);
    setDword(L"NoRepair", 1);
    RegCloseKey(key);
    return true;
}

bool UnregisterWindowsUninstallEntry()
{
    const LONG res = RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kUninstallRegKey, KEY_WOW64_64KEY, 0);
    return res == ERROR_SUCCESS || res == ERROR_FILE_NOT_FOUND;
}

std::filesystem::path ReadRegisteredInstallRoot()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kUninstallRegKey, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
    {
        return {};
    }
    wchar_t buf[MAX_PATH]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    std::filesystem::path out;
    if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bytes) ==
            ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ))
    {
        out = buf;
    }
    RegCloseKey(key);
    return out;
}

std::vector<std::uint8_t> LoadEmbeddedResourceBytesFromCurrentModule(int resourceId)
{
    const HMODULE mod = GetModuleHandleW(nullptr);
    const HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(resourceId), MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (res == nullptr)
    {
        return {};
    }
    const DWORD size = SizeofResource(mod, res);
    const HGLOBAL loaded = LoadResource(mod, res);
    const void* ptr = loaded != nullptr ? LockResource(loaded) : nullptr;
    if (ptr == nullptr || size == 0)
    {
        return {};
    }
    const auto* bytes = static_cast<const std::uint8_t*>(ptr);
    return std::vector<std::uint8_t>(bytes, bytes + size);
}

std::vector<std::uint8_t> LoadEmbeddedResourceBytes(const std::filesystem::path& modulePath, int resourceId)
{
    const HMODULE mod = LoadLibraryExW(modulePath.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (mod == nullptr)
    {
        return {};
    }
    std::vector<std::uint8_t> out;
    const HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(resourceId), MAKEINTRESOURCEW(10));
    if (res != nullptr)
    {
        const DWORD size = SizeofResource(mod, res);
        const HGLOBAL loaded = LoadResource(mod, res);
        const void* ptr = loaded != nullptr ? LockResource(loaded) : nullptr;
        if (ptr != nullptr && size > 0)
        {
            const auto* bytes = static_cast<const std::uint8_t*>(ptr);
            out.assign(bytes, bytes + size);
        }
    }
    FreeLibrary(mod);
    return out;
}

} // namespace aerig::installer
