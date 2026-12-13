add_executable(lyrics_lang_test lyrics_lang_test.cpp)
target_link_libraries(lyrics_lang_test PRIVATE ot_lyrics)
target_include_directories(lyrics_lang_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME lyrics_lang_test COMMAND lyrics_lang_test)

add_executable(lyrics_sync_test lyrics_sync_test.cpp)
target_link_libraries(lyrics_sync_test PRIVATE ot_lyrics)
target_include_directories(lyrics_sync_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME lyrics_sync_test COMMAND lyrics_sync_test)

add_executable(lyrics_lrc_test lyrics_lrc_test.cpp)
target_link_libraries(lyrics_lrc_test PRIVATE ot_lyrics)
target_include_directories(lyrics_lrc_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME lyrics_lrc_test COMMAND lyrics_lrc_test)

add_executable(lyrics_provider_test lyrics_provider_test.cpp)
target_link_libraries(lyrics_provider_test PRIVATE ot_lyrics ot_miniz)
target_include_directories(lyrics_provider_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME lyrics_provider_test COMMAND lyrics_provider_test)
