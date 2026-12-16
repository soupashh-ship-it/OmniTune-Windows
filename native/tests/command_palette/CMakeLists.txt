add_executable(command_palette_test
    command_palette_test.cpp
    ${CMAKE_SOURCE_DIR}/src/app/CommandPalette.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Commands.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Shortcuts.cpp
    ${CMAKE_SOURCE_DIR}/src/app/Autostart.cpp
)
ot_add_embedded_assets(command_palette_test)
target_link_libraries(command_palette_test PRIVATE ot_ui ot_gfx ot_core ot_ytmusic ole32 shlwapi)
target_include_directories(command_palette_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME command_palette_test COMMAND command_palette_test)
