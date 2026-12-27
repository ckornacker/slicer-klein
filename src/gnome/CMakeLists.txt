find_package(PkgConfig REQUIRED)
pkg_check_modules(GNOME REQUIRED IMPORTED_TARGET gtk4>=4.14 libadwaita-1>=1.8 epoxy)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
set(ASSETS "${CMAKE_CURRENT_BINARY_DIR}/resources.c")
add_custom_command(OUTPUT "${ASSETS}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source --target=${ASSETS} resources.xml
    DEPENDS resources.xml Window.ui ../../resources/images/AnycubicSlicer.png
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
add_library(gnome_ui OBJECT Window.cpp Window.hpp Forms.hpp Printers.cpp LanClient.hpp LanClient.cpp Editor.cpp Files.cpp Presets.cpp Preview.cpp Guides.cpp Viewport.cpp Viewport.hpp Settings.cpp Viewer.cpp "${ASSETS}")
target_link_libraries(gnome_ui PUBLIC slicer_application PkgConfig::GNOME)
target_include_directories(gnome_ui SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/deps_src)
target_compile_options(gnome_ui PRIVATE -Wall -Wextra)
add_executable(anycubic-gnome Main.cpp)
target_link_libraries(anycubic-gnome PRIVATE gnome_ui)
add_custom_command(TARGET anycubic-gnome POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:anycubic-step> $<TARGET_FILE_DIR:anycubic-gnome> VERBATIM)
target_compile_options(anycubic-gnome PRIVATE -Wall -Wextra)
install(TARGETS anycubic-gnome RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES io.github.anycubic.Slicer.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${PROJECT_SOURCE_DIR}/resources/images/AnycubicSlicer.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/128x128/apps RENAME io.github.anycubic.Slicer.png)

find_program(GNOME_LAN_PYTHON NAMES python3)
if(GNOME_LAN_PYTHON)
    target_compile_definitions(gnome_ui PRIVATE GNOME_LAN_PYTHON="${GNOME_LAN_PYTHON}")
endif()
configure_file(../application/lan.py anycubic-lan.py COPYONLY)
install(FILES ../application/lan.py DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME anycubic-lan.py)
