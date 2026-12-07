#pragma once

// AEGP 预合成查询与图层（含 AE 效果）渲染导入接口。
// 仅在 ae/ 模块内使用；editor/ 通过纯 C++ 回调消费输出结果，绝不接触 AE SDK。

#include "AE_Effect.h"

#include "EditorApp.h"
#include "RigDocument.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace aerig::ae
{
// 在 PF_Cmd_GLOBAL_SETUP 阶段注册 AEGP 插件 ID（官方 SDK 要求，保证后续 AEGP 查询可用）。
void RegisterAegpPlugin(PF_InData* in_data, PF_OutData* out_data);
std::string CurrentRigCompName(PF_InData* in_data, PF_OutData* out_data);

// 列出当前 AE 工程中可供导入的合成/预合成（其它预合成优先，当前合成若含其他图层也会列在末尾，渲染时会自动跳过自身效果层）。
std::vector<aerig::HostPrecompInfo> ListProjectPrecomps(PF_InData* in_data,
                                                        PF_OutData* out_data,
                                                        std::string* outDiagnostic = nullptr);

// 按自底向上（画家顺序）逐层渲染指定 AE 预合成在 `timeSeconds` 时刻的画面（自动包含各层已添加的效果与蒙版），
// 裁切透明边距并提取精确的世界变换与不透明度，输出为核心 `ImageLayer` 列表。
bool RenderPrecompLayers(
    PF_InData* in_data,
    PF_OutData* out_data,
    std::int32_t compItemId,
    double timeSeconds,
    std::vector<aerig::ImageLayer>& outLayers,
    std::string& outError,
    const std::function<void(int done, int total, const std::string& layerName)>& onProgress = {},
    const std::atomic<bool>* cancelFlag = nullptr);
} // namespace aerig::ae
