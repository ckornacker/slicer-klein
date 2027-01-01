# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
pkg_check_modules(GNOME REQUIRED IMPORTED_TARGET gtk4>=4.14 libadwaita-1>=1.8 epoxy)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
set(ASSETS "${CMAKE_CURRENT_BINARY_DIR}/resources.c")
add_custom_command(OUTPUT "${ASSETS}"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source --target=${ASSETS}
        --sourcedir "${CMAKE_CURRENT_SOURCE_DIR}" --sourcedir "${PROJECT_SOURCE_DIR}/data"
        --dependency-file "${ASSETS}.d" "${CMAKE_CURRENT_SOURCE_DIR}/slicer-klein.gresource.xml"
    DEPENDS slicer-klein.gresource.xml DEPFILE "${ASSETS}.d" VERBATIM)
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
if(KLEIN_STEP)
    add_dependencies(slicer-klein slicer-klein-step)
endif()
if(GNOME_BUNDLE_MOSQUITTO)
    set_target_properties(slicer-klein PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/slicer-klein")
endif()
target_compile_options(slicer-klein PRIVATE -Wall -Wextra)
target_compile_definitions(gnome_ui PRIVATE G_LOG_DOMAIN="${GETTEXT_PACKAGE}")
target_include_directories(gnome_ui PRIVATE "${PROJECT_BINARY_DIR}")
target_include_directories(slicer-klein PRIVATE "${PROJECT_BINARY_DIR}")
add_dependencies(gnome_ui translations)
if(APPLE)
    target_sources(gnome_ui PRIVATE MacMenus.cpp MacSetup.cpp)
    target_sources(slicer-klein PRIVATE MacPanel.mm)
    set_source_files_properties(MacPanel.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(gnome_ui PUBLIC "-framework AppKit" "-framework UniformTypeIdentifiers")
    include(MacBundle.cmake)
else()
    # Packages build only this target, then install its desktop entry and metadata.
    add_dependencies(slicer-klein desktop-integration)
    install(TARGETS slicer-klein RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
