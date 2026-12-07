# After Effects SDK 接入辅助脚本。
#
# 这个文件负责三件事：
#   1. 校验 external/ae_sdk 是否存在、是否包含需要的头文件和 PiPL 工具；
#   2. 找到生成 PiPL 资源所需的 MSVC 预处理器 cl.exe；
#   3. 把官方模板的 PiPL 生成流程（cl /P -> PiPLtool -> cl /P）封装成 CMake 函数。
#
# 背景：Windows 版 AE 效果插件必须在 DLL 里嵌入一个 "PiPL" 资源，AE 靠它
# 才能在「效果」菜单里认出插件。官方 Windows 模板用 MSBuild 自定义步骤生成
# 这个资源；这里用 CMake 等价地生成，保证任何 VS 版本 / 生成器都能用。

if(NOT DEFINED AE_RIG_SOURCE_DIR)
    set(AE_RIG_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." CACHE INTERNAL "项目根目录")
endif()

set(AE_RIG_SDK_DIR "${AE_RIG_SOURCE_DIR}/external/ae_sdk"
    CACHE PATH "After Effects SDK 根目录（应包含 Examples/Headers）")
set(AE_RIG_MSVC_CL "" CACHE FILEPATH "生成 PiPL 时使用 cl.exe；留空则自动查找")

# 在 VS 安装目录里找最新的 cl.exe。
function(_ae_rig_find_cl OUT_VAR)
    set(_cl "")

    # 1) 用户显式指定
    if(AE_RIG_MSVC_CL AND EXISTS "${AE_RIG_MSVC_CL}")
        set(_cl "${AE_RIG_MSVC_CL}")
    endif()

    # 2) 非 Visual Studio 生成器（如 Ninja）会给出编译器完整路径
    if(NOT _cl AND EXISTS "${CMAKE_CXX_COMPILER}" AND CMAKE_CXX_COMPILER MATCHES "cl.exe$")
        set(_cl "${CMAKE_CXX_COMPILER}")
    endif()

    # 3) 用 vswhere 找 Visual Studio 安装位置
    if(NOT _cl)
        set(_vswhere "")
        foreach(_candidate
            "$ENV{ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
            "$ENV{ProgramFiles}/Microsoft Visual Studio/Installer/vswhere.exe")
            if(EXISTS "${_candidate}")
                set(_vswhere "${_candidate}")
                break()
            endif()
        endforeach()

        set(_vs_path "")
        if(_vswhere)
            execute_process(
                COMMAND "${_vswhere}" -latest -products "*"
                        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64
                        -property installationPath
                OUTPUT_VARIABLE _vs_path
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET
                RESULT_VARIABLE _vswhere_result)
        endif()

        if(_vs_path)
            file(GLOB _cl_candidates "${_vs_path}/VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe")
            if(_cl_candidates)
                list(SORT _cl_candidates)
                list(GET _cl_candidates -1 _cl)
            endif()
        endif()
    endif()

    # 4) 兜底：直接扫描 Program Files 下的 VS 安装
    if(NOT _cl)
        file(GLOB _cl_candidates
            "C:/Program Files/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe"
            "C:/Program Files (x86)/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe")
        if(_cl_candidates)
            list(SORT _cl_candidates)
            list(GET _cl_candidates -1 _cl)
        endif()
    endif()

    set(${OUT_VAR} "${_cl}" PARENT_SCOPE)
endfunction()

# 校验 SDK 并缓存常用路径。找不到时给出人类可读的中文报错。
function(ae_rig_configure_sdk)
    set(_sdk "${AE_RIG_SDK_DIR}")
    set(_examples "${_sdk}/Examples")
    set(_headers "${_examples}/Headers")
    set(_pipltool "${_examples}/Resources/PiPLtool.exe")

    if(NOT EXISTS "${_headers}/AE_Effect.h" OR NOT EXISTS "${_headers}/AEConfig.h")
        message(FATAL_ERROR
            "找不到 After Effects SDK。\n"
            "  期望位置: ${_sdk}\n"
            "  其中应包含 Examples/Headers/AE_Effect.h。\n"
            "  请把 Adobe 官网下载的 SDK 解压到 external/ae_sdk/，"
            "或用 -DAE_RIG_SDK_DIR=<SDK 目录> 指定位置。")
    endif()

    if(NOT EXISTS "${_pipltool}")
        message(FATAL_ERROR
            "找不到 PiPL 工具: ${_pipltool}\n"
            "SDK 不完整，请重新解压 Adobe After Effects SDK 到 external/ae_sdk/。")
    endif()

    _ae_rig_find_cl(_cl)
    if(NOT _cl)
        message(FATAL_ERROR
            "找不到用于生成 PiPL 的 MSVC 编译器 cl.exe。\n"
            "请用 Visual Studio 18 2026 的 CMake，"
            "或用 -DAE_RIG_MSVC_CL=<cl.exe 完整路径> 指定。")
    endif()

    set(AE_RIG_SDK_EXAMPLES_DIR "${_examples}" CACHE INTERNAL "AE SDK Examples 目录")
    set(AE_RIG_SDK_HEADERS_DIR "${_headers}" CACHE INTERNAL "AE SDK 头文件目录")
    set(AE_RIG_PIPLTOOL "${_pipltool}" CACHE INTERNAL "AE SDK PiPLtool.exe")
    set(AE_RIG_MSVC_CL "${_cl}" CACHE FILEPATH "生成 PiPL 时使用 cl.exe" FORCE)

    message(STATUS "After Effects SDK: ${_sdk}")
    message(STATUS "生成 PiPL 的 cl.exe: ${_cl}")
endfunction()

# 从 SDK 的 .r 资源模板生成 Windows 可编译的 .rc。
#
#   ae_rig_generate_pipl(<输出 .rc 路径> <输入 .r 路径>)
#
# 流程与官方 Win/Skeleton.vcxproj 的 CustomBuild 一致：
#   cl /P  <plugin>PiPL.r        -> <stem>.i（展开 #include / #ifdef）
#   PiPLtool.exe <stem>.i        -> <stem>.rrc（Mac 资源语法 -> Windows rc 语法）
#   cl /P /D MSWindows <stem>.rrc -> <stem>.i（展开 RSCL32 等宏）
# 这里在 CMake 配置阶段完成，生成的 .rc 交给正常资源编译流程。
function(ae_rig_generate_pipl out_rc in_r)
    if(NOT EXISTS "${in_r}")
        message(FATAL_ERROR "PiPL 模板不存在: ${in_r}")
    endif()

    get_filename_component(_stem "${in_r}" NAME_WE)
    get_filename_component(_out_dir "${out_rc}" DIRECTORY)
    # 让 .r 能 #include 自己目录下的头文件（例如 ae/RigVersion.h 提供版本号）。
    get_filename_component(_in_dir "${in_r}" DIRECTORY)
    set(_work "${CMAKE_CURRENT_BINARY_DIR}/pipl")
    file(MAKE_DIRECTORY "${_work}" "${_out_dir}")

    # 输入模板变化时触发 CMake 重新配置（否则生成结果不会更新）。
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${in_r}")

    set(_cl "${AE_RIG_MSVC_CL}")
    set(_include "${AE_RIG_SDK_HEADERS_DIR}")

    # 第 1 步：C 预处理，展开 #include 与 #ifdef。
    execute_process(
        COMMAND "${_cl}" /nologo /P "/I${_include}" "/I${_in_dir}" "${in_r}"
        WORKING_DIRECTORY "${_work}"
        RESULT_VARIABLE _step1_result
        OUTPUT_VARIABLE _step1_out
        ERROR_VARIABLE _step1_err)
    set(_preprocessed "${_work}/${_stem}.i")
    if(NOT _step1_result EQUAL 0 OR NOT EXISTS "${_preprocessed}")
        message(FATAL_ERROR "PiPL 预处理失败（第 1 步）。\n${_step1_out}\n${_step1_err}")
    endif()
    file(READ "${_preprocessed}" _text)
    _ae_rig_strip_line_markers(_text)

    file(WRITE "${_work}/${_stem}.rr" "${_text}")

    # 第 2 步：Mac 资源语法转 Windows rc 语法。
    execute_process(
        COMMAND "${AE_RIG_PIPLTOOL}" "${_work}/${_stem}.rr" "${_work}/${_stem}.rrc"
        RESULT_VARIABLE _step2_result
        OUTPUT_VARIABLE _step2_out
        ERROR_VARIABLE _step2_err)
    if(NOT _step2_result EQUAL 0 OR NOT EXISTS "${_work}/${_stem}.rrc")
        message(FATAL_ERROR "PiPLtool 转换失败（第 2 步）。\n${_step2_out}\n${_step2_err}")
    endif()
    file(READ "${_work}/${_stem}.rrc" _rrc_text)
    if(NOT _rrc_text MATCHES "PiPL")
        message(FATAL_ERROR "PiPLtool 输出异常，未找到 PiPL 资源: ${_work}/${_stem}.rrc")
    endif()

    # 第 3 步：再次预处理，展开 PiPLtool 生成的 RSCL32/RSCS32 宏。
    execute_process(
        COMMAND "${_cl}" /nologo /P /D MSWindows "${_work}/${_stem}.rrc"
        WORKING_DIRECTORY "${_work}"
        RESULT_VARIABLE _step3_result
        OUTPUT_VARIABLE _step3_out
        ERROR_VARIABLE _step3_err)
    if(NOT _step3_result EQUAL 0 OR NOT EXISTS "${_preprocessed}")
        message(FATAL_ERROR "PiPL 预处理失败（第 3 步）。\n${_step3_out}\n${_step3_err}")
    endif()
    file(READ "${_preprocessed}" _rc_text)
    _ae_rig_strip_line_markers(_rc_text)
    file(WRITE "${out_rc}" "${_rc_text}")

    message(STATUS "已生成 PiPL 资源: ${out_rc}")
endfunction()

# 去掉 cl /P 输出里的 #line 标记（rc.exe 不需要，留着也无害，但更干净）。
function(_ae_rig_strip_line_markers out_var)
    set(_text "${${out_var}}")
    string(REPLACE "\r\n" "\n" _text "${_text}")
    string(REGEX REPLACE "#line[^\n]*\n" "" _text "${_text}")
    set(${out_var} "${_text}" PARENT_SCOPE)
endfunction()

# 效果插件目标的统一设置：SDK 头文件、编码、警告、静态 CRT、输出名。
function(ae_rig_plugin_target_defaults target)
    target_include_directories(${target} PRIVATE
        "${AE_RIG_SDK_HEADERS_DIR}"
        "${AE_RIG_SDK_HEADERS_DIR}/SP"
        "${AE_RIG_SDK_EXAMPLES_DIR}/Resources"
        "${AE_RIG_SDK_EXAMPLES_DIR}/Util")

    target_compile_definitions(${target} PRIVATE
        MSWindows
        WIN32
        _WINDOWS
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN)

    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
        # 插件自带静态 CRT，避免 AE 机器上缺 VC++ 运行库导致加载失败。
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY
            "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()

    # 统一输出到 build/bin（VS 生成器默认会多套一层 <配置> 子目录）。
    set_target_properties(${target} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "RainDoll"
        SUFFIX ".aex"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        FOLDER "ae")

    foreach(_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${_config} "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY_${_config} "${CMAKE_BINARY_DIR}/bin"
            ARCHIVE_OUTPUT_DIRECTORY_${_config} "${CMAKE_BINARY_DIR}/bin")
    endforeach()
endfunction()
