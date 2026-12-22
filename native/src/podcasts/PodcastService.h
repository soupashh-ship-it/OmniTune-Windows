#pragma once
// Full Podcast service extending ot::core::PodcastStore & PodcastChapters:
// Apple directory search & top charts, RSS/iTunes/Podlove/Podcasting 2.0 XML feed parser (30m cache),
// episode audio downloader with progress/cancellation, metered network guard (syncOnMetered),
// JSON chapters & VTT/SRT transcript loading, OPML 2.0 import/export, and SavedTimeMs tracking.

#include "catalog/Models.h"
#include "core/AppPaths.h"
#include "core/PodcastChapters.h"
#include "core/PodcastStore.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::podcasts {

struct TranscriptLink {
    std::string url;
    std::string mimeType;
    std::string language;
};

struct PodcastChapter {
    std::string title;
    int64_t startMs = 0;
    int64_t endMs = 0;
    std::string imageUrl;
    std::string url;
};

struct PodcastEpisode {
    std::string id;
    std::string showId;
    std::string showName;
    std::string title;
    std::string description;
    std::string audioUrl;
    std::string mimeType;
    int64_t publishedAt = 0;
    int seasonNumber = 0;
    int episodeNumber = 0;
    bool explicitContent = false;
    int64_t durationMs = 0;
    int64_t progressMs = 0;
    bool completed = false;
    std::filesystem::path localFile;
    std::string imageUrl;
    std::vector<PodcastChapter> chapters;
    std::string chaptersUrl;
    std::vector<TranscriptLink> transcripts;
};

struct PodcastShow {
    std::string id;
    std::string feedUrl;
    std::string name;
    std::string publisher;
    std::string description;
    std::string imageUrl;
    bool subscribed = false;
    int64_t savedTimeMs = 0;
    std::vector<PodcastEpisode> episodes;
};

class PodcastService {
public:
    using HttpGetFn = std::function<std::optional<std::string>(std::string_view url)>;

    explicit PodcastService(std::filesystem::path podcastsState = ot::core::AppPaths::get().podcastsState,
                            std::filesystem::path podcastCache = ot::core::AppPaths::get().podcastCache,
                            std::filesystem::path downloadsRoot = {});
    ~PodcastService();

    void setDownloadsRoot(std::filesystem::path dir);
    void setHttpGetForTests(HttpGetFn fn);

    std::vector<PodcastShow> subscriptions() const;
    std::optional<PodcastShow> findSubscription(std::string_view feedUrl) const;

    std::vector<PodcastShow> searchDirectory(std::string_view query, std::string_view region = "US") const;
    std::vector<PodcastShow> topCharts(std::string_view region = "us") const;
    std::optional<PodcastShow> fetchFeed(std::string_view feedUrlOrApple, bool forceRefresh = false);

    bool subscribe(const PodcastShow& show);
    bool unsubscribe(std::string_view feedUrl);
    void togglePlayed(const PodcastEpisode& ep);
    void updateProgress(std::string_view episodeId, int64_t posMs, int64_t durationMs);
    void addSavedTimeMs(std::string_view feedUrl, int64_t deltaMs);
    int64_t totalSavedTimeMs() const;

    std::vector<PodcastEpisode> recentEpisodesAcrossSubscriptions(std::size_t limit = 60) const;
    std::vector<PodcastEpisode> downloadedEpisodes() const;

    // Downloads audio file under <downloadsRoot>/Podcasts/<Show>/<Date> <Title>.<mp3|m4a>.
    // Respects syncOnMetered unless bypassMetered is true (user manual action).
    std::optional<std::filesystem::path> downloadEpisode(const PodcastEpisode& ep, bool syncOnMetered,
                                                         bool bypassMetered = true,
                                                         std::function<void(double)> onProgress = {},
                                                         const std::atomic<bool>* cancel = nullptr,
                                                         std::string* errorOut = nullptr);
    bool deleteEpisodeDownload(std::string_view episodeId);

    std::vector<PodcastChapter> loadChapters(const PodcastEpisode& ep) const;
    std::vector<ot::core::TranscriptCue> loadTranscript(const PodcastEpisode& ep,
                                                        std::string* selectedUrlOut = nullptr,
                                                        std::string* errorOut = nullptr) const;
    static std::vector<TranscriptLink> rankTranscriptLinks(const std::vector<TranscriptLink>& links);
    int importOpml(const std::filesystem::path& opmlPath, std::string* errorOut = nullptr);
    bool exportOpml(const std::filesystem::path& opmlPath) const;

    // Pure RSS/OPML parsers + Windows metered network detection exposed for testing.
    static std::optional<PodcastShow> parseRssFeedXml(std::string_view xml, std::string_view feedUrl,
                                                      ot::core::PodcastStore* store = nullptr);
    static std::vector<std::string> parseOpmlFeedUrls(std::string_view opmlXml);
    static bool isConnectionMetered();

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::podcasts
