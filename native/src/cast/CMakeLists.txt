add_library(ot_cast STATIC
    CastProtocol.cpp
    CastDiscovery.cpp
    CastMediaServer.cpp
    CastRenderer.cpp
)
target_link_libraries(ot_cast PUBLIC ot_core ot_catalog ot_audio PRIVATE ot_remote ws2_32 iphlpapi secur32 crypt32 xmllite shlwapi winhttp mfuuid mfplat mfreadwrite)
target_include_directories(ot_cast PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
