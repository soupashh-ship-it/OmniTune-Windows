add_executable(fmp4index_test fmp4index_test.cpp)
target_link_libraries(fmp4index_test PRIVATE ot_audio)
target_include_directories(fmp4index_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME fmp4index_test COMMAND fmp4index_test)
