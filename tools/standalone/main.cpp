// Standalone reference scene for checking the same editor used by the AE plugin.
#include "CrashDialog.h"
#include "CrashReporter.h"
#include "EditorApp.h"
#include "ImageImport.h"
#include "MeshGenerator.h"
#include "WeightPaint.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>

namespace
{
constexpr int kCanvas = 1320;
constexpr aerig::BoneId kForearm = 4;

aerig::RigDocument MakeSampleDocument()
{
    using namespace aerig;
    RigDocument doc;
    const HMODULE module = GetModuleHandleW(nullptr);
    const HRSRC asset = FindResourceW(module, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10)); // RCDATA
    const HGLOBAL resource = asset ? LoadResource(module, asset) : nullptr;
    const auto* bytes = resource ? static_cast<const std::uint8_t*>(LockResource(resource)) : nullptr;
    if (!bytes)
    {
        return doc;
    }
    auto imported = DecodePngMemory(std::span{bytes, SizeofResource(module, asset)}, "探险家");
    if (!imported.layer)
    {
        return doc;
    }
    auto& layer = *imported.layer;
    layer.id = 1;
    const float scale = 1254.0f / static_cast<float>(std::max(layer.width, layer.height));
    layer.scale = {scale, scale};
    layer.position = {(kCanvas - layer.width * scale) * 0.5f, (kCanvas - layer.height * scale) * 0.5f};

    struct Joint
    {
        const char* name;
        BoneId parent;
        Vec2 origin;
        Vec2 tip;
    };
    const Joint joints[] = {
        {"根骨", 0, {630, 635}, {630, 634}},
        {"躯干", 1, {630, 635}, {630, 305}},
        {"左上臂", 2, {727, 326}, {887, 420}},
        {"左前臂", 3, {887, 420}, {1033, 474}},
        {"右上臂", 2, {523, 330}, {359, 422}},
        {"右前臂", 5, {359, 422}, {222, 475}},
        {"左大腿", 1, {696, 657}, {744, 867}},
        {"左小腿", 7, {744, 867}, {777, 1095}},
        {"右大腿", 1, {569, 653}, {510, 867}},
        {"右小腿", 9, {510, 867}, {454, 1094}},
    };
    const auto direction = [](const Joint& joint) {
        return std::atan2(joint.tip.y - joint.origin.y, joint.tip.x - joint.origin.x);
    };
    std::vector<BoneId> ids;
    for (const auto& joint : joints)
    {
        Vec2 translation{joint.origin.x + layer.position.x, joint.origin.y + layer.position.y};
        float rotation = direction(joint);
        if (joint.parent != 0)
        {
            const auto& parent = joints[joint.parent - 1];
            const float angle = direction(parent);
            const float x = joint.origin.x - parent.origin.x;
            const float y = joint.origin.y - parent.origin.y;
            translation = {std::cos(angle) * x + std::sin(angle) * y,
                           -std::sin(angle) * x + std::cos(angle) * y};
            rotation -= angle;
        }
        const auto id = static_cast<BoneId>(doc.bones.size() + 1);
        doc.bones.push_back({id, joint.name, joint.parent, {translation, rotation},
                             std::hypot(joint.tip.x - joint.origin.x, joint.tip.y - joint.origin.y)});
        ids.push_back(id);
    }
    if (auto mesh = CreateQuadMeshForImageLayer(layer, 24))
    {
        if (ComputeAutoWeights(*mesh, doc.bones, ids))
        {
            doc.meshes.push_back(std::move(*mesh));
        }
    }
    doc.layers.push_back(std::move(layer));

    BoneAnimationTrack forearm;
    forearm.boneId = kForearm;
    const auto& pose = doc.bones[kForearm - 1].bindTransform;
    constexpr float angles[] = {0.22f, -0.18f, 0.0f, -0.24f, 0.0f};
    for (int i = 0; i < 5; ++i)
    {
        const double t = i * 0.4;
        forearm.rotationRadians.push_back({t, pose.rotationRadians + angles[i]});
        forearm.translation.x.push_back({t, pose.translation.x + angles[i] * 18.0f});
        forearm.translation.y.push_back({t, pose.translation.y});
    }
    doc.animations.push_back({.name = "挥手", .durationSeconds = 2.0, .boneTracks = {std::move(forearm)}});
    return doc;
}
} // namespace

int main(int argc, char** argv)
{
    aerig::DocumentEditorRequest request;
    request.initialDocument = MakeSampleDocument();
    request.windowTitle = L"RainDoll 独立编辑器";
    request.canvasWidth = kCanvas;
    request.canvasHeight = kCanvas;
    request.fps = 25;
    request.initialTimeSeconds = 0.8;
    request.startInAnimationMode = true;
    request.initialBoneSelection = kForearm;
    request.fitPadding = 12.0f;

    bool testErrorDialog = false;
    bool testCrashDialog = false;
    bool sendTestReport = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--autoclose") == 0 && i + 1 < argc)
        {
            request.autoCloseAfterMs = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--test-error-dialog") == 0)
        {
            testErrorDialog = true;
        }
        else if (std::strcmp(argv[i], "--test-crash-dialog") == 0)
        {
            testCrashDialog = true;
        }
        else if (std::strcmp(argv[i], "--send-test-report") == 0)
        {
            sendTestReport = true;
        }
    }

    if (sendTestReport)
    {
        aerig::crash::RecordBreadcrumb("Standalone", "Live Feishu webhook verification");
        const auto summary =
            aerig::crash::SummarizeDocument(request.initialDocument, kCanvas, kCanvas, "探险家示例工程");
        aerig::crash::CrashReportData report = aerig::crash::BuildErrorReport(
            "LiveVerification",
            "RainDoll 飞书通道连通测试",
            "这是一条来自 RainDoll 报错系统的真实测试卡片，收到即表示飞书机器人与签名校验已跑通。",
            "Standalone",
            &summary,
            "WARP");
        report.userDescription = "测试点击「发送报告」直连飞书群机器人";
        report.userContact = "开发者自测";
        const auto cfg = aerig::crash::LoadUploadConfig();
        const auto uploaded = aerig::crash::UploadCrashReport(report, cfg);
        std::printf("UploadCrashReport: configured=%d ok=%d http=%d msg=%s\n",
                    uploaded.configured,
                    uploaded.ok,
                    uploaded.httpStatus,
                    uploaded.message.c_str());
        return uploaded.ok ? 0 : 1;
    }

    if (testErrorDialog || testCrashDialog)
    {
        aerig::crash::RecordBreadcrumb("Standalone", "Launched diagnostic dialog test mode");
        const auto summary =
            aerig::crash::SummarizeDocument(request.initialDocument, kCanvas, kCanvas, "探险家示例工程");
        aerig::crash::CrashReportData report = aerig::crash::BuildErrorReport(
            testCrashDialog ? "StandaloneCrashTest" : "StandaloneErrorTest",
            testCrashDialog ? "RainDoll 遇到意外崩溃（测试预览）" : "RainDoll 发生错误（测试预览）",
            testCrashDialog ? "这是一次用于验证崩溃收集与紧急备份流程的模拟崩溃。"
                            : "这是一次用于验证报错弹窗与诊断包导出的模拟错误。",
            "Standalone",
            &summary,
            "WARP");
        if (testCrashDialog)
        {
            report.severity = aerig::crash::ReportSeverity::Crash;
            report.exceptionCode = 0xC0000005u;
            report.exceptionName = "EXCEPTION_ACCESS_VIOLATION";
            report.backupDocumentPath =
                aerig::crash::SaveEmergencyDocumentBackup(request.initialDocument, report.reportId);
        }
        aerig::crash::CrashDialogOptions opts;
        opts.autoCloseAfterMs = request.autoCloseAfterMs;
        aerig::crash::ShowCrashReportDialog(report, opts);
        return 0;
    }

    aerig::DocumentEditorResult result;
    std::wstring errorMessage;
    bool ranOk = false;
    const auto guarded = aerig::crash::ExecuteWithCrashGuard(
        "StandaloneMain",
        "Standalone",
        [&]() { ranOk = !request.initialDocument.layers.empty() && aerig::RunDocumentEditor(request, result, errorMessage); },
        [&]() -> std::optional<aerig::RigDocument> { return request.initialDocument; },
        [&]() { return aerig::crash::SummarizeDocument(request.initialDocument, kCanvas, kCanvas, "独立编辑器"); },
        "WARP");
    if (guarded.crashed)
    {
        aerig::crash::CrashReportData report = guarded.report;
        aerig::crash::ShowCrashReportDialog(report);
        return 1;
    }
    if (!ranOk)
    {
        std::fprintf(stderr, "Failed to open the Rig reference scene: %ls\n", errorMessage.c_str());
        return 1;
    }
    std::printf("RigStandalone closed: applied=%d cancelled=%d\n", result.applied, result.cancelled);
    return 0;
}
