# Keep test executables and their mock LAN helper away from the real printer helper.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
configure_file(MockPrinter.py slicer-klein-lan.py COPYONLY)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(OUTPUT shapes.zip saved.3mf
    COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/MakeFixtures.py" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS MakeFixtures.py data/20mm_cube.obj VERBATIM)
add_custom_command(OUTPUT slicer-klein-step
    COMMAND ${CMAKE_COMMAND} -E create_symlink "$<TARGET_FILE:slicer-klein-step>" "${CMAKE_CURRENT_BINARY_DIR}/slicer-klein-step"
    DEPENDS slicer-klein-step VERBATIM)
add_custom_target(gnome_fixtures DEPENDS shapes.zip saved.3mf "${CMAKE_CURRENT_BINARY_DIR}/slicer-klein-step")

add_executable(gnome_tests WorkspaceTests.cpp DesignTests.cpp)
target_link_libraries(gnome_tests PRIVATE slicer_application)
target_include_directories(gnome_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(gnome_tests PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data" FIXTURE_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_dependencies(gnome_tests gnome_fixtures)
add_test(NAME gnome-workspace COMMAND gnome_tests "~[installed]")
add_test(NAME gnome-kobra COMMAND gnome_tests "[installed]")
set_tests_properties(gnome-kobra PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)

add_executable(gnome_ui_tests UITests.cpp)
target_link_libraries(gnome_ui_tests PRIVATE gnome_ui)
target_compile_definitions(gnome_ui_tests PRIVATE TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
function(add_ui_test name timeout)
    add_test(NAME ${name} COMMAND gnome_ui_tests)
    # Weston kiosk mode only renders the foreground window on each display.
    set_tests_properties(${name} PROPERTIES TIMEOUT ${timeout} SKIP_RETURN_CODE 77 RESOURCE_LOCK wayland_display
        ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en;${ARGN}")
endfunction()
add_ui_test(gnome-ui 150)
add_ui_test(gnome-plate 45 SLICER_TEST_PLATE=1)
add_ui_test(gnome-design 90 SLICER_TEST_DESIGN=1)
add_ui_test(gnome-locale 30 SLICER_TEST_GERMAN=1)

if(GNOME_LAN_PYTHON)
    add_test(NAME gnome-lan COMMAND "${GNOME_LAN_PYTHON}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/LanTests.py")
    add_test(NAME gnome-lan-print COMMAND "${GNOME_LAN_PYTHON}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/LanPrintTests.py")
    set_tests_properties(gnome-lan gnome-lan-print PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 35)
endif()

if(KLEIN_MCP)
    target_include_directories(gnome_ui_tests SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/deps_src")
    add_test(NAME mcp-stdio COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>" --protocol)
    add_test(NAME mcp-project COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>")
    set_tests_properties(mcp-stdio mcp-project PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    add_test(NAME gnome-mcp-ipc COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/McpTests.py"
        "$<TARGET_FILE:slicer-klein-mcp>" --ipc)
    set_tests_properties(gnome-mcp-ipc PROPERTIES TIMEOUT 25)
    add_ui_test(gnome-mcp 100 SLICER_TEST_MCP=1)
endif()
