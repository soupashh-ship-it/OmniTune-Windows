add_executable(cover_cache_test cover_cache_test.cpp)
target_link_libraries(cover_cache_test PRIVATE ot_gfx ot_core)
target_include_directories(cover_cache_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME cover_cache_test COMMAND cover_cache_test)
