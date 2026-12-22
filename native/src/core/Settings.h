// settings.json: every key, type and default of v0.2.1 AppSettings, held as a JSON document so unknown-to-native
// keys cannot be silently mangled and new keys are additive. Enums are plain integers on disk (v0.2.1 has no
// JsonStringEnumConverter): repeat/quality/accentMode/theme.
#pragma once

#include "core/AppPaths.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace ot::core {

class Settings {
public:
    Settings() = default;     // independent instance (tests, migration, per-account settings)
    Settings(const Settings& other);
    Settings& operator=(const Settings& other);
    Settings(Settings&& other) noexcept;
    Settings& operator=(Settings&& other) noexcept;

    static Settings& get();   // loads %LOCALAPPDATA%\OmniTune\settings.json once

    // Migration entry points (deterministic, no singletons) - used by tests and by first-run.
    static nlohmann::json defaults();
    static nlohmann::json migrate(nlohmann::json loaded);   // fills missing keys, repairs eqGains

    bool loadFrom(const fs::path& file);
    bool save() const;
    bool saveTo(const fs::path& file) const;

    const nlohmann::json& raw() const { return _doc; }
    nlohmann::json snapshot() const;
    bool damaged() const { return _damaged; }
    const std::optional<fs::path>& corruptBackup() const { return _corruptBackup; }
    std::size_t droppedUnknownKeys() const { return _droppedUnknownKeys; }

    // Typed reads with defaults (never throw, wrong type falls back).
    bool flag(std::string_view key) const;
    int integer(std::string_view key) const;
    float real(std::string_view key) const;
    std::string text(std::string_view key) const;

    void set(std::string_view key, nlohmann::json value);

    // v0.2.1 debounces saves by 500 ms (AppSettings.MarkDirty).
    void markDirty();
    void flushIfDirty(int64_t nowMs);
    uint64_t revision() const { return _revision.load(std::memory_order_acquire); }
    int64_t dirtySinceMs() const { return _dirtySinceMs.load(std::memory_order_acquire); }

    // Frequently used values, so call sites do not repeat string keys.
    float volume() const { return real("volume"); }
    bool normalizeVolume() const { return flag("normalizeVolume"); }
    int loudnessTarget() const { return integer("loudnessTarget"); }
    int audioCacheMb() const { return integer("audioCacheMb"); }
    bool exclusiveAudio() const { return flag("exclusiveAudio"); }
    std::string proxyMode() const { return text("proxyMode"); }

private:
    mutable std::mutex _mutex;
    nlohmann::json _doc;
    bool _damaged = false;
    std::optional<fs::path> _corruptBackup;
    std::size_t _droppedUnknownKeys = 0;
    std::atomic<int64_t> _dirtySinceMs{0};
    std::atomic<uint64_t> _revision{0};
};

} // namespace ot::core
