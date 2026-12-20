add_executable(wave2c_test wave2c_test.cpp)
target_link_libraries(wave2c_test PRIVATE ot_core ot_lyrics ot_ui ot_options)
add_test(NAME wave2c_test COMMAND wave2c_test)
