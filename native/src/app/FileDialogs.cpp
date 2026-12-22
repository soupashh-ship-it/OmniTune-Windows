#include "app/FileDialogs.h"
#include "core/Util.h"
#include "gfx/JpegCover.h"

#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::app {

namespace fs = std::filesystem;

bool chooseAudioFile(HWND owner, fs::path& source) {
    static constexpr wchar_t filter[] =
        L"Audio files (*.mp3;*.m4a;*.wav;*.flac;*.ogg;*.wma;*.aac;*.webm)\0"
        L"*.mp3;*.m4a;*.wav;*.flac;*.ogg;*.wma;*.aac;*.webm\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Add an audio file to Downloads";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    source = path.data();
    return true;
}

bool choosePlaylistImportFile(HWND owner, fs::path& outFile) {
    static constexpr wchar_t filter[] =
        L"Playlist files (*.m3u;*.m3u8;*.csv;*.tsv;*.xspf;*.json)\0"
        L"*.m3u;*.m3u8;*.csv;*.tsv;*.xspf;*.json\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Import playlist file";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    outFile = path.data();
    return true;
}

bool chooseSpotifyExportFiles(HWND owner, std::vector<fs::path>& outFiles, const wchar_t* title) {
    static constexpr wchar_t filter[] =
        L"Spotify exports (*.zip;*.json)\0*.zip;*.json\0All files (*.*)\0*.*\0";
    std::vector<wchar_t> buf(65536, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = buf.data();
    dialog.nMaxFile = static_cast<DWORD>(buf.size());
    dialog.lpstrTitle = title;
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    outFiles.clear();
    const wchar_t* p = buf.data();
    const std::wstring first = p;
    p += first.size() + 1;
    if (*p == L'\0') {
        outFiles.push_back(fs::path(first));
    } else {
        const fs::path dir(first);
        while (*p != L'\0') {
            const std::wstring name = p;
            outFiles.push_back(dir / name);
            p += name.size() + 1;
        }
    }
    return !outFiles.empty();
}

bool choosePlaylistExportFile(HWND owner, std::wstring_view defaultStem, fs::path& outFile,
                              ot::core::playlistio::Format& outFormat) {
    using ot::core::playlistio::Format;
    static constexpr wchar_t filter[] =
        L"M3U8 Playlist (*.m3u8)\0*.m3u8\0CSV Spreadsheet (*.csv)\0*.csv\0"
        L"XSPF Playlist (*.xspf)\0*.xspf\0OmniTune JSON (*.json)\0*.json\0";
    std::array<wchar_t, 32768> path{};
    const std::wstring safeStem = ot::core::toWide(
        ot::core::playlistio::sanitizeWindowsFilename(ot::core::toUtf8(defaultStem)));
    const size_t copyLen = (std::min)(safeStem.size(), path.size() - 8);
    std::copy_n(safeStem.data(), copyLen, path.data());
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.nFilterIndex = 1;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Export playlist";
    dialog.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    dialog.lpstrDefExt = L"m3u8";
    if (!::GetSaveFileNameW(&dialog)) return false;
    outFile = path.data();
    if (auto fmt = ot::core::playlistio::formatFromPath(outFile)) outFormat = *fmt;
    else if (dialog.nFilterIndex == 2) outFormat = Format::CSV;
    else if (dialog.nFilterIndex == 3) outFormat = Format::XSPF;
    else if (dialog.nFilterIndex == 4) outFormat = Format::JSON;
    else outFormat = Format::M3U;
    return true;
}

bool chooseCoverImageFile(HWND owner, fs::path& outFile) {
    static constexpr wchar_t filter[] =
        L"Images (*.jpg;*.jpeg;*.png)\0*.jpg;*.jpeg;*.png\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose cover artwork";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    outFile = path.data();
    return true;
}

bool chooseAutoEqFile(HWND owner, fs::path& profileFile) {
    static constexpr wchar_t filter[] =
        L"Equalizer APO profiles (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Import an Equalizer APO AutoEq profile";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    profileFile = path.data();
    return true;
}

bool chooseAnalyticsFiles(HWND owner, bool listenBrainz, std::vector<fs::path>& files) {
    HRESULT dialogResult = E_FAIL;
    std::vector<fs::path> selectedPaths;
    HANDLE doneEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!doneEvent) return false;
    const HWND safeOwner = (owner && ::IsWindow(owner)) ? owner : nullptr;
    std::thread dialogThread([&] {
        try {
            const HRESULT apartmentResult = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(apartmentResult)) {
                dialogResult = apartmentResult;
            } else {
                Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
                dialogResult = ::CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(dialog.GetAddressOf()));
                if (SUCCEEDED(dialogResult) && dialog) {
                    const COMDLG_FILTERSPEC lastfmFilters[] = {
                        {L"Last.fm exports (*.csv;*.tsv;*.txt;*.json;*.jsonl;*.zip)",
                         L"*.csv;*.tsv;*.txt;*.json;*.jsonl;*.zip"},
                        {L"All files (*.*)", L"*.*"}};
                    const COMDLG_FILTERSPEC listenBrainzFilters[] = {
                        {L"ListenBrainz exports (*.json;*.jsonl;*.listens;*.txt;*.zip)",
                         L"*.json;*.jsonl;*.listens;*.txt;*.zip"},
                        {L"All files (*.*)", L"*.*"}};
                    dialogResult = dialog->SetFileTypes(2, listenBrainz ? listenBrainzFilters : lastfmFilters);
                    if (SUCCEEDED(dialogResult)) {
                        DWORD options = 0;
                        dialogResult = dialog->GetOptions(&options);
                        if (SUCCEEDED(dialogResult)) {
                            dialogResult = dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM |
                                                              FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
                        }
                    }
                    if (SUCCEEDED(dialogResult))
                        dialogResult = dialog->SetTitle(listenBrainz ? L"Import ListenBrainz history files"
                                                                     : L"Import Last.fm history files");
                    if (SUCCEEDED(dialogResult)) dialogResult = dialog->Show(safeOwner);
                    if (SUCCEEDED(dialogResult)) {
                        Microsoft::WRL::ComPtr<IShellItemArray> results;
                        dialogResult = dialog->GetResults(results.GetAddressOf());
                        DWORD count = 0;
                        if (SUCCEEDED(dialogResult) && results) dialogResult = results->GetCount(&count);
                        for (DWORD i = 0; SUCCEEDED(dialogResult) && results && i < count; ++i) {
                            Microsoft::WRL::ComPtr<IShellItem> item;
                            dialogResult = results->GetItemAt(i, item.GetAddressOf());
                            if (FAILED(dialogResult) || !item) break;
                            PWSTR path = nullptr;
                            dialogResult = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                            if (SUCCEEDED(dialogResult) && path) selectedPaths.emplace_back(path);
                            ::CoTaskMemFree(path);
                        }
                    }
                }
                ::CoUninitialize();
            }
        } catch (...) {
            dialogResult = E_UNEXPECTED;
        }
        if (doneEvent) ::SetEvent(doneEvent);
    });
    if (doneEvent) {
        for (;;) {
            const DWORD wr = ::MsgWaitForMultipleObjects(1, &doneEvent, FALSE, INFINITE, QS_SENDMESSAGE | QS_PAINT);
            if (wr == WAIT_OBJECT_0 || wr == WAIT_FAILED) break;
            MSG msg{};
            ::PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            while (::PeekMessageW(&msg, nullptr, WM_PAINT, WM_PAINT, PM_REMOVE)) {
                ::DispatchMessageW(&msg);
            }
        }
        ::CloseHandle(doneEvent);
    }
    if (dialogThread.joinable()) dialogThread.join();
    if (FAILED(dialogResult) || selectedPaths.empty()) return false;
    files = std::move(selectedPaths);
    return true;
}

bool choosePlaylistCover(HWND owner, std::vector<uint8_t>& encoded, uint32_t& width, uint32_t& height,
                         std::wstring& error) {
    static constexpr wchar_t filter[] =
        L"JPEG images (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose a JPEG playlist cover";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) {
        if (::CommDlgExtendedError() != 0) error = L"The cover file dialog could not open.";
        return false;
    }

    if (!ot::gfx::normalizePlaylistCoverJpeg(path.data(), encoded, width, height)) {
        error = L"The selected image is not a supported JPEG cover.";
        return false;
    }
    return true;
}

bool chooseFolder(HWND owner, fs::path& directory, std::wstring_view title) {
    const HWND safeOwner = (owner && ::IsWindow(owner)) ? owner : nullptr;
    if (safeOwner) ::SetForegroundWindow(safeOwner);
    HRESULT dialogResult = E_FAIL;
    std::wstring selectedPath;
    HANDLE doneEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!doneEvent) return false;
    std::thread dialogThread([&] {
        try {
            const HRESULT apartmentResult = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(apartmentResult)) {
                dialogResult = apartmentResult;
            } else {
                Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
                dialogResult = ::CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(dialog.GetAddressOf()));
                if (SUCCEEDED(dialogResult) && dialog) {
                    DWORD options = 0;
                    dialogResult = dialog->GetOptions(&options);
                    if (SUCCEEDED(dialogResult))
                        dialogResult =
                            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
                    if (SUCCEEDED(dialogResult)) dialogResult = dialog->SetTitle(std::wstring(title).c_str());
                    if (SUCCEEDED(dialogResult)) dialogResult = dialog->Show(safeOwner);
                    if (SUCCEEDED(dialogResult)) {
                        Microsoft::WRL::ComPtr<IShellItem> item;
                        dialogResult = dialog->GetResult(item.GetAddressOf());
                        if (SUCCEEDED(dialogResult) && item) {
                            PWSTR path = nullptr;
                            dialogResult = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                            if (SUCCEEDED(dialogResult) && path) selectedPath = path;
                            ::CoTaskMemFree(path);
                        }
                    }
                }
                ::CoUninitialize();
            }
        } catch (...) {
            dialogResult = E_UNEXPECTED;
        }
        if (doneEvent) ::SetEvent(doneEvent);
    });
    for (;;) {
        const DWORD wr = ::MsgWaitForMultipleObjects(1, &doneEvent, FALSE, INFINITE, QS_SENDMESSAGE | QS_PAINT);
        if (wr == WAIT_OBJECT_0 || wr == WAIT_FAILED) break;
        MSG msg{};
        ::PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        while (::PeekMessageW(&msg, nullptr, WM_PAINT, WM_PAINT, PM_REMOVE)) {
            ::DispatchMessageW(&msg);
        }
    }
    ::CloseHandle(doneEvent);
    if (dialogThread.joinable()) dialogThread.join();
    if (FAILED(dialogResult) || selectedPath.empty()) return false;
    directory = selectedPath;
    return true;
}

} // namespace ot::app
