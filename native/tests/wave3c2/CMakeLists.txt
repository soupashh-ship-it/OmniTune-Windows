add_executable(wave3c2_test wave3c2_test.cpp)
target_link_libraries(wave3c2_test PRIVATE ot_core ot_remote ot_options)
add_test(NAME wave3c2_test COMMAND wave3c2_test)
