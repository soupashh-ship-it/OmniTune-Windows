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
