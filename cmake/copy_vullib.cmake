# Preserve the runtime's include hierarchy for both generators.
file(GLOB_RECURSE runtime_files CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    vullib/*.h vullib/*.hpp vullib/*.cpp vullib/*.sv)
vul_stage_assets(copy_vullib ${runtime_files})
