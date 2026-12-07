#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "CrashDialog.h"
#include "CrashReporter.h"
#include "DocumentSerialization.h"
#include "EditorSession.h"
#include "nlohmann/json.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{

struct ScopedTempCrashDir
{
    std::filesystem::path dir;

    ScopedTempCrashDir()
    {
        wchar_t tempBuf[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempBuf);
        dir = std::filesystem::path(tempBuf) / (L"RainDollCrashTest_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        SetEnvironmentVariableW(L"RAINDOLL_CRASH_DIR", dir.c_str());
    }

    ~ScopedTempCrashDir()
    {
        SetEnvironmentVariableW(L"RAINDOLL_CRASH_DIR", nullptr);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::filesystem::path PathFromUtf8(const std::string& utf8)
{
    if (utf8.empty())
    {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(needed > 0 ? needed : 0), L'\0');
    if (needed > 0)
    {
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    }
    return std::filesystem::path(wide);
}

std::string ReadAllBytesAsString(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("Breadcrumbs and error report summary")
{
    ScopedTempCrashDir tempDir;
    aerig::crash::ClearBreadcrumbsForTest();
    aerig::crash::RecordBreadcrumb("Editor", "Opened test scene");
    aerig::crash::RecordBreadcrumb("PsdImport", "Loaded 4 layers");

    aerig::RigDocument doc;
    doc.bones.push_back({1, "Root", 0, {}, 100.0f});
    const auto summary = aerig::crash::SummarizeDocument(doc, 1920, 1080, "TestComp");
    const auto report =
        aerig::crash::BuildErrorReport("PsdImport", "导入 PSD 失败", "文件已损坏", "After Effects", &summary, "WARP");

    CHECK(!report.reportId.empty());
    CHECK(report.severity == aerig::crash::ReportSeverity::Error);
    CHECK(report.docSummary.boneCount == 1);
    CHECK(report.recentBreadcrumbs.find("Loaded 4 layers") != std::string::npos);

    const std::string text = aerig::crash::FormatReportSummaryText(report);
    CHECK(text.find("导入 PSD 失败") != std::string::npos);
    CHECK(text.find("1920 x 1080") != std::string::npos);

    const auto parsed = nlohmann::json::parse(aerig::crash::SerializeReportJson(report));
    CHECK(parsed["schemaVersion"] == 1);
    CHECK(parsed["source"] == "PsdImport");
    CHECK(parsed["documentSummary"]["boneCount"] == 1);
}

TEST_CASE("Crash guard captures C++ exception and saves valid emergency backup")
{
    ScopedTempCrashDir tempDir;
    aerig::RigDocument doc;
    doc.color = aerig::ColorRgba{0.2f, 0.4f, 0.8f, 1.0f};
    doc.bones.push_back({1, "Spine", 0, {{10.0f, 20.0f}, 0.5f}, 80.0f});

    const auto guarded = aerig::crash::ExecuteWithCrashGuard(
        "UnitTestCpp",
        "Test",
        []() { throw std::runtime_error("simulated cpp failure"); },
        [&]() -> std::optional<aerig::RigDocument> { return doc; },
        [&]() { return aerig::crash::SummarizeDocument(doc, 1280, 720, "BackupTest"); },
        "WARP");

    CHECK(!guarded.ok);
    CHECK(guarded.crashed);
    CHECK(guarded.report.severity == aerig::crash::ReportSeverity::Crash);
    CHECK(guarded.report.message.find("simulated cpp failure") != std::string::npos);
    CHECK(!guarded.report.backupDocumentPath.empty());

    // 验证紧急备份文件能无损反序列化回来
    std::ifstream in(PathFromUtf8(guarded.report.backupDocumentPath), std::ios::binary);
    REQUIRE(in.is_open());
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(raw.size());
    if (!raw.empty())
    {
        std::memcpy(bytes.data(), raw.data(), raw.size());
    }
    const auto restored = aerig::DeserializeDocument(bytes);
    REQUIRE(restored.document.has_value());
    CHECK(restored.document->bones.size() == 1);
    CHECK(restored.document->bones[0].name == "Spine");
}

TEST_CASE("Crash guard captures SEH exception, writes minidump and exports valid zip")
{
    ScopedTempCrashDir tempDir;

    const auto guarded = aerig::crash::ExecuteWithCrashGuard(
        "UnitTestSeh",
        "Test",
        []() { RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr); });

    CHECK(!guarded.ok);
    CHECK(guarded.crashed);
    CHECK(guarded.report.exceptionCode == EXCEPTION_ACCESS_VIOLATION);
    CHECK(guarded.report.exceptionName == "EXCEPTION_ACCESS_VIOLATION");
    CHECK(!guarded.report.minidumpPath.empty());

    const std::string dumpBytes = ReadAllBytesAsString(PathFromUtf8(guarded.report.minidumpPath));
    REQUIRE(dumpBytes.size() > 64);
    CHECK(dumpBytes.compare(0, 4, "MDMP") == 0);

    const auto exported = aerig::crash::ExportDiagnosticBundle(guarded.report);
    REQUIRE(exported.ok);
    CHECK(std::filesystem::exists(exported.zipPath));

    const std::string zipBytes = ReadAllBytesAsString(exported.zipPath);
    REQUIRE(zipBytes.size() > 100);
    CHECK(zipBytes[0] == 'P');
    CHECK(zipBytes[1] == 'K');
    CHECK(zipBytes[2] == 0x03);
    CHECK(zipBytes[3] == 0x04);
    CHECK(zipBytes.find("summary.txt") != std::string::npos);
    CHECK(zipBytes.find("report.json") != std::string::npos);
    CHECK(zipBytes.find("crash.dmp") != std::string::npos);
}

TEST_CASE("Online upload returns unconfigured cleanly and succeeds against local loopback server")
{
    ScopedTempCrashDir tempDir;
    const auto report = aerig::crash::BuildErrorReport("UploadTest", "上传测试", "测试负载", "Test");

    // 1. 未配置端点时返回 configured=false
    aerig::crash::UploadConfig emptyCfg;
    const auto unconf = aerig::crash::UploadCrashReport(report, emptyCfg);
    CHECK(!unconf.configured);
    CHECK(!unconf.ok);

    // 2. 启动本地回环 HTTP 服务验证真实 WinHTTP POST
    WSADATA wsa{};
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    REQUIRE(listenSock != INVALID_SOCKET);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0; // 自动分配空闲端口
    REQUIRE(bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    REQUIRE(listen(listenSock, 1) == 0);

    int addrLen = sizeof(addr);
    REQUIRE(getsockname(listenSock, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0);
    const unsigned short port = ntohs(addr.sin_port);

    std::string receivedRequest;
    std::thread serverThread([&]() {
        SOCKET client = accept(listenSock, nullptr, nullptr);
        if (client != INVALID_SOCKET)
        {
            DWORD timeoutMs = 2000;
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            char buf[4096]{};
            std::size_t expectedTotal = 0;
            for (;;)
            {
                const int n = recv(client, buf, sizeof(buf), 0);
                if (n <= 0)
                {
                    break;
                }
                receivedRequest.append(buf, static_cast<std::size_t>(n));
                if (expectedTotal == 0)
                {
                    const std::size_t hdrEnd = receivedRequest.find("\r\n\r\n");
                    if (hdrEnd != std::string::npos)
                    {
                        std::size_t contentLen = 0;
                        const std::size_t clPos = receivedRequest.find("Content-Length:");
                        if (clPos != std::string::npos && clPos < hdrEnd)
                        {
                            contentLen = static_cast<std::size_t>(std::atoi(receivedRequest.c_str() + clPos + 15));
                        }
                        expectedTotal = hdrEnd + 4 + contentLen;
                    }
                }
                if (expectedTotal > 0 && receivedRequest.size() >= expectedTotal)
                {
                    break;
                }
            }
            const char* resp = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK";
            send(client, resp, static_cast<int>(std::strlen(resp)), 0);
            closesocket(client);
        }
        closesocket(listenSock);
    });

    aerig::crash::UploadConfig liveCfg;
    liveCfg.endpointUrl = "http://127.0.0.1:" + std::to_string(port) + "/report";
    liveCfg.mode = "webhook";
    liveCfg.authToken = "test-secret";

    const auto uploaded = aerig::crash::UploadCrashReport(report, liveCfg);
    serverThread.join();
    WSACleanup();

    CHECK(uploaded.configured);
    CHECK(uploaded.ok);
    CHECK(uploaded.httpStatus == 200);
    CHECK(receivedRequest.find("POST /report") != std::string::npos);
    CHECK(receivedRequest.find("Bearer test-secret") != std::string::npos);
    CHECK(receivedRequest.find(report.reportId) != std::string::npos);
}

TEST_CASE("Feishu mode formats interactive card with signature and parses code response")
{
    ScopedTempCrashDir tempDir;
    auto report = aerig::crash::BuildErrorReport("FeishuTest", "飞书推送测试", "验证卡片格式与签名", "After Effects");
    report.severity = aerig::crash::ReportSeverity::Crash;
    report.userDescription = "导入 16 位 PSD 时触发";
    report.userContact = "test@example.com";

    WSADATA wsa{};
    REQUIRE(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    REQUIRE(listenSock != INVALID_SOCKET);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    REQUIRE(bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    REQUIRE(listen(listenSock, 1) == 0);
    int addrLen = sizeof(addr);
    REQUIRE(getsockname(listenSock, reinterpret_cast<sockaddr*>(&addr), &addrLen) == 0);
    const unsigned short port = ntohs(addr.sin_port);

    std::string receivedBody;
    std::thread serverThread([&]() {
        SOCKET client = accept(listenSock, nullptr, nullptr);
        if (client != INVALID_SOCKET)
        {
            DWORD timeoutMs = 2000;
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            std::string raw;
            char buf[4096]{};
            std::size_t expectedTotal = 0;
            std::size_t hdrEnd = std::string::npos;
            for (;;)
            {
                const int n = recv(client, buf, sizeof(buf), 0);
                if (n <= 0)
                {
                    break;
                }
                raw.append(buf, static_cast<std::size_t>(n));
                if (expectedTotal == 0)
                {
                    hdrEnd = raw.find("\r\n\r\n");
                    if (hdrEnd != std::string::npos)
                    {
                        std::size_t contentLen = 0;
                        const std::size_t clPos = raw.find("Content-Length:");
                        if (clPos != std::string::npos && clPos < hdrEnd)
                        {
                            contentLen = static_cast<std::size_t>(std::atoi(raw.c_str() + clPos + 15));
                        }
                        expectedTotal = hdrEnd + 4 + contentLen;
                    }
                }
                if (expectedTotal > 0 && raw.size() >= expectedTotal)
                {
                    break;
                }
            }
            if (hdrEnd != std::string::npos)
            {
                receivedBody = raw.substr(hdrEnd + 4);
            }
            const char* resp =
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 27\r\nConnection: close\r\n\r\n"
                "{\"code\":0,\"msg\":\"success\"}";
            send(client, resp, static_cast<int>(std::strlen(resp)), 0);
            closesocket(client);
        }
        closesocket(listenSock);
    });

    aerig::crash::UploadConfig feishuCfg;
    feishuCfg.endpointUrl = "http://127.0.0.1:" + std::to_string(port) + "/feishu";
    feishuCfg.mode = "feishu";
    feishuCfg.authToken = "feishu-signing-secret";

    const auto uploaded = aerig::crash::UploadCrashReport(report, feishuCfg);
    serverThread.join();
    WSACleanup();

    CHECK(uploaded.configured);
    CHECK(uploaded.ok);
    const auto parsed = nlohmann::json::parse(receivedBody);
    CHECK(parsed["msg_type"] == "interactive");
    CHECK(parsed["card"]["header"]["template"] == "red");
    CHECK(parsed.contains("timestamp"));
    CHECK(parsed.contains("sign"));
    CHECK(!parsed["sign"].get<std::string>().empty());
    CHECK(parsed["card"]["elements"][0]["content"].get<std::string>().find("飞书推送测试") != std::string::npos);
}

TEST_CASE("Crash dialog opens, auto-closes cleanly and leaves no WM_QUIT")
{
    ScopedTempCrashDir tempDir;
    auto report = aerig::crash::BuildErrorReport("DialogSmoke", "弹窗冒烟测试", "自动关闭验证", "Test");

    aerig::crash::CrashDialogOptions opts;
    opts.autoCloseAfterMs = 250;
    const auto res = aerig::crash::ShowCrashReportDialog(report, opts);
    CHECK(res.shown);

    MSG leaked{};
    const bool hasQuit = PeekMessageW(&leaked, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) != 0;
    CHECK(!hasQuit);
}

TEST_CASE("Emergency backup discovery, pending marker, load, delete and session undo")
{
    ScopedTempCrashDir tempDir;
    CHECK(aerig::crash::ListCrashBackups().empty());
    CHECK(!aerig::crash::PeekPendingCrashBackup().has_value());

    aerig::RigDocument backupDoc;
    backupDoc.color = aerig::ColorRgba{0.1f, 0.9f, 0.3f, 1.0f};
    backupDoc.bones.push_back({1, "RecoveredBone", 0, {{42.0f, 84.0f}, 0.25f}, 120.0f});

    const std::string savedPath = aerig::crash::SaveEmergencyDocumentBackup(backupDoc, "RD-TEST-RECOVERY");
    REQUIRE(!savedPath.empty());

    const auto pending = aerig::crash::PeekPendingCrashBackup();
    REQUIRE(pending.has_value());
    CHECK(pending->fileName == "RD-TEST-RECOVERY.arig");
    CHECK(pending->fileSizeBytes > 0);

    const auto list = aerig::crash::ListCrashBackups();
    REQUIRE(list.size() == 1);
    CHECK(list[0].fileName == "RD-TEST-RECOVERY.arig");

    std::string loadErr;
    const auto restored = aerig::crash::LoadEmergencyDocumentBackup(pending->filePath, loadErr);
    REQUIRE(restored.has_value());
    CHECK(restored->bones.size() == 1);
    CHECK(restored->bones[0].name == "RecoveredBone");

    // 验证 EditorSession 恢复走命令系统并支持一步撤销/重做
    aerig::RigDocument originalDoc;
    originalDoc.bones.push_back({1, "OriginalBone", 0, {}, 50.0f});
    aerig::EditorSession session(originalDoc);
    REQUIRE(session.ReplaceDocumentFromBackup(*restored) == aerig::CommandResult::Applied);
    CHECK(session.Document().bones.size() == 1);
    CHECK(session.Document().bones[0].name == "RecoveredBone");
    CHECK(session.CanUndo());

    CHECK(session.Undo());
    CHECK(session.Document().bones[0].name == "OriginalBone");
    CHECK(session.Redo());
    CHECK(session.Document().bones[0].name == "RecoveredBone");

    aerig::crash::ClearPendingCrashBackup();
    CHECK(!aerig::crash::PeekPendingCrashBackup().has_value());
    CHECK(aerig::crash::DeleteCrashBackup(pending->filePath));
    CHECK(aerig::crash::ListCrashBackups().empty());
}
