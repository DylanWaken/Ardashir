set(ARDA_BACKEND_PUBLIC_DIR
    "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackend/Public")

add_subdirectory(Cuda)

set(ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS "")

if(ARDASHIR_BACKEND_VULKAN OR (WIN32 AND ARDASHIR_BACKEND_D3D12))
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
endif()

function(ardashir_generate_feature_queries Target Script Metadata Output)
    set(GeneratedDir "${CMAKE_CURRENT_BINARY_DIR}/generated/${Target}")
    set(GeneratedFile "${GeneratedDir}/${Output}")
    add_custom_command(OUTPUT "${GeneratedFile}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${GeneratedDir}"
        COMMAND "${Python3_EXECUTABLE}" "${Script}" "${Metadata}" "${GeneratedFile}"
        DEPENDS "${Script}" "${Metadata}" ${ARGN}
        VERBATIM)
    target_sources(${Target} PRIVATE "${GeneratedFile}")
    target_include_directories(${Target} PRIVATE "${GeneratedDir}")
endfunction()

# ================================
# Built-in Dynamic Graphics Runtime Extensions
# Loaded dynamically at runtime from <exe_dir>/GraphicsExtensions/Runtimes/
# or ARDA_GRAPHICS_RUNTIME_EXTENSION_DIR.
# ================================

if(ARDASHIR_BACKEND_VULKAN)
    add_library(ArdaVulkanRuntimeExtension SHARED
        Vulkan/ArdaVulkanConversions.cpp
        Vulkan/ArdaVulkanResources.cpp
        Vulkan/ArdaVulkanDescriptors.cpp
        Vulkan/ArdaVulkanPipelines.cpp
        Vulkan/ArdaVulkanRayTracing.cpp
        Vulkan/ArdaVulkanCommandList.cpp
        Vulkan/ArdaVulkanRuntime.cpp)
    add_library(Ardashir::ArdaVulkanRuntimeExtension ALIAS ArdaVulkanRuntimeExtension)
    ardashir_generate_feature_queries(ArdaVulkanRuntimeExtension
        "${CMAKE_CURRENT_SOURCE_DIR}/Vulkan/GenerateArdaVulkanFeatures.py"
        "${ARDASHIR_VULKAN_REGISTRY_FILE}"
        ArdaVulkanFeatureQueries.inl
        "${CMAKE_CURRENT_SOURCE_DIR}/Vulkan/VulkanFeatureVocabulary.py")
    target_compile_features(ArdaVulkanRuntimeExtension PRIVATE cxx_std_17)
    target_include_directories(ArdaVulkanRuntimeExtension PRIVATE
        "${ARDA_BACKEND_PUBLIC_DIR}")
    target_link_libraries(ArdaVulkanRuntimeExtension
        PRIVATE Ardashir::ArdaBackend Ardashir::ArdaBackendCuda Ardashir::VulkanHeaders ${CMAKE_DL_LIBS})
    set_target_properties(ArdaVulkanRuntimeExtension PROPERTIES
        PREFIX ""
        FOLDER "Ardashir/GraphicsExtensions")
    list(APPEND ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS ArdaVulkanRuntimeExtension)
endif()

if(WIN32 AND ARDASHIR_BACKEND_D3D12)
    add_library(ArdaD3D12RuntimeExtension SHARED
        D3D12/ArdaD3D12Conversions.cpp
        D3D12/ArdaD3D12Resources.cpp
        D3D12/ArdaD3D12Descriptors.cpp
        D3D12/ArdaD3D12Pipelines.cpp
        D3D12/ArdaD3D12RayTracing.cpp
        D3D12/ArdaD3D12CommandList.cpp
        D3D12/ArdaD3D12Runtime.cpp)
    add_library(Ardashir::ArdaD3D12RuntimeExtension ALIAS ArdaD3D12RuntimeExtension)
    ardashir_generate_feature_queries(ArdaD3D12RuntimeExtension
        "${CMAKE_CURRENT_SOURCE_DIR}/D3D12/GenerateArdaD3D12Features.py"
        "${ARDASHIR_D3D12_AGILITY_INCLUDE_DIR}/d3d12.h"
        ArdaD3D12Features.generated.inl
        "${ARDASHIR_D3D12_AGILITY_INCLUDE_DIR}/dxgiformat.h"
        "${ARDASHIR_D3D12_AGILITY_INCLUDE_DIR}/d3d12video.h")
    target_compile_features(ArdaD3D12RuntimeExtension PRIVATE cxx_std_17)
    target_compile_definitions(ArdaD3D12RuntimeExtension PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(ArdaD3D12RuntimeExtension PRIVATE
        "${ARDASHIR_D3D12_AGILITY_INCLUDE_DIR}"
        "${ARDA_BACKEND_PUBLIC_DIR}")
    target_link_libraries(ArdaD3D12RuntimeExtension
        PRIVATE Ardashir::ArdaBackend Ardashir::ArdaBackendCuda d3d12 dxgi dxguid)
    set_target_properties(ArdaD3D12RuntimeExtension PROPERTIES
        PREFIX ""
        FOLDER "Ardashir/GraphicsExtensions")
    list(APPEND ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS ArdaD3D12RuntimeExtension)
endif()

set(ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS "${ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS}" CACHE INTERNAL "")

# ================================
# Deployment helper for executables and test suites
# Copies dynamic Graphics Runtime Extensions next to Target under:
#   <exe_dir>/GraphicsExtensions/Runtimes/
# ================================
function(ardashir_deploy_graphics_extensions Target)
    if(NOT TARGET "${Target}")
        return()
    endif()
    if(ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS)
        add_dependencies("${Target}" ${ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS})
    endif()
    add_custom_command(TARGET "${Target}" POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "$<TARGET_FILE_DIR:${Target}>/GraphicsExtensions/Runtimes")
    foreach(ExtTarget IN LISTS ARDA_BUILTIN_GRAPHICS_EXTENSION_TARGETS)
        add_custom_command(TARGET "${Target}" POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:${ExtTarget}>"
                "$<TARGET_FILE_DIR:${Target}>/GraphicsExtensions/Runtimes/$<TARGET_FILE_NAME:${ExtTarget}>")
    endforeach()
endfunction()
