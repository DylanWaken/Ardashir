include_guard(GLOBAL)

include(FetchContent)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

macro(ardashir_fetch_content_resolve Dependency Source)
    string(TIMESTAMP _ardashir_fetch_started "%Y-%m-%dT%H:%M:%SZ" UTC)
    message(STATUS
        "[network] FetchContent resolve started: ${Dependency} <- ${Source} "
        "(${_ardashir_fetch_started})")
    FetchContent_MakeAvailable("${Dependency}")
    string(TIMESTAMP _ardashir_fetch_finished "%Y-%m-%dT%H:%M:%SZ" UTC)
    message(STATUS
        "[network] FetchContent resolve finished: ${Dependency} "
        "(${_ardashir_fetch_finished})")
endmacro()

# Declare project-wide fetched dependencies before making any of them available.
# This keeps Ardashir in control if a dependency also uses FetchContent.
set(GLFW_BUILD_DOCS OFF CACHE BOOL "Disable GLFW documentation" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "Disable GLFW examples" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "Disable GLFW tests" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "Disable GLFW install rules" FORCE)
if(UNIX AND NOT APPLE)
    set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "Build GLFW without Wayland dependencies" FORCE)
    set(GLFW_BUILD_X11 ON CACHE BOOL "Build GLFW with X11 support" FORCE)
endif()

FetchContent_Declare(
    ardashir_glfw
    GIT_REPOSITORY "https://github.com/glfw/glfw.git"
    GIT_TAG "7b6aead9fb88b3623e3b3725ebb42670cbe4c579"
)

if(WIN32)
    set(_ardashir_dxc_url
        "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.9.2602.24/dxc_2026_05_27.zip")
    set(_ardashir_dxc_hash
        "SHA256=cf658aacf070d3045e31b8f1f8a696c2945f37c1095019481ef7c513368db3b4")
    set(_ardashir_dxc_relative_path "bin/x64/dxc.exe")
elseif(UNIX AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(_ardashir_dxc_url
        "https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.8.2505.1/linux_dxc_2025_07_14.x86_64.tar.gz")
    set(_ardashir_dxc_hash
        "SHA256=f2213da1fc99dc8778c8823078e16ba97c7f80f86a1d4520ab1adf4b462bc48c")
    set(_ardashir_dxc_relative_path "bin/dxc")
else()
    message(FATAL_ERROR "The automatic DXC toolchain supports Windows x64 and Linux x86_64.")
endif()

FetchContent_Declare(
    ardashir_dxc
    URL "${_ardashir_dxc_url}"
    URL_HASH "${_ardashir_dxc_hash}"
)

set(_ardashir_need_glfw OFF)
if(ARDASHIR_BUILD_RHI_TEST OR ARDASHIR_BUILD_ARDG_EXAMPLE OR ARDASHIR_BUILD_CORNELL_BOX)
    set(_ardashir_need_glfw ON)
endif()
if(_ardashir_need_glfw)
    ardashir_fetch_content_resolve(
        ardashir_glfw
        "https://github.com/glfw/glfw.git@7b6aead9fb88b3623e3b3725ebb42670cbe4c579")
endif()

set(_ardashir_need_dxc OFF)
if(ARDASHIR_BACKEND_VULKAN OR (WIN32 AND ARDASHIR_BACKEND_D3D12) OR ARDASHIR_BUILD_TESTS OR _ardashir_need_glfw OR ARDASHIR_BUILD_PIXEL_SORT)
    set(_ardashir_need_dxc ON)
endif()
if(_ardashir_need_dxc)
    ardashir_fetch_content_resolve(ardashir_dxc "${_ardashir_dxc_url}")
    set(ARDASHIR_DXC_EXECUTABLE
        "${ardashir_dxc_SOURCE_DIR}/${_ardashir_dxc_relative_path}"
        CACHE INTERNAL "Path to the pinned DirectX Shader Compiler")
    if(NOT EXISTS "${ARDASHIR_DXC_EXECUTABLE}")
        message(FATAL_ERROR
            "The downloaded DXC archive does not contain ${_ardashir_dxc_relative_path}.")
    endif()
endif()

# Eigen is the project-wide CPU linear algebra library. The submodule pins
# Eigen 5.0.1 (bc3b39870ecb690a623a3f49149a358b95c5781d); ArdaMath provides
# the shared graphics matrix types and conventions on top of Eigen3::Eigen.
set(_ardashir_eigen_dir "${PROJECT_SOURCE_DIR}/ThirdParty/Eigen")
if(NOT EXISTS "${_ardashir_eigen_dir}/Eigen/Core")
    message(FATAL_ERROR
        "Eigen is missing. Run: git submodule update --init --recursive")
endif()
set(EIGEN_BUILD_TESTING OFF CACHE BOOL "Disable Eigen tests" FORCE)
set(EIGEN_BUILD_DOC OFF CACHE BOOL "Disable Eigen documentation" FORCE)
set(EIGEN_BUILD_DEMOS OFF CACHE BOOL "Disable Eigen demos" FORCE)
set(EIGEN_BUILD_BLAS OFF CACHE BOOL "Disable Eigen BLAS library" FORCE)
set(EIGEN_BUILD_LAPACK OFF CACHE BOOL "Disable Eigen LAPACK library" FORCE)
set(EIGEN_BUILD_BTL OFF CACHE BOOL "Disable Eigen benchmarks" FORCE)
set(EIGEN_BUILD_SPBENCH OFF CACHE BOOL "Disable Eigen sparse benchmarks" FORCE)
set(EIGEN_BUILD_PKGCONFIG OFF CACHE BOOL "Disable Eigen pkg-config generation" FORCE)
set(EIGEN_BUILD_CMAKE_PACKAGE OFF CACHE BOOL "Disable Eigen package generation" FORCE)
# Eigen's unconditional cmake_dependent_option(BUILD_TESTING) hides an existing
# parent CTest option. Restore its original cache metadata and value afterwards.
get_property(_ardashir_has_build_testing CACHE BUILD_TESTING PROPERTY TYPE SET)
if(_ardashir_has_build_testing)
    get_property(_ardashir_build_testing_type CACHE BUILD_TESTING PROPERTY TYPE)
    get_property(_ardashir_build_testing_help CACHE BUILD_TESTING PROPERTY HELPSTRING)
    get_property(_ardashir_build_testing_value CACHE BUILD_TESTING PROPERTY VALUE)
endif()
add_subdirectory(
    "${_ardashir_eigen_dir}"
    "${PROJECT_BINARY_DIR}/ThirdParty/Eigen"
    EXCLUDE_FROM_ALL)
if(_ardashir_has_build_testing)
    set(BUILD_TESTING "${_ardashir_build_testing_value}" CACHE
        "${_ardashir_build_testing_type}" "${_ardashir_build_testing_help}" FORCE)
else()
    unset(BUILD_TESTING CACHE)
endif()
target_include_directories(eigen SYSTEM INTERFACE
    "$<BUILD_INTERFACE:${_ardashir_eigen_dir}>")
set_target_properties(eigen PROPERTIES FOLDER "ThirdParty/Eigen")

# EASTL is the project-wide container and algorithm library. Its allocator is
# configured through ArdaEASTLConfig.h so consumers do not need EA's extended
# global operator-new overloads.
set(EASTL_BUILD_BENCHMARK OFF CACHE BOOL "Disable EASTL benchmarks" FORCE)
set(EASTL_BUILD_TESTS OFF CACHE BOOL "Disable EASTL tests" FORCE)
set(EASTL_STD_ITERATOR_CATEGORY_ENABLED ON CACHE BOOL
    "Allow EASTL iterators to interoperate with standard-library facilities" FORCE)
# EASTL currently pins an EABase revision whose project declares CMake 3.1.
# CMake 4 requires a newer compatibility floor; 3.10 also avoids CMake's
# pending-removal deprecation warning.
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
add_subdirectory(
    "${PROJECT_SOURCE_DIR}/ThirdParty/EASTL"
    "${PROJECT_BINARY_DIR}/ThirdParty/EASTL"
    EXCLUDE_FROM_ALL)
add_library(Ardashir::EASTL ALIAS EASTL)
target_include_directories(EASTL PUBLIC "${PROJECT_SOURCE_DIR}/Cmake")
target_compile_definitions(EASTL PUBLIC
    EASTL_USER_CONFIG_HEADER="ArdaEASTLConfig.h")
target_compile_options(EASTL PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/wd4100>)
set_target_properties(EASTL EABase PROPERTIES FOLDER "ThirdParty/EASTL")

# Compile the native Vulkan module against a reproducible current header set.
# The module uses Vulkan-Hpp's runtime dispatcher, so no loader SDK or import
# library is required on the build machine.
if(ARDASHIR_BACKEND_VULKAN)
    set(ARDASHIR_VULKAN_INCLUDE_DIR "" CACHE PATH "Optional Vulkan SDK include directory supplied by SetupGraphicsSDK.py")
    set(ARDASHIR_VULKAN_REGISTRY_FILE "" CACHE FILEPATH "Optional vk.xml matching the custom Vulkan SDK headers")
    if(ARDASHIR_VULKAN_INCLUDE_DIR)
        if(NOT EXISTS "${ARDASHIR_VULKAN_INCLUDE_DIR}/vulkan/vulkan.hpp")
            message(FATAL_ERROR "ARDASHIR_VULKAN_INCLUDE_DIR must contain vulkan/vulkan.hpp")
        endif()
        add_library(ArdaVulkanHeaders INTERFACE)
        add_library(Vulkan::Headers ALIAS ArdaVulkanHeaders)
        target_include_directories(ArdaVulkanHeaders INTERFACE "${ARDASHIR_VULKAN_INCLUDE_DIR}")
        if(NOT ARDASHIR_VULKAN_REGISTRY_FILE)
            find_file(_ardashir_vulkan_registry NAMES vk.xml
                HINTS "${ARDASHIR_VULKAN_INCLUDE_DIR}/../registry"
                    "${ARDASHIR_VULKAN_INCLUDE_DIR}/../share/vulkan/registry"
                NO_DEFAULT_PATH NO_CACHE)
            set(ARDASHIR_VULKAN_REGISTRY_FILE "${_ardashir_vulkan_registry}")
        endif()
    else()
        FetchContent_Declare(
            ardashir_vulkan_headers
            GIT_REPOSITORY "https://github.com/KhronosGroup/Vulkan-Headers.git"
            GIT_TAG "v1.4.369"
            GIT_SHALLOW TRUE)
        ardashir_fetch_content_resolve(
            ardashir_vulkan_headers
            "https://github.com/KhronosGroup/Vulkan-Headers.git@v1.4.369")
        set(ARDASHIR_VULKAN_REGISTRY_FILE "${ardashir_vulkan_headers_SOURCE_DIR}/registry/vk.xml")
    endif()
    if(NOT EXISTS "${ARDASHIR_VULKAN_REGISTRY_FILE}")
        message(FATAL_ERROR "Set ARDASHIR_VULKAN_REGISTRY_FILE to the vk.xml matching ARDASHIR_VULKAN_INCLUDE_DIR.")
    endif()
    add_library(ArdashirVulkanHeaders INTERFACE)
    add_library(Ardashir::VulkanHeaders ALIAS ArdashirVulkanHeaders)
    if(TARGET Vulkan::Headers)
        target_link_libraries(ArdashirVulkanHeaders INTERFACE Vulkan::Headers)
    elseif(TARGET Vulkan-Headers)
        target_link_libraries(ArdashirVulkanHeaders INTERFACE Vulkan-Headers)
    else()
        message(FATAL_ERROR "The native Vulkan backend requires Vulkan-Headers.")
    endif()
endif()

# The retail Agility package supplies both the current Direct3D headers and the
# application-local D3D12 runtime selected by D3D12SDKVersion/D3D12SDKPath.
if(WIN32 AND ARDASHIR_BACKEND_D3D12)
    FetchContent_Declare(
        ardashir_d3d12_agility
        URL "https://www.nuget.org/api/v2/package/Microsoft.Direct3D.D3D12/1.620.2"
        URL_HASH "SHA256=70489669c2bbeaf318b62d72b0ac3e753d521387bfc848c9763791c4e920bfcc")
    ardashir_fetch_content_resolve(
        ardashir_d3d12_agility
        "https://www.nuget.org/api/v2/package/Microsoft.Direct3D.D3D12/1.620.2")
    set(ARDASHIR_D3D12_AGILITY_INCLUDE_DIR
        "${ardashir_d3d12_agility_SOURCE_DIR}/build/native/include"
        CACHE INTERNAL "Direct3D 12 Agility SDK include directory")
    set(ARDASHIR_D3D12_AGILITY_RUNTIME_DIR
        "${ardashir_d3d12_agility_SOURCE_DIR}/build/native/bin/x64"
        CACHE INTERNAL "Direct3D 12 Agility SDK x64 runtime directory")

    function(ardashir_deploy_d3d12_agility Target)
        if(NOT TARGET "${Target}")
            message(FATAL_ERROR "Cannot deploy Agility SDK for missing target: ${Target}")
        endif()
        target_sources("${Target}" PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaBackendImpls/D3D12/ArdaD3D12AgilityExport.cpp")
        add_custom_command(TARGET "${Target}" POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_FILE_DIR:${Target}>/D3D12"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${ARDASHIR_D3D12_AGILITY_RUNTIME_DIR}/D3D12Core.dll"
                "$<TARGET_FILE_DIR:${Target}>/D3D12/D3D12Core.dll"
            COMMAND "${CMAKE_COMMAND}"
                "-DSOURCE=${ARDASHIR_D3D12_AGILITY_RUNTIME_DIR}/d3d12SDKLayers.dll"
                "-DDESTINATION=$<TARGET_FILE_DIR:${Target}>/D3D12/d3d12SDKLayers.dll"
                -P "${PROJECT_SOURCE_DIR}/Cmake/DeployDebugLayer.cmake"
            COMMENT "Deploying Direct3D 12 Agility SDK 1.620.2 for ${Target}"
            VERBATIM)
    endfunction()
endif()

if(ARDASHIR_BUILD_TESTS)
    set(INSTALL_GTEST OFF CACHE BOOL "Disable GoogleTest install rules" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "Use the shared MSVC runtime" FORCE)
    add_subdirectory(
        "${PROJECT_SOURCE_DIR}/ThirdParty/GoogleTest"
        "${PROJECT_BINARY_DIR}/ThirdParty/GoogleTest"
        EXCLUDE_FROM_ALL)
endif()
