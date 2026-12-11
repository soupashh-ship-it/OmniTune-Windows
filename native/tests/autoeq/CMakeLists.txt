add_executable(autoeq_test autoeq_test.cpp)
target_link_libraries(autoeq_test PRIVATE ot_audio)
target_include_directories(autoeq_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME autoeq_test COMMAND autoeq_test)
