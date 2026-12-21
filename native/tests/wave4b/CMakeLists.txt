add_executable(wave4b_test wave4b_test.cpp)
target_link_libraries(wave4b_test PRIVATE ot_core)
add_test(NAME wave4b_test COMMAND wave4b_test)
