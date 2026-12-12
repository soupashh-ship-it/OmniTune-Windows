add_executable(dsp_audio_test dsp_audio_test.cpp)
target_link_libraries(dsp_audio_test PRIVATE ot_audio)
target_include_directories(dsp_audio_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME dsp_audio_test COMMAND dsp_audio_test)

add_executable(smartorder_test smartorder_test.cpp)
target_link_libraries(smartorder_test PRIVATE ot_audio)
target_include_directories(smartorder_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME smartorder_test COMMAND smartorder_test)
