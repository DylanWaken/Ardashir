ardashir_add_module(ArdaMath Private/ArdaMathPch.h)
target_link_libraries(ArdaMath PUBLIC Eigen3::Eigen)
# Keep direct Eigen matrix declarations consistent with the project's named aliases.
target_compile_definitions(ArdaMath PUBLIC EIGEN_DEFAULT_TO_ROW_MAJOR)
ardashir_add_module_tests(ArdaMath ArdaMathTests)

ardashir_add_header_checks(ArdaMath Public Ardashir::ArdaMath)
