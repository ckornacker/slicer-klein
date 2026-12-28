add_executable(gnome_tests WorkspaceTests.cpp DesignTests.cpp)
target_link_libraries(gnome_tests PRIVATE slicer_application)
add_custom_command(TARGET gnome_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:slicer-klein-step> $<TARGET_FILE_DIR:gnome_tests> VERBATIM)
target_include_directories(gnome_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_compile_definitions(gnome_tests PRIVATE TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/tests/data")
add_test(NAME gnome-workspace COMMAND gnome_tests "~[installed]")
add_executable(gnome_ui_tests UITests.cpp)
target_link_libraries(gnome_ui_tests PRIVATE gnome_ui)
target_compile_definitions(gnome_ui_tests PRIVATE TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/tests/data")
add_test(NAME gnome-kobra COMMAND gnome_tests "[installed]")
add_test(NAME gnome-ui COMMAND gnome_ui_tests)
add_test(NAME gnome-plate COMMAND gnome_ui_tests)
set_tests_properties(gnome-plate PROPERTIES TIMEOUT 45 SKIP_RETURN_CODE 77
    ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en;SLICER_TEST_PLATE=1")
set_tests_properties(gnome-kobra gnome-ui PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
set_tests_properties(gnome-ui PROPERTIES ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en")
add_test(NAME gnome-design COMMAND gnome_ui_tests)
set_tests_properties(gnome-design PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77
    ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en;SLICER_TEST_DESIGN=1")
add_test(NAME gnome-locale COMMAND gnome_ui_tests)
set_tests_properties(gnome-locale PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77
    ENVIRONMENT "GSETTINGS_BACKEND=memory;GDK_BACKEND=wayland;LC_ALL=C.UTF-8;LANGUAGE=en;SLICER_TEST_GERMAN=1")

find_program(GNOME_LAN_PYTHON NAMES python3)
if(GNOME_LAN_PYTHON)
    add_test(NAME gnome-lan COMMAND "${GNOME_LAN_PYTHON}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/LanTests.py")
    add_test(NAME gnome-lan-print COMMAND "${GNOME_LAN_PYTHON}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/LanPrintTests.py")
    set_tests_properties(gnome-lan gnome-lan-print PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 35)
endif()
# UI tests cannot access real printers, even if a test activates Start Print.
configure_file(MockPrinter.py slicer-klein-lan.py COPYONLY)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(OUTPUT shapes.zip saved.3mf
    COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/MakeFixtures.py" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS MakeFixtures.py ../data/20mm_cube.obj VERBATIM)
add_custom_target(gnome_fixtures DEPENDS shapes.zip saved.3mf)
add_dependencies(gnome_tests gnome_fixtures)
target_compile_definitions(gnome_tests PRIVATE FIXTURE_DIR="${CMAKE_CURRENT_BINARY_DIR}")
