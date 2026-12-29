# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.23)
include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
set(CXXMCP_BUILD_TESTS OFF CACHE BOOL "")
set(CXXMCP_BUILD_SDK OFF CACHE BOOL "")
if(KLEIN_USE_SYSTEM_DEPS)
    set(CXXMCP_USE_SYSTEM_DEPS ON)
endif()
FetchContent_Declare(cxxmcp
    URL https://codeload.github.com/caomengxuan666/cxxmcp/tar.gz/refs/tags/v1.3.0
    URL_HASH SHA256=65b39ec38df1ceb6623d184b761b3f9b1e94cd1101aaee61c7299e062e81dd3d
)
FetchContent_MakeAvailable(cxxmcp)
set_property(DIRECTORY "${cxxmcp_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

pkg_check_modules(MCP_DEPS REQUIRED IMPORTED_TARGET gio-2.0 cairo)
add_library(klein_automation STATIC Catalog.cpp Commands.cpp Render.cpp Session.cpp Connection.cpp)
target_link_libraries(klein_automation PUBLIC slicer_application PRIVATE PkgConfig::MCP_DEPS nlohmann_json::nlohmann_json)
target_compile_options(klein_automation PRIVATE -Wall -Wextra)

target_compile_definitions(gnome_ui PUBLIC KLEIN_MCP)
target_link_libraries(gnome_ui PUBLIC klein_automation)

# The bundled SDK and application can use different versions of nlohmann JSON.
# Only serialized messages cross the boundary in Connection.hpp.
add_executable(slicer-klein-mcp Server.cpp)
target_link_libraries(slicer-klein-mcp PRIVATE cxxmcp::protocol klein_automation PkgConfig::MCP_DEPS)
target_compile_options(slicer-klein-mcp PRIVATE -Wall -Wextra)
if(KLEIN_STEP)
    add_dependencies(slicer-klein-mcp slicer-klein-step)
endif()
# A targeted desktop build must also produce its installed companion.
add_dependencies(slicer-klein slicer-klein-mcp)
if(NOT (APPLE AND KLEIN_HOMEBREW))
    install(TARGETS slicer-klein-mcp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES "${PROJECT_SOURCE_DIR}/docs/mcp.md" DESTINATION ${CMAKE_INSTALL_DOCDIR})
