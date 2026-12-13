add_library(ot_winshell STATIC
    WinShell.cpp
    Tray.cpp
    Smtc.cpp
    SongNotification.cpp
    SongNotifier.cpp
)
target_include_directories(ot_winshell PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ot_winshell PUBLIC ot_gfx ot_core ot_setup windowsapp dwmapi shlwapi shcore propsys ole32 shell32 uxtheme)
