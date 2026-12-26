add_executable(gnome_tests WorkspaceTests.cpp)
target_link_libraries(gnome_tests PRIVATE slicer_application)
add_custom_command(TARGET gnome_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:anycubic-step> $<TARGET_FILE_DIR:gnome_tests> VERBATIM)
target_include_directories(gnome_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_compile_definitions(gnome_tests PRIVATE TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/tests/data")
add_test(NAME gnome-workspace COMMAND gnome_tests "~[installed]")
add_test(NAME gnome-kobra COMMAND gnome_tests "[installed]")
set_tests_properties(gnome-kobra PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_custom_command(OUTPUT shapes.zip saved.3mf
    COMMAND "${Python3_EXECUTABLE}" -IB "${CMAKE_CURRENT_SOURCE_DIR}/MakeFixtures.py" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS MakeFixtures.py ../data/20mm_cube.obj VERBATIM)
add_custom_target(gnome_fixtures DEPENDS shapes.zip saved.3mf)
add_dependencies(gnome_tests gnome_fixtures)
target_compile_definitions(gnome_tests PRIVATE FIXTURE_DIR="${CMAKE_CURRENT_BINARY_DIR}")
