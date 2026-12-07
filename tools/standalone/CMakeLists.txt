# 不依赖 After Effects 的独立编辑器测试程序（tools/standalone/）。
# 方便开发与调试编辑器界面、布局、撤销重做和后续导入/绑定功能。

configure_file(demo.rc.in "${CMAKE_CURRENT_BINARY_DIR}/demo.rc" @ONLY)
add_executable(RigStandalone
    main.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/demo.rc")

target_link_libraries(RigStandalone PRIVATE
    aerig_core
    aerig_editor)

if(MSVC)
    target_compile_options(RigStandalone PRIVATE /W4 /utf-8)
    set_property(TARGET RigStandalone PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(RigStandalone PROPERTIES
    OUTPUT_NAME "RainDollStandalone"
    FOLDER "tools"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_BINARY_DIR}/bin")
