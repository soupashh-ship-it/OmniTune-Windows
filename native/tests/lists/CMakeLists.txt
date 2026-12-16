add_executable(lists_test lists_test.cpp)
target_link_libraries(lists_test PRIVATE ot_ui)
add_test(NAME lists_test COMMAND lists_test)
