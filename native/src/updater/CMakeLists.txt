add_library(ot_updater STATIC Updater.cpp)
target_link_libraries(ot_updater PUBLIC ot_options PRIVATE ot_core ot_setup bcrypt version shell32 wintrust crypt32)
