# CPU graphics math is shared by the RHI and application camera code.
add_subdirectory(ArdaMath)

# Graphics RHI backend and graphics API modules.
add_subdirectory(ArdaBackend)
add_subdirectory(ArdaBackendImpls)
ardashir_finalize_backend_modules()

# Dynamic native compute framework (Runtime Extensions + Kernel/Operator Extensions).
add_subdirectory(ArdaNativeCompute)

add_subdirectory(ArdaGraph)
add_subdirectory(ArdaDependencyGraph)
