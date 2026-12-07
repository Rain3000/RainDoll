#pragma once

// RainDoll 崩溃与错误收集、紧急备份、诊断包导出与预留在线上报模块。
//
// 设计约束（AGENTS.md）：
//   - 不包含任何 After Effects SDK 头文件；
//   - 仅依赖 Windows 系统库（kernel32 / dbghelp 动态加载 / winhttp / dxgi）与 core/；
//   - 捕获 SEH 硬件崩溃与 C++ 异常时安全写入 .dmp 与文档备份，避免二次崩溃。

#include "RigDocument.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aerig::crash
{

enum class ReportSeverity
{
    Error,
    Crash
};

struct DocumentSummary
{
    std::string docTitle;
    int canvasWidth = 0;
    int canvasHeight = 0;
    std::size_t layerCount = 0;
    std::size_t boneCount = 0;
    std::size_t meshCount = 0;
    std::size_t pinCount = 0;
    std::size_t animationCount = 0;
};

struct SystemEnvironment
{
    std::string rainDollVersion;
    std::string hostMode;      // "After Effects" / "Standalone" / "Test"
    std::string osVersion;     // e.g. "Windows 10/11 (10.0.22631)"
    std::string gpuInfo;       // DXGI adapter description
    std::string renderBackend; // e.g. "WARP" / "D3D11 Hardware"
    std::uint32_t processId = 0;
    std::uint32_t threadId = 0;
};

struct CrashReportData
{
    std::string reportId;
    std::string timestampUtc;
    ReportSeverity severity = ReportSeverity::Error;
    std::string source;        // e.g. "EditorThread", "AeEffectMain", "PsdImport"
    std::string title;         // 中文简短标题
    std::string message;       // 中文或技术错误描述
    std::uint32_t exceptionCode = 0;
    std::string exceptionName; // e.g. "EXCEPTION_ACCESS_VIOLATION"
    std::string stackTrace;
    SystemEnvironment env;
    DocumentSummary docSummary;
    std::string recentBreadcrumbs;
    std::string editorLogTail;
    std::string minidumpPath;       // UTF-8 路径，崩溃时生成
    std::string backupDocumentPath; // UTF-8 路径，紧急文档备份
    std::string userDescription;    // 用户填写的复现步骤
    std::string userContact;        // 用户选填联系方式
    bool includeLogs = true;
    bool includeDump = true;
};

struct UploadConfig
{
    std::string endpointUrl; // 空字符串表示尚未配置在线接收端
    std::string mode = "webhook"; // "webhook" | "sentry"
    std::string authToken;
    std::string feedbackUrl; // 可选：离线时的网页反馈链接
};

struct UploadResult
{
    bool configured = false;
    bool ok = false;
    int httpStatus = 0;
    std::string message;
};

struct ExportBundleResult
{
    bool ok = false;
    std::filesystem::path zipPath;
    std::filesystem::path folderPath;
    std::string errorMessage;
};

struct GuardedCallResult
{
    bool ok = true;
    bool crashed = false;
    CrashReportData report;
};

// 记录一条操作轨迹（线程安全，保留最近 64 条）。
void RecordBreadcrumb(std::string_view category, std::string_view detail);

// 获取当前轨迹文本（按时间顺序）。
std::string FormatRecentBreadcrumbs();

// 清空轨迹（主要用于单元测试）。
void ClearBreadcrumbsForTest();

// 生成唯一报告编号（例如 RD-20261206-130512-A3F1）。
std::string GenerateReportId();

// 收集本机系统、显卡与版本环境信息。
SystemEnvironment CollectSystemEnvironment(std::string_view hostMode, std::string_view renderBackend = "");

// 从文档提取不含像素隐私的统计摘要。
DocumentSummary SummarizeDocument(const RigDocument& doc,
                                  int canvasWidth = 0,
                                  int canvasHeight = 0,
                                  std::string_view docTitle = "");

// 构建一份普通错误报告（用于 PSD/PNG 导入失败、渲染初始化失败、手动反馈等）。
CrashReportData BuildErrorReport(std::string_view source,
                                 std::string_view title,
                                 std::string_view message,
                                 std::string_view hostMode,
                                 const DocumentSummary* docSummary = nullptr,
                                 std::string_view renderBackend = "");

// 将报告格式化为可读的纯文本摘要（用于「复制摘要」与 summary.txt）。
std::string FormatReportSummaryText(const CrashReportData& report);

// 将报告序列化为结构化 JSON（UTF-8）。
std::string SerializeReportJson(const CrashReportData& report);

// 返回本地报告根目录（支持环境变量 RAINDOLL_CRASH_DIR 覆盖，默认 %LOCALAPPDATA%\RainDoll\CrashReports）。
std::filesystem::path GetCrashReportsRootDir();

// 返回紧急文档备份目录（默认 %LOCALAPPDATA%\RainDoll\CrashBackups）。
std::filesystem::path GetCrashBackupsDir();

struct CrashBackupInfo
{
    std::filesystem::path filePath;
    std::string fileName;
    std::string displayTime;
    std::uint64_t fileSizeBytes = 0;
};

// 尝试将当前文档序列化为 .arig 紧急备份文件，成功返回 UTF-8 路径，并标记为待提示恢复。
std::string SaveEmergencyDocumentBackup(const RigDocument& doc, std::string_view reportId);

// 列出本地崩溃备份目录下的全部 .arig 备份文件（按修改时间从新到旧排序）。
std::vector<CrashBackupInfo> ListCrashBackups();

// 检查是否存在尚未提示用户处理的最新崩溃备份。
std::optional<CrashBackupInfo> PeekPendingCrashBackup();

// 清除「待提示恢复」标记（用户选择恢复、保留或删除后调用）。
void ClearPendingCrashBackup();

// 从指定 .arig 备份文件反序列化恢复文档。
std::optional<RigDocument> LoadEmergencyDocumentBackup(const std::filesystem::path& filePath, std::string& outError);

// 删除指定的崩溃备份文件。
bool DeleteCrashBackup(const std::filesystem::path& filePath);

// 导出本地诊断文件夹并打包为标准 .zip 压缩包。
// targetZipPath 为空时自动保存到 %LOCALAPPDATA%\RainDoll\CrashReports\<reportId>.zip。
ExportBundleResult ExportDiagnosticBundle(const CrashReportData& report,
                                          const std::filesystem::path& targetZipPath = {});

// 读取在线上报配置（优先读环境变量 RAINDOLL_REPORT_ENDPOINT / RAINDOLL_REPORT_MODE / RAINDOLL_REPORT_TOKEN，
// 其次读 %LOCALAPPDATA%\RainDoll\crash_reporter.json）。
UploadConfig LoadUploadConfig();

// 上传报告到已配置的在线接收端（Webhook 或 Sentry DSN）。
// 若未配置 endpointUrl，返回 configured=false, ok=false 并附带说明。
UploadResult UploadCrashReport(const CrashReportData& report, const UploadConfig& config);

// 使用 Win32 SEH + C++ 异常双层保护执行回调：
//   - 捕获访问冲突、除零等硬件崩溃并自动写 .dmp + 堆栈；
//   - 捕获 std::exception 及未知 C++ 异常；
//   - 若提供 backupProvider，在异常发生后尝试保存紧急文档备份与文档摘要。
GuardedCallResult ExecuteWithCrashGuard(std::string_view source,
                                        std::string_view hostMode,
                                        const std::function<void()>& fn,
                                        const std::function<std::optional<RigDocument>()>& backupProvider = {},
                                        const std::function<DocumentSummary()>& summaryProvider = {},
                                        std::string_view renderBackend = "");

// 在资源管理器中打开并高亮选中指定文件。
bool RevealFileInExplorer(const std::filesystem::path& filePath);

// 复制 UTF-8 文本到 Windows 剪贴板。
bool CopyUtf8ToClipboard(std::string_view text);

// 写入标准无压缩 ZIP（Store）文件，供 ExportDiagnosticBundle 与单元测试使用。
struct ZipEntry
{
    std::string archiveName; // UTF-8，使用 '/' 分隔
    std::vector<std::uint8_t> data;
};
bool WriteZipFile(const std::filesystem::path& zipPath,
                  const std::vector<ZipEntry>& entries,
                  std::string& outError);

} // namespace aerig::crash
