add_executable(social_test social_test.cpp)
target_link_libraries(social_test PRIVATE ot_social ot_core ws2_32)
target_include_directories(social_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME social_test COMMAND social_test)
