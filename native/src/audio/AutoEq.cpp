#include "audio/AutoEq.h"

#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "core/Util.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <format>
#include <nlohmann/json.hpp>
#include <windows.h>

namespace ot::audio {

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

constexpr std::string_view kResults = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/";
constexpr size_t kIndexMaxBytes = 8u << 20;
constexpr size_t kProfileMaxBytes = 64u << 10;
constexpr auto kIndexFresh = std::chrono::hours(24 * 7);

uint64_t fnv1a64(std::string_view text) {
    // Keep the v0.2.1 service's hash so its downloaded profile cache can be reused.
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
    return hash;
}

std::string foldLatin(std::string_view text) {
    std::wstring wide = ot::core::toWide(text);
    std::string out;
    out.reserve(text.size());
    for (wchar_t c : wide) {
        c = static_cast<wchar_t>(std::towlower(c));
        switch (c) {
        case L'Á': case L'À': case L'Â': case L'Ä': case L'Ã': case L'Å': case L'Ā': case L'Ă': case L'Ą': c = L'a'; break;
        case L'Æ': c = L'a'; break;
        case L'Ç': case L'Ć': case L'Č': c = L'c'; break;
        case L'Ď': c = L'd'; break;
        case L'É': case L'È': case L'Ê': case L'Ë': case L'Ē': case L'Ė': case L'Ę': c = L'e'; break;
        case L'Ğ': c = L'g'; break;
        case L'Í': case L'Ì': case L'Î': case L'Ï': case L'Ī': case L'Į': case L'İ': case L'I': c = L'i'; break;
        case L'Ł': c = L'l'; break;
        case L'Ñ': case L'Ń': c = L'n'; break;
        case L'Ó': case L'Ò': case L'Ô': case L'Ö': case L'Õ': case L'Ō': case L'Ø': c = L'o'; break;
        case L'Ř': c = L'r'; break;
        case L'Ś': case L'Š': case L'Ş': c = L's'; break;
        case L'Ť': c = L't'; break;
        case L'Ú': case L'Ù': case L'Û': case L'Ü': case L'Ū': case L'Ů': c = L'u'; break;
        case L'Ý': case L'Ÿ': c = L'y'; break;
        case L'Ž': case L'Ź': case L'Ż': c = L'z'; break;
        case L'á': case L'à': case L'â': case L'ä': case L'ã': case L'å': case L'ā': case L'ă': case L'ą': c = L'a'; break;
        case L'æ': c = L'a'; break;
        case L'ç': case L'ć': case L'č': c = L'c'; break;
        case L'ď': c = L'd'; break;
        case L'é': case L'è': case L'ê': case L'ë': case L'ē': case L'ė': case L'ę': c = L'e'; break;
        case L'ğ': c = L'g'; break;
        case L'í': case L'ì': case L'î': case L'ï': case L'ī': case L'į': case L'ı': c = L'i'; break;
        case L'ł': c = L'l'; break;
        case L'ñ': case L'ń': c = L'n'; break;
        case L'ó': case L'ò': case L'ô': case L'ö': case L'õ': case L'ō': case L'ø': c = L'o'; break;
        case L'ř': c = L'r'; break;
        case L'ś': case L'š': case L'ş': c = L's'; break;
        case L'ť': c = L't'; break;
        case L'ú': case L'ù': case L'û': case L'ü': case L'ū': case L'ů': c = L'u'; break;
        case L'ý': case L'ÿ': c = L'y'; break;
        case L'ž': case L'ź': case L'ż': c = L'z'; break;
        default: break;
        }
        char encoded[5]{};
        const int n = ::WideCharToMultiByte(CP_UTF8, 0, &c, 1, encoded, sizeof encoded, nullptr, nullptr);
        if (n > 0) out.append(encoded, static_cast<size_t>(n));
    }
    return out;
}

std::vector<std::string> words(std::string_view text) {
    const std::string folded = foldLatin(text);
    std::vector<std::string> out;
    std::string current;
    for (unsigned char c : folded) {
        if (std::isspace(c) || c == '-' || c == '_' || c == '/' || c == '(' || c == ')' || c == ',') {
            if (!current.empty()) out.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(static_cast<char>(c));
        }
    }
    if (!current.empty()) out.push_back(std::move(current));
    return out;
}

std::string trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return std::string(s);
}

std::string_view lastSegment(std::string_view path) {
    const size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string sourceFromPath(std::string_view path) {
    const size_t slash = path.find('/');
    const std::string_view encoded = slash == std::string_view::npos ? path : path.substr(0, slash);
    std::string out;
    out.reserve(encoded.size());
    for (size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '%' && i + 2 < encoded.size()) {
            unsigned value = 0;
            const auto parsed = std::from_chars(encoded.data() + i + 1, encoded.data() + i + 3, value, 16);
            if (parsed.ec == std::errc{} && parsed.ptr == encoded.data() + i + 3 && value <= 0xFF) {
                out.push_back(static_cast<char>(value));
                i += 2;
                continue;
            }
        }
        out.push_back(encoded[i]);
    }
    return out;
}

std::string cacheName(std::string_view path) { return std::format("{:016x}.txt", fnv1a64(path)); }

bool readLimited(const fs::path& path, std::string& out, size_t limit) {
    auto text = ot::core::readFileUtf8(path);
    if (!text || text->size() > limit) return false;
    out = std::move(*text);
    return true;
}

std::optional<std::pair<std::string, PeqProfile>> parseProfileFile(const fs::path& path) {
    std::string text;
    if (!readLimited(path, text, kProfileMaxBytes)) return std::nullopt;
    std::string name = ot::core::toUtf8(path.stem().wstring());
    const size_t lineEnd = text.find('\n');
    std::string_view first(text.data(), lineEnd == std::string::npos ? text.size() : lineEnd);
    if (!first.empty() && first.back() == '\r') first.remove_suffix(1);
    if (first.starts_with("# Profile:")) name = trim(first.substr(10));
    const auto profile = parsePeqText(text);
    if (!profile || profile->filters.empty()) return std::nullopt;
    return std::pair{std::move(name), *profile};
}

std::string normalizedDeviceId(std::string_view id) { return id.empty() ? "default" : std::string(id); }

std::optional<std::string> jsonString(const json& value) {
    if (!value.is_string()) return std::nullopt;
    return value.get<std::string>();
}

} // namespace

std::string AutoEqEntry::displayName() const {
    const std::string sourceFolder = sourceFromPath(path);
    return sourceFolder.empty() ? model : model + " (" + sourceFolder + ")";
}

std::string AutoEqEntry::sourceDescription() const {
    return rig.empty() ? source : source + " \xC2\xB7 " + rig;
}

AutoEqCatalog::AutoEqCatalog()
    : AutoEqCatalog(ot::core::AppPaths::get().autoeqCache, ot::core::AppPaths::get().autoeqProfiles,
                    ot::core::AppPaths::get().autoeqStore, &ot::core::Settings::get()) {}

AutoEqCatalog::AutoEqCatalog(fs::path cacheDir, fs::path profilesDir, fs::path storeFile,
                             ot::core::Settings* settings)
    : _cacheDir(std::move(cacheDir)), _profilesDir(std::move(profilesDir)), _storeFile(std::move(storeFile)),
      _settings(settings) {
    loadBindings();
}

AutoEqCatalog& AutoEqCatalog::current() {
    static AutoEqCatalog catalog;
    return catalog;
}

std::vector<AutoEqEntry> AutoEqCatalog::parseIndexMarkdown(std::string_view markdown) {
    std::vector<AutoEqEntry> out;
    out.reserve(9000);
    size_t pos = 0;
    while (pos < markdown.size()) {
        size_t end = markdown.find('\n', pos);
        if (end == std::string_view::npos) end = markdown.size();
        std::string_view line = markdown.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.starts_with("- [")) continue;

        const size_t linkStart = line.find("](./");
        const size_t by = line.rfind(") by ");
        if (linkStart == std::string_view::npos || by == std::string_view::npos || by < linkStart) continue;

        AutoEqEntry entry;
        entry.model = trim(line.substr(3, linkStart - 3));
        entry.path = std::string(line.substr(linkStart + 4, by - (linkStart + 4)));
        std::string source = trim(line.substr(by + 5));
        if (const size_t on = source.find(" on "); on != std::string::npos) {
            entry.rig = trim(std::string_view(source).substr(on + 4));
            source.resize(on);
        }
        entry.source = trim(source);

        const size_t firstSlash = entry.path.find('/');
        const size_t secondSlash = firstSlash == std::string::npos ? std::string::npos : entry.path.find('/', firstSlash + 1);
        if (secondSlash != std::string::npos) {
            const std::string_view middle(entry.path.data() + firstSlash + 1, secondSlash - firstSlash - 1);
            const size_t encodedSpace = middle.rfind("%20");
            entry.form = std::string(encodedSpace == std::string_view::npos ? middle : middle.substr(encodedSpace + 3));
        }
        if (entry.model.empty() || entry.path.empty() || entry.source.empty() || entry.path.size() > 2048 ||
            entry.path.find("..") != std::string::npos || entry.path.find('\\') != std::string::npos ||
            entry.path.find(':') != std::string::npos)
            continue;
        out.push_back(std::move(entry));
    }
    return out;
}

std::vector<size_t> AutoEqCatalog::searchIndices(const std::vector<AutoEqEntry>& entries, std::string_view query,
                                                size_t limit) {
    const std::string foldedQuery = foldLatin(trim(query));
    const std::vector<std::string> queryWords = words(query);
    if (queryWords.empty() || limit == 0) return {};

    std::vector<std::pair<int, size_t>> hits;
    hits.reserve(std::min(entries.size(), limit * 4));
    for (size_t i = 0; i < entries.size(); ++i) {
        const std::string name = foldLatin(entries[i].model);
        bool allWordsMatch = true;
        for (const std::string& word : queryWords)
            allWordsMatch = allWordsMatch && name.find(word) != std::string::npos;
        if (!allWordsMatch) continue;

        int rank = 2;
        if (name.starts_with(foldedQuery)) {
            rank = 0;
        } else {
            const std::vector<std::string> nameWords = words(entries[i].model);
            if (std::any_of(nameWords.begin(), nameWords.end(), [&](const std::string& word) {
                    return word.starts_with(queryWords.front());
                }))
                rank = 1;
        }
        hits.emplace_back(rank, i);
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    std::vector<size_t> result;
    result.reserve(std::min(limit, hits.size()));
    for (const auto& [rank, index] : hits) {
        (void)rank;
        if (result.size() == limit) break;
        result.push_back(index);
    }
    return result;
}

std::string AutoEqCatalog::indexUrl() { return std::string(kResults) + "INDEX.md"; }

std::string AutoEqCatalog::profileUrl(const AutoEqEntry& entry) {
    return std::string(kResults) + entry.path + "/" + std::string(lastSegment(entry.path)) + "%20ParametricEQ.txt";
}

std::string AutoEqCatalog::pageUrl(const AutoEqEntry& entry) {
    return "https://github.com/jaakkopasanen/AutoEq/tree/master/results/" + entry.path;
}

size_t AutoEqCatalog::catalogCount() const {
    std::lock_guard lock(_mutex);
    return _entries.size();
}

std::vector<AutoEqEntry> AutoEqCatalog::search(std::string_view query, size_t limit) const {
    std::vector<AutoEqEntry> entries;
    {
        std::lock_guard lock(_mutex);
        entries = _entries;
    }
    const auto indices = searchIndices(entries, query, limit);
    std::vector<AutoEqEntry> result;
    result.reserve(indices.size());
    for (const size_t index : indices) result.push_back(std::move(entries[index]));
    return result;
}

bool AutoEqCatalog::ensureCatalog(bool forceRefresh, std::string* error) {
    {
        std::lock_guard lock(_mutex);
        if (_indexLoaded && !_entries.empty() && !forceRefresh) return true;
    }

    std::error_code ec;
    fs::create_directories(_cacheDir, ec);
    std::string cachedText;
    const fs::path indexFile = _cacheDir / L"INDEX.md";
    const bool haveCache = readLimited(indexFile, cachedText, kIndexMaxBytes);
    bool fresh = false;
    if (haveCache) {
        const auto written = fs::last_write_time(indexFile, ec);
        fresh = !ec && fs::file_time_type::clock::now() - written < kIndexFresh;
    }
    std::vector<AutoEqEntry> parsed = haveCache ? parseIndexMarkdown(cachedText) : std::vector<AutoEqEntry>{};
    if (fresh && parsed.size() >= 100 && !forceRefresh) {
        std::lock_guard lock(_mutex);
        _entries = std::move(parsed);
        _indexLoaded = true;
        return true;
    }

    std::string failure;
    const ot::core::HttpResponse response = ot::core::HttpClient::get().get(indexUrl());
    if (response.ok() && response.body.size() <= kIndexMaxBytes) {
        auto downloaded = parseIndexMarkdown(response.body);
        if (downloaded.size() >= 100) {
            ot::core::writeFileUtf8(indexFile, response.body, /*withBom=*/false);
            std::lock_guard lock(_mutex);
            _entries = std::move(downloaded);
            _indexLoaded = true;
            return true;
        }
        failure = "AutoEq returned an invalid index";
    } else {
        failure = response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error;
    }

    if (haveCache && !parsed.empty()) {
        ot::core::Log::warn("AutoEq", "index refresh failed; using the cached catalog: " + failure);
        std::lock_guard lock(_mutex);
        _entries = std::move(parsed);
        _indexLoaded = true;
        return true;
    }
    if (error) *error = failure.empty() ? "AutoEq catalog is unavailable" : failure;
    return false;
}

std::optional<PeqProfile> AutoEqCatalog::downloadProfile(const AutoEqEntry& entry, std::string* error) {
    if (entry.path.empty() || entry.path.find("..") != std::string::npos || entry.path.find('\\') != std::string::npos) {
        if (error) *error = "Invalid AutoEq profile path";
        return std::nullopt;
    }
    std::error_code ec;
    fs::create_directories(_cacheDir, ec);
    const fs::path cacheFile = _cacheDir / ot::core::toWide(cacheName(entry.path));
    if (auto cached = parseProfileFile(cacheFile)) return cached->second;

    const ot::core::HttpResponse response = ot::core::HttpClient::get().get(profileUrl(entry));
    if (!response.ok()) {
        if (error) *error = response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error;
        return std::nullopt;
    }
    if (response.body.empty() || response.body.size() > kProfileMaxBytes) {
        if (error) *error = "AutoEq profile exceeds the 64 KiB limit";
        return std::nullopt;
    }
    auto profile = parsePeqText(response.body);
    if (!profile || profile->filters.empty()) {
        if (error) *error = "AutoEq profile contains no supported filters";
        return std::nullopt;
    }
    const std::string tagged = "# Profile: " + entry.displayName() + "\n" + response.body;
    if (!ot::core::writeFileUtf8(cacheFile, tagged, /*withBom=*/true)) {
        if (error) *error = "Could not write the AutoEq profile cache";
        return std::nullopt;
    }
    return profile;
}

std::optional<PeqProfile> AutoEqCatalog::bindCatalogEntryToDevice(std::string_view deviceId,
                                                                  const AutoEqEntry& entry,
                                                                  std::string* error) {
    auto profile = downloadProfile(entry, error);
    if (!profile) return std::nullopt;
    if (!bindProfileToDevice(deviceId, entry.path)) {
        if (error) *error = "Could not save the device profile";
        return std::nullopt;
    }
    return profile;
}

bool AutoEqCatalog::bindProfileToDevice(std::string_view deviceId, std::string_view profileName) {
    const std::string key = normalizedDeviceId(deviceId);
    if (key.size() > 1024 || profileName.size() > 1024) return false;
    std::optional<std::string> previous;
    {
        std::lock_guard lock(_mutex);
        const auto old = _deviceProfiles.find(key);
        if (old != _deviceProfiles.end()) previous = old->second;
        if (profileName.empty())
            _deviceProfiles.erase(key);
        else
            _deviceProfiles[key] = std::string(profileName);
    }
    if (saveBindings()) return true;
    {
        std::lock_guard lock(_mutex);
        if (previous)
            _deviceProfiles[key] = std::move(*previous);
        else
            _deviceProfiles.erase(key);
    }
    return false;
}

bool AutoEqCatalog::unbindProfileFromDevice(std::string_view deviceId) { return bindProfileToDevice(deviceId, {}); }

std::string AutoEqCatalog::boundProfileForDevice(std::string_view deviceId) const {
    const std::string key = normalizedDeviceId(deviceId);
    std::lock_guard lock(_mutex);
    const auto found = _deviceProfiles.find(key);
    return found == _deviceProfiles.end() ? std::string{} : found->second;
}

std::optional<PeqProfile> AutoEqCatalog::profileByPath(std::string_view relativePath) const {
    if (relativePath.empty() || relativePath.size() > 2048 || relativePath.find("..") != std::string_view::npos ||
        relativePath.find('\\') != std::string_view::npos || relativePath.find(':') != std::string_view::npos)
        return std::nullopt;
    const std::string filename = cacheName(relativePath);
    if (auto parsed = parseProfileFile(_cacheDir / ot::core::toWide(filename))) return parsed->second;
    // ShadeTube 0.14.5 used this earlier (shorter) FNV offset basis. Its cache remains readable.
    uint64_t legacy = 1469598103934665603ull;
    for (const unsigned char c : relativePath) legacy = (legacy ^ c) * 1099511628211ull;
    if (auto parsed = parseProfileFile(_cacheDir / ot::core::toWide(std::format("{:016x}.txt", legacy)))) return parsed->second;
    return std::nullopt;
}

std::optional<PeqProfile> AutoEqCatalog::profileByName(std::string_view name) const {
    std::error_code ec;
    for (const fs::path& dir : {_profilesDir, _cacheDir}) {
        fs::directory_iterator it(dir, ec), end;
        if (ec) { ec.clear(); continue; }
        for (; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (!it->is_regular_file(ec) || ec) { ec.clear(); continue; }
            std::wstring extension = it->path().extension().wstring();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) {
                return static_cast<wchar_t>(std::towlower(c));
            });
            if (extension != L".txt") continue;
            auto parsed = parseProfileFile(it->path());
            if (parsed && foldLatin(parsed->first) == foldLatin(name)) return parsed->second;
        }
    }
    return std::nullopt;
}

std::optional<PeqProfile> AutoEqCatalog::profileForDevice(std::string_view deviceId) const {
    const std::string binding = boundProfileForDevice(deviceId);
    if (binding.empty()) return std::nullopt;
    if (binding.find('/') != std::string::npos || binding.find('\\') != std::string::npos)
        if (auto profile = profileByPath(binding)) return profile;
    return profileByName(binding);
}

std::map<std::wstring, PeqProfile> AutoEqCatalog::engineProfiles() const {
    std::map<std::string, std::string, std::less<>> bindings;
    {
        std::lock_guard lock(_mutex);
        bindings = _deviceProfiles;
    }
    std::map<std::wstring, PeqProfile> result;
    for (const auto& [deviceId, name] : bindings) {
        std::optional<PeqProfile> profile;
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos)
            profile = profileByPath(name);
        if (!profile) profile = profileByName(name);
        if (!profile) continue;
        std::wstring key = deviceId == "default" ? std::wstring{} : ot::core::toWide(deviceId);
        profile->enabled = true;
        result[std::move(key)] = std::move(*profile);
    }
    return result;
}

std::optional<std::string> AutoEqCatalog::importProfileFile(const fs::path& source, std::string* error) {
    std::string text;
    if (!readLimited(source, text, kProfileMaxBytes)) {
        if (error) *error = "Profile is missing, unreadable, or larger than 64 KiB";
        return std::nullopt;
    }
    const auto profile = parsePeqText(text);
    if (!profile || profile->filters.empty()) {
        if (error) *error = "File contains no supported parametric EQ filters";
        return std::nullopt;
    }
    const std::wstring filename = source.filename().wstring();
    std::wstring extension = source.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (filename.empty() || extension != L".txt") {
        if (error) *error = "Choose a .txt Equalizer APO profile";
        return std::nullopt;
    }
    std::error_code ec;
    fs::create_directories(_profilesDir, ec);
    const fs::path dest = _profilesDir / filename;
    if (!ot::core::writeFileUtf8(dest, text, /*withBom=*/true)) {
        if (error) *error = "Could not save the imported profile";
        return std::nullopt;
    }
    return ot::core::toUtf8(dest.stem().wstring());
}

void AutoEqCatalog::loadBindings() {
    std::map<std::string, std::string, std::less<>> loaded;
    if (_settings) {
        const auto it = _settings->raw().find("deviceEqProfiles");
        if (it != _settings->raw().end() && it->is_object())
            for (auto pair = it->begin(); pair != it->end(); ++pair)
                if (const auto value = jsonString(pair.value())) loaded[pair.key()] = *value;
    }

    if (const auto text = ot::core::readFileUtf8(_storeFile)) {
        const json parsed = json::parse(*text, nullptr, false);
        if (parsed.is_object()) {
            for (auto it = parsed.begin(); it != parsed.end(); ++it)
                if (const auto value = jsonString(it.value()); value && !value->empty()) loaded.try_emplace(it.key(), *value);
        } else {
            _storeCorrupt = true;
        }
    } else {
        std::error_code ec;
        _storeCorrupt = fs::exists(_storeFile, ec) && !ec;
    }

    {
        std::lock_guard lock(_mutex);
        _deviceProfiles = std::move(loaded);
    }
    if (_settings) {
        json settingsMap = json::object();
        for (const auto& [device, profile] : _deviceProfiles) settingsMap[device] = profile;
        _settings->set("deviceEqProfiles", std::move(settingsMap));
    }
}

bool AutoEqCatalog::saveBindings() {
    std::map<std::string, std::string, std::less<>> snapshot;
    {
        std::lock_guard lock(_mutex);
        snapshot = _deviceProfiles;
    }
    json stored = json::object();
    for (const auto& [device, profile] : snapshot) stored[device] = profile;
    bool storeCorrupt = false;
    {
        std::lock_guard lock(_mutex);
        storeCorrupt = _storeCorrupt;
    }
    if (storeCorrupt) ot::core::backupCorrupt(_storeFile);
    if (!ot::core::writeFileUtf8(_storeFile, stored.dump(2), /*withBom=*/true)) return false;
    {
        std::lock_guard lock(_mutex);
        _storeCorrupt = false;
    }

    if (_settings) {
        _settings->set("deviceEqProfiles", std::move(stored));
        _settings->markDirty();
    }
    return true;
}

} // namespace ot::audio
