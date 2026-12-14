add_executable(rule_lists_test rule_lists_test.cpp)
target_link_libraries(rule_lists_test PRIVATE ot_core)
target_include_directories(rule_lists_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME rule_lists_test COMMAND rule_lists_test)
