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

include_directories( ./src )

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
if (LIBCLANG_INCLUDE_DIR)
    include_directories(${LIBCLANG_INCLUDE_DIR})
endif()

set(CURSES_NEED_NCURSES TRUE)
set(CURSES_NEED_WIDE TRUE)
find_package(Curses REQUIRED)
find_package(LibXml2 REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_subdirectory(rtlzz EXCLUDE_FROM_ALL)
# Import the same Clang package selected by RTLzz into the parent scope.
find_package(Clang REQUIRED CONFIG)

# The text reader and Core both depend on the model and shared lexical
# utilities. Neither target links the other. Only the drivers compose them.
add_library(vul_common STATIC src/errormsg.cpp src/type.cpp src/cppparse/source.cpp)
add_library(vulir_model STATIC src/vulir/kinds.cpp src/vulir/validate.cpp src/vulir/arguments.cpp
    src/vulir/navigation.cpp src/vulir/operations.cpp)
target_link_libraries(vulir_model PUBLIC vul_common)
add_library(vulcpp_frontend STATIC
    src/cppparse/macro_entries.cpp src/cppparse/scanning.cpp
    src/vulcpp/common.cpp src/vulcpp/declaration_args.cpp src/vulcpp/ir_fields.cpp
    src/vulcpp/module_parser.cpp src/vulcpp/pipeline_reader.cpp src/vulcpp/reader.cpp
    src/vulcpp/test_parser.cpp src/vulcpp/project_parser.cpp)
target_link_libraries(vulcpp_frontend PUBLIC vulir_model)
target_include_directories(vulcpp_frontend PRIVATE third_party)

file(GLOB CORE_SOURCES CONFIGURE_DEPENDS
    src/*.cpp src/component/*.cpp src/elaboration/*.cpp src/module/*.cpp src/types/*.cpp)
list(REMOVE_ITEM CORE_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/vcpp.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/errormsg.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/type.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/component/creator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/trace.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/rtlzz_bridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/pipeline_config.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/rtlgen_rtlzz.cpp")
add_library(vulcore STATIC ${CORE_SOURCES}
    src/vulir/bind.cpp src/vulir/declaration.cpp src/vulir/fields.cpp
    src/vulir/harness.cpp src/vulir/headers.cpp src/vulir/project.cpp
    src/apiinline/utils.cpp third_party/miniz/miniz.c)
target_link_libraries(vulcore PUBLIC vulir_model)
add_library(vuldriver STATIC src/vcpp.cpp src/component/creator.cpp)
target_link_libraries(vuldriver PUBLIC vulcpp_frontend vulcore)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/doc/component/manifest.schema.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/doc/component/manifest.schema.json" VUL_MANIFEST_SCHEMA)
configure_file(src/component/manifest_schema.hpp.in generated/manifest_schema.hpp @ONLY)
target_include_directories(vulcore PUBLIC third_party PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_definitions(vulcore PRIVATE MINIZ_NO_ARCHIVE_WRITING_APIS MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
target_link_libraries(vulcore PRIVATE OpenSSL::Crypto LibXml2::LibXml2 ${LIBCLANG_LIBRARY} clangLex clangTooling clangAnalysis)
# Avoid loading unused Clang sections on each short-lived generator run.
include(CheckLinkerFlag)
check_linker_flag(CXX "LINKER:--gc-sections" VUL_HAVE_GC_SECTIONS)
if(VUL_HAVE_GC_SECTIONS)
    target_link_options(vulcore INTERFACE "LINKER:--gc-sections")
endif()

# The simulator, component checker and Verilator driver share C++ declarations.
add_library(vulgen_headers STATIC src/simgen/common.cpp src/simgen/headers.cpp src/vulir/generation.cpp)
target_link_libraries(vulgen_headers PUBLIC vulcore)

file(GLOB SIM_SOURCES CONFIGURE_DEPENDS src/simgen/*.cpp)
list(REMOVE_ITEM SIM_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/simgen/common.cpp"
                             "${CMAKE_CURRENT_SOURCE_DIR}/src/simgen/headers.cpp")
add_library(vulsim_backend STATIC ${SIM_SOURCES} src/trace.cpp)
target_link_libraries(vulsim_backend PUBLIC vulgen_headers)
target_include_directories(vulsim_backend PRIVATE tools)

file(GLOB RTL_SOURCES CONFIGURE_DEPENDS src/rtlgen/*.cpp src/apiinline/*.cpp)
list(REMOVE_ITEM RTL_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/apiinline/utils.cpp")
add_library(vulrtl_backend STATIC ${RTL_SOURCES} src/rtlgen_rtlzz.cpp
            src/pipeline_config.cpp src/rtlzz_bridge.cpp)
target_link_libraries(vulrtl_backend PUBLIC predicate-expand-objects vulgen_headers)
target_include_directories(vulrtl_backend PRIVATE tools)

add_executable(vulsimgen tools/vulsimgen.cpp)
target_link_libraries(vulsimgen PRIVATE vuldriver vulsim_backend)
add_executable(vulrtlgen tools/vulrtlgen.cpp)
target_link_libraries(vulrtlgen PRIVATE vuldriver vulrtl_backend)
add_executable(vulcomp-core tools/vulcomp-core.cpp)
target_link_libraries(vulcomp-core PRIVATE vuldriver vulsim_backend)
add_executable(vul-comp-creater tools/vul-comp-creater.cpp)
target_include_directories(vul-comp-creater PRIVATE ${CURSES_INCLUDE_DIRS})
target_link_libraries(vul-comp-creater PRIVATE vuldriver ${CURSES_LIBRARIES})
add_executable(vul-signal-tracer tools/vul-signal-tracer.cpp)

# Frontend regression binaries stay out of the install tree.
foreach(test_name IN ITEMS instance_lifetime scheduling_stages apiinline_tokens)
    add_executable(${test_name} regression/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE vulcore)
endforeach()
target_link_libraries(instance_lifetime PRIVATE vuldriver)
add_executable(vulir_reader regression/vulir_reader.cpp)
target_link_libraries(vulir_reader PRIVATE vulcpp_frontend)
add_executable(vulir_native regression/vulir_native.cpp regression/vulir_validation.cpp regression/vulir_specialize.cpp)
target_link_libraries(vulir_native PRIVATE vulrtl_backend)
add_executable(vulir_tests regression/vulir_tests.cpp regression/vulir_fields.cpp regression/vulir_pipelines.cpp)
target_link_libraries(vulir_tests PRIVATE vuldriver)
add_executable(vulir_project regression/vulir_project.cpp regression/vulir_operations.cpp
    regression/vulir_generation.cpp)
target_link_libraries(vulir_project PRIVATE vulsim_backend vulrtl_backend)

# Keep the profile beside the tools even for a single-target build.
include(cmake/stage_assets.cmake)
