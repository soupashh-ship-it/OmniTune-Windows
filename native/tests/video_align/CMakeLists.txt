add_executable(video_align_test video_align_test.cpp)
target_link_libraries(video_align_test PRIVATE ot_video_sync)
target_include_directories(video_align_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME video_align_test COMMAND video_align_test)
