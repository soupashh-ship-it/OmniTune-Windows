add_executable(shortcuts_test shortcuts_test.cpp)
target_link_libraries(shortcuts_test PRIVATE ot_core)
target_include_directories(shortcuts_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME shortcuts_test COMMAND shortcuts_test)
