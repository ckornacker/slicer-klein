# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
pkg_check_modules(LAN REQUIRED IMPORTED_TARGET gio-unix-2.0>=2.78 libsoup-3.0 libmosquitto>=2.0 openssl>=3.0)
find_package(Threads REQUIRED)
add_library(klein_lan STATIC PrinterService.cpp Protocol.cpp Network.cpp Print.cpp Monitor.cpp)
target_include_directories(klein_lan PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(klein_lan PUBLIC PkgConfig::LAN Threads::Threads nlohmann_json::nlohmann_json)
if(APPLE AND KLEIN_HOMEBREW)
    # Homebrew's mosquitto.h includes cjson/cJSON.h without exporting its include path.
    pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)
    target_link_libraries(klein_lan PUBLIC PkgConfig::CJSON)
endif()
target_compile_options(klein_lan PRIVATE -Wall -Wextra)

# A local SDK may provide libmosquitto only inside the build tree.
option(GNOME_BUNDLE_MOSQUITTO "Install a private copy of the MQTT client library" OFF)
if(GNOME_BUNDLE_MOSQUITTO)
    find_library(MOSQUITTO_RUNTIME NAMES libmosquitto.so.1 HINTS ${LAN_LIBRARY_DIRS} REQUIRED)
    file(REAL_PATH "${MOSQUITTO_RUNTIME}" MOSQUITTO_REAL_LIBRARY)
    install(FILES "${MOSQUITTO_REAL_LIBRARY}" DESTINATION ${CMAKE_INSTALL_LIBDIR}/slicer-klein RENAME libmosquitto.so.1)
endif()
