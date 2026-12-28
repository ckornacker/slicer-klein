# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Desktop integration. The .in files hold the English text. Translations come from po/.
find_program(DESKTOP_FILE_VALIDATE desktop-file-validate)
find_program(APPSTREAMCLI appstreamcli)
file(STRINGS "${PROJECT_SOURCE_DIR}/po/LINGUAS" languages REGEX "^[^#]")
list(TRANSFORM languages PREPEND "${PROJECT_SOURCE_DIR}/po/" OUTPUT_VARIABLE catalogs)
list(TRANSFORM catalogs APPEND ".po")

set(desktop "${CMAKE_CURRENT_BINARY_DIR}/${APP_ID}.desktop")
set(metainfo "${CMAKE_CURRENT_BINARY_DIR}/${APP_ID}.metainfo.xml")
foreach(type IN ITEMS desktop metainfo)
    get_filename_component(name "${${type}}" NAME)
    set(format --$<IF:$<STREQUAL:${type},desktop>,desktop,xml>)
    add_custom_command(OUTPUT "${${type}}"
        COMMAND "${MSGFMT}" ${format} --template "${CMAKE_CURRENT_SOURCE_DIR}/${name}.in" -d "${PROJECT_SOURCE_DIR}/po" -o "${${type}}"
        DEPENDS "${name}.in" "${PROJECT_SOURCE_DIR}/po/LINGUAS" ${catalogs} VERBATIM)
endforeach()
add_custom_target(desktop-integration ALL DEPENDS "${desktop}" "${metainfo}")

install(FILES "${desktop}" DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES "${metainfo}" DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(DIRECTORY icons DESTINATION ${CMAKE_INSTALL_DATADIR})

if(BUILD_TESTING)
    if(DESKTOP_FILE_VALIDATE)
        add_test(NAME data-desktop COMMAND "${DESKTOP_FILE_VALIDATE}" "${desktop}")
    endif()
    if(APPSTREAMCLI)
        add_test(NAME data-metainfo COMMAND "${APPSTREAMCLI}" validate --no-net --explain "${metainfo}")
    endif()
endif()
