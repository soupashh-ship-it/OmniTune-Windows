add_executable(dsp_test dsp_test.cpp)
target_link_libraries(dsp_test PRIVATE ot_audio)
target_include_directories(dsp_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME dsp_test COMMAND dsp_test)
