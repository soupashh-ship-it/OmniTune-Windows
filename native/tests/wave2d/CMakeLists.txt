add_executable(wave2d_test wave2d_test.cpp)
target_link_libraries(wave2d_test PRIVATE ot_core ot_social ot_cast ot_remote ot_ui ot_options)
add_test(NAME wave2d_test COMMAND wave2d_test)
