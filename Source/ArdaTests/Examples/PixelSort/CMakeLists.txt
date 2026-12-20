# PixelSort example.
# Native compute kernels are built externally via Plugin/CMakeLists.txt into ArdaPixelSortPlugin.dll
# and dynamically loaded at runtime via FArdaNativeCompute::LoadKernel. Built-in Runtime Extensions
# (CUDA/CiG) are deployed under ComputeExtensions/Runtimes/. Without a loaded kernel extension,
# PixelSort runs its portable HLSL compute shader fallback.
if(NOT WIN32)
    message(FATAL_ERROR "PixelSort requires Windows.")
endif()

add_executable(PixelSort PixelSortMain.cpp PixelSortWindow.cpp PixelSortRenderer.cpp
    Private/Nodes/ArdaPixelSortOperand.cpp
    Private/Nodes/ArdaPixelSortSortNode.cpp
    Private/Nodes/ArdaPixelSortAuxiliaryNodes.cpp
)
target_include_directories(PixelSort PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Public")
target_compile_features(PixelSort PRIVATE cxx_std_17)
target_compile_definitions(PixelSort PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(PixelSort PRIVATE
    ArdaExampleNodes
    Ardashir::ArdaBackend
    Ardashir::ArdaNativeCompute
    Ardashir::ArdaDependencyGraph
    user32 ole32 windowscodecs)
set_target_properties(PixelSort PROPERTIES FOLDER "Ardashir/Tests/Examples/PixelSort")

get_filename_component(PixelSortDxcDirectory "${ARDASHIR_DXC_EXECUTABLE}" DIRECTORY)
add_custom_target(PixelSortShaders
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:PixelSort>/Nodes/Shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/Private/Nodes/Shaders/ArdaPixelSort.hlsl"
        "$<TARGET_FILE_DIR:PixelSort>/Nodes/Shaders/ArdaPixelSort.hlsl"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:PixelSort>/ShaderCompiler"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${ARDASHIR_DXC_EXECUTABLE}" "${PixelSortDxcDirectory}/dxcompiler.dll" "${PixelSortDxcDirectory}/dxil.dll"
        "$<TARGET_FILE_DIR:PixelSort>/ShaderCompiler"
    VERBATIM)
add_dependencies(PixelSort PixelSortShaders)
set_target_properties(PixelSortShaders PROPERTIES FOLDER "Ardashir/Tests/Examples/PixelSort")
if(ARDASHIR_BACKEND_D3D12)
    ardashir_deploy_d3d12_agility(PixelSort)
endif()
ardashir_deploy_graphics_extensions(PixelSort)
ardashir_deploy_compute_extensions(PixelSort)
ardashir_test_validation(PixelSort OPTIONAL)

if(ARDASHIR_BUILD_TESTS)
    foreach(Backend IN ITEMS d3d12 vulkan)
        string(TOUPPER "${Backend}" BackendOption)
        if(ARDASHIR_BACKEND_${BackendOption})
            add_test(NAME PixelSort.${Backend}.Shader
                COMMAND PixelSort --backend ${Backend} --hidden --verify --resize-test --frames 6)
            set_tests_properties(PixelSort.${Backend}.Shader PROPERTIES
                LABELS "gpu;example" SKIP_RETURN_CODE 77 TIMEOUT 90 RUN_SERIAL TRUE)
            if(Backend STREQUAL "vulkan")
                ardashir_example_without_validation_tests(PixelSort.vulkan.Shader)
            endif()
            ardashir_example_validation_test(PixelSort ${Backend} --hidden --verify --resize-test --frames 6)
        endif()
    endforeach()
endif()
