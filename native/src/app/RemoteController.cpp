#include "app/RemoteController.h"

#include "core/Http.h"
#include "core/NetworkAdapters.h"
#include "core/Resources.h"
#include "core/Util.h"
#include "gfx/CoverImageCache.h"
#include "lyrics/LyricsLrc.h"
#include "lyrics/LyricsProvider.h"
#include "remote/RemoteApi.h"
#include "remote/RemoteAuth.h"
#include "remote/RemoteHttp.h"
#include "remote/RemoteServer.h"
#include "ytmusic/YtMusic.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ot::app {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

std::string fnv1aHex16(std::string_view s) {
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::string imageContentType(const uint8_t* data, std::size_t size) {
    if (size >= 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') return "image/png";
    if (size >= 12 && data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' &&
        data[8] == 'W' && data[9] == 'E' && data[10] == 'B' && data[11] == 'P')
        return "image/webp";
    return "image/jpeg";
}

std::wstring formatLastSeen(int64_t lastSeenUnix, int64_t nowUnix) {
    if (lastSeenUnix <= 0) return L"Paired";
    const int64_t diff = nowUnix - lastSeenUnix;
    if (diff < 60) return L"Active just now";
    if (diff < 3600) return L"Last seen " + std::to_wstring(diff / 60) + L"m ago";
    if (diff < 86400) return L"Last seen " + std::to_wstring(diff / 3600) + L"h ago";
    return L"Last seen " + std::to_wstring(diff / 86400) + L"d ago";
}

std::string resolveActiveLyricLine(const ot::ui::ShellState& state) {
    if (!state.playbackActive || !state.lyricsEnabled || state.lyricsNoneChosen) return {};
    if (state.activeRichLyrics.synced && !state.activeRichLyrics.lines.empty()) {
        const int64_t adjPos = (std::max<int64_t>)(0, state.playbackPositionMs - state.lyricsOffsetMs);
        const int idx = ot::lyrics::activeRichLineIndex(state.activeRichLyrics, adjPos);
        if (idx >= 0 && static_cast<std::size_t>(idx) < state.activeRichLyrics.lines.size()) {
            return ot::core::toUtf8(state.activeRichLyrics.lines[static_cast<std::size_t>(idx)].text);
        }
    }
    const auto preview = ot::lyrics::previewAt(state.lyricsEditor.lines(), state.playbackPositionMs);
    if (preview.currentLine < state.lyricsEditor.lines().size()) {
        return ot::core::toUtf8(state.lyricsEditor.lines()[preview.currentLine].text);
    }
    return {};
}

struct PendingCmd {
    nlohmann::json body;
    ot::remote::Reply reply;
};

class BoundedWorkerPool {
public:
    BoundedWorkerPool(std::size_t maxWorkers, std::size_t maxQueued)
        : maxWorkers_(maxWorkers), maxQueued_(maxQueued) {}

    ~BoundedWorkerPool() { drain(true); }

    bool submit(std::function<void()> task) {
        if (!task) return false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (stopping_ || closed_ || tasks_.size() >= maxQueued_) return false;
            tasks_.push_back(std::move(task));
            if (idle_ == 0 && workers_.size() < maxWorkers_) {
                try {
                    workers_.emplace_back([this] { run(); });
                } catch (...) {
                    if (workers_.empty()) {
                        tasks_.pop_back();
                        return false;
                    }
                }
            }
        }
        cv_.notify_one();
        return true;
    }

    // Stops accepting tasks, discards queued work, joins all workers, and optionally allows restart.
    void drain(bool permanent) {
        std::vector<std::thread> toJoin;
        std::deque<std::function<void()>> discarded;
        {
            std::lock_guard<std::mutex> lock(mu_);
            stopping_ = true;
            if (permanent) closed_ = true;
            discarded.swap(tasks_);
            toJoin.swap(workers_);
        }
        cv_.notify_all();
        discarded.clear();
        const auto selfId = std::this_thread::get_id();
        for (auto& t : toJoin) {
            if (!t.joinable()) continue;
            if (t.get_id() == selfId) t.detach();
            else t.join();
        }
        if (!permanent) {
            std::lock_guard<std::mutex> lock(mu_);
            if (!closed_) stopping_ = false;
        }
    }

private:
    void run() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(mu_);
                ++idle_;
                cv_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                --idle_;
                if (stopping_) return;
                if (tasks_.empty()) continue;
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            try {
                task();
            } catch (...) {
            }
        }
    }

    std::size_t maxWorkers_;
    std::size_t maxQueued_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> tasks_;
    std::vector<std::thread> workers_;
    std::size_t idle_ = 0;
    bool stopping_ = false;
    bool closed_ = false;
};

ot::remote::Reply guardReply(const std::shared_ptr<std::atomic<bool>>& flag, ot::remote::Reply raw) {
    std::weak_ptr<std::atomic<bool>> weakFlag = flag;
    return [weakFlag, raw = std::move(raw)](ot::remote::Response resp) mutable {
        auto f = weakFlag.lock();
        if (!f || !f->load(std::memory_order_acquire)) return;
        if (raw) raw(std::move(resp));
    };
}

} // namespace

struct RemoteController::Impl : public std::enable_shared_from_this<RemoteController::Impl> {
    struct LocalPlaylistSnapshot {
        ot::catalog::Playlist info;
        std::vector<ot::catalog::Track> tracks;
    };

    HWND hwnd = nullptr;
    ot::core::AppPaths paths;
    ot::remote::DeviceStore store;
    std::unique_ptr<ot::remote::Router> router;
    std::unique_ptr<ot::remote::Server> server;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::mutex sessionMu;
    std::shared_ptr<std::atomic<bool>> sessionAlive = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<int>> activeAudioStreams = std::make_shared<std::atomic<int>>(0);
    std::mutex cmdMu;
    std::deque<PendingCmd> pendingCmds;
    BoundedWorkerPool audioPool{2, 4};
    BoundedWorkerPool apiPool{4, 64};
    bool storeLoaded = false;

    std::string activeBind;
    int activePort = 0;

    std::mutex stateMu;
    std::string stateJsonStr = "{\"v\":1,\"status\":\"idle\",\"playing\":false,\"track\":null}";
    std::string queueJsonStr = "{\"current\":-1,\"items\":[],\"more\":0}";
    bool webPlayerMode = false;
    std::string activeAudioPath;
    int64_t basePosMs = 0;
    int64_t basePosSteadyMs = 0;
    bool playing = false;
    float speed = 1.0f;
    std::string lyricLine;
    int64_t lyricOffsetMs = 0;
    int lyricLineIndex = -1;

    std::mutex coverMu;
    std::unordered_map<std::string, std::string> coverSources;
    std::deque<std::string> coverOrder;

    std::mutex listMu;
    std::unordered_map<std::string, std::vector<ot::catalog::Track>> lists;
    std::deque<std::string> listOrder;
    std::unordered_map<std::string, LocalPlaylistSnapshot> localPlaylists;
    std::string libraryJsonStr = "{\"playlists\":[],\"albums\":[],\"artists\":[]}";

    Impl(HWND windowHwnd, const ot::core::AppPaths& appPaths)
        : hwnd(windowHwnd), paths(appPaths), store(appPaths.remoteSecrets) {}

    ~Impl() {
        shutdown();
    }

    std::shared_ptr<std::atomic<bool>> currentSessionFlag() {
        std::lock_guard<std::mutex> lock(sessionMu);
        return sessionAlive;
    }

    std::shared_ptr<std::atomic<bool>> beginSession() {
        auto flag = std::make_shared<std::atomic<bool>>(true);
        std::lock_guard<std::mutex> lock(sessionMu);
        sessionAlive = flag;
        return flag;
    }

    void stopSession(bool permanent = false) {
        std::shared_ptr<std::atomic<bool>> oldFlag;
        {
            std::lock_guard<std::mutex> lock(sessionMu);
            oldFlag = std::move(sessionAlive);
            sessionAlive = std::make_shared<std::atomic<bool>>(false);
        }
        if (oldFlag) oldFlag->store(false, std::memory_order_release);
        if (server) server->stop();
        audioPool.drain(permanent);
        apiPool.drain(permanent);
        std::deque<PendingCmd> dropped;
        {
            std::scoped_lock lock(cmdMu);
            dropped.swap(pendingCmds);
        }
        for (auto& cmd : dropped) {
            if (cmd.reply) cmd.reply(ot::remote::Response::error(503));
        }
    }

    void shutdown() {
        alive->store(false, std::memory_order_release);
        stopSession(true);
    }

    void ensureLoaded() {
        if (storeLoaded) return;
        storeLoaded = true;
        store.load();
    }

    std::string registerCover(const std::string& source) {
        if (source.empty()) return {};
        const std::string id = fnv1aHex16(source);
        std::scoped_lock lock(coverMu);
        if (coverSources.find(id) == coverSources.end()) {
            coverSources.emplace(id, source);
            coverOrder.push_back(id);
            while (coverOrder.size() > 1024) {
                coverSources.erase(coverOrder.front());
                coverOrder.pop_front();
            }
        }
        return "/api/cover/" + id;
    }

    void cacheList(const std::string& key, std::vector<ot::catalog::Track> tracks) {
        std::scoped_lock lock(listMu);
        if (lists.find(key) == lists.end()) {
            listOrder.push_back(key);
            while (listOrder.size() > 64) {
                lists.erase(listOrder.front());
                listOrder.pop_front();
            }
        }
        lists[key] = std::move(tracks);
    }

    std::string resolveDisplayHost(const ot::ui::ShellState& state) const {
        if (!state.remoteAddress.empty()) return state.remoteAddress;
        const std::string lan = ot::core::bestLanIpv4();
        return lan.empty() ? std::string("127.0.0.1") : lan;
    }

    void ensureRouterServer() {
        if (router) return;
        ot::remote::Router::Config cfg;
        cfg.asset = [](std::wstring_view path) { return ot::core::resources::load(path); };
        cfg.strings = [] { return ot::remote::buildRemoteI18nJson(); };
        cfg.state = [weak = weak_from_this()] {
            auto self = weak.lock();
            if (!self || !self->alive->load(std::memory_order_acquire))
                return std::string("{\"v\":1,\"status\":\"idle\",\"playing\":false,\"track\":null}");
            std::scoped_lock lock(self->stateMu);
            return self->stateJsonStr;
        };
        router = std::make_unique<ot::remote::Router>(store, std::move(cfg));
        router->onPaired = [weak = weak_from_this()](const ot::remote::Device&) {
            if (auto self = weak.lock(); self && self->alive->load(std::memory_order_acquire) && self->hwnd &&
                                          ::IsWindow(self->hwnd)) {
                ::PostMessageW(self->hwnd, RemoteController::kSyncUiMessage, 0, 0);
            }
        };
        router->onUnpaired = [weak = weak_from_this()](const ot::remote::Device&) {
            if (auto self = weak.lock(); self && self->alive->load(std::memory_order_acquire) && self->hwnd &&
                                          ::IsWindow(self->hwnd)) {
                ::PostMessageW(self->hwnd, RemoteController::kSyncUiMessage, 0, 0);
            }
        };
        router->onCall = [weak = weak_from_this()](ot::remote::ApiCall call, ot::remote::Reply reply) {
            auto self = weak.lock();
            if (!self || !self->alive->load(std::memory_order_acquire)) {
                if (reply) reply(ot::remote::Response::error(503));
                return;
            }
            self->handleApiCall(std::move(call), std::move(reply));
        };
        server = std::make_unique<ot::remote::Server>(*router);
        server->onTick = [weak = weak_from_this()] {
            auto self = weak.lock();
            if (!self || !self->alive->load(std::memory_order_acquire)) return;
            self->store.saveIfDirty(ot::core::nowUnixSeconds(), 60);
            if (!self->server || self->server->streamCount() == 0) return;
            int64_t pos = 0;
            bool isPlaying = false;
            std::string lyric;
            int64_t offsetMs = 0;
            int lineIdx = -1;
            {
                std::scoped_lock lock(self->stateMu);
                pos = self->basePosMs;
                isPlaying = self->playing;
                if (isPlaying) {
                    const int64_t nowSteady =
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
                    pos += static_cast<int64_t>(std::llround(
                        static_cast<double>((std::max<int64_t>)(0, nowSteady - self->basePosSteadyMs)) *
                        self->speed));
                }
                lyric = self->lyricLine;
                offsetMs = self->lyricOffsetMs;
                lineIdx = self->lyricLineIndex;
            }
            self->server->broadcast("pos", ot::remote::positionJson(pos, isPlaying, lyric));
            // D8-09: Broadcast dedicated lyrics-clock sync payload for paired phone/browser clients.
            ot::remote::LyricsSyncClock clock{};
            clock.positionMs = pos;
            clock.clockEpochMs = ot::core::nowUnixMs();
            clock.lyricOffsetMs = offsetMs;
            clock.activeLineIndex = lineIdx;
            clock.playing = isPlaying;
            clock.activeLineText = lyric;
            self->server->broadcast("lyrics_sync", ot::remote::lyricsSyncJson(clock));
        };
        server->onStreamsChanged = [weak = weak_from_this()] {
            if (auto self = weak.lock(); self && self->alive->load(std::memory_order_acquire) && self->hwnd &&
                                          ::IsWindow(self->hwnd)) {
                ::PostMessageW(self->hwnd, RemoteController::kSyncUiMessage, 0, 0);
            }
        };
    }

    void handleApiCall(ot::remote::ApiCall call, ot::remote::Reply rawReply) {
        using namespace ot::remote;
        auto flag = currentSessionFlag();
        Reply reply = guardReply(flag, std::move(rawReply));
        if (call.name == "cmd") {
            if (!alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire) ||
                !hwnd || !::IsWindow(hwnd)) {
                reply(Response::error(503));
                return;
            }
            bool postOk = false;
            {
                std::scoped_lock lock(cmdMu);
                if (pendingCmds.size() < 128) {
                    pendingCmds.push_back(PendingCmd{std::move(call.body), std::move(reply)});
                    postOk = true;
                }
            }
            if (!postOk) {
                reply(Response::error(503));
                return;
            }
            if (!::PostMessageW(hwnd, RemoteController::kCmdMessage, 0, 0)) {
                std::optional<PendingCmd> failed;
                {
                    std::scoped_lock lock(cmdMu);
                    if (!pendingCmds.empty()) {
                        failed = std::move(pendingCmds.back());
                        pendingCmds.pop_back();
                    }
                }
                if (failed && failed->reply) failed->reply(Response::error(503));
            }
            return;
        }

        if (call.name == "audio") {
            bool allowed = false;
            std::string pathUtf8;
            {
                std::scoped_lock lock(stateMu);
                allowed = webPlayerMode;
                pathUtf8 = activeAudioPath;
            }
            if (!allowed) {
                reply(Response::error(403));
                return;
            }
            if (pathUtf8.empty()) {
                reply(Response::error(404));
                return;
            }
            if (!alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire)) {
                reply(Response::error(503));
                return;
            }
            constexpr int kMaxAudioStreams = 2;
            if (activeAudioStreams->fetch_add(1, std::memory_order_acq_rel) >= kMaxAudioStreams) {
                activeAudioStreams->fetch_sub(1, std::memory_order_acq_rel);
                reply(Response::error(503));
                return;
            }
            auto streamCount = activeAudioStreams;
            std::string rangeHdr = std::move(call.range);
            auto task = [flag, streamCount, pathUtf8 = std::move(pathUtf8), rangeHdr = std::move(rangeHdr),
                         reply]() mutable {
                struct StreamGuard {
                    std::shared_ptr<std::atomic<int>> count;
                    ~StreamGuard() { if (count) count->fetch_sub(1, std::memory_order_acq_rel); }
                } guard{std::move(streamCount)};

                if (!flag->load(std::memory_order_acquire)) {
                    reply(Response::error(503));
                    return;
                }
                const std::filesystem::path p = std::filesystem::path(ot::core::toWide(pathUtf8));
                std::error_code ec;
                if (!std::filesystem::is_regular_file(p, ec) || ec) {
                    reply(Response::error(404));
                    return;
                }
                const auto size = std::filesystem::file_size(p, ec);
                constexpr uintmax_t kMaxStreamFileBytes = 512ULL * 1024ULL * 1024ULL;
                constexpr uintmax_t kMaxChunkBytes = 4ULL * 1024ULL * 1024ULL;
                if (ec || size == 0 || size > kMaxStreamFileBytes) {
                    reply(Response::error(404));
                    return;
                }
                auto parseStrictUint = [](std::string_view s, uintmax_t& out) -> bool {
                    if (s.empty()) return false;
                    for (unsigned char c : s) {
                        if (c < '0' || c > '9') return false;
                    }
                    uint64_t val = 0;
                    const auto [ptr, pec] = std::from_chars(s.data(), s.data() + s.size(), val);
                    if (pec != std::errc{} || ptr != s.data() + s.size()) return false;
                    out = val;
                    return true;
                };
                uintmax_t start = 0;
                uintmax_t end = size - 1;
                bool partial = false;
                if (rangeHdr.rfind("bytes=", 0) == 0) {
                    const std::string spec = rangeHdr.substr(6);
                    const std::size_t dash = spec.find('-');
                    if (dash != std::string::npos) {
                        const std::string_view a(spec.data(), dash);
                        const std::string_view b(spec.data() + dash + 1, spec.size() - dash - 1);
                        if (a.empty() && !b.empty()) {
                            uintmax_t suffix = 0;
                            if (!parseStrictUint(b, suffix)) {
                                reply(Response::error(416));
                                return;
                            }
                            start = suffix >= size ? 0 : (size - suffix);
                            partial = true;
                        } else if (!a.empty()) {
                            if (!parseStrictUint(a, start)) {
                                reply(Response::error(416));
                                return;
                            }
                            if (!b.empty()) {
                                uintmax_t endParsed = 0;
                                if (!parseStrictUint(b, endParsed)) {
                                    reply(Response::error(416));
                                    return;
                                }
                                end = (std::min)(size - 1, endParsed);
                            }
                            partial = true;
                        }
                    }
                }
                if (start >= size || end < start) {
                    Response r = Response::error(416);
                    r.headers.push_back({"Content-Range", "bytes */" + std::to_string(size)});
                    reply(std::move(r));
                    return;
                }
                if (end - start + 1 > kMaxChunkBytes) {
                    end = start + kMaxChunkBytes - 1;
                    partial = true;
                }
                const uintmax_t wantLen = end - start + 1;
                std::ifstream in(p, std::ios::binary);
                if (!in) {
                    reply(Response::error(404));
                    return;
                }
                in.seekg(static_cast<std::streamoff>(start));
                std::string bytes;
                bytes.reserve(static_cast<std::size_t>(wantLen));
                std::string ioBuf(64 * 1024, '\0');
                uintmax_t rem = wantLen;
                while (rem > 0) {
                    if (!flag->load(std::memory_order_acquire)) {
                        reply(Response::error(503));
                        return;
                    }
                    const std::streamsize toRead = static_cast<std::streamsize>((std::min<uintmax_t>)(rem, ioBuf.size()));
                    in.read(ioBuf.data(), toRead);
                    const std::streamsize got = in.gcount();
                    if (got <= 0) break;
                    bytes.append(ioBuf.data(), static_cast<std::size_t>(got));
                    rem -= static_cast<uintmax_t>(got);
                }
                if (!flag->load(std::memory_order_acquire)) {
                    reply(Response::error(503));
                    return;
                }
                if (bytes.empty()) {
                    reply(Response::error(404));
                    return;
                }
                if (!flag->load(std::memory_order_acquire)) {
                    reply(Response::error(503));
                    return;
                }
                std::string ext = ot::core::toUtf8(p.extension().wstring());
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::string mime = "application/octet-stream";
                if (ext == ".mp3") mime = "audio/mpeg";
                else if (ext == ".flac") mime = "audio/flac";
                else if (ext == ".m4a" || ext == ".mp4" || ext == ".aac") mime = "audio/mp4";
                else if (ext == ".ogg" || ext == ".opus") mime = "audio/ogg";
                else if (ext == ".webm") mime = "audio/webm";
                else if (ext == ".wav") mime = "audio/wav";
                Response r;
                r.status = partial ? 206 : 200;
                r.contentType = std::move(mime);
                if (partial) {
                    r.headers.push_back({"Content-Range",
                                         "bytes " + std::to_string(start) + "-" +
                                             std::to_string(start + bytes.size() - 1) + "/" + std::to_string(size)});
                }
                r.body = std::move(bytes);
                r.headers.push_back({"Cache-Control", "no-store"});
                r.headers.push_back({"Accept-Ranges", "bytes"});
                reply(std::move(r));
            };
            if (!audioPool.submit(std::move(task))) {
                activeAudioStreams->fetch_sub(1, std::memory_order_acq_rel);
                reply(Response::error(503));
            }
            return;
        }

        if (call.name == "library") {
            std::string body;
            {
                std::scoped_lock lock(listMu);
                body = libraryJsonStr;
            }
            reply(Response::json(200, std::move(body)));
            return;
        }

        if (call.name == "playlist") {
            std::optional<LocalPlaylistSnapshot> local;
            {
                std::scoped_lock lock(listMu);
                if (const auto it = localPlaylists.find(call.arg); it != localPlaylists.end()) local = it->second;
            }
            if (local) {
                const CoverMapper covers = [self = shared_from_this()](const std::string& src) {
                    return self->registerCover(src);
                };
                const std::string listId = "pl:" + call.arg;
                json arr = json::array();
                for (const auto& t : local->tracks) arr.push_back(trackJson(t, covers, kThumbPx));
                const std::string countText = std::to_string(local->tracks.size()) + " songs";
                json out = {
                    {"playlist", playlistJson(local->info, call.arg, countText, covers, kCoverPx)},
                    {"count", countText},
                    {"list", listId},
                    {"tracks", std::move(arr)},
                };
                cacheList(listId, local->tracks);
                reply(Response::json(200, out.dump(-1, ' ', false, json::error_handler_t::replace)));
                return;
            }
        }

        if (call.name == "cover") {
            std::string source;
            {
                std::scoped_lock lock(coverMu);
                if (const auto it = coverSources.find(call.arg); it != coverSources.end()) source = it->second;
            }
            if (source.empty()) {
                reply(Response::error(404));
                return;
            }
            auto task = [flag, source = std::move(source), reply]() mutable {
                if (!flag->load(std::memory_order_acquire)) {
                    reply(Response::error(503));
                    return;
                }
                std::string bytes;
                std::string mime = "image/jpeg";
                if (source.rfind("https://", 0) == 0 || source.rfind("http://", 0) == 0) {
                    const auto res = ot::core::HttpClient::get().get(source);
                    if (res.ok() && !res.body.empty()) {
                        bytes = res.body;
                        if (!res.contentType.empty() && res.contentType.rfind("image/", 0) == 0) {
                            mime = res.contentType;
                        } else {
                            mime = imageContentType(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
                        }
                    }
                } else {
                    const auto raw = ot::gfx::readLocalArtworkBytes(fs::path(ot::core::toWide(source)));
                    if (!raw.empty()) {
                        mime = imageContentType(raw.data(), raw.size());
                        bytes.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
                    }
                }
                if (!flag->load(std::memory_order_acquire)) {
                    reply(Response::error(503));
                    return;
                }
                if (bytes.empty()) {
                    reply(Response::error(404));
                    return;
                }
                Response r;
                r.status = 200;
                r.contentType = std::move(mime);
                r.body = std::move(bytes);
                r.headers.push_back({"Cache-Control", "public, max-age=86400"});
                reply(std::move(r));
            };
            if (!apiPool.submit(std::move(task))) {
                reply(Response::error(503));
            }
            return;
        }

        auto weak = weak_from_this();
        auto task = [weak, flag, call = std::move(call), reply]() mutable {
            auto self = weak.lock();
            if (!self || !self->alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire)) {
                reply(Response::error(503));
                return;
            }
            try {
                const CoverMapper covers = [self](const std::string& src) { return self->registerCover(src); };
                if (call.name == "search") {
                    const auto res = ot::ytm::search(call.arg, 20);
                    if (!self->alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire)) {
                        reply(Response::error(503));
                        return;
                    }
                    const std::string listId = "search:" + call.arg;
                    json tracks = json::array();
                    json albums = json::array();
                    json playlists = json::array();
                    json artists = json::array();
                    for (const auto& t : res.tracks) tracks.push_back(trackJson(t, covers, kThumbPx));
                    for (const auto& a : res.albums) albums.push_back(albumJson(a, covers, kThumbPx));
                    for (const auto& p : res.playlists) {
                        playlists.push_back(playlistJson(p, p.id, "", covers, kThumbPx));
                    }
                    for (const auto& ar : res.artists) artists.push_back(artistJson(ar, covers, kThumbPx));
                    self->cacheList(listId, res.tracks);
                    json out = {
                        {"list", listId},
                        {"tracks", std::move(tracks)},
                        {"albums", std::move(albums)},
                        {"playlists", std::move(playlists)},
                        {"artists", std::move(artists)},
                    };
                    reply(Response::json(200, out.dump(-1, ' ', false, json::error_handler_t::replace)));
                } else if (call.name == "album") {
                    const auto alb = ot::ytm::album(call.arg);
                    if (!self->alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire)) {
                        reply(Response::error(503));
                        return;
                    }
                    const std::string listId = "alb:" + call.arg;
                    json tracks = json::array();
                    for (const auto& t : alb.tracks) tracks.push_back(trackJson(t, covers, kThumbPx));
                    const std::string countText = std::to_string(alb.tracks.size()) + " songs";
                    self->cacheList(listId, alb.tracks);
                    json out = {
                        {"album", albumJson(alb, covers, kCoverPx)},
                        {"count", countText},
                        {"list", listId},
                        {"tracks", std::move(tracks)},
                    };
                    reply(Response::json(200, out.dump(-1, ' ', false, json::error_handler_t::replace)));
                } else if (call.name == "playlist") {
                    const auto pl = ot::ytm::playlist(call.arg);
                    if (!self->alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire)) {
                        reply(Response::error(503));
                        return;
                    }
                    const std::string listId = "pl:" + call.arg;
                    json tracks = json::array();
                    for (const auto& t : pl.tracks) tracks.push_back(trackJson(t, covers, kThumbPx));
                    const std::string countText = std::to_string(pl.tracks.size()) + " songs";
                    self->cacheList(listId, pl.tracks);
                    json out = {
                        {"playlist", playlistJson(pl.playlist, call.arg, countText, covers, kCoverPx)},
                        {"count", countText},
                        {"list", listId},
                        {"tracks", std::move(tracks)},
                    };
                    reply(Response::json(200, out.dump(-1, ' ', false, json::error_handler_t::replace)));
                } else if (call.name == "artist") {
                    const auto page = ot::ytm::artistPage(call.arg);
                    if (!self->alive->load(std::memory_order_acquire) || !flag->load(std::memory_order_acquire)) {
                        reply(Response::error(503));
                        return;
                    }
                    const std::string listId = "art:" + call.arg;
                    json tracks = json::array();
                    for (const auto& t : page.topTracks) tracks.push_back(trackJson(t, covers, kThumbPx));
                    json albums = json::array();
                    for (const auto& a : page.albums) albums.push_back(albumJson(a, covers, kThumbPx));
                    self->cacheList(listId, page.topTracks);
                    json out = {
                        {"artist", artistJson(page.artist, covers, kCoverPx)},
                        {"list", listId},
                        {"tracks", std::move(tracks)},
                        {"albums", std::move(albums)},
                    };
                    reply(Response::json(200, out.dump(-1, ' ', false, json::error_handler_t::replace)));
                } else {
                    reply(Response::error(404));
                }
            } catch (const std::exception& ex) {
                reply(Response::json(502, json({{"toast", ex.what()}}).dump()));
            } catch (...) {
                reply(Response::error(500));
            }
        };
        if (!apiPool.submit(std::move(task))) {
            reply(Response::error(503));
        }
    }
};

RemoteController::RemoteController(HWND hwnd, const ot::core::AppPaths& paths)
    : _impl(std::make_shared<Impl>(hwnd, paths)) {}

RemoteController::~RemoteController() {
    if (_impl) {
        _impl->shutdown();
    }
}

void RemoteController::applySettings(ot::ui::ShellState& state, bool allowListen) {
    _impl->ensureLoaded();
    const int wantedPort = std::clamp(state.remotePort > 0 ? state.remotePort : 48484, 1, 65535);
    const std::string wantedBind = state.remoteAddress.empty() ? std::string("0.0.0.0") : state.remoteAddress;

    if (!state.remoteEnabled || !allowListen) {
        _impl->stopSession(false);
        _impl->activeBind.clear();
        _impl->activePort = 0;
        if (!state.remoteEnabled) state.remoteError.clear();
        syncUiState(state);
        return;
    }

    _impl->ensureRouterServer();
    if (_impl->server->running() && _impl->activeBind == wantedBind && _impl->activePort == wantedPort) {
        syncUiState(state);
        return;
    }
    _impl->stopSession(false);
    _impl->beginSession();

    ot::remote::Server::Options opt;
    opt.bindAddress = wantedBind;
    opt.port = static_cast<uint16_t>(wantedPort);
    opt.portAttempts = 10;
    std::string err;
    bool inUse = false;
    if (_impl->server->start(opt, &err, &inUse)) {
        _impl->activeBind = wantedBind;
        _impl->activePort = wantedPort;
        state.remoteError.clear();
        std::string sJson, qJson;
        {
            std::scoped_lock lock(_impl->stateMu);
            sJson = _impl->stateJsonStr;
            qJson = _impl->queueJsonStr;
        }
        _impl->server->broadcast("state", std::move(sJson));
        _impl->server->broadcast("queue", std::move(qJson));
    } else {
        _impl->stopSession(false);
        _impl->activeBind.clear();
        _impl->activePort = 0;
        state.remoteError = err.empty() ? L"Could not start remote server." : ot::core::toWide(err);
    }
    syncUiState(state);
}

void RemoteController::stop() {
    if (_impl) _impl->stopSession(false);
}

void RemoteController::rotateSecret(ot::ui::ShellState& state) {
    _impl->ensureLoaded();
    _impl->store.rotateSecret();
    syncUiState(state);
}

bool RemoteController::revokeDevice(ot::ui::ShellState& state, std::string_view deviceId) {
    _impl->ensureLoaded();
    const std::string id(deviceId);
    const bool removed = _impl->store.revoke(id);
    if (_impl->server) _impl->server->dropDevice(id);
    syncUiState(state);
    return removed;
}

void RemoteController::syncUiState(ot::ui::ShellState& state) {
    _impl->ensureLoaded();
    const std::string host = _impl->resolveDisplayHost(state);
    const uint16_t boundPort =
        (_impl->server && _impl->server->running())
            ? _impl->server->port()
            : static_cast<uint16_t>(std::clamp(state.remotePort > 0 ? state.remotePort : 48484, 1, 65535));
    const std::string secret = _impl->store.pairingSecret();
    const std::string baseUrl = "http://" + host + ":" + std::to_string(boundPort);
    const std::string pairUrl = baseUrl + "/#p=" + secret;

    state.remoteRunning = _impl->server && _impl->server->running();
    state.remoteActivePort = state.remoteRunning ? static_cast<int>(boundPort) : 0;
    state.remoteUrl = ot::core::toWide(baseUrl);
    state.remotePairingSecret = ot::core::toWide(secret);
    const std::wstring widePairUrl = ot::core::toWide(pairUrl);
    if (state.remotePairingUrl != widePairUrl || state.remoteQrMatrix.empty()) {
        state.remotePairingUrl = widePairUrl;
        state.remoteQrMatrix = ot::remote::encodeQrCode(pairUrl);
    }

    const std::vector<std::string> connectedIds =
        _impl->server ? _impl->server->streamDevices() : std::vector<std::string>{};
    const int64_t nowUnix = ot::core::nowUnixSeconds();
    const auto stored = _impl->store.devices();
    state.remotePairedDevices.clear();
    state.remotePairedDevices.reserve(stored.size());
    for (const auto& dev : stored) {
        ot::ui::ShellState::RemotePairedDeviceState uiDev;
        uiDev.id = dev.id;
        uiDev.name = dev.name.empty() ? L"Phone browser" : ot::core::toWide(dev.name);
        uiDev.connected = std::find(connectedIds.begin(), connectedIds.end(), dev.id) != connectedIds.end();
        uiDev.seenText = uiDev.connected ? L"Connected now" : formatLastSeen(dev.lastSeen, nowUnix);
        state.remotePairedDevices.push_back(std::move(uiDev));
    }
}

void RemoteController::publishPlayback(const ot::ui::ShellState& state, const ot::core::QueueStore& queueStore) {
    const ot::remote::CoverMapper covers = [this](const std::string& src) { return _impl->registerCover(src); };
    const auto& q = queueStore.activeQueue();

    ot::catalog::Track currentTrack;
    ot::remote::NowPlaying np;
    np.status = state.playbackActive ? (state.playbackPlaying ? "playing" : "paused") : "idle";
    np.playing = state.playbackActive && state.playbackPlaying;
    np.positionMs = state.playbackPositionMs;
    np.durationMs = state.playbackDurationMs;
    np.speed = 1.0f;
    np.shuffle = q.shuffle ? "on" : "off";
    np.repeat = (q.repeat == "All") ? "all" : ((q.repeat == "One") ? "one" : "off");
    np.liked = state.currentTrackLiked;
    np.canLike = state.playbackActive;
    np.hasNext = !q.order.empty();
    np.volume = std::clamp(static_cast<float>(state.volumePercent) / 100.0f, 0.0f, 1.0f);
    np.contextName = q.name;
    np.webPlayerMode = state.remoteWebPlayerEnabled;
    if (state.remoteWebPlayerEnabled && state.playbackActive && !state.currentTrackPath.empty()) {
        np.webPlayerStreamUrl = "/api/audio";
    }
    if (state.coverAccentAvailable && state.accentMode == 0) {
        const std::string hex = ot::remote::hexColor(state.coverAccent.r, state.coverAccent.g, state.coverAccent.b);
        const float lum =
            0.2126f * state.coverAccent.r + 0.7152f * state.coverAccent.g + 0.0722f * state.coverAccent.b;
        const std::string onHex = lum > 0.45f ? "#111317" : "#FFFFFF";
        np.accentDark = {hex, onHex};
        np.accentLight = {hex, onHex};
    }

    if (state.playbackActive) {
        currentTrack.id = !state.currentTrackId.empty() ? state.currentTrackId : state.currentTrackPath;
        currentTrack.name = ot::core::toUtf8(state.nowPlayingTitle);
        if (!state.nowPlayingArtist.empty()) {
            currentTrack.artists.push_back({"", ot::core::toUtf8(state.nowPlayingArtist)});
        }
        currentTrack.album.name = ot::core::toUtf8(state.nowPlayingAlbum);
        currentTrack.durationMs = static_cast<int>(state.playbackDurationMs);
        const std::string cov = ot::core::toUtf8(state.nowPlayingCoverSource);
        if (cov.rfind("https://", 0) == 0 || cov.rfind("http://", 0) == 0) {
            currentTrack.album.images.push_back({cov, ot::remote::kCoverPx, ot::remote::kCoverPx});
        } else {
            currentTrack.localPath = !cov.empty() ? cov : state.currentTrackPath;
        }
        np.track = &currentTrack;
    }

    std::vector<ot::catalog::Track> queueTrackStorage;
    queueTrackStorage.reserve((std::min<std::size_t>)(50, q.order.size()));
    ot::remote::QueueView qv;
    qv.current = q.currentOrderIndex;
    const std::size_t startIdx =
        (q.currentOrderIndex > 8) ? static_cast<std::size_t>(q.currentOrderIndex - 8) : std::size_t{0};
    const std::size_t maxCount = (std::min<std::size_t>)(q.order.size(), startIdx + 50);
    for (std::size_t oi = startIdx; oi < maxCount; ++oi) {
        const int idx = q.order[oi];
        if (idx < 0 || idx >= static_cast<int>(q.items.size())) continue;
        const auto& qi = q.items[static_cast<std::size_t>(idx)];
        ot::catalog::Track tr;
        tr.id = !qi.id.empty() ? qi.id : (!qi.videoId.empty() ? "yt:" + qi.videoId : qi.localPath);
        tr.videoId = qi.videoId;
        tr.name = qi.name;
        if (!qi.artist.empty()) tr.artists.push_back({"", qi.artist});
        tr.album.name = qi.album;
        tr.localPath = qi.localPath;
        tr.durationMs = qi.durationMs;
        tr.playable = qi.isLocallyPlayable() || !qi.videoId.empty();
        if (!qi.coverUrl.empty()) tr.album.images.push_back({qi.coverUrl, ot::remote::kThumbPx, ot::remote::kThumbPx});
        queueTrackStorage.push_back(std::move(tr));
        qv.items.emplace_back(static_cast<int>(oi), &queueTrackStorage.back());
    }
    if (q.order.size() > maxCount) {
        qv.more = static_cast<int>(q.order.size() - maxCount);
        qv.moreText = "+" + std::to_string(qv.more) + " more queued";
    }

    std::string nextState = ot::remote::stateJson(np, covers);
    std::string nextQueue = ot::remote::queueJson(qv, covers);
    std::string activeLyric = resolveActiveLyricLine(state);
    const int64_t steadyNow =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count();

    bool stateChanged = false;
    bool queueChanged = false;
    {
        std::scoped_lock lock(_impl->stateMu);
        _impl->webPlayerMode = state.remoteWebPlayerEnabled;
        _impl->activeAudioPath = (state.remoteWebPlayerEnabled && state.playbackActive)
            ? state.currentTrackPath
            : std::string{};
        if (nextState != _impl->stateJsonStr) {
            _impl->stateJsonStr = nextState;
            stateChanged = true;
        }
        if (nextQueue != _impl->queueJsonStr) {
            _impl->queueJsonStr = nextQueue;
            queueChanged = true;
        }
        _impl->basePosMs = state.playbackPositionMs;
        _impl->basePosSteadyMs = steadyNow;
        _impl->playing = np.playing;
        _impl->speed = np.speed > 0.1f ? np.speed : 1.0f;
        _impl->lyricLine = std::move(activeLyric);
        _impl->lyricOffsetMs = state.lyricsOffsetMs;
        _impl->lyricLineIndex = state.activeRichLyrics.lines.empty()
            ? -1
            : static_cast<int>(ot::lyrics::activeRichLineIndex(state.activeRichLyrics, state.playbackPositionMs + state.lyricsOffsetMs));
    }

    if (_impl->server && _impl->server->running()) {
        if (stateChanged) _impl->server->broadcast("state", std::move(nextState));
        if (queueChanged) _impl->server->broadcast("queue", std::move(nextQueue));
    }
}

void RemoteController::publishLibrary(const ot::core::LikedTracksStore& liked,
                                      const ot::core::LocalPlaylistStore& playlists) {
    const ot::remote::CoverMapper covers = [this](const std::string& src) { return _impl->registerCover(src); };
    std::unordered_map<std::string, Impl::LocalPlaylistSnapshot> map;
    json plsJson = json::array();

    if (liked.ready()) {
        Impl::LocalPlaylistSnapshot snap;
        snap.info.id = "liked";
        snap.info.name = "Liked Songs";
        snap.info.ownerName = "OmniTune";
        for (const auto& lt : liked.tracks()) {
            ot::catalog::Track tr;
            tr.id = lt.id;
            tr.videoId = lt.videoId;
            tr.name = lt.title;
            if (!lt.artist.empty()) tr.artists.push_back({"", lt.artist});
            tr.album.name = lt.album;
            tr.localPath = lt.localPath;
            tr.durationMs = static_cast<int>(lt.durationMs);
            tr.playable = !lt.localPath.empty() || !lt.videoId.empty();
            snap.tracks.push_back(std::move(tr));
        }
        const std::string countText = std::to_string(snap.tracks.size()) + " songs";
        plsJson.push_back(ot::remote::playlistJson(snap.info, "liked", countText, covers, ot::remote::kThumbPx));
        map.emplace("liked", std::move(snap));
    }

    for (const auto& pj : playlists.playlists()) {
        if (!pj.is_object()) continue;
        const std::string id = pj.value("id", std::string{});
        if (id.empty()) continue;
        Impl::LocalPlaylistSnapshot snap;
        snap.info.id = id;
        snap.info.name = pj.value("name", std::string{"Playlist"});
        snap.info.ownerName = pj.value("owner", std::string{"You"});
        if (const auto img = pj.find("imageUrl"); img != pj.end() && img->is_string() && !img->get<std::string>().empty()) {
            snap.info.images.push_back({img->get<std::string>(), ot::remote::kCoverPx, ot::remote::kCoverPx});
        }
        if (const auto tracks = pj.find("tracks"); tracks != pj.end() && tracks->is_array()) {
            for (const auto& tj : *tracks) {
                if (!tj.is_object()) continue;
                ot::catalog::Track tr;
                tr.id = tj.value("id", std::string{});
                tr.videoId = tj.value("videoId", std::string{});
                tr.name = tj.value("name", tj.value("title", std::string{}));
                tr.localPath = tj.value("localPath", std::string{});
                tr.durationMs = tj.value("durationMs", 0);
                tr.playable = !tr.localPath.empty() || !tr.videoId.empty();
                if (const auto artists = tj.find("artists"); artists != tj.end() && artists->is_array()) {
                    for (const auto& aj : *artists) {
                        if (aj.is_object())
                            tr.artists.push_back({aj.value("id", std::string{}), aj.value("name", std::string{})});
                    }
                } else if (const auto an = tj.find("artist"); an != tj.end() && an->is_string()) {
                    tr.artists.push_back({"", an->get<std::string>()});
                }
                if (const auto alb = tj.find("album"); alb != tj.end() && alb->is_object()) {
                    tr.album.id = alb->value("id", std::string{});
                    tr.album.name = alb->value("name", std::string{});
                    if (const auto imgs = alb->find("images"); imgs != alb->end() && imgs->is_array()) {
                        for (const auto& im : *imgs) {
                            if (im.is_object()) {
                                tr.album.images.push_back(
                                    {im.value("url", std::string{}), im.value("width", 0), im.value("height", 0)});
                            }
                        }
                    }
                }
                snap.tracks.push_back(std::move(tr));
            }
        }
        const std::string countText = std::to_string(snap.tracks.size()) + " songs";
        plsJson.push_back(ot::remote::playlistJson(snap.info, id, countText, covers, ot::remote::kThumbPx));
        map.emplace(id, std::move(snap));
    }

    const std::string nextLib =
        json({{"playlists", std::move(plsJson)}, {"albums", json::array()}, {"artists", json::array()}})
            .dump(-1, ' ', false, json::error_handler_t::replace);
    std::scoped_lock lock(_impl->listMu);
    _impl->localPlaylists = std::move(map);
    _impl->libraryJsonStr = std::move(nextLib);
}

void RemoteController::handleCmdMessage(LPARAM /*lparam*/, const CommandExecutor& exec) {
    std::deque<PendingCmd> batch;
    {
        std::scoped_lock lock(_impl->cmdMu);
        batch.swap(_impl->pendingCmds);
    }
    for (auto& req : batch) {
        if (!req.reply) continue;
        std::vector<ot::catalog::Track> copy;
        const std::vector<ot::catalog::Track>* listPtr = nullptr;
        if (req.body.contains("list") && req.body["list"].is_string()) {
            const std::string key = req.body["list"].get<std::string>();
            std::scoped_lock lock(_impl->listMu);
            if (const auto it = _impl->lists.find(key); it != _impl->lists.end()) {
                copy = it->second;
                listPtr = &copy;
            }
        }
        std::string toastErr;
        const bool ok = exec ? exec(req.body, listPtr, &toastErr) : false;
        if (ok) {
            req.reply(ot::remote::Response::json(200, "{\"ok\":true}"));
        } else if (!toastErr.empty()) {
            req.reply(ot::remote::Response::json(409, json({{"ok", false}, {"toast", toastErr}}).dump()));
        } else {
            req.reply(ot::remote::Response::error(400));
        }
    }
}

} // namespace ot::app
