# The format layer also builds without a digest provider. None of its
# validators depends on elaboration, component packages or code generators.
set(_static_dir "${CMAKE_CURRENT_LIST_DIR}")
add_library(vulstatic_format STATIC
    "${_static_dir}/codec.cpp"
    "${_static_dir}/validation_definitions.cpp"
    "${_static_dir}/validation_types.cpp"
    "${_static_dir}/validation_logic.cpp"
    "${_static_dir}/validation_objects.cpp"
    "${_static_dir}/validation_trace.cpp"
    "${_static_dir}/files.cpp"
    "${_static_dir}/topology.cpp")
if(VUL_BUILD_PROFILE MATCHES "^(FRONTEND|CORE)$")
    set_property(TARGET vulstatic_format PROPERTY EXCLUDE_FROM_ALL TRUE)
endif()
target_link_libraries(vulstatic_format PUBLIC vulir_document)
target_include_directories(vulstatic_format PUBLIC "${PROJECT_SOURCE_DIR}/third_party")
if(VUL_BUILD_PROFILE MATCHES "^(STATICIZER|READER|STATIC_SIM|STATIC_RTL|FULL)$")
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    add_library(vulstatic_reader STATIC "${_static_dir}/storage.cpp")
    target_link_libraries(vulstatic_reader PUBLIC vulstatic_format PRIVATE OpenSSL::Crypto)
    if(NOT VUL_BUILD_PROFILE STREQUAL "STATICIZER" AND CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR
            AND EXISTS "${PROJECT_SOURCE_DIR}/regression/vulir_static/reader.cpp")
        add_executable(vulstatic_read regression/vulir_static/reader.cpp)
        target_link_libraries(vulstatic_read PRIVATE vulstatic_reader)
    endif()
endif()
unset(_static_dir)
