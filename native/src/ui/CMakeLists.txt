add_library(ot_ui STATIC
    Shell.cpp
    ShellOverlays.cpp
    ShellRetained.cpp
    Widget.cpp
    Window.cpp
    Acrylic.cpp
    Popups.cpp
    TextEdit.cpp
    TextBox.cpp
    Clipboard.cpp
    TrackTableModel.cpp
    TrackTable.cpp
    LibraryView.cpp
    ShelfTrack.cpp
    CollapsingHeader.cpp
    Layout.cpp
    Controls.cpp
    Canvas.cpp
    Tokens.cpp
    MiniPlacement.cpp
    ../app/MiniLayout.cpp
    ../app/TrackColumns.cpp
    Anim.cpp
    ScrollPhysics.cpp
    Micro.cpp
    MicroPaint.cpp
    PageMotion.cpp
    ../app/HeaderCollapse.cpp
    ../app/CollapsingHeader.cpp
    ../app/PageTransition.cpp
    ../app/CoverGradient.cpp
    ../app/CoverBackdrop.cpp
    ../app/EdgeLight.cpp
    ../app/EdgeLightUi.cpp
)
target_link_libraries(ot_ui PUBLIC ot_gfx ot_lyrics ot_remote ot_options)
target_include_directories(ot_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
