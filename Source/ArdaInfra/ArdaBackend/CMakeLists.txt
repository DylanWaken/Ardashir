include(ArdaBackendLayout)
ardashir_validate_backend_layout("${CMAKE_CURRENT_SOURCE_DIR}")
ardashir_add_module(ArdaBackend Private/RHI/Config/ArdaBackendCorePch.h)
target_link_libraries(ArdaBackend PUBLIC Ardashir::ArdaMath)
find_package(Threads REQUIRED)
target_link_libraries(ArdaBackend PUBLIC Threads::Threads)

target_compile_definitions(ArdaBackend PRIVATE
    $<$<BOOL:${WIN32}>:NOMINMAX>
    $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN>
)
if(ARDASHIR_DXC_EXECUTABLE)
    string(REPLACE "\\" "\\\\" ARDA_DEFAULT_DXC_ESCAPED
        "${ARDASHIR_DXC_EXECUTABLE}")
    string(REPLACE "\"" "\\\"" ARDA_DEFAULT_DXC_ESCAPED
        "${ARDA_DEFAULT_DXC_ESCAPED}")
    target_compile_definitions(ArdaBackend PRIVATE
        "ARDA_DEFAULT_DXC_EXECUTABLE=\"${ARDA_DEFAULT_DXC_ESCAPED}\"")
endif()
target_link_libraries(ArdaBackend PRIVATE ${CMAKE_DL_LIBS})

foreach(Visibility Public Private)
    ardashir_add_header_checks(ArdaBackend ${Visibility}
        Ardashir::ArdaMath Ardashir::EASTL)
endforeach()
