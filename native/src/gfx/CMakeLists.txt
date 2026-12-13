add_library(ot_gfx STATIC CoverImageCache.cpp EmbeddedFonts.cpp FrameClock.cpp JpegCover.cpp Theme.cpp Renderer.cpp Window.cpp)
target_link_libraries(ot_gfx PRIVATE ot_core)
target_include_directories(ot_gfx PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ot_gfx PUBLIC d2d1 d3d11 dxgi dwrite windowscodecs dwmapi)
