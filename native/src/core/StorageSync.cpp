#include "core/StorageSync.h"
#include "core/JsonSafe.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <limits>
#include <unordered_set>

#include <windows.h>

namespace ot::core {
namespace {

using Json = nlohmann::json;

constexpr uint64_t kMaxFilesPerCategory = 25'000;

bool isReparsePoint(const std::filesystem::path& p) {
    const DWORD attrs = ::GetFileAttributesW(p.c_str());
    return attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

std::wstring canonicalLower(const std::filesystem::path& p) {
    std::error_code ec;
    auto c = std::filesystem::weakly_canonical(p, ec);
    if (ec) {
        ec.clear();
        c = std::filesystem::absolute(p, ec).lexically_normal();
    }
    std::wstring s = c.make_preferred().wstring();
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    while (s.size() > 3 && s.back() == L'\\') s.pop_back();
    return s;
}

bool isSameOrSubdir(const std::wstring& child, const std::wstring& parent) {
    if (child == parent) return true;
    return child.size() > parent.size() && child.starts_with(parent) &&
           (parent.back() == L'\\' || child[parent.size()] == L'\\');
}

StorageCategoryUsage scanDir(std::string id, std::wstring label, const std::filesystem::path& dir) {
    StorageCategoryUsage usage;
    usage.id = std::move(id);
    usage.label = std::move(label);
    usage.directory = dir;
    if (dir.empty()) return usage;

    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec) || isReparsePoint(dir)) return usage;

    auto it = std::filesystem::recursive_directory_iterator(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    auto end = std::filesystem::recursive_directory_iterator();
    for (; it != end && usage.fileCount < kMaxFilesPerCategory; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const DWORD attrs = ::GetFileAttributesW(it->path().c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) continue;
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) it.disable_recursion_pending();
            continue;
        }
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        const uint64_t sz = it->file_size(ec);
        if (!ec) {
            usage.bytes += sz;
            ++usage.fileCount;
        } else {
            ec.clear();
        }
    }
    return usage;
}

} // namespace

StorageUsageReport scanStorageUsage(const std::filesystem::path& downloadsDir,
                                    const std::filesystem::path& audioCacheDir,
                                    const std::filesystem::path& coverCacheDir,
                                    const std::filesystem::path& lyricsCacheDir) {
    StorageUsageReport report;
    report.categories.push_back(scanDir("downloads", L"Offline Downloads", downloadsDir));
    report.categories.push_back(scanDir("audio_cache", L"Audio Stream Cache", audioCacheDir));
    report.categories.push_back(scanDir("cover_cache", L"Artwork Cache", coverCacheDir));
    report.categories.push_back(scanDir("lyrics_cache", L"Lyrics & Translations", lyricsCacheDir));
    std::vector<std::wstring> countedRoots;
    for (const auto& c : report.categories) {
        if (c.directory.empty()) continue;
        const std::wstring norm = canonicalLower(c.directory);
        bool overlapped = false;
        for (const auto& existing : countedRoots) {
            if (isSameOrSubdir(norm, existing)) {
                overlapped = true;
                break;
            }
        }
        if (!overlapped) {
            report.totalBytes += c.bytes;
            countedRoots.push_back(norm);
        }
    }
    return report;
}

uint64_t clearStorageCategory(const std::filesystem::path& directory) {
    if (directory.empty()) return 0;
    std::error_code ec;
    if (!std::filesystem::exists(directory, ec) || !std::filesystem::is_directory(directory, ec) ||
        isReparsePoint(directory)) return 0;

    uint64_t freed = 0;
    std::vector<std::filesystem::path> files;
    auto it = std::filesystem::recursive_directory_iterator(
        directory, std::filesystem::directory_options::skip_permission_denied, ec);
    auto end = std::filesystem::recursive_directory_iterator();
    for (; it != end && files.size() < kMaxFilesPerCategory; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const DWORD attrs = ::GetFileAttributesW(it->path().c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) continue;
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) it.disable_recursion_pending();
            continue;
        }
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) files.push_back(it->path());
    }
    for (const auto& f : files) {
        if (isReparsePoint(f)) continue;
        ec.clear();
        const uint64_t sz = std::filesystem::file_size(f, ec);
        if (ec) continue;
        if (std::filesystem::remove(f, ec) && !ec) {
            freed += sz;
        }
    }
    return freed;
}

std::wstring formatStorageBytes(uint64_t bytes) {
    wchar_t buf[64] = {};
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        std::swprintf(buf, 64, L"%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024ull) {
        std::swprintf(buf, 64, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::swprintf(buf, 64, L"%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(bytes));
    }
    return std::wstring(buf);
}

SyncPlan computeDownloadSyncPlan(const DownloadSyncRules& rules,
                                 const std::vector<SyncCandidate>& candidates,
                                 uint64_t currentDownloadedBytes) {
    SyncPlan plan;
    plan.projectedBytes = currentDownloadedBytes;
    const uint64_t kMaxCapMb = 1024ull * 1024ull;
    const uint64_t clampedCapMb = rules.storageCapMb == 0 ? 0 : (std::min<uint64_t>)(rules.storageCapMb, kMaxCapMb);
    const uint64_t capBytes = clampedCapMb * 1024ull * 1024ull;

    std::unordered_set<std::string> allowedSources;
    if (rules.syncLikedSongs) allowedSources.insert("liked");
    for (const auto& p : rules.syncedPlaylistIds) allowedSources.insert(p);
    for (const auto& a : rules.syncedAlbumIds) allowedSources.insert(a);

    std::unordered_set<std::string> excluded(rules.excludedTrackIds.begin(), rules.excludedTrackIds.end());

    std::vector<SyncCandidate> sorted = candidates;
    std::stable_sort(sorted.begin(), sorted.end(), [](const SyncCandidate& a, const SyncCandidate& b) {
        return a.addedOrder < b.addedOrder;
    });

    std::unordered_set<std::string> wantedDownloaded;
    for (const auto& c : sorted) {
        if (c.trackId.empty()) continue;
        const bool wanted = allowedSources.contains(c.sourceId) && !excluded.contains(c.trackId);
        if (wanted && c.alreadyDownloaded) wantedDownloaded.insert(c.trackId);
    }

    std::unordered_set<std::string> evicted;
    for (const auto& c : sorted) {
        if (c.trackId.empty()) continue;
        const bool wanted = allowedSources.contains(c.sourceId) && !excluded.contains(c.trackId);
        if (wanted) {
            if (!c.alreadyDownloaded) {
                const uint64_t est = c.estimatedBytes > 0 ? c.estimatedBytes : (5ull * 1024ull * 1024ull);
                if (capBytes > 0 && (est > capBytes || plan.projectedBytes > capBytes - est)) {
                    plan.capReached = true;
                } else {
                    plan.toDownload.push_back(c.trackId);
                    plan.projectedBytes += est;
                }
            }
        } else if (c.alreadyDownloaded && !wantedDownloaded.contains(c.trackId) && evicted.insert(c.trackId).second) {
            plan.toEvict.push_back(c.trackId);
            if (plan.projectedBytes >= c.estimatedBytes) plan.projectedBytes -= c.estimatedBytes;
        }
    }
    return plan;
}

DownloadSyncStore::DownloadSyncStore(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void DownloadSyncStore::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _rules = {};
}

void DownloadSyncStore::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty() || !std::filesystem::exists(_path)) return;
    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 2 * 1024 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return;

    _rules.syncLikedSongs = jsonBool(root, "syncLikedSongs", false);
    const uint64_t rawCap = jsonUint64(root, "storageCapMb", 2048);
    _rules.storageCapMb = rawCap == 0 ? 0 : (std::clamp<uint64_t>)(rawCap, 128, 1024 * 1024);
    _rules.pauseOnMetered = jsonBool(root, "pauseOnMetered", true);
    const auto readStrList = [&](const char* key, std::vector<std::string>& dst) {
        dst.clear();
        if (root.contains(key) && root[key].is_array()) {
            for (const auto& v : root[key]) {
                if (v.is_string()) dst.push_back(v.get<std::string>());
            }
        }
    };
    readStrList("syncedPlaylistIds", _rules.syncedPlaylistIds);
    readStrList("syncedAlbumIds", _rules.syncedAlbumIds);
    readStrList("excludedTrackIds", _rules.excludedTrackIds);
}

DownloadSyncRules DownloadSyncStore::rules() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    return _rules;
}

void DownloadSyncStore::setRules(const DownloadSyncRules& rules) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    _rules = rules;
}

bool DownloadSyncStore::toggleLikedSync() {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    _rules.syncLikedSongs = !_rules.syncLikedSongs;
    return _rules.syncLikedSongs;
}

bool DownloadSyncStore::togglePlaylistSync(std::string_view playlistId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    const std::string id(playlistId);
    auto it = std::find(_rules.syncedPlaylistIds.begin(), _rules.syncedPlaylistIds.end(), id);
    if (it != _rules.syncedPlaylistIds.end()) {
        _rules.syncedPlaylistIds.erase(it);
        return false;
    }
    _rules.syncedPlaylistIds.push_back(id);
    return true;
}

bool DownloadSyncStore::toggleAlbumSync(std::string_view albumId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    const std::string id(albumId);
    auto it = std::find(_rules.syncedAlbumIds.begin(), _rules.syncedAlbumIds.end(), id);
    if (it != _rules.syncedAlbumIds.end()) {
        _rules.syncedAlbumIds.erase(it);
        return false;
    }
    _rules.syncedAlbumIds.push_back(id);
    return true;
}

void DownloadSyncStore::excludeTrack(std::string_view trackId) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    const std::string id(trackId);
    if (std::find(_rules.excludedTrackIds.begin(), _rules.excludedTrackIds.end(), id) == _rules.excludedTrackIds.end()) {
        _rules.excludedTrackIds.push_back(id);
    }
}

void DownloadSyncStore::setStorageCapMb(uint64_t capMb) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    _rules.storageCapMb = capMb == 0 ? 0 : (std::clamp<uint64_t>)(capMb, 128, 1024 * 1024);
}

bool DownloadSyncStore::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_path.empty()) return false;
    ensureLoadedLocked();

    Json root = {
        {"version", 1},
        {"syncLikedSongs", _rules.syncLikedSongs},
        {"syncedPlaylistIds", _rules.syncedPlaylistIds},
        {"syncedAlbumIds", _rules.syncedAlbumIds},
        {"excludedTrackIds", _rules.excludedTrackIds},
        {"storageCapMb", _rules.storageCapMb},
        {"pauseOnMetered", _rules.pauseOnMetered},
    };
    std::error_code ec;
    if (_path.has_parent_path()) std::filesystem::create_directories(_path.parent_path(), ec);
    const std::filesystem::path tmp = _path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        const std::string s = root.dump();
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!out.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), _path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace ot::core
