# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(mock_app "${CMAKE_CURRENT_BINARY_DIR}/Test Slicer.app")
set(mock_engine "${mock_app}/Contents/MacOS/Test Engine")
set(mock_profiles "${mock_app}/Contents/Resources/profiles/Anycubic")
set(fixtures shapes.zip mixed.zip saved.3mf assembly.3mf doctype.3mf trailing.3mf bad-index.3mf bad-coordinate.3mf
    hex-coordinate.3mf overflow-coordinate.3mf
    "${mock_engine}" "${mock_app}/Contents/Info.plist"
    "${mock_profiles}/machine/test.json" "${mock_profiles}/process/test.json" "${mock_profiles}/filament/test.json")
add_custom_command(OUTPUT ${fixtures}
    COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/MakeFixtures.py" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS MakeFixtures.py MockEngine.py data/20mm_cube.obj VERBATIM)
# Keep the tests separate from bin/ to exercise imports without the optional converter.
add_custom_target(gnome_fixtures DEPENDS ${fixtures})

add_executable(gnome_tests WorkspaceTests.cpp DesignTests.cpp LanTests.cpp)
target_link_libraries(gnome_tests PRIVATE slicer_application klein_lan PkgConfig::ARCHIVE)
if(KLEIN_USE_SYSTEM_DEPS)
    find_package(Catch2 3 CONFIG REQUIRED)
    target_link_libraries(gnome_tests PRIVATE Catch2::Catch2)
    target_compile_definitions(gnome_tests PRIVATE KLEIN_CATCH2_V3)
else()
    target_include_directories(gnome_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
target_compile_definitions(gnome_tests PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data" FIXTURE_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(gnome_tests gnome_fixtures)
add_test(NAME gnome-workspace COMMAND gnome_tests "~[installed]~[lan]~[engine]")
if(APPLE)
    set(mock_install "ANYCUBIC_ENGINE=${mock_app};ANYCUBIC_PROFILES=")
else()
    set(mock_install "ANYCUBIC_ENGINE=${mock_engine};ANYCUBIC_PROFILES=${mock_profiles}")
endif()
add_test(NAME gnome-engine COMMAND gnome_tests "[engine]")
set_tests_properties(gnome-engine PROPERTIES ENVIRONMENT "${mock_install}" TIMEOUT 30)
add_test(NAME gnome-kobra COMMAND gnome_tests "[installed]")
set_tests_properties(gnome-kobra PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)

add_executable(gnome_ui_tests UITests.cpp MockPrinter.cpp)
target_link_libraries(gnome_ui_tests PRIVATE gnome_ui)
if(APPLE)
    target_sources(gnome_ui_tests PRIVATE MacDesktop.mm ../src/gnome/MacPanel.mm)
    set_source_files_properties(MacDesktop.mm ../src/gnome/MacPanel.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_definitions(gnome_ui_tests PRIVATE KLEIN_TEST_PANEL)
endif()
add_dependencies(gnome_ui_tests gnome_fixtures)
target_compile_definitions(gnome_ui_tests PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
function(add_ui_test name timeout)
    add_test(NAME ${name} COMMAND gnome_ui_tests)
    if(APPLE)
        set_tests_properties(${name} PROPERTIES TIMEOUT ${timeout} SKIP_RETURN_CODE 77 RESOURCE_LOCK macos_display
            ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=macos;LC_ALL=en_US.UTF-8;LANGUAGE=en;${ARGN}")
        if(KLEIN_HOMEBREW)
            # CTest runs the unbundled driver. MacBundle.sh checks the packaged resources.
            set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT "XDG_DATA_DIRS=${brew_prefix}/share")
        endif()
        return()
    endif()
    # Weston kiosk mode only renders the foreground window on each display.
    set_tests_properties(${name} PROPERTIES TIMEOUT ${timeout} SKIP_RETURN_CODE 77 RESOURCE_LOCK wayland_display
        ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en;${ARGN}")
endfunction()
add_ui_test(gnome-smoke 45 SLICER_TEST_SMOKE=1 ${mock_install})
if(APPLE)
    add_ui_test(gnome-menus 45 SLICER_TEST_MENUS=1 ${mock_install})
    set(setup "SLICER_TEST_SETUP=${mock_app}" ANYCUBIC_ENGINE= ANYCUBIC_PROFILES=)
    add_ui_test(gnome-first-launch 45 ${setup})
    add_ui_test(gnome-first-launch-de 45 ${setup} SLICER_TEST_GERMAN=1)
endif()
add_ui_test(gnome-ui 300)
add_ui_test(gnome-open 45 SLICER_TEST_OPEN=1)
add_ui_test(gnome-lifecycle 45 SLICER_TEST_LIFECYCLE=1)
add_ui_test(gnome-monitor 65 SLICER_TEST_MONITOR=1)
add_ui_test(gnome-monitor-no-video 45 SLICER_TEST_MONITOR=1 SLICER_TEST_NO_VIDEO=1 GTK_MEDIA=none ${mock_install})
add_ui_test(gnome-monitor-ui 45 SLICER_TEST_MONITOR_UI=1 GTK_A11Y=test)
add_ui_test(gnome-plate 45 SLICER_TEST_PLATE=1)
add_ui_test(gnome-printers 45 SLICER_TEST_PRINTERS=1)
add_ui_test(gnome-design 90 SLICER_TEST_DESIGN=1)
add_ui_test(gnome-locale 30 SLICER_TEST_GERMAN=1)

# Only this test executable accepts loopback. It cannot discover or contact LAN hosts.
add_executable(lan_loopback LanLoopback.cpp)
target_link_libraries(lan_loopback PRIVATE klein_lan)
find_program(OPENSSL_TOOL openssl REQUIRED)
add_test(NAME gnome-lan COMMAND gnome_tests "[lan]")
add_test(NAME gnome-lan-print COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/LanPrintTests.py"
    "$<TARGET_FILE:lan_loopback>" "${OPENSSL_TOOL}")
set_tests_properties(gnome-lan gnome-lan-print PROPERTIES TIMEOUT 150)

if(KLEIN_MCP)
    add_test(NAME mcp-stdio COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>" --protocol)
    add_test(NAME mcp-files COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>" --files)
    set_tests_properties(mcp-files PROPERTIES ENVIRONMENT "${mock_install}" TIMEOUT 30)
    add_test(NAME mcp-project COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>")
    set_tests_properties(mcp-stdio mcp-project PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    add_test(NAME gnome-mcp-ipc COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>" --ipc)
    set_tests_properties(gnome-mcp-ipc PROPERTIES TIMEOUT 25)
    # Keep the folder chooser in the test process and the isolated Wayland session.
    add_ui_test(gnome-mcp 100 SLICER_TEST_MCP=1 GDK_DEBUG=no-portals GIO_USE_VFS=local GIO_USE_VOLUME_MONITOR=unix)
    add_ui_test(gnome-mcp-print 65 SLICER_TEST_MCP=1 SLICER_TEST_UNATTENDED=1)
endif()
