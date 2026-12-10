add_executable(setup_test setup_test.cpp)
target_link_libraries(setup_test PRIVATE ot_core)
target_include_directories(setup_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME setup_test COMMAND setup_test)
