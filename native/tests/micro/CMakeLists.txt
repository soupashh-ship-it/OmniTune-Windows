add_executable(micro_test micro_test.cpp)
target_link_libraries(micro_test PRIVATE ot_ui)
add_test(NAME micro_test COMMAND micro_test)
