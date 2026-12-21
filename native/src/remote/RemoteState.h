#pragma once
// Phone remote JSON payload formatters (state, queue, position, catalog lists/details), /api/i18n localization map,
// and Nayuki QR code matrix generation.
#include "catalog/Models.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::remote {

using CoverMapper = std::function<std::string(const std::string& urlOrPath)>;

inline constexpr int kCoverPx = 640;
inline constexpr int kThumbPx = 120;

std::string coverUrl(const std::vector<ot::catalog::Image>& images, int minWidth, const CoverMapper& covers);
nlohmann::json trackJson(const ot::catalog::Track& t, const CoverMapper& covers, int coverPx = kThumbPx);
nlohmann::json albumJson(const ot::catalog::Album& a, const CoverMapper& covers, int coverPx = kThumbPx);
nlohmann::json artistJson(const ot::catalog::Artist& a, const CoverMapper& covers, int coverPx = kThumbPx);
nlohmann::json playlistJson(const ot::catalog::Playlist& p, const std::string& id, const std::string& count,
                            const CoverMapper& covers, int coverPx = kThumbPx);

struct NowPlaying {
    const ot::catalog::Track* track = nullptr;
    std::string status = "idle";   // idle | resolving | buffering | playing | paused | error
    bool playing = false;
    bool live = false;
    bool podcast = false;
    std::string liveTitle;
    int64_t positionMs = 0;
    int64_t durationMs = 0;
    float speed = 1.0f;
    std::string shuffle = "off";   // off | on | smart
    std::string repeat = "off";    // off | all | one
    bool liked = false;
    bool canLike = false;
    bool hasNext = false;
    float volume = 0.7f;
    struct Accent {
        std::string base;
        std::string on;
    };
    Accent accentDark;
    Accent accentLight;
    std::string contextName;
    std::string castDevice;
    bool webPlayerMode = false;          // D8-15: "Play in this browser" paired audio mode
    std::string webPlayerStreamUrl;
};

std::string stateJson(const NowPlaying& s, const CoverMapper& covers);

struct QueueView {
    int current = -1;
    std::vector<std::pair<int, const ot::catalog::Track*>> items;
    int more = 0;
    std::string moreText;
};

std::string queueJson(const QueueView& q, const CoverMapper& covers);
std::string positionJson(int64_t positionMs, bool playing, std::string_view lyricLine);

// D8-09: Dedicated remote lyrics-clock sync payload for paired phone/browser clients.
struct LyricsSyncClock {
    int64_t positionMs = 0;
    int64_t clockEpochMs = 0;
    int64_t lyricOffsetMs = 0;
    int activeLineIndex = -1;
    bool playing = false;
    std::string activeLineText;
};
std::string lyricsSyncJson(const LyricsSyncClock& clock);

std::string hexColor(float r, float g, float b);
std::string buildRemoteI18nJson();

struct QrMatrix {
    int size = 0;
    std::vector<uint8_t> modules;   // row-major size*size, 1 = dark, 0 = light

    bool empty() const noexcept { return size <= 0 || modules.empty(); }
    bool at(int x, int y) const noexcept {
        if (x < 0 || y < 0 || x >= size || y >= size) return false;
        return modules[static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)] != 0;
    }
    friend bool operator==(const QrMatrix&, const QrMatrix&) = default;
};

QrMatrix encodeQrCode(std::string_view text);

} // namespace ot::remote
