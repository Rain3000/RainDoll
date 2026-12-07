add_executable(RigCoreTests
    core_animation.cpp
    core_arap.cpp
    core_commands.cpp
    core_document.cpp
    core_ik.cpp
    core_mesh.cpp
    core_physics.cpp
    core_psd.cpp
    core_serialization.cpp
    core_skinning.cpp
    core_slots.cpp
    core_spine_constraints.cpp
    core_spine_json.cpp
    core_sway.cpp
    core_weight_paint.cpp)
target_link_libraries(RigCoreTests PRIVATE aerig_core psd_sdk)
target_include_directories(RigCoreTests SYSTEM PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/doctest")
target_compile_definitions(RigCoreTests PRIVATE
    AE_RIG_TEST_ASSET_DIR="${AE_RIG_SOURCE_DIR}/assets")

if(MSVC)
    target_compile_options(RigCoreTests PRIVATE /W4 /utf-8)
    set_property(TARGET RigCoreTests PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigCoreTests PROPERTIES FOLDER "tests")
add_test(NAME rig_core_document COMMAND RigCoreTests)

if(NOT AE_RIG_BUILD_PLUGIN)
    return()
endif()

# 冒烟测试：不需要启动 After Effects，验证 Rig.aex 是否「像」一个合法的 AE 效果插件。
#
# 这不能代替在 AE 里亲手验证，但能在编译阶段挡住 90% 的低级错误
# （没导出入口、PiPL 资源没嵌进去、名称写错等）。

add_executable(RigPluginSmoke ae_plugin_smoke.cpp)

target_include_directories(RigPluginSmoke PRIVATE
    "${AE_RIG_SDK_HEADERS_DIR}"
    "${AE_RIG_SDK_HEADERS_DIR}/SP"
    "${AE_RIG_SDK_EXAMPLES_DIR}/Util")

target_compile_definitions(RigPluginSmoke PRIVATE
    MSWindows
    WIN32
    _WINDOWS
    _CRT_SECURE_NO_WARNINGS
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(RigPluginSmoke PRIVATE /W4 /utf-8)
    set_property(TARGET RigPluginSmoke PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigPluginSmoke PROPERTIES FOLDER "tests")

add_test(NAME rig_plugin_smoke
    COMMAND RigPluginSmoke "$<TARGET_FILE:RigAex>")

# 假宿主测试：加载 Rig.aex，自己伪造 AE 的调用环境，验证参数表、文档数据、
# 8/16bpc 渲染颜色等逻辑（不需要启动 AE）。
add_executable(RigHostSim ae_host_sim.cpp)
target_link_libraries(RigHostSim PRIVATE aerig_core aerig_render)

target_include_directories(RigHostSim PRIVATE
    "${AE_RIG_SDK_HEADERS_DIR}"
    "${AE_RIG_SDK_HEADERS_DIR}/SP"
    "${AE_RIG_SDK_EXAMPLES_DIR}/Util")

target_compile_definitions(RigHostSim PRIVATE
    MSWindows
    WIN32
    _WINDOWS
    _CRT_SECURE_NO_WARNINGS
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(RigHostSim PRIVATE /W4 /utf-8)
    set_property(TARGET RigHostSim PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigHostSim PROPERTIES FOLDER "tests")

add_test(NAME rig_host_sim
    COMMAND RigHostSim "$<TARGET_FILE:RigAex>")

# 编辑器窗口冒烟测试：真的打开一个 Win32 + D3D11 + ImGui 窗口，自动关闭，
# 检查窗口/设备创建和至少渲染一帧是否成功（不需要启动 AE）。
add_executable(RigEditorSmoke editor_smoke.cpp)

target_link_libraries(RigEditorSmoke PRIVATE aerig_editor)

if(MSVC)
    target_compile_options(RigEditorSmoke PRIVATE /W4 /utf-8)
    set_property(TARGET RigEditorSmoke PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigEditorSmoke PROPERTIES FOLDER "tests")

add_test(NAME rig_editor_smoke
    COMMAND RigEditorSmoke 1200)

# 编辑器会话与撤销/重做单元测试（纯 C++，无需弹窗）。
add_executable(RigEditorSessionTests editor_session.cpp)

target_link_libraries(RigEditorSessionTests PRIVATE aerig_editor)
target_include_directories(RigEditorSessionTests SYSTEM PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/doctest")

if(MSVC)
    target_compile_options(RigEditorSessionTests PRIVATE /W4 /utf-8)
    set_property(TARGET RigEditorSessionTests PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigEditorSessionTests PROPERTIES FOLDER "tests")

add_test(NAME rig_editor_session
    COMMAND RigEditorSessionTests)

# 预渲染 LZ4 帧缓存与过期检测/降分辨率/ROI 单元测试。
add_executable(RigFrameCacheTests render_frame_cache.cpp)
target_link_libraries(RigFrameCacheTests PRIVATE aerig_render)
target_include_directories(RigFrameCacheTests SYSTEM PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/doctest")

if(MSVC)
    target_compile_options(RigFrameCacheTests PRIVATE /W4 /utf-8)
    set_property(TARGET RigFrameCacheTests PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigFrameCacheTests PROPERTIES FOLDER "tests")
add_test(NAME rig_frame_cache
    COMMAND RigFrameCacheTests)


# Optional Python runner covers HTTP and the production MCP subprocess without AE.
find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_executable(RigAiBridgeTestHost ai_bridge_host.cpp)
    target_link_libraries(RigAiBridgeTestHost PRIVATE aerig_editor)
    set_target_properties(RigAiBridgeTestHost PROPERTIES FOLDER "tests")
    if(MSVC)
        target_compile_options(RigAiBridgeTestHost PRIVATE /W4 /utf-8)
        set_property(TARGET RigAiBridgeTestHost PROPERTY MSVC_RUNTIME_LIBRARY
            "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    add_test(NAME rig_ai_bridge
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ai_bridge_integration.py"
                "$<TARGET_FILE:RigAiBridgeTestHost>" "${AE_RIG_SOURCE_DIR}/tools/mcp/ae_rig_mcp.py")
    set_tests_properties(rig_ai_bridge PROPERTIES TIMEOUT 70)
endif()

# 崩溃/报错收集、紧急备份、诊断 ZIP 导出、在线上报与原生弹窗单元测试。
add_executable(RigCrashReporterTests crash_reporter.cpp)
target_link_libraries(RigCrashReporterTests PRIVATE aerig_editor ws2_32)
target_include_directories(RigCrashReporterTests SYSTEM PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/doctest"
    "${AE_RIG_SOURCE_DIR}/external")
target_compile_definitions(RigCrashReporterTests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(RigCrashReporterTests PRIVATE /W4 /utf-8)
    set_property(TARGET RigCrashReporterTests PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigCrashReporterTests PROPERTIES FOLDER "tests")
add_test(NAME rig_crash_reporter
    COMMAND RigCrashReporterTests)

# 安装程序目录扫描、安装校验、旧版清理与 RainDollSetup.exe 嵌入资源校验。
add_executable(RigInstallerTests installer_logic.cpp)
target_link_libraries(RigInstallerTests PRIVATE aerig_installer_core)
target_include_directories(RigInstallerTests SYSTEM PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/doctest")
target_compile_definitions(RigInstallerTests PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    RAINDOLL_TEST_AEX_PATH="$<TARGET_FILE:RigAex>"
    RAINDOLL_TEST_SETUP_PATH="$<TARGET_FILE:RigInstaller>")
add_dependencies(RigInstallerTests RigAex RigInstaller)

if(MSVC)
    target_compile_options(RigInstallerTests PRIVATE /W4 /utf-8)
    set_property(TARGET RigInstallerTests PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigInstallerTests PROPERTIES FOLDER "tests")
add_test(NAME rig_installer_logic
    COMMAND RigInstallerTests)
