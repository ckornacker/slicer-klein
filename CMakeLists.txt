# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(SlicerKlein
    VERSION 0.8.0
    DESCRIPTION "A native GNOME slicer for Anycubic 3D printers"
    LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)
if(APPLE AND KLEIN_HOMEBREW)
    # Find the active Homebrew installation, including keg-only libraries.
    find_program(BREW brew REQUIRED)
    execute_process(COMMAND "${BREW}" --prefix OUTPUT_VARIABLE brew_prefix
        OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${BREW}" --prefix openssl OUTPUT_VARIABLE brew_openssl
        OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    list(PREPEND CMAKE_PREFIX_PATH "${brew_prefix}/opt/gettext" "${brew_prefix}/opt/libarchive"
        "${brew_prefix}/opt/libxml2" "${brew_openssl}" "${brew_prefix}")
endif()
find_package(PkgConfig REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
    enable_language(OBJCXX)
endif()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")

# Identity of the application. src/config.h.in passes these values to C++.
set(APP_ID io.github.ckornacker.SlicerKlein)
set(APP_RESOURCES /io/github/ckornacker/SlicerKlein)
set(GETTEXT_PACKAGE slicer-klein)
find_program(MSGFMT msgfmt REQUIRED)
configure_file(src/config.h.in config.h @ONLY)

option(KLEIN_MCP "Build the local MCP server and desktop sharing" ON)
include(CMakeDependentOption)
cmake_dependent_option(KLEIN_STEP "Build the STEP converter, which needs Gmsh" ON "NOT APPLE;NOT WIN32" OFF)
option(KLEIN_USE_SYSTEM_DEPS "Use installed libraries instead of bundled headers" OFF)
if(KLEIN_USE_SYSTEM_DEPS)
    find_package(Eigen3 CONFIG REQUIRED)
    find_package(NanoSVG CONFIG REQUIRED)
    find_package(nlohmann_json 3.11 CONFIG REQUIRED)
else()
    add_library(Eigen3::Eigen INTERFACE IMPORTED)
    target_include_directories(Eigen3::Eigen INTERFACE "${PROJECT_SOURCE_DIR}/deps_src/eigen")
    add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
    target_include_directories(nlohmann_json::nlohmann_json INTERFACE "${PROJECT_SOURCE_DIR}/deps_src")

    # Each bundled NanoSVG implementation belongs to one translation unit.
    foreach(lib IN ITEMS nanosvg nanosvgrast)
        add_library(NanoSVG::${lib} INTERFACE IMPORTED)
        target_include_directories(NanoSVG::${lib} INTERFACE "${PROJECT_SOURCE_DIR}/deps_src/nanosvg")
    endforeach()
endif()

if(NOT APPLE)
    add_subdirectory(data)
endif()
add_subdirectory(po)
add_subdirectory(src/application)
add_subdirectory(src/gnome)
if(KLEIN_MCP)
    add_subdirectory(src/mcp)
endif()
if(APPLE AND KLEIN_HOMEBREW)
    # Package after both executables have linked. The in-tree binaries stay
    # available to CTest even when the app has been copied to another Mac.
    set(mac_app "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Slicer Klein.app")
    set(companion)
    if(KLEIN_MCP)
        set(companion "-Dserver=$<TARGET_FILE:slicer-klein-mcp>")
    endif()
    add_custom_target(macos-bundle ALL
        COMMAND "${CMAKE_COMMAND}" "-Dsource=$<TARGET_BUNDLE_DIR:slicer-klein>"
            "-Dapp=${mac_app}" "-Dprefix=${brew_prefix}" ${companion}
            -P "${PROJECT_SOURCE_DIR}/scripts/MacBundle.cmake"
        DEPENDS slicer-klein VERBATIM)
    install(DIRECTORY "${mac_app}" DESTINATION . USE_SOURCE_PERMISSIONS)
endif()
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

install(FILES LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY LICENSES DESTINATION ${CMAKE_INSTALL_DOCDIR})
