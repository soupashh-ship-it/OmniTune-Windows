add_executable(scroll_test scroll_test.cpp)
target_link_libraries(scroll_test PRIVATE ot_ui)
add_test(NAME scroll_test COMMAND scroll_test)
