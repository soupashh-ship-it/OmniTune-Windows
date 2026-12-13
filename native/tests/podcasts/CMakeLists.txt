add_executable(podcasts_test podcasts_test.cpp)
target_link_libraries(podcasts_test PRIVATE ot_podcasts ot_core)
target_include_directories(podcasts_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_test(NAME podcasts_test COMMAND podcasts_test)
