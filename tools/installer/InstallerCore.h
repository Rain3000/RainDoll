#pragma once

// RainDoll 安装程序核心逻辑（纯 C++20 + Win32，不包含 GUI，便于单元测试）。

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace aerig::installer
{

constexpr const wchar_t* kPluginFileName = L"RainDoll.aex";
constexpr const wchar_t* kPluginSubDir = L"RainDoll";
constexpr const wchar_t* kLegacySubDir = L"Rig";
constexpr const wchar_t* kLegacyFileName = L"Rig.aex";
constexpr const char* kInstallerVersion = "0.3.0";

struct InstallTarget
{
    std::string label;                  // 展示给用户的名称（UTF-8）
    std::filesystem::path pluginsRoot;  // 例如 C:\Program Files\Adobe\Common\Plug-ins\7.0\MediaCore
    bool isMediaCore = false;
    bool alreadyInstalled = false;
};

struct InstallOutcome
{
    bool ok = false;
    std::filesystem::path installedPath;
    int removedLegacyCount = 0;
    std::string message;
};

// 检测当前系统是否以管理员权限运行。
bool IsRunningAsAdministrator();

// 检测 AfterFX.exe 当前是否正在运行。
bool IsAfterEffectsRunning();

// 在指定 Adobe 根目录列表中扫描 AE 安装与 MediaCore 目录（纯逻辑，供生产与单元测试共用）。
std::vector<InstallTarget> DiscoverAeInstallTargetsInRoots(const std::vector<std::filesystem::path>& adobeRoots,
                                                           const std::vector<std::filesystem::path>& extraAeInstallDirs = {});

// 扫描本机所有已安装的 After Effects 版本与 Adobe 公共 MediaCore 目录。
std::vector<InstallTarget> DiscoverAeInstallTargets();

// 将 RainDoll.aex 字节流安装到 <pluginsRoot>\RainDoll\RainDoll.aex，
// 校验字节完整性，并自动清理同目录下的旧版 Rig\Rig.aex / Rig\RainDoll.aex 防止 AE 重复加载。
InstallOutcome InstallPluginPayload(const std::filesystem::path& pluginsRoot,
                                    std::span<const std::uint8_t> aexBytes);

// 从指定 <pluginsRoot> 卸载 RainDoll（含旧版 Rig 目录残留）。
InstallOutcome UninstallPluginFromTarget(const std::filesystem::path& pluginsRoot);

// 在 Windows「设置 → 应用」注册/注销 RainDoll 卸载项。
bool RegisterWindowsUninstallEntry(const std::filesystem::path& setupExeSourcePath,
                                   const std::filesystem::path& installedPluginsRoot);
bool UnregisterWindowsUninstallEntry();

// 从已注册的卸载项读取上次安装目录（用于 --uninstall）。
std::filesystem::path ReadRegisteredInstallRoot();

// 从任意可执行文件中读取嵌入的 RCDATA 资源字节（供安装程序自身与单元测试使用）。
std::vector<std::uint8_t> LoadEmbeddedResourceBytes(const std::filesystem::path& modulePath, int resourceId);
std::vector<std::uint8_t> LoadEmbeddedResourceBytesFromCurrentModule(int resourceId);

} // namespace aerig::installer
