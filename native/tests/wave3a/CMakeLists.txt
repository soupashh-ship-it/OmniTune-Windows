add_executable(wave3a_test wave3a_test.cpp)
target_link_libraries(wave3a_test PRIVATE ot_core ot_gfx)
add_test(NAME wave3a_test COMMAND wave3a_test)
