add_executable(wave1c_test wave1c_test.cpp)
target_include_directories(wave1c_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wave1c_test PRIVATE ot_core ot_audio ot_options)
add_test(NAME wave1c_test COMMAND wave1c_test)
