add_executable(wave2b_test wave2b_test.cpp)
target_include_directories(wave2b_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wave2b_test PRIVATE ot_core ot_ui ot_options)
add_test(NAME wave2b_test COMMAND wave2b_test)
