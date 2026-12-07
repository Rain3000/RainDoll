add_library(aerig_core STATIC
    AnimationChannel.cpp
    AnimationSampler.cpp
    ArapDeformer.cpp
    BoneTransforms.cpp
    DocumentBinary.cpp
    DocumentHistory.cpp
    DocumentSerialization.cpp
    IkGeometry.cpp
    ImageImport.cpp
    InverseKinematics.cpp
    MeshGenerator.cpp
    MeshWarp.cpp
    PhysicsSimulator.cpp
    PoseEvaluator.cpp
    PsdImport.cpp
    Skinning.cpp
    SlotEvaluator.cpp
    SpineAtlas.cpp
    SpineBinary.cpp
    SpineConstraints.cpp
    SpineJson.cpp
    SpineProject.cpp
    SwayEvaluator.cpp
    WeightPaint.cpp)
target_include_directories(aerig_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(aerig_core SYSTEM PUBLIC "${AE_RIG_SOURCE_DIR}/external/glm")
target_include_directories(aerig_core SYSTEM PRIVATE
    "${AE_RIG_SOURCE_DIR}/external/stb"
    "${AE_RIG_SOURCE_DIR}/external/cdt/include"
    "${AE_RIG_SOURCE_DIR}/external/eigen"
    "${AE_RIG_SOURCE_DIR}/external/nlohmann")
target_link_libraries(aerig_core PRIVATE psd_sdk ole32 windowscodecs)
target_compile_features(aerig_core PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(aerig_core PRIVATE /W4 /utf-8)
    set_property(TARGET aerig_core PROPERTY MSVC_RUNTIME_LIBRARY
        "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
