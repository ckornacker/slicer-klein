# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
# Keep the linker output separate. Rewriting it in place breaks incremental builds.
set_target_properties(slicer-klein PROPERTIES
    MACOSX_BUNDLE TRUE
    OUTPUT_NAME "Slicer Klein"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in")

if(KLEIN_HOMEBREW)
    set_target_properties(slicer-klein PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()

find_program(RSVG_CONVERT rsvg-convert REQUIRED)
find_program(ICONUTIL iconutil REQUIRED)
set(iconset "${CMAKE_CURRENT_BINARY_DIR}/Klein.iconset")
set(icon "${CMAKE_CURRENT_BINARY_DIR}/Klein.icns")
set(svg "${PROJECT_SOURCE_DIR}/data/icons/hicolor/scalable/apps/${APP_ID}.svg")
set(render_icon)
foreach(size IN ITEMS 16 32 128 256 512)
    math(EXPR retina "2 * ${size}")
    list(APPEND render_icon
        COMMAND "${RSVG_CONVERT}" -w ${size} -o "${iconset}/icon_${size}x${size}.png" "${svg}"
        COMMAND "${RSVG_CONVERT}" -w ${retina} -o "${iconset}/icon_${size}x${size}@2x.png" "${svg}")
endforeach()
add_custom_command(OUTPUT "${icon}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${iconset}"
    ${render_icon}
    COMMAND "${ICONUTIL}" -c icns -o "${icon}" "${iconset}"
    DEPENDS "${svg}" VERBATIM)
set_source_files_properties("${icon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
target_sources(slicer-klein PRIVATE "${icon}")

file(STRINGS "${PROJECT_SOURCE_DIR}/po/LINGUAS" languages REGEX "^[^#]")
foreach(language IN LISTS languages)
    set(folder "locale/${language}/LC_MESSAGES")
    set(catalog "${PROJECT_BINARY_DIR}/share/${folder}/${GETTEXT_PACKAGE}.mo")
    set_source_files_properties("${catalog}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${folder}")
    target_sources(slicer-klein PRIVATE "${catalog}")
endforeach()
if(NOT KLEIN_HOMEBREW)
    install(TARGETS slicer-klein BUNDLE DESTINATION .)
endif()
