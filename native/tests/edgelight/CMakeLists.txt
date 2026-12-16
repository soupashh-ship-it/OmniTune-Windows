add_executable(edgelight_test edgelight_test.cpp)
target_link_libraries(edgelight_test PRIVATE ot_ui ot_gfx)
add_test(NAME edgelight_test COMMAND edgelight_test)
