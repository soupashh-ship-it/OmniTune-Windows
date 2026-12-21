add_executable(wave3c1_test wave3c1_test.cpp)
target_link_libraries(wave3c1_test PRIVATE ot_core ot_options)
add_test(NAME wave3c1_test COMMAND wave3c1_test)
