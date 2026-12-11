add_executable(engine_test engine_test.cpp)
target_link_libraries(engine_test PRIVATE ot_audio)
target_include_directories(engine_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_definitions(engine_test PRIVATE
    OT_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")
add_test(NAME engine_test COMMAND engine_test)
