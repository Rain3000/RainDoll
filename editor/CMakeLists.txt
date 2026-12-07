# Rig 编辑器模块（Dear ImGui docking + D3D11）。
#
# 重要约定（AGENTS.md）：editor/ 不允许包含 After Effects SDK 头文件。
# 插件（ae/）负责 AE 交互与 Sequence Data，编辑器只操作 core/ 文档并返回结果。

add_library(aerig_editor STATIC
    AiBridgeApi.cpp
    AiBridgeApi.h
    AiBridgeServer.cpp
    AiBridgeServer.h
    CrashDialog.cpp
    CrashDialog.h
    CrashReporter.cpp
    CrashReporter.h
    EditorApp.cpp
    EditorApp.h
    EditorSession.cpp
    EditorSession.h
    EditorStyle.cpp
    EditorStyle.h
    PhysicsCommands.cpp
    PhysicsPresets.h
    PinCommands.cpp
    SlotCommands.cpp
    SwayCommands.cpp
    SwayPresets.h
    ViewportCamera.cpp
    ViewportCamera.h)

target_include_directories(aerig_editor PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

target_include_directories(aerig_editor SYSTEM PRIVATE "${AE_RIG_SOURCE_DIR}/external")

target_compile_definitions(aerig_editor PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS)

target_link_libraries(aerig_editor PUBLIC
    aerig_core
    aerig_render
    imgui
    comdlg32
    user32
    gdi32
    PRIVATE ws2_32 bcrypt shell32 ole32 dwmapi winhttp dxgi d3dcompiler)

if(MSVC)
    target_compile_options(aerig_editor PRIVATE /W4 /utf-8)
    set_property(TARGET aerig_editor PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(aerig_editor PROPERTIES FOLDER "editor")
