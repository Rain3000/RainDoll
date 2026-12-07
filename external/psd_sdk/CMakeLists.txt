# MolecularMatters/psd_sdk（vendored，2-clause BSD License）。
# 仅编译 Windows 所需源文件，保持静态 CRT（/MT）与本项目一致。

set(PSD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Psd")

add_library(psd_sdk STATIC
    "${PSD_DIR}/PsdAllocator.cpp"
    "${PSD_DIR}/PsdBlendMode.cpp"
    "${PSD_DIR}/PsdColorMode.cpp"
    "${PSD_DIR}/PsdDecompressRle.cpp"
    "${PSD_DIR}/PsdExport.cpp"
    "${PSD_DIR}/PsdFile.cpp"
    "${PSD_DIR}/PsdFixedSizeString.cpp"
    "${PSD_DIR}/PsdInterleave.cpp"
    "${PSD_DIR}/PsdLayerCanvasCopy.cpp"
    "${PSD_DIR}/PsdMallocAllocator.cpp"
    "${PSD_DIR}/PsdMemoryFile.cpp"
    "${PSD_DIR}/Psdminiz.cpp"
    "${PSD_DIR}/PsdNativeFile.cpp"
    "${PSD_DIR}/PsdParseColorModeDataSection.cpp"
    "${PSD_DIR}/PsdParseDocument.cpp"
    "${PSD_DIR}/PsdParseImageDataSection.cpp"
    "${PSD_DIR}/PsdParseImageResourcesSection.cpp"
    "${PSD_DIR}/PsdParseLayerMaskSection.cpp"
    "${PSD_DIR}/PsdPch.cpp"
    "${PSD_DIR}/PsdStringUtil.cpp"
    "${PSD_DIR}/PsdSyncFileReader.cpp"
    "${PSD_DIR}/PsdSyncFileWriter.cpp")

target_include_directories(psd_sdk PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(psd_sdk PRIVATE
    _CRT_SECURE_NO_WARNINGS
    NOMINMAX
    WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(psd_sdk PRIVATE /W0)
    set_property(TARGET psd_sdk PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set_target_properties(psd_sdk PROPERTIES FOLDER "external")
