# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Add a language to LINGUAS and a file with translatable text to POTFILES.in.
file(STRINGS LINGUAS languages REGEX "^[^#]")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS LINGUAS POTFILES.in)
foreach(language IN LISTS languages)
    # Match the installed layout so that the build tree finds its own catalogs.
    set(folder "${PROJECT_BINARY_DIR}/share/locale/${language}/LC_MESSAGES")
    set(catalog "${folder}/${GETTEXT_PACKAGE}.mo")
    add_custom_command(OUTPUT "${catalog}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}"
        COMMAND "${MSGFMT}" --check -o "${catalog}" "${CMAKE_CURRENT_SOURCE_DIR}/${language}.po"
        DEPENDS "${language}.po" VERBATIM)
    list(APPEND catalogs "${catalog}")
    install(FILES "${catalog}" DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${language}/LC_MESSAGES")
endforeach()
add_custom_target(translations ALL DEPENDS ${catalogs})

# Translation tools read POTFILES.in. Fail early if a source with messages is missing.
file(STRINGS POTFILES.in listed REGEX "^[^#]")
file(GLOB_RECURSE sources RELATIVE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/src/*.hpp")
foreach(source IN LISTS sources)
    file(STRINGS "${PROJECT_SOURCE_DIR}/${source}" messages REGEX "(^|[^A-Za-z0-9_])N?_\\(\"" LIMIT_COUNT 1)
    if(messages AND NOT source IN_LIST listed)
        message(SEND_ERROR "Add ${source} to po/POTFILES.in")
    endif()
endforeach()

find_program(XGETTEXT xgettext)
find_program(MSGMERGE msgmerge)
if(XGETTEXT)
    set(template "${CMAKE_CURRENT_BINARY_DIR}/${GETTEXT_PACKAGE}.pot")
    add_custom_target(gnome-pot
        COMMAND "${XGETTEXT}" --from-code=UTF-8 --add-comments=TRANSLATORS --keyword=_ --keyword=N_
            --package-name=${GETTEXT_PACKAGE} --package-version=${PROJECT_VERSION}
            --files-from=po/POTFILES.in --output "${template}"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" VERBATIM)
    if(MSGMERGE)
        add_custom_target(update-po)
        foreach(language IN LISTS languages)
            add_custom_command(TARGET update-po POST_BUILD
                COMMAND "${MSGMERGE}" --update --backup=none --no-fuzzy-matching --no-wrap --no-location
                    "${CMAKE_CURRENT_SOURCE_DIR}/${language}.po" "${template}" VERBATIM)
        endforeach()
        add_dependencies(update-po gnome-pot)
    endif()
endif()
