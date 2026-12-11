add_executable(radio_test radio_test.cpp)
target_link_libraries(radio_test PRIVATE ot_audio)
target_include_directories(radio_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME radio_test COMMAND radio_test)
