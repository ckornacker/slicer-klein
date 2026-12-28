# SPDX-FileCopyrightText: 2026 Christian Kornacker and Slicer Klein contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(OUTPUT shapes.zip saved.3mf
    COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/MakeFixtures.py" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS MakeFixtures.py data/20mm_cube.obj VERBATIM)
# Keep the tests separate from bin/ to exercise imports without the optional converter.
add_custom_target(gnome_fixtures DEPENDS shapes.zip saved.3mf)

add_executable(gnome_tests WorkspaceTests.cpp DesignTests.cpp LanTests.cpp)
target_link_libraries(gnome_tests PRIVATE slicer_application klein_lan)
if(KLEIN_USE_SYSTEM_DEPS)
    find_package(Catch2 3 CONFIG REQUIRED)
    target_link_libraries(gnome_tests PRIVATE Catch2::Catch2)
    target_compile_definitions(gnome_tests PRIVATE KLEIN_CATCH2_V3)
else()
    target_include_directories(gnome_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
target_compile_definitions(gnome_tests PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data" FIXTURE_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(gnome_tests gnome_fixtures)
add_test(NAME gnome-workspace COMMAND gnome_tests "~[installed]~[lan]")
add_test(NAME gnome-kobra COMMAND gnome_tests "[installed]")
set_tests_properties(gnome-kobra PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)

add_executable(gnome_ui_tests UITests.cpp MockPrinter.cpp)
target_link_libraries(gnome_ui_tests PRIVATE gnome_ui)
target_compile_definitions(gnome_ui_tests PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
function(add_ui_test name timeout)
    add_test(NAME ${name} COMMAND gnome_ui_tests)
    # Weston kiosk mode only renders the foreground window on each display.
    set_tests_properties(${name} PROPERTIES TIMEOUT ${timeout} SKIP_RETURN_CODE 77 RESOURCE_LOCK wayland_display
        ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en;${ARGN}")
endfunction()
add_ui_test(gnome-ui 300)
add_ui_test(gnome-open 45 SLICER_TEST_OPEN=1)
add_ui_test(gnome-lifecycle 45 SLICER_TEST_LIFECYCLE=1)
add_ui_test(gnome-monitor 65 SLICER_TEST_MONITOR=1)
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
    add_test(NAME mcp-project COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>")
    set_tests_properties(mcp-stdio mcp-project PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    add_test(NAME gnome-mcp-ipc COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>" --ipc)
    set_tests_properties(gnome-mcp-ipc PROPERTIES TIMEOUT 25)
    add_ui_test(gnome-mcp 100 SLICER_TEST_MCP=1)
    add_ui_test(gnome-mcp-print 65 SLICER_TEST_MCP=1 SLICER_TEST_UNATTENDED=1)
endif()

if(KLEIN_MCP)
    # Not a test. scripts/update-screenshots.sh builds and runs it.
    add_executable(screenshots EXCLUDE_FROM_ALL Screenshots.cpp MockPrinter.cpp)
    target_link_libraries(screenshots PRIVATE gnome_ui)
    target_compile_definitions(screenshots PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
endif()
