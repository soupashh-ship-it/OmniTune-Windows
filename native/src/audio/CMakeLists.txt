add_library(ot_audio STATIC
    AudioCache.cpp
    AudioInfo.cpp
    Dsp.cpp
    Equalizer.cpp
    Fft.cpp
    Limiter.cpp
    ParametricEq.cpp
    ProgressiveBuffer.cpp
    ReplayGain.cpp
    SmartOrder.cpp
    Spectrum.cpp
    SpeechDsp.cpp
    StreamResolver.cpp
    TimeStretch.cpp
    TrackPreview.cpp
    Wasapi.cpp
    WasapiMath.cpp
    WebmOpus.cpp
)
target_link_libraries(ot_audio PUBLIC ot_options PRIVATE ot_core YoutubeExplode::YoutubeExplode xiph_opus ole32)
