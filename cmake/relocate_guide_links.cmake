# In the build and install trees userguide/ moves up one directory, while
# doc/component/ stays in place. Keep links between guide pages unchanged.
file(GLOB_RECURSE guides "${GUIDE_DIR}/*.md")
foreach(guide IN LISTS guides)
    get_filename_component(directory "${guide}" DIRECTORY)
    file(RELATIVE_PATH prefix "${directory}" "${GUIDE_DIR}")
    file(READ "${guide}" original)
    set(updated "${original}")
    foreach(asset IN ITEMS example example-component sdk)
        string(REPLACE "](${prefix}../../${asset}/" "](${prefix}../${asset}/" updated "${updated}")
    endforeach()
    string(REPLACE "](${prefix}../component/" "](${prefix}../doc/component/" updated "${updated}")
    if(NOT updated STREQUAL original)
        file(WRITE "${guide}" "${updated}")
    endif()
endforeach()

# Keep the published protocol path used by reviewed packages. Changing their
# READMEs to follow the guide would invalidate the package content digests.
file(GLOB redirects "${GUIDE_DIR}/../doc/component/*.md")
foreach(redirect IN LISTS redirects)
    file(READ "${redirect}" original)
    string(REPLACE "](../userguide/" "](../../userguide/" updated "${original}")
    if(NOT updated STREQUAL original)
        file(WRITE "${redirect}" "${updated}")
    endif()
endforeach()
