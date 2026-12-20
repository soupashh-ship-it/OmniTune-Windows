add_library(ot_lyrics STATIC LyricsLanguage.cpp LyricsSync.cpp LyricsLrc.cpp LyricsProvider.cpp LyricsCache.cpp Translate.cpp SongFacts.cpp)
get_filename_component(_windows_sdk_bin_dir "${CMAKE_MT}" DIRECTORY)
get_filename_component(_windows_sdk_version_dir "${_windows_sdk_bin_dir}" DIRECTORY)
get_filename_component(_windows_sdk_version "${_windows_sdk_version_dir}" NAME)
get_filename_component(_windows_sdk_root "${_windows_sdk_version_dir}/../.." ABSOLUTE)
set(_cppwinrt_include "${_windows_sdk_root}/Include/${_windows_sdk_version}/cppwinrt")
if(NOT EXISTS "${_cppwinrt_include}/winrt/Windows.Globalization.h")
    message(FATAL_ERROR "C++/WinRT headers are missing from the selected Windows SDK: ${_cppwinrt_include}")
endif()
target_include_directories(ot_lyrics
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..
    PRIVATE "${_cppwinrt_include}"
)
target_link_libraries(ot_lyrics
    PUBLIC ot_core ot_options
    PRIVATE elscore runtimeobject ot_miniz propsys ole32
)
