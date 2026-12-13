# Gemini handoff prompt — OmniTune native rewrite

Copy the prompt below into Gemini with this repository available. It is written against the current **Checkpoint 3H** checkout on **`native-cpp-rewrite`**. Treat `native\docs\PARITY.md` as the behavioral contract and authority for historical details and verification limits.

---

## Prompt

You are continuing the **native C++20 / Win32 / Direct2D 1.1 / Direct3D 11 rewrite** of OmniTune for Windows. Work in `E:\GITHUB\Omnitune Windows\OmniTune` on branch **`native-cpp-rewrite`**. Check `git log -n 5 --oneline` and `git status` at start and work from the current branch tip (**Checkpoint 3H**, succeeding `38f4cec`). The untouched `.NET 10` v0.2.1 baseline stays read-only on **`main`** at **`cff3c65`**.

Continue sequentially until all remaining planned native scope (**Checkpoint 3I** and **Slice 4 Checkpoints 4A–4D**) is implemented, verified, and documented. Do not start over. Do not modify `.NET` baseline files, alter `main`, or switch release packaging scripts (`tools/package.ps1`, `.github/workflows/release.yml`) to native binaries until the final Phase 4 parity audit passes.

### Current verified state (Checkpoint 3H)

- Release build: `.\native\build.bat Release` passed cleanly (0 errors/warnings).
- Full CTest: **52/52 passed** (`ctest --test-dir native\build\Release --output-on-failure`). Always run `ctest --test-dir native\build\Release --show-only` rather than guessing target names.
- Isolated `OMNITUNE_DATA_DIR` `OmniTune.exe --test-stream`: exit **0**.
- `--dump-parity` + `python native\parity\check_parity.py --dump ... --fixture native\tests\fixtures\settings-v0.2.1.json`: **84/84 passed**.
- Three `--perf` runs: HWND **73.3–86.3 ms**, working set **52.2–52.6 MB**, private bytes **46.1–46.9 MB**, EXE **8.56 MB** (well inside 250 ms / 95 MB / 25 MB budgets).
- Visually inspected `--screenshot` captures (`podcasts.png`, `social.png`, Cast modal `home.png`, plus earlier `settings.png`, `search.png`, `now-playing.png`, `sync-studio.png`, `remote-server.png`, `remote-qr.png`).

### Read these sources before changing code

1. `native\docs\PARITY.md` — chronological behavioral/parity ledger. Later checkpoint entries (3A–3H) supersede older notes; check current live/device verification limits before editing.
2. `native\parity\cli.json`, `native\parity\test-map.json`, and `native\parity\check_parity.py`.
3. v0.2.1 read-only baseline on `main`: `src\`, `tests\OmniTune.Tests\UnitTests.cs`, and `native\tests\fixtures\settings-v0.2.1.json`. Do not edit `main`.
4. Native Win32/D2D reference: `E:\GITHUB\Omnitune Windows\ShadeTube-0.14.5\ShadeTube-0.14.5\`.

### What is ALREADY implemented (do not duplicate or rewrite)

#### Core, audio, catalogs & Slice 1B
- CMake/MSVC C++20 app & setup targets, static CRT Release build, D3D11/DXGI flip swapchain, Direct2D 1.1, DirectWrite, WIC, frameless DPI-aware Win32 window.
- `AppPaths`, `Settings` (128 v0.2.1 keys, integer enums, UTF-8 BOM), `Secret`/DPAPI, i18n (`2633` strings / `11` languages), `Shortcuts` (56 actions), `CrashHandler` (`unreported.txt` toast recovery), `HistoryStore`, `PublicHostGuard` SSRF protection, WinHTTP proxy/bypass config.
- Audio DSP & Engine (`ot_audio`): 10-band & parametric EQ, AutoEq catalog search/cache/profile binding, silence trim, VoiceBoost, FFT spectrum, ReplayGain, WSOLA up to 3x, SmartOrder, previews, Multi-slot `AudioEngine` (`main`/`fade`/`preview`), WebM/Opus, Ogg Opus/Vorbis, MP4/M4A/AAC, fMP4, crossfade, AutoMix beat-grid/phrase planning, Tempo/BPM (`bpm.json`), Media Foundation CBR MP3 transcoder + SponsorBlock physical cuts + ID3v2.4 tags + shifted LRC output, background `DownloadQueue`, Radio PLS/M3U/ASX/HLS/AES-128/ADTS/MPEG-TS/ICY.
- Catalog APIs: Spotify Web/Internal Pathfinder + `SpotifyHashRegistry` + verified `sp_dc` switching + `SpotifyPlaylistTree` (`ot_spotify`); YouTube Music browse/search/home/album/artist/playlist/watch (`ot_ytmusic`); MusicBrainz/ListenBrainz/Wikidata/`ArtistGenresStore` (`ot_musicbrainz`); AI Artist filter (`Off`/`Mark`/`Hide`) & blocklist store (`ContentFilterStore`).

#### Slice 2 shell, settings & Windows integration (completed through 3D)
- Embedded assets (`ot_gfx` tokens, fonts Bricolage Grotesque & JetBrains Mono, icons, SVGs, noise texture, remote web assets).
- Routes implemented & wired: `Home` (Jump Back In, GitHub Support card w/ 30d dismiss, YTM Home shelves), `Search` (YTM/MusicBrainz/Lyrics category pills, pagination, AI filter badges, Queue), `Library` (History/Tracks/Albums/Artists tabs, List/Grid, sort), `Liked Songs` + `RichTrackTable` (custom columns, BPM filter, Camelot/Musical key, click sort, multi-select, batch Play Next/Queue/Snooze), `Playlists` (local create/edit/cover JPEG/drag reorder/Undo), `Downloads` (YouTube + local file), `Settings` (all controls: Output Device, Audio/Exclusive, Volume, EQ/AutoEq, Network Proxy + DPAPI `proxy.dat` + live test, Downloads, Podcast speech/stats, Sync on metered, New Release notifications, Genre lookup, Remote server/address/QR/revocation, AI filter, Video quality/official/remember, Lyrics options/sources, Shortcuts, Mini-player), `Now Playing`, `Equalizer`, `Theme Studio`, `Sync Studio`, `Podcasts`, `Social`.
- Windows shell (`ot_winshell` / Checkpoint 3D): `OMNITUNE_DATA_DIR` HKCU guard, theme-aware ThumbBar/JumpList icons, native tray + taskbar recreation, WinRT rich toast notifications (`256px` cover + Next/Like + DWM occlusion check), SMTC proxy, global/local hotkeys, crash recovery toast.

#### Slice 3 checkpoints already done (3E–3H)
- **3E (`ot_video`)**: Zero-copy Media Foundation DXVA2/D3D11 `SourceReader` (H.264/VP9/AV1) -> `VideoProcessorBlt` -> `ID2D11Bitmap1`, `TimeMap`, audio cross-correlation align, `SyncScheduler`, official-video picker modal & pop-out window (`video_decode_test`, `video_align_test`).
- **3F (`ot_lyrics`)**: Enhanced LRC + Apple/BetterLyrics TTML + KuGou KRC + NetEase YRC + Spotify color-lyrics + ID3v2 SYLT/USLT + MP4 `©lyr`, Genius/LRCLIB lyric-by-line search, 7-day negative cache, karaoke word sweep UI, fullscreen lyrics (`CoverBackdrop`), Wrong Lyrics picker modal, Kana/Cyrillic/Hangul/Japanese Kanji (`IFELanguage` STA) romanization & cache, 3-step Sync Studio with clipboard alignment (`lyrics_lang_test`, `lyrics_sync_test`, `lyrics_lrc_test`, `lyrics_provider_test`).
- **3G (`ot_remote`)**: WinSock2 `WSAPoll` Phone Remote HTTP/SSE `/api/events` server, DPAPI `remote.dat` (`kMaxDevices = 16`), backoff throttle, DNS-rebinding `403`, `/theme.css` + embedded fonts/icons, `/api/pair`/`state`/`cmd`/`library`/`search`/`album`/`playlist`/`artist`/`cover`, Nayuki QR modal & Settings device revocation (`remote_test`).
- **3H (`ot_cast`, `ot_social`, `ot_podcasts`)**:
  - Cast (`ot_cast`): SSDP + mDNS discovery, `CastMediaServer` HTTP byte-range + MF WAV fallback, Chromecast CASTV2 Schannel TLS (`CC1AD845`) + DLNA/Sonos UPnP SOAP control, PlayerBar `Cast` button & modal (`--open-card cast`), local/Cast playback handoff (`cast_test`).
  - Social (`ot_social`): E2E AES-256-GCM MQTT 3.1.1 Listen Together rooms (anti-replay, clock drift, kick/ban, invite rotate, 10-min DPAPI resume) & Taste Blend (`blends.dat`, 180d/60d profile decay, FNV-1a dedup, 70/30 cubic match %, 50-row mix, MQTT sync) + `Social` route (`social_test`).
  - Podcasts (`ot_podcasts`): iTunes Search & Top Charts, `xmllite` RSS/Podlove/Podcasting 2.0 XML + 30m cache, JSON chapters + jump UI, downloader with Win32 `INetworkCostManager` metered guard, OPML 2.0 import/export, `SavedTimeMs` speech tracking + `Podcasts` route (`podcasts_test`).

### Remaining work — finish in sequential checkpoints

Audit existing code before extending it, and record offline/loopback/mock limits honestly:

1. **Checkpoint 3I — Companion Pages, Analytics Import UI & Remaining UI Polish**
   - Interactive user/artist **Profile** page, full **SmartLists** (dynamic playlists & saved rules), and nested **RuleLists** visual rule builder + JSON import/export UI (audit `core/RuleLists` or add missing engine/UI).
   - Animated 10-slide **Year Review** (Stats/Wrapped summary across history + generated playlist export to local/Spotify).
   - **Credits / Genius** metadata & facts sheet from `ot_spotify` / `ot_musicbrainz` / `ot_lyrics`.
   - Dedicated **Artist page** (banner/bio/top songs/albums/singles/similar artists/events, reachable from Search/Library/Now Playing artist links) & **Service Playlist Importers** (YouTube Music / Deezer / Apple Music / TIDAL import UI).
   - **StationMix / ListenBrainz Radio** interactive generator route/drawer & visual **SmartOrder arc / Analyse Now** bulk BPM scanner progress UI.
   - **Analytics Import UI**: Settings/Library UI for CSV/TSV/TXT/JSON/JSONL/ZIP Last.fm & ListenBrainz file imports (already implemented in `HistoryStore`) + network username import & per-source clear buttons.
   - **Theme Studio WCAG audit**: verify interactive contrast readout badges / warnings on custom accents & presets.
   - Add CTest unit + `ui_shell_test` coverage, capture & visually inspect `--screenshot` PNGs, pass full gate, commit 3I.

2. **Slice 4A — Full Themed Native Setup Wizard (`OmniTuneSetup.exe`)**
   - Replace current setup MessageBox flow with the planned themed Direct2D/Win32 wizard window supporting Light/Dark theme, Reduce Motion, `--lang=` localization, install path picker, start-menu/desktop/autostart checkboxes, progress/error/cancel (**1602**), interactive uninstall + `RemoveData` confirmation, accessibility/Tab navigation, and `--screenshot` support for setup screens. Add setup wizard UI/CLI tests.

3. **Slice 4B — In-App Updater**
   - Delayed startup GitHub Release check (`updateCheck`, `lastUpdateCheck`), release notes dialog, skipped version persistence (`skippedVersion`), ZIP download to temp with progress & cancel, asset freshness & PE64 publisher/product/version verification, staging + launching setup with `--updated` post-update banner flow. Add CTest suite with mocked GitHub API & synthetic PE/ZIP verification.

4. **Slice 4C — Real `OTSETUP1` Self-Extracting Package E2E Verification**
   - Produce a test installer package combining real `OmniTuneSetup.exe` + ZIP payload (`OmniTune.exe`, unbundled `OmniTuneSetup.exe`) + `OTSETUP1` 64-byte trailer + BCrypt SHA-256, and exercise isolated temp-root `/S` install, upgrade, `/UNINSTALL` (including installed helper deferred self-delete test path / isolated verification), and `/REMOVEDATA` safety without touching the user's real `%LOCALAPPDATA%\OmniTune`.

5. **Slice 4D — Slice 1B Limits Audit, Final Parity Audit & Packaging Cutover**
   - Re-verify all 52+ CTests, every row of `native\parity\test-map.json`, `--test-stream`, `check_parity.py` (84/84), audio/video/radio/UI/setup edges, and audit every known hardware/live-network limit (note: no physical Chromecast/Sonos/DLNA hardware, public MQTT brokers, live radio stations, DAC hotplug transitions, or external phone browser were tested automatically unless exercised).
   - **ONLY after full parity audit passes**: update `tools\package.ps1` and `.github\workflows\release.yml` to build/bundle native `OmniTune.exe` + `OmniTuneSetup.exe` (`OTSETUP1` package).
   - Capture final side-by-side 3-run perf table: **Native (`OmniTune.exe`)** vs **ShadeTube 0.14.5** vs **.NET 10 OmniTune v0.2.1** (HWND ms, working set MB, private MB, EXE/bundle MB).

### Required work protocol and gate (after every checkpoint)

1. Stay on `native-cpp-rewrite`; never edit `main` or `.NET` sources/tests.
2. Validate edited JSON (`python -m json.tool native\parity\test-map.json`) and run `git diff --check`.
3. Build Release: `.\native\build.bat Release`, then run full `ctest --test-dir native\build\Release --output-on-failure` (never filter out suites for final gate).
4. Use unique isolated `OMNITUNE_DATA_DIR` under `%TEMP%` (never touch real `%LOCALAPPDATA%\OmniTune`; verify no reparse points before cleanup):
   - `native\build\Release\src\app\OmniTune.exe --test-stream` (exit 0; retry once on transient googlevideo 403)
   - `--dump-parity <dump.json>` + `python native\parity\check_parity.py --dump <dump.json> --fixture native\tests\fixtures\settings-v0.2.1.json` (84/84 PASS)
   - 3x `--perf` (HWND <= 250 ms, WS <= 95 MB, EXE <= 25 MB; record private bytes)
   - `--screenshot` for modified UI routes and visually inspect every PNG via `read_file`.
5. Update `native\parity\test-map.json`, `native\docs\PARITY.md`, and this handoff prompt, then commit cleanly.

Start immediately with **Checkpoint 3I** (Companion Pages & Analytics Import UI).

---

## End of copy-ready prompt
