# Keyboard shortcuts + commands + autostart: compiled straight into the test.
add_executable(shortcuts_test
    shortcuts_test.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Shortcuts.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Commands.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Autostart.cpp
)
target_link_libraries(shortcuts_test PRIVATE ot_ui ot_gfx ot_core)
target_include_directories(shortcuts_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME shortcuts_test COMMAND shortcuts_test)
