add_library(ot_setup STATIC SetupPayload.cpp SetupArchive.cpp SetupInstall.cpp)
target_link_libraries(ot_setup PUBLIC ot_options PRIVATE bcrypt ot_core ot_miniz)
