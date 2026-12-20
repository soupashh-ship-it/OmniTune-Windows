add_executable(wave2a_test wave2a_test.cpp)
target_include_directories(wave2a_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(wave2a_test PRIVATE ot_core ot_audio ot_ui ot_options)
add_test(NAME wave2a_test COMMAND wave2a_test)
