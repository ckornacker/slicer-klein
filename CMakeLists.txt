cmake_minimum_required(VERSION 3.21)
project(SlicerKlein
    DESCRIPTION "A native GNOME slicer for Anycubic 3D printers"
    LANGUAGES C CXX)

include(GNUInstallDirs)
include(CTest)

add_subdirectory(src/application)
add_subdirectory(src/gnome)
if(BUILD_TESTING)
    add_subdirectory(tests/gnome)
endif()

install(FILES LICENSE.txt DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY LICENSES DESTINATION ${CMAKE_INSTALL_DOCDIR})
