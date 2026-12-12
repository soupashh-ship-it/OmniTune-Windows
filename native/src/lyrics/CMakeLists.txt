add_library(ot_lyrics STATIC LyricsLanguage.cpp)
target_link_libraries(ot_lyrics PUBLIC ot_options PRIVATE elscore)
