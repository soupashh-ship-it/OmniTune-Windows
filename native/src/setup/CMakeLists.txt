add_library(ot_setup STATIC SetupPayload.cpp)
target_link_libraries(ot_setup PUBLIC ot_options PRIVATE bcrypt)
