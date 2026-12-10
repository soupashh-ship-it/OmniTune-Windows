add_executable(ssrf_test ssrf_test.cpp)
target_link_libraries(ssrf_test PRIVATE ot_core ws2_32)
target_include_directories(ssrf_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME ssrf_test COMMAND ssrf_test)
