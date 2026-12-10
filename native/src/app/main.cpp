// OmniTune entry point. Phase 1 is a headless diagnostic host (console subsystem); Phase 2 turns the default path
// into the Win32 window and keeps these flags scriptable.
#include "audio/AudioCache.h"
#include "audio/ProgressiveBuffer.h"
#include "audio/StreamResolver.h"
#include "audio/Wasapi.h"
#include "core/AppPaths.h"
#include "core/CrashHandler.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "core/Shortcuts.h"
#include "core/Util.h"

#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

int printUsage() {
    std::printf(
        "OmniTune 0.2.1 (native)\n"
        "  --version                 print the version and exit\n"
        "  --dump-paths              print every resolved data path and exit\n"
        "  --dump-parity <dir>       write settings/shortcuts/locales JSON for the parity checker\n"
        "  --test-stream             run the headless core + audio + network diagnostic and exit\n"
        "  --help                    this text\n");
    return 87;
}

// assets/ sits next to the exe when packaged; in a dev tree it is at <repo>/assets above the build folder.
fs::path resolveAssetsDir() {
    const std::wstring env = [] {
        wchar_t buf[1024]{};
        const DWORD n = ::GetEnvironmentVariableW(L"OMNITUNE_ASSETS_DIR", buf, 1024);
        return n > 0 ? std::wstring(buf, n) : std::wstring();
    }();
    if (!env.empty()) return fs::path(env);

    fs::path dir = ot::core::AppPaths::exeDir();
    for (int i = 0; i < 8; ++i) {
        const fs::path candidate = dir / L"assets";
        std::error_code ec;
        if (fs::exists(candidate / L"i18n" / L"en.json", ec)) return candidate;
        if (!dir.has_parent_path()) break;
        dir = dir.parent_path();
    }
    return ot::core::AppPaths::exeDir() / L"assets";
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

    nlohmann::json shortcuts = nlohmann::json::array();
    for (const auto& action : ot::core::shortcuts::actions()) {
        shortcuts.push_back({{"id", action.id},
                             {"label", action.label},
                             {"category", static_cast<int>(action.category)},
                             {"defaultKey", action.defaultKey},
                             {"flags", action.flags},
                             {"inAppDefault", ot::core::shortcuts::getBinding(nullptr, action.id, false)},
                             {"globalDefault", ot::core::shortcuts::getBinding(nullptr, action.id, true)}});
    }
    if (!ot::core::writeFileUtf8(outDir / L"shortcuts.json", shortcuts.dump(2), false)) return 1;

    nlohmann::json locales = nlohmann::json::array();
    for (const auto& language : ot::core::I18n::supported()) {
        locales.push_back({{"code", language.code},
                           {"name", language.name},
                           {"file", language.code == "tr" ? "en.json (virtual)" : language.code + ".json"}});
    }
    if (!ot::core::writeFileUtf8(outDir / L"locales.json", locales.dump(2), false)) return 1;

    std::printf("parity dump written to %ls\n", outDir.wstring().c_str());
    return 0;
}

int testStream() {
    int failures = 0;
    auto report = [&failures](const char* name, bool ok, const std::string& detail) {
        std::printf("%-28s %s%s%s\n", name, ok ? "OK" : "FAIL", detail.empty() ? "" : "  ", detail.c_str());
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
    i18n.load("", resolveAssetsDir());
    report("i18n catalog", i18n.catalogLoaded(),
           i18n.current() + ", " + std::to_string(i18n.keyCount()) + " strings, " +
               std::to_string(ot::core::I18n::supported().size()) + " languages");

    // shortcuts table.
    ot::core::Bindings bindings;
    ot::core::shortcuts::normalize(bindings);
    report("shortcuts", ot::core::shortcuts::actions().size() == 56 && bindings.empty(),
           std::to_string(ot::core::shortcuts::actions().size()) + " actions, " +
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
            }
        }
    }

    // Crash recovery marker from the previous run (consumed once).
    if (const auto unreported = ot::core::CrashHandler::consumeUnreported())
        std::printf("%-28s %s\n", "previous crash", unreported->c_str());

    std::printf("result: %s (%d failure(s))\n", failures == 0 ? "core diagnostics OK" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--version" || arg == L"-v") {
            std::printf("OmniTune 0.2.1 (native)\n");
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
        std::wprintf(L"unknown argument: %ls\n", arg.c_str());
        return 87;
    }

    ::CoUninitialize();
    return printUsage();
}
