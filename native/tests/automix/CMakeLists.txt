add_executable(automix_test automix_test.cpp)
target_link_libraries(automix_test PRIVATE ot_audio)
target_include_directories(automix_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME automix_test COMMAND automix_test)
