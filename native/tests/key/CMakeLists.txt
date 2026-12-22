add_executable(key_test key_test.cpp)
target_link_libraries(key_test PRIVATE ot_audio)
target_include_directories(key_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME key_test COMMAND key_test)
