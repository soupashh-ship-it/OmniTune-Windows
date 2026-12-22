#include "core/Secret.h"

#include "core/Util.h"

#include <windows.h>
#include <dpapi.h>

namespace ot::core {

namespace {

// DPAPI blob header marker: 01 00 00 00 + Crypt32 provider GUID. Used by tests to assert the container shape.
constexpr unsigned char kDataBlobSignature = 0x01;

} // namespace

std::optional<std::string> Secret::protect(std::string_view plainTextUtf8) {
    if (plainTextUtf8.empty()) return std::nullopt;
    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plainTextUtf8.data()));
    in.cbData = static_cast<DWORD>(plainTextUtf8.size());

    DATA_BLOB out{};
    if (!::CryptProtectData(&in, L"OmniTune", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return std::nullopt;

    std::string blob(reinterpret_cast<const char*>(out.pbData), out.cbData);
    ::LocalFree(out.pbData);
    return blob;
}

std::optional<std::string> Secret::unprotect(std::string_view blob) {
    if (blob.size() < 4 || static_cast<unsigned char>(blob[0]) != kDataBlobSignature) return std::nullopt;

    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()));
    in.cbData = static_cast<DWORD>(blob.size());

    DATA_BLOB out{};
    if (!::CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return std::nullopt;

    std::string text(reinterpret_cast<const char*>(out.pbData), out.cbData);
    ::SecureZeroMemory(out.pbData, out.cbData);
    ::LocalFree(out.pbData);
    return text;
}

bool Secret::write(const fs::path& path, std::string_view plainTextUtf8) {
    const auto blob = protect(plainTextUtf8);
    if (!blob) return false;

    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    const fs::path tmp = path.wstring() + L".tmp";
    {
        HANDLE h = ::CreateFileW(tmp.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        const BOOL ok = ::WriteFile(h, blob->data(), static_cast<DWORD>(blob->size()), &written, nullptr);
        ::CloseHandle(h);
        if (!ok || written != blob->size()) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    if (!::MoveFileExW(tmp.wstring().c_str(), path.wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

std::optional<std::string> Secret::read(const fs::path& path) {
    HANDLE h = ::CreateFileW(path.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;

    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > (1LL << 24)) {
        ::CloseHandle(h);
        return std::nullopt;
    }
    std::string blob(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    const BOOL ok = ::ReadFile(h, blob.data(), static_cast<DWORD>(blob.size()), &read, nullptr);
    ::CloseHandle(h);
    if (!ok) return std::nullopt;
    blob.resize(read);
    return unprotect(blob);
}

bool Secret::remove(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return !ec;
    fs::remove(path, ec);
    return !ec;
}

} // namespace ot::core
