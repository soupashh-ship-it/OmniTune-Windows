add_library(ot_ytmusic STATIC
    Parse.cpp
    Parse.h
    YtMusic.cpp
    YtMusic.h
)

target_link_libraries(ot_ytmusic
    PUBLIC
        ot_options
        ot_catalog
        ot_core
        YoutubeExplode::YoutubeExplode
)

target_include_directories(ot_ytmusic
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)
