#include "RigPrecompImport.h"

#include "AE_GeneralPlug.h"
#include "AEFX_SuiteHandlerTemplate.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <queue>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace aerig::ae
{
namespace
{
std::mutex g_aegpIdMutex;
AEGP_PluginID g_aegpPluginId = 0;
bool g_aegpRegistered = false;
A_Err g_aegpRegErr = A_Err_NONE;
bool g_aegpUtilitySuiteMissing = false;

void WritePrecompDebugLog(const std::string& msg)
{
    try
    {
        char localAppData[MAX_PATH] = {};
        std::filesystem::path logDir;
        if (GetEnvironmentVariableA("LOCALAPPDATA", localAppData, MAX_PATH) > 0 && localAppData[0] != '\0')
        {
            logDir = std::filesystem::path(localAppData) / "AeRig";
        }
        else
        {
            std::error_code ec;
            logDir = std::filesystem::temp_directory_path(ec) / "AeRig";
        }
        std::error_code ec;
        std::filesystem::create_directories(logDir, ec);
        if (ec)
        {
            return;
        }
        std::ofstream ofs(logDir / "precomp_debug.log", std::ios::app);
        if (!ofs.is_open())
        {
            return;
        }
        const auto now = std::chrono::system_clock::now();
        const std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm tmBuf{};
        localtime_s(&tmBuf, &t);
        char timeStr[32] = {};
        std::strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", &tmBuf);
        ofs << "[" << timeStr << "] " << msg << "\n";
    }
    catch (...)
    {
    }
}

bool EnsureAegpPluginId(PF_InData* in_data, PF_OutData* out_data, AEGP_PluginID& outId)
{
    if (!g_aegpRegistered)
    {
        RegisterAegpPlugin(in_data, out_data);
    }
    if (!g_aegpRegistered)
    {
        return false;
    }
    outId = g_aegpPluginId;
    return true;
}

std::string Utf16MemHandleToUtf8(PF_InData* in_data, PF_OutData* out_data, AEGP_MemHandle memH)
{
    if (memH == nullptr)
    {
        return {};
    }
    AEFX_SuiteScoper<AEGP_MemorySuite1, true> memSuite(
        in_data, kAEGPMemorySuite, kAEGPMemorySuiteVersion1, out_data);
    if (memSuite.get() == nullptr)
    {
        return {};
    }

    std::string result;
    void* ptr = nullptr;
    if (memSuite->AEGP_LockMemHandle(memH, &ptr) == A_Err_NONE && ptr != nullptr)
    {
        const auto* utf16 = static_cast<const wchar_t*>(ptr);
        const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, utf16, -1, nullptr, 0, nullptr, nullptr);
        if (utf8Len > 1)
        {
            result.resize(static_cast<std::size_t>(utf8Len - 1));
            WideCharToMultiByte(CP_UTF8, 0, utf16, -1, result.data(), utf8Len, nullptr, nullptr);
        }
        memSuite->AEGP_UnlockMemHandle(memH);
    }
    memSuite->AEGP_FreeMemHandle(memH);
    return result;
}

template <typename Fn>
class ScopeExit
{
public:
    explicit ScopeExit(Fn fn) : fn_(std::move(fn)) {}
    ~ScopeExit()
    {
        if (active_)
        {
            fn_();
        }
    }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;

private:
    Fn fn_;
    bool active_ = true;
};

struct DiscoveredComp
{
    AEGP_ItemH itemH = nullptr;
    AEGP_CompH compH = nullptr;
    A_long itemId = 0;
    bool isSelfComp = false;
};

struct CompDiscoveryReport
{
    A_Err getProjErr = A_Err_NONE;
    bool hasProjH = false;
    A_Err firstItemErr = A_Err_NONE;
    bool usedRootFolderFallback = false;
    int projItemsScanned = 0;
    int projCompsFound = 0;
    int parentCompLayersScanned = 0;
    int layerTreeCompsFound = 0;
    A_long selfCompItemId = 0;
};

void DiscoverProjectComps(PF_InData* in_data,
                          PF_OutData* out_data,
                          const AEGP_ProjSuite6* projSuite,
                          const AEGP_ItemSuite9* itemSuite,
                          const AEGP_CompSuite10* compSuite,
                          const AEGP_LayerSuite8* layerSuite,
                          std::vector<DiscoveredComp>& outComps,
                          CompDiscoveryReport& report)
{
    outComps.clear();
    report = CompDiscoveryReport{};
    if (in_data == nullptr || projSuite == nullptr || itemSuite == nullptr || compSuite == nullptr ||
        layerSuite == nullptr)
    {
        return;
    }

    std::unordered_set<A_long> seenIds;
    auto tryAddComp = [&](AEGP_ItemH itemH) -> AEGP_CompH {
        if (itemH == nullptr)
        {
            return nullptr;
        }
        AEGP_ItemType type = AEGP_ItemType_NONE;
        if (itemSuite->AEGP_GetItemType(itemH, &type) != A_Err_NONE || type != AEGP_ItemType_COMP)
        {
            return nullptr;
        }
        A_long itemId = 0;
        if (itemSuite->AEGP_GetItemID(itemH, &itemId) != A_Err_NONE)
        {
            return nullptr;
        }
        AEGP_CompH compH = nullptr;
        if (compSuite->AEGP_GetCompFromItem(itemH, &compH) != A_Err_NONE || compH == nullptr)
        {
            return nullptr;
        }
        if (seenIds.insert(itemId).second)
        {
            outComps.push_back(DiscoveredComp{
                .itemH = itemH,
                .compH = compH,
                .itemId = itemId,
                .isSelfComp = false,
            });
            return compH;
        }
        return nullptr;
    };

    // 步骤 A：定位挂载本 Rig 效果的图层及所在合成（不依赖项目列表 API）。
    AEGP_CompH parentCompH = nullptr;
    AEGP_ItemH parentItemH = nullptr;
    if (in_data->effect_ref != nullptr)
    {
        AEFX_SuiteScoper<AEGP_PFInterfaceSuite1, true> pfSuite(
            in_data, kAEGPPFInterfaceSuite, kAEGPPFInterfaceSuiteVersion1, out_data);
        if (pfSuite.get() != nullptr)
        {
            AEGP_LayerH effectLayerH = nullptr;
            if (pfSuite->AEGP_GetEffectLayer(in_data->effect_ref, &effectLayerH) == A_Err_NONE &&
                effectLayerH != nullptr &&
                layerSuite->AEGP_GetLayerParentComp(effectLayerH, &parentCompH) == A_Err_NONE &&
                parentCompH != nullptr &&
                compSuite->AEGP_GetItemFromComp(parentCompH, &parentItemH) == A_Err_NONE &&
                parentItemH != nullptr)
            {
                itemSuite->AEGP_GetItemID(parentItemH, &report.selfCompItemId);
            }
        }
    }

    // 步骤 B：扫描工程面板中的所有项目条目（绕开 AE 2026 下 AEGP_GetNumProjects 返回 0 的已知异常）。
    AEGP_ProjectH projH = nullptr;
    report.getProjErr = projSuite->AEGP_GetProjectByIndex(0, &projH);
    if (report.getProjErr == A_Err_NONE && projH != nullptr)
    {
        report.hasProjH = true;
        AEGP_ItemH itemH = nullptr;
        report.firstItemErr = itemSuite->AEGP_GetFirstProjItem(projH, &itemH);
        if (report.firstItemErr != A_Err_NONE || itemH == nullptr)
        {
            AEGP_ItemH rootH = nullptr;
            if (projSuite->AEGP_GetProjectRootFolder(projH, &rootH) == A_Err_NONE && rootH != nullptr)
            {
                report.usedRootFolderFallback = true;
                itemSuite->AEGP_GetNextProjItem(projH, rootH, &itemH);
            }
        }
        constexpr int kMaxProjItems = 100000;
        while (itemH != nullptr && report.projItemsScanned < kMaxProjItems)
        {
            ++report.projItemsScanned;
            if (tryAddComp(itemH) != nullptr)
            {
                ++report.projCompsFound;
            }
            AEGP_ItemH nextH = nullptr;
            if (itemSuite->AEGP_GetNextProjItem(projH, itemH, &nextH) != A_Err_NONE)
            {
                break;
            }
            itemH = nextH;
        }
    }

    // 步骤 C：从所在合成的图层树做 BFS 兜底发现嵌套预合成，确保即便项目枚举受限仍可用。
    if (parentCompH != nullptr)
    {
        std::queue<AEGP_CompH> queue;
        std::unordered_set<AEGP_CompH> visitedComps;
        queue.push(parentCompH);
        visitedComps.insert(parentCompH);

        while (!queue.empty())
        {
            AEGP_CompH compH = queue.front();
            queue.pop();

            A_long numLayers = 0;
            if (layerSuite->AEGP_GetCompNumLayers(compH, &numLayers) != A_Err_NONE)
            {
                continue;
            }
            if (compH == parentCompH)
            {
                report.parentCompLayersScanned = static_cast<int>(numLayers);
            }
            for (A_long i = 0; i < numLayers; ++i)
            {
                AEGP_LayerH layerH = nullptr;
                if (layerSuite->AEGP_GetCompLayerByIndex(compH, i, &layerH) != A_Err_NONE || layerH == nullptr)
                {
                    continue;
                }
                AEGP_ItemH srcItemH = nullptr;
                if (layerSuite->AEGP_GetLayerSourceItem(layerH, &srcItemH) != A_Err_NONE || srcItemH == nullptr)
                {
                    continue;
                }
                AEGP_ItemType srcType = AEGP_ItemType_NONE;
                if (itemSuite->AEGP_GetItemType(srcItemH, &srcType) == A_Err_NONE && srcType == AEGP_ItemType_COMP)
                {
                    if (tryAddComp(srcItemH) != nullptr)
                    {
                        ++report.layerTreeCompsFound;
                    }
                    AEGP_CompH subCompH = nullptr;
                    if (compSuite->AEGP_GetCompFromItem(srcItemH, &subCompH) == A_Err_NONE &&
                        subCompH != nullptr && visitedComps.insert(subCompH).second)
                    {
                        queue.push(subCompH);
                    }
                }
            }
        }
        if (parentItemH != nullptr)
        {
            tryAddComp(parentItemH);
        }
    }

    for (auto& c : outComps)
    {
        c.isSelfComp = (report.selfCompItemId != 0 && c.itemId == report.selfCompItemId);
    }
}

A_Err CheckPrecompRenderCancel(void* refcon, A_Boolean* cancelPB)
{
    if (cancelPB != nullptr)
    {
        const auto* flag = static_cast<const std::atomic<bool>*>(refcon);
        *cancelPB = (flag != nullptr && flag->load(std::memory_order_acquire)) ? TRUE : FALSE;
    }
    return A_Err_NONE;
}

AEGP_ItemH FindCompItemById(PF_InData* in_data, PF_OutData* out_data, std::int32_t targetId)
{
    AEFX_SuiteScoper<AEGP_ProjSuite6, true> projSuite(in_data, kAEGPProjSuite, kAEGPProjSuiteVersion6, out_data);
    AEFX_SuiteScoper<AEGP_ItemSuite9, true> itemSuite(in_data, kAEGPItemSuite, kAEGPItemSuiteVersion9, out_data);
    AEFX_SuiteScoper<AEGP_CompSuite10, true> compSuite(in_data, kAEGPCompSuite, kAEGPCompSuiteVersion10, out_data);
    AEFX_SuiteScoper<AEGP_LayerSuite8, true> layerSuite(in_data, kAEGPLayerSuite, kAEGPLayerSuiteVersion8, out_data);
    if (projSuite.get() == nullptr || itemSuite.get() == nullptr || compSuite.get() == nullptr ||
        layerSuite.get() == nullptr)
    {
        return nullptr;
    }

    std::vector<DiscoveredComp> comps;
    CompDiscoveryReport report;
    DiscoverProjectComps(in_data, out_data, projSuite.get(), itemSuite.get(), compSuite.get(), layerSuite.get(), comps, report);
    for (const auto& c : comps)
    {
        if (c.itemId == targetId)
        {
            return c.itemH;
        }
    }
    return nullptr;
}
} // namespace

void RegisterAegpPlugin(PF_InData* in_data, PF_OutData* out_data)
{
    if (in_data == nullptr || in_data->pica_basicP == nullptr || in_data->appl_id == kAppID_Premiere)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(g_aegpIdMutex);
    if (g_aegpRegistered)
    {
        return;
    }
    AEFX_SuiteScoper<AEGP_UtilitySuite6, true> utilitySuite(
        in_data, kAEGPUtilitySuite, kAEGPUtilitySuiteVersion6, out_data);
    if (utilitySuite.get() == nullptr)
    {
        g_aegpUtilitySuiteMissing = true;
        WritePrecompDebugLog("RegisterAegpPlugin: AEGP_UtilitySuite6 missing");
        return;
    }
    g_aegpUtilitySuiteMissing = false;
    g_aegpRegErr = utilitySuite->AEGP_RegisterWithAEGP(nullptr, "AERig", &g_aegpPluginId);
    g_aegpRegistered = (g_aegpRegErr == A_Err_NONE);
    std::ostringstream oss;
    oss << "RegisterAegpPlugin: err=" << g_aegpRegErr << " registered=" << (g_aegpRegistered ? 1 : 0)
        << " pluginId=" << g_aegpPluginId;
    WritePrecompDebugLog(oss.str());
}

std::string CurrentRigCompName(PF_InData* in_data, PF_OutData* out_data)
{
    AEGP_PluginID pluginId = 0;
    if (!in_data || !in_data->pica_basicP || !in_data->effect_ref ||
        !EnsureAegpPluginId(in_data, out_data, pluginId))
    {
        return {};
    }
    AEFX_SuiteScoper<AEGP_PFInterfaceSuite1, true> pf(
        in_data, kAEGPPFInterfaceSuite, kAEGPPFInterfaceSuiteVersion1, out_data);
    AEFX_SuiteScoper<AEGP_LayerSuite8, true> layers(in_data, kAEGPLayerSuite, kAEGPLayerSuiteVersion8, out_data);
    AEFX_SuiteScoper<AEGP_CompSuite10, true> comps(in_data, kAEGPCompSuite, kAEGPCompSuiteVersion10, out_data);
    AEFX_SuiteScoper<AEGP_ItemSuite9, true> items(in_data, kAEGPItemSuite, kAEGPItemSuiteVersion9, out_data);
    AEGP_LayerH layer = nullptr;
    AEGP_CompH comp = nullptr;
    AEGP_ItemH item = nullptr;
    AEGP_MemHandle name = nullptr;
    if (!pf.get() || !layers.get() || !comps.get() || !items.get() ||
        pf->AEGP_GetEffectLayer(in_data->effect_ref, &layer) != A_Err_NONE || !layer ||
        layers->AEGP_GetLayerParentComp(layer, &comp) != A_Err_NONE || !comp ||
        comps->AEGP_GetItemFromComp(comp, &item) != A_Err_NONE || !item ||
        items->AEGP_GetItemName(pluginId, item, &name) != A_Err_NONE)
    {
        return {};
    }
    return Utf16MemHandleToUtf8(in_data, out_data, name);
}

std::vector<aerig::HostPrecompInfo> ListProjectPrecomps(PF_InData* in_data,
                                                        PF_OutData* out_data,
                                                        std::string* outDiagnostic)
{
    std::vector<aerig::HostPrecompInfo> result;
    auto emitDiag = [&](const std::string& diag) {
        WritePrecompDebugLog("ListProjectPrecomps: " + diag);
        if (outDiagnostic != nullptr)
        {
            *outDiagnostic = diag;
        }
    };

    if (in_data == nullptr || in_data->pica_basicP == nullptr)
    {
        emitDiag("pica_basicP=null");
        return result;
    }

    AEGP_PluginID pluginId = 0;
    const bool havePluginId = EnsureAegpPluginId(in_data, out_data, pluginId);

    AEFX_SuiteScoper<AEGP_ProjSuite6, true> projSuite(in_data, kAEGPProjSuite, kAEGPProjSuiteVersion6, out_data);
    AEFX_SuiteScoper<AEGP_ItemSuite9, true> itemSuite(in_data, kAEGPItemSuite, kAEGPItemSuiteVersion9, out_data);
    AEFX_SuiteScoper<AEGP_CompSuite10, true> compSuite(in_data, kAEGPCompSuite, kAEGPCompSuiteVersion10, out_data);
    AEFX_SuiteScoper<AEGP_LayerSuite8, true> layerSuite(in_data, kAEGPLayerSuite, kAEGPLayerSuiteVersion8, out_data);
    if (projSuite.get() == nullptr || itemSuite.get() == nullptr || compSuite.get() == nullptr ||
        layerSuite.get() == nullptr)
    {
        std::ostringstream oss;
        oss << "regOk=" << (havePluginId ? 1 : 0) << " regErr=" << g_aegpRegErr
            << " utilMissing=" << (g_aegpUtilitySuiteMissing ? 1 : 0)
            << " proj=" << (projSuite.get() != nullptr ? 1 : 0)
            << " item=" << (itemSuite.get() != nullptr ? 1 : 0)
            << " comp=" << (compSuite.get() != nullptr ? 1 : 0)
            << " layer=" << (layerSuite.get() != nullptr ? 1 : 0);
        emitDiag(oss.str());
        return result;
    }

    std::vector<DiscoveredComp> discovered;
    CompDiscoveryReport report;
    DiscoverProjectComps(
        in_data, out_data, projSuite.get(), itemSuite.get(), compSuite.get(), layerSuite.get(), discovered, report);

    std::vector<aerig::HostPrecompInfo> otherComps;
    std::vector<aerig::HostPrecompInfo> selfComps;
    for (const auto& dc : discovered)
    {
        A_long w = 0, h = 0, numLayers = 0;
        itemSuite->AEGP_GetItemDimensions(dc.itemH, &w, &h);
        layerSuite->AEGP_GetCompNumLayers(dc.compH, &numLayers);
        std::string compName;
        if (havePluginId)
        {
            AEGP_MemHandle nameMem = nullptr;
            if (itemSuite->AEGP_GetItemName(pluginId, dc.itemH, &nameMem) == A_Err_NONE && nameMem != nullptr)
            {
                compName = Utf16MemHandleToUtf8(in_data, out_data, nameMem);
            }
        }
        if (compName.empty())
        {
            compName = "合成 #" + std::to_string(dc.itemId);
        }

        if (dc.isSelfComp)
        {
            if (numLayers > 1)
            {
                selfComps.push_back(aerig::HostPrecompInfo{
                    .compItemId = static_cast<std::int32_t>(dc.itemId),
                    .name = compName + " (当前合成)",
                    .width = static_cast<int>(w),
                    .height = static_cast<int>(h),
                    .layerCount = static_cast<int>(numLayers - 1),
                });
            }
        }
        else
        {
            otherComps.push_back(aerig::HostPrecompInfo{
                .compItemId = static_cast<std::int32_t>(dc.itemId),
                .name = std::move(compName),
                .width = static_cast<int>(w),
                .height = static_cast<int>(h),
                .layerCount = static_cast<int>(numLayers),
            });
        }
    }

    result.reserve(otherComps.size() + selfComps.size());
    for (auto& c : otherComps)
    {
        result.push_back(std::move(c));
    }
    for (auto& c : selfComps)
    {
        result.push_back(std::move(c));
    }

    std::ostringstream oss;
    oss << "regOk=" << (havePluginId ? 1 : 0) << " regErr=" << g_aegpRegErr
        << " getProjErr=" << report.getProjErr << " hasProjH=" << (report.hasProjH ? 1 : 0)
        << " firstItemErr=" << report.firstItemErr
        << " rootFallback=" << (report.usedRootFolderFallback ? 1 : 0)
        << " projItems=" << report.projItemsScanned
        << " projComps=" << report.projCompsFound
        << " parentLayers=" << report.parentCompLayersScanned
        << " treeComps=" << report.layerTreeCompsFound
        << " selfCompId=" << report.selfCompItemId
        << " listed=" << result.size();
    emitDiag(oss.str());
    return result;
}

bool RenderPrecompLayers(
    PF_InData* in_data,
    PF_OutData* out_data,
    std::int32_t compItemId,
    double timeSeconds,
    std::vector<aerig::ImageLayer>& outLayers,
    std::string& outError,
    const std::function<void(int done, int total, const std::string& layerName)>& onProgress,
    const std::atomic<bool>* cancelFlag)
{
    outLayers.clear();
    outError.clear();

    const double clampedTime = std::max(0.0, std::isfinite(timeSeconds) ? timeSeconds : 0.0);
    {
        std::ostringstream startLog;
        startLog << "RenderPrecompLayers: start compId=" << compItemId << " time=" << clampedTime;
        WritePrecompDebugLog(startLog.str());
    }

    AEGP_PluginID pluginId = 0;
    if (!EnsureAegpPluginId(in_data, out_data, pluginId))
    {
        outError = "无法初始化 AEGP 服务（请在 After Effects 内使用）。";
        WritePrecompDebugLog("RenderPrecompLayers: EnsureAegpPluginId failed");
        return false;
    }

    AEFX_SuiteScoper<AEGP_CompSuite10, true> compSuite(in_data, kAEGPCompSuite, kAEGPCompSuiteVersion10, out_data);
    AEFX_SuiteScoper<AEGP_LayerSuite8, true> layerSuite(in_data, kAEGPLayerSuite, kAEGPLayerSuiteVersion8, out_data);
    AEFX_SuiteScoper<AEGP_StreamSuite5, true> streamSuite(in_data, kAEGPStreamSuite, kAEGPStreamSuiteVersion5, out_data);
    AEFX_SuiteScoper<AEGP_LayerRenderOptionsSuite2, true> layerOptsSuite(
        in_data, kAEGPLayerRenderOptionsSuite, kAEGPLayerRenderOptionsSuiteVersion2, out_data);
    AEFX_SuiteScoper<AEGP_RenderSuite5, true> renderSuite(in_data, kAEGPRenderSuite, kAEGPRenderSuiteVersion5, out_data);
    AEFX_SuiteScoper<AEGP_WorldSuite3, true> worldSuite(in_data, kAEGPWorldSuite, kAEGPWorldSuiteVersion3, out_data);

    if (compSuite.get() == nullptr || layerSuite.get() == nullptr || streamSuite.get() == nullptr ||
        layerOptsSuite.get() == nullptr || renderSuite.get() == nullptr || worldSuite.get() == nullptr)
    {
        outError = "缺少所需的 AEGP 渲染接口（Comp/Layer/RenderOptions/Render/World）。";
        WritePrecompDebugLog("RenderPrecompLayers: " + outError);
        return false;
    }

    AEFX_SuiteScoper<AEGP_ItemSuite9, true> itemSuite(in_data, kAEGPItemSuite, kAEGPItemSuiteVersion9, out_data);
    bool hasSelfEffectLayerId = false;
    AEGP_LayerIDVal selfEffectLayerId = 0;
    A_long selfCompItemId = 0;
    if (in_data->effect_ref != nullptr)
    {
        AEFX_SuiteScoper<AEGP_PFInterfaceSuite1, true> pfSuite(
            in_data, kAEGPPFInterfaceSuite, kAEGPPFInterfaceSuiteVersion1, out_data);
        if (pfSuite.get() != nullptr)
        {
            AEGP_LayerH effectLayerH = nullptr;
            if (pfSuite->AEGP_GetEffectLayer(in_data->effect_ref, &effectLayerH) == A_Err_NONE &&
                effectLayerH != nullptr)
            {
                hasSelfEffectLayerId = (layerSuite->AEGP_GetLayerID(effectLayerH, &selfEffectLayerId) == A_Err_NONE);
                AEGP_CompH parentCompH = nullptr;
                AEGP_ItemH parentItemH = nullptr;
                if (itemSuite.get() != nullptr &&
                    layerSuite->AEGP_GetLayerParentComp(effectLayerH, &parentCompH) == A_Err_NONE &&
                    parentCompH != nullptr &&
                    compSuite->AEGP_GetItemFromComp(parentCompH, &parentItemH) == A_Err_NONE &&
                    parentItemH != nullptr)
                {
                    itemSuite->AEGP_GetItemID(parentItemH, &selfCompItemId);
                }
            }
        }
    }

    AEGP_ItemH compItemH = FindCompItemById(in_data, out_data, compItemId);
    AEGP_CompH compH = nullptr;
    if (compItemH == nullptr || compSuite->AEGP_GetCompFromItem(compItemH, &compH) != A_Err_NONE || compH == nullptr)
    {
        outError = "未找到指定的 AE 预合成（可能已被删除）。";
        WritePrecompDebugLog("RenderPrecompLayers: " + outError + " compId=" + std::to_string(compItemId));
        return false;
    }

    A_long numLayers = 0;
    if (layerSuite->AEGP_GetCompNumLayers(compH, &numLayers) != A_Err_NONE || numLayers <= 0)
    {
        outError = "所选 AE 预合成中没有任何图层。";
        WritePrecompDebugLog("RenderPrecompLayers: " + outError);
        return false;
    }

    const A_Time renderTime{static_cast<A_long>(std::llround(clampedTime * 10000.0)), 10000u};

    struct CandidateLayer
    {
        AEGP_LayerH layerH = nullptr;
        A_long layerIdx = 0;
        std::string name;
    };
    std::vector<CandidateLayer> candidates;

    // 第一遍快速过滤：仅收集在当前采样时刻真实可见且处于入出点范围内的有效图层，避免对未激活层触发渲染器。
    // AE 图层索引 0 为最顶层，numLayers - 1 为最底层；按自底向上顺序导入，与 RigDocument::layers 画家顺序一致。
    for (A_long layerIdx = numLayers - 1; layerIdx >= 0; --layerIdx)
    {
        AEGP_LayerH layerH = nullptr;
        if (layerSuite->AEGP_GetCompLayerByIndex(compH, layerIdx, &layerH) != A_Err_NONE || layerH == nullptr)
        {
            continue;
        }

        if (hasSelfEffectLayerId)
        {
            AEGP_LayerIDVal layerId = 0;
            if (layerSuite->AEGP_GetLayerID(layerH, &layerId) == A_Err_NONE && layerId == selfEffectLayerId)
            {
                continue; // 跳过正在运行 Rig 效果的当前图层自身
            }
        }
        if (selfCompItemId != 0)
        {
            A_long srcItemId = 0;
            if (layerSuite->AEGP_GetLayerSourceItemID(layerH, &srcItemId) == A_Err_NONE &&
                srcItemId == selfCompItemId)
            {
                continue; // 防止嵌套预合成反向引用当前合成造成递归
            }
        }

        AEGP_LayerFlags flags = AEGP_LayerFlag_NONE;
        layerSuite->AEGP_GetLayerFlags(layerH, &flags);
        if ((flags & (AEGP_LayerFlag_ADJUSTMENT_LAYER | AEGP_LayerFlag_NULL_LAYER | AEGP_LayerFlag_GUIDE_LAYER)) != 0)
        {
            continue;
        }

        A_Boolean videoOn = FALSE;
        layerSuite->AEGP_IsLayerVideoReallyOn(layerH, &videoOn);
        if (!videoOn)
        {
            continue;
        }

        A_Boolean videoActive = TRUE;
        if (layerSuite->AEGP_IsVideoActive(layerH, AEGP_LTimeMode_CompTime, &renderTime, &videoActive) == A_Err_NONE &&
            !videoActive)
        {
            continue; // 该图层在当前采样帧不在入出点可见范围或被遮罩关闭
        }

        std::string layerName;
        AEGP_MemHandle layerNameMem = nullptr;
        AEGP_MemHandle sourceNameMem = nullptr;
        if (layerSuite->AEGP_GetLayerName(pluginId, layerH, &layerNameMem, &sourceNameMem) == A_Err_NONE)
        {
            const std::string ln = Utf16MemHandleToUtf8(in_data, out_data, layerNameMem);
            const std::string sn = Utf16MemHandleToUtf8(in_data, out_data, sourceNameMem);
            layerName = !ln.empty() ? ln : sn;
        }
        if (layerName.empty())
        {
            layerName = "AE 图层 #" + std::to_string(layerIdx + 1);
        }

        candidates.push_back(CandidateLayer{
            .layerH = layerH,
            .layerIdx = layerIdx,
            .name = std::move(layerName),
        });
    }

    const int totalCandidates = static_cast<int>(candidates.size());
    if (onProgress)
    {
        onProgress(0, totalCandidates, "");
    }

    for (int ci = 0; ci < totalCandidates; ++ci)
    {
        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire))
        {
            outError = "已取消导入 AE 预合成。";
            WritePrecompDebugLog("RenderPrecompLayers: cancelled before layer");
            return false;
        }

        AEGP_LayerH layerH = candidates[ci].layerH;
        std::string layerName = candidates[ci].name;
        if (onProgress)
        {
            onProgress(ci, totalCandidates, layerName);
        }
        WritePrecompDebugLog("RenderPrecompLayers: layer " + std::to_string(ci + 1) + "/" +
                             std::to_string(totalCandidates) + " name=" + layerName);

        AEGP_LayerRenderOptionsH optsH = nullptr;
        if (layerOptsSuite->AEGP_NewFromLayer(pluginId, layerH, &optsH) != A_Err_NONE || optsH == nullptr)
        {
            if (onProgress)
            {
                onProgress(ci + 1, totalCandidates, layerName);
            }
            continue;
        }
        ScopeExit disposeOpts([&]() { layerOptsSuite->AEGP_Dispose(optsH); });

        layerOptsSuite->AEGP_SetTime(optsH, renderTime);
        layerOptsSuite->AEGP_SetWorldType(optsH, AEGP_WorldType_8);
        layerOptsSuite->AEGP_SetDownsampleFactor(optsH, 1, 1);
        layerOptsSuite->AEGP_SetMatteMode(optsH, AEGP_MatteMode_STRAIGHT);

        AEGP_FrameReceiptH receiptH = nullptr;
        const A_Err renderErr = renderSuite->AEGP_RenderAndCheckoutLayerFrame(
            optsH,
            cancelFlag != nullptr ? &CheckPrecompRenderCancel : nullptr,
            reinterpret_cast<AEGP_CancelRefcon>(const_cast<std::atomic<bool>*>(cancelFlag)),
            &receiptH);
        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire))
        {
            if (receiptH != nullptr)
            {
                renderSuite->AEGP_CheckinFrame(receiptH);
            }
            outError = "已取消导入 AE 预合成。";
            WritePrecompDebugLog("RenderPrecompLayers: cancelled during render");
            return false;
        }
        if (renderErr != A_Err_NONE || receiptH == nullptr)
        {
            WritePrecompDebugLog("RenderPrecompLayers: render failed err=" + std::to_string(renderErr) +
                                 " name=" + layerName);
            if (onProgress)
            {
                onProgress(ci + 1, totalCandidates, layerName);
            }
            continue;
        }
        ScopeExit checkinReceipt([&]() { renderSuite->AEGP_CheckinFrame(receiptH); });

        AEGP_WorldH worldH = nullptr;
        A_long worldW = 0;
        A_long worldH_px = 0;
        A_u_long rowBytes = 0;
        PF_Pixel8* baseAddr = nullptr;
        if (renderSuite->AEGP_GetReceiptWorld(receiptH, &worldH) != A_Err_NONE || worldH == nullptr ||
            worldSuite->AEGP_GetSize(worldH, &worldW, &worldH_px) != A_Err_NONE ||
            worldSuite->AEGP_GetRowBytes(worldH, &rowBytes) != A_Err_NONE ||
            worldSuite->AEGP_GetBaseAddr8(worldH, &baseAddr) != A_Err_NONE || baseAddr == nullptr ||
            worldW <= 0 || worldH_px <= 0)
        {
            continue;
        }

        A_LRect region{0, 0, worldW, worldH_px};
        renderSuite->AEGP_GetRenderedRegion(receiptH, &region);

        // 扫描非透明像素的紧凑包围盒，避免带着整层大片空白区域进入网格生成与 ARAP。
        A_long minX = worldW;
        A_long minY = worldH_px;
        A_long maxX = -1;
        A_long maxY = -1;
        const char* baseBytes = reinterpret_cast<const char*>(baseAddr);
        for (A_long y = 0; y < worldH_px; ++y)
        {
            const auto* row = reinterpret_cast<const PF_Pixel8*>(baseBytes + static_cast<std::size_t>(y) * rowBytes);
            for (A_long x = 0; x < worldW; ++x)
            {
                if (row[x].alpha != 0)
                {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }
        if (maxX < minX || maxY < minY)
        {
            continue; // 全透明图层（如当前时间不在入出点内）跳过。
        }

        minX = std::max<A_long>(0, minX - 1);
        minY = std::max<A_long>(0, minY - 1);
        maxX = std::min<A_long>(worldW - 1, maxX + 1);
        maxY = std::min<A_long>(worldH_px - 1, maxY + 1);
        const auto trimW = static_cast<std::uint32_t>(maxX - minX + 1);
        const auto trimH = static_cast<std::uint32_t>(maxY - minY + 1);

        aerig::ImageLayer imported;
        imported.name = std::move(layerName);
        imported.width = trimW;
        imported.height = trimH;
        imported.visible = true;
        imported.rgbaPixels.resize(static_cast<std::size_t>(trimW) * trimH * 4u);

        for (std::uint32_t y = 0; y < trimH; ++y)
        {
            const auto* srcRow = reinterpret_cast<const PF_Pixel8*>(
                baseBytes + static_cast<std::size_t>(minY + static_cast<A_long>(y)) * rowBytes);
            std::uint8_t* dstRow = imported.rgbaPixels.data() + static_cast<std::size_t>(y) * trimW * 4u;
            for (std::uint32_t x = 0; x < trimW; ++x)
            {
                const PF_Pixel8& px = srcRow[minX + static_cast<A_long>(x)];
                dstRow[x * 4 + 0] = px.red;
                dstRow[x * 4 + 1] = px.green;
                dstRow[x * 4 + 2] = px.blue;
                dstRow[x * 4 + 3] = px.alpha;
            }
        }

        // 将裁剪矩形中心从图层本地坐标变换到预合成画布坐标，还原位置、缩放与旋转。
        const double localCx = static_cast<double>(region.left + minX) + static_cast<double>(trimW) * 0.5;
        const double localCy = static_cast<double>(region.top + minY) + static_cast<double>(trimH) * 0.5;
        A_Matrix4 xform{};
        if (layerSuite->AEGP_GetLayerToWorldXform(layerH, &renderTime, &xform) == A_Err_NONE)
        {
            const double wCoord =
                localCx * xform.mat[0][3] + localCy * xform.mat[1][3] + xform.mat[3][3];
            const double invW = std::abs(wCoord) > 1e-7 ? (1.0 / wCoord) : 1.0;
            const double worldCx =
                (localCx * xform.mat[0][0] + localCy * xform.mat[1][0] + xform.mat[3][0]) * invW;
            const double worldCy =
                (localCx * xform.mat[0][1] + localCy * xform.mat[1][1] + xform.mat[3][1]) * invW;
            const float sx = std::max(1e-3f, static_cast<float>(std::hypot(xform.mat[0][0], xform.mat[0][1])));
            const float sy = std::max(1e-3f, static_cast<float>(std::hypot(xform.mat[1][0], xform.mat[1][1])));
            const float rot = static_cast<float>(std::atan2(xform.mat[0][1], xform.mat[0][0]));

            imported.scale = {sx, sy};
            imported.rotationRadians = std::isfinite(rot) ? rot : 0.0f;
            imported.position.x = static_cast<float>(worldCx - static_cast<double>(trimW) * sx * 0.5);
            imported.position.y = static_cast<float>(worldCy - static_cast<double>(trimH) * sy * 0.5);
        }
        else
        {
            imported.position.x = static_cast<float>(region.left + minX);
            imported.position.y = static_cast<float>(region.top + minY);
        }

        // 读取图层不透明度（0..100 -> 0..1）。
        AEGP_StreamRefH opacityStream = nullptr;
        if (streamSuite->AEGP_GetNewLayerStream(pluginId, layerH, AEGP_LayerStream_OPACITY, &opacityStream) ==
                A_Err_NONE &&
            opacityStream != nullptr)
        {
            AEGP_StreamValue2 opVal{};
            if (streamSuite->AEGP_GetNewStreamValue(
                    pluginId, opacityStream, AEGP_LTimeMode_CompTime, &renderTime, FALSE, &opVal) == A_Err_NONE)
            {
                imported.opacity = std::clamp(static_cast<float>(opVal.val.one_d / 100.0), 0.0f, 1.0f);
                streamSuite->AEGP_DisposeStreamValue(&opVal);
            }
            streamSuite->AEGP_DisposeStream(opacityStream);
        }

        outLayers.push_back(std::move(imported));
        if (onProgress)
        {
            onProgress(ci + 1, totalCandidates, outLayers.back().name);
        }
    }

    if (outLayers.empty())
    {
        outError = "所选预合成在当前时刻没有可见的非透明视频图层。";
        WritePrecompDebugLog("RenderPrecompLayers: empty result compId=" + std::to_string(compItemId));
        return false;
    }
    WritePrecompDebugLog("RenderPrecompLayers: ok compId=" + std::to_string(compItemId) +
                         " layers=" + std::to_string(outLayers.size()));
    return true;
}
} // namespace aerig::ae
