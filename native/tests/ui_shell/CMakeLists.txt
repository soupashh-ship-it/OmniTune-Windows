add_executable(ui_shell_test ui_shell_test.cpp)
target_link_libraries(ui_shell_test PRIVATE ot_ui)
target_include_directories(ui_shell_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME ui_shell_test COMMAND ui_shell_test)
