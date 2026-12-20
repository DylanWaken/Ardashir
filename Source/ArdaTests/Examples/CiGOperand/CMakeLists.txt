# External Kernel Extension DLL compiled with plain C++ (no nvcc/CUDA compiler discovery in Ardashir).
add_library(ArdaCiGFillPlugin SHARED EXCLUDE_FROM_ALL ArdaCiGFillPlugin.cpp)
target_compile_features(ArdaCiGFillPlugin PRIVATE cxx_std_17)
target_include_directories(ArdaCiGFillPlugin PRIVATE
    "${PROJECT_SOURCE_DIR}/Source/ArdaInfra/ArdaNativeCompute/Public")
set_target_properties(ArdaCiGFillPlugin PROPERTIES PREFIX "" FOLDER "Ardashir/Tests/Examples")

add_executable(ArdaCiGOperandExample EXCLUDE_FROM_ALL main.cpp)
target_link_libraries(ArdaCiGOperandExample PRIVATE
    Ardashir::ArdaBackend
    Ardashir::ArdaNativeCompute
    Ardashir::ArdaDependencyGraph)
add_dependencies(ArdaCiGOperandExample ArdaCiGFillPlugin)
ardashir_deploy_graphics_extensions(ArdaCiGOperandExample)
ardashir_deploy_compute_extensions(ArdaCiGOperandExample)
target_compile_definitions(ArdaCiGOperandExample PRIVATE
    ARDA_CIG_KERNEL_EXTENSION_PATH="$<TARGET_FILE:ArdaCiGFillPlugin>")
set_target_properties(ArdaCiGOperandExample PROPERTIES FOLDER "Ardashir/Tests/Examples")

if(WIN32 AND ARDASHIR_BACKEND_D3D12)
    ardashir_deploy_d3d12_agility(ArdaCiGOperandExample)
endif()
