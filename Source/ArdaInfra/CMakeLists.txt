# CPU graphics math is shared by the RHI and application camera code.
add_subdirectory(ArdaMath)

# Graphics RHI backend and dynamically loaded Graphics Runtime Extensions.
add_subdirectory(ArdaBackend)
add_subdirectory(ArdaBackendImpls)
if(ARDASHIR_BUILD_TESTS)
    add_subdirectory(ArdaBackend/Tests)
endif()

# Dynamic native compute framework (Runtime Extensions + Kernel/Operator Extensions).
add_subdirectory(ArdaNativeCompute)

add_subdirectory(ArdaGraph)
add_subdirectory(ArdaDependencyGraph)
