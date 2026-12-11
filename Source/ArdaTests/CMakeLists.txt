add_library(ArdaExampleNodes INTERFACE)
target_include_directories(ArdaExampleNodes INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/Public")

if(ARDASHIR_BUILD_RHI_TEST OR ARDASHIR_BUILD_ARDG_EXAMPLE OR ARDASHIR_BUILD_CORNELL_BOX)
    add_library(ArdaExampleSupport STATIC
        Public/ArdaExampleApp.h
        Public/ArdaExampleGlfwWindow.h
        Private/ArdaExampleGlfwWindow.cpp
    )
    target_compile_features(ArdaExampleSupport PUBLIC cxx_std_17)
    target_compile_definitions(ArdaExampleSupport PUBLIC GLFW_INCLUDE_NONE)
    if(WIN32)
        target_compile_definitions(ArdaExampleSupport PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(ARDASHIR_BACKEND_VULKAN)
        target_compile_definitions(ArdaExampleSupport PUBLIC ARDA_TEST_WITH_VULKAN)
        target_link_libraries(ArdaExampleSupport PUBLIC Ardashir::VulkanHeaders)
    endif()
    target_link_libraries(ArdaExampleSupport PUBLIC
        ArdaExampleNodes
        Ardashir::ArdaBackend
        Ardashir::ArdaMath
        glfw
    )
    set_target_properties(ArdaExampleSupport PROPERTIES FOLDER "Ardashir/Tests")
endif()

if(ARDASHIR_BUILD_RHI_TEST)
    add_subdirectory(RHITest)
endif()

if(ARDASHIR_BUILD_ARDG_EXAMPLE OR ARDASHIR_BUILD_CORNELL_BOX OR
        ARDASHIR_BUILD_PIXEL_SORT OR _ardashir_cig_operand_example)
    add_subdirectory(Examples)
endif()
