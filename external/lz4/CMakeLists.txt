add_library(lz4 STATIC
    lz4.c
    lz4.h)

target_include_directories(lz4 PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(lz4 PRIVATE
    _CRT_SECURE_NO_WARNINGS)

if(MSVC)
    target_compile_options(lz4 PRIVATE /W3 /utf-8)
    set_property(TARGET lz4 PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(lz4 PROPERTIES FOLDER "external")
