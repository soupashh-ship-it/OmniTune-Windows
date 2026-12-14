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

# A test-only setup binary routes registry and known-folder writes into a per-test temp root.
add_executable(OmniTuneSetupTest WIN32 ../../src/setup/SetupMain.cpp ../../src/setup/SetupWizard.cpp
               ../../src/app/OmniTuneVersion.rc)
ot_add_embedded_assets(OmniTuneSetupTest)
target_compile_definitions(OmniTuneSetupTest PRIVATE OT_SETUP_TESTING=1)
target_link_libraries(OmniTuneSetupTest PRIVATE ot_setup ot_gfx ot_core shell32 ole32 advapi32)

add_executable(setup_e2e_test setup_e2e_test.cpp)
target_link_libraries(setup_e2e_test PRIVATE ot_setup ot_miniz bcrypt advapi32)
target_include_directories(setup_e2e_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_dependencies(setup_e2e_test OmniTune OmniTuneSetupTest)
add_test(NAME setup_e2e_test COMMAND setup_e2e_test "$<TARGET_FILE:OmniTune>" "$<TARGET_FILE:OmniTuneSetupTest>")
