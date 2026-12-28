cmake_minimum_required(VERSION 3.21)
project(SlicerKlein
    DESCRIPTION "A native GNOME slicer for Anycubic 3D printers"
    LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)
find_package(PkgConfig REQUIRED)
find_program(GNOME_LAN_PYTHON NAMES python3)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")

option(KLEIN_MCP "Build the local MCP server and desktop sharing" OFF)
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
