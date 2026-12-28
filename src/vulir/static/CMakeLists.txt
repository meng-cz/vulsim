# The reader and the two offline generators have no dependency on Project,
# elaboration, package selection or the producer's capture adapters.
add_library(vulstatic_assembly STATIC
    emit.cpp assemble_definitions.cpp assemble_types.cpp assemble_logic.cpp
    assemble_objects.cpp assemble_tree.cpp assemble_inputs.cpp assemble_trace.cpp
    ../delivery.cpp)
target_link_libraries(vulstatic_assembly PUBLIC vulstatic_reader vul_emission_model)

set(src "${PROJECT_SOURCE_DIR}/src")
if(NOT VUL_BUILD_PROFILE STREQUAL "STATIC_RTL")
    file(GLOB SIM_SOURCES CONFIGURE_DEPENDS "${src}/simgen/*.cpp")
    list(REMOVE_ITEM SIM_SOURCES "${src}/simgen/project.cpp")
    add_library(vulstatic_sim STATIC emit_sim.cpp ${SIM_SOURCES})
    target_link_libraries(vulstatic_sim PUBLIC vulstatic_assembly vulgen_headers)
    target_include_directories(vulstatic_sim PRIVATE "${PROJECT_SOURCE_DIR}/tools")
endif()

if(NOT VUL_BUILD_PROFILE STREQUAL "STATIC_SIM")
    file(GLOB RTL_SOURCES CONFIGURE_DEPENDS "${src}/rtlgen/*.cpp" "${src}/apiinline/*.cpp")
    list(REMOVE_ITEM RTL_SOURCES "${src}/rtlgen/project.cpp" "${src}/apiinline/utils.cpp")
    add_library(vulstatic_rtl STATIC emit_rtl.cpp ${RTL_SOURCES}
        "${src}/rtlgen_rtlzz.cpp" "${src}/pipeline_config.cpp" "${src}/rtlzz_bridge.cpp")
    target_link_libraries(vulstatic_rtl PUBLIC vulstatic_assembly vulgen_headers predicate-expand-objects)
    target_include_directories(vulstatic_rtl PRIVATE "${PROJECT_SOURCE_DIR}/tools")
endif()
if(NOT VUL_BUILD_PROFILE STREQUAL "FULL")
    return()
endif()

add_library(vulstatic STATIC dispatch.cpp)
target_link_libraries(vulstatic PUBLIC vulstatic_sim vulstatic_rtl)

# In-memory capture is shared by the traditional API, the CLI and publication.
add_library(vulstatic_prepare STATIC
    capture_records.cpp inputs.cpp trace.cpp observation.cpp "${src}/trace.cpp" ../generation.cpp)
target_link_libraries(vulstatic_prepare PUBLIC vulcore vulstatic_assembly vulgen_headers)

foreach(backend sim rtl)
    add_library(vul${backend}_backend STATIC "${src}/${backend}gen/project.cpp")
    string(TOUPPER "${backend}" upper)
    target_compile_definitions(vul${backend}_backend INTERFACE VULIR_LINK_${upper})
    target_link_libraries(vul${backend}_backend PUBLIC vulstatic_prepare vulstatic_${backend})
endforeach()

add_library(vulstatic_capture STATIC capture.cpp)
target_link_libraries(vulstatic_capture PUBLIC vulsim_backend vulrtl_backend vulstatic)
