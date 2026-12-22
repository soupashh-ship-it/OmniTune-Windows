// OmniTune entry point. Phase 1 is a headless diagnostic host (console subsystem); Phase 2 turns the default path
// into the Win32 window and keeps these flags scriptable.
#include "app/AsyncDispatcher.h"
#include "app/CommandPalette.h"
#include "app/Batch3Fixture.h"
#include "musicbrainz/ArtistGenresStore.h"
#include "app/RemoteController.h"
#include <YoutubeExplode/Exceptions.hpp>
#include "app/PlaylistImport.h"
#include "app/SocialPodcastController.h"
#include "app/SpotifyLoginWindow.h"
#include "audio/AudioCache.h"
#include "audio/AudioFocus.h"
#include "audio/AutoEq.h"
#include "audio/AutoEqWorker.h"
#include "audio/Crossfeed.h"
#include "audio/Equalizer.h"
#include "audio/ProgressiveBuffer.h"
#include "audio/StreamResolver.h"
#include "audio/TagWriter.h"
#include "audio/TrackPreview.h"
#include "audio/YouTubeCatalogSearch.h"
#include "audio/Wasapi.h"
#include "audio/WasapiMath.h"
#include "audio/AudioEngine.h"
#include "audio/PlaybackController.h"
#include "audio/DownloadJob.h"
#include "audio/DownloadQueue.h"
#include "audio/MixGains.h"
#include "audio/SmartOrder.h"
#include "audio/Tempo.h"
#include "audio/WebmOpus.h"
#include "core/AppPaths.h"
#include "core/NetworkWatch.h"
#include "core/ScrobbleImport.h"
#include "core/SettingsHelpers.h"
#include "core/Wave3BHelpers.h"
#include "core/Wave3CHelpers.h"
#include "core/Wave3C2Helpers.h"
#include "gfx/Corners.h"
#include <dwmapi.h>
#include <shlobj.h>
#include "core/Audiobooks.h"
#include "core/AutoSmartLists.h"
#include "core/BlacklistStore.h"
#include "core/Daylist.h"
#include "core/HistoryPaging.h"
#include "core/HomeLayout.h"
#include "core/SmartShuffleLogic.h"
#include "core/TasteModel.h"
#include "core/Version.h"
#include "core/ContentFilter.h"
#include "core/CrashHandler.h"
#include "core/HistoryStore.h"
#include "core/Http.h"
#include "core/LocalPlaylistStore.h"
#include "core/LikedTracksStore.h"
#include "core/NetworkAdapters.h"
#include "core/PodcastStore.h"
#include "core/QueueStore.h"
#include "core/RuleLists.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "core/MatchOverrides.h"
#include "core/PlaylistIO.h"
#include "core/PodcastChapters.h"
#include "core/PrivateSession.h"
#include "core/SafeZip.h"
#include "core/Secret.h"
#include "core/SetupLogic.h"
#include "core/ShareCard.h"
#include "core/SingleInstance.h"
#include "core/SongRecognizer.h"
#include "core/StorageSync.h"
#include "core/WorldMap.h"
#include "core/Scrobbler.h"
#include "core/YtmSync.h"
#include "core/DiscordRpc.h"
#include "core/CustomTheme.h"
#include "lyrics/SongFacts.h"
#include "lyrics/Translate.h"
#include "core/SpotifyExport.h"
#include "app/Autostart.h"
#include "app/Commands.h"
#include "app/Shortcuts.h"
#include "core/Settings.h"
#include "core/SleepTimer.h"
#include "core/SnoozeStore.h"
#include "core/SponsorBlock.h"
#include "core/TrackColumns.h"
#include "core/Util.h"
#include "gfx/Theme.h"
#include "gfx/CoverImageCache.h"
#include "gfx/Device.h"
#include "gfx/JpegCover.h"
#include "gfx/Window.h"
#include "lyrics/LyricsCache.h"
#include "lyrics/LyricsLrc.h"
#include "lyrics/LyricsProvider.h"
#include "musicbrainz/MusicBrainz.h"
#include "musicbrainz/LbRadio.h"
#include "podcasts/PodcastService.h"
#include "setup/SetupRegistration.h"
#include "spotify/SpotifyAuth.h"
#include "spotify/SpotifySession.h"
#include "ui/Anim.h"
#include "ui/Micro.h"
#include "ui/Clipboard.h"
#include "ui/MiniPlacement.h"
#include "ui/TextBox.h"
#include "video/OfficialVideo.h"
#include "video/VideoPlayer.h"
#include "video/VideoStreams.h"
#include "gfx/CoverImageCache.h"
#include "gfx/FrameClock.h"
#include "ui/Shell.h"
#include "ui/ConnectScreen.h"
#include "ui/PageHost.h"
#include "ui/TrackTable.h"
#include "ui/LibraryView.h"
#include "ui/ShelfTrack.h"
#include "ui/QueuePanelLayout.h"
#include "ui/ShellInternal.h"
#include "ui/SidebarLayout.h"
#include "ui/TitleBar.h"
#include "ui/Popups.h"
#include "ui/Tokens.h"
#include "updater/Updater.h"
#include "winshell/Smtc.h"
#include "winshell/SongNotifier.h"
#include "winshell/Tray.h"
#include "winshell/WinShell.h"
#include "ytmusic/YtMusic.h"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <commdlg.h>
#include <psapi.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <random>
#include <numeric>
#include <array>
#include <atomic>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct SpotifyAuthCompletion {
    std::optional<ot::spotify::AccountInfo> account;
    std::string accessToken;
    int64_t expiresAtUnix = 0;
    std::wstring error;
};

struct UpdateCheckCompletion {
    ot::updater::CheckResult result;
    std::string error;
};

struct UpdateDownloadCompletion {
    fs::path installer;
    fs::path installDirectory;
    std::string error;
};

struct UpdateDownloadTask {
    std::atomic_bool cancelled{false};
    std::atomic<int64_t> done{0};
    std::atomic<int64_t> total{0};
};

struct ListenBrainzFetchCompletion {
    std::string body;
    std::string error;
};

struct YearReviewSpotifyCompletion {
    std::string message;
    bool ok = false;
};

void postSpotifyAuthCompletion(HWND target, ot::spotify::AuthResult result,
                               const std::shared_ptr<ot::app::AsyncDispatcher>& dispatcher = nullptr) {
    auto completion = std::make_unique<SpotifyAuthCompletion>();
    if (result.ok) {
        completion->account = std::move(result.account);
        completion->accessToken = std::move(result.accessToken);
        completion->expiresAtUnix = result.tokenExpiresAtUnix;
    } else {
        completion->error = ot::core::toWide(result.error);
    }
    if (dispatcher) {
        dispatcher->postCompletion(ot::app::kSpotifyAuthFinishedMessage, std::move(completion));
        return;
    }
    if (::PostMessageW(target, ot::app::kSpotifyAuthFinishedMessage, 0,
                       reinterpret_cast<LPARAM>(completion.get())))
        completion.release();
}

int printUsage() {
    std::printf(
        "OmniTune " OT_APP_VERSION " (native)\n"
        "  --version                 print the version and exit\n"
        "  --dump-paths              print every resolved data path and exit\n"
        "  --dump-parity <dir>       write settings/shortcuts/locales JSON for the parity checker\n"
        "  --test-stream             run the headless core + audio + network diagnostic and exit\n"
        "  --home | --route <name>   open a route; also accepts v0.2.1 --route <RouteKind> <id> [sub-id]\n"
        "  --open-card <name>        open Settings scrolled to a named card (e.g. proxy, connections)\n"
        "  --connect                 open the Spotify sign-in window\n"
        "  --installed | --updated   show the install or update confirmation toast\n"
        "  --autostart               use the configured start-in-tray behavior\n"
        "  --lang=<code>             override the UI language for this process\n"
        "  --screenshot <dir>        render one frame to <dir>/<route>.png and exit (isolated with OMNITUNE_DATA_DIR)\n"
        "  --command <name>          forward play-pause, next, previous, or mini to a running instance\n"
        "  --perf                    open the window, settle, print cold-start/RAM numbers and exit\n"
        "  --help                    this text\n");
    return 87;
}

// Packaged builds load assets from the executable. An explicit directory remains available for theme/catalog editing.
fs::path assetsOverrideDir() {
    const DWORD required = ::GetEnvironmentVariableW(L"OMNITUNE_ASSETS_DIR", nullptr, 0);
    if (required <= 1) return {};
    std::wstring env(required, L'\0');
    const DWORD written = ::GetEnvironmentVariableW(L"OMNITUNE_ASSETS_DIR", env.data(), required);
    if (written == 0 || written >= required) return {};
    env.resize(written);
    return env.empty() ? fs::path{} : fs::path(env);
}

void loadI18n(ot::core::I18n& i18n, const fs::path& overrideDir, std::string_view languageCode) {
    if (overrideDir.empty()) i18n.loadEmbedded(languageCode);
    else i18n.load(languageCode, overrideDir);
}

int dumpPaths() {
    const auto& p = ot::core::AppPaths::get();
    auto line = [](const char* label, const std::wstring& value) {
        std::wprintf(L"%-18hs %ls\n", label, value.c_str());
    };
    std::printf("base resolution: OMNITUNE_DATA_DIR -> portable.txt -> %%LOCALAPPDATA%%\\OmniTune\n");
    line("base", p.base.wstring());
    line("settings", p.settings.wstring());
    line("cache", p.cache.wstring());
    line("audio-cache", p.audioCache.wstring());
    line("accounts", p.accounts.wstring());
    line("history", p.history.wstring());
    line("queues", p.queues.wstring());
    line("smart-lists", p.smartLists.wstring());
    line("scrobble.dat", p.scrobbleSecrets.wstring());
    line("proxy.dat", p.proxySecrets.wstring());
    line("downloads", p.defaultDownloadsDir().wstring());
    return 0;
}

int dumpParity(const fs::path& outDir) {
    std::error_code ec;
    fs::create_directories(outDir, ec);

    ot::core::Settings settings;
    const std::string settingsJson = ot::core::Settings::defaults().dump(2);
    if (!ot::core::writeFileUtf8(outDir / L"settings-defaults.json", settingsJson, false)) return 1;

    loadI18n(ot::core::I18n::get(), assetsOverrideDir(), "en");
    nlohmann::json shortcuts = nlohmann::json::array();
    for (const auto& action : ot::app::shortcuts::actions()) {
        const auto inAppDef = ot::app::shortcuts::defaultBinding(action.id, false);
        const auto globalDef = ot::app::shortcuts::defaultBinding(action.id, true);
        shortcuts.push_back({{"id", action.id},
                             {"label", ot::core::toUtf8(action.name())},
                             {"category", static_cast<int>(action.category)},
                             {"defaultKey", action.defaultCombo},
                             {"flags", action.flags},
                             {"icon", action.icon},
                             {"inAppDefault", ot::app::shortcuts::format(inAppDef)},
                             {"globalDefault", ot::app::shortcuts::format(globalDef)}});
    }
    if (!ot::core::writeFileUtf8(outDir / L"shortcuts.json", shortcuts.dump(2), false)) return 1;

    nlohmann::json locales = nlohmann::json::array();
    for (const auto& language : ot::core::I18n::supported()) {
        locales.push_back({{"code", language.code},
                           {"name", language.name},
                           {"file", language.code == "tr" ? "en.json (virtual)" : language.code + ".json"}});
    }
    if (!ot::core::writeFileUtf8(outDir / L"locales.json", locales.dump(2), false)) return 1;

    std::printf("parity dump written to %ls (%zu shortcuts)\n", outDir.wstring().c_str(),
                ot::app::shortcuts::actions().size());
    return 0;
}

int testStream() {
    int failures = 0;
    auto report = [&failures](const char* name, bool ok, const std::string& detail) {
        std::printf("%-28s %s%s%s\n", name, ok ? "OK" : "FAIL", detail.empty() ? "" : "  ", detail.c_str());
        std::fflush(stdout);
        if (!ok) ++failures;
    };

    const auto& paths = ot::core::AppPaths::get();
    report("data directory", true, ot::core::toUtf8(paths.base.wstring()));
    paths.ensureCreated();

    // settings.json: loads (or creates defaults) and round-trips with a BOM.
    ot::core::Settings settings;
    const bool loaded = settings.loadFrom(paths.settings);
    report("settings", loaded || !fs::exists(paths.settings),
           std::to_string(settings.raw().size()) + " keys, damaged=" + (settings.damaged() ? "yes" : "no"));

    // i18n: 11 languages, catalog present.
    auto& i18n = ot::core::I18n::get();
    loadI18n(i18n, assetsOverrideDir(), {});
    report("i18n catalog", i18n.catalogLoaded(),
           i18n.current() + ", " + std::to_string(i18n.keyCount()) + " strings, " +
               std::to_string(ot::core::I18n::supported().size()) + " languages");

    // shortcuts table.
    const auto table = ot::app::shortcuts::actions();
    ot::app::shortcuts::Overrides bindings;
    const bool normalizedChanged = ot::app::shortcuts::normalize(bindings);
    std::set<std::string> seenDefaults;
    bool uniqueDefaults = true;
    for (const auto& action : table) {
        const auto def = ot::app::shortcuts::defaultBinding(action.id, false);
        if (!def.empty() && !seenDefaults.insert(ot::app::shortcuts::format(def)).second) {
            uniqueDefaults = false;
            break;
        }
    }
    const bool hasOtActions = ot::app::shortcuts::find("go-new-releases") != nullptr &&
                              ot::app::shortcuts::find("friend-activity") != nullptr &&
                              ot::app::shortcuts::find("listen-together") != nullptr;
    report("shortcuts", !table.empty() && !normalizedChanged && bindings.empty() && uniqueDefaults && hasOtActions,
           std::to_string(table.size()) + " actions, " +
               std::to_string(bindings.size()) + " default collisions");

    // WASAPI endpoints.
    const auto devices = ot::audio::listOutputDevices();
    report("audio endpoints", !devices.empty(), std::to_string(devices.size()) + " render device(s)");

    if (!devices.empty()) {
        ot::audio::WasapiOutput output;
        const auto format = ot::audio::mixFormatFor(devices.front().id);
        const int rate = format ? format->sampleRate : 48000;
        const int channels = format ? format->channels : 2;
        const bool opened = output.open(devices.front().id, rate, channels, /*exclusive=*/false);
        std::string detail = opened ? std::to_string(output.sampleRate()) + " Hz / " +
                                         std::to_string(output.channels()) + " ch"
                                    : ot::core::toUtf8(output.lastError());
        report("wasapi shared open", opened, detail);

        if (opened) {
            // Render 100 ms of silence: proves the render path without making noise.
            const std::size_t frames = static_cast<std::size_t>(output.sampleRate() / 10);
            std::vector<float> silence(frames * 2, 0.0f);
            std::size_t written = 0;
            for (int attempt = 0; attempt < 50 && written < frames; ++attempt) {
                written += output.write(std::span<const float>(silence.data() + written * 2,
                                                               (frames - written) * 2));
                if (written < frames) ::Sleep(5);
            }
            report("wasapi render", written > 0, std::to_string(written) + " frames");

            // Per-track exclusive probing: the preferred rate when the endpoint accepts it, else a nearby one.
            const auto exclusive = ot::audio::probeExclusiveFormat(devices.front().id, 48000);
            report("exclusive probe", true,
                   exclusive ? std::to_string(exclusive->sampleRate) + " Hz / " +
                                   std::to_string(exclusive->bitsPerSample) + " bit"
                             : std::string("device reports no exclusive float/PCM format"));

            // The render thread pulls the provider from the endpoint's event callback.
            const int64_t before = output.framesWritten();
            const bool started = output.startRender([](float* out, std::size_t frames) {
                std::fill(out, out + frames * 2, 0.0f);
                return frames;
            });
            if (started) {
                ::Sleep(120);
                const int64_t advanced = output.framesWritten() - before;
                output.stopRender();
                report("wasapi render callback", advanced > 0, std::to_string(advanced) + " frames");
            } else {
                report("wasapi render callback", false, "startRender refused");
            }

            output.drainWithFade(10);
            output.close();
        }
    }

    // File-mapping buffer and cache naming are exercised here too: the diagnostic fails loudly if they break.
    ot::audio::ProgressiveBuffer buffer(ot::audio::ProgressiveBuffer::kMapThreshold);
    const std::vector<std::byte> probe(4096, std::byte{0x5A});
    const bool appended = buffer.append(probe);
    std::vector<std::byte> echo(4096);
    const std::size_t read = buffer.readAt(0, echo);
    report("mapped buffer", appended && read == probe.size() && echo == probe,
           std::to_string(buffer.capacity()) + " bytes reserved");

    report("cache naming", ot::audio::AudioCache::fileNameFor("dQw4w9WgXcQ", 251, "webm") == "dQw4w9WgXcQ-251.webm",
           ot::audio::AudioCache::fileNameFor("dQw4w9WgXcQ", 251, "webm"));

    // ---- End-to-end stream resolution (the real gate: signature cipher + n-param handled by YoutubeExplode) ----
    {
        ot::audio::StreamResolver resolver;
        const auto resolved = resolver.resolve("frIxzllegWg", /*highQuality=*/true);
        std::string detail = resolved.ok ? (resolved.mimeType + " itag=" + std::to_string(resolved.itag) + " " +
                                            std::to_string(resolved.sizeBytes / 1024) + " KB")
                                         : resolved.error;
        report("stream resolve", resolved.ok, detail);

        if (resolved.ok) {
            std::string error;
            const auto cached = resolver.fetchToCache("frIxzllegWg", true, &error);
            report("cache download", cached.has_value(),
                   cached ? cached->filename().string() : error);

            if (cached) {
                const auto again = resolver.fetchToCache("frIxzllegWg", true, &error);
                report("cache reuse", again.has_value() && *again == *cached, "second fetch served from disk");

                // The point of the cache: turn the downloaded container into real PCM, not just bytes on disk.
                const auto decoded = ot::audio::decodeOpusWebm(*cached, 200);
                std::string decodeDetail = decoded.ok
                                               ? std::to_string(decoded.frames) + " frames, " +
                                                     std::to_string(decoded.sampleRate) + " Hz / " +
                                                     std::to_string(decoded.channels) + " ch, RMS " +
                                                     std::to_string(decoded.rms).substr(0, 5)
                                               : decoded.error;
                report("opus decode", decoded.ok, decodeDetail);
                report("opus decode audible", decoded.ok && decoded.rms > 0.0001,
                       std::to_string(decoded.packets) + " packet(s)");

                // The threaded engine: background decode into the ring, then read like a device callback would.
                {
                    ot::audio::AudioEngine engine;
                    std::string engineError;
                    if (engine.open(*cached, &engineError)) {
                        engine.setVolume(0.8f);
                        engine.play();
                        const size_t channels = decoded.channels ? decoded.channels : 2;
                        std::vector<float> block(480 * channels, 0.0f);
                        size_t total = 0;
                        double sumSquares = 0.0;
                        size_t counted = 0;
                        for (int attempt = 0; attempt < 300 && total < 24000; ++attempt) {
                            const size_t got = engine.read(block.data(), 480);
                            if (got == 0) {
                                ::Sleep(5);
                                continue;
                            }
                            for (size_t i = 0; i < got * channels; ++i) {
                                sumSquares += static_cast<double>(block[i]) * block[i];
                                ++counted;
                            }
                            total += got;
                        }
                        const double engineRms = counted ? std::sqrt(sumSquares / static_cast<double>(counted)) : 0.0;
                        report("engine decode", total >= 12000,
                               std::to_string(total) + " frames, " + std::to_string(engine.stats().packetsDecoded) +
                                   " packet(s)");
                        report("engine ring audible", engineRms > 0.0001, "RMS " + std::to_string(engineRms).substr(0, 5));

                        engine.seekMs(2000);
                        ::Sleep(30);
                        size_t afterSeek = 0;
                        for (int attempt = 0; attempt < 300 && afterSeek < 4800; ++attempt) {
                            const size_t got = engine.read(block.data(), 480);
                            if (got == 0) ::Sleep(5);
                            afterSeek += got;
                        }
                        report("engine seek", engine.stats().seeks > 0 && afterSeek > 0 && engine.positionMs() >= 2000,
                               std::to_string(engine.positionMs()) + " ms, " +
                                   std::to_string(engine.stats().seeks) + " seek(s)");
                        engine.close();
                    } else {
                        report("engine open", false, engineError);
                    }
                }

                // Output-stage maths used by the exclusive path.
                short rng = 0x2545;
                float dithered = 0.25f + ot::audio::tpdfDither(rng, 1.0f / 32768.0f);
                report("tpdf dither", std::fabs(dithered - 0.25f) <= 2.0f / 32768.0f, "within +-1 LSB");
                report("cubic volume", std::fabs(ot::audio::cubicVolume(1.0f) - 1.0f) < 1e-6f &&
                                           std::fabs(ot::audio::cubicVolume(0.5f) - 0.125f) < 1e-6f,
                       "0.5 -> 0.125");
            }
        }
    }

    // Crash recovery marker from the previous run (consumed once).
    if (const auto unreported = ot::core::CrashHandler::consumeUnreported())
        std::printf("%-28s %s\n", "previous crash", unreported->c_str());

    std::printf("result: %s (%d failure(s))\n", failures == 0 ? "core diagnostics OK" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}

bool openSidebarPlaylistContextMenu(ot::ui::ShellState& state, ot::ui::Window& host, ot::gfx::Point point) {
    const ot::ui::SidebarLayout sidebar(static_cast<float>(state.windowWidth), state.sidebarWidth, state.sidebarCollapsed);
    if (sidebar.compact || sidebar.collapsed || state.localPlaylists.empty()) return false;
    std::vector<ot::ui::detail::ControlSlotDesc> controls;
    ot::ui::detail::collectSidebarControls(state, controls);
    constexpr std::string_view prefix = "sidebar-playlist-";
    for (const auto& control : controls) {
        if (!control.focusKey.starts_with(prefix)) continue;
        ot::gfx::Rect bounds = control.rect;
        if (control.inSidebarScroll) {
            bounds.top -= state.sidebarScrollOffset;
            bounds.bottom -= state.sidebarScrollOffset;
        }
        if (!bounds.contains(point)) continue;
        const std::string id = control.focusKey.substr(prefix.size());
        const auto selectPlaylist = [&state, id] {
            const auto found = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                            [&](const auto& playlist) { return playlist.id == id; });
            if (found == state.localPlaylists.end()) return;
            state.selectedPlaylistId = id;
            state.selectedPlaylistIndex = static_cast<int>(found - state.localPlaylists.begin());
            state.playlistNameInput = found->name;
            state.playlistDescriptionInput = found->description;
            state.selectedPlaylistTrack = 0;
            state.playlistStatus.clear();
            state.route = ot::ui::Route::Playlists;
        };
        std::vector<ot::ui::MenuItem> items;
        items.push_back({L"Open playlist", "playlist", L"", selectPlaylist});
        items.push_back({L"Rename playlist", "edit", L"", selectPlaylist});
        items.push_back(ot::ui::MenuItem::sep());
        ot::ui::MenuItem remove{L"Delete playlist…", "trash", L"", [&state, &host, id, selectPlaylist] {
            selectPlaylist();
            ot::ui::Dialog::confirm(&host, L"Delete playlist", L"Delete this playlist? This cannot be undone.",
                                    L"Delete", [&state, id] {
                                        state.selectedPlaylistId = id;
                                        state.requestDeletePlaylist = true;
                                    }, true);
        }};
        remove.destructive = true;
        items.push_back(std::move(remove));
        ot::ui::Menu::open(&host, point, std::move(items));
        return true;
    }
    return false;
}

bool openQueueRowContextMenu(ot::ui::ShellState& state, ot::ui::Window& host, ot::gfx::Point point) {
    if (!state.queueDrawerOpen || state.queueHistoryView || state.queueRows.empty()) return false;
    const ot::ui::QueuePanelLayout layout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight),
                                          state.route == ot::ui::Route::NowPlaying);
    if (!layout.viewport.contains(point)) return false;
    const int first = ot::ui::detail::queueFirstUpcoming(state);
    const float offset = state.scrolls[ot::ui::detail::scrollIndexFor(ot::ui::ScrollSurface::Queue)].offset;
    const int index = first + static_cast<int>(std::floor((point.y - layout.viewport.top + offset) /
                                                          ot::ui::QueuePanelLayout::rowHeight));
    if (index < first || index >= static_cast<int>(state.queueRows.size())) return false;
    std::vector<ot::ui::MenuItem> items;
    items.push_back({L"Play now", "play", L"", [&state, index] { state.requestPlayQueueIndex = index; }});
    items.push_back({L"Play next", "queue", L"", [&state, index, first] {
        if (index != first) {
            state.requestMoveQueueFrom = index;
            state.requestMoveQueueTo = first;
        }
    }});
    items.push_back(ot::ui::MenuItem::sep());
    ot::ui::MenuItem remove{L"Remove from queue", "remove", L"", [&state, index] {
        state.requestRemoveQueueIndex = index;
    }};
    remove.destructive = true;
    items.push_back(std::move(remove));
    ot::ui::Menu::open(&host, point, std::move(items));
    return true;
}

} // namespace

bool systemUsesLightTheme() {
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                        KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD value = 0;
    DWORD size = sizeof value;
    const bool light = ::RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
                                          reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
                       value != 0;
    ::RegCloseKey(key);
    return light;
}

void pumpFor(int milliseconds, ot::gfx::Window* win = nullptr) {
    const ULONGLONG end = ::GetTickCount64() + static_cast<ULONGLONG>(milliseconds);
    MSG message{};
    while (::GetTickCount64() < end) {
        while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }
        if (win && win->needsFrame()) {
            if (HANDLE h = win->frameWaitable()) ::WaitForSingleObjectEx(h, 20, TRUE);
            win->render();
        } else {
            ::Sleep(10);
        }
    }
}

struct MemorySample {
    double workingSetMb = 0.0;
    double privateMb = 0.0;
};

MemorySample memorySample() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof counters;
    MemorySample sample;
    if (::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                               sizeof counters)) {
        sample.workingSetMb = static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
        sample.privateMb = static_cast<double>(counters.PrivateUsage) / (1024.0 * 1024.0);
    }
    return sample;
}

struct LaunchOptions {
    ot::ui::Route route = ot::ui::Route::Home;
    std::string openCard;
    std::string languageCode;
    std::string routeId;
    std::wstring routeTitle;
    fs::path screenshot;
    int shotWidth = 1440;
    int shotHeight = 900;
    ot::winshell::Command shellCommand = ot::winshell::Command::None;
    bool perf = false;
    bool benchUi = false;
    bool updated = false;
    bool installed = false;
    bool connect = false;
    bool autostart = false;
    std::string openLink;
    bool playOnLaunch = false;
    bool miniOnLaunch = false;
    uint32_t restartAfterPid = 0;
};

struct ProxyTestCompletion {
    bool ok = false;
    std::wstring message;
};

struct AiBlocklistCompletion {
    ot::core::AiFetchResult result;
};

struct VideoResolveCompletion {
    uint64_t generation = 0;
    std::string trackKey;
    std::string videoId;
    bool usingOfficial = false;
    std::vector<ot::video::TimeAnchor> anchors;
    ot::video::VideoSource source;
    std::wstring statusText;
    bool ok = false;
};

struct OfficialCandidatesCompletion {
    std::string trackKey;
    std::vector<ot::video::OfficialCandidate> candidates;
};

struct LyricsFetchCompletion {
    uint64_t seq = 0;
    std::string trackKey;
    ot::lyrics::LyricsLoadResult result;
};

struct LyricsPickerCompletion {
    uint64_t seq = 0;
    std::string trackKey;
    std::vector<ot::lyrics::LyricsHit> hits;
    std::string error;
};

constexpr UINT_PTR kDownloadRefreshTimer = 0xD04;
constexpr UINT_PTR kCoverBackdropTimer = 0xD07;
constexpr UINT_PTR kMiniPlayerVolumeHudTimer = 0xD09;
constexpr UINT_PTR kVideoRefreshTimer = 0xD0A;
constexpr UINT_PTR kUpdateAutoCheckTimer = 0xD0B;
constexpr UINT_PTR kUpdateProgressTimer = 0xD0C;
constexpr UINT_PTR kStationMixSearchDebounceTimer = 0xD0F;
constexpr UINT_PTR kCatalogSearchTimeoutTimer = 0xD10;
constexpr UINT_PTR kErrorAdvanceTimer = 0xD11;
constexpr UINT kMiniPlayerCommandMessage = WM_APP + 0x241;
constexpr UINT kMiniPlayerVolumeMessage = WM_APP + 0x242;
constexpr UINT kMiniPlayerMenuMessage = WM_APP + 0x243;
constexpr UINT kProxyTestFinishedMessage = WM_APP + 0x244;
constexpr UINT kAiBlocklistFinishedMessage = WM_APP + 0x245;
constexpr UINT kCoverLoadedMessage = WM_APP + 0x246;
constexpr UINT kHomeShelvesLoadedMessage = WM_APP + 0x247;
constexpr UINT kUpcomingReleasesLoadedMessage = WM_APP + 0x26E;
constexpr UINT kHeroCoverResolvedMessage = WM_APP + 0x26F;
constexpr UINT kCatalogSearchLoadedMessage = WM_APP + 0x248;
constexpr UINT kBrowseCollectionLoadedMessage = WM_APP + 0x249;
constexpr UINT kSmtcEventMessage = WM_APP + 0x24A;
constexpr UINT kToastActionMessage = WM_APP + 0x24B;
constexpr UINT kVideoResolveFinishedMessage = WM_APP + 0x24C;
constexpr UINT kOfficialCandidatesFinishedMessage = WM_APP + 0x24D;
constexpr UINT kVideoWindowCloseMessage = WM_APP + 0x24E;
constexpr UINT kLyricsLoadedMessage = WM_APP + 0x24F;
constexpr UINT kLyricsPickerLoadedMessage = WM_APP + 0x250;
constexpr UINT kListenBrainzFetchFinishedMessage = WM_APP + 0x251;
constexpr UINT kYearReviewSpotifyFinishedMessage = WM_APP + 0x252;
constexpr UINT kArtistPageLoadedMessage = WM_APP + 0x253;
constexpr UINT kProfilePageLoadedMessage = WM_APP + 0x254;
constexpr UINT kTrackInfoLoadedMessage = WM_APP + 0x255;
constexpr UINT kStationMixLoadedMessage = WM_APP + 0x256;
constexpr UINT kStationMixQueueLoadedMessage = WM_APP + 0x257;
constexpr UINT kStationMixSearchLoadedMessage = WM_APP + 0x258;
constexpr UINT kPlaylistImportFinishedMessage = WM_APP + 0x259;
constexpr UINT kUpdateCheckFinishedMessage = WM_APP + 0x25A;
constexpr UINT kUpdateDownloadFinishedMessage = WM_APP + 0x25B;
constexpr UINT kInitialLaunchRequestMessage = WM_APP + 0x25C;
constexpr UINT kNewReleasesLoadedMessage = WM_APP + 0x25D;
constexpr UINT kLocalFilesLoadedMessage = WM_APP + 0x25E;
constexpr UINT kAlbumPageLoadedMessage = WM_APP + 0x25F;
constexpr UINT kRadioPageLoadedMessage = WM_APP + 0x260;
constexpr UINT kSearchMoodsLoadedMessage = WM_APP + 0x261;
constexpr UINT kSearchMoodShelvesLoadedMessage = WM_APP + 0x262;
constexpr UINT kAnalyseNowProgressMessage = WM_APP + 0x263;
constexpr UINT kPaletteSearchLoadedMessage = WM_APP + 0x264;
constexpr UINT kArtistFollowFinishedMessage = WM_APP + 0x265;
constexpr UINT kMatchCandidatesLoadedMessage = WM_APP + 0x270;
constexpr UINT kWave1BImportFinishedMessage = WM_APP + 0x271;
constexpr UINT kWave1BImportProgressMessage = WM_APP + 0x272;
constexpr UINT kWave1BDropFinishedMessage = WM_APP + 0x273;
constexpr UINT kAudiobooksBrowseLoadedMessage = WM_APP + 0x274;
constexpr UINT kAudiobooksSearchLoadedMessage = WM_APP + 0x275;
constexpr UINT kAudiobookDetailLoadedMessage = WM_APP + 0x276;
constexpr UINT kTagEditorSaveFinishedMessage = WM_APP + 0x277;
constexpr UINT kSearchAutocompleteLoadedMessage = WM_APP + 0x278;
constexpr UINT kArtistAppearsOnLoadedMessage = WM_APP + 0x279;
constexpr UINT kYtmSyncPreviewLoadedMessage = WM_APP + 0x27A;
constexpr UINT kLyricsTranslateLoadedMessage = WM_APP + 0x27B;
constexpr UINT kSongFactsLoadedMessage = WM_APP + 0x27C;
constexpr UINT kRecognizeLoadedMessage = WM_APP + 0x27D;
constexpr UINT kListenBrainzVerifyLoadedMessage = WM_APP + 0x27E;
constexpr UINT kAsyncDispatchMessage = WM_APP + 0x280;

struct YtmSyncPreviewCompletion {
    bool ok = false;
    std::string error;
    std::vector<ot::core::YtmSyncTrack> liked;
    std::vector<ot::core::YtmSyncPlaylist> playlists;
};
struct LyricsTranslateCompletion {
    std::string cacheKey;
    std::string targetLang;
    ot::lyrics::TranslateResult result;
};
struct SongFactsCompletion {
    std::string trackKey;
    std::optional<ot::lyrics::SongFacts> facts;
    std::string error;
};
struct RecognizeCompletion {
    ot::core::RecognitionOutcome outcome;
    std::string error;
};
struct ListenBrainzVerifyCompletion {
    std::string token;
    std::optional<std::string> user;
    std::string error;
};
struct ArtistFollowCompletion {
    std::string id;
    bool follow = false;
    bool ok = false;
};
struct Wave4AsyncState {
    std::atomic<bool> shuttingDown{false};
    std::mutex mu;
    std::atomic<bool> radioTagsFetching{false};
    bool radioTagsReady = false;
    std::vector<std::pair<std::string, int>> radioTagsPending;
    bool lyricsManualSearchReady = false;
    std::vector<ot::lyrics::LyricsHit> lyricsManualSearchResults;
    std::wstring lyricsManualSearchStatus;
    std::wstring lrclibPublishToast;
    bool lrclibPublishToastError = false;
    std::vector<ot::core::HistoryEntry> scrobbleApiImportedRows;
    std::wstring scrobbleApiToast;
    bool scrobbleApiToastError = false;
    std::string scrobbleApiLastfmUser;
    std::string scrobbleApiListenBrainzUser;
};
struct AtomicBoolResetGuard {
    std::shared_ptr<std::atomic<bool>> flag;
    bool active = true;
    ~AtomicBoolResetGuard() {
        if (active && flag) flag->store(false, std::memory_order_release);
    }
};
struct SearchAutocompleteCompletion { uint64_t gen = 0; std::vector<std::wstring> items; };
struct ArtistAppearsOnCompletion { std::string artistId; std::vector<ot::ui::ArtistReleaseUiState> releases; };
constexpr WPARAM kVideoMenuAlwaysOnTop = 1;
constexpr WPARAM kVideoMenuClose = 2;
constexpr WPARAM kMiniModeStrip = 1;
constexpr WPARAM kMiniModeSquare = 2;
constexpr WPARAM kMiniModeWide = 3;
constexpr WPARAM kMiniToggleOnTop = 4;

std::wstring queueStatusName(ot::audio::downloads::DownloadQueueStatus status) {
    using ot::audio::downloads::DownloadQueueStatus;
    switch (status) {
        case DownloadQueueStatus::Running: return L"Running";
        case DownloadQueueStatus::Paused: return L"Paused";
        case DownloadQueueStatus::Completed: return L"Completed";
        case DownloadQueueStatus::Failed: return L"Failed";
        case DownloadQueueStatus::Cancelled: return L"Cancelled";
        default: return L"Queued";
    }
}

bool refreshDownloadRows(ot::ui::ShellState& state, ot::audio::downloads::DownloadQueue& queue) {
    if (!ot::app::qa::fixtureRoot().empty()) return false;
    using ot::audio::downloads::DownloadQueueStatus;
    std::vector<ot::ui::DownloadRowState> rows;
    bool hasActive = false;
    bool hasPaused = false;
    for (const auto& item : queue.snapshot()) {
        ot::ui::DownloadRowState row;
        row.id = item.id;
        row.title = ot::core::toWide(item.title);
        row.status = queueStatusName(item.status);
        row.progress = static_cast<float>(std::round(std::clamp(item.progress, 0.0, 1.0) * 100.0) / 100.0);
        row.paused = item.status == DownloadQueueStatus::Paused;
        row.canCancel = item.status == DownloadQueueStatus::Queued ||
                        item.status == DownloadQueueStatus::Running ||
                        item.status == DownloadQueueStatus::Paused;
        row.canPause = item.status == DownloadQueueStatus::Queued ||
                       item.status == DownloadQueueStatus::Running;
        row.canRetry = item.status == DownloadQueueStatus::Failed;
        if (item.status == DownloadQueueStatus::Queued || item.status == DownloadQueueStatus::Running) hasActive = true;
        if (row.paused) hasPaused = true;
        row.artist = ot::core::toWide(item.artist);
        row.durationMs = item.result.transcode.outputDurationMs > 0 ? item.result.transcode.outputDurationMs
                                                                    : item.durationMs;
        if (item.status == DownloadQueueStatus::Completed) {
            row.canPlay = !item.result.outputPath.empty();
            row.filePath = item.result.outputPath.wstring();
            row.detail = item.result.skippedExisting ? L"Already in your downloads folder"
                                                     : L"Saved: " + item.result.outputPath.filename().wstring();
        } else if (item.status == DownloadQueueStatus::Paused) {
            row.detail = L"Paused";
        } else if (item.status == DownloadQueueStatus::Failed) {
            row.detail = ot::core::toWide(item.result.error);
        } else if (item.status == DownloadQueueStatus::Cancelled) {
            row.detail = L"Cancelled";
        }
        rows.push_back(std::move(row));
    }
    const bool nextAllPaused = hasPaused && !hasActive;
    const bool allPausedChanged = (state.downloadsAllPaused != nextAllPaused);
    state.downloadsAllPaused = nextAllPaused;
    if (rows == state.downloads) return allPausedChanged;
    for (const auto& row : rows) {
        const auto previous = std::find_if(state.downloads.begin(), state.downloads.end(),
                                           [&](const auto& item) { return item.id == row.id; });
        if (previous == state.downloads.end() || previous->status == row.status) continue;
        if (row.status == L"Completed")
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Download complete: " + row.title,
                              ot::core::nowUnixMs());
        else if (row.status == L"Failed")
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"Download failed: " + row.title,
                              ot::core::nowUnixMs());
    }
    state.downloads = std::move(rows);
    return true;
}

std::wstring formatDurationMs(int64_t durationMs) {
    if (durationMs <= 0) return {};
    const int64_t totalSeconds = durationMs / 1000;
    const int64_t minutes = totalSeconds / 60;
    const int64_t seconds = totalSeconds % 60;
    return std::to_wstring(minutes) + (seconds < 10 ? L":0" : L":") + std::to_wstring(seconds);
}

struct HomeShelvesCompletion {
    std::string catalog;
    std::vector<ot::ui::HomeShelfState> shelves;
    std::string error;
};

struct UpcomingReleasesCompletion {
    std::vector<ot::ui::HomeShelfCard> items;
};

struct HeroCoverCompletion {
    std::wstring title;
    std::wstring coverUrl;
};

struct SearchMoodsCompletion {
    std::vector<ot::ui::SearchMoodUiState> moods;
    std::string error;
};

struct SearchMoodShelvesCompletion {
    std::string params;
    std::vector<ot::ui::HomeShelfState> shelves;
    std::string error;
};

struct NewReleasesCompletion {
    std::vector<ot::ui::NewReleaseCardState> cards;
    std::wstring status;
};

struct LocalFilesCompletion {
    std::vector<ot::ui::LocalFileTrackState> tracks;
    std::vector<std::wstring> missingFolders;
    std::wstring status;
    int reused = 0;
    int read = 0;
    int failed = 0;
    int carried = 0;
};

struct RadioPageCompletion {
    std::vector<ot::ui::RadioStationUiState> stations;
    bool append = false;
    bool hasMore = false;
    int offset = 0;
    int received = 0;
    std::wstring status;
};

std::string radioJsonString(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

int radioJsonInteger(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end()) return 0;
    try {
        if (found->is_number_integer()) return found->get<int>();
        if (found->is_string()) return std::stoi(found->get<std::string>());
    } catch (...) {
    }
    return 0;
}

nlohmann::json radioStationDocument(const ot::ui::RadioStationUiState& station) {
    return {
        {"id", station.id}, {"streamUrl", station.streamUrl}, {"homepage", station.homepage},
        {"favicon", station.favicon}, {"countryCode", station.countryCode}, {"codec", station.codec},
        {"name", ot::core::toUtf8(station.name)}, {"country", ot::core::toUtf8(station.country)},
        {"tags", ot::core::toUtf8(station.tags)}, {"bitrate", station.bitrate}, {"votes", station.votes},
        {"isHls", station.isHls}
    };
}

std::optional<ot::ui::RadioStationUiState> radioStationFromDocument(const nlohmann::json& document) {
    if (!document.is_object()) return std::nullopt;
    ot::ui::RadioStationUiState station;
    station.id = radioJsonString(document, "id");
    station.streamUrl = radioJsonString(document, "streamUrl");
    if (station.id.empty() || station.streamUrl.empty()) return std::nullopt;
    station.homepage = radioJsonString(document, "homepage");
    station.favicon = radioJsonString(document, "favicon");
    station.countryCode = radioJsonString(document, "countryCode");
    station.codec = radioJsonString(document, "codec");
    station.name = ot::core::toWide(radioJsonString(document, "name"));
    station.country = ot::core::toWide(radioJsonString(document, "country"));
    station.tags = ot::core::toWide(radioJsonString(document, "tags"));
    station.bitrate = radioJsonInteger(document, "bitrate");
    station.votes = radioJsonInteger(document, "votes");
    const auto hls = document.find("isHls");
    station.isHls = hls != document.end() && hls->is_boolean() && hls->get<bool>();
    return station;
}

void loadRadioState(const fs::path& path, ot::ui::ShellState& state) {
    const auto content = ot::core::readFileUtf8(path);
    if (!content) return;
    try {
        const auto document = nlohmann::json::parse(*content);
        if (!document.is_object()) return;
        const auto loadList = [&](const char* key, std::vector<ot::ui::RadioStationUiState>& target) {
            const auto found = document.find(key);
            if (found == document.end() || !found->is_array()) return;
            for (const auto& item : *found) {
                if (const auto station = radioStationFromDocument(item)) target.push_back(*station);
                if (target.size() >= 200) break;
            }
        };
        loadList("favorites", state.radioFavorites);
        loadList("recent", state.radioRecent);
        state.radioCountryCode = radioJsonString(document, "selectedCountry");
        state.radioActiveTag = ot::core::toWide(radioJsonString(document, "selectedTag"));
    } catch (...) {
        // An unreadable optional radio cache should not prevent app startup.
    }
}

bool saveRadioState(const fs::path& path, const ot::ui::ShellState& state) {
    nlohmann::json document = nlohmann::json::object();
    document["favorites"] = nlohmann::json::array();
    document["recent"] = nlohmann::json::array();
    for (const auto& station : state.radioFavorites) document["favorites"].push_back(radioStationDocument(station));
    for (const auto& station : state.radioRecent) document["recent"].push_back(radioStationDocument(station));
    document["selectedCountry"] = state.radioCountryCode;
    document["selectedTag"] = ot::core::toUtf8(state.radioActiveTag);
    return ot::core::writeFileUtf8(path, document.dump(2));
}

std::string recentSearchJsonString(const nlohmann::json& object, const char* pascalKey, const char* camelKey) {
    for (const char* key : {pascalKey, camelKey}) {
        const auto found = object.find(key);
        if (found != object.end() && found->is_string()) return found->get<std::string>();
    }
    return {};
}

int64_t recentSearchJsonInteger(const nlohmann::json& object) {
    for (const char* key : {"TimestampUnix", "timestampUnix"}) {
        const auto found = object.find(key);
        if (found == object.end()) continue;
        try {
            if (found->is_number_integer()) return found->get<int64_t>();
        } catch (...) {
        }
    }
    return 0;
}

void loadRecentSearches(const fs::path& path, ot::ui::ShellState& state) {
    const auto content = ot::core::readFileUtf8(path);
    if (!content) return;
    const auto document = nlohmann::json::parse(*content, nullptr, false);
    if (document.is_discarded() || !document.is_array()) return;
    for (const auto& item : document) {
        if (!item.is_object()) continue;
        ot::ui::SearchRecentUiState recent;
        recent.kind = recentSearchJsonString(item, "Kind", "kind");
        if (recent.kind.empty()) recent.kind = "query";
        recent.id = recentSearchJsonString(item, "Id", "id");
        recent.title = ot::core::toWide(recentSearchJsonString(item, "Title", "title"));
        recent.subtitle = ot::core::toWide(recentSearchJsonString(item, "Subtitle", "subtitle"));
        recent.timestampUnix = recentSearchJsonInteger(item);
        if (recent.title.empty()) continue;
        state.recentSearches.push_back(std::move(recent));
        if (state.recentSearches.size() >= 24) break;
    }
}

bool saveRecentSearches(const fs::path& path, const ot::ui::ShellState& state) {
    nlohmann::json document = nlohmann::json::array();
    for (const auto& recent : state.recentSearches) {
        document.push_back({{"Kind", recent.kind}, {"Id", recent.id},
                            {"Title", ot::core::toUtf8(recent.title)},
                            {"Subtitle", ot::core::toUtf8(recent.subtitle)},
                            {"Images", nlohmann::json::array()}, {"TimestampUnix", recent.timestampUnix}});
    }
    return ot::core::writeFileUtf8(path, document.dump(2));
}

const nlohmann::json* stationMixProperty(const nlohmann::json& object, const char* camelKey,
                                         const char* pascalKey) {
    if (!object.is_object()) return nullptr;
    auto found = object.find(camelKey);
    if (found == object.end()) found = object.find(pascalKey);
    return found == object.end() ? nullptr : &*found;
}

std::string stationMixString(const nlohmann::json& object, const char* camelKey, const char* pascalKey) {
    const auto* value = stationMixProperty(object, camelKey, pascalKey);
    return value && value->is_string() ? value->get<std::string>() : std::string{};
}

int stationMixInteger(const nlohmann::json& object, const char* camelKey, const char* pascalKey) {
    const auto* value = stationMixProperty(object, camelKey, pascalKey);
    if (!value) return 0;
    try {
        if (value->is_number_integer()) return value->get<int>();
        if (value->is_string()) return std::stoi(value->get<std::string>());
    } catch (...) {
    }
    return 0;
}

int stationMixSeedKind(const nlohmann::json& seed) {
    const auto* kind = stationMixProperty(seed, "kind", "Kind");
    if (!kind) return 0;
    if (kind->is_number_integer()) return std::clamp(kind->get<int>(), 0, 3);
    if (!kind->is_string()) return 0;
    std::string name = kind->get<std::string>();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (name == "track") return 1;
    if (name == "tag") return 2;
    if (name == "mood") return 3;
    return 0;
}

std::optional<ot::ui::SavedStationMixUiState> stationMixFromDocument(const nlohmann::json& document) {
    if (!document.is_object()) return std::nullopt;
    ot::ui::SavedStationMixUiState station;
    station.id = stationMixString(document, "id", "Id");
    station.name = ot::core::toWide(stationMixString(document, "name", "Name"));
    if (station.id.empty() || station.name.empty()) return std::nullopt;
    if (const auto* discovery = stationMixProperty(document, "discovery", "Discovery")) {
        try {
            if (discovery->is_number()) {
                const double value = discovery->get<double>();
                station.discovery = std::clamp(static_cast<int>(std::lround(value <= 1.0 ? value * 100.0 : value)), 0, 100);
            }
        } catch (...) {
        }
    }
    station.eraFrom = stationMixInteger(document, "eraFrom", "EraFrom");
    station.eraTo = stationMixInteger(document, "eraTo", "EraTo");
    station.createdUnix = stationMixInteger(document, "createdUnix", "CreatedUnix");
    station.updatedUnix = stationMixInteger(document, "updatedUnix", "UpdatedUnix");
    if (const auto* seeds = stationMixProperty(document, "seeds", "Seeds"); seeds && seeds->is_array()) {
        for (const auto& seedDoc : *seeds) {
            if (!seedDoc.is_object()) continue;
            ot::ui::StationMixSeedUiState seed;
            seed.kind = stationMixSeedKind(seedDoc);
            seed.id = stationMixString(seedDoc, "id", "Id");
            seed.mbid = stationMixString(seedDoc, "mbid", "Mbid");
            seed.name = ot::core::toWide(stationMixString(seedDoc, "name", "Name"));
            seed.artistName = ot::core::toWide(stationMixString(seedDoc, "artistName", "ArtistName"));
            seed.imageUrl = ot::core::toWide(stationMixString(seedDoc, "imageUrl", "ImageUrl"));
            if (!seed.name.empty()) station.seeds.push_back(std::move(seed));
            if (station.seeds.size() >= 5) break;
        }
    }
    if (const auto* covers = stationMixProperty(document, "covers", "Covers"); covers && covers->is_array()) {
        for (const auto& cover : *covers) {
            if (!cover.is_string()) continue;
            const std::string url = cover.get<std::string>();
            if (!url.empty()) station.covers.push_back(ot::core::toWide(url));
            if (station.covers.size() >= 4) break;
        }
    }
    return station;
}

void loadStationMixes(const fs::path& path, ot::ui::ShellState& state) {
    const auto content = ot::core::readFileUtf8(path);
    if (!content) return;
    const auto document = nlohmann::json::parse(*content, nullptr, false);
    if (document.is_discarded()) return;
    const nlohmann::json* stations = &document;
    if (document.is_object()) {
        stations = stationMixProperty(document, "stations", "Stations");
    }
    if (!stations || !stations->is_array()) return;
    for (const auto& item : *stations) {
        if (const auto station = stationMixFromDocument(item))
            state.savedStationMixes.push_back(*station);
        if (state.savedStationMixes.size() >= 50) break;
    }
}

bool saveStationMixes(const fs::path& path, const ot::ui::ShellState& state) {
    nlohmann::json document = {{"v", 1}, {"stations", nlohmann::json::array()}};
    for (const auto& station : state.savedStationMixes) {
        nlohmann::json seeds = nlohmann::json::array();
        for (const auto& seed : station.seeds) {
            seeds.push_back({{"kind", seed.kind}, {"id", seed.id}, {"mbid", seed.mbid},
                             {"name", ot::core::toUtf8(seed.name)},
                             {"artistName", ot::core::toUtf8(seed.artistName)},
                             {"imageUrl", ot::core::toUtf8(seed.imageUrl)}});
        }
        nlohmann::json covers = nlohmann::json::array();
        for (const auto& cover : station.covers) covers.push_back(ot::core::toUtf8(cover));
        document["stations"].push_back({
            {"id", station.id}, {"name", ot::core::toUtf8(station.name)}, {"seeds", std::move(seeds)},
            {"discovery", static_cast<double>(station.discovery) / 100.0}, {"eraFrom", station.eraFrom},
            {"eraTo", station.eraTo}, {"createdUnix", station.createdUnix},
            {"updatedUnix", station.updatedUnix}, {"covers", std::move(covers)}});
    }
    return ot::core::writeFileUtf8(path, document.dump(2));
}

std::vector<ot::ui::StationMixSeedUiState> currentStationMixSeeds(const ot::ui::ShellState& state) {
    if (!state.stationMixDraftSeedsDirty && !state.stationMixDraft.seeds.empty())
        return state.stationMixDraft.seeds;
    static constexpr std::array<std::string_view, 9> moods{
        "chill", "happy", "energetic", "melancholic", "romantic", "dark", "uplifting", "dreamy", "party"
    };
    const auto sameName = [](const std::wstring& left, const std::wstring& right) {
        return ot::core::foldForSearch(ot::core::toUtf8(left)) == ot::core::foldForSearch(ot::core::toUtf8(right));
    };
    const auto sameSeed = [&](const ot::ui::StationMixSeedUiState& left,
                              const ot::ui::StationMixSeedUiState& right) {
        if (left.kind != right.kind) return false;
        if (!left.id.empty() && !right.id.empty()) return left.id == right.id;
        if (left.kind == 1 && !left.artistName.empty() && !right.artistName.empty())
            return sameName(left.name, right.name) && sameName(left.artistName, right.artistName);
        return sameName(left.name, right.name);
    };
    std::vector<std::pair<int, std::wstring>> tagTokens;
    const std::string tagsInput = ot::core::toUtf8(state.stationMixTags);
    std::size_t begin = 0;
    while (begin <= tagsInput.size()) {
        const std::size_t end = tagsInput.find(',', begin);
        std::string tag = tagsInput.substr(begin, end == std::string::npos ? end : end - begin);
        const auto first = tag.find_first_not_of(" \t\r\n");
        const auto last = tag.find_last_not_of(" \t\r\n");
        if (first != std::string::npos) {
            tag = tag.substr(first, last - first + 1);
            std::string folded = tag;
            std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            const int kind = std::find(moods.begin(), moods.end(), folded) != moods.end() ? 3 : 2;
            tagTokens.emplace_back(kind, ot::core::toWide(tag));
        }
        if (end == std::string::npos) break;
        begin = end + 1;
    }

    std::vector<ot::ui::StationMixSeedUiState> seeds;
    const auto addSeed = [&](ot::ui::StationMixSeedUiState candidate) {
        if (candidate.name.empty() || seeds.size() >= 5) return;
        if (std::any_of(seeds.begin(), seeds.end(), [&](const auto& selected) {
                return sameSeed(selected, candidate);
            })) return;
        const auto original = std::find_if(state.stationMixDraft.seeds.begin(), state.stationMixDraft.seeds.end(),
            [&](const auto& original) { return sameSeed(original, candidate); });
        if (original != state.stationMixDraft.seeds.end()) {
            seeds.push_back(*original);
        } else {
            seeds.push_back(std::move(candidate));
        }
    };

    for (const auto& seed : state.stationMixDraft.seeds) {
        const bool selectedTag = seed.kind == 2 && std::any_of(tagTokens.begin(), tagTokens.end(), [&](const auto& token) {
            return token.first == 2 && sameName(token.second, seed.name);
        });
        if (seed.kind == 0 || seed.kind == 1 || seed.kind == 3 || selectedTag) addSeed(seed);
    }
    for (auto& [kind, name] : tagTokens) {
        ot::ui::StationMixSeedUiState seed;
        seed.kind = kind;
        seed.name = std::move(name);
        addSeed(std::move(seed));
    }
    return seeds;
}

int stationMixYearValue(const std::wstring& text) {
    try {
        std::size_t consumed = 0;
        const int year = std::stoi(text, &consumed);
        if (consumed != text.size()) return 0;
        return std::clamp(year, 1900, 2100);
    } catch (...) {
        return 0;
    }
}

void recordRecentSearch(const fs::path& path, ot::ui::ShellState& state, std::wstring title) {
    if (title.empty()) return;
    const auto sameQuery = [&](const ot::ui::SearchRecentUiState& recent) {
        if (recent.kind != "query" || recent.title.size() != title.size()) return false;
        for (std::size_t i = 0; i < title.size(); ++i)
            if (std::towlower(recent.title[i]) != std::towlower(title[i])) return false;
        return true;
    };
    std::erase_if(state.recentSearches, sameQuery);
    ot::ui::SearchRecentUiState recent;
    recent.kind = "query";
    recent.title = std::move(title);
    recent.timestampUnix = ot::core::nowUnixMs() / 1000;
    state.recentSearches.insert(state.recentSearches.begin(), std::move(recent));
    if (state.recentSearches.size() > 24) state.recentSearches.resize(24);
    saveRecentSearches(path, state);
}

struct CatalogSearchCompletion {
    uint64_t seq = 0;
    bool append = false;
    bool partial = false;
    bool hasMore = false;
    std::vector<ot::ui::SearchResultRowState> rows;
    std::string error;
};

struct BrowseCollectionCompletion {
    std::wstring title;
    std::vector<ot::core::QueueItem> tracks;
    std::string error;
};

struct PlaylistImportCompletion {
    ot::app::PlaylistImportResult result;
};

struct ArtistPageCompletion {
    std::string id;
    std::string resolvedId;
    ot::catalog::ArtistPage page;
    std::string error;
};

struct AlbumPageCompletion {
    std::string id;
    ot::catalog::Album album;
    std::string error;
};

struct ProfilePageCompletion {
    ot::catalog::Profile profile;
    std::vector<ot::catalog::Playlist> playlists;
    std::string error;
};

struct TrackInfoCompletion {
    ot::catalog::Credits credits;
    std::vector<ot::lyrics::GeniusMatch> genius;
    std::string creditsError;
    std::string geniusError;
};

struct StationMixCompletion {
    std::vector<ot::mb::lbradio::Recording> recordings;
    std::vector<ot::ui::StationMixRowUiState> seedTracks;
    std::string error;
};

struct StationMixSearchCompletion {
    uint64_t requestId = 0;
    std::string query;
    std::vector<ot::ui::StationMixSeedUiState> seeds;
    std::string error;
};

struct StationMixQueueCompletion {
    std::vector<ot::core::QueueItem> items;
    std::string error;
};

struct AnalyseNowProgress {
    int completed = 0;
    int total = 0;
    std::wstring title;
    double bpm = 0.0;
    bool ok = false;
    bool finished = false;
    std::wstring error;
};

std::wstring firstCatalogImageUrl(const std::vector<ot::catalog::Image>& images) {
    return images.empty() ? std::wstring{} : ot::core::toWide(images.front().url);
}

std::string catalogArtistsText(const std::vector<ot::catalog::ArtistRef>& artists) {
    std::string out;
    for (const auto& a : artists) {
        if (a.name.empty()) continue;
        if (!out.empty()) out += ", ";
        out += a.name;
    }
    return out;
}

std::vector<ot::ui::SearchResultRowState> mapCatalogSearchResults(
    const ot::catalog::SearchResults& results, ot::ui::SearchFilterMode mode,
    const ot::core::ContentFilterStore* contentFilter) {
    std::vector<ot::ui::SearchResultRowState> rows;
    auto isAi = [&](const std::string& artistId, const std::string& artistName) {
        return contentFilter && contentFilter->isCertainAi({artistId, artistName});
    };
    if (mode == ot::ui::SearchFilterMode::SpotifyUsers) {
        rows.reserve(results.profiles.size());
        for (const auto& profile : results.profiles) {
            if (profile.id.empty()) continue;
            ot::ui::SearchResultRowState row;
            row.kind = "user";
            row.browseId = profile.id;
            row.title = ot::core::toWide(profile.name.empty() ? profile.username : profile.name);
            row.artist = ot::core::toWide(profile.username.empty() ? "Spotify profile" : "@" + profile.username);
            row.coverSource = firstCatalogImageUrl(profile.images);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeAll) {
        rows.reserve(results.tracks.size() + results.videos.size() + results.artists.size() + results.albums.size() +
                     results.playlists.size() + results.profiles.size());
        for (const auto& track : results.tracks) {
            ot::ui::SearchResultRowState row;
            row.videoId = track.videoId;
            row.kind = "song";
            row.browseId = track.id;
            row.title = ot::core::toWide(track.name);
            const std::string artistName = catalogArtistsText(track.artists);
            const std::string artistId = track.artists.empty() ? std::string{} : track.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(track.album.name);
            row.durationMs = track.durationMs;
            row.duration = formatDurationMs(track.durationMs);
            row.coverSource = firstCatalogImageUrl(track.album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        for (const auto& video : results.videos) {
            ot::ui::SearchResultRowState row;
            row.videoId = video.videoId;
            row.kind = "video";
            row.browseId = video.id;
            row.title = ot::core::toWide(video.name);
            const std::string artistName = catalogArtistsText(video.artists);
            const std::string artistId = video.artists.empty() ? std::string{} : video.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(video.album.name);
            row.durationMs = video.durationMs;
            row.duration = formatDurationMs(video.durationMs);
            row.coverSource = firstCatalogImageUrl(video.album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        for (const auto& artist : results.artists) {
            ot::ui::SearchResultRowState row;
            row.kind = "artist";
            row.artistId = artist.id;
            row.browseId = artist.id;
            row.title = ot::core::toWide(artist.name);
            row.artist = L"Artist";
            row.coverSource = firstCatalogImageUrl(artist.images);
            row.isAiMarked = isAi(artist.id, artist.name);
            rows.push_back(std::move(row));
        }
        for (const auto& album : results.albums) {
            ot::ui::SearchResultRowState row;
            row.kind = "album";
            row.browseId = album.id;
            row.title = ot::core::toWide(album.name);
            const std::string artistName = catalogArtistsText(album.artists);
            const std::string artistId = album.artists.empty() ? std::string{} : album.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(album.year());
            row.coverSource = firstCatalogImageUrl(album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        for (const auto& playlist : results.playlists) {
            ot::ui::SearchResultRowState row;
            row.kind = "playlist";
            row.browseId = playlist.id;
            row.title = ot::core::toWide(playlist.name);
            row.artist = ot::core::toWide(playlist.ownerName.empty() ? "Playlist" : playlist.ownerName);
            row.coverSource = firstCatalogImageUrl(playlist.images);
            rows.push_back(std::move(row));
        }
        for (const auto& profile : results.profiles) {
            if (profile.id.empty()) continue;
            ot::ui::SearchResultRowState row;
            row.kind = "user";
            row.browseId = profile.id;
            row.title = ot::core::toWide(profile.name.empty() ? profile.username : profile.name);
            row.artist = ot::core::toWide(profile.username.empty() ? "Spotify profile" : "@" + profile.username);
            row.coverSource = firstCatalogImageUrl(profile.images);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeVideos) {
        rows.reserve(results.videos.size());
        for (const auto& video : results.videos) {
            ot::ui::SearchResultRowState row;
            row.videoId = video.videoId;
            row.kind = "video";
            row.browseId = video.id;
            row.title = ot::core::toWide(video.name);
            const std::string artistName = catalogArtistsText(video.artists);
            const std::string artistId = video.artists.empty() ? std::string{} : video.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(video.album.name);
            row.durationMs = video.durationMs;
            row.duration = formatDurationMs(video.durationMs);
            row.coverSource = firstCatalogImageUrl(video.album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeAlbums) {
        rows.reserve(results.albums.size());
        for (const auto& a : results.albums) {
            ot::ui::SearchResultRowState row;
            row.kind = "album";
            row.browseId = a.id;
            row.title = ot::core::toWide(a.name);
            const std::string artistName = catalogArtistsText(a.artists);
            const std::string artistId = a.artists.empty() ? std::string{} : a.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(a.year());
            row.coverSource = firstCatalogImageUrl(a.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeArtists) {
        rows.reserve(results.artists.size());
        for (const auto& a : results.artists) {
            ot::ui::SearchResultRowState row;
            row.kind = "artist";
            row.artistId = a.id;
            row.browseId = a.id;
            row.title = ot::core::toWide(a.name);
            row.artist = ot::core::toWide(!a.disambiguation.empty() ? a.disambiguation : "Artist");
            row.coverSource = firstCatalogImageUrl(a.images);
            row.isAiMarked = isAi(a.id, a.name);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubePlaylists) {
        rows.reserve(results.playlists.size());
        for (const auto& p : results.playlists) {
            ot::ui::SearchResultRowState row;
            row.kind = "playlist";
            row.browseId = p.id;
            row.title = ot::core::toWide(p.name);
            row.artist = ot::core::toWide(p.ownerName.empty() ? "Playlist" : p.ownerName);
            row.coverSource = firstCatalogImageUrl(p.images);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    rows.reserve(results.tracks.size() + results.albums.size() + results.artists.size());
    for (const auto& t : results.tracks) {
        ot::ui::SearchResultRowState row;
        row.videoId = t.videoId;
        row.kind = mode == ot::ui::SearchFilterMode::MusicBrainz ? "musicbrainz" : "song";
        row.browseId = t.id;
        row.title = ot::core::toWide(t.name);
        const std::string artistName = catalogArtistsText(t.artists);
        const std::string artistId = t.artists.empty() ? std::string{} : t.artists.front().id;
        row.artistId = artistId;
        row.artist = ot::core::toWide(artistName);
        row.album = ot::core::toWide(t.album.name);
        row.durationMs = t.durationMs;
        row.duration = formatDurationMs(t.durationMs);
        row.coverSource = firstCatalogImageUrl(t.album.images);
        row.isAiMarked = isAi(artistId, artistName);
        rows.push_back(std::move(row));
    }
    if (mode == ot::ui::SearchFilterMode::MusicBrainz) {
        for (const auto& a : results.albums) {
            ot::ui::SearchResultRowState row;
            row.kind = "musicbrainz";
            row.browseId = a.id;
            row.title = ot::core::toWide(a.name);
            const std::string artistName = catalogArtistsText(a.artists);
            row.artist = ot::core::toWide(artistName.empty() ? "Release Group" : artistName);
            row.album = ot::core::toWide(a.year());
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

std::vector<ot::ui::SearchResultRowState> searchLocalResults(const ot::ui::ShellState& state,
                                                             std::wstring_view query) {
    const auto fold = [](std::wstring value) {
        std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        return value;
    };
    const std::wstring needle = fold(std::wstring(query));
    std::vector<ot::ui::SearchResultRowState> rows;
    std::unordered_set<std::wstring> seen;
    const auto append = [&](std::wstring id, std::wstring path, std::wstring title, std::wstring artist,
                            std::wstring album, std::wstring cover, int64_t durationMs) {
        if (path.empty()) return;
        const std::wstring key = fold(path);
        const std::wstring haystack = fold(title + L"\n" + artist + L"\n" + album + L"\n" + path);
        if (haystack.find(needle) == std::wstring::npos) return;
        if (!seen.insert(key).second) return;
        ot::ui::SearchResultRowState row;
        row.kind = "song";
        row.browseId = ot::core::toUtf8(id.empty() ? path : id);
        row.title = std::move(title);
        row.artist = std::move(artist);
        row.album = std::move(album);
        row.localPath = std::move(path);
        row.coverSource = std::move(cover);
        row.durationMs = durationMs;
        row.duration = formatDurationMs(durationMs);
        rows.push_back(std::move(row));
    };
    for (const auto& track : state.likedTracks)
        append(ot::core::toWide(track.id), track.localPath, track.title, track.artist, track.album,
               track.coverSource, track.durationMs);
    for (const auto& track : state.localFileTracks)
        append(ot::core::toWide(track.id), track.path, track.title, track.artist, track.album,
               track.coverSource, track.durationMs);
    for (const auto& download : state.downloads) {
        if (!download.canPlay) continue;
        append(std::to_wstring(download.id), download.filePath, download.title, download.artist, L"",
               download.filePath, download.durationMs);
    }
    return rows;
}

void syncQueueUi(ot::ui::ShellState& state, const ot::core::QueueStore& store) {
    state.queueNames.clear();
    for (const auto& q : store.queues()) state.queueNames.push_back(q.name);
    state.activeQueueIndex = store.activeIndex();
    state.queueRows.clear();
    const auto& q = store.activeQueue();
    state.queueShuffle = q.shuffle;
    state.queueRepeat = q.repeat;
    state.queueRows.reserve(q.order.size());
    for (int oi = 0; oi < static_cast<int>(q.order.size()); ++oi) {
        const int idx = q.order[static_cast<std::size_t>(oi)];
        if (idx < 0 || idx >= static_cast<int>(q.items.size())) continue;
        const auto& item = q.items[static_cast<std::size_t>(idx)];
        ot::ui::QueueDrawerRowState row;
        row.id = item.id;
        row.videoId = item.videoId;
        row.title = ot::core::toWide(item.name);
        row.artist = ot::core::toWide(item.artist);
        row.album = ot::core::toWide(item.album);
        row.localPath = ot::core::toWide(item.localPath);
        row.coverSource = !item.localPath.empty() ? ot::core::toWide(item.localPath) : ot::core::toWide(item.coverUrl);
        row.durationMs = item.durationMs;
        row.bpm = item.bpm;
        row.current = (oi == q.currentOrderIndex);
        state.queueRows.push_back(std::move(row));
    }
}

void syncSnoozeUi(ot::ui::ShellState& state, const ot::core::SnoozeStore& snooze) {
    state.snoozedTrackIds.clear();
    const int64_t now = ot::core::nowUnixSeconds();
    const auto& map = snooze.untilMap();
    state.snoozedTrackIds.reserve(map.size());
    for (const auto& [id, until] : map) {
        if (until > now) state.snoozedTrackIds.push_back(id);
    }
}

void syncAiMarkers(ot::ui::ShellState& state, const ot::core::ContentFilterStore* contentFilter) {
    for (auto& row : state.searchResults) {
        row.isAiMarked = contentFilter && contentFilter->isCertainAi({row.artistId, ot::core::toUtf8(row.artist)});
    }
}

bool refreshSearchResults(ot::ui::ShellState& state, ot::audio::YouTubeCatalogSearch& search,
                          const ot::core::ContentFilterStore* contentFilter = nullptr) {
    if (state.searchFilter != ot::ui::SearchFilterMode::YouTubeSongs) return false;
    const auto snapshot = search.snapshot();
    std::vector<ot::ui::SearchResultRowState> rows;
    rows.reserve(snapshot.results.size());
    for (const auto& item : snapshot.results) {
        ot::ui::SearchResultRowState row;
        row.videoId = item.videoId;
        row.title = ot::core::toWide(item.title);
        row.artist = ot::core::toWide(item.artist);
        row.duration = formatDurationMs(item.durationMs);
        row.durationMs = item.durationMs;
        row.kind = "song";
        if (!item.videoId.empty()) {
            row.coverSource = L"https://i.ytimg.com/vi/" + ot::core::toWide(item.videoId) + L"/hqdefault.jpg";
        }
        row.isAiMarked = contentFilter && contentFilter->isCertainAi({"", item.artist});
        rows.push_back(std::move(row));
    }
    const std::wstring error = ot::core::toWide(snapshot.error);
    const bool hasMore = !rows.empty() && ot::core::toWide(snapshot.query).size() >= 2;
    if (rows == state.searchResults && error == state.searchError && snapshot.searching == state.searchInProgress &&
        hasMore == state.searchHasMore)
        return false;
    state.searchResults = std::move(rows);
    state.searchError = error;
    state.searchInProgress = snapshot.searching;
    state.searchHasMore = hasMore;
    state.searchLoadingMore = false;
    return true;
}

bool refreshLikedTrackRows(ot::ui::ShellState& state, const ot::core::LikedTracksStore& store,
                           const fs::path& bpmStorePath = {}) {
    std::vector<ot::ui::LikedTrackRowState> rows;
    const auto tracks = store.tracks();
    rows.reserve(tracks.size());
    for (const auto& track : tracks) {
        ot::ui::LikedTrackRowState row;
        row.id = track.id;
        row.title = ot::core::toWide(track.title);
        row.artist = ot::core::toWide(track.artist);
        row.album = ot::core::toWide(track.album);
        row.localPath = ot::core::toWide(track.localPath);
        row.durationMs = track.durationMs;
        row.coverSource = row.localPath;
        row.addedAtUnix = track.addedAtUnix;
        if (!bpmStorePath.empty()) {
            if (const auto bpmEntry = ot::audio::readBpmEntry(bpmStorePath, track.id)) {
                row.bpm = bpmEntry->bpm;
                row.camelotKey = ot::core::toWide(bpmEntry->camelot);
                row.musicalKey = ot::core::toWide(bpmEntry->musicalKey);
            }
        }
        rows.push_back(std::move(row));
    }
    if (rows == state.likedTracks) return false;
    state.likedTracks = std::move(rows);
    ++state.collectionDataRevision;
    return true;
}

bool refreshLocalPlaylistRows(ot::ui::ShellState& state, const ot::core::LocalPlaylistStore& store) {
    using Json = nlohmann::json;
    std::vector<ot::ui::LocalPlaylistRowState> rows;
    rows.reserve(store.playlists().size());
    const auto stringField = [](const Json& value, const char* key) {
        const auto field = value.find(key);
        return field != value.end() && field->is_string() ? field->get<std::string>() : std::string{};
    };
    for (const Json& playlist : store.playlists()) {
        ot::ui::LocalPlaylistRowState row;
        row.id = stringField(playlist, "id");
        row.name = ot::core::toWide(stringField(playlist, "name"));
        row.description = ot::core::toWide(stringField(playlist, "description"));
        const auto images = playlist.find("images");
        if (images != playlist.end() && images->is_array() && !images->empty() && images->front().is_object()) {
            const Json& image = images->front();
            const std::string url = stringField(image, "url");
            if (!url.empty() && url.find("://") == std::string::npos) row.coverPath = ot::core::toWide(url);
            const auto width = image.find("width");
            const auto height = image.find("height");
            if (width != image.end() && width->is_number_unsigned()) row.coverWidth = width->get<uint32_t>();
            else if (width != image.end() && width->is_number_integer())
                row.coverWidth = static_cast<uint32_t>((std::max<int64_t>)(0, width->get<int64_t>()));
            if (height != image.end() && height->is_number_unsigned()) row.coverHeight = height->get<uint32_t>();
            else if (height != image.end() && height->is_number_integer())
                row.coverHeight = static_cast<uint32_t>((std::max<int64_t>)(0, height->get<int64_t>()));
        }
        const auto tracks = playlist.find("tracks");
        if (tracks != playlist.end() && tracks->is_array()) {
            row.tracks.reserve(tracks->size());
            for (const Json& track : *tracks) {
                if (!track.is_object()) continue;
                ot::ui::PlaylistTrackRowState item;
                item.id = stringField(track, "id");
                item.title = ot::core::toWide(stringField(track, "name"));
                item.localPath = ot::core::toWide(stringField(track, "localPath"));
                const auto duration = track.find("durationMs");
                if (duration != track.end() && duration->is_number_integer())
                    item.durationMs = duration->get<int64_t>();
                const auto artists = track.find("artists");
                if (artists != track.end() && artists->is_array()) {
                    for (const Json& artist : *artists) {
                        if (!artist.is_object()) continue;
                        const std::string name = stringField(artist, "name");
                        if (name.empty()) continue;
                        if (!item.artist.empty()) item.artist += L", ";
                        item.artist += ot::core::toWide(name);
                    }
                }
                const auto album = track.find("album");
                if (album != track.end() && album->is_object()) {
                    item.album = ot::core::toWide(stringField(*album, "name"));
                    const auto trackImages = album->find("images");
                    if (trackImages != album->end() && trackImages->is_array() && !trackImages->empty() && trackImages->front().is_object())
                        item.cover = ot::core::toWide(stringField(trackImages->front(), "url"));
                }
                const auto explicitValue = track.find("explicit");
                if (explicitValue != track.end() && explicitValue->is_boolean()) item.explicitContent = explicitValue->get<bool>();
                row.tracks.push_back(std::move(item));
            }
        }
        rows.push_back(std::move(row));
    }
    if (rows == state.localPlaylists) return false;
    state.localPlaylists = std::move(rows);
    const auto selected = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
        [&](const auto& playlist) { return playlist.id == state.selectedPlaylistId; });
    state.selectedPlaylistIndex = selected == state.localPlaylists.end()
        ? 0 : static_cast<std::size_t>(selected - state.localPlaylists.begin());
    ++state.collectionDataRevision;
    return true;
}

void loadLyricsForTrack(ot::ui::ShellState& state, const std::string& trackPath) {
    if (state.lyricsDirty && !state.lyricsPath.empty()) {
        if (ot::lyrics::writeLrcFile(fs::path(state.lyricsPath), state.lyricsDocument,
                                     state.lyricsEditor.lines())) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Lyrics saved to the previous track's sidecar."),
                              ot::core::nowUnixMs());
        } else {
            ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                              ot::core::trW(L"Could not save the previous track's edited lyrics."), ot::core::nowUnixMs());
        }
    }
    state.lyricsDocument = {};
    state.lyricsEditor.load({});
    state.lyricsPath.clear();
    state.lyricsTextEntry.clear();
    state.lyricsSelectedLine = 0;
    state.lyricsHasFirstAnchor = false;
    state.lyricsHasSecondAnchor = false;
    state.lyricsCurrentLine = std::numeric_limits<std::size_t>::max();
    state.lyricsDirty = false;
    state.lyricsTextFocused = false;
    if (trackPath.empty()) {
        state.lyricsStatus = L"Play a local track to load its .lrc sidecar.";
        return;
    }

    fs::path sidecar(ot::core::toWide(trackPath));
    sidecar.replace_extension(L".lrc");
    state.lyricsPath = sidecar.wstring();
    std::error_code ec;
    if (!fs::exists(sidecar, ec) && !ec) {
        state.lyricsStatus = L"No local .lrc sidecar. Add lines below to create one.";
        return;
    }
    const auto document = ot::lyrics::readLrcFile(sidecar);
    if (!document || !state.lyricsEditor.load(document->lines)) {
        state.lyricsStatus = L"The local .lrc sidecar could not be parsed.";
        return;
    }
    state.lyricsDocument = *document;
    if (!state.lyricsEditor.lines().empty()) state.lyricsTextEntry = state.lyricsEditor.lines().front().text;
    state.lyricsStatus = L"Loaded the local .lrc sidecar.";
}

bool refreshPlaybackState(ot::ui::ShellState& state, ot::audio::PlaybackController& playback,
                          const ot::core::LikedTracksStore& likedTracks) {
    const auto snapshot = playback.snapshot();
    const std::wstring title = ot::core::toWide(snapshot.title);
    const std::wstring artist = ot::core::toWide(snapshot.artist);
    const std::wstring error = ot::core::toWide(snapshot.error);
    const std::string trackPath = snapshot.active && !snapshot.file.empty()
                                      ? ot::core::toUtf8(snapshot.file.wstring())
                                      : std::string();
    if (const wchar_t* mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE");
        mode && std::wstring_view(mode) == L"radio-active" && !ot::app::qa::fixtureRoot().empty()) return false;
    const bool activeRadio = snapshot.active && snapshot.radio;
    const std::string trackId = !snapshot.trackId.empty()
                                    ? snapshot.trackId
                                    : snapshot.active
                                          ? (trackPath == state.currentTrackPath ? state.currentTrackId
                                                                                 : ot::core::localTrackId(snapshot.file))
                                          : std::string();
    const bool trackChanged = state.currentTrackPath != trackPath || state.currentTrackId != trackId ||
                              state.playbackIsRadio != activeRadio;
    if (trackChanged) loadLyricsForTrack(state, trackPath);
    const auto lyricPreview = snapshot.active
                                  ? ot::lyrics::previewAt(state.lyricsEditor.lines(), snapshot.positionMs)
                                  : ot::lyrics::SyncPreview{};
    const std::size_t currentLyricsLine = lyricPreview.currentLine;
    const auto& miniLyrics = lyricPreview.lines;
    ot::core::LikedTrack currentTrack;
    currentTrack.id = trackId;
    currentTrack.title = snapshot.title;
    currentTrack.artist = snapshot.artist;
    currentTrack.localPath = snapshot.active ? ot::core::toUtf8(snapshot.file.wstring()) : std::string();
    const bool currentTrackLiked = snapshot.active && !activeRadio && likedTracks.isLiked(currentTrack);
    const bool radioCurrentFavorite =
        activeRadio && std::any_of(state.radioFavorites.begin(), state.radioFavorites.end(),
                                   [&](const auto& station) { return snapshot.trackId == "radio:" + station.id; });
    const int64_t bufferedMs = snapshot.active && snapshot.durationMs > 0 ? snapshot.durationMs : 0;
    const std::wstring coverSource = !snapshot.coverSource.empty()
                                         ? snapshot.coverSource
                                         : (snapshot.active && !trackPath.empty()
                                                ? ot::core::toWide(trackPath)
                                                : std::wstring());
    std::optional<ot::gfx::Color> nextAccent;
    if (!coverSource.empty()) {
        if (const auto cover = ot::gfx::CoverImageCache::get().request(coverSource, 256); cover && cover->accent) {
            nextAccent = cover->accent;
        } else {
            nextAccent = ot::gfx::CoverImageCache::get().accentOf(coverSource);
        }
    }
    const bool nextAccentAvailable = nextAccent.has_value();
    const bool accentChanged =
        state.coverAccentAvailable != nextAccentAvailable ||
        (nextAccentAvailable &&
         (state.coverAccent.r != nextAccent->r || state.coverAccent.g != nextAccent->g ||
          state.coverAccent.b != nextAccent->b));
    const std::wstring radioStationName = activeRadio ? ot::core::toWide(snapshot.radioStationName) : std::wstring{};
    const std::wstring radioStreamTitle = activeRadio ? ot::core::toWide(snapshot.radioStreamTitle) : std::wstring{};
    const bool previewErrorNow = !snapshot.previewError.empty();
    if (previewErrorNow) {
        ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::toWide(snapshot.previewError),
                          ot::core::nowUnixMs());
    }
    const bool changed = previewErrorNow ||
                         state.previewActive != snapshot.previewActive ||
                         state.previewTrackId != snapshot.previewTrackId ||
                         state.nowPlayingTitle != title || state.nowPlayingArtist != artist ||
                         state.playbackError != error || state.playbackPositionMs != snapshot.positionMs ||
                         state.playbackDurationMs != snapshot.durationMs || state.playbackActive != snapshot.active ||
                         state.playbackPlaying != snapshot.playing || state.playbackConnecting != snapshot.starting ||
                         state.playbackIsRadio != activeRadio || state.playbackBufferedMs != bufferedMs ||
                         state.currentTrackLiked != currentTrackLiked || state.currentTrackId != trackId ||
                         state.radioCurrentFavorite != radioCurrentFavorite ||
                         state.currentTrackPath != trackPath || state.nowPlayingCoverSource != coverSource ||
                         state.radioStationName != radioStationName || state.radioStreamTitle != radioStreamTitle ||
                         state.transitionActive != snapshot.crossfading || state.autoMixActive != snapshot.autoMixing ||
                         accentChanged || state.miniPlayerLyrics != miniLyrics ||
                         state.lyricsCurrentLine != currentLyricsLine;
    if (!changed) return false;
    state.nowPlayingTitle = title;
    state.nowPlayingArtist = artist;
    state.radioStationName = radioStationName;
    state.radioStreamTitle = radioStreamTitle;
    state.transitionActive = snapshot.crossfading;
    state.autoMixActive = snapshot.autoMixing;
    state.audioBadgeText = activeRadio ? L"LIVE"
                                       : ot::audio::PlaybackController::formatAudioBadge(
                                             snapshot.audioCodec, snapshot.audioBitrateKbps);
    state.audioSourceLabel = snapshot.audioSource;
    state.audioBitrateKbps = snapshot.audioBitrateKbps;
    state.previewActive = snapshot.previewActive;
    state.previewTrackId = snapshot.previewTrackId;
    {
        const std::string displayKey = !trackId.empty() ? trackId : ot::core::toUtf8(title);
        if (!displayKey.empty() && displayKey != state.lastDisplayedTrackKey) {
            if (!state.lastDisplayedTrackKey.empty()) {
                state.trackSwapPrevTitle = state.nowPlayingTitle;
                state.trackSwapPrevCover = state.nowPlayingCoverSource;
                state.trackSwapStartMs = state.animationTimeMs;
            }
            state.lastDisplayedTrackKey = displayKey;
        }
    }
    state.playbackError = error;
    state.playbackPositionMs = snapshot.positionMs;
    state.playbackDurationMs = snapshot.durationMs;
    state.playbackBufferedMs = bufferedMs;
    state.playbackActive = snapshot.active;
    state.playbackPlaying = snapshot.playing;
    state.playbackConnecting = snapshot.starting;
    state.playbackIsRadio = activeRadio;
    state.currentTrackId = trackId;
    state.currentTrackPath = trackPath;
    state.nowPlayingCoverSource = coverSource;
    state.coverAccentAvailable = nextAccentAvailable;
    if (nextAccent) state.coverAccent = *nextAccent;
    else state.coverAccent = {};
    state.currentTrackLiked = currentTrackLiked;
    state.radioCurrentFavorite = radioCurrentFavorite;
    state.miniPlayerLyrics = miniLyrics;
    state.lyricsCurrentLine = currentLyricsLine;
    return true;
}

bool chooseAudioFile(HWND owner, fs::path& source) {
    static constexpr wchar_t filter[] =
        L"Audio files (*.mp3;*.m4a;*.wav;*.flac;*.ogg;*.wma;*.aac;*.webm)\0"
        L"*.mp3;*.m4a;*.wav;*.flac;*.ogg;*.wma;*.aac;*.webm\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Add an audio file to Downloads";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    source = path.data();
    return true;
}

bool choosePlaylistImportFile(HWND owner, fs::path& outFile) {
    static constexpr wchar_t filter[] =
        L"Playlist files (*.m3u;*.m3u8;*.csv;*.tsv;*.xspf;*.json)\0"
        L"*.m3u;*.m3u8;*.csv;*.tsv;*.xspf;*.json\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Import playlist file";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    outFile = path.data();
    return true;
}

bool chooseSpotifyExportFiles(HWND owner, std::vector<fs::path>& outFiles, const wchar_t* title) {
    static constexpr wchar_t filter[] =
        L"Spotify exports (*.zip;*.json)\0*.zip;*.json\0All files (*.*)\0*.*\0";
    std::vector<wchar_t> buf(65536, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = buf.data();
    dialog.nMaxFile = static_cast<DWORD>(buf.size());
    dialog.lpstrTitle = title;
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    outFiles.clear();
    const wchar_t* p = buf.data();
    const std::wstring first = p;
    p += first.size() + 1;
    if (*p == L'\0') {
        outFiles.push_back(fs::path(first));
    } else {
        const fs::path dir(first);
        while (*p != L'\0') {
            const std::wstring name = p;
            outFiles.push_back(dir / name);
            p += name.size() + 1;
        }
    }
    return !outFiles.empty();
}

bool choosePlaylistExportFile(HWND owner, std::wstring_view defaultStem, fs::path& outFile,
                              ot::core::playlistio::Format& outFormat) {
    using ot::core::playlistio::Format;
    static constexpr wchar_t filter[] =
        L"M3U8 Playlist (*.m3u8)\0*.m3u8\0CSV Spreadsheet (*.csv)\0*.csv\0"
        L"XSPF Playlist (*.xspf)\0*.xspf\0OmniTune JSON (*.json)\0*.json\0";
    std::array<wchar_t, 32768> path{};
    const std::wstring safeStem = ot::core::toWide(
        ot::core::playlistio::sanitizeWindowsFilename(ot::core::toUtf8(defaultStem)));
    const size_t copyLen = (std::min)(safeStem.size(), path.size() - 8);
    std::copy_n(safeStem.data(), copyLen, path.data());
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.nFilterIndex = 1;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Export playlist";
    dialog.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    dialog.lpstrDefExt = L"m3u8";
    if (!::GetSaveFileNameW(&dialog)) return false;
    outFile = path.data();
    if (auto fmt = ot::core::playlistio::formatFromPath(outFile)) outFormat = *fmt;
    else if (dialog.nFilterIndex == 2) outFormat = Format::CSV;
    else if (dialog.nFilterIndex == 3) outFormat = Format::XSPF;
    else if (dialog.nFilterIndex == 4) outFormat = Format::JSON;
    else outFormat = Format::M3U;
    return true;
}

nlohmann::json makePlaylistTrackJson(const ot::ui::PlaylistTrackRowState& t) {
    nlohmann::json obj;
    obj["id"] = t.id.empty() ? ot::core::playlistio::importId(ot::core::toUtf8(t.title), ot::core::toUtf8(t.artist))
                             : t.id;
    obj["name"] = ot::core::toUtf8(t.title);
    if (!t.localPath.empty()) obj["localPath"] = ot::core::toUtf8(t.localPath);
    obj["durationMs"] = t.durationMs;
    obj["explicit"] = t.explicitContent;
    if (!t.artist.empty()) {
        obj["artists"] = nlohmann::json::array({{{"name", ot::core::toUtf8(t.artist)}}});
    }
    if (!t.album.empty() || !t.cover.empty()) {
        nlohmann::json alb = {{"name", ot::core::toUtf8(t.album)}};
        if (!t.cover.empty()) alb["images"] = nlohmann::json::array({{{"url", ot::core::toUtf8(t.cover)}}});
        obj["album"] = std::move(alb);
    }
    return obj;
}

nlohmann::json makePlaylistTrackJsonFromIo(const ot::core::playlistio::TrackRow& r) {
    nlohmann::json obj;
    obj["id"] = r.id;
    obj["name"] = r.title;
    if (!r.localPath.empty()) obj["localPath"] = r.localPath;
    obj["durationMs"] = r.durationMs;
    obj["explicit"] = r.explicitContent;
    if (!r.artist.empty()) obj["artists"] = nlohmann::json::array({{{"name", r.artist}}});
    if (!r.album.empty() || !r.coverUrl.empty()) {
        nlohmann::json alb = {{"name", r.album}};
        if (!r.coverUrl.empty()) alb["images"] = nlohmann::json::array({{{"url", r.coverUrl}}});
        obj["album"] = std::move(alb);
    }
    return obj;
}

struct MatchCandidatesCompletion {
    std::string trackId;
    std::string currentVideoId;
    std::vector<ot::audio::MatchCandidate> candidates;
    std::string error;
};

struct Wave1BImportProgress {
    double progress = 0.0;
    std::wstring detail;
};

struct Wave1BImportCompletion {
    bool ok = false;
    bool cancelled = false;
    std::string kind; // "spotify-zip" | "spotify-history" | "playlist-file"
    std::wstring title;
    std::wstring summary;
    std::wstring detail;
    ot::core::spotify_export::Library spotifyLib;
    ot::core::playlistio::ParsedPlaylist parsedPlaylist;
    std::size_t historyAdded = 0;
};

struct Wave1BDropCompletion {
    std::vector<ot::core::QueueItem> audioItems;
    std::vector<ot::core::playlistio::ParsedPlaylist> playlists;
    std::vector<ot::core::spotify_export::Library> spotifyLibs;
    std::size_t historyAdded = 0;
    std::wstring summary;
};

bool isAudioDropExt(std::wstring extLower) {
    return extLower == L".mp3" || extLower == L".flac" || extLower == L".m4a" || extLower == L".wav" ||
           extLower == L".ogg" || extLower == L".opus" || extLower == L".wma" || extLower == L".aac" ||
           extLower == L".webm";
}

std::wstring toLowerWide(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

bool chooseCoverImageFile(HWND owner, fs::path& outFile) {
    static constexpr wchar_t filter[] =
        L"Images (*.jpg;*.jpeg;*.png)\0*.jpg;*.jpeg;*.png\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose cover artwork";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    outFile = path.data();
    return true;
}

struct AudiobooksListCompletion {
    std::vector<ot::core::audiobook::Summary> items;
    std::string error;
};

struct AudiobookDetailCompletion {
    std::string bookId;
    std::optional<ot::core::audiobook::Book> book;
};

struct TagEditorSaveCompletion {
    size_t succeeded = 0;
    size_t failed = 0;
    std::vector<std::wstring> editedPaths;
    std::wstring lastError;
};

ot::ui::ShellState::AudiobookCardUi toAudiobookCardUi(const ot::core::audiobook::Summary& s,
                                                      double progress = 0.0, bool saved = false) {
    ot::ui::ShellState::AudiobookCardUi c;
    c.id = s.id;
    c.title = ot::core::toWide(s.title);
    c.author = ot::core::toWide(s.author);
    c.language = ot::core::toWide(s.language);
    c.coverUrl = ot::core::toWide(s.effectiveCoverUrl());
    c.totalMs = s.totalMs;
    c.progress = progress;
    c.saved = saved;
    return c;
}

void refreshAudiobookSavedUi(ot::ui::ShellState& state, const ot::core::audiobook::AudiobookStore& store) {
    state.audiobookSaved.clear();
    for (const auto& sb : store.savedBooks()) {
        state.audiobookSaved.push_back(toAudiobookCardUi(sb.summary, sb.progressFraction(), true));
    }
}

bool chooseAutoEqFile(HWND owner, fs::path& profileFile) {
    static constexpr wchar_t filter[] =
        L"Equalizer APO profiles (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Import an Equalizer APO AutoEq profile";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) return false;
    profileFile = path.data();
    return true;
}

bool chooseAnalyticsFiles(HWND owner, bool listenBrainz, std::vector<fs::path>& files) {
    HRESULT dialogResult = E_FAIL;
    std::vector<fs::path> selectedPaths;
    HANDLE doneEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HWND safeOwner = (owner && ::IsWindow(owner)) ? owner : nullptr;
    std::thread dialogThread([&] {
        try {
            const HRESULT apartmentResult = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(apartmentResult)) {
                dialogResult = apartmentResult;
            } else {
                Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
                dialogResult = ::CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(dialog.GetAddressOf()));
                if (SUCCEEDED(dialogResult) && dialog) {
                    const COMDLG_FILTERSPEC lastfmFilters[] = {
                        {L"Last.fm exports (*.csv;*.tsv;*.txt;*.json;*.jsonl;*.zip)",
                         L"*.csv;*.tsv;*.txt;*.json;*.jsonl;*.zip"},
                        {L"All files (*.*)", L"*.*"}};
                    const COMDLG_FILTERSPEC listenBrainzFilters[] = {
                        {L"ListenBrainz exports (*.json;*.jsonl;*.listens;*.txt;*.zip)",
                         L"*.json;*.jsonl;*.listens;*.txt;*.zip"},
                        {L"All files (*.*)", L"*.*"}};
                    dialogResult = dialog->SetFileTypes(2, listenBrainz ? listenBrainzFilters : lastfmFilters);
                    if (SUCCEEDED(dialogResult)) {
                        DWORD options = 0;
                        dialogResult = dialog->GetOptions(&options);
                        if (SUCCEEDED(dialogResult)) {
                            dialogResult = dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM |
                                                              FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
                        }
                    }
                    if (SUCCEEDED(dialogResult))
                        dialogResult = dialog->SetTitle(listenBrainz ? L"Import ListenBrainz history files"
                                                                     : L"Import Last.fm history files");
                    if (SUCCEEDED(dialogResult)) dialogResult = dialog->Show(safeOwner);
                    if (SUCCEEDED(dialogResult)) {
                        Microsoft::WRL::ComPtr<IShellItemArray> results;
                        dialogResult = dialog->GetResults(results.GetAddressOf());
                        DWORD count = 0;
                        if (SUCCEEDED(dialogResult) && results) dialogResult = results->GetCount(&count);
                        for (DWORD i = 0; SUCCEEDED(dialogResult) && results && i < count; ++i) {
                            Microsoft::WRL::ComPtr<IShellItem> item;
                            dialogResult = results->GetItemAt(i, item.GetAddressOf());
                            if (FAILED(dialogResult) || !item) break;
                            PWSTR path = nullptr;
                            dialogResult = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                            if (SUCCEEDED(dialogResult) && path) selectedPaths.emplace_back(path);
                            ::CoTaskMemFree(path);
                        }
                    }
                }
                ::CoUninitialize();
            }
        } catch (...) {
            dialogResult = E_UNEXPECTED;
        }
        if (doneEvent) ::SetEvent(doneEvent);
    });
    if (doneEvent) {
        for (;;) {
            const DWORD wr = ::MsgWaitForMultipleObjects(1, &doneEvent, FALSE, INFINITE, QS_SENDMESSAGE);
            if (wr == WAIT_OBJECT_0 || wr == WAIT_FAILED) break;
            MSG msg{};
            ::PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
        ::CloseHandle(doneEvent);
    }
    if (dialogThread.joinable()) dialogThread.join();
    if (FAILED(dialogResult) || selectedPaths.empty()) return false;
    files = std::move(selectedPaths);
    return true;
}

bool choosePlaylistCover(HWND owner, std::vector<uint8_t>& encoded, uint32_t& width, uint32_t& height,
                         std::wstring& error) {
    static constexpr wchar_t filter[] =
        L"JPEG images (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0All files (*.*)\0*.*\0";
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose a JPEG playlist cover";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!::GetOpenFileNameW(&dialog)) {
        if (::CommDlgExtendedError() != 0) error = L"The cover file dialog could not open.";
        return false;
    }

    if (!ot::gfx::normalizePlaylistCoverJpeg(path.data(), encoded, width, height)) {
        error = L"The selected image is not a supported JPEG cover.";
        return false;
    }
    return true;
}

bool chooseFolder(HWND owner, fs::path& directory, std::wstring_view title) {
    const HWND safeOwner = (owner && ::IsWindow(owner)) ? owner : nullptr;
    if (safeOwner) ::SetForegroundWindow(safeOwner);
    HRESULT dialogResult = E_FAIL;
    std::wstring selectedPath;
    HANDLE doneEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread dialogThread([&] {
        try {
            const HRESULT apartmentResult = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(apartmentResult)) {
                dialogResult = apartmentResult;
            } else {
                Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
                dialogResult = ::CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(dialog.GetAddressOf()));
                if (SUCCEEDED(dialogResult) && dialog) {
                    DWORD options = 0;
                    dialogResult = dialog->GetOptions(&options);
                    if (SUCCEEDED(dialogResult))
                        dialogResult =
                            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
                    if (SUCCEEDED(dialogResult)) dialogResult = dialog->SetTitle(std::wstring(title).c_str());
                    if (SUCCEEDED(dialogResult)) dialogResult = dialog->Show(safeOwner);
                    if (SUCCEEDED(dialogResult)) {
                        Microsoft::WRL::ComPtr<IShellItem> item;
                        dialogResult = dialog->GetResult(item.GetAddressOf());
                        if (SUCCEEDED(dialogResult) && item) {
                            PWSTR path = nullptr;
                            dialogResult = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
                            if (SUCCEEDED(dialogResult) && path) selectedPath = path;
                            ::CoTaskMemFree(path);
                        }
                    }
                }
                ::CoUninitialize();
            }
        } catch (...) {
            dialogResult = E_UNEXPECTED;
        }
        if (doneEvent) ::SetEvent(doneEvent);
    });
    if (doneEvent) {
        for (;;) {
            const DWORD wr = ::MsgWaitForMultipleObjects(1, &doneEvent, FALSE, INFINITE, QS_SENDMESSAGE);
            if (wr == WAIT_OBJECT_0 || wr == WAIT_FAILED) break;
            MSG msg{};
            ::PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
        ::CloseHandle(doneEvent);
    }
    if (dialogThread.joinable()) dialogThread.join();
    if (FAILED(dialogResult) || selectedPath.empty()) return false;
    directory = selectedPath;
    return true;
}

std::vector<ot::ui::LocalFileTrackState> loadLocalFileCache(const fs::path& cachePath) {
    std::vector<ot::ui::LocalFileTrackState> tracks;
    std::ifstream input(cachePath, std::ios::binary);
    if (!input) return tracks;
    try {
        nlohmann::json document;
        input >> document;
        if (!document.is_array()) return tracks;
        tracks.reserve(document.size());
        for (const auto& item : document) {
            if (!item.is_object()) continue;
            ot::ui::LocalFileTrackState track;
            track.path = ot::core::toWide(item.value("path", std::string{}));
            if (track.path.empty()) continue;
            track.id = item.value("id", ot::core::toUtf8(track.path));
            track.title = ot::core::toWide(item.value("title", std::string{}));
            track.artist = ot::core::toWide(item.value("artist", std::string{}));
            track.album = ot::core::toWide(item.value("album", std::string{}));
            track.albumArtist = ot::core::toWide(item.value("albumArtist", std::string{}));
            track.coverSource = ot::core::toWide(item.value("cover", std::string{}));
            track.durationMs = item.value("durationMs", int64_t{});
            track.sizeBytes = item.value("sizeBytes", uint64_t{});
            track.lastWriteTicks = item.value("lastWriteTicks", int64_t{});
            track.trackNumber = item.value("trackNumber", uint32_t{});
            track.year = item.value("year", uint32_t{});
            if (track.title.empty()) track.title = fs::path(track.path).stem().wstring();
            tracks.push_back(std::move(track));
        }
    } catch (...) {
        tracks.clear();
    }
    return tracks;
}

std::wstring localScanPathKey(fs::path path) {
    std::wstring key = path.lexically_normal().wstring();
    for (wchar_t& ch : key) {
        if (ch == L'/') ch = L'\\';
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (key.size() > 3 && !key.empty() && key.back() == L'\\') key.pop_back();
    return key;
}

bool localPathWithin(const fs::path& path, const fs::path& root) {
    const std::wstring file = localScanPathKey(path);
    const std::wstring folder = localScanPathKey(root);
    if (file == folder) return true;
    return file.size() > folder.size() && file.compare(0, folder.size(), folder) == 0 &&
           (folder.empty() || folder.back() == L'\\' || file[folder.size()] == L'\\');
}

std::wstring localShellString(IPropertyStore* store, REFPROPERTYKEY key) {
    if (!store) return {};
    PROPVARIANT value{};
    ::PropVariantInit(&value);
    std::wstring result;
    if (SUCCEEDED(store->GetValue(key, &value))) {
        if (value.vt == VT_LPWSTR && value.pwszVal) result = value.pwszVal;
        else if (value.vt == VT_BSTR && value.bstrVal) result = value.bstrVal;
        else if (value.vt == (VT_VECTOR | VT_LPWSTR) && value.calpwstr.cElems > 0 && value.calpwstr.pElems[0])
            result = value.calpwstr.pElems[0];
        else if (value.vt == VT_UI4) result = std::to_wstring(value.ulVal);
        else if (value.vt == VT_I4) result = std::to_wstring(value.lVal);
        else if (value.vt == VT_UI2) result = std::to_wstring(value.uiVal);
    }
    ::PropVariantClear(&value);
    return result;
}

uint32_t localShellUnsigned(IPropertyStore* store, REFPROPERTYKEY key) {
    if (!store) return 0;
    PROPVARIANT value{};
    ::PropVariantInit(&value);
    uint32_t result = 0;
    if (SUCCEEDED(store->GetValue(key, &value))) {
        if (value.vt == VT_UI4) result = value.ulVal;
        else if (value.vt == VT_I4 && value.lVal > 0) result = static_cast<uint32_t>(value.lVal);
        else if (value.vt == VT_UI2) result = value.uiVal;
    }
    ::PropVariantClear(&value);
    return result;
}

std::wstring localDirectoryCover(const fs::path& directory) {
    constexpr std::array<const wchar_t*, 6> names{{L"cover.jpg", L"cover.png", L"folder.jpg",
                                                   L"folder.png", L"front.jpg", L"artwork.jpg"}};
    for (const wchar_t* name : names) {
        const fs::path candidate = directory / name;
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec) && !ec) return candidate.wstring();
    }
    return {};
}

ot::ui::LocalFileTrackState readLocalFileMetadata(const fs::path& path, uint64_t sizeBytes,
                                                  int64_t lastWriteTicks, bool& metadataRead) {
    ot::ui::LocalFileTrackState track;
    track.path = path.wstring();
    track.id = ot::core::toUtf8(track.path);
    track.sizeBytes = sizeBytes;
    track.lastWriteTicks = lastWriteTicks;
    track.title = path.stem().wstring();
    track.artist = L"Unknown artist";
    track.album = L"Local Files";
    track.coverSource = localDirectoryCover(path.parent_path());

    HRESULT result = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitialize = SUCCEEDED(result);
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    const HRESULT opened = ::SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                                IID_PPV_ARGS(store.GetAddressOf()));
    if (SUCCEEDED(opened) && store) {
        const std::wstring title = localShellString(store.Get(), PKEY_Title);
        const std::wstring artist = localShellString(store.Get(), PKEY_Music_Artist);
        const std::wstring album = localShellString(store.Get(), PKEY_Music_AlbumTitle);
        const std::wstring albumArtist = localShellString(store.Get(), PKEY_Music_AlbumArtist);
        if (!title.empty()) track.title = title;
        if (!artist.empty()) track.artist = artist;
        if (!album.empty()) track.album = album;
        if (!albumArtist.empty()) track.albumArtist = albumArtist;
        track.trackNumber = localShellUnsigned(store.Get(), PKEY_Music_TrackNumber);
        track.year = localShellUnsigned(store.Get(), PKEY_Media_Year);
        PROPVARIANT duration{};
        ::PropVariantInit(&duration);
        if (SUCCEEDED(store->GetValue(PKEY_Media_Duration, &duration))) {
            if (duration.vt == VT_UI8) track.durationMs = static_cast<int64_t>(duration.uhVal.QuadPart / 10'000ull);
            else if (duration.vt == VT_I8 && duration.hVal.QuadPart > 0)
                track.durationMs = static_cast<int64_t>(duration.hVal.QuadPart / 10'000ll);
        }
        ::PropVariantClear(&duration);
        metadataRead = true;
    }
    if (uninitialize) ::CoUninitialize();

    const std::size_t separator = track.title.find(L" - ");
    if (track.artist == L"Unknown artist" && separator != std::wstring::npos) {
        track.artist = track.title.substr(0, separator);
        track.title = track.title.substr(separator + 3);
    }
    return track;
}

LocalFilesCompletion scanLocalFiles(const std::vector<std::wstring>& roots, const fs::path& cachePath) {
    LocalFilesCompletion completion;
    std::unordered_map<std::wstring, ot::ui::LocalFileTrackState> previous;
    for (auto& item : loadLocalFileCache(cachePath))
        previous.emplace(localScanPathKey(item.path), std::move(item));

    constexpr std::size_t kMaxTracks = 50'000;
    constexpr std::array<std::wstring_view, 8> extensions{{L".mp3", L".flac", L".m4a", L".aac",
                                                           L".wav", L".wma", L".ogg", L".opus"}};
    std::unordered_map<std::wstring, std::wstring> directoryCovers;
    std::vector<fs::path> missingRoots;
    std::error_code ec;
    for (const std::wstring& rootText : roots) {
        const fs::path root(rootText);
        if (!fs::is_directory(root, ec) || ec) {
            completion.missingFolders.push_back(rootText);
            missingRoots.push_back(root);
            ec.clear();
            continue;
        }
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        if (ec) {
            ++completion.failed;
            ec.clear();
            continue;
        }
        for (; it != end && completion.tracks.size() < kMaxTracks; it.increment(ec)) {
            if (ec) { ++completion.failed; ec.clear(); continue; }
            const fs::directory_entry entry = *it;
            const bool symlink = entry.is_symlink(ec);
            if (ec) { ++completion.failed; ec.clear(); continue; }
            if (symlink) {
                if (entry.is_directory(ec)) it.disable_recursion_pending();
                ec.clear();
                continue;
            }
            if (entry.is_directory(ec)) { ec.clear(); continue; }
            if (ec) { ++completion.failed; ec.clear(); continue; }
            if (!entry.is_regular_file(ec)) { ec.clear(); continue; }
            const fs::path path = entry.path();
            std::wstring extension = path.extension().wstring();
            for (wchar_t& ch : extension) ch = static_cast<wchar_t>(std::towlower(ch));
            if (std::find(extensions.begin(), extensions.end(), extension) == extensions.end()) continue;
            const DWORD attributes = ::GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_OFFLINE) != 0 ||
                (attributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS) != 0) continue;
            const uint64_t size = entry.file_size(ec);
            if (ec) { ++completion.failed; ec.clear(); continue; }
            const auto writeTime = entry.last_write_time(ec);
            if (ec) { ++completion.failed; ec.clear(); continue; }
            const int64_t ticks = static_cast<int64_t>(writeTime.time_since_epoch().count());
            const std::wstring key = localScanPathKey(path);
            const auto cached = previous.find(key);
            if (cached != previous.end() && cached->second.sizeBytes == size && cached->second.lastWriteTicks == ticks) {
                completion.tracks.push_back(cached->second);
                ++completion.reused;
            } else {
                bool metadataRead = false;
                auto track = readLocalFileMetadata(path, size, ticks, metadataRead);
                const std::wstring parentKey = localScanPathKey(path.parent_path());
                auto [cover, inserted] = directoryCovers.try_emplace(parentKey);
                if (inserted) cover->second = track.coverSource;
                else if (track.coverSource.empty()) track.coverSource = cover->second;
                if (metadataRead) ++completion.read;
                else ++completion.failed;
                completion.tracks.push_back(std::move(track));
            }
        }
        if (completion.tracks.size() >= kMaxTracks) break;
    }

    for (const auto& [key, track] : previous) {
        if (std::any_of(completion.tracks.begin(), completion.tracks.end(), [&](const auto& item) {
                return localScanPathKey(item.path) == key;
            })) continue;
        const fs::path path(track.path);
        if (std::any_of(missingRoots.begin(), missingRoots.end(), [&](const fs::path& root) {
                return localPathWithin(path, root);
            })) {
            completion.tracks.push_back(track);
            ++completion.carried;
        }
    }
    std::stable_sort(completion.tracks.begin(), completion.tracks.end(), [](const auto& left, const auto& right) {
        if (left.album != right.album) return left.album < right.album;
        if (left.artist != right.artist) return left.artist < right.artist;
        if (left.trackNumber != right.trackNumber && left.trackNumber != 0 && right.trackNumber != 0)
            return left.trackNumber < right.trackNumber;
        return left.title < right.title;
    });

    nlohmann::json document = nlohmann::json::array();
    for (const auto& track : completion.tracks) {
        document.push_back({{"id", track.id}, {"path", ot::core::toUtf8(track.path)},
                            {"title", ot::core::toUtf8(track.title)}, {"artist", ot::core::toUtf8(track.artist)},
                            {"album", ot::core::toUtf8(track.album)},
                            {"albumArtist", ot::core::toUtf8(track.albumArtist)},
                            {"cover", ot::core::toUtf8(track.coverSource)},
                            {"durationMs", track.durationMs}, {"sizeBytes", track.sizeBytes},
                            {"lastWriteTicks", track.lastWriteTicks}, {"trackNumber", track.trackNumber},
                            {"year", track.year}});
    }
    std::error_code writeError;
    fs::create_directories(cachePath.parent_path(), writeError);
    if (!writeError) {
        fs::path temporary = cachePath;
        temporary += L".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (output) output << document.dump(2);
            else writeError = std::make_error_code(std::errc::io_error);
        }
        if (!writeError && !::MoveFileExW(temporary.c_str(), cachePath.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            writeError = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
    }
    if (writeError) completion.status = L"Index updated, but its cache could not be saved.";
    else if (completion.tracks.empty()) completion.status = roots.empty()
        ? L"Add a music folder to build your local index."
        : L"No supported audio files were found in the watched folders.";
    else completion.status = L"Indexed " + std::to_wstring(completion.tracks.size()) + L" local tracks.";
    if (completion.tracks.size() == kMaxTracks)
        completion.status += L" The 50,000 track indexing limit was reached.";
    return completion;
}

int runApp(const LaunchOptions& options) {
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    auto& settings = ot::core::Settings::get();
    ot::ui::ShellState state;
    if (const auto folders = settings.raw().find("localFolders");
        folders != settings.raw().end() && folders->is_array()) {
        for (const auto& folder : *folders) {
            if (folder.is_string()) state.localFilesFolders.push_back(ot::core::toWide(folder.get<std::string>()));
        }
    }
    {
        const std::string view = settings.raw().value("localView", std::string("songs"));
        if (view == "albums") state.localFilesTab = ot::ui::LocalFilesTab::Albums;
        else if (view == "artists") state.localFilesTab = ot::ui::LocalFilesTab::Artists;
        else if (view == "folders") state.localFilesTab = ot::ui::LocalFilesTab::Folders;
        else state.localFilesTab = ot::ui::LocalFilesTab::Songs;
        state.localFilesCurrentFolder = ot::core::toWide(settings.text("localFolder"));
    }
    std::optional<ot::ui::ShellState> routeTransitionFrom;
    std::shared_ptr<UpdateDownloadTask> updateDownloadTask;
    ot::updater::ReleaseInfo pendingUpdateRelease;
    const nlohmann::json emptySettingsMap = nlohmann::json::object();
    const ot::ui::LibraryPreferences libraryPreferences = ot::ui::loadLibraryPreferences(
        settings.raw().value("libraryView", emptySettingsMap),
        settings.raw().value("librarySort", emptySettingsMap));
    state.libraryViewMode = libraryPreferences.view;
    state.librarySortMode = libraryPreferences.sort;
    state.downloadMp3Kbps = settings.integer("downloadMp3Kbps");
    state.downloadPreserveOriginal = (state.downloadMp3Kbps == 0);
    state.speechDspTotalSavedMs = static_cast<uint64_t>((std::max)(0, settings.integer("speechDspTotalSavedMs")));
    state.sponsorBlockEnabled = settings.flag("sponsorBlockEnabled");
    std::atomic<int> pendingNetOnline{-1};
    ot::core::NetworkWatch networkWatch([&pendingNetOnline](bool online) {
        pendingNetOnline.store(online ? 1 : 0, std::memory_order_release);
    });
    if (ot::app::qa::fixtureRoot().empty() && !ot::core::NetworkWatch::isOnline()) {
        state.offlineBannerActive = true;
        state.offlineBannerMessage = L"Offline mode — showing downloaded tracks and cached library.";
    }
    uint64_t lastSpeechFramesDropped = 0;
    auto wave4Async = std::make_shared<Wave4AsyncState>();
    state.volumePercent = static_cast<int>(std::lround(std::clamp(settings.volume(), 0.0f, 1.0f) * 100.0f));
    state.sidebarWidth = ot::ui::SidebarLayout::validWidth(settings.real("sidebarWidth"));
    state.sidebarCollapsed = settings.flag("sidebarCollapsed");
    state.themeMode = std::clamp(settings.integer("theme"), 0, 2);
    state.themeDark = settings.text("themeDark");
    state.themeLight = settings.text("themeLight");
    state.customThemeActive = settings.flag("customThemeActive");
    state.accentMode = settings.integer("accentMode");
    state.fixedAccent = settings.text("fixedAccent");
    state.uiFont = ot::core::toWide(settings.text("uiFont"));
    {
        const std::string cat = settings.text("openCatalog");
        state.openCatalog = (cat == "mb" || cat == "musicbrainz") ? "mb" : "ytm";
    }
    state.cornerRadiusPx = ot::gfx::corners::clampSetting(settings.integer("cornerRadius"));
    ot::ui::setCornerRadius(state.cornerRadiusPx);
    state.grainEnabled = settings.flag("grain");
    state.seekWaveEnabled = settings.flag("seekWave");
    state.edgeLightEnabled = settings.flag("edgeLight");
    state.micaBackdropEnabled = settings.flag("micaBackdrop");
    {
        const int z = settings.integer("uiZoom");
        state.uiZoomPercent = (z == 80 || z == 90 || z == 100 || z == 110 || z == 125 || z == 150) ? z : 100;
    }
    state.settingsExpandedCards = 0u;
    state.reduceMotion = settings.flag("reduceMotion");
    state.startWithWindows = settings.flag("startWithWindows");
    state.startInTray = settings.flag("startInTray");
    state.closeToTray = settings.flag("closeToTray");
    state.trayIconMono = settings.flag("trayIconMono");
    state.taskbarProgressEnabled = settings.flag("taskbarProgress");
    state.songNotificationsEnabled = settings.flag("songNotifications");
    state.syncPaused = settings.flag("syncPaused");
    state.syncRemoveDropped = settings.flag("syncRemoveDropped");
    state.syncCapGb = settings.integer("syncCapGb");
    state.audioCacheMb = settings.integer("audioCacheMb") > 0 ? settings.integer("audioCacheMb") : 1024;
    state.bpmAnalysisEnabled = settings.flag("bpmAnalysis");
    state.lyricsTranslateEnabled = settings.flag("lyricsTranslate");
    state.lyricsTranslateTo = settings.text("lyricsTranslateTo");
    (void)settings.flag("scrobbleEnabled");
    {
        const bool skipOnboarding = !options.screenshot.empty() || options.perf || options.benchUi ||
                                    !ot::app::qa::fixtureRoot().empty();
        ot::ui::initConnectScreenState(state, settings.flag("catalogChosen"), skipOnboarding);
    }
    state.shortcutOverrides = ot::app::commands::overrides();
    state.pageTransitionsEnabled = settings.flag("pageTransitions");
    ot::ui::motion::setReduced(state.reduceMotion);
    state.exclusiveAudio = settings.exclusiveAudio();
    state.outputDeviceId = ot::core::toWide(settings.text("outputDeviceId"));
    state.outputDeviceName = ot::core::toWide(settings.text("outputDeviceName"));
    state.podcastVoiceBoost = settings.flag("podcastVoiceBoost");
    state.podcastTrimSilence = settings.flag("podcastTrimSilence");
    state.syncOnMetered = settings.flag("syncOnMetered");
    state.newReleaseNotifications = settings.flag("newReleaseNotifications");
    state.updateCheckEnabled = settings.flag("updateCheck");
    state.genreLookup = settings.flag("genreLookup");
    state.remoteEnabled = settings.flag("remoteEnabled");
    state.remotePort = settings.integer("remotePort");
    state.remotePortInput = std::to_wstring(state.remotePort > 0 ? state.remotePort : 48484);
    state.remoteAddress = settings.text("remoteAddress");
    {
        const int q = settings.integer("videoQuality");
        state.videoQuality = (q == 360 || q == 480 || q == 720 || q == 1080) ? q : 720;
        state.videoOfficial = settings.flag("videoOfficial");
        state.rememberVideoMode = settings.flag("rememberVideoMode");
        state.videoModeActive = state.rememberVideoMode && settings.flag("videoMode");
        state.videoOnTop = settings.flag("videoOnTop");
    }
    state.lyricsEnabled = settings.flag("lyricsEnabled");
    state.lyricsRomanize = settings.flag("lyricsRomanize");
    state.lyricsInDownloads = settings.flag("lyricsInDownloads");
    state.lyricsSources = settings.text("lyricsSources");
    const std::string savedAiFilter = settings.text("aiFilter");
    state.aiFilter = (savedAiFilter == "mark" || savedAiFilter == "hide") ? savedAiFilter : "off";
    state.nowUnixSeconds = ot::core::nowUnixSeconds();
    if (options.updated)
        ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"OmniTune was updated successfully."),
                          state.nowUnixSeconds * 1000, 7000);
    if (options.installed)
        ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                          ot::core::trW(L"OmniTune installed. Open from the Start menu anytime."),
                          state.nowUnixSeconds * 1000, 7000);
    if (const auto hidden = settings.raw().find("supportCardHiddenAt");
        hidden != settings.raw().end() && hidden->is_number_integer()) {
        state.supportCardHiddenAt = hidden->get<int64_t>();
    }
    state.trackColumnsMask = static_cast<uint32_t>(ot::core::parseTrackColumns(settings.text("trackColumns")));
    state.normalizeVolume = settings.flag("normalizeVolume");
    {
        const int lt = settings.integer("loudnessTarget");
        state.loudnessTarget = (lt == -19 || lt == -14 || lt == -11 || lt == -7) ? lt : -14;
    }
    {
        const std::string tm = settings.text("transition");
        state.transitionMode = (tm == "off" || tm == "crossfade" || tm == "smart" || tm == "automix") ? tm : "smart";
    }
    state.crossfadeSec = std::clamp(settings.integer("crossfadeSec"), 0, 12);
    if (state.transitionMode != "off" && state.crossfadeSec == 0) state.transitionMode = "off";
    state.musicSpeed = std::clamp(settings.real("musicSpeed") > 0.0f ? settings.real("musicSpeed") : 1.0f, 0.5f, 2.0f);
    state.podcastSpeed = std::clamp(settings.real("podcastSpeed") > 0.0f ? settings.real("podcastSpeed") : 1.0f, 0.5f, 2.0f);
    state.audioQualityTier = std::clamp(settings.integer("quality"), 0, 2);
    state.sponsorBlockEnabled = settings.flag("sponsorBlockEnabled");
    {
        const std::string sbCats = settings.text("sponsorBlockCategories");
        state.sponsorBlockCategories = sbCats.empty() ? "music_offtopic,sponsor,selfpromo,interaction" : sbCats;
    }
    state.preloadNext = settings.flag("preloadNext");
    state.endlessPlayback = settings.flag("endlessPlayback");
    state.smartShuffle = settings.flag("smartShuffle");
    if (const auto ec = settings.raw().find("enhancedCollections"); ec != settings.raw().end() && ec->is_array()) {
        state.enhancedPlaylistIds.clear();
        for (const auto& item : *ec) {
            if (item.is_string()) state.enhancedPlaylistIds.push_back(item.get<std::string>());
        }
    }
    state.tasteModel = settings.flag("tasteModel");
    state.altSource = settings.text("altSource").empty() ? "off" : settings.text("altSource");
    state.altSoundCloud = settings.flag("altSoundCloud");
    state.previewMode = settings.text("previewMode").empty() ? "hold" : settings.text("previewMode");
    state.crossfeedPreset = settings.text("crossfeed").empty() ? "off" : settings.text("crossfeed");
    {
        int64_t savedUntil = 0;
        if (const auto it = settings.raw().find("privateSessionUntil");
            it != settings.raw().end() && it->is_number_integer()) {
            savedUntil = it->get<int64_t>();
        }
        ot::core::privsession::init(savedUntil);
        state.privateSessionActive = ot::core::privsession::active();
        state.privateSessionLabel = state.privateSessionActive ? L"PRIVATE" : L"";
    }
    state.pauseOnDeviceLoss = settings.flag("pauseOnDeviceLoss");
    state.resumeOnDeviceReturn = settings.flag("resumeOnDeviceReturn");
    state.callAction = settings.text("callAction").empty() ? "none" : settings.text("callAction");
    state.compactLists = settings.flag("compactLists");
    {
        const std::string vm = settings.text("visualizerMode");
        state.visualizerMode = (vm == "bars" || vm == "ring" || vm == "wave" || vm == "aurora") ? vm : "ring";
    }
    state.visualizerLyrics = settings.flag("visualizerLyrics");
    ot::core::SleepTimer sleepTimer;
    ot::core::SponsorBlock sponsorBlock;
    ot::core::TasteModel tasteModel;
    ot::core::BlacklistStore blacklistStore;
    ot::core::HomeLayoutConfig homeLayout;
    bool wave2bStoresLoaded = false;
    std::atomic<uint64_t> autocompleteGen{0};
    std::wstring lastAutocompleteQuery;
    int64_t autocompleteDirtyAtMs = 0;
    const fs::path tastePath = ot::core::AppPaths::get().base / L"taste.json";
    const fs::path blacklistPath = ot::core::AppPaths::get().base / L"blacklist.json";
    const fs::path homeLayoutPath = ot::core::AppPaths::get().base / L"home-layout.json";
    const fs::path savedAlbumsPath = ot::core::AppPaths::get().base / L"saved-albums.json";
    const auto saveSavedAlbumsAtomic = [&]() -> bool {
        std::error_code ec;
        fs::create_directories(savedAlbumsPath.parent_path(), ec);
        if (ec) {
            ot::core::Log::warn("Library", "create_directories saved-albums failed: " + ec.message());
            return false;
        }
        const fs::path tmp = savedAlbumsPath.wstring() + L".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) {
                ot::core::Log::warn("Library", "open saved-albums temp failed, GetLastError=" + std::to_string(::GetLastError()));
                return false;
            }
            out << nlohmann::json(state.savedAlbumIds).dump();
            if (!out) {
                ot::core::Log::warn("Library", "write saved-albums temp failed, GetLastError=" + std::to_string(::GetLastError()));
                return false;
            }
        }
        if (!::MoveFileExW(tmp.c_str(), savedAlbumsPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            ot::core::Log::warn("Library", "MoveFileExW saved-albums failed, GetLastError=" + std::to_string(::GetLastError()));
            return false;
        }
        return true;
    };
    const auto refreshDaylist = [&](const std::vector<ot::core::HistoryEntry>& histEntries) {
        std::time_t now = std::time(nullptr);
        std::tm local{};
        int hour = 19, wday = 5;
        if (localtime_s(&local, &now) == 0) { hour = local.tm_hour; wday = local.tm_wday; }
        const auto mix = ot::core::buildDaylistMix(histEntries, tasteModel, hour, wday, 25);
        state.daylistTitle = mix.title;
        state.daylistSubtitle = mix.subtitle;
        state.daylistTracks.clear();
        for (const auto& t : mix.tracks) {
            if (blacklistStore.isBlocked(t.id, t.title, "", t.artist, static_cast<int>(t.durationMs))) continue;
            state.daylistTracks.push_back({t.id, ot::core::toWide(t.title), ot::core::toWide(t.artist),
                                           ot::core::toWide(t.album), {}, t.durationMs});
        }
        if (state.daylistTracks.empty()) {
            for (const auto& t : state.likedTracks) {
                if (state.daylistTracks.size() >= 15) break;
                if (blacklistStore.isBlocked(t.id, ot::core::toUtf8(t.title), "", ot::core::toUtf8(t.artist), static_cast<int>(t.durationMs))) continue;
                state.daylistTracks.push_back({t.id, t.title, t.artist, t.album, t.localPath, t.durationMs});
            }
        }
    };
    const auto ensureWave2bStoresLoaded = [&](const std::vector<ot::core::HistoryEntry>& histEntries) {
        if (wave2bStoresLoaded) return;
        wave2bStoresLoaded = true;
        tasteModel.load(tastePath);
        blacklistStore.load(blacklistPath);
        homeLayout.load(homeLayoutPath);
        state.homeShelfOrder = homeLayout.shelfOrder;
        state.homeHiddenShelves = homeLayout.hiddenShelves;
        state.homePins.clear();
        for (const auto& p : homeLayout.pins) {
            state.homePins.push_back({p.kind, p.id, ot::core::toWide(p.title),
                                      ot::core::toWide(p.subtitle), ot::core::toWide(p.cover)});
        }
        state.blacklistTracks.clear();
        state.blacklistArtists.clear();
        for (const auto& e : blacklistStore.tracks())
            state.blacklistTracks.emplace_back(e.id, ot::core::toWide(e.name));
        for (const auto& e : blacklistStore.artists())
            state.blacklistArtists.emplace_back(e.id, ot::core::toWide(e.name));
        try {
            std::ifstream in(savedAlbumsPath);
            if (in) {
                const auto j = nlohmann::json::parse(in, nullptr, false);
                if (j.is_array()) {
                    state.savedAlbumIds.clear();
                    for (const auto& v : j) if (v.is_string()) state.savedAlbumIds.push_back(v.get<std::string>());
                }
            }
        } catch (const std::exception& ex) {
            ot::core::Log::warn("Library", std::string("load saved-albums failed: ") + ex.what());
        } catch (...) {
            ot::core::Log::warn("Library", "load saved-albums failed: unknown error");
        }
        ot::core::ensureAutoSmartLists(state.smartRuleLists);
        {
            std::ifstream bin(ot::core::AppPaths::get().bpmStore);
            if (bin) {
                const auto doc = nlohmann::json::parse(bin, nullptr, false);
                if (doc.is_array()) state.bpmAnalyzedCount = static_cast<int>(doc.size());
                else if (doc.is_object() && doc.contains("tracks") && doc["tracks"].is_object())
                    state.bpmAnalyzedCount = static_cast<int>(doc["tracks"].size());
            }
        }
        refreshDaylist(histEntries);
    };
    // Wave 2C: Strictly lazy-loaded stores (zero startup I/O before first paint)
    ot::lyrics::TranslateCache translateCache;
    ot::core::RecognitionHistoryStore recognitionHistory;
    ot::core::PodcastShowPrefsStore podcastShowPrefs;
    ot::core::DownloadSyncStore downloadSyncStore;
    ot::core::ArtistCountryStore artistCountryStore;
    bool wave2cStoresLoaded = false;
    const auto refreshStorageUi = [&] {
        const auto& paths = ot::core::AppPaths::get();
        const fs::path dlDir = state.downloadsDirectory.empty() ? (paths.base / L"downloads") : fs::path(state.downloadsDirectory);
        const auto rep = ot::core::scanStorageUsage(dlDir, paths.base / L"cache", paths.base / L"covers", paths.base / L"lyrics");
        state.storageTotalText = ot::core::formatStorageBytes(rep.totalBytes);
        state.storageCategories.clear();
        for (const auto& c : rep.categories) {
            state.storageCategories.push_back({c.id, c.label, ot::core::formatStorageBytes(c.bytes), c.fileCount});
        }
    };
    const auto refreshWorldMapUi = [&](const std::vector<ot::core::HistoryEntry>& histEntries) {
        const auto stats = ot::core::aggregateListeningByCountry(histEntries, artistCountryStore);
        state.worldMapCountries.clear();
        for (const auto& st : stats) {
            std::wstring top;
            for (std::size_t i = 0; i < st.topArtists.size() && i < 3; ++i) {
                if (i > 0) top += L", ";
                top += ot::core::toWide(st.topArtists[i]);
            }
            state.worldMapCountries.push_back({st.code, ot::core::toWide(st.name), st.playCount, st.latDeg, st.lonDeg, std::move(top)});
        }
    };
    const auto ensureWave2cStoresLoaded = [&](const std::vector<ot::core::HistoryEntry>& histEntries) {
        if (wave2cStoresLoaded) return;
        wave2cStoresLoaded = true;
        const auto& paths = ot::core::AppPaths::get();
        translateCache.setPath(paths.base / L"lyrics-translate-cache.json");
        recognitionHistory.setPath(paths.base / L"recognition-history.json");
        podcastShowPrefs.setPath(paths.base / L"podcast-show-prefs.json");
        downloadSyncStore.setPath(paths.base / L"sync.json");
        artistCountryStore.setPath(paths.base / L"artist-countries.json");
        const auto syncRules = downloadSyncStore.rules();
        state.autoSyncLikedSongs = syncRules.syncLikedSongs;
        state.autoSyncStorageCapMb = syncRules.storageCapMb;
        state.recognizeHistory.clear();
        for (const auto& e : recognitionHistory.entries()) {
            state.recognizeHistory.emplace_back(ot::core::toWide(e.title), ot::core::toWide(e.artist));
        }
        refreshWorldMapUi(histEntries);
    };
    // Wave 2D lazy stores (strictly loaded on demand after first paint).
    auto scrobbler = std::make_shared<ot::core::Scrobbler>();
    std::string lastScrobbledTrackKey;
    std::string lastNowPlayingTrackKey;
    int64_t activeTrackStartedUnix = 0;
    int64_t lastDiscordPosSec = -1;
    std::string lastDiscordTrackKey;
    int lastDiscordPlaying = -1;
    int smartShuffleAdvanceCount = 0;
    int64_t lastAutoSyncCheckMs = 0;
    ot::core::YtmSyncLedger ytmSyncLedger;
    ot::core::YtmSyncPreview pendingYtmSyncPreview;
    bool hasPendingYtmSyncPreview = false;
    auto ytmSyncPreviewBusy = std::make_shared<std::atomic<bool>>(false);
    auto lyricsTranslateBusy = std::make_shared<std::atomic<bool>>(false);
    auto songFactsBusy = std::make_shared<std::atomic<bool>>(false);
    auto recognizeBusy = std::make_shared<std::atomic<bool>>(false);
    auto listenBrainzVerifyBusy = std::make_shared<std::atomic<bool>>(false);
    auto discordRpc = std::make_shared<ot::core::DiscordRpcClient>();
    ot::core::CustomThemeStore customThemeStore;
    auto saveScrobbleSecrets = [&] {
        if (!ot::app::qa::fixtureRoot().empty()) return;
        nlohmann::json sec = nlohmann::json::object();
        const std::string apiKey = ot::core::toUtf8(state.lastfmApiKeyInput);
        const std::string lbTok = ot::core::toUtf8(state.listenBrainzTokenInput);
        if (!apiKey.empty()) sec["lastfmApiKey"] = apiKey;
        if (!lbTok.empty()) sec["listenBrainzToken"] = lbTok;
        if (sec.empty()) ot::core::Secret::remove(ot::core::AppPaths::get().scrobbleSecrets);
        else ot::core::Secret::write(ot::core::AppPaths::get().scrobbleSecrets, sec.dump());
    };
    auto applyDiscordFromSettings = [&] {
        state.discordEnabled = settings.flag("discordEnabled");
        state.discordAppIdInput = ot::core::toWide(settings.text("discordAppId"));
        const std::string appId = ot::core::toUtf8(state.discordAppIdInput);
        if (!appId.empty() && ot::core::isValidDiscordAppId(appId)) discordRpc->setAppId(appId);
        discordRpc->setEnabled(state.discordEnabled);
    };
    auto loadScrobbleSecrets = [&] {
        if (!ot::app::qa::fixtureRoot().empty()) return;
        if (const auto raw = ot::core::Secret::read(ot::core::AppPaths::get().scrobbleSecrets); raw && !raw->empty()) {
            const auto doc = nlohmann::json::parse(*raw, nullptr, false);
            if (doc.is_object()) {
                if (doc.contains("lastfmApiKey") && doc["lastfmApiKey"].is_string())
                    state.lastfmApiKeyInput = ot::core::toWide(doc["lastfmApiKey"].get<std::string>());
                if (doc.contains("listenBrainzToken") && doc["listenBrainzToken"].is_string())
                    state.listenBrainzTokenInput = ot::core::toWide(doc["listenBrainzToken"].get<std::string>());
            }
        }
    };
    bool wave2dStoresLoaded = false;
    const auto ensureWave2dStoresLoaded = [&]() {
        if (wave2dStoresLoaded) return;
        wave2dStoresLoaded = true;
        const auto& paths = ot::core::AppPaths::get();
        scrobbler->setQueuePath(paths.base / L"scrobble-queue.json");
        ytmSyncLedger.setPath(paths.base / L"ytm-sync-ledger.json");
        customThemeStore.setPath(paths.base / L"custom-themes.json");
        state.lastfmEnabled = settings.flag("lastfmEnabled");
        state.lastfmUser = ot::core::toWide(settings.text("lastfmUser"));
        state.listenBrainzEnabled = settings.flag("listenBrainzEnabled");
        loadScrobbleSecrets();
        {
            ot::core::ScrobbleConfig cfg = scrobbler->config();
            cfg.lastfmEnabled = state.lastfmEnabled;
            cfg.lastfmApiKey = ot::core::toUtf8(state.lastfmApiKeyInput);
            cfg.listenBrainzEnabled = state.listenBrainzEnabled;
            cfg.listenBrainzToken = ot::core::toUtf8(state.listenBrainzTokenInput);
            scrobbler->setConfig(cfg);
        }
        applyDiscordFromSettings();
        state.ytmHistoryEnabled = settings.flag("ytmHistoryEnabled");
        state.ytmSyncEnabled = settings.flag("ytmSyncEnabled");
        state.youtubeMaxCookieEnabled = settings.flag("youtubeMaxCookieEnabled");
        if (ot::app::qa::fixtureRoot().empty()) {
            if (const auto savedCookie = ot::core::Secret::read(paths.ytmSecrets);
                savedCookie && !savedCookie->empty()) {
                state.ytmCookieInput = ot::core::toWide(*savedCookie);
            }
        }
        state.customThemeActive = settings.flag("customThemeActive");
        state.remoteWebPlayerEnabled = settings.flag("remoteWebPlayerEnabled");
        state.languageCode = settings.text("language");
        state.scrobbleQueuedCount = static_cast<int>(scrobbler->queuedCount());
        const auto savedThemes = customThemeStore.themes();
        if (!savedThemes.empty()) {
            const auto& th = savedThemes.front();
            state.customThemeName = ot::core::toWide(th.name);
            state.customThemeBg = ot::core::toWide(ot::core::formatHexRgb(th.bgBase));
            state.customThemeSurface = ot::core::toWide(ot::core::formatHexRgb(th.bgRaised));
            state.customThemeText = ot::core::toWide(ot::core::formatHexRgb(th.fgPrimary));
            state.customThemeMuted = ot::core::toWide(ot::core::formatHexRgb(th.fgSecondary));
            state.customThemeAccent = ot::core::toWide(ot::core::formatHexRgb(th.accent));
            const auto cr = ot::core::evaluateThemeContrast(th);
            state.customThemeContrastRatio = cr.primaryOnBase;
            state.customThemeContrastPasses = cr.passesAaPrimary;
        }
    };
    sponsorBlock.setEnabled(state.sponsorBlockEnabled);
    sponsorBlock.setCategoriesCsv(state.sponsorBlockCategories);
    uint64_t lastTransitionGen = 0;
    {
        const std::string kn = settings.text("keyNotation");
        state.keyNotation = (kn == "musical" || kn == "openkey" || kn == "both") ? kn : "camelot";
    }
    const std::string savedProxyMode = settings.proxyMode();
    state.proxyMode = (savedProxyMode == "off" || savedProxyMode == "http" || savedProxyMode == "socks5")
                          ? savedProxyMode : "system";
    state.proxyHost = ot::core::toWide(settings.text("proxyHost"));
    const int savedProxyPort = settings.integer("proxyPort");
    state.proxyPort = savedProxyPort > 0 && savedProxyPort <= 65535
                          ? std::to_wstring(savedProxyPort) : std::wstring{};
    state.proxyUser = ot::core::toWide(settings.text("proxyUser"));
    state.proxyBypassLocal = settings.flag("proxyBypassLocal");
    if (const auto savedProxyPass = ot::app::qa::fixtureRoot().empty() ? ot::core::Secret::read(ot::core::AppPaths::get().proxySecrets) : std::nullopt)
        state.proxyPasswordSaved = !savedProxyPass->empty();
    state.miniPlayerMode = settings.text("miniMode");
    if (state.miniPlayerMode != "strip" && state.miniPlayerMode != "square" && state.miniPlayerMode != "wide")
        state.miniPlayerMode = "wide";
    const std::string downloadsDirectory = settings.text("downloadsDir");
    state.downloadsDirectory = downloadsDirectory.empty()
                                   ? ot::core::AppPaths::defaultDownloadsDir().wstring()
                                   : ot::core::toWide(downloadsDirectory);
    const std::string savedActiveSpotifyAccountId = settings.text("activeSpotifyAccountId");
    const auto savedSpotifyAccounts = ot::app::qa::fixtureRoot().empty()
        ? ot::spotify::SpotifyAuth::loadAccounts()
        : decltype(ot::spotify::SpotifyAuth::loadAccounts()){};
    for (const auto& account : savedSpotifyAccounts)
        state.spotifyAccounts.push_back({account.accountId, ot::core::toWide(account.displayName)});
    auto activeSpotifyAccount = std::find_if(savedSpotifyAccounts.begin(), savedSpotifyAccounts.end(),
                                             [&](const auto& account) {
                                                 return account.accountId == savedActiveSpotifyAccountId;
                                             });
    if (activeSpotifyAccount == savedSpotifyAccounts.end() && !savedSpotifyAccounts.empty())
        activeSpotifyAccount = savedSpotifyAccounts.begin();
    auto spotifySessionPtr = std::make_shared<ot::spotify::SpotifySession>();
    ot::spotify::SpotifySession& spotifySession = *spotifySessionPtr;
    if (activeSpotifyAccount != savedSpotifyAccounts.end()) {
        spotifySession.applyValidatedAccount(*activeSpotifyAccount, {}, 0);
        state.activeSpotifyAccountId = activeSpotifyAccount->accountId;
        state.spotifyAccountName = ot::core::toWide(activeSpotifyAccount->displayName);
        if (savedActiveSpotifyAccountId != activeSpotifyAccount->accountId)
            settings.set("activeSpotifyAccountId", activeSpotifyAccount->accountId);
    }
    state.eqEnabled = settings.flag("eqEnabled");
    state.eqPreampDb = std::clamp(settings.real("eqPreampDb"), -12.0f, 12.0f);
    state.eqPreset = settings.text("eqPreset");
    if (const auto gains = settings.raw().find("eqGains"); gains != settings.raw().end() && gains->is_array()) {
        for (std::size_t i = 0; i < state.eqGainsDb.size() && i < gains->size(); ++i) {
            if ((*gains)[i].is_number()) state.eqGainsDb[i] = std::clamp((*gains)[i].get<float>(), -12.0f, 12.0f);
        }
    }
    const auto makeEqSettings = [&state] {
        ot::audio::EqSettings eq;
        eq.enabled = state.eqEnabled;
        eq.preampDb = state.eqPreampDb;
        eq.gainsDb = state.eqGainsDb;
        return eq;
    };
    const auto makeSpeechSettings = [&state] {
        return ot::audio::SpeechDsp{state.podcastTrimSilence, state.podcastVoiceBoost};
    };
    const auto refreshEqCurveState = [&state] {
        state.eqAutoHeadroomDb = static_cast<float>(ot::audio::eqHeadroomDb(state.eqGainsDb, 48'000.0));
        state.eqResponseDb.clear();
        state.eqResponseDb.reserve(24);
        constexpr double kMinHz = 20.0;
        constexpr double kMaxHz = 20'000.0;
        for (int i = 0; i < 24; ++i) {
            const double t = static_cast<double>(i) / 23.0;
            const double freq = kMinHz * std::pow(kMaxHz / kMinHz, t);
            state.eqResponseDb.push_back(static_cast<float>(ot::audio::eqResponseDb(state.eqGainsDb, freq, 48'000.0)));
        }
    };
    refreshEqCurveState();

    const auto refreshOutputFormatText = [&state] {
        if (!state.outputDeviceId.empty()) {
            const auto found = std::find_if(state.audioOutputDevices.begin(), state.audioOutputDevices.end(),
                                            [&](const auto& d) { return d.id == state.outputDeviceId; });
            if (found == state.audioOutputDevices.end()) {
                state.outputDeviceFormatText = L"Device offline \u2014 playback uses Windows Default until reconnected";
                return;
            }
        }
        if (const auto fmt = ot::audio::mixFormatFor(state.outputDeviceId); fmt && fmt->sampleRate > 0) {
            std::wstring khz;
            if (fmt->sampleRate % 1000 == 0) khz = std::to_wstring(fmt->sampleRate / 1000) + L" kHz";
            else {
                wchar_t buf[32]{};
                std::swprintf(buf, 32, L"%.1f kHz", static_cast<double>(fmt->sampleRate) / 1000.0);
                khz = buf;
            }
            state.outputDeviceFormatText = khz + L" \u2022 " + std::to_wstring(fmt->bitsPerSample) + L"-bit \u2022 " +
                                           (state.exclusiveAudio ? std::wstring(L"Exclusive")
                                                                 : std::wstring(L"Shared"));
            return;
        }
        state.outputDeviceFormatText = L"Used the next time playback starts";
    };

    const ot::core::AppPaths& appPaths = ot::core::AppPaths::get();
    const auto stationMixStorePath = [&state, &appPaths] {
        return state.activeSpotifyAccountId.empty()
            ? appPaths.stations
            : appPaths.accountFile(ot::core::toWide(state.activeSpotifyAccountId), L"stations.json");
    };
    const fs::path localFilesCachePath = appPaths.cache / L"local-files-native.json";
    state.localFileTracks = loadLocalFileCache(localFilesCachePath);
    loadRadioState(appPaths.radio, state);
    loadRecentSearches(appPaths.recentSearches, state);
    loadStationMixes(stationMixStorePath(), state);
    ot::core::ContentFilterStore* contentFilter = nullptr;
    const auto refreshAiBlocklistStatus = [&state, &contentFilter] {
        if (state.aiBlocklistBusy) {
            state.aiBlocklistStatus = L"Updating community AI artist blocklist...";
            return;
        }
        if (!contentFilter) return;
        const ot::core::AiListMeta meta = contentFilter->meta();
        const size_t count = contentFilter->listEntryCount();
        if (count == 0) {
            state.aiBlocklistStatus = meta.error.empty()
                                          ? std::wstring(L"No blocklist cached yet (CennoxX / loved.music)")
                                          : (L"Last update failed: " + ot::core::toWide(meta.error));
            return;
        }
        std::wstring status = std::to_wstring(count) + L" artists cached";
        if (!meta.source.empty()) status += L" \u2022 " + ot::core::toWide(meta.source);
        if (!meta.error.empty()) status += L" \u2022 last check failed";
        state.aiBlocklistStatus = std::move(status);
    };

    if (!options.perf) {
        for (const auto& device : ot::audio::listOutputDevices())
            state.audioOutputDevices.push_back({device.id, device.name});
        if (!state.outputDeviceId.empty()) {
            const auto selected = std::find_if(state.audioOutputDevices.begin(), state.audioOutputDevices.end(),
                                               [&](const auto& device) { return device.id == state.outputDeviceId; });
            if (selected != state.audioOutputDevices.end()) state.outputDeviceName = selected->name;
        }
        refreshOutputFormatText();
        if (ot::app::qa::fixtureRoot().empty()) {
            for (const auto& adapter : ot::core::listLanAdapters())
                state.lanAdapters.push_back({adapter.ip, adapter.displayLabel()});
        }

        ot::core::PodcastStore podcasts;
        podcasts.load(appPaths.podcastsState);
        state.podcastSavedTimeMs = podcasts.totalSavedTimeMs();

        contentFilter = &ot::core::ContentFilterStore::current();
        contentFilter->load();
        contentFilter->setPolicy({ot::core::aiModeFrom(state.aiFilter), settings.flag("skipExplicit")});
        refreshAiBlocklistStatus();
    }
    ot::core::LikedTracksStore likedTracks;
    likedTracks.load(appPaths.likedTracks);
    refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
    ot::core::SnoozeStore snoozeStore;
    snoozeStore.loadForAccount(state.activeSpotifyAccountId);
    syncSnoozeUi(state, snoozeStore);
    ot::core::QueueStore queueStore;
    if (!queueStore.load(appPaths.queues)) {
        ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                          ot::core::trW(L"Saved queue file was damaged — backed it up and started a fresh queue."),
                          ot::core::nowUnixMs());
    }
    syncQueueUi(state, queueStore);
    ot::core::LocalPlaylistStore localPlaylists;
    state.playlistStoreReady = localPlaylists.load(appPaths.playlists / L"local_playlists.json");
    if (!state.playlistStoreReady) {
        state.playlistStoreReady = localPlaylists.ready();
        ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                          ot::core::trW(L"Local playlists file was damaged — backed it up and recovered an empty list."),
                          ot::core::nowUnixMs());
    }
    ot::core::audiobook::AudiobookStore audiobookStore;
    bool audiobookStoreLoaded = false;
    std::optional<ot::core::audiobook::Book> currentAudiobookDetail;
    const auto ensureAudiobookStore = [&] {
        if (!audiobookStoreLoaded) {
            audiobookStoreLoaded = true;
            audiobookStore.load(appPaths.base / L"audiobooks.json");
            refreshAudiobookSavedUi(state, audiobookStore);
        }
    };
    refreshLocalPlaylistRows(state, localPlaylists);
    std::string removedPlaylistId;
    std::vector<ot::core::RemovedPlaylistTrack> removedPlaylistTracks;
    std::string playlistOrderUndoId;
    std::vector<std::size_t> playlistOrderUndo;
    std::size_t playlistOrderUndoSelection = 0;
    const auto rememberPlaylistOrderUndo = [&](std::string_view id, std::vector<std::size_t> inverseOrder,
                                               std::size_t selectedTrack) {
        removedPlaylistId.clear();
        removedPlaylistTracks.clear();
        playlistOrderUndoId = id;
        playlistOrderUndo = std::move(inverseOrder);
        playlistOrderUndoSelection = selectedTrack;
        state.playlistUndoAvailable = true;
    };
    if (!state.playlistStoreReady)
        state.playlistStatus = L"The playlist file could not be read. It is open in read-only mode.";
    ot::core::HistoryStore history;
    history.load(appPaths.history);
    const auto refreshListeningStats = [&] {
        std::array<ot::ui::ListeningStatsRangeState, 4> ranges{};
        struct Aggregate {
            std::wstring title;
            std::wstring detail;
            int streams = 0;
            int64_t listenedMs = 0;
            std::string id;
            std::wstring artist;
            std::wstring album;
            std::wstring coverSource;
        };
        const int64_t nowSeconds = static_cast<int64_t>(std::time(nullptr));
        std::time_t nowStamp = static_cast<std::time_t>(nowSeconds);
        std::tm yearStart{};
        int64_t yearStartUnix = 0;
        if (::localtime_s(&yearStart, &nowStamp) == 0) {
            yearStart.tm_mon = 0;
            yearStart.tm_mday = 1;
            yearStart.tm_hour = 0;
            yearStart.tm_min = 0;
            yearStart.tm_sec = 0;
            const std::time_t localYearStart = std::mktime(&yearStart);
            if (localYearStart != static_cast<std::time_t>(-1))
                yearStartUnix = static_cast<int64_t>(localYearStart);
        }
        const auto normalizedKey = [](std::string_view value) {
            const std::string key = ot::core::foldForSearch(value);
            return key.empty() ? std::string("unknown") : key;
        };
        const auto sortRows = [](std::vector<ot::ui::ListeningStatsRowState>& rows) {
            std::stable_sort(rows.begin(), rows.end(), [](const auto& left, const auto& right) {
                if (left.streams != right.streams) return left.streams > right.streams;
                if (left.listenedMs != right.listenedMs) return left.listenedMs > right.listenedMs;
                return std::lexicographical_compare(left.title.begin(), left.title.end(),
                                                    right.title.begin(), right.title.end(),
                    [](wchar_t a, wchar_t b) { return std::towlower(a) < std::towlower(b); });
            });
            if (rows.size() > 10) rows.resize(10);
        };
        for (std::size_t period = 0; period < ranges.size(); ++period) {
            auto& output = ranges[period];
            const int64_t cutoff = period == 0 ? nowSeconds - 7 * 86'400
                                : period == 1 ? nowSeconds - 30 * 86'400
                                : period == 3 ? nowSeconds - 183 * 86'400 : 0;
            std::unordered_set<std::string> distinctTracks;
            std::unordered_set<std::string> distinctArtists;
            std::unordered_map<std::string, Aggregate> tracks;
            std::unordered_map<std::string, Aggregate> artists;
            std::unordered_map<std::string, Aggregate> albums;
            for (const auto& entry : history.entries()) {
                if (period != 2 && (entry.startedAtUnix <= 0 || entry.startedAtUnix < cutoff)) continue;
                const std::string trackTitle = entry.trackName.empty() ? "Unknown track" : entry.trackName;
                const std::string artistName = entry.artistName.empty() ? "Unknown artist" : entry.artistName;
                const std::string trackKey = !entry.trackId.empty()
                    ? entry.trackId : normalizedKey(artistName + " " + trackTitle);
                const std::string artistKey = normalizedKey(artistName);
                distinctTracks.insert(trackKey);
                distinctArtists.insert(artistKey);
                ++output.streams;
                const int64_t listenedMs = (std::max<int64_t>)(0, entry.playedMs > 0 ? entry.playedMs : entry.durationMs);
                output.totalPlayedMs += listenedMs;

                auto& track = tracks[trackKey];
                if (track.title.empty()) {
                    track.title = ot::core::toWide(trackTitle);
                    track.detail = ot::core::toWide(artistName);
                }
                if (track.id.empty()) track.id = entry.trackId;
                if (track.artist.empty()) track.artist = ot::core::toWide(artistName);
                if (track.album.empty()) track.album = ot::core::toWide(entry.albumName);
                if (track.coverSource.empty()) track.coverSource = ot::core::toWide(entry.coverUrl);
                ++track.streams;
                track.listenedMs += listenedMs;

                auto& artist = artists[artistKey];
                if (artist.title.empty()) {
                    artist.title = ot::core::toWide(artistName);
                }
                if (artist.id.empty()) artist.id = entry.artistId;
                if (artist.artist.empty()) artist.artist = ot::core::toWide(artistName);
                ++artist.streams;
                artist.listenedMs += listenedMs;

                if (!entry.albumName.empty()) {
                    const std::string albumKey = normalizedKey(entry.albumName + " " + artistName);
                    auto& album = albums[albumKey];
                    if (album.title.empty()) {
                        album.title = ot::core::toWide(entry.albumName);
                        album.detail = ot::core::toWide(artistName);
                    }
                    if (album.id.empty()) album.id = entry.albumId;
                    if (album.artist.empty()) album.artist = ot::core::toWide(artistName);
                    if (album.album.empty()) album.album = ot::core::toWide(entry.albumName);
                    if (album.coverSource.empty()) album.coverSource = ot::core::toWide(entry.coverUrl);
                    ++album.streams;
                    album.listenedMs += listenedMs;
                }

                if (entry.startedAtUnix > 0) {
                    const std::time_t stamp = static_cast<std::time_t>(entry.startedAtUnix);
                    std::tm local{};
                    if (::localtime_s(&local, &stamp) == 0) {
                        const std::size_t day = static_cast<std::size_t>((local.tm_wday + 6) % 7);
                        const std::size_t hour = static_cast<std::size_t>(std::clamp(local.tm_hour, 0, 23));
                        output.heatmapMs[day * 24 + hour] += listenedMs;
                    }
                }
            }
            output.distinctTracks = static_cast<int>(distinctTracks.size());
            output.distinctArtists = static_cast<int>(distinctArtists.size());
            const auto collectRows = [](const auto& aggregates, auto& rows) {
                rows.reserve(aggregates.size());
                for (const auto& [_, aggregate] : aggregates) {
                    std::wstring detail = aggregate.detail;
                    if (!detail.empty()) detail += L" · ";
                    detail += std::to_wstring(aggregate.streams) + L" plays";
                    rows.push_back({aggregate.title, std::move(detail), aggregate.streams, aggregate.listenedMs,
                                    aggregate.id, aggregate.artist, aggregate.album, aggregate.coverSource});
                }
            };
            collectRows(tracks, output.topTracks);
            collectRows(artists, output.topArtists);
            collectRows(albums, output.topAlbums);
            sortRows(output.topTracks);
            sortRows(output.topArtists);
            sortRows(output.topAlbums);
        }
        state.listeningStats = std::move(ranges);
    };
    const auto refreshStatsGenres = [&] {
        // Read the existing genre cache only when Insights is opened.
        std::unordered_map<std::string, std::vector<std::string>> cached;
        std::array<std::unordered_map<std::string, int>, 4> counts;
        const int64_t now = static_cast<int64_t>(std::time(nullptr));
        const int64_t cutoffs[] = {now - 7 * 86400, now - 30 * 86400, 0, now - 183 * 86400};
        for (const auto& entry : history.entries()) {
            if (entry.artistName.empty()) continue;
            auto [it, inserted] = cached.try_emplace(entry.artistName);
            if (inserted) it->second = ot::mb::ArtistGenresStore::instance().getCached(entry.artistName);
            for (int p = 0; p < 4; ++p) {
                if (p != 2 && entry.startedAtUnix < cutoffs[p]) continue;
                for (const auto& genre : it->second) ++counts[p][genre];
            }
        }
        for (int p = 0; p < 4; ++p) {
            auto& rows = state.listeningStats[p].topGenres;
            rows.clear();
            for (const auto& [genre, count] : counts[p]) {
                ot::ui::ListeningStatsRowState row;
                row.title = ot::core::toWide(genre); row.streams = count; rows.push_back(std::move(row));
            }
            std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
                return a.streams != b.streams ? a.streams > b.streams : a.title < b.title;
            });
            if (rows.size() > 5) rows.resize(5);
        }
    };
    const auto refreshHistoryView = [&] {
        std::vector<ot::core::HistoryEntry> recentHistory = history.entries();
        std::stable_sort(recentHistory.begin(), recentHistory.end(), [](const auto& a, const auto& b) {
            return a.startedAtUnix < b.startedAtUnix;
        });
        if (recentHistory.size() > 50)
            recentHistory.erase(recentHistory.begin(), recentHistory.end() - 50);
        std::vector<ot::ui::LibraryHistoryRowState> rows;
        rows.reserve(recentHistory.size());
        for (const auto& item : recentHistory) {
            const std::string title = !item.trackName.empty() ? item.trackName
                                      : (!item.trackId.empty() ? item.trackId : "Unknown track");
            ot::ui::LibraryHistoryRowState row;
            row.track = ot::core::toWide(title);
            row.artist = ot::core::toWide(item.artistName);
            row.album = ot::core::toWide(item.albumName);
            row.id = item.trackId;
            row.coverSource = ot::core::toWide(item.coverUrl);
            row.durationMs = item.durationMs;
            row.addedAtUnix = item.startedAtUnix;
            rows.push_back(std::move(row));
        }
        if (rows != state.libraryHistory) {
            state.libraryHistory = std::move(rows);
            ++state.collectionDataRevision;
        }
        state.lastfmImportedCount = static_cast<int>(history.importedCount("lastfm-import"));
        state.listenBrainzImportedCount = static_cast<int>(history.importedCount("listenbrainz-import"));
        refreshListeningStats();
    };
    refreshHistoryView();
    std::string ruleListLoadError;
    if (!ot::core::load(appPaths.ruleLists, state.smartRuleLists, &ruleListLoadError)) {
        state.smartListStatus = L"Could not load rule lists: " + ot::core::toWide(ruleListLoadError);
        state.smartRuleLists.clear();
    }
    if (state.smartRuleLists.empty()) {
        auto starter = ot::core::makeDefault("recently-replayed", "Recently replayed");
        starter.groups = {{false, {{"plays", "gt", "1", ""}}}};
        state.smartRuleLists.push_back(std::move(starter));
        std::string saveError;
        if (!ot::core::save(appPaths.ruleLists, state.smartRuleLists, &saveError))
            state.smartListStatus = L"Could not save the starter rule list: " + ot::core::toWide(saveError);
    }
    state.smartListSelectedIndex = 0;
    const auto refreshSmartListResults = [&] {
        std::unordered_map<std::string, ot::core::RuleTrack> pool;
        for (const auto& entry : history.entries()) {
            std::string key = !entry.trackId.empty() ? entry.trackId
                : ot::core::foldForSearch(entry.artistName + " " + entry.trackName);
            auto& track = pool[key];
            track.id = key;
            track.title = entry.trackName;
            track.artist = entry.artistName;
            track.album = entry.albumName;
            track.durationMs = (std::max)(track.durationMs, entry.durationMs);
            ++track.plays;
            if (track.firstPlayedUnix == 0 || entry.startedAtUnix < track.firstPlayedUnix)
                track.firstPlayedUnix = entry.startedAtUnix;
            track.lastPlayedUnix = (std::max)(track.lastPlayedUnix, entry.startedAtUnix);
            track.sources.push_back("history");
            if (entry.trackId.rfind("local:", 0) == 0) {
                track.localFile = true;
                track.sources.push_back("local");
            }
        }
        for (const auto& liked : state.likedTracks) {
            std::string key = !liked.id.empty() ? liked.id : ot::core::toUtf8(liked.title + L" " + liked.artist);
            auto& track = pool[key];
            track.id = key;
            if (track.title.empty()) track.title = ot::core::toUtf8(liked.title);
            if (track.artist.empty()) track.artist = ot::core::toUtf8(liked.artist);
            if (track.album.empty()) track.album = ot::core::toUtf8(liked.album);
            track.durationMs = (std::max)(track.durationMs, liked.durationMs);
            track.year = liked.releaseYear;
            track.plays = (std::max)(track.plays, liked.playCount);
            track.bpm = liked.bpm;
            track.key = ot::core::toUtf8(liked.camelotKey);
            track.liked = true;
            track.likedAtUnix = liked.addedAtUnix;
            track.addedAtUnix = liked.addedAtUnix;
            track.sources.push_back("liked");
            if (liked.isLocal()) {
                track.localFile = true;
                track.sources.push_back("local");
            }
        }
        for (const auto& playlist : state.localPlaylists) {
            for (const auto& item : playlist.tracks) {
                const std::string key = !item.id.empty() ? item.id :
                    ot::core::foldForSearch(ot::core::toUtf8(item.artist + L" " + item.title));
                auto& track = pool[key];
                track.id = key;
                if (track.title.empty()) track.title = ot::core::toUtf8(item.title);
                if (track.artist.empty()) track.artist = ot::core::toUtf8(item.artist);
                if (track.album.empty()) track.album = ot::core::toUtf8(item.album);
                track.durationMs = (std::max)(track.durationMs, item.durationMs);
                track.playlists.push_back(ot::core::toUtf8(playlist.name));
                track.sources.push_back("playlists");
                if (!item.localPath.empty()) {
                    track.localFile = true;
                    track.sources.push_back("local");
                }
            }
        }
        for (const auto& item : state.downloads) {
            if (!item.canPlay || item.filePath.empty()) continue;
            const std::string key = "download:" + std::to_string(item.id);
            auto& track = pool[key];
            track.id = key;
            track.title = ot::core::toUtf8(item.title);
            track.artist = ot::core::toUtf8(item.artist);
            track.durationMs = item.durationMs;
            track.downloaded = true;
            track.localFile = true;
            track.sources = {"downloads", "local"};
        }
        std::vector<ot::core::RuleTrack> rows;
        rows.reserve(pool.size());
        for (auto& [id, track] : pool) rows.push_back(std::move(track));
        if (state.smartListSelectedIndex < 0 || state.smartListSelectedIndex >= static_cast<int>(state.smartRuleLists.size())) {
            state.smartListResults.clear();
            return;
        }
        auto& list = state.smartRuleLists[static_cast<std::size_t>(state.smartListSelectedIndex)];
        state.smartListResults = ot::core::evaluate(list, std::move(rows));
        list.lastCount = static_cast<int>(state.smartListResults.size());
        list.lastMs = 0;
        for (const auto& track : state.smartListResults)
            list.lastMs += track.durationMs > 0 ? track.durationMs : 210'000;
    };
    refreshSmartListResults();
    const auto persistSmartLists = [&] {
        refreshSmartListResults();
        std::string error;
        if (!ot::core::save(appPaths.ruleLists, state.smartRuleLists, &error)) {
            state.smartListStatus = L"Could not save rule lists: " + ot::core::toWide(error);
            return false;
        }
        return true;
    };
    const auto buildYearReview = [&] {
        state.yearReviewSlides.clear();
        state.yearReviewTracks.clear();
        state.yearReviewSlide = 0;
        state.yearReviewSlideStartedAtMs = state.animationTimeMs;
        state.yearReviewStatus.clear();
        int latestYear = 0;
        for (const auto& entry : history.entries()) {
            if (entry.startedAtUnix <= 0) continue;
            const std::time_t stamp = static_cast<std::time_t>(entry.startedAtUnix);
            std::tm local{};
            if (::localtime_s(&local, &stamp) == 0) latestYear = (std::max)(latestYear, local.tm_year + 1900);
        }
        if (latestYear == 0) {
            state.yearReviewYear = 0;
            return;
        }

        std::unordered_map<std::string, int> trackCounts;
        std::unordered_map<std::string, int> artistCounts;
        std::unordered_map<std::string, int> albumCounts;
        std::unordered_map<std::string, int> dayCounts;
        std::unordered_map<std::string, bool> seenTracks;
        int64_t playedMs = 0;
        int plays = 0;
        for (const auto& entry : history.entries()) {
            if (entry.startedAtUnix <= 0) continue;
            const std::time_t stamp = static_cast<std::time_t>(entry.startedAtUnix);
            std::tm local{};
            if (::localtime_s(&local, &stamp) != 0 || local.tm_year + 1900 != latestYear) continue;
            const std::string title = entry.trackName.empty() ? "Unknown track" : entry.trackName;
            const std::string artist = entry.artistName.empty() ? "Unknown artist" : entry.artistName;
            const std::string trackKey = !entry.trackId.empty() ? entry.trackId : artist + "\n" + title;
            ++trackCounts[trackKey];
            ++artistCounts[artist];
            if (!entry.albumName.empty()) ++albumCounts[entry.albumName];
            wchar_t date[16]{};
            std::swprintf(date, 16, L"%04d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
            ++dayCounts[ot::core::toUtf8(date)];
            ++plays;
            playedMs += entry.playedMs > 0 ? entry.playedMs : entry.durationMs;
            if (!seenTracks.contains(trackKey) && state.yearReviewTracks.size() < 1000) {
                seenTracks.emplace(trackKey, true);
                ot::ui::PlaylistTrackRowState track;
                track.id = entry.trackId.empty() ? "history:" + trackKey : entry.trackId;
                track.title = ot::core::toWide(title);
                track.artist = ot::core::toWide(artist);
                track.album = ot::core::toWide(entry.albumName);
                track.durationMs = entry.durationMs;
                state.yearReviewTracks.push_back(std::move(track));
            }
        }
        const auto topEntry = [](const auto& counts) {
            using Value = std::pair<std::string, int>;
            Value top{"No data", 0};
            for (const auto& item : counts) {
                if (item.second > top.second || (item.second == top.second && item.first < top.first)) top = item;
            }
            return top;
        };
        std::size_t discoveries = 0;
        for (const auto& [_, count] : trackCounts) if (count == 1) ++discoveries;
        const auto topTrack = topEntry(trackCounts);
        const auto topArtist = topEntry(artistCounts);
        const auto topAlbum = topEntry(albumCounts);
        const auto topDay = topEntry(dayCounts);
        state.yearReviewYear = latestYear;
        const std::wstring year = std::to_wstring(latestYear);
        state.yearReviewSlides = {
            {L"YOUR YEAR", year + L" in music", L"A personal snapshot built from your listening history."},
            {L"EVERY LISTEN COUNTS", std::to_wstring(plays) + L" plays", L"Tracks recorded in your history for " + year + L"."},
            {L"TIME WELL SPENT", std::to_wstring(playedMs / 3'600'000) + L" hours",
             L"Estimated listening time from the play durations in your history."},
            {L"MOST PLAYED TRACK", ot::core::toWide(topTrack.first), std::to_wstring(topTrack.second) + L" plays this year."},
            {L"TOP ARTIST", ot::core::toWide(topArtist.first), std::to_wstring(topArtist.second) + L" plays in your history."},
            {L"ALBUM ON REPEAT", ot::core::toWide(topAlbum.first), std::to_wstring(topAlbum.second) + L" plays across this album."},
            {L"MUSIC MAP", std::to_wstring(artistCounts.size()) + L" artists", L"Different artist names appeared in your year."},
            {L"YOUR BIG DAY", ot::core::toWide(topDay.first), std::to_wstring(topDay.second) + L" plays on this day."},
            {L"NEW FINDS", std::to_wstring(discoveries) + L" one-time tracks", L"Tracks that appeared once in this year's history."},
            {L"KEEP THE YEAR", std::to_wstring(state.yearReviewTracks.size()) + L" tracks ready",
             L"Save this year as a playlist in OmniTune or your Spotify account."}
        };
    };
    const fs::path assetsOverride = assetsOverrideDir();

    ot::gfx::Window window;
    const auto applyTheme = [&] {
        const bool light = state.themeMode == 1 || (state.themeMode == 2 && systemUsesLightTheme());
        const std::string_view preset = light ? std::string_view(state.themeLight) : std::string_view(state.themeDark);
        const std::string_view fixedAccent = state.accentMode == 1 ? std::string_view(state.fixedAccent) : std::string_view();
        bool appliedCustom = false;
        if (state.customThemeActive) {
            customThemeStore.setPath(ot::core::AppPaths::get().base / L"custom-themes.json");
            const auto saved = customThemeStore.themes();
            if (!saved.empty()) {
                const auto& ct = saved.front();
                const bool ctLight = ot::core::wcagRelativeLuminance(ct.bgBase) > 0.4;
                nlohmann::json doc = {
                    {"name", ct.name},
                    {"color", {
                        {"bg", {
                            {"base", ot::core::formatHexRgb(ct.bgBase)},
                            {"raised", ot::core::formatHexRgb(ct.bgRaised)},
                            {"overlay", ot::core::formatHexRgb(ct.bgRaised)},
                            {"elevated", ot::core::formatHexRgb(ct.bgRaised)},
                            {"sunken", ot::core::formatHexRgb(ct.bgBase)},
                        }},
                        {"fg", {
                            {"primary", ot::core::formatHexRgb(ct.fgPrimary)},
                            {"secondary", ot::core::formatHexRgb(ct.fgSecondary)},
                        }},
                        {"accent", {
                            {"base", ot::core::formatHexRgb(ct.accent)},
                        }},
                    }},
                };
                state.theme = ot::gfx::Theme::loadDocument(doc.dump(), ctLight, fixedAccent, ct.name);
                appliedCustom = true;
            }
        }
        if (!appliedCustom) {
            state.theme = assetsOverride.empty() ? ot::gfx::Theme::loadEmbeddedPreset(preset, light, fixedAccent)
                                                 : ot::gfx::Theme::loadPreset(assetsOverride, preset, light, fixedAccent);
        }
        if (window.hwnd()) window.setDarkFrame(!state.theme.light);
    };
    applyTheme();
    state.route = options.route;
    if (state.route == ot::ui::Route::Search && !options.routeId.empty())
        state.query = ot::core::toWide(options.routeId);
    if (state.route == ot::ui::Route::Artist && !options.routeId.empty()) {
        state.requestOpenArtistId = options.routeId;
        state.artistName = options.routeTitle;
    }
    if (state.route == ot::ui::Route::Album && !options.routeId.empty()) {
        state.requestOpenAlbumId = options.routeId;
        state.albumId = options.routeId;
        state.albumIsPlaylist = options.routeId.rfind("spotify:playlist:", 0) == 0;
        state.albumLoading = true;
        state.albumStatus = state.albumIsPlaylist ? L"Loading playlist tracks…" : L"Loading album details…";
    }
    if (state.route == ot::ui::Route::Profile && !options.routeId.empty()) {
        state.profileId = options.routeId;
        state.profileUsername = options.routeTitle.empty() ? ot::core::toWide(options.routeId) : options.routeTitle;
        state.requestLoadProfile = true;
    }
    if (options.connect) state.requestSpotifyLogin = true;
    if (state.route == ot::ui::Route::YearReview) buildYearReview();
    if (!options.openCard.empty()) ot::ui::scrollSettingsToCard(state, options.openCard);

    loadI18n(ot::core::I18n::get(), assetsOverride, options.languageCode.empty() ? state.languageCode : options.languageCode);

    if (options.screenshot.empty() && !options.perf) {
        ot::winshell::setProcessAppId();
    }

    ot::gfx::WindowOptions windowOptions;
    windowOptions.closeOnEscape = false;
    windowOptions.dragRegionHeight = 40;
    windowOptions.dragRegionWidth = 0;
    // The title bar owns its caption buttons in client DIPs, including at non-default UI zoom.
    windowOptions.captionControlsWidth = 0;
    windowOptions.centerAndFitToWorkArea = true;
    windowOptions.isMaximizeButtonHit = [&state, &window](float xDip, float yDip) {
        if (ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::LyricsFullscreen)) return false;
        RECT client{};
        ::GetClientRect(window.hwnd(), &client);
        const float scale = (std::max)(0.1f, window.renderer().dpiScale());
        return ot::ui::TitleBarLayout(static_cast<float>(client.right) / scale).maximize.contains(xDip, yDip);
    };
    windowOptions.isNonCaptionHit = [&state, &window](float xDip, float yDip) {
        if (ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::LyricsFullscreen)) {
            return yDip >= 20.0f && xDip >= static_cast<float>(state.windowWidth) - 580.0f;
        }
        RECT client{};
        ::GetClientRect(window.hwnd(), &client);
        const float scale = (std::max)(0.1f, window.renderer().dpiScale());
        return ot::ui::TitleBarLayout(static_cast<float>(client.right) / scale).isControl(xDip, yDip);
    };
    windowOptions.scaleInitialSizeForDpi = true;
    windowOptions.minimumClientWidthDip = 320;
    windowOptions.minimumClientHeightDip = 600;
    const int initW = !options.screenshot.empty() ? std::clamp(options.shotWidth, 640, 3840) : 1440;
    const int initH = !options.screenshot.empty() ? std::clamp(options.shotHeight, 480, 2160) : 900;
    if (!window.create(L"OmniTune", initW, initH, windowOptions)) {
        std::fprintf(stderr, "window creation failed: %ls\n", window.renderer().lastError());
        return 1;
    }
    if (HWND hw = window.hwnd()) {
        constexpr DWORD kDwmSystemBackdropType = 38;
        const int backdrop = state.micaBackdropEnabled ? 2 /* DWMSBT_MAINWINDOW */ : 1 /* DWMSBT_NONE */;
        ::DwmSetWindowAttribute(hw, kDwmSystemBackdropType, &backdrop, sizeof(backdrop));
    }
    ot::ui::setShellWindow(&window);
    struct ShellWindowGuard {
        ~ShellWindowGuard() {
            ot::ui::releaseShellResources();
            ot::ui::setShellWindow(nullptr);
        }
    } shellWindowGuard;
    window.setSettingChangeHook([] { ot::ui::motion::refreshSystemAnimations(); });
    state.windowCornerRadiusDip = window.cornerRadius();
    state.windowWidth = static_cast<int>(window.renderer().width() / window.renderer().dpiScale());
    state.windowHeight = static_cast<int>(window.renderer().height() / window.renderer().dpiScale());
    std::shared_ptr<ot::audio::AudioCacheStore> downloadCache;
    std::shared_ptr<ot::audio::StreamResolver> streamResolver;
    std::unique_ptr<ot::audio::downloads::DownloadQueue> downloadQueue;
    std::unique_ptr<ot::audio::YouTubeCatalogSearch> catalogSearch;
    std::unique_ptr<ot::audio::PlaybackController> playback;
    auto asyncDispatcher = std::make_shared<ot::app::AsyncDispatcher>(kAsyncDispatchMessage);
    asyncDispatcher->setWindow(window.hwnd());
    struct AudioFocusSettingsSnapshot {
        std::mutex mu;
        bool pauseOnLoss = true;
        bool resumeOnReturn = false;
        ot::audio::focus::CallMode calls = ot::audio::focus::CallMode::Nothing;
        std::wstring outputDeviceId;
    };
    auto audioFocusSettings = std::make_shared<AudioFocusSettingsSnapshot>();
    const auto syncAudioFocusSettings = [audioFocusSettings, &state] {
        std::lock_guard<std::mutex> lock(audioFocusSettings->mu);
        audioFocusSettings->pauseOnLoss = state.pauseOnDeviceLoss;
        audioFocusSettings->resumeOnReturn = state.resumeOnDeviceReturn;
        audioFocusSettings->calls = ot::audio::focus::callModeFromSetting(state.callAction);
        audioFocusSettings->outputDeviceId = state.outputDeviceId;
    };
    syncAudioFocusSettings();
    std::optional<ot::ui::RadioStationUiState> pendingRadioStation;
    uint64_t activePlaybackGen = 0;
    uint64_t lastEndedPlaybackGen = 0;
    uint64_t lastFailedPlaybackGen = 0;
    uint64_t pendingErrorAdvanceGen = 0;
    int playbackFailStreak = 0;
    int sameTrackRetries = 0;
    bool allowWebmSession = true;
    ot::audio::AutoEqCatalog* autoEqCatalog = nullptr;
    std::unique_ptr<ot::audio::AutoEqWorker> autoEqWorker;
    std::unique_ptr<ot::app::RemoteController> remoteController;
    std::unique_ptr<ot::app::SocialPodcastController> socialPodcastController;
    if (!options.perf) {
        remoteController = std::make_unique<ot::app::RemoteController>(window.hwnd(), appPaths);
        socialPodcastController = std::make_unique<ot::app::SocialPodcastController>(
            window.hwnd(), appPaths, settings, history, likedTracks, queueStore);
    }
    if (options.screenshot.empty() && !options.perf) {
        downloadCache = std::make_shared<ot::audio::AudioCacheStore>(ot::core::AppPaths::get().audioCache);
        downloadCache->setMaxBytes(static_cast<uint64_t>((std::max)(64, state.audioCacheMb)) * 1024ULL * 1024ULL);
        streamResolver = std::make_shared<ot::audio::StreamResolver>();
        if (ot::app::qa::fixtureRoot().empty() &&
            (settings.flag("youtubeMaxCookieEnabled") || settings.flag("ytmHistoryEnabled") ||
             settings.flag("ytmSyncEnabled"))) {
            if (const auto savedCookie = ot::core::Secret::read(appPaths.ytmSecrets);
                savedCookie && !savedCookie->empty()) {
                streamResolver->setSignedInCookie(*savedCookie, settings.flag("youtubeMaxCookieEnabled"));
                ot::ytm::setSignedInCookie(*savedCookie, true);
            }
        }
        downloadQueue = std::make_unique<ot::audio::downloads::DownloadQueue>(downloadCache.get());
        downloadQueue->setPersistencePath(appPaths.base / L"downloads.json");
        downloadQueue->load();
        downloadQueue->setLyricsFetcher(
            [](std::string_view title, std::string_view artist, std::string_view /*album*/,
               int64_t durationMs, const std::atomic<bool>* cancel)
                -> std::vector<ot::audio::downloads::LyricLine> {
                if (cancel && cancel->load(std::memory_order_relaxed)) return {};
                const std::string q = artist.empty() ? std::string(title)
                                                     : (std::string(artist) + " " + std::string(title));
                const int durSec = durationMs > 0 ? static_cast<int>((durationMs + 500) / 1000) : 0;
                const auto hits = ot::lyrics::searchLrclib(q, durSec);
                if (!hits || hits->empty()) return {};
                for (const auto& h : *hits) {
                    if (!h.synced || h.lyrics.lines.empty()) continue;
                    std::vector<ot::audio::downloads::LyricLine> out;
                    out.reserve(h.lyrics.lines.size());
                    for (const auto& ln : h.lyrics.lines) {
                        if (ln.timeMs < 0) continue;
                        out.push_back({ln.timeMs, ln.endMs, ot::core::toUtf8(ln.text), {}});
                    }
                    if (!out.empty()) return out;
                }
                return {};
            });
        refreshDownloadRows(state, *downloadQueue);
        catalogSearch = std::make_unique<ot::audio::YouTubeCatalogSearch>();
        playback = std::make_unique<ot::audio::PlaybackController>();
        playback->setStreamDependencies(streamResolver, downloadCache);
        playback->setEqualizer(makeEqSettings());
        playback->setSpeech(makeSpeechSettings());
        autoEqCatalog = &ot::audio::AutoEqCatalog::current();
        autoEqWorker = std::make_unique<ot::audio::AutoEqWorker>(*autoEqCatalog);
    }
    const auto startAiBlocklistRefresh = [&](bool force) {
        if (!contentFilter || state.aiBlocklistBusy) return;
        const int64_t nowSec = ot::core::nowUnixSeconds();
        if (!force && !ot::core::aiRefreshDue(contentFilter->meta(), nowSec)) return;
        state.aiBlocklistBusy = true;
        refreshAiBlocklistStatus();
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, force, nowSec, contentFilter] {
                auto completion = std::make_unique<AiBlocklistCompletion>();
                completion->result = contentFilter->refresh(force, nowSec);
                asyncDispatcher->postCompletion(kAiBlocklistFinishedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (...) {
            state.aiBlocklistBusy = false;
            refreshAiBlocklistStatus();
        }
    };
    if (options.screenshot.empty() && !options.perf && !options.benchUi &&
        ot::core::aiModeFrom(state.aiFilter) != ot::core::AiMode::Off)
        startAiBlocklistRefresh(false);
    std::atomic<uint64_t> catalogSearchSeq{0};
    std::shared_ptr<YoutubeExplode::CancellationTokenSource> catalogSearchCts;
    const auto formatShortDateBadge = [](const std::string& iso) -> std::wstring {
        if (iso.size() < 4) return {};
        const int y = std::atoi(iso.substr(0, 4).c_str());
        const int m = iso.size() >= 7 ? std::atoi(iso.substr(5, 2).c_str()) : 0;
        const int d = iso.size() >= 10 ? std::atoi(iso.substr(8, 2).c_str()) : 0;
        if (y < 1900) return {};
        static constexpr std::array<const wchar_t*, 12> kMonths{
            L"JAN", L"FEB", L"MAR", L"APR", L"MAY", L"JUN", L"JUL", L"AUG", L"SEP", L"OCT", L"NOV", L"DEC"};
        if (d > 0 && m >= 1 && m <= 12) return std::to_wstring(d) + L" " + kMonths[m - 1] + L" " + std::to_wstring(y);
        if (m >= 1 && m <= 12) return std::wstring(kMonths[m - 1]) + L" " + std::to_wstring(y);
        return std::to_wstring(y);
    };
    const auto startHomeShelvesFetch = [&] {
        state.homeShelvesLoading = true;
        state.homeShelvesError.clear();
        const std::string catalog = state.openCatalog == "mb" ? "mb" : "ytm";
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, catalog, wave4Async] {
                auto completion = std::make_unique<HomeShelvesCompletion>();
                completion->catalog = catalog;
                try {
                    if (catalog == "mb") {
                        auto addAlbumsShelf = [&](std::wstring title, std::wstring eyebrow,
                                                  const std::vector<ot::catalog::Album>& albums) {
                            ot::ui::HomeShelfState shelf;
                            shelf.title = std::move(title);
                            shelf.eyebrow = std::move(eyebrow);
                            for (const auto& a : albums) {
                                ot::ui::HomeShelfCard card;
                                card.id = a.id;
                                card.browseId = a.id;
                                card.kind = "album";
                                card.title = ot::core::toWide(a.name);
                                card.subtitle = ot::core::toWide(catalogArtistsText(a.artists));
                                card.coverSource = firstCatalogImageUrl(a.images);
                                if (!a.firstReleaseDate.empty() && a.firstReleaseDate.size() >= 4) {
                                    if (!card.subtitle.empty()) card.subtitle += L" \u00B7 ";
                                    card.subtitle += ot::core::toWide(a.firstReleaseDate.substr(0, 4));
                                }
                                if (!card.title.empty()) shelf.items.push_back(std::move(card));
                            }
                            if (!shelf.items.empty()) completion->shelves.push_back(std::move(shelf));
                        };
                        try { addAlbumsShelf(L"Trending this week", L"LISTENBRAINZ", ot::mb::trendingAlbums("week", 12)); }
                        catch (const std::exception& ex) { if (completion->error.empty()) completion->error = ex.what(); }
                        try { addAlbumsShelf(L"Fresh releases", L"LAST 14 DAYS", ot::mb::freshReleases(14, 12)); }
                        catch (const std::exception& ex) { if (completion->error.empty()) completion->error = ex.what(); }
                        try {
                            const auto artists = ot::mb::trendingArtists("week", 12);
                            ot::ui::HomeShelfState shelf;
                            shelf.title = L"Popular artists";
                            shelf.eyebrow = L"THIS WEEK";
                            for (const auto& ar : artists) {
                                ot::ui::HomeShelfCard card;
                                card.id = ar.id;
                                card.browseId = ar.id;
                                card.kind = "artist";
                                card.title = ot::core::toWide(ar.name);
                                card.subtitle = L"Artist";
                                card.coverSource = firstCatalogImageUrl(ar.images);
                                if (!card.title.empty()) shelf.items.push_back(std::move(card));
                            }
                            if (!shelf.items.empty()) completion->shelves.push_back(std::move(shelf));
                        } catch (const std::exception& ex) { if (completion->error.empty()) completion->error = ex.what(); }
                    } else {
                        auto appendYtmShelves = [&](const std::vector<ot::catalog::Shelf>& src, std::wstring eyebrow) {
                            for (const auto& s : src) {
                                ot::ui::HomeShelfState shelf;
                                shelf.title = ot::core::toWide(s.title);
                                shelf.eyebrow = eyebrow;
                                shelf.items.reserve(s.items.size());
                                for (const auto& c : s.items) {
                                    ot::ui::HomeShelfCard card;
                                    card.id = c.track.videoId.empty() ? c.id : c.track.videoId;
                                    card.browseId = c.id;
                                    switch (c.kind) {
                                        case ot::catalog::CardItem::Kind::Album: card.kind = "album"; break;
                                        case ot::catalog::CardItem::Kind::Artist: card.kind = "artist"; break;
                                        case ot::catalog::CardItem::Kind::Playlist: card.kind = "playlist"; break;
                                        default: card.kind = "song"; break;
                                    }
                                    card.title = ot::core::toWide(c.title);
                                    card.subtitle = ot::core::toWide(c.subtitle);
                                    card.coverSource = firstCatalogImageUrl(c.images);
                                    card.durationMs = c.track.durationMs;
                                    shelf.items.push_back(std::move(card));
                                }
                                if (!shelf.items.empty()) completion->shelves.push_back(std::move(shelf));
                            }
                        };
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire)) {
                            try { appendYtmShelves(ot::ytm::home(), L"YOUTUBE MUSIC"); }
                            catch (const std::exception& ex) { if (completion->error.empty()) completion->error = ex.what(); }
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire)) {
                            try { appendYtmShelves(ot::ytm::charts(), L"CHARTS"); }
                            catch (const std::exception& ex) { ot::core::Log::warn("Home", std::string("YTM charts failed: ") + ex.what()); }
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire)) {
                            try { appendYtmShelves(ot::ytm::newReleases(), L"NEW RELEASES"); }
                            catch (const std::exception& ex) { ot::core::Log::warn("Home", std::string("YTM newReleases failed: ") + ex.what()); }
                        }
                    }
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                if (!wave4Async->shuttingDown.load(std::memory_order_acquire))
                    asyncDispatcher->postCompletion(kHomeShelvesLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (...) {
            state.homeShelvesLoading = false;
        }
    };
    const auto startUpcomingReleasesFetch = [&, formatShortDateBadge] {
        std::vector<std::string> artistNames;
        auto pushName = [&](const std::wstring& wname) {
            if (wname.empty() || artistNames.size() >= 6) return;
            std::string name = ot::core::toUtf8(wname);
            if (const auto comma = name.find(','); comma != std::string::npos) name.resize(comma);
            if (name.empty()) return;
            if (std::find(artistNames.begin(), artistNames.end(), name) == artistNames.end()) artistNames.push_back(name);
        };
        for (const auto& h : state.libraryHistory) pushName(h.artist);
        for (const auto& t : state.likedTracks) pushName(t.artist);
        if (artistNames.empty()) return;
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, artistNames = std::move(artistNames), formatShortDateBadge] {
                auto completion = std::make_unique<UpcomingReleasesCompletion>();
                try {
                    std::vector<std::string> mbids;
                    for (const auto& name : artistNames) {
                        const auto matches = ot::mb::searchArtists(name, 3);
                        if (!matches.empty() && !matches.front().id.empty()) mbids.push_back(matches.front().id);
                    }
                    if (!mbids.empty()) {
                        std::time_t t = std::time(nullptr) + 86400;
                        std::tm tm{};
                        localtime_s(&tm, &t);
                        char tomorrow[16]{};
                        std::snprintf(tomorrow, sizeof tomorrow, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
                        const std::string tomorrowStr(tomorrow);
                        const auto groups = ot::mb::upcomingReleaseGroups(mbids, tomorrowStr);
                        for (const auto& g : groups) {
                            if (g.firstReleaseDate.size() < 7 || g.firstReleaseDate < tomorrowStr) continue;
                            ot::ui::HomeShelfCard card;
                            card.id = g.id;
                            card.browseId = g.id;
                            card.kind = "album";
                            card.title = ot::core::toWide(g.name);
                            const std::string art = catalogArtistsText(g.artists);
                            const std::string kind = g.primaryType.empty() ? "Album" : g.primaryType;
                            card.subtitle = ot::core::toWide(art.empty() ? kind : (kind + " \u00B7 " + art));
                            card.coverSource = firstCatalogImageUrl(g.images);
                            card.badge = formatShortDateBadge(g.firstReleaseDate);
                            if (!card.title.empty()) completion->items.push_back(std::move(card));
                            if (completion->items.size() >= 12) break;
                        }
                    }
                } catch (...) {
                    // Best-effort announced releases shelf; keep Home responsive offline.
                }
                asyncDispatcher->postCompletion(kUpcomingReleasesLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (...) {
        }
    };
    const auto startSearchMoodsFetch = [&] {
        if (state.searchMoodsLoading) return;
        state.searchMoodsLoading = true;
        state.searchMoodsError.clear();
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent] {
                auto completion = std::make_unique<SearchMoodsCompletion>();
                try {
                    const auto moods = ot::ytm::moods();
                    completion->moods.reserve(moods.size());
                    for (const auto& mood : moods) {
                        if (mood.title.empty() || mood.params.empty()) continue;
                        completion->moods.push_back({ot::core::toWide(mood.section),
                            ot::core::toWide(mood.title), mood.params, mood.color});
                    }
                } catch (const std::exception& error) {
                    completion->error = error.what();
                }
                asyncDispatcher->postCompletion(kSearchMoodsLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& error) {
            state.searchMoodsLoading = false;
            state.searchMoodsLoaded = true;
            state.searchMoodsError = L"Could not load Moods & genres: " + ot::core::toWide(error.what());
        }
    };
    const auto startSearchMoodShelves = [&](std::string params) {
        state.searchMoodLoading = true;
        state.searchMoodError.clear();
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, params = std::move(params)] {
                auto completion = std::make_unique<SearchMoodShelvesCompletion>();
                completion->params = params;
                try {
                    const auto shelves = ot::ytm::moodShelves(params);
                    completion->shelves.reserve(shelves.size());
                    for (const auto& source : shelves) {
                        ot::ui::HomeShelfState shelf;
                        shelf.title = ot::core::toWide(source.title);
                        shelf.items.reserve(source.items.size());
                        for (const auto& item : source.items) {
                            ot::ui::HomeShelfCard card;
                            card.id = item.track.videoId.empty() ? item.id : item.track.videoId;
                            card.browseId = item.id;
                            switch (item.kind) {
                                case ot::catalog::CardItem::Kind::Album: card.kind = "album"; break;
                                case ot::catalog::CardItem::Kind::Artist: card.kind = "artist"; break;
                                case ot::catalog::CardItem::Kind::Playlist: card.kind = "playlist"; break;
                                default: card.kind = "song"; break;
                            }
                            card.title = ot::core::toWide(item.title);
                            card.subtitle = ot::core::toWide(item.subtitle);
                            card.coverSource = firstCatalogImageUrl(item.images);
                            card.localPath = ot::core::toWide(item.track.localPath);
                            card.durationMs = item.track.durationMs;
                            shelf.items.push_back(std::move(card));
                        }
                        if (!shelf.items.empty()) completion->shelves.push_back(std::move(shelf));
                    }
                } catch (const std::exception& error) {
                    completion->error = error.what();
                }
                asyncDispatcher->postCompletion(kSearchMoodShelvesLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& error) {
            state.searchMoodLoading = false;
            state.searchMoodError = L"Could not load this mood: " + ot::core::toWide(error.what());
        }
    };
    const auto startNewReleasesFetch = [&] {
        if (state.newReleasesLoading || state.newReleasesLoaded) return;
        state.newReleasesLoading = true;
        state.newReleasesStatus.clear();
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, spotifySessionPtr] {
                auto completion = std::make_unique<NewReleasesCompletion>();
                std::string fetchError;
                if (spotifySessionPtr->hasActiveAccount()) {
                    try {
                        const auto releases = spotifySessionPtr->api().whatsNewReleases(50);
                        completion->cards.reserve(releases.size());
                        for (const auto& release : releases) {
                            ot::ui::NewReleaseCardState card;
                            card.id = release.id;
                            card.kind = "album";
                            card.title = ot::core::toWide(release.name);
                            const std::string artists = catalogArtistsText(release.artists);
                            card.subtitle = ot::core::toWide(artists);
                            if (!release.firstReleaseDate.empty()) {
                                if (!card.subtitle.empty()) card.subtitle += L" \u00B7 ";
                                card.subtitle += ot::core::toWide(release.firstReleaseDate);
                            }
                            card.coverSource = firstCatalogImageUrl(release.images);
                            card.searchQuery = card.title;
                            if (!artists.empty()) card.searchQuery += L" " + ot::core::toWide(artists);
                            if (!card.title.empty()) completion->cards.push_back(std::move(card));
                        }
                    } catch (const std::exception& ex) {
                        fetchError = ex.what();
                    }
                }

                if (completion->cards.empty()) {
                    try {
                        const auto shelves = ot::ytm::home();
                        for (const auto& shelf : shelves) {
                            for (const auto& item : shelf.items) {
                                if (item.title.empty()) continue;
                                ot::ui::NewReleaseCardState card;
                                card.id = item.id;
                                switch (item.kind) {
                                    case ot::catalog::CardItem::Kind::Track: card.kind = "song"; break;
                                    case ot::catalog::CardItem::Kind::Album: card.kind = "album"; break;
                                    case ot::catalog::CardItem::Kind::Artist: card.kind = "artist"; break;
                                    case ot::catalog::CardItem::Kind::Playlist: card.kind = "playlist"; break;
                                    case ot::catalog::CardItem::Kind::Show: card.kind = "show"; break;
                                }
                                card.title = ot::core::toWide(item.title);
                                card.subtitle = ot::core::toWide(item.subtitle);
                                card.coverSource = firstCatalogImageUrl(item.images);
                                card.searchQuery = card.title;
                                if (!item.subtitle.empty()) card.searchQuery += L" " + ot::core::toWide(item.subtitle);
                                completion->cards.push_back(std::move(card));
                            }
                        }
                    } catch (const std::exception& ex) {
                        if (!fetchError.empty()) fetchError += "; ";
                        fetchError += ex.what();
                    }
                }
                if (completion->cards.empty()) {
                    completion->status = fetchError.empty()
                        ? L"No new releases are available right now."
                        : L"Could not load releases: " + ot::core::toWide(fetchError);
                }
                asyncDispatcher->postCompletion(kNewReleasesLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.newReleasesLoading = false;
            state.newReleasesStatus = L"Could not start the release feed: " + ot::core::toWide(ex.what());
        }
    };
    bool localFilesScanInFlight = false;
    bool localFilesScanPending = false;
    const auto startLocalFilesScan = [&] {
        if (localFilesScanInFlight) {
            localFilesScanPending = true;
            return;
        }
        localFilesScanInFlight = true;
        state.localFilesLoading = true;
        state.localFilesStatus.clear();
        const HWND parent = window.hwnd();
        const auto roots = state.localFilesFolders;
        const fs::path cachePath = localFilesCachePath;
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, roots, cachePath] {
                auto completion = std::make_unique<LocalFilesCompletion>();
                try {
                    *completion = scanLocalFiles(roots, cachePath);
                } catch (const std::exception& error) {
                    completion->status = L"Local file indexing failed: " + ot::core::toWide(error.what());
                } catch (...) {
                    completion->status = L"Local file indexing failed.";
                }
                asyncDispatcher->postCompletion(kLocalFilesLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& error) {
            localFilesScanInFlight = false;
            state.localFilesLoading = false;
            state.localFilesLoaded = true;
            state.localFilesStatus = L"Could not start the local file scanner: " + ot::core::toWide(error.what());
        }
    };
    const auto startRadioSearch = [&](bool append) {
        if (state.radioLoading) return;
        state.radioLoading = true;
        state.radioSearchStatus.clear();
        saveRadioState(appPaths.radio, state);
        if (!append) {
            state.radioSearchOffset = 0;
            state.radioStations.clear();
            state.radioHasMore = false;
        }
        const std::string query = ot::core::toUtf8(state.radioSearchQuery);
        const std::string tag = ot::core::toUtf8(state.radioActiveTag);
        const std::string country = state.radioCountryCode;
        const int offset = append ? state.radioSearchOffset : 0;
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, query, tag, country, offset, append] {
                auto completion = std::make_unique<RadioPageCompletion>();
                try {
                completion->append = append;
                completion->offset = offset;
                constexpr int kLimit = 36;
                const std::array<std::string_view, 4> hosts{{
                    "de1.api.radio-browser.info", "fi1.api.radio-browser.info",
                    "de2.api.radio-browser.info", "all.api.radio-browser.info"
                }};
                std::string fetchError;
                nlohmann::json stationsJson;
                for (const std::string_view host : hosts) {
                    std::string url = "https://" + std::string(host) +
                        "/json/stations/search?limit=" + std::to_string(kLimit) +
                        "&offset=" + std::to_string(offset) +
                        "&order=votes&reverse=true&hidebroken=true";
                    if (!query.empty()) url += "&name=" + ot::core::urlEncode(query);
                    if (!tag.empty()) url += "&tag=" + ot::core::urlEncode(tag);
                    if (!country.empty()) url += "&countrycode=" + ot::core::urlEncode(country);
                    const auto response = ot::core::HttpClient::get().get(
                        url, {{"User-Agent", "OmniTune/" OT_APP_VERSION " (native radio browser)"}});
                    if (!response.ok()) {
                        if (fetchError.empty()) {
                            fetchError = response.error.empty()
                                ? "Radio Browser returned HTTP " + std::to_string(response.status)
                                : response.error;
                        }
                        continue;
                    }
                    try {
                        stationsJson = nlohmann::json::parse(response.body);
                    } catch (const std::exception& error) {
                        fetchError = error.what();
                        continue;
                    }
                    if (!stationsJson.is_array()) {
                        fetchError = "Radio Browser returned an unexpected station list.";
                        stationsJson = nlohmann::json{};
                        continue;
                    }
                    fetchError.clear();
                    break;
                }
                if (stationsJson.is_array()) {
                    completion->received = static_cast<int>(stationsJson.size());
                    for (const auto& item : stationsJson) {
                        if (!item.is_object()) continue;
                        ot::ui::RadioStationUiState station;
                        station.id = radioJsonString(item, "stationuuid");
                        station.streamUrl = radioJsonString(item, "url_resolved");
                        if (station.streamUrl.empty()) station.streamUrl = radioJsonString(item, "url");
                        if (station.id.empty()) station.id = station.streamUrl;
                        if (station.id.empty() || station.streamUrl.empty()) continue;
                        station.homepage = radioJsonString(item, "homepage");
                        station.favicon = radioJsonString(item, "favicon");
                        station.countryCode = radioJsonString(item, "countrycode");
                        station.codec = radioJsonString(item, "codec");
                        station.name = ot::core::toWide(radioJsonString(item, "name"));
                        station.country = ot::core::toWide(radioJsonString(item, "country"));
                        station.tags = ot::core::toWide(radioJsonString(item, "tags"));
                        station.bitrate = radioJsonInteger(item, "bitrate");
                        station.votes = radioJsonInteger(item, "votes");
                        const auto hls = item.find("hls");
                        station.isHls = hls != item.end() &&
                            ((hls->is_number_integer() && hls->get<int>() != 0) ||
                             (hls->is_string() && hls->get<std::string>() == "1"));
                        completion->stations.push_back(std::move(station));
                    }
                    completion->hasMore = stationsJson.size() >= static_cast<std::size_t>(kLimit);
                    completion->status = completion->stations.empty()
                        ? L"No stations matched those filters."
                        : L"Showing " + std::to_wstring(completion->stations.size()) + L" live stations.";
                } else {
                    completion->status = fetchError.empty()
                        ? L"Could not load stations from Radio Browser."
                        : L"Radio Browser is unavailable: " + ot::core::toWide(fetchError);
                }
                } catch (const std::exception& error) {
                    completion->stations.clear();
                    completion->hasMore = false;
                    completion->status = L"Radio Browser is unavailable: " + ot::core::toWide(error.what());
                } catch (...) {
                    completion->stations.clear();
                    completion->hasMore = false;
                    completion->status = L"Radio Browser could not load stations.";
                }
                asyncDispatcher->postCompletion(kRadioPageLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& error) {
            state.radioLoading = false;
            state.radioSearchStatus = L"Could not start radio search: " + ot::core::toWide(error.what());
        }
    };
    const auto cancelCatalogSearch = [&] {
        if (catalogSearchCts) {
            catalogSearchCts->cancel();
            catalogSearchCts.reset();
        }
        ++catalogSearchSeq;
        if (window.hwnd()) ::KillTimer(window.hwnd(), kCatalogSearchTimeoutTimer);
        state.searchInProgress = false;
        state.searchLoadingMore = false;
    };
    const auto startCatalogSearch = [&](bool append) {
        const std::wstring& activeQuery = state.query;
        const std::string queryUtf8 = ot::core::toUtf8(activeQuery);
        if (queryUtf8.size() < 2) {
            cancelCatalogSearch();
            state.searchResults.clear();
            state.searchError.clear();
            state.searchHasMore = false;
            return;
        }
        const ot::ui::SearchFilterMode mode = state.searchFilter;
        if (mode == ot::ui::SearchFilterMode::Local) {
            cancelCatalogSearch();
            state.searchResults = searchLocalResults(state, activeQuery);
            state.searchError.clear();
            state.searchInProgress = false;
            state.searchLoadingMore = false;
            state.searchContinuation.clear();
            state.searchHasMore = false;
            return;
        }
        if (catalogSearchCts) catalogSearchCts->cancel();
        catalogSearchCts = std::make_shared<YoutubeExplode::CancellationTokenSource>();
        const auto ct = catalogSearchCts->token();
        const uint64_t seq = ++catalogSearchSeq;
        const int offset = append ? static_cast<int>(state.searchResults.size()) : 0;
        if (append) state.searchLoadingMore = true;
        else {
            state.searchInProgress = true;
            state.searchError.clear();
        }
        const HWND parent = window.hwnd();
        const UINT searchTimeoutMs = mode == ot::ui::SearchFilterMode::MusicBrainz ||
                                     mode == ot::ui::SearchFilterMode::Podcasts ||
                                     mode == ot::ui::SearchFilterMode::Audiobooks ? 15000u : 7000u;
        if (parent) ::SetTimer(parent, kCatalogSearchTimeoutTimer, searchTimeoutMs, nullptr);
        const fs::path podcastStatePath = appPaths.podcastsState;
        const fs::path podcastCachePath = appPaths.podcastCache;
        const std::string podcastRegion = settings.text("region").empty() ? "US" : settings.text("region");
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, seq, append, mode, offset, queryUtf8, contentFilter, spotifySessionPtr, ct,
                         podcastStatePath, podcastCachePath, podcastRegion] {
                auto completion = std::make_unique<CatalogSearchCompletion>();
                completion->seq = seq;
                completion->append = append;
                try {
                    if (mode == ot::ui::SearchFilterMode::YouTubeAll) {
                        auto onPartial = [asyncDispatcher, parent, seq, mode, contentFilter, ct](
                                             const ot::catalog::SearchResults& partialRes) {
                            if (ct.isCancellationRequested()) return;
                            auto rows = mapCatalogSearchResults(partialRes, mode, contentFilter);
                            if (rows.empty()) return;
                            auto partialMsg = std::make_unique<CatalogSearchCompletion>();
                            partialMsg->seq = seq;
                            partialMsg->append = false;
                            partialMsg->partial = true;
                            partialMsg->rows = std::move(rows);
                            asyncDispatcher->postCompletion(kCatalogSearchLoadedMessage, std::move(partialMsg));
                        };
                        const auto results = ot::ytm::search(
                            queryUtf8, 20, ct, std::chrono::milliseconds(5000), std::move(onPartial));
                        completion->rows = mapCatalogSearchResults(results, mode, contentFilter);
                        if (spotifySessionPtr->hasActiveAccount() && !ct.isCancellationRequested()) {
                            try {
                                const auto profiles = spotifySessionPtr->api().searchMore(
                                    ot::spotify::SearchKind::Profiles, queryUtf8, 0, 8);
                                auto profileRows = mapCatalogSearchResults(
                                    profiles.results, ot::ui::SearchFilterMode::SpotifyUsers, contentFilter);
                                completion->rows.insert(completion->rows.end(),
                                                        std::make_move_iterator(profileRows.begin()),
                                                        std::make_move_iterator(profileRows.end()));
                            } catch (...) {
                                // Keep the mixed YouTube Music results useful if Spotify profile search fails.
                            }
                        }
                        completion->hasMore = false;
                    } else if (mode == ot::ui::SearchFilterMode::Podcasts) {
                        ot::podcasts::PodcastService service(podcastStatePath, podcastCachePath);
                        const auto shows = service.searchDirectory(queryUtf8, podcastRegion);
                        completion->rows.reserve(shows.size());
                        for (const auto& show : shows) {
                            if (show.feedUrl.empty()) continue;
                            ot::ui::SearchResultRowState row;
                            row.kind = "podcast";
                            row.browseId = show.feedUrl;
                            row.title = ot::core::toWide(show.name);
                            row.artist = ot::core::toWide(show.publisher);
                            row.coverSource = ot::core::toWide(show.imageUrl);
                            completion->rows.push_back(std::move(row));
                        }
                        completion->hasMore = false;
                    } else if (mode == ot::ui::SearchFilterMode::SpotifyUsers) {
                        if (!spotifySessionPtr->hasActiveAccount()) {
                            completion->error = "Connect Spotify in Settings to search for users.";
                        } else {
                            const auto batch = spotifySessionPtr->api().searchMore(
                                ot::spotify::SearchKind::Profiles, queryUtf8, offset, 20);
                            completion->rows = mapCatalogSearchResults(
                                batch.results, mode, contentFilter);
                            completion->hasMore = batch.hasMore();
                        }
                    } else if (mode == ot::ui::SearchFilterMode::MusicBrainz) {
                        const auto res = ot::mb::search(queryUtf8, 20);
                        completion->rows = mapCatalogSearchResults(res, mode, contentFilter);
                        completion->hasMore = false;
                    } else if (mode == ot::ui::SearchFilterMode::Lyrics) {
                        std::vector<ot::ui::SearchResultRowState> rows;
                        if (const auto genius = ot::lyrics::searchGeniusLyrics(queryUtf8)) {
                            for (const auto& gm : *genius) {
                                ot::ui::SearchResultRowState row;
                                row.kind = "lyrics";
                                row.snippetSource = "genius";
                                row.title = ot::core::toWide(gm.title);
                                row.artist = ot::core::toWide(gm.mainArtist.empty() ? gm.artist : gm.mainArtist);
                                const auto best = ot::lyrics::bestLyricsSnippet(ot::core::toWide(gm.snippet), gm.highlights);
                                row.album = best.first;
                                row.subtitleHighlights = best.second;
                                row.coverSource = ot::core::toWide(gm.imageUrl);
                                row.isAiMarked = contentFilter && contentFilter->isCertainAi({"", gm.mainArtist});
                                rows.push_back(std::move(row));
                            }
                        }
                        if (rows.size() < 5) {
                            if (const auto lrcHits = ot::lyrics::searchLrclib(queryUtf8, 0)) {
                                for (const auto& hit : *lrcHits) {
                                    ot::ui::SearchResultRowState row;
                                    row.kind = "lyrics";
                                    row.snippetSource = "lrclib";
                                    row.title = ot::core::toWide(hit.title);
                                    row.artist = ot::core::toWide(hit.artist);
                                    row.album = ot::core::toWide(hit.preview);
                                    rows.push_back(std::move(row));
                                    if (rows.size() >= 15) break;
                                }
                            }
                        }
                        completion->rows = std::move(rows);
                        completion->hasMore = false;
                    } else if (mode == ot::ui::SearchFilterMode::Audiobooks) {
                        const auto hits = ot::core::audiobook::searchBooks(queryUtf8, {}, 20);
                        std::vector<ot::ui::SearchResultRowState> rows;
                        rows.reserve(hits.size());
                        for (const auto& h : hits) {
                            ot::ui::SearchResultRowState row;
                            row.kind = "audiobook";
                            row.browseId = h.id;
                            row.title = ot::core::toWide(h.title);
                            row.artist = ot::core::toWide(h.author.empty() ? "LibriVox" : h.author);
                            row.album = ot::core::toWide(h.language);
                            row.coverSource = ot::core::toWide(h.effectiveCoverUrl());
                            row.durationMs = h.totalMs;
                            rows.push_back(std::move(row));
                        }
                        completion->rows = std::move(rows);
                        completion->hasMore = false;
                    } else {
                        ot::ytm::SearchKind kind = ot::ytm::SearchKind::Songs;
                        if (mode == ot::ui::SearchFilterMode::YouTubeAlbums) kind = ot::ytm::SearchKind::Albums;
                        else if (mode == ot::ui::SearchFilterMode::YouTubeArtists) kind = ot::ytm::SearchKind::Artists;
                        else if (mode == ot::ui::SearchFilterMode::YouTubePlaylists) kind = ot::ytm::SearchKind::Playlists;
                        else if (mode == ot::ui::SearchFilterMode::YouTubeVideos) kind = ot::ytm::SearchKind::Videos;
                        const auto batch = ot::ytm::searchMore(queryUtf8, kind, offset, 20, ct);
                        completion->rows = mapCatalogSearchResults(batch.results, mode, contentFilter);
                        completion->hasMore = batch.hasMore;
                    }
                } catch (const YoutubeExplode::Exceptions::OperationCanceledException&) {
                    return;
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                if (ct.isCancellationRequested()) return;
                asyncDispatcher->postCompletion(kCatalogSearchLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (...) {
            if (window.hwnd()) ::KillTimer(window.hwnd(), kCatalogSearchTimeoutTimer);
            state.searchInProgress = false;
            state.searchLoadingMore = false;
        }
    };
    ot::lyrics::LyricsOffsetStore lyricsOffsets(appPaths.lyricsOffsets);
    lyricsOffsets.load();
    ot::lyrics::LyricsDiskCache lyricsCache(appPaths.lyricsCache);
    ot::lyrics::RomanizationCache lyricsRomCache(appPaths.lyricsRomanizations);
    auto lyricsShuttingDown = std::make_shared<std::atomic<bool>>(false);
    std::atomic<uint64_t> lyricsFetchSeq{0};
    std::atomic<uint64_t> lyricsPickerSeq{0};
    std::string lastRichLyricsTrackKey;
    const auto buildLyricsQuery = [&] {
        ot::lyrics::LyricsQuery q;
        const std::string key = !state.currentTrackId.empty() ? state.currentTrackId : state.currentTrackPath;
        q.cacheKey = key;
        q.trackUri = state.currentTrackId;
        q.title = ot::core::toUtf8(state.nowPlayingTitle);
        q.artist = ot::core::toUtf8(state.nowPlayingArtist);
        q.durationSec = static_cast<int>(state.playbackDurationMs / 1000);
        q.order = ot::lyrics::enabledLyricsSources(state.lyricsSources);
        q.audioPath = fs::path(ot::core::toWide(state.currentTrackPath));
        q.choice = lyricsOffsets.choice(key);
        if (spotifySessionPtr->hasActiveAccount()) {
            q.spotifyFetcher = [spotifySessionPtr, lyricsShuttingDown](const std::string& tid)
                                   -> std::optional<ot::lyrics::RichLyrics> {
                if (lyricsShuttingDown->load(std::memory_order_relaxed)) return std::nullopt;
                if (tid.rfind("spotify:track:", 0) != 0 && tid.size() != 22) return std::nullopt;
                const auto body = spotifySessionPtr->api().trackLyricsJson(
                    tid, [lyricsShuttingDown] { return lyricsShuttingDown->load(std::memory_order_relaxed); });
                if (!body) return std::nullopt;
                return ot::lyrics::parseSpotifyLyricsJson(body->dump());
            };
        }
        return q;
    };
    const auto startTrackLyricsLoad = [&](bool forceRefresh) {
        auto query = buildLyricsQuery();
        lastRichLyricsTrackKey = state.currentTrackPath + "|" + state.currentTrackId;
        state.lyricsTrackKey = query.cacheKey;
        state.lyricsOffsetMs = lyricsOffsets.offsetMs(query.cacheKey);
        state.lyricsPickerChoices.clear();
        state.lyricsPickerError.clear();
        if (!state.playbackActive || state.playbackIsRadio || !state.lyricsEnabled || query.cacheKey.empty()) {
            state.lyricsLoading = false;
            state.lyricsNoneChosen = false;
            state.lyricsDetectedScript = ot::lyrics::RomanizeScript::None;
            state.activeRichLyrics = {};
            return;
        }
        if (options.screenshot.empty() && !options.perf) {
            state.lyricsLoading = true;
            const uint64_t seq = ++lyricsFetchSeq;
            const HWND parent = window.hwnd();
            const bool romOn = state.lyricsRomanize;
            const fs::path cacheDir = lyricsCache.directory();
            const fs::path romDir = lyricsRomCache.directory();
            const ot::lyrics::LyricsChoice ch = lyricsOffsets.choice(query.cacheKey);
            const int offMs = lyricsOffsets.offsetMs(query.cacheKey);
            try {
                if (!asyncDispatcher->dispatch([asyncDispatcher, parent, seq, query = std::move(query), cacheDir, romDir, ch, offMs, romOn, forceRefresh,
                             lyricsShuttingDown]() mutable {
                    if (lyricsShuttingDown->load(std::memory_order_relaxed)) return;
                    ot::lyrics::LyricsDiskCache localDisk(cacheDir);
                    ot::lyrics::RomanizationCache localRom(romDir);
                    ot::lyrics::LyricsOffsetStore tempOff;
                    if (!query.cacheKey.empty()) {
                        if (offMs != 0) tempOff.setOffsetMs(query.cacheKey, offMs);
                        if (ch.kind != ot::lyrics::LyricsChoice::Kind::Auto) tempOff.setChoice(query.cacheKey, ch);
                    }
                    auto res = ot::lyrics::fetchOrLoadTrackLyrics(query, localDisk, localRom, tempOff, romOn, {}, 0,
                                                                  forceRefresh);
                    if (lyricsShuttingDown->load(std::memory_order_relaxed)) return;
                    auto msg = std::make_unique<LyricsFetchCompletion>();
                    msg->seq = seq;
                    msg->trackKey = query.cacheKey;
                    msg->result = std::move(res);
                    asyncDispatcher->postCompletion(kLyricsLoadedMessage, std::move(msg));
                })) throw std::runtime_error("Background dispatcher unavailable.");
            } catch (...) {
                state.lyricsLoading = false;
            }
        }
    };
    const auto syncRichLyricsForTrack = [&] {
        if (!ot::app::qa::fixtureRoot().empty()) return;
        const std::string tk = state.currentTrackPath + "|" + state.currentTrackId;
        if (tk != lastRichLyricsTrackKey) startTrackLyricsLoad(false);
    };
    const auto startBrowseCollection = [&](std::string id, std::string kind) {
        if (id.empty()) return;
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, id = std::move(id), kind = std::move(kind)] {
                auto completion = std::make_unique<BrowseCollectionCompletion>();
                try {
                    std::vector<ot::catalog::Track> tracks;
                    if (kind == "playlist") {
                        const auto pl = ot::ytm::playlist(id);
                        completion->title = ot::core::toWide(pl.playlist.name);
                        tracks = pl.tracks;
                    } else if (kind == "artist") {
                        const auto page = ot::ytm::artistPage(id);
                        completion->title = ot::core::toWide(page.artist.name);
                        tracks = page.topTracks;
                    } else {
                        const auto alb = ot::ytm::album(id);
                        completion->title = ot::core::toWide(alb.name);
                        tracks = alb.tracks;
                    }
                    completion->tracks.reserve(tracks.size());
                    for (const auto& t : tracks) {
                        ot::core::QueueItem qi;
                        qi.id = t.id;
                        qi.videoId = t.videoId;
                        qi.name = t.name;
                        qi.artist = catalogArtistsText(t.artists);
                        qi.album = t.album.name;
                        qi.coverUrl = t.album.images.empty() ? std::string{} : t.album.images.front().url;
                        qi.durationMs = t.durationMs;
                        completion->tracks.push_back(std::move(qi));
                    }
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                asyncDispatcher->postCompletion(kBrowseCollectionLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (...) {
        }
    };
    const auto startAlbumPage = [&](std::string id) {
        if (id.empty()) {
            state.albumLoading = false;
            state.albumStatus = L"No album ID available.";
            return;
        }
        const HWND parent = window.hwnd();
        if (!parent) {
            state.albumLoading = false;
            state.albumStatus = L"Album lookup unavailable.";
            return;
        }
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, spotifySessionPtr, id = std::move(id)] {
                auto completion = std::make_unique<AlbumPageCompletion>();
                completion->id = id;
                std::string errors;
                const auto attempt = [&](auto&& load) {
                    try {
                        completion->album = load();
                        if (!completion->album.name.empty()) return true;
                    } catch (const std::exception& ex) {
                        if (!errors.empty()) errors += "; ";
                        errors += ex.what();
                    }
                    return false;
                };
                bool loaded = false;
                constexpr std::string_view spotifyPlaylistPrefix = "spotify:playlist:";
                constexpr std::string_view spotifyPrefix = "spotify:album:";
                if (id.rfind(spotifyPlaylistPrefix, 0) == 0) {
                    if (spotifySessionPtr->hasActiveAccount()) {
                        loaded = attempt([&] {
                            ot::catalog::Playlist playlist;
                            std::string owner;
                            std::vector<ot::catalog::Track> tracks;
                            int offset = 0;
                            for (;;) {
                                auto page = spotifySessionPtr->api().playlistTracks(
                                    id, offset, 100, &playlist, &owner);
                                tracks.insert(tracks.end(), std::make_move_iterator(page.items.begin()),
                                              std::make_move_iterator(page.items.end()));
                                if (!page.hasMore || page.items.empty() || page.nextOffset <= offset) break;
                                offset = page.nextOffset;
                            }
                            ot::catalog::Album album;
                            album.id = id;
                            album.name = playlist.name.empty() ? "Spotify Playlist" : playlist.name;
                            album.images = std::move(playlist.images);
                            album.totalTracks = playlist.totalTracks > 0
                                                    ? playlist.totalTracks
                                                    : static_cast<int>(tracks.size());
                            if (!owner.empty()) album.artists.push_back({owner, owner});
                            album.tracks = std::move(tracks);
                            return album;
                        });
                    } else {
                        errors = "Connect Spotify to load this playlist.";
                    }
                } else if (id.rfind(spotifyPrefix, 0) == 0) {
                    if (spotifySessionPtr->hasActiveAccount())
                        loaded = attempt([&] { return spotifySessionPtr->api().album(id); });
                    else
                        errors = "Connect Spotify to load this album.";
                } else if (id.rfind("ytm:", 0) == 0 || id.rfind("MPRE", 0) == 0) {
                    loaded = attempt([&] { return ot::ytm::album(id); });
                    if (!loaded) loaded = attempt([&] { return ot::mb::album(id); });
                } else {
                    loaded = attempt([&] { return ot::mb::album(id); });
                    if (!loaded) loaded = attempt([&] { return ot::ytm::album(id); });
                }
                if (!loaded)
                    completion->error = errors.empty() ? "Album details are unavailable from the connected catalogs."
                                                       : std::move(errors);
                asyncDispatcher->postCompletion(kAlbumPageLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.albumLoading = false;
            state.albumStatus = L"Could not start album lookup: " + ot::core::toWide(ex.what());
        }
    };
    const auto enrichArtistFromMusicBrainz = [](ot::catalog::ArtistPage& page) {
        if (page.artist.name.empty()) return false;
        try {
            const auto matches = ot::mb::searchArtists(page.artist.name, 5);
            const auto exact = std::find_if(matches.begin(), matches.end(), [&](const auto& artist) {
                return _wcsicmp(ot::core::toWide(artist.name).c_str(),
                                ot::core::toWide(page.artist.name).c_str()) == 0;
            });
            if (exact == matches.end()) return false;
            const auto catalogPage = ot::mb::artistPage(exact->id);
            bool updated = false;
            if (page.bio.empty() && !catalogPage.bio.empty()) { page.bio = catalogPage.bio; updated = true; }
            if (page.artist.country.empty() && !catalogPage.artist.country.empty()) {
                page.artist.country = catalogPage.artist.country;
                updated = true;
            }
            if (page.similar.empty() && !catalogPage.similar.empty()) { page.similar = catalogPage.similar; updated = true; }
            if (page.concerts.empty() && !catalogPage.concerts.empty()) { page.concerts = catalogPage.concerts; updated = true; }
            return updated;
        } catch (...) {
            // The YouTube Music artist page remains usable when the supplemental open catalog is offline.
            return false;
        }
    };
    const auto postArtistPage = [asyncDispatcher](const std::string& id, const std::string& resolvedId,
                                                  ot::catalog::ArtistPage page, std::string error = {}) {
        auto completion = std::make_unique<ArtistPageCompletion>();
        completion->id = id;
        completion->resolvedId = resolvedId;
        completion->page = std::move(page);
        completion->error = std::move(error);
        asyncDispatcher->postCompletion(kArtistPageLoadedMessage, std::move(completion));
    };
    const auto startArtistPage = [&, enrichArtistFromMusicBrainz, postArtistPage](std::string id) {
        if (id.empty()) {
            state.artistLoading = false;
            state.artistStatus = L"No artist ID available.";
            return;
        }
        if (!window.hwnd()) {
            state.artistLoading = false;
            state.artistStatus = L"Artist lookup unavailable.";
            return;
        }
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, enrichArtistFromMusicBrainz, postArtistPage, id = std::move(id)] {
                ot::catalog::ArtistPage page;
                try {
                    page = ot::ytm::artistPage(id);
                } catch (const std::exception& ex) {
                    postArtistPage(id, id, {}, ex.what());
                    return;
                }
                postArtistPage(id, id, page);
                if (enrichArtistFromMusicBrainz(page)) postArtistPage(id, id, std::move(page));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.artistLoading = false;
            state.artistStatus = ot::core::toWide(ex.what());
        }
    };
    const auto startArtistPageByName = [&, enrichArtistFromMusicBrainz, postArtistPage](std::wstring name,
                                                                                        std::string requestKey) {
        if (name.empty()) {
            state.artistLoading = false;
            state.artistStatus = L"No artist name available.";
            return;
        }
        if (!window.hwnd()) {
            state.artistLoading = false;
            state.artistStatus = L"Artist lookup unavailable.";
            return;
        }
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, enrichArtistFromMusicBrainz, postArtistPage, name = std::move(name),
                         requestKey = std::move(requestKey)] {
                std::string resolvedId;
                ot::catalog::ArtistPage page;
                try {
                    const auto matches = ot::ytm::searchKind(ot::core::toUtf8(name), ot::ytm::SearchKind::Artists);
                    const auto exact = std::find_if(matches.artists.begin(), matches.artists.end(), [&](const auto& item) {
                        return _wcsicmp(ot::core::toWide(item.name).c_str(), name.c_str()) == 0;
                    });
                    if (exact == matches.artists.end()) {
                        postArtistPage(requestKey, {}, {}, "No matching artist was found.");
                        return;
                    }
                    resolvedId = exact->id;
                    page = ot::ytm::artistPage(resolvedId);
                } catch (const std::exception& ex) {
                    postArtistPage(requestKey, resolvedId, {}, ex.what());
                    return;
                }
                postArtistPage(requestKey, resolvedId, page);
                if (enrichArtistFromMusicBrainz(page)) postArtistPage(resolvedId, resolvedId, std::move(page));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.artistLoading = false;
            state.artistStatus = ot::core::toWide(ex.what());
        }
    };
    const auto startProfilePage = [&] {
        const auto account = spotifySessionPtr->activeAccount();
        if (!account) {
            state.profileLoading = false;
            state.profileStatus = L"Connect Spotify in Settings before viewing your profile.";
            return;
        }
        std::string userUri = state.profileId;
        if (userUri.empty()) {
            std::string username = !account->username.empty() ? account->username : account->accountId;
            constexpr std::string_view userPrefix = "spotify:user:";
            if (username.rfind(userPrefix, 0) == 0) username.erase(0, userPrefix.size());
            userUri = "spotify:user:" + username;
        } else if (userUri.rfind("spotify:user:", 0) != 0) {
            userUri = "spotify:user:" + userUri;
        }
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, spotifySessionPtr, userUri = std::move(userUri)] {
                auto completion = std::make_unique<ProfilePageCompletion>();
                try {
                    completion->profile = spotifySessionPtr->api().profile(userUri);
                    const auto page = spotifySessionPtr->api().profilePlaylists(userUri, 0, 12);
                    completion->playlists = page.playlists;
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                asyncDispatcher->postCompletion(kProfilePageLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.profileLoading = false;
            state.profileStatus = ot::core::toWide(ex.what());
        }
    };
    const auto startTrackInfo = [&] {
        const std::string trackId = state.currentTrackId;
        const std::string title = ot::core::toUtf8(state.trackInfoTitle);
        const std::string artist = ot::core::toUtf8(state.trackInfoArtist);
        const int durationMs = static_cast<int>(state.playbackDurationMs);
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, spotifySessionPtr, trackId, title, artist, durationMs] {
                auto completion = std::make_unique<TrackInfoCompletion>();
                try {
                    constexpr std::string_view spotifyPrefix = "spotify:track:";
                    if (spotifySessionPtr->hasActiveAccount() && trackId.rfind(spotifyPrefix, 0) == 0)
                        completion->credits = spotifySessionPtr->api().trackCredits(trackId);
                    else
                        completion->credits = ot::mb::songCredits(title, artist, durationMs);
                } catch (const std::exception& ex) {
                    completion->creditsError = ex.what();
                }
                try {
                    std::string query = title;
                    if (!artist.empty()) query += " " + artist;
                    if (const auto matches = ot::lyrics::searchGeniusLyrics(query))
                        completion->genius = *matches;
                } catch (const std::exception& ex) {
                    completion->geniusError = ex.what();
                }
                asyncDispatcher->postCompletion(kTrackInfoLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.trackInfoLoading = false;
            state.trackInfoStatus = ot::core::toWide(ex.what());
        }
    };
    const auto startStationMix = [&] {
        const auto seeds = currentStationMixSeeds(state);
        const auto mode = ot::mb::lbradio::modeFor(static_cast<double>(state.stationMixDiscovery) / 100.0);
        const int eraFrom = stationMixYearValue(state.stationMixEraFrom);
        const int eraTo = stationMixYearValue(state.stationMixEraTo);
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, seeds, mode, eraFrom, eraTo] {
                auto completion = std::make_unique<StationMixCompletion>();
                try {
                    std::vector<std::string> tags;
                    const auto addTag = [&](std::string tag) {
                        if (!tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end())
                            tags.push_back(std::move(tag));
                    };
                    const auto addMoodTags = [&](const std::string& mood) {
                        static const std::unordered_map<std::string, std::vector<std::string>> expansion{
                            {"chill", {"chillout", "ambient", "downtempo"}},
                            {"happy", {"happy", "pop", "upbeat"}},
                            {"energetic", {"energetic", "dance", "electronic"}},
                            {"melancholic", {"melancholic", "sad", "indie"}},
                            {"romantic", {"romantic", "soul", "r&b"}},
                            {"dark", {"dark", "darkwave", "industrial"}},
                            {"uplifting", {"uplifting", "indie pop", "electronic"}},
                            {"dreamy", {"dream pop", "shoegaze", "ambient"}},
                            {"party", {"party", "dance", "house"}}
                        };
                        std::string folded = mood;
                        std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char ch) {
                            return static_cast<char>(std::tolower(ch));
                        });
                        if (const auto found = expansion.find(folded); found != expansion.end()) {
                            for (const auto& tag : found->second) addTag(tag);
                        } else {
                            addTag(mood);
                        }
                    };
                    for (const auto& seed : seeds) {
                        if (seed.kind == 2 || seed.kind == 3) {
                            if (!seed.name.empty()) {
                                const std::string tag = ot::core::toUtf8(seed.name);
                                if (seed.kind == 3) addMoodTags(tag);
                                else addTag(tag);
                            }
                            continue;
                        }
                        if (seed.kind == 1) {
                            ot::ui::StationMixRowUiState selectedTrack;
                            selectedTrack.recordingId = seed.id;
                            selectedTrack.videoId = ot::ytm::rawVideo(seed.id);
                            selectedTrack.title = seed.name;
                            selectedTrack.artist = seed.artistName;
                            selectedTrack.coverUrl = seed.imageUrl;
                            if (!selectedTrack.videoId.empty() && !selectedTrack.title.empty())
                                completion->seedTracks.push_back(std::move(selectedTrack));
                        }
                        std::string artistQuery;
                        if (seed.kind == 1) artistQuery = ot::core::toUtf8(seed.artistName);
                        else artistQuery = ot::core::toUtf8(seed.name);
                        if (!seed.mbid.empty() && seed.kind == 0) {
                            auto recordings = ot::mb::lbradio::artistRadio(seed.mbid, mode, 8, 8, true, {});
                            completion->recordings.insert(completion->recordings.end(),
                                std::make_move_iterator(recordings.begin()), std::make_move_iterator(recordings.end()));
                        } else if (!artistQuery.empty()) {
                            const auto artists = ot::mb::searchArtists(artistQuery, 5);
                            const std::string folded = ot::core::foldForSearch(artistQuery);
                            const auto match = std::find_if(artists.begin(), artists.end(), [&](const auto& candidate) {
                                return ot::core::foldForSearch(candidate.name) == folded;
                            });
                            const auto selected = match != artists.end() ? match : artists.begin();
                            if (selected != artists.end() && !selected->id.empty()) {
                                auto recordings = ot::mb::lbradio::artistRadio(selected->id, mode, 8, 8, true, {});
                                completion->recordings.insert(completion->recordings.end(),
                                    std::make_move_iterator(recordings.begin()), std::make_move_iterator(recordings.end()));
                            }
                        }
                    }
                    if (!tags.empty()) {
                        auto recordings = ot::mb::lbradio::tagRadio(tags, mode, false, 30, true, {});
                        completion->recordings.insert(completion->recordings.end(),
                            std::make_move_iterator(recordings.begin()), std::make_move_iterator(recordings.end()));
                    }
                    if (completion->recordings.empty() && completion->seedTracks.empty())
                        throw std::runtime_error("Enter at least one supported artist, track, tag, or mood seed.");
                    std::unordered_set<std::string> seen;
                    std::erase_if(completion->recordings, [&](const auto& recording) {
                        return recording.mbid.empty() || !seen.insert(recording.mbid).second;
                    });
                    if (completion->recordings.size() > 50) completion->recordings.resize(50);
                    ot::mb::lbradio::recordingMetadata(completion->recordings, true, {});
                    std::erase_if(completion->recordings, [eraFrom, eraTo](const auto& recording) {
                        if (recording.year <= 0) return false;
                        if (eraFrom > 0 && recording.year < eraFrom) return true;
                        return eraTo > 0 && recording.year > eraTo;
                    });
                    std::erase_if(completion->recordings, [](const auto& item) { return !item.named(); });
                    if (completion->recordings.empty() && completion->seedTracks.empty())
                        completion->error = eraFrom > 0 || eraTo > 0
                            ? "No station recordings match the selected era range."
                            : "ListenBrainz returned no named recordings.";
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                asyncDispatcher->postCompletion(kStationMixLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.stationMixLoading = false;
            state.stationMixStatus = ot::core::toWide(ex.what());
        }
    };
    const auto startStationMixSearch = [&](std::string query) {
        const uint64_t requestId = ++state.stationMixSearchRequestId;
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, requestId, query = std::move(query)] {
                auto completion = std::make_unique<StationMixSearchCompletion>();
                completion->requestId = requestId;
                completion->query = query;
                try {
                    const auto results = ot::ytm::searchQuick(query, 8);
                    for (std::size_t i = 0; i < 4; ++i) {
                        if (i < results.artists.size()) {
                            const auto& artist = results.artists[i];
                            ot::ui::StationMixSeedUiState seed;
                            seed.kind = 0;
                            seed.id = artist.id;
                            seed.name = ot::core::toWide(artist.name);
                            seed.imageUrl = firstCatalogImageUrl(artist.images);
                            completion->seeds.push_back(std::move(seed));
                        }
                        if (i < results.tracks.size()) {
                            const auto& track = results.tracks[i];
                            ot::ui::StationMixSeedUiState seed;
                            seed.kind = 1;
                            seed.id = track.id;
                            seed.name = ot::core::toWide(track.name);
                            seed.artistName = ot::core::toWide(track.artistLine());
                            seed.imageUrl = firstCatalogImageUrl(track.album.images);
                            completion->seeds.push_back(std::move(seed));
                        }
                    }
                    if (completion->seeds.empty()) completion->error = "No artists or songs found.";
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                asyncDispatcher->postCompletion(kStationMixSearchLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.stationMixSearchLoading = false;
            state.stationMixStatus = ot::core::toWide(ex.what());
        }
    };
    const auto startStationMixQueue = [&](std::vector<ot::ui::StationMixRowUiState> rows) {
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, rows = std::move(rows)] {
                auto completion = std::make_unique<StationMixQueueCompletion>();
                try {
                    for (std::size_t i = 0; i < rows.size() && i < 12; ++i) {
                        const auto& row = rows[i];
                        if (!row.videoId.empty()) {
                            ot::core::QueueItem item;
                            item.id = row.recordingId;
                            item.videoId = row.videoId;
                            item.name = ot::core::toUtf8(row.title);
                            item.artist = ot::core::toUtf8(row.artist);
                            item.album = ot::core::toUtf8(row.album);
                            item.durationMs = static_cast<int>(row.durationMs);
                            item.coverUrl = ot::core::toUtf8(row.coverUrl);
                            completion->items.push_back(std::move(item));
                            continue;
                        }
                        std::string query = ot::core::toUtf8(row.title);
                        if (!row.artist.empty()) query += " " + ot::core::toUtf8(row.artist);
                        const auto results = ot::ytm::searchQuick(query, 6);
                        if (results.tracks.empty() || results.tracks.front().videoId.empty()) continue;
                        const auto& track = results.tracks.front();
                        ot::core::QueueItem item;
                        item.id = track.id;
                        item.videoId = track.videoId;
                        item.name = track.name;
                        item.artist = catalogArtistsText(track.artists);
                        item.album = track.album.name;
                        item.durationMs = track.durationMs;
                        if (!track.album.images.empty()) item.coverUrl = track.album.images.front().url;
                        completion->items.push_back(std::move(item));
                    }
                    if (completion->items.empty()) completion->error = "No YouTube Music matches could be queued.";
                } catch (const std::exception& ex) {
                    completion->error = ex.what();
                }
                asyncDispatcher->postCompletion(kStationMixQueueLoadedMessage, std::move(completion));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.stationMixLoading = false;
            state.stationMixStatus = ot::core::toWide(ex.what());
        }
    };
    using AnalyseEntry = std::pair<std::string, fs::path>;
    const auto startAnalyseNow = [&](std::vector<AnalyseEntry> entries) {
        const HWND parent = window.hwnd();
        const fs::path bpmStore = appPaths.bpmStore;
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, bpmStore, entries = std::move(entries)] {
                const int total = static_cast<int>(entries.size());
                for (int index = 0; index < total; ++index) {
                    if (asyncDispatcher->isShuttingDown()) return;
                    const auto& [trackId, path] = entries[static_cast<std::size_t>(index)];
                    auto progress = std::make_unique<AnalyseNowProgress>();
                    progress->total = total;
                    progress->completed = index + 1;
                    progress->title = path.stem().wstring();
                    const auto result = ot::audio::tempo::analyzeNow(trackId, path, bpmStore);
                    progress->ok = result.analysis.ok && result.stored;
                    progress->bpm = result.analysis.tempo.bpm;
                    progress->error = ot::core::toWide(result.analysis.error);
                    asyncDispatcher->postCompletion(kAnalyseNowProgressMessage, std::move(progress));
                }
                auto finished = std::make_unique<AnalyseNowProgress>();
                finished->total = total;
                finished->completed = total;
                finished->finished = true;
                asyncDispatcher->postCompletion(kAnalyseNowProgressMessage, std::move(finished));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (const std::exception& ex) {
            state.analyseNowBusy = false;
            state.analyseNowStatus = ot::core::toWide(ex.what());
        }
    };
    if (options.screenshot.empty() && !options.perf && !options.benchUi && ot::app::qa::fixtureRoot().empty()) {
        ensureWave2bStoresLoaded(history.entries());
        ensureWave2cStoresLoaded(history.entries());
        startHomeShelvesFetch();
        startUpcomingReleasesFetch();
        {
            std::wstring heroTitle, heroArtist;
            bool needCover = false;
            if (!state.libraryHistory.empty()) {
                const auto& r = state.libraryHistory.front();
                if (r.coverSource.empty() && !r.track.empty()) { heroTitle = r.track; heroArtist = r.artist; needCover = true; }
            } else if (!state.likedTracks.empty()) {
                const auto& r = state.likedTracks.front();
                if (r.coverSource.empty() && !r.title.empty()) { heroTitle = r.title; heroArtist = r.artist; needCover = true; }
            }
            if (needCover) {
                const HWND parent = window.hwnd();
                asyncDispatcher->dispatch([asyncDispatcher, parent, heroTitle, heroArtist] {
                    auto completion = std::make_unique<HeroCoverCompletion>();
                    completion->title = heroTitle;
                    try {
                        std::string q = ot::core::toUtf8(heroTitle);
                        if (!heroArtist.empty()) q += " " + ot::core::toUtf8(heroArtist);
                        const auto res = ot::ytm::searchQuick(q, 3);
                        if (!res.tracks.empty()) {
                            completion->coverUrl = firstCatalogImageUrl(res.tracks.front().album.images);
                        }
                        if (completion->coverUrl.empty() && !res.albums.empty()) {
                            completion->coverUrl = firstCatalogImageUrl(res.albums.front().images);
                        }
                    } catch (...) {
                    }
                    if (!completion->coverUrl.empty())
                        asyncDispatcher->postCompletion(kHeroCoverResolvedMessage, std::move(completion));
                });
            }
        }
        if (state.route == ot::ui::Route::Search) startSearchMoodsFetch();
        if (state.route == ot::ui::Route::NewReleases) startNewReleasesFetch();
        if (state.route == ot::ui::Route::LocalFiles) startLocalFilesScan();
        if (state.route == ot::ui::Route::Podcasts && state.podcastDiscoverShows.empty()) {
            state.podcastChartsAutoLoaded = true;
            state.requestPodcastCharts = true;
        }
    }

    const auto accentRgbFromState = [&state]() -> uint32_t {
        const ot::gfx::Color c = (state.coverAccentAvailable && state.accentMode == 0) ? state.coverAccent
                                                                                         : state.theme.accent;
        auto byteVal = [](float f) -> uint32_t {
            return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(f * 255.0f)), 0, 255));
        };
        return (byteVal(c.r) << 16) | (byteVal(c.g) << 8) | byteVal(c.b);
    };

    std::unique_ptr<ot::winshell::WindowIcon> windowIcon;
    std::unique_ptr<ot::winshell::ThumbBar> thumbBar;
    std::unique_ptr<ot::winshell::Tray> tray;
    std::unique_ptr<ot::winshell::Smtc> smtc;
    std::unique_ptr<ot::winshell::SongNotifier> songNotifier;
    const UINT shellCommandMsg = ::RegisterWindowMessageW(ot::winshell::kCommandMessage);
    bool allowRealClose = false;
    int preMuteVolume = state.volumePercent > 0 ? state.volumePercent : 70;
    std::string lastNotifiedTrackKey;
    std::string lastSmtcThumbKey;
    std::optional<uint32_t> lastShellAccentRgb;
    std::wstring lastShellTrayTip;
    int lastShellThumbStateKey = -1;
    std::optional<ot::winshell::Progress> lastShellThumbProgress;
    std::string lastShellSmtcTrackKey;
    int lastShellSmtcPlaying = -1;
    int64_t lastShellSmtcTimelineSec = -1;
    int64_t lastShellSmtcDurationMs = -1;
    int lastShellSmtcNav = -1;
    int64_t lastShellSongPosSec = -1;
    int lastShellSongPlaying = -1;
    int lastShellSongLiked = -1;

    const auto syncShellIntegrations = [&](bool forceTrackRefresh) {
        const uint32_t accentRgb = accentRgbFromState();
        const bool accentUpdated = forceTrackRefresh || !lastShellAccentRgb || *lastShellAccentRgb != accentRgb;
        if (accentUpdated) {
            lastShellAccentRgb = accentRgb;
            if (windowIcon) windowIcon->apply(accentRgb);
            if (tray) tray->setAccent(accentRgb);
        }
        if (tray) {
            std::wstring tip = L"OmniTune";
            if (state.playbackActive && !state.nowPlayingTitle.empty()) {
                tip = state.nowPlayingTitle;
                if (!state.nowPlayingArtist.empty()) tip += L" \u2014 " + state.nowPlayingArtist;
            }
            if (forceTrackRefresh || tip != lastShellTrayTip) {
                lastShellTrayTip = tip;
                tray->setTooltip(tip);
            }
        }
        if (thumbBar) {
            const int thumbKey = (state.playbackActive ? 1 : 0) | (state.playbackPlaying ? 2 : 0) |
                                 (!state.queueRows.empty() ? 4 : 0);
            if (forceTrackRefresh || thumbKey != lastShellThumbStateKey) {
                lastShellThumbStateKey = thumbKey;
                thumbBar->setState({state.playbackActive, state.playbackPlaying, !state.queueRows.empty()});
            }
            ot::winshell::ProgressInput pin;
            pin.enabled = state.taskbarProgressEnabled;
            pin.hasTrack = state.playbackActive;
            pin.status = !state.playbackActive ? ot::winshell::PlayStatus::Idle
                         : state.playbackPlaying ? ot::winshell::PlayStatus::Playing
                                                 : ot::winshell::PlayStatus::Paused;
            pin.positionMs = state.playbackPositionMs;
            pin.durationMs = state.playbackDurationMs;
            const auto progress = ot::winshell::progressFor(pin);
            if (forceTrackRefresh || !lastShellThumbProgress || *lastShellThumbProgress != progress) {
                lastShellThumbProgress = progress;
                thumbBar->setProgress(progress);
            }
        }
        const std::string trackKey = state.currentTrackId + "|" + state.currentTrackPath;
        const bool trackChanged = forceTrackRefresh || (trackKey != lastNotifiedTrackKey);
        if (smtc && smtc->ready()) {
            if (!state.playbackActive) {
                if (forceTrackRefresh || !lastShellSmtcTrackKey.empty() || lastShellSmtcPlaying != 0) {
                    smtc->clear();
                    lastSmtcThumbKey.clear();
                    lastShellSmtcTrackKey.clear();
                    lastShellSmtcPlaying = 0;
                    lastShellSmtcTimelineSec = -1;
                    lastShellSmtcDurationMs = -1;
                    lastShellSmtcNav = -1;
                }
            } else {
                const std::string smtcId = !state.currentTrackId.empty() ? state.currentTrackId : state.currentTrackPath;
                const std::string metaKey = smtcId + "|" + ot::core::toUtf8(state.nowPlayingCoverSource);
                if (forceTrackRefresh || metaKey != lastShellSmtcTrackKey) {
                    ot::winshell::Smtc::TrackMetadata meta;
                    meta.id = smtcId;
                    meta.title = ot::core::toUtf8(state.nowPlayingTitle);
                    meta.artist = ot::core::toUtf8(state.nowPlayingArtist);
                    meta.album = ot::core::toUtf8(state.nowPlayingAlbum);
                    meta.coverSource = ot::core::toUtf8(state.nowPlayingCoverSource);
                    smtc->setTrack(meta);
                    lastShellSmtcTrackKey = metaKey;
                    if (!state.nowPlayingCoverSource.empty() && lastSmtcThumbKey != meta.coverSource) {
                        if (const auto png = ot::winshell::squareCoverPng(state.nowPlayingCoverSource, 256);
                            !png.empty()) {
                            smtc->setThumbnailPng(meta.id, png);
                            lastSmtcThumbKey = meta.coverSource;
                        }
                    }
                }
                const int playingInt = state.playbackPlaying ? 1 : 0;
                if (forceTrackRefresh || playingInt != lastShellSmtcPlaying) {
                    lastShellSmtcPlaying = playingInt;
                    smtc->setPlaying(state.playbackPlaying);
                }
                const int64_t posSec = state.playbackPositionMs / 1000;
                if (forceTrackRefresh || posSec != lastShellSmtcTimelineSec ||
                    state.playbackDurationMs != lastShellSmtcDurationMs) {
                    lastShellSmtcTimelineSec = posSec;
                    lastShellSmtcDurationMs = state.playbackDurationMs;
                    smtc->setTimeline(state.playbackPositionMs, state.playbackDurationMs);
                }
                const int navFlag = !state.queueRows.empty() ? 1 : 0;
                if (forceTrackRefresh || navFlag != lastShellSmtcNav) {
                    lastShellSmtcNav = navFlag;
                    smtc->setNavigation(!state.queueRows.empty(), !state.queueRows.empty());
                }
            }
        }
        if (songNotifier) {
            const int64_t posSec = state.playbackActive ? (state.playbackPositionMs / 1000) : -1;
            const int playingInt = state.playbackActive && state.playbackPlaying ? 1 : 0;
            const int likedInt = state.playbackActive && state.currentTrackLiked ? 1 : 0;
            const bool songNeedsUpdate = trackChanged || posSec != lastShellSongPosSec ||
                                         playingInt != lastShellSongPlaying || likedInt != lastShellSongLiked;
            if (songNeedsUpdate) {
                lastShellSongPosSec = posSec;
                lastShellSongPlaying = playingInt;
                lastShellSongLiked = likedInt;
                ot::winshell::SongNotifier::TrackInfo info;
                info.id = !state.currentTrackId.empty() ? state.currentTrackId : state.currentTrackPath;
                info.title = state.nowPlayingTitle;
                info.artist = state.nowPlayingArtist;
                info.album = state.nowPlayingAlbum;
                info.coverSource = state.nowPlayingCoverSource;
                info.playing = state.playbackPlaying;
                info.canLike = !state.currentTrackPath.empty();
                info.liked = state.currentTrackLiked;
                info.positionMs = state.playbackPositionMs;
                info.durationMs = state.playbackDurationMs;
                if (trackChanged && state.playbackActive && !state.playbackIsRadio && !info.id.empty()) {
                    lastNotifiedTrackKey = trackKey;
                    songNotifier->onTrackChanged(info);
                } else {
                    if (!state.playbackActive) lastNotifiedTrackKey.clear();
                    songNotifier->updateActiveTrack(info);
                }
            }
        } else {
            lastNotifiedTrackKey = trackKey;
        }
        if (remoteController && (forceTrackRefresh || trackChanged || state.playbackPlaying))
            remoteController->publishPlayback(state, queueStore);
        if (socialPodcastController && trackChanged && state.playbackActive && !state.playbackIsRadio) {
            socialPodcastController->onLocalTrackStarted(state);
        }
        // Wave 8B: Live Scrobbling (Now Playing + 50%/4m scrobble) & Discord Rich Presence.
        if (ot::app::qa::fixtureRoot().empty() &&
            (settings.flag("lastfmEnabled") || settings.flag("listenBrainzEnabled") || settings.flag("discordEnabled"))) {
            ensureWave2dStoresLoaded();
            const bool isPriv = ot::core::privsession::active() || state.privateSessionActive;
            if ((state.lastfmEnabled || state.listenBrainzEnabled) && !isPriv &&
                state.playbackActive && !state.playbackIsRadio && !state.nowPlayingTitle.empty()) {
                if (trackKey != lastNowPlayingTrackKey) {
                    lastNowPlayingTrackKey = trackKey;
                    lastScrobbledTrackKey.clear();
                    activeTrackStartedUnix = ot::core::nowUnixSeconds();
                    if (state.playbackPlaying) {
                        ot::core::ScrobbleTrack st;
                        st.title = ot::core::toUtf8(state.nowPlayingTitle);
                        st.artist = ot::core::toUtf8(state.nowPlayingArtist);
                        st.album = ot::core::toUtf8(state.nowPlayingAlbum);
                        st.durationMs = state.playbackDurationMs;
                        st.startedAtUnix = activeTrackStartedUnix;
                        asyncDispatcher->dispatch([asyncDispatcher, scrobbler, wave4Async, st = std::move(st)] {
                            if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                            scrobbler->updateNowPlaying(st, ot::core::privsession::active());
                        });
                    }
                }
                if (trackKey != lastScrobbledTrackKey &&
                    ot::core::isScrobbleEligible(state.playbackDurationMs, state.playbackPositionMs)) {
                    lastScrobbledTrackKey = trackKey;
                    ot::core::ScrobbleTrack st;
                    st.title = ot::core::toUtf8(state.nowPlayingTitle);
                    st.artist = ot::core::toUtf8(state.nowPlayingArtist);
                    st.album = ot::core::toUtf8(state.nowPlayingAlbum);
                    st.durationMs = state.playbackDurationMs;
                    st.playedMs = state.playbackPositionMs;
                    st.startedAtUnix = activeTrackStartedUnix > 0 ? activeTrackStartedUnix : ot::core::nowUnixSeconds();
                    asyncDispatcher->dispatch([asyncDispatcher, scrobbler, wave4Async, st = std::move(st)] {
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        scrobbler->scrobble(st, ot::core::privsession::active());
                    });
                }
            }
            if (state.discordEnabled) {
                const int playingInt = state.playbackActive && state.playbackPlaying ? 1 : 0;
                const int64_t posSec = state.playbackPositionMs / 1000;
                const bool seekJump = (lastDiscordPosSec >= 0 && std::llabs(posSec - lastDiscordPosSec) > 4);
                if (forceTrackRefresh || trackKey != lastDiscordTrackKey || playingInt != lastDiscordPlaying || seekJump) {
                    lastDiscordTrackKey = trackKey;
                    lastDiscordPlaying = playingInt;
                    lastDiscordPosSec = posSec;
                    if (!state.playbackActive || isPriv || state.nowPlayingTitle.empty()) {
                        asyncDispatcher->dispatch([asyncDispatcher, discordRpc, wave4Async] {
                            if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                            discordRpc->clearPresence();
                        });
                    } else {
                        ot::core::DiscordPresence dp;
                        dp.title = ot::core::toUtf8(state.nowPlayingTitle);
                        dp.artist = ot::core::toUtf8(state.nowPlayingArtist);
                        dp.album = ot::core::toUtf8(state.nowPlayingAlbum);
                        dp.playing = state.playbackPlaying;
                        dp.positionMs = state.playbackPositionMs;
                        dp.durationMs = state.playbackDurationMs;
                        dp.nowUnixSec = ot::core::nowUnixSeconds();
                        asyncDispatcher->dispatch([asyncDispatcher, discordRpc, wave4Async, dp = std::move(dp), isPriv] {
                            if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                            discordRpc->updatePresence(dp, isPriv);
                        });
                    }
                }
            }
        }
    };

    const auto pollRadioPlaybackStart = [&]() {
        if (!pendingRadioStation || !playback) return false;
        const auto snapshot = playback->snapshot();
        if (snapshot.starting) return false;

        const auto station = *pendingRadioStation;
        pendingRadioStation.reset();
        if (snapshot.active && snapshot.radio && snapshot.trackId == "radio:" + station.id) {
            state.radioSearchStatus = L"Playing " + station.name + L".";
            if (!ot::core::privsession::active()) {
                auto& recent = state.radioRecent;
                recent.erase(std::remove_if(recent.begin(), recent.end(), [&](const auto& item) {
                                 return item.id == station.id;
                             }), recent.end());
                recent.insert(recent.begin(), station);
                if (recent.size() > 50) recent.resize(50);
                if (!saveRadioState(appPaths.radio, state)) state.radioSearchStatus += L" Could not save recent stations.";
            }
            ot::ui::pushToast(state, state.radioSearchStatus.find(L"Could not") == std::wstring::npos
                                          ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                              state.radioSearchStatus, ot::core::nowUnixMs());
        } else if (!snapshot.error.empty()) {
            state.radioSearchStatus = L"Could not play " + station.name + L". " + ot::core::toWide(snapshot.error);
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.radioSearchStatus,
                              ot::core::nowUnixMs());
        }
        return true;
    };

    const auto playQueueOrderSlot = [&](int orderIndex, bool userInitiated, bool bypassCache = false,
                                        int64_t startMs = 0) -> bool {
        if (window.hwnd()) ::KillTimer(window.hwnd(), kErrorAdvanceTimer);
        if (!playback) return false;
        auto& q = queueStore.activeQueue();
        if (orderIndex < 0 || orderIndex >= static_cast<int>(q.order.size())) return false;
        const int itemIdx = q.order[static_cast<std::size_t>(orderIndex)];
        if (itemIdx < 0 || itemIdx >= static_cast<int>(q.items.size())) return false;
        const auto& qi = q.items[static_cast<std::size_t>(itemIdx)];

        std::error_code ec;
        const bool localOk = qi.isLocallyPlayable() && fs::exists(fs::path(ot::core::toWide(qi.localPath)), ec);
        if (!localOk && qi.videoId.empty() && qi.name.empty() && qi.id.empty()) return false;

        if (userInitiated) {
            playbackFailStreak = 0;
            sameTrackRetries = 0;
        }
        q.currentOrderIndex = orderIndex;
        queueStore.save(appPaths.queues);
        syncQueueUi(state, queueStore);
        pendingRadioStation.reset();
        playback->setEqualizer(makeEqSettings());
        playback->setSpeech(makeSpeechSettings());
        if (autoEqCatalog) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());

        std::string playbackError;
        bool started = false;
        if (localOk) {
            playback->setPlaybackSpeed(state.musicSpeed);
            playback->setLoudnessSettings(state.normalizeVolume, state.loudnessTarget);
            started = playback->playFile(fs::path(ot::core::toWide(qi.localPath)), qi.name, qi.artist, qi.durationMs,
                                         ot::core::toWide(settings.text("outputDeviceId")),
                                         settings.exclusiveAudio(), settings.volume(), &playbackError);
            if (started && startMs > 0) playback->seekMs(startMs);
        } else {
            ot::audio::CloudTrackRequest req;
            req.trackId = qi.id.empty() && !qi.videoId.empty() ? ("yt:" + qi.videoId) : qi.id;
            req.videoId = qi.videoId;
            req.title = qi.name;
            req.artist = qi.artist;
            req.album = qi.album;
            req.coverSource = ot::core::toWide(qi.coverUrl);
            req.durationHintMs = qi.durationMs > 0 ? qi.durationMs : -1;
            req.startMs = startMs;
            req.highQuality = (state.audioQualityTier != 1);
            req.allowWebm = allowWebmSession;
            req.bypassCache = bypassCache;
            req.autoplay = true;
            req.normalizeVolume = state.normalizeVolume;
            req.loudnessTarget = state.loudnessTarget;
            playback->setPlaybackSpeed(state.musicSpeed);
            started = playback->playCloudTrack(std::move(req), ot::core::toWide(settings.text("outputDeviceId")),
                                               settings.exclusiveAudio(), settings.volume(), &playbackError);
        }
        activePlaybackGen = playback->generation();
        if (!playbackError.empty()) state.playbackError = ot::core::toWide(playbackError);
        refreshPlaybackState(state, *playback, likedTracks);
        syncShellIntegrations(true);
        return started;
    };

    const auto advanceQueue = [&](int delta, bool userInitiated = true) -> bool {
        auto& q = queueStore.activeQueue();
        if (q.order.empty()) return false;
        const int count = static_cast<int>(q.order.size());
        if (!userInitiated && delta > 0 && q.repeat == "One" && q.currentOrderIndex >= 0 &&
            q.currentOrderIndex < count) {
            return playQueueOrderSlot(q.currentOrderIndex, false, false, 0);
        }
        if (delta == -1 && userInitiated && playback) {
            const auto snap = playback->snapshot();
            if (!snap.radio && snap.active && !snap.starting && snap.positionMs > 3000) {
                playback->seekMs(0);
                refreshPlaybackState(state, *playback, likedTracks);
                return true;
            }
        }
        int nextOrderIdx = q.currentOrderIndex;
        if (nextOrderIdx < 0 || nextOrderIdx >= count) {
            nextOrderIdx = delta > 0 ? 0 : count - 1;
        } else {
            const int candidate = nextOrderIdx + delta;
            if (!userInitiated && delta > 0 && candidate >= count && q.repeat == "Off") {
                bool refilled = false;
                if (state.endlessPlayback) {
                    std::unordered_set<std::string> seenIds;
                    for (const auto& existing : q.items) {
                        if (!existing.id.empty()) seenIds.insert(existing.id);
                    }
                    int added = 0;
                    auto tryAddTrack = [&](const ot::core::QueueItem& qi) {
                        if (added >= 5) return;
                        if (qi.id.empty() && qi.videoId.empty() && qi.localPath.empty()) return;
                        if (!qi.id.empty() && seenIds.count(qi.id)) return;
                        if (!blacklistStore.empty() &&
                            blacklistStore.isBlocked(qi.id, qi.name, "", qi.artist, qi.durationMs)) {
                            return;
                        }
                        if (!qi.id.empty()) seenIds.insert(qi.id);
                        const int newIdx = static_cast<int>(q.items.size());
                        q.items.push_back(qi);
                        q.order.push_back(newIdx);
                        ++added;
                    };
                    for (const auto& lt : likedTracks.tracks()) {
                        ot::core::QueueItem qi;
                        qi.id = lt.id;
                        qi.videoId = lt.videoId;
                        qi.name = lt.title;
                        qi.artist = lt.artist;
                        qi.album = lt.album;
                        qi.durationMs = static_cast<int>(lt.durationMs);
                        tryAddTrack(qi);
                    }
                    if (added > 0) {
                        nextOrderIdx = count;
                        refilled = true;
                        queueStore.save(appPaths.queues);
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                          L"Endless playback — queued " + std::to_wstring(added) + L" more tracks",
                                          ot::core::nowUnixMs());
                    }
                }
                if (!refilled) {
                    if (playback) {
                        playback->stop();
                        refreshPlaybackState(state, *playback, likedTracks);
                        syncShellIntegrations(false);
                    }
                    return false;
                }
            } else {
                nextOrderIdx = (candidate % count + count) % count;
            }
        }
        if (state.tasteModel && !ot::core::privsession::active() && playback && !state.nowPlayingTitle.empty()) {
            const auto snap = playback->snapshot();
            const bool isSkip = userInitiated && delta > 0 && snap.durationMs > 15000 && snap.positionMs * 10 < snap.durationMs * 3;
            const bool isComplete = !userInitiated || (snap.durationMs > 0 && snap.positionMs * 10 >= snap.durationMs * 6);
            if (isSkip || isComplete) {
                tasteModel.record(ot::core::toUtf8(state.nowPlayingTitle), ot::core::toUtf8(state.nowPlayingArtist),
                                  isSkip ? ot::core::TasteOutcome::Skip : ot::core::TasteOutcome::Complete);
                tasteModel.save(tastePath);
            }
        }
        // Wave 8B: Interleave TasteModel recommendation every 3rd advance when Smart Shuffle is enabled.
        if (delta > 0 && q.shuffle && state.smartShuffle && (++smartShuffleAdvanceCount % 3 == 0)) {
            std::unordered_set<std::string> inQueue;
            for (const auto& existing : q.items) {
                if (!existing.id.empty()) inQueue.insert(existing.id);
            }
            float bestScore = -1.0f;
            std::optional<ot::core::QueueItem> bestPick;
            std::tm localTm{};
            const std::time_t nowT = std::time(nullptr);
            const int localHour = (localtime_s(&localTm, &nowT) == 0) ? localTm.tm_hour : -1;
            const auto consider = [&](const std::string& id, const std::string& vid, const std::wstring& title,
                                      const std::wstring& artist, const std::wstring& album,
                                      const std::wstring& localPath, int64_t durationMs, bool isLiked) {
                if (id.empty() || inQueue.count(id)) return;
                const std::string tUtf8 = ot::core::toUtf8(title);
                const std::string aUtf8 = ot::core::toUtf8(artist);
                if (!blacklistStore.empty() &&
                    blacklistStore.isBlocked(id, tUtf8, "", aUtf8, static_cast<int>(durationMs))) return;
                const auto sc = tasteModel.scoreCandidate(tUtf8, aUtf8, localHour, ot::core::nowUnixSeconds(), isLiked);
                if (sc.score > bestScore) {
                    bestScore = sc.score;
                    ot::core::QueueItem qi;
                    qi.id = id;
                    qi.videoId = vid;
                    qi.name = tUtf8;
                    qi.artist = aUtf8;
                    qi.album = ot::core::toUtf8(album);
                    qi.localPath = ot::core::toUtf8(localPath);
                    qi.durationMs = static_cast<int>(durationMs);
                    bestPick = std::move(qi);
                }
            };
            for (const auto& d : state.daylistTracks) {
                std::string vid = d.id.rfind("yt:", 0) == 0 ? d.id.substr(3) : std::string{};
                consider(d.id, vid, d.title, d.artist, d.album, d.localPath, d.durationMs, false);
            }
            for (const auto& l : state.likedTracks) {
                std::string vid = l.id.rfind("yt:", 0) == 0 ? l.id.substr(3) : std::string{};
                consider(l.id, vid, l.title, l.artist, l.album, l.localPath, l.durationMs, true);
            }
            if (bestPick) {
                const int newItemIdx = static_cast<int>(q.items.size());
                q.items.push_back(std::move(*bestPick));
                const int insertAt = std::clamp(q.currentOrderIndex + 1, 0, static_cast<int>(q.order.size()));
                q.order.insert(q.order.begin() + insertAt, newItemIdx);
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                if (playQueueOrderSlot(insertAt, userInitiated)) return true;
            }
        }
        for (int tried = 0; tried < count; ++tried) {
            const int slotIdx = ((nextOrderIdx + (delta >= 0 ? tried : -tried)) % count + count) % count;
            const int itemIdx = q.order[static_cast<std::size_t>(slotIdx)];
            if (itemIdx >= 0 && itemIdx < static_cast<int>(q.items.size())) {
                const auto& cand = q.items[static_cast<std::size_t>(itemIdx)];
                if (!blacklistStore.empty() &&
                    blacklistStore.isBlocked(cand.id, cand.name, "", cand.artist, cand.durationMs)) {
                    continue;
                }
            }
            if (playQueueOrderSlot(slotIdx, userInitiated)) return true;
        }
        return false;
    };

    const auto playImmediateItem = [&](ot::core::QueueItem qi) -> bool {
        if (qi.localPath.empty() && qi.videoId.empty() && qi.name.empty() && qi.id.empty()) return false;
        state.playbackIsAudiobook = false;
        auto& q = queueStore.activeQueue();
        int targetOrderIdx = -1;
        for (int oi = 0; oi < static_cast<int>(q.order.size()); ++oi) {
            const int itemIdx = q.order[static_cast<std::size_t>(oi)];
            if (itemIdx < 0 || itemIdx >= static_cast<int>(q.items.size())) continue;
            const auto& existing = q.items[static_cast<std::size_t>(itemIdx)];
            const bool sameVideo = !qi.videoId.empty() && existing.videoId == qi.videoId;
            const bool sameLocal = !qi.localPath.empty() && existing.localPath == qi.localPath;
            const bool sameId = !qi.id.empty() && existing.id == qi.id && existing.name == qi.name;
            if (sameVideo || sameLocal || sameId) {
                targetOrderIdx = oi;
                break;
            }
        }
        if (targetOrderIdx < 0) {
            const int newItemIdx = static_cast<int>(q.items.size());
            q.items.push_back(std::move(qi));
            if (q.currentOrderIndex >= 0 && q.currentOrderIndex < static_cast<int>(q.order.size())) {
                targetOrderIdx = q.currentOrderIndex + 1;
                q.order.insert(q.order.begin() + targetOrderIdx, newItemIdx);
            } else {
                targetOrderIdx = static_cast<int>(q.order.size());
                q.order.push_back(newItemIdx);
            }
        }
        return playQueueOrderSlot(targetOrderIdx, true);
    };

    const auto startIdlePlayback = [&]() -> bool {
        auto& q = queueStore.activeQueue();
        if (!q.order.empty()) {
            const int count = static_cast<int>(q.order.size());
            const int slot = (q.currentOrderIndex >= 0 && q.currentOrderIndex < count) ? q.currentOrderIndex : 0;
            if (playQueueOrderSlot(slot, true)) return true;
            return advanceQueue(1, true);
        }
        auto playUiRow = [&](std::string id, std::string vid, std::wstring title, std::wstring artist,
                             std::wstring album, std::wstring localPath, std::wstring coverSource, int64_t durationMs) {
            ot::core::QueueItem qi;
            qi.id = std::move(id);
            qi.videoId = std::move(vid);
            qi.name = ot::core::toUtf8(title);
            qi.artist = ot::core::toUtf8(artist);
            qi.album = ot::core::toUtf8(album);
            qi.localPath = ot::core::toUtf8(localPath);
            qi.coverUrl = ot::core::toUtf8(coverSource);
            qi.durationMs = static_cast<int>(std::clamp<int64_t>(durationMs, 0, (std::numeric_limits<int>::max)()));
            return playImmediateItem(std::move(qi));
        };
        if (!state.libraryHistory.empty()) {
            const auto& item = state.libraryHistory.front();
            return playUiRow(item.id, "", item.track, item.artist, item.album, item.localPath, item.coverSource,
                             item.durationMs);
        }
        if (!state.likedTracks.empty()) {
            const auto& item = state.likedTracks.front();
            return playUiRow(item.id, "", item.title, item.artist, item.album, item.localPath, item.coverSource,
                             item.durationMs);
        }
        for (const auto& shelf : state.homeShelves) {
            for (const auto& card : shelf.items) {
                if (card.isLocal() || card.kind == "song" || card.kind == "video") {
                    const std::string vid = !card.id.empty() ? card.id : card.browseId;
                    const std::string tid = !vid.empty() ? ("yt:" + vid) : std::string();
                    return playUiRow(tid, vid, card.title, card.subtitle, L"", card.localPath, card.coverSource,
                                     card.durationMs);
                }
            }
        }
        return false;
    };

    const auto advanceAfterError = [&] {
        auto& q = queueStore.activeQueue();
        const int count = static_cast<int>(q.order.size());
        constexpr int kMaxAutoErrorSkips = 3;
        const int maxSkips = (std::min)(count, kMaxAutoErrorSkips);
        if (count <= 1) {
            playbackFailStreak = 0;
            if (playback) {
                playback->stop();
                refreshPlaybackState(state, *playback, likedTracks);
            }
            return;
        }
        ++playbackFailStreak;
        if (playbackFailStreak >= maxSkips) {
            playbackFailStreak = 0;
            if (playback) {
                playback->stop();
                refreshPlaybackState(state, *playback, likedTracks);
            }
            ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                              count <= kMaxAutoErrorSkips
                                  ? ot::core::trW(L"No playable track found in queue.")
                                  : ot::core::trW(L"Playback stopped after repeated track errors."),
                              ot::core::nowUnixMs());
            return;
        }
        if (q.repeat == "Off" && q.currentOrderIndex + 1 >= count) {
            playbackFailStreak = 0;
            if (playback) {
                playback->stop();
                refreshPlaybackState(state, *playback, likedTracks);
            }
            return;
        }
        const int nextSlot = (q.currentOrderIndex + 1) % count;
        playQueueOrderSlot(nextSlot, /*userInitiated=*/false);
    };

    const auto pollPlaybackTransitions = [&]() -> bool {
        if (!playback) return false;
        const auto snap = playback->snapshot();
        if (snap.generation != activePlaybackGen || snap.radio || snap.starting) return false;

        if (snap.playing && !snap.failed) {
            playbackFailStreak = 0;
            sameTrackRetries = 0;
            return false;
        }

        if (snap.ended && lastEndedPlaybackGen != snap.generation) {
            lastEndedPlaybackGen = snap.generation;
            playbackFailStreak = 0;
            sameTrackRetries = 0;
            if (sleepTimer.mode() == ot::core::SleepTimerMode::EndOfTrack) {
                sleepTimer.cancel();
                state.sleepTimerActive = false;
                state.sleepTimerEndOfTrack = false;
                state.sleepTimerLabel.clear();
                playback->setFadeOutGain(1.0f);
                playback->pause();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Sleep timer: stopped at end of track."),
                                  ot::core::nowUnixMs());
                return true;
            }
            ot::core::Log::info("Playback", "track ended vid=" + snap.videoId + ", advancing queue");
            advanceQueue(1, /*userInitiated=*/false);
            return true;
        }

        if (snap.failed && lastFailedPlaybackGen != snap.generation) {
            lastFailedPlaybackGen = snap.generation;
            auto& q = queueStore.activeQueue();
            const int slotIdx = q.currentOrderIndex;
            ot::core::Log::warn("Playback",
                                "track failed gen=" + std::to_string(snap.generation) + " vid=" + snap.videoId +
                                    " kind=" + std::to_string(static_cast<int>(snap.errorKind)) +
                                    " cache=" + (snap.fromCache ? "1" : "0") +
                                    " streak=" + std::to_string(playbackFailStreak) + " err=" + snap.error);
            if (snap.errorKind == ot::audio::EngineErrorKind::Device) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                  snap.error.empty() ? ot::core::trW(L"Audio output device unavailable.")
                                                     : ot::core::toWide(snap.error),
                                  ot::core::nowUnixMs());
                return true;
            }
            if (snap.errorKind == ot::audio::EngineErrorKind::UnsupportedFormat && snap.fromCache && slotIdx >= 0) {
                if (downloadCache && !snap.videoId.empty()) downloadCache->removeAny(snap.videoId);
                if (streamResolver && !snap.videoId.empty()) streamResolver->forgetStream(snap.videoId);
                if (sameTrackRetries == 0) {
                    ++sameTrackRetries;
                    playQueueOrderSlot(slotIdx, false, true, snap.positionMs);
                    return true;
                }
            }
            if (snap.errorKind == ot::audio::EngineErrorKind::UnsupportedFormat && allowWebmSession &&
                snap.streamIsWebm && !snap.fromCache && slotIdx >= 0) {
                allowWebmSession = false;
                playQueueOrderSlot(slotIdx, false, true, snap.positionMs);
                return true;
            }
            if (snap.errorKind == ot::audio::EngineErrorKind::Network && sameTrackRetries < 2 && slotIdx >= 0) {
                ++sameTrackRetries;
                playQueueOrderSlot(slotIdx, false, true, snap.positionMs);
                return true;
            }
            const std::wstring trackTitle = ot::core::toWide(snap.title);
            const std::wstring errDetail = snap.error.empty() ? L"Playback failed" : ot::core::toWide(snap.error);
            const std::wstring msg =
                trackTitle.empty() ? errDetail : (L"Couldn't play \"" + trackTitle + L"\": " + errDetail);
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, msg, ot::core::nowUnixMs());
            const int count = static_cast<int>(q.order.size());
            constexpr int kMaxAutoErrorSkips = 3;
            const int maxSkips = (std::min)(count, kMaxAutoErrorSkips);
            const bool canAdvance =
                count > 1 && playbackFailStreak + 1 < maxSkips && !(q.repeat == "Off" && slotIdx + 1 >= count);
            if (canAdvance && window.hwnd()) {
                pendingErrorAdvanceGen = snap.generation;
                ::SetTimer(window.hwnd(), kErrorAdvanceTimer, 1500, nullptr);
            } else {
                playbackFailStreak = 0;
            }
            return true;
        }
        return false;
    };

    const auto makeSocialPlaybackActions = [&]() -> ot::app::SocialPlaybackActions {
        ot::app::SocialPlaybackActions act;
        act.playLocalFile = [&](const fs::path& file, std::string_view title, std::string_view artist,
                                int64_t durationMs, int64_t startMs, std::string_view trackId) -> bool {
            if (!playback) return false;
            pendingRadioStation.reset();
            std::string playbackError;
            playback->setEqualizer(makeEqSettings());
            playback->setSpeech(makeSpeechSettings());
            if (autoEqCatalog) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
            const bool ok = playback->playFile(
                file, std::string(title), std::string(artist), durationMs,
                ot::core::toWide(settings.text("outputDeviceId")), settings.exclusiveAudio(),
                settings.volume(), &playbackError);
            state.playbackError = ot::core::toWide(playbackError);
            if (ok && !trackId.empty()) {
                state.currentTrackPath = ot::core::toUtf8(file.wstring());
                state.currentTrackId = std::string(trackId);
            }
            if (ok && startMs > 0) playback->seekMs(startMs);
            refreshPlaybackState(state, *playback, likedTracks);
            syncShellIntegrations(true);
            return ok;
        };
        act.pauseLocal = [&] {
            if (playback) {
                playback->pause();
                refreshPlaybackState(state, *playback, likedTracks);
            }
        };
        act.toggleLocal = [&] {
            if (playback && state.playbackActive) {
                playback->toggle();
                refreshPlaybackState(state, *playback, likedTracks);
            }
        };
        act.seekLocal = [&](int64_t ms) {
            if (playback && state.playbackActive) {
                playback->seekMs(ms);
                refreshPlaybackState(state, *playback, likedTracks);
            }
        };
        act.advanceQueue = [&] { advanceQueue(1); };
        act.enqueueTrack = [&](const ot::catalog::Track& t) {
            ot::core::QueueItem qi;
            qi.id = t.id;
            qi.videoId = t.videoId;
            qi.name = t.name;
            qi.artist = t.artistLine();
            qi.album = t.album.name;
            qi.localPath = t.localPath;
            qi.coverUrl = t.album.images.empty() ? std::string{} : t.album.images.front().url;
            qi.durationMs = t.durationMs;
            queueStore.enqueue(std::move(qi));
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            return true;
        };
        act.applyJamRemoteState = [&](const ot::catalog::Track* current,
                                      const std::vector<ot::catalog::Track>& queue, int64_t posMs,
                                      bool playing) -> bool {
            auto& q = queueStore.activeQueue();
            q.items.clear();
            q.order.clear();
            auto pushTrack = [&](const ot::catalog::Track& t) {
                ot::core::QueueItem qi;
                qi.id = t.id;
                qi.videoId = t.videoId;
                qi.name = t.name;
                qi.artist = t.artistLine();
                qi.album = t.album.name;
                qi.localPath = t.localPath;
                qi.coverUrl = t.album.images.empty() ? std::string{} : t.album.images.front().url;
                qi.durationMs = t.durationMs;
                q.items.push_back(std::move(qi));
                q.order.push_back(static_cast<int>(q.items.size()) - 1);
            };
            if (current) pushTrack(*current);
            for (const auto& t : queue) pushTrack(t);
            q.currentOrderIndex = current ? 0 : -1;
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            if (current && current->isLocallyPlayable() && playback) {
                if (state.currentTrackPath != current->localPath) {
                    pendingRadioStation.reset();
                    std::string err;
                    playback->playFile(fs::path(ot::core::toWide(current->localPath)), current->name,
                                       current->artistLine(), current->durationMs,
                                       ot::core::toWide(settings.text("outputDeviceId")),
                                       settings.exclusiveAudio(), settings.volume(), &err);
                }
                if (posMs > 0) playback->seekMs(posMs);
                const auto snap = playback->snapshot();
                if (snap.active && snap.playing != playing) playback->toggle();
                refreshPlaybackState(state, *playback, likedTracks);
            } else if (!playing && playback && state.playbackPlaying) {
                playback->pause();
                refreshPlaybackState(state, *playback, likedTracks);
            }
            syncShellIntegrations(false);
            return true;
        };
        act.replaceQueueAndPlayFirst = [&](std::vector<ot::catalog::Track> tracks) -> bool {
            if (tracks.empty()) return false;
            auto& q = queueStore.activeQueue();
            q.items.clear();
            q.order.clear();
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                const auto& t = tracks[i];
                ot::core::QueueItem qi;
                qi.id = t.id;
                qi.videoId = t.videoId;
                qi.name = t.name;
                qi.artist = t.artistLine();
                qi.album = t.album.name;
                qi.localPath = t.localPath;
                qi.coverUrl = t.album.images.empty() ? std::string{} : t.album.images.front().url;
                qi.durationMs = t.durationMs;
                q.items.push_back(std::move(qi));
                q.order.push_back(static_cast<int>(i));
            }
            q.currentOrderIndex = 0;
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            const auto& first = q.items.front();
            if (first.isLocallyPlayable() && playback) {
                pendingRadioStation.reset();
                std::string err;
                playback->playFile(fs::path(ot::core::toWide(first.localPath)), first.name, first.artist,
                                   first.durationMs, ot::core::toWide(settings.text("outputDeviceId")),
                                   settings.exclusiveAudio(), settings.volume(), &err);
                refreshPlaybackState(state, *playback, likedTracks);
                syncShellIntegrations(true);
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  ot::core::trW(L"Blend mix loaded into Queue ({} tracks).",
                                                {std::to_wstring(q.items.size())}),
                                  ot::core::nowUnixMs());
            }
            return true;
        };
        return act;
    };

    const auto restoreMainWindow = [&] {
        ::ShowWindow(window.hwnd(), SW_RESTORE);
        ::ShowWindow(window.hwnd(), SW_SHOW);
        ::SetForegroundWindow(window.hwnd());
    };
    const auto isSafeAutoEqPagePath = [](std::string_view path) {
        if (path.empty() || path.size() > 2048 || path.front() == '/' || path.back() == '/' ||
            path.find("..") != std::string_view::npos || path.find('\\') != std::string_view::npos ||
            path.find(':') != std::string_view::npos || path.find("//") != std::string_view::npos)
            return false;
        const auto isHex = [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        };
        for (std::size_t i = 0; i < path.size(); ++i) {
            const char c = path[i];
            const bool alphanumeric = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                      (c >= '0' && c <= '9');
            if (alphanumeric || c == '/' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')') continue;
            if (c == '%' && i + 2 < path.size() && isHex(path[i + 1]) && isHex(path[i + 2])) {
                i += 2;
                continue;
            }
            return false;
        }
        return true;
    };
    const auto refreshAutoEqProfileView = [&] {
        if (!autoEqCatalog) return;
        const std::string deviceId = ot::core::toUtf8(state.outputDeviceId);
        const std::string binding = autoEqCatalog->boundProfileForDevice(deviceId);
        if (binding.empty()) {
            state.autoEqActiveProfile.clear();
            state.autoEqActiveProfilePath.clear();
            state.autoEqResponseDb.clear();
            state.autoEqFilterCount = 0;
            state.autoEqPreampDb = 0.0f;
            return;
        }
        state.autoEqActiveProfilePath = isSafeAutoEqPagePath(binding) && binding.find('/') != std::string::npos
                                            ? binding
                                            : std::string{};
        std::string label = binding;
        if (const std::size_t slash = label.find_last_of('/'); slash != std::string::npos) label.erase(0, slash + 1);
        for (std::size_t pos = 0; (pos = label.find("%20", pos)) != std::string::npos; pos += 1)
            label.replace(pos, 3, " ");
        constexpr std::string_view suffix = " ParametricEQ.txt";
        if (label.ends_with(suffix)) label.resize(label.size() - suffix.size());
        state.autoEqActiveProfile = ot::core::toWide(label);

        const auto profile = autoEqCatalog->profileForDevice(deviceId);
        state.autoEqResponseDb.clear();
        if (!profile) {
            state.autoEqFilterCount = 0;
            state.autoEqPreampDb = 0.0f;
            return;
        }
        state.autoEqFilterCount = static_cast<int>(profile->filters.size());
        state.autoEqPreampDb = static_cast<float>(profile->preampDb);
        const auto curve = ot::audio::peqResponseCurve(*profile, 48'000.0, 24);
        state.autoEqResponseDb.reserve(curve.size());
        for (const auto& point : curve) state.autoEqResponseDb.push_back(static_cast<float>(point.gainDb));
    };
    refreshAutoEqProfileView();
    if (playback && autoEqCatalog) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
    bool searchRouteActive = catalogSearch && state.route == ot::ui::Route::Search;
    std::wstring submittedSearchQuery;
    if (searchRouteActive) {
        submittedSearchQuery = state.query;
        catalogSearch->setQuery(ot::core::toUtf8(state.query));
    }
    auto videoWindow = std::make_unique<ot::gfx::Window>();
    std::unique_ptr<ot::video::VideoPlayer> videoPlayer;
    ot::video::OfficialVideoCache officialVideoCache(appPaths.cache / L"official-video.json");
    std::shared_ptr<std::atomic<bool>> videoResolveCancel;
    uint64_t videoGeneration = 0;
    bool videoRefreshTimerActive = false;
    std::string activeVideoTrackKey;
    std::string currentVideoStreamId;
    ot::video::VideoSource activeVideoSource{};
    ot::video::TimeMap activeVideoTimeMap;
    bool videoSoftwareMode = false;
    bool videoFullscreen = false;
    WINDOWPLACEMENT videoPrevPlacement{sizeof(WINDOWPLACEMENT)};

    const auto extractTrackVideoId = [&](const std::string& trackPath) -> std::string {
        const auto& q = queueStore.activeQueue();
        if (q.currentOrderIndex >= 0 && q.currentOrderIndex < static_cast<int>(q.order.size())) {
            const int itemIdx = q.order[static_cast<std::size_t>(q.currentOrderIndex)];
            if (itemIdx >= 0 && itemIdx < static_cast<int>(q.items.size()) &&
                !q.items[static_cast<std::size_t>(itemIdx)].videoId.empty()) {
                return q.items[static_cast<std::size_t>(itemIdx)].videoId;
            }
        }
        const std::string stem = fs::path(ot::core::toWide(trackPath)).stem().string();
        if (stem.size() >= 13 && stem[11] == '-') {
            const std::string cand = stem.substr(0, 11);
            if (ot::audio::StreamResolver::normalizeVideoId(cand)) return cand;
        }
        return {};
    };

    const auto syncVideoTimer = [&] {
        const bool viewVisible = state.route == ot::ui::Route::NowPlaying || (videoWindow && videoWindow->hwnd() != nullptr);
        const bool shouldRun = state.videoModeActive && state.playbackActive && viewVisible && videoPlayer != nullptr &&
                               (state.playbackPlaying || videoPlayer->state() == ot::video::DecoderState::Opening);
        if (shouldRun && window.hwnd()) {
            const UINT interval = static_cast<UINT>(std::clamp(
                videoPlayer->nextFrameInMs(state.playbackPositionMs, state.playbackPlaying ? 1.0 : 0.0), 8.0, 33.0));
            videoRefreshTimerActive = ::SetTimer(window.hwnd(), kVideoRefreshTimer, interval, nullptr) != 0;
        } else if (videoRefreshTimerActive && window.hwnd()) {
            ::KillTimer(window.hwnd(), kVideoRefreshTimer);
            videoRefreshTimerActive = false;
        }
    };

    const auto dropVideoPlayer = [&] {
        state.videoBitmap = nullptr;
        state.videoBitmapSrc = {};
        state.videoSoftwareFallback = false;
        videoPlayer.reset();
        syncVideoTimer();
    };

    const auto saveVideoWindowRect = [&] {
        if (!videoWindow || !videoWindow->hwnd() || videoFullscreen) return;
        RECT rc{};
        if (!::GetWindowRect(videoWindow->hwnd(), &rc)) return;
        settings.set("videoX", static_cast<int>(rc.left));
        settings.set("videoY", static_cast<int>(rc.top));
        settings.set("videoW", static_cast<int>(rc.right - rc.left));
        settings.set("videoH", static_cast<int>(rc.bottom - rc.top));
        settings.markDirty();
    };

    const auto startVideoResolve = [&](std::string overrideVideoId, bool forceUseOriginal) {
        if (videoResolveCancel) videoResolveCancel->store(true, std::memory_order_relaxed);
        videoResolveCancel = std::make_shared<std::atomic<bool>>(false);
        const uint64_t gen = ++videoGeneration;
        dropVideoPlayer();
        activeVideoSource = {};
        activeVideoTimeMap = {};
        videoSoftwareMode = false;
        state.videoUsingOfficial = false;
        state.videoLoading = false;
        state.videoStatusText.clear();

        if (!state.videoModeActive || !state.playbackActive) return;
        const std::string trackKey = state.currentTrackPath + "|" + state.currentTrackId;
        activeVideoTrackKey = trackKey;
        const std::string audioVidId = extractTrackVideoId(state.currentTrackPath);
        const fs::path songAudioPath = ot::core::toWide(state.currentTrackPath);
        const std::string title = ot::core::toUtf8(state.nowPlayingTitle);
        const std::string artist = ot::core::toUtf8(state.nowPlayingArtist);
        const int64_t durationMs = state.playbackDurationMs;
        const int maxRows = state.videoQuality;
        const bool allowOfficial = state.videoOfficial;
        const int64_t nowSec = ot::core::nowUnixSeconds();

        if (!forceUseOriginal && overrideVideoId.empty()) {
            if (const auto cached = officialVideoCache.find(trackKey, audioVidId, nowSec)) {
                if (!cached->hasVideo()) {
                    state.videoStatusText = cached->manual ? L"Video disabled for this song (cover only)"
                                                           : L"No official music video match found";
                    return;
                }
                overrideVideoId = cached->videoId;
                activeVideoTimeMap = cached->timeMap();
                state.videoUsingOfficial = true;
                state.videoPickerCurrentId = cached->videoId;
            }
        }

        state.videoLoading = true;
        state.videoStatusText = overrideVideoId.empty() ? L"Finding music video..." : L"Resolving video stream...";
        const HWND targetHwnd = window.hwnd();
        const auto cancel = videoResolveCancel;
        const bool preMatchedOfficial = state.videoUsingOfficial;
        const auto preAnchors =
            std::vector<ot::video::TimeAnchor>(activeVideoTimeMap.anchors().begin(), activeVideoTimeMap.anchors().end());

        asyncDispatcher->dispatch([asyncDispatcher, targetHwnd, cancel, gen, trackKey, maxRows, overrideVideoId, preMatchedOfficial, preAnchors,
                     audioVidId, songAudioPath, durationMs, forceUseOriginal, allowOfficial, title,
                     artist]() mutable {
            auto post = [&](std::unique_ptr<VideoResolveCompletion> res) {
                asyncDispatcher->postCompletion(kVideoResolveFinishedMessage, std::move(res));
            };
            auto result = std::make_unique<VideoResolveCompletion>();
            result->generation = gen;
            result->trackKey = trackKey;

            const auto decoders = ot::video::probeMediaFoundationDecoders();
            auto openManifestFor = [&](const std::string& vid) -> std::optional<ot::video::VideoCandidate> {
                const auto manifest = ot::video::resolveYouTubeVideoManifest(vid, cancel.get());
                if (!manifest.ok) return std::nullopt;
                return ot::video::pickVideoStream(manifest.videoStreams, maxRows, decoders);
            };

            std::string chosenVid = overrideVideoId;
            bool chosenOfficial = preMatchedOfficial;
            std::vector<ot::video::TimeAnchor> chosenAnchors = preAnchors;

            if (!chosenVid.empty()) {
                if (chosenAnchors.empty() && chosenVid != audioVidId && !songAudioPath.empty()) {
                    ot::video::OfficialCandidate cand;
                    cand.videoId = chosenVid;
                    const auto aligned =
                        ot::video::resolveAndAlignCandidate(cand, audioVidId, songAudioPath, cancel.get(), true);
                    if (!aligned.anchors.empty()) {
                        chosenAnchors = aligned.anchors;
                        chosenOfficial = true;
                    }
                }
                if (const auto pick = openManifestFor(chosenVid)) {
                    result->ok = true;
                    result->videoId = chosenVid;
                    result->usingOfficial = chosenOfficial;
                    result->anchors = chosenAnchors;
                    result->source = {pick->url, L"", pick->contentLength, pick->mimeType, 6LL << 20};
                    post(std::move(result));
                    return;
                }
                result->statusText = L"Video stream could not be opened";
                post(std::move(result));
                return;
            }

            if (!audioVidId.empty()) {
                if (const auto pick = openManifestFor(audioVidId)) {
                    const double durSec = static_cast<double>(durationMs) / 1000.0;
                    if (forceUseOriginal || !allowOfficial || !ot::video::looksStatic(*pick, durSec)) {
                        result->ok = true;
                        result->videoId = audioVidId;
                        result->usingOfficial = false;
                        result->source = {pick->url, L"", pick->contentLength, pick->mimeType, 6LL << 20};
                        post(std::move(result));
                        return;
                    }
                }
            }

            if (allowOfficial && (!title.empty() || !artist.empty())) {
                const auto candidates = ot::video::findOfficialCandidates(title, artist, audioVidId, cancel.get());
                for (const auto& cand : candidates) {
                    if (cancel->load(std::memory_order_relaxed)) return;
                    const auto aligned = ot::video::resolveAndAlignCandidate(cand, audioVidId, songAudioPath, cancel.get(), false);
                    if (!aligned.hasVideo()) continue;
                    if (const auto pick = openManifestFor(cand.videoId)) {
                        result->ok = true;
                        result->videoId = cand.videoId;
                        result->usingOfficial = true;
                        result->anchors = aligned.anchors;
                        result->source = {pick->url, L"", pick->contentLength, pick->mimeType, 6LL << 20};
                        post(std::move(result));
                        return;
                    }
                }
            }

            result->statusText = L"Cover only (no synced music video available)";
            post(std::move(result));
        });
    };

    const auto pumpVideoFrame = [&] {
        const bool viewVisible = state.route == ot::ui::Route::NowPlaying || (videoWindow && videoWindow->hwnd() != nullptr);
        if (!state.videoModeActive || !state.playbackActive || !viewVisible) {
            if (videoPlayer && (!state.videoModeActive || !state.playbackActive)) dropVideoPlayer();
            else state.videoBitmap = nullptr;
            return;
        }
        const std::string trackKey = state.currentTrackPath + "|" + state.currentTrackId;
        if (trackKey != activeVideoTrackKey) {
            startVideoResolve({}, false);
            return;
        }
        if (!videoPlayer && !state.videoLoading && activeVideoSource.url.empty() && activeVideoSource.localPath.empty()) {
            if (state.videoStatusText.empty()) startVideoResolve({}, false);
            return;
        }
        if (!videoPlayer) return;
        const auto pic = videoPlayer->frame(window.renderer(), state.playbackPositionMs,
                                            state.playbackPlaying ? 1.0 : 0.0, ot::gfx::FrameClock::nowMs());
        if (videoPlayer->lost()) {
            const bool reopenSoftware = videoPlayer->needsSoftware();
            videoSoftwareMode = reopenSoftware || videoSoftwareMode;
            videoPlayer = std::make_unique<ot::video::VideoPlayer>(activeVideoSource, window.renderer(),
                                                                   state.playbackPositionMs, videoSoftwareMode);
            videoPlayer->setSyncParams(activeVideoTimeMap, {}, 0, 1.0);
            state.videoBitmap = nullptr;
            return;
        }
        state.videoBitmap = pic.bitmap;
        state.videoBitmapSrc = pic.sourceRect;
        state.videoSoftwareFallback = !videoPlayer->hardware();
        state.videoLoading = (pic.bitmap == nullptr && videoPlayer->state() == ot::video::DecoderState::Opening);
        if (videoPlayer->state() == ot::video::DecoderState::Failed) {
            state.videoStatusText = L"Video playback error (" + ot::core::toWide(videoPlayer->error()) + L")";
            dropVideoPlayer();
        } else if (pic.bitmap) {
            state.videoStatusText.clear();
        }
        syncVideoTimer();
    };

    ot::ui::Window uiWindow;
    ot::ui::Window videoPopupHost;
    ot::ui::Window miniPopupHost;
    uiWindow.setHwnd(window.hwnd());
    ot::ui::setRetainedToastHost(&uiWindow);
    ot::ui::Window::setTooltipHintResolver([](std::string_view id) {
        return ot::app::commands::shortcutHint(id);
    });
    struct RetainedUiHostCleanup {
        ~RetainedUiHostCleanup() {
            ot::ui::setRetainedToastHost(nullptr);
            ot::ui::Window::setTooltipHintResolver({});
        }
    } retainedUiHostCleanup;
    uiWindow.onInvalidate = [&] { window.invalidate(); };
    uiWindow.onInvalidateAfter = [&](double ms) { window.invalidateAfter(ms); };
    const auto transitionSourceFn = [](void* user) -> const ot::ui::ShellState* {
        auto* opt = static_cast<std::optional<ot::ui::ShellState>*>(user);
        return opt && *opt ? &**opt : nullptr;
    };
    if (state.route == ot::ui::Route::Stats && ot::app::qa::fixtureRoot().empty()) refreshStatsGenres();
    ot::app::qa::seedBatch3(state);
    if (const wchar_t* mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE"); mode && std::wstring_view(mode) == L"batch4") {
        state.playbackActive = true;
        state.playbackPlaying = false;
        state.playbackPositionMs = 74000;
        state.playbackDurationMs = 247000;
        state.nowPlayingTitle = L"Where the Horizon Holds Its Breath";
        state.nowPlayingArtist = L"Meridian Atlas";
        state.nowPlayingAlbum = L"Glass Meridian";
        state.nowPlayingCoverSource = state.artistImage;
        state.queueNames = {"Main queue", "Evening queue"};
        state.queueRows.clear();
        state.libraryHistory.clear();
        for (std::size_t i=0; i<state.likedTracks.size(); ++i) {
            const auto& t=state.likedTracks[i];
            ot::ui::QueueDrawerRowState q;
            q.id=t.id; q.title=t.title; q.artist=t.artist; q.album=t.album;
            q.coverSource=t.coverSource; q.durationMs=t.durationMs; q.current=i==0;
            state.queueRows.push_back(q);
            ot::ui::LibraryHistoryRowState h;
            h.id=t.id; h.track=t.title; h.artist=t.artist; h.album=t.album;
            h.coverSource=t.coverSource; h.durationMs=t.durationMs;
            state.libraryHistory.push_back(h);
        }
        state.activeRichLyrics = {};
        state.activeRichLyrics.synced = true;
        state.activeRichLyrics.source = "file";
        for (const auto* line : {L"The quiet water carries on", L"A silver line across the bay", L"We follow where the daylight goes",
                                 L"The horizon holds its breath", L"And morning finds another way", L"The city fades into the blue", L"The tide returns to shore"}) {
            ot::lyrics::RichLine lyric;
            lyric.timeMs = static_cast<int64_t>(state.activeRichLyrics.lines.size())*15000;
            lyric.text = line; state.activeRichLyrics.lines.push_back(std::move(lyric));
        }
        state.downloadsDirectory = L"C:/QA/Downloads";
        state.proxyHost.clear(); state.proxyPort.clear(); state.proxyUser.clear(); state.proxyPassword.clear();
        state.proxyPasswordSaved = false; state.remoteAddress.clear();
        state.settingsExpandedCards = 0xFFFFFFFFu;
        if (options.openCard == "queue" || options.openCard == "menu-queue")
            state.queueDrawerOpen = true;
        if (options.openCard == "queue-history") { state.queueDrawerOpen = true; state.queueHistoryView = true; }
        if (options.openCard == "menu-artist") state.libraryTab = ot::ui::LibraryTab::Artists;
    }
    ot::ui::mountShellWindow(uiWindow, state, transitionSourceFn, &routeTransitionFrom);
    auto retainedPopupInput = [](ot::ui::Window& host, ot::gfx::Window& gw, UINT message, WPARAM wparam,
                                 LPARAM lparam) -> bool {
        if (message == WM_ACTIVATE) {
            host.setActive(LOWORD(wparam) != WA_INACTIVE);
            return false;
        }
        if (host.overlayCount() == 0) return false;
        const float scale = gw.renderer().dpiScale() > 0.1f ? gw.renderer().dpiScale() : 1.f;
        const auto dip = [&](LPARAM lp) {
            return ot::ui::Point{static_cast<float>(GET_X_LPARAM(lp)) / scale,
                                 static_cast<float>(GET_Y_LPARAM(lp)) / scale};
        };
        if (!host.hasModal()) {
            if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK) {
                if (!host.hitTest(dip(lparam))) return false;
            } else {
                return false;
            }
        }
        switch (message) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            return host.keyDown(static_cast<UINT>(wparam), (::GetKeyState(VK_CONTROL) & 0x8000) != 0,
                                (::GetKeyState(VK_SHIFT) & 0x8000) != 0, (::GetKeyState(VK_MENU) & 0x8000) != 0,
                                (lparam & (1 << 30)) != 0);
        case WM_CHAR:
            return host.charInput(static_cast<wchar_t>(wparam));
        case WM_MOUSEMOVE:
            host.mouseMove(dip(lparam));
            return true;
        case WM_LBUTTONDOWN:
            host.mouseDown(dip(lparam), ot::ui::MouseButton::Left, 1);
            return true;
        case WM_LBUTTONDBLCLK:
            host.mouseDown(dip(lparam), ot::ui::MouseButton::Left, 2);
            return true;
        case WM_LBUTTONUP:
            host.mouseUp(dip(lparam), ot::ui::MouseButton::Left);
            return true;
        case WM_RBUTTONDOWN:
            host.mouseDown(dip(lparam), ot::ui::MouseButton::Right, 1);
            return true;
        case WM_RBUTTONUP:
            host.mouseUp(dip(lparam), ot::ui::MouseButton::Right);
            return true;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (gw.hwnd()) ::ScreenToClient(gw.hwnd(), &point);
            const float dy = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA;
            return host.wheel({static_cast<float>(point.x) / scale, static_cast<float>(point.y) / scale}, dy);
        }
        default:
            return false;
        }
    };
    window.setSystemMenuHandler([&](int screenX, int screenY) {
        POINT point{screenX, screenY};
        ::ScreenToClient(window.hwnd(), &point);
        const float scale = window.renderer().dpiScale() > 0.1f ? window.renderer().dpiScale() : 1.f;
        std::vector<ot::ui::MenuItem> items;
        items.push_back({L"Restore", "", L"", [&] {
            ::PostMessageW(window.hwnd(), WM_SYSCOMMAND, SC_RESTORE, 0);
        }});
        items.push_back({L"Minimize", "", L"", [&] {
            ::PostMessageW(window.hwnd(), WM_SYSCOMMAND, SC_MINIMIZE, 0);
        }});
        ot::ui::MenuItem maximize{L"Maximize", "", L"", [&] {
            ::PostMessageW(window.hwnd(), WM_SYSCOMMAND, ::IsZoomed(window.hwnd()) ? SC_RESTORE : SC_MAXIMIZE, 0);
        }};
        maximize.checked = ::IsZoomed(window.hwnd()) != FALSE;
        items.push_back(maximize);
        items.push_back(ot::ui::MenuItem::sep());
        items.push_back({L"Close", "", L"", [&] {
            ::PostMessageW(window.hwnd(), WM_SYSCOMMAND, SC_CLOSE, 0);
        }});
        ot::ui::Menu::open(&uiWindow, {static_cast<float>(point.x) / scale, static_cast<float>(point.y) / scale},
                          std::move(items));
        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
    });
    const auto openVideoWindow = [&] {
        if (!videoWindow->hwnd()) {
            ot::gfx::WindowOptions vOpts;
            vOpts.dragRegionHeight = 30;
            vOpts.dragRegionWidth = -1;
            vOpts.resizable = true;
            vOpts.postQuitOnDestroy = false;
            vOpts.alwaysOnTop = state.videoOnTop;
            vOpts.scaleInitialSizeForDpi = true;
            vOpts.minimumClientWidthDip = 320;
            vOpts.minimumClientHeightDip = 180;
            vOpts.shareResourcesFrom = &window.renderer();
            const int vw = std::clamp(settings.integer("videoW"), 320, 3840);
            const int vh = std::clamp(settings.integer("videoH"), 180, 2160);
            if (!videoWindow->create(L"OmniTune Video", vw, vh, vOpts)) {
                videoWindow->closeNow();
                return;
            }
            videoPopupHost.onInvalidate = [&] {
                if (videoWindow && videoWindow->hwnd()) videoWindow->invalidate();
            };
            videoPopupHost.onInvalidateAfter = [&](double ms) {
                if (videoWindow && videoWindow->hwnd()) videoWindow->invalidateAfter(ms);
            };
            videoWindow->setPaint([&](ot::gfx::Renderer& renderer) {
                pumpVideoFrame();
                ot::ui::setUiTheme(state.theme);
                ot::ui::paintVideoWindow(renderer, state);
                const float scale = renderer.dpiScale() > 0.1f ? renderer.dpiScale() : 1.f;
                videoPopupHost.setDpiScale(scale);
                videoPopupHost.setClientRect({0, 0, static_cast<float>(renderer.width()) / scale,
                                              static_cast<float>(renderer.height()) / scale});
                if (videoPopupHost.hasPaintableOverlays()) videoPopupHost.paint(renderer);
            });
            videoWindow->setInput([&](UINT message, WPARAM wparam, LPARAM lparam) -> bool {
                if (retainedPopupInput(videoPopupHost, *videoWindow, message, wparam, lparam)) return true;
                if (message == WM_CLOSE) {
                    saveVideoWindowRect();
                    ::PostMessageW(window.hwnd(), kVideoWindowCloseMessage, 0, 0);
                    return false;
                }
                if (message == WM_DESTROY) {
                    state.videoWindowOpen = false;
                    videoFullscreen = false;
                    return false;
                }
                if (message == WM_LBUTTONDBLCLK || (message == WM_KEYDOWN && wparam == VK_F11)) {
                    HWND vhWnd = videoWindow->hwnd();
                    if (!vhWnd) return true;
                    if (!videoFullscreen) {
                        videoPrevPlacement.length = sizeof(videoPrevPlacement);
                        ::GetWindowPlacement(vhWnd, &videoPrevPlacement);
                        MONITORINFO mi{sizeof(mi)};
                        ::GetMonitorInfoW(::MonitorFromWindow(vhWnd, MONITOR_DEFAULTTONEAREST), &mi);
                        ::SetWindowPos(vhWnd, state.videoOnTop ? HWND_TOPMOST : HWND_TOP,
                                       mi.rcMonitor.left, mi.rcMonitor.top,
                                       mi.rcMonitor.right - mi.rcMonitor.left,
                                       mi.rcMonitor.bottom - mi.rcMonitor.top,
                                       SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
                        videoFullscreen = true;
                    } else {
                        ::SetWindowPlacement(vhWnd, &videoPrevPlacement);
                        ::SetWindowPos(vhWnd, state.videoOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                                       0, 0, 0, 0,
                                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
                        videoFullscreen = false;
                    }
                    return true;
                }
                if (message == WM_KEYDOWN && wparam == VK_ESCAPE) {
                    if (videoFullscreen) {
                        ::SendMessageW(videoWindow->hwnd(), WM_KEYDOWN, VK_F11, 0);
                    } else {
                        ::PostMessageW(videoWindow->hwnd(), WM_CLOSE, 0, 0);
                    }
                    return true;
                }
                if (message == WM_KEYDOWN && wparam == VK_SPACE) {
                    state.requestTogglePlayback = true;
                    ::PostMessageW(window.hwnd(), WM_NULL, 0, 0);
                    return true;
                }
                if (message == WM_CONTEXTMENU) {
                    POINT pt{};
                    ::GetCursorPos(&pt);
                    ::ScreenToClient(videoWindow->hwnd(), &pt);
                    const float scale = videoWindow->renderer().dpiScale() > 0.1f
                                            ? videoWindow->renderer().dpiScale() : 1.f;
                    std::vector<ot::ui::MenuItem> items;
                    ot::ui::MenuItem top{L"Always on top", "", L"", [&] {
                        state.videoOnTop = !state.videoOnTop;
                        settings.set("videoOnTop", state.videoOnTop);
                        if (videoWindow->hwnd())
                            ::SetWindowPos(videoWindow->hwnd(), state.videoOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                                           0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    }};
                    top.checked = state.videoOnTop;
                    items.push_back(top);
                    items.push_back({L"Close video window", "", L"", [&] {
                        if (videoWindow->hwnd()) ::PostMessageW(videoWindow->hwnd(), WM_CLOSE, 0, 0);
                    }});
                    ot::ui::Menu::open(&videoPopupHost,
                                       {static_cast<float>(pt.x) / scale, static_cast<float>(pt.y) / scale},
                                       std::move(items));
                    ::InvalidateRect(videoWindow->hwnd(), nullptr, FALSE);
                    return true;
                }
                return false;
            });
            const int vx = settings.integer("videoX");
            const int vy = settings.integer("videoY");
            if (vx >= 0 && vy >= 0) {
                ::SetWindowPos(videoWindow->hwnd(), state.videoOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                               vx, vy, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            }
        }
        state.videoWindowOpen = true;
        videoWindow->show();
        if (!state.videoModeActive) {
            state.videoModeActive = true;
            settings.set("videoMode", true);
        }
        pumpVideoFrame();
    };

    uint64_t uiPaintCount = 0;
    bool uiBenchCaptureActive = false;
    std::vector<double> uiBenchPaintCpuMs;
    std::vector<double> uiBenchPaintTimestampsMs;
    ot::ui::Route lastScopeRoute = state.route;
    window.setPaint([&](ot::gfx::Renderer& renderer) {
        ot::ui::advanceScrollAnimationsForFrame(state);
        if (renderer.dpiScale() > 0.0f) {
            state.windowWidth = static_cast<int>(renderer.width() / renderer.dpiScale());
            state.windowHeight = static_cast<int>(renderer.height() / renderer.dpiScale());
        }
        if (state.route != lastScopeRoute) {
            lastScopeRoute = state.route;
            ot::gfx::CoverImageCache::get().beginScope();
        }
        ot::gfx::CoverImageCache::get().beginFrame();
        pumpVideoFrame();
        const double t0 = ot::gfx::FrameClock::nowMs();
        {
            const float scale = renderer.dpiScale() > 0.1f ? renderer.dpiScale() : 1.f;
            ot::ui::setUiTheme(state.theme);
            uiWindow.setDpiScale(scale);
            uiWindow.setClientRect({0, 0, static_cast<float>(renderer.width()) / scale,
                                    static_cast<float>(renderer.height()) / scale});
            ot::ui::syncShellWindow(uiWindow, state);
            uiWindow.paint(renderer);
        }
        const double elapsedMs = ot::gfx::FrameClock::nowMs() - t0;
        ++uiPaintCount;
        if (uiBenchCaptureActive) {
            uiBenchPaintCpuMs.push_back(elapsedMs);
            uiBenchPaintTimestampsMs.push_back(t0);
        }
    });
    auto miniPlayerWindow = std::make_unique<ot::gfx::Window>();
    bool miniMouseLeaveTracking = false;
    const auto saveMiniPlayerPlacement = [&] {
        if (!miniPlayerWindow->hwnd()) return;
        RECT rectangle{};
        if (!::GetWindowRect(miniPlayerWindow->hwnd(), &rectangle)) return;
        nlohmann::json places = ot::ui::writeMiniPlayerPlace(
            settings.raw().value("miniPlaces", nlohmann::json::object()), state.miniPlayerMode,
            rectangle.left, rectangle.top);
        settings.set("miniPlaces", std::move(places));
        settings.save();
    };
    const auto openMiniPlayer = [&] {
        const ot::ui::MiniPlayerSize miniSize = ot::ui::miniPlayerSize(state.miniPlayerMode);
        if (!miniPlayerWindow->hwnd()) {
            ot::gfx::WindowOptions miniOptions;
            miniOptions.dragRegionHeight = state.miniPlayerMode == "strip" ? 56
                                                : state.miniPlayerMode == "square" ? 40 : 28;
            miniOptions.dragRegionWidth = state.miniPlayerMode == "strip" ? 254
                                              : state.miniPlayerMode == "square" ? 240 : 390;
            miniOptions.resizable = state.miniPlayerMode == "square";
            miniOptions.postQuitOnDestroy = false;
            miniOptions.alwaysOnTop = settings.flag("miniOnTop");
            miniOptions.scaleInitialSizeForDpi = true;
            if (state.miniPlayerMode == "square") {
                miniOptions.minimumClientWidthDip = 168;
                miniOptions.minimumClientHeightDip = 168;
                miniOptions.maximumClientWidthDip = 480;
                miniOptions.maximumClientHeightDip = 480;
                miniOptions.squareSizing = true;
            }
            if (!miniPlayerWindow->create(L"OmniTune Mini Player", miniSize.widthDip, miniSize.heightDip, miniOptions)) {
                miniPlayerWindow->closeNow();
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Mini player could not be opened."),
                                  ot::core::nowUnixMs());
                return;
            }
            miniPopupHost.onInvalidate = [&] {
                if (miniPlayerWindow && miniPlayerWindow->hwnd()) miniPlayerWindow->invalidate();
            };
            miniPopupHost.onInvalidateAfter = [&](double ms) {
                if (miniPlayerWindow && miniPlayerWindow->hwnd()) miniPlayerWindow->invalidateAfter(ms);
            };
            miniPlayerWindow->setPaint([&](ot::gfx::Renderer& renderer) {
                ot::ui::setUiTheme(state.theme);
                ot::ui::paintMiniPlayer(renderer, state);
                const float scale = renderer.dpiScale() > 0.1f ? renderer.dpiScale() : 1.f;
                miniPopupHost.setDpiScale(scale);
                miniPopupHost.setClientRect({0, 0, static_cast<float>(renderer.width()) / scale,
                                             static_cast<float>(renderer.height()) / scale});
                if (miniPopupHost.hasPaintableOverlays()) miniPopupHost.paint(renderer);
            });
            miniPlayerWindow->setInput([&](UINT message, WPARAM wparam, LPARAM lparam) {
                if (retainedPopupInput(miniPopupHost, *miniPlayerWindow, message, wparam, lparam)) return true;
                if (message == WM_CONTEXTMENU) {
                    POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                    if (point.x == -1 && point.y == -1) ::GetCursorPos(&point);
                    ::ScreenToClient(miniPlayerWindow->hwnd(), &point);
                    const float scale = miniPlayerWindow->renderer().dpiScale() > 0.1f
                                            ? miniPlayerWindow->renderer().dpiScale() : 1.f;
                    const auto post = [&](UINT cmd) {
                        return [&, cmd] { ::PostMessageW(window.hwnd(), kMiniPlayerMenuMessage, cmd, 0); };
                    };
                    std::vector<ot::ui::MenuItem> items;
                    ot::ui::MenuItem strip{L"Strip (380 x 56)", "", L"", post(kMiniModeStrip)};
                    strip.checked = state.miniPlayerMode == "strip";
                    ot::ui::MenuItem square{L"Square (168–480)", "", L"", post(kMiniModeSquare)};
                    square.checked = state.miniPlayerMode == "square";
                    ot::ui::MenuItem wide{L"Wide (520 x 168)", "", L"", post(kMiniModeWide)};
                    wide.checked = state.miniPlayerMode == "wide";
                    items.push_back(std::move(strip));
                    items.push_back(std::move(square));
                    items.push_back(std::move(wide));
                    items.push_back(ot::ui::MenuItem::sep());
                    ot::ui::MenuItem onTop{L"Always on top", "", L"", post(kMiniToggleOnTop)};
                    onTop.checked = settings.flag("miniOnTop");
                    items.push_back(std::move(onTop));
                    ot::ui::Menu::open(&miniPopupHost,
                                       {static_cast<float>(point.x) / scale, static_cast<float>(point.y) / scale},
                                       std::move(items));
                    ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
                    return true;
                }
                if (message == WM_MOUSEMOVE) {
                    if (!miniMouseLeaveTracking) {
                        TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE,
                                                 miniPlayerWindow->hwnd(), 0};
                        miniMouseLeaveTracking = ::TrackMouseEvent(&tracking) != FALSE;
                    }
                    state.miniPlayerHovered = true;
                    return true;
                }
                if (message == WM_MOUSELEAVE) {
                    miniMouseLeaveTracking = false;
                    state.miniPlayerHovered = false;
                    return true;
                }
                if (message == WM_MOVING && lparam) {
                    auto* moving = reinterpret_cast<RECT*>(lparam);
                    const HMONITOR monitor = ::MonitorFromRect(moving, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO monitorInfo{sizeof monitorInfo};
                    if (::GetMonitorInfoW(monitor, &monitorInfo)) {
                        const auto snapped = ot::ui::snapMiniRect(
                            {moving->left, moving->top, moving->right, moving->bottom},
                            {monitorInfo.rcWork.left, monitorInfo.rcWork.top,
                             monitorInfo.rcWork.right, monitorInfo.rcWork.bottom},
                            static_cast<int>(::GetDpiForWindow(miniPlayerWindow->hwnd())));
                        moving->left = snapped.left;
                        moving->top = snapped.top;
                        moving->right = snapped.right;
                        moving->bottom = snapped.bottom;
                    }
                    return true;
                }
                if (message == WM_EXITSIZEMOVE) {
                    saveMiniPlayerPlacement();
                    return false;
                }
                if (message == WM_CLOSE) {
                    saveMiniPlayerPlacement();
                    return false;
                }
                if (message == WM_LBUTTONUP) {
                    const float scale = miniPlayerWindow->renderer().dpiScale();
                    const float x = static_cast<float>(GET_X_LPARAM(lparam)) / scale;
                    const float y = static_cast<float>(GET_Y_LPARAM(lparam)) / scale;
                    RECT miniCr{};
                    ::GetClientRect(miniPlayerWindow->hwnd(), &miniCr);
                    const float miniW = miniCr.right > 0 ? static_cast<float>(miniCr.right) / scale : 288.0f;
                    const float miniH = miniCr.bottom > 0 ? static_cast<float>(miniCr.bottom) / scale : 288.0f;
                    const auto action = ot::ui::miniPlayerActionAt(x, y, state.miniPlayerMode, miniW, miniH);
                    if (action == ot::ui::MiniPlayerAction::Close) {
                        ::PostMessageW(miniPlayerWindow->hwnd(), WM_CLOSE, 0, 0);
                        return true;
                    }
                    if (action == ot::ui::MiniPlayerAction::TogglePlayback ||
                        action == ot::ui::MiniPlayerAction::ToggleLike) {
                        ::PostMessageW(window.hwnd(), kMiniPlayerCommandMessage,
                                       static_cast<WPARAM>(action), 0);
                        return true;
                    }
                    if (action == ot::ui::MiniPlayerAction::Seek && state.playbackDurationMs > 0) {
                        const auto size = ot::ui::miniPlayerSize(state.miniPlayerMode);
                        const double progress = std::clamp((static_cast<double>(x) - 16.0) /
                                                               static_cast<double>(size.widthDip - 32),
                                                           0.0, 1.0);
                        state.requestSeekMs = static_cast<int64_t>(std::llround(
                            static_cast<double>(state.playbackDurationMs) * progress));
                        ::PostMessageW(window.hwnd(), kMiniPlayerCommandMessage,
                                       static_cast<WPARAM>(ot::ui::MiniPlayerAction::Seek), 0);
                        return true;
                    }
                }
                if (message == WM_MOUSEWHEEL) {
                    ::PostMessageW(window.hwnd(), kMiniPlayerVolumeMessage,
                                   static_cast<WPARAM>(static_cast<SHORT>(GET_WHEEL_DELTA_WPARAM(wparam))), 0);
                    return true;
                }
                if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
                    ot::ui::KeyEvent ke;
                    ke.vk = static_cast<UINT>(wparam);
                    ke.ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    ke.shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    ke.alt = (message == WM_SYSKEYDOWN) || (::GetKeyState(VK_MENU) & 0x8000) != 0;
                    ke.repeat = (lparam & (1 << 30)) != 0;
                    if (ot::app::commands::dispatchKey(ke, ot::app::commands::Scope::Mini, miniPopupHost)) {
                        ::InvalidateRect(window.hwnd(), nullptr, FALSE);
                        if (miniPlayerWindow->hwnd()) ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
                        return true;
                    }
                }
                return false;
            });
        }
        miniPlayerWindow->show();
        RECT miniRect{};
        if (::GetWindowRect(miniPlayerWindow->hwnd(), &miniRect)) {
            int x = miniRect.left;
            int y = miniRect.top;
            bool restored = false;
            const auto savedPlace = ot::ui::readMiniPlayerPlace(
                settings.raw().value("miniPlaces", nlohmann::json::object()), state.miniPlayerMode);
            const int savedWidth = miniRect.right - miniRect.left;
            const int savedHeight = miniRect.bottom - miniRect.top;
            if (savedPlace && savedPlace->x <= (std::numeric_limits<int>::max)() - savedWidth &&
                savedPlace->y <= (std::numeric_limits<int>::max)() - savedHeight &&
                savedPlace->x >= (std::numeric_limits<int>::min)() &&
                savedPlace->y >= (std::numeric_limits<int>::min)()) {
                x = savedPlace->x;
                y = savedPlace->y;
                RECT saved{x, y, x + savedWidth, y + savedHeight};
                const HMONITOR monitor = ::MonitorFromRect(&saved, MONITOR_DEFAULTTONEAREST);
                MONITORINFO monitorInfo{sizeof monitorInfo};
                if (::GetMonitorInfoW(monitor, &monitorInfo) &&
                    ot::ui::miniRectVisibleOnWorkArea(
                        {saved.left, saved.top, saved.right, saved.bottom},
                        {monitorInfo.rcWork.left, monitorInfo.rcWork.top,
                         monitorInfo.rcWork.right, monitorInfo.rcWork.bottom},
                        48, static_cast<int>(::GetDpiForWindow(miniPlayerWindow->hwnd())))) {
                    restored = true;
                }
            }
            if (!restored) {
                RECT mainRect{};
                if (::GetWindowRect(window.hwnd(), &mainRect)) {
                    MONITORINFO monitorInfo{sizeof monitorInfo};
                    const HMONITOR monitor = ::MonitorFromWindow(window.hwnd(), MONITOR_DEFAULTTONEAREST);
                    if (::GetMonitorInfoW(monitor, &monitorInfo)) {
                        const int margin = ::MulDiv(16, static_cast<int>(::GetDpiForWindow(window.hwnd())), 96);
                        const int width = miniRect.right - miniRect.left;
                        const int height = miniRect.bottom - miniRect.top;
                        const LONG maxX = (std::max)(monitorInfo.rcWork.left,
                                                     monitorInfo.rcWork.right - width - margin);
                        const LONG maxY = (std::max)(monitorInfo.rcWork.top,
                                                     monitorInfo.rcWork.bottom - height - margin);
                        x = static_cast<int>(std::clamp(mainRect.right, monitorInfo.rcWork.left, maxX));
                        y = static_cast<int>(std::clamp(mainRect.bottom, monitorInfo.rcWork.top, maxY));
                    }
                }
            }
            const HWND zOrder = settings.flag("miniOnTop") ? HWND_TOPMOST : HWND_NOTOPMOST;
            ::SetWindowPos(miniPlayerWindow->hwnd(), zOrder, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
    };
    const auto toggleMiniPlayer = [&] {
        if (miniPlayerWindow->hwnd()) {
            saveMiniPlayerPlacement();
            miniPlayerWindow->closeNow();
        }
        else openMiniPlayer();
    };
    struct CommandsShutdownGuard {
        ~CommandsShutdownGuard() {
            ot::app::shutdownCommandPalette();
            ot::app::commands::shutdown();
        }
    } commandsShutdownGuard;
    {
        using namespace ot::app;
        constexpr int kZoomSteps[] = {80, 90, 100, 110, 125, 150};
        const auto nearestZoomIdx = [&](int percent) {
            int idx = 0;
            for (int i = 1; i < static_cast<int>(std::size(kZoomSteps)); ++i)
                if (std::abs(kZoomSteps[i] - percent) < std::abs(kZoomSteps[idx] - percent)) idx = i;
            return idx;
        };
        const auto applyZoomPercent = [&](int percent) {
            const int best = kZoomSteps[nearestZoomIdx(percent)];
            settings.set("uiZoom", best);
            window.setZoom(static_cast<float>(best) / 100.0f);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              L"UI zoom: " + std::to_wstring(best) + L"%",
                              ot::core::nowUnixMs(), 1500);
            return true;
        };
        const auto stepZoomDir = [&](int dir) {
            const int cur = settings.integer("uiZoom") > 0 ? settings.integer("uiZoom") : 100;
            const int idx = std::clamp(nearestZoomIdx(cur) + dir, 0,
                                       static_cast<int>(std::size(kZoomSteps)) - 1);
            return applyZoomPercent(kZoomSteps[idx]);
        };
        if (const int savedZoom = settings.integer("uiZoom"); savedZoom > 0 && savedZoom != 100)
            window.setZoom(static_cast<float>(kZoomSteps[nearestZoomIdx(savedZoom)]) / 100.0f);
        commands::setHandler("play-pause", [&] {
            if (state.playbackConnecting) state.requestStopPlayback = true;
            else state.requestTogglePlayback = true;
            return true;
        });
        commands::setHandler("next", [&] {
            if (songNotifier) songNotifier->noteMediaControl();
            advanceQueue(1);
            return true;
        });
        commands::setHandler("previous", [&] {
            if (songNotifier) songNotifier->noteMediaControl();
            advanceQueue(-1);
            return true;
        });
        commands::setHandler("seek-forward", [&] {
            if (!state.playbackActive || state.playbackDurationMs <= 0) return false;
            state.requestSeekMs = (std::min)(state.playbackDurationMs, state.playbackPositionMs + 5'000);
            return true;
        });
        commands::setHandler("seek-back", [&] {
            if (!state.playbackActive || state.playbackDurationMs <= 0) return false;
            state.requestSeekMs = (std::max<int64_t>)(0, state.playbackPositionMs - 5'000);
            return true;
        });
        commands::setHandler("seek-forward-long", [&] {
            if (!state.playbackActive || state.playbackDurationMs <= 0) return false;
            state.requestSeekMs = (std::min)(state.playbackDurationMs, state.playbackPositionMs + 15'000);
            return true;
        });
        commands::setHandler("seek-back-long", [&] {
            if (!state.playbackActive || state.playbackDurationMs <= 0) return false;
            state.requestSeekMs = (std::max<int64_t>)(0, state.playbackPositionMs - 15'000);
            return true;
        });
        commands::setHandler("volume-up", [&] {
            state.volumePercent = (std::min)(100, state.volumePercent + 5);
            state.requestAudioSettingsChange = true;
            return true;
        });
        commands::setHandler("volume-down", [&] {
            state.volumePercent = (std::max)(0, state.volumePercent - 5);
            state.requestAudioSettingsChange = true;
            return true;
        });
        commands::setHandler("mute", [&] {
            if (state.volumePercent > 0) {
                preMuteVolume = state.volumePercent;
                state.volumePercent = 0;
            } else {
                state.volumePercent = preMuteVolume > 0 ? preMuteVolume : 70;
            }
            state.requestAudioSettingsChange = true;
            return true;
        });
        commands::setHandler("like", [&] {
            if (!state.playbackActive) return false;
            state.requestToggleLike = true;
            state.requestLikeFromPlayerBar = state.route != ot::ui::Route::NowPlaying;
            return true;
        });
        commands::setHandler("shuffle", [&] {
            state.requestShuffleToggle = true;
            return true;
        });
        commands::setHandler("repeat", [&] {
            state.requestRepeatCycle = true;
            return true;
        });
        commands::setHandler("search", [&] {
            state.route = ot::ui::Route::Search;
            state.searchFocused = true;
            return true;
        });
        commands::setHandler("go-back", [&] {
            if (state.routeBackStack.empty()) return false;
            state.routeForwardStack.push_back(state.route);
            state.route = state.routeBackStack.back();
            state.routeBackStack.pop_back();
            state.routeNavigatingFromHistory = true;
            state.routeTransitionDirection = -1;
            state.routeTransitionDirectionExplicit = true;
            return true;
        });
        commands::setHandler("go-forward", [&] {
            if (state.routeForwardStack.empty()) return false;
            state.routeBackStack.push_back(state.route);
            state.route = state.routeForwardStack.back();
            state.routeForwardStack.pop_back();
            state.routeNavigatingFromHistory = true;
            return true;
        });
        commands::setHandler("go-home", [&] { state.route = ot::ui::Route::Home; return true; });
        commands::setHandler("go-library", [&] { state.route = ot::ui::Route::Library; return true; });
        commands::setHandler("go-liked", [&] { state.route = ot::ui::Route::LikedSongs; return true; });
        commands::setHandler("go-downloads", [&] { state.route = ot::ui::Route::Downloads; return true; });
        commands::setHandler("go-local", [&] { state.route = ot::ui::Route::LocalFiles; return true; });
        commands::setHandler("go-radio", [&] { state.route = ot::ui::Route::Radio; return true; });
        commands::setHandler("go-stats", [&] { state.route = ot::ui::Route::Stats; return true; });
        commands::setHandler("go-new-releases", [&] { state.route = ot::ui::Route::NewReleases; return true; });
        commands::setHandler("settings", [&] { state.route = ot::ui::Route::Settings; return true; });
        commands::setHandler("import-playlist", [&] {
            state.route = ot::ui::Route::Playlists;
            state.playlistImportUrlFocused = true;
            return true;
        });
        commands::setHandler("now-playing", [&] { state.route = ot::ui::Route::NowPlaying; return true; });
        commands::setHandler("sidebar-more", [&] {
            state.moreNavExpanded = !state.moreNavExpanded;
            return true;
        });
        commands::setHandler("queue", [&] {
            state.queueDrawerOpen = !state.queueDrawerOpen;
            return true;
        });
        commands::setHandler("friend-activity", [&] { state.route = ot::ui::Route::Social; return true; });
        commands::setHandler("listen-together", [&] { state.route = ot::ui::Route::Social; return true; });
        commands::setHandler("lyrics-earlier", [&] {
            state.requestLyricsOffsetDeltaMs -= 250;
            return true;
        });
        commands::setHandler("lyrics-later", [&] {
            state.requestLyricsOffsetDeltaMs += 250;
            return true;
        });
        commands::setHandler("mini-player", [&] {
            toggleMiniPlayer();
            return true;
        });
        commands::setHandler("show-window", [&] {
            if (::IsWindowVisible(window.hwnd()) && !::IsIconic(window.hwnd()) &&
                ::GetForegroundWindow() == window.hwnd()) {
                if (tray && tray->added() && settings.flag("closeToTray")) ::ShowWindow(window.hwnd(), SW_HIDE);
                else ::ShowWindow(window.hwnd(), SW_MINIMIZE);
            } else {
                restoreMainWindow();
            }
            return true;
        });
        commands::setHandler("toggle-theme", [&] {
            state.themeMode = (state.themeMode + 1) % 3;
            state.requestThemeChange = true;
            return true;
        });
        commands::setHandler("zoom-in", [&] { return stepZoomDir(1); });
        commands::setHandler("zoom-out", [&] { return stepZoomDir(-1); });
        commands::setHandler("zoom-reset", [&] { return applyZoomPercent(100); });
        commands::setHandler("mini-strip", [&] {
            ::PostMessageW(window.hwnd(), kMiniPlayerMenuMessage, kMiniModeStrip, 0);
            return true;
        });
        commands::setHandler("mini-square", [&] {
            ::PostMessageW(window.hwnd(), kMiniPlayerMenuMessage, kMiniModeSquare, 0);
            return true;
        });
        commands::setHandler("mini-wide", [&] {
            ::PostMessageW(window.hwnd(), kMiniPlayerMenuMessage, kMiniModeWide, 0);
            return true;
        });
        commands::setHandler("mini-on-top", [&] {
            ::PostMessageW(window.hwnd(), kMiniPlayerMenuMessage, kMiniToggleOnTop, 0);
            return true;
        });
        commands::setHandler("video-mode", [&] {
            state.requestToggleVideoMode = true;
            return true;
        });
        commands::setHandler("video-window", [&] {
            state.requestToggleVideoWindow = true;
            return true;
        });
        commands::setHandler("toggle-sidebar", [&] {
            state.sidebarCollapsed = !state.sidebarCollapsed;
            state.requestSidebarPreferencesChange = true;
            return true;
        });
        commands::setHandler("visualizer", [&] {
            state.requestToggleVisualizer = true;
            return true;
        });
        commands::setHandler("compact-lists", [&] {
            state.compactLists = !state.compactLists;
            state.requestBehaviorSettingsChange = true;
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              state.compactLists ? ot::core::trW(L"Compact track lists enabled.") : ot::core::trW(L"Comfortable track lists enabled."),
                              ot::core::nowUnixMs());
            return true;
        });
        auto applyMusicSpeed = [&](float nextSpeed) {
            state.musicSpeed = std::clamp(std::round(nextSpeed * 20.0f) / 20.0f, 0.5f, 2.0f);
            settings.set("musicSpeed", state.musicSpeed);
            if (playback) playback->setPlaybackSpeed(state.musicSpeed);
            wchar_t buf[48]{};
            std::swprintf(buf, 48, L"Playback speed: %.2gx", state.musicSpeed);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, buf, ot::core::nowUnixMs());
        };
        commands::setHandler("speed-up", [&] {
            applyMusicSpeed(state.musicSpeed + 0.25f);
            return true;
        });
        commands::setHandler("speed-down", [&] {
            applyMusicSpeed(state.musicSpeed - 0.25f);
            return true;
        });
        commands::setHandler("speed-normal", [&] {
            applyMusicSpeed(1.0f);
            return true;
        });
        commands::setHandler("smart-shuffle", [&] {
            state.smartShuffle = !state.smartShuffle;
            if (state.smartShuffle && !state.queueShuffle) state.queueShuffle = true;
            state.requestBehaviorSettingsChange = true;
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              state.smartShuffle
                                  ? ot::core::trW(L"Smart shuffle active — interleaving TasteModel picks.")
                                  : ot::core::trW(L"Smart shuffle disabled."),
                              ot::core::nowUnixMs());
            return true;
        });
        commands::setHandler("preview", [&] {
            if (playback && playback->previewActive()) {
                playback->stopPreview();
                state.previewActive = false;
                state.previewTrackId.clear();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Preview stopped."), ot::core::nowUnixMs());
                return true;
            }
            if (!state.currentTrackPath.empty()) {
                const fs::path p = ot::core::toWide(state.currentTrackPath);
                const int64_t startMs = ot::audio::computePreviewStartMs(state.playbackDurationMs, {});
                std::string err;
                if (playback && playback->startPreviewFile(p, state.currentTrackId, startMs, 1.0f, &err)) {
                    state.previewActive = true;
                    state.previewTrackId = state.currentTrackId;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Previewing 20s (press P to stop)."), ot::core::nowUnixMs());
                    return true;
                }
            }
            if (playback && (!state.currentTrackId.empty() || !state.nowPlayingTitle.empty())) {
                ot::audio::CloudTrackRequest req;
                req.trackId = state.currentTrackId;
                req.videoId = extractTrackVideoId(state.currentTrackPath);
                if (req.videoId.empty() && state.currentTrackId.starts_with("yt:"))
                    req.videoId = state.currentTrackId.substr(3);
                else if (req.videoId.empty() && state.currentTrackId.size() == 11)
                    req.videoId = state.currentTrackId;
                req.title = ot::core::toUtf8(state.nowPlayingTitle);
                req.artist = ot::core::toUtf8(state.nowPlayingArtist);
                req.album = ot::core::toUtf8(state.nowPlayingAlbum);
                req.durationHintMs = state.playbackDurationMs;
                const int64_t startMs = ot::audio::computePreviewStartMs(state.playbackDurationMs, {});
                std::string err;
                if (playback->startPreviewOnline(std::move(req), startMs, 1.0f, &err)) {
                    state.previewActive = true;
                    state.previewTrackId = state.currentTrackId;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Buffering 20s preview…"), ot::core::nowUnixMs());
                    return true;
                }
            }
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              ot::core::trW(L"Select a track to preview 20s."), ot::core::nowUnixMs());
            return true;
        });
        commands::setHandler("recognize-song", [&] {
            ensureWave2cStoresLoaded(history.entries());
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RecognizeSong);
            state.requestStartRecognize = true;
            return true;
        });

        auto paletteHideAi = std::make_shared<std::atomic<bool>>(state.aiFilter == "hide");
        auto paletteUseMb = std::make_shared<std::atomic<bool>>(
            state.searchFilter == ot::ui::SearchFilterMode::MusicBrainz);
        auto enqueueBatchAndPlay = [&](std::vector<ot::core::QueueItem> items) {
            if (items.empty()) return;
            const int firstAddedOrder = static_cast<int>(queueStore.activeQueue().order.size());
            for (auto& qi : items) queueStore.enqueue(std::move(qi));
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            playQueueOrderSlot(firstAddedOrder, true);
        };
        auto queueItemFromFields = [](const std::string& id, std::wstring_view title, std::wstring_view artist,
                                      std::wstring_view album, std::wstring_view localPath,
                                      std::wstring_view coverSource, int64_t durationMs) {
            ot::core::QueueItem qi;
            qi.id = id;
            qi.name = ot::core::toUtf8(title);
            qi.artist = ot::core::toUtf8(artist);
            qi.album = ot::core::toUtf8(album);
            qi.localPath = ot::core::toUtf8(localPath);
            qi.coverUrl = ot::core::toUtf8(coverSource);
            qi.durationMs = static_cast<int>(std::clamp<int64_t>(
                durationMs, 0, (std::numeric_limits<int>::max)()));
            return qi;
        };

        ot::app::CommandPaletteHost paletteHost;
        paletteHost.window = &uiWindow;
        paletteHost.state = &state;
        paletteHost.invalidateMainWindow = [&] {
            if (window.hwnd()) {
                ::PostMessageW(window.hwnd(), kInitialLaunchRequestMessage, 0, 0);
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
        };
        paletteHost.postToUi = [asyncDispatcher](std::function<void()> fn) {
            if (!fn) return;
            asyncDispatcher->postUi(std::move(fn));
        };
        paletteHost.catalogSearch = [contentFilter, paletteHideAi, paletteUseMb, &state](
                                        const std::string& query, const YoutubeExplode::CancellationToken& ct) {
            (void)state; // read only atomic snapshots below on the worker thread
            ot::app::PaletteCatalogResult out;
            try {
                if (paletteUseMb->load(std::memory_order_acquire)) {
                    const auto res = ot::mb::search(query, 6);
                    out.tracks = res.tracks;
                    out.albums = res.albums;
                    out.artists = res.artists;
                } else {
                    const auto res = ot::ytm::searchQuick(query, 6, ct);
                    out.tracks = res.tracks;
                    out.albums = res.albums;
                    out.artists = res.artists;
                }
                if (contentFilter && paletteHideAi->load(std::memory_order_acquire)) {
                    std::erase_if(out.tracks, [&](const ot::catalog::Track& t) {
                        return contentFilter->isCertainAi({"", t.artistLine()});
                    });
                    std::erase_if(out.artists, [&](const ot::catalog::Artist& a) {
                        return contentFilter->isCertainAi({a.id, a.name});
                    });
                }
            } catch (const YoutubeExplode::Exceptions::OperationCanceledException&) {
            } catch (const std::exception& ex) {
                out.error = ex.what();
            }
            return out;
        };
        paletteHost.onTrackAction = [&](const ot::catalog::Track& track, bool enqueue) {
            if (enqueue) {
                ot::core::QueueItem qi;
                qi.id = track.id;
                qi.videoId = track.videoId;
                qi.name = track.name;
                qi.artist = track.artistLine();
                qi.album = track.album.name;
                qi.localPath = track.localPath;
                if (!track.album.images.empty()) qi.coverUrl = track.album.images.front().url;
                qi.durationMs = track.durationMs;
                queueStore.enqueue(std::move(qi));
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                return;
            }
            state.requestPlayTrack.active = true;
            state.requestPlayTrack.trackId = track.id;
            state.requestPlayTrack.videoId = track.videoId;
            state.requestPlayTrack.localPath = ot::core::toWide(track.localPath);
            state.requestPlayTrack.title = ot::core::toWide(track.name);
            state.requestPlayTrack.artist = ot::core::toWide(track.artistLine());
            state.requestPlayTrack.album = ot::core::toWide(track.album.name);
            if (!track.album.images.empty())
                state.requestPlayTrack.coverSource = ot::core::toWide(track.album.images.front().url);
            state.requestPlayTrack.durationMs = track.durationMs;
        };
        paletteHost.onAlbumAction = [&](const std::string& albumId, const std::wstring& title, bool play) {
            if (albumId.rfind("lib-album:", 0) == 0) {
                state.route = ot::ui::Route::Library;
                state.libraryTab = ot::ui::LibraryTab::Albums;
                state.libraryHighlightTrack = title;
                if (play) {
                    const std::wstring target = ot::app::shortcuts::fold(title);
                    std::vector<ot::core::QueueItem> items;
                    std::set<std::wstring> seen;
                    for (const auto& t : state.likedTracks) {
                        if (ot::app::shortcuts::fold(t.album) == target &&
                            seen.insert(ot::app::shortcuts::fold(t.title + L"|" + t.artist)).second) {
                            items.push_back(queueItemFromFields(t.id, t.title, t.artist, t.album, t.localPath,
                                                                t.coverSource, t.durationMs));
                        }
                    }
                    for (const auto& h : state.libraryHistory) {
                        if (ot::app::shortcuts::fold(h.album) == target &&
                            seen.insert(ot::app::shortcuts::fold(h.track + L"|" + h.artist)).second) {
                            items.push_back(queueItemFromFields(h.id, h.track, h.artist, h.album, h.localPath,
                                                                h.coverSource, h.durationMs));
                        }
                    }
                    enqueueBatchAndPlay(std::move(items));
                }
                return;
            }
            if (play) {
                startBrowseCollection(albumId, "album");
                return;
            }
            state.albumBackRoute = state.route;
            state.albumName = title;
            state.requestOpenAlbumId = albumId;
            state.route = ot::ui::Route::Album;
        };
        paletteHost.onArtistAction = [&](const std::string& artistId, const std::wstring& name) {
            if (artistId.rfind("lib-artist:", 0) == 0) {
                state.route = ot::ui::Route::Library;
                state.libraryTab = ot::ui::LibraryTab::Artists;
                state.libraryHighlightTrack = name;
                return;
            }
            state.artistBackRoute = state.route;
            state.artistName = name;
            state.requestOpenArtistId = artistId;
            state.route = ot::ui::Route::Artist;
        };
        paletteHost.onPlaylistAction = [&](const std::string& playlistId, bool play) {
            state.selectedPlaylistId = playlistId;
            state.selectedPlaylistIndex = 0;
            state.route = ot::ui::Route::Playlists;
            for (std::size_t i = 0; i < state.localPlaylists.size(); ++i) {
                const auto& p = state.localPlaylists[i];
                if (p.id != playlistId) continue;
                state.selectedPlaylistIndex = i;
                if (!play) return;
                std::vector<ot::core::QueueItem> items;
                items.reserve(p.tracks.size());
                for (const auto& t : p.tracks)
                    items.push_back(queueItemFromFields(t.id, t.title, t.artist, t.album, t.localPath, {}, t.durationMs));
                enqueueBatchAndPlay(std::move(items));
                break;
            }
        };
        paletteHost.onLikedAction = [&](bool play) {
            state.route = ot::ui::Route::LikedSongs;
            if (!play) return;
            std::vector<ot::core::QueueItem> items;
            items.reserve(state.likedTracks.size());
            for (const auto& t : state.likedTracks)
                items.push_back(queueItemFromFields(t.id, t.title, t.artist, t.album, t.localPath, t.coverSource,
                                                    t.durationMs));
            enqueueBatchAndPlay(std::move(items));
        };
        paletteHost.onSetThemeMode = [&](int mode) {
            state.themeMode = mode;
            state.requestThemeChange = true;
        };
        paletteHost.onSelectThemePreset = [&](const std::string& preset, bool light) {
            if (light) state.themeLight = preset;
            else state.themeDark = preset;
            state.themeMode = light ? 1 : 0;
            state.requestThemeChange = true;
        };
        paletteHost.onOpenSettingsCard = [&](const std::string& cardId) {
            if (!ot::ui::scrollSettingsToCard(state, cardId)) state.route = ot::ui::Route::Settings;
        };
        paletteHost.onQuitApp = [&] {
            allowRealClose = true;
            if (window.hwnd()) ::PostMessageW(window.hwnd(), WM_CLOSE, 0, 0);
        };
        ot::app::configureCommandPalette(std::move(paletteHost));

        // Keep atomic snapshots updated when toggling the palette (Ctrl+K handler above runs before every open).
        commands::setHandler("command-palette", [&, paletteHideAi, paletteUseMb] {
            paletteHideAi->store(state.aiFilter == "hide", std::memory_order_release);
            paletteUseMb->store(state.searchFilter == ot::ui::SearchFilterMode::MusicBrainz,
                                std::memory_order_release);
            ot::app::toggleCommandPalette();
            return true;
        });
    }
    bool mouseLeaveTracking = false;
    bool coverBackdropTimerActive = false;
    bool downloadRefreshTimerActive = false;
    ot::ui::Route observedRoute = state.route;
    ot::ui::PageScrollHistory pageScrollHistory;
    const auto hasActiveDownloads = [&] {
        if (!downloadQueue) return false;
        for (const auto& item : downloadQueue->snapshot()) {
            if (item.status == ot::audio::downloads::DownloadQueueStatus::Queued ||
                item.status == ot::audio::downloads::DownloadQueueStatus::Running) {
                return true;
            }
        }
        return false;
    };
    const auto syncDownloadRefreshTimer = [&] {
        const bool needFastTick =
            downloadQueue && window.hwnd() &&
            (state.playbackPlaying || state.playbackConnecting || state.searchInProgress || state.searchLoadingMore ||
             pendingRadioStation.has_value() || hasActiveDownloads() || settings.dirtySinceMs() > 0);
        if (needFastTick == downloadRefreshTimerActive) return;
        if (needFastTick) {
            downloadRefreshTimerActive = ::SetTimer(window.hwnd(), kDownloadRefreshTimer, 200, nullptr) != 0;
        } else {
            ::KillTimer(window.hwnd(), kDownloadRefreshTimer);
            downloadRefreshTimerActive = false;
        }
    };
    const auto runOfflineAutoSync = [&] {
        if (!downloadQueue || !ot::app::qa::fixtureRoot().empty()) return;
        if (state.syncPaused || !ot::core::NetworkWatch::isOnline()) return;
        ensureWave2cStoresLoaded(history.entries());
        auto rules = downloadSyncStore.rules();
        if (state.syncCapGb > 0) {
            const uint64_t settingsCapMb = static_cast<uint64_t>(state.syncCapGb) * 1024ULL;
            rules.storageCapMb = rules.storageCapMb > 0 ? (std::min)(rules.storageCapMb, settingsCapMb) : settingsCapMb;
        }
        if (const auto sc = settings.raw().find("syncedCollectionIds"); sc != settings.raw().end() && sc->is_array()) {
            for (const auto& id : *sc) {
                if (id.is_string()) {
                    const std::string s = id.get<std::string>();
                    if (std::find(rules.syncedPlaylistIds.begin(), rules.syncedPlaylistIds.end(), s) ==
                        rules.syncedPlaylistIds.end()) {
                        rules.syncedPlaylistIds.push_back(s);
                    }
                }
            }
        }
        rules.pauseOnMetered = !state.syncOnMetered;
        if (!rules.syncLikedSongs && rules.syncedPlaylistIds.empty()) return;
        std::vector<ot::core::SyncCandidate> candidates;
        std::unordered_map<std::string, ot::audio::downloads::DownloadJobRequest> reqById;
        uint64_t existingBytes = 0;
        int64_t order = 0;
        auto addCand = [&](const std::string& id, const std::string& vid, const std::wstring& title,
                           const std::wstring& artist, const std::wstring& album, int64_t durationMs,
                           const std::string& sourceId) {
            if (vid.empty()) return;
            const std::string tUtf8 = ot::core::toUtf8(title);
            const std::string aUtf8 = ot::core::toUtf8(artist);
            const auto existingPath = downloadQueue->findCompletedPath(vid, tUtf8, aUtf8);
            const bool done = existingPath.has_value() || downloadQueue->hasDuplicate(vid, tUtf8, aUtf8);
            uint64_t est = 8ULL * 1024ULL * 1024ULL;
            if (existingPath) {
                std::error_code ec;
                const auto sz = fs::file_size(*existingPath, ec);
                if (!ec && sz > 0) { est = sz; existingBytes += sz; }
            }
            candidates.push_back({id, sourceId, est, done, order++});
            ot::audio::downloads::DownloadJobRequest req;
            req.videoId = vid;
            req.title = tUtf8;
            req.artistLine = aUtf8;
            req.album = ot::core::toUtf8(album);
            req.trackDurationMs = durationMs;
            req.metadata.title = tUtf8;
            if (!aUtf8.empty()) req.metadata.artists.push_back(aUtf8);
            req.metadata.album = req.album;
            reqById[id] = std::move(req);
        };
        if (rules.syncLikedSongs) {
            for (const auto& t : state.likedTracks) {
                std::string vid = t.id.rfind("yt:", 0) == 0 ? t.id.substr(3) : std::string{};
                addCand(t.id, vid, t.title, t.artist, t.album, t.durationMs, "liked");
            }
        }
        for (const auto& pid : rules.syncedPlaylistIds) {
            for (const auto& pl : state.localPlaylists) {
                if (pl.id != pid) continue;
                for (const auto& t : pl.tracks) {
                    std::string vid = t.id.rfind("yt:", 0) == 0 ? t.id.substr(3) : std::string{};
                    addCand(t.id, vid, t.title, t.artist, t.album, t.durationMs, pid);
                }
            }
        }
        const auto plan = ot::core::computeDownloadSyncPlan(rules, candidates, existingBytes);
        std::vector<ot::audio::downloads::DownloadJobRequest> batch;
        for (const auto& tid : plan.toDownload) {
            if (auto it = reqById.find(tid); it != reqById.end()) batch.push_back(it->second);
        }
        if (!batch.empty()) {
            downloadQueue->enqueueBulk(std::move(batch), settings);
            refreshDownloadRows(state, *downloadQueue);
            syncDownloadRefreshTimer();
        }
        if (state.syncRemoveDropped && !plan.toEvict.empty()) {
            const auto snap = downloadQueue->snapshot();
            for (const auto& tid : plan.toEvict) {
                const std::string vid = tid.rfind("yt:", 0) == 0 ? tid.substr(3) : tid;
                for (const auto& item : snap) {
                    if (item.videoId == vid && item.status == ot::audio::downloads::DownloadQueueStatus::Completed) {
                        downloadQueue->removeRecord(item.id, /*deleteFile=*/true);
                        break;
                    }
                }
            }
            refreshDownloadRows(state, *downloadQueue);
        }
    };
    auto coverLoadedMsgPending = std::make_shared<std::atomic<bool>>(false);
    if (window.hwnd()) {
        ot::gfx::CoverImageCache::get().setOnLoaded([hwnd = window.hwnd(), coverLoadedMsgPending] {
            if (hwnd && !coverLoadedMsgPending->exchange(true, std::memory_order_acq_rel)) {
                ::PostMessageW(hwnd, kCoverLoadedMessage, 0, 0);
            }
        });
    }
    const auto animNowMs = []() -> uint64_t {
        return static_cast<uint64_t>(std::llround(ot::gfx::FrameClock::nowMs()));
    };
    const auto syncCoverBackdropTimer = [&] {
        const bool shouldRun = playback && (state.playbackPlaying || state.playbackConnecting);
        if (shouldRun == coverBackdropTimerActive) return;
        if (shouldRun) {
            state.coverBackdropTimeMs = animNowMs();
            coverBackdropTimerActive = ::SetTimer(window.hwnd(), kCoverBackdropTimer, 50, nullptr) != 0;
        } else {
            ::KillTimer(window.hwnd(), kCoverBackdropTimer);
            coverBackdropTimerActive = false;
        }
    };
    ot::app::commands::setHandler("lyrics-fullscreen", [&] {
        ot::ui::toggleShellOverlay(state, ot::ui::ShellOverlayId::LyricsFullscreen);
        state.lyricsFullscreenScrollOffset = 0;
        syncCoverBackdropTimer();
        return true;
    });
    const auto startLyricsPickerSearch = [&] {
        auto query = buildLyricsQuery();
        ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::LyricsPicker);
        state.lyricsPickerSearching = true;
        state.lyricsPickerChoices.clear();
        state.lyricsPickerError.clear();
        if (query.title.empty()) {
            state.lyricsPickerSearching = false;
            state.lyricsPickerError = L"Start playing a track with a title to match lyrics.";
            return;
        }
        const uint64_t seq = ++lyricsPickerSeq;
        const HWND parent = window.hwnd();
        try {
            if (!asyncDispatcher->dispatch([asyncDispatcher, parent, seq, query = std::move(query), lyricsShuttingDown] {
                if (lyricsShuttingDown->load(std::memory_order_relaxed)) return;
                auto done = std::make_unique<LyricsPickerCompletion>();
                done->seq = seq;
                done->trackKey = query.cacheKey;
                try {
                    done->hits = ot::lyrics::searchAllLyricsSources(query);
                } catch (const std::exception& ex) {
                    done->error = ex.what();
                }
                if (lyricsShuttingDown->load(std::memory_order_relaxed)) return;
                asyncDispatcher->postCompletion(kLyricsPickerLoadedMessage, std::move(done));
            })) throw std::runtime_error("Background dispatcher unavailable.");
        } catch (...) {
            state.lyricsPickerSearching = false;
        }
    };
    const auto trimWide = [](std::wstring value) {
        while (!value.empty() && (value.front() == L' ' || value.front() == L'\t' ||
                                  value.front() == L'\r' || value.front() == L'\n'))
            value.erase(value.begin());
        while (!value.empty() && (value.back() == L' ' || value.back() == L'\t' ||
                                  value.back() == L'\r' || value.back() == L'\n'))
            value.pop_back();
        return value;
    };
    const auto applyProxySettings = [&](bool showErrorToast) {
        state.proxyInputsDirty = false;
        state.proxyHost = trimWide(std::move(state.proxyHost));
        state.proxyUser = trimWide(std::move(state.proxyUser));
        state.proxyPort = trimWide(std::move(state.proxyPort));
        const std::string normalizedMode =
            (state.proxyMode == "off" || state.proxyMode == "http" || state.proxyMode == "socks5")
                ? state.proxyMode : "system";
        state.proxyMode = normalizedMode;
        if (const auto parsedPort = ot::ui::parseProxyPort(state.proxyPort)) {
            state.proxyError.clear();
            state.proxyPort = *parsedPort > 0 ? std::to_wstring(*parsedPort) : std::wstring{};
            settings.set("proxyPort", *parsedPort);
        } else {
            state.proxyError = L"Proxy port must be between 1 and 65535.";
            if (showErrorToast)
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.proxyError, ot::core::nowUnixMs());
        }
        settings.set("proxyMode", state.proxyMode);
        settings.set("proxyHost", ot::core::toUtf8(state.proxyHost));
        settings.set("proxyUser", ot::core::toUtf8(state.proxyUser));
        settings.set("proxyBypassLocal", state.proxyBypassLocal);
        if (!state.proxyPassword.empty()) {
            const std::string utf8Password = ot::core::toUtf8(state.proxyPassword);
            if (ot::core::Secret::write(appPaths.proxySecrets, utf8Password)) {
                state.proxyPasswordSaved = true;
                state.proxyPassword.clear();
            } else if (showErrorToast) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Could not save proxy password."),
                                  ot::core::nowUnixMs());
            }
        }
        ot::core::HttpClient::get().rebuild();
    };
    const auto startUpdateCheck = [&] {
        if (state.updateBusy) return;
        state.updateBusy = true;
        state.updateDownloading = false;
        state.updateStatus = L"Checking GitHub Releases…";
        const HWND parent = window.hwnd();
        asyncDispatcher->dispatch([asyncDispatcher, parent] {
            auto completion = std::make_unique<UpdateCheckCompletion>();
            try {
                completion->result = ot::updater::checkForUpdates(
                    OT_APP_VERSION, ot::updater::kLatestReleaseUrl, completion->error);
            } catch (const std::exception& ex) {
                completion->error = ex.what();
            }
            asyncDispatcher->postCompletion(kUpdateCheckFinishedMessage, std::move(completion));
        });
    };
    const auto startUpdateDownload = [&] {
        if (state.updateBusy || !state.updateAvailable) return;
        const auto* selected = ot::updater::pickInstallerAsset(pendingUpdateRelease);
        if (!selected) {
            state.updateStatus = L"This release has no Windows x64 setup asset.";
            state.updateAvailable = false;
            return;
        }
        std::wstring executable(32768, L'\0');
        const DWORD length = ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (length == 0 || length >= executable.size()) {
            state.updateStatus = L"Could not locate the installed OmniTune folder.";
            return;
        }
        executable.resize(length);
        const fs::path installDirectory = fs::path(executable).parent_path();
        const ot::updater::ReleaseInfo release = pendingUpdateRelease;
        const ot::updater::ReleaseAsset asset = *selected;
        auto task = std::make_shared<UpdateDownloadTask>();
        task->total.store(asset.size, std::memory_order_relaxed);
        updateDownloadTask = task;
        state.updateBusy = true;
        state.updateDownloading = true;
        state.updateProgressPercent = 0;
        state.updateStatus = L"Preparing the verified setup download…";
        ::SetTimer(window.hwnd(), kUpdateProgressTimer, 200, nullptr);
        const HWND parent = window.hwnd();
        asyncDispatcher->dispatch([asyncDispatcher, parent, task, release, asset, installDirectory] {
            auto completion = std::make_unique<UpdateDownloadCompletion>();
            completion->installDirectory = installDirectory;
            ot::updater::downloadInstaller(release, asset, task->cancelled,
                [task](int64_t done, int64_t total) {
                    task->done.store(done, std::memory_order_relaxed);
                    if (total > 0) task->total.store(total, std::memory_order_relaxed);
                }, completion->installer, completion->error);
            asyncDispatcher->postCompletion(kUpdateDownloadFinishedMessage, std::move(completion));
        });
    };
    window.setImeCaretRect([&](ot::gfx::Rect& r) {
        if (auto* f = uiWindow.focusedWidget(); f && f->caretRect(r)) return true;
        return false;
    });
    window.setCursorProvider([]() -> LPCWSTR { return IDC_ARROW; });
    window.setInput([&](UINT message, WPARAM wparam, LPARAM lparam) {
        if (message == kAsyncDispatchMessage) {
            asyncDispatcher->drainUi();
            return true;
        }
        if (thumbBar && thumbBar->handleMessage(message, wparam, lparam)) return true;
        if (message == WM_ACTIVATE) {
            uiWindow.setActive(LOWORD(wparam) != WA_INACTIVE);
            return false;
        }
        if (message == WM_IME_STARTCOMPOSITION) {
            uiWindow.placeImeWindows();
            return false;
        }
        if (message == shellCommandMsg && shellCommandMsg != 0) {
            const auto cmd = static_cast<ot::winshell::Command>(wparam);
            if (cmd == ot::winshell::Command::PlayPause) state.requestTogglePlayback = true;
            else if (cmd == ot::winshell::Command::Next) {
                if (songNotifier) songNotifier->noteMediaControl();
                advanceQueue(1);
            } else if (cmd == ot::winshell::Command::Previous) {
                if (songNotifier) songNotifier->noteMediaControl();
                advanceQueue(-1);
            } else if (cmd == ot::winshell::Command::Mini) {
                openMiniPlayer();
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kSmtcEventMessage && smtc) {
            smtc->pollEvents();
            return true;
        }
        if (message == kToastActionMessage && songNotifier) {
            songNotifier->pollActions();
            return true;
        }
        if (message == WM_HOTKEY && ot::app::commands::handleHotkey(wparam)) {
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == WM_CLOSE && options.screenshot.empty() && !options.perf &&
            settings.flag("closeToTray") && !allowRealClose && tray && tray->added()) {
            ::ShowWindow(window.hwnd(), SW_HIDE);
            return true;
        }
        if (message == WM_DPICHANGED) {
            if (windowIcon) windowIcon->apply(accentRgbFromState());
            if (tray) tray->refreshThemeOrDpi();
            return false; // allow Window::handle to execute DPI resize + renderer scaling
        }
        if (message == WM_TIMER && songNotifier) songNotifier->handleTimer(wparam);
        if (message == WM_TIMER && wparam == kUpdateAutoCheckTimer) {
            ::KillTimer(window.hwnd(), kUpdateAutoCheckTimer);
            const int64_t now = ot::core::nowUnixSeconds();
            const int64_t last = settings.integer("lastUpdateCheck");
            if (state.updateCheckEnabled && (last <= 0 || now < last || now - last >= 86'400))
                startUpdateCheck();
            return true;
        }
        if (message == WM_TIMER && wparam == kUpdateProgressTimer) {
            if (updateDownloadTask) {
                const int64_t total = updateDownloadTask->total.load(std::memory_order_relaxed);
                const int64_t done = updateDownloadTask->done.load(std::memory_order_relaxed);
                if (total > 0)
                    state.updateProgressPercent = static_cast<int>(std::clamp<int64_t>(done * 100 / total, 0, 100));
                state.updateStatus = L"Downloading verified installer…";
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
            return true;
        }
        if (message == kUpdateCheckFinishedMessage) {
            std::unique_ptr<UpdateCheckCompletion> completion(
                reinterpret_cast<UpdateCheckCompletion*>(lparam));
            state.updateBusy = false;
            if (!completion || !completion->error.empty()) {
                state.updateAvailable = false;
                state.updateStatus = completion ? L"Update check failed: " + ot::core::toWide(completion->error)
                                                : L"Update check failed.";
            } else {
                settings.set("lastUpdateCheck", ot::core::nowUnixSeconds());
                settings.markDirty();
                if (completion->result.status == ot::updater::CheckStatus::Available) {
                    pendingUpdateRelease = std::move(completion->result.release);
                    const std::string skipped = settings.text("skippedVersion");
                    const bool isSkipped = !skipped.empty() &&
                        ot::core::compareVersions(skipped, pendingUpdateRelease.version) == 0;
                    state.updateVersion = ot::core::toWide(pendingUpdateRelease.version);
                    const std::string notes = pendingUpdateRelease.notes.substr(0, 1200);
                    state.updateNotes = ot::core::toWide(notes);
                    state.updateAvailable = !isSkipped;
                    state.updateStatus = isSkipped ? L"This release is skipped." : L"A new version is ready to install.";
                    if (!isSkipped)
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                          L"OmniTune " + state.updateVersion + L" is available in Settings.",
                                          ot::core::nowUnixMs(), 7000);
                } else if (completion->result.status == ot::updater::CheckStatus::NoReleases) {
                    state.updateAvailable = false;
                    state.updateNotes.clear();
                    state.updateStatus = L"No public GitHub release is available.";
                } else {
                    state.updateAvailable = false;
                    state.updateNotes.clear();
                    state.updateStatus = L"OmniTune is up to date (v" OT_APP_VERSION_WIDE L").";
                }
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kUpdateDownloadFinishedMessage) {
            ::KillTimer(window.hwnd(), kUpdateProgressTimer);
            std::unique_ptr<UpdateDownloadCompletion> completion(
                reinterpret_cast<UpdateDownloadCompletion*>(lparam));
            state.updateBusy = false;
            state.updateDownloading = false;
            updateDownloadTask.reset();
            if (!completion || !completion->error.empty()) {
                state.updateAvailable = true;
                state.updateStatus = completion ? L"Update not installed: " + ot::core::toWide(completion->error)
                                                : L"Update download did not complete.";
            } else {
                std::string launchError;
                if (ot::updater::launchSetup(completion->installer, completion->installDirectory, launchError)) {
                    state.updateStatus = L"Starting the verified setup…";
                    allowRealClose = true;
                    ::PostMessageW(window.hwnd(), WM_CLOSE, 0, 0);
                } else {
                    state.updateAvailable = true;
                    state.updateStatus = L"Could not start the setup: " + ot::core::toWide(launchError);
                }
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }

        if (message == kVideoWindowCloseMessage) {
            state.videoWindowOpen = false;
            syncVideoTimer();
            return true;
        }
        if (message == kVideoResolveFinishedMessage) {
            std::unique_ptr<VideoResolveCompletion> res(reinterpret_cast<VideoResolveCompletion*>(lparam));
            if (res && res->generation == videoGeneration && state.videoModeActive) {
                state.videoLoading = false;
                if (res->ok) {
                    currentVideoStreamId = res->videoId;
                    activeVideoSource = res->source;
                    activeVideoTimeMap.setAnchors(res->anchors);
                    state.videoUsingOfficial = res->usingOfficial;
                    state.videoPickerCurrentId = res->videoId;
                    state.videoStatusText.clear();
                    videoPlayer = std::make_unique<ot::video::VideoPlayer>(activeVideoSource, window.renderer(),
                                                                           state.playbackPositionMs, videoSoftwareMode);
                    videoPlayer->setSyncParams(activeVideoTimeMap, {}, 0, 1.0);
                    syncVideoTimer();
                } else {
                    state.videoStatusText = res->statusText;
                }
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            if (videoWindow->hwnd()) ::InvalidateRect(videoWindow->hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kOfficialCandidatesFinishedMessage) {
            std::unique_ptr<OfficialCandidatesCompletion> cand(reinterpret_cast<OfficialCandidatesCompletion*>(lparam));
            if (cand && cand->trackKey == (state.currentTrackPath + "|" + state.currentTrackId)) {
                state.videoPickerSearching = false;
                state.videoPickerChoices.clear();
                for (const auto& c : cand->candidates) {
                    ot::ui::ShellState::OfficialVideoChoice item;
                    item.videoId = c.videoId;
                    item.title = ot::core::toWide(c.title);
                    item.channel = ot::core::toWide(c.channel);
                    item.officialHint = c.officialHint;
                    if (c.durationSec > 0) {
                        const int m = c.durationSec / 60;
                        const int s = c.durationSec % 60;
                        wchar_t buf[16]{};
                        std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%d:%02d", m, s);
                        item.duration = buf;
                    }
                    state.videoPickerChoices.push_back(std::move(item));
                }
            }
            return true;
        }
        if (message == kLyricsLoadedMessage) {
            std::unique_ptr<LyricsFetchCompletion> done(reinterpret_cast<LyricsFetchCompletion*>(lparam));
            if (done && done->seq == lyricsFetchSeq.load() && done->trackKey == state.lyricsTrackKey) {
                state.lyricsLoading = false;
                state.lyricsNoneChosen = done->result.noneChosen;
                state.lyricsOffsetMs = done->result.offsetMs;
                state.lyricsDetectedScript = done->result.script;
                state.activeRichLyrics = done->result.found ? std::move(done->result.lyrics) : ot::lyrics::RichLyrics{};
                syncCoverBackdropTimer();
            }
            return true;
        }
        if (message == kLyricsPickerLoadedMessage) {
            std::unique_ptr<LyricsPickerCompletion> done(reinterpret_cast<LyricsPickerCompletion*>(lparam));
            if (done && done->seq == lyricsPickerSeq.load() && done->trackKey == state.lyricsTrackKey) {
                state.lyricsPickerSearching = false;
                state.lyricsPickerChoices = std::move(done->hits);
                state.lyricsPickerError = ot::core::toWide(done->error);
            }
            return true;
        }
        if (message == ot::app::RemoteController::kSyncUiMessage) {
            if (remoteController) {
                remoteController->syncUiState(state);
                remoteController->publishPlayback(state, queueStore);
            }
            return true;
        }
        if (message == ot::app::RemoteController::kCmdMessage) {
            if (remoteController) {
                remoteController->handleCmdMessage(
                    lparam, [&](const nlohmann::json& body, const std::vector<ot::catalog::Track>* listTracks,
                                std::string* toastErr) -> bool {
                        const std::string cmd = body.value("cmd", std::string{});
                        if (cmd == "toggle") {
                            if (playback && state.playbackActive) {
                                playback->toggle();
                                refreshPlaybackState(state, *playback, likedTracks);
                            } else {
                                advanceQueue(1);
                            }
                        } else if (cmd == "play") {
                            if (playback && state.playbackActive && !state.playbackPlaying) {
                                playback->toggle();
                                refreshPlaybackState(state, *playback, likedTracks);
                            } else if (!state.playbackActive) {
                                advanceQueue(1);
                            }
                        } else if (cmd == "pause") {
                            if (playback && state.playbackActive && state.playbackPlaying) {
                                playback->toggle();
                                refreshPlaybackState(state, *playback, likedTracks);
                            }
                        } else if (cmd == "prev") {
                            advanceQueue(-1);
                        } else if (cmd == "next") {
                            advanceQueue(1);
                        } else if (cmd == "seek") {
                            const int64_t ms = body.value("ms", int64_t{-1});
                            if (ms < 0) return false;
                            if (playback && state.playbackActive) {
                                playback->seekMs(ms);
                                refreshPlaybackState(state, *playback, likedTracks);
                            }
                        } else if (cmd == "volume") {
                            if (!body.contains("value") || !body["value"].is_number()) return false;
                            const float vol = std::clamp(body["value"].get<float>(), 0.0f, 1.0f);
                            state.volumePercent = static_cast<int>(std::lround(vol * 100.0f));
                            settings.set("volume", vol);
                            if (playback) playback->setVolume(vol);
                        } else if (cmd == "like") {
                            if (!playback || !state.playbackActive) {
                                if (toastErr) *toastErr = "No active track to like.";
                                return false;
                            }
                            if (!likedTracks.ready()) {
                                if (toastErr) *toastErr = "Liked Songs store is read-only.";
                                return false;
                            }
                            const auto snapshot = playback->snapshot();
                            ot::core::LikedTrack lt;
                            lt.id = state.currentTrackId.empty() ? ot::core::localTrackId(snapshot.file)
                                                                 : state.currentTrackId;
                            lt.title = snapshot.title;
                            lt.artist = snapshot.artist;
                            lt.localPath = ot::core::toUtf8(snapshot.file.wstring());
                            lt.durationMs = snapshot.durationMs;
                            const bool liked = likedTracks.toggle(lt);
                            if (likedTracks.save(appPaths.likedTracks)) {
                                state.currentTrackLiked = liked;
                                refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
                                refreshSmartListResults();
                                remoteController->publishLibrary(likedTracks, localPlaylists);
                            } else {
                                likedTracks.toggle(lt);
                                return false;
                            }
                        } else if (cmd == "shuffle") {
                            auto& q = queueStore.activeQueue();
                            q.shuffle = !q.shuffle;
                            queueStore.save(appPaths.queues);
                            syncQueueUi(state, queueStore);
                        } else if (cmd == "repeat") {
                            auto& q = queueStore.activeQueue();
                            q.repeat = (q.repeat == "Off") ? "All" : (q.repeat == "All" ? "One" : "Off");
                            queueStore.save(appPaths.queues);
                            syncQueueUi(state, queueStore);
                        } else if (cmd == "jump") {
                            const int idx = body.value("index", -1);
                            if (!playQueueOrderSlot(idx, true)) {
                                if (toastErr) *toastErr = "Queue track could not be started.";
                                return false;
                            }
                        } else if (cmd == "remove") {
                            const int idx = body.value("index", -1);
                            if (!queueStore.removeAtOrder(idx)) return false;
                            queueStore.save(appPaths.queues);
                            syncQueueUi(state, queueStore);
                        } else if (cmd == "playList" || cmd == "playNext" || cmd == "enqueue") {
                            if (!listTracks || listTracks->empty()) {
                                if (toastErr) *toastErr = "Track list is no longer available.";
                                return false;
                            }
                            const int index = body.value("index", -1);
                            const bool shuffleList = body.value("shuffle", false);
                            auto toQueueItem = [](const ot::catalog::Track& t) {
                                ot::core::QueueItem qi;
                                qi.id = t.id;
                                qi.videoId = t.videoId;
                                qi.name = t.name;
                                qi.artist = catalogArtistsText(t.artists);
                                qi.album = t.album.name;
                                qi.localPath = t.localPath;
                                qi.coverUrl = t.album.images.empty() ? std::string{} : t.album.images.front().url;
                                qi.durationMs = t.durationMs;
                                return qi;
                            };
                            if (cmd == "enqueue") {
                                if (index >= 0 && index < static_cast<int>(listTracks->size())) {
                                    queueStore.enqueue(toQueueItem((*listTracks)[static_cast<std::size_t>(index)]));
                                } else {
                                    for (const auto& t : *listTracks) queueStore.enqueue(toQueueItem(t));
                                }
                            } else if (cmd == "playNext") {
                                if (index >= 0 && index < static_cast<int>(listTracks->size())) {
                                    queueStore.playNext(toQueueItem((*listTracks)[static_cast<std::size_t>(index)]));
                                } else {
                                    for (auto it = listTracks->rbegin(); it != listTracks->rend(); ++it) {
                                        queueStore.playNext(toQueueItem(*it));
                                    }
                                }
                            } else {
                                auto& q = queueStore.activeQueue();
                                q.items.clear();
                                q.order.clear();
                                q.items.reserve(listTracks->size());
                                q.order.reserve(listTracks->size());
                                for (std::size_t i = 0; i < listTracks->size(); ++i) {
                                    q.items.push_back(toQueueItem((*listTracks)[i]));
                                    q.order.push_back(static_cast<int>(i));
                                }
                                q.shuffle = shuffleList;
                                const int targetIdx =
                                    (index >= 0 && index < static_cast<int>(q.items.size())) ? index : 0;
                                if (!q.items.empty()) playQueueOrderSlot(targetIdx, true);
                            }
                            queueStore.save(appPaths.queues);
                            syncQueueUi(state, queueStore);
                        } else {
                            return false;
                        }
                        syncShellIntegrations(true);
                        return true;
                    });
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
            return true;
        }
        if (socialPodcastController &&
            (message == ot::app::SocialPodcastController::kCastMessage ||
             message == ot::app::SocialPodcastController::kSocialMessage ||
             message == ot::app::SocialPodcastController::kPodcastMessage)) {
            socialPodcastController->handleWindowMessage(message, wparam, lparam, state, makeSocialPlaybackActions());
            if (remoteController) remoteController->publishPlayback(state, queueStore);
            syncShellIntegrations(false);
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == WM_TIMER && wparam == kVideoRefreshTimer) {
            pumpVideoFrame();
            if (state.route == ot::ui::Route::NowPlaying) ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            if (videoWindow->hwnd()) ::InvalidateRect(videoWindow->hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == ot::app::kSpotifyAuthFinishedMessage) {
            std::unique_ptr<SpotifyAuthCompletion> completion(reinterpret_cast<SpotifyAuthCompletion*>(lparam));
            state.spotifyLoginBusy = false;
            state.spotifySwitchBusy = false;
            if (completion && completion->account) {
                const auto& account = *completion->account;
                spotifySession.applyValidatedAccount(account, completion->accessToken, completion->expiresAtUnix);
                ot::spotify::SpotifyAuth::saveAccount(account);
                const auto existing = std::find_if(state.spotifyAccounts.begin(), state.spotifyAccounts.end(),
                                                   [&](const auto& saved) { return saved.id == account.accountId; });
                if (existing == state.spotifyAccounts.end())
                    state.spotifyAccounts.push_back({account.accountId, ot::core::toWide(account.displayName)});
                else
                    existing->displayName = ot::core::toWide(account.displayName);
                std::sort(state.spotifyAccounts.begin(), state.spotifyAccounts.end(),
                          [](const auto& left, const auto& right) { return left.id < right.id; });
                state.activeSpotifyAccountId = account.accountId;
                state.spotifyAccountName = ot::core::toWide(completion->account->displayName);
                state.savedStationMixes.clear();
                state.stationMixCarouselPage = 0;
                loadStationMixes(stationMixStorePath(), state);
                state.spotifyLoginError.clear();
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Spotify account connected"),
                                  ot::core::nowUnixMs());
                settings.set("activeSpotifyAccountId", completion->account->accountId);
            } else {
                state.spotifyLoginError = completion && !completion->error.empty()
                                              ? completion->error
                                              : L"Spotify account validation was interrupted.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.spotifyLoginError, ot::core::nowUnixMs());
            }
            return true;
        }
        if (message == kListenBrainzFetchFinishedMessage) {
            std::unique_ptr<ListenBrainzFetchCompletion> completion(
                reinterpret_cast<ListenBrainzFetchCompletion*>(lparam));
            state.analyticsImportBusy = false;
            if (!completion || !completion->error.empty() || completion->body.empty()) {
                state.analyticsImportStatus = completion && !completion->error.empty()
                                                  ? ot::core::toWide(completion->error)
                                                  : L"ListenBrainz returned no history.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.analyticsImportStatus,
                                  ot::core::nowUnixMs());
            } else {
                std::unordered_set<std::string> seenKeys;
                const auto streamRes = ot::core::importListenBrainzPageStreaming(completion->body, history, seenKeys);
                const std::size_t count = streamRes.added > 0 ? streamRes.added : history.importListenBrainzJson(completion->body);
                const bool saved = history.save(appPaths.history);
                refreshHistoryView();
                refreshSmartListResults();
                refreshDaylist(history.entries());
                state.analyticsImportStatus = count > 0
                                                  ? L"Imported " + std::to_wstring(count) + L" recent listens."
                                                  : L"No new listens were found for that username.";
                if (!saved) state.analyticsImportStatus += L" Could not save history.";
                ot::ui::pushToast(state, saved ? (count > 0 ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Info)
                                               : ot::ui::ToastKind::Error,
                                  state.analyticsImportStatus, ot::core::nowUnixMs());
            }
            return true;
        }
        if (message == kYearReviewSpotifyFinishedMessage) {
            std::unique_ptr<YearReviewSpotifyCompletion> completion(
                reinterpret_cast<YearReviewSpotifyCompletion*>(lparam));
            state.yearReviewExportBusy = false;
            state.yearReviewStatus = completion ? ot::core::toWide(completion->message)
                                                : L"Spotify playlist export failed.";
            ot::ui::pushToast(state, completion && completion->ok ? ot::ui::ToastKind::Success
                                                                  : ot::ui::ToastKind::Error,
                              state.yearReviewStatus, ot::core::nowUnixMs());
            return true;
        }
        if (message == kAlbumPageLoadedMessage) {
            std::unique_ptr<AlbumPageCompletion> completion(reinterpret_cast<AlbumPageCompletion*>(lparam));
            if (!completion || completion->id != state.albumId) return true;
            state.albumLoading = false;
            state.albumTracks.clear();
            ++state.collectionDataRevision;
            if (!completion->error.empty()) {
                state.albumStatus = ot::core::toWide(completion->error);
                return true;
            }
            const auto& album = completion->album;
            state.albumId = album.id.empty() ? completion->id : album.id;
            state.albumName = ot::core::toWide(album.name);
            state.albumArtist = ot::core::toWide(catalogArtistsText(album.artists));
            state.albumDate = ot::core::toWide(album.firstReleaseDate);
            state.albumLabel = ot::core::toWide(album.label);
            state.albumCover = firstCatalogImageUrl(album.images);
            state.albumTracks.reserve(album.tracks.size());
            for (const auto& track : album.tracks) {
                ot::ui::AlbumTrackUiState row;
                row.id = track.id;
                row.videoId = track.videoId;
                row.localPath = ot::core::toWide(track.localPath);
                row.title = ot::core::toWide(track.name);
                row.artist = ot::core::toWide(track.artistLine());
                row.durationMs = track.durationMs;
                row.trackNumber = track.trackNumber;
                row.explicitContent = track.explicitContent;
                row.cover = firstCatalogImageUrl(track.album.images);
                row.album = ot::core::toWide(track.album.name);
                state.albumTracks.push_back(std::move(row));
            }
            state.albumStatus = album.tracks.empty() ? L"No playable tracks listed." : L"";
            if (!state.pendingAutoPlayAlbumId.empty() && state.pendingAutoPlayAlbumId == state.albumId) {
                state.pendingAutoPlayAlbumId.clear();
                if (!state.albumTracks.empty()) {
                    const auto& track = state.albumTracks.front();
                    ot::core::QueueItem qi;
                    qi.id = track.id;
                    qi.videoId = track.videoId;
                    qi.name = ot::core::toUtf8(track.title);
                    qi.artist = ot::core::toUtf8(track.artist);
                    qi.album = ot::core::toUtf8(state.albumName);
                    qi.localPath = ot::core::toUtf8(track.localPath);
                    qi.coverUrl = ot::core::toUtf8(state.albumCover);
                    qi.durationMs = static_cast<int>(std::clamp<int64_t>(
                        track.durationMs, 0, (std::numeric_limits<int>::max)()));
                    playImmediateItem(std::move(qi));
                }
            }
            return true;
        }
        if (message == kArtistPageLoadedMessage) {
            std::unique_ptr<ArtistPageCompletion> completion(reinterpret_cast<ArtistPageCompletion*>(lparam));
            if (!completion || completion->id != state.artistId) return true;
            state.artistLoading = false;
            state.artistFollowAvailable = spotifySessionPtr->hasActiveAccount() &&
                (state.artistId.starts_with("spotify:artist:") || state.artistId.size() == 22);
            state.artistTopTracks.clear();
            state.artistAlbums.clear();
            state.artistCompilations.clear();
            state.artistSingles.clear();
            state.artistCompilations.clear();
            state.artistSimilar.clear();
            state.artistEvents.clear();
            if (!completion->error.empty()) {
                state.artistStatus = ot::core::toWide(completion->error);
            } else {
                const auto& page = completion->page;
                if (!completion->resolvedId.empty()) state.artistId = completion->resolvedId;
                state.artistName = ot::core::toWide(page.artist.name);
                state.artistIsBlocked = blacklistStore.isBlocked(state.artistId, "", "", ot::core::toUtf8(state.artistName), 0);
                state.artistBio = ot::core::toWide(page.bio);
                state.artistCountry = ot::core::toWide(!page.artist.country.empty() ? page.artist.country
                                                                                     : page.artist.disambiguation);
                state.artistMonthlyListeners = page.monthlyListeners;
                state.artistImage = firstCatalogImageUrl(page.artist.images);
                state.artistBanner = firstCatalogImageUrl(page.banner);
                for (const auto& track : page.topTracks) {
                    state.artistTopTracks.push_back({track.id, track.videoId, ot::core::toWide(track.name),
                                                      ot::core::toWide(track.album.name), track.durationMs, track.listenCount, track.explicitContent, firstCatalogImageUrl(track.album.images)});
                }
                const auto appendReleases = [](std::vector<ot::ui::ArtistReleaseUiState>& dest,
                                               const std::vector<ot::catalog::Album>& source) {
                    for (const auto& release : source) {
                        dest.push_back({release.id, ot::core::toWide(release.name), ot::core::toWide(release.year()),
                                        firstCatalogImageUrl(release.images)});
                    }
                };
                for (const auto& release : page.albums) {
                    const bool compilation = std::find(release.secondaryTypes.begin(), release.secondaryTypes.end(),
                        "Compilation") != release.secondaryTypes.end();
                    if (compilation) appendReleases(state.artistCompilations, {release});
                    else appendReleases(state.artistAlbums, {release});
                }
                appendReleases(state.artistSingles, page.singles);
                for (const auto& artist : page.similar) state.artistSimilar.push_back(ot::core::toWide(artist.name));
                for (const auto& event : page.concerts) {
                    std::wstring item = ot::core::toWide(event.title);
                    if (!event.city.empty()) item += L" • " + ot::core::toWide(event.city);
                    if (!event.startsAt.empty()) item += L" • " + ot::core::toWide(event.startsAt);
                    state.artistEvents.push_back(std::move(item));
                }
                state.artistStatus.clear();
                if (state.artistName.empty()) state.artistName = L"Artist";
            }
            return true;
        }
        if (message == kProfilePageLoadedMessage) {
            std::unique_ptr<ProfilePageCompletion> completion(reinterpret_cast<ProfilePageCompletion*>(lparam));
            state.profileLoading = false;
            state.profilePlaylists.clear();
            if (!completion || !completion->error.empty()) {
                state.profileStatus = completion ? ot::core::toWide(completion->error)
                                                 : L"Could not load the Spotify profile.";
            } else {
                const auto& profile = completion->profile;
                state.profileName = ot::core::toWide(profile.name);
                state.profileUsername = ot::core::toWide(profile.username);
                state.profileImage = firstCatalogImageUrl(profile.images);
                state.profileFollowers = profile.followers;
                state.profileFollowing = profile.following;
                state.profilePublicPlaylists = profile.publicPlaylists;
                state.profileVerified = profile.verified;
                for (const auto& playlist : completion->playlists) {
                    state.profilePlaylists.push_back({playlist.id, ot::core::toWide(playlist.name),
                        ot::core::toWide(playlist.ownerName), firstCatalogImageUrl(playlist.images),
                        playlist.totalTracks});
                }
                state.profileStatus = state.profilePlaylists.empty()
                                          ? L"No public playlists were returned for this profile."
                                          : L"Select a playlist to open it in Spotify.";
                if (state.profileName.empty())
                    state.profileStatus = L"Spotify returned an incomplete profile.";
            }
            return true;
        }
        if (message == kTrackInfoLoadedMessage) {
            std::unique_ptr<TrackInfoCompletion> completion(reinterpret_cast<TrackInfoCompletion*>(lparam));
            state.trackInfoLoading = false;
            state.trackCredits.clear();
            state.geniusFacts.clear();
            if (completion) {
                state.trackInfoProvider = ot::core::toWide(completion->credits.provider.empty()
                                                               ? "MusicBrainz"
                                                               : completion->credits.provider);
                static constexpr std::array<std::wstring_view, ot::catalog::kCreditGroups> groupNames = {
                    L"PERFORMER", L"WRITER", L"PRODUCER", L"ENGINEER", L"OTHER"};
                for (std::size_t group = 0; group < completion->credits.groups.size(); ++group) {
                    for (const auto& credit : completion->credits.groups[group]) {
                        std::wstring roles;
                        for (const auto& role : credit.roles) {
                            if (!roles.empty()) roles += L", ";
                            roles += ot::core::toWide(role);
                        }
                        state.trackCredits.push_back({std::wstring(groupNames[group]),
                                                      ot::core::toWide(credit.name), std::move(roles)});
                    }
                }
                for (const auto& match : completion->genius) {
                    state.geniusFacts.push_back({ot::core::toWide(match.title),
                        ot::core::toWide(match.mainArtist.empty() ? match.artist : match.mainArtist),
                        ot::core::toWide(match.snippet)});
                }
                state.trackInfoStatus.clear();
                if (!completion->creditsError.empty())
                    state.trackInfoStatus = L"Credits lookup: " + ot::core::toWide(completion->creditsError);
                if (!completion->geniusError.empty()) {
                    if (!state.trackInfoStatus.empty()) state.trackInfoStatus += L"  •  ";
                    state.trackInfoStatus += L"Genius lookup: " + ot::core::toWide(completion->geniusError);
                }
            } else {
                state.trackInfoStatus = L"Could not load track credits.";
            }
            return true;
        }
        if (message == kPlaylistImportFinishedMessage) {
            std::unique_ptr<PlaylistImportCompletion> completion(
                reinterpret_cast<PlaylistImportCompletion*>(lparam));
            state.playlistImportBusy = false;
            if (!completion || !completion->result.error.empty() || completion->result.tracks.empty()) {
                state.playlistStatus = completion && !completion->result.error.empty()
                    ? ot::core::toWide(completion->result.error) : L"The service returned no playlist tracks.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
                return true;
            }
            const std::wstring playlistName = ot::core::toWide(completion->result.name.empty()
                ? "Imported playlist" : completion->result.name);
            const std::wstring playlistDescription = ot::core::toWide(completion->result.description);
            const std::size_t trackCount = completion->result.tracks.size();
            if (!state.playlistStoreReady) {
                state.playlistStatus = L"Playlist storage is read-only; the service playlist was not saved.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
                return true;
            }
            const auto id = localPlaylists.create(ot::core::toUtf8(playlistName), completion->result.tracks);
            if (!id) {
                state.playlistStatus = L"Could not save the imported playlist.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
                return true;
            }
            if (!playlistDescription.empty())
                localPlaylists.updateDetails(*id, ot::core::toUtf8(playlistName),
                                             ot::core::toUtf8(playlistDescription));
            if (!completion->result.coverUrl.empty())
                localPlaylists.updateCover(*id, completion->result.coverUrl, 600, 600);
            state.playlistImportUrl.clear();
            state.selectedPlaylistId = *id;
            state.playlistNameInput = playlistName;
            state.playlistDescriptionInput = playlistDescription;
            state.playlistStatus = L"Imported " + std::to_wstring(trackCount) + L" tracks from " + playlistName + L".";
            state.route = ot::ui::Route::Playlists;
            refreshLocalPlaylistRows(state, localPlaylists);
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.playlistStatus, ot::core::nowUnixMs());
            return true;
        }
        if (message == kStationMixLoadedMessage) {
            std::unique_ptr<StationMixCompletion> completion(reinterpret_cast<StationMixCompletion*>(lparam));
            state.stationMixLoading = false;
            state.stationMixRecordings.clear();
            if (!completion || !completion->error.empty()) {
                state.stationMixStatus = completion ? ot::core::toWide(completion->error)
                                                   : L"Could not build the ListenBrainz station.";
            } else {
                state.stationMixRecordings.insert(state.stationMixRecordings.end(),
                    completion->seedTracks.begin(), completion->seedTracks.end());
                for (const auto& track : completion->seedTracks) {
                    if (!track.coverUrl.empty() && state.stationMixDraft.covers.size() < 4 &&
                        std::find(state.stationMixDraft.covers.begin(), state.stationMixDraft.covers.end(), track.coverUrl) ==
                            state.stationMixDraft.covers.end())
                        state.stationMixDraft.covers.push_back(track.coverUrl);
                }
                for (const auto& recording : completion->recordings) {
                    std::wstring artistLine;
                    for (const auto& artist : recording.artists) {
                        if (!artistLine.empty()) artistLine += L", ";
                        artistLine += ot::core::toWide(artist.name);
                    }
                    const std::wstring cover = recording.images.empty() ? std::wstring{}
                                                     : ot::core::toWide(recording.images.front().url);
                    state.stationMixRecordings.push_back({recording.mbid, {}, ot::core::toWide(recording.title),
                        std::move(artistLine), ot::core::toWide(recording.releaseName),
                        recording.year > 0 ? std::to_wstring(recording.year) : L"", recording.durationMs, cover});
                    if (!cover.empty() && state.stationMixDraft.covers.size() < 4 &&
                        std::find(state.stationMixDraft.covers.begin(), state.stationMixDraft.covers.end(), cover) ==
                            state.stationMixDraft.covers.end())
                        state.stationMixDraft.covers.push_back(cover);
                }
                state.stationMixStatus = L"Built " + std::to_wstring(state.stationMixRecordings.size()) +
                                         L" tracks. Selected songs stay first in the queue.";
                if (!state.stationMixDraft.id.empty()) {
                    const auto saved = std::find_if(state.savedStationMixes.begin(), state.savedStationMixes.end(),
                        [&](const auto& station) { return station.id == state.stationMixDraft.id; });
                    if (saved != state.savedStationMixes.end()) {
                        saved->covers = state.stationMixDraft.covers;
                        saved->updatedUnix = ot::core::nowUnixMs() / 1000;
                        saveStationMixes(stationMixStorePath(), state);
                    }
                }
                if (state.stationMixQueueOnComplete && !state.stationMixRecordings.empty()) {
                    state.stationMixQueueOnComplete = false;
                    state.requestStationMixQueue = true;
                }
            }
            if (!completion || !completion->error.empty()) state.stationMixQueueOnComplete = false;
            return true;
        }
        if (message == kStationMixSearchLoadedMessage) {
            std::unique_ptr<StationMixSearchCompletion> completion(
                reinterpret_cast<StationMixSearchCompletion*>(lparam));
            if (!completion || completion->requestId != state.stationMixSearchRequestId) return true;
            state.stationMixSearchLoading = false;
            if (completion->query != ot::core::toUtf8(state.stationMixArtist)) return true;
            if (!completion->error.empty()) {
                state.stationMixSearchResults.clear();
                state.stationMixStatus = ot::core::toWide(completion->error);
            } else {
                state.stationMixSearchResults = std::move(completion->seeds);
                state.stationMixStatus.clear();
            }
            return true;
        }
        if (message == kStationMixQueueLoadedMessage) {
            std::unique_ptr<StationMixQueueCompletion> completion(
                reinterpret_cast<StationMixQueueCompletion*>(lparam));
            state.stationMixLoading = false;
            if (!completion || !completion->error.empty() || completion->items.empty()) {
                state.stationMixStatus = completion ? ot::core::toWide(completion->error)
                                                   : L"Could not resolve station tracks.";
            } else {
                const int count = static_cast<int>(completion->items.size());
                const int firstAddedOrder = static_cast<int>(queueStore.activeQueue().order.size());
                for (auto& item : completion->items) queueStore.enqueue(std::move(item));
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                state.queueDrawerOpen = true;
                if (!state.playbackActive && firstAddedOrder < static_cast<int>(queueStore.activeQueue().order.size()))
                    playQueueOrderSlot(firstAddedOrder, true);
                state.stationMixStatus = L"Queued " + std::to_wstring(count) + L" station tracks.";
            }
            return true;
        }
        if (message == kAnalyseNowProgressMessage) {
            std::unique_ptr<AnalyseNowProgress> progress(reinterpret_cast<AnalyseNowProgress*>(lparam));
            if (progress) {
                state.analyseNowTotal = progress->total;
                state.analyseNowCompleted = progress->completed;
                if (progress->finished) {
                    state.analyseNowBusy = false;
                    state.analyseNowStatus = progress->total == 0 ? L"No local tracks were available to analyse."
                                                                  : L"BPM analysis complete; library values refreshed.";
                    refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
                    refreshSmartListResults();
                    {
                        std::ifstream bin(appPaths.bpmStore);
                        if (bin) {
                            const auto doc = nlohmann::json::parse(bin, nullptr, false);
                            if (doc.is_array()) state.bpmAnalyzedCount = static_cast<int>(doc.size());
                            else if (doc.is_object() && doc.contains("tracks") && doc["tracks"].is_object())
                                state.bpmAnalyzedCount = static_cast<int>(doc["tracks"].size());
                        }
                    }
                } else if (progress->ok) {
                    state.analyseNowStatus = L"Analysed " + progress->title + L" · " +
                        std::to_wstring(static_cast<int>(std::lround(progress->bpm))) + L" BPM";
                } else if (!progress->error.empty()) {
                    state.analyseNowStatus = L"Skipped " + progress->title + L": " + progress->error;
                }
            }
            return true;
        }
        if (message == kProxyTestFinishedMessage) {
            std::unique_ptr<ProxyTestCompletion> completion(reinterpret_cast<ProxyTestCompletion*>(lparam));
            state.proxyTestBusy = false;
            state.proxyTestOk = completion && completion->ok;
            state.proxyTestStatus = completion ? completion->message : L"Connection test failed.";
            ot::ui::pushToast(state, state.proxyTestOk ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                              state.proxyTestStatus, ot::core::nowUnixMs());
            return true;
        }
        if (message == WM_COPYDATA) {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
            if (cds && cds->dwData == ot::core::SingleInstance::kCopyDataTag) {
                if (const auto cmd = ot::core::SingleInstance::deserialize(cds->lpData, cds->cbData)) {
                    if (cmd->focus) restoreMainWindow();
                    if (cmd->mini) openMiniPlayer();
                    if (cmd->play && playback) playback->toggle();
                    if (!cmd->openLink.empty()) {
                        state.playlistImportUrl = ot::core::toWide(cmd->openLink);
                        state.route = ot::ui::Route::Playlists;
                    }
                    return true;
                }
            }
            return false;
        }
        if (message == WM_DROPFILES) {
            HDROP hDrop = reinterpret_cast<HDROP>(wparam);
            const UINT count = ::DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
            std::vector<fs::path> dropped;
            dropped.reserve((std::min<UINT>)(count, 256));
            for (UINT i = 0; i < count && i < 256; ++i) {
                const UINT len = ::DragQueryFileW(hDrop, i, nullptr, 0);
                if (len == 0 || len > 4096) continue;
                std::wstring buf(len + 1, L'\0');
                ::DragQueryFileW(hDrop, i, buf.data(), len + 1);
                buf.resize(len);
                dropped.emplace_back(buf);
            }
            ::DragFinish(hDrop);
            if (!dropped.empty()) {
                const HWND parent = window.hwnd();
                const fs::path historyPath = appPaths.history;
                asyncDispatcher->dispatch([asyncDispatcher, parent, dropped = std::move(dropped), historyPath] {
                    auto completion = std::make_unique<Wave1BDropCompletion>();
                    size_t audioCount = 0;
                    auto addAudioFile = [&](const fs::path& p) {
                        if (audioCount >= 500) return;
                        ot::core::QueueItem qi;
                        qi.localPath = ot::core::toUtf8(p.wstring());
                        qi.id = ot::core::localTrackId(p);
                        qi.name = ot::core::toUtf8(p.stem().wstring());
                        completion->audioItems.push_back(std::move(qi));
                        ++audioCount;
                    };
                    for (const auto& p : dropped) {
                        std::error_code ec;
                        if (fs::is_directory(p, ec) && !ec) {
                            for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end;
                                 it != end && audioCount < 500; it.increment(ec)) {
                                if (ec) break;
                                if (it->is_regular_file(ec) && isAudioDropExt(toLowerWide(it->path().extension().wstring()))) {
                                    addAudioFile(it->path());
                                }
                            }
                            continue;
                        }
                        const std::wstring ext = toLowerWide(p.extension().wstring());
                        if (isAudioDropExt(ext)) {
                            addAudioFile(p);
                        } else if (ext == L".zip") {
                            auto lib = ot::core::spotify_export::readFiles({p});
                            if (lib.ok && !lib.empty()) {
                                completion->spotifyLibs.push_back(std::move(lib));
                            } else {
                                ot::core::HistoryStore hs;
                                hs.load(historyPath);
                                const size_t added = hs.importSpotifyHistoryFiles({p});
                                if (added > 0) {
                                    hs.save(historyPath);
                                    completion->historyAdded += added;
                                }
                            }
                        } else if (ext == L".m3u" || ext == L".m3u8" || ext == L".csv" || ext == L".tsv" ||
                                   ext == L".xspf" || ext == L".json") {
                            auto parsed = ot::core::playlistio::parseFile(p);
                            if (parsed.ok && !parsed.tracks.empty()) {
                                completion->playlists.push_back(std::move(parsed));
                            }
                        }
                    }
                    asyncDispatcher->postCompletion(kWave1BDropFinishedMessage, std::move(completion));
                });
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Importing dropped files\u2026"),
                                  ot::core::nowUnixMs());
            }
            return true;
        }
        if (message == kMatchCandidatesLoadedMessage) {
            std::unique_ptr<MatchCandidatesCompletion> completion(
                reinterpret_cast<MatchCandidatesCompletion*>(lparam));
            state.matchPickerSearching = false;
            state.matchPickerChoices.clear();
            if (completion) {
                if (!completion->error.empty() && completion->candidates.empty()) {
                    state.matchPickerError = ot::core::toWide(completion->error);
                } else {
                    state.matchPickerError.clear();
                    for (const auto& c : completion->candidates) {
                        ot::ui::ShellState::MatchPickerChoice row;
                        row.videoId = c.videoId;
                        row.title = ot::core::toWide(c.title);
                        row.channel = ot::core::toWide(c.channel);
                        if (c.durationMs > 0) {
                            const int64_t sec = c.durationMs / 1000;
                            row.duration = std::to_wstring(sec / 60) + L":" +
                                           (sec % 60 < 10 ? L"0" : L"") + std::to_wstring(sec % 60);
                        }
                        row.score = c.score;
                        row.pinned = c.pinned;
                        state.matchPickerChoices.push_back(std::move(row));
                    }
                }
            }
            return true;
        }
        if (message == kWave1BImportProgressMessage) {
            std::unique_ptr<Wave1BImportProgress> p(reinterpret_cast<Wave1BImportProgress*>(lparam));
            if (p) {
                state.importDialogProgress = p->progress;
                state.importDialogDetail = p->detail;
            }
            return true;
        }
        if (message == kWave1BImportFinishedMessage) {
            std::unique_ptr<Wave1BImportCompletion> c(reinterpret_cast<Wave1BImportCompletion*>(lparam));
            state.importDialogBusy = false;
            state.importDialogProgress = 1.0;
            if (!c) return true;
            if (c->cancelled) {
                state.importDialogSummary = L"Import cancelled.";
                state.importDialogError = false;
                return true;
            }
            if (!c->ok) {
                state.importDialogSummary = c->summary;
                state.importDialogDetail = c->detail;
                state.importDialogError = true;
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, c->summary, ot::core::nowUnixMs());
                return true;
            }
            state.importDialogError = false;
            if (c->kind == "spotify-zip") {
                size_t likedAdded = 0, playlistsMerged = 0, tracksAdded = 0;
                if (likedTracks.ready()) {
                    for (const auto& s : c->spotifyLib.liked) {
                        ot::core::LikedTrack lt;
                        lt.id = s.id;
                        lt.title = s.title;
                        lt.artist = s.artist;
                        lt.album = s.album;
                        lt.durationMs = s.durationMs;
                        lt.addedAtUnix = ot::core::nowUnixSeconds();
                        if (!likedTracks.isLiked(lt)) {
                            likedTracks.toggle(std::move(lt));
                            ++likedAdded;
                        }
                    }
                    if (likedAdded > 0) {
                        likedTracks.save(appPaths.likedTracks);
                        refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
                    }
                }
                if (state.playlistStoreReady) {
                    for (const auto& sp : c->spotifyLib.playlists) {
                        std::string targetId;
                        std::unordered_set<std::string> existingIds;
                        for (const auto& existing : localPlaylists.playlists()) {
                            if (existing.value("name", std::string()) == sp.name) {
                                targetId = existing.value("id", std::string());
                                if (const auto tr = existing.find("tracks"); tr != existing.end() && tr->is_array()) {
                                    for (const auto& t : *tr) existingIds.insert(t.value("id", std::string()));
                                }
                                break;
                            }
                        }
                        std::vector<nlohmann::json> toAdd;
                        for (const auto& s : sp.songs) {
                            if (existingIds.contains(s.id)) continue;
                            existingIds.insert(s.id);
                            ot::core::playlistio::TrackRow ioRow;
                            ioRow.id = s.id; ioRow.title = s.title; ioRow.artist = s.artist;
                            ioRow.album = s.album; ioRow.durationMs = s.durationMs;
                            toAdd.push_back(makePlaylistTrackJsonFromIo(ioRow));
                        }
                        if (targetId.empty()) {
                            if (auto id = localPlaylists.create(sp.name, toAdd)) {
                                if (!sp.description.empty()) localPlaylists.updateDetails(*id, sp.name, sp.description);
                                ++playlistsMerged;
                                tracksAdded += toAdd.size();
                            }
                        } else if (!toAdd.empty()) {
                            localPlaylists.addTracks(targetId, toAdd);
                            ++playlistsMerged;
                            tracksAdded += toAdd.size();
                        }
                    }
                    refreshLocalPlaylistRows(state, localPlaylists);
                }
                std::size_t catalogAdded = 0;
                {
                    ot::core::spotify_export::SavedLibraryCatalogStore savedCatalog(appPaths.base / L"saved-catalog.json");
                    savedCatalog.load();
                    catalogAdded = savedCatalog.mergeFrom(c->spotifyLib);
                    if (catalogAdded > 0) savedCatalog.save();
                    bool albumIdsChanged = false;
                    for (const auto& alb : savedCatalog.albums()) {
                        const std::string key = !alb.uri.empty() ? alb.uri : (alb.artist + " - " + alb.title);
                        if (!key.empty() && std::find(state.savedAlbumIds.begin(), state.savedAlbumIds.end(), key) ==
                                                state.savedAlbumIds.end()) {
                            state.savedAlbumIds.push_back(key);
                            albumIdsChanged = true;
                        }
                    }
                    if (albumIdsChanged) saveSavedAlbumsAtomic();
                }
                state.importDialogTitle = L"Spotify Import Complete";
                state.importDialogSummary = L"Added " + std::to_wstring(likedAdded) + L" liked songs, " +
                                            std::to_wstring(tracksAdded) + L" tracks across " +
                                            std::to_wstring(playlistsMerged) + L" playlists.";
                state.importDialogDetail = L"Saved albums: " + std::to_wstring(c->spotifyLib.albums.size()) +
                                           L"  \u2022  Followed artists: " + std::to_wstring(c->spotifyLib.artists.size()) +
                                           L"  \u2022  " + std::to_wstring(catalogAdded) + L" catalog item(s) persisted  \u2022  Re-importing is idempotent.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.importDialogSummary, ot::core::nowUnixMs());
            } else if (c->kind == "spotify-history") {
                history.load(appPaths.history);
                refreshHistoryView();
                state.importDialogTitle = L"Spotify History Imported";
                state.importDialogSummary = L"Added " + std::to_wstring(c->historyAdded) + L" new plays to Listening Stats.";
                state.importDialogDetail = L"Duplicates skipped automatically.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.importDialogSummary, ot::core::nowUnixMs());
            } else if (c->kind == "playlist-file" && state.playlistStoreReady) {
                std::vector<nlohmann::json> tracks;
                tracks.reserve(c->parsedPlaylist.tracks.size());
                for (const auto& t : c->parsedPlaylist.tracks) tracks.push_back(makePlaylistTrackJsonFromIo(t));
                const std::string pName = c->parsedPlaylist.name.empty() ? "Imported Playlist" : c->parsedPlaylist.name;
                if (auto id = localPlaylists.create(pName, tracks)) {
                    state.selectedPlaylistId = *id;
                    refreshLocalPlaylistRows(state, localPlaylists);
                    state.route = ot::ui::Route::Playlists;
                }
                state.importDialogTitle = L"Playlist Imported";
                state.importDialogSummary = L"Imported " + std::to_wstring(tracks.size()) + L" tracks (" +
                                            ot::core::toWide(c->parsedPlaylist.dialect) + L").";
                state.importDialogDetail = ot::core::toWide(pName);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.importDialogSummary, ot::core::nowUnixMs());
            }
            return true;
        }
        if (message == kAudiobooksBrowseLoadedMessage) {
            std::unique_ptr<AudiobooksListCompletion> c(reinterpret_cast<AudiobooksListCompletion*>(lparam));
            state.audiobooksLoading = false;
            state.audiobooksLoaded = true;
            state.audiobookDiscover.clear();
            if (c) {
                for (const auto& item : c->items) {
                    const auto saved = audiobookStore.find(item.id);
                    state.audiobookDiscover.push_back(toAudiobookCardUi(item, saved ? saved->progressFraction() : 0.0, saved.has_value()));
                }
                state.audiobooksStatus = c->items.empty()
                                             ? L"No audiobooks returned for this genre."
                                             : (std::to_wstring(c->items.size()) + L" public-domain audiobooks from LibriVox");
            }
            return true;
        }
        if (message == kAudiobooksSearchLoadedMessage) {
            std::unique_ptr<AudiobooksListCompletion> c(reinterpret_cast<AudiobooksListCompletion*>(lparam));
            state.audiobooksLoading = false;
            state.audiobookSearchResults.clear();
            if (c) {
                for (const auto& item : c->items) {
                    const auto saved = audiobookStore.find(item.id);
                    state.audiobookSearchResults.push_back(toAudiobookCardUi(item, saved ? saved->progressFraction() : 0.0, saved.has_value()));
                }
                state.audiobooksStatus = c->items.empty()
                                             ? L"No matching audiobooks found."
                                             : (std::to_wstring(c->items.size()) + L" result(s) from LibriVox");
            }
            return true;
        }
        if (message == kAudiobookDetailLoadedMessage) {
            std::unique_ptr<AudiobookDetailCompletion> c(reinterpret_cast<AudiobookDetailCompletion*>(lparam));
            state.audiobookDetailLoading = false;
            if (c && c->book) {
                ensureAudiobookStore();
                currentAudiobookDetail = std::move(c->book);
                const auto& b = *currentAudiobookDetail;
                state.selectedAudiobookId = b.id;
                state.audiobookDetailTitle = ot::core::toWide(b.title);
                state.audiobookDetailAuthor = ot::core::toWide(b.author);
                state.audiobookDetailLanguage = ot::core::toWide(b.language);
                state.audiobookDetailYear = ot::core::toWide(b.year);
                state.audiobookDetailDescription = ot::core::toWide(b.description);
                state.audiobookDetailCover = ot::core::toWide(b.effectiveCoverUrl());
                state.audiobookDetailTotalMs = b.totalMs;
                std::wstring readers;
                for (const auto& rd : b.uniqueReaders()) {
                    if (!readers.empty()) readers += L", ";
                    readers += ot::core::toWide(rd);
                }
                state.audiobookDetailReaders = std::move(readers);
                const auto saved = audiobookStore.find(b.id);
                state.audiobookDetailSaved = saved.has_value();
                state.audiobookDetailResumeChapter = saved ? saved->currentChapter : 0;
                state.audiobookDetailResumeMs = saved ? saved->positionMs : 0;
                state.audiobookDetailChapters.clear();
                for (size_t i = 0; i < b.sections.size(); ++i) {
                    const auto& s = b.sections[i];
                    ot::ui::ShellState::AudiobookChapterUi ch;
                    ch.number = s.number > 0 ? s.number : static_cast<int>(i + 1);
                    ch.title = ot::core::toWide(s.title);
                    ch.url = s.url;
                    ch.durationMs = s.durationMs;
                    for (const auto& rd : s.readers) {
                        if (!ch.readers.empty()) ch.readers += L", ";
                        ch.readers += ot::core::toWide(rd);
                    }
                    ch.played = saved && std::find(saved->playedChapters.begin(), saved->playedChapters.end(), static_cast<int>(i)) != saved->playedChapters.end();
                    ch.current = saved && saved->currentChapter == static_cast<int>(i);
                    state.audiobookDetailChapters.push_back(std::move(ch));
                }
            }
            return true;
        }
        if (message == kTagEditorSaveFinishedMessage) {
            std::unique_ptr<TagEditorSaveCompletion> c(reinterpret_cast<TagEditorSaveCompletion*>(lparam));
            state.tagEditor.busy = false;
            if (c) {
                for (const auto& p : c->editedPaths) {
                    ot::gfx::CoverImageCache::get().invalidate(p);
                }
                if (c->failed == 0 && c->succeeded > 0) {
                    state.tagEditor.error = false;
                    state.tagEditor.status = L"Saved " + std::to_wstring(c->succeeded) + L" file(s) atomically.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.tagEditor.status, ot::core::nowUnixMs());
                    startLocalFilesScan();
                    ot::ui::closeShellOverlay(state, ot::ui::ShellOverlayId::TagEditor);
                } else {
                    state.tagEditor.error = true;
                    state.tagEditor.status = c->lastError.empty() ? L"Could not save tags." : c->lastError;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.tagEditor.status, ot::core::nowUnixMs());
                }
            }
            return true;
        }
        if (message == kWave1BDropFinishedMessage) {
            std::unique_ptr<Wave1BDropCompletion> c(reinterpret_cast<Wave1BDropCompletion*>(lparam));
            if (!c) return true;
            if (!c->audioItems.empty()) {
                for (auto& qi : c->audioItems) queueStore.enqueue(std::move(qi));
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
            }
            for (const auto& pl : c->playlists) {
                if (!state.playlistStoreReady) break;
                std::vector<nlohmann::json> tracks;
                for (const auto& t : pl.tracks) tracks.push_back(makePlaylistTrackJsonFromIo(t));
                localPlaylists.create(pl.name.empty() ? "Dropped Playlist" : pl.name, tracks);
            }
            for (const auto& lib : c->spotifyLibs) {
                if (!state.playlistStoreReady) break;
                for (const auto& sp : lib.playlists) {
                    std::vector<nlohmann::json> tracks;
                    for (const auto& s : sp.songs) {
                        ot::core::playlistio::TrackRow ioRow;
                        ioRow.id = s.id; ioRow.title = s.title; ioRow.artist = s.artist;
                        ioRow.album = s.album; ioRow.durationMs = s.durationMs;
                        tracks.push_back(makePlaylistTrackJsonFromIo(ioRow));
                    }
                    localPlaylists.create(sp.name, tracks);
                }
            }
            if (!c->playlists.empty() || !c->spotifyLibs.empty()) refreshLocalPlaylistRows(state, localPlaylists);
            if (c->historyAdded > 0) { history.load(appPaths.history); refreshHistoryView(); }
            std::wstring msg;
            if (!c->audioItems.empty()) msg += std::to_wstring(c->audioItems.size()) + L" audio queued";
            if (!c->playlists.empty()) msg += (msg.empty() ? L"" : L", ") + std::to_wstring(c->playlists.size()) + L" playlist(s) imported";
            if (!c->spotifyLibs.empty()) msg += (msg.empty() ? L"" : L", ") + std::wstring(L"Spotify export imported");
            if (c->historyAdded > 0) msg += (msg.empty() ? L"" : L", ") + std::to_wstring(c->historyAdded) + L" plays added";
            if (msg.empty()) msg = L"No supported audio or playlist files found.";
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, msg, ot::core::nowUnixMs());
            return true;
        }
        if (message == kAiBlocklistFinishedMessage) {
            std::unique_ptr<AiBlocklistCompletion> completion(reinterpret_cast<AiBlocklistCompletion*>(lparam));
            state.aiBlocklistBusy = false;
            refreshAiBlocklistStatus();
            syncAiMarkers(state, contentFilter);
            if (completion) {
                using Kind = ot::core::AiFetchResult::Kind;
                if (completion->result.kind == Kind::Updated) {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      ot::core::trW(L"AI blocklist updated ({} artists).",
                                                    {std::to_wstring(completion->result.meta.entries)}),
                                      ot::core::nowUnixMs());
                } else if (completion->result.kind == Kind::Unchanged) {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"AI artist blocklist is already up to date."),
                                      ot::core::nowUnixMs());
                } else {
                    const std::wstring reason = completion->result.meta.error.empty()
                                                    ? L"Could not update AI artist blocklist."
                                                    : ot::core::toWide(completion->result.meta.error);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"AI blocklist update failed: " + reason,
                                      ot::core::nowUnixMs());
                }
            }
            return true;
        }
        if (message == kHomeShelvesLoadedMessage) {
            std::unique_ptr<HomeShelvesCompletion> completion(reinterpret_cast<HomeShelvesCompletion*>(lparam));
            const std::string active = state.openCatalog == "mb" ? "mb" : "ytm";
            if (!completion || (!completion->catalog.empty() && completion->catalog != active)) return true;
            state.homeShelvesLoading = false;
            if (completion) ot::core::Log::info("home", "loaded " + std::to_string(completion->shelves.size()) + " shelf(s) for " + completion->catalog + (completion->error.empty() ? "" : (" err=" + completion->error)));
            if (!completion->shelves.empty()) {
                state.homeShelves = std::move(completion->shelves);
                state.homeShelvesError.clear();
                ++state.homeShelvesRevision;
            } else if (!completion->error.empty()) {
                state.homeShelvesError = ot::core::toWide(completion->error);
                ++state.homeShelvesRevision;
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kHeroCoverResolvedMessage) {
            std::unique_ptr<HeroCoverCompletion> completion(reinterpret_cast<HeroCoverCompletion*>(lparam));
            if (completion && !completion->coverUrl.empty()) {
                bool updated = false;
                for (auto& tr : state.likedTracks) {
                    if (tr.title == completion->title && tr.coverSource.empty()) {
                        tr.coverSource = completion->coverUrl;
                        updated = true;
                    }
                }
                for (auto& hi : state.libraryHistory) {
                    if (hi.track == completion->title && hi.coverSource.empty()) {
                        hi.coverSource = completion->coverUrl;
                        updated = true;
                    }
                }
                if (updated) {
                    ++state.collectionDataRevision;
                    ::InvalidateRect(window.hwnd(), nullptr, FALSE);
                }
            }
            return true;
        }
        if (message == kUpcomingReleasesLoadedMessage) {
            std::unique_ptr<UpcomingReleasesCompletion> completion(
                reinterpret_cast<UpcomingReleasesCompletion*>(lparam));
            if (completion && !completion->items.empty()) {
                state.homeUpcomingReleases = std::move(completion->items);
                ++state.homeUpcomingRevision;
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
            return true;
        }
        if (message == kSearchMoodsLoadedMessage) {
            std::unique_ptr<SearchMoodsCompletion> completion(reinterpret_cast<SearchMoodsCompletion*>(lparam));
            state.searchMoodsLoading = false;
            state.searchMoodsLoaded = true;
            state.searchMoods.clear();
            if (completion) {
                state.searchMoods = std::move(completion->moods);
                state.searchMoodsError = ot::core::toWide(completion->error);
            } else {
                state.searchMoodsError = L"Moods & genres could not be loaded.";
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kSearchMoodShelvesLoadedMessage) {
            std::unique_ptr<SearchMoodShelvesCompletion> completion(
                reinterpret_cast<SearchMoodShelvesCompletion*>(lparam));
            if (!completion || completion->params != state.searchMoodParams) return true;
            state.searchMoodLoading = false;
            state.searchMoodShelves = std::move(completion->shelves);
            state.searchMoodError = ot::core::toWide(completion->error);
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kSearchAutocompleteLoadedMessage) {
            std::unique_ptr<SearchAutocompleteCompletion> completion(
                reinterpret_cast<SearchAutocompleteCompletion*>(lparam));
            if (completion && completion->gen == autocompleteGen.load() && state.route == ot::ui::Route::Search &&
                state.searchFocused && !state.query.empty()) {
                for (auto& s : completion->items) {
                    if (state.searchAutocompleteItems.size() >= 8) break;
                    if (std::find(state.searchAutocompleteItems.begin(), state.searchAutocompleteItems.end(), s) ==
                        state.searchAutocompleteItems.end()) {
                        state.searchAutocompleteItems.push_back(std::move(s));
                    }
                }
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
            return true;
        }
        if (message == kArtistAppearsOnLoadedMessage) {
            std::unique_ptr<ArtistAppearsOnCompletion> completion(
                reinterpret_cast<ArtistAppearsOnCompletion*>(lparam));
            if (completion && completion->artistId == state.artistId) {
                state.artistAppearsOn = std::move(completion->releases);
                state.artistAppearsOnLoaded = true;
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
            return true;
        }
        if (message == kYtmSyncPreviewLoadedMessage) {
            std::unique_ptr<YtmSyncPreviewCompletion> completion(
                reinterpret_cast<YtmSyncPreviewCompletion*>(lparam));
            ytmSyncPreviewBusy->store(false, std::memory_order_release);
            if (!completion || !completion->ok) {
                hasPendingYtmSyncPreview = false;
                pendingYtmSyncPreview = {};
                state.ytmPreviewSummary = (completion && !completion->error.empty())
                    ? (L"YTM sync preview failed: " + ot::core::toWide(completion->error))
                    : L"YTM sync preview failed.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.ytmPreviewSummary, ot::core::nowUnixMs());
            } else {
                pendingYtmSyncPreview = ytmSyncLedger.buildPreview(completion->liked, completion->playlists);
                hasPendingYtmSyncPreview = true;
                state.ytmPreviewSummary =
                    L"Synced likes ledger: " + std::to_wstring(ytmSyncLedger.syncedLikedCount()) +
                    L" | Pending new likes: " + std::to_wstring(pendingYtmSyncPreview.newLikedCount) +
                    L" | Playlists: " + std::to_wstring(pendingYtmSyncPreview.selectedPlaylistCount) +
                    L" (" + std::to_wstring(pendingYtmSyncPreview.newPlaylistTracksCount) + L" new tracks)";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.ytmPreviewSummary, ot::core::nowUnixMs());
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kLyricsTranslateLoadedMessage) {
            std::unique_ptr<LyricsTranslateCompletion> completion(
                reinterpret_cast<LyricsTranslateCompletion*>(lparam));
            lyricsTranslateBusy->store(false, std::memory_order_release);
            if (completion && completion->result.ok) {
                state.lyricsTranslatedLines = completion->result.lines;
                translateCache.put(completion->cacheKey, completion->targetLang, completion->result);
                translateCache.save();
                state.lyricsTranslateStatus = completion->result.fromOwnTranslation ? L"TTML translation" : L"Translated";
            } else {
                state.lyricsTranslateStatus = (completion && !completion->result.error.empty())
                    ? ot::core::toWide(completion->result.error)
                    : L"Lyrics translation failed.";
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kSongFactsLoadedMessage) {
            std::unique_ptr<SongFactsCompletion> completion(
                reinterpret_cast<SongFactsCompletion*>(lparam));
            songFactsBusy->store(false, std::memory_order_release);
            state.songFactsLoading = false;
            if (completion && completion->facts) {
                state.songFactsDescription = ot::core::toWide(completion->facts->description);
                state.songFactsMeta = ot::core::toWide(
                    completion->facts->source + (completion->facts->releaseDate.empty() ? "" : (" · " + completion->facts->releaseDate)));
                state.songFactsRelations.clear();
                for (const auto& rel : completion->facts->relations) {
                    state.songFactsRelations.emplace_back(
                        ot::lyrics::songRelationLabelWide(rel.kind),
                        ot::core::toWide(rel.title + (rel.artist.empty() ? "" : (" — " + rel.artist))));
                }
            } else if (completion && !completion->error.empty()) {
                state.songFactsDescription = ot::core::toWide(completion->error);
                state.songFactsMeta.clear();
            } else {
                state.songFactsDescription = L"No Genius or MusicBrainz song notes found for this track.";
                state.songFactsMeta.clear();
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kRecognizeLoadedMessage) {
            std::unique_ptr<RecognizeCompletion> completion(
                reinterpret_cast<RecognizeCompletion*>(lparam));
            recognizeBusy->store(false, std::memory_order_release);
            state.recognizeListening = false;
            if (completion && completion->outcome.ok && completion->outcome.matched) {
                state.recognizeMatchTitle = ot::core::toWide(completion->outcome.track.title);
                state.recognizeMatchArtist = ot::core::toWide(completion->outcome.track.artist);
                state.recognizeMatchAlbum = ot::core::toWide(completion->outcome.track.album);
                state.recognizeStatus = L"Matched via Shazam";
                recognitionHistory.record(completion->outcome.track);
                recognitionHistory.save();
                state.recognizeHistory.clear();
                for (const auto& e : recognitionHistory.entries()) {
                    state.recognizeHistory.emplace_back(ot::core::toWide(e.title), ot::core::toWide(e.artist));
                }
            } else {
                const std::string err = completion
                    ? (completion->error.empty() ? completion->outcome.error : completion->error)
                    : std::string{};
                state.recognizeStatus = err.empty() ? L"No match found. Try playing louder audio." : ot::core::toWide(err);
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kListenBrainzVerifyLoadedMessage) {
            std::unique_ptr<ListenBrainzVerifyCompletion> completion(
                reinterpret_cast<ListenBrainzVerifyCompletion*>(lparam));
            listenBrainzVerifyBusy->store(false, std::memory_order_release);
            if (completion && completion->user) {
                settings.set("listenBrainzUser", *completion->user);
                saveScrobbleSecrets();
                state.scrobbleStatus = L"Verified ListenBrainz user: " + ot::core::toWide(*completion->user);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.scrobbleStatus, ot::core::nowUnixMs());
            } else {
                state.scrobbleStatus = (completion && !completion->error.empty())
                    ? ot::core::toWide(completion->error)
                    : L"Could not verify ListenBrainz token.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.scrobbleStatus, ot::core::nowUnixMs());
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kNewReleasesLoadedMessage) {
            std::unique_ptr<NewReleasesCompletion> completion(reinterpret_cast<NewReleasesCompletion*>(lparam));
            state.newReleasesLoading = false;
            state.newReleasesLoaded = true;
            if (completion) {
                state.newReleases = std::move(completion->cards);
                state.newReleasesStatus = std::move(completion->status);
            } else {
                state.newReleasesStatus = L"The release feed did not return a result.";
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kLocalFilesLoadedMessage) {
            std::unique_ptr<LocalFilesCompletion> completion(reinterpret_cast<LocalFilesCompletion*>(lparam));
            localFilesScanInFlight = false;
            state.localFilesLoading = false;
            state.localFilesLoaded = true;
            if (completion) {
                state.localFileTracks = std::move(completion->tracks);
                state.localFilesMissingFolders = std::move(completion->missingFolders);
                state.localFilesStatus = std::move(completion->status);
                ++state.localFilesRevision;
                state.localFilesScanReused = completion->reused;
                state.localFilesScanRead = completion->read;
                state.localFilesScanFailed = completion->failed;
                state.localFilesScanCarried = completion->carried;
            } else {
                state.localFilesStatus = L"The local file scanner did not return a result.";
            }
            state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LocalFiles)] = {};
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            if (localFilesScanPending) {
                localFilesScanPending = false;
                state.localFilesLoaded = false;
                startLocalFilesScan();
            }
            return true;
        }
        if (message == kRadioPageLoadedMessage) {
            std::unique_ptr<RadioPageCompletion> completion(reinterpret_cast<RadioPageCompletion*>(lparam));
            state.radioLoading = false;
            if (!completion) {
                state.radioSearchStatus = L"Radio Browser returned no station list.";
                state.radioHasMore = false;
                return true;
            }
            if (!completion->append) state.radioStations.clear();
            for (auto& station : completion->stations) {
                auto& destination = state.radioStations;
                const auto duplicate = std::find_if(destination.begin(), destination.end(), [&](const auto& existing) {
                    return existing.id == station.id;
                });
                if (duplicate == destination.end()) destination.push_back(std::move(station));
            }
            state.radioSearchOffset = completion->offset + completion->received;
            state.radioHasMore = completion->hasMore;
            state.radioSearchStatus = std::move(completion->status);
            state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Radio)] = {};
            return true;
        }
        if (message == kCatalogSearchLoadedMessage) {
            std::unique_ptr<CatalogSearchCompletion> completion(reinterpret_cast<CatalogSearchCompletion*>(lparam));
            if (!completion || completion->seq != catalogSearchSeq.load()) return true;
            if (completion->partial) {
                if (!completion->rows.empty()) {
                    state.searchInProgress = false;
                    state.searchError.clear();
                    state.searchResults = std::move(completion->rows);
                }
                return true;
            }
            if (window.hwnd()) ::KillTimer(window.hwnd(), kCatalogSearchTimeoutTimer);
            state.searchInProgress = false;
            state.searchLoadingMore = false;
            if (!completion->append && state.query.size() >= 2)
                recordRecentSearch(appPaths.recentSearches, state, state.query);
            if (!completion->error.empty()) {
                if (completion->append || state.searchResults.empty())
                    state.searchError = ot::core::toWide(completion->error);
            } else {
                state.searchError.clear();
                if (completion->append) {
                    state.searchResults.insert(state.searchResults.end(),
                                               std::make_move_iterator(completion->rows.begin()),
                                               std::make_move_iterator(completion->rows.end()));
                } else {
                    state.searchResults = std::move(completion->rows);
                }
                state.searchHasMore = completion->hasMore;
            }
            return true;
        }
        if (message == kPaletteSearchLoadedMessage) {
            std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(lparam));
            if (fn && *fn) (*fn)();
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kArtistFollowFinishedMessage) {
            std::unique_ptr<ArtistFollowCompletion> completion(
                reinterpret_cast<ArtistFollowCompletion*>(lparam));
            if (completion && state.artistId == completion->id) {
                if (completion->ok) state.artistFollowed = completion->follow;
                else state.artistStatus = L"Could not update artist follow status.";
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == kBrowseCollectionLoadedMessage) {
            std::unique_ptr<BrowseCollectionCompletion> completion(
                reinterpret_cast<BrowseCollectionCompletion*>(lparam));
            if (completion && completion->error.empty() && !completion->tracks.empty()) {
                const int firstAddedOrder = static_cast<int>(queueStore.activeQueue().order.size());
                for (auto& item : completion->tracks) queueStore.enqueue(std::move(item));
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                state.queueDrawerOpen = true;
                if (!state.playbackActive && firstAddedOrder < static_cast<int>(queueStore.activeQueue().order.size()))
                    playQueueOrderSlot(firstAddedOrder, true);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  ot::core::trW(L"Added '{}' ({} tracks) to queue.",
                                                {completion->title, std::to_wstring(completion->tracks.size())}),
                                  ot::core::nowUnixMs());
            } else if (completion && !completion->error.empty()) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                  L"Could not open catalog collection: " + ot::core::toWide(completion->error),
                                  ot::core::nowUnixMs());
            }
            return true;
        }
        if (message == WM_SETTINGCHANGE || message == WM_THEMECHANGED) {
            if (state.themeMode == 2) applyTheme();
            if (window.hwnd()) window.setDarkFrame(!state.theme.light);
            if (tray) {
                tray->setDarkMenus(!state.theme.light);
                tray->refreshThemeOrDpi();
            }
            if (options.screenshot.empty() && !options.perf) ot::winshell::refreshJumpList();
            syncShellIntegrations(false);
            if (miniPlayerWindow->hwnd()) ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return false;
        }
        if (message == WM_KEYDOWN && wparam == 'M' && (::GetKeyState(VK_CONTROL) & 0x8000)) {
            toggleMiniPlayer();
            return true;
        }
        if (message == kMiniPlayerMenuMessage) {
            if (wparam == kMiniToggleOnTop) {
                const bool onTop = !settings.flag("miniOnTop");
                settings.set("miniOnTop", onTop);
                settings.save();
                if (miniPlayerWindow->hwnd()) {
                    const HWND zOrder = onTop ? HWND_TOPMOST : HWND_NOTOPMOST;
                    ::SetWindowPos(miniPlayerWindow->hwnd(), zOrder, 0, 0, 0, 0,
                                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
                return true;
            }

            const char* mode = wparam == kMiniModeStrip ? "strip"
                               : wparam == kMiniModeSquare ? "square"
                               : wparam == kMiniModeWide ? "wide" : nullptr;
            if (!mode) return false;
            if (state.miniPlayerMode != mode) {
                saveMiniPlayerPlacement();
                settings.set("miniMode", mode);
                settings.save();
                state.miniPlayerMode = mode;
                state.miniPlayerHovered = false;
                miniMouseLeaveTracking = false;
                if (miniPlayerWindow->hwnd()) {
                    miniPlayerWindow->closeNow();
                    openMiniPlayer();
                }
            }
            return true;
        }
        const bool miniPlayerCommand = message == kMiniPlayerCommandMessage;
        const bool miniPlayerVolume = message == kMiniPlayerVolumeMessage;
        if (miniPlayerCommand) {
            const auto action = static_cast<ot::ui::MiniPlayerAction>(wparam);
            if (action == ot::ui::MiniPlayerAction::TogglePlayback) {
                if (state.playbackConnecting) state.requestStopPlayback = true;
                else state.requestTogglePlayback = true;
            }
            else if (action == ot::ui::MiniPlayerAction::ToggleLike) {
                state.requestToggleLike = true;
                state.requestLikeFromPlayerBar = false;
            } else if (action != ot::ui::MiniPlayerAction::Seek) {
                return false;
            }
        } else if (miniPlayerVolume) {
            const int delta = static_cast<int>(static_cast<SHORT>(LOWORD(wparam)));
            ot::ui::adjustMiniPlayerVolume(state, delta);
            ::SetTimer(window.hwnd(), kMiniPlayerVolumeHudTimer, 1'100, nullptr);
        }
        if (message == WM_TIMER && wparam == kMiniPlayerVolumeHudTimer) {
            ::KillTimer(window.hwnd(), kMiniPlayerVolumeHudTimer);
            state.miniPlayerVolumeHudVisible = false;
            if (miniPlayerWindow->hwnd()) ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == WM_TIMER && wparam == kStationMixSearchDebounceTimer) {
            ::KillTimer(window.hwnd(), kStationMixSearchDebounceTimer);
            const uint64_t scheduledAt = state.stationMixSearchScheduledAtMs;
            if (scheduledAt == 0) return true;
            const uint64_t now = animNowMs();
            if (now < scheduledAt) {
                const auto remaining = static_cast<UINT>((std::min<uint64_t>)(
                    scheduledAt - now, (std::numeric_limits<UINT>::max)()));
                ::SetTimer(window.hwnd(), kStationMixSearchDebounceTimer, (std::max)(1u, remaining), nullptr);
                return true;
            }
            state.stationMixSearchScheduledAtMs = 0;
            if (state.route == ot::ui::Route::StationMix && state.stationMixArtist.size() >= 2 &&
                !state.stationMixSearchLoading) {
                state.stationMixSearchLoading = true;
                state.stationMixStatus = L"Searching YouTube Music…";
                startStationMixSearch(ot::core::toUtf8(state.stationMixArtist));
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            return true;
        }
        if (message == WM_TIMER && wparam == kCatalogSearchTimeoutTimer) {
            ::KillTimer(window.hwnd(), kCatalogSearchTimeoutTimer);
            if (state.searchInProgress || state.searchLoadingMore) {
                cancelCatalogSearch();
                if (state.searchResults.empty())
                    state.searchError = L"Search timed out. Check your connection and retry.";
                return true;
            }
            return true;
        }
        if (message == kCoverLoadedMessage) {
            coverLoadedMsgPending->store(false, std::memory_order_release);
            if (playback && ot::app::qa::fixtureRoot().empty()) (void)refreshPlaybackState(state, *playback, likedTracks);
            if (miniPlayerWindow->hwnd()) ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
            syncCoverBackdropTimer();
            return true;
        }
        if (message == WM_TIMER && wparam == kCoverBackdropTimer) {
            state.coverBackdropTimeMs = animNowMs();
            state.animationTimeMs = state.coverBackdropTimeMs;
            bool changed = false;
            if (playback && (state.playbackPlaying || state.playbackConnecting)) {
                changed = refreshPlaybackState(state, *playback, likedTracks) || changed;
                if (state.playbackPlaying) syncRichLyricsForTrack();
            }
            const bool backdropMotionVisible = !state.reduceMotion && ot::ui::motion::micro() &&
                (state.route == ot::ui::Route::NowPlaying ||
                 ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::LyricsFullscreen) ||
                 (state.route == ot::ui::Route::SyncStudio && state.playbackPlaying));
            return changed || backdropMotionVisible;
        }
        if (message == WM_TIMER && wparam == kErrorAdvanceTimer) {
            if (window.hwnd()) ::KillTimer(window.hwnd(), kErrorAdvanceTimer);
            if (playback && activePlaybackGen == pendingErrorAdvanceGen) {
                advanceAfterError();
                return true;
            }
            return false;
        }
        if (message == WM_TIMER && wparam == kDownloadRefreshTimer && downloadQueue) {
            const int64_t nowMs = ot::core::nowUnixMs();
            state.nowUnixSeconds = nowMs / 1000;
            settings.flushIfDirty(nowMs);
            bool changed = false;
            // Wave 4A: Poll OS NetworkWatch connectivity changes + async radio tags / lyrics results.
            if (ot::app::qa::fixtureRoot().empty()) {
                const int netState = pendingNetOnline.exchange(-1, std::memory_order_acq_rel);
                if (netState == 0 && !state.offlineBannerActive) {
                    state.offlineBannerActive = true;
                    state.offlineBannerMessage = L"Offline mode — showing downloaded tracks and cached library.";
                    changed = true;
                } else if (netState == 1 && state.offlineBannerActive) {
                    state.offlineBannerActive = false;
                    state.offlineBannerMessage.clear();
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Back online."), nowMs);
                    if (wave2dStoresLoaded && !ot::core::privsession::active() &&
                        (state.lastfmEnabled || state.listenBrainzEnabled) && scrobbler->queuedCount() > 0) {
                        asyncDispatcher->dispatch([asyncDispatcher, scrobbler, wave4Async] {
                            if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                            scrobbler->flushQueue(ot::core::privsession::active());
                        });
                    }
                    runOfflineAutoSync();
                    changed = true;
                }
                if (nowMs - lastAutoSyncCheckMs >= 60'000) {
                    lastAutoSyncCheckMs = nowMs;
                    runOfflineAutoSync();
                }
            }
            {
                std::lock_guard lock(wave4Async->mu);
                if (wave4Async->radioTagsReady) {
                    wave4Async->radioTagsReady = false;
                    if (!wave4Async->radioTagsPending.empty()) {
                        state.radioDynamicTags = std::move(wave4Async->radioTagsPending);
                        changed = true;
                    }
                }
                if (wave4Async->lyricsManualSearchReady) {
                    wave4Async->lyricsManualSearchReady = false;
                    state.lyricsPickerSearching = false;
                    state.lyricsPickerChoices = std::move(wave4Async->lyricsManualSearchResults);
                    if (!wave4Async->lyricsManualSearchStatus.empty()) {
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info, wave4Async->lyricsManualSearchStatus, nowMs);
                        wave4Async->lyricsManualSearchStatus.clear();
                    }
                    changed = true;
                }
                if (!wave4Async->lrclibPublishToast.empty()) {
                    ot::ui::pushToast(state,
                                      wave4Async->lrclibPublishToastError ? ot::ui::ToastKind::Error : ot::ui::ToastKind::Success,
                                      wave4Async->lrclibPublishToast, nowMs);
                    wave4Async->lrclibPublishToast.clear();
                    wave4Async->lrclibPublishToastError = false;
                    changed = true;
                }
                if (!wave4Async->scrobbleApiImportedRows.empty()) {
                    for (auto& entry : wave4Async->scrobbleApiImportedRows) history.append(std::move(entry));
                    wave4Async->scrobbleApiImportedRows.clear();
                    history.save(appPaths.history);
                    changed = true;
                }
                if (!wave4Async->scrobbleApiLastfmUser.empty()) {
                    settings.set("lastfmUser", wave4Async->scrobbleApiLastfmUser);
                    wave4Async->scrobbleApiLastfmUser.clear();
                    changed = true;
                }
                if (!wave4Async->scrobbleApiListenBrainzUser.empty()) {
                    settings.set("listenBrainzUser", wave4Async->scrobbleApiListenBrainzUser);
                    wave4Async->scrobbleApiListenBrainzUser.clear();
                    changed = true;
                }
                if (!wave4Async->scrobbleApiToast.empty()) {
                    ot::ui::pushToast(state,
                                      wave4Async->scrobbleApiToastError ? ot::ui::ToastKind::Error : ot::ui::ToastKind::Success,
                                      wave4Async->scrobbleApiToast, nowMs);
                    wave4Async->scrobbleApiToast.clear();
                    wave4Async->scrobbleApiToastError = false;
                    changed = true;
                }
            }
            changed = refreshDownloadRows(state, *downloadQueue) || changed;
            if (catalogSearch) changed = refreshSearchResults(state, *catalogSearch, contentFilter) || changed;
            if (playback && ot::app::qa::fixtureRoot().empty()) {
                changed = pollPlaybackTransitions() || changed;
                changed = refreshPlaybackState(state, *playback, likedTracks) || changed;
                const auto liveSnap = playback->snapshot();
                // D6-13: Live WASAPI exclusive mode telemetry.
                if (state.audioExclusiveActive != liveSnap.exclusiveActive) {
                    state.audioExclusiveActive = liveSnap.exclusiveActive;
                    changed = true;
                }
                if (liveSnap.outputSampleRateHz > 0 && state.audioSampleRateHz != static_cast<uint32_t>(liveSnap.outputSampleRateHz)) {
                    state.audioSampleRateHz = static_cast<uint32_t>(liveSnap.outputSampleRateHz);
                    changed = true;
                }
                if (liveSnap.outputBitDepth > 0 && state.audioBitDepth != static_cast<uint16_t>(liveSnap.outputBitDepth)) {
                    state.audioBitDepth = static_cast<uint16_t>(liveSnap.outputBitDepth);
                    changed = true;
                }
                const std::wstring fallbackWide = ot::core::toWide(liveSnap.exclusiveFallbackReason);
                if (state.audioFallbackReason != fallbackWide) {
                    state.audioFallbackReason = fallbackWide;
                    changed = true;
                }
                // D6-15: Live cumulative SilenceTrimmer saved time.
                if (liveSnap.speechFramesDropped < lastSpeechFramesDropped) {
                    lastSpeechFramesDropped = 0;
                }
                if (liveSnap.speechFramesDropped > lastSpeechFramesDropped) {
                    const uint64_t deltaFrames = liveSnap.speechFramesDropped - lastSpeechFramesDropped;
                    lastSpeechFramesDropped = liveSnap.speechFramesDropped;
                    const uint64_t rate = liveSnap.outputSampleRateHz > 0 ? static_cast<uint64_t>(liveSnap.outputSampleRateHz) : 48000ull;
                    const uint64_t deltaMs = (deltaFrames * 1000ull) / rate;
                    if (deltaMs > 0) {
                        state.speechDspTotalSavedMs += deltaMs;
                        settings.set("speechDspTotalSavedMs", static_cast<int>((std::min<uint64_t>)(state.speechDspTotalSavedMs, 2000000000ull)));
                        changed = true;
                    }
                }
                // D6-17: SponsorBlock offline sidecar (.sb.json) or live k-anonymity check.
                if (!liveSnap.radio && (!liveSnap.videoId.empty() || !liveSnap.file.empty())) {
                    if (!liveSnap.file.empty()) {
                        sponsorBlock.setVideoOrOffline(liveSnap.videoId, liveSnap.file.wstring(), liveSnap.durationMs);
                    } else {
                        sponsorBlock.setVideo(liveSnap.videoId, liveSnap.durationMs);
                    }
                    if (liveSnap.playing && !liveSnap.starting) {
                        if (auto skipTo = sponsorBlock.check(liveSnap.positionMs)) {
                            playback->seekMs(*skipTo);
                            const auto* seg = sponsorBlock.lastSkipped();
                            const std::string cat = seg ? ot::core::SponsorBlock::categoryLabel(seg->category) : "segment";
                            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                              L"Skipped " + ot::core::toWide(cat) + L" (SponsorBlock).",
                                              nowMs);
                            changed = true;
                        }
                    } else {
                        sponsorBlock.poll();
                    }
                    const auto& segs = sponsorBlock.segments();
                    if (segs.size() != state.sponsorBlockSegments.size()) {
                        state.sponsorBlockSegments.clear();
                        state.sponsorBlockSegments.reserve(segs.size());
                        for (const auto& s : segs)
                            state.sponsorBlockSegments.push_back({s.startMs, s.endMs, s.category});
                        changed = true;
                    }
                } else if (!state.sponsorBlockSegments.empty()) {
                    sponsorBlock.setVideo({});
                    state.sponsorBlockSegments.clear();
                    changed = true;
                }
                // Song transition (Crossfade / Smart / AutoMix) trigger near end of track for local/cached files.
                if (!liveSnap.radio && liveSnap.playing && !liveSnap.crossfading && liveSnap.durationMs > 8000 &&
                    state.transitionMode != "off" && state.crossfadeSec > 0 &&
                    sleepTimer.mode() != ot::core::SleepTimerMode::EndOfTrack &&
                    lastTransitionGen != liveSnap.generation) {
                    const int64_t remMs = liveSnap.durationMs - liveSnap.positionMs;
                    const int64_t trigMs = static_cast<int64_t>(state.crossfadeSec) * 1000LL;
                    if (remMs > 500 && remMs <= trigMs) {
                        const auto& q = queueStore.activeQueue();
                        const int nextSlot = q.currentOrderIndex + 1;
                        if (nextSlot >= 0 && nextSlot < static_cast<int>(q.order.size())) {
                            const int itemIdx = q.order[static_cast<std::size_t>(nextSlot)];
                            if (itemIdx >= 0 && itemIdx < static_cast<int>(q.items.size())) {
                                const auto& nextItem = q.items[static_cast<std::size_t>(itemIdx)];
                                std::error_code ec;
                                if (nextItem.isLocallyPlayable() &&
                                    fs::exists(fs::path(ot::core::toWide(nextItem.localPath)), ec)) {
                                    std::string txErr;
                                    if (playback->beginTransition(fs::path(ot::core::toWide(nextItem.localPath)),
                                                                  state.transitionMode, state.crossfadeSec, &txErr)) {
                                        lastTransitionGen = liveSnap.generation;
                                        changed = true;
                                    }
                                }
                            }
                        }
                    }
                }
                // Sleep timer tick & 3 s graceful fade-out.
                if (sleepTimer.active()) {
                    const auto tick = sleepTimer.tick(nowMs, liveSnap.ended);
                    playback->setFadeOutGain(tick.fadeGain);
                    if (tick.expired) {
                        playback->pause();
                        playback->setFadeOutGain(1.0f);
                        state.sleepTimerActive = false;
                        state.sleepTimerEndOfTrack = false;
                        state.sleepTimerLabel.clear();
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Sleep timer: playback paused."), nowMs);
                        changed = true;
                    } else {
                        const std::wstring lbl = sleepTimer.shortLabel(nowMs);
                        if (state.sleepTimerLabel != lbl || !state.sleepTimerActive) {
                            state.sleepTimerActive = true;
                            state.sleepTimerEndOfTrack = (sleepTimer.mode() == ot::core::SleepTimerMode::EndOfTrack);
                            state.sleepTimerLabel = lbl;
                            changed = true;
                        }
                    }
                } else if (state.sleepTimerActive) {
                    state.sleepTimerActive = false;
                    state.sleepTimerEndOfTrack = false;
                    state.sleepTimerLabel.clear();
                    playback->setFadeOutGain(1.0f);
                    changed = true;
                }
                // Feed FFT bands & waveform snapshot ONLY while the Visualizer overlay is open.
                if (ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::Visualizer)) {
                    playback->spectrum().compute(state.visualizerBands.data(),
                                                 static_cast<int>(state.visualizerBands.size()));
                    playback->spectrum().snapshot(state.visualizerWave.data(), state.visualizerWave.size());
                    float bSum = 0.0f, mSum = 0.0f, tSum = 0.0f;
                    for (int i = 0; i < 8; ++i) bSum += state.visualizerBands[static_cast<size_t>(i)];
                    for (int i = 8; i < 32; ++i) mSum += state.visualizerBands[static_cast<size_t>(i)];
                    for (int i = 32; i < 64; ++i) tSum += state.visualizerBands[static_cast<size_t>(i)];
                    state.visualizerBass = bSum / 8.0f;
                    state.visualizerMid = mSum / 24.0f;
                    state.visualizerTreble = tSum / 32.0f;
                    changed = true;
                }
            }
            // Wave 2A (D6-04): Preload next track off-thread ~18s before end of current track.
            if (state.preloadNext && playback && state.playbackPlaying && !state.playbackIsRadio &&
                state.playbackDurationMs > 25'000 && state.playbackPositionMs > 0) {
                const int64_t remainingMs = state.playbackDurationMs - state.playbackPositionMs;
                if (remainingMs > 2'000 && remainingMs <= 18'000) {
                    const auto& q = queueStore.activeQueue();
                    const int nextOrder = q.currentOrderIndex + 1;
                    if (nextOrder >= 0 && nextOrder < static_cast<int>(q.order.size())) {
                        const int itemIdx = q.order[static_cast<std::size_t>(nextOrder)];
                        if (itemIdx >= 0 && itemIdx < static_cast<int>(q.items.size())) {
                            const auto& nextItem = q.items[static_cast<std::size_t>(itemIdx)];
                            if (!nextItem.isLocallyPlayable() && !nextItem.id.empty() &&
                                !playback->isTrackPreloaded(nextItem.id)) {
                                ot::audio::CloudTrackRequest preReq;
                                preReq.trackId = nextItem.id;
                                preReq.videoId = nextItem.id.rfind("yt:", 0) == 0 ? nextItem.id.substr(3) : std::string{};
                                preReq.title = nextItem.name;
                                preReq.artist = nextItem.artist;
                                preReq.album = nextItem.album;
                                preReq.durationHintMs = nextItem.durationMs;
                                preReq.qualityTier = state.audioQualityTier;
                                preReq.highQuality = state.audioQualityTier != 1;
                                preReq.altSource = state.altSource;
                                preReq.altSourceInstance = settings.text("altSourceInstance");
                                preReq.altSoundCloud = state.altSoundCloud;
                                playback->preloadTrack(std::move(preReq));
                            }
                        }
                    }
                }
            }
            // Wave 2A (D1-05): Private session auto-expiry check.
            if (ot::core::privsession::tick()) {
                state.privateSessionActive = false;
                state.privateSessionLabel.clear();
                settings.set("privateSessionUntil", 0);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Private session expired."), nowMs);
                changed = true;
            }
            if (ot::app::qa::fixtureRoot().empty()) changed = pollRadioPlaybackStart() || changed;
            if (socialPodcastController && ot::app::qa::fixtureRoot().empty()) socialPodcastController->syncPeriodic(state, nowMs, state.currentTrackId);
            syncRichLyricsForTrack();
            syncShellIntegrations(false);
            if (changed && miniPlayerWindow->hwnd()) ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
            syncCoverBackdropTimer();
            syncDownloadRefreshTimer();
            return changed;
        }

        if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_CAPTURECHANGED) {
            if (message != WM_SETFOCUS) {
                mouseLeaveTracking = false;
                uiWindow.cancelPointerCapture();
                if (message == WM_KILLFOCUS && ::GetCapture() == window.hwnd()) ::ReleaseCapture();
                uiWindow.mouseMove({-10000.0f, -10000.0f});
                ot::ui::syncShellWindow(uiWindow, state);
            }
            return false;
        }
        if (message == WM_DEADCHAR || message == WM_SYSCHAR) {
            return false;
        }

        const float scale = window.renderer().dpiScale() > 0.1f ? window.renderer().dpiScale() : 1.0f;
        const auto dipPoint = [&](LPARAM lp) -> ot::ui::Point {
            return {static_cast<float>(GET_X_LPARAM(lp)) / scale,
                    static_cast<float>(GET_Y_LPARAM(lp)) / scale};
        };
        if (window.renderer().width() > 0 && window.renderer().height() > 0) {
            state.windowWidth = static_cast<int>(window.renderer().width() / scale);
            state.windowHeight = static_cast<int>(window.renderer().height() / scale);
            uiWindow.setDpiScale(scale);
            uiWindow.setClientRect({0.0f, 0.0f, static_cast<float>(state.windowWidth),
                                    static_cast<float>(state.windowHeight)});
        }

        const std::wstring stationMixQueryBeforeInput = state.stationMixArtist;
        const auto previousSurface = ot::ui::pageScrollSurface(state, observedRoute);
        const auto pageOffset = [&](ot::ui::ScrollSurface surface) {
            if (surface == ot::ui::ScrollSurface::Count) return 0.0f;
            const auto& scroll = state.scrolls[static_cast<std::size_t>(surface)];
            return scroll.pendingRestore >= 0.0f ? scroll.pendingRestore : scroll.targetOffset;
        };
        const float previousPageOffset = pageOffset(previousSurface);
        std::optional<ot::ui::ShellState> routeStateBeforeInput;
        const bool routeCapableInput = !state.reduceMotion &&
            (message == WM_LBUTTONUP ||
             ((message == WM_KEYDOWN || message == WM_SYSKEYDOWN) &&
              (wparam == VK_RETURN || wparam == VK_ESCAPE)));
        if (routeCapableInput) routeStateBeforeInput = state;

        bool handled = false;
        if (message == kInitialLaunchRequestMessage) {
            ot::ui::syncShellWindow(uiWindow, state);
        } else if (miniPlayerCommand || miniPlayerVolume) {
            ot::ui::syncShellWindow(uiWindow, state);
            handled = true;
        } else if (message == WM_MOUSEMOVE) {
            if (!mouseLeaveTracking) {
                TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, window.hwnd(), 0};
                mouseLeaveTracking = ::TrackMouseEvent(&tracking) != FALSE;
            }
            state.animationTimeMs = animNowMs();
            ot::ui::syncShellWindow(uiWindow, state);
            uiWindow.mouseMove(dipPoint(lparam));
            handled = true;
        } else if (message == WM_MOUSELEAVE) {
            mouseLeaveTracking = false;
            state.animationTimeMs = animNowMs();
            if (!uiWindow.hasPointerCapture()) uiWindow.mouseMove({-10000.0f, -10000.0f});
            handled = true;
        } else if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK ||
                   message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN) {
            state.animationTimeMs = animNowMs();
            ot::ui::syncShellWindow(uiWindow, state);
            const auto btn = (message == WM_RBUTTONDOWN) ? ot::ui::MouseButton::Right
                           : (message == WM_MBUTTONDOWN) ? ot::ui::MouseButton::Middle
                                                         : ot::ui::MouseButton::Left;
            const int clicks = (message == WM_LBUTTONDBLCLK) ? 2 : 1;
            const auto point = dipPoint(lparam);
            const bool openedContextMenu = btn == ot::ui::MouseButton::Right &&
                (openQueueRowContextMenu(state, uiWindow, point) ||
                 openSidebarPlaylistContextMenu(state, uiWindow, point));
            if (!openedContextMenu)
                uiWindow.mouseDown(point, btn, clicks, (wparam & MK_CONTROL) != 0,
                                   (wparam & MK_SHIFT) != 0, (::GetKeyState(VK_MENU) & 0x8000) != 0);
            handled = true;
        } else if (message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP) {
            state.animationTimeMs = animNowMs();
            ot::ui::syncShellWindow(uiWindow, state);
            const auto btn = (message == WM_RBUTTONUP) ? ot::ui::MouseButton::Right
                           : (message == WM_MBUTTONUP) ? ot::ui::MouseButton::Middle
                                                       : ot::ui::MouseButton::Left;
            uiWindow.mouseUp(dipPoint(lparam), btn);
            handled = true;
        } else if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ::ScreenToClient(window.hwnd(), &point);
            ot::ui::syncShellWindow(uiWindow, state);
            const float dy = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA;
            handled = uiWindow.wheel({static_cast<float>(point.x) / scale, static_cast<float>(point.y) / scale},
                                     message == WM_MOUSEWHEEL ? dy : 0.f, message == WM_MOUSEHWHEEL ? dy : 0.f,
                                     (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) != 0);
        } else if (message == WM_CHAR || message == WM_KEYDOWN || message == WM_SYSKEYDOWN ||
                   message == WM_KEYUP || message == WM_SYSKEYUP) {
            ot::ui::syncShellWindow(uiWindow, state);
            const bool ctrlDown = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shiftDown = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool altDown = (::GetKeyState(VK_MENU) & 0x8000) != 0;
            if (state.shortcutRebindCapturing && (message == WM_KEYDOWN || message == WM_SYSKEYDOWN)) {
                const UINT vk = static_cast<UINT>(wparam);
                if (vk == VK_ESCAPE) {
                    state.shortcutRebindCapturing = false;
                    state.shortcutRebindStatus = L"Key capture cancelled.";
                    handled = true;
                } else if (ot::app::shortcuts::isModifierKey(vk)) {
                    handled = true;
                } else {
                    ot::app::shortcuts::Combo combo{};
                    const bool isUnbind = (vk == VK_BACK && !ctrlDown && !altDown && !shiftDown);
                    if (!isUnbind) {
                        combo.vk = vk;
                        combo.ctrl = ctrlDown;
                        combo.alt = altDown;
                        combo.shift = shiftDown;
                        combo.win = (::GetKeyState(VK_LWIN) & 0x8000) != 0 ||
                                    (::GetKeyState(VK_RWIN) & 0x8000) != 0;
                    }
                    const auto problem = combo.empty()
                        ? ot::app::shortcuts::Problem::None
                        : ot::app::shortcuts::check(combo, state.shortcutRebindGlobal);
                    if (problem != ot::app::shortcuts::Problem::None) {
                        state.shortcutRebindStatus = (problem == ot::app::shortcuts::Problem::NeedsModifier)
                            ? L"Global hotkeys need Ctrl, Alt, or Win (or an F-key)."
                            : (problem == ot::app::shortcuts::Problem::Reserved)
                                ? L"That key is reserved by Windows or navigation."
                                : (problem == ot::app::shortcuts::Problem::WinKey)
                                    ? L"Windows reserves Win+ combinations."
                                    : L"Media keys are already handled by Windows.";
                    } else {
                        ot::app::shortcuts::Overrides ov = ot::app::commands::overrides();
                        const auto displaced = ot::app::shortcuts::assign(
                            ov, state.shortcutRebindActionId, combo, state.shortcutRebindGlobal);
                        ot::app::commands::setOverrides(ov);
                        ot::app::commands::saveOverridesToSettings(settings, ov);
                        ot::app::commands::applyGlobalHotkeys();
                        state.shortcutOverrides = ov;
                        state.shortcutRebindCapturing = false;
                        state.shortcutRebindStatus = combo.empty()
                            ? (L"Unbound " + ot::core::toWide(state.shortcutRebindActionId))
                            : (L"Bound " + ot::core::toWide(state.shortcutRebindActionId) + L" to " +
                               ot::app::shortcuts::display(combo) +
                               (state.shortcutRebindGlobal ? L" (Global)" : L" (In-app)"));
                        if (!displaced.empty()) {
                            state.shortcutRebindStatus += L" — unbound " + ot::core::toWide(displaced.front());
                        }
                        if (state.shortcutRebindGlobal && !combo.empty() &&
                            ot::app::commands::globalHotkeyFailed(state.shortcutRebindActionId)) {
                            state.shortcutRebindStatus += L" (hotkey already in use by another app)";
                        }
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.shortcutRebindStatus,
                                          ot::core::nowUnixMs());
                    }
                    handled = true;
                }
            } else {
                handled = uiWindow.dispatchNativeKeyboardMessage(
                    message, wparam, lparam, ctrlDown, shiftDown, altDown, [&](const ot::ui::KeyEvent& ke) {
                        const bool inTextField = dynamic_cast<const ot::ui::TextBox*>(uiWindow.focusedWidget()) != nullptr;
                        return ot::app::commands::dispatchKey(
                            ke, ot::app::commands::Scope::Main, uiWindow, inTextField);
                    });
            }
        } else {
            return false;
        }
        if (state.route == ot::ui::Route::StationMix &&
            state.stationMixArtist != stationMixQueryBeforeInput) {
            ::KillTimer(window.hwnd(), kStationMixSearchDebounceTimer);
            ++state.stationMixSearchRequestId;
            state.stationMixSearchLoading = false;
            state.stationMixSearchResults.clear();
            state.stationMixSearchScheduledAtMs = 0;
            state.stationMixStatus.clear();
            if (state.stationMixArtist.size() >= 2) {
                state.stationMixSearchScheduledAtMs = animNowMs() + 350;
                if (::SetTimer(window.hwnd(), kStationMixSearchDebounceTimer, 350, nullptr) == 0) {
                    state.stationMixSearchScheduledAtMs = 0;
                    state.requestStationMixSearch = true;
                }
            }
            handled = true;
        }
        if (state.requestPreviousTrack) {
            state.requestPreviousTrack = false;
            if (songNotifier) songNotifier->noteMediaControl();
            advanceQueue(-1);
            handled = true;
        }
        if (state.requestNextTrack) {
            state.requestNextTrack = false;
            if (songNotifier) songNotifier->noteMediaControl();
            advanceQueue(1);
            handled = true;
        }
        if (state.requestShuffleToggle) {
            state.requestShuffleToggle = false;
            auto& queue = queueStore.activeQueue();
            queue.shuffle = !queue.shuffle;
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestRepeatCycle) {
            state.requestRepeatCycle = false;
            auto& queue = queueStore.activeQueue();
            queue.repeat = queue.repeat == "Off" ? "All" : queue.repeat == "All" ? "One" : "Off";
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestWindowAction != ot::ui::WindowAction::None) {
            const auto action = state.requestWindowAction;
            state.requestWindowAction = ot::ui::WindowAction::None;
            if (action == ot::ui::WindowAction::Minimize) {
                ::ShowWindow(window.hwnd(), SW_MINIMIZE);
            } else if (action == ot::ui::WindowAction::MaximizeRestore) {
                ::ShowWindow(window.hwnd(), ::IsZoomed(window.hwnd()) ? SW_RESTORE : SW_MAXIMIZE);
            } else if (action == ot::ui::WindowAction::Close) {
                ::PostMessageW(window.hwnd(), WM_CLOSE, 0, 0);
            }
            handled = true;
        }
        if (state.requestMiniPlayer) {
            state.requestMiniPlayer = false;
            openMiniPlayer();
            handled = true;
        }
        if (state.requestSpotifyLogin) {
            state.requestSpotifyLogin = false;
            state.spotifyLoginBusy = true;
            state.spotifyLoginError.clear();
            const fs::path profileDirectory = ot::core::AppPaths::get().accounts /
                (L"wv_" + std::to_wstring(::GetCurrentProcessId()) + L"_" + std::to_wstring(::GetTickCount64()));
            const HWND parent = window.hwnd();
            ot::app::SpotifyLoginWindow::open(parent, profileDirectory.wstring(), [asyncDispatcher, parent](std::string cookie) {
                if (cookie.empty()) {
                    postSpotifyAuthCompletion(parent, {false, {}, "Spotify sign-in was canceled or WebView2 could not start."}, asyncDispatcher);
                    return;
                }
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, parent, cookie = std::move(cookie)]() mutable {
                        postSpotifyAuthCompletion(parent, ot::spotify::SpotifyAuth::authenticate(cookie), asyncDispatcher);
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (...) {
                    postSpotifyAuthCompletion(parent, {false, {}, "Could not start Spotify account validation."}, asyncDispatcher);
                }
            });
            handled = true;
        }
        if (!state.requestSpotifySwitchAccountId.empty()) {
            const std::string accountId = std::move(state.requestSpotifySwitchAccountId);
            state.requestSpotifySwitchAccountId.clear();
            state.spotifySwitchBusy = true;
            state.spotifyLoginError.clear();
            auto account = ot::spotify::SpotifyAuth::loadAccount(accountId);
            if (!account) {
                state.spotifySwitchBusy = false;
                state.spotifyLoginError = L"That saved Spotify account is no longer available.";
            } else {
                const HWND parent = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, parent, account = std::move(*account)]() mutable {
                        postSpotifyAuthCompletion(parent, ot::spotify::SpotifyAuth::validateExistingAccount(account), asyncDispatcher);
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (...) {
                    state.spotifySwitchBusy = false;
                    state.spotifyLoginError = L"Could not start Spotify account validation.";
                }
            }
            handled = true;
        }
        if (autoEqWorker && state.requestAutoEqSearch) {
            state.requestAutoEqSearch = false;
            autoEqWorker->setQuery(ot::core::toUtf8(state.autoEqSearchQuery));
            handled = true;
        }
        if (state.requestOpenAutoEqProfilePage) {
            state.requestOpenAutoEqProfilePage = false;
            if (isSafeAutoEqPagePath(state.autoEqActiveProfilePath)) {
                ot::audio::AutoEqEntry entry;
                entry.path = state.autoEqActiveProfilePath;
                const std::wstring url = ot::core::toWide(ot::audio::AutoEqCatalog::pageUrl(entry));
                const auto result = reinterpret_cast<INT_PTR>(::ShellExecuteW(window.hwnd(), L"open", url.c_str(),
                                                                               nullptr, nullptr, SW_SHOWNORMAL));
                if (result <= 32) state.autoEqStatus = L"Windows could not open the AutoEq measurement page.";
            } else {
                state.autoEqStatus = L"No AutoEq measurement page is available for this profile.";
            }
            handled = true;
        }
        if (autoEqWorker && !state.requestAutoEqProfilePath.empty()) {
            std::string path = std::move(state.requestAutoEqProfilePath);
            state.requestAutoEqProfilePath.clear();
            autoEqWorker->requestProfile(std::move(path), ot::core::toUtf8(state.outputDeviceId));
            state.autoEqProfileLoading = true;
            handled = true;
        }
        if (autoEqWorker && autoEqCatalog) {
            const auto snapshot = autoEqWorker->snapshot();
            if (snapshot.query == ot::core::toUtf8(state.autoEqSearchQuery)) {
                state.autoEqSearching = snapshot.searching;
                state.autoEqProfileLoading = snapshot.loadingProfile;
                state.autoEqResults.clear();
                state.autoEqResults.reserve(snapshot.entries.size());
                std::string ffNeedle = state.autoEqFormFactorFilter;
                std::transform(ffNeedle.begin(), ffNeedle.end(), ffNeedle.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                for (const auto& entry : snapshot.entries) {
                    if (ffNeedle != "all" && !ffNeedle.empty()) {
                        std::string hay = entry.path + " " + entry.sourceDescription();
                        std::transform(hay.begin(), hay.end(), hay.begin(),
                                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (hay.find(ffNeedle) == std::string::npos) continue;
                    }
                    state.autoEqResults.push_back({entry.path, ot::core::toWide(entry.displayName()),
                                                   ot::core::toWide(entry.sourceDescription())});
                }
                if (!snapshot.error.empty()) {
                    state.autoEqStatus = L"Could not load AutoEq: " + ot::core::toWide(snapshot.error);
                } else if (snapshot.query.size() < 2) {
                    state.autoEqStatus = L"Type at least two characters to search.";
                } else if (!snapshot.searching && snapshot.entries.empty()) {
                    state.autoEqStatus = L"No matching measurements found.";
                } else {
                    state.autoEqStatus.clear();
                }
            }
            if (auto autoEqResult = autoEqWorker->takeProfileResult()) {
                state.autoEqProfileLoading = false;
                if (!autoEqResult->profile) {
                    state.autoEqStatus = L"Could not load profile: " + ot::core::toWide(autoEqResult->error);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.autoEqStatus, ot::core::nowUnixMs());
                } else if (!autoEqCatalog->bindProfileToDevice(autoEqResult->deviceId, autoEqResult->path)) {
                    state.autoEqStatus = L"Could not save this output's AutoEq profile.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.autoEqStatus, ot::core::nowUnixMs());
                } else {
                    refreshAutoEqProfileView();
                    if (playback) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
                    state.autoEqStatus = L"AutoEq profile applied to " +
                                         (state.outputDeviceName.empty() ? std::wstring(L"this output")
                                                                        : state.outputDeviceName) + L".";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.autoEqStatus, ot::core::nowUnixMs());
                }
                handled = true;
            }
        }
        if (state.requestPlayTrack.active) {
            ot::ui::ShellState::PlayTrackRequest req = std::move(state.requestPlayTrack);
            state.requestPlayTrack = {};
            ot::core::QueueItem qi;
            qi.id = req.trackId;
            qi.videoId = req.videoId;
            qi.name = ot::core::toUtf8(req.title);
            qi.artist = ot::core::toUtf8(req.artist);
            qi.album = ot::core::toUtf8(req.album);
            qi.localPath = ot::core::toUtf8(req.localPath);
            qi.coverUrl = ot::core::toUtf8(req.coverSource);
            qi.durationMs = static_cast<int>(std::clamp<int64_t>(
                req.durationMs, 0, (std::numeric_limits<int>::max)()));
            playImmediateItem(std::move(qi));
            handled = true;
        }
        if (!state.requestPlaybackPath.empty()) {
            if (playback) {
                pendingRadioStation.reset();
                std::string playbackError;
                playback->setEqualizer(makeEqSettings());
                playback->setSpeech(makeSpeechSettings());
                if (autoEqCatalog) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
                playback->playFile(fs::path(state.requestPlaybackPath), ot::core::toUtf8(state.requestPlaybackTitle),
                                   ot::core::toUtf8(state.requestPlaybackArtist), state.requestPlaybackDurationMs,
                                   ot::core::toWide(settings.text("outputDeviceId")), settings.exclusiveAudio(),
                                   settings.volume(), &playbackError);
                activePlaybackGen = playback->generation();
                playbackFailStreak = 0;
                sameTrackRetries = 0;
                state.playbackError = ot::core::toWide(playbackError);
                handled = refreshPlaybackState(state, *playback, likedTracks) || handled;
            }
            state.requestPlaybackPath.clear();
            state.requestPlaybackTitle.clear();
            state.requestPlaybackArtist.clear();
            state.requestPlaybackDurationMs = 0;
            handled = true;
        }
        if (state.requestTogglePlayback) {
            if (socialPodcastController && socialPodcastController->isCastConnected()) {
                state.requestTogglePlayback = false;
                state.requestCastTogglePause = true;
            } else if (playback) {
                state.requestTogglePlayback = false;
                if (!state.playbackActive && !state.playbackConnecting) {
                    startIdlePlayback();
                } else {
                    playback->toggle();
                    handled = refreshPlaybackState(state, *playback, likedTracks) || handled;
                }
            }
        }
        if (playback && state.requestStopPlayback) {
            state.requestStopPlayback = false;
            const bool stoppingRadio = pendingRadioStation.has_value() || state.playbackIsRadio;
            playback->stop();
            pendingRadioStation.reset();
            if (stoppingRadio) state.radioSearchStatus = L"Radio playback stopped.";
            handled = refreshPlaybackState(state, *playback, likedTracks) || handled;
        }
        if (state.requestToggleLike) {
            const bool fromPlayerBar = state.requestLikeFromPlayerBar;
            state.requestToggleLike = false;
            state.requestLikeFromPlayerBar = false;
            if (!playback || !state.playbackActive) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"There is no active track to like."),
                                  ot::core::nowUnixMs());
            } else if (state.playbackIsRadio) {
                state.requestToggleCurrentRadioFavorite = true;
            } else if (!likedTracks.ready()) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                  ot::core::trW(L"Liked Songs could not be read, so it was left unchanged."), ot::core::nowUnixMs());
            } else {
                const auto snapshot = playback->snapshot();
                ot::core::LikedTrack track;
                track.id = state.currentTrackId.empty() ? ot::core::localTrackId(snapshot.file) : state.currentTrackId;
                track.title = snapshot.title;
                track.artist = snapshot.artist;
                track.localPath = ot::core::toUtf8(snapshot.file.wstring());
                track.durationMs = snapshot.durationMs;
                const bool liked = likedTracks.toggle(track);
                if (!likedTracks.save(appPaths.likedTracks)) {
                    likedTracks.toggle(track);  // restore memory to the last persisted state
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Liked Songs could not be saved."),
                                      ot::core::nowUnixMs());
                } else {
                    state.currentTrackLiked = liked;
                    refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
                    refreshSmartListResults();
                    {
                        std::ifstream bin(appPaths.bpmStore);
                        if (bin) {
                            const auto doc = nlohmann::json::parse(bin, nullptr, false);
                            if (doc.is_array()) state.bpmAnalyzedCount = static_cast<int>(doc.size());
                            else if (doc.is_object() && doc.contains("tracks") && doc["tracks"].is_object())
                                state.bpmAnalyzedCount = static_cast<int>(doc["tracks"].size());
                        }
                    }
                    state.heartPopInPlayerBar = fromPlayerBar;
                    ot::ui::triggerHeartPop(liked, fromPlayerBar);
                    ot::ui::pushToast(state, liked ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Info,
                                      liked ? ot::core::trW(L"Added to Liked Songs") : ot::core::trW(L"Removed from Liked Songs"),
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestToggleCurrentRadioFavorite) {
            state.requestToggleCurrentRadioFavorite = false;
            constexpr std::string_view radioPrefix = "radio:";
            if (!state.currentTrackId.starts_with(radioPrefix)) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"No radio station is active."),
                                  ot::core::nowUnixMs());
            } else {
                const std::string stationId = state.currentTrackId.substr(radioPrefix.size());
                const auto existing = std::find_if(state.radioFavorites.begin(), state.radioFavorites.end(),
                    [&](const auto& station) { return station.id == stationId; });
                if (existing != state.radioFavorites.end()) {
                    state.radioFavorites.erase(existing);
                    state.radioCurrentFavorite = false;
                    state.radioSearchStatus = L"Removed from Radio Favorites.";
                } else {
                    std::optional<ot::ui::RadioStationUiState> station;
                    const auto findStation = [&](const auto& stations) {
                        const auto found = std::find_if(stations.begin(), stations.end(),
                            [&](const auto& item) { return item.id == stationId; });
                        if (found != stations.end()) station = *found;
                    };
                    findStation(state.radioRecent);
                    if (!station) findStation(state.radioStations);
                    if (!station) {
                        state.radioSearchStatus = L"This station could not be found in the radio library.";
                        ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.radioSearchStatus,
                                          ot::core::nowUnixMs());
                    } else {
                        state.radioFavorites.push_back(std::move(*station));
                        state.radioCurrentFavorite = true;
                        state.radioSearchStatus = L"Added to Radio Favorites.";
                    }
                }
                if (!state.radioSearchStatus.starts_with(L"This station") &&
                    !saveRadioState(appPaths.radio, state)) {
                    state.radioSearchStatus = L"Could not save Radio Favorites.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.radioSearchStatus,
                                      ot::core::nowUnixMs());
                } else if (!state.radioSearchStatus.starts_with(L"This station")) {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.radioSearchStatus,
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestSeekMs >= 0) {
            if (socialPodcastController && socialPodcastController->isCastConnected()) {
                state.requestCastSeekMs = state.requestSeekMs;
                state.requestSeekMs = -1;
            } else if (playback) {
                playback->seekMs(state.requestSeekMs);
                state.requestSeekMs = -1;
                handled = refreshPlaybackState(state, *playback, likedTracks) || handled;
            }
        }
        if (state.requestCreatePlaylist) {
            state.requestCreatePlaylist = false;
            const std::string name = ot::core::toUtf8(state.playlistNameInput);
            if (const auto id = localPlaylists.create(name)) {
                state.selectedPlaylistId = *id;
                state.route = ot::ui::Route::Playlists;
                state.playlistStatus = L"Playlist created.";
                state.playlistNameFocused = false;
                refreshLocalPlaylistRows(state, localPlaylists);
            } else {
                state.playlistStatus = L"The playlist could not be saved.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestImportPlaylistLink) {
            state.requestImportPlaylistLink = false;
            const std::string url = ot::core::toUtf8(state.playlistImportUrl);
            if (!ot::core::isAllowedImportPlaylistUrl(url)) {
                state.playlistStatus = L"Unsupported or unsafe playlist URL (HTTPS YouTube/Spotify/Apple/Deezer/Tidal only).";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
            } else if (!state.playlistImportBusy) {
                state.playlistImportBusy = true;
                state.playlistStatus = L"Fetching playlist details and tracks…";
                const HWND parent = window.hwnd();
                asyncDispatcher->dispatch([asyncDispatcher, parent, url] {
                    auto completion = std::make_unique<PlaylistImportCompletion>();
                    completion->result = ot::app::fetchPlaylistImport(url);
                    asyncDispatcher->postCompletion(kPlaylistImportFinishedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        if (state.requestSavePlaylistDetails) {
            state.requestSavePlaylistDetails = false;
            if (localPlaylists.updateDetails(state.selectedPlaylistId, ot::core::toUtf8(state.playlistNameInput),
                                             ot::core::toUtf8(state.playlistDescriptionInput))) {
                state.playlistStatus = L"Playlist details saved.";
                refreshLocalPlaylistRows(state, localPlaylists);
                const auto saved = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                                [&](const auto& item) { return item.id == state.selectedPlaylistId; });
                if (saved != state.localPlaylists.end()) {
                    state.playlistNameInput = saved->name;
                    state.playlistDescriptionInput = saved->description;
                }
            } else {
                state.playlistStatus = L"Playlist details could not be saved.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestChoosePlaylistCover) {
            state.requestChoosePlaylistCover = false;
            std::vector<uint8_t> encodedCover;
            uint32_t width = 0, height = 0;
            std::wstring coverError;
            if (choosePlaylistCover(window.hwnd(), encodedCover, width, height, coverError)) {
                std::error_code filesystemError;
                fs::create_directories(appPaths.playlistCovers, filesystemError);
                std::string safeId;
                for (const unsigned char value : state.selectedPlaylistId)
                    safeId.push_back(std::isalnum(value) ? static_cast<char>(value) : '_');
                const fs::path destination = appPaths.playlistCovers /
                    (safeId + "-" + std::to_string(ot::core::nowUnixMs()) + "-" +
                     std::to_string(::GetTickCount64()) + ".jpg");
                if (!filesystemError) {
                    const fs::path tempDestination = destination.wstring() + L".tmp";
                    {
                        std::ofstream output(tempDestination, std::ios::binary | std::ios::trunc);
                        if (!output) filesystemError = std::make_error_code(std::errc::io_error);
                        else {
                            output.write(reinterpret_cast<const char*>(encodedCover.data()),
                                         static_cast<std::streamsize>(encodedCover.size()));
                            output.flush();
                            if (!output) filesystemError = std::make_error_code(std::errc::io_error);
                        }
                    }
                    if (!filesystemError) {
                        if (!::MoveFileExW(tempDestination.c_str(), destination.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                            filesystemError = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
                        }
                    }
                    if (filesystemError) {
                        std::error_code cleanupTmp;
                        fs::remove(tempDestination, cleanupTmp);
                    }
                }
                if (!filesystemError && localPlaylists.updateCover(
                        state.selectedPlaylistId, ot::core::toUtf8(destination.wstring()), width, height)) {
                    state.playlistStatus = L"Playlist cover saved.";
                    refreshLocalPlaylistRows(state, localPlaylists);
                } else {
                    std::error_code cleanupError;
                    fs::remove(destination, cleanupError);
                    state.playlistStatus = L"The playlist cover could not be saved.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
                }
            } else if (!coverError.empty()) {
                state.playlistStatus = std::move(coverError);
            }
            handled = true;
        }
        if (state.requestRemovePlaylistCover) {
            state.requestRemovePlaylistCover = false;
            if (localPlaylists.updateCover(state.selectedPlaylistId, {}, 0, 0)) {
                state.playlistStatus = L"Playlist cover removed.";
                refreshLocalPlaylistRows(state, localPlaylists);
            } else {
                state.playlistStatus = L"The playlist cover could not be removed.";
            }
            handled = true;
        }
        if (state.requestDeletePlaylist) {
            state.requestDeletePlaylist = false;
            const std::string deletedId = state.selectedPlaylistId;
            if (localPlaylists.deletePlaylist(deletedId)) {
                state.selectedPlaylistId.clear();
                state.selectedPlaylistIndex = 0;
                state.playlistNameInput.clear();
                state.playlistDescriptionInput.clear();
                state.playlistStatus = L"Playlist deleted.";
                state.playlistUndoAvailable = false;
                removedPlaylistTracks.clear();
                removedPlaylistId.clear();
                playlistOrderUndo.clear();
                playlistOrderUndoId.clear();
                refreshLocalPlaylistRows(state, localPlaylists);
            } else {
                state.playlistStatus = L"Playlist could not be deleted.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestAddCurrentTrackToPlaylist) {
            state.requestAddCurrentTrackToPlaylist = false;
            if (playback && state.playbackActive && state.playbackIsRadio) {
                state.playlistStatus = L"Live stations cannot be added to a local playlist.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.playlistStatus, ot::core::nowUnixMs());
            } else if (playback && state.playbackActive) {
                const auto snapshot = playback->snapshot();
                const std::string artist = snapshot.artist.empty() ? "Unknown Artist" : snapshot.artist;
                const std::string trackId = state.currentTrackId.empty()
                                                ? ot::core::localTrackId(snapshot.file)
                                                : state.currentTrackId;
                const std::string localPath = ot::core::toUtf8(snapshot.file.wstring());
                nlohmann::json track = {
                    {"id", trackId}, {"videoId", ""}, {"name", snapshot.title},
                    {"artists", nlohmann::json::array({{{"id", ""}, {"name", artist}}})},
                    {"album", {{"id", ""}, {"name", "Local Files"}, {"images", nlohmann::json::array()}}},
                    {"durationMs", snapshot.durationMs}, {"explicitContent", false}, {"playable", true},
                    {"addedAt", ot::core::nowUnixSeconds()}, {"trackNumber", 0}, {"discNumber", 0},
                    {"year", 0}, {"albumArtist", ""}, {"listenCount", 0}, {"uid", ""},
                    {"recommended", false}, {"queued", false}, {"localPath", localPath},
                    {"bpm", nullptr}, {"musicalKey", nullptr}, {"camelotKey", nullptr}, {"energy", nullptr},
                    {"replayGainDb", nullptr}, {"replayGainPeak", nullptr}, {"genres", nlohmann::json::array()},
                    {"isAiArtist", false}, {"isPodcast", false}, {"isRadio", false},
                    {"podcastFeedUrl", nullptr}, {"streamUrl", nullptr}, {"addedBy", ""}
                };
                if (localPlaylists.addTracks(state.selectedPlaylistId, {track})) {
                    state.playlistStatus = L"Added the current track.";
                    refreshLocalPlaylistRows(state, localPlaylists);
                } else {
                    state.playlistStatus = L"The current track could not be added.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.playlistStatus, ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestRemovePlaylistTrack || state.requestMovePlaylistTrackUp ||
            state.requestMovePlaylistTrackDown) {
            const bool remove = state.requestRemovePlaylistTrack;
            const bool moveUp = state.requestMovePlaylistTrackUp;
            state.requestRemovePlaylistTrack = false;
            state.requestMovePlaylistTrackUp = false;
            state.requestMovePlaylistTrackDown = false;
            const nlohmann::json* playlist = localPlaylists.find(state.selectedPlaylistId);
            std::size_t trackCount = 0;
            if (playlist && playlist->is_object()) {
                const auto tracks = playlist->find("tracks");
                if (tracks != playlist->end() && tracks->is_array()) trackCount = tracks->size();
            }
            if (remove) {
                const std::size_t oldCount = trackCount;
                auto removed = localPlaylists.removeTracks(state.selectedPlaylistId, {state.selectedPlaylistTrack});
                if (!removed.empty()) {
                    removedPlaylistTracks = std::move(removed);
                    removedPlaylistId = state.selectedPlaylistId;
                    playlistOrderUndoId.clear();
                    playlistOrderUndo.clear();
                    state.playlistUndoAvailable = true;
                    const std::size_t newCount = oldCount > 0 ? oldCount - 1 : 0;
                    state.selectedPlaylistTrack = newCount == 0 ? 0
                        : std::min(state.selectedPlaylistTrack, newCount - 1);
                    state.playlistStatus = L"Track removed. Use Undo Remove or Ctrl+Z to restore it.";
                    refreshLocalPlaylistRows(state, localPlaylists);
                } else {
                    state.playlistStatus = L"Track could not be removed.";
                }
            } else if (state.selectedPlaylistTrack < trackCount) {
                const std::size_t other = moveUp
                                              ? (state.selectedPlaylistTrack > 0 ? state.selectedPlaylistTrack - 1
                                                                                 : state.selectedPlaylistTrack)
                                              : state.selectedPlaylistTrack + 1;
                if ((moveUp && state.selectedPlaylistTrack > 0) || (!moveUp && other < trackCount)) {
                    auto undoOrder = localPlaylists.moveTrack(
                        state.selectedPlaylistId, state.selectedPlaylistTrack, other);
                    if (undoOrder) {
                        rememberPlaylistOrderUndo(state.selectedPlaylistId, std::move(*undoOrder),
                                                  state.selectedPlaylistTrack);
                        state.selectedPlaylistTrack = other;
                        state.playlistStatus = L"Playlist order saved. Use Undo or Ctrl+Z to restore it.";
                        refreshLocalPlaylistRows(state, localPlaylists);
                    } else {
                        state.playlistStatus = L"Playlist order could not be saved.";
                    }
                }
            }
            handled = true;
        }
        if (state.requestReorderPlaylistTrack) {
            state.requestReorderPlaylistTrack = false;
            const std::size_t source = state.playlistReorderSource;
            const std::size_t target = state.playlistReorderTarget;
            if (state.playlistStoreReady && source != target) {
                auto undoOrder = localPlaylists.moveTrack(state.selectedPlaylistId, source, target);
                if (undoOrder) {
                    rememberPlaylistOrderUndo(state.selectedPlaylistId, std::move(*undoOrder), source);
                    state.selectedPlaylistTrack = target;
                    state.playlistStatus = L"Track moved. Use Undo or Ctrl+Z to restore the order.";
                    refreshLocalPlaylistRows(state, localPlaylists);
                } else {
                    state.playlistStatus = L"Track could not be moved.";
                }
            }
            handled = true;
        }
        if (state.requestUndoPlaylistEdit) {
            state.requestUndoPlaylistEdit = false;
            bool restored = false;
            if (state.playlistUndoAvailable && !removedPlaylistTracks.empty() &&
                removedPlaylistId == state.selectedPlaylistId &&
                localPlaylists.reinsertTracks(state.selectedPlaylistId, removedPlaylistTracks)) {
                state.playlistUndoAvailable = false;
                removedPlaylistTracks.clear();
                removedPlaylistId.clear();
                state.playlistStatus = L"Removed track restored.";
                refreshLocalPlaylistRows(state, localPlaylists);
                restored = true;
            } else if (state.playlistUndoAvailable && !playlistOrderUndo.empty() &&
                       playlistOrderUndoId == state.selectedPlaylistId &&
                       localPlaylists.reorderTracks(state.selectedPlaylistId, playlistOrderUndo)) {
                state.playlistUndoAvailable = false;
                state.selectedPlaylistTrack = playlistOrderUndoSelection;
                playlistOrderUndo.clear();
                playlistOrderUndoId.clear();
                state.playlistStatus = L"Playlist order restored.";
                refreshLocalPlaylistRows(state, localPlaylists);
                restored = true;
            }
            if (!restored) {
                state.playlistStatus = L"There is no playlist edit to undo here.";
            }
            handled = true;
        }
        if (state.requestLyricsSave) {
            state.requestLyricsSave = false;
            if (state.currentTrackPath.empty() || state.lyricsPath.empty()) {
                state.lyricsStatus = L"Play a local track before saving a lyric sidecar.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.lyricsStatus, ot::core::nowUnixMs());
            } else {
                if (ot::lyrics::writeLrcFile(fs::path(state.lyricsPath), state.lyricsDocument,
                                             state.lyricsEditor.lines())) {
                    state.lyricsDirty = false;
                    state.activeRichLyrics =
                        ot::lyrics::fromSyncLines(state.lyricsEditor.lines(), ot::lyrics::kSourceFile);
                    if (state.lyricsRomanize && !state.activeRichLyrics.lines.empty()) {
                        const auto rom = ot::lyrics::detectAndRomanizeLyrics(state.activeRichLyrics);
                        ot::lyrics::applyRomanization(state.activeRichLyrics, rom);
                        state.lyricsDetectedScript = rom.script;
                    }
                    state.lyricsStatus = L"Saved the local .lrc sidecar.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.lyricsStatus, ot::core::nowUnixMs());
                } else {
                    state.lyricsStatus = L"Could not save the local .lrc sidecar.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.lyricsStatus, ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestDownloadSettingsChange) {
            state.downloadPreserveOriginal = (state.downloadMp3Kbps == 0);
            settings.set("downloadMp3Kbps", state.downloadMp3Kbps);
            settings.set("sponsorBlockEnabled", state.sponsorBlockEnabled);
            state.requestDownloadSettingsChange = false;
            handled = true;
        }
        if (state.requestSidebarPreferencesChange) {
            state.requestSidebarPreferencesChange = false;
            settings.set("sidebarWidth", ot::ui::SidebarLayout::validWidth(state.sidebarWidth));
            settings.set("sidebarCollapsed", state.sidebarCollapsed);
            handled = true;
        }
        if (state.requestLibraryPreferencesChange) {
            state.requestLibraryPreferencesChange = false;
            nlohmann::json libraryViews = settings.raw().value("libraryView", nlohmann::json::object());
            nlohmann::json librarySorts = settings.raw().value("librarySort", nlohmann::json::object());
            ot::ui::storeLibraryPreferences(libraryViews, librarySorts,
                {state.librarySortMode, state.libraryViewMode});
            settings.set("libraryView", std::move(libraryViews));
            settings.set("librarySort", std::move(librarySorts));
            handled = true;
        }
        if (state.requestUpdateCheckSettingChange) {
            state.requestUpdateCheckSettingChange = false;
            settings.set("updateCheck", state.updateCheckEnabled);
            settings.markDirty();
            if (!state.updateCheckEnabled) ::KillTimer(window.hwnd(), kUpdateAutoCheckTimer);
            handled = true;
        }
        if (state.requestUpdateCheck) {
            state.requestUpdateCheck = false;
            state.updateAvailable = false;
            state.updateNotes.clear();
            startUpdateCheck();
            handled = true;
        }
        if (state.requestUpdateDownload) {
            state.requestUpdateDownload = false;
            startUpdateDownload();
            handled = true;
        }
        if (state.requestUpdateCancel) {
            state.requestUpdateCancel = false;
            if (updateDownloadTask && state.updateDownloading) {
                updateDownloadTask->cancelled.store(true, std::memory_order_relaxed);
                state.updateStatus = L"Cancelling update download…";
            }
            handled = true;
        }
        if (state.requestUpdateSkip) {
            state.requestUpdateSkip = false;
            if (!pendingUpdateRelease.version.empty()) {
                settings.set("skippedVersion", pendingUpdateRelease.version);
                settings.markDirty();
                state.updateAvailable = false;
                state.updateStatus = L"Skipped version " + ot::core::toWide(pendingUpdateRelease.version) + L".";
            }
            handled = true;
        }
        if (state.requestSmartListAdd) {
            state.requestSmartListAdd = false;
            std::string name = ot::core::toUtf8(state.smartListNameInput);
            if (name.empty()) name = "New Rule Playlist " + std::to_string(state.smartRuleLists.size() + 1);
            const std::string id = "rule-" + std::to_string(ot::core::nowUnixMs());
            state.smartRuleLists.push_back(ot::core::makeDefault(id, name));
            state.smartListSelectedIndex = static_cast<int>(state.smartRuleLists.size()) - 1;
            state.smartListNameInput.clear();
            state.smartListStatus = L"Created a dynamic list. Edit its groups and rules to refine the matches.";
            persistSmartLists();
            handled = true;
        }
        if (state.requestSmartListToggleGroup) {
            state.requestSmartListToggleGroup = false;
            if (state.smartListSelectedIndex >= 0 && state.smartListSelectedIndex <
                static_cast<int>(state.smartRuleLists.size())) {
                auto& list = state.smartRuleLists[static_cast<std::size_t>(state.smartListSelectedIndex)];
                list.groups.push_back({state.smartListAnyGroup, {}});
                state.smartListStatus = state.smartListAnyGroup ? L"Added a nested Any group." : L"Added a nested All group.";
                persistSmartLists();
            }
            handled = true;
        }
        if (state.requestSmartListAddRule) {
            state.requestSmartListAddRule = false;
            if (state.smartListSelectedIndex >= 0 && state.smartListSelectedIndex <
                static_cast<int>(state.smartRuleLists.size())) {
                auto& list = state.smartRuleLists[static_cast<std::size_t>(state.smartListSelectedIndex)];
                if (list.groups.empty()) list.groups.push_back({false, {}});
                list.groups.back().rules.push_back({state.smartListField, state.smartListOperator,
                    ot::core::toUtf8(state.smartListValueInput), {}});
                state.smartListValueInput.clear();
                state.smartListStatus = L"Rule added; matching tracks updated.";
                persistSmartLists();
            }
            handled = true;
        }
        if (state.requestSmartListDelete) {
            state.requestSmartListDelete = false;
            if (state.smartListSelectedIndex >= 0 && state.smartListSelectedIndex <
                static_cast<int>(state.smartRuleLists.size())) {
                const int index = state.smartListSelectedIndex;
                ot::ui::Dialog::confirm(&uiWindow, L"Delete Smart List",
                    L"Delete this smart list and its saved rules?", L"Delete", [&, index] {
                        if (index >= 0 && index < static_cast<int>(state.smartRuleLists.size())) {
                            state.smartRuleLists.erase(state.smartRuleLists.begin() + index);
                            state.smartListSelectedIndex = state.smartRuleLists.empty() ? -1 :
                                std::clamp(state.smartListSelectedIndex, 0, static_cast<int>(state.smartRuleLists.size()) - 1);
                            state.smartListStatus = L"Smart list deleted.";
                            persistSmartLists();
                        }
                    }, true);
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
            handled = true;
        }
        if (state.requestSmartListSave) {
            state.requestSmartListSave = false;
            refreshSmartListResults();
            handled = true;
        }
        if (state.requestSmartListImport) {
            state.requestSmartListImport = false;
            std::vector<wchar_t> selectedPath(32768, L'\0');
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof(dialog);
            dialog.hwndOwner = window.hwnd();
            dialog.lpstrFilter = L"Rule list JSON (*.json)\0*.json\0All files (*.*)\0*.*\0\0";
            dialog.lpstrFile = selectedPath.data();
            dialog.nMaxFile = static_cast<DWORD>(selectedPath.size());
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_HIDEREADONLY;
            if (::GetOpenFileNameW(&dialog)) {
                const auto content = ot::core::readFileUtf8(selectedPath.data());
                std::vector<ot::core::SmartRuleList> imported;
                std::string error;
                if (content && ot::core::importJson(*content, imported, &error)) {
                    for (auto& list : imported) {
                        const bool idInUse = std::any_of(state.smartRuleLists.begin(), state.smartRuleLists.end(),
                            [&](const auto& existing) { return existing.id == list.id; });
                        if (idInUse) list.id += "-" + std::to_string(ot::core::nowUnixMs());
                        state.smartRuleLists.push_back(std::move(list));
                    }
                    state.smartListSelectedIndex = static_cast<int>(state.smartRuleLists.size()) - 1;
                    state.smartListStatus = L"Imported rule list JSON.";
                    persistSmartLists();
                } else {
                    state.smartListStatus = content ? L"Rule list JSON was not compatible: " + ot::core::toWide(error)
                                                    : L"Could not read the selected rule list file.";
                }
            }
            handled = true;
        }
        if (state.requestSmartListExport) {
            state.requestSmartListExport = false;
            if (state.smartListSelectedIndex >= 0 && state.smartListSelectedIndex <
                static_cast<int>(state.smartRuleLists.size())) {
                std::vector<wchar_t> selectedPath(32768, L'\0');
                OPENFILENAMEW dialog{};
                dialog.lStructSize = sizeof(dialog);
                dialog.hwndOwner = window.hwnd();
                dialog.lpstrFilter = L"Rule list JSON (*.json)\0*.json\0\0";
                dialog.lpstrFile = selectedPath.data();
                dialog.nMaxFile = static_cast<DWORD>(selectedPath.size());
                dialog.lpstrDefExt = L"json";
                dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_HIDEREADONLY;
                if (::GetSaveFileNameW(&dialog)) {
                    const auto& list = state.smartRuleLists[static_cast<std::size_t>(state.smartListSelectedIndex)];
                    if (ot::core::writeFileUtf8(selectedPath.data(), ot::core::exportJson(list)))
                        state.smartListStatus = L"Exported '" + ot::core::toWide(list.name) + L"'.";
                    else state.smartListStatus = L"Could not export the selected smart list.";
                }
            }
            handled = true;
        }
        if (state.requestConnectChoice) {
            const std::string choice = state.connectChoice;
            state.requestConnectChoice = false;
            state.connectChoice.clear();
            state.connectScreenOpen = false;
            state.connectScreenDismissed = true;
            settings.set("catalogChosen", true);
            settings.markDirty();
            ot::ui::closeShellOverlay(state, ot::ui::ShellOverlayId::ConnectScreen);
            if (choice == "mb") {
                state.requestSwitchCatalog = "mb";
            } else if (choice == "ytm-signin") {
                state.requestSwitchCatalog = "ytm";
                state.route = ot::ui::Route::Settings;
                state.settingsExpandedCards |= (1u << 14);
            } else if (choice == "spotify") {
                state.requestSwitchCatalog = "ytm";
                state.requestSpotifyLogin = true;
            } else if (choice == "local") {
                state.requestSwitchCatalog = "ytm";
                state.route = ot::ui::Route::LocalFiles;
                state.requestChooseLocalFilesFolder = true;
            } else {
                state.requestSwitchCatalog = "ytm";
            }
            handled = true;
        }
        if (!state.requestSwitchCatalog.empty()) {
            const std::string next = (state.requestSwitchCatalog == "mb" || state.requestSwitchCatalog == "musicbrainz")
                                         ? "mb"
                                         : "ytm";
            state.requestSwitchCatalog.clear();
            settings.set("catalogChosen", true);
            if (next != state.openCatalog) {
                state.openCatalog = next;
                settings.set("openCatalog", next);
                settings.markDirty();
                state.homeShelves.clear();
                state.homeShelvesError.clear();
                ++state.homeShelvesRevision;
                startHomeShelvesFetch();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  next == "mb" ? L"Catalog switched to MusicBrainz"
                                               : ot::core::trW(L"Catalog switched to YouTube Music"),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.route == ot::ui::Route::Podcasts && !state.podcastChartsAutoLoaded &&
            state.podcastDiscoverShows.empty() && !state.podcastLoading) {
            state.podcastChartsAutoLoaded = true;
            state.requestPodcastCharts = true;
        }
        if (state.route == ot::ui::Route::Radio && state.radioDynamicTags.empty() &&
            ot::app::qa::fixtureRoot().empty() && !wave4Async->radioTagsFetching.exchange(true)) {
            asyncDispatcher->dispatch([asyncDispatcher, wave4Async]() {
                if (wave4Async->shuttingDown.load(std::memory_order_acquire)) {
                    wave4Async->radioTagsFetching.store(false, std::memory_order_release);
                    return;
                }
                const std::string host = "de1.api.radio-browser.info";
                const std::string endpoint = std::string("https") + "://" + host +
                    "/json/tags?order=stationcount&reverse=true&limit=24&hidebroken=true";
                const auto resp = ot::core::HttpClient::get().get(
                    endpoint, {{"User-Agent", "OmniTune/" OT_APP_VERSION " (native radio browser)"}});
                if (!wave4Async->shuttingDown.load(std::memory_order_acquire) && resp.ok()) {
                    const auto parsed = ot::core::parseRadioTagsJson(resp.body);
                    std::vector<std::pair<std::string, int>> out;
                    out.reserve(parsed.size());
                    for (const auto& t : parsed) out.emplace_back(t.name, t.stationCount);
                    std::lock_guard lock(wave4Async->mu);
                    wave4Async->radioTagsPending = std::move(out);
                    wave4Async->radioTagsReady = true;
                }
                wave4Async->radioTagsFetching.store(false, std::memory_order_release);
            });
        }
        if (state.route == ot::ui::Route::Radio && state.radioStations.empty() &&
            state.radioSearchStatus.empty() && !state.radioLoading)
            state.requestRadioSearch = true;
        if (state.requestRadioSearch) {
            state.requestRadioSearch = false;
            if (!state.radioLoading) startRadioSearch(false);
            handled = true;
        }
        if (state.requestRadioLoadMore) {
            state.requestRadioLoadMore = false;
            if (!state.radioLoading && state.radioHasMore) startRadioSearch(true);
            handled = true;
        }
        if (state.requestToggleRadioFavoriteIndex >= 0) {
            const int index = state.requestToggleRadioFavoriteIndex;
            state.requestToggleRadioFavoriteIndex = -1;
            const std::vector<ot::ui::RadioStationUiState>* source = &state.radioStations;
            if (state.radioTab == ot::ui::RadioTab::Favorites) source = &state.radioFavorites;
            else if (state.radioTab == ot::ui::RadioTab::Recent) source = &state.radioRecent;
            if (index >= 0 && index < static_cast<int>(source->size())) {
                const auto station = (*source)[static_cast<std::size_t>(index)];
                const auto existing = std::find_if(state.radioFavorites.begin(), state.radioFavorites.end(),
                    [&](const auto& item) { return item.id == station.id; });
                if (existing == state.radioFavorites.end()) {
                    state.radioFavorites.push_back(station);
                    state.radioSearchStatus = L"Added to Favorites.";
                } else {
                    state.radioFavorites.erase(existing);
                    state.radioSearchStatus = L"Removed from Favorites.";
                }
                if (!saveRadioState(appPaths.radio, state))
                    state.radioSearchStatus += L" Could not save the radio library.";
                ot::ui::pushToast(state, state.radioSearchStatus.find(L"Could not") != std::wstring::npos
                                      ? ot::ui::ToastKind::Error : ot::ui::ToastKind::Success,
                                  state.radioSearchStatus,
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestRadioSaveCustomStation) {
            state.requestRadioSaveCustomStation = false;
            const std::string streamUrl = ot::core::toUtf8(state.radioCustomUrl);
            if (state.radioCustomName.empty() || streamUrl.empty()) {
                state.radioSearchStatus = L"Enter a station name and stream URL.";
            } else {
                ot::ui::RadioStationUiState station;
                station.id = "custom:" + std::to_string(ot::core::nowUnixMs());
                station.streamUrl = streamUrl;
                station.name = state.radioCustomName;
                station.codec = "Custom stream";
                station.tags = L"Custom";
                std::wstring lowerUrl = state.radioCustomUrl;
                std::transform(lowerUrl.begin(), lowerUrl.end(), lowerUrl.begin(),
                    [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
                station.isHls = lowerUrl.ends_with(L".m3u8");
                state.radioFavorites.push_back(std::move(station));
                state.radioCustomName.clear();
                state.radioCustomUrl.clear();
                state.radioSearchStatus = L"Custom station saved to Favorites.";
                if (!saveRadioState(appPaths.radio, state))
                    state.radioSearchStatus = L"Could not save the custom station.";
                ot::ui::pushToast(state, state.radioSearchStatus.starts_with(L"Could not")
                    ? ot::ui::ToastKind::Error : ot::ui::ToastKind::Success,
                    state.radioSearchStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestSaveStationMix) {
            state.requestSaveStationMix = false;
            std::wstring name = state.stationMixName;
            const auto first = std::find_if_not(name.begin(), name.end(), [](wchar_t ch) { return std::iswspace(ch); });
            const auto last = std::find_if_not(name.rbegin(), name.rend(), [](wchar_t ch) { return std::iswspace(ch); }).base();
            if (first >= last) {
                state.stationMixStatus = L"Enter a name for this station.";
            } else {
                name = std::wstring(first, last);
                auto seeds = currentStationMixSeeds(state);
                if (seeds.empty()) {
                    state.stationMixStatus = L"Add at least one artist, track, tag, or mood seed first.";
                } else {
                    ot::ui::SavedStationMixUiState saved = state.stationMixDraft;
                    if (saved.id.empty()) saved.id = "native-" + std::to_string(ot::core::nowUnixMs());
                    if (saved.createdUnix <= 0) saved.createdUnix = ot::core::nowUnixMs() / 1000;
                    saved.updatedUnix = ot::core::nowUnixMs() / 1000;
                    saved.name = std::move(name);
                    saved.seeds = std::move(seeds);
                    saved.discovery = std::clamp(state.stationMixDiscovery, 0, 100);
                    saved.eraFrom = stationMixYearValue(state.stationMixEraFrom);
                    saved.eraTo = stationMixYearValue(state.stationMixEraTo);
                    const auto existing = std::find_if(state.savedStationMixes.begin(), state.savedStationMixes.end(),
                        [&](const auto& station) { return station.id == saved.id; });
                    if (existing == state.savedStationMixes.end()) {
                        state.savedStationMixes.insert(state.savedStationMixes.begin(), saved);
                        if (state.savedStationMixes.size() > 50) state.savedStationMixes.resize(50);
                        state.stationMixCarouselPage = 0;
                    } else {
                        *existing = saved;
                    }
                    state.stationMixDraft = std::move(saved);
                    state.stationMixDraftSeedsDirty = false;
                    state.stationMixStatus = saveStationMixes(stationMixStorePath(), state)
                        ? L"Station saved." : L"Could not save the station.";
                    ot::ui::pushToast(state, state.stationMixStatus.starts_with(L"Could not")
                        ? ot::ui::ToastKind::Error : ot::ui::ToastKind::Success,
                        state.stationMixStatus, ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestDeleteStationMix) {
            state.requestDeleteStationMix = false;
            if (!state.stationMixDraft.id.empty()) {
                std::erase_if(state.savedStationMixes, [&](const auto& station) {
                    return station.id == state.stationMixDraft.id;
                });
                const bool saved = saveStationMixes(stationMixStorePath(), state);
                state.stationMixDraft = {};
                state.stationMixDraftSeedsDirty = false;
                state.stationMixName.clear();
                state.stationMixArtist.clear();
                state.stationMixTags.clear();
                state.stationMixEraFrom.clear();
                state.stationMixEraTo.clear();
                state.stationMixStatus = saved ? L"Station deleted." : L"Could not update saved stations.";
                ot::ui::pushToast(state, saved ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                                  state.stationMixStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestPlayRadioIndex >= 0) {
            const int index = state.requestPlayRadioIndex;
            state.requestPlayRadioIndex = -1;
            const std::vector<ot::ui::RadioStationUiState>* source = &state.radioStations;
            if (state.radioTab == ot::ui::RadioTab::Favorites) source = &state.radioFavorites;
            else if (state.radioTab == ot::ui::RadioTab::Recent) source = &state.radioRecent;
            if (index >= 0 && index < static_cast<int>(source->size())) {
                const auto station = (*source)[static_cast<std::size_t>(index)];
                if (!playback) {
                    state.radioSearchStatus = L"Radio playback is unavailable in this window.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.radioSearchStatus,
                                      ot::core::nowUnixMs());
                } else {
                    playback->setEqualizer(makeEqSettings());
                    playback->setSpeech(makeSpeechSettings());
                    if (autoEqCatalog) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
                    const std::string stationId = "radio:" + station.id;
                    const std::string artist = station.country.empty() ? "Live radio"
                                                                        : ot::core::toUtf8(station.country);
                    std::string playbackError;
                    if (playback->playRadio(stationId, station.streamUrl, ot::core::toUtf8(station.name), artist,
                                            ot::core::toWide(station.favicon),
                                            ot::core::toWide(settings.text("outputDeviceId")),
                                            settings.exclusiveAudio(), settings.volume(), &playbackError)) {
                        pendingRadioStation = station;
                        state.radioSearchStatus = L"Connecting to " + station.name + L"…";
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.radioSearchStatus,
                                          ot::core::nowUnixMs());
                    } else {
                        state.radioSearchStatus = L"Could not connect to " + station.name + L". " +
                                                  ot::core::toWide(playbackError);
                        ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.radioSearchStatus,
                                          ot::core::nowUnixMs());
                    }
                    handled = refreshPlaybackState(state, *playback, likedTracks) || handled;
                }
            }
            handled = true;
        }
        if (state.requestStationMixSearch) {
            state.requestStationMixSearch = false;
            ::KillTimer(window.hwnd(), kStationMixSearchDebounceTimer);
            state.stationMixSearchScheduledAtMs = 0;
            state.stationMixSearchResults.clear();
            if (state.stationMixArtist.size() < 2) {
                state.stationMixStatus = L"Enter at least two characters to search.";
            } else if (!state.stationMixSearchLoading) {
                state.stationMixSearchLoading = true;
                state.stationMixStatus = L"Searching YouTube Music…";
                startStationMixSearch(ot::core::toUtf8(state.stationMixArtist));
            }
            handled = true;
        }
        if (state.requestStationMixGenerate) {
            state.requestStationMixGenerate = false;
            state.stationMixLoading = true;
            state.stationMixRecordings.clear();
            state.stationMixStatus = L"Building a ListenBrainz radio station…";
            startStationMix();
            handled = true;
        }
        if (state.requestStationMixQueue) {
            state.requestStationMixQueue = false;
            state.stationMixLoading = true;
            state.stationMixStatus = L"Resolving the radio tracks in YouTube Music…";
            startStationMixQueue(state.stationMixRecordings);
            handled = true;
        }
        if (state.requestAnalyseNow) {
            state.requestAnalyseNow = false;
            if (!state.bpmAnalysisEnabled) {
                state.analyseNowBusy = false;
                state.analyseNowStatus = L"BPM & key analysis is turned off in Settings.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.analyseNowStatus, ot::core::nowUnixMs());
                handled = true;
            } else {
            std::vector<AnalyseEntry> entries;
            std::unordered_set<std::wstring> paths;
            const auto addLocal = [&](const std::string& id, const std::wstring& localPath) {
                if (localPath.empty() || !paths.insert(localPath).second) return;
                const fs::path path(localPath);
                std::error_code ec;
                if (fs::is_regular_file(path, ec) && !ec)
                    entries.emplace_back(id.empty() ? ot::core::toUtf8(localPath) : id, path);
            };
            for (const auto& track : state.likedTracks) addLocal(track.id, track.localPath);
            for (const auto& playlist : state.localPlaylists)
                for (const auto& track : playlist.tracks) addLocal(track.id, track.localPath);
            state.analyseNowCompleted = 0;
            state.analyseNowTotal = static_cast<int>(entries.size());
            state.analyseNowBusy = true;
            state.analyseNowStatus = entries.empty() ? L"No local files are available in Liked Songs or Playlists."
                                                     : L"Starting local BPM analysis…";
            if (entries.empty()) state.analyseNowBusy = false;
            else startAnalyseNow(std::move(entries));
            handled = true;
            }
        }
        if (state.requestImportLastfmHistory) {
            state.requestImportLastfmHistory = false;
            std::vector<fs::path> files;
            if (chooseAnalyticsFiles(window.hwnd(), false, files)) {
                const std::size_t count = history.importLastfmExportFiles(files);
                const bool saved = history.save(appPaths.history);
                refreshHistoryView();
                refreshSmartListResults();
                state.analyticsImportStatus = count > 0
                                                  ? L"Imported " + std::to_wstring(count) + L" Last.fm plays."
                                                  : L"No new Last.fm plays were found.";
                if (!saved) state.analyticsImportStatus += L" Could not save history.";
                ot::ui::pushToast(state, saved ? (count > 0 ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Info)
                                               : ot::ui::ToastKind::Error,
                                  state.analyticsImportStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestImportListenBrainzHistory) {
            state.requestImportListenBrainzHistory = false;
            std::vector<fs::path> files;
            if (chooseAnalyticsFiles(window.hwnd(), true, files)) {
                const std::size_t count = history.importListenBrainzExportFiles(files);
                const bool saved = history.save(appPaths.history);
                refreshHistoryView();
                refreshSmartListResults();
                state.analyticsImportStatus = count > 0
                                                  ? L"Imported " + std::to_wstring(count) + L" ListenBrainz plays."
                                                  : L"No new ListenBrainz plays were found.";
                if (!saved) state.analyticsImportStatus += L" Could not save history.";
                ot::ui::pushToast(state, saved ? (count > 0 ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Info)
                                               : ot::ui::ToastKind::Error,
                                  state.analyticsImportStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestClearLastfmHistory) {
            state.requestClearLastfmHistory = false;
            history.removeImported("lastfm-import");
            const bool saved = history.save(appPaths.history);
            refreshHistoryView();
            refreshSmartListResults();
            state.analyticsImportStatus = saved ? L"Cleared imported Last.fm plays."
                                                : L"Could not save cleared listening history.";
            ot::ui::pushToast(state, saved ? ot::ui::ToastKind::Info : ot::ui::ToastKind::Error,
                              state.analyticsImportStatus, ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestClearListenBrainzHistory) {
            state.requestClearListenBrainzHistory = false;
            history.removeImported("listenbrainz-import");
            const bool saved = history.save(appPaths.history);
            refreshHistoryView();
            refreshSmartListResults();
            state.analyticsImportStatus = saved ? L"Cleared imported ListenBrainz plays."
                                                : L"Could not save cleared listening history.";
            ot::ui::pushToast(state, saved ? ot::ui::ToastKind::Info : ot::ui::ToastKind::Error,
                              state.analyticsImportStatus, ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestImportListenBrainzUsername) {
            state.requestImportListenBrainzUsername = false;
            std::string username = ot::core::toUtf8(state.listenBrainzUsername);
            const auto isSpace = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
            while (!username.empty() && isSpace(static_cast<unsigned char>(username.front()))) username.erase(0, 1);
            while (!username.empty() && isSpace(static_cast<unsigned char>(username.back()))) username.pop_back();
            if (username.empty()) {
                state.analyticsImportStatus = L"Enter a ListenBrainz username first.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.analyticsImportStatus,
                                  ot::core::nowUnixMs());
            } else if (!state.analyticsImportBusy) {
                state.analyticsImportBusy = true;
                state.analyticsImportStatus = L"Fetching up to 1,000 recent ListenBrainz listens…";
                const HWND parent = window.hwnd();
                asyncDispatcher->dispatch([asyncDispatcher, parent, username = std::move(username)] {
                    auto completion = std::make_unique<ListenBrainzFetchCompletion>();
                    const std::string url = "https://api.listenbrainz.org/1/user/" +
                                            ot::core::urlEncode(username) + "/listens?count=1000";
                    const auto response = ot::core::HttpClient::get().get(url);
                    if (response.ok()) completion->body = response.body;
                    else completion->error = response.error.empty()
                                                 ? "ListenBrainz request failed (HTTP " +
                                                       std::to_string(response.status) + ")."
                                                 : response.error;
                    asyncDispatcher->postCompletion(kListenBrainzFetchFinishedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        if (state.requestOpenYearReview) {
            state.requestOpenYearReview = false;
            buildYearReview();
            state.route = ot::ui::Route::YearReview;
            handled = true;
        }
        if (state.requestYearReviewLocalExport) {
            state.requestYearReviewLocalExport = false;
            std::vector<nlohmann::json> playlistTracks;
            playlistTracks.reserve(state.yearReviewTracks.size());
            for (const auto& track : state.yearReviewTracks) {
                nlohmann::json artists = nlohmann::json::array();
                if (!track.artist.empty()) artists.push_back({{"name", ot::core::toUtf8(track.artist)}});
                playlistTracks.push_back({{"id", track.id}, {"name", ot::core::toUtf8(track.title)},
                                          {"artists", std::move(artists)},
                                          {"album", {{"name", ot::core::toUtf8(track.album)}}},
                                          {"durationMs", track.durationMs},
                                          {"localPath", ot::core::toUtf8(track.localPath)}});
            }
            const std::string name = "OmniTune Year Review " + std::to_string(state.yearReviewYear);
            if (const auto id = localPlaylists.create(name, playlistTracks)) {
                refreshLocalPlaylistRows(state, localPlaylists);
                state.yearReviewStatus = L"Saved as '" + ot::core::toWide(name) + L"' in Playlists.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.yearReviewStatus,
                                  ot::core::nowUnixMs());
            } else {
                state.yearReviewStatus = L"Could not save the Year Review playlist.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.yearReviewStatus,
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestYearReviewSpotifyExport) {
            state.requestYearReviewSpotifyExport = false;
            std::vector<std::string> spotifyTrackIds;
            for (const auto& track : state.yearReviewTracks) {
                std::string id = track.id;
                constexpr std::string_view prefix = "spotify:track:";
                if (id.rfind(prefix, 0) == 0) id.erase(0, prefix.size());
                const bool base62 = id.size() == 22 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
                    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
                });
                if (base62) spotifyTrackIds.push_back(std::move(id));
            }
            if (!spotifySessionPtr->hasActiveAccount()) {
                state.yearReviewStatus = L"Connect a Spotify account in Settings to export there.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.yearReviewStatus,
                                  ot::core::nowUnixMs());
            } else if (spotifyTrackIds.empty()) {
                state.yearReviewStatus = L"This history has no Spotify track IDs to export.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.yearReviewStatus,
                                  ot::core::nowUnixMs());
            } else if (!state.yearReviewExportBusy) {
                state.yearReviewExportBusy = true;
                state.yearReviewStatus = L"Creating a Spotify playlist…";
                const HWND parent = window.hwnd();
                const auto session = spotifySessionPtr;
                const std::string name = "OmniTune Year Review " + std::to_string(state.yearReviewYear);
                asyncDispatcher->dispatch([asyncDispatcher, parent, session, tracks = std::move(spotifyTrackIds), name] {
                    auto completion = std::make_unique<YearReviewSpotifyCompletion>();
                    try {
                        const std::string uri = session->api().createPlaylist(name, "Created from OmniTune Year Review");
                        completion->ok = !uri.empty() && session->api().addToPlaylist(uri, tracks);
                        completion->message = completion->ok
                                                  ? "Spotify playlist created (" + std::to_string(tracks.size()) + " tracks)."
                                                  : "Spotify could not create or fill the Year Review playlist.";
                    } catch (const std::exception& error) {
                        completion->message = error.what();
                    }
                    asyncDispatcher->postCompletion(kYearReviewSpotifyFinishedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        if (state.requestChooseDownloadsDirectory) {
            state.requestChooseDownloadsDirectory = false;
            fs::path selectedDirectory;
            if (chooseFolder(window.hwnd(), selectedDirectory, L"Choose OmniTune download folder")) {
                state.downloadsDirectory = selectedDirectory.wstring();
                settings.set("downloadsDir", ot::core::toUtf8(state.downloadsDirectory));
                if (socialPodcastController) socialPodcastController->updateDownloadsDirectory(selectedDirectory);
            }
            handled = true;
        }
        if (state.requestChooseLocalFilesFolder) {
            state.requestChooseLocalFilesFolder = false;
            fs::path selectedDirectory;
            if (chooseFolder(window.hwnd(), selectedDirectory, L"Choose a music folder")) {
                const std::wstring candidate = selectedDirectory.wstring();
                const std::wstring key = localScanPathKey(selectedDirectory);
                const bool alreadyAdded = std::any_of(state.localFilesFolders.begin(), state.localFilesFolders.end(),
                    [&](const std::wstring& folder) { return localScanPathKey(folder) == key; });
                if (!alreadyAdded) {
                    state.localFilesFolders.push_back(candidate);
                    nlohmann::json folders = nlohmann::json::array();
                    for (const auto& folder : state.localFilesFolders) folders.push_back(ot::core::toUtf8(folder));
                    settings.set("localFolders", std::move(folders));
                    state.localFilesLoaded = false;
                    startLocalFilesScan();
                }
            }
            handled = true;
        }
        if (state.requestRemoveLocalFilesFolder.size() > 0) {
            const std::wstring removed = std::move(state.requestRemoveLocalFilesFolder);
            state.requestRemoveLocalFilesFolder.clear();
            const std::wstring removedKey = localScanPathKey(removed);
            std::erase_if(state.localFilesFolders, [&](const std::wstring& folder) {
                return localScanPathKey(folder) == removedKey;
            });
            if (localPathWithin(fs::path(state.localFilesCurrentFolder), fs::path(removed)))
                state.localFilesCurrentFolder.clear();
            nlohmann::json folders = nlohmann::json::array();
            for (const auto& folder : state.localFilesFolders) folders.push_back(ot::core::toUtf8(folder));
            settings.set("localFolders", std::move(folders));
            state.localFilesLoaded = false;
            startLocalFilesScan();
            handled = true;
        }
        if (state.requestRescanLocalFiles) {
            state.requestRescanLocalFiles = false;
            state.localFilesLoaded = false;
            startLocalFilesScan();
            handled = true;
        }
        if (state.requestLocalFilesPreferencesChange) {
            state.requestLocalFilesPreferencesChange = false;
            const char* view = state.localFilesTab == ot::ui::LocalFilesTab::Albums ? "albums" :
                               state.localFilesTab == ot::ui::LocalFilesTab::Artists ? "artists" :
                               state.localFilesTab == ot::ui::LocalFilesTab::Folders ? "folders" : "songs";
            settings.set("localView", view);
            settings.set("localFolder", ot::core::toUtf8(state.localFilesCurrentFolder));
            handled = true;
        }
        if (state.requestStartupSettingsChange) {
            state.requestStartupSettingsChange = false;
            settings.set("startInTray", state.startInTray);
            settings.set("closeToTray", state.closeToTray);
            settings.set("startWithWindows", state.startWithWindows);
            settings.set("trayIconMono", state.trayIconMono);
            settings.set("taskbarProgress", state.taskbarProgressEnabled);
            settings.set("songNotifications", state.songNotificationsEnabled);
            if (ot::app::qa::fixtureRoot().empty() && ot::app::autostart::allowed()) {
                ot::app::autostart::sync(state.startWithWindows, ot::app::commands::autostartExe());
            }
            if (tray) tray->setMono(state.trayIconMono);
            if (songNotifier) songNotifier->setEnabled(state.songNotificationsEnabled);
            syncShellIntegrations(false);
            handled = true;
        }
        if (state.requestThemeChange) {
            state.requestThemeChange = false;
            const bool presetSwitched = (state.themeDark != settings.text("themeDark")) ||
                                        (state.themeLight != settings.text("themeLight")) ||
                                        (state.themeMode != settings.integer("theme"));
            if (presetSwitched && state.customThemeActive) {
                state.customThemeActive = false;
                settings.set("customThemeActive", false);
            }
            settings.set("theme", state.themeMode);
            settings.set("themeDark", state.themeDark);
            settings.set("themeLight", state.themeLight);
            settings.set("accentMode", state.accentMode);
            settings.set("fixedAccent", state.fixedAccent);
            settings.set("uiFont", ot::core::toUtf8(state.uiFont));
            settings.set("grain", state.grainEnabled);
            settings.set("reduceMotion", state.reduceMotion);
            const int clampedRadius = ot::gfx::corners::clampSetting(state.cornerRadiusPx);
            state.cornerRadiusPx = clampedRadius;
            settings.set("cornerRadius", clampedRadius);
            ot::ui::setCornerRadius(clampedRadius);
            settings.set("seekWave", state.seekWaveEnabled);
            settings.set("edgeLight", state.edgeLightEnabled);
            settings.set("pageTransitions", state.pageTransitionsEnabled);
            settings.set("uiZoom", state.uiZoomPercent);
            window.setZoom(static_cast<float>(std::clamp(state.uiZoomPercent, 80, 150)) / 100.0f);
            settings.set("compactLists", state.compactLists);
            settings.set("micaBackdrop", state.micaBackdropEnabled);
            ot::ui::motion::setReduced(state.reduceMotion);
            const int dwmPref = ot::gfx::corners::dwmPreference(state.cornerRadiusPx);
            if (HWND hw = window.hwnd()) {
                ::DwmSetWindowAttribute(hw, DWMWA_WINDOW_CORNER_PREFERENCE, &dwmPref, sizeof(dwmPref));
                constexpr DWORD kDwmSystemBackdropType = 38;
                const int backdrop = state.micaBackdropEnabled ? 2 /* DWMSBT_MAINWINDOW */ : 1 /* DWMSBT_NONE */;
                ::DwmSetWindowAttribute(hw, kDwmSystemBackdropType, &backdrop, sizeof(backdrop));
            }
            state.windowCornerRadiusDip = ot::gfx::corners::dwmRadius(state.cornerRadiusPx);
            applyTheme();
            handled = true;
        }
        if (state.requestAudioSettingsChange) {
            state.requestAudioSettingsChange = false;
            const float volume = static_cast<float>(state.volumePercent) / 100.0f;
            settings.set("volume", volume);
            settings.set("exclusiveAudio", state.exclusiveAudio);
            settings.set("outputDeviceId", ot::core::toUtf8(state.outputDeviceId));
            settings.set("outputDeviceName", ot::core::toUtf8(state.outputDeviceName));
            syncAudioFocusSettings();
            settings.set("normalizeVolume", state.normalizeVolume);
            settings.set("loudnessTarget", state.loudnessTarget);
            settings.set("transition", state.transitionMode);
            settings.set("crossfadeSec", state.crossfadeSec);
            settings.set("crossfeed", state.crossfeedPreset);
            settings.set("musicSpeed", state.musicSpeed);
            settings.set("podcastSpeed", state.podcastSpeed);
            settings.set("quality", state.audioQualityTier);
            settings.set("sponsorBlockEnabled", state.sponsorBlockEnabled);
            settings.set("sponsorBlockCategories", state.sponsorBlockCategories);
            sponsorBlock.setEnabled(state.sponsorBlockEnabled);
            sponsorBlock.setCategoriesCsv(state.sponsorBlockCategories);
            if (playback) {
                playback->setVolume(volume);
                playback->setLoudnessSettings(state.normalizeVolume, state.loudnessTarget);
                playback->setPlaybackSpeed(state.musicSpeed);
                playback->setCrossfeed(ot::audio::crossfeedFromId(state.crossfeedPreset));
            }
            refreshOutputFormatText();
            refreshAutoEqProfileView();
            handled = true;
        }
        if (state.requestCyclePlaybackSpeed) {
            state.requestCyclePlaybackSpeed = false;
            static constexpr float kSpeeds[]{0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};
            int best = 2;
            for (int i = 0; i < 7; ++i) {
                if (std::fabs(kSpeeds[i] - state.musicSpeed) < std::fabs(kSpeeds[best] - state.musicSpeed)) best = i;
            }
            state.musicSpeed = kSpeeds[(best + 1) % 7];
            settings.set("musicSpeed", state.musicSpeed);
            if (playback) playback->setPlaybackSpeed(state.musicSpeed);
            wchar_t buf[48]{};
            std::swprintf(buf, 48, L"Playback speed: %.2gx", state.musicSpeed);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, buf, ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestToggleVisualizer) {
            state.requestToggleVisualizer = false;
            ot::ui::toggleShellOverlay(state, ot::ui::ShellOverlayId::Visualizer);
            handled = true;
        }
        if (state.requestVisualizerSettingsChange) {
            state.requestVisualizerSettingsChange = false;
            settings.set("visualizerMode", state.visualizerMode);
            settings.set("visualizerLyrics", state.visualizerLyrics);
            handled = true;
        }
        if (state.requestOpenSleepTimerMenu && window.hwnd()) {
            state.requestOpenSleepTimerMenu = false;
            HMENU menu = ::CreatePopupMenu();
            if (menu) {
                struct Opt { UINT id; int mins; const wchar_t* label; };
                static constexpr Opt kOpts[] = {
                    {1, 5, L"5 minutes"}, {2, 10, L"10 minutes"}, {3, 15, L"15 minutes"},
                    {4, 30, L"30 minutes"}, {5, 45, L"45 minutes"}, {6, 60, L"60 minutes"},
                    {7, -1, L"End of track"}};
                for (const auto& o : kOpts) {
                    UINT flags = MF_STRING;
                    if (o.mins == -1 && sleepTimer.mode() == ot::core::SleepTimerMode::EndOfTrack) flags |= MF_CHECKED;
                    ::AppendMenuW(menu, flags, o.id, o.label);
                }
                if (sleepTimer.active()) {
                    ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    const std::wstring cancelLbl = L"Cancel timer (" + sleepTimer.shortLabel(ot::core::nowUnixMs()) + L")";
                    ::AppendMenuW(menu, MF_STRING, 8, cancelLbl.c_str());
                }
                POINT pt{};
                ::GetCursorPos(&pt);
                const UINT cmd = ::TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                                  pt.x, pt.y, 0, window.hwnd(), nullptr);
                ::DestroyMenu(menu);
                if (cmd >= 1 && cmd <= 6) state.requestSleepTimerMinutes = kOpts[cmd - 1].mins;
                else if (cmd == 7) state.requestSleepTimerMinutes = -1;
                else if (cmd == 8) state.requestSleepTimerMinutes = 0;
            }
            handled = true;
        }
        if (state.requestSleepTimerMinutes != -999) {
            const int reqMin = state.requestSleepTimerMinutes;
            state.requestSleepTimerMinutes = -999;
            const int64_t nowMs = ot::core::nowUnixMs();
            if (reqMin == 0) {
                sleepTimer.cancel();
                if (playback) playback->setFadeOutGain(1.0f);
                state.sleepTimerActive = false;
                state.sleepTimerEndOfTrack = false;
                state.sleepTimerLabel.clear();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Sleep timer cancelled."), nowMs);
            } else if (reqMin < 0) {
                sleepTimer.setEndOfTrack();
                state.sleepTimerActive = true;
                state.sleepTimerEndOfTrack = true;
                state.sleepTimerLabel = L"End";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Sleep timer: stops at end of track."), nowMs);
            } else {
                sleepTimer.setMinutes(reqMin, nowMs);
                state.sleepTimerActive = true;
                state.sleepTimerEndOfTrack = false;
                state.sleepTimerLabel = sleepTimer.shortLabel(nowMs);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  L"Sleep timer set for " + std::to_wstring(reqMin) + L" min.", nowMs);
            }
            handled = true;
        }
        if (state.requestEqSettingsChange) {
            state.requestEqSettingsChange = false;
            settings.set("eqEnabled", state.eqEnabled);
            settings.set("eqPreampDb", state.eqPreampDb);
            settings.set("eqGains", std::vector<float>(state.eqGainsDb.begin(), state.eqGainsDb.end()));
            settings.set("eqPreset", state.eqPreset);
            refreshEqCurveState();
            if (playback) playback->setEqualizer(makeEqSettings());
            handled = true;
        }
        if (state.requestImportAutoEqProfile) {
            state.requestImportAutoEqProfile = false;
            fs::path importedFile;
            if (autoEqCatalog && chooseAutoEqFile(window.hwnd(), importedFile)) {
                std::string importError;
                const auto name = autoEqCatalog->importProfileFile(importedFile, &importError);
                const std::string devId = ot::core::toUtf8(state.outputDeviceId);
                if (!name) {
                    state.autoEqStatus = importError.empty() ? std::wstring(L"Could not import AutoEq file.")
                                                             : ot::core::toWide(importError);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.autoEqStatus, ot::core::nowUnixMs());
                } else if (!autoEqCatalog->bindProfileToDevice(devId, *name)) {
                    state.autoEqStatus = L"Could not bind imported AutoEq profile to this output.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.autoEqStatus, ot::core::nowUnixMs());
                } else {
                    refreshAutoEqProfileView();
                    if (playback) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
                    state.autoEqStatus = L"Imported AutoEq '" + ot::core::toWide(*name) + L"'.";
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.autoEqStatus, ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestClearAutoEqProfile) {
            state.requestClearAutoEqProfile = false;
            if (autoEqCatalog) {
                autoEqCatalog->unbindProfileFromDevice(ot::core::toUtf8(state.outputDeviceId));
                refreshAutoEqProfileView();
                if (playback) playback->setDeviceEqProfiles(autoEqCatalog->engineProfiles());
                state.autoEqStatus = L"Cleared headphone correction for this output.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.autoEqStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestPodcastSettingsChange) {
            state.requestPodcastSettingsChange = false;
            settings.set("podcastVoiceBoost", state.podcastVoiceBoost);
            settings.set("podcastTrimSilence", state.podcastTrimSilence);
            if (playback) playback->setSpeech(makeSpeechSettings());
            handled = true;
        }
        if (state.requestBehaviorSettingsChange) {
            state.requestBehaviorSettingsChange = false;
            settings.set("syncOnMetered", state.syncOnMetered);
            settings.set("newReleaseNotifications", state.newReleaseNotifications);
            settings.set("genreLookup", state.genreLookup);
            settings.set("preloadNext", state.preloadNext);
            settings.set("endlessPlayback", state.endlessPlayback);
            settings.set("smartShuffle", state.smartShuffle);
            settings.set("tasteModel", state.tasteModel);
            settings.set("altSource", state.altSource);
            settings.set("altSoundCloud", state.altSoundCloud);
            if (playback) {
                playback->setAltSource(state.altSource, settings.text("altSourceInstance"), state.altSoundCloud);
            }
            settings.set("previewMode", state.previewMode);
            settings.set("pauseOnDeviceLoss", state.pauseOnDeviceLoss);
            settings.set("resumeOnDeviceReturn", state.resumeOnDeviceReturn);
            settings.set("callAction", state.callAction);
            syncAudioFocusSettings();
            settings.set("compactLists", state.compactLists);
            settings.set("syncPaused", state.syncPaused);
            settings.set("syncRemoveDropped", state.syncRemoveDropped);
            settings.set("syncCapGb", state.syncCapGb);
            settings.set("skipExplicit", state.skipExplicitEnabled);
            handled = true;
        }
        if (state.requestJamSettingsChange) {
            state.requestJamSettingsChange = false;
            settings.set("jamName", ot::core::toUtf8(state.jamName));
            settings.set("jamBroker", ot::core::toUtf8(state.jamBroker));
            handled = true;
        }
        if (state.requestAccentApply) {
            state.requestAccentApply = false;
            settings.set("accentMode", state.accentMode);
            settings.set("fixedAccent", state.fixedAccent);
            applyTheme();
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Accent color saved."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestAccentCancel) {
            state.requestAccentCancel = false;
            state.fixedAccent = settings.text("fixedAccent");
            applyTheme();
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Accent color reverted."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestBpmSettingsChange) {
            state.requestBpmSettingsChange = false;
            settings.set("bpmAnalysis", state.bpmAnalysisEnabled);
            settings.set("keyNotation", state.keyNotation);
            handled = true;
        }
        if (state.requestStorageSettingsChange) {
            state.requestStorageSettingsChange = false;
            settings.set("audioCacheMb", state.audioCacheMb);
            if (downloadCache) {
                downloadCache->setMaxBytes(static_cast<uint64_t>((std::max)(64, state.audioCacheMb)) * 1024ULL * 1024ULL);
            }
            handled = true;
        }
        if (state.requestClearImageCache) {
            state.requestClearImageCache = false;
            const uint64_t freed = ot::core::clearDirectoryContents(appPaths.imageCache);
            state.imageCacheSizeText = L"0 MB";
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              ot::core::trW(L"Image cache cleared ({} MB freed).",
                                            {std::to_wstring(freed / (1024 * 1024))}),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestClearCatalogCache) {
            state.requestClearCatalogCache = false;
            const uint64_t freed = ot::core::clearDirectoryContents(appPaths.ytmusicCache);
            state.catalogCacheSizeText = L"0 MB";
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              ot::core::trW(L"Catalog cache cleared ({} MB freed).",
                                            {std::to_wstring(freed / (1024 * 1024))}),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestClearAudioCache) {
            state.requestClearAudioCache = false;
            const uint64_t freed = ot::core::clearDirectoryContents(appPaths.audioCache);
            state.audioCacheSizeText = L"0 MB";
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              ot::core::trW(L"Song audio cache cleared ({} MB freed).",
                                            {std::to_wstring(freed / (1024 * 1024))}),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestOpenCrashReportsFolder) {
            state.requestOpenCrashReportsFolder = false;
            std::error_code ec;
            std::filesystem::create_directories(appPaths.crashes, ec);
            ::ShellExecuteW(nullptr, L"open", appPaths.crashes.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            handled = true;
        }
        if (state.requestClearSnoozeAndBlacklist) {
            state.requestClearSnoozeAndBlacklist = false;
            blacklistStore.clear();
            blacklistStore.save(blacklistPath);
            snoozeStore.clear();
            snoozeStore.save();
            syncSnoozeUi(state, snoozeStore);
            state.blacklistTracks.clear();
            state.blacklistArtists.clear();
            const std::size_t blkCount = blacklistStore.tracks().size() + blacklistStore.artists().size();
            const std::size_t snzCount = state.snoozedTrackIds.size();
            state.blocklistSnoozeSummary = L"Blocked songs/artists: " + std::to_wstring(blkCount) +
                                           L" · Snoozed (30d): " + std::to_wstring(snzCount);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Cleared local blocklist and 30-day snoozes."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestOpenReleaseNotes) {
            state.requestOpenReleaseNotes = false;
            if (!pendingUpdateRelease.pageUrl.empty()) {
                const std::wstring url = ot::core::toWide(pendingUpdateRelease.pageUrl);
                if (url.starts_with(L"https://github.com/soupashh-ship-it/OmniTune-Windows/releases/") ||
                    url.starts_with(L"https://github.com/soupashh-ship-it/omnitune-windows/releases/")) {
                    ::ShellExecuteW(window.hwnd(), L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    state.updateStatus = L"Opened release notes for v" + ot::core::toWide(pendingUpdateRelease.version) + L".";
                } else {
                    state.updateStatus = L"Blocked untrusted release notes URL.";
                }
            } else if (!pendingUpdateRelease.notes.empty()) {
                const std::wstring firstLine = ot::core::toWide(pendingUpdateRelease.notes.substr(0, 220));
                state.updateStatus = L"v" + ot::core::toWide(pendingUpdateRelease.version) + L": " + firstLine;
            } else {
                state.updateStatus = L"No newer release notes loaded yet. Click Check for updates first.";
            }
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.updateStatus, ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestOpenUninstallDialog) {
            state.requestOpenUninstallDialog = false;
            state.uninstallCommandText.clear();
            wchar_t buf[1024]{};
            DWORD cb = sizeof(buf);
            if (::RegGetValueW(HKEY_CURRENT_USER, ot::setup::kUninstallSubKey, L"UninstallString",
                               RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &cb) == ERROR_SUCCESS) {
                state.uninstallCommandText = buf;
            }
            state.uninstallConfirmOpen = true;
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::UninstallConfirmDialog);
            handled = true;
        }
        if (state.requestConfirmUninstall) {
            state.requestConfirmUninstall = false;
            bool launched = false;
            if (!state.uninstallCommandText.empty()) {
                std::wstring_view raw(state.uninstallCommandText);
                while (!raw.empty() && (raw.front() == L' ' || raw.front() == L'\t')) raw.remove_prefix(1);
                std::wstring exeText;
                std::wstring argsText;
                if (!raw.empty() && raw.front() == L'"') {
                    raw.remove_prefix(1);
                    const auto endQuote = raw.find(L'"');
                    if (endQuote != std::wstring_view::npos) {
                        exeText.assign(raw.substr(0, endQuote));
                        argsText.assign(raw.substr(endQuote + 1));
                    }
                } else {
                    const auto sp = raw.find_first_of(L" \t");
                    exeText.assign(raw.substr(0, sp));
                    if (sp != std::wstring_view::npos) argsText.assign(raw.substr(sp));
                }
                while (!argsText.empty() && (argsText.front() == L' ' || argsText.front() == L'\t')) {
                    argsText.erase(argsText.begin());
                }
                wchar_t selfPathBuf[MAX_PATH]{};
                const DWORD selfLen = ::GetModuleFileNameW(nullptr, selfPathBuf, MAX_PATH);
                std::error_code ec;
                const fs::path exePath = fs::weakly_canonical(fs::path(exeText), ec);
                const bool exeOk = !ec && !exeText.empty() && selfLen > 0 && selfLen < MAX_PATH;
                const fs::path expectedDir = exeOk ? fs::weakly_canonical(fs::path(selfPathBuf).parent_path(), ec) : fs::path{};
                const DWORD attrs = exeOk ? ::GetFileAttributesW(exePath.c_str()) : INVALID_FILE_ATTRIBUTES;
                const bool safeFile = exeOk && !ec && attrs != INVALID_FILE_ATTRIBUTES &&
                                      (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
                                      fs::is_regular_file(exePath, ec) &&
                                      _wcsicmp(exePath.parent_path().c_str(), expectedDir.c_str()) == 0;
                if (safeFile) {
                    std::wstring cmdLine = L"\"" + exePath.wstring() + L"\"";
                    if (!argsText.empty()) cmdLine += L" " + argsText;
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    PROCESS_INFORMATION pi{};
                    if (::CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                         exePath.parent_path().c_str(), &si, &pi)) {
                        ::CloseHandle(pi.hThread);
                        ::CloseHandle(pi.hProcess);
                        ::PostMessageW(window.hwnd(), WM_CLOSE, 0, 0);
                        launched = true;
                    } else {
                        ot::core::Log::warn("Uninstall", "CreateProcessW failed, GetLastError=" + std::to_string(::GetLastError()));
                    }
                } else {
                    ot::core::Log::warn("Uninstall", "Rejected unexpected UninstallString target outside install directory");
                }
                if (!launched) {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Could not launch the OmniTune uninstaller."), ot::core::nowUnixMs());
                }
            } else {
                ::ShellExecuteW(window.hwnd(), L"open", L"ms-settings:appsfeatures", nullptr, nullptr, SW_SHOWNORMAL);
            }
            handled = true;
        }
        if (state.requestVideoSettingsChange) {
            state.requestVideoSettingsChange = false;
            settings.set("videoQuality", state.videoQuality);
            settings.set("videoOfficial", state.videoOfficial);
            settings.set("rememberVideoMode", state.rememberVideoMode);
            if (state.videoModeActive) startVideoResolve({}, false);
            handled = true;
        }
        if (state.requestLyricsSettingsChange) {
            state.requestLyricsSettingsChange = false;
            const bool langChanged = (settings.text("lyricsTranslateTo") != state.lyricsTranslateTo);
            settings.set("lyricsEnabled", state.lyricsEnabled);
            settings.set("lyricsRomanize", state.lyricsRomanize);
            settings.set("lyricsTranslate", state.lyricsTranslateEnabled);
            settings.set("lyricsTranslateTo", state.lyricsTranslateTo);
            settings.set("lyricsInDownloads", state.lyricsInDownloads);
            settings.set("lyricsSources", state.lyricsSources);
            if (langChanged) {
                state.lyricsTranslatedLines.clear();
                state.lyricsTranslateStatus.clear();
                if (state.lyricsTranslateEnabled && !state.lyricsTranslateTo.empty() && !state.activeRichLyrics.lines.empty()) {
                    state.requestTranslateLyrics = true;
                }
            }
            if (!state.lyricsEnabled) {
                state.activeRichLyrics = {};
                state.lyricsLoading = false;
            } else if (state.playbackActive && state.activeRichLyrics.lines.empty() && !state.lyricsNoneChosen) {
                startTrackLyricsLoad(false);
            }
            handled = true;
        }
        if (state.requestToggleLyricsFullscreen) {
            state.requestToggleLyricsFullscreen = false;
            syncCoverBackdropTimer();
            handled = true;
        }
        if (state.requestToggleLyricsRomanize) {
            state.requestToggleLyricsRomanize = false;
            if (state.lyricsRomanize && !state.activeRichLyrics.lines.empty()) {
                const auto rom = ot::lyrics::detectAndRomanizeLyrics(state.activeRichLyrics);
                ot::lyrics::applyRomanization(state.activeRichLyrics, rom);
                state.lyricsDetectedScript = rom.script;
                if (!state.lyricsTrackKey.empty() &&
                    (!rom.language.empty() || rom.script != ot::lyrics::RomanizeScript::None)) {
                    (void)lyricsRomCache.save(state.lyricsTrackKey, rom);
                }
            }
            handled = true;
        }
        if (state.requestLyricsOffsetDeltaMs != 0 || state.requestLyricsResetOffset) {
            const int next = state.requestLyricsResetOffset
                                 ? 0
                                 : (state.lyricsOffsetMs + state.requestLyricsOffsetDeltaMs);
            state.requestLyricsOffsetDeltaMs = 0;
            state.requestLyricsResetOffset = false;
            if (!state.lyricsTrackKey.empty()) {
                lyricsOffsets.setOffsetMs(state.lyricsTrackKey, next);
                state.lyricsOffsetMs = lyricsOffsets.offsetMs(state.lyricsTrackKey);
            } else {
                state.lyricsOffsetMs = std::clamp(next, -30'000, 30'000);
            }
            handled = true;
        }
        if (state.requestOpenLyricsPicker) {
            state.requestOpenLyricsPicker = false;
            startLyricsPickerSearch();
            handled = true;
        }
        if (state.requestSelectLyricsHitIndex >= 0) {
            const int idx = state.requestSelectLyricsHitIndex;
            state.requestSelectLyricsHitIndex = -1;
            if (idx >= 0 && static_cast<std::size_t>(idx) < state.lyricsPickerChoices.size() &&
                !state.lyricsTrackKey.empty()) {
                const auto hit = state.lyricsPickerChoices[static_cast<std::size_t>(idx)];
                ot::lyrics::LyricsChoice ch;
                if (hit.id > 0 && hit.source == ot::lyrics::kSourceLrclib) {
                    ch.kind = ot::lyrics::LyricsChoice::Kind::Lrclib;
                    ch.lrclibId = hit.id;
                    ch.source = hit.source;
                } else {
                    ch.kind = ot::lyrics::LyricsChoice::Kind::Source;
                    ch.source = hit.source;
                }
                lyricsOffsets.setChoice(state.lyricsTrackKey, ch);
                state.lyricsNoneChosen = false;
                if (!hit.lyrics.lines.empty() || hit.lyrics.instrumental) {
                    state.activeRichLyrics = hit.lyrics;
                    (void)lyricsCache.savePositive(state.lyricsTrackKey, state.activeRichLyrics);
                    if (state.lyricsRomanize) {
                        const auto rom = ot::lyrics::detectAndRomanizeLyrics(state.activeRichLyrics);
                        ot::lyrics::applyRomanization(state.activeRichLyrics, rom);
                        state.lyricsDetectedScript = rom.script;
                        (void)lyricsRomCache.save(state.lyricsTrackKey, rom);
                    }
                } else {
                    lyricsCache.erase(state.lyricsTrackKey);
                    startTrackLyricsLoad(true);
                }
            }
            handled = true;
        }
        if (state.requestLyricsAuto) {
            state.requestLyricsAuto = false;
            if (!state.lyricsTrackKey.empty()) {
                lyricsOffsets.setChoice(state.lyricsTrackKey, {ot::lyrics::LyricsChoice::Kind::Auto});
                lyricsCache.erase(state.lyricsTrackKey);
                state.lyricsNoneChosen = false;
                startTrackLyricsLoad(true);
            }
            handled = true;
        }
        if (state.requestLyricsSetNone) {
            state.requestLyricsSetNone = false;
            if (!state.lyricsTrackKey.empty()) {
                lyricsOffsets.setChoice(state.lyricsTrackKey, {ot::lyrics::LyricsChoice::Kind::None});
            }
            state.lyricsNoneChosen = true;
            state.activeRichLyrics = {};
            state.lyricsLoading = false;
            handled = true;
        }
        if (state.requestLyricsPickerManualSearch) {
            state.requestLyricsPickerManualSearch = false;
            const std::wstring rawQuery = !state.lyricsPickerQuery.empty()
                                              ? state.lyricsPickerQuery
                                              : (state.nowPlayingTitle + L" " + state.nowPlayingArtist);
            const std::string qUtf8 = ot::core::toUtf8(rawQuery);
            const int durSec = static_cast<int>((std::max<int64_t>)(0, state.playbackDurationMs / 1000));
            if (!qUtf8.empty()) {
                state.lyricsPickerSearching = true;
                asyncDispatcher->dispatch([asyncDispatcher, qUtf8, durSec, wave4Async]() {
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    std::vector<ot::lyrics::LyricsHit> hits;
                    std::wstring statusMsg;
                    if (auto found = ot::lyrics::searchLrclib(qUtf8, durSec)) {
                        hits = std::move(*found);
                        if (hits.empty()) statusMsg = L"No lyric matches found for manual query.";
                    } else {
                        statusMsg = L"Lyrics manual search failed — check network connection.";
                    }
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard lock(wave4Async->mu);
                    wave4Async->lyricsManualSearchResults = std::move(hits);
                    wave4Async->lyricsManualSearchStatus = std::move(statusMsg);
                    wave4Async->lyricsManualSearchReady = true;
                });
            }
            handled = true;
        }
        if (state.requestLyricsPickerImportLrc) {
            state.requestLyricsPickerImportLrc = false;
            wchar_t fileBuf[MAX_PATH]{};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = window.hwnd();
            ofn.lpstrFilter = L"LRC Lyrics (*.lrc)\0*.lrc\0All Files (*.*)\0*.*\0";
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (::GetOpenFileNameW(&ofn)) {
                if (auto doc = ot::lyrics::readLrcFile(fs::path(fileBuf))) {
                    state.activeRichLyrics = ot::lyrics::fromSyncLines(doc->lines, "local");
                    state.lyricsOffsetMs = static_cast<int>(doc->offsetMs);
                    state.lyricsNoneChosen = false;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Imported .lrc lyrics."), ot::core::nowUnixMs());
                } else {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Could not parse selected .lrc file."), ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestLrclibPublish) {
            state.requestLrclibPublish = false;
            if (state.nowPlayingTitle.empty() || state.activeRichLyrics.lines.empty()) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Play a track with lyrics before publishing to LRCLIB."), ot::core::nowUnixMs());
            } else {
                ot::core::LrclibPublishRequest pubReq{};
                pubReq.trackName = ot::core::toUtf8(state.nowPlayingTitle);
                pubReq.artistName = ot::core::toUtf8(state.nowPlayingArtist);
                pubReq.albumName = ot::core::toUtf8(state.nowPlayingAlbum);
                pubReq.durationSec = static_cast<int>((std::max<int64_t>)(1, state.playbackDurationMs / 1000));
                std::string plain, synced;
                for (const auto& ln : state.activeRichLyrics.lines) {
                    const std::string lineUtf8 = ot::core::toUtf8(ln.text);
                    plain += lineUtf8 + "\n";
                    const int64_t t = (std::max<int64_t>)(0, ln.timeMs);
                    char ts[32];
                    std::snprintf(ts, sizeof(ts), "[%02lld:%02lld.%02lld] ", (t / 60000), (t / 1000) % 60, (t % 1000) / 10);
                    synced += std::string(ts) + lineUtf8 + "\n";
                }
                pubReq.plainLyrics = std::move(plain);
                pubReq.syncedLyrics = std::move(synced);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Solving LRCLIB proof-of-work and publishing…"), ot::core::nowUnixMs());
                asyncDispatcher->dispatch([asyncDispatcher, pubReq = std::move(pubReq), wave4Async]() {
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    std::wstring msg;
                    bool isErr = true;
                    const std::string base = std::string("https") + "://lrclib.net/api/";
                    const auto chal = ot::core::HttpClient::get().request(
                        "POST", base + "request-challenge",
                        {{"User-Agent", "OmniTune/" OT_APP_VERSION}});
                    if (chal.ok()) {
                        try {
                            const auto j = nlohmann::json::parse(chal.body);
                            const std::string prefix = j.value("prefix", std::string{});
                            const std::string target = j.value("target", std::string{});
                            const auto sol = ot::core::solveLrclibPow(prefix, target, 10'000'000);
                            if (sol.solved) {
                                const std::string payload = ot::core::buildLrclibPublishJson(pubReq);
                                const auto pub = ot::core::HttpClient::get().request(
                                    "POST", base + "publish",
                                    {{"Content-Type", "application/json"}, {"X-Publish-Token", sol.token}, {"User-Agent", "OmniTune/" OT_APP_VERSION}},
                                    payload);
                                if (pub.ok()) {
                                    msg = L"Published lyrics to LRCLIB!";
                                    isErr = false;
                                } else {
                                    msg = L"LRCLIB publish rejected (HTTP " + std::to_wstring(pub.status) + L").";
                                }
                            } else {
                                msg = L"LRCLIB proof-of-work did not converge in time.";
                            }
                        } catch (...) {
                            msg = L"Invalid challenge response from LRCLIB.";
                        }
                    } else {
                        msg = L"Could not reach LRCLIB challenge endpoint.";
                    }
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard lock(wave4Async->mu);
                    wave4Async->lrclibPublishToast = std::move(msg);
                    wave4Async->lrclibPublishToastError = isErr;
                });
            }
            handled = true;
        }
        if (state.requestSyncAlignClipboard) {
            state.requestSyncAlignClipboard = false;
            const std::wstring raw = ot::ui::clipboard::readText(window.hwnd());
            std::vector<std::wstring> pasted;
            std::size_t pos = 0;
            while (pos < raw.size() && pasted.size() < ot::lyrics::SyncEditor::kMaxAlignmentLines) {
                const std::size_t nl = raw.find(L'\n', pos);
                std::wstring line = raw.substr(pos, nl == std::wstring::npos ? raw.size() - pos : nl - pos);
                while (!line.empty() && (line.back() == L'\r' || line.back() == L' ' || line.back() == L'\t'))
                    line.pop_back();
                std::size_t lead = 0;
                while (lead < line.size() && (line[lead] == L' ' || line[lead] == L'\t')) ++lead;
                if (lead > 0) line.erase(0, lead);
                if (!line.empty()) pasted.push_back(std::move(line));
                if (nl == std::wstring::npos) break;
                pos = nl + 1;
            }
            if (pasted.empty()) {
                state.lyricsStatus = L"Clipboard does not contain lyric lines to align.";
            } else if (state.lyricsEditor.alignEditedText(pasted)) {
                state.lyricsDirty = true;
                state.lyricsSelectedLine = 0;
                state.lyricsTextEntry = state.lyricsEditor.lines().empty() ? std::wstring{}
                                                                           : state.lyricsEditor.lines().front().text;
                state.lyricsHasFirstAnchor = false;
                state.lyricsHasSecondAnchor = false;
                state.lyricsStatus = L"Aligned pasted lyrics against existing timestamps.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.lyricsStatus, ot::core::nowUnixMs());
            } else {
                state.lyricsStatus = L"Could not align clipboard lyrics (check line count limit).";
            }
            handled = true;
        }
        if (state.requestSyncImportOnline) {
            state.requestSyncImportOnline = false;
            if (!state.activeRichLyrics.lines.empty()) {
                const auto syncLines = ot::lyrics::toSyncLines(state.activeRichLyrics);
                if (state.lyricsEditor.load(syncLines)) {
                    state.lyricsDirty = true;
                    state.lyricsSelectedLine = 0;
                    state.lyricsTextEntry = state.lyricsEditor.lines().empty()
                                                ? std::wstring{}
                                                : state.lyricsEditor.lines().front().text;
                    state.lyricsHasFirstAnchor = false;
                    state.lyricsHasSecondAnchor = false;
                    state.lyricsStatus = L"Loaded online lyrics into Sync Studio editor.";
                }
            } else {
                startTrackLyricsLoad(true);
                state.lyricsStatus = L"Fetching online lyrics — open Sync Studio once loaded or use Wrong lyrics?.";
            }
            handled = true;
        }
        if (state.requestToggleVideoMode) {
            state.requestToggleVideoMode = false;
            state.videoModeActive = !state.videoModeActive;
            settings.set("videoMode", state.videoModeActive);
            if (state.videoModeActive) {
                startVideoResolve({}, false);
            } else {
                dropVideoPlayer();
                if (videoWindow->hwnd()) {
                    saveVideoWindowRect();
                    videoWindow->closeNow();
                    state.videoWindowOpen = false;
                }
            }
            handled = true;
        }
        if (state.requestToggleVideoWindow) {
            state.requestToggleVideoWindow = false;
            if (videoWindow->hwnd()) {
                saveVideoWindowRect();
                videoWindow->closeNow();
                state.videoWindowOpen = false;
            } else {
                openVideoWindow();
                if (!videoPlayer && !state.videoLoading) startVideoResolve({}, false);
            }
            handled = true;
        }
        if (state.requestOpenVideoPicker) {
            state.requestOpenVideoPicker = false;
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::VideoPicker);
            state.videoPickerSearching = true;
            state.videoPickerError.clear();
            state.videoPickerChoices.clear();
            const std::string trackKey = state.currentTrackPath + "|" + state.currentTrackId;
            const std::string title = ot::core::toUtf8(state.nowPlayingTitle);
            const std::string artist = ot::core::toUtf8(state.nowPlayingArtist);
            const HWND targetHwnd = window.hwnd();
            asyncDispatcher->dispatch([asyncDispatcher, trackKey, title, artist, targetHwnd] {
                auto done = std::make_unique<OfficialCandidatesCompletion>();
                done->trackKey = trackKey;
                done->candidates = ot::video::findOfficialCandidates(title, artist);
                if (targetHwnd && ::IsWindow(targetHwnd)) {
                    asyncDispatcher->postCompletion(kOfficialCandidatesFinishedMessage, std::move(done));
                }
            });
            handled = true;
        }
        if (!state.requestSelectOfficialVideoId.empty()) {
            const std::string chosen = std::move(state.requestSelectOfficialVideoId);
            state.requestSelectOfficialVideoId.clear();
            const std::string trackKey = state.currentTrackPath + "|" + state.currentTrackId;
            ot::video::OfficialDecision d;
            d.audioVideoId = extractTrackVideoId(state.currentTrackPath);
            d.videoId = chosen;
            d.manual = true;
            d.verdict = "manual";
            d.decidedAt = ot::core::nowUnixSeconds();
            officialVideoCache.put(trackKey, d);
            officialVideoCache.flush();
            state.videoModeActive = true;
            settings.set("videoMode", true);
            startVideoResolve(chosen, false);
            handled = true;
        }
        if (state.requestUseOriginalVideo) {
            state.requestUseOriginalVideo = false;
            officialVideoCache.erase(state.currentTrackPath + "|" + state.currentTrackId);
            officialVideoCache.flush();
            state.videoModeActive = true;
            startVideoResolve({}, true);
            handled = true;
        }
        if (state.requestRejectOfficialVideo) {
            state.requestRejectOfficialVideo = false;
            const std::string trackKey = state.currentTrackPath + "|" + state.currentTrackId;
            const std::string rejectId = currentVideoStreamId.empty() ? state.videoPickerCurrentId : currentVideoStreamId;
            officialVideoCache.rejectVideo(trackKey, extractTrackVideoId(state.currentTrackPath), rejectId);
            officialVideoCache.flush();
            dropVideoPlayer();
            state.videoStatusText = L"Video disabled for this song (cover only)";
            handled = true;
        }
        if (state.requestRemoteSettingsChange) {
            state.requestRemoteSettingsChange = false;
            settings.set("remoteEnabled", state.remoteEnabled);
            settings.set("remotePort", state.remotePort);
            settings.set("remoteAddress", state.remoteAddress);
            if (remoteController) remoteController->applySettings(state, options.screenshot.empty() && !options.perf);
            handled = true;
        }
        if (state.requestRemoteRotateSecret) {
            state.requestRemoteRotateSecret = false;
            if (remoteController) {
                remoteController->rotateSecret(state);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"New pairing code generated."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (!state.requestRemoteRevokeDeviceId.empty()) {
            const std::string rid = std::move(state.requestRemoteRevokeDeviceId);
            state.requestRemoteRevokeDeviceId.clear();
            if (remoteController && remoteController->revokeDevice(state, rid)) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Paired phone disconnected."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestAiFilterChange) {
            state.requestAiFilterChange = false;
            const ot::core::AiMode mode = ot::core::aiModeFrom(state.aiFilter);
            state.aiFilter = ot::core::aiModeName(mode);
            settings.set("aiFilter", state.aiFilter);
            if (contentFilter) {
                contentFilter->setPolicy({mode, settings.flag("skipExplicit")});
                if (mode != ot::core::AiMode::Off) startAiBlocklistRefresh(false);
            }
            syncAiMarkers(state, contentFilter);
            handled = true;
        }
        if (state.requestOpenGitHub) {
            state.requestOpenGitHub = false;
            ::ShellExecuteW(window.hwnd(), L"open",
                            L"https://github.com/soupashh-ship-it/OmniTune-Windows",
                            nullptr, nullptr, SW_SHOWNORMAL);
            handled = true;
        }
        if (state.requestDismissSupportCard) {
            state.requestDismissSupportCard = false;
            const int64_t nowSec = ot::core::nowUnixSeconds();
            state.supportCardHiddenAt = nowSec;
            settings.set("supportCardHiddenAt", nowSec);
            settings.save();
            handled = true;
        }
        if (socialPodcastController && ot::app::qa::fixtureRoot().empty() && socialPodcastController->drainRequests(state, makeSocialPlaybackActions())) {
            handled = true;
        }
        if (state.requestTrackColumnsChange) {
            state.requestTrackColumnsChange = false;
            settings.set("trackColumns", ot::core::serializeTrackColumns(
                                             static_cast<ot::core::TrackColumn>(state.trackColumnsMask)));
            settings.set("keyNotation", state.keyNotation);
            settings.markDirty();
            handled = true;
        }
        if (state.requestBatchPlayNext || state.requestBatchQueue) {
            const bool playNext = state.requestBatchPlayNext;
            state.requestBatchPlayNext = false;
            state.requestBatchQueue = false;
            const auto ids = std::move(state.requestBatchTrackIds);
            state.requestBatchTrackIds.clear();
            int added = 0;
            for (const auto& t : likedTracks.tracks()) {
                if (std::find(ids.begin(), ids.end(), t.id) == ids.end()) continue;
                ot::core::QueueItem qi;
                qi.id = t.id;
                qi.videoId = t.videoId;
                qi.name = t.title;
                qi.artist = t.artist;
                qi.album = t.album;
                qi.localPath = t.localPath;
                qi.durationMs = static_cast<int>(t.durationMs);
                if (const auto bpm = ot::audio::readBpmEntry(appPaths.bpmStore, t.id)) {
                    qi.bpm = bpm->bpm;
                    qi.camelotKey = bpm->camelot;
                    qi.musicalKey = bpm->musicalKey;
                }
                if (playNext) queueStore.playNext(std::move(qi));
                else queueStore.enqueue(std::move(qi));
                ++added;
            }
            if (added > 0) {
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  (playNext ? L"Playing next: " : L"Queued: ") +
                                      std::to_wstring(added) + L" track(s).",
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestBatchSnooze || state.requestBatchUnsnooze) {
            const bool doSnooze = state.requestBatchSnooze;
            state.requestBatchSnooze = false;
            state.requestBatchUnsnooze = false;
            const auto ids = std::move(state.requestBatchTrackIds);
            state.requestBatchTrackIds.clear();
            const int64_t nowSec = ot::core::nowUnixSeconds();
            for (const auto& id : ids) {
                if (!doSnooze) {
                    snoozeStore.unsnooze(id);
                } else {
                    ot::core::SnoozeEntry entry;
                    entry.id = id;
                    for (const auto& t : likedTracks.tracks()) {
                        if (t.id == id) {
                            entry.name = t.title;
                            entry.artistLine = t.artist;
                            entry.firstArtist = t.artist;
                            entry.durationMs = static_cast<int>(t.durationMs);
                            break;
                        }
                    }
                    snoozeStore.snooze(std::move(entry), 30, nowSec);
                }
            }
            snoozeStore.save();
            syncSnoozeUi(state, snoozeStore);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              doSnooze ? ot::core::trW(L"Snoozed selected tracks for 30 days.")
                                       : ot::core::trW(L"Unsnoozed selected tracks."),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestSwitchQueueIndex >= 0) {
            queueStore.switchQueue(state.requestSwitchQueueIndex);
            state.requestSwitchQueueIndex = -1;
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestCreateQueue) {
            state.requestCreateQueue = false;
            queueStore.createQueue("Queue " + std::to_string(queueStore.queues().size() + 1));
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestMoveUpcomingToNewQueue) {
            state.requestMoveUpcomingToNewQueue = false;
            const std::string nextName = "Queue " + std::to_string(queueStore.queues().size() + 1);
            if (queueStore.moveUpcomingToNewQueue(nextName) >= 0) {
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Moved upcoming tracks to " + ot::core::toWide(nextName) + L".", ot::core::nowUnixMs());
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"No upcoming tracks to move."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestRenameQueue) {
            state.requestRenameQueue = false;
            state.renameQueueDraft = ot::core::toWide(queueStore.activeQueue().name);
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RenameQueueDialog);
            handled = true;
        }
        if (state.requestCommitRenameQueue) {
            state.requestCommitRenameQueue = false;
            const int activeIdx = queueStore.activeIndex();
            const std::string nextName = ot::core::toUtf8(state.renameQueueDraft);
            if (!nextName.empty() && queueStore.renameQueue(activeIdx, nextName)) {
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  L"Renamed queue to " + ot::core::toWide(nextName) + L".", ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestDeleteQueueIndex >= 0) {
            const int delIdx = state.requestDeleteQueueIndex;
            state.requestDeleteQueueIndex = -1;
            if (queueStore.deleteQueue(delIdx)) {
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Deleted queue."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestImportLastfmApi) {
            state.requestImportLastfmApi = false;
            ensureWave2dStoresLoaded();
            const std::string user = ot::core::toUtf8(state.scrobbleApiUsernameInput);
            const std::string apiKey = !state.lastfmApiKeyInput.empty()
                ? ot::core::toUtf8(state.lastfmApiKeyInput)
                : settings.text("lastfmApiKey");
            if (user.empty() || apiKey.empty()) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Enter a Last.fm username and configure your Last.fm API key first."), ot::core::nowUnixMs());
            } else {
                saveScrobbleSecrets();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Importing Last.fm listening history…"), ot::core::nowUnixMs());
                asyncDispatcher->dispatch([asyncDispatcher, user, apiKey, wave4Async]() {
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    ot::core::HistoryStore temp;
                    const auto res = ot::core::importLastfmApi(user, apiKey, 0, 5, temp);
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard lock(wave4Async->mu);
                    for (const auto& e : temp.entries()) wave4Async->scrobbleApiImportedRows.push_back(e);
                    if (!res.error.empty() && res.imported == 0) {
                        wave4Async->scrobbleApiToast = ot::core::toWide(res.error);
                        wave4Async->scrobbleApiToastError = true;
                    } else {
                        wave4Async->scrobbleApiLastfmUser = user;
                        wave4Async->scrobbleApiToast = L"Imported " + std::to_wstring(res.imported) + L" Last.fm scrobbles.";
                        wave4Async->scrobbleApiToastError = false;
                    }
                });
            }
            handled = true;
        }
        if (state.requestImportListenBrainzApi) {
            state.requestImportListenBrainzApi = false;
            const std::string user = ot::core::toUtf8(state.scrobbleApiUsernameInput);
            const std::string token = ot::core::toUtf8(state.listenBrainzTokenInput);
            if (user.empty()) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Enter a ListenBrainz username first."), ot::core::nowUnixMs());
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Importing ListenBrainz listening history…"), ot::core::nowUnixMs());
                asyncDispatcher->dispatch([asyncDispatcher, user, token, wave4Async]() {
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    ot::core::HistoryStore temp;
                    const auto res = ot::core::importListenBrainzApi(user, token, 0, 5, temp);
                    if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard lock(wave4Async->mu);
                    for (const auto& e : temp.entries()) wave4Async->scrobbleApiImportedRows.push_back(e);
                    if (!res.error.empty() && res.imported == 0) {
                        wave4Async->scrobbleApiToast = ot::core::toWide(res.error);
                        wave4Async->scrobbleApiToastError = true;
                    } else {
                        wave4Async->scrobbleApiListenBrainzUser = user;
                        wave4Async->scrobbleApiToast = L"Imported " + std::to_wstring(res.imported) + L" ListenBrainz listens.";
                        wave4Async->scrobbleApiToastError = false;
                    }
                });
            }
            handled = true;
        }
        if (state.requestSmartOrderQueue) {
            state.requestSmartOrderQueue = false;
            const auto upcoming = queueStore.upcomingItems();
            if (upcoming.size() >= 2) {
                std::vector<ot::audio::SmartTrack> smart;
                smart.reserve(upcoming.size());
                for (const auto& qi : upcoming) {
                    ot::audio::SmartTrack st{qi.bpm, 0.0, qi.camelotKey, qi.musicalKey};
                    if (st.bpm <= 0.0 && !qi.id.empty()) {
                        if (const auto b = ot::audio::readBpmEntry(appPaths.bpmStore, qi.id)) {
                            st.bpm = b->bpm;
                            st.camelot = b->camelot;
                            st.musicalKey = b->musicalKey;
                            if (b->energy >= 0.0) st.energy = b->energy;
                        }
                    }
                    smart.push_back(std::move(st));
                }
                const auto opt = ot::audio::optimize(smart);
                std::vector<ot::core::QueueItem> reordered;
                reordered.reserve(upcoming.size());
                for (int idx : opt.order) {
                    if (idx >= 0 && idx < static_cast<int>(upcoming.size())) {
                        reordered.push_back(upcoming[static_cast<std::size_t>(idx)]);
                    }
                }
                if (reordered.size() == upcoming.size()) {
                    queueStore.replaceUpcoming(std::move(reordered));
                    queueStore.save(appPaths.queues);
                    syncQueueUi(state, queueStore);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Smart Order reordered " + std::to_wstring(opt.movedCount) + L" track(s).",
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestClearQueue) {
            state.requestClearQueue = false;
            queueStore.clearUpcoming();
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestMoveQueueFrom >= 0 && state.requestMoveQueueTo >= 0) {
            queueStore.moveOrderItem(state.requestMoveQueueFrom, state.requestMoveQueueTo);
            state.requestMoveQueueFrom = -1;
            state.requestMoveQueueTo = -1;
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestRemoveQueueIndex >= 0) {
            queueStore.removeAtOrder(state.requestRemoveQueueIndex);
            state.requestRemoveQueueIndex = -1;
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestPlayQueueIndex >= 0) {
            const int qIdx = state.requestPlayQueueIndex;
            state.requestPlayQueueIndex = -1;
            if (!playQueueOrderSlot(qIdx, true)) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Track could not be started."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (!state.requestOpenSearchBrowseId.empty()) {
            std::string bid = std::move(state.requestOpenSearchBrowseId);
            state.requestOpenSearchBrowseId.clear();
            std::string kind = std::move(state.requestOpenSearchBrowseKind);
            state.requestOpenSearchBrowseKind.clear();
            if (kind.empty())
                kind = state.searchFilter == ot::ui::SearchFilterMode::YouTubePlaylists ? "playlist" : "album";
            startBrowseCollection(std::move(bid), kind);
            handled = true;
        }
        if (!state.requestOpenAlbumId.empty()) {
            std::string albumId = std::move(state.requestOpenAlbumId);
            state.requestOpenAlbumId.clear();
            state.albumId = albumId;
            state.albumSaved = std::find(state.savedAlbumIds.begin(), state.savedAlbumIds.end(), albumId) != state.savedAlbumIds.end();
            state.route = ot::ui::Route::Album;
            state.albumLoading = true;
            state.albumIsPlaylist = albumId.rfind("spotify:playlist:", 0) == 0;
            state.albumStatus = state.albumIsPlaylist ? L"Loading playlist tracks…" : L"Loading album details…";
            startAlbumPage(std::move(albumId));
            handled = true;
        }
        const auto enqueueAlbumTrack = [&](const ot::ui::AlbumTrackUiState& track) {
            ot::core::QueueItem item;
            item.id = track.id;
            item.videoId = track.videoId;
            item.name = ot::core::toUtf8(track.title);
            item.artist = ot::core::toUtf8(track.artist);
            item.album = ot::core::toUtf8(state.albumName);
            item.localPath = ot::core::toUtf8(track.localPath);
            item.coverUrl = ot::core::toUtf8(state.albumCover);
            item.durationMs = static_cast<int>(std::clamp<int64_t>(
                track.durationMs, 0, (std::numeric_limits<int>::max)()));
            queueStore.enqueue(std::move(item));
        };
        if (state.requestQueueAlbumAll) {
            state.requestQueueAlbumAll = false;
            const int firstAddedOrder = static_cast<int>(queueStore.activeQueue().order.size());
            for (const auto& track : state.albumTracks) enqueueAlbumTrack(track);
            if (!state.albumTracks.empty()) {
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                state.queueDrawerOpen = true;
                if (!state.playbackActive && firstAddedOrder < static_cast<int>(queueStore.activeQueue().order.size()))
                    playQueueOrderSlot(firstAddedOrder, true);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  ot::core::trW(L"Added '{}' ({} tracks) to queue.",
                                                {state.albumName, std::to_wstring(state.albumTracks.size())}),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestPlayAlbumTrackIndex >= 0) {
            const int index = std::exchange(state.requestPlayAlbumTrackIndex, -1);
            if (index < static_cast<int>(state.albumTracks.size())) {
                const auto& track = state.albumTracks[static_cast<std::size_t>(index)];
                ot::core::QueueItem qi;
                qi.id = track.id;
                qi.videoId = track.videoId;
                qi.name = ot::core::toUtf8(track.title);
                qi.artist = ot::core::toUtf8(track.artist);
                qi.album = ot::core::toUtf8(state.albumName);
                qi.localPath = ot::core::toUtf8(track.localPath);
                qi.coverUrl = ot::core::toUtf8(state.albumCover);
                qi.durationMs = static_cast<int>(std::clamp<int64_t>(
                    track.durationMs, 0, (std::numeric_limits<int>::max)()));
                playImmediateItem(std::move(qi));
            }
            handled = true;
        }
        if (state.requestQueueAlbumTrackIndex >= 0) {
            const int index = std::exchange(state.requestQueueAlbumTrackIndex, -1);
            if (index < static_cast<int>(state.albumTracks.size())) {
                enqueueAlbumTrack(state.albumTracks[static_cast<std::size_t>(index)]);
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                state.queueDrawerOpen = true;
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  ot::core::trW(L"Added '{}' to queue.",
                                                {state.albumTracks[static_cast<std::size_t>(index)].title}),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (!state.requestOpenArtistId.empty()) {
            std::string artistId = std::move(state.requestOpenArtistId);
            state.requestOpenArtistId.clear();
            state.artistId = artistId;
            state.artistFollowed = false; state.artistFollowAvailable = false;
            state.artistName.clear();
            state.artistBio.clear();
            state.artistCountry.clear();
            state.artistImage.clear();
            state.artistBanner.clear();
            state.artistMonthlyListeners = 0;
            state.artistTopTracks.clear();
            state.artistAlbums.clear();
            state.artistSingles.clear();
            state.artistCompilations.clear();
            state.artistSimilar.clear();
            state.artistEvents.clear();
            state.artistLoading = true;
            state.artistStatus = L"Loading artist details…";
            startArtistPage(std::move(artistId));
            handled = true;
        }
        if (!state.requestOpenArtistName.empty()) {
            std::wstring artistName = std::move(state.requestOpenArtistName);
            state.requestOpenArtistName.clear();
            const std::string requestKey = "lookup:" + ot::core::toUtf8(artistName);
            state.artistId = requestKey;
            state.artistFollowed = false; state.artistFollowAvailable = false;
            state.artistName = artistName;
            state.artistBio.clear();
            state.artistCountry.clear();
            state.artistImage.clear();
            state.artistBanner.clear();
            state.artistMonthlyListeners = 0;
            state.artistTopTracks.clear();
            state.artistAlbums.clear();
            state.artistSingles.clear();
            state.artistCompilations.clear();
            state.artistSimilar.clear();
            state.artistEvents.clear();
            state.artistLoading = true;
            state.artistStatus = L"Finding artist details…";
            startArtistPageByName(std::move(artistName), requestKey);
            handled = true;
        }
        if (state.requestLoadProfile) {
            state.requestLoadProfile = false;
            state.profileName.clear();
            state.profileUsername.clear();
            state.profileImage.clear();
            state.profilePlaylists.clear();
            state.profileLoading = true;
            state.profileStatus = L"Loading Spotify profile…";
            startProfilePage();
            handled = true;
        }
        if (state.requestOpenTrackInfo) {
            state.requestOpenTrackInfo = false;
            if (!state.trackInfoSelected) {
                state.trackInfoTitle = state.nowPlayingTitle;
                state.trackInfoArtist = state.nowPlayingArtist;
                state.trackInfoAlbum = state.nowPlayingAlbum;
                state.trackInfoCover = state.nowPlayingCoverSource;
                state.trackInfoPath = ot::core::toWide(state.currentTrackPath);
                state.trackInfoDurationMs = state.playbackDurationMs;
                state.trackInfoBpm = 0;
            }
            state.trackInfoSelected = false;
            state.trackInfoLoading = true;
            state.trackInfoStatus.clear();
            state.trackCredits.clear();
            state.geniusFacts.clear();
            startTrackInfo();
            handled = true;
        }
        if (!state.requestOpenSpotifyPlaylistId.empty()) {
            std::string playlistId = std::move(state.requestOpenSpotifyPlaylistId);
            state.requestOpenSpotifyPlaylistId.clear();
            constexpr std::string_view prefix = "spotify:playlist:";
            if (playlistId.rfind(prefix, 0) == 0) playlistId.erase(0, prefix.size());
            const bool validId = !playlistId.empty() && std::all_of(playlistId.begin(), playlistId.end(), [](unsigned char c) {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
            });
            if (validId) {
                const std::wstring url = ot::core::toWide("https://open.spotify.com/playlist/" + playlistId);
                const auto result = reinterpret_cast<INT_PTR>(::ShellExecuteW(window.hwnd(), L"open", url.c_str(),
                                                                              nullptr, nullptr, SW_SHOWNORMAL));
                state.albumStatus = result > 32 ? L"Opened this playlist in Spotify."
                                                 : L"Windows could not open the Spotify playlist.";
            } else {
                state.albumStatus = L"Invalid Spotify playlist identifier.";
            }
            handled = true;
        }
        if (state.requestArtistFollow) {
            state.requestArtistFollow = false;
            const auto id = state.artistId;
            const bool follow = !state.artistFollowed;
            const auto session = spotifySessionPtr;
            const HWND parent = window.hwnd();
            if (state.artistFollowAvailable && session && parent) {
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, id, follow, session, parent, wave4Async] {
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        bool ok = false;
                        try {
                            ok = session->api().setArtistsFollowed({id}, follow);
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Artist", std::string("setArtistsFollowed failed: ") + ex.what());
                        }
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire) || !::IsWindow(parent)) return;
                        auto completion = std::make_unique<ArtistFollowCompletion>(ArtistFollowCompletion{id, follow, ok});
                        asyncDispatcher->postCompletion(kArtistFollowFinishedMessage, std::move(completion));
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (const std::exception& ex) {
                    ot::core::Log::warn("Artist", std::string("follow thread launch failed: ") + ex.what());
                    state.artistStatus = L"Could not update artist follow status.";
                }
            }
            handled = true;
        }
        const bool shuffleArtist = state.requestArtistShuffle;
        if (shuffleArtist) { state.requestArtistShuffle = false; state.requestArtistQueueTopTracks = true; }
        if (state.requestArtistQueueTopTracks) {
            state.requestArtistQueueTopTracks = false;
            const int firstAddedOrder = static_cast<int>(queueStore.activeQueue().order.size());
            int added = 0;
            std::vector<size_t> order(state.artistTopTracks.size());
            std::iota(order.begin(), order.end(), size_t{0});
            if (shuffleArtist) { std::mt19937 random(std::random_device{}()); std::shuffle(order.begin(), order.end(), random); }
            for (size_t index : order) {
                const auto& track = state.artistTopTracks[index];
                if (track.videoId.empty()) continue;
                ot::core::QueueItem item;
                item.id = track.id;
                item.videoId = track.videoId;
                item.name = ot::core::toUtf8(track.title);
                item.artist = ot::core::toUtf8(state.artistName);
                item.album = ot::core::toUtf8(track.album);
                item.durationMs = static_cast<int>(track.durationMs);
                queueStore.enqueue(std::move(item));
                ++added;
            }
            if (added > 0) {
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                state.queueDrawerOpen = true;
                if ((shuffleArtist || !state.playbackActive) && firstAddedOrder < static_cast<int>(queueStore.activeQueue().order.size()))
                    playQueueOrderSlot(firstAddedOrder, true);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  L"Queued " + std::to_wstring(added) + L" top tracks.", ot::core::nowUnixMs());
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"No playable top tracks were returned."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (!state.requestOpenSearchArtistId.empty()) {
            std::string aid = std::move(state.requestOpenSearchArtistId);
            state.requestOpenSearchArtistId.clear();
            startBrowseCollection(std::move(aid), "artist");
            handled = true;
        }
        if (!state.requestOpenShelfCardId.empty() || !state.requestOpenShelfCardBrowseId.empty()) {
            std::string cid = std::move(state.requestOpenShelfCardId);
            std::string bid = std::move(state.requestOpenShelfCardBrowseId);
            std::string kind = std::move(state.requestOpenShelfCardKind);
            state.requestOpenShelfCardId.clear();
            state.requestOpenShelfCardBrowseId.clear();
            state.requestOpenShelfCardKind.clear();
            if ((kind == "song" || kind == "video") && !cid.empty()) {
                ot::core::QueueItem qi;
                qi.id = "yt:" + cid;
                qi.videoId = cid;
                playImmediateItem(std::move(qi));
            } else if (!bid.empty()) {
                startBrowseCollection(std::move(bid), std::move(kind));
            }
            handled = true;
        }
        if (state.requestRefreshAiBlocklist) {
            state.requestRefreshAiBlocklist = false;
            startAiBlocklistRefresh(true);
            handled = true;
        }
        if (state.requestClearProxyPassword) {
            state.requestClearProxyPassword = false;
            ot::core::secureZeroWString(state.proxyPassword);
            if (ot::core::Secret::remove(appPaths.proxySecrets)) {
                state.proxyPasswordSaved = false;
                ot::core::HttpClient::get().rebuild();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Saved proxy password cleared."),
                                  ot::core::nowUnixMs());
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Could not clear saved proxy password."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestProxySettingsChange) {
            state.requestProxySettingsChange = false;
            applyProxySettings(true);
            handled = true;
        }
        if (state.requestTestProxyConnection) {
            state.requestTestProxyConnection = false;
            if (!state.proxyTestBusy) {
                state.proxyTestBusy = true;
                state.proxyTestOk = false;
                state.proxyTestStatus = L"Testing connection...";
                const HWND parent = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, parent] {
                        const auto response = ot::core::HttpClient::get().get("https://music.youtube.com/generate_204");
                        auto completion = std::make_unique<ProxyTestCompletion>();
                        if (response.error.empty() && response.ok()) {
                            completion->ok = true;
                            completion->message = L"Connection OK (HTTP " + std::to_wstring(response.status) + L")";
                        } else {
                            completion->ok = false;
                            const std::string reason = !response.error.empty()
                                                           ? response.error
                                                           : ("HTTP " + std::to_string(response.status));
                            completion->message = L"Connection failed: " + ot::core::toWide(reason);
                        }
                        asyncDispatcher->postCompletion(kProxyTestFinishedMessage, std::move(completion));
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (...) {
                    state.proxyTestBusy = false;
                    state.proxyTestStatus = L"Could not start connection test.";
                }
            }
            handled = true;
        }
        if (state.route == ot::ui::Route::Search && !state.searchMoodsLoaded && !state.searchMoodsLoading)
            state.requestLoadSearchMoods = true;
        if (state.requestLoadSearchMoods) {
            state.requestLoadSearchMoods = false;
            startSearchMoodsFetch();
            handled = true;
        }
        if (state.requestOpenSearchMood) {
            state.requestOpenSearchMood = false;
            state.searchMoodParams = std::move(state.requestSearchMoodParams);
            state.searchMoodTitle = std::move(state.requestSearchMoodTitle);
            state.searchMoodPageActive = true;
            state.searchMoodLoading = true;
            state.searchMoodShelves.clear();
            state.searchMoodError.clear();
            state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)] = {};
            startSearchMoodShelves(state.searchMoodParams);
            handled = true;
        }
        if (state.requestSaveRecentSearches) {
            state.requestSaveRecentSearches = false;
            saveRecentSearches(appPaths.recentSearches, state);
            handled = true;
        }
        if (state.requestSearchRefresh || state.requestSearchMore) {
            const bool more = state.requestSearchMore;
            state.requestSearchRefresh = false;
            state.requestSearchMore = false;
            if (!more && state.searchFilter == ot::ui::SearchFilterMode::YouTubeSongs) {
                cancelCatalogSearch();
                if (catalogSearch) {
                    const std::wstring& activeQuery = state.query;
                    submittedSearchQuery = activeQuery;
                    searchRouteActive = true;
                    catalogSearch->setQuery(ot::core::toUtf8(activeQuery));
                    refreshSearchResults(state, *catalogSearch, contentFilter);
                }
            } else {
                startCatalogSearch(more);
            }
            handled = true;
        }
        if (catalogSearch) {
            if (state.route == ot::ui::Route::Search) {
                const std::wstring& activeQuery = state.query;
                if (!searchRouteActive || submittedSearchQuery != activeQuery) {
                    searchRouteActive = true;
                    submittedSearchQuery = activeQuery;
                    if (state.searchFilter == ot::ui::SearchFilterMode::YouTubeSongs) {
                        cancelCatalogSearch();
                        catalogSearch->setQuery(ot::core::toUtf8(activeQuery));
                        handled = refreshSearchResults(state, *catalogSearch, contentFilter) || handled;
                    } else {
                        startCatalogSearch(false);
                        handled = true;
                    }
                }
            } else if (searchRouteActive) {
                searchRouteActive = false;
                submittedSearchQuery.clear();
                cancelCatalogSearch();
                catalogSearch->setQuery({});
            }
        }
        if (!state.requestQueueVideoId.empty()) {
            ot::core::QueueItem qi;
            qi.videoId = std::move(state.requestQueueVideoId);
            qi.id = "yt:" + qi.videoId;
            qi.name = ot::core::toUtf8(state.requestQueueVideoTitle);
            qi.artist = ot::core::toUtf8(state.requestQueueVideoArtist);
            qi.durationMs = static_cast<int>(std::clamp<int64_t>(
                state.requestQueueVideoDurationMs, 0, (std::numeric_limits<int>::max)()));
            for (const auto& row : state.searchResults) {
                if (row.videoId == qi.videoId) {
                    if (!row.album.empty()) qi.album = ot::core::toUtf8(row.album);
                    if (!row.coverSource.empty()) qi.coverUrl = ot::core::toUtf8(row.coverSource);
                    if (!row.localPath.empty()) qi.localPath = ot::core::toUtf8(row.localPath);
                    break;
                }
            }
            playImmediateItem(std::move(qi));
            state.requestQueueVideoId.clear();
            state.requestQueueVideoTitle.clear();
            state.requestQueueVideoArtist.clear();
            state.requestQueueVideoDurationMs = 0;
            handled = true;
        }
        if (state.requestYouTubeDownload) {
            state.requestYouTubeDownload = false;
            const std::string inputText = ot::core::toUtf8(state.youtubeUrl);
            const auto videoId = ot::audio::StreamResolver::normalizeVideoId(inputText);
            if (!videoId) {
                state.downloadInputError = L"Enter a valid YouTube link or video ID.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.downloadInputError, ot::core::nowUnixMs());
            } else if (downloadQueue) {
                ot::audio::downloads::DownloadJobRequest request;
                request.videoId = *videoId;
                request.title = *videoId;
                request.metadata.title = *videoId;
                if (downloadQueue->enqueue(std::move(request), settings) != 0) {
                    state.youtubeUrl.clear();
                    state.downloadInputError.clear();
                }
            }
            handled = true;
        }
        if (state.requestAddDownload) {
            state.requestAddDownload = false;
            if (downloadQueue) {
                fs::path source;
                if (chooseAudioFile(window.hwnd(), source)) {
                    ot::audio::downloads::DownloadJobRequest request;
                    request.sourcePath = source;
                    request.title = ot::core::toUtf8(source.stem().wstring());
                    request.metadata.title = request.title;
                    if (downloadQueue->enqueue(std::move(request), settings) != 0) handled = true;
                }
            }
            handled = true;
        }
        if (state.cancelDownloadId != 0) {
            if (downloadQueue) downloadQueue->cancel(state.cancelDownloadId);
            state.cancelDownloadId = 0;
            handled = true;
        }
        if (state.retryDownloadId != 0) {
            if (downloadQueue) downloadQueue->retry(state.retryDownloadId);
            state.retryDownloadId = 0;
            handled = true;
        }
        if (downloadQueue) handled = refreshDownloadRows(state, *downloadQueue) || handled;
        // ---- Wave 1B Request Dispatchers (MatchPicker, Import/Export, Bulk Downloads, Drag-Drop, Context Menu) ----
        static std::shared_ptr<std::atomic<bool>> activeWave1bImportCancel;
        if (state.requestImportDialogCancel) {
            state.requestImportDialogCancel = false;
            if (activeWave1bImportCancel) activeWave1bImportCancel->store(true, std::memory_order_release);
            handled = true;
        }
        // ---- Wave 1C: LibriVox Audiobooks Suite & Tag Editor Dispatchers ----
        if (state.route == ot::ui::Route::Audiobooks) {
            ensureAudiobookStore();
            if (!state.audiobooksLoading && !state.audiobooksLoaded && state.audiobookDiscover.empty()) {
                state.requestAudiobooksBrowse = true;
            }
        }
        if (state.requestAudiobooksBrowse) {
            state.requestAudiobooksBrowse = false;
            ensureAudiobookStore();
            state.audiobooksLoading = true;
            state.audiobooksStatus = L"Loading audiobooks from LibriVox\u2026";
            const HWND parent = window.hwnd();
            const std::string genre = state.audiobooksGenre;
            asyncDispatcher->dispatch([asyncDispatcher, parent, genre] {
                auto c = std::make_unique<AudiobooksListCompletion>();
                c->items = ot::core::audiobook::fetchBrowse(genre, "English", 24);
                asyncDispatcher->postCompletion(kAudiobooksBrowseLoadedMessage, std::move(c));
            });
            handled = true;
        }
        if (state.requestAudiobooksSearch) {
            state.requestAudiobooksSearch = false;
            ensureAudiobookStore();
            const std::string q = ot::core::toUtf8(state.audiobooksSearchQuery);
            if (!q.empty()) {
                state.audiobooksLoading = true;
                state.audiobooksStatus = L"Searching LibriVox\u2026";
                const HWND parent = window.hwnd();
                asyncDispatcher->dispatch([asyncDispatcher, parent, q] {
                    auto c = std::make_unique<AudiobooksListCompletion>();
                    c->items = ot::core::audiobook::searchBooks(q, {}, 24);
                    asyncDispatcher->postCompletion(kAudiobooksSearchLoadedMessage, std::move(c));
                });
            }
            handled = true;
        }
        if (!state.requestOpenAudiobookId.empty()) {
            const std::string bookId = std::move(state.requestOpenAudiobookId);
            state.requestOpenAudiobookId.clear();
            ensureAudiobookStore();
            state.selectedAudiobookId = bookId;
            state.audiobookDetailLoading = true;
            state.audiobookDetailChapters.clear();
            const HWND parent = window.hwnd();
            asyncDispatcher->dispatch([asyncDispatcher, parent, bookId] {
                auto c = std::make_unique<AudiobookDetailCompletion>();
                c->bookId = bookId;
                c->book = ot::core::audiobook::fetchBookDetail(bookId);
                asyncDispatcher->postCompletion(kAudiobookDetailLoadedMessage, std::move(c));
            });
            handled = true;
        }
        if (state.requestToggleSaveAudiobook && currentAudiobookDetail) {
            state.requestToggleSaveAudiobook = false;
            ensureAudiobookStore();
            if (audiobookStore.find(currentAudiobookDetail->id)) {
                audiobookStore.removeSaved(currentAudiobookDetail->id);
                state.audiobookDetailSaved = false;
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Removed from Your Books."), ot::core::nowUnixMs());
            } else {
                ot::core::audiobook::SavedBook sb;
                sb.summary = *currentAudiobookDetail;
                sb.chapterCount = static_cast<int>(currentAudiobookDetail->sections.size());
                sb.lastPlayedUnix = ot::core::nowUnixSeconds();
                audiobookStore.upsertSaved(std::move(sb));
                state.audiobookDetailSaved = true;
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Saved to Your Books."), ot::core::nowUnixMs());
            }
            audiobookStore.save(appPaths.base / L"audiobooks.json");
            refreshAudiobookSavedUi(state, audiobookStore);
            handled = true;
        }
        if (state.requestPlayAudiobookChapter >= 0 && currentAudiobookDetail) {
            const int chIdx = state.requestPlayAudiobookChapter;
            state.requestPlayAudiobookChapter = -1;
            if (chIdx >= 0 && static_cast<size_t>(chIdx) < currentAudiobookDetail->sections.size()) {
                const auto& sec = currentAudiobookDetail->sections[static_cast<size_t>(chIdx)];
                ensureAudiobookStore();
                audiobookStore.updateResume(*currentAudiobookDetail, chIdx, 0,
                                            static_cast<int>(currentAudiobookDetail->sections.size()),
                                            true, ot::core::nowUnixSeconds());
                audiobookStore.save(appPaths.base / L"audiobooks.json");
                refreshAudiobookSavedUi(state, audiobookStore);
                state.audiobookDetailSaved = true;
                state.audiobookDetailResumeChapter = chIdx;
                state.playbackIsAudiobook = true;
                state.activeAudiobookId = currentAudiobookDetail->id;
                state.activeAudiobookChapter = chIdx;
                for (size_t i = 0; i < state.audiobookDetailChapters.size(); ++i) {
                    state.audiobookDetailChapters[i].current = (static_cast<int>(i) == chIdx);
                    if (static_cast<int>(i) == chIdx) state.audiobookDetailChapters[i].played = true;
                }
                if (playback && !sec.url.empty()) {
                    const std::string abId = "audiobook:" + currentAudiobookDetail->id + ":" + std::to_string(chIdx);
                    // Audiobook stream uses radio path -> strictly excluded from music Listening Stats & scrobbles.
                    playback->playRadio(abId, sec.url, currentAudiobookDetail->title + " — " + sec.title,
                                        currentAudiobookDetail->author,
                                        ot::core::toWide(currentAudiobookDetail->effectiveCoverUrl()),
                                        ot::core::toWide(settings.text("outputDeviceId")),
                                        settings.flag("exclusiveAudio"),
                                        static_cast<float>(state.volumePercent) / 100.0f);
                    state.nowPlayingTitle = ot::core::toWide(sec.title);
                    state.nowPlayingArtist = ot::core::toWide(currentAudiobookDetail->title);
                    state.playbackActive = true;
                    state.playbackPlaying = true;
                    state.playbackDurationMs = sec.durationMs;
                }
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  L"Playing Chapter " + std::to_wstring(chIdx + 1) + L" (excluded from music stats)",
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if ((state.requestDownloadAudiobookChapter >= 0 || state.requestDownloadAudiobookAll) && currentAudiobookDetail) {
            state.requestDownloadAudiobookAll = false;
            state.requestDownloadAudiobookChapter = -1;
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              L"Audiobook chapters are currently stream-only; offline download is not available yet.",
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestOpenTagEditor) {
            state.requestOpenTagEditor = false;
            auto paths = std::move(state.requestTagEditorPaths);
            state.requestTagEditorPaths.clear();
            if (!paths.empty()) {
                state.tagEditor = {};
                state.tagEditor.filePaths = paths;
                state.tagEditor.batch = paths.size() > 1;
                if (!state.tagEditor.batch) {
                    const auto rr = ot::audio::tags::read(fs::path(paths.front()));
                    if (rr.ok) {
                        state.tagEditor.formatLabel = ot::audio::tags::formatName(rr.format);
                        state.tagEditor.title = ot::core::toWide(rr.tags.title);
                        state.tagEditor.artist = ot::core::toWide(rr.tags.artist);
                        state.tagEditor.album = ot::core::toWide(rr.tags.album);
                        state.tagEditor.albumArtist = ot::core::toWide(rr.tags.albumArtist);
                        state.tagEditor.genre = ot::core::toWide(rr.tags.genre);
                        state.tagEditor.comment = ot::core::toWide(rr.tags.comment);
                        if (rr.tags.track > 0) state.tagEditor.track = std::to_wstring(rr.tags.track);
                        if (rr.tags.disc > 0) state.tagEditor.disc = std::to_wstring(rr.tags.disc);
                        if (rr.tags.year > 0) state.tagEditor.year = std::to_wstring(rr.tags.year);
                        if (rr.tags.cover.has_value()) state.tagEditor.coverPreviewPath = paths.front();
                    } else {
                        state.tagEditor.error = true;
                        state.tagEditor.status = ot::core::toWide(rr.error);
                    }
                } else {
                    state.tagEditor.formatLabel = "BATCH";
                    state.tagEditor.title = L"<keep existing>";
                    state.tagEditor.artist = L"<keep existing>";
                    state.tagEditor.album = L"<keep existing>";
                    state.tagEditor.albumArtist = L"<keep existing>";
                    state.tagEditor.track = L"";
                    state.tagEditor.disc = L"";
                    state.tagEditor.year = L"";
                    state.tagEditor.genre = L"<keep existing>";
                    state.tagEditor.comment = L"<keep existing>";
                }
                ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::TagEditor);
            }
            handled = true;
        }
        if (state.requestTagEditorPickCover) {
            state.requestTagEditorPickCover = false;
            fs::path img;
            if (chooseCoverImageFile(window.hwnd(), img)) {
                std::ifstream in(img, std::ios::binary);
                std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                std::string mime;
                if (ot::audio::tags::validateCoverImage(bytes, mime)) {
                    state.tagEditor.coverBytes = std::move(bytes);
                    state.tagEditor.coverMime = std::move(mime);
                    state.tagEditor.coverPreviewPath = img.wstring();
                    state.tagEditor.coverChanged = true;
                    state.tagEditor.coverRemoved = false;
                    state.tagEditor.error = false;
                    state.tagEditor.status = L"Cover art ready to embed on Save.";
                } else {
                    state.tagEditor.error = true;
                    state.tagEditor.status = L"Invalid image (must be valid JPEG or PNG under 10 MB).";
                }
            }
            handled = true;
        }
        if (state.requestTagEditorRemoveCover) {
            state.requestTagEditorRemoveCover = false;
            state.tagEditor.coverBytes.clear();
            state.tagEditor.coverPreviewPath.clear();
            state.tagEditor.coverChanged = false;
            state.tagEditor.coverRemoved = true;
            state.tagEditor.status = L"Cover art will be removed on Save.";
            handled = true;
        }
        if (state.requestTagEditorSave && !state.tagEditor.filePaths.empty()) {
            state.requestTagEditorSave = false;
            state.tagEditor.busy = true;
            state.tagEditor.status = L"Writing tags atomically\u2026";
            const auto te = state.tagEditor;
            const HWND parent = window.hwnd();
            auto parseOptInt = [](const std::wstring& s) -> std::optional<int> {
                if (s.empty() || s == L"<keep existing>") return std::nullopt;
                try { return std::stoi(s); } catch (...) { return std::nullopt; }
            };
            auto parseOptStr = [&](const std::wstring& s) -> std::optional<std::string> {
                if (te.batch && (s.empty() || s == L"<keep existing>")) return std::nullopt;
                return ot::core::toUtf8(s);
            };
            ot::audio::tags::Edit edit;
            edit.title = parseOptStr(te.title);
            edit.artist = parseOptStr(te.artist);
            edit.album = parseOptStr(te.album);
            edit.albumArtist = parseOptStr(te.albumArtist);
            edit.genre = parseOptStr(te.genre);
            edit.comment = parseOptStr(te.comment);
            edit.track = parseOptInt(te.track);
            edit.disc = parseOptInt(te.disc);
            edit.year = parseOptInt(te.year);
            if (te.coverRemoved) {
                edit.cover = ot::audio::tags::Edit::CoverMode::Remove;
            } else if (te.coverChanged && !te.coverBytes.empty()) {
                edit.cover = ot::audio::tags::Edit::CoverMode::Set;
                edit.picture = {te.coverBytes, te.coverMime, 3};
            }
            const auto files = te.filePaths;
            asyncDispatcher->dispatch([asyncDispatcher, parent, files, edit = std::move(edit)] {
                auto c = std::make_unique<TagEditorSaveCompletion>();
                for (const auto& wf : files) {
                    const auto wr = ot::audio::tags::write(fs::path(wf), edit);
                    if (wr.ok()) {
                        ++c->succeeded;
                        c->editedPaths.push_back(wf);
                    } else {
                        ++c->failed;
                        c->lastError = ot::core::toWide(wr.error);
                    }
                }
                asyncDispatcher->postCompletion(kTagEditorSaveFinishedMessage, std::move(c));
            });
            handled = true;
        }
        if (state.requestOpenMatchPicker) {
            state.requestOpenMatchPicker = false;
            state.matchPickerTrackId = state.currentTrackId;
            state.matchPickerTrackTitle = state.nowPlayingTitle;
            state.matchPickerTrackArtist = state.nowPlayingArtist;
            state.matchPickerTrackAlbum.clear();
            state.matchPickerTrackDurationMs = state.playbackDurationMs > 0 ? state.playbackDurationMs : 0;
            state.matchPickerQuery = state.nowPlayingArtist.empty()
                                         ? state.nowPlayingTitle
                                         : (state.nowPlayingArtist + L" " + state.nowPlayingTitle);
            state.matchPickerError.clear();
            if (streamResolver && !state.matchPickerTrackId.empty()) {
                state.matchPickerCurrentVideoId = streamResolver->pinnedMatchId(state.matchPickerTrackId).value_or("");
            } else {
                state.matchPickerCurrentVideoId.clear();
            }
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::MatchPicker);
            if (!options.screenshot.empty()) {
                for (const auto& c : state.matchPickerChoices) {
                    const std::wstring url = L"https://i.ytimg.com/vi/" + ot::core::toWide(c.videoId) + L"/mqdefault.jpg";
                    ot::gfx::CoverImageCache::get().decodeNow(url, 64);
                }
            }
            state.requestMatchPickerSearch = true;
            handled = true;
        }
        if (state.requestMatchPickerSearch) {
            state.requestMatchPickerSearch = false;
            if (!streamResolver) {
                state.matchPickerSearching = false;
                state.matchPickerError = L"YouTube resolver is unavailable in this session.";
            } else {
                state.matchPickerSearching = true;
                state.matchPickerError.clear();
                const HWND parent = window.hwnd();
                auto resolver = streamResolver;
                ot::audio::TrackResolveRequest req;
                req.trackId = state.matchPickerTrackId;
                req.title = ot::core::toUtf8(state.matchPickerQuery.empty() ? state.matchPickerTrackTitle
                                                                            : state.matchPickerQuery);
                req.artist = state.matchPickerQuery.empty() ? ot::core::toUtf8(state.matchPickerTrackArtist) : "";
                req.album = ot::core::toUtf8(state.matchPickerTrackAlbum);
                req.durationMs = state.matchPickerTrackDurationMs;
                const std::string curVid = state.matchPickerCurrentVideoId;
                asyncDispatcher->dispatch([asyncDispatcher, parent, resolver, req = std::move(req), curVid] {
                    auto completion = std::make_unique<MatchCandidatesCompletion>();
                    completion->trackId = req.trackId;
                    completion->currentVideoId = curVid;
                    completion->candidates = resolver->findCandidates(req, 6, &completion->error);
                    asyncDispatcher->postCompletion(kMatchCandidatesLoadedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        if (!state.requestMatchPickerSelectVideoId.empty()) {
            const std::string vid = std::move(state.requestMatchPickerSelectVideoId);
            const std::wstring vTitle = std::move(state.requestMatchPickerSelectTitle);
            const std::wstring vChan = std::move(state.requestMatchPickerSelectChannel);
            state.requestMatchPickerSelectVideoId.clear();
            state.requestMatchPickerSelectTitle.clear();
            state.requestMatchPickerSelectChannel.clear();
            if (auto checked = ot::core::parseYouTubeVideoId(vid)) {
                const std::string tid = !state.matchPickerTrackId.empty() ? state.matchPickerTrackId : ("yt:" + *checked);
                if (streamResolver) {
                    streamResolver->pinMatch(tid, *checked, ot::core::toUtf8(vTitle), ot::core::toUtf8(vChan));
                }
                state.matchPickerCurrentVideoId = *checked;
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  L"Pinned YouTube source: " + ot::core::toWide(*checked), ot::core::nowUnixMs());
                // Redownload automatically if this track was previously downloaded offline.
                if (downloadQueue && downloadQueue->hasDuplicate("", ot::core::toUtf8(state.matchPickerTrackTitle),
                                                                 ot::core::toUtf8(state.matchPickerTrackArtist))) {
                    ot::audio::downloads::DownloadJobRequest req;
                    req.videoId = *checked;
                    req.title = ot::core::toUtf8(state.matchPickerTrackTitle);
                    req.artistLine = ot::core::toUtf8(state.matchPickerTrackArtist);
                    req.album = ot::core::toUtf8(state.matchPickerTrackAlbum);
                    req.trackDurationMs = state.matchPickerTrackDurationMs;
                    req.metadata.title = req.title;
                    if (!req.artistLine.empty()) req.metadata.artists.push_back(req.artistLine);
                    req.metadata.album = req.album;
                    downloadQueue->enqueue(std::move(req), settings);
                }
                // Swap live playback cleanly if the currently playing track matches.
                if (playback && state.playbackActive && !state.currentTrackId.empty() &&
                    state.currentTrackId == tid) {
                    ot::core::QueueItem qi;
                    qi.id = tid;
                    qi.videoId = *checked;
                    qi.name = ot::core::toUtf8(state.nowPlayingTitle);
                    qi.artist = ot::core::toUtf8(state.nowPlayingArtist);
                    playImmediateItem(std::move(qi));
                }
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                  ot::core::trW(L"Invalid YouTube video ID."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestMatchPickerClearPin) {
            state.requestMatchPickerClearPin = false;
            if (streamResolver && !state.matchPickerTrackId.empty()) {
                streamResolver->unpinMatch(state.matchPickerTrackId);
                state.matchPickerCurrentVideoId.clear();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  ot::core::trW(L"Cleared pinned YouTube match; reset to auto-match."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestImportSpotifyZip) {
            state.requestImportSpotifyZip = false;
            std::vector<fs::path> picked;
            if (chooseSpotifyExportFiles(window.hwnd(), picked, L"Select Spotify Data Export ZIP or JSON files")) {
                auto cancelToken = std::make_shared<std::atomic<bool>>(false);
                activeWave1bImportCancel = cancelToken;
                state.importDialogTitle = L"Importing Spotify Library\u2026";
                state.importDialogSummary = L"Reading archive safely in memory\u2026";
                state.importDialogDetail.clear();
                state.importDialogProgress = 0.2;
                state.importDialogBusy = true;
                state.importDialogError = false;
                ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::ImportDialog);
                const HWND parent = window.hwnd();
                asyncDispatcher->dispatch([asyncDispatcher, parent, picked = std::move(picked), cancelToken] {
                    auto completion = std::make_unique<Wave1BImportCompletion>();
                    completion->kind = "spotify-zip";
                    completion->spotifyLib = ot::core::spotify_export::readFiles(picked);
                    if (cancelToken->load(std::memory_order_acquire)) {
                        completion->cancelled = true;
                    } else if (!completion->spotifyLib.ok) {
                        completion->ok = false;
                        completion->summary = L"Spotify export could not be read.";
                        completion->detail = ot::core::toWide(completion->spotifyLib.error);
                    } else {
                        completion->ok = true;
                    }
                    asyncDispatcher->postCompletion(kWave1BImportFinishedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        if (state.requestImportSpotifyHistory) {
            state.requestImportSpotifyHistory = false;
            std::vector<fs::path> picked;
            if (chooseSpotifyExportFiles(window.hwnd(), picked, L"Select Spotify Streaming History JSON or ZIP")) {
                auto cancelToken = std::make_shared<std::atomic<bool>>(false);
                activeWave1bImportCancel = cancelToken;
                state.importDialogTitle = L"Importing Spotify History\u2026";
                state.importDialogSummary = L"Parsing & deduplicating play records\u2026";
                state.importDialogDetail.clear();
                state.importDialogProgress = 0.3;
                state.importDialogBusy = true;
                state.importDialogError = false;
                ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::ImportDialog);
                const HWND parent = window.hwnd();
                const fs::path historyPath = appPaths.history;
                asyncDispatcher->dispatch([asyncDispatcher, parent, picked = std::move(picked), historyPath, cancelToken] {
                    auto completion = std::make_unique<Wave1BImportCompletion>();
                    completion->kind = "spotify-history";
                    ot::core::HistoryStore hs;
                    hs.load(historyPath);
                    const size_t added = hs.importSpotifyHistoryFiles(picked);
                    if (cancelToken->load(std::memory_order_acquire)) {
                        completion->cancelled = true;
                    } else if (added > 0) {
                        hs.save(historyPath);
                        completion->ok = true;
                        completion->historyAdded = added;
                    } else {
                        completion->ok = true;
                        completion->historyAdded = 0;
                    }
                    asyncDispatcher->postCompletion(kWave1BImportFinishedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        if (state.requestImportPlaylistFile) {
            state.requestImportPlaylistFile = false;
            fs::path picked;
            if (choosePlaylistImportFile(window.hwnd(), picked)) {
                state.importDialogTitle = L"Importing Playlist File\u2026";
                state.importDialogSummary = L"Reading " + picked.filename().wstring();
                state.importDialogDetail.clear();
                state.importDialogProgress = 0.35;
                state.importDialogBusy = true;
                state.importDialogError = false;
                ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::ImportDialog);
                const HWND parent = window.hwnd();
                asyncDispatcher->dispatch([asyncDispatcher, parent, picked] {
                    auto completion = std::make_unique<Wave1BImportCompletion>();
                    completion->kind = "playlist-file";
                    completion->parsedPlaylist = ot::core::playlistio::parseFile(picked);
                    if (!completion->parsedPlaylist.ok) {
                        completion->ok = false;
                        completion->summary = L"Playlist file could not be imported.";
                        completion->detail = ot::core::toWide(completion->parsedPlaylist.error);
                    } else {
                        completion->ok = true;
                    }
                    asyncDispatcher->postCompletion(kWave1BImportFinishedMessage, std::move(completion));
                });
            }
            handled = true;
        }
        // ---- Wave 2A / 4A dispatch: Offline Retry, Hold Preview, Jam Override, Private Session ----
        if (state.requestRetryConnection) {
            state.requestRetryConnection = false;
            if (ot::core::NetworkWatch::isOnline()) {
                state.offlineBannerActive = false;
                state.sessionExpiredBanner = false;
                state.offlineBannerMessage.clear();
                state.requestSearchRefresh = !state.query.empty();
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Connection restored."), ot::core::nowUnixMs());
            } else {
                state.offlineBannerActive = true;
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Still offline — check your network connection."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestHoldPreviewCard || !state.requestHoldPreviewArtist.empty()) {
            const std::wstring previewLabel = !state.requestHoldPreviewTitle.empty()
                                                  ? state.requestHoldPreviewTitle
                                                  : (!state.requestHoldPreviewArtist.empty() ? state.requestHoldPreviewArtist : std::wstring(L"Selected item"));
            const std::string previewId = state.requestHoldPreviewId;
            state.requestHoldPreviewCard = false;
            state.requestHoldPreviewArtist.clear();
            if (state.previewMode == "off") {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Track previews are turned off in Settings."), ot::core::nowUnixMs());
            } else if (playback && playback->previewActive() && state.previewTrackId == previewId) {
                playback->stopPreview();
                state.previewActive = false;
                state.previewTrackId.clear();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Preview stopped."), ot::core::nowUnixMs());
            } else {
                fs::path localPreview;
                int64_t durationHint = state.playbackDurationMs;
                for (const auto& lt : state.localFileTracks) {
                    if ((!previewId.empty() && ot::core::toUtf8(lt.path) == previewId) ||
                        (!state.requestHoldPreviewTitle.empty() && lt.title == state.requestHoldPreviewTitle)) {
                        localPreview = lt.path;
                        durationHint = lt.durationMs;
                        break;
                    }
                }
                if (localPreview.empty()) {
                    for (const auto& liked : state.likedTracks) {
                        if (!liked.localPath.empty() && (liked.id == previewId || liked.title == previewLabel)) {
                            localPreview = liked.localPath;
                            durationHint = liked.durationMs;
                            break;
                        }
                    }
                }
                if (localPreview.empty() && !state.currentTrackPath.empty() &&
                    (previewId.empty() || previewId == state.currentTrackId)) {
                    localPreview = ot::core::toWide(state.currentTrackPath);
                }
                std::string err;
                const int64_t startMs = ot::audio::computePreviewStartMs(durationHint, {});
                if (!localPreview.empty() && playback &&
                    playback->startPreviewFile(localPreview, previewId, startMs, 1.0f, &err)) {
                    state.previewActive = true;
                    state.previewTrackId = previewId;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"20s preview: " + previewLabel, ot::core::nowUnixMs());
                } else if (playback && (!previewId.empty() || !previewLabel.empty())) {
                    ot::audio::CloudTrackRequest req;
                    req.trackId = previewId;
                    if (previewId.starts_with("yt:")) req.videoId = previewId.substr(3);
                    else if (previewId.size() == 11) req.videoId = previewId;
                    req.title = ot::core::toUtf8(previewLabel);
                    req.artist = ot::core::toUtf8(state.requestHoldPreviewArtist);
                    req.durationHintMs = durationHint;
                    if (playback->startPreviewOnline(std::move(req), startMs, 1.0f, &err)) {
                        state.previewActive = true;
                        state.previewTrackId = previewId;
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                          L"Buffering 20s preview: " + previewLabel, ot::core::nowUnixMs());
                    } else {
                        state.previewActive = false;
                        state.previewTrackId.clear();
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                          err.empty() ? (L"Preview unavailable for " + previewLabel + L".")
                                                      : ot::core::toWide(err),
                                          ot::core::nowUnixMs());
                    }
                } else {
                    state.previewActive = false;
                    state.previewTrackId.clear();
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                      err.empty() ? (L"Preview unavailable for " + previewLabel + L".")
                                                  : ot::core::toWide(err),
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestJamGuestMatchOverride) {
            state.requestJamGuestMatchOverride = false;
            state.requestOpenMatchPicker = true;
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Choose an alternate YouTube match for this Jam track."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestPlayArtistRelease) {
            state.requestPlayArtistRelease = false;
            if (!state.requestPlayArtistReleaseId.empty()) {
                state.requestOpenAlbumId = state.requestPlayArtistReleaseId;
                state.albumId = state.requestPlayArtistReleaseId;
                state.pendingAutoPlayAlbumId = state.requestPlayArtistReleaseId;
                state.albumLoading = true;
                state.route = ot::ui::Route::Album;
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Opening latest release…"), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestTogglePrivateSession) {
            state.requestTogglePrivateSession = false;
            const std::string endsSetting = settings.text("privateSessionEnds").empty()
                ? std::string("6h")
                : settings.text("privateSessionEnds");
            settings.set("privateSessionEnds", endsSetting);
            const auto ends = ot::core::privsession::endsFromSetting(endsSetting);
            ot::core::privsession::toggle(ends);
            state.privateSessionActive = ot::core::privsession::active();
            state.privateSessionLabel = state.privateSessionActive ? L"PRIVATE" : L"";
            settings.set("privateSessionUntil", ot::core::privsession::persistValue());
            if (state.privateSessionActive) {
                discordRpc->clearPresence();
            }
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              state.privateSessionActive
                                  ? ot::core::trW(L"Private session started — history, scrobbling & Discord paused.")
                                  : ot::core::trW(L"Private session ended."),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestQueueMoveToTop) {
            state.requestQueueMoveToTop = false;
            const int fromIdx = state.requestQueueMoveToTopIndex;
            state.requestQueueMoveToTopIndex = -1;
            const int currentIdx = queueStore.activeQueue().currentOrderIndex;
            const int topIdx = (std::max)(0, currentIdx + 1);
            if (fromIdx > topIdx && fromIdx < static_cast<int>(queueStore.activeQueue().order.size())) {
                queueStore.moveOrderItem(fromIdx, topIdx);
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Moved to top of queue."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestMenuPreview) {
            state.requestMenuPreview = false;
            const auto tr = state.requestMenuTrack;
            if (playback && !tr.localPath.empty()) {
                const int64_t startMs = ot::audio::computePreviewStartMs(tr.durationMs, {});
                std::string err;
                if (playback->startPreviewFile(tr.localPath, tr.id, startMs, 1.0f, &err)) {
                    state.previewActive = true;
                    state.previewTrackId = tr.id;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Previewing 20s: " + tr.title, ot::core::nowUnixMs());
                } else {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                      L"Preview unavailable: " + ot::core::toWide(err), ot::core::nowUnixMs());
                }
            } else if (playback && (!tr.id.empty() || !tr.title.empty())) {
                ot::audio::CloudTrackRequest req;
                req.trackId = tr.id;
                if (tr.id.starts_with("yt:")) req.videoId = tr.id.substr(3);
                else if (tr.id.size() == 11) req.videoId = tr.id;
                req.title = ot::core::toUtf8(tr.title);
                req.artist = ot::core::toUtf8(tr.artist);
                req.album = ot::core::toUtf8(tr.album);
                req.durationHintMs = tr.durationMs;
                const int64_t startMs = ot::audio::computePreviewStartMs(tr.durationMs, {});
                std::string err;
                if (playback->startPreviewOnline(std::move(req), startMs, 1.0f, &err)) {
                    state.previewActive = true;
                    state.previewTrackId = tr.id;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                      L"Buffering 20s preview: " + tr.title, ot::core::nowUnixMs());
                } else {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                      L"Preview unavailable: " + ot::core::toWide(err), ot::core::nowUnixMs());
                }
            } else {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  ot::core::trW(L"Select a track to preview 20s."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestSidebarPlaylistMenuAction) {
            state.requestSidebarPlaylistMenuAction = false;
            const std::string pid = state.requestSidebarPlaylistId;
            const std::string act = state.requestSidebarPlaylistAction;
            state.requestSidebarPlaylistAction.clear();
            auto makeQi = [](const std::string& id, const std::wstring& title, const std::wstring& artist,
                             const std::wstring& album, const std::wstring& localPath, const std::wstring& cover,
                             int64_t durationMs) {
                ot::core::QueueItem qi;
                qi.id = id;
                if (id.rfind("yt:", 0) == 0) qi.videoId = id.substr(3);
                qi.name = ot::core::toUtf8(title);
                qi.artist = ot::core::toUtf8(artist);
                qi.album = ot::core::toUtf8(album);
                qi.localPath = ot::core::toUtf8(localPath);
                qi.coverUrl = ot::core::toUtf8(cover);
                qi.durationMs = static_cast<int>(durationMs);
                return qi;
            };
            auto it = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                   [&](const auto& pl) { return pl.id == pid; });
            if (it != state.localPlaylists.end()) {
                state.selectedPlaylistId = it->id;
                state.selectedPlaylistIndex = static_cast<std::size_t>(it - state.localPlaylists.begin());
                state.playlistNameInput = it->name;
                state.playlistDescriptionInput = it->description;
                if (act == "play" && !it->tracks.empty()) {
                    const int firstAddedOrder = static_cast<int>(queueStore.activeQueue().order.size());
                    for (const auto& t : it->tracks)
                        queueStore.enqueue(makeQi(t.id, t.title, t.artist, t.album, t.localPath, t.cover, t.durationMs));
                    queueStore.save(appPaths.queues);
                    syncQueueUi(state, queueStore);
                    state.activePlaylistContextId = pid;
                    playQueueOrderSlot(firstAddedOrder, true);
                } else if (act == "play-next" || act == "queue") {
                    for (const auto& t : it->tracks)
                        queueStore.enqueue(makeQi(t.id, t.title, t.artist, t.album, t.localPath, t.cover, t.durationMs));
                    queueStore.save(appPaths.queues);
                    syncQueueUi(state, queueStore);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Added playlist to queue."), ot::core::nowUnixMs());
                } else if (act == "rename" || act == "edit") {
                    state.route = ot::ui::Route::Playlists;
                    state.playlistNameFocused = (act == "rename");
                } else if (act == "export") {
                    state.requestExportSource = "playlist";
                    state.requestExportPlaylist = true;
                } else if (act == "download") {
                    state.requestDownloadPlaylistAll = true;
                } else if (act == "copy-link") {
                    ot::ui::clipboard::setText(window.hwnd(), L"omnitune://playlist/" + ot::core::toWide(pid));
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Playlist link copied."), ot::core::nowUnixMs());
                } else if (act == "delete") {
                    ot::ui::Dialog::confirm(&uiWindow, L"Delete playlist",
                        L"Delete \"" + it->name + L"\"? This cannot be undone.", L"Delete",
                        [&state, &localPlaylists, pid] {
                            localPlaylists.deletePlaylist(pid);
                            localPlaylists.save();
                            state.localPlaylists.erase(
                                std::remove_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                               [&](const auto& pl) { return pl.id == pid; }),
                                state.localPlaylists.end());
                            if (state.selectedPlaylistId == pid) state.selectedPlaylistId.clear();
                            if (state.route == ot::ui::Route::Playlists) state.route = ot::ui::Route::Library;
                            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Playlist deleted."), ot::core::nowUnixMs());
                        }, true);
                }
            }
            handled = true;
        }
        if (state.requestCardMenuAction) {
            state.requestCardMenuAction = false;
            const std::string act = state.requestCardAction;
            if (act == "play") {
                if (!state.requestCardLocalPath.empty()) {
                    state.requestPlaybackPath = state.requestCardLocalPath;
                    state.requestPlaybackTitle = state.requestCardTitle;
                    state.requestPlaybackArtist = state.requestCardSubtitle;
                    state.requestPlaybackDurationMs = state.requestCardDurationMs;
                } else if (state.requestCardKind == "playlist") {
                    state.requestSidebarPlaylistId = state.requestCardId;
                    state.requestSidebarPlaylistAction = "play";
                    state.requestSidebarPlaylistMenuAction = true;
                } else if (!state.requestCardId.empty()) {
                    state.requestPlayTrack = {};
                    state.requestPlayTrack.active = true;
                    state.requestPlayTrack.trackId = state.requestCardId;
                    state.requestPlayTrack.title = state.requestCardTitle;
                    state.requestPlayTrack.artist = state.requestCardSubtitle;
                    state.requestPlayTrack.coverSource = state.requestCardCover;
                    state.requestPlayTrack.durationMs = state.requestCardDurationMs;
                }
            } else if (act == "play-next" || act == "queue") {
                ot::core::QueueItem qi;
                qi.id = state.requestCardId;
                if (qi.id.rfind("yt:", 0) == 0) qi.videoId = qi.id.substr(3);
                qi.name = ot::core::toUtf8(state.requestCardTitle);
                qi.artist = ot::core::toUtf8(state.requestCardSubtitle);
                qi.localPath = ot::core::toUtf8(state.requestCardLocalPath);
                qi.coverUrl = ot::core::toUtf8(state.requestCardCover);
                qi.durationMs = static_cast<int>(state.requestCardDurationMs);
                queueStore.enqueue(std::move(qi));
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Added to queue."), ot::core::nowUnixMs());
            } else if (act == "preview") {
                state.requestMenuTrack = {state.requestCardId, state.requestCardLocalPath, state.requestCardTitle,
                                          state.requestCardSubtitle, L"", state.requestCardDurationMs,
                                          state.requestCardCover, false};
                state.requestMenuPreview = true;
            } else if (act == "save") {
                state.requestMenuTrack = {state.requestCardId, state.requestCardLocalPath, state.requestCardTitle,
                                          state.requestCardSubtitle, L"", state.requestCardDurationMs,
                                          state.requestCardCover, false};
                state.requestMenuToggleLike = true;
            } else if (act == "download") {
                if (state.requestCardKind == "album") state.requestDownloadAlbumAll = true;
                else if (state.requestCardKind == "playlist") state.requestDownloadPlaylistAll = true;
                else {
                    state.requestDownloadTrackId = state.requestCardId;
                    state.requestDownloadTitle = state.requestCardTitle;
                    state.requestDownloadArtist = state.requestCardSubtitle;
                    state.requestDownloadDurationMs = state.requestCardDurationMs;
                    state.requestDownloadTrack = true;
                }
            } else if (act == "export") {
                state.requestExportSource = state.requestCardKind == "album" ? "album" : "playlist";
                state.requestExportPlaylist = true;
            } else if (act == "go-artist") {
                state.requestOpenArtistName = state.requestCardKind == "artist"
                                                  ? state.requestCardTitle : state.requestCardSubtitle;
                state.route = ot::ui::Route::Artist;
            } else if (act == "go-album") {
                state.albumName = state.requestCardTitle;
                state.route = ot::ui::Route::Album;
            } else if (act == "copy-link") {
                const std::wstring url = state.requestCardId.rfind("yt:", 0) == 0
                                             ? L"https://music.youtube.com/watch?v=" + ot::core::toWide(state.requestCardId.substr(3))
                                             : L"omnitune://" + ot::core::toWide(state.requestCardKind) + L"/" + ot::core::toWide(state.requestCardId);
                ot::ui::clipboard::setText(window.hwnd(), url);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Link copied."), ot::core::nowUnixMs());
            } else if (act == "block-artist") {
                blacklistStore.blockArtist({state.requestCardId, ot::core::toUtf8(state.requestCardTitle), {}, 0, 0});
                blacklistStore.save(blacklistPath);
                state.blacklistArtists.clear();
                for (const auto& e : blacklistStore.artists())
                    state.blacklistArtists.emplace_back(e.id, ot::core::toWide(e.name));
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  L"Blocked artist: " + state.requestCardTitle, ot::core::nowUnixMs());
            }
            handled = true;
        }
        // ---- Wave 2B dispatch: Pins, Home Layout, Daylist, TasteModel, Blacklist, Smart Reorder, Artist/Album ----
        auto syncBlacklistUi = [&] {
            state.blacklistTracks.clear();
            state.blacklistArtists.clear();
            for (const auto& e : blacklistStore.tracks())
                state.blacklistTracks.emplace_back(e.id, ot::core::toWide(e.name));
            for (const auto& e : blacklistStore.artists())
                state.blacklistArtists.emplace_back(e.id, ot::core::toWide(e.name));
            const std::size_t blkCount = blacklistStore.tracks().size() + blacklistStore.artists().size();
            state.blocklistSnoozeSummary = L"Blocked songs/artists: " + std::to_wstring(blkCount) +
                                           L" · Snoozed (30d): " + std::to_wstring(state.snoozedTrackIds.size());
            state.artistIsBlocked = !state.artistId.empty() &&
                                    blacklistStore.isBlocked(state.artistId, "", "", ot::core::toUtf8(state.artistName), 0);
        };
        if (state.requestTogglePin) {
            state.requestTogglePin = false;
            const auto& t = state.requestPinTarget;
            const bool pinned = homeLayout.togglePin(
                {t.kind, t.id, ot::core::toUtf8(t.title), ot::core::toUtf8(t.subtitle), ot::core::toUtf8(t.cover)});
            homeLayout.save(homeLayoutPath);
            state.homePins.clear();
            for (const auto& p : homeLayout.pins) {
                state.homePins.push_back({p.kind, p.id, ot::core::toWide(p.title),
                                          ot::core::toWide(p.subtitle), ot::core::toWide(p.cover)});
            }
            ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                              pinned ? (L"Pinned to Home: " + t.title) : (L"Unpinned from Home: " + t.title),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestHomeLayoutSave) {
            state.requestHomeLayoutSave = false;
            homeLayout.shelfOrder = state.homeShelfOrder;
            homeLayout.hiddenShelves = state.homeHiddenShelves;
            homeLayout.save(homeLayoutPath);
            handled = true;
        }
        if (state.requestPlayDaylist) {
            state.requestPlayDaylist = false;
            if (!state.daylistTracks.empty()) {
                const int firstOrder = static_cast<int>(queueStore.activeQueue().order.size());
                for (const auto& tr : state.daylistTracks) {
                    ot::core::QueueItem qi;
                    qi.id = tr.id;
                    if (qi.id.rfind("yt:", 0) == 0) qi.videoId = qi.id.substr(3);
                    qi.name = ot::core::toUtf8(tr.title);
                    qi.artist = ot::core::toUtf8(tr.artist);
                    qi.album = ot::core::toUtf8(tr.album);
                    qi.localPath = ot::core::toUtf8(tr.localPath);
                    qi.durationMs = static_cast<int>(tr.durationMs);
                    queueStore.enqueue(std::move(qi));
                }
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                playQueueOrderSlot(firstOrder, true);
            }
            handled = true;
        }
        if (state.requestSaveDaylistPlaylist) {
            state.requestSaveDaylistPlaylist = false;
            if (localPlaylists.ready() && !state.daylistTracks.empty()) {
                std::vector<nlohmann::json> items;
                for (const auto& tr : state.daylistTracks) {
                    items.push_back({{"id", tr.id}, {"title", ot::core::toUtf8(tr.title)},
                                     {"artist", ot::core::toUtf8(tr.artist)}, {"album", ot::core::toUtf8(tr.album)},
                                     {"durationMs", tr.durationMs}});
                }
                const std::string name = state.daylistTitle.empty() ? "Daylist" : ot::core::toUtf8(state.daylistTitle);
                if (auto pid = localPlaylists.create(name, items)) {
                    localPlaylists.save();
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      ot::core::trW(L"Saved Daylist as playlist."), ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestMenuWhyPicked) {
            state.requestMenuWhyPicked = false;
            const auto& tr = state.requestMenuTrack;
            const std::wstring reason = tasteModel.explainTrack(
                ot::core::toUtf8(tr.title), ot::core::toUtf8(tr.artist), -1, false);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Why picked: " + reason, ot::core::nowUnixMs(), 5000);
            handled = true;
        }
        // Wave 2C Runtime Handlers
        if (state.requestMenuShareLyricsCard || state.requestOpenShareCard) {
            state.requestMenuShareLyricsCard = false;
            state.requestOpenShareCard = false;
            ensureWave2cStoresLoaded(history.entries());
            state.shareCardStatus.clear();
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::ShareCard);
            handled = true;
        }
        if (state.requestCopyShareCard || state.requestSaveShareCard) {
            const bool isCopy = state.requestCopyShareCard;
            state.requestCopyShareCard = false;
            state.requestSaveShareCard = false;
            if (state.nowPlayingTitle.empty()) {
                state.shareCardStatus = L"Play a track first to create a share card.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.shareCardStatus, ot::core::nowUnixMs());
                handled = true;
            } else {
            ensureWave2cStoresLoaded(history.entries());
            ot::core::ShareCardSpec spec;
            spec.ratio = static_cast<ot::core::ShareCardRatio>(std::clamp(state.shareCardRatio, 0, 2));
            spec.style = static_cast<ot::core::ShareCardStyle>(std::clamp(state.shareCardStyle, 0, 3));
            spec.centered = state.shareCardCentered;
            spec.title = state.nowPlayingTitle;
            spec.artist = state.nowPlayingArtist;
            spec.album = state.nowPlayingAlbum;
            std::vector<std::wstring> allLines;
            for (const auto& l : state.activeRichLyrics.lines) allLines.push_back(l.text);
            spec.lyricLines = ot::core::clampShareLyricLines(allLines, state.shareCardLyricStart, state.shareCardLyricCount);
            std::string err;
            if (isCopy) {
                const bool ok = ot::core::copyShareCardToClipboard(spec, &err);
                state.shareCardStatus = ok ? L"Copied 1080px PNG to clipboard." : ot::core::toWide(err);
                ot::ui::pushToast(state, ok ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                                  state.shareCardStatus, ot::core::nowUnixMs());
            } else {
                const fs::path outDir = ot::core::AppPaths::get().base / L"share-cards";
                const fs::path outPath = outDir / (L"omnitune-card-" + std::to_wstring(ot::core::nowUnixMs()) + L".png");
                const bool ok = ot::core::saveShareCardPng(spec, outPath, &err);
                state.shareCardStatus = ok ? (L"Saved: " + outPath.filename().wstring()) : ot::core::toWide(err);
                ot::ui::pushToast(state, ok ? ot::ui::ToastKind::Success : ot::ui::ToastKind::Error,
                                  state.shareCardStatus, ot::core::nowUnixMs());
            }
            handled = true;
            }
        }
        if (state.requestTranslateLyrics || state.requestMenuTranslateLyrics) {
            state.requestTranslateLyrics = false;
            state.requestMenuTranslateLyrics = false;
            ensureWave2cStoresLoaded(history.entries());
            const std::string targetLang = state.lyricsTranslateTo.empty() ? std::string("en") : state.lyricsTranslateTo;
            state.lyricsTranslateEnabled = true;
            settings.set("lyricsTranslate", true);
            const std::string cacheKey = state.lyricsTrackKey.empty()
                ? ot::core::toUtf8(state.nowPlayingTitle + L"|" + state.nowPlayingArtist)
                : state.lyricsTrackKey;
            if (auto cached = translateCache.find(cacheKey, targetLang)) {
                state.lyricsTranslatedLines = cached->lines;
                state.lyricsTranslateStatus = L"Translated (cached)";
            } else if (!state.activeRichLyrics.lines.empty() && window.hwnd() &&
                       !lyricsTranslateBusy->exchange(true, std::memory_order_acq_rel)) {
                state.lyricsTranslateStatus = L"Translating lyrics…";
                const auto lyricsCopy = state.activeRichLyrics;
                const HWND targetHwnd = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, targetHwnd, cacheKey, targetLang, lyricsCopy, lyricsTranslateBusy, wave4Async] {
                        AtomicBoolResetGuard reset{lyricsTranslateBusy};
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        auto completion = std::make_unique<LyricsTranslateCompletion>();
                        completion->cacheKey = cacheKey;
                        completion->targetLang = targetLang;
                        try {
                            completion->result = ot::lyrics::translateLyrics(lyricsCopy, targetLang);
                        } catch (const std::exception& ex) {
                            completion->result.ok = false;
                            completion->result.error = ex.what();
                        } catch (...) {
                            completion->result.ok = false;
                            completion->result.error = "Lyrics translation failed.";
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire) &&
                            asyncDispatcher->postCompletion(kLyricsTranslateLoadedMessage, std::move(completion))) {
                            reset.active = false;
                        }
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (const std::exception& ex) {
                    lyricsTranslateBusy->store(false, std::memory_order_release);
                    state.lyricsTranslateStatus = L"Translation failed to start: " + ot::core::toWide(ex.what());
                }
            }
            handled = true;
        }
        if (state.requestLoadSongFacts) {
            state.requestLoadSongFacts = false;
            if (window.hwnd() && !songFactsBusy->exchange(true, std::memory_order_acq_rel)) {
                state.songFactsLoading = true;
                const std::string tUtf8 = ot::core::toUtf8(state.nowPlayingTitle);
                const std::string aUtf8 = ot::core::toUtf8(state.nowPlayingArtist);
                const HWND targetHwnd = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, targetHwnd, tUtf8, aUtf8, songFactsBusy, wave4Async] {
                        AtomicBoolResetGuard reset{songFactsBusy};
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        auto completion = std::make_unique<SongFactsCompletion>();
                        completion->trackKey = tUtf8 + "|" + aUtf8;
                        try {
                            completion->facts = ot::lyrics::fetchSongFacts(tUtf8, aUtf8);
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("SongFacts", std::string("fetchSongFacts failed: ") + ex.what());
                            completion->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("SongFacts", "fetchSongFacts failed: unknown error");
                            completion->error = "Failed to load song facts.";
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire) &&
                            asyncDispatcher->postCompletion(kSongFactsLoadedMessage, std::move(completion))) {
                            reset.active = false;
                        }
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (const std::exception& ex) {
                    songFactsBusy->store(false, std::memory_order_release);
                    state.songFactsLoading = false;
                    state.songFactsDescription = L"Song facts failed to start: " + ot::core::toWide(ex.what());
                }
            }
            handled = true;
        }
        if (state.requestStartRecognize) {
            state.requestStartRecognize = false;
            ensureWave2cStoresLoaded(history.entries());
            if (window.hwnd() && !recognizeBusy->exchange(true, std::memory_order_acq_rel)) {
                state.recognizeListening = true;
                const bool useMic = state.recognizeUseMic;
                state.recognizeStatus = useMic ? L"Listening on microphone..." : L"Listening to system audio...";
                const HWND targetHwnd = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, targetHwnd, useMic, recognizeBusy, wave4Async] {
                        AtomicBoolResetGuard reset{recognizeBusy};
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        auto completion = std::make_unique<RecognizeCompletion>();
                        try {
                            completion->outcome = ot::core::captureAndRecognizeAudio(useMic, 3500);
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Recognize", std::string("captureAndRecognizeAudio failed: ") + ex.what());
                            completion->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("Recognize", "captureAndRecognizeAudio failed: unknown error");
                            completion->error = "Audio recognition failed.";
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire) &&
                            asyncDispatcher->postCompletion(kRecognizeLoadedMessage, std::move(completion))) {
                            reset.active = false;
                        }
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (const std::exception& ex) {
                    recognizeBusy->store(false, std::memory_order_release);
                    state.recognizeListening = false;
                    state.recognizeStatus = L"Recognition failed to start: " + ot::core::toWide(ex.what());
                }
            }
            handled = true;
        }
        if (state.requestPlayRecognizedTrack && !state.recognizeMatchTitle.empty()) {
            state.requestPlayRecognizedTrack = false;
            state.query = state.recognizeMatchTitle + L" " + state.recognizeMatchArtist;
            state.route = ot::ui::Route::Search;
            state.requestSearchRefresh = true;
            ot::ui::closeShellOverlay(state, ot::ui::ShellOverlayId::RecognizeSong);
            handled = true;
        }
        if (state.requestPodcastSkipDeltaMs != 0) {
            const int64_t delta = state.requestPodcastSkipDeltaMs;
            state.requestPodcastSkipDeltaMs = 0;
            if (state.playbackDurationMs > 0) {
                state.requestSeekMs = std::clamp<int64_t>(state.playbackPositionMs + delta, 0, state.playbackDurationMs);
            }
            handled = true;
        }
        if (state.requestPodcastChapterDelta != 0) {
            const int delta = state.requestPodcastChapterDelta;
            state.requestPodcastChapterDelta = 0;
            for (const auto& ep : state.podcastEpisodes) {
                if (!ep.chapters.empty()) {
                    int cur = 0;
                    for (std::size_t i = 0; i < ep.chapters.size(); ++i) {
                        if (ep.chapters[i].startMs <= state.playbackPositionMs) cur = static_cast<int>(i);
                    }
                    const int target = std::clamp(cur + delta, 0, static_cast<int>(ep.chapters.size()) - 1);
                    state.requestSeekMs = ep.chapters[static_cast<std::size_t>(target)].startMs;
                    break;
                }
            }
            handled = true;
        }
        if (state.requestPodcastShowSpeechSave) {
            state.requestPodcastShowSpeechSave = false;
            ensureWave2cStoresLoaded(history.entries());
            const std::string showKey = state.selectedPodcastFeedUrl.empty() ? "default" : state.selectedPodcastFeedUrl;
            ot::core::PodcastShowSpeechOverride pref;
            pref.hasOverride = true;
            pref.silenceTrim = state.podcastShowSilenceTrim;
            pref.voiceBoost = state.podcastShowVoiceBoost;
            podcastShowPrefs.set(showKey, pref);
            podcastShowPrefs.save();
            state.podcastTrimSilence = state.podcastShowSilenceTrim;
            state.podcastVoiceBoost = state.podcastShowVoiceBoost;
            state.requestPodcastSettingsChange = true;
            handled = true;
        }
        if (state.pauseResumeDownloadId != 0) {
            const uint64_t targetId = state.pauseResumeDownloadId;
            state.pauseResumeDownloadId = 0;
            if (downloadQueue) {
                const auto snap = downloadQueue->snapshot();
                const auto found = std::find_if(snap.begin(), snap.end(),
                    [targetId](const auto& item) { return item.id == targetId; });
                if (found != snap.end()) {
                    if (found->status == ot::audio::downloads::DownloadQueueStatus::Paused)
                        downloadQueue->resume(targetId);
                    else
                        downloadQueue->pause(targetId);
                    refreshDownloadRows(state, *downloadQueue);
                    syncDownloadRefreshTimer();
                }
            }
            handled = true;
        }
        if (state.requestTogglePauseAllDownloads) {
            state.requestTogglePauseAllDownloads = false;
            if (downloadQueue) {
                if (downloadQueue->allPaused()) downloadQueue->resumeAll();
                else downloadQueue->pauseAll();
                refreshDownloadRows(state, *downloadQueue);
                syncDownloadRefreshTimer();
            }
            handled = true;
        }
        if (state.requestRefreshStorageUsage) {
            state.requestRefreshStorageUsage = false;
            ensureWave2cStoresLoaded(history.entries());
            refreshStorageUi();
            handled = true;
        }
        if (!state.requestClearStorageCategoryId.empty()) {
            const std::string catId = std::move(state.requestClearStorageCategoryId);
            state.requestClearStorageCategoryId.clear();
            const auto& paths = ot::core::AppPaths::get();
            fs::path target;
            if (catId == "downloads") target = state.downloadsDirectory.empty() ? (paths.base / L"downloads") : fs::path(state.downloadsDirectory);
            else if (catId == "audio_cache") target = paths.base / L"cache";
            else if (catId == "cover_cache") target = paths.base / L"covers";
            else if (catId == "lyrics_cache") target = paths.base / L"lyrics";
            const uint64_t freed = ot::core::clearStorageCategory(target);
            refreshStorageUi();
            ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                              L"Freed " + ot::core::formatStorageBytes(freed), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestAutoSyncSettingsChange) {
            state.requestAutoSyncSettingsChange = false;
            ensureWave2cStoresLoaded(history.entries());
            auto r = downloadSyncStore.rules();
            r.syncLikedSongs = state.autoSyncLikedSongs;
            r.storageCapMb = state.autoSyncStorageCapMb;
            downloadSyncStore.setRules(r);
            downloadSyncStore.save();
            runOfflineAutoSync();
            handled = true;
        }
        if (state.requestOpenWorldMapCountry && !state.selectedWorldMapCountryCode.empty()) {
            state.requestOpenWorldMapCountry = false;
            const auto* geo = ot::core::findWorldMapCountry(state.selectedWorldMapCountryCode);
            const std::wstring cname = geo ? ot::core::toWide(geo->name) : ot::core::toWide(state.selectedWorldMapCountryCode);
            state.query = L"Top artists from " + cname;
            state.route = ot::ui::Route::Search;
            state.requestSearchRefresh = true;
            handled = true;
        }
        // ---- Wave 2D dispatch: Scrobbling, YTM Sync, MaxCheck, Discord, Custom Theme, i18n, Shortcuts, Social/Cast/Remote ----
        if (state.requestScrobbleSettingsChange) {
            state.requestScrobbleSettingsChange = false;
            ensureWave2dStoresLoaded();
            const bool masterEnabled = state.lastfmEnabled || state.listenBrainzEnabled;
            settings.set("scrobbleEnabled", masterEnabled);
            settings.set("lastfmEnabled", state.lastfmEnabled);
            settings.set("listenBrainzEnabled", state.listenBrainzEnabled);
            auto cfg = scrobbler->config();
            cfg.lastfmEnabled = masterEnabled && state.lastfmEnabled;
            cfg.lastfmApiKey = ot::core::toUtf8(state.lastfmApiKeyInput);
            cfg.listenBrainzEnabled = masterEnabled && state.listenBrainzEnabled;
            cfg.listenBrainzToken = ot::core::toUtf8(state.listenBrainzTokenInput);
            scrobbler->setConfig(cfg);
            saveScrobbleSecrets();
            state.scrobbleQueuedCount = static_cast<int>(scrobbler->queuedCount());
            state.scrobbleStatus = state.privateSessionActive
                ? L"Paused (Private Session active)"
                : (masterEnabled ? L"Scrobbling active" : L"Scrobbling off");
            handled = true;
        }
        if (state.requestVerifyListenBrainz) {
            state.requestVerifyListenBrainz = false;
            ensureWave2dStoresLoaded();
            const std::string tok = ot::core::toUtf8(state.listenBrainzTokenInput);
            if (tok.empty()) {
                state.scrobbleStatus = L"Enter a ListenBrainz token to verify.";
            } else if (window.hwnd() && !listenBrainzVerifyBusy->exchange(true, std::memory_order_acq_rel)) {
                state.scrobbleStatus = L"Verifying ListenBrainz token…";
                const HWND targetHwnd = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, targetHwnd, tok, listenBrainzVerifyBusy, wave4Async] {
                        AtomicBoolResetGuard reset{listenBrainzVerifyBusy};
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        auto completion = std::make_unique<ListenBrainzVerifyCompletion>();
                        completion->token = tok;
                        try {
                            completion->user = ot::core::validateListenBrainzToken(tok);
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Scrobbler", std::string("validateListenBrainzToken failed: ") + ex.what());
                            completion->error = ex.what();
                        } catch (...) {
                            ot::core::Log::warn("Scrobbler", "validateListenBrainzToken failed: unknown error");
                            completion->error = "ListenBrainz verification failed.";
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire) &&
                            asyncDispatcher->postCompletion(kListenBrainzVerifyLoadedMessage, std::move(completion))) {
                            reset.active = false;
                        }
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (const std::exception& ex) {
                    listenBrainzVerifyBusy->store(false, std::memory_order_release);
                    state.scrobbleStatus = L"Verification failed to start: " + ot::core::toWide(ex.what());
                }
            }
            handled = true;
        }
        if (state.requestYtmSettingsChange) {
            state.requestYtmSettingsChange = false;
            ensureWave2dStoresLoaded();
            settings.set("ytmHistoryEnabled", state.ytmHistoryEnabled);
            settings.set("ytmSyncEnabled", state.ytmSyncEnabled);
            settings.set("youtubeMaxCookieEnabled", state.youtubeMaxCookieEnabled);
            const std::string cookie = ot::core::toUtf8(state.ytmCookieInput);
            if (ot::app::qa::fixtureRoot().empty()) {
                if (cookie.empty()) ot::core::Secret::remove(appPaths.ytmSecrets);
                else ot::core::Secret::write(appPaths.ytmSecrets, cookie);
            }
            const bool enableCookie = state.youtubeMaxCookieEnabled || state.ytmHistoryEnabled || state.ytmSyncEnabled;
            if (streamResolver) streamResolver->setSignedInCookie(cookie, state.youtubeMaxCookieEnabled);
            ot::ytm::setSignedInCookie(cookie, enableCookie);
            state.ytmSyncStatus = ot::core::extractSapisidFromCookie(cookie)
                ? L"YouTube Music cookie saved (DPAPI) and validated (SAPISID present)."
                : (cookie.empty()
                       ? L"YouTube Music cookie cleared."
                       : L"Paste a YouTube Music cookie containing SAPISID to enable sync.");
            handled = true;
        }
        if (state.requestYtmPreviewSync) {
            state.requestYtmPreviewSync = false;
            ensureWave2dStoresLoaded();
            const std::string cookie = ot::core::toUtf8(state.ytmCookieInput);
            if (!ot::core::extractSapisidFromCookie(cookie)) {
                hasPendingYtmSyncPreview = false;
                state.ytmPreviewSummary = L"Paste a valid YouTube Music cookie containing SAPISID first.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.ytmPreviewSummary, ot::core::nowUnixMs());
            } else if (window.hwnd() && !ytmSyncPreviewBusy->exchange(true, std::memory_order_acq_rel)) {
                state.ytmPreviewSummary = L"Fetching YouTube Music library…";
                const HWND targetHwnd = window.hwnd();
                try {
                    if (!asyncDispatcher->dispatch([asyncDispatcher, cookie, targetHwnd, ytmSyncPreviewBusy, wave4Async] {
                        AtomicBoolResetGuard reset{ytmSyncPreviewBusy};
                        if (wave4Async->shuttingDown.load(std::memory_order_acquire)) return;
                        auto completion = std::make_unique<YtmSyncPreviewCompletion>();
                        try {
                            auto remote = ot::core::fetchRemoteYtmLibrary(cookie);
                            completion->ok = remote.ok;
                            completion->error = std::move(remote.error);
                            completion->liked = std::move(remote.liked);
                            completion->playlists = std::move(remote.playlists);
                        } catch (const std::exception& ex) {
                            completion->ok = false;
                            completion->error = ex.what();
                        }
                        if (!wave4Async->shuttingDown.load(std::memory_order_acquire) &&
                            asyncDispatcher->postCompletion(kYtmSyncPreviewLoadedMessage, std::move(completion))) {
                            reset.active = false;
                        }
                    })) throw std::runtime_error("Background dispatcher unavailable.");
                } catch (const std::exception& ex) {
                    ytmSyncPreviewBusy->store(false, std::memory_order_release);
                    state.ytmPreviewSummary = L"YTM preview failed to start: " + ot::core::toWide(ex.what());
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, state.ytmPreviewSummary, ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestYtmApplySync) {
            state.requestYtmApplySync = false;
            ensureWave2dStoresLoaded();
            if (!hasPendingYtmSyncPreview) {
                state.ytmSyncStatus = L"Run Preview YTM likes & playlists sync first.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.ytmSyncStatus, ot::core::nowUnixMs());
            } else {
                int addedLikes = 0;
                int addedPlaylists = 0;
                int addedPlTracks = 0;
                for (const auto& t : pendingYtmSyncPreview.likedToImport) {
                    if (t.videoId.empty()) continue;
                    ot::core::LikedTrack lt;
                    lt.id = "yt:" + t.videoId;
                    lt.videoId = t.videoId;
                    lt.title = t.title;
                    lt.artist = t.artist;
                    lt.album = t.album;
                    lt.durationMs = t.durationMs;
                    lt.addedAtUnix = ot::core::nowUnixSeconds();
                    if (!likedTracks.isLiked(lt)) {
                        likedTracks.toggle(std::move(lt));
                        ++addedLikes;
                    }
                    ytmSyncLedger.markLiked(t.videoId);
                }
                if (addedLikes > 0) {
                    likedTracks.save(appPaths.likedTracks);
                    refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
                }
                if (localPlaylists.ready()) {
                    for (const auto& pl : pendingYtmSyncPreview.playlistsToImport) {
                        if (!pl.selected || pl.tracks.empty()) continue;
                        std::vector<nlohmann::json> items;
                        items.reserve(pl.tracks.size());
                        for (const auto& t : pl.tracks) {
                            if (t.videoId.empty()) continue;
                            items.push_back({
                                {"id", "yt:" + t.videoId},
                                {"videoId", t.videoId},
                                {"title", t.title},
                                {"artist", t.artist},
                                {"album", t.album},
                                {"durationMs", t.durationMs},
                            });
                            ytmSyncLedger.markPlaylistTrack(pl.playlistId, t.videoId);
                        }
                        if (!items.empty() && localPlaylists.create(pl.title, items)) {
                            ++addedPlaylists;
                            addedPlTracks += static_cast<int>(items.size());
                        }
                    }
                    if (addedPlaylists > 0) {
                        localPlaylists.save();
                        refreshLocalPlaylistRows(state, localPlaylists);
                    }
                }
                ytmSyncLedger.save();
                hasPendingYtmSyncPreview = false;
                pendingYtmSyncPreview = {};
                state.ytmSyncStatus = L"Imported " + std::to_wstring(addedLikes) + L" like(s) and " +
                                      std::to_wstring(addedPlaylists) + L" playlist(s) (" +
                                      std::to_wstring(addedPlTracks) + L" tracks).";
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, state.ytmSyncStatus, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestRunMaxCheck) {
            state.requestRunMaxCheck = false;
            ensureWave2dStoresLoaded();
            const std::string cookie = ot::core::toUtf8(state.ytmCookieInput);
            const bool valid = ot::core::isValidYouTubePremiumCookie(cookie);
            state.maxCheckStatus = valid
                ? L"Max 256 kbps cookie verified (AAC itag 141 / Opus itag 774 eligible)."
                : L"No valid YouTube Premium cookie detected (falling back to 160 kbps Opus).";
            handled = true;
        }
        if (state.requestDiscordSettingsChange) {
            state.requestDiscordSettingsChange = false;
            ensureWave2dStoresLoaded();
            const std::string appId = ot::core::toUtf8(state.discordAppIdInput);
            if (!appId.empty() && !ot::core::isValidDiscordAppId(appId)) {
                state.discordStatus = L"Invalid Discord App ID (must be 17-20 digits).";
            } else {
                settings.set("discordEnabled", state.discordEnabled);
                settings.set("discordAppId", appId);
                if (!appId.empty()) discordRpc->setAppId(appId);
                discordRpc->setEnabled(state.discordEnabled);
                if (!state.discordEnabled || state.privateSessionActive) {
                    discordRpc->clearPresence();
                } else {
                    lastDiscordTrackKey.clear();
                    syncShellIntegrations(false);
                }
                state.discordStatus = state.privateSessionActive
                    ? L"Discord RPC paused (Private Session)"
                    : (state.discordEnabled ? L"Discord Rich Presence enabled" : L"Discord Rich Presence off");
            }
            handled = true;
        }
        if (state.requestSaveCustomTheme || state.requestExportCustomTheme || state.requestImportCustomTheme) {
            ensureWave2dStoresLoaded();
            ot::core::CustomThemeSpec spec;
            spec.id = "custom-1";
            spec.name = state.customThemeName.empty() ? "Custom Theme" : ot::core::toUtf8(state.customThemeName);
            const auto pBg = ot::core::parseHexRgb(ot::core::toUtf8(state.customThemeBg));
            const auto pSurf = ot::core::parseHexRgb(ot::core::toUtf8(state.customThemeSurface));
            const auto pText = ot::core::parseHexRgb(ot::core::toUtf8(state.customThemeText));
            const auto pMuted = ot::core::parseHexRgb(ot::core::toUtf8(state.customThemeMuted));
            const auto pAcc = ot::core::parseHexRgb(ot::core::toUtf8(state.customThemeAccent));
            const bool validHex = pBg && pSurf && pText && pMuted && pAcc;
            if (pBg) spec.bgBase = *pBg;
            if (pSurf) spec.bgRaised = *pSurf;
            if (pText) spec.fgPrimary = *pText;
            if (pMuted) spec.fgSecondary = *pMuted;
            if (pAcc) spec.accent = *pAcc;
            spec.isLight = ot::core::wcagRelativeLuminance(spec.bgBase) > 0.4;
            if (state.requestSaveCustomTheme) {
                state.requestSaveCustomTheme = false;
                if (!validHex) {
                    state.customThemeStatus = L"Invalid hex color — use #RRGGBB for all 5 fields.";
                } else {
                    const auto report = ot::core::evaluateThemeContrast(spec);
                    state.customThemeContrastRatio = report.primaryOnBase;
                    state.customThemeContrastPasses = report.passesAaPrimary;
                    customThemeStore.upsert(spec);
                    customThemeStore.save();
                    state.customThemeActive = true;
                    settings.set("customThemeActive", true);
                    applyTheme();
                    state.customThemeStatus = report.passesAaPrimary
                        ? L"Custom theme applied & saved (WCAG AA pass)."
                        : L"Custom theme applied & saved (Warning: primary text contrast below 4.5:1).";
                }
            }
            if (state.requestExportCustomTheme) {
                state.requestExportCustomTheme = false;
                if (!validHex) {
                    state.customThemeStatus = L"Fix invalid hex colors before exporting.";
                } else {
                    const std::string exported = ot::core::serializeCustomThemeJson(spec);
                    const bool copied = ot::ui::clipboard::setText(window.hwnd(), ot::core::toWide(exported));
                    state.customThemeStatus = copied
                        ? (L"Copied custom theme JSON (" + std::to_wstring(exported.size()) + L" bytes) to clipboard.")
                        : L"Could not write custom theme JSON to clipboard.";
                }
            }
            if (state.requestImportCustomTheme) {
                state.requestImportCustomTheme = false;
                const std::wstring clip = ot::ui::clipboard::readText(window.hwnd(), 65536);
                std::string parseErr;
                const auto parsed = ot::core::parseCustomThemeJson(ot::core::toUtf8(clip), &parseErr);
                if (!parsed) {
                    state.customThemeStatus = parseErr.empty()
                        ? L"Clipboard does not contain valid 5-color theme JSON."
                        : ot::core::toWide(parseErr);
                } else {
                    ot::core::CustomThemeSpec imported = *parsed;
                    imported.id = "custom-1";
                    imported.isLight = ot::core::wcagRelativeLuminance(imported.bgBase) > 0.4;
                    state.customThemeName = ot::core::toWide(imported.name);
                    state.customThemeBg = ot::core::toWide(ot::core::formatHexRgb(imported.bgBase));
                    state.customThemeSurface = ot::core::toWide(ot::core::formatHexRgb(imported.bgRaised));
                    state.customThemeText = ot::core::toWide(ot::core::formatHexRgb(imported.fgPrimary));
                    state.customThemeMuted = ot::core::toWide(ot::core::formatHexRgb(imported.fgSecondary));
                    state.customThemeAccent = ot::core::toWide(ot::core::formatHexRgb(imported.accent));
                    const auto report = ot::core::evaluateThemeContrast(imported);
                    state.customThemeContrastRatio = report.primaryOnBase;
                    state.customThemeContrastPasses = report.passesAaPrimary;
                    customThemeStore.upsert(imported);
                    customThemeStore.save();
                    state.customThemeActive = true;
                    settings.set("customThemeActive", true);
                    applyTheme();
                    state.customThemeStatus = L"Imported & applied custom theme: " + ot::core::toWide(imported.name);
                }
            }
            handled = true;
        }
        if (state.requestLanguageChange) {
            state.requestLanguageChange = false;
            settings.set("language", state.languageCode);
            settings.markDirty();
            loadI18n(ot::core::I18n::get(), assetsOverride, state.languageCode);
            state.languageRestartRequired = false;
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              ot::core::trW(L"Language updated."),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestShortcutRebindCycle || state.requestShortcutToggleGlobal || state.requestShortcutResetAll) {
            if (state.requestShortcutResetAll) {
                state.requestShortcutResetAll = false;
                ot::app::shortcuts::Overrides overrides = ot::app::commands::overrides();
                ot::app::shortcuts::resetAll(overrides);
                ot::app::commands::setOverrides(overrides);
                ot::app::commands::saveOverridesToSettings(settings, overrides);
                ot::app::commands::applyGlobalHotkeys();
                state.shortcutOverrides = overrides;
                state.shortcutRebindCapturing = false;
                state.shortcutRebindStatus = L"All keyboard shortcuts reset to defaults.";
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, state.shortcutRebindStatus, ot::core::nowUnixMs());
            } else if (state.requestShortcutToggleGlobal) {
                state.requestShortcutToggleGlobal = false;
                state.shortcutRebindCapturing = false;
                ot::app::commands::applyGlobalHotkeys();
                const auto cur = ot::app::shortcuts::binding(
                    ot::app::commands::overrides(), state.shortcutRebindActionId, state.shortcutRebindGlobal);
                state.shortcutRebindStatus =
                    (state.shortcutRebindGlobal ? L"Scope: Global hotkey · " : L"Scope: In-app shortcut · ") +
                    ot::core::toWide(state.shortcutRebindActionId) + L" (" +
                    (cur.empty() ? L"Unbound" : ot::app::shortcuts::display(cur)) + L")";
            } else if (state.requestShortcutRebindCycle) {
                state.requestShortcutRebindCycle = false;
                state.shortcutRebindCapturing = false;
                const auto table = ot::app::shortcuts::actions();
                if (!table.empty()) {
                    std::size_t idx = 0;
                    for (std::size_t i = 0; i < table.size(); ++i) {
                        if (state.shortcutRebindActionId == table[i].id) { idx = (i + 1) % table.size(); break; }
                    }
                    state.shortcutRebindActionId = table[idx].id;
                    const auto cur = ot::app::shortcuts::binding(
                        ot::app::commands::overrides(), state.shortcutRebindActionId, state.shortcutRebindGlobal);
                    state.shortcutRebindStatus = L"Selected " + ot::core::toWide(state.shortcutRebindActionId) +
                                                 L" (" + (cur.empty() ? L"Unbound" : ot::app::shortcuts::display(cur)) + L")";
                }
            }
            handled = true;
        }
        if (state.requestBlendPreviewPrivacy) {
            state.requestBlendPreviewPrivacy = false;
            ensureWave2bStoresLoaded(history.entries());
            state.blendPrivacyPreviewOpen = true;
            state.blendPrivacyTopTracks.clear();
            state.blendPrivacyTopArtists.clear();
            std::unordered_map<std::string, std::pair<std::string, int>> trackCounts;
            std::unordered_map<std::string, std::pair<std::string, int>> artistCounts;
            for (const auto& h : history.entries()) {
                if (!h.trackName.empty()) {
                    const std::string label = h.artistName.empty() ? h.trackName : (h.trackName + " — " + h.artistName);
                    const std::string key = ot::core::TasteModel::foldKey(label);
                    auto& slot = trackCounts[key];
                    if (slot.first.empty()) slot.first = label;
                    ++slot.second;
                }
                if (!h.artistName.empty()) {
                    const std::string key = ot::core::TasteModel::foldKey(h.artistName);
                    auto& slot = artistCounts[key];
                    if (slot.first.empty()) slot.first = h.artistName;
                    ++slot.second;
                }
            }
            std::vector<std::pair<std::string, int>> topT, topA;
            for (const auto& [k, v] : trackCounts) topT.push_back(v);
            for (const auto& [k, v] : artistCounts) topA.push_back(v);
            std::sort(topT.begin(), topT.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::sort(topA.begin(), topA.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            for (std::size_t i = 0; i < topT.size() && i < 5; ++i)
                state.blendPrivacyTopTracks.push_back(ot::core::toWide(topT[i].first));
            for (std::size_t i = 0; i < topA.size() && i < 5; ++i)
                state.blendPrivacyTopArtists.push_back(ot::core::toWide(topA[i].first));
            if (state.blendPrivacyTopArtists.empty()) {
                for (const auto& a : tasteModel.topArtists(5))
                    state.blendPrivacyTopArtists.push_back(ot::core::toWide(a));
            }
            state.blendPrivacyPreviewNote = (state.blendPrivacyTopTracks.empty() && state.blendPrivacyTopArtists.empty())
                ? L"No listening history yet — play some tracks first to populate your shared Blend taste summary."
                : L"Only your top tracks and top artists above will be shared. Private listening history and playlists are never sent.";
            handled = true;
        }
        if (state.requestBlendConfirmConsent) {
            state.requestBlendConfirmConsent = false;
            state.blendPrivacyPreviewOpen = false;
            state.requestBlendCreate = true;
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              ot::core::trW(L"Consent confirmed — creating Blend invite…"),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestToggleRemoteWebPlayer) {
            state.requestToggleRemoteWebPlayer = false;
            settings.set("remoteWebPlayerEnabled", state.remoteWebPlayerEnabled);
            if (remoteController) remoteController->publishPlayback(state, queueStore);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              state.remoteWebPlayerEnabled
                                  ? ot::core::trW(L"Play in this browser mode enabled for paired Phone Remote.")
                                  : ot::core::trW(L"Phone Remote returned to remote-control mode."),
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestMenuBlockTrack) {
            state.requestMenuBlockTrack = false;
            const auto& tr = state.requestMenuTrack;
            blacklistStore.blockTrack({tr.id, ot::core::toUtf8(tr.title), ot::core::toUtf8(tr.artist),
                                       static_cast<int>(tr.durationMs), 0});
            blacklistStore.save(blacklistPath);
            tasteModel.record(ot::core::toUtf8(tr.title), ot::core::toUtf8(tr.artist),
                              ot::core::TasteOutcome::Block);
            tasteModel.save(tastePath);
            syncBlacklistUi();
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Blocked track: " + tr.title, ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestMenuBlockArtist || state.requestArtistBlock) {
            const bool fromArtistPage = state.requestArtistBlock;
            state.requestMenuBlockArtist = false;
            state.requestArtistBlock = false;
            const std::string aid = fromArtistPage ? state.artistId : std::string{};
            const std::wstring aName = fromArtistPage ? state.artistName : state.requestMenuTrack.artist;
            if (!aName.empty()) {
                blacklistStore.blockArtist({aid, ot::core::toUtf8(aName), {}, 0, 0});
                blacklistStore.save(blacklistPath);
                syncBlacklistUi();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Blocked artist: " + aName, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestMenuSnoozeTrack) {
            state.requestMenuSnoozeTrack = false;
            const auto& tr = state.requestMenuTrack;
            ot::core::SnoozeEntry se;
            se.id = tr.id;
            se.name = ot::core::toUtf8(tr.title);
            se.artistLine = ot::core::toUtf8(tr.artist);
            se.firstArtist = se.artistLine;
            se.durationMs = static_cast<int>(tr.durationMs);
            snoozeStore.snooze(std::move(se), 30);
            snoozeStore.save();
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              L"Snoozed for 30 days: " + tr.title, ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestRemoveBlacklistTrack) {
            state.requestRemoveBlacklistTrack = false;
            blacklistStore.removeTrack(state.requestRemoveBlacklistId, ot::core::toUtf8(state.requestRemoveBlacklistName));
            blacklistStore.save(blacklistPath);
            syncBlacklistUi();
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Removed track from blacklist."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestRemoveBlacklistArtist) {
            state.requestRemoveBlacklistArtist = false;
            blacklistStore.removeArtist(state.requestRemoveBlacklistId, ot::core::toUtf8(state.requestRemoveBlacklistName));
            blacklistStore.save(blacklistPath);
            syncBlacklistUi();
            ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Removed artist from blacklist."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestToggleEnhancePlaylist) {
            state.requestToggleEnhancePlaylist = false;
            const std::string pid = state.selectedPlaylistId;
            if (!pid.empty()) {
                auto it = std::find(state.enhancedPlaylistIds.begin(), state.enhancedPlaylistIds.end(), pid);
                const bool on = (it == state.enhancedPlaylistIds.end());
                if (on) {
                    state.enhancedPlaylistIds.push_back(pid);
                    settings.set("enhancedCollections", state.enhancedPlaylistIds);
                    int addedRecs = 0;
                    if (localPlaylists.ready()) {
                        ensureWave2bStoresLoaded(history.entries());
                        std::unordered_set<std::string> existingIds;
                        auto plIt = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                            [&](const auto& pl) { return pl.id == pid; });
                        if (plIt != state.localPlaylists.end()) {
                            for (const auto& t : plIt->tracks) existingIds.insert(t.id);
                        }
                        std::vector<std::pair<float, nlohmann::json>> scored;
                        auto scorePool = [&](const std::string& tid, const std::wstring& title,
                                             const std::wstring& artist, const std::wstring& album,
                                             int64_t durMs, bool isLiked) {
                            if (tid.empty() || existingIds.count(tid)) return;
                            const std::string tU = ot::core::toUtf8(title);
                            const std::string aU = ot::core::toUtf8(artist);
                            if (!blacklistStore.empty() &&
                                blacklistStore.isBlocked(tid, tU, "", aU, static_cast<int>(durMs))) return;
                            const auto sc = tasteModel.scoreCandidate(tU, aU, -1, ot::core::nowUnixSeconds(), isLiked);
                            nlohmann::json item = {
                                {"id", tid}, {"title", tU}, {"artist", aU},
                                {"album", ot::core::toUtf8(album)}, {"durationMs", durMs}
                            };
                            if (tid.rfind("yt:", 0) == 0) item["videoId"] = tid.substr(3);
                            scored.emplace_back(sc.score, std::move(item));
                            existingIds.insert(tid);
                        };
                        for (const auto& d : state.daylistTracks)
                            scorePool(d.id, d.title, d.artist, d.album, d.durationMs, false);
                        for (const auto& l : state.likedTracks)
                            scorePool(l.id, l.title, l.artist, l.album, l.durationMs, true);
                        std::sort(scored.begin(), scored.end(),
                                  [](const auto& a, const auto& b) { return a.first > b.first; });
                        std::vector<nlohmann::json> toAdd;
                        for (std::size_t i = 0; i < scored.size() && i < 5; ++i)
                            toAdd.push_back(std::move(scored[i].second));
                        if (!toAdd.empty() && localPlaylists.addTracks(pid, toAdd)) {
                            localPlaylists.save();
                            refreshLocalPlaylistRows(state, localPlaylists);
                            addedRecs = static_cast<int>(toAdd.size());
                        }
                    }
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      addedRecs > 0
                                          ? (L"Enhanced playlist — added " + std::to_wstring(addedRecs) + L" recommended track(s).")
                                          : ot::core::trW(L"Playlist Enhance enabled (no new local recommendations available yet)."),
                                      ot::core::nowUnixMs());
                } else {
                    state.enhancedPlaylistIds.erase(it);
                    settings.set("enhancedCollections", state.enhancedPlaylistIds);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                      ot::core::trW(L"Playlist Enhance disabled."), ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestRemovePlaylistDuplicates) {
            state.requestRemovePlaylistDuplicates = false;
            const std::string pid = state.selectedPlaylistId;
            if (!pid.empty() && state.playlistStoreReady) {
                const std::size_t removed = localPlaylists.removeDuplicates(pid);
                if (removed > 0) {
                    refreshLocalPlaylistRows(state, localPlaylists);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Removed " + std::to_wstring(removed) + L" duplicate track(s).",
                                      ot::core::nowUnixMs());
                } else {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                      ot::core::trW(L"No duplicate tracks found in this playlist."),
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestOpenSmartReorder) {
            state.requestOpenSmartReorder = false;
            auto it = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                   [&](const auto& pl) { return pl.id == state.selectedPlaylistId; });
            if (it != state.localPlaylists.end() && it->tracks.size() >= 3) {
                std::vector<ot::core::ReorderCandidate> cands;
                cands.reserve(it->tracks.size());
                std::size_t analyzedCount = 0;
                for (std::size_t i = 0; i < it->tracks.size(); ++i) {
                    const auto& t = it->tracks[i];
                    double bpm = 0.0;
                    double energy = 0.5;
                    int keyNum = 0;
                    if (const auto b = ot::audio::readBpmEntry(appPaths.bpmStore, t.id)) {
                        bpm = b->bpm;
                        if (bpm > 0.0) {
                            ++analyzedCount;
                            energy = std::clamp((bpm - 60.0) / 120.0, 0.15, 0.95);
                        }
                        if (!b->camelot.empty()) {
                            int parsed = 0;
                            for (char ch : b->camelot) {
                                if (ch >= '0' && ch <= '9') parsed = parsed * 10 + (ch - '0');
                                else break;
                            }
                            if (parsed >= 1 && parsed <= 12) keyNum = parsed;
                        }
                    }
                    cands.push_back({t.id, ot::core::toUtf8(t.title), ot::core::toUtf8(t.artist),
                                     bpm, energy, keyNum});
                }
                const auto preview = ot::core::computeSmartReorderPreview(cands);
                state.smartReorderSummary = preview.summary;
                if (analyzedCount < it->tracks.size()) {
                    state.smartReorderSummary += L" (" + std::to_wstring(analyzedCount) + L"/" +
                                                 std::to_wstring(it->tracks.size()) +
                                                 L" analyzed — run Analyse Now for BPM/key flow)";
                }
                state.smartReorderProposedOrder = preview.proposedOrder;
                state.smartReorderBefore.clear();
                state.smartReorderAfter.clear();
                for (std::size_t i = 0; i < it->tracks.size(); ++i)
                    state.smartReorderBefore.push_back(it->tracks[i].title + L" \u2014 " + it->tracks[i].artist);
                for (std::size_t idx : preview.proposedOrder)
                    if (idx < it->tracks.size())
                        state.smartReorderAfter.push_back(it->tracks[idx].title + L" \u2014 " + it->tracks[idx].artist);
                state.smartReorderPreviewOpen = true;
            }
            handled = true;
        }
        if (state.requestApplySmartReorder) {
            state.requestApplySmartReorder = false;
            auto it = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                   [&](const auto& pl) { return pl.id == state.selectedPlaylistId; });
            if (it != state.localPlaylists.end() &&
                state.smartReorderProposedOrder.size() == it->tracks.size()) {
                state.smartReorderUndoBackup = it->tracks;
                state.smartReorderUndoPlaylistId = it->id;
                std::vector<ot::ui::PlaylistTrackRowState> next;
                next.reserve(it->tracks.size());
                for (std::size_t idx : state.smartReorderProposedOrder) {
                    if (idx < it->tracks.size()) next.push_back(it->tracks[idx]);
                }
                it->tracks = std::move(next);
                localPlaylists.reorderTracks(it->id, state.smartReorderProposedOrder);
                localPlaylists.save();
                state.smartReorderPreviewOpen = false;
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  ot::core::trW(L"Smart reorder applied — Undo available."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestUndoSmartReorder) {
            state.requestUndoSmartReorder = false;
            auto it = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                   [&](const auto& pl) { return pl.id == state.smartReorderUndoPlaylistId; });
            if (it != state.localPlaylists.end() && !state.smartReorderUndoBackup.empty()) {
                std::vector<std::size_t> inverseOrder;
                if (state.smartReorderProposedOrder.size() == it->tracks.size()) {
                    inverseOrder.resize(it->tracks.size(), 0);
                    for (std::size_t newPos = 0; newPos < state.smartReorderProposedOrder.size(); ++newPos) {
                        const std::size_t origPos = state.smartReorderProposedOrder[newPos];
                        if (origPos < inverseOrder.size()) inverseOrder[origPos] = newPos;
                    }
                    localPlaylists.reorderTracks(it->id, inverseOrder);
                    localPlaylists.save();
                }
                it->tracks = std::move(state.smartReorderUndoBackup);
                state.smartReorderUndoBackup.clear();
                state.smartReorderUndoPlaylistId.clear();
                ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Restored previous track order."), ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestArtistStartRadio) {
            state.requestArtistStartRadio = false;
            if (!state.artistTopTracks.empty()) {
                const int firstOrder = static_cast<int>(queueStore.activeQueue().order.size());
                for (const auto& t : state.artistTopTracks) {
                    if (blacklistStore.isBlocked(t.id, ot::core::toUtf8(t.title), state.artistId,
                                                 ot::core::toUtf8(state.artistName), static_cast<int>(t.durationMs)))
                        continue;
                    ot::core::QueueItem qi;
                    qi.id = t.id.empty() && !t.videoId.empty() ? "yt:" + t.videoId : t.id;
                    qi.videoId = t.videoId;
                    qi.name = ot::core::toUtf8(t.title);
                    qi.artist = ot::core::toUtf8(state.artistName);
                    qi.album = ot::core::toUtf8(t.album);
                    qi.durationMs = static_cast<int>(t.durationMs);
                    queueStore.enqueue(std::move(qi));
                }
                queueStore.save(appPaths.queues);
                syncQueueUi(state, queueStore);
                playQueueOrderSlot(firstOrder, true);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  L"Started radio: " + state.artistName, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestArtistShare) {
            state.requestArtistShare = false;
            const std::wstring url = L"omnitune://artist/" + ot::core::toWide(state.artistId);
            ot::ui::clipboard::setText(window.hwnd(), url);
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Artist share link copied."), ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestArtistAppearsOn) {
            state.requestArtistAppearsOn = false;
            const HWND parent = window.hwnd();
            const std::string aid = state.artistId;
            const std::string qName = ot::core::toUtf8(state.artistName);
            if (!qName.empty() && parent) {
                asyncDispatcher->dispatch([asyncDispatcher, parent, aid, qName] {
                    auto completion = std::make_unique<ArtistAppearsOnCompletion>();
                    completion->artistId = aid;
                    try {
                        const auto res = ot::ytm::searchQuick(qName + " feat compilation", 8);
                        for (const auto& al : res.albums) {
                            ot::ui::ArtistReleaseUiState rel;
                            rel.id = al.id;
                            rel.title = ot::core::toWide(al.name);
                            rel.year = ot::core::toWide(al.firstReleaseDate.size() >= 4 ? al.firstReleaseDate.substr(0, 4) : "");
                            rel.cover = firstCatalogImageUrl(al.images);
                            if (!rel.title.empty()) completion->releases.push_back(std::move(rel));
                        }
                    } catch (const std::exception& ex) {
                        ot::core::Log::warn("Artist", std::string("appears-on search failed: ") + ex.what());
                    } catch (...) {
                        ot::core::Log::warn("Artist", "appears-on search failed: unknown error");
                    }
                    asyncDispatcher->postCompletion(kArtistAppearsOnLoadedMessage, std::move(completion));
                });
            } else {
                state.artistAppearsOnLoaded = true;
            }
            handled = true;
        }
        if (state.requestToggleSaveAlbum) {
            state.requestToggleSaveAlbum = false;
            if (!state.albumId.empty()) {
                auto it = std::find(state.savedAlbumIds.begin(), state.savedAlbumIds.end(), state.albumId);
                if (it == state.savedAlbumIds.end()) {
                    state.savedAlbumIds.push_back(state.albumId);
                    state.albumSaved = true;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Album saved to Library."), ot::core::nowUnixMs());
                } else {
                    state.savedAlbumIds.erase(it);
                    state.albumSaved = false;
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info, ot::core::trW(L"Album removed from Library."), ot::core::nowUnixMs());
                }
                if (!saveSavedAlbumsAtomic()) {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::trW(L"Could not save albums to disk."), ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        // Live debounced (~200ms) Search Autocomplete with stale-request generation guard (Wave 2B D2-10).
        if (state.route == ot::ui::Route::Search && state.searchFocused) {
            if (state.query != lastAutocompleteQuery) {
                lastAutocompleteQuery = state.query;
                state.searchAutocompleteIndex = -1;
                if (state.query.size() < 2) {
                    autocompleteGen.fetch_add(1);
                    state.searchAutocompleteItems.clear();
                    autocompleteDirtyAtMs = 0;
                } else {
                    autocompleteDirtyAtMs = ot::core::nowUnixMs();
                }
            } else if (autocompleteDirtyAtMs > 0 && ot::core::nowUnixMs() - autocompleteDirtyAtMs >= 200) {
                autocompleteDirtyAtMs = 0;
                const uint64_t gen = autocompleteGen.fetch_add(1) + 1;
                state.searchAutocompleteItems.clear();
                std::wstring qLower = state.query;
                std::transform(qLower.begin(), qLower.end(), qLower.begin(), ::towlower);
                auto tryAddLocal = [&](const std::wstring& cand) {
                    if (cand.empty() || state.searchAutocompleteItems.size() >= 4) return;
                    std::wstring low = cand;
                    std::transform(low.begin(), low.end(), low.begin(), ::towlower);
                    if (low.find(qLower) != std::wstring::npos &&
                        std::find(state.searchAutocompleteItems.begin(), state.searchAutocompleteItems.end(), cand) ==
                            state.searchAutocompleteItems.end()) {
                        state.searchAutocompleteItems.push_back(cand);
                    }
                };
                for (const auto& r : state.recentSearches) tryAddLocal(r.title);
                for (const auto& h : state.libraryHistory) { tryAddLocal(h.track); tryAddLocal(h.artist); }
                for (const auto& t : state.likedTracks) { tryAddLocal(t.title); tryAddLocal(t.artist); }
                const HWND parent = window.hwnd();
                const std::string qUtf8 = ot::core::toUtf8(state.query);
                if (parent && !qUtf8.empty()) {
                    asyncDispatcher->dispatch([asyncDispatcher, parent, gen, qUtf8] {
                        auto completion = std::make_unique<SearchAutocompleteCompletion>();
                        completion->gen = gen;
                        try {
                            const auto res = ot::ytm::searchQuick(qUtf8, 6);
                            for (const auto& t : res.tracks) {
                                if (!t.name.empty()) completion->items.push_back(ot::core::toWide(t.name));
                            }
                            for (const auto& a : res.artists) {
                                if (!a.name.empty()) completion->items.push_back(ot::core::toWide(a.name));
                            }
                        } catch (const std::exception& ex) {
                            ot::core::Log::warn("Search", std::string("autocomplete failed: ") + ex.what());
                        } catch (...) {
                            ot::core::Log::warn("Search", "autocomplete failed: unknown error");
                        }
                        asyncDispatcher->postCompletion(kSearchAutocompleteLoadedMessage, std::move(completion));
                    });
                }
            }
        }
        if (state.requestAddAlbumToPlaylist) {
            state.requestAddAlbumToPlaylist = false;
            if (localPlaylists.ready() && !state.albumTracks.empty()) {
                std::vector<nlohmann::json> items;
                for (const auto& t : state.albumTracks) {
                    items.push_back({{"id", t.id}, {"title", ot::core::toUtf8(t.title)},
                                     {"artist", ot::core::toUtf8(t.artist)}, {"album", ot::core::toUtf8(state.albumName)},
                                     {"durationMs", t.durationMs}});
                }
                const std::string pName = state.albumName.empty() ? "Saved Album" : ot::core::toUtf8(state.albumName);
                if (auto pid = localPlaylists.create(pName, items)) {
                    localPlaylists.save();
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      ot::core::trW(L"Added album to new playlist."), ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestExportPlaylist || state.requestMenuExportTrack) {
            const bool fromMenu = state.requestMenuExportTrack;
            state.requestExportPlaylist = false;
            state.requestMenuExportTrack = false;
            std::wstring exportName = L"OmniTune Playlist";
            std::vector<ot::core::playlistio::TrackRow> rows;
            auto pushTrack = [&](const std::string& id, const std::wstring& title, const std::wstring& artist,
                                 const std::wstring& album, int64_t dur, const std::wstring& localPath) {
                ot::core::playlistio::TrackRow r;
                r.id = id;
                r.title = ot::core::toUtf8(title);
                r.artist = ot::core::toUtf8(artist);
                r.album = ot::core::toUtf8(album);
                r.durationMs = dur;
                r.localPath = ot::core::toUtf8(localPath);
                if (id.starts_with("spotify:track:")) r.spotifyUri = id;
                else if (id.starts_with("yt:")) r.videoId = id.substr(3);
                rows.push_back(std::move(r));
            };
            if (fromMenu) {
                exportName = state.requestMenuTracks.size() == 1
                                 ? state.requestMenuTracks.front().title : L"Selected Tracks";
                for (const auto& t : state.requestMenuTracks)
                    pushTrack(t.id, t.title, t.artist, t.album, t.durationMs, t.localPath);
            } else if (state.requestExportSource == "liked") {
                exportName = L"Liked Songs";
                for (const auto& t : state.likedTracks)
                    pushTrack(t.id, t.title, t.artist, t.album, t.durationMs, t.localPath);
            } else if (state.requestExportSource == "album") {
                exportName = state.albumName.empty() ? L"Album" : state.albumName;
                for (const auto& t : state.albumTracks)
                    pushTrack(t.id, t.title, t.artist, state.albumName, t.durationMs, t.localPath);
            } else if (state.requestExportSource == "queue") {
                exportName = L"Queue";
                for (const auto& t : state.queueRows)
                    pushTrack(t.id, t.title, t.artist, L"", t.durationMs, t.localPath);
            } else {
                for (const auto& pl : state.localPlaylists) {
                    if (pl.id == state.selectedPlaylistId) {
                        exportName = pl.name;
                        for (const auto& t : pl.tracks)
                            pushTrack(t.id, t.title, t.artist, t.album, t.durationMs, t.localPath);
                        break;
                    }
                }
            }
            if (!rows.empty()) {
                fs::path dest;
                ot::core::playlistio::Format fmt = ot::core::playlistio::Format::M3U;
                if (choosePlaylistExportFile(window.hwnd(), exportName, dest, fmt)) {
                    std::string err;
                    if (ot::core::playlistio::writeFile(dest, fmt, ot::core::toUtf8(exportName), rows, &err)) {
                        ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                          L"Exported " + std::to_wstring(rows.size()) + L" tracks to " +
                                              dest.filename().wstring(), ot::core::nowUnixMs());
                    } else {
                        ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                                          L"Export failed: " + ot::core::toWide(err), ot::core::nowUnixMs());
                    }
                }
            }
            handled = true;
        }
        if (state.requestDownloadAlbumAll || state.requestDownloadPlaylistAll || state.requestDownloadLikedAll) {
            const bool isAlbum = state.requestDownloadAlbumAll;
            const bool isLiked = state.requestDownloadLikedAll;
            state.requestDownloadAlbumAll = false;
            state.requestDownloadPlaylistAll = false;
            state.requestDownloadLikedAll = false;
            if (downloadQueue) {
                std::vector<ot::audio::downloads::DownloadJobRequest> batch;
                auto addJob = [&](const std::string& id, const std::wstring& title, const std::wstring& artist,
                                  const std::wstring& album, int64_t dur, const std::wstring& localPath) {
                    if (!localPath.empty()) return;
                    ot::audio::downloads::DownloadJobRequest req;
                    if (id.starts_with("yt:")) req.videoId = id.substr(3);
                    else if (streamResolver) {
                        if (auto pin = streamResolver->pinnedMatchId(id)) req.videoId = *pin;
                    }
                    req.title = ot::core::toUtf8(title);
                    req.artistLine = ot::core::toUtf8(artist);
                    req.album = ot::core::toUtf8(album);
                    req.trackDurationMs = dur;
                    req.metadata.title = req.title;
                    if (!req.artistLine.empty()) req.metadata.artists.push_back(req.artistLine);
                    req.metadata.album = req.album;
                    batch.push_back(std::move(req));
                };
                if (isAlbum) {
                    for (const auto& t : state.albumTracks)
                        addJob(t.id, t.title, t.artist, state.albumName, t.durationMs, t.localPath);
                } else if (isLiked) {
                    for (const auto& t : state.likedTracks)
                        addJob(t.id, t.title, t.artist, t.album, t.durationMs, t.localPath);
                } else {
                    for (const auto& pl : state.localPlaylists) {
                        if (pl.id == state.selectedPlaylistId) {
                            for (const auto& t : pl.tracks)
                                addJob(t.id, t.title, t.artist, t.album, t.durationMs, t.localPath);
                            break;
                        }
                    }
                }
                const auto res = downloadQueue->enqueueBulk(std::move(batch), settings);
                std::wstring msg = L"Queued " + std::to_wstring(res.enqueued) + L" track(s) for offline download";
                if (res.skippedDuplicate > 0)
                    msg += L" (" + std::to_wstring(res.skippedDuplicate) + L" already queued/downloaded)";
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, msg, ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.requestDownloadTrack) {
            state.requestDownloadTrack = false;
            if (downloadQueue) {
                ot::audio::downloads::DownloadJobRequest req;
                req.videoId = state.requestDownloadVideoId;
                if (req.videoId.empty() && streamResolver && !state.requestDownloadTrackId.empty()) {
                    if (auto pin = streamResolver->pinnedMatchId(state.requestDownloadTrackId)) req.videoId = *pin;
                }
                req.title = ot::core::toUtf8(state.requestDownloadTitle);
                req.artistLine = ot::core::toUtf8(state.requestDownloadArtist);
                req.album = ot::core::toUtf8(state.requestDownloadAlbum);
                req.trackDurationMs = state.requestDownloadDurationMs;
                req.metadata.title = req.title;
                if (!req.artistLine.empty()) req.metadata.artists.push_back(req.artistLine);
                req.metadata.album = req.album;
                if (req.videoId.empty()) {
                    ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                      ot::core::trW(L"Play or pin a YouTube source for \"{}\" before downloading.",
                                                    {state.requestDownloadTitle}),
                                      ot::core::nowUnixMs());
                } else {
                    downloadQueue->enqueue(std::move(req), settings);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Added to Downloads: " + state.requestDownloadTitle, ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestRemoveDownload) {
            state.requestRemoveDownload = false;
            if (downloadQueue) {
                for (const auto& d : state.downloads) {
                    if (d.title == state.requestDownloadTitle) {
                        downloadQueue->removeRecord(d.id, /*deleteFile=*/true);
                        refreshDownloadRows(state, *downloadQueue);
                        ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                          L"Removed download: " + state.requestDownloadTitle, ot::core::nowUnixMs());
                        break;
                    }
                }
            }
            handled = true;
        }
        if (state.requestRevealDownload) {
            state.requestRevealDownload = false;
            std::wstring pathToReveal = state.requestDownloadLocalPath;
            if (pathToReveal.empty()) {
                for (const auto& d : state.downloads) {
                    if (d.title == state.requestDownloadTitle && !d.filePath.empty()) {
                        pathToReveal = d.filePath;
                        break;
                    }
                }
            }
            if (!pathToReveal.empty()) {
                if (LPITEMIDLIST pidl = ::ILCreateFromPathW(pathToReveal.c_str())) {
                    ::SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                    ::ILFree(pidl);
                }
            }
            handled = true;
        }
        if (state.requestDropTracksOnTarget) {
            state.requestDropTracksOnTarget = false;
            const std::string target = std::move(state.requestDropTargetId);
            const auto droppedRows = std::move(state.trackDragRows);
            state.trackDragRows.clear();
            if (!droppedRows.empty()) {
                if (target == "liked" && likedTracks.ready()) {
                    size_t added = 0;
                    for (const auto& t : droppedRows) {
                        ot::core::LikedTrack lt;
                        lt.id = t.id; lt.title = ot::core::toUtf8(t.title);
                        lt.artist = ot::core::toUtf8(t.artist); lt.album = ot::core::toUtf8(t.album);
                        lt.localPath = ot::core::toUtf8(t.localPath); lt.durationMs = t.durationMs;
                        lt.addedAtUnix = ot::core::nowUnixSeconds();
                        if (!likedTracks.isLiked(lt)) { likedTracks.toggle(std::move(lt)); ++added; }
                    }
                    if (added > 0) { likedTracks.save(appPaths.likedTracks); refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore); }
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Added " + std::to_wstring(added) + L" track(s) to Liked Songs.",
                                      ot::core::nowUnixMs());
                } else if (target == "queue") {
                    for (const auto& t : droppedRows) {
                        ot::core::QueueItem qi;
                        qi.id = t.id; qi.name = ot::core::toUtf8(t.title); qi.artist = ot::core::toUtf8(t.artist);
                        qi.album = ot::core::toUtf8(t.album); qi.localPath = ot::core::toUtf8(t.localPath);
                        qi.durationMs = static_cast<int>(t.durationMs);
                        queueStore.enqueue(std::move(qi));
                    }
                    queueStore.save(appPaths.queues);
                    syncQueueUi(state, queueStore);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Queued " + std::to_wstring(droppedRows.size()) + L" track(s).",
                                      ot::core::nowUnixMs());
                } else if (state.playlistStoreReady && !target.empty()) {
                    std::vector<nlohmann::json> items;
                    for (const auto& t : droppedRows) items.push_back(makePlaylistTrackJson(t));
                    if (localPlaylists.addTracks(target, items)) {
                        refreshLocalPlaylistRows(state, localPlaylists);
                        ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                          L"Added " + std::to_wstring(items.size()) + L" track(s) to playlist.",
                                          ot::core::nowUnixMs());
                    }
                }
            }
            handled = true;
        }
        // Full Track Context Menu dispatchers (D10-01)
        if (state.requestMenuPlayNext) {
            state.requestMenuPlayNext = false;
            const auto toQueueItem = [](const auto& t) {
                ot::core::QueueItem qi;
                qi.id = t.id; qi.name = ot::core::toUtf8(t.title); qi.artist = ot::core::toUtf8(t.artist);
                qi.album = ot::core::toUtf8(t.album); qi.localPath = ot::core::toUtf8(t.localPath);
                qi.durationMs = static_cast<int>(t.durationMs);
                return qi;
            };
            if (queueStore.activeQueue().currentOrderIndex >= 0) {
                for (auto it = state.requestMenuTracks.rbegin(); it != state.requestMenuTracks.rend(); ++it)
                    queueStore.playNext(toQueueItem(*it));
            } else {
                for (const auto& t : state.requestMenuTracks)
                    queueStore.enqueue(toQueueItem(t));
            }
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                              L"Added " + std::to_wstring(state.requestMenuTracks.size()) + L" track(s) up next.",
                              ot::core::nowUnixMs());
            handled = true;
        }
        if (state.requestMenuAddToQueue) {
            state.requestMenuAddToQueue = false;
            for (const auto& t : state.requestMenuTracks) {
                ot::core::QueueItem qi;
                qi.id = t.id; qi.name = ot::core::toUtf8(t.title); qi.artist = ot::core::toUtf8(t.artist);
                qi.album = ot::core::toUtf8(t.album); qi.localPath = ot::core::toUtf8(t.localPath);
                qi.durationMs = static_cast<int>(t.durationMs);
                queueStore.enqueue(std::move(qi));
            }
            queueStore.save(appPaths.queues);
            syncQueueUi(state, queueStore);
            handled = true;
        }
        if (state.requestMenuToggleLike) {
            state.requestMenuToggleLike = false;
            if (likedTracks.ready()) {
                ot::core::LikedTrack lt;
                lt.id = state.requestMenuTrack.id;
                lt.title = ot::core::toUtf8(state.requestMenuTrack.title);
                lt.artist = ot::core::toUtf8(state.requestMenuTrack.artist);
                lt.album = ot::core::toUtf8(state.requestMenuTrack.album);
                lt.localPath = ot::core::toUtf8(state.requestMenuTrack.localPath);
                lt.durationMs = state.requestMenuTrack.durationMs;
                lt.addedAtUnix = ot::core::nowUnixSeconds();
                const bool added = likedTracks.toggle(std::move(lt));
                likedTracks.save(appPaths.likedTracks);
                refreshLikedTrackRows(state, likedTracks, appPaths.bpmStore);
                ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                  added ? ot::core::trW(L"Saved to Liked Songs.") : ot::core::trW(L"Removed from Liked Songs."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (!state.requestMenuAddPlaylistId.empty()) {
            const std::string pid = std::move(state.requestMenuAddPlaylistId);
            state.requestMenuAddPlaylistId.clear();
            if (state.playlistStoreReady && !state.requestMenuTracks.empty()) {
                std::vector<nlohmann::json> items;
                for (const auto& t : state.requestMenuTracks) items.push_back(makePlaylistTrackJson(t));
                if (localPlaylists.addTracks(pid, items)) {
                    refreshLocalPlaylistRows(state, localPlaylists);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Added " + std::to_wstring(items.size()) + L" track(s) to playlist.",
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestMenuCreatePlaylistAndAdd) {
            state.requestMenuCreatePlaylistAndAdd = false;
            if (state.playlistStoreReady && !state.requestMenuTracks.empty()) {
                std::vector<nlohmann::json> items;
                for (const auto& t : state.requestMenuTracks) items.push_back(makePlaylistTrackJson(t));
                const std::string name = "Playlist " + std::to_string(state.localPlaylists.size() + 1);
                if (auto id = localPlaylists.create(name, items)) {
                    state.selectedPlaylistId = *id;
                    refreshLocalPlaylistRows(state, localPlaylists);
                    ot::ui::pushToast(state, ot::ui::ToastKind::Success,
                                      L"Created playlist and added " + std::to_wstring(items.size()) + L" track(s).",
                                      ot::core::nowUnixMs());
                }
            }
            handled = true;
        }
        if (state.requestMenuGoToArtist) {
            state.requestMenuGoToArtist = false;
            if (!state.requestMenuTrack.artist.empty()) {
                state.query = state.requestMenuTrack.artist;
                state.route = ot::ui::Route::Search;
                state.requestSearchRefresh = true;
            }
            handled = true;
        }
        if (state.requestMenuGoToAlbum) {
            state.requestMenuGoToAlbum = false;
            if (!state.requestMenuTrack.album.empty()) {
                state.query = state.requestMenuTrack.artist.empty()
                                  ? state.requestMenuTrack.album
                                  : (state.requestMenuTrack.artist + L" " + state.requestMenuTrack.album);
                state.route = ot::ui::Route::Search;
                state.requestSearchRefresh = true;
            }
            handled = true;
        }
        if (state.requestMenuStartRadio) {
            state.requestMenuStartRadio = false;
            if (!state.requestMenuTrack.title.empty()) {
                state.stationMixArtist = state.requestMenuTrack.artist;
                state.stationMixName = state.requestMenuTrack.title + L" Radio";
                state.route = ot::ui::Route::StationMix;
                state.requestStationMixGenerate = true;
            }
            handled = true;
        }
        if (state.requestMenuOpenMatchPicker) {
            state.requestMenuOpenMatchPicker = false;
            state.matchPickerTrackId = state.requestMenuTrack.id;
            state.matchPickerTrackTitle = state.requestMenuTrack.title;
            state.matchPickerTrackArtist = state.requestMenuTrack.artist;
            state.matchPickerTrackAlbum = state.requestMenuTrack.album;
            state.matchPickerTrackDurationMs = state.requestMenuTrack.durationMs;
            state.matchPickerQuery = state.requestMenuTrack.artist.empty()
                                         ? state.requestMenuTrack.title
                                         : (state.requestMenuTrack.artist + L" " + state.requestMenuTrack.title);
            state.matchPickerError.clear();
            if (streamResolver && !state.matchPickerTrackId.empty())
                state.matchPickerCurrentVideoId = streamResolver->pinnedMatchId(state.matchPickerTrackId).value_or("");
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::MatchPicker);
            if (!options.screenshot.empty()) {
                for (const auto& c : state.matchPickerChoices) {
                    const std::wstring url = L"https://i.ytimg.com/vi/" + ot::core::toWide(c.videoId) + L"/mqdefault.jpg";
                    ot::gfx::CoverImageCache::get().decodeNow(url, 64);
                }
            }
            state.requestMatchPickerSearch = true;
            handled = true;
        }
        if (state.requestMenuCopyLink) {
            state.requestMenuCopyLink = false;
            ot::core::playlistio::TrackRow tr;
            tr.id = state.requestMenuTrack.id;
            tr.title = ot::core::toUtf8(state.requestMenuTrack.title);
            tr.artist = ot::core::toUtf8(state.requestMenuTrack.artist);
            if (tr.id.starts_with("spotify:track:")) tr.spotifyUri = tr.id;
            else if (tr.id.starts_with("yt:")) tr.videoId = tr.id.substr(3);
            std::string url = ot::core::playlistio::trackUrl(tr);
            if (url.empty()) url = tr.artist + " - " + tr.title;
            const std::wstring wurl = ot::core::toWide(url);
            if (ot::ui::clipboard::setText(window.hwnd(), wurl)) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Track link copied to clipboard."),
                                  ot::core::nowUnixMs());
            }
            handled = true;
        }
        if (state.route == ot::ui::Route::NewReleases && !state.newReleasesLoading && !state.newReleasesLoaded)
            startNewReleasesFetch();
        if (state.route == ot::ui::Route::LocalFiles && !state.localFilesLoading && !state.localFilesLoaded)
            startLocalFilesScan();
        if (state.route != observedRoute) {
            const bool fromHistory = state.routeNavigatingFromHistory;
            if (!fromHistory) {
                state.routeBackStack.push_back(observedRoute);
                if (state.routeBackStack.size() > 64) state.routeBackStack.erase(state.routeBackStack.begin());
                state.routeForwardStack.clear();
            }
            state.routeNavigatingFromHistory = false;
            const bool explicitBack = state.routeTransitionDirectionExplicit && state.routeTransitionDirection < 0;
            const bool isForwardHistory = fromHistory && !explicitBack;
            using Navigation = ot::ui::PageScrollHistory::Navigation;
            const auto restore = pageScrollHistory.navigate(observedRoute, state.route,
                fromHistory ? (explicitBack ? Navigation::Back : Navigation::Forward) : Navigation::Push,
                previousPageOffset);
            if (restore) {
                const auto surface = ot::ui::pageScrollSurface(state, state.route);
                if (surface != ot::ui::ScrollSurface::Count) {
                    auto& scroll = state.scrolls[static_cast<std::size_t>(surface)];
                    scroll = {};
                    scroll.offset = scroll.targetOffset = *restore;
                    if (*restore > 0.0f) scroll.pendingRestore = *restore;
                }
            }
            if (!state.routeTransitionDirectionExplicit) state.routeTransitionDirection = 1;
            state.routeTransitionDirectionExplicit = false;
            state.animationTimeMs = animNowMs();
            state.routeTransitionStartedAtMs = state.reduceMotion ? 0 : state.animationTimeMs;
            const bool coverFlightEnteringTarget = !state.reduceMotion && state.coverFlightArmed &&
                !state.coverFlightReverse && state.route == state.coverFlightTargetRoute &&
                observedRoute != state.coverFlightTargetRoute;
            const bool coverFlightReturning = !state.reduceMotion && state.coverFlightArmed &&
                state.coverFlightReverse && observedRoute == state.coverFlightTargetRoute &&
                state.route != state.coverFlightTargetRoute;
            if (coverFlightEnteringTarget || coverFlightReturning) {
                state.coverFlightStartedAtMs = state.animationTimeMs;
            } else {
                state.coverFlightArmed = false;
                state.coverFlightReverse = false;
                state.coverFlightSource.clear();
                state.coverFlightStartedAtMs = 0;
            }
            if (!state.reduceMotion && routeStateBeforeInput && routeStateBeforeInput->route == observedRoute)
                routeTransitionFrom = std::move(routeStateBeforeInput);
            else
                routeTransitionFrom.reset();
            std::optional<ot::gfx::Rect> outgoingSlot;
            if (explicitBack && observedRoute == ot::ui::Route::Album) {
                outgoingSlot = ot::ui::albumCoverRectForWindow(state);
            }
            ot::ui::beginShellPageTransition(true, observedRoute, state.route, explicitBack, isForwardHistory, state,
                                             outgoingSlot);
            if (state.route == ot::ui::Route::Stats && ot::app::qa::fixtureRoot().empty()) refreshStatsGenres();
            observedRoute = state.route;
        } else {
            state.routeTransitionDirectionExplicit = false;
            if (state.coverFlightArmed && state.coverFlightStartedAtMs == 0) {
                if (!state.reduceMotion && routeStateBeforeInput) {
                    state.animationTimeMs = animNowMs();
                    state.routeTransitionStartedAtMs = state.animationTimeMs;
                    state.coverFlightStartedAtMs = state.animationTimeMs;
                    routeTransitionFrom = std::move(routeStateBeforeInput);
                    ot::ui::beginShellPageTransition(true, state.route, state.route, state.coverFlightReverse, false,
                                                     state);
                } else {
                    state.coverFlightArmed = false;
                    state.coverFlightReverse = false;
                    state.coverFlightSource.clear();
                    state.coverFlightStartedAtMs = 0;
                }
            }
        }
        syncRichLyricsForTrack();
        if (handled) {
            if (remoteController &&
                (state.route == ot::ui::Route::Playlists || state.route == ot::ui::Route::LikedSongs)) {
                remoteController->publishLibrary(likedTracks, localPlaylists);
            }
            syncShellIntegrations(false);
        }
        syncCoverBackdropTimer();
        syncDownloadRefreshTimer();
        ot::ui::syncShellWindow(uiWindow, state);
        if (uiWindow.hasPointerCapture()) {
            if (::GetCapture() != window.hwnd()) ::SetCapture(window.hwnd());
        } else if (::GetCapture() == window.hwnd()) {
            ::ReleaseCapture();
        }
        if (handled && miniPlayerWindow->hwnd()) ::InvalidateRect(miniPlayerWindow->hwnd(), nullptr, FALSE);
        return handled;
    });
    if (options.screenshot.empty() && !options.perf) {
        ot::winshell::setWindowIdentity(window.hwnd());
        ot::winshell::initWinShell();
        windowIcon = std::make_unique<ot::winshell::WindowIcon>(window.hwnd());
        windowIcon->apply(accentRgbFromState());

        thumbBar = std::make_unique<ot::winshell::ThumbBar>(window.hwnd());
        thumbBar->onCommand = [&](ot::winshell::Command cmd) {
            if (songNotifier) songNotifier->noteMediaControl();
            if (cmd == ot::winshell::Command::PlayPause) {
                state.requestTogglePlayback = true;
            } else if (cmd == ot::winshell::Command::Next) {
                advanceQueue(1);
            } else if (cmd == ot::winshell::Command::Previous) {
                advanceQueue(-1);
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
        };

        state.systemCaptionWidthDip = ot::core::computeSystemCaptionWidthDip(window.hwnd(), window.renderer().dpiScale());
        {
            const auto mig = ot::core::migrateLegacySpotifyArtifacts(ot::core::AppPaths::get().base, true);
            state.legacySpotifyCleanedFiles = mig.removedFiles;
            if (mig.removedFiles > 0) {
                ot::ui::pushToast(state, ot::ui::ToastKind::Info,
                                  L"Cleaned " + std::to_wstring(mig.removedFiles) + L" legacy Spotify cache file(s).",
                                  ot::core::nowUnixMs());
            }
        }
        tray = std::make_unique<ot::winshell::Tray>(!state.theme.light);
        tray->setMono(settings.flag("trayIconMono"));
        tray->onActivate = [&] { restoreMainWindow(); };
        tray->menuState = [&] {
            return ot::winshell::Tray::MenuState{state.playbackPlaying, state.playbackActive, state.privateSessionActive};
        };
        tray->onCommand = [&](ot::winshell::Tray::Command cmd) {
            using C = ot::winshell::Tray::Command;
            if (cmd == C::TogglePlay) {
                state.requestTogglePlayback = true;
            } else if (cmd == C::Next) {
                advanceQueue(1);
            } else if (cmd == C::Previous) {
                advanceQueue(-1);
            } else if (cmd == C::TogglePrivateSession) {
                state.requestTogglePrivateSession = true;
            } else if (cmd == C::MiniPlayer) {
                openMiniPlayer();
            } else if (cmd == C::Show) {
                restoreMainWindow();
            } else if (cmd == C::Quit) {
                allowRealClose = true;
                ::PostMessageW(window.hwnd(), WM_CLOSE, 0, 0);
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
        };

        smtc = std::make_unique<ot::winshell::Smtc>();
        smtc->init(window.hwnd(), kSmtcEventMessage);
        smtc->onButton = [&](ot::winshell::Smtc::Button b) {
            if (songNotifier) songNotifier->noteMediaControl();
            using B = ot::winshell::Smtc::Button;
            if ((b == B::Play || b == B::Pause) && state.playbackActive && playback) {
                playback->toggle();
                refreshPlaybackState(state, *playback, likedTracks);
            } else if (b == B::Stop && state.playbackActive && playback) {
                playback->stop();
                refreshPlaybackState(state, *playback, likedTracks);
            } else if (b == B::Next) {
                advanceQueue(1);
            } else if (b == B::Previous) {
                advanceQueue(-1);
            }
            syncShellIntegrations(false);
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
        };
        smtc->onSeek = [&](int64_t ms) {
            if (songNotifier) songNotifier->noteMediaControl();
            if (state.playbackActive && playback) {
                playback->seekMs(ms);
                refreshPlaybackState(state, *playback, likedTracks);
                syncShellIntegrations(false);
                ::InvalidateRect(window.hwnd(), nullptr, FALSE);
            }
        };

        songNotifier = std::make_unique<ot::winshell::SongNotifier>();
        songNotifier->init(window.hwnd(), kToastActionMessage);
        ::DragAcceptFiles(window.hwnd(), TRUE);
        songNotifier->setEnabled(settings.flag("songNotifications"));
        songNotifier->setFallbackBalloon([&](const std::wstring& t, const std::wstring& txt) {
            if (tray) tray->balloon(t, txt);
        });
        songNotifier->onAction = [&](ot::winshell::SongNotifier::Action act, const std::string& tid) {
            using A = ot::winshell::SongNotifier::Action;
            if (act == A::Next) {
                advanceQueue(1);
            } else if (act == A::Like && state.playbackActive &&
                       (tid.empty() || tid == state.currentTrackId || tid == state.currentTrackPath)) {
                state.requestToggleLike = true;
            } else if (act == A::Open) {
                restoreMainWindow();
            }
            ::InvalidateRect(window.hwnd(), nullptr, FALSE);
        };

        if (!options.benchUi) ot::app::commands::initGlobalHotkeys(window.hwnd());
        if (ot::app::qa::fixtureRoot().empty()) ot::app::commands::initSystemFeatures();
        if (const auto crashInfo = ot::core::CrashHandler::consumeUnreported()) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                              ot::core::trW(L"Recovered from an unexpected shutdown ({}). Check crashes folder for minidump.",
                                            {ot::core::toWide(*crashInfo)}),
                              ot::core::nowUnixMs(), 10'000);
        }
    }
    if (downloadQueue) {
        refreshDownloadRows(state, *downloadQueue);
        if (catalogSearch) refreshSearchResults(state, *catalogSearch, contentFilter);
        syncDownloadRefreshTimer();
        syncCoverBackdropTimer();
    }
    const bool suppressShowForTray = options.autostart && options.screenshot.empty() && !options.perf &&
                                     options.shellCommand == ot::winshell::Command::None &&
                                     options.route == ot::ui::Route::Home && settings.flag("startInTray") &&
                                     tray && tray->added();
    if (!suppressShowForTray) window.show();
    // Wave 2A (D1-17): Tag HWND with profile-scoped mutex name so secondary launches hand off via WM_COPYDATA.
    std::wstring instancePropName;
    if (window.hwnd()) {
        const wchar_t* envDir = _wgetenv(L"OMNITUNE_DATA_DIR");
        instancePropName = ot::core::SingleInstance::mutexNameForProfile(envDir ? std::wstring_view(envDir) : std::wstring_view{});
        ::SetPropW(window.hwnd(), instancePropName.c_str(), reinterpret_cast<HANDLE>(1));
    }
    // Wave 2A (D6-14): Lazy post-paint Windows AudioFocus WASAPI watcher (skipped during --perf / --screenshot / --bench-ui).
    std::unique_ptr<ot::audio::focus::Watcher> audioFocusWatcher;
    ot::audio::focus::Rules audioFocusRules;
    syncAudioFocusSettings();
    {
        std::lock_guard<std::mutex> lock(audioFocusSettings->mu);
        audioFocusRules.options.pauseOnLoss = audioFocusSettings->pauseOnLoss;
        audioFocusRules.options.resumeOnReturn = audioFocusSettings->resumeOnReturn;
        audioFocusRules.options.calls = audioFocusSettings->calls;
    }
    if (playback) {
        playback->setCrossfeed(ot::audio::crossfeedFromId(state.crossfeedPreset));
        playback->setAltSource(state.altSource, settings.text("altSourceInstance"), state.altSoundCloud);
    }
    if (options.screenshot.empty() && !options.perf && !options.benchUi && window.hwnd()) {
        const bool optOut = audioFocusRules.options.calls != ot::audio::focus::CallMode::Nothing;
        audioFocusWatcher = std::make_unique<ot::audio::focus::Watcher>(
            [audioFocusSettings, asyncDispatcher, &audioFocusRules, &playback](
                const ot::audio::focus::Watcher::Event& ev) {
                bool pauseOnLoss = true;
                bool resumeOnReturn = false;
                ot::audio::focus::CallMode calls = ot::audio::focus::CallMode::Nothing;
                std::wstring preferredDeviceId;
                {
                    std::lock_guard<std::mutex> lock(audioFocusSettings->mu);
                    pauseOnLoss = audioFocusSettings->pauseOnLoss;
                    resumeOnReturn = audioFocusSettings->resumeOnReturn;
                    calls = audioFocusSettings->calls;
                    preferredDeviceId = audioFocusSettings->outputDeviceId;
                }
                if (asyncDispatcher->isShuttingDown()) return;
                asyncDispatcher->postUi([asyncDispatcher, &audioFocusRules, &playback, ev,
                                         pauseOnLoss, resumeOnReturn, calls,
                                         preferredDeviceId = std::move(preferredDeviceId)] {
                    if (asyncDispatcher->isShuttingDown() || !playback) return;
                    audioFocusRules.options.pauseOnLoss = pauseOnLoss;
                    audioFocusRules.options.resumeOnReturn = resumeOnReturn;
                    audioFocusRules.options.calls = calls;
                    const auto snap = playback->snapshot();
                    const int64_t nowMs = ot::core::nowUnixMs();
                    using K = ot::audio::focus::Watcher::Event::Kind;
                    using A = ot::audio::focus::Action;
                    A action = A::None;
                    if (ev.kind == K::Init) {
                        audioFocusRules.init(ev.device, preferredDeviceId, ev.active);
                    } else if (ev.kind == K::DefaultChanged) {
                        action = audioFocusRules.defaultChanged(ev.device, snap.playing, snap.active && !snap.playing, nowMs);
                    } else if (ev.kind == K::StateChanged) {
                        action = audioFocusRules.deviceState(ev.device, ev.active, snap.playing, snap.active && !snap.playing, nowMs);
                    } else if (ev.kind == K::CallStarted) {
                        action = audioFocusRules.callStarted(snap.playing);
                    } else if (ev.kind == K::CallEnded) {
                        action = audioFocusRules.callEnded(snap.active && !snap.playing);
                    }
                    if (action == A::Pause) playback->pause();
                    else if (action == A::Resume && !snap.playing) playback->toggle();
                    else if (action == A::Duck) playback->setFadeOutGain(0.25f);
                    else if (action == A::Unduck) playback->setFadeOutGain(1.0f);
                });
            },
            state.outputDeviceId, optOut);
    }
    if (options.screenshot.empty() && !options.perf &&
        (state.requestSpotifyLogin || state.requestLoadProfile || !state.requestOpenArtistId.empty()))
        ::PostMessageW(window.hwnd(), kInitialLaunchRequestMessage, 0, 0);
    if (options.screenshot.empty() && !options.perf && !options.benchUi && state.updateCheckEnabled)
        ::SetTimer(window.hwnd(), kUpdateAutoCheckTimer, 20'000, nullptr);
    if (options.shellCommand != ot::winshell::Command::None && window.hwnd()) {
        ::PostMessageW(window.hwnd(), shellCommandMsg, static_cast<WPARAM>(options.shellCommand), 0);
    }

    if (const wchar_t* mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE"); mode && std::wstring_view(mode) == L"batch4") {
        using ot::ui::ShellOverlayId;
        if (options.route == ot::ui::Route::Settings && !options.openCard.empty()) {
            state.settingsExpandedCards = 0;
            ot::ui::scrollSettingsToCard(state, options.openCard);
        }
        if (options.openCard == "mini") openMiniPlayer();
        if (options.openCard == "fullscreen") ::ShowWindow(window.hwnd(), SW_MAXIMIZE);
        if (options.openCard == "shortcuts-sheet") ot::ui::openShellOverlay(state, ShellOverlayId::ShortcutSheet);
        if (options.openCard == "lyrics-full") ot::ui::openShellOverlay(state, ShellOverlayId::LyricsFullscreen);
        if (options.openCard == "cast") ot::ui::openShellOverlay(state, ShellOverlayId::CastPicker);
        if (options.openCard == "toast") ot::ui::Toasts::show(&uiWindow, L"Changes saved", ot::ui::ToastSeverity::Success);
        if (options.openCard == "focus-ring") uiWindow.moveFocus(true);
        if (options.openCard == "tooltip") {
            ot::ui::Widget* target = nullptr;
            int targetScore = std::numeric_limits<int>::min();
            std::function<void(ot::ui::Widget*)> findTooltip = [&](ot::ui::Widget* root) {
                if (!root) return;
                if (root->visible() && !root->tooltip().empty()) {
                    const auto bounds = root->toWindow(root->rect());
                    const auto& tip = root->tooltip();
                    int score = tip.find(L'.') == std::wstring::npos ? 100 : 0;
                    if (bounds.left > 240.0f) score += 40;
                    if (bounds.top > 180.0f && bounds.top < state.windowHeight - 200.0f) score += 30;
                    if (bounds.width() < 240.0f && bounds.height() < 80.0f) score += 20;
                    if (score > targetScore) { target = root; targetScore = score; }
                }
                for (const auto& child : root->children()) findTooltip(child.get());
            };
            uiWindow.runLayout();
            findTooltip(uiWindow.root());
            if (target) {
                const auto bounds = target->toWindow(target->rect());
                uiWindow.simulateHover({bounds.cx(), bounds.cy()});
                uiWindow.showTooltipFor(target);
            }
        }
        if (options.openCard == "skeleton") {
            std::function<ot::ui::TrackTable*(ot::ui::Widget*)> findTable = [&](ot::ui::Widget* root) -> ot::ui::TrackTable* {
                if (!root) return nullptr;
                if (auto* table = dynamic_cast<ot::ui::TrackTable*>(root)) return table;
                for (const auto& child : root->children())
                    if (auto* match = findTable(child.get())) return match;
                return nullptr;
            };
            uiWindow.runLayout();
            if (auto* table = findTable(uiWindow.root())) {
                table->setRows({});
                table->setLoadingRows(6);
            }
        }
        if (options.openCard == "tray-exit") {
            if (!tray || !tray->added() || !tray->onCommand) {
                std::fprintf(stderr, "Tray icon unavailable.\n");
                return 1;
            }
            std::printf("Tray icon registered; dispatching Quit.\n");
            tray->onCommand(ot::winshell::Tray::Command::Quit);
        }
        if (options.openCard.starts_with("dialog-")) {
            const bool destructive = options.openCard == "dialog-delete";
            const std::wstring title = options.openCard == "dialog-create" ? L"Create playlist"
                : options.openCard == "dialog-rename" ? L"Rename playlist"
                : destructive ? L"Delete playlist"
                : options.openCard == "dialog-add" ? L"Add to playlist"
                : options.openCard == "dialog-blend" ? L"Create Blend" : L"Connect account";
            ot::ui::Dialog::confirm(&uiWindow, title, destructive ? L"Delete this playlist? This cannot be undone."
                : L"Review your selection before continuing.", destructive ? L"Delete" : L"Continue", [] {}, destructive);
        }
        if (options.openCard.starts_with("menu-")) {
            uiWindow.runLayout();
            const auto postRightClick = [&](ot::gfx::Point point) {
                const float dpiScale = window.renderer().dpiScale() > 0.1f ? window.renderer().dpiScale() : 1.0f;
                const LPARAM packed = MAKELPARAM(static_cast<short>(std::lround(point.x * dpiScale)),
                                                 static_cast<short>(std::lround(point.y * dpiScale)));
                ::SendMessageW(window.hwnd(), WM_RBUTTONDOWN, 0, packed);
                ::SendMessageW(window.hwnd(), WM_RBUTTONUP, 0, packed);
            };
            bool openedMenu = false;
            if (options.openCard == "menu-track") {
                std::function<ot::ui::TrackTable*(ot::ui::Widget*)> findTable = [&](ot::ui::Widget* root) -> ot::ui::TrackTable* {
                    if (!root) return nullptr;
                    if (auto* table = dynamic_cast<ot::ui::TrackTable*>(root); table && table->model().size() > 0) return table;
                    for (const auto& child : root->children())
                        if (auto* match = findTable(child.get())) return match;
                    return nullptr;
                };
                if (auto* table = findTable(uiWindow.root())) {
                    const auto row = table->toWindow(table->rowRect(0));
                    const ot::gfx::Point point{row.left + row.width() * 0.42f, row.cy()};
                    uiWindow.mouseDown(point, ot::ui::MouseButton::Right);
                    uiWindow.mouseUp(point, ot::ui::MouseButton::Right);
                    openedMenu = uiWindow.overlayCount() > 0;
                }
            }
            if (options.openCard == "menu-card" || options.openCard == "menu-artist" ||
                options.openCard == "menu-playlist") {
                std::function<bool(ot::ui::Widget*)> openCardMenu = [&](ot::ui::Widget* root) -> bool {
                    if (!root) return false;
                    if (auto* view = dynamic_cast<ot::ui::LibraryView*>(root); view && view->count() > 0) {
                        const auto card = view->toWindow(view->cellRect(0));
                        const ot::gfx::Point point{card.left + card.width() * 0.5f, card.cy()};
                        uiWindow.mouseDown(point, ot::ui::MouseButton::Right);
                        uiWindow.mouseUp(point, ot::ui::MouseButton::Right);
                        return true;
                    }
                    if (auto* shelf = dynamic_cast<ot::ui::ShelfTrack*>(root)) {
                        const auto card = shelf->toWindow(shelf->cardRect(0));
                        const ot::gfx::Point point{card.left + card.width() * 0.5f, card.cy()};
                        uiWindow.mouseDown(point, ot::ui::MouseButton::Right);
                        uiWindow.mouseUp(point, ot::ui::MouseButton::Right);
                        return true;
                    }
                    for (const auto& child : root->children())
                        if (openCardMenu(child.get())) return true;
                    return false;
                };
                (void)openCardMenu(uiWindow.root());
                openedMenu = uiWindow.overlayCount() > 0;
            }
            if (options.openCard == "menu-sidebar-playlist") {
                const ot::ui::SidebarLayout sidebar(static_cast<float>(state.windowWidth), state.sidebarWidth,
                                                    state.sidebarCollapsed);
                std::vector<ot::ui::detail::ControlSlotDesc> controls;
                ot::ui::detail::collectSidebarControls(state, controls);
                for (const auto& control : controls) {
                    if (!control.focusKey.starts_with("sidebar-playlist-")) continue;
                    ot::gfx::Rect bounds = control.rect;
                    if (control.inSidebarScroll) {
                        bounds.top -= state.sidebarScrollOffset;
                        bounds.bottom -= state.sidebarScrollOffset;
                    }
                    if (bounds.top >= ot::ui::SidebarLayout::scrollViewport(sidebar.width,
                                                                            static_cast<float>(state.windowHeight)).top &&
                        bounds.bottom <= static_cast<float>(state.windowHeight)) {
                        postRightClick({bounds.cx(), bounds.cy()});
                        openedMenu = uiWindow.overlayCount() > 0;
                        break;
                    }
                }
            }
            if (options.openCard == "menu-queue") {
                const ot::ui::QueuePanelLayout layout(static_cast<float>(state.windowWidth),
                    static_cast<float>(state.windowHeight), state.route == ot::ui::Route::NowPlaying);
                const int first = ot::ui::detail::queueFirstUpcoming(state);
                if (first < static_cast<int>(state.queueRows.size())) {
                    const float offset = state.scrolls[ot::ui::detail::scrollIndexFor(ot::ui::ScrollSurface::Queue)].offset;
                    const auto row = layout.row(0, offset);
                    postRightClick({row.left + 20.0f, row.cy()});
                    openedMenu = uiWindow.overlayCount() > 0;
                }
            }
            if (!openedMenu) {
                std::vector<ot::ui::MenuItem> items;
                for (const auto* name : {L"Play next", L"Add to queue", L"Add to playlist", L"Remove"}) {
                    ot::ui::MenuItem item; item.label=name; item.destructive=std::wstring_view(name)==L"Remove";
                    items.push_back(std::move(item));
                }
                ot::ui::Menu::open(&uiWindow, {360, 220}, std::move(items));
            }
        }
    }
    if (remoteController) {
        remoteController->publishLibrary(likedTracks, localPlaylists);
        remoteController->publishPlayback(state, queueStore);
        remoteController->applySettings(state, options.screenshot.empty() && !options.perf && !options.benchUi && ot::app::qa::fixtureRoot().empty());
        if (options.openCard == "remote-qr") ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RemoteQr);
    }
    if (socialPodcastController && ot::app::qa::fixtureRoot().empty()) {
        socialPodcastController->initialize(state, options.screenshot.empty() && !options.perf && !options.benchUi);
        if (options.openCard == "cast") ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::CastPicker);
    }
    if (!options.screenshot.empty()) {
        if (options.openCard == "viz-bars" || options.openCard == "viz-ring" ||
            options.openCard == "viz-wave" || options.openCard == "viz-aurora") {
            state.visualizerMode = options.openCard.substr(4);
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.playbackDurationMs = 242'000;
            state.playbackPositionMs = 94'000;
            state.nowPlayingTitle = L"Midnight Brass (Live Session)";
            state.nowPlayingArtist = L"The Obsidian Quartet";
            state.coverAccentAvailable = true;
            state.coverAccent = ot::gfx::Color::rgb(0xC49A58, 1.0f);
            for (size_t i = 0; i < state.visualizerBands.size(); ++i) {
                const float f = static_cast<float>(i) / 63.0f;
                const float peak = std::exp(-((f - 0.16f) * (f - 0.16f)) / 0.03f) * 0.88f +
                                   std::exp(-((f - 0.45f) * (f - 0.45f)) / 0.05f) * 0.56f +
                                   std::exp(-((f - 0.78f) * (f - 0.78f)) / 0.04f) * 0.34f;
                state.visualizerBands[i] = std::clamp(peak * (0.72f + 0.28f * std::sin(static_cast<float>(i) * 1.4f)),
                                                      0.05f, 0.96f);
            }
            for (size_t i = 0; i < state.visualizerWave.size(); ++i) {
                const float u = static_cast<float>(i) / 255.0f;
                state.visualizerWave[i] = 0.45f * std::sin(u * 26.0f) + 0.22f * std::sin(u * 61.0f) +
                                          0.14f * std::cos(u * 13.0f);
            }
            state.visualizerBass = 0.74f;
            state.visualizerMid = 0.52f;
            state.visualizerTreble = 0.38f;
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::Visualizer);
        } else if (options.openCard == "wave1a-player") {
            state.sidebarCollapsed = true;
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.playbackDurationMs = 240'000;
            state.playbackPositionMs = 68'000;
            state.nowPlayingTitle = L"Nocturne in Aged Brass";
            state.nowPlayingArtist = L"OmniTune Reference Ensemble";
            state.musicSpeed = 1.25f;
            state.sleepTimerActive = true;
            state.sleepTimerLabel = L"14:52";
            state.autoMixActive = true;
            state.sponsorBlockSegments = {{20'000, 38'000, "music_offtopic"}, {180'000, 205'000, "sponsor"}};
        } else if (options.openCard == "wave1a-radio") {
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.playbackIsRadio = true;
            state.radioStationName = L"Jazz Groove FM";
            state.radioStreamTitle = L"Miles Davis - Blue in Green";
            state.nowPlayingTitle = L"Blue in Green";
            state.nowPlayingArtist = L"Miles Davis";
            state.sleepTimerActive = true;
            state.sleepTimerLabel = L"29:55";
        } else if (options.openCard == "wave1b-matchpicker") {
            state.matchPickerTrackId = "yt:dQw4w9WgXcQ";
            state.matchPickerTrackTitle = L"Midnight City";
            state.matchPickerTrackArtist = L"M83";
            state.matchPickerQuery = L"M83 Midnight City";
            state.matchPickerCurrentVideoId = "dX3k_QDnzHE";
            state.matchPickerChoices = {
                {"dX3k_QDnzHE", L"M83 'Midnight City' Official video", L"M83", L"4:04", 0.98, true},
                {"EDwb9jOVRtU", L"Midnight City (Audio)", L"M83 - Topic", L"4:03", 0.94, false},
                {"9aZFcosBTaQ", L"M83 - Midnight City (Live at Glastonbury)", L"BBC Music", L"4:18", 0.72, false},
                {"sD1eB2R3fK0", L"Midnight City (Slowed + Reverb)", L"Nocturne Edits", L"4:42", 0.54, false},
            };
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::MatchPicker);
            if (!options.screenshot.empty()) {
                for (const auto& c : state.matchPickerChoices) {
                    const std::wstring url = L"https://i.ytimg.com/vi/" + ot::core::toWide(c.videoId) + L"/mqdefault.jpg";
                    ot::gfx::CoverImageCache::get().decodeNow(url, 64);
                }
            }
        } else if (options.openCard == "wave1b-import") {
            state.importDialogTitle = L"Import Library & Playlists";
            state.importDialogSummary = L"All files are parsed safely in memory — nothing is uploaded.";
            state.importDialogDetail = L"Last import: Added 142 liked songs, 8 playlists (idempotent).";
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::ImportDialog);
        } else if (options.openCard == "wave1b-drag") {
            state.route = ot::ui::Route::LikedSongs;
            state.localPlaylists.clear();
            {
                ot::ui::LocalPlaylistRowState p1;
                p1.id = "pl-1"; p1.name = L"Late Night Brass"; p1.description = L"Curated ambient & jazz";
                p1.tracks.push_back({"yt:dX3k_QDnzHE", L"", L"Midnight City", L"M83", L"Hurry Up, We're Dreaming", 243000, L"", false});
                state.localPlaylists.push_back(std::move(p1));
                ot::ui::LocalPlaylistRowState p2;
                p2.id = "pl-2"; p2.name = L"Focus Sessions"; p2.description = L"Instrumental beats";
                state.localPlaylists.push_back(std::move(p2));
            }
            state.likedTracks.clear();
            {
                ot::ui::LikedTrackRowState l1;
                l1.id = "yt:dX3k_QDnzHE"; l1.title = L"Midnight City"; l1.artist = L"M83";
                l1.album = L"Hurry Up, We're Dreaming"; l1.durationMs = 243000; l1.bpm = 105.0; l1.camelotKey = L"5A";
                state.likedTracks.push_back(std::move(l1));
                ot::ui::LikedTrackRowState l2;
                l2.id = "yt:EDwb9jOVRtU"; l2.title = L"Naima"; l2.artist = L"John Coltrane";
                l2.album = L"Giant Steps"; l2.durationMs = 261000; l2.bpm = 72.0; l2.camelotKey = L"8A";
                state.likedTracks.push_back(std::move(l2));
            }
            state.trackDragActive = true;
            state.trackDragLabel = L"Midnight City";
            state.trackDragHoverTargetId = "pl-1";
            state.trackDragX = 165.0f;
            state.trackDragY = 390.0f;
        } else if (options.openCard == "wave1b-downloads") {
            state.route = ot::ui::Route::Downloads;
            state.downloads = {
                {1, L"Midnight City", L"Completed", L"Original opus • .lrc synced sidecar ready", 1.0f, false, true, L"C:\\Music\\M83\\Midnight City.opus"},
                {2, L"Blue in Green", L"Running", L"Fetching audio stream & synced lyrics…", 0.64f, true, false, L""},
                {3, L"So What", L"Queued", L"Waiting in bulk album queue (2/4)", 0.0f, true, false, L""},
            };
        } else if (options.openCard == "wave1b-contextmenu") {
            state.route = ot::ui::Route::LikedSongs;
            ot::ui::LocalPlaylistRowState p1;
            p1.id = "pl-1"; p1.name = L"Late Night Brass"; p1.description = L"Curated ambient & jazz";
            state.localPlaylists = {p1};
            ot::ui::LikedTrackRowState l1;
            l1.id = "yt:dX3k_QDnzHE"; l1.title = L"Midnight City"; l1.artist = L"M83";
            l1.album = L"Hurry Up, We're Dreaming"; l1.durationMs = 243000;
            ot::ui::LikedTrackRowState l2;
            l2.id = "yt:EDwb9jOVRtU"; l2.title = L"Naima"; l2.artist = L"John Coltrane";
            l2.album = L"Giant Steps"; l2.durationMs = 261000;
            state.likedTracks = {l1, l2};
            if (auto* hostWin = ot::ui::shellUiWindow(state)) {
                using ot::ui::MenuItem;
                std::vector<MenuItem> items;
                items.push_back({L"Play", "play", L"Enter", [] {}});
                items.push_back({L"Play next", "play", L"Shift+Enter", [] {}});
                items.push_back({L"Add to queue", "queue", {}, [] {}});
                items.push_back(MenuItem::sep());
                MenuItem likeIt{L"Remove from Liked Songs", "heart", L"L", [] {}};
                likeIt.checked = true;
                items.push_back(std::move(likeIt));
                MenuItem plSub{L"Add to playlist", "playlist", {}, {}, false, false, true, false, {},
                    []() -> std::vector<MenuItem> {
                        return {
                            {L"New playlist\u2026", "plus", {}, [] {}},
                            MenuItem::sep(),
                            {L"Late Night Brass", "playlist", L"1", [] {}},
                        };
                    }};
                items.push_back(std::move(plSub));
                items.push_back(MenuItem::sep());
                items.push_back({L"Go to artist", "artist", {}, [] {}});
                items.push_back({L"Go to album", "album", {}, [] {}});
                items.push_back({L"Track info & credits", "info", {}, [] {}});
                items.push_back({L"Start track radio", "radio", {}, [] {}});
                items.push_back({L"Change YouTube source", "swap-match", {}, [] {}});
                items.push_back(MenuItem::sep());
                items.push_back({L"Download offline", "download", {}, [] {}});
                items.push_back({L"Edit tags & cover\u2026", "edit", {}, [] {}});
                items.push_back({L"Copy track link", "link", {}, [] {}});
                items.push_back({L"Export track list\u2026", "share", {}, [] {}});
                ot::ui::Menu::open(hostWin, {490.0f, 300.0f}, std::move(items));
            }
        } else if (options.openCard == "wave1c-search-audiobooks") {
            state.route = ot::ui::Route::Search;
            state.searchFilter = ot::ui::SearchFilterMode::Audiobooks;
            state.query = L"sherlock";
            ot::ui::SearchResultRowState r1;
            r1.kind = "audiobook"; r1.browseId = "11";
            r1.title = L"The Adventures of Sherlock Holmes";
            r1.artist = L"Arthur Conan Doyle";
            r1.album = L"English";
            r1.durationMs = 33600000;
            ot::ui::SearchResultRowState r2;
            r2.kind = "audiobook"; r2.browseId = "52";
            r2.title = L"The Return of Sherlock Holmes";
            r2.artist = L"Arthur Conan Doyle";
            r2.album = L"English";
            r2.durationMs = 37200000;
            state.searchResults = {r1, r2};
        } else if (options.openCard == "wave1c-audiobooks") {
            state.route = ot::ui::Route::Audiobooks;
            state.audiobooksTab = ot::ui::ShellState::AudiobooksTab::Discover;
            state.audiobooksGenre = "Classics";
            state.audiobooksLoaded = true;
            state.audiobooksStatus = L"6 public-domain audiobooks from LibriVox";
            state.audiobookDiscover = {
                {"52", L"Pride and Prejudice", L"Jane Austen", L"English", L"", 40800000, 0.0, true},
                {"11", L"The Adventures of Sherlock Holmes", L"Arthur Conan Doyle", L"English", L"", 33600000, 0.32, true},
                {"64", L"Moby Dick", L"Herman Melville", L"English", L"", 84000000, 0.0, false},
                {"47", L"Frankenstein", L"Mary Shelley", L"English", L"", 29400000, 0.0, false},
                {"19", L"The Art of War", L"Sun Tzu", L"English", L"", 4800000, 0.78, true},
                {"98", L"Crime and Punishment", L"Fyodor Dostoevsky", L"English", L"", 72000000, 0.0, false},
            };
            state.audiobookSaved = {state.audiobookDiscover[0], state.audiobookDiscover[1], state.audiobookDiscover[4]};
        } else if (options.openCard == "wave1c-audiobook-detail") {
            state.route = ot::ui::Route::Audiobooks;
            state.selectedAudiobookId = "11";
            state.audiobookDetailTitle = L"The Adventures of Sherlock Holmes";
            state.audiobookDetailAuthor = L"Arthur Conan Doyle";
            state.audiobookDetailReaders = L"Ruth Golding, David Clarke, Kara Shallenberg";
            state.audiobookDetailLanguage = L"English";
            state.audiobookDetailYear = L"1892";
            state.audiobookDetailTotalMs = 33600000;
            state.audiobookDetailSaved = true;
            state.audiobookDetailResumeChapter = 2;
            state.audiobookDetailResumeMs = 420000;
            state.audiobookDetailDescription = L"Twelve classic detective mysteries following Sherlock Holmes and Dr. John Watson through Victorian London.";
            state.audiobookDetailChapters = {
                {1, L"A Scandal in Bohemia", "", 2740000, L"Ruth Golding", true, false},
                {2, L"The Red-Headed League", "", 3120000, L"David Clarke", true, false},
                {3, L"A Case of Identity", "", 2380000, L"Kara Shallenberg", false, true},
                {4, L"The Boscombe Valley Mystery", "", 3420000, L"Ruth Golding", false, false},
                {5, L"The Five Orange Pips", "", 2650000, L"David Clarke", false, false},
            };
        } else if (options.openCard == "wave1c-tageditor") {
            state.route = ot::ui::Route::LocalFiles;
            state.tagEditor.filePaths = {L"C:\\Music\\M83\\01 - Midnight City.flac"};
            state.tagEditor.batch = false;
            state.tagEditor.formatLabel = "FLAC";
            state.tagEditor.title = L"Midnight City";
            state.tagEditor.artist = L"M83";
            state.tagEditor.albumArtist = L"M83";
            state.tagEditor.album = L"Hurry Up, We're Dreaming";
            state.tagEditor.track = L"1";
            state.tagEditor.disc = L"1";
            state.tagEditor.year = L"2011";
            state.tagEditor.genre = L"Electronic";
            state.tagEditor.comment = L"24-bit vinyl rip";
            state.tagEditor.status = L"SHA-256 audio payload verification enabled.";
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::TagEditor);
        } else if (options.openCard == "wave1c-tageditor-batch") {
            state.route = ot::ui::Route::LocalFiles;
            state.tagEditor.filePaths = {L"Track 1.mp3", L"Track 2.mp3", L"Track 3.mp3"};
            state.tagEditor.batch = true;
            state.tagEditor.formatLabel = "BATCH";
            state.tagEditor.title = L"<keep existing>";
            state.tagEditor.artist = L"Miles Davis";
            state.tagEditor.albumArtist = L"Miles Davis";
            state.tagEditor.album = L"Kind of Blue";
            state.tagEditor.year = L"1959";
            state.tagEditor.genre = L"Modal Jazz";
            state.tagEditor.comment = L"<keep existing>";
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::TagEditor);
        } else if (options.openCard == "wave2a-catalog-menu") {
            state.privateSessionActive = true;
            state.privateSessionLabel = L"PRIVATE";
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.nowPlayingTitle = L"Midnight Brass";
            state.nowPlayingArtist = L"OmniTune Quartet";
            state.audioBadgeText = L"OPUS \u00B7 160";
            state.audioSourceLabel = "youtube";
            state.audioBitrateKbps = 160;
            ot::ui::Menu::open(&uiWindow, {240.0f, 44.0f}, ot::ui::buildCatalogMenuItems(state));
        } else if (options.openCard == "wave2a-sidebar-plus") {
            state.activePlaylistContextId = state.localPlaylists.empty() ? "liked" : state.localPlaylists.front().id;
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.sidebarSmartLists = {{"rule:late-night", L"Late Night Brass"}, {"rule:high-energy", L"High Energy"}};
            state.nowPlayingTitle = L"Blue in Green";
            state.nowPlayingArtist = L"Miles Davis";
            state.audioBadgeText = L"FLAC \u00B7 940";
            state.audioBitrateKbps = 940;
            ot::ui::Menu::open(&uiWindow, {206.0f, 240.0f}, ot::ui::buildSidebarPlusMenuItems(state));
        } else if (options.openCard == "wave2a-playerbar") {
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.playbackDurationMs = 242'000;
            state.playbackPositionMs = 88'000;
            state.nowPlayingTitle = L"Nocturne in Aged Brass";
            state.nowPlayingArtist = L"OmniTune Reference Ensemble";
            state.audioBadgeText = L"OPUS \u00B7 160";
            state.audioSourceLabel = "youtube";
            state.audioBitrateKbps = 160;
            state.musicSpeed = 1.25f;
            state.sleepTimerActive = true;
            state.sleepTimerLabel = L"14:52";
            state.autoMixActive = true;
            state.privateSessionActive = true;
            const auto cr = ot::ui::playerBarCodecRect(state);
            if (cr.width() > 0.0f) {
                ot::ui::Menu::open(&uiWindow, {cr.left, cr.top - 165.0f}, ot::ui::buildQualityMenuItems(state));
            }
        } else if (options.openCard == "wave2a-card-menu") {
            state.route = ot::ui::Route::Home;
            state.playbackActive = true;
            state.audioBadgeText = L"OPUS \u00B7 160";
            ot::ui::CardMenuTarget t;
            t.id = "yt:dQw4w9WgXcQ";
            t.kind = "album";
            t.title = L"Midnight Brass Sessions";
            t.subtitle = L"The Obsidian Quartet";
            t.playable = true;
            ot::ui::openCardContextMenu(state, 420.0f, 300.0f, t);
        } else if (options.openCard == "wave2a-queue-menu") {
            state.queueDrawerOpen = true;
            if (state.queueRows.empty()) {
                state.queueRows.push_back({"yt:abc123def45", "abc123def45", L"Blue in Green", L"Miles Davis",
                                           L"Kind of Blue", L"", L"", 327'000, 92.0, true});
                state.queueRows.push_back({"yt:xyz789ghi12", "xyz789ghi12", L"So What", L"Miles Davis",
                                           L"Kind of Blue", L"", L"", 562'000, 136.0, false});
            }
            const float px = static_cast<float>(state.windowWidth) - 240.0f;
            ot::ui::Menu::open(&uiWindow, {px, 260.0f}, ot::ui::buildQueueItemMenuItems(state, state.queueRows.size() > 1 ? 1 : 0));
        } else if (options.openCard == "wave2a-sidebar-menu") {
            if (state.localPlaylists.empty()) {
                state.localPlaylists.push_back({"pl-qa-1", L"Late Night Brass", L"QA Fixture", {}, L"", 0, 0});
            }
            ot::ui::Menu::open(&uiWindow, {180.0f, 320.0f}, ot::ui::buildSidebarPlaylistMenuItems(state, 0));
        } else if (options.openCard == "wave2a-settings") {
            state.route = ot::ui::Route::Settings;
            state.settingsExpandedCards = 1u << 2;
            state.crossfeedPreset = "medium";
            state.preloadNext = true;
            state.audioQualityTier = 2;
            ot::ui::scrollSettingsToCard(state, "playback");
        } else if (options.openCard == "wave2b-home") {
            state.route = ot::ui::Route::Home;
            state.homePins = {
                {"playlist", "p1", L"Late Night Brass", L"14 tracks", L""},
                {"album", "a1", L"Kind of Blue", L"Miles Davis", L""},
                {"artist", "ar1", L"M83", L"Artist", L""}};
            state.daylistTitle = L"Sunday evening";
            state.daylistSubtitle = L"Weekend rotation \u00B7 18:00\u201302:00";
            state.homeUpcomingReleases = {{"u1", "mb:1", "album", L"Nocturne Vol. II", L"The Obsidian Quartet", L"", L"", 0, L"7 JAN 2027"}};
        } else if (options.openCard == "wave2b-autocomplete") {
            state.route = ot::ui::Route::Search;
            state.query = L"miles";
            state.searchFocused = true;
            state.searchAutocompleteItems = {
                L"miles davis",
                L"miles davis kind of blue",
                L"miles davis blue in green",
                L"miles davis so what",
                L"miles davis sketches of spain"};
            state.searchAutocompleteIndex = 1;
        } else if (options.openCard == "wave2b-smartlists") {
            state.route = ot::ui::Route::SmartLists;
            ot::core::ensureAutoSmartLists(state.smartRuleLists);
            state.smartListSelectedIndex = 0;
            state.smartListValueInput = L"5";
        } else if (options.openCard == "wave2b-playlist-reorder") {
            if (state.localPlaylists.empty()) {
                state.localPlaylists.push_back({"pl-qa-1", L"Late Night Brass", L"QA smart reorder preview", {
                    {"t1", L"", L"So What", L"Miles Davis", L"Kind of Blue", 562000, L"", false},
                    {"t2", L"", L"Blue in Green", L"Miles Davis", L"Kind of Blue", 327000, L"", false},
                    {"t3", L"", L"Midnight City", L"M83", L"HUWD", 243000, L"", false},
                    {"t4", L"", L"Flamenco Sketches", L"Miles Davis", L"Kind of Blue", 566000, L"", false},
                }, L"", 0, 0});
            }
            state.route = ot::ui::Route::Playlists;
            state.selectedPlaylistId = state.localPlaylists.front().id;
            state.selectedPlaylistIndex = 0;
            state.enhancedPlaylistIds = {state.selectedPlaylistId};
            state.smartReorderPreviewOpen = true;
            state.smartReorderSummary = L"Smooth transitions: 1 \u2192 3  \u00B7  4 tracks";
            state.smartReorderBefore = {L"So What \u2014 Miles Davis", L"Blue in Green \u2014 Miles Davis",
                                        L"Midnight City \u2014 M83", L"Flamenco Sketches \u2014 Miles Davis"};
            state.smartReorderAfter = {L"Blue in Green \u2014 Miles Davis", L"Midnight City \u2014 M83",
                                       L"So What \u2014 Miles Davis", L"Flamenco Sketches \u2014 Miles Davis"};
        } else if (options.openCard == "wave2b-artist") {
            state.route = ot::ui::Route::Artist;
            state.artistId = "ar-qa-1";
            state.artistName = L"Miles Davis";
            state.artistCountry = L"United States";
            state.artistMonthlyListeners = 6400000;
            state.artistTopTracks = {
                {"t1", "v1", L"So What", L"Kind of Blue", 562000, 120000000, false, L""},
                {"t2", "v2", L"Blue in Green", L"Kind of Blue", 327000, 84000000, false, L""}};
            state.artistAlbums = {{"al1", L"Kind of Blue", L"1959", L""}, {"al2", L"Bitches Brew", L"1970", L""}};
            state.artistAppearsOn = {{"ao1", L"Cannonball Adderley: Somethin' Else", L"1958", L""}};
            state.artistAppearsOnLoaded = true;
            state.artistUpcomingReleases = {{"up1", L"Bootleg Series Vol. 9", L"7 JAN 2027", L""}};
        } else if (options.openCard == "wave2b-album-multidisc") {
            state.route = ot::ui::Route::Album;
            state.albumId = "alb-qa-md";
            state.albumIsPlaylist = false;
            state.albumSaved = true;
            state.albumName = L"Kind of Blue (Legacy Edition)";
            state.albumArtist = L"Miles Davis";
            state.albumDate = L"1959";
            state.albumLabel = L"Columbia";
            state.albumTracks = {
                {"d1t1", "v1", L"", L"So What", L"Miles Davis", 562000, 1, false, L"", L"Kind of Blue", 1},
                {"d1t2", "v2", L"", L"Freddie Freeloader", L"Miles Davis", 589000, 2, false, L"", L"Kind of Blue", 1},
                {"d1t3", "v3", L"", L"Blue in Green", L"Miles Davis", 327000, 3, false, L"", L"Kind of Blue", 1},
                {"d2t1", "v4", L"", L"On Green Dolphin Street", L"Miles Davis", 588000, 1, false, L"", L"Kind of Blue", 2},
                {"d2t2", "v5", L"", L"Stella by Starlight", L"Miles Davis", 286000, 2, false, L"", L"Kind of Blue", 2}};
        } else if (options.openCard == "wave2b-artist-discog") {
            state.route = ot::ui::Route::Artist;
            state.artistId = "ar-qa-1";
            state.artistName = L"Miles Davis";
            state.artistCountry = L"United States";
            state.artistMonthlyListeners = 6400000;
            state.artistTopTracks = {
                {"t1", "v1", L"So What", L"Kind of Blue", 562000, 120000000, false, L""},
                {"t2", "v2", L"Blue in Green", L"Kind of Blue", 327000, 84000000, false, L""}};
            state.artistAlbums = {{"al1", L"Kind of Blue", L"1959", L""}, {"al2", L"Bitches Brew", L"1970", L""}};
            state.artistAppearsOn = {{"ao1", L"Cannonball Adderley: Somethin' Else", L"1958", L""}};
            state.artistAppearsOnLoaded = true;
            state.artistUpcomingReleases = {{"up1", L"Bootleg Series Vol. 9", L"7 JAN 2027", L""}};
            auto& sc = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Artist)];
            sc.offset = sc.targetOffset = 720.0f;
        } else if (options.openCard == "wave2b-blacklist-settings") {
            state.route = ot::ui::Route::Settings;
            state.settingsExpandedCards = 1u << 2;
            state.blacklistTracks = {{"t-b1", L"Blocked Track Example"}};
            state.blacklistArtists = {{"a-b1", L"Blocked Artist Example"}};
            ot::ui::scrollSettingsToCard(state, "playback");
            auto& sc = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)];
            sc.offset = sc.targetOffset = sc.offset + 980.0f;
        } else if (options.openCard == "wave2c-karaoke-translate") {
            state.playbackActive = true;
            state.playbackPlaying = true;
            state.playbackDurationMs = 240000;
            state.playbackPositionMs = 42000;
            state.nowPlayingTitle = L"Yoru ni Kakeru";
            state.nowPlayingArtist = L"YOASOBI";
            state.activeRichLyrics.synced = true;
            state.activeRichLyrics.wordSynced = true;
            state.activeRichLyrics.source = ot::lyrics::kSourceApple;
            state.activeRichLyrics.lines = {
                {30000, 38000, L"Shizumu you ni tokete yuku you ni", {}, ot::lyrics::LyricsVoice::One, {}, {}, {}, {}},
                {39000, 47000, L"Futaridake no sora ga hirogaru yoru ni", {}, ot::lyrics::LyricsVoice::One, {}, {}, {}, {}},
                {48000, 56000, L"Sayonara dake datta", {}, ot::lyrics::LyricsVoice::One, {}, {}, {}, {}},
            };
            state.lyricsTranslateEnabled = true;
            state.lyricsTranslatedLines = {
                L"As if sinking, as if melting away",
                L"Into the night where a sky just for two expands",
                L"All you said was goodbye",
            };
            state.songFactsDescription = L"Inspired by Mayo Hoshino's short story Thanatos no Yuwaku, becoming YOASOBI's breakout 2019 single.";
            state.songFactsMeta = L"genius · Dec 15, 2019";
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::LyricsFullscreen);
        } else if (options.openCard == "wave2c-share-card") {
            state.nowPlayingTitle = L"So What";
            state.nowPlayingArtist = L"Miles Davis";
            state.nowPlayingAlbum = L"Kind of Blue";
            state.activeRichLyrics.lines = {
                {0, 4000, L"Blue in green across the midnight room", {}, ot::lyrics::LyricsVoice::One, {}, {}, {}, {}},
                {4000, 8000, L"Warm brass echoing in obsidian light", {}, ot::lyrics::LyricsVoice::One, {}, {}, {}, {}},
            };
            state.shareCardRatio = 0;
            state.shareCardStyle = 0;
            state.shareCardStatus = L"Ready · 1080x1080 PNG";
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::ShareCard);
        } else if (options.openCard == "wave2c-recognize") {
            state.recognizeMatchTitle = L"Take Five";
            state.recognizeMatchArtist = L"The Dave Brubeck Quartet";
            state.recognizeMatchAlbum = L"Time Out (1959)";
            state.recognizeStatus = L"Matched via Shazam";
            state.recognizeHistory = {
                {L"Take Five", L"The Dave Brubeck Quartet"},
                {L"Autumn Leaves", L"Cannonball Adderley"},
            };
            ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RecognizeSong);
        } else if (options.openCard == "wave2c-podcasts") {
            state.route = ot::ui::Route::Podcasts;
            state.podcastShowSilenceTrim = true;
            state.podcastShowVoiceBoost = true;
            state.playbackPositionMs = 65000;
            state.podcastTranscriptCues = {
                {0, L"Welcome back to Studio Craft — today we unpack mastering dynamics."},
                {60000, L"Speaker 1: Notice how gentle compression keeps the acoustic room alive."},
                {120000, L"Speaker 2: Let's jump into chapter two and compare the analog tape bus."},
            };
        } else if (options.openCard == "wave2c-downloads-storage") {
            state.route = ot::ui::Route::Downloads;
            state.downloads = {
                {101, L"So What (Remastered)", L"Paused", L"45% · 320 kbps MP3", 0.45f, true, false, L"", L"Miles Davis", 562000, false, true, true},
                {102, L"Freddie Freeloader", L"Completed", L"12.4 MB · 320 kbps MP3", 1.0f, false, true, L"C:\\Music\\freddie.mp3", L"Miles Davis", 589000, false, false, false},
            };
            state.autoSyncLikedSongs = true;
            state.autoSyncStorageCapMb = 2048;
            state.storageTotalText = L"642.5 MB";
            state.storageCategories = {
                {"downloads", L"Offline Downloads", L"480.2 MB", 42},
                {"audio_cache", L"Audio Stream Cache", L"118.0 MB", 29},
                {"cover_cache", L"Artwork Cache", L"39.1 MB", 310},
                {"lyrics_cache", L"Lyrics & Translations", L"5.2 MB", 184},
            };
        } else if (options.openCard == "wave2c-worldmap") {
            state.route = ot::ui::Route::Stats;
            state.worldMapCountries = {
                {"US", L"United States", 148, 39.8f, -98.6f, L"Miles Davis, Bill Evans, Herbie Hancock"},
                {"JP", L"Japan", 92, 36.2f, 138.3f, L"YOASOBI, Ryuichi Sakamoto, Nujabes"},
                {"GB", L"United Kingdom", 64, 55.4f, -3.4f, L"Radiohead, Pink Floyd, Portishead"},
                {"IN", L"India", 53, 20.6f, 78.9f, L"A.R. Rahman, Ravi Shankar"},
                {"FR", L"France", 31, 46.2f, 2.2f, L"Daft Punk, Air"},
            };
            state.selectedWorldMapCountryCode = "JP";
            auto& sc = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Stats)];
            sc.offset = sc.targetOffset = 220.0f;
        } else if (options.openCard == "wave2d-integrations") {
            state.route = ot::ui::Route::Settings;
            state.lastfmEnabled = true;
            state.lastfmUser = L"audiophile_win";
            state.listenBrainzEnabled = true;
            state.scrobbleQueuedCount = 2;
            state.scrobbleStatus = L"Scrobbling active (2 offline queued)";
            state.ytmHistoryEnabled = true;
            state.ytmSyncEnabled = true;
            state.ytmSyncStatus = L"YTM cookie validated (SAPISID present)";
            state.ytmPreviewSummary = L"Preview: 14 new likes, 2 playlists";
            state.discordAppIdInput = L"123456789012345678";
            state.discordStatus = L"Discord Rich Presence active";
            ot::ui::scrollSettingsToCard(state, "integrations");
        } else if (options.openCard == "wave2d-custom-theme") {
            state.route = ot::ui::Route::ThemeStudio;
            state.customThemeActive = true;
            state.customThemeName = L"Obsidian Brass";
            state.customThemeBg = L"#0B0C0E";
            state.customThemeSurface = L"#15171C";
            state.customThemeAccent = L"#D1AE70";
            state.customThemeText = L"#F4F2EC";
            state.customThemeMuted = L"#A8A69E";
            state.customThemeContrastRatio = 17.8;
            state.customThemeContrastPasses = true;
            state.customThemeStatus = L"WCAG AA PASS (17.8:1)";
        } else if (options.openCard == "wave2d-shortcuts-lang") {
            state.route = ot::ui::Route::Settings;
            state.languageCode = "zh";
            state.languageRestartRequired = true;
            state.shortcutRebindActionId = "play-pause";
            state.shortcutRebindGlobal = true;
            state.shortcutRebindStatus = L"Ctrl+Alt+P bound (Global)";
            ot::ui::scrollSettingsToCard(state, "shortcuts");
        } else if (options.openCard == "wave2d-social-blend") {
            state.route = ot::ui::Route::Social;
            state.jamMediaKind = "podcast";
            state.jamPlaybackSpeed = 1.5f;
            state.jamMatchOverrideVideoId = L"dQw4w9WgXcQ";
            state.blendPrivacyPreviewOpen = true;
            state.blendPrivacyPreviewNote = L"Only your top 3 tracks and top 3 artists will be shared. Private sessions are never included.";
            state.blendPrivacyTopTracks = {L"Kind of Blue — Miles Davis", L"Midnight City — M83", L"Time — Pink Floyd"};
            state.blendPrivacyTopArtists = {L"Miles Davis", L"M83", L"Pink Floyd"};
        } else if (options.openCard == "wave2d-remote-cast") {
            state.route = ot::ui::Route::Settings;
            state.remotePairingCode = L"K7M9-P4Q2";
            state.remoteWebPlayerEnabled = true;
            state.castGaplessNextTitle = L"So What — Miles Davis";
            state.youtubeMaxCookieEnabled = true;
            state.maxCheckStatus = L"Max 256 kbps verified (18/20 tracks eligible)";
            ot::ui::scrollSettingsToCard(state, "remote");
        } else if (options.openCard == "wave3a-settings-appearance") {
            state.route = ot::ui::Route::Settings;
            state.cornerRadiusPx = 8;
            state.seekWaveEnabled = true;
            state.edgeLightEnabled = true;
            state.pageTransitionsEnabled = true;
            state.uiZoomPercent = 110;
            state.compactLists = false;
            state.micaBackdropEnabled = true;
            ot::ui::scrollSettingsToCard(state, "appearance");
        } else if (options.openCard == "wave3a-settings-storage") {
            state.route = ot::ui::Route::Settings;
            state.storageSummaryText = L"Total OmniTune data: 184.2 MB (Images 42.1 MB · Catalog 6.4 MB · Song Cache 128.0 MB · Crashes 0)";
            state.imageCacheSizeText = L"42.1 MB";
            state.catalogCacheSizeText = L"6.4 MB";
            state.audioCacheSizeText = L"128.0 MB";
            state.crashReportsSummaryText = L"Open folder (0 reports)";
            state.audioCacheMb = 1024;
            ot::ui::scrollSettingsToCard(state, "storage");
        } else if (options.openCard == "wave3a-settings-filters") {
            state.route = ot::ui::Route::Settings;
            state.skipExplicitEnabled = true;
            state.aiFilter = "mark";
            state.aiBlocklistStatus = L"Community blocklist synced (1,240 entries)";
            state.aiUserCorrectionsSummary = L"2 user corrections";
            state.mbKnownArtistsCount = 8420;
            state.blocklistSnoozeSummary = L"Blocked songs/artists: 3 · Snoozed (30d): 4";
            ot::ui::scrollSettingsToCard(state, "filters");
        } else if (options.openCard == "wave3a-settings-about") {
            state.route = ot::ui::Route::Settings;
            state.appVersionText = L"OmniTune v0.4.1 · Native Win32/Direct2D";
            state.lastUpdateCheckText = L"5m ago";
            state.updateAvailable = true;
            state.updateDownloading = true;
            state.updateVersion = L"v0.3.1";
            state.updateDownloadProgress = 0.64f;
            state.updateStatus = L"Downloading v0.3.1 (64%)…";
            ot::ui::scrollSettingsToCard(state, "about");
        } else if (options.openCard == "wave3a-theme-studio") {
            state.route = ot::ui::Route::ThemeStudio;
            state.accentMode = 2;
            state.cornerRadiusPx = 8;
            state.savedCustomThemeNames = {L"Obsidian Brass", L"Midnight Slate"};
            state.uiFont = L"Bricolage Grotesque";
        } else if (options.openCard == "wave3b-artist-full") {
            state.route = ot::ui::Route::Artist;
            state.artistId = "ytm:artist:miles";
            state.artistName = L"Miles Davis";
            state.artistCountry = L"United States · Jazz Trumpet Legend";
            state.artistVerified = true;
            state.artistMonthlyListeners = 6420000;
            state.artistFollowers = 3850000;
            state.artistLoading = false;
            state.artistTopTracksExpanded = false;
            state.artistTopTracks.clear();
            for (int ti = 1; ti <= 8; ++ti) {
                ot::ui::ArtistTrackUiState t;
                t.id = "yt:track" + std::to_string(ti);
                t.videoId = "vid" + std::to_string(ti);
                t.title = L"Classic Jazz Track " + std::to_wstring(ti);
                t.album = L"Kind of Blue";
                t.durationMs = 240000 + ti * 12000;
                state.artistTopTracks.push_back(std::move(t));
            }
            state.artistAlbums = {
                {"alb1", L"Midnight Resonance", L"2026", L"", ot::core::todayIsoDateUtc()},
                {"alb2", L"Kind of Blue", L"1959", L"", "1959-08-17"},
            };
            state.artistFeaturingPlaylists = {
                {"pl1", L"This Is Miles Davis", L"Curated Mix", L"", ""},
                {"pl2", L"Late Night Jazz Essentials", L"48 tracks", L"", ""},
            };
            state.artistBio = L"Miles Dewey Davis III was an American trumpeter, bandleader, and composer. He is among the most influential and acclaimed figures in the history of jazz and 20th-century music, pioneering cool jazz, modal jazz, and jazz fusion across five decades of innovation.";
            state.artistTopCities = {L"New York (310K)", L"London (245K)", L"Tokyo (198K)"};
            state.artistGenres = {L"Modal Jazz", L"Cool Jazz", L"Hard Bop", L"Jazz Fusion"};
            state.artistExternalLinks = {{L"MusicBrainz", "mb"}, {L"Wikipedia", "wiki"}};
        } else if (options.openCard == "wave3b-album-wash") {
            state.route = ot::ui::Route::Album;
            state.albumId = "alb:kindofblue";
            state.albumName = L"Kind of Blue";
            state.albumArtist = L"Miles Davis";
            state.albumDate = L"1959-08-17";
            state.albumLabel = L"Columbia Records";
            state.albumLoading = false;
            state.albumTracks = {
                {"t1", "v1", L"", L"So What", L"Miles Davis", 562000, 1, false, L"", L"Kind of Blue", 1},
                {"t2", "v2", L"", L"Freddie Freeloader", L"Miles Davis", 586000, 2, false, L"", L"Kind of Blue", 1},
                {"t3", "v3", L"", L"Blue in Green", L"Miles Davis", 337000, 3, false, L"", L"Kind of Blue", 1},
            };
        } else if (options.openCard == "wave3b-titlebar-cast") {
            state.route = ot::ui::Route::NowPlaying;
            state.castConnected = true;
            state.castActiveDeviceName = L"Living Room TV";
            state.privateSessionActive = true;
            state.sidebarCollapsed = true;
        } else if (options.openCard == "wave3b-library-filter") {
            state.route = ot::ui::Route::Library;
            state.librarySortMode = ot::ui::LibrarySortMode::RecentlyAdded;
            state.libraryFilter = L"genre:jazz";
        } else if (options.openCard == "wave3b-connect") {
            state.route = ot::ui::Route::Home;
            ot::ui::Dialog::confirm(&uiWindow, L"Welcome to OmniTune — Choose Open Catalog",
                                    L"Pick YouTube Music or MusicBrainz for instant playback, or import your Spotify ZIP export anytime. Legacy Spotify auth artifacts are automatically cleaned.",
                                    L"Use YouTube Music", [] {}, false);
        } else if (options.openCard == "wave3c1-eq-interactive") {
            state.route = ot::ui::Route::Equalizer;
            state.eqEnabled = true;
            state.eqPreset = "electronic";
            state.eqGainsDb = {4.0f, 3.5f, 1.0f, 0.0f, -1.5f, 2.0f, 1.0f, 1.5f, 4.0f, 4.5f};
            state.autoEqBrowserOpen = true;
            state.autoEqFormFactorFilter = "Over-ear";
            state.autoEqFilterCount = 10;
            state.autoEqPreampDb = -6.2f;
            state.autoEqActiveProfile = L"Sennheiser HD 650 (oratory1990)";
        } else if (options.openCard == "wave3c1-lyrics-sources") {
            state.route = ot::ui::Route::Settings;
            state.settingsSearchQuery = L"lyrics";
        } else if (options.openCard == "wave3c1-offline-banner") {
            state.route = ot::ui::Route::Home;
            state.offlineBannerActive = true;
            state.offlineBannerMessage = L"Offline mode — showing downloaded tracks and cached library.";
        } else if (options.openCard == "wave3c1-sync-publish") {
            state.route = ot::ui::Route::SyncStudio;
            state.lrclibPublishStatus = L"SHA-256 PoW ready — click Publish to submit synced lyrics to LRCLIB.";
        } else if (options.openCard == "wave3c1-audio-exclusive") {
            state.route = ot::ui::Route::Settings;
            state.settingsSearchQuery = L"exclusive";
            state.exclusiveAudio = true;
            state.audioExclusiveActive = true;
            state.audioSampleRateHz = 96000;
            state.audioBitDepth = 24;
            state.outputDeviceName = L"DAC Headphone Out (WASAPI)";
            state.speechDspTotalSavedMs = 428000;
        } else if (options.openCard == "wave3c2-stats-top-albums") {
            state.route = ot::ui::Route::Stats;
            auto& range = state.listeningStats[0];
            range.topAlbums = {
                {L"Kind of Blue", L"Miles Davis · 42 plays", 42, 12'600'000},
                {L"Random Access Memories", L"Daft Punk · 36 plays", 36, 10'800'000},
                {L"In Rainbows", L"Radiohead · 29 plays", 29, 8'700'000},
                {L"Discovery", L"Daft Punk · 24 plays", 24, 7'200'000},
            };
        } else if (options.openCard == "wave3c2-radio-tags") {
            state.route = ot::ui::Route::Radio;
            state.radioSelectedTag = "jazz";
            state.radioDynamicTags = {{"jazz", 1840}, {"lofi", 1220}, {"ambient", 980}, {"classical", 910}, {"electronic", 870}};
        } else if (options.openCard == "wave3c2-jam-attribution") {
            state.route = ot::ui::Route::Social;
            state.jamQueueAttributions = {
                {"yt:t1", L"Added by Alex", 1},
                {"yt:t2", L"Added by Priya", 2},
            };
        }
        const std::string stem = !options.openCard.empty() &&
                                         (options.openCard.rfind("viz-", 0) == 0 ||
                                          options.openCard.rfind("wave1a-", 0) == 0 ||
                                          options.openCard.rfind("wave1b-", 0) == 0 ||
                                          options.openCard.rfind("wave1c-", 0) == 0 ||
                                          options.openCard.rfind("wave2a-", 0) == 0 ||
                                          options.openCard.rfind("wave2b-", 0) == 0 ||
                                          options.openCard.rfind("wave2c-", 0) == 0 ||
                                          options.openCard.rfind("wave2d-", 0) == 0 ||
                                          options.openCard.rfind("wave3a-", 0) == 0 ||
                                          options.openCard.rfind("wave3b-", 0) == 0 ||
                                          options.openCard.rfind("wave3c1-", 0) == 0 ||
                                          options.openCard.rfind("wave3c2-", 0) == 0)
                                     ? options.openCard
                                     : std::string(ot::ui::routeName(state.route));
        const fs::path file = options.screenshot / (stem + ".png");
        if (options.openCard == "wave1b-contextmenu" || options.openCard == "wave1c-search-audiobooks" ||
            options.openCard.rfind("wave2a-", 0) == 0 || options.openCard.rfind("wave2b-", 0) == 0 ||
            options.openCard.rfind("wave2c-", 0) == 0 || options.openCard.rfind("wave2d-", 0) == 0) {
            state.routeTransitionStartedAtMs = 0;
            window.paintOnce(false);
            pumpFor(400);
        }
        const bool ok = window.paintOnce(true, file);
        std::printf("screenshot %s %ls\n", ok ? "OK  " : "FAIL", file.c_str());
        return ok ? 0 : 1;
    }

    if (options.perf) {
        window.paintOnce(false);
        pumpFor(1200);   // let the compositor settle before sampling the idle footprint
        window.paintOnce(false);
        const MemorySample memory = memorySample();

        wchar_t exePath[MAX_PATH]{};
        ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::error_code ec;
        const auto exeBytes = fs::file_size(exePath, ec);

        std::printf("HwndMs %.1f\n", window.hwndReadyMs());
        std::printf("WorkingSetMB %.1f\n", memory.workingSetMb);
        std::printf("PrivateMB %.1f\n", memory.privateMb);
        if (!ec) std::printf("ExeMB %.2f\n", static_cast<double>(exeBytes) / (1024.0 * 1024.0));
        return 0;
    }

    if (options.benchUi) {
        pumpFor(200);
        const auto printRoutePerf = [&](const char* label, ot::ui::Route route) {
            state.route = route;
            state.routeTransitionStartedAtMs = 0;
            routeTransitionFrom.reset();
            uiBenchPaintCpuMs.clear();
            std::vector<double> wallMs;
            wallMs.reserve(30);
            uiBenchCaptureActive = true;
            for (int i = 0; i < 30; ++i) {
                const double t0 = ot::gfx::FrameClock::nowMs();
                window.paintOnce(false);
                wallMs.push_back(ot::gfx::FrameClock::nowMs() - t0);
            }
            uiBenchCaptureActive = false;
            auto cpuSorted = uiBenchPaintCpuMs;
            auto wallSorted = wallMs;
            std::sort(cpuSorted.begin(), cpuSorted.end());
            std::sort(wallSorted.begin(), wallSorted.end());
            double cpuSum = 0.0, wallSum = 0.0;
            for (double v : cpuSorted) cpuSum += v;
            for (double v : wallSorted) wallSum += v;
            const size_t p95Idx = cpuSorted.empty() ? 0 : (cpuSorted.size() * 95) / 100;
            std::printf("route %-13s cpu_avg=%.2fms cpu_p95=%.2fms present_avg=%.2fms\n", label,
                        cpuSorted.empty() ? 0.0 : cpuSum / static_cast<double>(cpuSorted.size()),
                        cpuSorted.empty() ? 0.0 : cpuSorted[p95Idx],
                        wallSorted.empty() ? 0.0 : wallSum / static_cast<double>(wallSorted.size()));
        };
        printRoutePerf("home", ot::ui::Route::Home);
        printRoutePerf("search", ot::ui::Route::Search);
        printRoutePerf("stats", ot::ui::Route::Stats);
        printRoutePerf("equalizer", ot::ui::Route::Equalizer);
        printRoutePerf("settings", ot::ui::Route::Settings);
        printRoutePerf("theme-studio", ot::ui::Route::ThemeStudio);

        state.route = ot::ui::Route::Home;
        state.routeTransitionStartedAtMs = 0;
        routeTransitionFrom.reset();
        window.paintOnce(false);
        pumpFor(250, &window);
        const uint64_t idleStart = uiPaintCount;
        pumpFor(2000, &window);
        const uint64_t idlePaints2s = uiPaintCount - idleStart;
        std::printf("idle_2s_paints=%llu\n", static_cast<unsigned long long>(idlePaints2s));

        const uint64_t emptyMoveStart = uiPaintCount;
        for (int i = 0; i < 20; ++i) {
            ::SendMessageW(window.hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(600 + i * 2, 130));
        }
        pumpFor(80, &window);
        const uint64_t emptyMovePaints = uiPaintCount - emptyMoveStart;
        std::printf("empty_canvas_20moves_paints=%llu\n", static_cast<unsigned long long>(emptyMovePaints));

        uiBenchPaintCpuMs.clear();
        uiBenchPaintTimestampsMs.clear();
        uiBenchCaptureActive = true;
        const uint64_t hoverStart = uiPaintCount;
        for (int i = 0; i < 15; ++i) {
            ::SendMessageW(window.hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(90, 62 + i * 5));
            pumpFor(16, &window);
        }
        pumpFor(160, &window);
        uiBenchCaptureActive = false;
        std::printf("sidebar_hover_paints=%llu\n", static_cast<unsigned long long>(uiPaintCount - hoverStart));

        state.reduceMotion = false;
        ot::ui::motion::setReduced(false);
        uiBenchPaintCpuMs.clear();
        uiBenchPaintTimestampsMs.clear();
        uiBenchCaptureActive = true;
        const uint64_t transStart = uiPaintCount;
        ::SendMessageW(window.hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(80, 120));
        ::SendMessageW(window.hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(80, 120));
        pumpFor(360, &window);
        uiBenchCaptureActive = false;
        double maxStepMs = 0.0;
        for (size_t i = 1; i < uiBenchPaintTimestampsMs.size(); ++i) {
            maxStepMs = (std::max)(maxStepMs, uiBenchPaintTimestampsMs[i] - uiBenchPaintTimestampsMs[i - 1]);
        }
        std::printf("route_transition_paints=%llu route=%s max_step=%.1fms\n",
                    static_cast<unsigned long long>(uiPaintCount - transStart),
                    std::string(ot::ui::routeName(state.route)).c_str(),
                    maxStepMs);
        return 0;
    }

    double hkStartMs = -1.0;
    double hkLastTrimMs = 0.0;
    double hkOffScreenSinceMs = -1.0;
    bool hkBootTrimDone = false;
    bool hkIdleReleased = false;
    window.setWakeHook([&](double nowMs) -> double {
        if (hkStartMs < 0.0) hkStartMs = hkLastTrimMs = nowMs;
        const bool visible = window.userCanSee() ||
                             (miniPlayerWindow && miniPlayerWindow->hwnd() && miniPlayerWindow->userCanSee());
        if (!visible) {
            if (hkOffScreenSinceMs < 0.0) hkOffScreenSinceMs = nowMs;
        } else {
            hkOffScreenSinceMs = -1.0;
            hkIdleReleased = false;
        }

        if (!hkBootTrimDone && nowMs - hkStartMs >= 6000.0) {
            hkBootTrimDone = true;
            ot::gfx::Device::get().trim();
            ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        }
        if (!visible && !hkIdleReleased && ot::gfx::Device::get().ready() && hkOffScreenSinceMs >= 0.0 &&
            nowMs - hkOffScreenSinceMs >= 30000.0) {
            hkIdleReleased = true;
            ot::gfx::Device::get().release();
            ::HeapCompact(::GetProcessHeap(), 0);
            ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        } else if (visible && nowMs - hkLastTrimMs >= 10000.0) {
            hkLastTrimMs = nowMs;
            ot::gfx::CoverImageCache::get().expire(ot::gfx::CoverImageCache::kDefaultIdleMs);
            if (ot::gfx::Device::get().ready()) ot::gfx::Device::get().trimPool();
            const int64_t unixNow = ot::core::nowUnixMs();
            settings.flushIfDirty(unixNow);
            if (socialPodcastController) socialPodcastController->syncPeriodic(state, unixNow, state.currentTrackId);
            syncDownloadRefreshTimer();
        }

        double wake = 1e300;
        if (!hkBootTrimDone) wake = (std::min)(wake, hkStartMs + 6000.0);
        if (!visible && !hkIdleReleased && ot::gfx::Device::get().ready() && hkOffScreenSinceMs >= 0.0) {
            wake = (std::min)(wake, hkOffScreenSinceMs + 30000.0);
        }
        if (visible) wake = (std::min)(wake, hkLastTrimMs + 10000.0);
        return wake;
    });

    const int exitCode = window.run();
    wave4Async->shuttingDown.store(true, std::memory_order_release);
    if (catalogSearchCts) catalogSearchCts->cancel();
    lyricsShuttingDown->store(true, std::memory_order_relaxed);
    if (videoResolveCancel) videoResolveCancel->store(true, std::memory_order_relaxed);
    if (updateDownloadTask) updateDownloadTask->cancelled.store(true, std::memory_order_relaxed);
    audioFocusWatcher.reset();
    ot::ytm::shutdown();
    ot::app::SpotifyLoginWindow::closeActive();
    ot::winshell::shutdownWinShell();
    if (socialPodcastController) socialPodcastController->stop();
    if (remoteController) remoteController->stop();
    asyncDispatcher->shutdown();
    if (wave2dStoresLoaded && !ot::core::privsession::active() &&
        (state.lastfmEnabled || state.listenBrainzEnabled) && scrobbler->queuedCount() > 0) {
        scrobbler->flushQueue(ot::core::privsession::active());
    }
    if (wave2dStoresLoaded && state.discordEnabled) discordRpc->clearPresence();
    dropVideoPlayer();
    if (videoWindow && videoWindow->hwnd()) {
        saveVideoWindowRect();
        videoWindow->closeNow();
    }
    officialVideoCache.flush();
    ot::app::commands::shutdown();
    songNotifier.reset();
    smtc.reset();
    thumbBar.reset();
    if (window.hwnd() && !instancePropName.empty()) ::RemovePropW(window.hwnd(), instancePropName.c_str());
    tray.reset();
    windowIcon.reset();
    ot::winshell::clearWindowIdentity(window.hwnd());
    ::KillTimer(window.hwnd(), kCoverBackdropTimer);
    ::KillTimer(window.hwnd(), kUpdateAutoCheckTimer);
    ::KillTimer(window.hwnd(), kUpdateProgressTimer);
    if (updateDownloadTask) updateDownloadTask->cancelled.store(true, std::memory_order_relaxed);
    ::KillTimer(window.hwnd(), kMiniPlayerVolumeHudTimer);
    if (downloadQueue) {
        ::KillTimer(window.hwnd(), kDownloadRefreshTimer);
        downloadRefreshTimerActive = false;
    }
    ot::gfx::CoverImageCache::get().setOnLoaded({});
    ot::gfx::CoverImageCache::get().shutdown();
    if (state.proxyInputsDirty) applyProxySettings(false);
    settings.flushIfDirty(ot::core::nowUnixMs() + 500);
    return exitCode;
}

int wmain(int argc, wchar_t** argv) {
    if (const wchar_t* mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE"); mode && std::wstring_view(mode) == L"batch4") {
        const auto root = ot::app::qa::fixtureRoot();
        std::error_code ec;
        if (root.empty() || !std::filesystem::is_regular_file(root / L".batch4-sanitized-qa", ec)) {
            std::fprintf(stderr, "Batch 4 requires a new sanitized QA profile.\n");
            return 87;
        }
    }
    ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    LaunchOptions launch;
    bool launchRequested = false;

    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--home") {
            launch.route = ot::ui::Route::Home;
            launchRequested = true;
            continue;
        }
        if (arg == L"--connect") {
            launch.connect = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--route" && i + 1 < argc) {
            const std::wstring routeToken = argv[++i];
            bool recognized = false;
            launch.route = ot::ui::routeFromName(ot::core::toUtf8(routeToken), &recognized);
            if (!recognized) {
                std::wprintf(L"unknown route: %ls\n", routeToken.c_str());
                return 87;
            }
            if (i + 1 < argc && argv[i + 1][0] != L'-') {
                const std::wstring routeId = argv[++i];
                launch.routeId = routeId == L"_" ? std::string{} : ot::core::toUtf8(routeId);
                if (i + 1 < argc && argv[i + 1][0] != L'-') launch.routeTitle = argv[++i];
            }
            launchRequested = true;
            continue;
        }
        if (arg == L"--open-card" && i + 1 < argc) {
            launch.openCard = ot::core::toUtf8(argv[++i]);
            if (!launchRequested) launch.route = ot::ui::Route::Settings;
            launchRequested = true;
            continue;
        }
        if (arg == L"--open-link" && i + 1 < argc) {
            const std::string link = ot::core::toUtf8(argv[++i]);
            if (!ot::core::SingleInstance::isAllowedOpenLink(link)) {
                std::fprintf(stderr, "Rejected disallowed --open-link URL.\n");
                return 87;
            }
            launch.openLink = link;
            launchRequested = true;
            continue;
        }
        if (arg == L"--play") {
            launch.playOnLaunch = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--mini") {
            launch.miniOnLaunch = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--restart-after" && i + 1 < argc) {
            const std::wstring raw = argv[++i];
            const bool digitsOnly = !raw.empty() && std::all_of(raw.begin(), raw.end(), [](wchar_t ch) {
                return ch >= L'0' && ch <= L'9';
            });
            bool ok = digitsOnly;
            unsigned long parsed = 0;
            if (ok) {
                try {
                    std::size_t pos = 0;
                    parsed = std::stoul(raw, &pos, 10);
                    ok = (pos == raw.size() && parsed > 0 && parsed <= (std::numeric_limits<uint32_t>::max)() &&
                          parsed != ::GetCurrentProcessId());
                } catch (...) {
                    ok = false;
                }
            }
            if (!ok) {
                ot::core::Log::warn("CLI", "Rejected invalid --restart-after PID: " + ot::core::toUtf8(raw));
                std::fprintf(stderr, "Invalid --restart-after value.\n");
                return 87;
            }
            launch.restartAfterPid = static_cast<uint32_t>(parsed);
            launchRequested = true;
            continue;
        }
        if (arg == L"--screenshot" && i + 1 < argc) {
            launch.screenshot = fs::path(argv[++i]);
            launchRequested = true;
            continue;
        }
        if (arg == L"--size" && i + 1 < argc) {
            const std::wstring sz = argv[++i];
            const size_t xPos = sz.find_first_of(L"xX");
            bool ok = (xPos != std::wstring::npos && xPos > 0 && xPos + 1 < sz.size());
            int w = 0;
            int h = 0;
            if (ok) {
                const std::wstring ws = sz.substr(0, xPos);
                const std::wstring hs = sz.substr(xPos + 1);
                const auto isDigits = [](const std::wstring& s) {
                    return !s.empty() && std::all_of(s.begin(), s.end(), [](wchar_t ch) {
                        return ch >= L'0' && ch <= L'9';
                    });
                };
                ok = isDigits(ws) && isDigits(hs);
                if (ok) {
                    try {
                        std::size_t wp = 0;
                        std::size_t hp = 0;
                        w = std::stoi(ws, &wp, 10);
                        h = std::stoi(hs, &hp, 10);
                        ok = (wp == ws.size() && hp == hs.size() && w > 0 && h > 0);
                    } catch (...) {
                        ok = false;
                    }
                }
            }
            if (!ok) {
                ot::core::Log::warn("CLI", "Rejected invalid --size value: " + ot::core::toUtf8(sz));
                std::fprintf(stderr, "Invalid --size value (expected WxH).\n");
                return 87;
            }
            launch.shotWidth = std::clamp(w, 320, 7680);
            launch.shotHeight = std::clamp(h, 240, 4320);
            continue;
        }
        if (arg == L"--perf") {
            launch.perf = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--bench-ui") {
            launch.benchUi = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--updated") {
            launch.updated = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--installed") {
            launch.installed = true;
            launchRequested = true;
            continue;
        }
        if (arg == L"--autostart") {
            launch.autostart = true;
            launchRequested = true;
            continue;
        }
        if (arg.starts_with(L"--lang=")) {
            launch.languageCode = ot::core::toUtf8(arg.substr(7));
            if (launch.languageCode.empty()) {
                std::fwprintf(stderr, L"--lang requires a language code\n");
                return 87;
            }
            launchRequested = true;
            continue;
        }
        if (arg == L"--command" && i + 1 < argc) {
            const auto cmd = ot::winshell::parseCommand(argv[++i]);
            if (cmd == ot::winshell::Command::None) {
                std::wprintf(L"unknown command: %ls\n", argv[i]);
                return 87;
            }
            if (ot::winshell::forwardCommand(cmd)) {
                ::CoUninitialize();
                return 0;
            }
            launch.shellCommand = cmd;
            launchRequested = true;
            continue;
        }
        if (arg == L"--version" || arg == L"-v") {
            std::printf("OmniTune " OT_APP_VERSION " (native)\n");
            return 0;
        }
        if (arg == L"--dump-paths") return dumpPaths();
        if (arg == L"--dump-parity" && i + 1 < argc) return dumpParity(fs::path(argv[++i]));
        if (arg == L"--help" || arg == L"-h" || arg == L"/?") return printUsage();
        if (arg == L"--test-stream") {
            ot::core::CrashHandler::install();
            const int code = testStream();
            ::CoUninitialize();
            return code;
        }
        {
            std::wstring lower = arg;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](wchar_t ch) { return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch; });
            if (lower.starts_with(L"omnitune://") || lower.starts_with(L"shadetube://")) {
                const std::string link = ot::core::toUtf8(arg);
                if (!ot::core::SingleInstance::isAllowedOpenLink(link)) {
                    std::fprintf(stderr, "Rejected disallowed protocol URI.\n");
                    return 87;
                }
                launch.openLink = link;
                launchRequested = true;
                continue;
            }
        }
        std::wprintf(L"unknown argument: %ls\n", arg.c_str());
        return 87;
    }

    // Wave 2A (D1-17): Single-instance mutex (scoped cleanly by OMNITUNE_DATA_DIR for isolated QA/perf runs).
    std::wstring customProfileDir;
    if (const wchar_t* envDir = _wgetenv(L"OMNITUNE_DATA_DIR"); envDir && *envDir) customProfileDir = envDir;
    ot::core::SingleInstance singleInstance(customProfileDir);
    if (launch.restartAfterPid > 0) {
        if (HANDLE prev = ::OpenProcess(SYNCHRONIZE, FALSE, launch.restartAfterPid)) {
            ::WaitForSingleObject(prev, 10'000);
            ::CloseHandle(prev);
        }
    }
    if (!singleInstance.isPrimary() && launch.screenshot.empty() && !launch.perf && !launch.benchUi) {
        ot::core::InstanceCommand cmd;
        cmd.openLink = launch.openLink;
        cmd.play = launch.playOnLaunch;
        cmd.mini = launch.miniOnLaunch;
        cmd.focus = true;
        cmd.restartAfterPid = launch.restartAfterPid;
        const std::wstring propKey = singleInstance.mutexName();
        if (HWND existing = ot::core::SingleInstance::findExistingWindow(L"OmniTune.MainWindow", propKey)) {
            ot::core::SingleInstance::forwardCommand(existing, cmd);
            ::SetForegroundWindow(existing);
            ::CoUninitialize();
            return 0;
        }
    }

    if (launchRequested) {
        ot::core::CrashHandler::install();
        const int code = runApp(launch);
        ::CoUninitialize();
        return code;
    }

    // No arguments: open the app window.
    ot::core::CrashHandler::install();
    const int code = runApp(LaunchOptions{});
    ::CoUninitialize();
    return code;
}
