add_executable(liked_tracks_test liked_tracks_test.cpp)
target_link_libraries(liked_tracks_test PRIVATE ot_core)
target_include_directories(liked_tracks_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME liked_tracks_test COMMAND liked_tracks_test)
