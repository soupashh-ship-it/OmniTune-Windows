add_executable(textedit_test textedit_test.cpp)
target_link_libraries(textedit_test PRIVATE ot_ui)
add_test(NAME textedit_test COMMAND textedit_test)
