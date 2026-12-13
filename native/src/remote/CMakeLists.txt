add_library(ot_remote STATIC
    RemoteAuth.cpp
    RemoteHttp.cpp
    RemoteApi.cpp
    RemoteState.cpp
    RemoteServer.cpp
)
target_include_directories(ot_remote PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(ot_remote
    PUBLIC ot_core ot_catalog ot_options
    PRIVATE qrcodegen ws2_32 iphlpapi bcrypt crypt32
)
