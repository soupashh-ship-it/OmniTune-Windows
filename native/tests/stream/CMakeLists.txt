add_executable(stream_test stream_test.cpp)
target_link_libraries(stream_test PRIVATE ot_audio YoutubeExplode::YoutubeExplode)
target_include_directories(stream_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME stream_test COMMAND stream_test)
