add_executable(cast_test cast_test.cpp)
target_link_libraries(cast_test PRIVATE ot_cast ot_core ws2_32)
target_include_directories(cast_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME cast_test COMMAND cast_test)
