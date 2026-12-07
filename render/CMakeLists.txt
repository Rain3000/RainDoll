# 离屏 D3D11 渲染器（不依赖 AE SDK；编辑器/插件/独立程序都能共用）。
add_library(aerig_render STATIC
    FrameCache.cpp
    FrameCache.h
    OffscreenRenderer.cpp
    OffscreenRenderer.h
    PngOutput.cpp
    PngOutput.h)

target_include_directories(aerig_render PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

target_include_directories(aerig_render PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/stb")

target_compile_definitions(aerig_render PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

target_link_libraries(aerig_render PUBLIC
    aerig_core
    d3d11
    dxgi
    d3dcompiler)

target_link_libraries(aerig_render PRIVATE
    lz4
    ole32
    windowscodecs)

if(MSVC)
    target_compile_options(aerig_render PRIVATE /W4 /utf-8)
    set_property(TARGET aerig_render PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(aerig_render PROPERTIES FOLDER "render")