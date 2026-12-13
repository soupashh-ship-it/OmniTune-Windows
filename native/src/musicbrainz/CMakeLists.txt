add_library(ot_musicbrainz STATIC
    ArtistGenresStore.cpp
    ArtistGenresStore.h
    LbRadio.cpp
    LbRadio.h
    MusicBrainz.cpp
    MusicBrainz.h
    Net.cpp
    Net.h
    Parse.cpp
    Parse.h
)

target_link_libraries(ot_musicbrainz
    PUBLIC
        ot_options
        ot_catalog
        ot_core
        YoutubeExplode::YoutubeExplode
)

target_include_directories(ot_musicbrainz
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..
)
