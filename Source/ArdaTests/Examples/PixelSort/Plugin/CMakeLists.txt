cmake_minimum_required(VERSION 3.24)
project(ArdaPixelSortPlugin LANGUAGES CXX CUDA)

set(ARDASHIR_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." CACHE PATH "Path to the Ardashir repository root")
set(ARDA_PIXEL_SORT_CUDA_ARCHITECTURES "86;89;120" CACHE STRING "Semicolon-separated CUDA SM architectures to package inside the plugin")

set(PluginArchList ${ARDA_PIXEL_SORT_CUDA_ARCHITECTURES})
list(TRANSFORM PluginArchList REPLACE "-real$" "")
list(REMOVE_DUPLICATES PluginArchList)
list(SORT PluginArchList COMPARE NATURAL ORDER DESCENDING)

set(CubinOutputs "")
set(BinaryDeclLines "")
set(BinaryEntryLines "")
set(NvccHostArgs "")
if(CMAKE_CUDA_HOST_COMPILER)
    list(APPEND NvccHostArgs -ccbin "${CMAKE_CUDA_HOST_COMPILER}")
endif()

foreach(Arch IN LISTS PluginArchList)
    if(NOT Arch MATCHES "^([1-9][0-9]*)([af]?)$")
        message(FATAL_ERROR "Invalid CUDA architecture '${Arch}'. Use numeric targets such as 86, 89, or 120.")
    endif()
    set(ArchNum "${CMAKE_MATCH_1}")
    set(ArchSuffix "${CMAKE_MATCH_2}")
    set(ExactFlag 0)
    if(ArchSuffix)
        set(ExactFlag 1)
    endif()
    set(Cubin "${CMAKE_CURRENT_BINARY_DIR}/ArdaPixelSort-sm${Arch}.cubin")
    set(Header "${CMAKE_CURRENT_BINARY_DIR}/ArdaPixelSort-sm${Arch}.inl")
    add_custom_command(
        OUTPUT "${Cubin}"
        COMMAND "${CMAKE_CUDA_COMPILER}" --cubin -arch=sm_${Arch} -std=c++17 ${NvccHostArgs}
            -I "${CMAKE_CURRENT_SOURCE_DIR}/../Public"
            -o "${Cubin}" "${CMAKE_CURRENT_SOURCE_DIR}/ArdaPixelSortKernels.cu"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ArdaPixelSortKernels.cu"
            "${CMAKE_CURRENT_SOURCE_DIR}/../Public/Nodes/ArdaPixelSortKernelParameters.h"
        VERBATIM)
    add_custom_command(
        OUTPUT "${Header}"
        COMMAND "${CMAKE_COMMAND}"
            "-DINPUT=${Cubin}" "-DOUTPUT=${Header}" "-DSYMBOL=gArdaPixelSortSm${Arch}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/EmbedBinaries.cmake"
        DEPENDS "${Cubin}" "${CMAKE_CURRENT_SOURCE_DIR}/EmbedBinaries.cmake"
        VERBATIM)
    list(APPEND CubinOutputs "${Header}")
    string(APPEND BinaryDeclLines "#include \"ArdaPixelSort-sm${Arch}.inl\"\n")
    string(APPEND BinaryEntryLines
        "    {\"Rows.sm${Arch}\", \"*\", \"cubin\", ${ArchNum}u, ${ExactFlag}u, \"ArdaPixelSortRows\", gArdaPixelSortSm${Arch}, sizeof(gArdaPixelSortSm${Arch}), nullptr, 0u, 0u},\n"
        "    {\"Columns.sm${Arch}\", \"*\", \"cubin\", ${ArchNum}u, ${ExactFlag}u, \"ArdaPixelSortColumns\", gArdaPixelSortSm${Arch}, sizeof(gArdaPixelSortSm${Arch}), nullptr, 0u, 0u},\n")
endforeach()

set(GeneratedTable "${CMAKE_CURRENT_BINARY_DIR}/ArdaPixelSortPluginBinaries.inl")
file(GENERATE OUTPUT "${GeneratedTable}" CONTENT "${BinaryDeclLines}\nstatic const arda::FArdaComputeKernelBinaryDescV1 gArdaPixelSortBinaries[] = {\n${BinaryEntryLines}};\n")

add_library(ArdaPixelSortPlugin SHARED
    ArdaPixelSortPlugin.cpp
    ${CubinOutputs})
target_compile_features(ArdaPixelSortPlugin PRIVATE cxx_std_17)
target_include_directories(ArdaPixelSortPlugin PRIVATE
    "${ARDASHIR_ROOT}/Source/ArdaInfra/ArdaNativeCompute/Public"
    "${ARDASHIR_ROOT}/Source/ArdaInfra/ArdaBackend/Public"
    "${CMAKE_CURRENT_SOURCE_DIR}/../Public"
    "${CMAKE_CURRENT_BINARY_DIR}")
set_target_properties(ArdaPixelSortPlugin PROPERTIES PREFIX "")
