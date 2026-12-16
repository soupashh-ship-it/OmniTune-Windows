add_executable(uiport_test uiport_test.cpp)
target_link_libraries(uiport_test PRIVATE ot_ui)
add_test(NAME uiport_test COMMAND uiport_test)
