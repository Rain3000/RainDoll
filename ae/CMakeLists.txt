# 效果插件目标：RainDoll.aex
#
# T0.1 只做「能在 AE 里加载的最小插件」：
#   - 名字 / 分类 / 匹配名注册为 Rig
#   - 渲染时把输入层原样输出（纯色层加了这个效果后画面不变）
#   - 支持 8bpc / 16bpc（PF_OutFlag_DEEP_COLOR_AWARE）
# 后续任务卡（T0.2 起）再往这里加参数、按钮和真正的渲染逻辑。

set(AE_RIG_PLUGIN_SOURCES
    RigPlugin.cpp
    RigPrecompImport.cpp
    RigPrecompImport.h
    RigStrings.cpp
    "${AE_RIG_SDK_EXAMPLES_DIR}/Util/AEGP_SuiteHandler.cpp"
    "${AE_RIG_SDK_EXAMPLES_DIR}/Util/MissingSuiteError.cpp")

# 生成嵌入 DLL 的 PiPL 资源（AE 靠它识别插件）。
set(AE_RIG_PIPL_RC "${CMAKE_CURRENT_BINARY_DIR}/generated/RigPiPL.rc")
ae_rig_generate_pipl("${AE_RIG_PIPL_RC}" "${CMAKE_CURRENT_SOURCE_DIR}/RigPiPL.r")

add_library(RigAex MODULE
    ${AE_RIG_PLUGIN_SOURCES}
    "${AE_RIG_PIPL_RC}")

set_source_files_properties("${AE_RIG_PIPL_RC}" PROPERTIES GENERATED TRUE)

ae_rig_plugin_target_defaults(RigAex)

# 编辑器窗口（Win32 + D3D11 + ImGui）以静态库形式编进插件。
# 它不包含 AE SDK 头文件，插件通过 EditorApp.h 的 RunColorEditor() 调用。
target_link_libraries(RigAex PRIVATE aerig_core aerig_editor aerig_render)
