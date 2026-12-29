# Keep each output in the build graph. A deleted copy is then restored by
# either Make or Ninja without touching unrelated files or their timestamps.
function(vul_stage_assets target)
    set(outputs)
    set(installed)
    set(managed)
    foreach(path IN LISTS ARGN)
        set(source "${CMAKE_CURRENT_SOURCE_DIR}/${path}")
        string(REGEX REPLACE "^doc/userguide/" "userguide/" relative "${path}")
        string(REGEX REPLACE "^tools/" "" relative "${relative}")
        set(staged "${CMAKE_CURRENT_BINARY_DIR}/${relative}")
        set(package "${CMAKE_CURRENT_BINARY_DIR}/install/${relative}")

        set(input "${source}")
        foreach(output IN ITEMS "${staged}" "${package}")
            # Never claim an input file as generated in an in-source build.
            if(input STREQUAL output)
                continue()
            endif()
            if(input STREQUAL source AND path MATCHES "^doc/(userguide/.*|component/[^/]+)[.]md$")
                set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/relocate_guide_links.cmake")
                add_custom_command(OUTPUT "${output}"
                    COMMAND "${CMAKE_COMMAND}" "-DSOURCE=${source}" "-DOUTPUT=${output}"
                            "-DGUIDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/doc/userguide" -P "${script}"
                    DEPENDS "${source}" "${script}" VERBATIM)
            else()
                add_custom_command(OUTPUT "${output}"
                    COMMAND "${CMAKE_COMMAND}" -E copy "${input}" "${output}"
                    DEPENDS "${input}" VERBATIM)
            endif()
            list(APPEND managed "${output}")
            set(input "${output}")
        endforeach()
        list(APPEND outputs "${staged}")
        list(APPEND installed "${package}")
    endforeach()
    add_custom_target(${target} DEPENDS ${outputs})
    set(install_outputs ${install_outputs} ${installed} PARENT_SCOPE)

    # CONFIGURE_DEPENDS re-runs this when a source is added, renamed or
    # removed. Only retire paths previously staged by this target.
    set(manifest "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/${target}.files")
    if(EXISTS "${manifest}")
        file(STRINGS "${manifest}" obsolete ENCODING UTF-8)
        list(REMOVE_ITEM obsolete ${managed})
        foreach(file IN LISTS obsolete)
            file(REAL_PATH "${file}" resolved)
            cmake_path(IS_PREFIX CMAKE_CURRENT_BINARY_DIR "${resolved}" NORMALIZE in_build)
            if(in_build AND NOT IS_DIRECTORY "${file}")
                file(REMOVE "${file}")
            endif()
        endforeach()
    endif()
    list(JOIN managed "\n" files)
    file(CONFIGURE OUTPUT "${manifest}" CONTENT "${files}\n" @ONLY)
endfunction()

set(install_outputs)
file(GLOB_RECURSE profiles CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" config/*)
vul_stage_assets(copy_config ${profiles})
include("${CMAKE_CURRENT_LIST_DIR}/copy_vullib.cmake")

file(GLOB_RECURSE sdk_files CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" sdk/*)
list(FILTER sdk_files EXCLUDE REGEX "/__pycache__/|[.]py[co]$")
vul_stage_assets(copy_sdk ${sdk_files})
add_dependencies(vulir2static copy_config copy_vullib copy_sdk)
set(package_tools vulir2static)
set(asset_targets copy_config copy_vullib copy_sdk)

if(NOT VUL_BUILD_PROFILE STREQUAL "STATICIZER")
    file(GLOB_RECURSE examples CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
        example/* example-component/* doc/userguide/* doc/component/*)
    file(GLOB component_scripts CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" tools/vulcomp_*.py)
    list(FILTER examples EXCLUDE REGEX "/__pycache__/|[.]py[co]$")
    vul_stage_assets(copy_project_dirs ${examples})
    # The retired executable can be newer than the compatibility script. On
    # upgrade replace existing copies by content, leaving identical files untouched.
    foreach(dir IN ITEMS "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/install")
        if(EXISTS "${dir}/vul-comp-creater")
            configure_file(tools/vul-comp-creater "${dir}/vul-comp-creater" COPYONLY)
        endif()
    endforeach()
    vul_stage_assets(component_tools tools/vul_pipeline_profile.py
        tools/vulcomp tools/vul-comp-creater ${component_scripts})

    add_dependencies(component_tools copy_sdk)
    foreach(tool IN ITEMS vulsimgen vulrtlgen vulbuild vulserver)
        add_dependencies(${tool} copy_config copy_vullib component_tools)
    endforeach()
    add_dependencies(vulcomp-core component_tools copy_project_dirs copy_vullib)

    list(APPEND package_tools vulcpp2ir vulsimgen vulrtlgen vulbuild vulserver vul-signal-tracer vulcomp-core)
    list(APPEND asset_targets copy_project_dirs component_tools)
endif()

foreach(tool IN LISTS package_tools)
    set(package "${CMAKE_CURRENT_BINARY_DIR}/install/${tool}${CMAKE_EXECUTABLE_SUFFIX}")
    add_custom_command(OUTPUT "${package}"
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${tool}>" "${package}"
        DEPENDS ${tool} VERBATIM)
    list(APPEND install_outputs "${package}")
endforeach()
add_custom_target(copy_install_dir ALL DEPENDS ${install_outputs})
add_dependencies(copy_install_dir ${asset_targets})
