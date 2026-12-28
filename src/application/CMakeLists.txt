find_package(LibXml2 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ARCHIVE REQUIRED IMPORTED_TARGET libarchive)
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
    URL https://files.pythonhosted.org/packages/81/9b/bad1005d27feec334705488ff4400898a46c4ae7bd75fbd141eea62caf95/manifold3d-3.3.2.tar.gz
    URL_HASH SHA256=2e947ab95f40785aa5586b0ee6ad6c4948f6912c44455a8e0520da679905bcdb
)
FetchContent_MakeAvailable(manifold)
# Build the linked library without installing the upstream SDK into the user prefix.
set_property(DIRECTORY "${manifold_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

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

add_library(slicer_application
    Workspace.cpp Workspace.hpp
    Geometry.cpp Geometry.hpp Solids.hpp Design.cpp Design.hpp Import.cpp
    ProjectFile.cpp
    Profiles.cpp Profiles.hpp
    Slicing.cpp Slicing.hpp
)
add_dependencies(slicer_application slicer-klein-step)

target_compile_features(slicer_application PUBLIC cxx_std_17)
target_include_directories(slicer_application PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(slicer_application SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/deps_src/eigen
    PRIVATE ${PROJECT_SOURCE_DIR}/deps_src)
target_link_libraries(slicer_application PRIVATE LibXml2::LibXml2 PkgConfig::ARCHIVE PkgConfig::GIO PkgConfig::CAIRO manifold)
target_compile_options(slicer_application PRIVATE -Wall -Wextra)
