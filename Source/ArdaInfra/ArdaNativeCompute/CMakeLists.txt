add_library(ArdaNativeComputeHeaders INTERFACE)
add_library(Ardashir::ArdaNativeComputeHeaders ALIAS ArdaNativeComputeHeaders)
target_include_directories(ArdaNativeComputeHeaders INTERFACE
    "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackendImpls/Cuda/Public"
    "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackendImpls/NVAPI/Public")

add_library(ArdaNativeCompute INTERFACE)
add_library(Ardashir::ArdaNativeCompute ALIAS ArdaNativeCompute)
target_link_libraries(ArdaNativeCompute INTERFACE Ardashir::ArdaBackend)
add_custom_target(ArdaNativeComputePublicHeaders)
set_target_properties(ArdaNativeComputePublicHeaders PROPERTIES FOLDER "Ardashir/Tests")

ardashir_add_module_tests(ArdaNativeCompute ArdaNativeComputeTests)
if(TARGET ArdaNativeComputeTests)
    ardashir_test_validation(ArdaNativeComputeTests)
    target_link_libraries(ArdaNativeComputeTests PRIVATE
        Ardashir::ArdaNativeComputeCuda Ardashir::ArdaNativeComputeCiG Ardashir::ArdaNativeComputeNvapi)

    # Real external native compute plugin DLL compiled with plain C++ (zero CUDA compiler discovery).
    set(TestPluginGeneratedHeaders "")
    if(ARDASHIR_DXC_EXECUTABLE)
        set(FallbackHlsl "${CMAKE_CURRENT_SOURCE_DIR}/TestPlugin/ArdaTestPluginFallback.hlsl")
        set(FallbackEmbed "${CMAKE_CURRENT_SOURCE_DIR}/TestPlugin/EmbedShader.cmake")
        set(FallbackDxil "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestPluginFallback.dxil")
        set(FallbackSpv "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestPluginFallback.spv")
        set(FallbackDxilInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestPluginFallbackDxil.inl")
        set(FallbackSpvInl "${CMAKE_CURRENT_BINARY_DIR}/ArdaTestPluginFallbackSpv.inl")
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
                "-DSYMBOL=gArdaTestPluginFallbackDxil" -P "${FallbackEmbed}"
            DEPENDS "${FallbackDxil}" "${FallbackEmbed}" VERBATIM)
        add_custom_command(
            OUTPUT "${FallbackSpvInl}"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${FallbackSpv}" "-DOUTPUT=${FallbackSpvInl}"
                "-DSYMBOL=gArdaTestPluginFallbackSpv" -P "${FallbackEmbed}"
            DEPENDS "${FallbackSpv}" "${FallbackEmbed}" VERBATIM)
        list(APPEND TestPluginGeneratedHeaders "${FallbackDxilInl}" "${FallbackSpvInl}")
    endif()
    add_library(ArdaTestNativePlugin SHARED
        TestPlugin/ArdaTestNativePlugin.cpp
        ${TestPluginGeneratedHeaders})
    target_compile_features(ArdaTestNativePlugin PRIVATE cxx_std_17)
    target_include_directories(ArdaTestNativePlugin PRIVATE
        "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackend/Public"
        "${CMAKE_CURRENT_BINARY_DIR}")
    if(TestPluginGeneratedHeaders)
        target_compile_definitions(ArdaTestNativePlugin PRIVATE ARDA_TEST_PLUGIN_HAS_SHADERS=1)
    endif()
    set_target_properties(ArdaTestNativePlugin PROPERTIES PREFIX "" FOLDER "Ardashir/Tests")
    add_dependencies(ArdaNativeComputeTests ArdaTestNativePlugin)
    target_compile_definitions(ArdaNativeComputeTests PRIVATE
        ARDA_TEST_NATIVE_PLUGIN_PATH="$<TARGET_FILE:ArdaTestNativePlugin>")
    if(TestPluginGeneratedHeaders)
        target_compile_definitions(ArdaNativeComputeTests PRIVATE ARDA_TEST_PLUGIN_HAS_SHADERS=1)
    endif()

    set(ArdaNvapiTestManifestEntry "")
    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        ardashir_deploy_d3d12_agility(ArdaNativeComputeTests)
        if(ARDASHIR_DXC_EXECUTABLE)
            set(ArdaNvapiShader "${CMAKE_CURRENT_BINARY_DIR}/ArdaNvapiLaneId.dxil")
            set(ArdaNvapiTestSource "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Shaders/ArdaNvapiLaneId.hlsl")
            set(ArdaNvapiHeaders "${PROJECT_SOURCE_DIR}/ThirdParty/NVAPI")
            ardashir_compile_native_kernel(
                SOURCE "${ArdaNvapiTestSource}" OUTPUT "${ArdaNvapiShader}" COMPILER "${ARDASHIR_DXC_EXECUTABLE}"
                ARGUMENTS -T cs_6_0 -E main -I "${ArdaNvapiHeaders}" -Fo @OUTPUT@ @SOURCE@
                DEPENDS "${ArdaNvapiHeaders}/nvHLSLExtns.h"
                    "${ArdaNvapiHeaders}/nvHLSLExtnsInternal.h" "${ArdaNvapiHeaders}/nvShaderExtnEnums.h"
            )
            string(CONCAT ArdaNvapiTestManifestEntry ",\n"
                "    {\"provider\":\"nvapi\",\"name\":\"lane-id\",\"signature\":\"lane-id-v1\","
                "\"format\":\"nvapi-dxil\",\"entryPoint\":\"main\",\"attributes\":[0,1,8],\"file\":\"${ArdaNvapiShader}\"}")
            target_compile_definitions(ArdaNativeComputeTests PRIVATE
                ARDA_NVAPI_TEST_SHADER="${ArdaNvapiShader}")
        endif()
    endif()
    ardashir_add_native_kernel_library(ArdaNativeTestKernels
        MANIFEST Tests/Shaders/ArdaNativeTestKernels.json.in DEPLOY_TO ArdaNativeComputeTests)
    target_compile_definitions(ArdaNativeComputeTests PRIVATE
        ARDA_NATIVE_TEST_KERNEL_DIR="$<TARGET_FILE_DIR:ArdaNativeComputeTests>")
endif()
