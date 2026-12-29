cmake_minimum_required(VERSION 3.20)

project(VulConsole)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Optimize the default single-config host tools without disabling assertions.
# Explicit configurations and compiler optimization flags take precedence.
if (NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE
        AND NOT CMAKE_CXX_FLAGS MATCHES "(^|[ \t])-O")
    add_compile_options("$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-O2>")
endif()

set(VUL_BUILD_PROFILE "FULL" CACHE STRING "VUL build profile (FRONTEND, MODEL, CORE, STATICIZER, READER, STATIC_SIM, STATIC_RTL or FULL)")
set_property(CACHE VUL_BUILD_PROFILE PROPERTY STRINGS FRONTEND MODEL CORE STATICIZER READER STATIC_SIM STATIC_RTL FULL)
if(NOT VUL_BUILD_PROFILE MATCHES "^(FRONTEND|MODEL|CORE|STATICIZER|READER|STATIC_SIM|STATIC_RTL|FULL)$")
    message(FATAL_ERROR "Unknown VUL_BUILD_PROFILE: ${VUL_BUILD_PROFILE}")
endif()

set(VUL_OFFLINE_BACKEND OFF)
if(VUL_BUILD_PROFILE STREQUAL "STATIC_SIM" OR VUL_BUILD_PROFILE STREQUAL "STATIC_RTL")
    set(VUL_OFFLINE_BACKEND ON)
endif()

# Text conversion and editing share the document layer. Neither requires Core.
add_library(vul_common STATIC src/errormsg.cpp src/type.cpp src/cppparse/source.cpp)
target_include_directories(vul_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(vul_common PUBLIC cxx_std_20)

add_library(vulir_document STATIC src/vulir/kinds.cpp src/vulir/document_schema.cpp
    src/vulir/code_codec.cpp src/vulir/document_json.cpp
    src/vulir/diagnostic.cpp src/vulir/identifiers.cpp
    src/vulir/draft.cpp src/vulir/validate.cpp src/vulir/arguments.cpp src/vulir/navigation.cpp)
target_link_libraries(vulir_document PUBLIC vul_common)
target_include_directories(vulir_document PRIVATE third_party)

if(VUL_BUILD_PROFILE STREQUAL "FRONTEND" OR VUL_BUILD_PROFILE STREQUAL "FULL")
    add_subdirectory(src/vulcpp)
endif()
if(VUL_BUILD_PROFILE STREQUAL "FRONTEND")
    return()
endif()

include(src/vulir/static/reader.cmake)
if(VUL_BUILD_PROFILE STREQUAL "READER")
    return()
endif()

if(NOT VUL_OFFLINE_BACKEND)
    add_library(vulir_model STATIC src/vulir/schema.cpp src/vulir/edit_plan.cpp
        src/vulir/load_units.cpp src/vulir/operations.cpp src/vulir/queries.cpp
        src/vulir/patch.cpp src/vulir/tree.cpp src/vulir/references.cpp src/vulir/hardware.cpp)
    target_link_libraries(vulir_model PUBLIC vulir_document)
    if(NOT VUL_BUILD_PROFILE STREQUAL "STATICIZER" AND EXISTS "${PROJECT_SOURCE_DIR}/regression/vulcore_consumer/model.cpp")
        add_executable(vulmodel_consumer regression/vulcore_consumer/model.cpp)
        target_link_libraries(vulmodel_consumer PRIVATE vulir_model)
    endif()
    if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR AND NOT VUL_BUILD_PROFILE STREQUAL "STATICIZER"
            AND EXISTS "${PROJECT_SOURCE_DIR}/regression/vulir_editor.cpp")
        add_executable(vulir_editor regression/vulir_editor.cpp)
        target_link_libraries(vulir_editor PRIVATE vulir_model)
        add_executable(vulir_bench EXCLUDE_FROM_ALL regression/vulir_bench.cpp)
        target_link_libraries(vulir_bench PRIVATE vulir_model)
    endif()
    if(VUL_BUILD_PROFILE STREQUAL "MODEL")
        return()
    endif()

endif()

set(REQUIRED_LLVM_MAJOR_VERSION 18)

find_program(LLVM_CONFIG_EXECUTABLE
    NAMES llvm-config-${REQUIRED_LLVM_MAJOR_VERSION}
    PATHS
        "$ENV{LLVM18_ROOT}/bin"
        "$ENV{LLVM_ROOT}/bin"
        "${LLVM18_ROOT}/bin"
        "${LLVM_ROOT}/bin"
        "/usr/lib/llvm-${REQUIRED_LLVM_MAJOR_VERSION}/bin"
    NO_DEFAULT_PATH
)
find_program(LLVM_CONFIG_EXECUTABLE
    NAMES llvm-config-${REQUIRED_LLVM_MAJOR_VERSION}
)

set(_LLVM18_ROOT_HINTS
    "$ENV{LLVM18_ROOT}"
    "$ENV{LLVM_ROOT}"
    "${LLVM18_ROOT}"
    "${LLVM_ROOT}"
    "/usr/lib/llvm-${REQUIRED_LLVM_MAJOR_VERSION}"
)

set(_LLVM18_INCLUDE_HINTS "")
set(_LLVM18_LIBRARY_HINTS "")
if (LLVM_CONFIG_EXECUTABLE)
    execute_process(
        COMMAND ${LLVM_CONFIG_EXECUTABLE} --includedir
        OUTPUT_VARIABLE _LLVM18_CONFIG_INCLUDE_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    execute_process(
        COMMAND ${LLVM_CONFIG_EXECUTABLE} --libdir
        OUTPUT_VARIABLE _LLVM18_CONFIG_LIBRARY_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    execute_process(
        COMMAND ${LLVM_CONFIG_EXECUTABLE} --version
        OUTPUT_VARIABLE _LLVM18_CONFIG_VERSION
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if (NOT _LLVM18_CONFIG_VERSION MATCHES "^${REQUIRED_LLVM_MAJOR_VERSION}\\.")
        message(FATAL_ERROR
            "llvm-config executable '${LLVM_CONFIG_EXECUTABLE}' reports version "
            "'${_LLVM18_CONFIG_VERSION}', but LLVM ${REQUIRED_LLVM_MAJOR_VERSION}.x is required."
        )
    endif()
    list(APPEND _LLVM18_INCLUDE_HINTS "${_LLVM18_CONFIG_INCLUDE_DIR}")
    list(APPEND _LLVM18_LIBRARY_HINTS "${_LLVM18_CONFIG_LIBRARY_DIR}")
endif()

find_path(LIBCLANG_INCLUDE_DIR clang-c/Index.h
    HINTS ${_LLVM18_INCLUDE_HINTS}
    PATHS ${_LLVM18_ROOT_HINTS}
    PATH_SUFFIXES include
    NO_DEFAULT_PATH
)
find_library(LIBCLANG_LIBRARY
    NAMES clang-${REQUIRED_LLVM_MAJOR_VERSION} libclang-${REQUIRED_LLVM_MAJOR_VERSION} clang libclang
    HINTS ${_LLVM18_LIBRARY_HINTS}
    PATHS
        ${_LLVM18_ROOT_HINTS}
        /usr/lib/x86_64-linux-gnu
        /lib/x86_64-linux-gnu
    PATH_SUFFIXES lib lib64
    NO_DEFAULT_PATH
)
if (NOT LIBCLANG_INCLUDE_DIR OR NOT LIBCLANG_LIBRARY)
    message(FATAL_ERROR
        "LLVM/Clang ${REQUIRED_LLVM_MAJOR_VERSION} development files were not found. "
        "Install llvm-${REQUIRED_LLVM_MAJOR_VERSION}-dev, clang-${REQUIRED_LLVM_MAJOR_VERSION}, "
        "and libclang-${REQUIRED_LLVM_MAJOR_VERSION}-dev, or pass LLVM_ROOT=/path/to/llvm-${REQUIRED_LLVM_MAJOR_VERSION} "
        "or -DLIBCLANG_INCLUDE_DIR=/path/to/include -DLIBCLANG_LIBRARY=/path/to/libclang."
    )
endif()
set(_CLANG_VERSION_INC "${LIBCLANG_INCLUDE_DIR}/clang/Basic/Version.inc")
if (NOT EXISTS "${_CLANG_VERSION_INC}")
    message(FATAL_ERROR
        "Clang version file was not found at '${_CLANG_VERSION_INC}'. "
        "LLVM/Clang ${REQUIRED_LLVM_MAJOR_VERSION} development headers are required."
    )
endif()
file(READ "${_CLANG_VERSION_INC}" _CLANG_VERSION_INC_CONTENT)
if (NOT _CLANG_VERSION_INC_CONTENT MATCHES "#define CLANG_VERSION_MAJOR ${REQUIRED_LLVM_MAJOR_VERSION}")
    message(FATAL_ERROR
        "The selected Clang headers in '${LIBCLANG_INCLUDE_DIR}' are not LLVM/Clang "
        "${REQUIRED_LLVM_MAJOR_VERSION}. Please clear the CMake cache or pass "
        "LLVM_ROOT=/path/to/llvm-${REQUIRED_LLVM_MAJOR_VERSION}."
    )
endif()
message(STATUS "Using LLVM/Clang ${REQUIRED_LLVM_MAJOR_VERSION} libclang include dir: ${LIBCLANG_INCLUDE_DIR}")
message(STATUS "Using LLVM/Clang ${REQUIRED_LLVM_MAJOR_VERSION} libclang library: ${LIBCLANG_LIBRARY}")
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(LLVM REQUIRED CONFIG HINTS ${_LLVM18_ROOT_HINTS} PATH_SUFFIXES lib/cmake/llvm cmake)
find_package(Clang REQUIRED CONFIG HINTS ${_LLVM18_ROOT_HINTS} PATH_SUFFIXES lib/cmake/clang cmake)
if(NOT LLVM_VERSION_MAJOR EQUAL REQUIRED_LLVM_MAJOR_VERSION)
    message(FATAL_ERROR "vulcore requires LLVM/Clang 18")
endif()

# Shared concrete values, declarations used in staged analysis, external SV
# interface checks, expression/port rules and the C++ lexer. Rendering of
# generated files, API inlining and tree assembly belong to the backends.
set(EMISSION_SOURCES
    src/module/instance.cpp src/module/common.cpp src/module/signatures.cpp
    src/bundle_cpp.cpp src/bundlelib.cpp src/configexpr.cpp src/configlib.cpp
    src/concrete_children.cpp src/port_shape.cpp src/rtl_ports.cpp src/driver_validation.cpp
    src/apiinline/utils.cpp src/types/layout.cpp)
list(TRANSFORM EMISSION_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
add_library(vul_emission_model STATIC ${EMISSION_SOURCES})
target_include_directories(vul_emission_model PUBLIC "${LIBCLANG_INCLUDE_DIR}" third_party)
target_link_libraries(vul_emission_model PUBLIC vul_common PRIVATE ${LIBCLANG_LIBRARY} clangLex)

if(NOT VUL_OFFLINE_BACKEND)
    find_package(LibXml2 REQUIRED)
    file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/elaboration/*.cpp src/module/*.cpp src/types/*.cpp)
    list(REMOVE_ITEM CORE_SOURCES ${EMISSION_SOURCES})
    list(APPEND CORE_SOURCES
        src/instance_graph.cpp src/validate.cpp
        src/component/generator.cpp src/component/generator_io.cpp src/component/generator_model.cpp
        src/component/generator_provider.cpp src/component/manifest.cpp src/component/package.cpp)
    # Core checks external SV module names against the same variant planner
    # as capture (including possible __v suffix collisions). Build its record
    # writers once here, without storage, input capture or backend assembly.
    add_library(vul_staticizer_records OBJECT
        src/vulir/static/definitions.cpp src/vulir/static/types.cpp
        src/vulir/static/objects.cpp src/vulir/static/logic.cpp src/vulir/static/tree.cpp)
    target_link_libraries(vul_staticizer_records PRIVATE vulir_model vul_emission_model vulstatic_format)
    add_library(vulcore STATIC ${CORE_SOURCES} $<TARGET_OBJECTS:vul_staticizer_records>
        src/vulir/assess.cpp src/vulir/assess_sim.cpp src/vulir/assess_rtl.cpp
        src/vulir/bind.cpp src/vulir/declaration.cpp src/vulir/fields.cpp
        src/vulir/harness.cpp src/vulir/headers.cpp src/vulir/project.cpp
        src/vulir/snapshot.cpp src/vulir/view.cpp src/vulir/static/driver_headers.cpp
        third_party/miniz/miniz.c)
    target_compile_definitions(vulcore INTERFACE VULIR_LINK_CORE)
    target_link_libraries(vulcore PUBLIC vulir_model vul_emission_model)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/doc/component/manifest.schema.json")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/doc/component/manifest.schema.json" VUL_MANIFEST_SCHEMA)
    configure_file(src/component/manifest_schema.hpp.in generated/manifest_schema.hpp @ONLY)
    target_include_directories(vulcore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${LIBCLANG_INCLUDE_DIR}" third_party PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(vulcore PRIVATE MINIZ_NO_ARCHIVE_WRITING_APIS MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
    target_link_libraries(vulcore PRIVATE vulstatic_format OpenSSL::Crypto LibXml2::LibXml2 ${LIBCLANG_LIBRARY} clangLex clangTooling clangAnalysis)
    if(NOT VUL_BUILD_PROFILE STREQUAL "STATICIZER" AND EXISTS "${PROJECT_SOURCE_DIR}/regression/vulcore_consumer/consumer.cpp")
        add_executable(vulcore_consumer regression/vulcore_consumer/consumer.cpp)
        target_link_libraries(vulcore_consumer PRIVATE vulcore)
    endif()

    if(VUL_BUILD_PROFILE STREQUAL "CORE")
        return()
    endif()
    add_library(vul_staticizer STATIC
        src/vulir/staticizer/candidate.cpp src/vulir/staticizer/bindings.cpp
        src/vulir/static/capture_records.cpp src/vulir/static/inputs.cpp src/vulir/static/trace.cpp
        src/vulir/static/observation.cpp src/trace.cpp)
    target_link_libraries(vul_staticizer PUBLIC vulcore vulstatic_reader)

    add_library(vul_draft_host STATIC tools/draft_host.cpp)
    target_link_libraries(vul_draft_host PUBLIC vul_staticizer)
    add_executable(vulir2static tools/vulir2static.cpp)
    target_link_libraries(vulir2static PRIVATE vul_draft_host)
    if(VUL_BUILD_PROFILE STREQUAL "STATICIZER")
        include(cmake/stage_assets.cmake)
        return()
    endif()

    add_library(vulcpp_frontend STATIC src/vulcpp/project_parser.cpp src/vulcpp/reload.cpp)
    target_link_libraries(vulcpp_frontend PUBLIC vulcpp_to_vulir vulir_model)
    target_include_directories(vulcpp_frontend PRIVATE third_party)

    add_library(vuldriver STATIC src/vcpp.cpp)
    target_link_libraries(vuldriver PUBLIC vulcpp_frontend vulcore)
endif()

# The simulator and Verilator driver share generated C++ declarations.
add_library(vulgen_headers STATIC src/emission/common.cpp src/emission/headers.cpp
    src/emission/clocks.cpp src/emission/ports.cpp)
target_link_libraries(vulgen_headers PUBLIC vul_emission_model)

if(NOT VUL_BUILD_PROFILE STREQUAL "STATIC_SIM")
    add_subdirectory(rtlzz EXCLUDE_FROM_ALL)
endif()
add_subdirectory(src/vulir/static)
if(VUL_OFFLINE_BACKEND)
    return()
endif()

add_executable(vulsimgen tools/vulsimgen.cpp)
target_link_libraries(vulsimgen PRIVATE vuldriver vulsim_backend)
add_executable(vulrtlgen tools/vulrtlgen.cpp)
target_link_libraries(vulrtlgen PRIVATE vuldriver vulrtl_backend)
add_library(vul_build_host STATIC tools/build_host.cpp)
target_link_libraries(vul_build_host PUBLIC vuldriver vulstatic_capture vul_draft_host)
foreach(tool IN ITEMS vulbuild vulserver)
    add_executable(${tool} tools/${tool}.cpp)
    target_link_libraries(${tool} PRIVATE vul_build_host)
endforeach()
add_executable(vulcomp-core tools/vulcomp-core.cpp)
target_link_libraries(vulcomp-core PRIVATE vuldriver vulsim_backend)
add_executable(vul-signal-tracer tools/vul-signal-tracer.cpp)

# Frontend regression binaries stay out of the install tree.
foreach(test_name IN ITEMS instance_lifetime scheduling_stages apiinline_tokens)
    add_executable(${test_name} regression/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE vulcore)
endforeach()
# The lifetime fixture also checks the generated simulator declaration path.
target_link_libraries(instance_lifetime PRIVATE vuldriver vulstatic_assembly)
add_executable(vulir_rename regression/vulir_rename.cpp)
target_link_libraries(vulir_rename PRIVATE vuldriver vulsim_backend vulrtl_backend)
add_executable(vulir_producer regression/vulcore_consumer/producer.cpp)
target_link_libraries(vulir_producer PRIVATE vuldriver vulsim_backend vulrtl_backend)

# Keep application expectations independent of the adapter's compile definitions.
foreach(mode sim rtl both)
    add_library(assess_adapter_${mode} STATIC regression/vulir_static/assess.cpp)
    target_compile_definitions(assess_adapter_${mode} PRIVATE ASSESS_ADAPTER)
    target_compile_options(assess_adapter_${mode} PRIVATE "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-O0>")
    if(NOT mode STREQUAL "rtl")
        target_link_libraries(assess_adapter_${mode} PRIVATE vulsim_backend)
    endif()
    if(NOT mode STREQUAL "sim")
        target_link_libraries(assess_adapter_${mode} PRIVATE vulrtl_backend)
    endif()
    add_executable(vulassess_${mode} regression/vulir_static/assess_main.cpp)
    target_compile_definitions(vulassess_${mode} PRIVATE
        EXPECT_SIM=$<NOT:$<STREQUAL:${mode},rtl>> EXPECT_RTL=$<NOT:$<STREQUAL:${mode},sim>>)
    target_link_libraries(vulassess_${mode} PRIVATE assess_adapter_${mode})
endforeach()

add_executable(vulstatic_consumer regression/vulir_static/consumer.cpp)
add_dependencies(vulstatic_consumer vulassess_sim vulassess_rtl vulassess_both)
target_link_libraries(vulstatic_consumer PRIVATE vulstatic)
if(TARGET vulstatic_read)
    add_dependencies(vulstatic_consumer vulstatic_read)
endif()
set(static_guards "${CMAKE_CURRENT_BINARY_DIR}/static_guards")
add_custom_command(OUTPUT "${static_guards}.cpp" "${static_guards}.rsp"
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/regression/vulir_static/call_guards.py"
            "${CMAKE_NM}" "${static_guards}.cpp" "${static_guards}.rsp"
            "$<TARGET_FILE:vulcore>" "$<TARGET_FILE:vulir_document>"
    DEPENDS vulcore vulir_document regression/vulir_static/call_guards.py
    VERBATIM)
target_sources(vulstatic_consumer PRIVATE "${static_guards}.cpp")
target_link_options(vulstatic_consumer PRIVATE "-Wl,@${static_guards}.rsp")
add_executable(vulstatic_producer regression/vulir_static/producer.cpp)
target_link_libraries(vulstatic_producer PRIVATE vuldriver vulstatic_capture)

# Instrument production calls across archive boundaries without changing the tools.
set(publication_symbols "${CMAKE_CURRENT_BINARY_DIR}/publication_symbols")
add_custom_command(OUTPUT "${publication_symbols}.hpp" "${publication_symbols}.rsp"
    COMMAND python3 "${PROJECT_SOURCE_DIR}/regression/vulir_static/publication_symbols.py"
            "${CMAKE_NM}" "${publication_symbols}.hpp" "${publication_symbols}.rsp"
            "$<TARGET_FILE:vulcore>" "$<TARGET_FILE:vul_staticizer>" "$<TARGET_FILE:vulstatic_reader>"
            "$<TARGET_FILE:vulstatic_sim>" "$<TARGET_FILE:vulstatic_rtl>"
    DEPENDS vulcore vul_staticizer vulstatic_reader vulstatic_sim vulstatic_rtl
            regression/vulir_static/publication_symbols.py
    VERBATIM)
add_executable(vulstatic_publication regression/vulir_static/publication.cpp "${publication_symbols}.hpp")
target_include_directories(vulstatic_publication PRIVATE tools "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(vulstatic_publication PRIVATE vul_build_host)
target_link_options(vulstatic_publication PRIVATE "-Wl,@${publication_symbols}.rsp")

foreach(backend sim rtl)
    add_executable(vul${backend}_consumer regression/vulcore_consumer/consumer.cpp)
    string(TOUPPER "${backend}" backend_upper)
    target_compile_definitions(vul${backend}_consumer PRIVATE VUL_${backend_upper})
    target_link_libraries(vul${backend}_consumer PRIVATE vul${backend}_backend)
endforeach()

add_executable(vulir_reader regression/vulir_reader.cpp)
target_link_libraries(vulir_reader PRIVATE vulcpp_frontend)
# Independent processes verify the exchange file without linking the producer.
add_executable(vulcpp_reference regression/vulcpp_reference.cpp)
target_link_libraries(vulcpp_reference PRIVATE vulcpp_to_vulir)
add_executable(vulir_document_reader regression/vulir_document_reader.cpp)
target_link_libraries(vulir_document_reader PRIVATE vulir_document)
add_executable(vulir_import regression/vulir_import.cpp)
target_link_libraries(vulir_import PRIVATE vulsim_backend vulrtl_backend)

add_executable(vulir_native regression/vulir_native.cpp regression/vulir_validation.cpp regression/vulir_specialize.cpp)
target_link_libraries(vulir_native PRIVATE vulrtl_backend)
add_executable(vulir_tests regression/vulir_tests.cpp regression/vulir_fields.cpp regression/vulir_pipelines.cpp)
target_link_libraries(vulir_tests PRIVATE vuldriver)
add_executable(vulir_project regression/vulir_project.cpp regression/vulir_operations.cpp
    regression/vulir_generation.cpp)
target_link_libraries(vulir_project PRIVATE vulsim_backend vulrtl_backend)

# Keep the profile beside the tools even for a single-target build.
include(cmake/stage_assets.cmake)
