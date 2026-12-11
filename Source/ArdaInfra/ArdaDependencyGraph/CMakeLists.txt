include(ArdaDependencyGraphLayout)
ardashir_validate_dependency_graph_layout("${CMAKE_CURRENT_SOURCE_DIR}")
ardashir_add_module(ArdaDependencyGraph Private/Inductor/Compiler/ArdaInductorPch.h)
target_link_libraries(ArdaDependencyGraph
    PUBLIC Ardashir::ArdaBackend Ardashir::ArdaGraph Ardashir::ArdaNativeCompute
    PRIVATE Ardashir::ArdaTrace)
# Declared node registries instantiate parameter codecs in consuming translation units.
target_compile_options(ArdaDependencyGraph PUBLIC "$<$<CXX_COMPILER_ID:MSVC>:/bigobj>")

# Verify both sides of the module boundary independently, without a PCH.
foreach(Visibility Public Private)
    ardashir_add_header_checks(ArdaDependencyGraph ${Visibility}
        Ardashir::ArdaBackend Ardashir::ArdaGraph Ardashir::ArdaNativeCompute)
endforeach()

if(ARDASHIR_BUILD_TESTS)
    file(GLOB_RECURSE ARDA_DEPENDENCY_GRAPH_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/Tests/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/Tests/*.cpp"
    )
    add_executable(ArdaGraphTests ${ARDA_DEPENDENCY_GRAPH_TEST_SOURCES})
    # Documentation recipes are compiled and exercised by the native graph suite.
    target_sources(ArdaGraphTests PRIVATE
        "${PROJECT_SOURCE_DIR}/Docs/ArdaRDG/Examples/AssembleNodes.cpp"
        "${PROJECT_SOURCE_DIR}/Docs/ArdaRDG/Examples/Nodes/ComputeWriteNode.cpp"
        "${PROJECT_SOURCE_DIR}/Docs/ArdaRDG/Examples/Nodes/MeshTriangleNode.cpp"
        "${PROJECT_SOURCE_DIR}/Docs/ArdaRDG/Examples/Nodes/RasterTriangleNode.cpp"
        "${PROJECT_SOURCE_DIR}/Docs/ArdaRDG/Examples/Nodes/WorkWriteNode.cpp")
    target_compile_definitions(ArdaGraphTests PRIVATE
        ARDA_RDG_RECIPE_SHADER_DIR="${PROJECT_SOURCE_DIR}/Docs/ArdaRDG/Examples/Nodes/Shaders")
    ardashir_test_validation(ArdaGraphTests)
    target_include_directories(ArdaGraphTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Private")
    target_compile_definitions(ArdaGraphTests PRIVATE
        ARDA_ENABLE_CHECKS
        ARDA_BACKEND_TEST_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/TestShaderCache"
        ARDA_BACKEND_TEST_SHADER_SOURCE_DIR="${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackend/Tests"
        ARDA_RDG_TEST_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Tests")
    target_link_libraries(ArdaGraphTests PRIVATE
        Ardashir::ArdaDependencyGraph
        Ardashir::ArdaBackend
        GTest::gtest_main
    )
    if(WIN32 AND ARDASHIR_BACKEND_D3D12)
        ardashir_deploy_d3d12_agility(ArdaGraphTests)
    endif()
    set_target_properties(ArdaGraphTests PROPERTIES FOLDER "Ardashir/Tests")
    gtest_discover_tests(ArdaGraphTests)
endif()
