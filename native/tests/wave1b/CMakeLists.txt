add_executable(wave1b_test wave1b_test.cpp)
target_include_directories(wave1b_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wave1b_test PRIVATE ot_core ot_audio ot_miniz ot_options)
add_test(NAME wave1b_test COMMAND wave1b_test)
