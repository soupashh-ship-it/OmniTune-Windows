add_library(ot_catalog STATIC
    Credits.cpp
    Models.cpp
)
target_link_libraries(ot_catalog PUBLIC ot_core ot_options)
target_include_directories(ot_catalog PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
