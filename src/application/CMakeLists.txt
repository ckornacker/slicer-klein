# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
find_package(LibXml2 REQUIRED)
find_package(Intl REQUIRED)
pkg_check_modules(ARCHIVE REQUIRED IMPORTED_TARGET GLOBAL libarchive)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET pangocairo)

# Pin the geometry kernel. Offline builds can set FETCHCONTENT_SOURCE_DIR_MANIFOLD.
include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
set(MANIFOLD_TEST OFF)
set(MANIFOLD_CROSS_SECTION OFF)
set(MANIFOLD_STRICT OFF)
set(MANIFOLD_DOWNLOADS OFF)
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(manifold
    URL https://codeload.github.com/elalish/manifold/tar.gz/refs/tags/v3.3.2
    URL_HASH SHA256=92a37034c407156f71446f9ca03bd4487adeb1b8246a03d1c047b859b1b9d211
)
FetchContent_MakeAvailable(manifold)
# Build the linked library without installing the upstream SDK into the user prefix.
set_property(DIRECTORY "${manifold_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

if(KLEIN_STEP)
    find_path(GMSH_INCLUDE_DIR gmsh.h REQUIRED)
    find_library(GMSH_LIBRARY gmsh REQUIRED)
    add_executable(slicer-klein-step Step.cpp)
    target_include_directories(slicer-klein-step PRIVATE ${GMSH_INCLUDE_DIR})
    target_link_libraries(slicer-klein-step PRIVATE ${GMSH_LIBRARY})
    set_target_properties(slicer-klein-step PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
    option(GNOME_BUNDLE_GMSH "Install a private copy of the selected Gmsh shared library" OFF)
    if(GNOME_BUNDLE_GMSH)
        get_filename_component(GMSH_REAL_LIBRARY "${GMSH_LIBRARY}" REALPATH)
        install(FILES "${GMSH_REAL_LIBRARY}" DESTINATION ${CMAKE_INSTALL_LIBDIR}/slicer-klein)
        set_target_properties(slicer-klein-step PROPERTIES INSTALL_RPATH_USE_LINK_PATH FALSE
            INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}/slicer-klein")
    endif()
    install(TARGETS slicer-klein-step RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

add_library(slicer_application
    AtomicFile.cpp AtomicFile.hpp Process.cpp Process.hpp
    Anycubic.hpp Controller.hpp Controller.cpp Workspace.cpp Workspace.hpp
    Geometry.cpp Geometry.hpp Solids.hpp Design.cpp Design.hpp Import.cpp
    ProjectFile.cpp
    Profiles.cpp Profiles.hpp
    Slicing.cpp Slicing.hpp
)
target_include_directories(slicer_application PUBLIC ${PROJECT_SOURCE_DIR}/src)
if(NOT KLEIN_USE_SYSTEM_DEPS)
    set_source_files_properties(Geometry.cpp PROPERTIES COMPILE_DEFINITIONS NANOSVG_IMPLEMENTATION)
endif()
# Some Apple libc++ versions only implement integer from_chars.
include(CheckCXXSourceCompiles)
check_cxx_source_compiles([=[
    #include <charconv>
    int main() {
        const char text[] = "0.4";
        float value;
        return std::from_chars(text, text + 3, value).ptr != text + 3;
    }
]=] KLEIN_FLOAT_FROM_CHARS)
if(NOT KLEIN_FLOAT_FROM_CHARS)
    target_compile_definitions(slicer_application PRIVATE KLEIN_USE_ASCII_STRTOD)
endif()
if(APPLE)
    find_program(KLEIN_TIMEOUT gtimeout REQUIRED)
    target_sources(slicer_application PRIVATE AnycubicMac.cpp)
    target_link_libraries(slicer_application PRIVATE "-framework CoreFoundation")
    target_compile_definitions(slicer_application PRIVATE KLEIN_TIMEOUT="${KLEIN_TIMEOUT}" PUBLIC KLEIN_OPTIONAL_SLICE_REPORT)
else()
    target_compile_definitions(slicer_application PRIVATE KLEIN_TIMEOUT="/usr/bin/timeout")
endif()
if(APPLE OR WIN32)
    target_compile_definitions(slicer_application PUBLIC KLEIN_NO_STEP)
endif()
target_link_libraries(slicer_application PUBLIC Eigen3::Eigen Intl::Intl
    PRIVATE LibXml2::LibXml2 PkgConfig::ARCHIVE PkgConfig::GIO PkgConfig::CAIRO
            NanoSVG::nanosvg nlohmann_json::nlohmann_json manifold)
target_compile_options(slicer_application PRIVATE -Wall -Wextra)
# Follow one component with G_MESSAGES_DEBUG=slicer-klein.
target_compile_definitions(slicer_application PRIVATE G_LOG_DOMAIN="${GETTEXT_PACKAGE}")

add_subdirectory(lan)
