add_executable(paths_test paths_test.cpp)
target_link_libraries(paths_test PRIVATE ot_core)
target_include_directories(paths_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME paths_test COMMAND paths_test)
