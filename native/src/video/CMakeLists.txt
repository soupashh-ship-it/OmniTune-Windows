add_library(ot_video_sync STATIC VideoSync.cpp)
target_link_libraries(ot_video_sync PUBLIC ot_options)

add_library(ot_video STATIC
    FrameScheduler.cpp
    OfficialVideo.cpp
    VideoByteStream.cpp
    VideoDecoder.cpp
    VideoPlayer.cpp
    VideoStreams.cpp
)
target_include_directories(ot_video PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ot_video
    PUBLIC ot_video_sync ot_core ot_gfx ot_audio ot_ytmusic
    PRIVATE YoutubeExplode::YoutubeExplode mfplat mfreadwrite mfuuid propsys d3d11 dxgi ole32
)
