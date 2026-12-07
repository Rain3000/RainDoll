# Dear ImGui（vendored，docking 分支）+ Win32/DX11 backend 的构建脚本。
#
# 第三方库说明见本目录的 VERSION.txt / LICENSE.txt。
# 这里只编译 core + Win32/DX11 两个 backend；其它 backend 已删除。

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_dx11.cpp")

target_include_directories(imgui PUBLIC
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends")

target_compile_definitions(imgui PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

if(MSVC)
    # 第三方代码：保持默认警告级别，避免大量无意义警告。
    target_compile_options(imgui PRIVATE /W3 /utf-8)
    set_property(TARGET imgui PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi imm32)

set_target_properties(imgui PROPERTIES FOLDER "external")
