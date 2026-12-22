cmake_minimum_required(VERSION 3.25)
project(OmniTune VERSION 0.4.5 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT: one self-contained exe
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT WIN32)
    message(FATAL_ERROR "OmniTune is a Windows application (Win32 + Direct2D 1.1 + Direct3D 11).")
endif()

enable_language(RC)
include(cmake/Assets.cmake)
include(cmake/WebView2.cmake)

configure_file(cmake/Version.h.in "${CMAKE_BINARY_DIR}/generated/core/Version.h" @ONLY)

# ---- Common compile settings (mirrors ShadeTube 0.14.5) ---------------------------------------
add_library(ot_options INTERFACE)
target_include_directories(ot_options INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/external          # nlohmann/json
    ${CMAKE_BINARY_DIR}/generated)
target_compile_options(ot_options INTERFACE /W4 /utf-8 /permissive- /Zc:__cplusplus /bigobj /MP
    /wd4100   # unreferenced parameter (virtual overrides)
    /wd4324)  # structure padded due to alignment specifier
target_compile_definitions(ot_options INTERFACE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
    _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A00000B)
target_compile_options(ot_options INTERFACE $<$<CONFIG:Release,RelWithDebInfo>:/GL /Gy /Gw /O2 /GS /guard:cf>)
target_link_options(ot_options INTERFACE $<$<CONFIG:Release,RelWithDebInfo>:/LTCG /OPT:REF /OPT:ICF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF /CETCOMPAT /PDBALTPATH:%_PDB% /BREPRO>)

# ---- Vendored third-party (mirrors ShadeTube 0.14.5/external) ------------------------------------
# YoutubeExplode is the user's own C++ port: metadata, signature deciphering and n-parameter resolution over
# WinHTTP. Examples stay off; offline pipeline tests are part of the native CTest gate.
set(YTE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(YTE_BUILD_TESTS ON CACHE BOOL "" FORCE)
set(YTE_HTTP_BACKEND "WINHTTP" CACHE STRING "" FORCE)
add_subdirectory(external/YoutubeExplode)
add_subdirectory(external/quickjs-ng EXCLUDE_FROM_ALL)
add_subdirectory(external/qrcodegen EXCLUDE_FROM_ALL)   # phone-remote pairing QR codes
# Xiph decoders (BSD-3-Clause), decoder parts only: YouTube's Opus-in-WebM, local Ogg files and Ogg radio.
add_subdirectory(external/libogg EXCLUDE_FROM_ALL)
add_subdirectory(external/libopus EXCLUDE_FROM_ALL)
add_subdirectory(external/opusfile EXCLUDE_FROM_ALL)
add_subdirectory(external/libvorbis EXCLUDE_FROM_ALL)
add_subdirectory(external/miniz EXCLUDE_FROM_ALL) # bounded in-memory import from Last.fm/ListenBrainz ZIP exports

# ---- Modules ------------------------------------------------------------------------------------
add_subdirectory(src/core)
add_subdirectory(src/catalog)
add_subdirectory(src/ytmusic)
add_subdirectory(src/musicbrainz)
add_subdirectory(src/audio)
add_subdirectory(src/spotify)
add_subdirectory(src/lyrics)
add_subdirectory(src/video)
add_subdirectory(src/remote)
add_subdirectory(src/cast)
add_subdirectory(src/social)
add_subdirectory(src/podcasts)
add_subdirectory(src/gfx)
add_subdirectory(src/ui)
add_subdirectory(src/winshell)
add_subdirectory(src/setup)
add_subdirectory(src/updater)
add_subdirectory(src/app)

option(OT_BUILD_TESTS "Build developer test programs" ON)
if(OT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
