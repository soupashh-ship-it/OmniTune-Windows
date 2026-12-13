add_library(ot_spotify STATIC
    SpotifyApi.cpp
    SpotifyAuth.cpp
    SpotifyHashRegistry.cpp
    SpotifyPlaylistTree.cpp
    SpotifySession.cpp
    SpotifySocial.cpp
)
target_link_libraries(ot_spotify PUBLIC ot_catalog ot_core PRIVATE bcrypt)
target_include_directories(ot_spotify PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
