ardashir_add_module(ArdaTrace Private/ArdaTracePch.h)
target_compile_definitions(ArdaTrace PUBLIC
    ARDASHIR_ENABLE_TRACE=$<BOOL:${ARDASHIR_ENABLE_TRACE}>)
ardashir_add_header_checks(ArdaTrace Public Ardashir::ArdaTrace)
if(ARDASHIR_ENABLE_TRACE)
    ardashir_add_module_tests(ArdaTrace ArdaTraceTests)
endif()
