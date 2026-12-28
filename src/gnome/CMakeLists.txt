pkg_check_modules(GNOME REQUIRED IMPORTED_TARGET gtk4>=4.14 libadwaita-1>=1.8 epoxy)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
set(ASSETS "${CMAKE_CURRENT_BINARY_DIR}/resources.c")
add_custom_command(OUTPUT "${ASSETS}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source --target=${ASSETS} resources.xml
    DEPENDS resources.xml Window.ui io.github.ckornacker.SlicerKlein.svg
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
add_library(gnome_ui OBJECT
    Language.cpp Session.cpp Session.hpp Window.cpp Window.hpp Forms.hpp
    Printers.cpp PrinterList.cpp PrinterList.hpp PrinterCoordinator.cpp PrinterCoordinator.hpp PrinterMonitor.cpp PrinterMonitor.hpp
    Design.cpp Editor.cpp Files.cpp Presets.cpp Preview.cpp Settings.cpp Viewer.cpp
    BuildPlate.cpp Viewport.cpp Viewport.hpp Guides.cpp "${ASSETS}")
if(KLEIN_MCP)
    target_sources(gnome_ui PRIVATE Sharing.cpp PrinterTools.cpp PrinterTools.hpp)
endif()
target_link_libraries(gnome_ui PUBLIC slicer_application klein_lan PkgConfig::GNOME NanoSVG::nanosvgrast)
if(NOT KLEIN_USE_SYSTEM_DEPS)
    set_source_files_properties(BuildPlate.cpp PROPERTIES COMPILE_DEFINITIONS NANOSVGRAST_IMPLEMENTATION)
endif()
target_compile_options(gnome_ui PRIVATE -Wall -Wextra)
add_executable(slicer-klein Main.cpp)
target_link_libraries(slicer-klein PRIVATE gnome_ui)
add_dependencies(slicer-klein slicer-klein-step)
if(GNOME_BUNDLE_MOSQUITTO)
    set_target_properties(slicer-klein PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/slicer-klein")
endif()
target_compile_options(slicer-klein PRIVATE -Wall -Wextra)
target_compile_definitions(gnome_ui PRIVATE GNOME_LOCALEDIR="${CMAKE_INSTALL_FULL_LOCALEDIR}")
find_program(MSGFMT msgfmt REQUIRED)
set(GNOME_MO "${CMAKE_BINARY_DIR}/share/locale/de/LC_MESSAGES/slicer-klein.mo")
set(GNOME_PO "${PROJECT_SOURCE_DIR}/localization/de.po")
add_custom_command(OUTPUT "${GNOME_MO}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/share/locale/de/LC_MESSAGES"
    COMMAND "${MSGFMT}" --check -o "${GNOME_MO}" "${GNOME_PO}"
    DEPENDS "${GNOME_PO}" VERBATIM)
add_custom_target(gnome-translations DEPENDS "${GNOME_MO}")
add_dependencies(gnome_ui gnome-translations)
install(FILES "${GNOME_MO}" DESTINATION ${CMAKE_INSTALL_LOCALEDIR}/de/LC_MESSAGES)
install(TARGETS slicer-klein RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES io.github.ckornacker.SlicerKlein.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES io.github.ckornacker.SlicerKlein.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES io.github.ckornacker.SlicerKlein.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

find_program(XGETTEXT xgettext)
if(XGETTEXT)
    # Extract from the sources we actually compile, plus the GtkBuilder resource.
    set(TRANSLATABLE_FILES src/gnome/Window.ui)
    foreach(target IN ITEMS slicer_application gnome_ui slicer-klein)
        get_target_property(files ${target} SOURCES)
        get_target_property(dir ${target} SOURCE_DIR)
        file(RELATIVE_PATH dir "${PROJECT_SOURCE_DIR}" "${dir}")
        list(FILTER files INCLUDE REGEX "[.][ch]pp$")
        list(TRANSFORM files PREPEND "${dir}/")
        list(APPEND TRANSLATABLE_FILES ${files})
    endforeach()
    add_custom_target(gnome-pot
        COMMAND "${XGETTEXT}" --from-code=UTF-8 --keyword=_ --keyword=N_ --package-name=slicer-klein
            --output=${CMAKE_CURRENT_BINARY_DIR}/slicer-klein.pot ${TRANSLATABLE_FILES}
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" VERBATIM)
endif()
