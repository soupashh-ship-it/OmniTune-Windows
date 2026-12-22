add_library(ot_keynotation STATIC
    KeyNotation.cpp
)
target_link_libraries(ot_keynotation PUBLIC ot_options)
target_include_directories(ot_keynotation PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(ot_audio STATIC
    AltSource.cpp
    AutoEq.cpp
    AutoEqWorker.cpp
    AutoMix.cpp
    AudioCache.cpp
    AudioEngine.cpp
    AudioFocus.cpp
    AudioFocusWin.cpp
    AudioInfo.cpp
    Crossfeed.cpp
    Dsp.cpp
    DownloadJob.cpp
    DownloadQueue.cpp
    DownloadTranscoder.cpp
    Equalizer.cpp
    Fft.cpp
    Fmp4Aac.cpp
    Fmp4Index.cpp
    HttpMediaBuffer.cpp
    HttpMediaBufferWin.cpp
    Key.cpp
    LiveRadioStream.cpp
    LiveAacDecoder.cpp
    Limiter.cpp
    Matroska.cpp
    MfByteStream.cpp
    MixGains.cpp
    Mp4Audio.cpp
    OggDecode.cpp
    PlaybackController.cpp
    ParametricEq.cpp
    PcmRing.cpp
    PreviewSession.cpp
    ProgressiveBuffer.cpp
    QuickJsEngine.cpp
    RadioPlayback.cpp
    ReplayGain.cpp
    Resampler.cpp
    SmartOrder.cpp
    Spectrum.cpp
    SpeechDsp.cpp
    StreamDecoder.cpp
    StreamResolver.cpp
    TagWriter.cpp
    Tempo.cpp
    TimeStretch.cpp
    TrackPreview.cpp
    Wasapi.cpp
    WasapiMath.cpp
    WebmOpus.cpp
    XiphCodecs.cpp
    XiphDecoder.cpp
    YouTubeCatalogSearch.cpp
)
target_link_libraries(ot_audio PUBLIC ot_options ot_keynotation PRIVATE ot_core YoutubeExplode::YoutubeExplode quickjs_ng xiph_opus xiph_opusfile xiph_ogg xiph_vorbis bcrypt ole32 mfplat mfreadwrite mfuuid winhttp)
