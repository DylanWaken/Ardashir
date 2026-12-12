ardashir_add_module(ArdaMath Private/ArdaMathPch.h)
target_link_libraries(ArdaMath PUBLIC Eigen3::Eigen)
ardashir_add_module_tests(ArdaMath ArdaMathTests)

ardashir_add_header_checks(ArdaMath Public Ardashir::ArdaMath)
