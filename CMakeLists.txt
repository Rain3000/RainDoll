# AE 骨骼动画插件（Windows / After Effects）
#
# 顶层构建脚本：核心库、AE 效果插件与自动化测试。
#
# 详细步骤见 docs/BUILD.md。

cmake_minimum_required(VERSION 3.28)

project(AERig VERSION 0.1.0 LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "本项目只支持 Windows（After Effects 效果插件仅 Windows x64）。")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "只支持 x64 构建（After Effects 是 64 位程序）。请用 -A x64 或 x64 预设。")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(AE_RIG_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "项目根目录")

option(AE_RIG_BUILD_PLUGIN "编译 After Effects 效果插件" ON)
option(AE_RIG_BUILD_TESTS "编译自动化测试（无需启动 After Effects）" ON)

add_subdirectory(external/psd_sdk)
add_subdirectory(external/lz4)
add_subdirectory(core)

if(AE_RIG_BUILD_PLUGIN)
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
    include(AeSdk)
    ae_rig_configure_sdk()

    add_subdirectory(external/imgui)
    add_subdirectory(render)
    add_subdirectory(editor)
    add_subdirectory(ae)
    add_subdirectory(tools/standalone)
    add_subdirectory(tools/installer)
endif()

if(AE_RIG_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
