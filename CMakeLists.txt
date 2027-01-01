# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(SlicerKlein
    VERSION 0.10.0
    DESCRIPTION "Prepare models for Anycubic 3D printers"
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
find_package(Eigen3 CONFIG REQUIRED)
find_package(nlohmann_json 3.11 CONFIG REQUIRED)

# Link the libraries fetched below without installing their SDKs.
include(FetchContent)
if(APPLE AND KLEIN_HOMEBREW)
    # Homebrew has no NanoSVG formula. Use the same targets as the installed SDK.
    FetchContent_Declare(nanosvg
        URL https://codeload.github.com/memononen/nanosvg/tar.gz/239e102ec2c691f2902e20ace2ed36ee4a35cfe6
        URL_HASH SHA256=2bc68bdb518d7800252042e5cad50a0ab321596f0cbf49ef2a752926329063d2
        EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(nanosvg)
    target_include_directories(nanosvg INTERFACE "$<BUILD_INTERFACE:${nanosvg_SOURCE_DIR}/src>")
    add_library(NanoSVG::nanosvg ALIAS nanosvg)
    add_library(NanoSVG::nanosvgrast ALIAS nanosvgrast)
else()
    find_package(NanoSVG CONFIG REQUIRED)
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
