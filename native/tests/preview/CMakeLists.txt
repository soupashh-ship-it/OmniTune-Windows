add_executable(preview_test preview_test.cpp)
target_link_libraries(preview_test PRIVATE ot_audio)
target_include_directories(preview_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME preview_test COMMAND preview_test)
