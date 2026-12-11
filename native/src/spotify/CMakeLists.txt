add_library(ot_spotify STATIC SpotifyAuth.cpp)
target_link_libraries(ot_spotify PUBLIC ot_core PRIVATE bcrypt)
