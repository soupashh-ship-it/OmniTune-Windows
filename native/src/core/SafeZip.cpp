#include "core/SafeZip.h"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <limits>
#include <memory>
#include <vector>

namespace ot::core {

namespace {

struct ZipArchiveGuard {
    mz_zip_archive archive{};
    bool open = false;
    ~ZipArchiveGuard() {
        if (open) mz_zip_reader_end(&archive);
    }
};

bool isReservedDeviceNameAscii(std::string_view seg) {
    const size_t dot = seg.find('.');
    std::string_view stem = (dot == std::string_view::npos) ? seg : seg.substr(0, dot);
    while (!stem.empty() && stem.back() == ' ') stem.remove_suffix(1);
    auto eqCi = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    };
    if (eqCi(stem, "CON") || eqCi(stem, "PRN") || eqCi(stem, "AUX") || eqCi(stem, "NUL")) return true;
    if (stem.size() == 4 && stem[3] >= '1' && stem[3] <= '9') {
        const std::string_view prefix = stem.substr(0, 3);
        return eqCi(prefix, "COM") || eqCi(prefix, "LPT");
    }
    return false;
}

bool readFullEntryName(mz_zip_archive& archive, mz_uint index, const mz_zip_archive_file_stat& stat, std::string& out) {
    const mz_uint needed = mz_zip_reader_get_filename(&archive, index, nullptr, 0);
    if (needed < 2 || needed > 32768 || needed >= sizeof(stat.m_filename)) return false;
    std::vector<char> buf(needed);
    if (mz_zip_reader_get_filename(&archive, index, buf.data(), needed) != needed || buf.back() != '\0') return false;
    if (std::find(buf.begin(), buf.end() - 1, '\0') != buf.end() - 1) return false;
    out.assign(buf.data(), buf.size() - 1);
    return !out.empty();
}

SafeZipStats visitOpenArchive(
    mz_zip_archive& archive,
    const std::function<bool(std::string_view)>& accept,
    const std::function<void(std::string_view, std::string)>& visit,
    const SafeZipLimits& limits) {
    SafeZipStats stats;
    const mz_uint entryCount = mz_zip_reader_get_num_files(&archive);
    if (entryCount > limits.maxEntries) {
        stats.openFailed = true;
        stats.error = "ZIP archive exceeds maximum allowed entry count";
        return stats;
    }

    for (mz_uint i = 0; i < entryCount; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&archive, i, &stat)) {
            ++stats.rejectedOther;
            continue;
        }
        // Reject Unix/Darwin/BSD symlink entries before any path inspection or extraction.
        const uint32_t unixMode = stat.m_external_attr >> 16;
        if ((unixMode & 0170000u) == 0120000u) {
            ++stats.rejectedPaths;
            continue;
        }
        if (stat.m_is_directory) continue;

        std::string fullName;
        if (!readFullEntryName(archive, i, stat, fullName) || !isSafeZipEntryPath(fullName)) {
            ++stats.rejectedPaths;
            continue;
        }
        const std::string_view name(fullName);
        if (stat.m_is_encrypted || !stat.m_is_supported) {
            ++stats.rejectedOther;
            continue;
        }
        if (accept && !accept(name)) continue;

        if (stat.m_uncomp_size > limits.maxEntryBytes ||
            stat.m_uncomp_size > limits.maxExpandedBytes - stats.expandedBytes ||
            stat.m_uncomp_size > static_cast<mz_uint64>((std::numeric_limits<size_t>::max)())) {
            ++stats.rejectedOversized;
            continue;
        }

        size_t extractedSize = 0;
        void* extracted = mz_zip_reader_extract_to_heap(&archive, i, &extractedSize, 0);
        std::unique_ptr<void, decltype(&mz_free)> buffer(extracted, &mz_free);
        if (!buffer || extractedSize != stat.m_uncomp_size) {
            ++stats.rejectedOther;
            continue;
        }
        stats.expandedBytes += extractedSize;
        ++stats.visited;
        if (extractedSize == 0) {
            visit(name, {});
            continue;
        }
        const auto* bytes = static_cast<const char*>(buffer.get());
        visit(name, std::string(bytes, bytes + extractedSize));
    }
    return stats;
}

} // namespace

bool isSafeZipEntryPath(std::string_view entryName) {
    if (entryName.empty() || entryName.size() >= 511) return false;
    // Reject leading slash/backslash or any Windows drive prefix.
    if (entryName[0] == '/' || entryName[0] == '\\') return false;
    if (entryName.size() >= 2 && entryName[1] == ':' &&
        ((entryName[0] >= 'A' && entryName[0] <= 'Z') || (entryName[0] >= 'a' && entryName[0] <= 'z'))) {
        return false;
    }

    // Reject control chars (including NUL), invalid Windows filename chars, dot/parent traversal,
    // trailing dots/spaces, and Windows reserved device names on every segment.
    size_t segStart = 0;
    for (size_t i = 0; i <= entryName.size(); ++i) {
        const bool isEnd = (i == entryName.size());
        const unsigned char uch = isEnd ? static_cast<unsigned char>('/') : static_cast<unsigned char>(entryName[i]);
        if (!isEnd && (uch < 0x20 || uch == 0x7F || uch == '<' || uch == '>' || uch == ':' ||
                       uch == '"' || uch == '|' || uch == '?' || uch == '*')) {
            return false;
        }
        if (uch == '/' || uch == '\\') {
            const std::string_view seg = entryName.substr(segStart, i - segStart);
            if (seg.empty()) {
                if (!isEnd || segStart == 0) return false;
            } else {
                if (seg == "." || seg == "..") return false;
                if (seg.back() == '.' || seg.back() == ' ') return false;
                if (isReservedDeviceNameAscii(seg)) return false;
            }
            segStart = i + 1;
        }
    }
    return true;
}

SafeZipStats visitSafeZipEntries(
    const fs::path& zipFile,
    const std::function<bool(std::string_view entryName)>& accept,
    const std::function<void(std::string_view entryName, std::string bytes)>& visit,
    const SafeZipLimits& limits) {
    const auto path8 = zipFile.u8string();
    const std::string pathStr(reinterpret_cast<const char*>(path8.data()), path8.size());
    ZipArchiveGuard guard;
    if (!mz_zip_reader_init_file(&guard.archive, pathStr.c_str(), 0)) {
        SafeZipStats stats;
        stats.openFailed = true;
        stats.error = "Invalid or unreadable ZIP archive";
        return stats;
    }
    guard.open = true;
    return visitOpenArchive(guard.archive, accept, visit, limits);
}

SafeZipStats visitSafeZipBuffer(
    const void* data,
    size_t size,
    const std::function<bool(std::string_view entryName)>& accept,
    const std::function<void(std::string_view entryName, std::string bytes)>& visit,
    const SafeZipLimits& limits) {
    if (!data || size == 0) {
        SafeZipStats stats;
        stats.openFailed = true;
        stats.error = "Empty ZIP buffer";
        return stats;
    }
    ZipArchiveGuard guard;
    if (!mz_zip_reader_init_mem(&guard.archive, data, size, 0)) {
        SafeZipStats stats;
        stats.openFailed = true;
        stats.error = "Invalid ZIP buffer";
        return stats;
    }
    guard.open = true;
    return visitOpenArchive(guard.archive, accept, visit, limits);
}

} // namespace ot::core
