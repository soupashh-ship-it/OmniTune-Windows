add_executable(wave4a_test wave4a_test.cpp)
target_link_libraries(wave4a_test PRIVATE ot_core ot_audio ot_remote)
add_test(NAME wave4a_test COMMAND wave4a_test)
