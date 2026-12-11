#pragma once
// Searchable AutoEq headphone profiles and the v0.2.1 device-to-profile store.
#include "audio/ParametricEq.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core { class Settings; }

namespace ot::audio {

struct AutoEqEntry {
    std::string model;
    std::string source;
    std::string rig;
    std::string form;
    std::string path;   // percent-encoded path as it appears in AutoEq's INDEX.md

    std::string displayName() const;        // v0.2.1: "Model (source)"
    std::string sourceDescription() const;  // "source" or "source · rig"
};

class AutoEqCatalog {
public:
    // Default instance uses AppPaths; explicit paths keep cache and store tests isolated.
    AutoEqCatalog();
    AutoEqCatalog(std::filesystem::path cacheDir, std::filesystem::path profilesDir,
                  std::filesystem::path storeFile, core::Settings* settings = nullptr);

    static AutoEqCatalog& current();
    static std::vector<AutoEqEntry> parseIndexMarkdown(std::string_view markdown);
    static std::vector<size_t> searchIndices(const std::vector<AutoEqEntry>& entries, std::string_view query,
                                             size_t limit = 80);
    static std::string indexUrl();
    static std::string profileUrl(const AutoEqEntry& entry);
    static std::string pageUrl(const AutoEqEntry& entry);

    size_t catalogCount() const;
    std::vector<AutoEqEntry> search(std::string_view query, size_t limit = 80) const;
    // Synchronous network/cache operations; call from a worker thread in the UI.
    bool ensureCatalog(bool forceRefresh = false, std::string* error = nullptr);
    std::optional<PeqProfile> downloadProfile(const AutoEqEntry& entry, std::string* error = nullptr);
    // Downloads/caches a selected measurement and binds its exact path, avoiding duplicate model/source ambiguity.
    std::optional<PeqProfile> bindCatalogEntryToDevice(std::string_view deviceId, const AutoEqEntry& entry,
                                                       std::string* error = nullptr);

    bool bindProfileToDevice(std::string_view deviceId, std::string_view profileName);
    bool unbindProfileFromDevice(std::string_view deviceId);
    std::string boundProfileForDevice(std::string_view deviceId) const;
    std::optional<PeqProfile> profileForDevice(std::string_view deviceId) const;
    // `default` is exposed to the app as an empty WASAPI id, matching the v0.2.1 settings UI.
    std::map<std::wstring, PeqProfile> engineProfiles() const;

    // Imports an Equalizer APO / AutoEq text file into the user profile folder.
    std::optional<std::string> importProfileFile(const std::filesystem::path& source, std::string* error = nullptr);

private:
    void loadBindings();
    bool saveBindings();
    std::optional<PeqProfile> profileByName(std::string_view name) const;
    std::optional<PeqProfile> profileByPath(std::string_view relativePath) const;

    std::filesystem::path _cacheDir;
    std::filesystem::path _profilesDir;
    std::filesystem::path _storeFile;
    core::Settings* _settings = nullptr;
    mutable std::mutex _mutex;
    std::vector<AutoEqEntry> _entries;
    std::map<std::string, std::string, std::less<>> _deviceProfiles;
    bool _indexLoaded = false;
    bool _storeCorrupt = false;
};

} // namespace ot::audio
