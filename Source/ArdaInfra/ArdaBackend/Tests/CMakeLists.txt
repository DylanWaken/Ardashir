if(ARDASHIR_BUILD_TESTS)
    file(GLOB_RECURSE ARDA_BACKEND_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    )
    list(FILTER ARDA_BACKEND_TEST_SOURCES EXCLUDE REGEX "ArdaRHITests\\.cpp$")
    add_executable(ArdaBackendTests ${ARDA_BACKEND_TEST_SOURCES})
    ardashir_test_validation(ArdaBackendTests)
    target_compile_definitions(ArdaBackendTests PRIVATE
        ARDA_ENABLE_CHECKS
        ARDA_BACKEND_TEST_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/TestShaderCache"
        ARDA_BACKEND_TEST_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        target_include_directories(ArdaBackendTests PRIVATE
            "${ARDASHIR_D3D12_AGILITY_INCLUDE_DIR}")
    endif()
    target_include_directories(ArdaBackendTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../Private")
    target_link_libraries(ArdaBackendTests PRIVATE Ardashir::ArdaBackend ArdaBackendCuda GTest::gtest)
    if(ARDASHIR_BACKEND_VULKAN)
        target_link_libraries(ArdaBackendTests PRIVATE Ardashir::VulkanHeaders)
    endif()
    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        target_link_libraries(ArdaBackendTests PRIVATE d3d12 dxgi dxguid)
        ardashir_deploy_d3d12_agility(ArdaBackendTests)
    endif()
    ardashir_deploy_graphics_extensions(ArdaBackendTests)
    set_target_properties(ArdaBackendTests PROPERTIES FOLDER "Ardashir/Tests")
    gtest_discover_tests(ArdaBackendTests NO_PRETTY_VALUES)

    add_executable(ArdaRHITests ArdaRHITests.cpp)
    ardashir_test_validation(ArdaRHITests)
    target_compile_definitions(ArdaRHITests PRIVATE ARDA_ENABLE_CHECKS)
    target_link_libraries(ArdaRHITests PRIVATE Ardashir::ArdaBackend GTest::gtest_main)
    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        ardashir_deploy_d3d12_agility(ArdaRHITests)
    endif()
    ardashir_deploy_graphics_extensions(ArdaRHITests)
    set_target_properties(ArdaRHITests PROPERTIES FOLDER "Ardashir/Tests")
    gtest_discover_tests(ArdaRHITests)
endif()
