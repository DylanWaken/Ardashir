add_library(ArdaBackendCuda STATIC
    ArdaCudaInterop.cpp
    ArdaCudaCommandRecording.cpp
    ArdaCudaModule.cpp
    ArdaRHICuda.cpp
    ArdaCudaHostInterop.cpp)
add_library(Ardashir::ArdaBackendCuda ALIAS ArdaBackendCuda)
target_compile_features(ArdaBackendCuda PUBLIC cxx_std_17)
target_include_directories(ArdaBackendCuda PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
target_link_libraries(ArdaBackendCuda PUBLIC Ardashir::ArdaBackend PRIVATE ${CMAKE_DL_LIBS})
target_compile_definitions(ArdaBackendCuda PRIVATE
    $<$<BOOL:${WIN32}>:NOMINMAX>
    $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN>)
set_target_properties(ArdaBackendCuda PROPERTIES FOLDER "Ardashir/Backends")
ardashir_add_header_checks(ArdaBackendCuda Public Ardashir::ArdaBackend)

if(ARDASHIR_ENABLE_CUDA)
    if(NOT EXISTS "${ARDASHIR_CUDA_INCLUDE_DIR}/cuda.h")
        message(FATAL_ERROR "Set ARDASHIR_CUDA_INCLUDE_DIR to the CUDA 12.0+ SDK include directory (CiG capture requires 13.3+).")
    endif()
    target_include_directories(ArdaBackendCuda PRIVATE "${ARDASHIR_CUDA_INCLUDE_DIR}")
    target_compile_definitions(ArdaBackendCuda PUBLIC ARDA_ENABLE_CUDA=1)
endif()
