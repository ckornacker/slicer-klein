find_package(PkgConfig REQUIRED)
pkg_check_modules(GNOME REQUIRED IMPORTED_TARGET gtk4>=4.14 libadwaita-1>=1.8 epoxy)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
set(ASSETS "${CMAKE_CURRENT_BINARY_DIR}/resources.c")
add_custom_command(OUTPUT "${ASSETS}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source --target=${ASSETS} resources.xml
    DEPENDS resources.xml Window.ui ../../resources/images/AnycubicSlicer.png
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
add_library(gnome_ui OBJECT Language.cpp Window.cpp Window.hpp Forms.hpp Printers.cpp LanClient.hpp LanClient.cpp Design.cpp Editor.cpp Files.cpp Presets.cpp Preview.cpp Guides.cpp BuildPlate.cpp Viewport.cpp Viewport.hpp Settings.cpp Viewer.cpp "${ASSETS}")
target_link_libraries(gnome_ui PUBLIC slicer_application PkgConfig::GNOME)
target_include_directories(gnome_ui SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/deps_src)
target_compile_options(gnome_ui PRIVATE -Wall -Wextra)
add_executable(anycubic-gnome Main.cpp)
target_link_libraries(anycubic-gnome PRIVATE gnome_ui)
add_custom_command(TARGET anycubic-gnome POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:anycubic-step> $<TARGET_FILE_DIR:anycubic-gnome> VERBATIM)
target_compile_options(anycubic-gnome PRIVATE -Wall -Wextra)
target_compile_definitions(gnome_ui PRIVATE GNOME_LOCALEDIR="${CMAKE_INSTALL_FULL_LOCALEDIR}")
find_program(MSGFMT msgfmt REQUIRED)
set(GNOME_MO "${CMAKE_BINARY_DIR}/share/locale/de/LC_MESSAGES/anycubic-gnome.mo")
set(GNOME_PO "${PROJECT_SOURCE_DIR}/localization/gnome/de.po")
add_custom_command(OUTPUT "${GNOME_MO}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/share/locale/de/LC_MESSAGES"
    COMMAND "${MSGFMT}" --check -o "${GNOME_MO}" "${GNOME_PO}"
    DEPENDS "${GNOME_PO}" VERBATIM)
add_custom_target(gnome-translations DEPENDS "${GNOME_MO}")
add_dependencies(gnome_ui gnome-translations)
install(FILES "${GNOME_MO}" DESTINATION ${CMAKE_INSTALL_LOCALEDIR}/de/LC_MESSAGES)
install(TARGETS anycubic-gnome RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES io.github.anycubic.Slicer.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${PROJECT_SOURCE_DIR}/resources/images/AnycubicSlicer.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/128x128/apps RENAME io.github.anycubic.Slicer.png)

find_program(XGETTEXT xgettext)
if(XGETTEXT)
    add_custom_target(gnome-pot
        COMMAND "${XGETTEXT}" --from-code=UTF-8 --keyword=_ --keyword=N_ --package-name=anycubic-gnome
            --output=${CMAKE_CURRENT_BINARY_DIR}/anycubic-gnome.pot
            src/gnome/Main.cpp src/gnome/Forms.hpp src/gnome/Settings.cpp src/gnome/Window.cpp src/gnome/Printers.cpp src/gnome/LanClient.cpp src/gnome/Design.cpp src/gnome/Editor.cpp src/gnome/Files.cpp src/gnome/Presets.cpp src/gnome/Preview.cpp src/gnome/Viewer.cpp
            src/application/Profiles.cpp src/application/Design.cpp src/application/Geometry.cpp src/application/Workspace.cpp src/gnome/Window.ui
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" VERBATIM)
endif()

find_program(GNOME_LAN_PYTHON NAMES python3)
if(GNOME_LAN_PYTHON)
    target_compile_definitions(gnome_ui PRIVATE GNOME_LAN_PYTHON="${GNOME_LAN_PYTHON}")
endif()
configure_file(../application/lan.py anycubic-lan.py COPYONLY)
install(FILES ../application/lan.py DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME anycubic-lan.py)
