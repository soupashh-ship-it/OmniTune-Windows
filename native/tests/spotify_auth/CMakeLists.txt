add_executable(spotify_auth_test spotify_auth_test.cpp)
target_link_libraries(spotify_auth_test PRIVATE ot_spotify)
target_include_directories(spotify_auth_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME spotify_auth_test COMMAND spotify_auth_test)
