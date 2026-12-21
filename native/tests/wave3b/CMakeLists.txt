add_executable(wave3b_test wave3b_test.cpp)
target_link_libraries(wave3b_test PRIVATE ot_core ot_ui ot_options)
add_test(NAME wave3b_test COMMAND wave3b_test)
