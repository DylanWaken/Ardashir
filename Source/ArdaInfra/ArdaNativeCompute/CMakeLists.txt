# ================================
# ArdaNativeCompute core module
# ================================
ardashir_add_module(ArdaNativeCompute Private/NativeCompute/ArdaComputePch.h)
target_link_libraries(ArdaNativeCompute
    PUBLIC Ardashir::ArdaBackend
    PRIVATE ${CMAKE_DL_LIBS})

ardashir_add_header_checks(ArdaNativeCompute Public Ardashir::ArdaBackend)
ardashir_add_header_checks(ArdaNativeCompute Private Ardashir::ArdaBackend)

set(ARDA_EMBED_BINARY_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/Cmake/EmbedBinary.cmake" CACHE INTERNAL "")

# ================================
# Built-in dynamically loaded Runtime Extensions
# (Pure C-ABI DLLs with zero linkage to ArdaBackend or EASTL)
# ================================
set(ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS "")

add_library(ArdaCudaRuntimeExtension SHARED
    Extensions/Runtime/Cuda/ArdaCudaRuntimeExtension.cpp)
target_compile_features(ArdaCudaRuntimeExtension PRIVATE cxx_std_17)
target_include_directories(ArdaCudaRuntimeExtension PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Public"
    "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackendImpls/Cuda/Public")
set_target_properties(ArdaCudaRuntimeExtension PROPERTIES
    PREFIX ""
    FOLDER "Ardashir/ComputeExtensions/Runtimes")
list(APPEND ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS ArdaCudaRuntimeExtension)

if(WIN32)
    add_library(ArdaNvapiRuntimeExtension SHARED
        Extensions/Runtime/Nvapi/ArdaD3D12Nvapi.h
        Extensions/Runtime/Nvapi/ArdaNvapiRuntimeExtension.cpp)
    target_compile_features(ArdaNvapiRuntimeExtension PRIVATE cxx_std_17)
    target_include_directories(ArdaNvapiRuntimeExtension PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/Public"
        "${CMAKE_CURRENT_SOURCE_DIR}/Extensions/Runtime/Nvapi")
    set_target_properties(ArdaNvapiRuntimeExtension PROPERTIES
        PREFIX ""
        FOLDER "Ardashir/ComputeExtensions/Runtimes")
    list(APPEND ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS ArdaNvapiRuntimeExtension)
endif()

set(ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS "${ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS}" CACHE INTERNAL "")

# ================================
# Built-in dynamically loaded Kernel / Operator Extensions
# ================================
set(ARDA_BUILTIN_KERNEL_EXTENSION_TARGETS "")

set(ArdaPackageFillPtx "${CMAKE_CURRENT_SOURCE_DIR}/Extensions/Kernels/Transfers/ArdaPackageFill.ptx")
set(ArdaPackageCopyPtx "${CMAKE_CURRENT_SOURCE_DIR}/Extensions/Kernels/Transfers/ArdaPackageCopy.ptx")
set(ArdaPackageFillPtxInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaPackageFillPtx.inl")
set(ArdaPackageCopyPtxInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaPackageCopyPtx.inl")

add_custom_command(
    OUTPUT "${ArdaPackageFillPtxInl}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${ArdaPackageFillPtx}" "-DOUTPUT=${ArdaPackageFillPtxInl}"
        "-DSYMBOL=gArdaPackageFillPtx" -P "${ARDA_EMBED_BINARY_SCRIPT}"
    DEPENDS "${ArdaPackageFillPtx}" "${ARDA_EMBED_BINARY_SCRIPT}" VERBATIM)
add_custom_command(
    OUTPUT "${ArdaPackageCopyPtxInl}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${ArdaPackageCopyPtx}" "-DOUTPUT=${ArdaPackageCopyPtxInl}"
        "-DSYMBOL=gArdaPackageCopyPtx" -P "${ARDA_EMBED_BINARY_SCRIPT}"
    DEPENDS "${ArdaPackageCopyPtx}" "${ARDA_EMBED_BINARY_SCRIPT}" VERBATIM)

add_library(ArdaTransferKernelExtension SHARED
    Extensions/Kernels/Transfers/ArdaTransferKernelExtension.cpp
    "${ArdaPackageFillPtxInl}"
    "${ArdaPackageCopyPtxInl}")
target_compile_features(ArdaTransferKernelExtension PRIVATE cxx_std_17)
target_include_directories(ArdaTransferKernelExtension PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/Public"
    "${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(ArdaTransferKernelExtension PROPERTIES
    PREFIX ""
    FOLDER "Ardashir/ComputeExtensions/Kernels")
list(APPEND ARDA_BUILTIN_KERNEL_EXTENSION_TARGETS ArdaTransferKernelExtension)

set(ARDA_BUILTIN_KERNEL_EXTENSION_TARGETS "${ARDA_BUILTIN_KERNEL_EXTENSION_TARGETS}" CACHE INTERNAL "")

# ================================
# Deployment helper for executables and test suites
# Copies dynamic Runtime and Kernel Extensions next to Target under:
#   <exe_dir>/ComputeExtensions/Runtimes/
#   <exe_dir>/ComputeExtensions/Kernels/
# ================================
function(ardashir_deploy_compute_extensions Target)
    if(NOT TARGET "${Target}")
        return()
    endif()
    add_dependencies("${Target}"
        ${ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS}
        ${ARDA_BUILTIN_KERNEL_EXTENSION_TARGETS})
    add_custom_command(TARGET "${Target}" POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${Target}>/ComputeExtensions/Runtimes"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${Target}>/ComputeExtensions/Kernels")
    foreach(ExtTarget IN LISTS ARDA_BUILTIN_RUNTIME_EXTENSION_TARGETS)
        add_custom_command(TARGET "${Target}" POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:${ExtTarget}>"
                "$<TARGET_FILE_DIR:${Target}>/ComputeExtensions/Runtimes/$<TARGET_FILE_NAME:${ExtTarget}>")
    endforeach()
    foreach(ExtTarget IN LISTS ARDA_BUILTIN_KERNEL_EXTENSION_TARGETS)
        add_custom_command(TARGET "${Target}" POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:${ExtTarget}>"
                "$<TARGET_FILE_DIR:${Target}>/ComputeExtensions/Kernels/$<TARGET_FILE_NAME:${ExtTarget}>")
    endforeach()
endfunction()

# ================================
# Module Tests & Synthetic Dynamic Test Extensions
# ================================
ardashir_add_module_tests(ArdaNativeCompute ArdaNativeComputeTests)
if(TARGET ArdaNativeComputeTests)
    ardashir_test_validation(ArdaNativeComputeTests)
    ardashir_deploy_graphics_extensions(ArdaNativeComputeTests)
    ardashir_deploy_compute_extensions(ArdaNativeComputeTests)
    target_link_libraries(ArdaNativeComputeTests PRIVATE Ardashir::ArdaBackendCuda)

    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        ardashir_deploy_d3d12_agility(ArdaNativeComputeTests)
    endif()

    # Synthetic dynamic Runtime Extension DLL
    add_library(ArdaTestRuntimeExtension SHARED
        TestExtensions/ArdaTestRuntimeExtension.cpp)
    target_compile_features(ArdaTestRuntimeExtension PRIVATE cxx_std_17)
    target_include_directories(ArdaTestRuntimeExtension PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/Public")
    set_target_properties(ArdaTestRuntimeExtension PROPERTIES
        PREFIX ""
        FOLDER "Ardashir/Tests")

    # Synthetic + CUDA + NVAPI dynamic Kernel Extension DLL
    set(ArdaNativeFillPtx "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Shaders/ArdaNativeFill.ptx")
    set(ArdaNativeFillPtxInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaNativeFillPtx.inl")
    add_custom_command(
        OUTPUT "${ArdaNativeFillPtxInl}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=${ArdaNativeFillPtx}" "-DOUTPUT=${ArdaNativeFillPtxInl}"
            "-DSYMBOL=gArdaNativeFillPtx" -P "${ARDA_EMBED_BINARY_SCRIPT}"
        DEPENDS "${ArdaNativeFillPtx}" "${ARDA_EMBED_BINARY_SCRIPT}" VERBATIM)

    set(TestKernelGeneratedHeaders "${ArdaNativeFillPtxInl}")
    set(TestKernelHasShaders OFF)
    set(TestKernelHasNvapiShader OFF)

    if(ARDASHIR_DXC_EXECUTABLE)
        set(FallbackHlsl "${CMAKE_CURRENT_SOURCE_DIR}/TestExtensions/ArdaTestKernelFallback.hlsl")
        set(FallbackDxil "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestKernelFallback.dxil")
        set(FallbackSpv "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestKernelFallback.spv")
        set(FallbackDxilInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestKernelFallbackDxil.inl")
        set(FallbackSpvInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestKernelFallbackSpv.inl")
        add_custom_command(
            OUTPUT "${FallbackDxil}"
            COMMAND "${ARDASHIR_DXC_EXECUTABLE}" -T cs_6_0 -E main -Fo "${FallbackDxil}" "${FallbackHlsl}"
            DEPENDS "${FallbackHlsl}" VERBATIM)
        add_custom_command(
            OUTPUT "${FallbackSpv}"
            COMMAND "${ARDASHIR_DXC_EXECUTABLE}" -spirv -fspv-target-env=vulkan1.3 -fvk-u-shift 384 0 -fvk-b-shift 256 0
                -T cs_6_0 -E main -Fo "${FallbackSpv}" "${FallbackHlsl}"
            DEPENDS "${FallbackHlsl}" VERBATIM)
        add_custom_command(
            OUTPUT "${FallbackDxilInl}"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${FallbackDxil}" "-DOUTPUT=${FallbackDxilInl}"
                "-DSYMBOL=gArdaTestKernelFallbackDxil" -P "${ARDA_EMBED_BINARY_SCRIPT}"
            DEPENDS "${FallbackDxil}" "${ARDA_EMBED_BINARY_SCRIPT}" VERBATIM)
        add_custom_command(
            OUTPUT "${FallbackSpvInl}"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${FallbackSpv}" "-DOUTPUT=${FallbackSpvInl}"
                "-DSYMBOL=gArdaTestKernelFallbackSpv" -P "${ARDA_EMBED_BINARY_SCRIPT}"
            DEPENDS "${FallbackSpv}" "${ARDA_EMBED_BINARY_SCRIPT}" VERBATIM)
        list(APPEND TestKernelGeneratedHeaders "${FallbackDxilInl}" "${FallbackSpvInl}")
        set(TestKernelHasShaders ON)

        if(WIN32 AND ARDASHIR_BACKEND_D3D12)
            set(NvapiHlsl "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Shaders/ArdaNvapiLaneId.hlsl")
            set(NvapiDxil "${CMAKE_CURRENT_BINARY_DIR}/ArdaNvapiLaneId.dxil")
            set(NvapiDxilInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaNvapiLaneIdDxil.inl")
            set(NvapiHeaders "${PROJECT_SOURCE_DIR}/ThirdParty/NVAPI")
            add_custom_command(
                OUTPUT "${NvapiDxil}"
                COMMAND "${ARDASHIR_DXC_EXECUTABLE}" -T cs_6_0 -E main -I "${NvapiHeaders}" -Fo "${NvapiDxil}" "${NvapiHlsl}"
                DEPENDS "${NvapiHlsl}"
                    "${NvapiHeaders}/nvHLSLExtns.h"
                    "${NvapiHeaders}/nvHLSLExtnsInternal.h"
                    "${NvapiHeaders}/nvShaderExtnEnums.h" VERBATIM)
            add_custom_command(
                OUTPUT "${NvapiDxilInl}"
                COMMAND "${CMAKE_COMMAND}" "-DINPUT=${NvapiDxil}" "-DOUTPUT=${NvapiDxilInl}"
                    "-DSYMBOL=gArdaNvapiLaneIdDxil" -P "${ARDA_EMBED_BINARY_SCRIPT}"
                DEPENDS "${NvapiDxil}" "${ARDA_EMBED_BINARY_SCRIPT}" VERBATIM)
            list(APPEND TestKernelGeneratedHeaders "${NvapiDxilInl}")
            set(TestKernelHasNvapiShader ON)
        endif()
    endif()

    add_library(ArdaTestKernelExtension SHARED
        TestExtensions/ArdaTestKernelExtension.cpp
        ${TestKernelGeneratedHeaders})
    target_compile_features(ArdaTestKernelExtension PRIVATE cxx_std_17)
    target_include_directories(ArdaTestKernelExtension PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/Public"
        "${CMAKE_CURRENT_BINARY_DIR}")
    if(TestKernelHasShaders)
        target_compile_definitions(ArdaTestKernelExtension PRIVATE ARDA_TEST_KERNEL_HAS_SHADERS=1)
        target_compile_definitions(ArdaNativeComputeTests PRIVATE ARDA_TEST_KERNEL_HAS_SHADERS=1)
    endif()
    if(TestKernelHasNvapiShader)
        target_compile_definitions(ArdaTestKernelExtension PRIVATE ARDA_TEST_KERNEL_HAS_NVAPI_SHADER=1)
        target_compile_definitions(ArdaNativeComputeTests PRIVATE ARDA_TEST_KERNEL_HAS_NVAPI_SHADER=1)
        target_compile_definitions(ArdaNativeComputeTests PRIVATE ARDA_NVAPI_TEST_SHADER="${NvapiDxil}")
    endif()
    set_target_properties(ArdaTestKernelExtension PROPERTIES
        PREFIX ""
        FOLDER "Ardashir/Tests")

    add_dependencies(ArdaNativeComputeTests ArdaTestRuntimeExtension ArdaTestKernelExtension)
    target_compile_definitions(ArdaNativeComputeTests PRIVATE
        ARDA_CUDA_RUNTIME_EXTENSION_PATH="$<TARGET_FILE:ArdaCudaRuntimeExtension>"
        ARDA_TRANSFER_KERNEL_EXTENSION_PATH="$<TARGET_FILE:ArdaTransferKernelExtension>"
        ARDA_TEST_RUNTIME_EXTENSION_PATH="$<TARGET_FILE:ArdaTestRuntimeExtension>"
        ARDA_TEST_KERNEL_EXTENSION_PATH="$<TARGET_FILE:ArdaTestKernelExtension>")
    if(WIN32)
        target_compile_definitions(ArdaNativeComputeTests PRIVATE
            ARDA_NVAPI_RUNTIME_EXTENSION_PATH="$<TARGET_FILE:ArdaNvapiRuntimeExtension>")
    endif()
endif()
