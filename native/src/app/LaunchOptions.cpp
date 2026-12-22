#include "app/LaunchOptions.h"
#include "app/Shortcuts.h"
#include "audio/AudioCache.h"
#include "audio/AudioEngine.h"
#include "audio/ProgressiveBuffer.h"
#include "audio/StreamResolver.h"
#include "audio/Wasapi.h"
#include "audio/WasapiMath.h"
#include "audio/WebmOpus.h"
#include "core/AppPaths.h"
#include "core/CrashHandler.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "core/SingleInstance.h"
#include "core/Util.h"
#include "core/Version.h"

#include <windows.h>
#include <psapi.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ot::app {

namespace fs = std::filesystem;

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

bool parseLaunchOptions(int argc, wchar_t** argv, LaunchOptions& launch, bool& launchRequested, int& immediateExitCode) {
    launchRequested = false;
    immediateExitCode = 0;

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
                immediateExitCode = 87;
                return false;
            }
            auto isCliFlag = [](const wchar_t* s) {
                if (!s) return false;
                const std::wstring_view sv(s);
                return sv.starts_with(L"--") || sv == L"-h" || sv == L"/?";
            };
            if (i + 1 < argc && !isCliFlag(argv[i + 1])) {
                const std::wstring routeId = argv[++i];
                launch.routeId = routeId == L"_" ? std::string{} : ot::core::toUtf8(routeId);
                if (i + 1 < argc && !isCliFlag(argv[i + 1])) launch.routeTitle = argv[++i];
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
                immediateExitCode = 87;
                return false;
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
                immediateExitCode = 87;
                return false;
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
                immediateExitCode = 87;
                return false;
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
                immediateExitCode = 87;
                return false;
            }
            launchRequested = true;
            continue;
        }
        if (arg == L"--command" && i + 1 < argc) {
            const auto cmd = ot::winshell::parseCommand(argv[++i]);
            if (cmd == ot::winshell::Command::None) {
                std::wprintf(L"unknown command: %ls\n", argv[i]);
                immediateExitCode = 87;
                return false;
            }
            if (ot::winshell::forwardCommand(cmd)) {
                immediateExitCode = 0;
                return false;
            }
            launch.shellCommand = cmd;
            launchRequested = true;
            continue;
        }
        if (arg == L"--version" || arg == L"-v") {
            std::printf("OmniTune " OT_APP_VERSION " (native)\n");
            immediateExitCode = 0;
            return false;
        }
        if (arg == L"--dump-paths") { immediateExitCode = dumpPaths(); return false; }
        if (arg == L"--dump-parity" && i + 1 < argc) { immediateExitCode = dumpParity(fs::path(argv[++i])); return false; }
        if (arg == L"--help" || arg == L"-h" || arg == L"/?") { immediateExitCode = printUsage(); return false; }
        if (arg == L"--test-stream") {
            ot::core::CrashHandler::install();
            immediateExitCode = testStream();
            return false;
        }
        {
            std::wstring lower = arg;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](wchar_t ch) { return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch; });
            if (lower.starts_with(L"omnitune://") || lower.starts_with(L"shadetube://")) {
                const std::string link = ot::core::toUtf8(arg);
                if (!ot::core::SingleInstance::isAllowedOpenLink(link)) {
                    std::fprintf(stderr, "Rejected disallowed protocol URI.\n");
                    immediateExitCode = 87;
                    return false;
                }
                launch.openLink = link;
                launchRequested = true;
                continue;
            }
        }
        std::wprintf(L"unknown argument: %ls\n", arg.c_str());
        immediateExitCode = 87;
        return false;
    }
    return true;
}

} // namespace ot::app
