#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "InstallerCore.h"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace
{
struct TempSandbox
{
    std::filesystem::path root;

    TempSandbox()
    {
        wchar_t tmp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp);
        root = std::filesystem::path(tmp) / (L"RainDollInstallerTest_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root, ec);
    }

    ~TempSandbox()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

std::vector<std::uint8_t> ReadBytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open())
    {
        return {};
    }
    const auto sz = in.tellg();
    if (sz <= 0)
    {
        return {};
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(sz));
    in.read(reinterpret_cast<char*>(out.data()), sz);
    return out;
}
} // namespace

TEST_CASE("DiscoverAeInstallTargetsInRoots finds MediaCore first and sorts AE versions descending")
{
    TempSandbox box;
    const auto adobe = box.root / L"Adobe";
    std::filesystem::create_directories(adobe / L"Common" / L"Plug-ins" / L"7.0" / L"MediaCore");
    std::filesystem::create_directories(adobe / L"Adobe After Effects 2024" / L"Support Files" / L"Plug-ins");
    std::filesystem::create_directories(adobe / L"Adobe After Effects 2026" / L"Support Files" / L"Plug-ins");

    const auto targets = aerig::installer::DiscoverAeInstallTargetsInRoots({adobe});
    REQUIRE(targets.size() == 3);
    CHECK(targets[0].isMediaCore);
    CHECK(targets[1].label.find("2026") != std::string::npos);
    CHECK(targets[2].label.find("2024") != std::string::npos);
}

TEST_CASE("InstallPluginPayload verifies bytes, cleans legacy Rig.aex and Uninstall removes cleanly")
{
    TempSandbox box;
    const auto pluginsRoot = box.root / L"MediaCore";
    const auto legacyDir = pluginsRoot / L"Rig";
    std::filesystem::create_directories(legacyDir);
    {
        std::ofstream legacy(legacyDir / L"Rig.aex", std::ios::binary);
        legacy << "legacy-rig-binary";
    }

    const std::vector<std::uint8_t> payload = {'M', 'Z', 0x90, 0x00, 0x03, 0x00, 0x52, 0x44};
    const auto inst = aerig::installer::InstallPluginPayload(pluginsRoot, payload);
    REQUIRE(inst.ok);
    CHECK(inst.removedLegacyCount == 1);
    CHECK(std::filesystem::is_regular_file(pluginsRoot / L"RainDoll" / L"RainDoll.aex"));
    CHECK(!std::filesystem::exists(legacyDir / L"Rig.aex"));
    CHECK(ReadBytes(inst.installedPath) == payload);

    const auto uninst = aerig::installer::UninstallPluginFromTarget(pluginsRoot);
    REQUIRE(uninst.ok);
    CHECK(uninst.removedLegacyCount == 1);
    CHECK(!std::filesystem::exists(pluginsRoot / L"RainDoll" / L"RainDoll.aex"));
}

TEST_CASE("RainDollSetup.exe embeds exact byte-for-byte RainDoll.aex payload")
{
    const std::filesystem::path aexPath(RAINDOLL_TEST_AEX_PATH);
    const std::filesystem::path setupPath(RAINDOLL_TEST_SETUP_PATH);
    REQUIRE(std::filesystem::is_regular_file(aexPath));
    REQUIRE(std::filesystem::is_regular_file(setupPath));

    const auto diskAex = ReadBytes(aexPath);
    const auto embeddedAex = aerig::installer::LoadEmbeddedResourceBytes(setupPath, 201);
    REQUIRE(!diskAex.empty());
    REQUIRE(embeddedAex.size() == diskAex.size());
    CHECK(std::memcmp(embeddedAex.data(), diskAex.data(), diskAex.size()) == 0);
}
