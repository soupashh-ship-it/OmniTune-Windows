add_library(ot_gfx STATIC
    Acrylic.cpp
    CoverImageCache.cpp
    Device.cpp
    EmbeddedFonts.cpp
    FrameClock.cpp
    JpegCover.cpp
    Theme.cpp
    TextShape.cpp
    Text.cpp
    Renderer.cpp
    Window.cpp
)
target_link_libraries(ot_gfx PRIVATE ot_core)
target_include_directories(ot_gfx PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ot_gfx PUBLIC d2d1 d3d11 dxgi dcomp dwrite windowscodecs dwmapi wtsapi32 iphlpapi dxguid)
