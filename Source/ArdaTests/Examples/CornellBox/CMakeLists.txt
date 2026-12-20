file(GLOB_RECURSE CORNELL_BOX_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
)
list(FILTER CORNELL_BOX_CORE_SOURCES EXCLUDE REGEX "/ArdaCornellBoxMain\\.cpp$")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/Private/ArdaCornellBoxConfig.cpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/Generated/ArdaCornellBoxConfig.cpp"
    @ONLY
)
list(APPEND CORNELL_BOX_CORE_SOURCES
    "${CMAKE_CURRENT_BINARY_DIR}/Generated/ArdaCornellBoxConfig.cpp")

add_library(CornellBoxCore OBJECT ${CORNELL_BOX_CORE_SOURCES})
target_include_directories(CornellBoxCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Private"
    "${CMAKE_CURRENT_SOURCE_DIR}/Public"
)
target_precompile_headers(CornellBoxCore PRIVATE Private/ArdaCornellBoxPch.h)
target_link_libraries(CornellBoxCore PUBLIC
    ArdaExampleSupport
    Ardashir::ArdaDependencyGraph
)
set_target_properties(CornellBoxCore PROPERTIES FOLDER "Ardashir/Tests/Examples/CornellBox")

add_executable(CornellBox ArdaCornellBoxMain.cpp)
target_link_libraries(CornellBox PRIVATE CornellBoxCore)
set_target_properties(CornellBox PROPERTIES FOLDER "Ardashir/Tests/Examples/CornellBox")

ardashir_test_validation(CornellBox OPTIONAL)

if(ARDASHIR_BUILD_TESTS)
    set(CORNELL_BOX_GPU_TESTS)
    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        add_test(
            NAME CornellBox.D3D12
            COMMAND CornellBox --backend d3d12 --frames 2 --hidden
                --width 320 --height 180 --samples-per-dispatch 1
                --max-samples 2 --max-bounces 3
        )
        add_test(
            NAME CornellBox.D3D12.NoCompaction
            COMMAND CornellBox --backend d3d12 --frames 8 --hidden --no-compaction
                --width 320 --height 180 --samples-per-dispatch 1
                --max-samples 8 --max-bounces 3
        )
        list(APPEND CORNELL_BOX_GPU_TESTS CornellBox.D3D12 CornellBox.D3D12.NoCompaction)
        ardashir_example_validation_test(CornellBox D3D12 --frames 2 --hidden
            --width 320 --height 180 --samples-per-dispatch 1 --max-samples 2 --max-bounces 3)
    endif()
    if(ARDASHIR_BACKEND_VULKAN)
        add_test(
            NAME CornellBox.Vulkan
            COMMAND CornellBox --backend vulkan --frames 2 --hidden
                --width 320 --height 180 --samples-per-dispatch 1
                --max-samples 2 --max-bounces 3
        )
        add_test(
            NAME CornellBox.Vulkan.NoCompaction
            COMMAND CornellBox --backend vulkan --frames 8 --hidden --no-compaction
                --width 320 --height 180 --samples-per-dispatch 1
                --max-samples 8 --max-bounces 3
        )
        list(APPEND CORNELL_BOX_GPU_TESTS CornellBox.Vulkan CornellBox.Vulkan.NoCompaction)
        ardashir_example_without_validation_tests(CornellBox.Vulkan CornellBox.Vulkan.NoCompaction)
        ardashir_example_validation_test(CornellBox Vulkan --frames 2 --hidden
            --width 320 --height 180 --samples-per-dispatch 1 --max-samples 2 --max-bounces 3)
    endif()
    if(CORNELL_BOX_GPU_TESTS)
        set_tests_properties(${CORNELL_BOX_GPU_TESTS} PROPERTIES
            LABELS "gpu;raytracing;pathtracing"
            SKIP_RETURN_CODE 77
            TIMEOUT 60)
    endif()
endif()

if(WIN32 AND ARDASHIR_BACKEND_D3D12)
    ardashir_deploy_d3d12_agility(CornellBox)
endif()
ardashir_deploy_graphics_extensions(CornellBox)
ardashir_deploy_compute_extensions(CornellBox)
