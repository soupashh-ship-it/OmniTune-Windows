add_executable(transcoder_test transcoder_test.cpp)
target_link_libraries(transcoder_test PRIVATE ot_audio)
target_include_directories(transcoder_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME transcoder_test COMMAND transcoder_test)
