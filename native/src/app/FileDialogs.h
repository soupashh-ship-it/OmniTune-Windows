// Win32 / COM modal file and folder picker dialogs.
#pragma once

#include "core/PlaylistIO.h"

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ot::app {

bool chooseAudioFile(HWND owner, std::filesystem::path& source);
bool choosePlaylistImportFile(HWND owner, std::filesystem::path& outFile);
bool chooseSpotifyExportFiles(HWND owner, std::vector<std::filesystem::path>& outFiles, const wchar_t* title);
bool choosePlaylistExportFile(HWND owner, std::wstring_view defaultStem, std::filesystem::path& outFile,
                              ot::core::playlistio::Format& outFormat);
bool chooseCoverImageFile(HWND owner, std::filesystem::path& outFile);
bool chooseAutoEqFile(HWND owner, std::filesystem::path& profileFile);
bool chooseAnalyticsFiles(HWND owner, bool listenBrainz, std::vector<std::filesystem::path>& files);
bool choosePlaylistCover(HWND owner, std::vector<uint8_t>& encoded, uint32_t& width, uint32_t& height,
                         std::wstring& error);
bool chooseFolder(HWND owner, std::filesystem::path& directory, std::wstring_view title);

} // namespace ot::app
