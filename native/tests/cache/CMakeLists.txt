add_executable(cache_test cache_test.cpp)
target_link_libraries(cache_test PRIVATE ot_audio)
target_include_directories(cache_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME cache_test COMMAND cache_test)
