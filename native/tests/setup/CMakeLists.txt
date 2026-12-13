add_executable(setup_test setup_test.cpp)
target_link_libraries(setup_test PRIVATE ot_core)
target_include_directories(setup_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME setup_test COMMAND setup_test)

add_executable(setup_payload_test setup_payload_test.cpp)
target_link_libraries(setup_payload_test PRIVATE ot_setup ot_miniz bcrypt)
target_include_directories(setup_payload_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME setup_payload_test COMMAND setup_payload_test)

add_executable(setup_install_test setup_install_test.cpp)
target_link_libraries(setup_install_test PRIVATE ot_setup)
target_include_directories(setup_install_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME setup_install_test COMMAND setup_install_test)

add_executable(setup_cli_test setup_cli_test.cpp)
target_include_directories(setup_cli_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_dependencies(setup_cli_test OmniTuneSetup)
add_test(NAME setup_cli_test COMMAND setup_cli_test "$<TARGET_FILE:OmniTuneSetup>")

add_executable(setup_registration_test setup_registration_test.cpp)
target_link_libraries(setup_registration_test PRIVATE ot_setup advapi32 ole32 propsys)
target_include_directories(setup_registration_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME setup_registration_test COMMAND setup_registration_test)

add_executable(setup_process_test setup_process_test.cpp)
target_link_libraries(setup_process_test PRIVATE ot_setup ot_core)
target_include_directories(setup_process_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME setup_process_test COMMAND setup_process_test)
