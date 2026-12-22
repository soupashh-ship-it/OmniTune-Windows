#include "app/SocialPodcastController.h"

#include "core/Log.h"
#include "core/Util.h"
#include "ui/Clipboard.h"

#include <commdlg.h>
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace ot::app {

namespace fs = std::filesystem;

namespace {

struct CastTrustRequest {
    std::wstring name;
    std::wstring fingerprint;
    bool changed = false;
    bool accepted = false;
    bool done = false;
    std::mutex mu;
    std::condition_variable cv;
};

bool copyTextToClipboard(HWND hwnd, std::wstring_view text) {
    if (!hwnd || text.empty()) return false;
    return ot::ui::clipboard::setText(hwnd, text);
}

bool chooseOpmlOpenFile(HWND owner, fs::path& outPath) {
    static constexpr wchar_t kFilter[] = L"OPML files (*.opml;*.xml)\0*.opml;*.xml\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> buf{};
    OPENFILENAMEW dlg{};
    dlg.lStructSize = sizeof(dlg);
    dlg.hwndOwner = owner;
    dlg.lpstrFilter = kFilter;
    dlg.lpstrFile = buf.data();
    dlg.nMaxFile = static_cast<DWORD>(buf.size());
    dlg.lpstrTitle = L"Import Podcasts from OPML";
    dlg.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dlg)) return false;
    outPath = buf.data();
    return true;
}

bool chooseOpmlSaveFile(HWND owner, fs::path& outPath) {
    static constexpr wchar_t kFilter[] = L"OPML files (*.opml)\0*.opml\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> buf{};
    wcsncpy_s(buf.data(), buf.size(), L"omnitune-podcasts.opml", _TRUNCATE);
    OPENFILENAMEW dlg{};
    dlg.lStructSize = sizeof(dlg);
    dlg.hwndOwner = owner;
    dlg.lpstrFilter = kFilter;
    dlg.lpstrFile = buf.data();
    dlg.nMaxFile = static_cast<DWORD>(buf.size());
    dlg.lpstrDefExt = L"opml";
    dlg.lpstrTitle = L"Export Podcasts as OPML";
    dlg.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetSaveFileNameW(&dlg)) return false;
    outPath = buf.data();
    return true;
}

std::wstring formatUnixDateLabel(int64_t unixSec) {
    if (unixSec <= 0) return {};
    std::tm tm{};
    const __time64_t t = static_cast<__time64_t>(unixSec);
    if (::_localtime64_s(&tm, &t) != 0) return {};
    wchar_t buf[32]{};
    if (std::wcsftime(buf, 32, L"%Y-%m-%d", &tm) == 0) return {};
    return buf;
}

std::wstring formatDurationText(int64_t ms) {
    if (ms <= 0) return {};
    const int64_t secs = ms / 1000;
    const int64_t h = secs / 3600;
    const int64_t m = (secs % 3600) / 60;
    const int64_t s = secs % 60;
    wchar_t buf[32]{};
    if (h > 0) std::swprintf(buf, 32, L"%lld:%02lld:%02lld", h, m, s);
    else std::swprintf(buf, 32, L"%lld:%02lld", m, s);
    return buf;
}

std::wstring formatCastStateLabel(ot::cast::CastPlayState st) {
    switch (st) {
        case ot::cast::CastPlayState::Loading: return L"Loading...";
        case ot::cast::CastPlayState::Playing: return L"Playing";
        case ot::cast::CastPlayState::Paused: return L"Paused";
        case ot::cast::CastPlayState::Ended: return L"Ended";
        default: return L"Ready";
    }
}

std::string normalizeCastKind(std::string_view text) {
    if (text == "cast" || text == "Cast" || text == "Chromecast") return "cast";
    if (text == "sonos" || text == "Sonos") return "sonos";
    return "dlna";
}

ot::cast::CastLook castLookForKind(std::string_view kind) {
    if (kind == "sonos") return ot::cast::CastLook::Speaker;
    if (kind == "dlna") return ot::cast::CastLook::Speaker;
    return ot::cast::CastLook::Tv;
}

ot::ui::ShellState::PodcastEpisodeUiState toEpisodeUi(const ot::podcasts::PodcastEpisode& ep) {
    ot::ui::ShellState::PodcastEpisodeUiState out;
    out.id = ep.id;
    out.showId = ep.showId;
    out.showName = ot::core::toWide(ep.showName);
    out.title = ot::core::toWide(ep.title);
    out.dateLabel = formatUnixDateLabel(ep.publishedAt);
    out.durationLabel = formatDurationText(ep.durationMs);
    out.durationMs = ep.durationMs;
    out.progressMs = ep.progressMs;
    out.completed = ep.completed;
    if (!ep.localFile.empty()) {
        std::error_code ec;
        out.downloaded = fs::exists(ep.localFile, ec);
        if (out.downloaded) out.localPath = ep.localFile.wstring();
    }
    out.audioUrl = ot::core::toWide(ep.audioUrl);
    out.chaptersUrl = ot::core::toWide(ep.chaptersUrl);
    for (const auto& ch : ep.chapters) {
        out.chapters.push_back({ot::core::toWide(ch.title), ch.startMs, ch.endMs});
    }
    out.hasTranscripts = !ep.transcripts.empty();
    out.transcriptCount = ep.transcripts.size();
    return out;
}

ot::ui::ShellState::PodcastShowUiState toShowUi(const ot::podcasts::PodcastShow& show) {
    ot::ui::ShellState::PodcastShowUiState out;
    out.feedUrl = show.feedUrl;
    out.name = ot::core::toWide(show.name);
    out.publisher = ot::core::toWide(show.publisher);
    out.description = ot::core::toWide(show.description);
    out.imageUrl = ot::core::toWide(show.imageUrl);
    out.subscribed = show.subscribed;
    out.savedTimeMs = show.savedTimeMs;
    for (const auto& ep : show.episodes) out.episodes.push_back(toEpisodeUi(ep));
    return out;
}

ot::catalog::Track queueItemToCatalogTrack(const ot::core::QueueItem& qi) {
    ot::catalog::Track t;
    t.id = qi.id;
    t.videoId = qi.videoId;
    t.localPath = qi.localPath;
    t.name = qi.name;
    if (!qi.artist.empty()) t.artists.push_back({{}, qi.artist});
    t.album.name = qi.album;
    if (!qi.coverUrl.empty()) t.album.images.push_back({qi.coverUrl, 300, 300});
    t.durationMs = qi.durationMs;
    return t;
}

ot::catalog::Track shellTrackToCatalogTrack(const ot::ui::ShellState& state, const ot::core::QueueStore& queues) {
    const auto& q = queues.activeQueue();
    if (q.currentOrderIndex >= 0 && q.currentOrderIndex < static_cast<int>(q.order.size())) {
        const int itemIdx = q.order[static_cast<std::size_t>(q.currentOrderIndex)];
        if (itemIdx >= 0 && itemIdx < static_cast<int>(q.items.size())) {
            const auto& qi = q.items[static_cast<std::size_t>(itemIdx)];
            if (qi.id == state.currentTrackId || qi.localPath == state.currentTrackPath) {
                return queueItemToCatalogTrack(qi);
            }
        }
    }
    ot::catalog::Track t;
    t.id = state.currentTrackId;
    t.localPath = state.currentTrackPath;
    t.name = ot::core::toUtf8(state.nowPlayingTitle);
    const std::string artist = ot::core::toUtf8(state.nowPlayingArtist);
    if (!artist.empty()) t.artists.push_back({{}, artist});
    t.album.name = ot::core::toUtf8(state.nowPlayingAlbum);
    const std::string cover = ot::core::toUtf8(state.nowPlayingCoverSource);
    if (cover.rfind("http://", 0) == 0 || cover.rfind("https://", 0) == 0) {
        t.album.images.push_back({cover, 300, 300});
    }
    t.durationMs = static_cast<int>((std::max<int64_t>)(0, state.playbackDurationMs));
    return t;
}

ot::cast::CastTrack makeCastTrack(const ot::ui::ShellState& state, const ot::core::QueueStore& queues) {
    ot::cast::CastTrack ct;
    ct.id = state.currentTrackId;
    ct.title = ot::core::toUtf8(state.nowPlayingTitle);
    ct.artist = ot::core::toUtf8(state.nowPlayingArtist);
    ct.album = ot::core::toUtf8(state.nowPlayingAlbum);
    ct.durationMs = state.playbackDurationMs;
    if (!state.currentTrackPath.empty()) ct.localPath = fs::path(ot::core::toWide(state.currentTrackPath));
    const std::string cover = ot::core::toUtf8(state.nowPlayingCoverSource);
    if (cover.rfind("http://", 0) == 0 || cover.rfind("https://", 0) == 0) ct.coverUrl = cover;
    const auto& q = queues.activeQueue();
    if (q.currentOrderIndex >= 0 && q.currentOrderIndex < static_cast<int>(q.order.size())) {
        const int itemIdx = q.order[static_cast<std::size_t>(q.currentOrderIndex)];
        if (itemIdx >= 0 && itemIdx < static_cast<int>(q.items.size())) {
            const auto& qi = q.items[static_cast<std::size_t>(itemIdx)];
            if (ct.id.empty()) ct.id = qi.id;
            ct.videoId = qi.videoId;
            if (ct.coverUrl.empty() && !qi.coverUrl.empty()) ct.coverUrl = qi.coverUrl;
        }
    }
    return ct;
}

} // namespace

struct SharedServices {
    explicit SharedServices(const ot::core::AppPaths& paths)
        : cast(paths.cache / L"cast"),
          jam({paths.jam, paths.jamHostDat, paths.jamGuestDat}),
          blend(paths.blends),
          podcasts(paths.podcastsState, paths.podcastCache, {}) {}

    std::atomic<bool> shuttingDown{false};
    ot::cast::CastingService cast;
    ot::social::ListenTogetherService jam;
    ot::social::BlendService blend;
    ot::podcasts::PodcastService podcasts;

    std::mutex deviceMutex;
    std::vector<ot::cast::CastDevice> knownDevices;

    std::mutex podcastMutex;
    std::vector<ot::podcasts::PodcastShow> discoverShows;
    std::unordered_map<std::string, ot::podcasts::PodcastShow> fetchedShows;

    std::mutex jamActionMu;
    std::mutex podcastProgressMu;
    std::mutex trustMu;
    std::vector<std::shared_ptr<CastTrustRequest>> pendingTrustRequests;
    static constexpr std::size_t kMaxBgWorkers = 6;
    static constexpr std::size_t kMaxBgTasks = 256;
    std::mutex bgMu;
    std::condition_variable bgCv;
    std::deque<std::function<void()>> bgTasks;
    std::vector<std::thread> bgWorkers;
    std::size_t bgIdle = 0;

    std::mutex postMu;
    std::deque<std::shared_ptr<CastTrustRequest>> trustQueue;
    std::deque<std::unique_ptr<struct CastMsgPayload>> castQueue;
    std::deque<std::unique_ptr<struct SocialMsgPayload>> socialQueue;
    std::deque<std::unique_ptr<struct PodcastMsgPayload>> podcastQueue;

    bool spawn(std::function<void()> task) {
        if (!task || shuttingDown.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard<std::mutex> lock(bgMu);
            if (shuttingDown.load(std::memory_order_relaxed)) return false;
            if (bgTasks.size() >= kMaxBgTasks) {
                ot::core::Log::warn("SocialPodcast", "Background task queue full; dropping task");
                return false;
            }
            bgTasks.push_back(std::move(task));
            if (bgIdle == 0 && bgWorkers.size() < kMaxBgWorkers) {
                try {
                    bgWorkers.emplace_back([this] { workerLoop(); });
                } catch (const std::exception& ex) {
                    ot::core::Log::warn("SocialPodcast", std::string("Worker spawn failed: ") + ex.what());
                    if (bgWorkers.empty()) {
                        bgTasks.pop_back();
                        return false;
                    }
                } catch (...) {
                    ot::core::Log::warn("SocialPodcast", "Worker spawn failed");
                    if (bgWorkers.empty()) {
                        bgTasks.pop_back();
                        return false;
                    }
                }
            }
        }
        bgCv.notify_one();
        return true;
    }

    void workerLoop() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(bgMu);
                ++bgIdle;
                bgCv.wait(lock, [this] {
                    return shuttingDown.load(std::memory_order_acquire) || !bgTasks.empty();
                });
                --bgIdle;
                if (shuttingDown.load(std::memory_order_acquire) && bgTasks.empty()) return;
                if (bgTasks.empty()) continue;
                task = std::move(bgTasks.front());
                bgTasks.pop_front();
            }
            if (shuttingDown.load(std::memory_order_acquire)) continue;
            try {
                task();
            } catch (const std::exception& ex) {
                ot::core::Log::warn("SocialPodcast", std::string("Background task failed: ") + ex.what());
            } catch (...) {
                ot::core::Log::warn("SocialPodcast", "Background task failed: unknown error");
            }
        }
    }

    void shutdownPool() {
        shuttingDown.store(true, std::memory_order_release);
        std::vector<std::thread> workers;
        {
            std::lock_guard<std::mutex> lock(bgMu);
            bgTasks.clear();
            workers.swap(bgWorkers);
        }
        bgCv.notify_all();
        const auto selfId = std::this_thread::get_id();
        for (auto& t : workers) {
            if (!t.joinable()) continue;
            if (t.get_id() == selfId) t.detach();
            else t.join();
        }
        std::deque<std::shared_ptr<CastTrustRequest>> discardTrust;
        std::deque<std::unique_ptr<struct CastMsgPayload>> discardCast;
        std::deque<std::unique_ptr<struct SocialMsgPayload>> discardSocial;
        std::deque<std::unique_ptr<struct PodcastMsgPayload>> discardPodcast;
        {
            std::lock_guard<std::mutex> lock(postMu);
            discardTrust.swap(trustQueue);
            discardCast.swap(castQueue);
            discardSocial.swap(socialQueue);
            discardPodcast.swap(podcastQueue);
        }
    }

    bool postTrust(HWND target, const std::shared_ptr<CastTrustRequest>& req) {
        if (!req || !target || !::IsWindow(target) || shuttingDown.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard<std::mutex> lock(postMu);
            if (shuttingDown.load(std::memory_order_relaxed)) return false;
            trustQueue.push_back(req);
        }
        if (!::PostMessageW(target, SocialPodcastController::kCastMessage, 1, 0)) {
            std::lock_guard<std::mutex> lock(postMu);
            std::erase(trustQueue, req);
            return false;
        }
        return true;
    }

    bool postCast(HWND target, std::unique_ptr<struct CastMsgPayload> msg) {
        if (!msg || !target || !::IsWindow(target) || shuttingDown.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard<std::mutex> lock(postMu);
            if (shuttingDown.load(std::memory_order_relaxed)) return false;
            castQueue.push_back(std::move(msg));
        }
        return ::PostMessageW(target, SocialPodcastController::kCastMessage, 0, 0) != 0;
    }

    bool postSocial(HWND target, std::unique_ptr<struct SocialMsgPayload> msg) {
        if (!msg || !target || !::IsWindow(target) || shuttingDown.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard<std::mutex> lock(postMu);
            if (shuttingDown.load(std::memory_order_relaxed)) return false;
            socialQueue.push_back(std::move(msg));
        }
        return ::PostMessageW(target, SocialPodcastController::kSocialMessage, 0, 0) != 0;
    }

    bool postPodcast(HWND target, std::unique_ptr<struct PodcastMsgPayload> msg) {
        if (!msg || !target || !::IsWindow(target) || shuttingDown.load(std::memory_order_acquire)) return false;
        {
            std::lock_guard<std::mutex> lock(postMu);
            if (shuttingDown.load(std::memory_order_relaxed)) return false;
            podcastQueue.push_back(std::move(msg));
        }
        return ::PostMessageW(target, SocialPodcastController::kPodcastMessage, 0, 0) != 0;
    }

    ~SharedServices();
};

struct CastMsgPayload {
    enum class Kind { SyncStatus, Discovered, ConnectResult, TrackEnded, Toast } kind = Kind::SyncStatus;
    std::vector<ot::cast::CastDevice> devices;
    bool ok = false;
    bool isError = false;
    ot::cast::CastDevice connectedDevice;
    std::string text;
};

struct SocialMsgPayload {
    enum class Kind { JamChanged, JamRemoteState, JamGuestAdd, JamGuestTransport, BlendChanged, Toast, JamCopyLink } kind =
        Kind::JamChanged;
    bool hasCurrentTrack = false;
    ot::catalog::Track track;
    std::vector<ot::catalog::Track> queue;
    int64_t posMs = 0;
    bool playing = false;
    bool guestsCanControl = true;
    std::string action;
    std::string text;
    std::string createdBlendId;
    std::string createdBlendLink;
    bool blendSyncDone = false;
    bool ok = false;
};

struct PodcastMsgPayload {
    enum class Kind {
        SearchDone,
        ChartsDone,
        FeedDone,
        DownloadDone,
        ChaptersDone,
        TranscriptDone,
        OpmlDone,
        OpmlExportDone,
    } kind = Kind::SearchDone;
    std::vector<ot::podcasts::PodcastShow> shows;
    std::optional<ot::podcasts::PodcastShow> show;
    bool subscribeAfterFetch = false;
    int opmlAddedCount = -1;
    std::string targetId;
    fs::path localFile;
    int64_t playStartMs = 0;
    bool autoPlay = false;
    std::vector<ot::podcasts::PodcastChapter> chapters;
    std::vector<ot::core::TranscriptCue> transcriptCues;
    std::string transcriptUrl;
    std::string error;
};

SharedServices::~SharedServices() {
    shutdownPool();
}

struct SocialPodcastController::Impl {
    HWND hwnd = nullptr;
    ot::core::AppPaths paths;
    ot::core::Settings& settings;
    const ot::core::HistoryStore& history;
    const ot::core::LikedTracksStore& liked;
    const ot::core::QueueStore& queues;
    std::shared_ptr<SharedServices> svc;

    int syncedPodcastTab = 0;
    int64_t lastCastBroadcastMs = 0;
    int64_t lastJamBroadcastMs = 0;
    bool lastJamPlaying = false;
    std::string lastJamTrackId;

    std::string activePodcastEpisodeId;
    std::string activePodcastFeedUrl;
    int64_t lastPodcastProgressSentMs = 0;
    int64_t lastSilenceWallMs = 0;
    int64_t lastSilencePosMs = 0;

    Impl(HWND window, const ot::core::AppPaths& p, ot::core::Settings& s, const ot::core::HistoryStore& h,
         const ot::core::LikedTracksStore& l, const ot::core::QueueStore& q)
        : hwnd(window), paths(p), settings(s), history(h), liked(l), queues(q),
          svc(std::make_shared<SharedServices>(p)) {}


    ot::social::BlendProfile buildMyBlendProfile() const {
        std::vector<ot::catalog::Track> fallback;
        for (const auto& lt : liked.tracks()) {
            ot::catalog::Track t;
            t.id = lt.id;
            t.videoId = lt.videoId;
            t.localPath = lt.localPath;
            t.name = lt.title;
            if (!lt.artist.empty()) t.artists.push_back({{}, lt.artist});
            t.album.name = lt.album;
            t.durationMs = static_cast<int>(lt.durationMs);
            fallback.push_back(std::move(t));
        }
        std::string myName = settings.text("jamName");
        if (myName.empty()) myName = svc->jam.myName();
        return ot::social::BlendService::makeProfile(history.entries(), fallback, ot::core::nowUnixSeconds(),
                                                     svc->jam.deviceId(), std::move(myName));
    }

    void syncCastUi(ot::ui::ShellState& state) {
        const auto st = svc->cast.status();
        const auto active = svc->cast.activeDevice();
        state.castConnected = st.connected && active.has_value();
        state.castPlaying = st.state == ot::cast::CastPlayState::Playing;
        state.castPositionMs = st.positionMs;
        state.castDurationMs = st.durationMs;
        state.castVolumePercent = st.volumePercent;
        state.castStateText = formatCastStateLabel(st.state);
        if (active) {
            state.castActiveDeviceId = active->id;
            state.castActiveDeviceName = ot::core::toWide(active->name);
            state.castActiveKind = ot::core::toWide(active->kindDisplay());
        } else {
            state.castActiveDeviceId.clear();
            state.castActiveDeviceName.clear();
            state.castActiveKind.clear();
        }
        std::lock_guard<std::mutex> lock(svc->deviceMutex);
        state.castDevices.clear();
        for (const auto& d : svc->knownDevices) {
            ot::ui::ShellState::CastDeviceUiState row;
            row.id = d.id;
            row.name = ot::core::toWide(d.name);
            row.address = ot::core::toWide(d.address);
            row.kind = d.kindDisplay();
            row.look = static_cast<int>(d.look);
            row.active = active && active->id == d.id;
            state.castDevices.push_back(std::move(row));
        }
    }

    void syncJamUi(ot::ui::ShellState& state) {
        const auto snap = svc->jam.snapshot();
        state.jamActive = snap.active;
        state.jamIsHost = snap.isHost;
        state.jamConnected = snap.connected;
        state.jamRoomCode = ot::core::toWide(snap.roomCode);
        state.jamInviteLink = ot::core::toWide(snap.inviteLink);
        state.jamBroker = ot::core::toWide(snap.activeBroker);
        state.jamSyncStatus = ot::core::toWide(snap.syncStatusText);
        state.jamGuestsCanControl = snap.guestsCanControl;
        auto previousMembers = std::move(state.jamMembers);
        state.jamMembers.clear();
        for (const auto& m : snap.members) {
            state.jamMembers.push_back({m.deviceId, ot::core::toWide(m.name), m.online, m.host});
        }
        if (state.jamMembers != previousMembers) ++state.socialDataRevision;
    }

    void syncBlendUi(ot::ui::ShellState& state) {
        const auto list = svc->blend.blends();
        auto previousBlends = std::move(state.blendRecords);
        state.blendRecords.clear();
        for (const auto& b : list) {
            ot::ui::ShellState::BlendRecordUiState uiRec;
            uiRec.id = b.id;
            uiRec.link = ot::core::toWide(b.link);
            const auto profiles = b.activeProfiles();
            const auto mix = ot::social::BlendService::buildMix(profiles);
            uiRec.matchPercent = mix.matchPercent;
            uiRec.sharedCount = mix.sharedCount;
            std::wstring label;
            for (const auto& n : mix.names) {
                if (n.empty()) continue;
                if (!label.empty()) label += L" + ";
                label += ot::core::toWide(n);
            }
            if (label.empty()) label = ot::core::toWide(b.id.substr(0, (std::min<std::size_t>)(8, b.id.size())));
            uiRec.membersLabel = std::move(label);
            for (const auto& r : mix.rows) {
                ot::ui::ShellState::BlendMixTrackUiState tr;
                tr.id = !r.track.id.empty() ? r.track.id : r.track.videoId;
                tr.title = ot::core::toWide(r.track.name);
                tr.artist = ot::core::toWide(r.track.artistLine());
                tr.subtitle = ot::core::toWide(r.track.album.name);
                tr.shared = r.fromMembers.size() >= 2;
                tr.durationMs = r.track.durationMs;
                uiRec.rows.push_back(std::move(tr));
            }
            state.blendRecords.push_back(std::move(uiRec));
        }
        if (state.blendRecords != previousBlends) ++state.socialDataRevision;
        if (!state.blendRecords.empty()) {
            const bool found = std::any_of(state.blendRecords.begin(), state.blendRecords.end(),
                                           [&](const auto& r) { return r.id == state.selectedBlendId; });
            if (!found) state.selectedBlendId = state.blendRecords.front().id;
        } else {
            state.selectedBlendId.clear();
        }
    }

    std::optional<ot::podcasts::PodcastEpisode> findPodcastEpisode(std::string_view epId,
                                                                   std::string* feedUrlOut = nullptr) const {
        for (const auto& show : svc->podcasts.subscriptions()) {
            for (const auto& ep : show.episodes) {
                if (ep.id == epId) {
                    if (feedUrlOut) *feedUrlOut = show.feedUrl;
                    return ep;
                }
            }
        }
        std::lock_guard<std::mutex> lock(svc->podcastMutex);
        for (const auto& [url, show] : svc->fetchedShows) {
            for (const auto& ep : show.episodes) {
                if (ep.id == epId) {
                    if (feedUrlOut) *feedUrlOut = url;
                    return ep;
                }
            }
        }
        for (const auto& show : svc->discoverShows) {
            for (const auto& ep : show.episodes) {
                if (ep.id == epId) {
                    if (feedUrlOut) *feedUrlOut = show.feedUrl;
                    return ep;
                }
            }
        }
        return std::nullopt;
    }

    void syncPodcastsUi(ot::ui::ShellState& state) {
        struct ChangeGuard {
            ot::ui::ShellState& state;
            std::vector<ot::ui::ShellState::PodcastShowUiState> shows, discover;
            std::vector<ot::ui::ShellState::PodcastEpisodeUiState> episodes;
            ~ChangeGuard() {
                if (shows != state.podcastShows || discover != state.podcastDiscoverShows ||
                    episodes != state.podcastEpisodes) ++state.podcastDataRevision;
            }
        } previous{state, std::move(state.podcastShows), std::move(state.podcastDiscoverShows),
                   std::move(state.podcastEpisodes)};
        const auto subs = svc->podcasts.subscriptions();
        state.podcastShows.clear();
        for (const auto& s : subs) state.podcastShows.push_back(toShowUi(s));
        state.podcastSavedTimeMs = svc->podcasts.totalSavedTimeMs();

        {
            std::lock_guard<std::mutex> lock(svc->podcastMutex);
            state.podcastDiscoverShows.clear();
            for (auto s : svc->discoverShows) {
                s.subscribed = svc->podcasts.findSubscription(s.feedUrl).has_value();
                state.podcastDiscoverShows.push_back(toShowUi(s));
            }
        }

        state.podcastEpisodes.clear();
        if (state.podcastTab == 2) {
            for (const auto& ep : svc->podcasts.downloadedEpisodes()) state.podcastEpisodes.push_back(toEpisodeUi(ep));
            return;
        }
        if (state.podcastTab == 1 && !state.selectedPodcastFeedUrl.empty()) {
            std::lock_guard<std::mutex> lock(svc->podcastMutex);
            if (const auto it = svc->fetchedShows.find(state.selectedPodcastFeedUrl); it != svc->fetchedShows.end()) {
                for (const auto& ep : it->second.episodes) state.podcastEpisodes.push_back(toEpisodeUi(ep));
                return;
            }
        }
        if (!state.selectedPodcastFeedUrl.empty()) {
            if (const auto sub = svc->podcasts.findSubscription(state.selectedPodcastFeedUrl)) {
                for (const auto& ep : sub->episodes) state.podcastEpisodes.push_back(toEpisodeUi(ep));
                return;
            }
            std::lock_guard<std::mutex> lock(svc->podcastMutex);
            if (const auto it = svc->fetchedShows.find(state.selectedPodcastFeedUrl); it != svc->fetchedShows.end()) {
                for (const auto& ep : it->second.episodes) state.podcastEpisodes.push_back(toEpisodeUi(ep));
                return;
            }
        }
        for (const auto& ep : svc->podcasts.recentEpisodesAcrossSubscriptions(60)) {
            state.podcastEpisodes.push_back(toEpisodeUi(ep));
        }
    }
};

SocialPodcastController::SocialPodcastController(HWND hwnd, const ot::core::AppPaths& paths, ot::core::Settings& settings,
                                                 const ot::core::HistoryStore& history,
                                                 const ot::core::LikedTracksStore& liked,
                                                 const ot::core::QueueStore& queues)
    : _impl(std::make_unique<Impl>(hwnd, paths, settings, history, liked, queues)) {
    auto shared = _impl->svc;
    HWND target = _impl->hwnd;

    shared->cast.onTrustCertificate = [shared, target](const ot::cast::CastDevice& device,
                                                        std::string_view fingerprint, bool changed) {
        if (!target || !::IsWindow(target) || shared->shuttingDown.load(std::memory_order_acquire)) return false;
        auto req = std::make_shared<CastTrustRequest>();
        req->name = ot::core::toWide(device.name);
        req->fingerprint = ot::core::toWide(fingerprint);
        req->changed = changed;
        {
            std::lock_guard<std::mutex> lock(shared->trustMu);
            if (shared->shuttingDown.load(std::memory_order_acquire)) return false;
            shared->pendingTrustRequests.push_back(req);
        }
        if (!shared->postTrust(target, req)) {
            std::lock_guard<std::mutex> lock(shared->trustMu);
            std::erase(shared->pendingTrustRequests, req);
            return false;
        }
        bool accepted = false;
        {
            std::unique_lock<std::mutex> lock(req->mu);
            req->cv.wait(lock, [&] {
                return req->done || shared->shuttingDown.load(std::memory_order_acquire);
            });
            accepted = !shared->shuttingDown.load(std::memory_order_acquire) && req->accepted;
        }
        std::lock_guard<std::mutex> lock(shared->trustMu);
        std::erase(shared->pendingTrustRequests, req);
        return accepted;
    };

    shared->cast.onChanged = [shared, target] {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<CastMsgPayload>();
        msg->kind = CastMsgPayload::Kind::SyncStatus;
        (void)shared->postCast(target, std::move(msg));
    };
    shared->cast.onTrackEnded = [shared, target] {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<CastMsgPayload>();
        msg->kind = CastMsgPayload::Kind::TrackEnded;
        (void)shared->postCast(target, std::move(msg));
    };
    shared->cast.onToast = [shared, target](std::string text, bool isError) {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<CastMsgPayload>();
        msg->kind = CastMsgPayload::Kind::Toast;
        msg->text = std::move(text);
        msg->isError = isError;
        (void)shared->postCast(target, std::move(msg));
    };

    shared->jam.onChanged = [shared, target] {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<SocialMsgPayload>();
        msg->kind = SocialMsgPayload::Kind::JamChanged;
        (void)shared->postSocial(target, std::move(msg));
    };
    shared->jam.onRemoteState = [shared, target](const ot::catalog::Track* current,
                                                 const std::vector<ot::catalog::Track>& q, int64_t posMs, bool playing,
                                                 bool guestsCanControl) {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<SocialMsgPayload>();
        msg->kind = SocialMsgPayload::Kind::JamRemoteState;
        if (current) {
            msg->hasCurrentTrack = true;
            msg->track = *current;
        }
        msg->queue = q;
        msg->posMs = posMs;
        msg->playing = playing;
        msg->guestsCanControl = guestsCanControl;
        (void)shared->postSocial(target, std::move(msg));
    };
    shared->jam.onGuestAddRequest = [shared, target](const ot::catalog::Track& t, std::string guestName) {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<SocialMsgPayload>();
        msg->kind = SocialMsgPayload::Kind::JamGuestAdd;
        msg->track = t;
        msg->text = std::move(guestName);
        (void)shared->postSocial(target, std::move(msg));
    };
    shared->jam.onGuestTransportRequest = [shared, target](std::string action, int64_t posMs) {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<SocialMsgPayload>();
        msg->kind = SocialMsgPayload::Kind::JamGuestTransport;
        msg->action = std::move(action);
        msg->posMs = posMs;
        (void)shared->postSocial(target, std::move(msg));
    };
    shared->jam.onToast = [shared, target](std::string text) {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<SocialMsgPayload>();
        msg->kind = SocialMsgPayload::Kind::Toast;
        msg->text = std::move(text);
        (void)shared->postSocial(target, std::move(msg));
    };

    shared->blend.onChanged = [shared, target] {
        if (!target || shared->shuttingDown.load(std::memory_order_relaxed)) return;
        auto msg = std::make_unique<SocialMsgPayload>();
        msg->kind = SocialMsgPayload::Kind::BlendChanged;
        (void)shared->postSocial(target, std::move(msg));
    };
}

SocialPodcastController::~SocialPodcastController() { stop(); }

void SocialPodcastController::initialize(ot::ui::ShellState& state, bool allowBackgroundNetwork) {
    const std::string dlDir = _impl->settings.text("downloadsDir");
    if (!dlDir.empty()) _impl->svc->podcasts.setDownloadsRoot(fs::path(ot::core::toWide(dlDir)));

    const std::string jamName = _impl->settings.text("jamName");
    if (!jamName.empty()) _impl->svc->jam.setMyName(jamName);
    const std::string jamBroker = _impl->settings.text("jamBroker");
    if (!jamBroker.empty()) {
        _impl->svc->jam.setPreferredBroker(jamBroker);
        _impl->svc->blend.setDefaultBroker(jamBroker);
    }

    const std::string savedCastId = _impl->settings.text("castDevice");
    const std::string savedCastAddr = _impl->settings.text("castDeviceAddress");
    if (!savedCastId.empty() && !savedCastAddr.empty()) {
        ot::cast::CastDevice dev;
        dev.id = savedCastId;
        dev.name = _impl->settings.text("castDeviceName");
        if (dev.name.empty()) dev.name = savedCastAddr;
        dev.address = savedCastAddr;
        dev.ip = savedCastAddr;
        dev.kind = normalizeCastKind(_impl->settings.text("castDeviceKind"));
        dev.look = castLookForKind(dev.kind);
        std::lock_guard<std::mutex> lock(_impl->svc->deviceMutex);
        _impl->svc->knownDevices.push_back(std::move(dev));
    }

    _impl->svc->blend.load();
    _impl->syncCastUi(state);
    _impl->syncJamUi(state);
    _impl->syncBlendUi(state);
    state.podcastMeteredConnection = ot::podcasts::PodcastService::isConnectionMetered();
    const auto subs = _impl->svc->podcasts.subscriptions();
    if (state.selectedPodcastFeedUrl.empty() && !subs.empty()) state.selectedPodcastFeedUrl = subs.front().feedUrl;
    _impl->syncPodcastsUi(state);

    if (allowBackgroundNetwork) {
        auto shared = _impl->svc;
        shared->spawn([shared] {
            if (!shared->shuttingDown.load(std::memory_order_relaxed)) {
                shared->jam.tryResumeSession();
            }
        });
    }
}

void SocialPodcastController::stop() {
    if (!_impl || !_impl->svc) return;
    _impl->svc->shuttingDown.store(true, std::memory_order_release);
    std::vector<std::shared_ptr<CastTrustRequest>> pending;
    {
        std::lock_guard<std::mutex> lock(_impl->svc->trustMu);
        pending.swap(_impl->svc->pendingTrustRequests);
    }
    for (const auto& req : pending) {
        {
            std::lock_guard<std::mutex> lock(req->mu);
            req->accepted = false;
            req->done = true;
        }
        req->cv.notify_all();
    }
    _impl->svc->cast.disconnect(false);
    _impl->svc->shutdownPool();
}

bool SocialPodcastController::isCastConnected() const {
    return _impl && _impl->svc && _impl->svc->cast.isConnected();
}

bool SocialPodcastController::isJamHost() const {
    if (!_impl || !_impl->svc) return false;
    const auto s = _impl->svc->jam.snapshot();
    return s.active && s.isHost;
}

void SocialPodcastController::updateDownloadsDirectory(const fs::path& dir) {
    if (_impl && _impl->svc) _impl->svc->podcasts.setDownloadsRoot(dir);
}

void SocialPodcastController::onLocalTrackStarted(const ot::ui::ShellState& state) {
    if (!_impl || !_impl->svc) return;
    if (_impl->svc->cast.isConnected() && state.playbackActive) {
        const ot::cast::CastTrack ct = makeCastTrack(state, _impl->queues);
        auto shared = _impl->svc;
        shared->spawn([shared, ct] {
            if (!shared->shuttingDown.load(std::memory_order_relaxed)) shared->cast.playTrack(ct, 0, true);
        });
    }
    const auto snap = _impl->svc->jam.snapshot();
    if (snap.active && snap.isHost) {
        const ot::catalog::Track cur = shellTrackToCatalogTrack(state, _impl->queues);
        std::vector<ot::catalog::Track> upcoming;
        for (const auto& qi : _impl->queues.upcomingItems()) {
            if (upcoming.size() >= 25) break;
            upcoming.push_back(queueItemToCatalogTrack(qi));
        }
        const bool hasCur = state.playbackActive;
        const int64_t posMs = state.playbackPositionMs;
        const bool playing = state.playbackPlaying;
        auto shared = _impl->svc;
        shared->spawn([shared, hasCur, cur, upcoming = std::move(upcoming), posMs, playing] {
            std::lock_guard<std::mutex> lock(shared->jamActionMu);
            if (!shared->shuttingDown.load(std::memory_order_acquire)) {
                shared->jam.broadcastHostState(hasCur ? &cur : nullptr, upcoming, posMs, playing, false);
            }
        });
        _impl->lastJamBroadcastMs = ot::core::nowUnixMs();
        _impl->lastJamPlaying = state.playbackPlaying;
        _impl->lastJamTrackId = state.currentTrackId;
    }
}

bool SocialPodcastController::handleWindowMessage(UINT message, WPARAM wparam, LPARAM lparam, ot::ui::ShellState& state,
                                                  const SocialPlaybackActions& actions) {
    if (message == kCastMessage && wparam == 1) {
        std::deque<std::shared_ptr<CastTrustRequest>> batch;
        {
            std::lock_guard<std::mutex> lock(_impl->svc->postMu);
            batch.swap(_impl->svc->trustQueue);
        }
        for (auto& request : batch) {
            if (!request) continue;
            bool accepted = false;
            if (!_impl->svc->shuttingDown.load(std::memory_order_acquire) && _impl->hwnd && ::IsWindow(_impl->hwnd)) {
                const std::wstring body = L"Receiver: " + request->name +
                                          L"\n\nVerify this SHA-256 certificate fingerprint with the receiver before trusting it.\n\n" +
                                          request->fingerprint + L"\n\nA changed certificate requires re-pairing.";
                TASKDIALOGCONFIG config{};
                config.cbSize = sizeof(config);
                config.hwndParent = _impl->hwnd;
                config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
                config.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON;
                config.pszWindowTitle = L"Cast certificate trust";
                config.pszMainInstruction = request->changed ? L"Re-pair this Cast receiver?" : L"Trust this Cast receiver?";
                config.pszContent = body.c_str();
                int button = IDNO;
                accepted = SUCCEEDED(::TaskDialogIndirect(&config, &button, nullptr, nullptr)) && button == IDYES;
            }
            {
                std::lock_guard<std::mutex> lock(request->mu);
                request->accepted = accepted;
                request->done = true;
            }
            request->cv.notify_all();
        }
        return true;
    }
    if (message == kCastMessage) {
        std::deque<std::unique_ptr<CastMsgPayload>> batch;
        {
            std::lock_guard<std::mutex> lock(_impl->svc->postMu);
            batch.swap(_impl->svc->castQueue);
        }
        for (auto& p : batch) {
            if (!p) continue;
        if (p->kind == CastMsgPayload::Kind::Discovered) {
            state.castDiscovering = false;
            {
                std::lock_guard<std::mutex> lock(_impl->svc->deviceMutex);
                _impl->svc->knownDevices = std::move(p->devices);
            }
            _impl->syncCastUi(state);
        } else if (p->kind == CastMsgPayload::Kind::ConnectResult) {
            if (p->ok) {
                _impl->settings.set("castDevice", p->connectedDevice.id);
                _impl->settings.set("castDeviceName", p->connectedDevice.name);
                _impl->settings.set("castDeviceAddress", p->connectedDevice.address);
                _impl->settings.set("castDeviceKind", p->connectedDevice.kind);
                _impl->settings.save();
                if (state.playbackPlaying && actions.pauseLocal) actions.pauseLocal();
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  L"Casting to " + ot::core::toWide(p->connectedDevice.name), ot::core::nowUnixMs());
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                  p->text.empty() ? std::wstring(L"Could not connect to speaker.")
                                                  : ot::core::toWide(p->text),
                                  ot::core::nowUnixMs());
            }
            _impl->syncCastUi(state);
        } else if (p->kind == CastMsgPayload::Kind::SyncStatus) {
            _impl->syncCastUi(state);
        } else if (p->kind == CastMsgPayload::Kind::TrackEnded) {
            _impl->syncCastUi(state);
            if (actions.advanceQueue) actions.advanceQueue();
        } else if (p->kind == CastMsgPayload::Kind::Toast && !p->text.empty()) {
            ot::ui::pushToast(state, p->isError ? ot::ui::ToastKind::Error : ot::ui::ToastKind::Info,
                              ot::core::toWide(p->text), ot::core::nowUnixMs());
        }
        }
        return true;
    }

    if (message == kSocialMessage) {
        std::deque<std::unique_ptr<SocialMsgPayload>> batch;
        {
            std::lock_guard<std::mutex> lock(_impl->svc->postMu);
            batch.swap(_impl->svc->socialQueue);
        }
        for (auto& p : batch) {
            if (!p) continue;
        if (p->kind == SocialMsgPayload::Kind::JamChanged) {
            _impl->syncJamUi(state);
        } else if (p->kind == SocialMsgPayload::Kind::JamRemoteState) {
            _impl->syncJamUi(state);
            if (actions.applyJamRemoteState) {
                actions.applyJamRemoteState(p->hasCurrentTrack ? &p->track : nullptr, p->queue, p->posMs, p->playing);
            }
        } else if (p->kind == SocialMsgPayload::Kind::JamGuestAdd) {
            if (actions.enqueueTrack && actions.enqueueTrack(p->track)) {
                const std::string tid = !p->track.id.empty() ? p->track.id : p->track.videoId;
                const uint64_t nextSeq = state.jamQueueAttributions.empty()
                                             ? 1ull
                                             : (std::get<2>(state.jamQueueAttributions.back()) + 1ull);
                state.jamQueueAttributions.emplace_back(tid, ot::core::toWide(p->text), nextSeq);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  ot::core::toWide(p->text) + L" queued " + ot::core::toWide(p->track.name),
                                  ot::core::nowUnixMs());
            }
        } else if (p->kind == SocialMsgPayload::Kind::JamGuestTransport) {
            if (p->action == "toggle" && actions.toggleLocal) actions.toggleLocal();
            else if (p->action == "seek" && actions.seekLocal) actions.seekLocal(p->posMs);
            else if (p->action == "next" && actions.advanceQueue) actions.advanceQueue();
        } else if (p->kind == SocialMsgPayload::Kind::BlendChanged) {
            if (p->blendSyncDone) {
                state.blendBusy = false;
                if (!p->createdBlendId.empty()) state.selectedBlendId = p->createdBlendId;
                if (!p->createdBlendLink.empty()) {
                    copyTextToClipboard(_impl->hwnd, ot::core::toWide(p->createdBlendLink));
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Blend ready — invite link copied to clipboard.", ot::core::nowUnixMs());
                } else if (!p->text.empty()) {
                    ot::ui::pushToast(state, p->ok ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                                      ot::core::toWide(p->text), ot::core::nowUnixMs());
                }
            }
            _impl->syncBlendUi(state);
        } else if (p->kind == SocialMsgPayload::Kind::Toast && !p->text.empty()) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::toWide(p->text), ot::core::nowUnixMs());
        } else if (p->kind == SocialMsgPayload::Kind::JamCopyLink && !p->text.empty()) {
            copyTextToClipboard(_impl->hwnd, ot::core::toWide(p->text));
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"New Jam invite copied.", ot::core::nowUnixMs());
            _impl->syncJamUi(state);
        }
        }
        return true;
    }

    if (message == kPodcastMessage) {
        std::deque<std::unique_ptr<PodcastMsgPayload>> batch;
        {
            std::lock_guard<std::mutex> lock(_impl->svc->postMu);
            batch.swap(_impl->svc->podcastQueue);
        }
        for (auto& p : batch) {
            if (!p) continue;
        if (p->kind == PodcastMsgPayload::Kind::TranscriptDone) {
            if (p->targetId == state.podcastTranscriptEpisodeId) {
                state.podcastTranscriptLoading = false;
                state.podcastTranscriptCues.clear();
                state.podcastTranscriptCues.reserve(p->transcriptCues.size());
                for (const auto& cue : p->transcriptCues) {
                    std::wstring line = ot::core::toWide(cue.text);
                    if (!cue.speaker.empty()) {
                        line = ot::core::toWide(cue.speaker) + L": " + line;
                    }
                    if (!line.empty()) state.podcastTranscriptCues.emplace_back(cue.startMs, std::move(line));
                }
                if (!state.podcastTranscriptCues.empty()) {
                    state.podcastTranscriptStatus = std::to_wstring(state.podcastTranscriptCues.size()) + L" cues synced";
                    state.podcastTranscriptFollowPlayback = true;
                } else {
                    state.podcastTranscriptStatus = p->error.empty()
                        ? std::wstring(L"No readable transcript cues found.")
                        : ot::core::toWide(p->error);
                }
                ++state.podcastDataRevision;
            }
            continue;
        }
        state.podcastLoading = false;
        if (p->kind == PodcastMsgPayload::Kind::SearchDone || p->kind == PodcastMsgPayload::Kind::ChartsDone) {
            {
                std::lock_guard<std::mutex> lock(_impl->svc->podcastMutex);
                _impl->svc->discoverShows = p->shows;
            }
            state.podcastTab = 1;
            _impl->syncedPodcastTab = 1;
            if (!p->error.empty() && p->shows.empty()) {
                state.podcastStatus = ot::core::toWide(p->error);
            } else {
                state.podcastStatus = p->shows.empty()
                                          ? L"No podcasts found."
                                          : std::to_wstring(p->shows.size()) + L" show(s) found";
            }
            if (p->kind == PodcastMsgPayload::Kind::ChartsDone) {
                state.selectedPodcastFeedUrl.clear();
            } else if (!p->shows.empty()) {
                const std::string feed = p->shows.front().feedUrl;
                state.selectedPodcastFeedUrl = feed;
                if (!feed.empty()) state.requestPodcastOpenFeedUrl = feed;
            }
            _impl->syncPodcastsUi(state);
        } else if (p->kind == PodcastMsgPayload::Kind::FeedDone) {
            if (p->show) {
                {
                    std::lock_guard<std::mutex> lock(_impl->svc->podcastMutex);
                    _impl->svc->fetchedShows[p->show->feedUrl] = *p->show;
                }
                if (p->subscribeAfterFetch) _impl->svc->podcasts.subscribe(*p->show);
                state.selectedPodcastFeedUrl = p->show->feedUrl;
                state.podcastStatus = ot::core::toWide(p->show->name);
            } else if (!p->error.empty()) {
                state.podcastStatus = ot::core::toWide(p->error);
            }
            _impl->syncPodcastsUi(state);
        } else if (p->kind == PodcastMsgPayload::Kind::OpmlDone) {
            ot::ui::pushToast(state, p->opmlAddedCount >= 0 ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                              p->opmlAddedCount >= 0
                                  ? (L"Imported " + std::to_wstring(p->opmlAddedCount) + L" podcast(s) from OPML.")
                                  : ot::core::toWide(p->error),
                              ot::core::nowUnixMs());
            _impl->syncPodcastsUi(state);
        } else if (p->kind == PodcastMsgPayload::Kind::OpmlExportDone) {
            const bool ok = p->opmlAddedCount > 0;
            ot::ui::pushToast(state, ok ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                              ok ? L"Exported podcast OPML." : L"Could not export OPML.", ot::core::nowUnixMs());
        } else if (p->kind == PodcastMsgPayload::Kind::DownloadDone) {
            if (!p->localFile.empty()) {
                if (p->autoPlay && actions.playLocalFile) {
                    if (const auto ep = _impl->findPodcastEpisode(p->targetId)) {
                        if (actions.playLocalFile(p->localFile, ep->title, ep->showName, ep->durationMs, p->playStartMs,
                                                  "pod:" + ep->id)) {
                            _impl->activePodcastEpisodeId = ep->id;
                            std::string f;
                            _impl->findPodcastEpisode(ep->id, &f);
                            _impl->activePodcastFeedUrl = f;
                            _impl->lastSilencePosMs = p->playStartMs;
                            _impl->lastSilenceWallMs = ot::core::nowUnixMs();
                            if (!ep->transcripts.empty()) {
                                state.requestPodcastLoadTranscriptEpisodeId = ep->id;
                            } else {
                                state.podcastTranscriptEpisodeId = ep->id;
                                state.podcastTranscriptEpisodeTitle = ot::core::toWide(ep->title);
                                state.podcastTranscriptCues.clear();
                                state.podcastTranscriptLoading = false;
                                state.podcastTranscriptStatus.clear();
                                state.nowPlayingShowTranscript = false;
                            }
                        }
                    }
                } else {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Podcast episode downloaded.",
                                      ot::core::nowUnixMs());
                }
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                  p->error.empty() ? std::wstring(L"Podcast download failed.")
                                                   : ot::core::toWide(p->error),
                                  ot::core::nowUnixMs());
            }
            _impl->syncPodcastsUi(state);
        } else if (p->kind == PodcastMsgPayload::Kind::ChaptersDone) {
            for (auto& ep : state.podcastEpisodes) {
                if (ep.id != p->targetId) continue;
                std::vector<ot::ui::ShellState::PodcastChapterUiState> chapters;
                for (const auto& ch : p->chapters)
                    chapters.push_back({ot::core::toWide(ch.title), ch.startMs, ch.endMs});
                if (ep.chapters != chapters) {
                    ep.chapters = std::move(chapters);
                    ++state.podcastDataRevision;
                }
            }
            {
                std::lock_guard<std::mutex> lock(_impl->svc->podcastMutex);
                for (auto& [_, show] : _impl->svc->fetchedShows) {
                    for (auto& ep : show.episodes) {
                        if (ep.id == p->targetId) ep.chapters = p->chapters;
                    }
                }
            }
        }
        }
        return true;
    }

    return false;
}

bool SocialPodcastController::drainRequests(ot::ui::ShellState& state, const SocialPlaybackActions& actions) {
    bool handled = false;

    if (state.podcastTab != _impl->syncedPodcastTab) {
        _impl->syncedPodcastTab = state.podcastTab;
        _impl->syncPodcastsUi(state);
        handled = true;
    }

    // ---- Cast ----
    if (state.requestCastDiscover) {
        state.requestCastDiscover = false;
        state.castDiscovering = true;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target] {
            auto msg = std::make_unique<CastMsgPayload>();
            msg->kind = CastMsgPayload::Kind::Discovered;
            msg->devices = shared->cast.discover(2400);
            if (!shared->shuttingDown.load(std::memory_order_relaxed) && target) {
                (void)shared->postCast(target, std::move(msg));
            }
        });
        handled = true;
    }
    if (!state.requestCastConnectId.empty()) {
        const std::string cid = std::move(state.requestCastConnectId);
        state.requestCastConnectId.clear();
        std::optional<ot::cast::CastDevice> found;
        {
            std::lock_guard<std::mutex> lock(_impl->svc->deviceMutex);
            for (const auto& d : _impl->svc->knownDevices) {
                if (d.id == cid) {
                    found = d;
                    break;
                }
            }
        }
        if (found) {
            const bool hasTrack = state.playbackActive;
            const ot::cast::CastTrack ct = makeCastTrack(state, _impl->queues);
            const int64_t posMs = state.playbackPositionMs;
            const bool autoplay = state.playbackPlaying;
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            shared->spawn([shared, target, dev = *found, ct, hasTrack, posMs, autoplay] {
                std::string err;
                const bool ok = shared->cast.connect(dev, hasTrack ? &ct : nullptr, posMs, autoplay, &err);
                auto msg = std::make_unique<CastMsgPayload>();
                msg->kind = CastMsgPayload::Kind::ConnectResult;
                msg->ok = ok;
                msg->connectedDevice = dev;
                msg->text = std::move(err);
                if (!shared->shuttingDown.load(std::memory_order_relaxed) && target) {
                    (void)shared->postCast(target, std::move(msg));
                }
            });
        }
        handled = true;
    }
    if (state.requestCastTogglePause) {
        state.requestCastTogglePause = false;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target] {
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            shared->cast.togglePause();
            if (!shared->shuttingDown.load(std::memory_order_acquire) && target) {
                auto msg = std::make_unique<CastMsgPayload>();
                msg->kind = CastMsgPayload::Kind::SyncStatus;
                (void)shared->postCast(target, std::move(msg));
            }
        });
        handled = true;
    }
    if (state.requestCastDisconnect) {
        state.requestCastDisconnect = false;
        const int64_t resumePosMs = state.castPositionMs;
        const bool wasPlaying = state.castPlaying;
        _impl->svc->cast.disconnect(true);
        _impl->syncCastUi(state);
        if (wasPlaying && !state.currentTrackPath.empty() && actions.seekLocal && actions.toggleLocal &&
            !state.playbackPlaying) {
            actions.seekLocal(resumePosMs);
            actions.toggleLocal();
        }
        ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Cast disconnected.", ot::core::nowUnixMs());
        handled = true;
    }
    if (state.requestCastVolumeDelta != 0) {
        const int nextVol = std::clamp(state.castVolumePercent + state.requestCastVolumeDelta, 0, 100);
        state.requestCastVolumeDelta = 0;
        state.castVolumePercent = nextVol;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, nextVol] {
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            shared->cast.setVolume(nextVol);
            if (!shared->shuttingDown.load(std::memory_order_acquire) && target) {
                auto msg = std::make_unique<CastMsgPayload>();
                msg->kind = CastMsgPayload::Kind::SyncStatus;
                (void)shared->postCast(target, std::move(msg));
            }
        });
        handled = true;
    }
    if (state.requestCastSeekMs >= 0) {
        const int64_t ms = state.requestCastSeekMs;
        state.requestCastSeekMs = -1;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, ms] {
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            shared->cast.seek(ms);
            if (!shared->shuttingDown.load(std::memory_order_acquire) && target) {
                auto msg = std::make_unique<CastMsgPayload>();
                msg->kind = CastMsgPayload::Kind::SyncStatus;
                (void)shared->postCast(target, std::move(msg));
            }
        });
        handled = true;
    }

    // ---- Listen Together ----
    if (state.requestJamStartHost) {
        state.requestJamStartHost = false;
        ot::catalog::Track cur = shellTrackToCatalogTrack(state, _impl->queues);
        const bool hasCur = state.playbackActive;
        std::vector<ot::catalog::Track> upcoming;
        for (const auto& qi : _impl->queues.upcomingItems()) {
            if (upcoming.size() >= 25) break;
            upcoming.push_back(queueItemToCatalogTrack(qi));
        }
        const int64_t posMs = state.playbackPositionMs;
        const bool playing = state.playbackPlaying;
        auto shared = _impl->svc;
        shared->spawn([shared, cur, hasCur, upcoming, posMs, playing] {
            if (!shared->shuttingDown.load(std::memory_order_relaxed)) {
                shared->jam.startHostSession({}, hasCur ? &cur : nullptr, upcoming, posMs, playing);
            }
        });
        handled = true;
    }
    if (state.requestJamJoin) {
        state.requestJamJoin = false;
        const std::string inv = ot::core::toUtf8(state.jamInviteInput);
        if (inv.empty()) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"Paste a Jam invite link or code first.",
                              ot::core::nowUnixMs());
        } else if (!_impl->hwnd || !::IsWindow(_impl->hwnd)) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"Listen Together is unavailable.",
                              ot::core::nowUnixMs());
        } else {
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            shared->spawn([shared, target, inv] {
                if (shared->shuttingDown.load(std::memory_order_relaxed)) return;
                if (!shared->jam.joinSession(inv)) {
                    auto msg = std::make_unique<SocialMsgPayload>();
                    msg->kind = SocialMsgPayload::Kind::Toast;
                    msg->text = "Invalid Listen Together invite link.";
                    (void)shared->postSocial(target, std::move(msg));
                }
            });
        }
        handled = true;
    }
    if (state.requestJamLeave) {
        state.requestJamLeave = false;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target] {
            std::lock_guard<std::mutex> lock(shared->jamActionMu);
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            shared->jam.leaveSession(true);
            if (shared->shuttingDown.load(std::memory_order_acquire) || !target) return;
            auto msg = std::make_unique<SocialMsgPayload>();
            msg->kind = SocialMsgPayload::Kind::JamChanged;
            (void)shared->postSocial(target, std::move(msg));
        });
        handled = true;
    }
    if (state.requestJamCopyInvite) {
        state.requestJamCopyInvite = false;
        if (!state.jamInviteLink.empty() && copyTextToClipboard(_impl->hwnd, state.jamInviteLink)) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Jam invite copied to clipboard.",
                              ot::core::nowUnixMs());
        }
        handled = true;
    }
    if (state.requestJamRotateInvite) {
        state.requestJamRotateInvite = false;
        const ot::catalog::Track cur = shellTrackToCatalogTrack(state, _impl->queues);
        std::vector<ot::catalog::Track> upcoming;
        for (const auto& qi : _impl->queues.upcomingItems()) {
            if (upcoming.size() >= 25) break;
            upcoming.push_back(queueItemToCatalogTrack(qi));
        }
        const bool hasCur = state.playbackActive;
        const int64_t posMs = state.playbackPositionMs;
        const bool playing = state.playbackPlaying;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, hasCur, cur, upcoming = std::move(upcoming), posMs, playing] {
            std::lock_guard<std::mutex> lock(shared->jamActionMu);
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            const std::string link = shared->jam.rotateInvite(hasCur ? &cur : nullptr, upcoming, posMs, playing);
            if (shared->shuttingDown.load(std::memory_order_acquire) || !target) return;
            auto msg = std::make_unique<SocialMsgPayload>();
            if (!link.empty()) {
                msg->kind = SocialMsgPayload::Kind::JamCopyLink;
                msg->text = link;
            } else {
                msg->kind = SocialMsgPayload::Kind::JamChanged;
            }
            (void)shared->postSocial(target, std::move(msg));
        });
        handled = true;
    }
    if (state.requestJamToggleGuestsControl) {
        state.requestJamToggleGuestsControl = false;
        const bool allow = !state.jamGuestsCanControl;
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, allow] {
            std::lock_guard<std::mutex> lock(shared->jamActionMu);
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            shared->jam.setGuestsControl(allow);
            if (shared->shuttingDown.load(std::memory_order_acquire) || !target) return;
            auto msg = std::make_unique<SocialMsgPayload>();
            msg->kind = SocialMsgPayload::Kind::JamChanged;
            (void)shared->postSocial(target, std::move(msg));
        });
        handled = true;
    }
    if (!state.requestJamKickMemberId.empty()) {
        const std::string mid = std::move(state.requestJamKickMemberId);
        state.requestJamKickMemberId.clear();
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, mid] {
            std::lock_guard<std::mutex> lock(shared->jamActionMu);
            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
            shared->jam.removeMember(mid);
            if (shared->shuttingDown.load(std::memory_order_acquire) || !target) return;
            auto msg = std::make_unique<SocialMsgPayload>();
            msg->kind = SocialMsgPayload::Kind::JamChanged;
            (void)shared->postSocial(target, std::move(msg));
        });
        handled = true;
    }

    // ---- Taste Blend ----
    if (state.requestBlendCreate) {
        state.requestBlendCreate = false;
        state.blendBusy = true;
        auto prof = _impl->buildMyBlendProfile();
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, prof] {
            auto rec = shared->blend.createBlend(prof, 1200);
            if (!shared->shuttingDown.load(std::memory_order_relaxed) && target) {
                auto msg = std::make_unique<SocialMsgPayload>();
                msg->kind = SocialMsgPayload::Kind::BlendChanged;
                msg->blendSyncDone = true;
                msg->ok = true;
                msg->createdBlendId = rec.id;
                msg->createdBlendLink = rec.link;
                (void)shared->postSocial(target, std::move(msg));
            }
        });
        handled = true;
    }
    if (state.requestBlendJoin) {
        state.requestBlendJoin = false;
        const std::string inv = ot::core::toUtf8(state.blendInviteInput);
        if (inv.empty()) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"Paste an omnitune://blend/... link first.",
                              ot::core::nowUnixMs());
        } else {
            state.blendBusy = true;
            auto prof = _impl->buildMyBlendProfile();
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            shared->spawn([shared, target, inv, prof] {
                const auto rec = shared->blend.joinOrSyncInvite(inv, prof, 1500);
                if (!shared->shuttingDown.load(std::memory_order_relaxed) && target) {
                    auto msg = std::make_unique<SocialMsgPayload>();
                    msg->kind = SocialMsgPayload::Kind::BlendChanged;
                    msg->blendSyncDone = true;
                    msg->ok = rec.has_value();
                    if (rec) msg->createdBlendId = rec->id;
                    msg->text = rec ? "Joined Taste Blend." : "Invalid Taste Blend invite link.";
                    (void)shared->postSocial(target, std::move(msg));
                }
            });
        }
        handled = true;
    }
    if (!state.requestBlendRefreshId.empty()) {
        const std::string bid = std::move(state.requestBlendRefreshId);
        state.requestBlendRefreshId.clear();
        state.blendBusy = true;
        auto prof = _impl->buildMyBlendProfile();
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        shared->spawn([shared, target, bid, prof] {
            const bool ok = shared->blend.refreshBlend(bid, prof, 1500);
            if (!shared->shuttingDown.load(std::memory_order_relaxed) && target) {
                auto msg = std::make_unique<SocialMsgPayload>();
                msg->kind = SocialMsgPayload::Kind::BlendChanged;
                msg->blendSyncDone = true;
                msg->ok = ok;
                msg->text = ok ? "Blend refreshed." : "Could not refresh blend.";
                (void)shared->postSocial(target, std::move(msg));
            }
        });
        handled = true;
    }
    if (!state.requestBlendLeaveId.empty()) {
        const std::string bid = std::move(state.requestBlendLeaveId);
        state.requestBlendLeaveId.clear();
        _impl->svc->blend.leaveBlend(bid);
        _impl->syncBlendUi(state);
        handled = true;
    }
    if (!state.requestBlendPlayId.empty()) {
        const std::string bid = std::move(state.requestBlendPlayId);
        state.requestBlendPlayId.clear();
        for (const auto& b : _impl->svc->blend.blends()) {
            if (b.id != bid) continue;
            const auto mix = ot::social::BlendService::buildMix(b.activeProfiles());
            std::vector<ot::catalog::Track> tracks;
            for (const auto& r : mix.rows) tracks.push_back(r.track);
            if (actions.replaceQueueAndPlayFirst && !tracks.empty()) {
                actions.replaceQueueAndPlayFirst(std::move(tracks));
            }
            break;
        }
        handled = true;
    }

    // ---- Podcasts ----
    auto postPodcastPayload = [](const std::shared_ptr<SharedServices>& shared, HWND target,
                                 std::unique_ptr<PodcastMsgPayload> msg) {
        (void)shared->postPodcast(target, std::move(msg));
    };
    if (state.requestPodcastSearch) {
        state.requestPodcastSearch = false;
        const std::string q = ot::core::toUtf8(state.podcastQuery);
        if (!q.empty()) {
            const std::string region = _impl->settings.text("region").empty() ? "US" : _impl->settings.text("region");
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            if (!target) {
                state.podcastLoading = false;
                state.podcastStatus = L"Podcast search unavailable.";
            } else {
                state.podcastLoading = true;
                try {
                    shared->spawn([shared, target, q, region, postPodcastPayload] {
                        if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                        auto msg = std::make_unique<PodcastMsgPayload>();
                        const bool isUrl = (q.rfind("http://", 0) == 0 || q.rfind("https://", 0) == 0);
                        msg->kind = isUrl ? PodcastMsgPayload::Kind::FeedDone : PodcastMsgPayload::Kind::SearchDone;
                        try {
                            if (isUrl) {
                                msg->show = shared->podcasts.fetchFeed(q, true);
                                if (!msg->show) msg->error = "Could not load RSS feed.";
                            } else {
                                msg->shows = shared->podcasts.searchDirectory(q, region);
                            }
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Podcast", std::string("search failed: ") + ex.what());
                            msg->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("Podcast", "search failed: unknown error");
                            msg->error = "Podcast search failed.";
                        }
                        postPodcastPayload(shared, target, std::move(msg));
                    });
                } catch (const std::exception& ex) {
                    state.podcastLoading = false;
                    state.podcastStatus = ot::core::toWide(ex.what());
                }
            }
        }
        handled = true;
    }
    if (state.requestPodcastCharts) {
        state.requestPodcastCharts = false;
        std::string region = _impl->settings.text("region");
        if (region.empty()) region = "us";
        for (char& c : region) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        auto shared = _impl->svc;
        HWND target = _impl->hwnd;
        if (!target) {
            state.podcastLoading = false;
            state.podcastStatus = L"Podcast charts unavailable.";
        } else {
            state.podcastLoading = true;
            try {
                shared->spawn([shared, target, region, postPodcastPayload] {
                    if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                    auto msg = std::make_unique<PodcastMsgPayload>();
                    msg->kind = PodcastMsgPayload::Kind::ChartsDone;
                    try {
                        msg->shows = shared->podcasts.topCharts(region);
                    } catch (const std::exception& ex) {
                        ot::core::Log::warn("Podcast", std::string("charts failed: ") + ex.what());
                        msg->error = ex.what();
                    } catch (...) {
                        ot::core::Log::warn("Podcast", "charts failed: unknown error");
                        msg->error = "Could not load podcast charts.";
                    }
                    postPodcastPayload(shared, target, std::move(msg));
                });
            } catch (const std::exception& ex) {
                state.podcastLoading = false;
                state.podcastStatus = ot::core::toWide(ex.what());
            }
        }
        handled = true;
    }
    if (!state.requestPodcastOpenFeedUrl.empty()) {
        const std::string feed = std::move(state.requestPodcastOpenFeedUrl);
        state.requestPodcastOpenFeedUrl.clear();
        state.selectedPodcastFeedUrl = feed;
        bool needFetch = false;
        {
            std::lock_guard<std::mutex> lock(_impl->svc->podcastMutex);
            needFetch = _impl->svc->fetchedShows.find(feed) == _impl->svc->fetchedShows.end();
        }
        if (needFetch) {
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            if (!target) {
                state.podcastLoading = false;
                state.podcastStatus = L"Could not load feed.";
            } else {
                state.podcastLoading = true;
                try {
                    shared->spawn([shared, target, feed, postPodcastPayload] {
                        if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                        auto msg = std::make_unique<PodcastMsgPayload>();
                        msg->kind = PodcastMsgPayload::Kind::FeedDone;
                        try {
                            msg->show = shared->podcasts.fetchFeed(feed, false);
                            if (!msg->show) msg->error = "Failed to refresh feed.";
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Podcast", std::string("fetchFeed failed: ") + ex.what());
                            msg->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("Podcast", "fetchFeed failed: unknown error");
                            msg->error = "Failed to refresh feed.";
                        }
                        postPodcastPayload(shared, target, std::move(msg));
                    });
                } catch (const std::exception& ex) {
                    state.podcastLoading = false;
                    state.podcastStatus = ot::core::toWide(ex.what());
                }
            }
        }
        _impl->syncPodcastsUi(state);
        handled = true;
    }
    if (!state.requestPodcastToggleSubscribeUrl.empty()) {
        const std::string feed = std::move(state.requestPodcastToggleSubscribeUrl);
        state.requestPodcastToggleSubscribeUrl.clear();
        if (_impl->svc->podcasts.findSubscription(feed)) {
            _impl->svc->podcasts.unsubscribe(feed);
        } else {
            std::optional<ot::podcasts::PodcastShow> toSub;
            {
                std::lock_guard<std::mutex> lock(_impl->svc->podcastMutex);
                if (const auto it = _impl->svc->fetchedShows.find(feed); it != _impl->svc->fetchedShows.end()) {
                    toSub = it->second;
                } else {
                    for (const auto& s : _impl->svc->discoverShows) {
                        if (s.feedUrl == feed) {
                            toSub = s;
                            break;
                        }
                    }
                }
            }
            if (toSub) {
                _impl->svc->podcasts.subscribe(*toSub);
            } else {
                auto shared = _impl->svc;
                HWND target = _impl->hwnd;
                if (!target) {
                    state.podcastLoading = false;
                    state.podcastStatus = L"Failed to load feed for subscription.";
                } else {
                    state.podcastLoading = true;
                    try {
                        shared->spawn([shared, target, feed, postPodcastPayload] {
                            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                            auto msg = std::make_unique<PodcastMsgPayload>();
                            msg->kind = PodcastMsgPayload::Kind::FeedDone;
                            msg->subscribeAfterFetch = true;
                            try {
                                msg->show = shared->podcasts.fetchFeed(feed, false);
                                if (!msg->show) msg->error = "Failed to load feed for subscription.";
                            } catch (const std::exception& ex) {
                                ot::core::Log::warn("Podcast", std::string("subscribe fetch failed: ") + ex.what());
                                msg->error = ex.what();
                            } catch (...) {
                                ot::core::Log::warn("Podcast", "subscribe fetch failed: unknown error");
                                msg->error = "Failed to load feed for subscription.";
                            }
                            postPodcastPayload(shared, target, std::move(msg));
                        });
                    } catch (const std::exception& ex) {
                        state.podcastLoading = false;
                        state.podcastStatus = ot::core::toWide(ex.what());
                    }
                }
            }
        }
        _impl->syncPodcastsUi(state);
        handled = true;
    }
    if (!state.requestPodcastPlayEpisodeId.empty()) {
        const std::string epId = std::move(state.requestPodcastPlayEpisodeId);
        const int64_t startMs = state.requestPodcastPlayStartMs;
        state.requestPodcastPlayEpisodeId.clear();
        state.requestPodcastPlayStartMs = 0;
        std::string feedUrl;
        if (const auto ep = _impl->findPodcastEpisode(epId, &feedUrl)) {
            std::error_code ec;
            if (!ep->localFile.empty() && fs::exists(ep->localFile, ec)) {
                if (actions.playLocalFile &&
                    actions.playLocalFile(ep->localFile, ep->title, ep->showName, ep->durationMs, startMs,
                                          "pod:" + ep->id)) {
                    _impl->activePodcastEpisodeId = ep->id;
                    _impl->activePodcastFeedUrl = feedUrl;
                    _impl->lastSilencePosMs = startMs;
                    _impl->lastSilenceWallMs = ot::core::nowUnixMs();
                    if (!ep->transcripts.empty()) {
                        state.requestPodcastLoadTranscriptEpisodeId = ep->id;
                    } else {
                        state.podcastTranscriptEpisodeId = ep->id;
                        state.podcastTranscriptEpisodeTitle = ot::core::toWide(ep->title);
                        state.podcastTranscriptCues.clear();
                        state.podcastTranscriptLoading = false;
                        state.podcastTranscriptStatus.clear();
                        state.nowPlayingShowTranscript = false;
                    }
                }
            } else {
                auto shared = _impl->svc;
                HWND target = _impl->hwnd;
                const bool syncMetered = _impl->settings.flag("syncOnMetered");
                if (!target) {
                    state.podcastLoading = false;
                    state.podcastStatus = L"Podcast download unavailable.";
                } else {
                    state.podcastLoading = true;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Downloading episode to play...",
                                      ot::core::nowUnixMs());
                    try {
                        shared->spawn([shared, target, ep = *ep, syncMetered, startMs, postPodcastPayload] {
                            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                            auto msg = std::make_unique<PodcastMsgPayload>();
                            msg->kind = PodcastMsgPayload::Kind::DownloadDone;
                            msg->targetId = ep.id;
                            msg->playStartMs = startMs;
                            msg->autoPlay = true;
                            try {
                                std::string err;
                                auto file = shared->podcasts.downloadEpisode(ep, syncMetered, true, {}, &shared->shuttingDown, &err);
                                if (file) msg->localFile = *file;
                                else msg->error = std::move(err);
                            } catch (const std::exception& ex) {
                                ot::core::Log::warn("Podcast", std::string("play download failed: ") + ex.what());
                                msg->error = ex.what();
                            } catch (...) {
                                ot::core::Log::warn("Podcast", "play download failed: unknown error");
                                msg->error = "Podcast download failed.";
                            }
                            postPodcastPayload(shared, target, std::move(msg));
                        });
                    } catch (const std::exception& ex) {
                        state.podcastLoading = false;
                        state.podcastStatus = ot::core::toWide(ex.what());
                    }
                }
            }
        }
        handled = true;
    }
    if (!state.requestPodcastDownloadEpisodeId.empty()) {
        const std::string epId = std::move(state.requestPodcastDownloadEpisodeId);
        state.requestPodcastDownloadEpisodeId.clear();
        if (const auto ep = _impl->findPodcastEpisode(epId)) {
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            const bool syncMetered = _impl->settings.flag("syncOnMetered");
            if (!target) {
                state.podcastLoading = false;
                state.podcastStatus = L"Podcast download unavailable.";
            } else {
                state.podcastLoading = true;
                try {
                    shared->spawn([shared, target, ep = *ep, syncMetered, postPodcastPayload] {
                        if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                        auto msg = std::make_unique<PodcastMsgPayload>();
                        msg->kind = PodcastMsgPayload::Kind::DownloadDone;
                        msg->targetId = ep.id;
                        try {
                            std::string err;
                            auto file = shared->podcasts.downloadEpisode(ep, syncMetered, false, {}, &shared->shuttingDown, &err);
                            if (file) msg->localFile = *file;
                            else msg->error = std::move(err);
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Podcast", std::string("download failed: ") + ex.what());
                            msg->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("Podcast", "download failed: unknown error");
                            msg->error = "Podcast download failed.";
                        }
                        postPodcastPayload(shared, target, std::move(msg));
                    });
                } catch (const std::exception& ex) {
                    state.podcastLoading = false;
                    state.podcastStatus = ot::core::toWide(ex.what());
                }
            }
        }
        handled = true;
    }
    if (!state.requestPodcastDeleteDownloadEpisodeId.empty()) {
        const std::string epId = std::move(state.requestPodcastDeleteDownloadEpisodeId);
        state.requestPodcastDeleteDownloadEpisodeId.clear();
        _impl->svc->podcasts.deleteEpisodeDownload(epId);
        _impl->syncPodcastsUi(state);
        handled = true;
    }
    if (!state.requestPodcastTogglePlayedEpisodeId.empty()) {
        const std::string epId = std::move(state.requestPodcastTogglePlayedEpisodeId);
        state.requestPodcastTogglePlayedEpisodeId.clear();
        if (const auto ep = _impl->findPodcastEpisode(epId)) {
            _impl->svc->podcasts.togglePlayed(*ep);
            _impl->syncPodcastsUi(state);
        }
        handled = true;
    }
    if (!state.requestPodcastLoadTranscriptEpisodeId.empty()) {
        const std::string epId = std::move(state.requestPodcastLoadTranscriptEpisodeId);
        state.requestPodcastLoadTranscriptEpisodeId.clear();
        if (const auto ep = _impl->findPodcastEpisode(epId)) {
            state.podcastTranscriptEpisodeId = ep->id;
            state.podcastTranscriptEpisodeTitle = ot::core::toWide(ep->title);
            state.podcastTranscriptSearch.clear();
            state.podcastTranscriptFollowPlayback = true;
            if (ep->transcripts.empty()) {
                state.podcastTranscriptCues.clear();
                state.podcastTranscriptLoading = false;
                state.podcastTranscriptStatus = L"No transcript available for this episode.";
                ++state.podcastDataRevision;
            } else {
                state.podcastTranscriptCues.clear();
                state.podcastTranscriptLoading = true;
                state.podcastTranscriptStatus = L"Loading transcript...";
                ++state.podcastDataRevision;
                auto shared = _impl->svc;
                HWND target = _impl->hwnd;
                if (!target) {
                    state.podcastTranscriptLoading = false;
                    state.podcastTranscriptStatus = L"Transcript loader unavailable.";
                } else {
                    try {
                        shared->spawn([shared, target, ep = *ep, postPodcastPayload] {
                            if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                            auto msg = std::make_unique<PodcastMsgPayload>();
                            msg->kind = PodcastMsgPayload::Kind::TranscriptDone;
                            msg->targetId = ep.id;
                            try {
                                msg->transcriptCues = shared->podcasts.loadTranscript(ep, &msg->transcriptUrl, &msg->error);
                            } catch (const std::exception& ex) {
                                ot::core::Log::warn("Podcast", std::string("loadTranscript failed: ") + ex.what());
                                msg->error = ex.what();
                            } catch (...) {
                                ot::core::Log::warn("Podcast", "loadTranscript failed: unknown error");
                                msg->error = "Transcript fetch failed.";
                            }
                            postPodcastPayload(shared, target, std::move(msg));
                        });
                    } catch (const std::exception& ex) {
                        state.podcastTranscriptLoading = false;
                        state.podcastTranscriptStatus = ot::core::toWide(ex.what());
                    }
                }
            }
        }
        handled = true;
    }
    if (!state.requestPodcastLoadChaptersEpisodeId.empty()) {
        const std::string epId = std::move(state.requestPodcastLoadChaptersEpisodeId);
        state.requestPodcastLoadChaptersEpisodeId.clear();
        if (const auto ep = _impl->findPodcastEpisode(epId)) {
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            shared->spawn([shared, target, ep = *ep, postPodcastPayload] {
                if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                auto msg = std::make_unique<PodcastMsgPayload>();
                msg->kind = PodcastMsgPayload::Kind::ChaptersDone;
                msg->targetId = ep.id;
                try {
                    msg->chapters = shared->podcasts.loadChapters(ep);
                } catch (const std::exception& ex) {
                    ot::core::Log::warn("Podcast", std::string("loadChapters failed: ") + ex.what());
                    msg->error = ex.what();
                } catch (...) {
                    ot::core::Log::warn("Podcast", "loadChapters failed: unknown error");
                }
                postPodcastPayload(shared, target, std::move(msg));
            });
        }
        handled = true;
    }
    if (state.requestPodcastImportOpml) {
        state.requestPodcastImportOpml = false;
        fs::path opml;
        if (chooseOpmlOpenFile(_impl->hwnd, opml)) {
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            if (!target) {
                state.podcastLoading = false;
                state.podcastStatus = L"OPML import unavailable.";
            } else {
                state.podcastLoading = true;
                try {
                    shared->spawn([shared, target, opml = std::move(opml), postPodcastPayload] {
                        if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                        auto msg = std::make_unique<PodcastMsgPayload>();
                        msg->kind = PodcastMsgPayload::Kind::OpmlDone;
                        try {
                            msg->opmlAddedCount = shared->podcasts.importOpml(opml, &msg->error);
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Podcast", std::string("importOpml failed: ") + ex.what());
                            msg->opmlAddedCount = -1;
                            msg->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("Podcast", "importOpml failed: unknown error");
                            msg->opmlAddedCount = -1;
                            msg->error = "Failed to import OPML.";
                        }
                        postPodcastPayload(shared, target, std::move(msg));
                    });
                } catch (const std::exception& ex) {
                    state.podcastLoading = false;
                    state.podcastStatus = ot::core::toWide(ex.what());
                }
            }
        }
        handled = true;
    }
    if (state.requestPodcastExportOpml) {
        state.requestPodcastExportOpml = false;
        fs::path opml;
        if (chooseOpmlSaveFile(_impl->hwnd, opml)) {
            auto shared = _impl->svc;
            HWND target = _impl->hwnd;
            if (!target) {
                const bool ok = shared->podcasts.exportOpml(opml);
                ot::ui::pushToast(state, ok ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                                  ok ? L"Exported podcast OPML." : L"Could not export OPML.", ot::core::nowUnixMs());
            } else {
                shared->spawn([shared, target, opml = std::move(opml), postPodcastPayload] {
                    if (shared->shuttingDown.load(std::memory_order_acquire)) return;
                    auto msg = std::make_unique<PodcastMsgPayload>();
                    msg->kind = PodcastMsgPayload::Kind::OpmlExportDone;
                    msg->opmlAddedCount = shared->podcasts.exportOpml(opml) ? 1 : 0;
                    postPodcastPayload(shared, target, std::move(msg));
                });
            }
        }
        handled = true;
    }

    return handled;
}

void SocialPodcastController::syncPeriodic(ot::ui::ShellState& state, int64_t nowMs, const std::string& activeTrackId) {
    if (!_impl || !_impl->svc) return;

    if (_impl->svc->cast.isConnected() && nowMs - _impl->lastCastBroadcastMs >= 800) {
        _impl->lastCastBroadcastMs = nowMs;
        _impl->syncCastUi(state);
    }

    const auto snap = _impl->svc->jam.snapshot();
    if (snap.active && snap.isHost) {
        const bool trackChanged = activeTrackId != _impl->lastJamTrackId || state.playbackPlaying != _impl->lastJamPlaying;
        if (trackChanged || nowMs - _impl->lastJamBroadcastMs >= 1500) {
            _impl->lastJamBroadcastMs = nowMs;
            _impl->lastJamPlaying = state.playbackPlaying;
            _impl->lastJamTrackId = activeTrackId;
            const ot::catalog::Track cur = shellTrackToCatalogTrack(state, _impl->queues);
            std::vector<ot::catalog::Track> upcoming;
            for (const auto& qi : _impl->queues.upcomingItems()) {
                if (upcoming.size() >= 25) break;
                upcoming.push_back(queueItemToCatalogTrack(qi));
            }
            const bool hasCur = state.playbackActive;
            const int64_t posMs = state.playbackPositionMs;
            const bool playing = state.playbackPlaying;
            auto shared = _impl->svc;
            shared->spawn([shared, hasCur, cur, upcoming = std::move(upcoming), posMs, playing] {
                std::unique_lock<std::mutex> lock(shared->jamActionMu, std::try_to_lock);
                if (!lock.owns_lock() || shared->shuttingDown.load(std::memory_order_acquire)) return;
                shared->jam.broadcastHostState(hasCur ? &cur : nullptr, upcoming, posMs, playing, false);
            });
        }
    }

    if (state.playbackActive && state.playbackPlaying && !_impl->activePodcastEpisodeId.empty() &&
        activeTrackId == ("pod:" + _impl->activePodcastEpisodeId)) {
        if (nowMs - _impl->lastPodcastProgressSentMs >= 10'000) {
            _impl->lastPodcastProgressSentMs = nowMs;
            const std::string epId = _impl->activePodcastEpisodeId;
            const int64_t posMs = state.playbackPositionMs;
            const int64_t durMs = state.playbackDurationMs;
            auto shared = _impl->svc;
            shared->spawn([shared, epId, posMs, durMs] {
                std::unique_lock<std::mutex> lock(shared->podcastProgressMu, std::try_to_lock);
                if (!lock.owns_lock() || shared->shuttingDown.load(std::memory_order_acquire)) return;
                shared->podcasts.updateProgress(epId, posMs, durMs);
            });
        }
        if (state.podcastTrimSilence && _impl->lastSilenceWallMs > 0) {
            const int64_t dtWall = nowMs - _impl->lastSilenceWallMs;
            const int64_t dtPos = state.playbackPositionMs - _impl->lastSilencePosMs;
            if (dtWall > 200 && dtPos > dtWall + 30 && dtPos < dtWall * 3 + 500) {
                const int64_t saved = dtPos - dtWall;
                const std::string feedUrl = _impl->activePodcastFeedUrl;
                auto shared = _impl->svc;
                state.podcastSavedTimeMs += saved;
                shared->spawn([shared, feedUrl, saved] {
                    std::unique_lock<std::mutex> lock(shared->podcastProgressMu, std::try_to_lock);
                    if (!lock.owns_lock() || shared->shuttingDown.load(std::memory_order_acquire)) return;
                    shared->podcasts.addSavedTimeMs(feedUrl, saved);
                });
            }
        }
        _impl->lastSilenceWallMs = nowMs;
        _impl->lastSilencePosMs = state.playbackPositionMs;
    } else {
        _impl->lastSilenceWallMs = 0;
    }
}

} // namespace ot::app
