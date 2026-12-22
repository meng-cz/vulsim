# In the build and install trees userguide/ moves up one directory, while
# doc/component/ stays in place. Always transform the original source once.
file(READ "${SOURCE}" text)
if(SOURCE MATCHES "/doc/component/[^/]+[.]md$")
    # Packages refer to these published paths, so retain their redirects.
    string(REPLACE "](../userguide/" "](../../userguide/" text "${text}")
else()
    get_filename_component(directory "${SOURCE}" DIRECTORY)
    file(RELATIVE_PATH prefix "${directory}" "${GUIDE_DIR}")
    foreach(asset IN ITEMS example example-component sdk)
        string(REPLACE "](${prefix}../../${asset}/" "](${prefix}../${asset}/" text "${text}")
    endforeach()
    string(REPLACE "](${prefix}../component/" "](${prefix}../doc/component/" text "${text}")
endif()
file(WRITE "${OUTPUT}" "${text}")
