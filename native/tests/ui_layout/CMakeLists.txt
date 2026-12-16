add_executable(ui_layout_test ui_layout_test.cpp)
target_link_libraries(ui_layout_test PRIVATE ot_ui)
add_test(NAME ui_layout_test COMMAND ui_layout_test)
