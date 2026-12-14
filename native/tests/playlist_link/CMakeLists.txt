add_executable(playlist_link_test playlist_link_test.cpp)
target_link_libraries(playlist_link_test PRIVATE ot_core)
target_include_directories(playlist_link_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME playlist_link_test COMMAND playlist_link_test)
