add_library(ot_lyrics STATIC LyricsLanguage.cpp LyricsSync.cpp LyricsLrc.cpp)
target_link_libraries(ot_lyrics PUBLIC ot_core ot_options PRIVATE elscore)
