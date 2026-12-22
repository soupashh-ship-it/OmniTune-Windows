add_executable(i18n_test i18n_test.cpp)
target_link_libraries(i18n_test PRIVATE ot_core)
target_include_directories(i18n_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_SOURCE_DIR}/external
)
target_compile_definitions(i18n_test PRIVATE OMNITUNE_REPO_ROOT="${CMAKE_SOURCE_DIR}/..")
add_test(NAME i18n_test COMMAND i18n_test)
