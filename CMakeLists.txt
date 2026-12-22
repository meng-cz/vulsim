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

file (GLOB_RECURSE LIB_CXX_SRC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(REMOVE_ITEM LIB_CXX_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/rtlzz_bridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/pipeline_config.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/rtlgen_rtlzz.cpp"
)

add_library(vulcore OBJECT ${LIB_CXX_SRC} third_party/miniz/miniz.c)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/doc/component/manifest.schema.json")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/doc/component/manifest.schema.json" VUL_MANIFEST_SCHEMA)
configure_file(src/component/manifest_schema.hpp.in generated/manifest_schema.hpp @ONLY)
target_include_directories(vulcore PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(vulcore PRIVATE third_party)
target_compile_definitions(vulcore PRIVATE MINIZ_NO_ARCHIVE_WRITING_APIS MINIZ_NO_ZLIB_COMPATIBLE_NAMES)

add_subdirectory(rtlzz EXCLUDE_FROM_ALL)

# Tools

set(CURSES_NEED_NCURSES TRUE)
set(CURSES_NEED_WIDE TRUE)
find_package(Curses REQUIRED)
find_package(LibXml2 REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
target_link_libraries(vulcore PRIVATE OpenSSL::Crypto LibXml2::LibXml2)

file(GLOB TOOL_SOURCES CONFIGURE_DEPENDS tools/*.cpp)

foreach(tool ${TOOL_SOURCES})
    get_filename_component(tool_name ${tool} NAME_WE)

    if (tool_name STREQUAL "vul-signal-tracer")
        add_executable(${tool_name} ${tool})
        continue()
    endif()
    add_executable(${tool_name} ${tool}  $<TARGET_OBJECTS:vulcore>)
    target_link_libraries(${tool_name} OpenSSL::Crypto LibXml2::LibXml2)
    target_include_directories(${tool_name} PRIVATE third_party)
    if (tool_name STREQUAL "vulrtlgen")
        target_sources(${tool_name} PRIVATE
            src/rtlzz_bridge.cpp
            src/pipeline_config.cpp
            src/rtlgen_rtlzz.cpp
        )
        target_include_directories(${tool_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/rtlzz/src)
        target_link_libraries(${tool_name} predicate-expand-objects)
    endif()
    if (tool_name STREQUAL "vul-comp-creater")
        target_include_directories(${tool_name} PRIVATE ${CURSES_INCLUDE_DIRS})
        target_link_libraries(${tool_name} ${CURSES_LIBRARIES})
    endif()
    if (LIBCLANG_LIBRARY)
        target_link_libraries(${tool_name} ${LIBCLANG_LIBRARY})
    endif()
endforeach()

# Exercise multiple parses in one process. This test is not part of the install tree.
add_executable(instance_lifetime regression/instance_lifetime.cpp)
target_include_directories(instance_lifetime PRIVATE third_party)
target_link_libraries(instance_lifetime PRIVATE vulcore ${LIBCLANG_LIBRARY})

# Keep the profile beside the tools even for a single-target build.
add_custom_target(copy_config
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/config" "${CMAKE_CURRENT_BINARY_DIR}/config"
    COMMENT "Copying generator configuration"
)
add_dependencies(vulrtlgen copy_config)
add_dependencies(vulsimgen copy_config)

# Preserve runtime include paths for both generators.
add_custom_target(copy_vullib
    COMMAND ${CMAKE_COMMAND} "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/vullib"
            "-DOUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/vullib"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/copy_vullib.cmake"
    COMMENT "Copying VUL runtime library"
)
add_dependencies(vulrtlgen copy_vullib)
add_dependencies(vulsimgen copy_vullib)

add_custom_target(copy_project_dirs ALL
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_CURRENT_BINARY_DIR}/example"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_CURRENT_BINARY_DIR}/example-component"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_CURRENT_BINARY_DIR}/userguide"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/example"
            "${CMAKE_CURRENT_BINARY_DIR}/example"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/example-component"
            "${CMAKE_CURRENT_BINARY_DIR}/example-component"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/doc/userguide"
            "${CMAKE_CURRENT_BINARY_DIR}/userguide"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/doc/component"
            "${CMAKE_CURRENT_BINARY_DIR}/doc/component"
    COMMAND ${CMAKE_COMMAND} "-DGUIDE_DIR=${CMAKE_CURRENT_BINARY_DIR}/userguide"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/relocate_guide_links.cmake"
    COMMENT "Copying examples and userguide into build directory"
)

add_custom_target(copy_install_dir ALL
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_CURRENT_BINARY_DIR}/install"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/install"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/config"
            "${CMAKE_CURRENT_BINARY_DIR}/install/config"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:vulsimgen>"
            "${CMAKE_CURRENT_BINARY_DIR}/install/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:vulrtlgen>"
            "${CMAKE_CURRENT_BINARY_DIR}/install/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:vul-signal-tracer>"
            "${CMAKE_CURRENT_BINARY_DIR}/install/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:vul-comp-creater>"
            "${CMAKE_CURRENT_BINARY_DIR}/install/"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_BINARY_DIR}/vullib"
            "${CMAKE_CURRENT_BINARY_DIR}/install/vullib"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_BINARY_DIR}/example"
            "${CMAKE_CURRENT_BINARY_DIR}/install/example"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_BINARY_DIR}/example-component"
            "${CMAKE_CURRENT_BINARY_DIR}/install/example-component"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_BINARY_DIR}/userguide"
            "${CMAKE_CURRENT_BINARY_DIR}/install/userguide"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_BINARY_DIR}/doc/component"
            "${CMAKE_CURRENT_BINARY_DIR}/install/doc/component"
    DEPENDS vulsimgen vulrtlgen vul-signal-tracer vul-comp-creater copy_project_dirs
    COMMENT "Copying build artifacts into install directory"
)

file(GLOB COMPONENT_PY CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/vulcomp_*.py")
add_custom_target(component_tools ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/sdk" "${CMAKE_CURRENT_BINARY_DIR}/sdk"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/vulcomp" ${COMPONENT_PY}
            "${CMAKE_CURRENT_BINARY_DIR}/"
    COMMENT "Copying component CLI and generator SDK"
)
add_dependencies(vulcomp-core component_tools copy_project_dirs copy_vullib)
add_dependencies(vul-comp-creater vulcomp-core component_tools)
add_dependencies(vulsimgen component_tools)
add_dependencies(vulrtlgen component_tools)
add_dependencies(copy_install_dir vulcomp-core)
add_custom_command(TARGET copy_install_dir POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_BINARY_DIR}/sdk" "${CMAKE_CURRENT_BINARY_DIR}/install/sdk"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:vulcomp-core>"
            "${CMAKE_CURRENT_BINARY_DIR}/vulcomp" ${COMPONENT_PY}
            "${CMAKE_CURRENT_BINARY_DIR}/install/"
)
