#include "setup/SetupPayload.h"

#include "core/SetupLogic.h"

#include <miniz.h>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace ot::setup {
namespace {

constexpr uint64_t kMaxExpandedSize = 2ull * 1024 * 1024 * 1024;
constexpr mz_uint kMaxArchiveEntries = 50'000;
constexpr mz_uint kMaxArchivePathBytes = 32'768;

std::wstring strictWideFromUtf8(std::string_view text) {
    if (text.empty() || text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) return {};
    const int inputLength = static_cast<int>(text.size());
    const int outputLength = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), inputLength, nullptr, 0);
    if (outputLength <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(outputLength), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), inputLength, wide.data(), outputLength) !=
        outputLength) return {};
    return wide;
}

struct ZipArchive {
    mz_zip_archive reader{};
    FILE* file = nullptr;
    bool initialized = false;

    ~ZipArchive() {
        if (initialized) ::mz_zip_reader_end(&reader);
        if (file) ::fclose(file);
    }
};

struct OutputContext {
    std::ofstream output;
    const SetupIoProgressFn* progress = nullptr;
    uint64_t base = 0;
    uint64_t total = 0;
    uint64_t expectedEntrySize = 0;
    bool cancelled = false;
};

size_t writeChunk(void* opaque, mz_uint64 offset, const void* bytes, size_t length) {
    auto& context = *static_cast<OutputContext*>(opaque);
    if (offset > context.expectedEntrySize || length > context.expectedEntrySize - offset ||
        offset > static_cast<mz_uint64>((std::numeric_limits<std::streamoff>::max)())) {
        return 0;
    }
    context.output.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    context.output.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(length));
    if (!context.output.good()) return 0;
    if (context.progress && *context.progress &&
        !(*context.progress)(context.base + static_cast<uint64_t>(offset) + length,
                             context.total, "extract")) {
        context.cancelled = true;
        return 0;
    }
    return length;
}

bool archiveEntryName(mz_zip_archive& archive, mz_uint index, std::string& name, std::string& error) {
    const mz_uint needed = ::mz_zip_reader_get_filename(&archive, index, nullptr, 0);
    if (needed < 2 || needed > kMaxArchivePathBytes) {
        error = "ZIP contains an empty or oversized path.";
        return false;
    }
    std::vector<char> bytes(needed);
    if (::mz_zip_reader_get_filename(&archive, index, bytes.data(), needed) != needed || bytes.back() != '\0' ||
        std::find(bytes.begin(), bytes.end() - 1, '\0') != bytes.end() - 1) {
        error = "ZIP contains an invalid path encoding.";
        return false;
    }
    name.assign(bytes.data(), bytes.size() - 1);
    if (name.empty()) {
        error = "ZIP contains an empty path.";
        return false;
    }
    return true;
}

bool isReservedWindowsDeviceName(std::wstring_view segment) {
    const size_t dot = segment.find(L'.');
    std::wstring_view stem = (dot == std::wstring_view::npos) ? segment : segment.substr(0, dot);
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    if (stem.size() == 3) {
        return _wcsnicmp(stem.data(), L"CON", 3) == 0 ||
               _wcsnicmp(stem.data(), L"PRN", 3) == 0 ||
               _wcsnicmp(stem.data(), L"AUX", 3) == 0 ||
               _wcsnicmp(stem.data(), L"NUL", 3) == 0;
    }
    if (stem.size() == 4) {
        const wchar_t d = stem[3];
        if (d >= L'1' && d <= L'9') {
            return _wcsnicmp(stem.data(), L"COM", 3) == 0 ||
                   _wcsnicmp(stem.data(), L"LPT", 3) == 0;
        }
    }
    return false;
}

bool safeEntryDestination(const std::filesystem::path& root, std::string_view name,
                          bool directory, std::filesystem::path& destination, std::string& error) {
    std::string normalized(name);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    const std::wstring wideName = strictWideFromUtf8(normalized);
    if (wideName.empty()) {
        error = "ZIP entry path is not valid UTF-8.";
        return false;
    }
    if (wideName.front() == L'/' || (wideName.size() >= 2 && wideName[1] == L':')) {
        error = "Unsafe absolute ZIP entry path.";
        return false;
    }
    // Validate every raw segment before lexically_normal() can collapse "./", trailing dots/spaces, etc.
    {
        size_t start = 0;
        for (size_t i = 0; i <= wideName.size(); ++i) {
            const bool isEnd = (i == wideName.size());
            const wchar_t ch = isEnd ? L'/' : wideName[i];
            if (!isEnd && (ch < 0x20 || ch == 0x7F || ch == L'<' || ch == L'>' || ch == L':' ||
                           ch == L'"' || ch == L'|' || ch == L'?' || ch == L'*')) {
                error = "Unsafe ZIP entry path: invalid character or alternate stream.";
                return false;
            }
            if (ch == L'/') {
                const std::wstring_view seg(wideName.data() + start, i - start);
                if (seg.empty()) {
                    if (!(isEnd && directory && start > 0)) {
                        error = "Unsafe ZIP entry path: empty segment.";
                        return false;
                    }
                } else {
                    if (seg == L"." || seg == L"..") {
                        error = "Unsafe ZIP entry path: dot or parent traversal.";
                        return false;
                    }
                    if (seg.back() == L'.' || seg.back() == L' ') {
                        error = "Unsafe ZIP entry path: trailing dot or space.";
                        return false;
                    }
                    if (isReservedWindowsDeviceName(seg)) {
                        error = "Unsafe ZIP entry path: Windows reserved device name.";
                        return false;
                    }
                }
                start = i + 1;
            }
        }
    }
    const std::filesystem::path relative(wideName);
    if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory()) {
        error = "Unsafe absolute ZIP entry path.";
        return false;
    }
    if (!directory && relative.parent_path().empty() &&
        _wcsicmp(relative.filename().c_str(), L"payload.zip") == 0) {
        error = "ZIP entry uses a reserved setup staging filename.";
        return false;
    }
    if (!directory && relative.filename().empty()) {
        error = "ZIP file entry has no filename.";
        return false;
    }

    destination = (root / relative).lexically_normal();
    std::error_code ec;
    const auto normalizedRoot = std::filesystem::absolute(root, ec).lexically_normal();
    if (ec) {
        error = "Cannot resolve the ZIP staging directory.";
        return false;
    }
    if (destination == normalizedRoot) return directory;
    if (!ot::core::isPathInside(normalizedRoot, destination)) {
        error = "Unsafe ZIP entry path escaped the staging directory.";
        return false;
    }
    return true;
}

bool extractArchive(const std::filesystem::path& zipPath, uint64_t unpackedSize,
                    const std::filesystem::path& stagingDirectory, std::string& error,
                    const SetupIoProgressFn& progress = {}) {
    std::error_code ec;
    const uint64_t zipLength = std::filesystem::file_size(zipPath, ec);
    if (ec || zipLength == 0) {
        error = "Verified setup ZIP is missing or empty.";
        return false;
    }

    ZipArchive holder;
    if (::_wfopen_s(&holder.file, zipPath.c_str(), L"rb") != 0 || !holder.file) {
        error = "Cannot open verified setup ZIP.";
        return false;
    }
    if (!::mz_zip_reader_init_cfile(&holder.reader, holder.file, zipLength, 0)) {
        error = "Setup ZIP is invalid or uses an unsupported format.";
        return false;
    }
    holder.initialized = true;
    const mz_uint entryCount = ::mz_zip_reader_get_num_files(&holder.reader);
    if (entryCount > kMaxArchiveEntries) {
        error = "Setup ZIP contains too many entries.";
        return false;
    }

    uint64_t expandedBytes = 0;
    for (mz_uint index = 0; index < entryCount; ++index) {
        mz_zip_archive_file_stat stat{};
        std::string name;
        if (!::mz_zip_reader_file_stat(&holder.reader, index, &stat) ||
            !archiveEntryName(holder.reader, index, name, error)) {
            if (error.empty()) error = "Cannot read setup ZIP entry metadata.";
            return false;
        }
        if (stat.m_is_encrypted || !stat.m_is_supported) {
            error = "Setup ZIP contains an encrypted or unsupported entry.";
            return false;
        }
        // Refuse Unix/Darwin/BSD symlink entries even though extraction writes regular files only.
        const uint32_t unixMode = stat.m_external_attr >> 16;
        if ((unixMode & 0170000u) == 0120000u) {
            error = "Setup ZIP contains a symbolic link entry.";
            return false;
        }
        // Reject paths that would truncate inside miniz's 512-byte m_filename buffer.
        if (name.size() >= sizeof(stat.m_filename) - 1) {
            error = "Setup ZIP contains a path exceeding the safe header limit.";
            return false;
        }

        std::filesystem::path destination;
        if (!safeEntryDestination(stagingDirectory, name, stat.m_is_directory != 0, destination, error))
            return false;
        if (stat.m_is_directory) {
            std::filesystem::create_directories(destination, ec);
            if (ec) {
                error = "Cannot create a setup ZIP directory.";
                return false;
            }
            continue;
        }
        if (stat.m_uncomp_size > kMaxExpandedSize || stat.m_uncomp_size > kMaxExpandedSize - expandedBytes ||
            (unpackedSize > 0 &&
             (expandedBytes > unpackedSize || stat.m_uncomp_size > unpackedSize - expandedBytes))) {
            error = "Setup ZIP exceeds its declared or supported unpacked size.";
            return false;
        }
        const uint64_t entryBase = expandedBytes;
        expandedBytes += stat.m_uncomp_size;

        std::filesystem::create_directories(destination.parent_path(), ec);
        if (ec) {
            error = "Cannot create a setup ZIP parent directory.";
            return false;
        }
        auto temporary = destination;
        temporary += L".setup-tmp";
        if (std::filesystem::exists(temporary, ec) || ec) {
            error = "Setup ZIP entry collides with a reserved extraction temporary file.";
            return false;
        }
        OutputContext output;
        output.progress = &progress;
        output.base = entryBase;
        output.total = unpackedSize == 0 ? kMaxExpandedSize : unpackedSize;
        output.expectedEntrySize = stat.m_uncomp_size;
        output.output.open(temporary, std::ios::binary | std::ios::trunc);
        if (!output.output || !::mz_zip_reader_extract_to_callback(&holder.reader, index, &writeChunk, &output, 0)) {
            output.output.close();
            std::filesystem::remove(temporary, ec);
            error = output.cancelled ? "Operation cancelled by user."
                                     : "Cannot extract a setup ZIP entry or its CRC is invalid.";
            return false;
        }
        if (progress && stat.m_uncomp_size == 0 &&
            !progress(expandedBytes, unpackedSize == 0 ? kMaxExpandedSize : unpackedSize, "extract")) {
            output.output.close();
            std::filesystem::remove(temporary, ec);
            error = "Operation cancelled by user.";
            return false;
        }
        output.output.flush();
        output.output.close();
        if (!output.output || !::MoveFileExW(temporary.c_str(), destination.c_str(),
                                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(temporary, ec);
            error = "Cannot finalize an extracted setup file.";
            return false;
        }
    }
    return true;
}

} // namespace

bool verifyAndUnpackPayload(const std::filesystem::path& setupExe, const PayloadInfo& info,
                            const std::filesystem::path& stagingDirectory, std::string& error,
                            const SetupIoProgressFn& progress) {
    error.clear();
    if (stagingDirectory.empty()) {
        error = "Setup staging directory is empty.";
        return false;
    }
    if (info.unpackedSize == 0 || info.unpackedSize > kMaxExpandedSize) {
        error = "Setup ZIP unpacked size is outside the supported limit.";
        return false;
    }

    std::error_code ec;
    const auto existingStatus = std::filesystem::symlink_status(stagingDirectory, ec);
    if (!ec && std::filesystem::exists(existingStatus)) {
        if (std::filesystem::is_symlink(existingStatus) || !std::filesystem::is_directory(existingStatus) ||
            !std::filesystem::is_empty(stagingDirectory, ec) || ec) {
            error = "Setup staging directory must be a new, empty directory.";
            return false;
        }
        const DWORD attributes = ::GetFileAttributesW(stagingDirectory.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "Setup staging directory cannot be a reparse point.";
            return false;
        }
    } else if (ec != std::errc::no_such_file_or_directory && ec) {
        error = "Cannot inspect the setup staging directory.";
        return false;
    }
    ec.clear();
    std::filesystem::create_directories(stagingDirectory, ec);
    if (ec) {
        error = "Cannot create the setup staging directory.";
        return false;
    }

    const auto zipPath = stagingDirectory / L"payload.zip";
    if (!copyAndVerifyPayload(setupExe, info, zipPath, error, progress)) return false;
    const bool extracted = extractArchive(zipPath, info.unpackedSize, stagingDirectory, error, progress);
    ec.clear();
    std::filesystem::remove(zipPath, ec);
    std::error_code existsEc;
    if (ec || std::filesystem::exists(zipPath, existsEc) || existsEc) {
        error = "Cannot remove the verified setup ZIP from the staging directory.";
        return false;
    }
    if (!extracted) return false;
    error.clear();
    return true;
}

bool extractVerifiedZip(const std::filesystem::path& zipFile, uint64_t expectedUnpackedSize,
                        const std::filesystem::path& stagingDirectory, std::string& error) {
    error.clear();
    if (stagingDirectory.empty() || expectedUnpackedSize > kMaxExpandedSize) {
        error = "Update staging path or declared ZIP size is outside the supported limit.";
        return false;
    }
    std::error_code ec;
    const auto existingStatus = std::filesystem::symlink_status(stagingDirectory, ec);
    if (!ec && std::filesystem::exists(existingStatus)) {
        if (std::filesystem::is_symlink(existingStatus) || !std::filesystem::is_directory(existingStatus) ||
            !std::filesystem::is_empty(stagingDirectory, ec) || ec) {
            error = "Update staging directory must be a new, empty directory.";
            return false;
        }
        const DWORD attributes = ::GetFileAttributesW(stagingDirectory.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "Update staging directory cannot be a reparse point.";
            return false;
        }
    } else if (ec != std::errc::no_such_file_or_directory && ec) {
        error = "Cannot inspect the update staging directory.";
        return false;
    }
    ec.clear();
    std::filesystem::create_directories(stagingDirectory, ec);
    if (ec) {
        error = "Cannot create the update staging directory.";
        return false;
    }
    return extractArchive(zipFile, expectedUnpackedSize, stagingDirectory, error);
}

} // namespace ot::setup
