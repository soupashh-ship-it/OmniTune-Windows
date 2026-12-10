add_library(ot_audio STATIC
    AudioCache.cpp
    AudioInfo.cpp
    Dsp.cpp
    ProgressiveBuffer.cpp
    Wasapi.cpp
)
target_link_libraries(ot_audio PUBLIC ot_options PRIVATE ot_core ole32)
