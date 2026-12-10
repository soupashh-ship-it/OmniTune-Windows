add_executable(containers_test containers_test.cpp)
target_link_libraries(containers_test PRIVATE ot_audio)
target_include_directories(containers_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME containers_test COMMAND containers_test)
