cmake_minimum_required(VERSION 3.21)
project(SlicerKlein
    DESCRIPTION "A native GNOME slicer for Anycubic 3D printers"
    LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)
find_package(PkgConfig REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")

option(KLEIN_MCP "Build the local MCP server and desktop sharing" ON)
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

add_subdirectory(src/application)
add_subdirectory(src/gnome)
if(KLEIN_MCP)
    add_subdirectory(src/mcp)
endif()
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

install(FILES LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY LICENSES DESTINATION ${CMAKE_INSTALL_DOCDIR})
