add_executable(pagetx_test pagetx_test.cpp)
target_link_libraries(pagetx_test PRIVATE ot_ui)
add_test(NAME pagetx_test COMMAND pagetx_test)
