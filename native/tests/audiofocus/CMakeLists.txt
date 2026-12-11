add_executable(audiofocus_test audiofocus_test.cpp)
target_link_libraries(audiofocus_test PRIVATE ot_audio)
target_include_directories(audiofocus_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME audiofocus_test COMMAND audiofocus_test)
