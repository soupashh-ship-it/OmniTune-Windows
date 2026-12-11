add_executable(mp4_test mp4_test.cpp)
target_link_libraries(mp4_test PRIVATE ot_audio)
target_include_directories(mp4_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(mp4_test PRIVATE
    OT_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")
add_test(NAME mp4_test COMMAND mp4_test)
