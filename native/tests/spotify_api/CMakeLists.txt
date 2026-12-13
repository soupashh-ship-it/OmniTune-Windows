add_executable(spotify_api_test spotify_api_test.cpp)
target_link_libraries(spotify_api_test PRIVATE ot_spotify)
target_include_directories(spotify_api_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME spotify_api_test COMMAND spotify_api_test)
