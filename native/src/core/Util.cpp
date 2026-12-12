#include "core/Util.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <fstream>

namespace ot::core {

namespace {

std::string stripBom(std::string s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        s.erase(0, 3);
    }
    return s;
}

} // namespace

std::string toUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr,
                                        nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring toWide(std::string_view text) {
    if (text.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::optional<std::string> readFileUtf8(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in.good() && !in.eof()) return std::nullopt;
    return stripBom(std::move(data));
}

bool writeFileUtf8(const fs::path& path, std::string_view content, bool withBom) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);

    std::wstring tmp = path.wstring() + L".tmp." + std::to_wstring(::GetCurrentProcessId());
    {
        std::ofstream out(fs::path(tmp), std::ios::binary | std::ios::trunc);
        if (!out) return false;
        if (withBom) out.put(static_cast<char>(0xEF)), out.put(static_cast<char>(0xBB)), out.put(static_cast<char>(0xBF));
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            fs::remove(fs::path(tmp), ec);
            return false;
        }
    }
    // MoveFileEx replaces in one step (same volume); fall back to copy+delete across volumes.
    if (::MoveFileExW(tmp.c_str(), path.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    std::error_code copyError;
    fs::copy_file(fs::path(tmp), path, fs::copy_options::overwrite_existing, copyError);
    std::error_code cleanupError;
    fs::remove(fs::path(tmp), cleanupError);
    return !copyError;
}

std::optional<fs::path> backupCorrupt(const fs::path& path) {
    std::error_code ec;
    fs::path bak = path.wstring() + L".corrupt." + std::to_wstring(nowUnixSeconds());
    fs::copy_file(path, bak, fs::copy_options::overwrite_existing, ec);
    if (ec) return std::nullopt;
    return bak;
}

int64_t nowUnixSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t nowUnixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::wstring isoLocalTimestamp() {
    SYSTEMTIME st{};
    ::GetLocalTime(&st);
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%04u%02u%02u-%02u%02u%02u-%03u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                  st.wSecond, st.wMilliseconds);
    return buf;
}

} // namespace ot::core
