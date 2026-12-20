add_executable(wave1a_test wave1a_test.cpp)
target_include_directories(wave1a_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wave1a_test PRIVATE ot_core ot_audio ot_options)
add_test(NAME wave1a_test COMMAND wave1a_test)
