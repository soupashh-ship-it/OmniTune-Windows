add_library(ot_podcasts STATIC
    PodcastService.cpp
)
target_link_libraries(ot_podcasts PUBLIC ot_core ot_catalog PRIVATE ot_lyrics ot_remote bcrypt xmllite shlwapi wininet)
target_include_directories(ot_podcasts PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
