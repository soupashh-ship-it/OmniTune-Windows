add_library(ot_ui STATIC Shell.cpp)
target_link_libraries(ot_ui PUBLIC ot_gfx)
target_include_directories(ot_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
