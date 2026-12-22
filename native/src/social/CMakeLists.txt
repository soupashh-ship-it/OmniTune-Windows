add_library(ot_social STATIC
    EnvelopeCrypto.cpp
    MqttLite.cpp
    ListenTogether.cpp
    BlendService.cpp
)
target_link_libraries(ot_social PUBLIC ot_core ot_catalog PRIVATE bcrypt ws2_32 crypt32 secur32)
target_include_directories(ot_social PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
