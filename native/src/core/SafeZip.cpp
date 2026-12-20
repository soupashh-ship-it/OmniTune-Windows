#include "core/SafeZip.h"

#include <miniz.h>

#include <limits>
#include <memory>

namespace ot::core {

namespace {

struct ZipArchiveGuard {
    mz_zip_archive archive{};
    bool open = false;
    ~ZipArchiveGuard() {
        if (open) mz_zip_reader_end(&archive);
    }
};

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
        if (stat.m_is_directory) continue;

        const std::string_view name(stat.m_filename);
        if (!isSafeZipEntryPath(name)) {
            ++stats.rejectedPaths;
            continue;
        }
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
    if (entryName.empty()) return false;
    // Reject leading slash/backslash or any Windows drive prefix.
    if (entryName[0] == '/' || entryName[0] == '\\') return false;
    if (entryName.size() >= 2 && entryName[1] == ':' &&
        ((entryName[0] >= 'A' && entryName[0] <= 'Z') || (entryName[0] >= 'a' && entryName[0] <= 'z'))) {
        return false;
    }

    // Reject control chars (including NUL) and inspect every path segment.
    size_t segStart = 0;
    for (size_t i = 0; i <= entryName.size(); ++i) {
        const bool isEnd = (i == entryName.size());
        const char ch = isEnd ? '/' : entryName[i];
        if (!isEnd && static_cast<unsigned char>(ch) < 0x20) return false;
        if (!isEnd && ch == ':') return false; // NTFS alternate data stream / drive separator
        if (ch == '/' || ch == '\\') {
            const std::string_view seg = entryName.substr(segStart, i - segStart);
            if (seg == "..") return false;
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
