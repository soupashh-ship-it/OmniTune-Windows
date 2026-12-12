add_executable(playlist_test playlist_test.cpp)
target_link_libraries(playlist_test PRIVATE ot_core)
target_include_directories(playlist_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME playlist_test COMMAND playlist_test)
