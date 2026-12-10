add_executable(history_test history_test.cpp)
target_link_libraries(history_test PRIVATE ot_core)
target_include_directories(history_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME history_test COMMAND history_test)
