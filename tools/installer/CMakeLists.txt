# Windows 图形化一键安装程序（RainDollSetup.exe）。
# 将构建产出的 RainDoll.aex 以 RCDATA 资源直接嵌入安装程序，实现单文件分发。

add_library(aerig_installer_core STATIC
    InstallerCore.cpp
    InstallerCore.h)

target_include_directories(aerig_installer_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(aerig_installer_core PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

target_link_libraries(aerig_installer_core PRIVATE advapi32 shell32 ole32)

if(MSVC)
    target_compile_options(aerig_installer_core PRIVATE /W4 /utf-8)
    set_property(TARGET aerig_installer_core PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(aerig_installer_core PROPERTIES FOLDER "tools")

set(RAINDOLL_EMBEDDED_AEX_PATH "${CMAKE_BINARY_DIR}/bin/RainDoll.aex")
configure_file(installer.rc.in "${CMAKE_CURRENT_BINARY_DIR}/installer.rc" @ONLY)

add_executable(RigInstaller WIN32
    main.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/installer.rc")

add_dependencies(RigInstaller RigAex)

target_link_libraries(RigInstaller PRIVATE
    aerig_installer_core
    dwmapi
    shell32
    ole32
    user32
    gdi32)

target_compile_definitions(RigInstaller PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(RigInstaller PRIVATE /W4 /utf-8)
    set_property(TARGET RigInstaller PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigInstaller PROPERTIES
    OUTPUT_NAME "RainDollSetup"
    FOLDER "tools"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_BINARY_DIR}/bin")
