add_executable(app_cli_test app_cli_test.cpp)
target_include_directories(app_cli_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_dependencies(app_cli_test OmniTune)
add_test(NAME app_cli_test COMMAND app_cli_test "$<TARGET_FILE:OmniTune>")
