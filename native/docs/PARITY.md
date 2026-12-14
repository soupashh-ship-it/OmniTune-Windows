# OmniTune native rewrite — behavioural contract & parity ledger

Oracle: **OmniTune v0.2.1**, commit `cff3c65` (tag `v0.2.1`). Branch `native-cpp-rewrite`.
Everything the native build must reproduce is specified here or in the machine-readable files under
`native/parity/`. If a Phase gate and this document disagree, this document wins until it is updated.

## Current snapshot (2026-12-14)

The `.NET` `main` baseline remains **`cff3c65e62e3469ccb4c16171eebeceef2577a7e` / v0.2.1**. On
`native-cpp-rewrite`, Checkpoint **3I** and Slice 4 **4A–4D** are implemented, audited, and documented. Release build
succeeded; full CTest **57/57 PASS**; every registered CTest has a row in `native/parity/test-map.json`; isolated
`--test-stream` passed; settings/CLI parity passed **84/84**; and all three native `--perf` samples met the
250 ms / 95 MB / 25 MB budgets. The final audit, screenshots, limits, and side-by-side measurements are recorded at
the end of this document. Native release packaging is wired into `tools/package.ps1` and the Windows release
workflow. No GitHub release was published during this work.

`native/docs/GEMINI_HANDOFF_PROMPT.md` is the copy-ready final-state handoff. Read it with this behavioral ledger,
`native/parity/cli.json`, `native/parity/test-map.json`, the v0.2.1 source/tests, and the ShadeTube 0.14.5 reference.
Entries before the final audit section are chronological checkpoint notes; their pending statements describe the
state at that time.

## 1. Where user data lives (must not change)

Resolution order, identical to `AppPaths.cs`:

1. `OMNITUNE_DATA_DIR` (whole path used verbatim — this is what sandboxed test runs set)
2. `portable.txt` next to `OmniTune.exe` → `<exe dir>\data`
3. `%LOCALAPPDATA%\OmniTune`

The full path table is implemented in `native/src/core/AppPaths.h` and pinned by `paths_test`.
Account-scoped state lives in `accounts/<sanitized id>/`, where the id keeps `[A-Za-z0-9_-]` and every other
character becomes `_` (v0.2.1 `AccountFile`). Secrets are DPAPI blobs (`spotify.dat`, `proxy.dat`,
`scrobble.dat`, `jam-host.dat`, `jam-guest.dat`, `blends.dat`, `remote.dat`), CurrentUser scope, UTF-8 plaintext.

## 2. settings.json

* 128 keys at v0.2.1 (133 property slots minus the 5 nested `WindowPlacementData` fields).
* camelCase, case-insensitive on read, **UTF-8 BOM written**, BOM tolerated on read (and the BOM must not break
  parsing).
* Enums are **integers**, not strings: `repeat`, `quality`, `accentMode`, `theme` (v0.2.1 has no
  `JsonStringEnumConverter`). Writing them as strings would silently change user data.
* Unknown keys are dropped on load (same as deserialising into `AppSettings`); missing keys take defaults.
* `eqGains` must be exactly 10 numbers, otherwise it resets to ten zeros (`AppSettings.LoadOrCreate`).
* `region` defaults to the OS region (`RegionInfo.CurrentRegion`), not a constant.
* Corrupt file → copy to `settings.json.corrupt.<unixSeconds>`, start from defaults, keep going.
* Saves are atomic (`<file>.tmp.<pid>` → rename) and debounced 500 ms.

`native/parity/settings-*.json` (from `--dump-parity`) is diffed against the oracle by `check_parity.py`.
Real v0.2.1 data is the fixture: `native/tests/fixtures/settings-v0.2.1.json` (BOM included).

## 3. Keyboard shortcuts

56 actions, same ids / labels / categories / default keys / flags as `ShortcutsService.cs`, including
`friend-activity` = `Ctrl+Shift+A` and `listen-together` = `Ctrl+Shift+J`. Built-in defaults must have **zero
collisions** (v0.2.1 asserts exactly this); `normalize()` unbinds a colliding default rather than the override.
Global shortcuts require Ctrl/Alt/Win or F1–F12; Tab/Esc/Enter/Menu and Alt+F4 are reserved; media keys are
reported as already global. Overrides live in `settings.json` under `"shortcuts"`, keyed `id` (in-app) and
`global:id` (global). Standard keys are never rewritten by `ToUnicodeEx` (`resolveVirtualKey`).

## 4. UI languages

11 selectable languages: `en`, `tr`, `de`, `es`, `fr`, `pt`, `ru`, `uk`, `id`, `ja`, `ko`.
Only **10 catalogs ship** (`assets/i18n/*.json`) — `tr` is a *virtual* locale: `en.json` is keyed by Turkish
phrases, so Turkish lookups hit their own keys, with the curated English→Turkish map (`ExtraEnToTr`) as fallback.
`en.json` holds 2770 entries (2633 plain strings + plural objects). CLDR categories: `ru`/`uk` use one/few/many,
`fr`/`pt` use one/other, `ja`/`ko`/`id`/`tr` are always `other`. Every string is rewritten
`ShadeTube` → `OmniTune` before display.

## 5. CLI and diagnostics

See `native/parity/cli.json`. The Phase 1 gate uses `--test-stream` (exit 0) and `--dump-parity <dir>`;
`--dump-paths` exists for migration support. Setup flags and MSI exit codes (`0`, `1`, `87`, `1602`, `1618`)
are specified there too, and `parseSetupArgs` is already tested against them.

## 6. Test ledger

`native/parity/test-map.json` maps each of the 12 v0.2.1 xUnit tests to its native CTest. Phase labels follow the
rewrite plan: core/audio/containers/SSRF/history are Phase 1, setup parity is Phase 4, and UI, lyrics, analytics and
asset rows land with their respective phases. The table is representative; native slice tests are listed in the
checkpoint entries and final audit below. The current Release tree registers 57 CTest tests, and all 57 registered
names are covered by the map.

| Representative CTest | Ports | Phase |
|---|---|---|
| `paths_test` | AppPaths resolution, sanitization | 1 |
| `settings_test` | schema, migration, BOM, damaged files, real fixture | 1 |
| `shortcuts_test` | action table, zero-collision defaults, VK resolution | 1 |
| `ssrf_test` | PublicHostGuard (address classes, scheme, localhost) | 1 |
| `containers_test` | ProgressiveBuffer growth/restart, AudioCache naming + FNV-1a | 1 |
| `dsp_test` | EQ headroom, 5 ms limiter ceiling, WSOLA 3.0x clamp | 1 |
| `dsp_audio_test` | EQ response, parametric EQ, speech DSP, spectrum, ReplayGain, WSOLA, preview windows | 1 |
| `history_test` | last.fm CSV import, per-source removal, on-disk shape | 1 |
| `setup_test` | setup args/validation, version compare, Zip-Slip containment | 4 |
| `setup_payload_test` | OTSETUP1 footer/metadata, streamed SHA-256 verification, tamper rejection | 4 |
| `tempo_test` | onset-grid BPM estimate, Media Foundation mono PCM analysis, `bpm.json` upsert/cancel | 1B |
| `automix_test`, `radio_test`, `transcoder_test` | beat-grid transitions, live stream formats, MP3/SponsorBlock output and settings-driven download jobs | 1B |
| `playlist_test` | local playlist file compatibility, metadata preservation, track edits and undo reinsertion | 2 |
| `theme_tokens_test`, `embedded_assets_test` | theme contrast, embedded SVGs | 2 |
| `lyrics_lang_test`, `lyrics_sync_test`, `analytics_import_test`, `smartorder_test`, `video_align_test` | language detect, lyric timing editor, Last.fm text import, harmonic ordering, sync math | 3 |

## 7. Module ownership

Native module ← reference implementation (ShadeTube 0.14.5 is architecture parity, not extra scope):

| Native | Source of truth |
|---|---|
| `src/core` | `st_core` (Paths/Settings/Secret/Http/Proxy/I18n/Log/CrashHandler) |
| `src/audio` | `st_audio` + `st_player` (WASAPI, DSP, cache, progressive buffer) |
| `src/gfx` (Phase 2) | `st_gfx` (D2D 1.1 swapchain, spring scroll, themes) |
| `src/ui` (Phase 2–3) | `st_ui` (pages, mini player, command palette, focus rings) |
| `src/video` (Phase 3) | `st_video` (MF source reader, DXVA, AudioAlign, SyncScheduler) |
| `src/services` (Phase 3) | `st_spotify`, `st_ytmusic`, `st_lyrics`, `st_cast`, `st_app` companion features |

## 8. Phase 1 status (measured, not estimated)

Verified on this machine (MSVC 19.44.35230, Windows SDK 10.0.26100.0, CMake 4.4.4, Ninja 1.13.2, Release `/MT`):

* `ctest`: **8/8 passed** (`containers`, `dsp`, `history`, `paths`, `settings`, `setup`, `shortcuts`, `ssrf`).
* `OmniTune.exe --test-stream`: **exit 0** — data dir, settings (128 keys), i18n (11 languages / 2633 strings),
  56 shortcut actions with 0 default collisions, 7 WASAPI render devices, shared open at 48 kHz/2 ch,
  4800 frames rendered, file-mapped buffer, cache naming.
* Binary: **524,288 bytes** (Phase 1 has no UI yet; the 25 MB target is a Phase 4 measurement).

### Baseline gaps recorded at fdb4170

These notes describe the initial Phase 1 checkpoint. Later slice status below supersedes them where it records a
completed implementation or a newer verification result.

1. **YouTube extraction is not wired.** `--test-stream` proves core/audio/buffer health and does not yet resolve
   a real stream. `external/YoutubeExplode` (the C++ port used by ShadeTube) is the intended dependency.
2. **Exclusive WASAPI** is implemented (format probing + explicit conflict error) but only *shared* mode is
   exercised by the diagnostic on this machine.
3. **DSP breadth at this baseline**: only EQ, limiter and basic WSOLA had landed. Tempo, AutoMix, parametric EQ/AutoEq,
   SpeechDSP, ReplayGain and the FFT spectrum tap are covered by the later audio-slice entries below.
4. **No UI, video, remote, casting or setup UI yet** — Phases 2–4.
5. **No reflection-based oracle dumper yet.** The migration fixture is a copy of real v0.2.1 user data
   (`native/tests/fixtures/settings-v0.2.1.json`), and `--dump-parity` + `check_parity.py` pin the native side
   (84 checks currently pass). A reflection dumper that regenerates the schema straight from `AppSettings` is
   worth adding before the settings surface grows again.

## Phase 2 status (shell)

The window layer is live: frameless per-monitor-DPI-aware `HWND` (custom `WM_NCCALCSIZE` / `WM_NCHITTEST`),
Direct3D 11 device + DXGI flip-model swapchain with a Direct2D 1.1 context bound to the backbuffer, DirectWrite text,
WIC PNG capture, and the theme tokens read from the same `assets/tokens/*.json` the WPF build ships.

The current shell has routes for `home`, `search`, `library`, `liked-songs`, `playlists`, `downloads`, `settings`,
`now-playing`, `equalizer`, `theme-studio`, and `sync-studio`. Implemented route work includes local history and
playlists, liked local tracks, a Downloads queue, YouTube catalog search/queueing, Spotify WebView2 auth foundations,
basic local playback, a 10-band EQ with AutoEq search/response data, Theme Studio, LRC Sync Studio, and several
keyboard, scroll, mini-player, toast, shimmer, backdrop, and motion features. The route names do not imply full parity:
the Settings page still lacks many v0.2.1 controls, remote/cloud playback services and the rich TrackTable are
incomplete, artwork-backed playback is limited, and several primary pages and companion services are not present.
The Network & Proxy Settings editor is now wired to `settings.json` and DPAPI `proxy.dat`, and verified against an
offline loopback mock HTTP proxy with Basic auth; Settings still lacks several remaining v0.2.1 controls, and SOCKS5
proxying lacks a local WinHTTP bridge.

`--home --screenshot <dir>` renders a frame for each supported route to `<dir>/<route>.png`; `--perf` prints cold-start
and idle footprint. The table below records the **original Slice 2A checkpoint** on the development machine, not the
current binary:

| Metric | Native (3 runs) | ShadeTube 0.14.5 | OmniTune v0.2.1 |
| --- | --- | --- | --- |
| Cold start to first HWND | 67.6 / 67.9 / 69.2 ms | 140-206 ms | 1,140-1,166 ms |
| Idle working set | 43.7-44.1 MB | 76.8-77.2 MB | 452-457 MB |
| Idle private bytes | 41.3-41.5 MB | 57.0-57.1 MB | 295-298 MB |
| EXE size | 0.90 MB | 19.1 MB | 89.0 MB |

### Slice 2A (embedded assets and theme tokens)

Windows CMake generates an `.rc` file for every executable that needs resources. It embeds all files under `assets/`
as named RCDATA entries relative to that directory, excludes development-only `_name` files, and installs `app.ico` as
resource 1. `core::resources::load` returns process-lifetime views into the image. The main app uses the embedded
theme and i18n resources by default; `OMNITUNE_ASSETS_DIR` remains an explicit authoring override. The window class
uses the embedded icon.

`embedded_assets_test` verifies 6 brand SVGs and 12 equalizer frames with XmlLite, along with fonts, icons, tokens,
i18n, noise texture and remote web files. It also creates a DirectWrite in-memory font collection from the embedded
Bricolage Grotesque and JetBrains Mono files. `Renderer` uses those families for interface and monospace text when
the required DirectWrite interfaces are available, with installed system fonts as a fallback. `theme_tokens_test`
checks both token palettes and all seven built-in themes for distinct background/skeleton colors and at least 4.5:1
accent text contrast.

Verified Slice 2A gate: Release build succeeded; full CTest **23/23 PASS**; `--test-stream` exit 0; parity
**84/84 PASS**; screenshots for all five existing routes captured and visually inspected; three `--perf` runs
measured HWND **72.5-77.9 ms**, working set **43.9-44.2 MB**, private bytes **42.1-42.5 MB**, EXE **5.22 MB**.
The screenshots still show the existing route placeholders outside Home; interactive page widgets and the full UI
engine remain later Phase 2 work. The Spotify WebView2 sign-in foundation is documented under Slice 2M; live account
authentication is not covered by the headless tests.

### Slice 2B (shell input)

Sidebar rows now switch routes on click. `Ctrl+K` opens and focuses the Search field; text entry, backspace and Escape
work through the Win32 message loop. `ui_shell_test` covers route hit areas and this focus/query state. Search results
and the library, settings and now-playing pages still need their native services and widgets.

Verified Slice 2B gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **24/24 PASS**;
`--test-stream` exit 0; parity **84/84 PASS**; five route screenshots refreshed and the Search layout visually
inspected; three `--perf` runs measured HWND **69.6-77.6 ms**, working set **43.9-44.1 MB**, private bytes
**42.3-42.5 MB**, EXE **5.22 MB**.

### Slice 2C (embedded DirectWrite fonts)

The embedded font files are registered from executable resources in a DirectWrite in-memory loader. DirectWrite
groups them by their typographic family names on supported Windows versions; the runtime resolves the collection's
family names and keeps a legacy-family fallback for older DirectWrite versions. Interface text uses Bricolage
Grotesque and the Home monospace kicker uses JetBrains Mono; other system fonts remain the fallback when embedded
fonts cannot be initialized.

Verified Slice 2C gate: Release build succeeded; focused `embedded_assets_test` **1/1 PASS**; full CTest **24/24 PASS**;
`--test-stream` exit 0; parity **84/84 PASS**; screenshots for all five routes refreshed and visually inspected;
three `--perf` runs measured HWND **66.8-71.4 ms**, working set **45.5-45.7 MB**, private bytes **43.2-43.6 MB**,
EXE **5.22 MB**.

### Slice 2D (Downloads queue)

The Downloads route opens a Win32 audio-file picker or accepts a YouTube URL/video ID and enqueues it through
`DownloadQueue`. The remote worker resolves title/channel and an audio-only stream, fetches into the verified audio
cache, then runs the same settings-driven MP3 transcode or original copy path. Queue rows show progress, completion
and failure, and allow cancellation while queued or running. `ui_shell_test` covers route, URL focus/Enter/Queue,
local add-file and cancel hit targets; `stream_test` covers URL normalization; `transcoder_test` covers injected remote
source handoff, metadata, quality/cancellation forwarding, verified-cache reuse and output. The screenshot gate checks
the empty-queue view. CTest does not drive the Win32 clipboard or prove a live YouTube URL through the queue UI.

Verified Slice 2D gate: Release build succeeded; focused `ui_shell_test` and `transcoder_test` **2/2 PASS**; full CTest
**24/24 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; the Downloads route screenshot was captured and visually
inspected; three `--perf` runs measured HWND **75.9-79.3 ms**, working set **51.1-51.2 MB**, private bytes
**43.3-43.6 MB**, EXE **5.36 MB**. The headless gate tests route actions and the queue service; it does not drive the
Win32 file picker or verify a hardware audio endpoint.

Verified Slice 2D YouTube-link continuation: Release build succeeded; focused `ui_shell_test`, `stream_test`, and
`transcoder_test` passed; full CTest **24/24 PASS**; `--test-stream` exited 0 on retry after one live Googlevideo 403;
parity **84/84 PASS**; the Downloads screenshot was captured and visually inspected; three `--perf` runs measured
HWND **76.9-79.9 ms**, working set **51.2-51.4 MB**, private bytes **43.5-43.9 MB**, EXE **5.41 MB**. The queue test
uses an injected offline resolver; the separate live stream diagnostic resolved, downloaded, reused and decoded an
audio-only stream. The interactive URL/clipboard-to-queue path was not exercised end to end.

### Slice 2E (YouTube video search)

The Search route submits queries to `YouTubeCatalogSearch`, which debounces edits by 300 ms, performs YouTube video
search on a background worker, cancels stale requests and publishes only results for the current query. Rows show
video title, channel and duration; Queue buttons and `Shift+Enter` enqueue a result into Downloads. Ctrl+V pastes into
the active Search or Downloads field. `youtube_search_test` injects a deterministic search callback to cover trimming,
debouncing, stale-query cancellation and result publication. Its opt-in `--live` run returned 20 results for “Daft Punk
One More Time”; the normal CTest suite remains offline.

Verified Slice 2E gate: Release build succeeded; focused `youtube_search_test` and `ui_shell_test` **2/2 PASS**; full
CTest **25/25 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; the Search empty-state screenshot was captured and
visually inspected; three `--perf` runs measured HWND **77.0-80.3 ms**, working set **51.1-51.4 MB**, private bytes
**43.7-43.8 MB**, EXE **5.47 MB**. The Search screenshot does not contain live results, and the UI test covers queue
selection state without driving an interactive Win32 session. Search uses YouTube’s video endpoint; a dedicated Music
browse/search surface and thumbnail art remain future work.

### Slice 2F (Library history)

The Library route reads the existing v0.2.1 `history.json` through `HistoryStore`, shows recent track/artist/album
records and toggles between newest-first and A-Z order. The app only reads this file for the view. An isolated fixture
with two plays produced the inspected Library screenshot. `ui_shell_test` covers the sort-toggle hit target; existing
`history_test` covers the persisted record shape. The route does not yet provide playlist management, full library
sorting, or playback actions.

Verified Slice 2F gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **25/25 PASS**;
`--test-stream` exit 0; parity **84/84 PASS**; the Library screenshot with isolated history data was captured and
visually inspected; three `--perf` runs measured HWND **77.1-80.3 ms**, working set **51.1-51.4 MB**, private bytes
**43.2-43.5 MB**, EXE **5.51 MB**.

### Slice 2G (download settings)

Settings now exposes MP3 output bitrate (320/256/192/128 kbps or Original) and SponsorBlock segment removal. A change
updates the live `Settings` document, so the next queued download uses it; the existing 500 ms dirty-save path flushes
on the app timer and on exit. `ui_shell_test` checks both controls update the view state, and the Settings screenshot
was captured with isolated defaults. Interactive click-to-disk persistence is not covered by CTest; the other v0.2.1
settings groups remain to be built.

Verified Slice 2G gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **25/25 PASS**;
`--test-stream` exit 0; parity **84/84 PASS**; the Settings screenshot was captured and visually inspected; three
`--perf` runs measured HWND **78.3-79.4 ms**, working set **51.2-51.4 MB**, private bytes **43.4-44.0 MB**, EXE
**5.51 MB**.

### Slice 2H (local playback and Now Playing)

Completed Downloads expose a Play action that passes the resolved track title, artist, duration and output path to
`PlaybackController`. The controller opens the file through `AudioEngine`, converts its PCM to the stereo WASAPI render
provider and honors the saved output device, exclusive-mode preference and volume. Now Playing and the persistent
player bar provide pause/resume, stop, seek and progress; mono is duplicated and common multichannel layouts are mixed
to stereo, and duration metadata is used when the container has no duration.
`ui_shell_test` covers the Play and transport hit targets, and `transcoder_test` checks remote queue metadata survives
into the row snapshot. The isolated Now Playing screenshot shows the empty state. CTest does not open a real track via
the controller or exercise physical output, exclusive-mode ownership, or device hotplug.

Verified Slice 2H gate: Release build succeeded; focused `ui_shell_test` and `transcoder_test` **2/2 PASS**; full CTest
**25/25 PASS**; isolated `--test-stream` exit 0 (the first fetch returned a transient Googlevideo 403; a fresh-data retry
passed); parity **84/84 PASS**; the Now Playing empty-state screenshot was captured and visually inspected; three
`--perf` runs measured HWND **85.9-100.0 ms**, working set **46.5-46.7 MB**, private bytes **43.4-43.7 MB**, EXE
**5.53 MB**.

### Slice 2I (audio output settings)

Settings enumerates the active WASAPI render endpoints and cycles between Windows Default and each available device.
It also saves the selected device ID/name, exclusive-mode preference and volume in the existing v0.2.1 settings keys.
Volume changes apply to the current playback; output-device and exclusive-mode changes apply the next time playback
starts. `ui_shell_test` covers device selection, volume slider mapping and exclusive-mode toggle state. The Settings
screenshot was captured with Windows Default selected. Device removal/reconnect and persisted UI edits are not driven
by CTest.

Verified Slice 2I gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **25/25 PASS**;
isolated `--test-stream` exit 0; parity **84/84 PASS**; the updated Settings screenshot was captured and visually
inspected; three `--perf` runs measured HWND **81.8-87.2 ms**, working set **46.7-46.9 MB**, private bytes
**43.4-43.6 MB**, EXE **5.53 MB**.

### Slice 2J (10-band EQ editor)

Settings links to an Equalizer route with enable control, preamp slider and ten band controls covering 31 Hz to 16 kHz.
Band and preamp values use half-decibel steps, persist to the existing `eqEnabled`, `eqPreampDb`, `eqGains` and
`eqPreset` keys, and update `AudioEngine::setEqualizer` for current playback. The response plot interpolates the stored
band gains. `ui_shell_test` covers route navigation, enable state and band click mapping; the EQ screenshot was
captured and inspected. The AutoEq catalog picker, exact filter-response plotting, and per-device playback routing
were added in the later AutoEq checkpoint below; physical playback with a selected correction profile remains
unverified.

Slice 2J gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **25/25 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; the Equalizer screenshot was captured and visually inspected.
Three `--perf` runs measured HWND **83.1-86.3 ms**, working set **46.5-46.8 MB**, private bytes **43.3-43.7 MB**,
and EXE **5.54 MB**. The test covers settings persistence values and UI interaction; it does not exercise a physical
audio endpoint with EQ enabled.

### Slice 2K (download folder setting)

Settings now shows the effective download folder and opens the Windows folder picker. A selected folder is saved to the
existing `downloadsDir` key; subsequent queue jobs already read that setting from their enqueue-time settings snapshot.
`ui_shell_test` verifies the Settings hit target raises the folder-selection request, and `transcoder_test` covers
settings-driven output paths. The headless UI test does not open the Windows picker or drive accept/cancel and selected
path persistence end to end.

Slice 2K gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **25/25 PASS**;
isolated `--test-stream` first received a transient Googlevideo 403 and passed on a fresh-data retry; parity
**84/84 PASS**; the Settings screenshot was captured and visually inspected. Three `--perf` runs measured HWND
**83.7-91.2 ms**, working set **46.7-46.8 MB**, private bytes **43.3-43.7 MB**, and EXE **5.55 MB**.

### Slice 2L (theme mode setting)

Settings cycles the existing integer `theme` preference through Dark (`0`), Light (`1`) and System (`2`). The palette
reloads from the embedded theme tokens immediately; System reads the current Windows AppsUseLightTheme value when
selected. `ui_shell_test` covers the Dark-to-Light-to-System state cycle. In System mode, `WM_SETTINGCHANGE` and
`WM_THEMECHANGED` reload the palette. Dark and Light Settings screenshots were captured and inspected; a live Windows
theme change was not driven end to end.

Slice 2L gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **25/25 PASS**;
isolated `--test-stream` exit 0; parity **84/84 PASS**; dark and light Settings screenshots were captured and visually
inspected. After the System-theme broadcast refresh change, three `--perf` runs measured HWND **81.4-88.7 ms**,
working set **46.8-46.9 MB**, private bytes **43.4-43.9 MB**, and EXE **5.55 MB**.

### Slice 2M (Spotify WebView2 sign-in)

Settings now starts a Spotify sign-in window backed by the pinned WebView2 SDK's static loader. The window runs on a
dedicated COM STA with a per-attempt temporary browser profile, reads only the `sp_dc` cookie for
`https://open.spotify.com`, then closes and removes that profile. Native auth generates the v0.2.1 Web Player TOTP,
validates the resulting bearer token with `/v1/me`, and only then writes the camelCase account document into the
existing DPAPI-protected `accounts/<id>/spotify.dat` path. Startup restores the configured account or falls back to
the first saved account, and legacy `accounts/*.spdat` records are migrated to per-account files. The loader is linked
statically (`OmniTune.exe` has no `WebView2Loader.dll` import); the Evergreen WebView2 Runtime is still required.

`spotify_auth_test` checks Base32 decoding, an RFC TOTP vector, and the v0.2.1 account JSON shape. `ui_shell_test`
covers the Settings request and busy-state hit target. Neither test opens WebView2 or exercises Spotify network
requests, cookie capture, DPAPI migration, or a live account sign-in; no Spotify credentials were entered during this
checkpoint.

Slice 2M gate: Release build succeeded; full CTest **26/26 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; the Settings screenshot was captured and visually inspected; the PE import table contains no
`WebView2Loader.dll` dependency. Three `--perf` runs measured HWND **79.2-83.7 ms**, working set **46.9-47.1 MB**,
private bytes **43.5-43.8 MB**, and EXE **5.68 MB**.

### Slice 2N (safe Spotify account switching)

Settings exposes a Switch account action when at least two saved accounts are available. It cycles through the sorted
account list, loads the target's DPAPI record, and validates its `sp_dc` session and `/v1/me` identity on a worker
thread. The active account ID and label change only after the returned profile ID matches the saved target; network,
expired-session, and identity failures leave the previous account selected. The button is disabled while sign-in or
switch validation is already running.

`ui_shell_test` verifies the next-account request, that the current ID remains selected while validation is pending,
and that a second request is ignored while busy. `spotify_auth_test` rejects an incomplete saved account before any
network call. The headless suite does not exercise a successful or failed Spotify network switch, nor does it create
multiple DPAPI account records.

Slice 2N gate: Release build succeeded; full CTest **26/26 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; Settings screenshot captured and visually inspected; three `--perf` runs measured HWND **76.8-89.2 ms**,
working set **46.8-47.1 MB**, private bytes **43.6-43.9 MB**, and EXE **5.70 MB**.

### Slice 2O (command palette)

`Ctrl+K` opens a modal palette without leaving the current route. Arrow keys select actions; Enter opens a route or
focuses a matching Library history record, and Escape or a click outside closes the panel. Fuzzy subsequence matching
filters route actions and local listening history, while five session recents appear when the query is empty. Queries
of two or more characters use the existing debounced `YouTubeCatalogSearch`; video matches appear above local matches
and `Shift+Enter` queues the first video. Ctrl+V pastes into the palette query. `ui_shell_test` covers typing,
backspace, close/reopen, route recents, fuzzy Library selection, arrow navigation, and video queue metadata. The
overlay was visually inspected in the native window and screenshots for all seven current routes were captured and
inspected. The network-backed search was not typed through the live window; its 300 ms debounce and stale-result
handling remain covered by `youtube_search_test`.

Slice 2O gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; seven route screenshots plus the live command-palette overlay were
visually inspected; three `--perf` runs measured HWND **76.0–110.5 ms**, working set **48.9–49.1 MB**, private bytes
**43.7–44.3 MB**, and EXE **5.72 MB**. Recent palette picks are in-memory for the current app session.

### Slice 2P (WaveSeekBar)

The Now Playing page and global player bar share a seek renderer with buffered and played progress, a position knob,
chapter tick marks, and a hover pill showing the preview timestamp and the nearest preceding chapter title. Pointer
hover previews update on both surfaces; clicking either surface focuses it. While focused, Left/Right seek by 5 seconds,
PageUp/PageDown by 30 seconds, Home/End go to the bounds, and Escape clears focus. The current `PlaybackController`
opens local files, so `playbackBufferedMs` marks the known local duration as available; it is not a network-stream
buffer measurement. Chapter rendering and lookup are covered with supplied shell state, but podcast chapter metadata
is not yet connected to playback.

Slice 2P gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; screenshots for all seven routes rendered and visually inspected;
three `--perf` runs measured HWND **84.5–115.7 ms**, working set **48.1–48.6 MB**, private bytes **43.3–43.9 MB**, and
EXE **5.72 MB**.

### Slice 2Q (ToastHost)

`ToastHost` paints a bottom-right stack of at most three messages above the player bar. New messages evict the oldest;
deadlines expire through the existing 200 ms app refresh timer. Info, success, and error toasts use distinct accent
colors. The shell test covers the three-item bound, insertion order, kind, and expiry at exact deadlines. The app emits
toasts for invalid video links, Spotify auth success/failure, and download completion/failure. A live native-window QA
pass triggered an invalid-link toast and confirmed its placement above the player bar.

Slice 2Q gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0 (one fresh media fetch returned a transient YouTube CDN 403, then passed on retry); parity
**84/84 PASS**; all seven route screenshots were rendered and visually inspected; the live error toast was visually
inspected; three `--perf` runs measured HWND **83.3–97.2 ms**, working set **48.2–48.3 MB**, private bytes
**43.3–43.6 MB**, and EXE **5.72 MB**.

### Slice 2R (Search shimmer skeletons)

While catalog Search is loading, the route paints three result-row skeletons with the theme's skeleton base and shine
tokens. A 1.5-second sweep advances on an 83 ms Win32 timer while Search remains active and loading; the timer stops
when results arrive, an error replaces the loading state, the route changes, or the app exits. `ui_shell_test` checks
the normalized shimmer phase at 0, 750, 1,500, and 2,250 ms. The seven-route screenshot pass showed Search idle; an
active network-loading shimmer was not captured in the live window.

Slice 2R gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; screenshots for all seven routes rendered and visually inspected
(Search idle); three `--perf` runs measured HWND **85.9–88.4 ms**, working set **46.1–46.2 MB**, private bytes
**43.1–43.5 MB**, and EXE **5.72 MB**.

### Slice 2S (Command palette focus scope)

The command palette now traps Tab and Shift+Tab across its query and result rows. Forward and reverse traversal wrap
within the modal; Up/Down moves the selected result and transfers focus to the result list. Escape and selection
restore query focus. Direct2D gives the focused query or result row a stronger accent outline. `ui_shell_test` covers
focus entry, forward/reverse movement, wrapping, arrow focus, and Escape reset. The seven route screenshots were
rendered and inspected; they do not show the open palette's focus ring.

Slice 2S gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; all seven route screenshots rendered and visually inspected; three
`--perf` runs measured HWND **91.5–94.6 ms**, working set **48.4–49.0 MB**, private bytes **43.7–44.1 MB**, and EXE
**5.72 MB**.

### Slice 2T (Shell keyboard focus)

Tab and Shift+Tab move through the sidebar, visible controls on the active route, and playback controls when
available; traversal wraps. Enter activates focused buttons, and Tab can focus the Search and Downloads text fields.
Up/Down moves within Search results and actionable Downloads rows. The volume slider changes in 5% steps; the EQ
bands form a two-row focus grid, with Shift+arrows changing the focused band by 0.5 dB and Home/End or PageUp/PageDown
providing larger bounded changes. Focused controls receive an accent ring. `ui_shell_test` covers route activation,
wrapping, text entry, Search and Downloads row movement, volume adjustment, and EQ grid/gain input. The seven static
route screenshots were rendered and inspected; they do not show keyboard focus rings.

Slice 2T gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; all seven route screenshots rendered and visually inspected; three
`--perf` runs measured HWND **90.9–104.3 ms**, working set **48.5–49.0 MB**, private bytes **43.6–43.8 MB**, and EXE
**5.73 MB**.

## Slice 1 (audio & DSP) progress

Ported from ShadeTube 0.14.5 `src/audio` (namespaces adapted to `ot::audio`) and covered by `dsp_audio_test`:

| Module | Source | CTest coverage |
| --- | --- | --- |
| `Equalizer10Band` (`eqHeadroomDb`, response, clipping guard) | `Equalizer.cpp` | headroom tracks the top boost; +6 dB band stays under full scale |
| `ParametricEq` + AutoEq/APO text parser + preamp guard | `ParametricEq.cpp` | parse/skip counts, response at Fc, `peqGainDb` <= 0, format round-trip |
| `SpeechDsp` (look-ahead `SilenceTrimmer`, soft-knee `VoiceBoost`) | `SpeechDsp.cpp` | 1 s pause drops ~0.7 s, kept output is contiguous, quiet voice lifts, loud voice compresses |
| `Spectrum` + `Fft` (pre-volume tap) | `Spectrum.cpp`, `Fft.cpp` | 1 kHz peaks near band 9, snapshot count |
| `TimeStretch` (WSOLA, 0.5-3.0x, anchors) | `TimeStretch.cpp` | 2x halves length, positions stay monotonic, tempo clamps at 3.0 |
| `ReplayGain` tag parsing | `ReplayGain.cpp` | gain formats, implausible values rejected |
| `SmartOrder` (greedy + 2-opt + LIS, `bpm.json`) | new port of `SmartOrderService.cs` | Camelot distances, energy arc, permutation preserved, cost never rises, `bpm.json` merge/reload |
| Track Preview start window | new port of `ComputePreviewStartMs` | 35% start, SponsorBlock push past, tail clamp, short-song rule |

AudioFocus, exclusive-mode native-rate probing / bit-depth selection, TPDF dither, 10 ms de-click and the cubic
volume slew landed in Slice 1A (below). Slice 1B progress and remaining integration work are tracked in its section.

## Slice 1A (containers and output stage) progress

`WebmOpusReader` (new, `src/audio/WebmOpus.*`) parses EBML to the `A_OPUS` track (CodecID, CodecPrivate OpusHead,
channels, pre-skip, CodecDelay) and yields cluster packets, understanding Xiph, fixed and EBML lacing. `decodeOpusWebm`
decodes them with libopus and reports frames, rate, channels, RMS and peak. `--test-stream` now proves the whole chain:

```
stream resolve     OK  audio/webm; codecs="opus" itag=251 2530 KB
cache download     OK  frIxzllegWg-251.webm
cache reuse        OK  second fetch served from disk
opus decode        OK  15048 frames, 48000 Hz / 2 ch, RMS 0.268
opus decode audible OK 16 packet(s)
```

`WasapiMath.*` adds the output-stage maths with `stream_test` coverage: TPDF dither (+-1 LSB, negative and positive
excursions), cubic volume curve (0.5 -> 0.125, monotonic), 10 ms de-click tail (exact zero at the end, earlier frames
untouched), volume slew bounded by dB/s and converging exactly, and `classifyExclusiveFailure` mapping
`AUDCLNT_E_DEVICE_IN_USE` / `UNSUPPORTED_FORMAT` / `DEVICE_INVALIDATED` / `E_ACCESSDENIED` to actionable states.

`AudioEngine` (below) replaced the older pull loop with a background decode thread and the full slot model.

## Slice 1A (engine) progress

`AudioEngine` runs a background decode thread that fills a one-second `PcmRing` (lock-free SPSC, wrap and reset
covered by `engine_test`) and exposes `read()` as a device callback would use it: the spectrum tap sees pre-volume
samples, then cubic volume x ReplayGain (peak-guarded) x mute is applied. `seekMs()` re-opens the container and skips
packets by timestamp, resetting the decoder and the ring. `--test-stream` proves it against the real cached file:

```
engine decode        OK  15048 frames, 16 packet(s)
engine ring audible  OK  RMS 0.137           (0.268 x 0.8^3, i.e. the volume curve is really applied)
engine seek          OK  2100 ms, 1 seek(s)
```

`OggDecode` adds Ogg Opus (`libopusfile`) and Ogg Vorbis (`libvorbisfile`) decoding to the same float PCM shape, with
`looksLikeOgg` container sniffing covered by `engine_test`. `MixGains` holds the equal-power crossfade
(out^2 + in^2 == 1), preview isolation (ducked main slot, clamped preview gain) and the ReplayGain peak guard.

### Slice 1A closeout (verified)

* **Multi-slot engine**: `AudioEngine` runs `main`, `fade` (equal-power crossfade via `MixGains::crossfadeGains`) and
  `preview` (own gain, main ducked to 35% via `MixGains::previewGains`) slots, each with its own ring, on one decode
  thread. `engine_test` proves a 440/660 Hz equal-power crossfade keeps RMS within 20% of the single-track baseline,
  the preview ducking measures 0.25-0.45x baseline, and SpeechDsp drops 20k-52k frames from a 1.2 s pause.
* **SpeechDsp and EQ in the engine**: look-ahead silence trimming, VoiceBoost, 10-band EQ and parametric EQ run on the
  mixed main stream (`setSpeech` / `setEqualizer` / `setParametricEq`).
* **Containers**: WebM/Opus, Ogg Opus (`opusfile`), Ogg Vorbis (`vorbisfile`) and MP4/M4A/AAC (Media Foundation
  `SourceReader`, resampled to 48 kHz float stereo) all decode through the same slot; `Mp4AudioSource` seeks with
  `SetCurrentPosition`. `engine_test` and `mp4_test` decode committed fixtures (`tone440.ogg`, `tone660.ogg`,
  `silence.ogg`, `voice.ogg`, `tone440.m4a`); the fixtures exist because this build vendors libopus' **decoder only**
  (no encoder sources), so they were produced with libopus through ffmpeg. `tone440.m4a` decodes to 97,280 frames
  (2.027 s: AAC priming/padding) at 0.507 peak / 0.354 RMS.
* **`Fmp4Index`**: `parseFmp4Index` (`sidx`, offset/size/time table, `segmentAt`) and `freeFragmentedEditList` ported
  from ShadeTube, covered by `fmp4index_test` with hand-built ISO BMFF boxes; malformed input is rejected.
* **`WasapiOutput`**: TPDF dither and PCM conversion for 16/24/32-bit endpoints, cubic-volume slew (off by default
  because the engine already applies the slider), a de-click tail that fades the **last block written** rather than
  silence, explicit `ExclusiveFailure` classification, per-track exclusive probing (`probeExclusiveFormat`) and an
  event-driven render thread (`startRender` / `stopRender`) that pulls a provider. `--test-stream` on this machine:
  shared open 48 kHz/2 ch, 4,800 frames rendered, exclusive probe **48 kHz / 24-bit**, render callback advanced
  **49,440 frames** in 120 ms.
* **`AudioFocus`**: `focus::Rules` (pure state machine) and the COM `Watcher` (`IMMNotificationClient` +
  `IAudioVolumeDuckNotification`, FormFactor/Bluetooth detection, 3 s default-switch attribution, 30 min resume
  window, call duck/pause) ported from ShadeTube; `audiofocus_test` covers loss, return, preferred-device fallback,
  attribution and call modes. The COM watcher itself is not started headless (no device churn in CI).

Gate: `ctest` **15/15** (adds `audiofocus_test`, `fmp4index_test`, `mp4_test`), `--test-stream` **exit 0**, parity
**84/84 PASS**, 3-run `--perf`: HWND 81.2-84.3 ms, working set 41.6-44.2 MB, private 40.7-41.6 MB, EXE 1.48 MB.

### Slice 1B (tempo, BPM cache, AutoMix and AutoEq)

`Tempo` ports the ShadeTube onset-envelope/autocorrelation estimator. `analyzeFile` asks Media Foundation for 11,025 Hz
mono float PCM and analyzes up to 70 seconds from the middle of longer files. `analyzeNow` and `analyzeStreamNow`
persist positive results while preserving the v0.2.1 `bpm.json` JSON-array schema and tag priority; early native
prototype map files are still readable and migrate on write. `tempo_test` covers a synthetic 120 BPM signal, a 20 s
WAV through the Media Foundation resampler, cancellation, and cache persistence. The on-demand stream path downloads
through `StreamResolver` into the regular audio cache before decoding.

`AutoMixAnalyzer` analyzes the 40 s outgoing tail and 50 s incoming head at an approximately 100 Hz onset rate,
builds a fitted beat grid and 8-bar phrases, and marks a sustained ending fade. `AutoMixPlanner` chooses an overlap,
checks tempo compatibility, generates beat-frame anchors for `TimeStretch`, and ramps the incoming ratio back at
0.5%/s. `AutoMixCrossover` implements the equal-power fallback and cascaded Linkwitz-Riley bass swap. `automix_test`
covers synthetic 120/112 BPM tracks, phrase planning, fade detection, anchors, recovery, and filter/mix output.
`AudioEngine::beginAutoMixCrossfade` decodes the bounded excerpts on the caller's worker path, schedules at the planned
outgoing phrase, seeks the incoming track to its planned entry, aligns its WSOLA sequences to beat anchors, and uses
the bass-swap crossover during the overlap. After promotion, incoming tempo returns to 1.0 at 0.5%/s. A missing grid
uses the bounded equal-power fallback; `engine_test` covers both the real 40 s/50 s Media Foundation excerpt path and
the short-track fallback. AutoMix currently requires matching mix formats and is rejected while podcast speech
processing is enabled, because silence trimming changes track-time scheduling.

AutoEqCatalog parses AutoEq's INDEX.md, ranks word searches with accent folding, refreshes an 8 MiB-bounded weekly
index cache with stale-cache fallback, and fetches individual profiles into the hashed .txt cache (64 KiB maximum).
The opt-in live run returned 8,850 entries, found HD 600, downloaded its profile, and hit the cache on the second read.
It reads and writes the v0.2.1 autoeq.json device-to-profile string map and mirrors that map to settings.json's
deviceEqProfiles; a selected online measurement stores its exact catalog path so duplicate measurements do not collide.
Imported Equalizer APO files live under autoeq/. AudioEngine::setDeviceEqProfiles and setOutputDeviceId switch the active
curve when the output owner changes its selected device. autoeq_test covers index parsing/search, cached catalog use,
profile selection, log response samples and schema compatibility; engine_test changes profiles during playback and
measures the output difference. Live retrieval is available through autoeq_test live and is outside normal CTest;
physical DAC hotplug is not part of the headless tests.

Verified AutoEq checkpoint gate (`a1e64f9`): Release build succeeded; full CTest **18/18 PASS**; `--test-stream` exit 0;
parity **84/84 PASS**; three `--perf` runs measured HWND **71.2-74.4 ms**, working set **41.6-41.9 MB**, EXE
**1.48 MB**.

AutoMix integration gate: Release build succeeded; full CTest **18/18 PASS** (including the 80 s/55 s generated-WAV
beat-grid engine transition and short-track Ogg fallback); `--test-stream` exit 0; parity **84/84 PASS**; three
`--perf` runs measured HWND **76.8-88.9 ms**, working set **42.0-42.1 MB**, EXE **1.50 MB**. The integration run is
headless and does not exercise a physical output-device change during a fade.

`DownloadTranscoder` now decodes the cached source, physically removes normalized SponsorBlock ranges, writes CBR MP3
through Media Foundation, and adds ID3v2.4 metadata plus cut-shifted lyrics. `transcoder_test` decodes its generated
18-second output and checks the frames, LRC, cache hit and source hash. `DownloadJob` reads
`downloadMp3Kbps`, `sponsorBlockEnabled` and `downloadsDir` from an independent v0.2.1 settings document, prefers a
verified `{videoId, itag}` cache entry, chooses the codec-matched extension, stages publication, and uses byte-for-byte
copy when the bitrate is 0 (Original). The CTest also checks SponsorBlock enabled/disabled and preserves the cached
source. `DownloadQueue` calls jobs serially on a background worker, snapshots progress and results for UI polling,
captures settings per enqueue, and cancels queued or running jobs. The native Downloads route accepts local audio files
and YouTube links. The Search route also exposes debounced YouTube video results and queue actions; the queue resolves
current metadata and streams in the background.

`LiveRadioStream` now provides safe playlist URL resolution for PLS/M3U/ASX and HLS master/media playlists, AES-128
segment decryption and polling, ADTS frame parsing, Ogg page CRC validation, split-boundary ICY audio/title demux, and
raw HTTP Shoutcast sockets. `RadioByteStream` provides a bounded, non-seekable handoff into the engine. `RadioPlayback`
resolves nested PLS/M3U/ASX playlists using guarded HTTP fetches and effective redirect URLs, then revalidates each
selected target. It routes `.m3u8` URLs through guarded WinHTTP fetches, polls live playlists, and passes init/decrypted
media bytes into the engine. Raw ADTS AAC HLS media is covered by a two-segment fixture test; MPEG-TS AAC uses PAT/PMT
discovery and PES extraction to produce ADTS for the same live decoder. fMP4 is routed to Media Foundation.
Ogg/Opus uses
libopusfile and Ogg Vorbis uses libvorbisfile callbacks; detected MP3 streams use a Media Foundation reader over a
bounded replay-window `IStream` adapter, and ADTS AAC-LC/HE-AAC v1 is demuxed frame by frame into the Windows AAC
decoder MFT. The HE-AAC fixture verifies the MFT's implicit SBR output at 44.1 kHz from 22.05 kHz ADTS headers. HLS
fragmented-MP4 AAC is parsed from its initialization and media boxes into ADTS frames before entering this live AAC
decoder path.
`RadioPlayback` owns the raw HTTP ICY thread,
sends title updates, routes those formats, and starts/stops the engine; it validates the station URL before connecting.
`HttpClient` disables implicit redirects and validates each redirect URL before connecting. `radio_test` exercises
fixture playlists, encrypted HLS output, AAC headers, format sniffing, non-consuming prefix reads, Ogg checksums, ICY
demux, private redirect/socket targets, and `RadioPlayback` private-host rejection. `engine_test` decodes non-seekable
Ogg/Opus and Ogg/Vorbis, plus generated live MP3 and AAC-LC fixture streams, to PCM; it also closes the live decoder
engines while their readers wait for more bytes. Offline HLS-to-engine AAC playback is verified for raw ADTS segments
and a committed MPEG-TS AAC fixture, including arbitrary TS input chunk boundaries. No public station was contacted;
live HTTP/HTTPS fetching and direct Media Foundation SourceReader decoding of a concatenated fMP4 byte stream remain
unverified.

`yte-tests` is now part of CTest; its offline age-gate case verifies fallback to
`TVHTML5_SIMPLY_EMBEDDED_PLAYER` and signature-cipher resolution.

Slice 1B continuation gate before DownloadJob: Release build succeeded; full CTest **21/21 PASS**; `--test-stream`
exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **69.4-71.6 ms**, working set **41.9-42.0 MB**,
EXE **1.50 MB**. The new DownloadJob CTest and its gate results are recorded in the next checkpoint below. Headless
checks do not exercise physical DAC hotplug, a public station, or native UI download controls.

Slice 1B DownloadJob checkpoint: Release build succeeded; focused `transcoder_test` **1/1 PASS**; full CTest
**21/21 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **64.6-71.9 ms**,
working set **41.8-42.1 MB**, private bytes **40.9-41.2 MB**, EXE **1.50 MB**. The generated-download tests verify
the configured downloads root, 192 kbps MP3 with physical cuts, SponsorBlock disabled, Original byte-copy mode,
verified-cache preference, ID3 title fallback, extension selection, existing-file skip, and source-hash preservation.
The Download page and queue controls are still pending for Slice 2. Live MP3 and AAC-LC decode have since been
exercised below; Ogg Vorbis decode is covered by the later radio checkpoint. HE-AAC, HTTPS, and HLS-to-engine decode
remain pending or unverified.

Slice 1B radio PCM continuation gate: Release build succeeded; focused `engine_test` **1/1 PASS**; full CTest
**24/24 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **65.2-72.1 ms**,
working set **45.6-45.7 MB**, private bytes **43.3-43.4 MB**, EXE **5.23 MB**. The live input test streams the
committed Ogg/Opus fixture through a bounded byte pipe in small chunks and verifies decoded PCM at the engine output.
It does not connect to a public station or validate radio hardware playback.

Slice 1B RadioPlayback owner gate: Release build succeeded; focused `radio_test` **1/1 PASS**; full CTest **24/24 PASS**;
`--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **70.5-83.7 ms**, working set
**47.6-48.0 MB**, private bytes **43.1-43.7 MB**, EXE **5.23 MB**. `RadioPlayback` connects the guarded raw HTTP ICY
reader to `AudioEngine` for Ogg/Opus; tests verify private-host rejection and fixture-fed decoded PCM. No public station
was contacted, and AAC/MP3/Vorbis/HLS playback remains unverified.

Slice 1B DownloadQueue service gate: Release build succeeded; focused `transcoder_test` **1/1 PASS**; full CTest
**24/24 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **65.9-70.7 ms**,
working set **45.6-45.7 MB**, private bytes **43.1-43.2 MB**, EXE **5.23 MB**. The queue test proves background
job execution, settings snapshot at enqueue, progress completion, and cancellation while an earlier job is running.
The Download page and controls are still pending.

Slice 1B live MP3 radio gate: Release build succeeded; focused `engine_test` and `radio_test` both passed; full CTest
**24/24 PASS**; `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **70.4-76.8 ms**,
working set **47.7-47.8 MB**, private bytes **43.4-43.5 MB**, and EXE **5.23 MB**. The engine test encodes the
committed M4A tone fixture to MP3, streams it repeatedly through the bounded radio byte pipe, verifies nonzero decoded
PCM, and confirms engine close releases the waiting Media Foundation reader. The radio test checks Ogg/Opus, MP3,
ADTS AAC and unknown prefix classification. A public station, ADTS AAC/HE-AAC decode, Ogg Vorbis, HTTPS, and HLS
playback were not exercised.

Slice 1B live ADTS AAC gate: Release build succeeded; focused `engine_test` and `radio_test` both passed; full CTest
**24/24 PASS**; `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **69.9-82.8 ms**,
working set **47.8-48.0 MB**, private bytes **43.6-44.0 MB**, and EXE **5.24 MB**. `engine_test` feeds the generated
48 kHz stereo AAC-LC ADTS fixture through a live producer, verifies decoded PCM and confirms engine close wakes the
waiting AAC decoder. `radio_test` verifies the ADTS frequency index, channel configuration, and sample count
extraction. HE-AAC, public stations, Ogg Vorbis, HTTPS, and HLS playback remain unverified.

Slice 1B live Ogg Vorbis radio gate: Release build succeeded; focused `engine_test` and `radio_test` both passed; full
CTest **24/24 PASS**; `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **69.9-75.6 ms**,
working set **47.8-47.9 MB**, private bytes **43.5-43.9 MB**, and EXE **5.24 MB**. `radio_test` distinguishes Ogg Opus
and Vorbis from the first completed audio packet. `engine_test` feeds an Ogg Vorbis fixture through the non-seekable
radio pipe, checks decoded PCM, and confirms engine close wakes the live Vorbis reader. No public station was contacted;
HE-AAC, HTTPS, and HLS-to-engine playback remain unverified.

Slice 1B live HE-AAC v1 verification gate: Release build succeeded; focused `engine_test` **1/1 PASS**; full CTest
**24/24 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **68.5-73.4 ms**, working
set **47.8-48.0 MB**, private bytes **43.6-44.0 MB**, and EXE **5.24 MB**. The committed ADTS fixture has AAC-LC core headers at
22.05 kHz; Windows Media Foundation reports stereo 44.1 kHz output, and both `LiveAacStream` and `AudioEngine` decode
audible PCM from a live byte pipe. The fixture is provided for testing by [99helpers](https://99helpers.com/file-types/aac)
and has SHA-256 `4CE250C3F51E8BF748885ABA6A8AB9BA4783048D3791795A9D57B6604B890FBE`. HE-AAC v2, public stations, HTTPS,
and HLS-to-engine playback remain unverified.

Slice 1B HLS AAC playback checkpoint: Release build succeeded; focused `radio_test` and `engine_test` passed; full CTest
**24/24 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **71.0-77.8 ms**,
working set **47.9-48.1 MB**, private bytes **43.7-44.1 MB**, and EXE **5.24 MB**. `RadioPlayback` recognizes `.m3u8`
URLs, polls HLS through guarded `HttpClient`, and feeds initialization/media segments to the same engine byte pipe.
`engine_test` uses an offline fetcher with two frame-aligned ADTS AAC VOD segments and verifies decoded PCM; `radio_test`
checks AES-128 decryption, end-list state, and refresh interval separately. The HLS integration test does not perform
network I/O. Public HTTP/HTTPS station playback and actual Media Foundation fMP4 decoding remain unverified; HLS MPEG-TS
demux is not implemented.

Slice 1B station playlist resolution gate: Release build succeeded; full CTest **24/24 PASS**; `--test-stream` exit 0;
parity **84/84 PASS**; three `--perf` runs measured HWND **67.6-73.4 ms**, working set **47.8-48.0 MB**, private bytes
**43.2-43.8 MB**, and EXE **5.24 MB**. `RadioPlayback.start` resolves nested PLS/M3U/ASX links through guarded HTTP,
uses the effective redirect URL for relative entries, follows nested lists, and rejects private targets before fetching
them. The resolver test uses an injected fetcher; real playlist network redirects were not exercised. Public station
playback, direct HTTPS streams, HE-AAC v2, and fMP4 decoding remain unverified. HLS MPEG-TS demux is not implemented.

Slice 1B HLS MPEG-TS AAC checkpoint: Release build succeeded; focused `engine_test` **1/1 PASS**; full CTest
**24/24 PASS**; `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **68.5-73.8 ms**,
working set **47.8-47.9 MB**, private bytes **43.5-43.6 MB**, and EXE **5.24 MB**. `MpegTsAacDemuxer` follows PAT/PMT,
extracts AAC PES payloads as ADTS, and tolerates arbitrary input chunk boundaries. `engine_test` demuxes the committed
48 kHz stereo TS fixture in 73-byte chunks, then verifies offline HLS TS playback through `RadioPlayback` into audible
engine PCM. The HLS integration uses an injected fetcher; it does not contact a station. Live network playback, HTTPS,
actual Media Foundation fMP4 decoding, and HE-AAC v2 remain unverified.

Slice 1B HLS fragmented-MP4 AAC checkpoint: `Fmp4AacDemuxer` reads the audio track's `mp4a/esds` AudioSpecificConfig,
fragment `tfhd` defaults, `trun` sample sizes/data offsets, and `mdat` payloads, then wraps each AAC sample in ADTS for
the existing live Media Foundation AAC decoder. The committed offline playlist test in `engine_test` verifies audible
PCM and at least 24,000 decoded frames through `RadioPlayback`; this covers mono/stereo AAC object types 1–4. Its
original gate passed focused `engine_test` **1/1**, full CTest **26/26**, `--test-stream`, and parity **84/84**; three
`--perf` runs measured HWND **81.0–89.7 ms**, working set **48.8–49.4 MB**, private bytes **43.4–44.1 MB**, and EXE
**5.70 MB**.

A later experiment passed concatenated fMP4 bytes through the bounded non-seekable `IStream`; Media Foundation rejected
`MFCreateSourceReaderFromByteStream` with `E_UNEXPECTED` (`-2147418113`). The HLS route keeps the verified fMP4-to-ADTS
demux and live AAC decoder. Direct SourceReader fMP4 is unsupported by the current adapter, and live public stations
remain unverified. A follow-up Release build on the restored demux route succeeded; full CTest **33/33 PASS**;
isolated `--test-stream` exit 0; parity **84/84 PASS**; three `--perf` runs measured HWND **132.4–144.1 ms**, working
set **51.2 MB**, private bytes **45.9–46.1 MB**, and EXE **6.06 MB**.

### Slice 2 spring-scrolling checkpoint

Search, Library, and Downloads now render rows inside clipped viewports and keep absolute row indices while scrolled.
Mouse wheel input updates a spring target advanced by a 16 ms Win32 timer; the right-edge scrollbar supports track
paging, thumb dragging, and captured pointer movement. `ui_shell_test` checks the 192-DIP Search wheel target, spring
settling, queue hit-testing after scrolling, thumb drag, and wheel targets on Library and Downloads. This checkpoint
does not yet synchronize the spring updates to the D3D/DWM present interval. The five route screenshots were captured
and inspected; Search and Library were empty in the fixture data, so their screenshots did not visually exercise row
clipping or the scrollbar.

Release build succeeded; full CTest **26/26 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three
`--perf` runs measured HWND **87.5–92.4 ms**, working set **48.3–48.5 MB**, private bytes **43.3–43.9 MB**, and EXE
**5.74 MB**.

### Slice 2 backdrop checkpoint

Now Playing paints a clipped 48-point Lissajous ribbon behind the active track controls. Its points use low alpha and
bounded radii, advance from an 83 ms timer only while Now Playing has an active playback item, and render over the
embedded `textures/noise-tile.png` at 4% opacity. `Renderer` lazily decodes RCDATA through WIC, caches the resulting
D2D bitmap, and reports whether the draw call succeeded. `ShellState` accepts a cover accent and falls back to the
theme accent. The current playback model has no cover-art pixels or path, so live artwork sampling and automatic
accent extraction remain pending. `ui_shell_test` checks point bounds, radius, opacity, and movement; `embedded_assets_test`
decodes/draws the texture and paints a synthetic active Now Playing state. The hidden-surface test is not a live-window
visual check, and the 83 ms timer cadence has not been measured under real playback.

Backdrop gate: Release build succeeded; focused `ui_shell_test` and `embedded_assets_test` passed; full CTest
**26/26 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**87.9–92.0 ms**, working set **48.3–48.4 MB**, private bytes **43.5–43.8 MB**, and EXE **5.74 MB**.

### Slice 2 keyboard focus through scroll surfaces

Tab order and Up/Down navigation now include offscreen Search results, Library rows, and actionable Downloads rows.
Selecting an offscreen row updates its spring target to reveal it, keeping the focus index stable while the viewport
animates; focus rings are clipped to the corresponding list viewport. Up from the first Library row returns to its sort
control. `ui_shell_test` drives 24 rows on each route, navigates to offscreen rows, advances the spring, and verifies
Search enqueue and Downloads cancel requests. Library rows receive keyboard focus but still have no playback action
because the history model does not carry a local file path.

Keyboard-scroll gate: Release build succeeded; focused `ui_shell_test` passed; full CTest **26/26 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **88.8–94.1 ms**, working set
**48.3–48.5 MB**, private bytes **43.5–44.1 MB**, and EXE **5.75 MB**.

### Slice 2 Theme Studio preset and accent checkpoint

Theme Studio is available from the sidebar and command palette. It shows the embedded dark and light theme presets,
stores each choice in the existing `themeDark` / `themeLight` settings, and provides an HSV saturation/value plane and
hue strip for a custom accent. The accent is saved through the v0.2.1 `accentMode` and `fixedAccent` fields; readable
black or white accent text is selected to maintain at least 4.5:1 contrast. Pointer dragging and keyboard focus with
arrow-key adjustment are covered by `ui_shell_test`. `theme_tokens_test` checks embedded preset loading, rejects a
wrong-variant or path-like name to the default palette, and verifies readable text contrast. The route screenshot was
captured and visually inspected at 1280x800. At this checkpoint the font picker had not landed; automatic live-artwork
accent extraction remains unimplemented.

Theme Studio gate: Release build succeeded; focused UI/theme/resource tests passed; full CTest **26/26 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **91.4–106.3 ms**,
working set **46.3–46.4 MB**, private bytes **43.3–43.7 MB**, and EXE **5.76 MB**.

### Slice 2 Theme Studio font browser checkpoint

The Theme Studio font browser exposes the two embedded families, Bricolage Grotesque and JetBrains Mono, with a sample
rendered in each family. Choosing one stores its family name in the existing v0.2.1 `uiFont` setting. The renderer
applies that family to interface text and clears cached DirectWrite formats when the selection changes; unsupported
stored names fall back to the default family. `ui_shell_test` checks selection and persistence requests, while
`embedded_assets_test` renders the shell with JetBrains Mono selected. A screenshot using an isolated settings file
confirmed the custom Nord palette, `#E62590` accent, and JetBrains Mono selection together. Windows system-font
enumeration and automatic artwork accent extraction remain unimplemented.

Font browser gate: Release build succeeded; focused UI and embedded-asset tests passed; full CTest **26/26 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **88.6–92.2 ms**,
working set **48.4–48.5 MB**, private bytes **43.9–44.1 MB**, and EXE **5.77 MB**.

### Slice 2 global film-grain checkpoint

The embedded noise texture now tiles at its native bitmap size over the rendered interface with 4% opacity when the
existing v0.2.1 `grain` setting is enabled. Theme Studio exposes an On/Off control and persists that same boolean
setting. `embedded_assets_test` draws the tiled path and `ui_shell_test` toggles the setting; the bitmap remains cached
by `Renderer`. The current cover backdrop retains its own clipped 4% noise pass. This is a procedural texture overlay,
not a time-varying film simulation.

Global grain gate: Release build succeeded; focused UI and embedded-asset tests passed; full CTest **26/26 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **83.9–130.8 ms**,
working set **46.7–47.1 MB**, private bytes **43.5–44.1 MB**, and EXE **5.77 MB**. The Theme Studio screenshot with
grain enabled was captured and inspected at 1280x800.

### Slice 2 local Like and HeartPop checkpoint

The current local playback track can be added to or removed from the v0.2.1 `liked_tracks.json` array from Now
Playing, the player bar, or `Ctrl+L`. The native store uses the same invariant-lowercase UTF-8 SHA-256 path ID as
`LocalLibraryService.ReadTrackFromFile`, writes the camelCase `Track` schema with a BOM, and retains unknown fields
when rewriting existing tracks. An unreadable file stays untouched and disables writes. Successful additions show a
toast and play a three-ring HeartPop over six 50 ms ticks. Tests cover the storage round trip, ID compatibility,
missing-ID artist/title fallback, unknown-field retention, click/shortcut requests, and animation countdown.

This checkpoint only likes the active local audio file; browsing and playing the saved collection, and likes for
remote Spotify tracks, remain part of the broader Library/service work. Interactive WASAPI playback and a live
window HeartPop were not exercised by automation.

Like gate: Release build succeeded; full CTest **27/27 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **99.5–110.1 ms**, working set **48.8–49.1 MB**, private bytes
**43.8–44.0 MB**, and EXE **5.80 MB**.

### Slice 2 Liked Songs collection checkpoint

The persisted local collection now has a native page reachable from the Home tile, Library, `--route liked-songs`,
or the command palette. It renders the existing v0.2.1 Track records, identifies entries with a local path, and starts
local rows by pointer or focused Enter. The list uses the clipped Library-style spring scroller, arrow navigation,
focus rings, and a Back to Library control. Fuzzy command-palette matches can open a liked track directly in the
collection. Cloud-only records without `localPath` remain visible as unavailable because this native checkpoint only
has local-file playback. The populated Liked Songs and Home screenshots were captured and visually inspected at
1280x800 using one isolated fixture track.

Liked collection gate: Release build succeeded; full CTest **27/27 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **88.4–149.3 ms**, working set **47.2–47.4 MB**, private bytes
**43.8–44.4 MB**, and EXE **5.82 MB**.

### Slice 2 MiniPlayer Strip checkpoint

Settings opens a 380×56 DIP topmost strip window; a `Ctrl+M` toggle is wired but was not verified live. The strip shows the current track and
progress, routes Play/Pause and Like through the main window's existing playback/store path, and closes independently.
Mouse-wheel volume changes by 5 percentage points per notch, clamps to 0–100%, saves through the existing audio
settings path, and briefly shows a volume HUD. The main shell remains alive when the strip closes. `Window` now has
per-instance drag, resize, Escape, topmost, DPI-size, and quit-on-destroy options so a secondary window does not post
the process-wide quit message. `ui_shell_test` covers Settings pointer/focus activation, strip hit targets and volume
clamping; `embedded_assets_test` runs the strip painter through the Direct2D renderer. A live Settings screenshot and
the 380×56 strip were inspected, and closing the strip left the main window open. Audio playback controls were not
exercised with a live source. The keyboard toggle and wheel HUD timeout were not verified live. Square/Wide modes,
resize behavior, snap placement, and MiniPlaces remain unimplemented.

MiniPlayer Strip gate: Release build succeeded; full CTest **27/27 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **82.5–94.0 ms**, working set **49.0–49.4 MB**, private bytes
**45.6–46.0 MB**, and EXE **5.82 MB**.

### Slice 3 lyrics language checkpoint

The new `ot_lyrics` module detects language by script proportions, prioritizes a supplied language tag, applies the
Turkish-character threshold, and calls the Windows ELS language detector offline for Latin-script samples. It retains
the v0.2.1 ten-language stopword profiles as a deterministic fallback. Romanization currently covers kana, Cyrillic
with Ukrainian contextual forms, and Hangul syllables using Revised Romanization. `lyrics_lang_test` verifies Turkish,
Ukrainian, Russian, Korean, Spanish language recognition, explicit-language priority, Kyiv spelling, kana Hepburn
output, and non-empty Hangul output.

This checkpoint is a library and CTest port; the lyrics window, romanization cache, Japanese kanji analysis, lyric
providers, karaoke sweep, and Sync Studio UI remain unimplemented. No live lyrics window or network provider was exercised.

Lyrics language gate: Release build succeeded; full CTest **28/28 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **95.0–104.5 ms**, working set **49.2–49.4 MB**, private bytes
**45.9–46.1 MB**, and EXE **5.82 MB**.

### Slice 3 analytics text export checkpoint

`HistoryStore::importLastfmExportFiles` accepts plain-text CSV, TSV/TXT, JSON arrays or objects, and JSONL records.
Delimited input supports quoted fields and either the `artist,album,track,uts` header shape or timestamp-first/last rows.
JSON accepts `track` or `name`, string or object artist/album fields, and `uts` or `date_uts`. Valid imports use the
v0.2.1 `import:<artist>:<track>` ID, 210-second played duration, source tagging, chronological ordering, and the same
90-second start / 60-second end duplicate window. `HistoryStore::importListenBrainzExportFiles` accepts JSON arrays,
JSONL, `.listens`, and line-oriented TXT records; it reads `listened_at` and `track_metadata` fields and uses the same
cross-source duplicate window with source `listenbrainz-import`. `analytics_import_test` covers both import paths,
repeat-import deduplication, cross-source duplicate rejection, and removal scoped to `lastfm-import`;
`smartorder_test` isolates the v0.2.1 four-track permutation contract.

ZIP archive extraction, network imports, and the import UI remain unimplemented. This checkpoint did not exercise
network imports or an interactive analytics page.

Analytics text-import gate: Release build succeeded; full CTest **31/31 PASS**; isolated `--test-stream` exited 0;
parity **84/84 PASS**; three `--perf` runs measured HWND **90.9–101.1 ms**, working set **49.2–49.4 MB**, private
bytes **46.0–46.1 MB**, and EXE **5.82 MB**.

ListenBrainz text-import extension gate: Release build succeeded; full CTest **32/32 PASS**; isolated `--test-stream`
exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **96.5–109.4 ms**, working set **49.3–49.4 MB**,
private bytes **46.0–46.4 MB**, and EXE **5.85 MB**.

### Slice 3 lyrics Sync Studio model checkpoint

`SyncEditor` provides the editing core for the planned three-stage Sync Studio: manual timestamp entry with adjacent
anchor checks, linear timestamp interpolation, and Timestamp/Interpolate/Preview step navigation. Text replacement
uses a bounded 2,048-line LCS alignment to retain timestamps on matching lines and interpolate gaps between retained
anchors. The undo stack keeps the most recent 200 edits. `lyrics_sync_test` covers timestamp bounds, interpolation,
edit alignment, step navigation, and undo eviction.

This checkpoint is a model only. The native Sync Studio window, preview playback, Japanese Kanji analyzer, lyrics
providers, and karaoke renderer remain unimplemented.

Lyrics Sync model gate: Release build succeeded; full CTest **32/32 PASS**; isolated `--test-stream` exited 0;
parity **84/84 PASS**; three `--perf` runs measured HWND **105.2–111.8 ms**, working set **51.4–51.7 MB**, private
bytes **46.6–46.8 MB**, and EXE **5.82 MB**.

### Slice 2 MiniPlayer placement checkpoint

The Strip now follows the existing `miniOnTop` setting and stores its screen position in the v0.2.1
`miniPlaces["strip"]` array. It restores the saved position only when at least 48 DIP of the window remains visible;
otherwise it opens beside the main window. `WM_MOVING` snaps against the nearest monitor's work area within 12 DIP
horizontally and 20 DIP vertically. Position saves on drag completion and close. `ui_shell_test` covers snap
thresholds, visibility checks, and per-mode JSON read/write while preserving other saved modes.

The native strip's drag/save/restore path was not exercised live in this checkpoint. Square/Wide rendering, resize
limits, hover controls, lyric lines, and a mode switcher were still outstanding at that checkpoint.

MiniPlayer placement gate: Release build succeeded; full CTest **32/32 PASS**; isolated `--test-stream` exited 0;
parity **84/84 PASS**; three `--perf` runs measured HWND **110.3–214.9 ms**, working set **49.3–49.4 MB**, private
bytes **45.9–46.3 MB**, and EXE **5.84 MB**.

### Slice 2 MiniPlayer modes checkpoint

The mini-player now reads and saves `miniMode`, with Strip (380×56 DIP), Square (288×288 DIP), and Wide (520×168 DIP)
layouts selected through its right-click menu. Square reveals Play/Like/Close controls on hover and constrains resizing
to a square client area between 168 and 480 DIP. Wide displays the current track, two lyric slots, buffered progress,
and a clickable seek bar. The menu also toggles `miniOnTop`; placement remains keyed by mode in `miniPlaces`.

`ui_shell_test` verifies mode dimensions, action hit targets, and seek target geometry. The lyrics slots currently show
a placeholder because no lyrics provider is connected. Live mode switching, Square resizing, hover behavior, and Wide
seek against an active track were not exercised interactively.

MiniPlayer modes gate: Release build succeeded; full CTest **32/32 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **100.2–103.7 ms**, working set **49.0–49.4 MB**, private bytes
**45.6–46.1 MB**, and EXE **5.85 MB**.

### Slice 3 video sync math checkpoint

`ot_video_sync` now provides monotone piecewise `TimeMap` interpolation/inversion, normalized cross-correlation for
estimating an audio candidate's signed delay, and a `SyncScheduler` that maps sponsor-cut audio positions back to
source video time before applying the measured video delay and time map. Playback-rate conversion clamps to 0.25x–4x.
`video_align_test` covers interpolation, invalid anchors, both correlation directions, sponsor-cut boundaries,
overlapping-cut rejection, and playback-rate bounds.

This is a platform-independent timing/math layer only. Media Foundation DXVA2/D3D11 decoding, zero-copy NV12
presentation, the official-video picker, and live A/V playback synchronization remain unimplemented and unexercised.

Video sync math gate: Release build succeeded; full CTest **29/29 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **88.3–100.0 ms**, working set **49.4–49.5 MB**, private bytes
**46.3–46.4 MB**, and EXE **5.82 MB**.

### Slice 3 analytics ZIP import checkpoint

`HistoryStore::importLastfmExportFiles` and `importListenBrainzExportFiles` now read compressed ZIP members in memory.
Last.fm members can be CSV, TSV, TXT, JSON, or JSONL; ListenBrainz members can be JSON, JSONL, `.listens`, or TXT.
Both paths reuse the existing parsers, stable imported IDs, duplicate windows, and source-scoped removal. The reader
does not extract archive paths to disk. Unsupported, encrypted, corrupt, or oversized members are skipped; scanning is
bounded to 50,000 members, 256 MiB per member, and 1 GiB of expanded text per archive. Miniz 3.1.2 is vendored at
upstream commit `77d0dce` for ZIP/Deflate decoding.

`analytics_import_test` reads a committed compressed ZIP fixture containing nested Last.fm CSV, ListenBrainz JSON,
and an unsupported Markdown file, plus a malformed archive; it verifies both import routes, cross-source duplicate
suppression, repeat-import deduplication, ordering, and source-scoped removal. Encrypted-member and size-limit guard
paths are implemented but do not yet have dedicated fixtures. This is an archive read test, not a UI import workflow;
network imports and the analytics page remain unimplemented.

Analytics ZIP gate: Release build succeeded; focused `analytics_import_test` passed; full CTest **32/32 PASS**;
isolated `--test-stream` exited 0 after retrying a transient YouTube media-download 403; parity **84/84 PASS**; three
`--perf` runs measured HWND **79.5–85.5 ms**, working set **51.1–51.2 MB**, private bytes **45.9–46.1 MB**, and EXE
**5.85 MB**.

### Slice 3 local LRC codec checkpoint

The `ot_lyrics` module now parses UTF-8 LRC sidecars with or without a BOM, preserves non-offset metadata lines,
applies signed `[offset:]`, accepts one to three fractional digits and multiple timestamps per lyric row, and sorts
timed lines before loading the existing `SyncEditor`. Parsing rejects malformed UTF-8 and files over 16 MiB; timed
rows are capped at the editor's 2,048-line limit. Serialization keeps the source offset and metadata and emits two or
three fractional digits, preserving edited millisecond positions. `lyrics_lrc_test` covers Japanese UTF-8 lyrics,
offsets, repeated timestamps, long minute fields, metadata round-trip, malformed timestamps, and exact millisecond
round-trip.

This is the local sidecar codec only. The Sync Studio route, automatic sidecar loading/saving from playback, lyrics
providers, and live preview remain unimplemented.

LRC codec gate: Release build succeeded; focused `lyrics_lrc_test` passed; full CTest **33/33 PASS**; isolated
`--test-stream` exited 0 using the verified isolated audio cache; parity **84/84 PASS**; three `--perf` runs measured
HWND **72.7–75.5 ms**, working set **49.0–49.3 MB**, private bytes **45.7–46.3 MB**, and EXE **5.85 MB**.

### Slice 3 Sync Studio and playback sidecar checkpoint

The Sync Studio route is available from the sidebar and `--route sync-studio`. It can append, edit, or remove lyric
lines through the existing LCS alignment model, stamp the selected row from the current playback position, interpolate
between two Shift-clicked timed rows, preview the current and next timed lyric, undo edits, and request a sidecar save.
Changing the active local track loads its sibling `.lrc`; edits to the previous track are atomically saved before that
document is replaced. The Wide MiniPlayer now displays the line at the playhead and the next timed line. File reads
are capped at 16 MiB, and writes use the core temporary-file replacement path without adding a BOM.

`lyrics_lrc_test` covers bounded disk read/write, metadata and millisecond round-trip, and missing/oversized files.
`lyrics_sync_test` covers preview selection around timed rows. `ui_shell_test` covers route navigation, text edits,
playhead stamping, two-anchor interpolation, Ctrl+Z, and the save request. The route screenshot was rendered and
visually inspected in its empty state. Sidecar loading against a real playing local track and audio-driven preview
were not exercised interactively. Japanese Kanji analysis, Cyrillic romanization, lyric providers, and word-level
karaoke rendering remain open.

Sync Studio sidecar gate: Release build succeeded; focused lyrics/UI tests passed; full CTest **33/33 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **131.7–148.2 ms**, working set
**51.0–51.2 MB**, private bytes **46.1–46.2 MB**, and EXE **5.91 MB**.

### Slice 2 AutoEq picker and output curve checkpoint

The Equalizer route now includes a searchable AutoEq headphone/IEM picker. `AutoEqWorker` refreshes or searches the
catalog and downloads a selected measurement away from the UI thread; query generations discard stale results.
Selection stores the exact catalog path in the existing v0.2.1 device-to-profile maps. `PlaybackController` supplies
the saved per-output profiles to `AudioEngine`, and opening playback selects the correction for the chosen WASAPI
device. The Equalizer chart displays the selected profile's clipping-safe response sampled on a logarithmic frequency
axis; without a profile, it continues to show the 10-band graphic-EQ curve.

`autoeq_test` covers rapid query replacement, a bounded cached catalog search, cached profile loading and device
binding. `ui_shell_test` covers typing a model query, moving among returned measurements, and requesting a profile.
The empty Equalizer route screenshot was captured at 1280×800 and visually inspected. The test gate uses a local
catalog/profile fixture; interactive search against the live catalog and physical playback through a selected profile
were not exercised here. Physical DAC hotplug remains outside headless coverage.

AutoEq picker gate: Release build succeeded; focused `autoeq_test` and `ui_shell_test` passed; full CTest **33/33 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **131.3–143.7 ms**,
working set **51.0–51.1 MB**, private bytes **45.8–46.0 MB**, and EXE **6.06 MB**. A separate fresh-cache retry also
passed after one transient Googlevideo 403.

### Slice 2 local playlist collection and editor

`LocalPlaylistStore` reads and writes `playlists/local_playlists.json` in the v0.2.1 camelCase schema. It creates
editable local playlists, updates details, adds tracks, removes and reinserts rows for undo, reorders tracks by a
validated full permutation, and deletes playlists. Track and playlist JSON is retained as records so metadata unknown
to this native checkpoint survives edits. New writes use the existing atomic BOM writer. Missing files open as an
empty store; malformed or non-array files leave the store read-only so they cannot be overwritten accidentally.
`playlist_test` loads a legacy-shaped playlist, checks unknown-field preservation and computed track counts, exercises
each edit operation, verifies rollback after a failed write, and checks BOM persistence, missing-file creation, and
corrupt-file protection. The Library toolbar opens a local playlist collection backed by the shared store. The native
editor creates playlists, edits name and description, adds the currently playing local track, plays stored local rows,
removes and restores a row, reorders rows, and deletes a playlist. Both the collection and track list use clipped spring
scrolling. A malformed store stays read-only. Both apps use the same on-disk file; edits from another running process
are not live-reloaded. Cover image editing and multi-select batch operations remain unimplemented.

Playlist storage foundation gate: Release build succeeded; focused `playlist_test` **1/1 PASS**; full CTest **34/34 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **146.4–151.0 ms**,
working set **51.0–51.4 MB**, private bytes **46.0–46.2 MB**, and EXE **6.06 MB**.

Playlist editor gate: Release build succeeded; focused `playlist_test` and `ui_shell_test` **2/2 PASS**; full CTest
**34/34 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**86.5–90.1 ms**, working set **51.2–51.4 MB**, private bytes **46.0–46.4 MB**, and EXE **6.14 MB**. The
`playlists` and `library` route screenshots rendered successfully and were visually inspected.

### Slice 1B guarded HTTPS radio streaming checkpoint

`HttpClient::stream` reads WinHTTP response bodies incrementally and passes each redirect through the existing public
host guard before connecting. HTTPS radio stations use it with ICY title demux; the raw HTTP Shoutcast path switches
to the guarded WinHTTP reader when a station redirects to HTTPS. Radio stream cancellation is polled between reads,
with a one-second WinHTTP read timeout. `radio_test` verifies the HTTPS helper rejects a private target before
connecting and that an already-cancelled stream exits before opening a request. No public station or live HTTPS
redirect was contacted, so real station interoperability and ICY behavior over a remote HTTPS response remain
unverified.

HTTPS radio gate: Release build succeeded; focused `radio_test` and `ssrf_test` **2/2 PASS**; full CTest **34/34 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **89.7–91.8 ms**,
working set **51.0–51.4 MB**, private bytes **45.7–46.3 MB**, and EXE **6.14 MB**.

### Slice 3 Japanese Kanji romanization adapter checkpoint

When the caller identifies a line as Japanese, `romanize(..., japanese=true)` now runs Windows.Globalization's
`JapanesePhoneticAnalyzer` on a dedicated STA and converts returned YomiText through the existing kana romanizer.
Input is split at 100 UTF-16 code units without splitting surrogate pairs. If WinRT fails or returns unresolved Han,
the code falls back to the existing kana-only behavior and leaves Kanji intact. `lyrics_lang_test` calls this path and
checks either converted readings or safe fallback. The analyzer returned no YomiText on this workstation, whose user
language list has no Japanese entry; Kanji-to-reading conversion is therefore not verified here. The lyrics route
does not yet invoke romanization automatically, and repeated-line caching remains open.

Japanese Kanji adapter gate: Release build succeeded; focused `lyrics_lang_test` **1/1 PASS**; full CTest **34/34 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **85.1–90.5 ms**,
working set **50.9–51.4 MB**, private bytes **46.1–46.4 MB**, and EXE **6.14 MB**.

### Slice 2 Library sort modes checkpoint

The Library sort control cycles Recent, Track A–Z, and Artist A–Z. Recent presents the history store's chronological
rows newest first; the alphabetical modes use stable case-insensitive ordering, with track title as the Artist A–Z
tie-breaker. The control label follows the active mode. `ui_shell_test` checks the three orderings against a small
history fixture and verifies the full cycle. The populated Recent route screenshot was captured and visually inspected;
the control fits beside Playlists and Liked Songs. Saving the selected sort across launches remains open.

Library sort gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **34/34 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **84.2–90.5 ms**, working set
**51.1–51.3 MB**, private bytes **45.9–46.1 MB**, and EXE **6.14 MB**.

### Slice 2 Library preference persistence checkpoint

The Library history page now restores and saves its grid/list mode and Recent/Track A–Z/Artist A–Z ordering through the
existing `libraryView` and `librarySort` dictionaries in `settings.json`. Native history uses its own `native-history`
entry in each dictionary, preserving the v0.2.1 `playlists`, `albums`, `artists`, and `history` entries. The app keeps
the existing 128-key top-level schema and lets the normal 500 ms settings save debounce write changes. Invalid or
non-object maps fall back to List/Recent and are repaired on the next user change. `ui_shell_test` covers map loading,
round-trip values, preservation of other tab settings, malformed-map repair, and the UI request signal.

Library preference gate: Release build succeeded; focused `ui_shell_test` **1/1 PASS**; full CTest **40/40 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; the Library screenshot rendered for the visual gate; three
`--perf` runs measured HWND **92.1–94.9 ms**, working set **49.1–49.3 MB**, private bytes **45.8–46.0 MB**, and EXE
**6.17 MB**. All scored runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 2 proxy bypass transport checkpoint

Custom WinHTTP proxy configuration now consumes the existing v0.2.1 `proxyBypassLocal` setting and passes the
`<local>` bypass list when enabled. GET, streaming, and download requests share the same proxy option setup, including
the DPAPI-protected proxy password and username; the password is not read from or written to plain `settings.json`.
`ssrf_test` checks the enabled and disabled bypass-list mapping. This does not weaken the SSRF host guard, which still
rejects private and local targets before a request. The Settings UI for editing proxy mode, host, credentials and
bypass remains open. No live custom proxy, bypass decision, or authenticated proxy request is exercised yet, so this
checkpoint verifies WinHTTP option mapping rather than end-to-end proxy behavior.

Proxy bypass gate: Release build succeeded; focused `ssrf_test` **1/1 PASS**; full CTest **40/40 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **93.4–104.0 ms**, working set
**49.1–49.5 MB**, private bytes **45.9–46.4 MB**, and EXE **6.17 MB**. All scored runs met the 250 ms / 95 MB /
25 MB limits.

### Slice 2 Network & Proxy Settings editor checkpoint

The Settings route now scrolls vertically (`ScrollSurface::Settings`) via mouse wheel, draggable right-edge scrollbar,
keyboard Tab reveal, and `--open-card proxy` / `--open-card connections`, while preserving top-of-page control
coordinates at zero scroll. The new Network & Proxy section exposes `proxyMode` (`system`, `off`, `http`, `socks5`),
conditional `proxyHost`, digit-filtered `proxyPort` (`1..65535`), `proxyUser`, masked `proxyPassword` (persisted via
DPAPI `Secret::write` / `Secret::remove` in `proxy.dat`, never in `settings.json`), `Apply`, `proxyBypassLocal`, and
worker-thread `Connection test` (`https://music.youtube.com/generate_204`). Commits run on Enter, Apply, mode/bypass
change, focus loss, route switch, or window close, and immediately call `HttpClient::rebuild()`.

In `HttpClient`, proxy credentials (`WINHTTP_OPTION_PROXY_USERNAME` and `WINHTTP_OPTION_PROXY_PASSWORD`) now apply on
the WinHTTP request handle with character counts instead of session byte counts, and HTTP named proxies pass
`host:port` so Basic authentication succeeds across `407 Proxy Authentication Required` challenges. `PublicHostGuard`
remains unchanged and continues to block loopback and private target URLs upfront. `ssrf_test` verifies DPAPI
`proxy.dat` round-trip/removal, `407 Basic` authentication against a local loopback mock HTTP proxy for
`http://1.1.1.1/proxy-check`, and `PublicHostGuard` rejection with custom proxy + `proxyBypassLocal` active.
`ui_shell_test` covers Settings scrolling, pointer and keyboard Tab/Enter editing, `parseProxyPort`, and state flags.
Three `--screenshot` renders (top Settings, scrolled System mode, scrolled HTTP mode) were captured and visually
inspected. Live external proxies, live `Test connection`, `<local>` bypass routing for non-public names, and SOCKS5
proxying (WinHTTP lacks native SOCKS5 without a local bridge) remain unverified/open.

Proxy Settings editor gate: Release build succeeded; focused `ssrf_test` and `ui_shell_test` **2/2 PASS**; full CTest
**40/40 PASS** (40.54 s); isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**89.8–98.3 ms**, working set **51.1–51.5 MB**, private bytes **46.0–46.6 MB**, and EXE **6.19 MB**. All scored runs
met the 250 ms / 95 MB / 25 MB limits.

### Slice 2 AI filter core, LAN adapters, ETag, and SpeechDSP checkpoint

`ot::core::ContentFilterStore` (`native/src/core/ContentFilter.h/.cpp`) implements the v0.2.1 `ContentFilterService`
contract: Spotify artist ID extraction (`spotify:artist:<id>`, `open.spotify.com` links, bare base62 IDs), Turkish `ı`/`İ`
and accent folding (`foldForSearch` in `Util.h/.cpp`), CSV (with headers, quotes, and unquoted commas), URI/URL/ID line,
and Spicetify/loved.music JSON list parsing, ambiguity-filtered weak names (`>= 3` codepoints), `ai-artists.txt` +
`ai-artists.json` atomic caching under `AppPaths::aiArtistsCache` / `aiArtistsMeta`, corrupt-tolerant
`content-filters.json` user corrections (`AppPaths::contentFilters`) overriding community verdicts, weekly/6-hour retry
refresh timing, and minimum-50 / quarter-size truncation guards with ETag `If-None-Match` (`304 Not Modified`) and
primary-to-secondary source fallback (`CennoxX/spotify-ai-blocker` -> `loved.music`). `HttpResponse` now exposes
`etag` (`WINHTTP_QUERY_ETAG`). `NetworkAdapters` enumerates active IPv4 interfaces via `GetAdaptersAddresses` using the
v0.2.1 Wi-Fi/Ethernet/gateway/RFC1918/virtual/CGNAT ranking rules, and `PlaybackController::setSpeech` persists and
applies `podcastVoiceBoost` / `podcastTrimSilence` to `AudioEngine`.

Limits of this checkpoint: the Settings/Equalizer UI controls, live blocklist fetch over GitHub, and live speech playback
settings persistence remain for the immediate follow-up UI checkpoint (`2B`); `content_filter_test` exercises fetching
with a mocked HTTP getter and checks adapter scoring offline rather than contacting GitHub or assuming specific host NICs.

AI filter & LAN adapter core gate: Release build succeeded; full CTest **41/41 PASS** (42.45 s, including
`content_filter_test`); isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**101.2–106.8 ms**, working set **51.2–51.3 MB**, private bytes **46.2–46.5 MB**, and EXE **6.19 MB**. All scored runs
met the 250 ms / 95 MB / 25 MB limits.

### Slice 2 Remaining Settings, SpeechDSP, Remote Adapter, AI Filter UI, and Equalizer Presets checkpoint

The Settings and Equalizer routes now expose the remaining v0.2.1 Settings controls and audio/EQ UI features without
adding duplicate settings keys or breaking existing layout coordinates:

* **Settings controls & statistics**: Podcasts section toggles `podcastVoiceBoost` and `podcastTrimSilence` (wired to
  `PlaybackController::setSpeech` / `AudioEngine`) and formats live saved time from `PodcastStore::totalSavedTimeMs()`
  (`0.0 sec saved so far` / `{min:.1} min saved so far`). Offline/Catalog/Notifications exposes `syncOnMetered`,
  `newReleaseNotifications`, and `genreLookup`. Phone Remote exposes `remoteAddress` cycling `Automatic (best LAN)`,
  live `listLanAdapters()` results, and offline-IP fallback reset. Content Filters exposes the `aiFilter` segmented
  mode (`Off`/`Mark`/`Hide`), cached blocklist status (`entries • source`), and `Update now` background worker
  (`kAiBlocklistFinishedMessage`). `scrollSettingsToCard` supports `podcasts`, `sync`/`offline`,
  `notifications`/`catalog`, `remote`, and `filters`/`ai` while keeping `proxy`/`connections` aligned.
* **Output device & Equalizer / AutoEq UI**: Settings Output device displays the endpoint mix format from
  `mixFormatFor()` (`96 kHz • 32-bit • Shared/Exclusive`) or disconnected fallback notice. `Route::Equalizer` now
  exposes all 15 `kEqPresets` via `Preset: <Name>` cycling and `Reset` (`EqPresets.h` shared with `Equalizer.cpp`),
  smooth 24-point log-frequency curve plotting (`eqResponseDb`), automatic headroom display (`eqAutoHeadroomDb`), and
  AutoEq `Import .txt` (`IFileOpenDialog` / `AutoEqCatalog::importProfileFile`) plus `Clear`
  (`unbindProfileFromDevice`).

Verification & limits: `ui_shell_test` covers card scrolling, Podcast/Sync/Notification/Genre/Remote/AI toggles and
cycling, `formatSavedTimeLabel`, updated bottom-wrap keyboard traversal, EQ preset cycling/Reset, and AutoEq Import/Clear
requests. Four `--screenshot` captures (`settings-top`, `settings-podcasts`, `settings-filters`, `equalizer`) were
visually inspected. Automated shell tests do not invoke the Win32 `IFileOpenDialog` picker for AutoEq `.txt` import,
contact GitHub live via `Update now`, or test Phone Remote binding until the Phone Remote HTTP server lands in Slice 3.

Remaining Settings & EQ UI gate: Release build succeeded; full CTest **41/41 PASS** (38.58 s); isolated `--test-stream`
exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **102.5–105.4 ms**, working set **51.2–51.6 MB**,
private bytes **45.6–46.4 MB**, and EXE **6.34 MB**. All scored runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 2 Spotify Pathfinder/Web API, HashRegistry, PlaylistTree, and verified sp_dc switching checkpoint

* **Catalog domain library (`ot_catalog`, `native/src/catalog/`)**: Shared `Track`, `Artist`, `Album`, `Playlist`,
  `PodcastShow`, `Profile`, `CardItem`, `Shelf`, `ArtistPage`, `SearchResults`, `Credits`, `CreditGroup`, and `Page<T>`
  value types decoupled from individual catalog providers. `Track::isLocallyPlayable()` is false unless `localPath` is
  populated, ensuring Spotify/cloud rows cannot masquerade as locally playable files.
* **Spotify Pathfinder & Web API (`ot_spotify`, `native/src/spotify/`)**:
  * `SpotifyHashRegistry`: 28 builtin persisted operation hashes, bundle/chunk script URL discovery, regex extraction of
    operation hashes, 412/`PersistedQueryNotFound` and variable error classification, Retry-After clamping, flat and
    structured `spotify_hashes.json` atomic persistence, and serialized `heal()` on rejected hashes.
  * `SpotifyPlaylistTree`: Folder hierarchy parser (`spotify:start-group` / `end-group`) and collapsible `treeRows`
    projection.
  * `SpotifyApi`: Dual Pathfinder GraphQL + `spclient`/Web API client with automatic 401 bearer renewal retry, 412
    hash self-healing retry, 429 `Retry-After` propagation (`ApiError`), injectable mock HTTP `Transport`, and parsers
    for `Search`, `Home`, `ArtistPage`, `ArtistReleases`, `Credits`, `BuddyList`, `WhatsNew`, `Shows`, and `Profile`.
  * `SpotifyAuth` & `SpotifySession`: Added `mintToken`, `mintAnonymousToken`, Pathfinder `profileAttributes` fallback when
    `/v1/me` fails/throttles, DPAPI `saveAccount`, and `SpotifySession::switchTo()`, which verifies the candidate account's
    `sp_dc` cookie and identity BEFORE mutating the active account, bearer token, or `accounts/` state in `main.cpp`.

Limits of this checkpoint: `spotify_auth_test` and `spotify_api_test` verify TOTP/token minting, `profileAttributes`
fallback, failed/mismatched-identity switch preservation, HashRegistry healing, and response parsing offline against mocked
HTTP transports rather than contacting live `open.spotify.com` or `api-partner.spotify.com` with user credentials;
rich UI routes (Home shelves, Search tabs, Playlist/Artist pages) remain for Checkpoint 3C.

Spotify API & Verified Switching gate: Release build succeeded; full CTest **42/42 PASS** (42.24 s, including
`spotify_api_test` and extended `spotify_auth_test`); isolated `--test-stream` exited 0; parity **84/84 PASS**; three
`--perf` runs measured HWND **101.5–112.3 ms**, working set **51.3 MB**, private bytes **46.0–46.4 MB**, and EXE
**6.36 MB**. All scored runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 2 YouTube Music Browse and MusicBrainz / ListenBrainz / Genre Lookup checkpoint

* **`ot_core` additions**: `ot::core::urlEncode` in `Util.{h,cpp}` and ListenBrainz `rateLimitRemaining` /
  `rateLimitResetIn` header parsing (`X-RateLimit-Remaining`, `X-RateLimit-Reset-In`) on `HttpResponse`.
* **YouTube Music browse (`ot_ytmusic`, `native/src/ytmusic/`)**: InnerTube WEB_REMIX search (unfiltered overview,
  filtered tabs, Featured -> Community playlist paging, continuations), album, artist (discography releases, top songs
  via `OLAK5uy_`), playlist/continuations, Home/Explore/Charts shelves, Moods & Genres, and watch-next radio queues;
  10–30 min in-memory TTL caches plus 32 MB bounded JSON-pruned disk cache (`AppPaths::ytmusicCache`). All tracks emit
  `yt:<videoId>` with empty `localPath` (`isLocallyPlayable() == false`).
* **MusicBrainz / ListenBrainz / Wikidata & Genre Lookup (`ot_musicbrainz`, `native/src/musicbrainz/`)**:
  * Polite rate-limited `mb::net` client (`HttpClient::get().request` enforcing `PublicHostGuard` & `ProxyConfig`), 1
    req/s global MusicBrainz slot, ListenBrainz `X-RateLimit-*` backoff, 4 MB LRU + disk response cache (`cache/mb`),
    and stale-on-5xx/429 fallback.
  * Full entity search/lookup, Lucene query builder/escaping, representative official release picker, Credits/relations,
    ISRC batch lookup, barcode lookup, Wikidata P18 + Wikimedia Commons photos, localized Wikipedia leads,
    ListenBrainz popularity/similar-artists/sitewide charts/fresh-releases, and LB Radio (`troi` prompts, JSPF, tag,
    artist radio, metadata hydration).
  * `ArtistGenresStore` & `lookupArtistGenres()`: v0.2.1 `cache/artist_genres.json` persistence with UTF-8 BOM, case- and
    diacritic-folded keys, 180-day (populated) / 30-day (empty) TTLs, and `Settings::flag("genreLookup")` guard.

Limits of this checkpoint: `ytmusic_test` and `musicbrainz_test` verify parsing across 42 captured InnerTube,
MusicBrainz, ListenBrainz, Wikidata, and LB Radio fixtures plus offline caching, retries, rate-limit backoff, token
forwarding, `ArtistGenresStore`, and live `PublicHostGuard` loopback blocking via mocked transports rather than calling
live `music.youtube.com`, `musicbrainz.org`, or `api.listenbrainz.org`; wiring browse/artist/credits routes into `Shell`
remains for Checkpoint 3C / Slice 3.

YTM & MusicBrainz gate: Release build succeeded; full CTest **44/44 PASS** (35.78 s, adding `ytmusic_test` and
`musicbrainz_test`); isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**94.4–105.1 ms**, working set **51.4–51.6 MB**, private bytes **45.9–46.2 MB**, and EXE **6.37 MB**. All scored runs met
the 250 ms / 95 MB / 25 MB limits.

### Slice 2 CoverImageCache, Live Accent Extraction, Present-Synced FrameClock, TrackColumns, SnoozeStore, and QueueStore checkpoint

* **`ot_gfx` CoverImageCache & pixel accent extraction (`CoverImageCache.{h,cpp}`, `Renderer.{h,cpp}`)**:
  * Quantized 4096-bin HSL `extractAccent()` extracts vibrant dominant cover accents while rejecting monochrome/transparent
    inputs; wired into `main.cpp` `refreshPlaybackState()` via asynchronous worker decode (`kCoverLoadedMessage`) so
    `coverAccent` and `coverAccentAvailable` reflect active track/cover pixels cleanly.
  * `readLocalArtworkBytes()` decodes local images, folder cover files, and embedded ID3v2 `APIC` (MP3) / `covr` (MP4/M4A)
    artwork via WIC; remote URLs go through `HttpClient::get().request` (`PublicHostGuard` + `ProxyConfig` + 16 MiB cap
    + non-image MIME rejection) and persist in `AppPaths::imageCache` with a 32 MiB LRU pixel cache. `Renderer::drawCachedCover`
    paints rounded-corner D2D bitmaps cleanly.
* **`ot_gfx` Present-synchronized scroll timing (`FrameClock.{h,cpp}`)**: `FrameClock` queries
  `DwmGetCompositionTimingInfo` composition cadence (with `EnumDisplaySettingsW` fallback) and high-resolution QPC
  timestamps (`clampDeltaSeconds` `[1 ms, 50 ms]`), replacing the fixed 16 ms `GetTickCount64` timer step in `main.cpp`.
* **`ot_core` collection & queue state (`TrackColumns.{h,cpp}`, `SnoozeStore.{h,cpp}`, `QueueStore.{h,cpp}`)**:
  * `TrackColumns`: v0.2.1 `trackColumns` token parser/serializer, progressive width collapse layout, `bpm:`/`genre:` filter
    extraction, and BPM presets.
  * `SnoozeStore`: 30-day `snooze.json` + account-scoped `snoozed.json` UTF-8 BOM persistence and automatic expiry pruning.
  * `QueueStore`: multi-queue `queues.json` UTF-8 BOM persistence (`createQueue`, `renameQueue`, `deleteQueue`, `enqueue`,
    `playNext`, `moveOrderItem`, `removeAtOrder`, `clearUpcoming`) preserving unknown JSON fields and enforcing
    `isLocallyPlayable() == false` for cloud tracks.

Limits of this checkpoint: `cover_cache_test` exercises embedded ID3 `APIC` decode, WIC pixel scaling, accent
extraction, and HTTP image disk caching against a mocked fetcher plus unmocked `PublicHostGuard` loopback blocking rather
than contacting live CDN servers or capturing a high-Hz VRR live scroll trace; rendering live artwork cards, rich
`TrackTable`, Home support card, Search filters, Library tabs, and interactive Queue UI in `Shell` follows immediately
in Checkpoint 3C-2.

CoverCache & Collections gate: Release build succeeded; full CTest **46/46 PASS** (44.65 s, adding `cover_cache_test`
and `track_collections_test`); isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured
HWND **98.1–103.8 ms**, working set **51.2–51.6 MB**, private bytes **45.9–46.5 MB**, and EXE **6.40 MB**. All scored
runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 2 Primary Page Parity, RichTrackTable, Cover Rendering & Queue Drawer (Checkpoint 3C-2)

Checkpoint 3C-2 wires the Checkpoint 3C-1 foundations and catalog services directly into `ot_ui` (`Shell.{h,cpp}`) and
the main Win32 host (`native/src/app/{CMakeLists.txt,main.cpp}`):

* **Home route (`ScrollSurface::Home`, Support Card & YTM Shelves)**: `paintHome` renders the Jump Back In grid with
  cover thumbnails, the GitHub Support Card controlled by `supportCardHiddenAt` with `View on GitHub` (`ShellExecuteW`)
  and 30-day `Remind me later` persistence, plus background `ot::ytm::home()` shelves (`kHomeShelvesLoadedMessage`,
  suppressed under `--perf` and `--screenshot`) keeping cloud cards non-locally-playable until downloaded.
* **Search route filters, AI filter & pagination**: Category pills (`Songs`, `Albums`, `Artists`, `Lists`, `MB`) sit beside
  the search box; `SearchFilterMode` switches between debounced `YouTubeCatalogSearch` songs, `ot::ytm::searchMore`
  albums/artists/playlists/continuations, and `ot::mb::search` catalog lookups; rows render `CoverImageCache` thumbnails,
  `[AI]` amber badges (`mark`) or exclusion (`hide`) via `ContentFilterStore`, explicit `[CLOUD]` / `[CATALOG]` badges,
  browse collection dispatch (`kBrowseCollectionLoadedMessage`), and `Load more results` pagination.
* **Library tabs & RichTrackTable (`LikedSongs` & `LibraryTab::Tracks`)**: Library adds `History`, `Tracks`, `Albums`,
  and `Artists` tabs alongside its persistent `View`/`Sort`/`Playlists`/`Liked` actions; `LikedSongs` implements
  `RichTrackTable` with `trackColumns` mask cycling (`Cols`), `BPM` preset range filtering (`All`/`Calm`/`Walk`/`Upbeat`/`Run`),
  `keyNotation` cycling (`camelot`/`musical`/`both`), ISO `YYYY-MM-DD` added dates, clipped `ALBUM` cells, clickable
  ascending/descending column sort headers, Shift-range and Ctrl-toggle multi-select, batch `Play Next`/`Queue`/`Snooze`
  30d/`Unsnooze` via `SnoozeStore` + `QueueStore`, and BPM/Camelot enrichment from `bpm.json`.
* **Live Covers & Multi-Queue Drawer (`ScrollSurface::Queue`)**: `paintCoverArt` renders rounded `CoverImageCache` artwork
  across `NowPlaying`, `PlayerBar`, and `MiniPlayer` (`strip`/`square`/`wide`); both `NowPlaying` and `PlayerBar` expose
  a `Queue (N)` toggle for the dockable Queue Drawer supporting multi-queue tabs, `+ Queue`, `ot::audio::optimize`
  Smart Order reordering, Up/Down move, remove, clear, `Escape` dismissal, and explicit `[LOCAL]` vs `[STREAM]` status
  (cloud items enqueue for download instead of claiming local playback).

Verification & Limits: `ui_shell_test` expanded with 5 automated UI interaction suites (`testHomeSupportCardAndShelves`,
`testSearchCategoryPillsAiFilterAndPagination`, `testRichTrackTableColumnsSortBpmMultiSelectAndSnooze`,
`testLibraryTabsAndUnifiedTrackPlayback`, `testQueueDrawerMultiQueueSmartOrderAndProvenance`). Captured and visually
inspected isolated `--screenshot` PNGs for `home`, `search`, `library`, `liked-songs`, and `now-playing` (with seeded
`liked_tracks.json`, `snooze.json`, `bpm.json`, `queues.json`, and `history.json`). Interactive Win32 multi-step mouse
captures of an open Queue Drawer, live `ShellExecuteW` launch, and live network YTM Home shelf / MusicBrainz responses in
a windowed session were not exercised interactively here (offline unit/fixture coverage only).

Checkpoint 3C-2 gate: Release build succeeded; full CTest **46/46 PASS** (37.00 s); isolated `--test-stream` exited 0
(0 failures); parity **84/84 PASS**; three `--perf` runs measured HWND **98.1–121.5 ms**, working set **51.5–52.0 MB**,
private bytes **46.0–46.3 MB**, and EXE **6.96 MB** (all within 250 ms / 95 MB / 25 MB budgets).

### Slice 1B audit & Checkpoint 3D — Windows shell integration, HKCU guard & crash recovery (`ot_winshell`)

- **Slice 1B audit**: Confirmed `radio_test` (7 offline container/playlist/HLS/ICY tests) and `transcoder_test` (5 CBR MP3
  / SponsorBlock cut / ID3v2.4 + `APIC` + `USLT` + `TXXX:replaygain_track_gain` tests) already cover the implemented offline
  pipelines. Inspected `Wasapi::renderLoop()` (`native/src/audio/Wasapi.cpp`): on render/padding errors it currently
  continues polling while `_renderStop` is false without automatic `AUDCLNT_E_DEVICE_INVALIDATED` failover to a new
  default endpoint. Recorded limits remain unchanged: no public radio station contacted, live HTTPS stream/HE-AAC v2 and
  concatenated-fMP4 MF SourceReader remain unverified/unsupported, and physical DAC hotplug or hardware transition mid-fade
  is not exercised.
- **`OMNITUNE_DATA_DIR` HKCU isolation (`AppPaths`, `SetupRegistration`, `WinShell`)**: Added `AppPaths::isSandboxDataDir()`
  and guarded HKCU uninstall/Run/AUMID/Jump List/WinRT toast writes so sandboxed test/CLI/gate runs never touch the
  real user registry keys while isolated test subkeys still round-trip cleanly.
- **Native Windows shell library (`native/src/winshell/`)**:
  - `WinShell.{h,cpp}`: process/window AUMID identity (`OmniTune.App`), Direct2D SVG rasterization (`ID2D1DeviceContext5`) +
    WIC `.ico`/`.png` generation (`renderAppIcon`, `renderGlyph`, `trayMarkIcon`, `squareCoverPng`), `WindowIcon`, theme-aware
    Jump List task icons (`play`/`next`/`prev`/`mini-player`), `ICustomDestinationList` Jump List builder, `--command <name>`
    WM_COPYDATA instance forwarding (`kWindowClass = L"OmniTune.MainWindow"`), and `ITaskbarList3` `ThumbBar` + progress state.
  - `Tray.{h,cpp}`: hidden `OmniTune.TrayWindow` with `TaskbarCreated` re-registration, `uxtheme` Light/Dark context menu,
    mono/accent mark toggle, balloon notifications, `closeToTray`, and `startInTray`.
  - `Smtc.{h,cpp}`: C++/WinRT `SystemMediaTransportControls` interop marshaling media button/seek/rate events back to the
    UI thread plus 256px square cover thumbnail sync (`squareCoverPng`).
  - `SongNotification.{h,cpp}` & `SongNotifier.{h,cpp}`: 9-verdict decision engine (quiet hours, fullscreen/DWM 90%
    occlusion via `DWMWA_CLOAKED` / `DWMWA_EXTENDED_FRAME_BOUNDS`, `SHQueryUserNotificationState`, media-control grace,
    burst cap), XML toast builder with Next/Like buttons, 256px rotating artwork PNGs, WinRT toast dispatch, and `Tray` fallback.
  - App integration (`native/src/app/main.cpp`): wired `--command`, `WM_DPICHANGED` (preserving `Window::handle` swapchain
    scaling), `WM_SETTINGCHANGE`, global hotkeys + 56-action shortcut dispatch with text-input gating, and `CrashHandler::consumeUnreported()`
    next-boot recovery toast prompt.
- **Tests & limits**: Added `winshell_test` (`native/tests/winshell/winshell_test.cpp`) and synchronized `native/parity/test-map.json`.
  Observed limits: physical Explorer taskbar icon/Jump List activation, hardware media-key presses into SMTC, and live WinRT
  action-center toast clicks on an unpackaged build or under `OMNITUNE_DATA_DIR` HKCU guarding are not automated in CI.

Checkpoint 3D gate: Release build succeeded; full CTest **47/47 PASS** (44.85 s); isolated `--test-stream` exited 0
(0 failures); parity **84/84 PASS**; three `--perf` runs measured HWND **121.5–128.2 ms**, working set **49.6–51.8 MB**,
private bytes **46.1–46.2 MB**, and EXE **7.10 MB** (all within 250 ms / 95 MB / 25 MB budgets).

### Checkpoint 3E — Zero-copy DXVA2/D3D11 Media Foundation video pipeline, Official Video alignment & pop-out window (`ot_video`)

- **Shared multithreaded D3D11/D2D1 graphics (`ot_gfx`)**: Switched `Renderer` to `D2D1_FACTORY_TYPE_MULTI_THREADED` +
  `ID3D10Multithread::SetMultithreadProtected(TRUE)`, exposed `d3dDevice()`, `d2dContext()`, `d2dMultithread()`, and
  device `generation()`, added shared-device multi-window initialization (`Renderer::initializeShared`, `WindowOptions::shareResourcesFrom`,
  non-copying shared `EmbeddedFonts` pointer), and added `Renderer::drawBitmapRect(...)` for aperture-cropped
  contain/cover drawing with optional rounded clipping. Added `contentLength` / `contentRangeTotal` metadata to
  `ot::core::HttpStreamInfo`.
- **Native video decode & GPU presenter (`native/src/video/`, `ot_video`)**:
  - `VideoStreams.{h,cpp}`: H.264-priority / VP9 & AV1 fallback stream picker (`pickVideoStream`), `probeMediaFoundationDecoders()`
    (cached MFT + WebM ByteStreamHandler query), `looksStatic()` bitrate heuristic, and `resolveYouTubeVideoManifest()`
    (video-only, muxed, and smallest Opus soundtrack via `YoutubeExplode`).
  - `VideoByteStream.{h,cpp}`: SSRF-guarded WinHTTP ranged `VideoRangeBuffer` (`PublicHostGuard`, read-ahead window,
    out-of-order range seek prioritization, temporary delete-on-close backing file, instant cancel) + async `IMFByteStream`
    (`MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION` + fragmented MP4 `ByteStreamView` offset mapping via `ot::audio::parseFmp4Index`).
  - `VideoDecoder.{h,cpp}`: Media Foundation DXVA2/D3D11 `IMFDXGIDeviceManager` `SourceReader` decoding `NV12` into
    pooled `ID3D11Texture2D` slots inside `ID2D1Multithread` lock (releasing decoder samples immediately), automatic
    `MF_MT_MINIMUM_DISPLAY_APERTURE` / `GEOMETRIC_APERTURE` cropping, BT.709/BT.601 + nominal range handling, `sidx`
    segment seeks, and CPU `RGB32` software fallback.
  - `FrameScheduler.{h,cpp}` & `VideoPlayer.{h,cpp}`: pairs `ot::video::SyncScheduler` (`TimeMap`, `SponsorCut`,
    playback rate) with `FrameScheduler` (jump resync, catch-up skip, frame drop) and converts `NV12` slot textures
    to persistent `DXGI_FORMAT_B8G8R8A8_UNORM` display texture on the GPU via `ID3D11VideoContext::VideoProcessorBlt`,
    wrapped once as `ID2D1Bitmap1` (zero CPU frame copy).
  - `OfficialVideo.{h,cpp}`: `OfficialVideoCache` (`cache/official-video.json`, 30d/7d TTLs, manual picks & user
    rejections), 12 kHz mono WebM/MP4 soundtrack extraction, `alignSoundtrackFiles` cross-correlation into `TimeMap`
    anchors, and `findOfficialCandidates` / `resolveAndAlignCandidate`.
- **UI, pop-out window & settings integration (`Shell`, `main.cpp`)**:
  - Added Settings › **Video playback** card (`videoQuality` `360p`/`480p`/`720p`/`1080p`, `videoOfficial`,
    `rememberVideoMode`, matching existing v0.2.1 `settings.json` keys).
  - Added Now Playing video toolbar (`Video: On`, `Pop-out video`, `Video match...`), zero-copy inline stage,
    Official Video Picker modal (`Use track upload`, `Cover only`, candidate alignment), shortcuts (`video-mode` `W`,
    `video-window` `Shift+W`), and shared-device resizable `OmniTune Video` pop-out window (`videoX`/`Y`/`W`/`H`,
    `videoOnTop`, `F11`/double-click fullscreen).
- **Tests, visual inspection & limits**: Added `video_decode_test` (`native/tests/video_decode/video_decode_test.cpp`),
  extended `ui_shell_test` (`testVideoSettingsAndNowPlayingControls`), updated `native/parity/test-map.json`, and
  visually inspected `--screenshot` captures for `--route settings --open-card video` and `--route now-playing`.
  Observed limits: `video_decode_test` exercised a locally generated H.264 MP4 on the host GPU (`DXVA2+VideoProcessor`
  zero-copy path passed); live YouTube VP9/AV1 playback, live pop-out `OmniTune Video` window interaction, and
  end-to-end live soundtrack network download + alignment remain unverified offline and depend on host MFT extensions
  and live responses.

Checkpoint 3E gate: Release build succeeded; full CTest **48/48 PASS** (44.39 s); isolated `--test-stream` exited 0
(0 failures); parity **84/84 PASS**; three `--perf` runs measured HWND **110.9–119.2 ms**, working set **49.3–51.7 MB**,
private bytes **45.7–46.2 MB**, and EXE **7.28 MB** (all within 250 ms / 95 MB / 25 MB budgets).

### Checkpoint 3F — Multi-provider lyrics, Genius/LRCLIB search, karaoke rendering & Sync Studio enhancements (`ot_lyrics`, `ot_gfx`, `ot_ui`, `ot_spotify`)

- **Lyrics providers, formats & local tags (`native/src/lyrics/LyricsProvider.{h,cpp}`)**: Implemented parsers and
  serializers for Enhanced LRC (`<mm:ss.xx>` word spans and line round-tripping), Apple Music / BetterLyrics TTML
  (`xml:lang`, word timing spans, `ttm:agent` duets `Voice::One/Two`, `ttm:role="x-bg"` background vocals, and
  durations), KuGou KRC (16-byte XOR key + `ot_miniz` zlib inflate), NetEase YRC, and Spotify `color-lyrics` JSON
  (wired via `SpotifyApi::trackLyricsJson`). Added local `.lrc` sidecar, ID3v2 (`SYLT` / `USLT`), MP4 `©lyr` atom, and
  Windows Shell `PKEY_Music_Lyrics` extraction, plus Genius `/api/search/lyric` snippet/UTF-16 highlight matching and
  LRCLIB duration-ranked candidate search with offline `HttpGetFn` test injection.
- **Persistent cache, offsets & romanization (`native/src/lyrics/LyricsCache.{h,cpp}`)**: Implemented
  `LyricsOffsetStore` (`lyrics-offsets.json` clamped per-track offsets and `Auto`/`Lrclib`/`Spotify`/`Source`/`None`
  choices), `LyricsDiskCache` (positive hit cache plus 7-day negative TTL per source), `RomanizationCache` wired to
  `detectLanguage`/`detectScript`/`romanize` (including Windows Japanese phonetic analyzer for Kanji/Kana alongside
  Korean, Russian, and contextual Ukrainian), and `fetchOrLoadTrackLyrics` priority waterfall (local `.lrc`/tags ->
  explicit choice -> disk cache -> configured source waterfall). `DownloadJob` now gates MP3 `SYLT` tags and `.lrc`
  sidecar writes behind `lyricsInDownloads`.
- **Direct2D/DirectWrite karaoke & highlight rendering (`ot_gfx`)**: Added `Renderer::drawKaraokeLine(...)` using
  `IDWriteTextLayout::HitTestTextPosition` per-row clip sweep and `Renderer::drawHighlightedText(...)` using
  `HitTestTextRange` + `SetDrawingEffect` for matched Genius lyric snippets. `karaokeCharProgress(..., !reduceMotion)`
  quantizes to whole word/line steps when `reduceMotion` is enabled.
- **UI shell, shortcuts & Sync Studio (`Shell.{h,cpp}`, `main.cpp`)**: Added the `Lyrics` category pill in Search
  with snippet highlighting and click-to-search playback handoff; Now Playing toolbar controls (`Lyrics`, `Wrong
  lyrics?`, `Rom`, `-0.25`/`+0.25`/reset offset), inline synced lyrics pane with click-to-seek, and bottom synced
  caption overlay when inline video is active; `Ctrl+Shift+L` Fullscreen Lyrics overlay with drifting `coverAccent`
  backdrop, duet alignment, `[` / `]` offset hotkeys, wheel scrolling, and bottom scrub bar; `Wrong lyrics?` candidate
  picker modal; Settings › `LYRICS` controls (`lyricsEnabled`, `lyricsRomanize`, `lyricsInDownloads`,
  `lyricsSources` presets); and Sync Studio `Align clipboard` (LCS), `Fetch online`, auto-advance tap stamping, and
  live Step 3 karaoke preview with click-to-seek.
- **Verification & honest limits**: `lyrics_provider_test` (all parsers, synthetic XOR+zlib KRC, synthetic ID3v2/MP4
  tags, sidecar, Genius/LRCLIB offline mocks, 7-day negative TTL, offsets/choices, Romanization cache, and Reduce
  Motion sweep) and extended `ui_shell_test` pass offline. Live requests to third-party lyric hosts (`betterlyrics`,
  `paxsenix`, `lrclib.net`, `genius.com`, KuGou/NetEase, Spotify `color-lyrics`) were not exercised; Shell `PKEY_Music_Lyrics`
  COM property lookup is compiled against Windows propsys without a live WMA/FLAC media fixture; and `--screenshot`
  captures (`settings.png` at `lyrics-settings`, `search.png`, `now-playing.png`, `sync-studio.png`) were visually
  inspected in the idle shell state without active playback rendering fullscreen/inline karaoke frames at screenshot time.

Checkpoint 3F gate: Release build succeeded; full CTest **49/49 PASS** (36.91 s, adding `lyrics_provider_test` and
extended `ui_shell_test`); isolated `--test-stream` exited 0 (0 failures); parity **84/84 PASS**; three `--perf` runs
measured HWND **78.4–80.3 ms**, working set **51.9–52.1 MB**, private bytes **46.2–46.9 MB**, and EXE **7.58 MB** (all
within 250 ms / 95 MB / 25 MB budgets); inspected `settings.png`, `search.png`, `now-playing.png`, and `sync-studio.png`.

### Checkpoint 3G — Phone Remote Control HTTP/SSE LAN server, QR pairing & device revocation (`ot_remote`, `ot_ui`, `OmniTune`)

- **Core server, auth, HTTP/SSE & state (`native/src/remote/`, `AppPaths::remoteSecrets`)**:
  - `RemoteAuth`: DPAPI-encrypted `remote.dat` (`ot::core::Secret`) persisting pairing secret and up to `kMaxDevices = 16`
    paired phones (LRU eviction on overflow, SHA-256 token hashes with constant-time comparison, User-Agent OS/browser
    naming, `rotateSecret()` keeping existing device tokens valid, debounced `saveIfDirty`) plus per-IP exponential
    backoff `Throttle` for failed auth/pair attempts.
  - `RemoteHttp`: bounded HTTP/1.1 keep-alive & pipelining parser (`400`/`413`/`414`/`431`/`501`/`505` status guards,
    `Content-Length` + `Transfer-Encoding` conflict rejection, percent-decoding NUL safety) and serializer (`HEAD` strip,
    `X-Content-Type-Options: nosniff`, `Referrer-Policy: no-referrer`, SSE helpers).
  - `RemoteApi`: Host DNS-rebinding check (`allowedHost` accepting localhost and dotted IPv4 only, rejecting hostnames
    with `403`), embedded `remote/{index.html,app.js,app.css}`, `fonts/*`, `icons/24/*`, and `logo/logo-mark.svg` via
    `ot::core::resources::load` with branding, CSP, and ETag `304` caching, dynamic `/theme.css` generated from
    embedded `tokens.dark.json` / `tokens.light.json`, `/api/i18n`, rate-limited `/api/pair`, Bearer `/api/state`,
    `/api/events` SSE, `/api/unpair`, `/api/cmd`, `/api/library`, `/api/search`, `/api/album`, `/api/playlist`,
    `/api/artist`, and `/api/cover/<16hex>`.
  - `RemoteState`: v0.2.1 JSON formatters (`stateJson`, `queueJson`, `positionJson`, `trackJson`, `albumJson`,
    `artistJson`, `playlistJson`), `buildRemoteI18nJson`, and `encodeQrCode` wrapping embedded Nayuki `qrcodegen`.
  - `RemoteServer`: non-blocking IPv4 WinSock2 `WSAPoll` listener (`SO_EXCLUSIVEADDRUSE` across up to 10 port attempts,
    loopback UDP wake socket, connection/SSE stream caps, backlog limit, idle/request/reply timeouts, 1s `onTick`
    position+lyric updates, 15s `: ping` heartbeats, `dropDevice()` disconnection).
- **UI & desktop controller (`Shell.{h,cpp}`, `RemoteController.{h,cpp}`, `main.cpp`)**:
  - Settings › `PHONE REMOTE SERVER & PAIRING` adds the `Phone remote server` toggle (`remoteEnabled`), LAN pairing URL
    & manual code status row, `Show QR code` & `New code` buttons, paired device cards with connection state and `Revoke`
    buttons, keyboard Tab/Shift+Tab/Enter navigation, and `scrollSettingsToCard` anchors (`remote-server`,
    `remote-pairing`, `remote-qr`, `phone-remote`).
  - Centered `Pair your phone` modal (`paintRemoteQrModal`) renders the pixel-snapped `QrMatrix` with a 4-module white
    quiet zone, monospace LAN URL, manual pairing code, connected count, `New code`, and `Close` (`Escape`/backdrop).
  - `RemoteController` bridges playback/queue state, `LikedTracksStore` + `LocalPlaylistStore` `/api/library` and
    `/api/playlist?id=liked`, SSRF-guarded remote cover fetches (`HttpClient`) / local audio tag artwork reads
    (`readLocalArtworkBytes`), detached worker threads for YTM `/api/search`, `/api/album`, `/api/playlist`, and
    `/api/artist`, and UI-thread `PostMessageW` execution of `/api/cmd` (`toggle`, `play`, `pause`, `prev`, `next`,
    `seek`, `volume`, `like`, `shuffle`, `repeat`, `jump`, `remove`, `playList`, `playNext`, `enqueue`).
- **Verification & honest limits**: `remote_test` verifies DPAPI `remote.dat` round-trip, `kMaxDevices=16` LRU
  eviction, secret rotation, throttle backoff, pipelined HTTP parser/limits, `allowedHost` DNS-rebinding `403`,
  embedded `/`, `/app.js`, `/theme.css` ETag `304`, `/api/i18n`, `/api/pair`, `/api/unpair`, QR matrix finder patterns,
  and a live `127.0.0.1` loopback WinSock server serving HTTP, SSE `/api/events` (`state` + `onTick` `pos`), async
  `/api/cmd`, and `dropDevice()` EOF. `ui_shell_test` covers `remote-server` card scroll, `remoteEnabled` toggle, QR
  modal open/lazy QR matrix/rotate/Escape, and `Revoke` device action. No external physical phone on a LAN browser
  connected to the running server during automated tests; loopback verification and static `--screenshot` inspection
  (`remote-server.png`, `remote-qr.png`) confirm behavior and rendered QR layout locally.

Checkpoint 3G gate: Release build succeeded; full CTest **50/50 PASS** (36.81 s, adding `remote_test` and extending
`ui_shell_test`); isolated `--test-stream` exited 0 on retry after one transient external googlevideo 403; parity
**84/84 PASS**; three `--perf` runs measured HWND **76.4–78.2 ms**, working set **52.0–52.5 MB**, private bytes
**46.1–46.9 MB**, and EXE **7.91 MB** (all within 250 ms / 95 MB / 25 MB budgets); inspected `remote-server.png` and
`remote-qr.png`.

### Checkpoint 3H — Casting (`ot_cast`), Listen Together & Taste Blend (`ot_social`), Podcasts (`ot_podcasts`) & Desktop UI

- **Casting (`native/src/cast/`, `CastProtocol`, `CastDiscovery`, `CastMediaServer`, `CastRenderer`)**:
  - Multi-NIC SSDP (`upnp:rootdevice` / `MediaRenderer` / `ZonePlayer`) and mDNS (`_googlecast._tcp.local` DNS
    compression) discovery + `lanHttpRequest` UPnP XML & SOAP transport.
  - `CastMediaServer`: token-gated WinSock HTTP/1.1 `206 Partial Content` range server on ports `49100..49139`
    serving local audio files, MF 16-bit WAV transcode fallback for DLNA/Sonos, DLNA streaming headers, and
    SSRF-guarded proxy relay.
  - `CastingService`: Chromecast CASTV2 over Schannel TLS (`CastTlsSocket`, port `8009`, `CC1AD845` Default Media
    Receiver, 5s PING/PONG heartbeat) plus DLNA/Sonos UPnP AVTransport/RenderingControl SOAP state machine, playback
    handoff (pausing local WASAPI playback on connect, auto-casting on track changes, routing PlayerBar toggle/seek
    when connected), and `castDevice*` persistence in `settings.json`.
- **Listen Together & Taste Blend (`native/src/social/`, `EnvelopeCrypto`, `MqttLite`, `ListenTogether`, `BlendService`)**:
  - `EnvelopeCrypto`: BCrypt AES-256-GCM sealing/opening (`J\x01||nonce[12]||ct||tag[16]` for Jam and `nonce||tag||ct`
    for Blend) with topic AAD authentication and CSPRNG invite keys.
  - `MqttLite` + `ListenTogetherService`: MQTT 3.1.1 over WinSock TCP with LWT, RETAIN publish, 64-bit sliding
    anti-replay window, ping/pong clock drift tracking, `omnitune://` & `shadetube://` invite links, member list with
    kick/ban and link rotation, guest-control toggle, and 10-minute DPAPI resume persistence (`jam-host.dat`,
    `jam-guest.dat`, `jam.json`).
  - `BlendService`: DPAPI `blends.dat` persistence, 180-day window / 60-day half-life taste extraction from
    `HistoryStore` + `LikedTracksStore` fallback, FNV-1a song/artist keys, 70/30 cubic-curved match %, 50-row
    shared-first interleaved mix builder, MQTT encrypted profile sync, and `Play Mix` queue loading.
- **Podcasts (`native/src/podcasts/`, `PodcastService`)**:
  - Apple iTunes Search & Top Charts integration, `xmllite` RSS/iTunes/Podlove Simple Chapters/Podcasting 2.0 XML
    parser with 30-minute disk cache (`podcastCache`), JSON external chapter fetching, episode downloader to
    `<downloadsRoot>/Podcasts/<Show>/` with Win32 `INetworkCostManager` metered-network guard (`syncOnMetered`),
    OPML 2.0 import/export via Win32 file dialogs, episode progress resumption, and `SavedTimeMs` tracking when
    `podcastTrimSilence` accelerates speech playback.
- **Desktop UI & App Wiring (`Shell.{h,cpp}`, `SocialPodcastController.{h,cpp}`, `main.cpp`)**:
  - Added `Cast`/`Casting` button on PlayerBar + centered `Cast to device` modal (`Scan LAN`, device selection,
    Play/Pause, Vol-/+, Disconnect, `--open-card cast`), `Podcasts` sidebar route (`Subscriptions`/`Discover`/`Downloaded`,
    OPML buttons, RSS/directory search, Top Charts, show list + subscribe, spring-scrolling episode cards, expandable
    clickable chapter jump panel), and `Social` sidebar route (`Listen Together` host/join/invite/members/kick +
    `Taste Blend` create/join/pills/match%/`Play Mix`/`Refresh`/`Leave`/spring-scrolling mix list).
  - Updated `ShellState` keyboard focus order (`+2` sidebar routes -> `Podcasts` and `Social`) and wired Ctrl+V
    paste into Podcasts query and Social invite inputs.
- **Verification & honest limits**: `cast_test` verifies SSDP/UPnP/DIDL/mDNS/CASTV2 codecs, live `127.0.0.1` loopback
  `CastMediaServer` `HEAD`/`206` ranges & 404 rejection, and mock-SOAP DLNA `CastingService` transport state;
  `social_test` verifies BCrypt AES-256-GCM envelopes + tamper rejection, replay window, live `127.0.0.1` loopback
  WinSock MQTT 3.1.1 broker Listen Together host/guest state sync + DPAPI reload, and Blend match/mix + loopback sync;
  `podcasts_test` verifies RSS/Podlove/Podcasting 2.0 XML via `xmllite`, 30m cache, external JSON chapters, mocked
  Apple directory/charts, OPML 2.0 round-trip, `SavedTimeMs`, and `INetworkCostManager`; `ui_shell_test` covers
  Cast modal, Podcasts route/chapters/OPML, Social Jam/Blend & spring scroll, and shifted sidebar Tab navigation. No
  physical Chromecast/Sonos/DLNA hardware on a LAN, live public MQTT broker, or live Apple/RSS endpoints were contacted
  by automated tests. Live `--screenshot` images (`podcasts.png`, `social.png`, and Cast modal `home.png`) were
  visually inspected.

Checkpoint 3H gate: Release build succeeded; full CTest **52/52 PASS** (`cast_test`, `social_test`, extended
`podcasts_test` & `ui_shell_test` included); isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf`
runs measured HWND **73.3–86.3 ms**, working set **52.2–52.6 MB**, private bytes **46.1–46.9 MB**, and EXE **8.56 MB**
(all within 250 ms / 95 MB / 25 MB budgets); inspected `podcasts.png`, `social.png`, and Cast modal `home.png`.

### Slice 2 Library grid/list checkpoint

The Library toolbar now switches between the existing single-column list and a three-column grid. Both modes use the
active Recent, Track A–Z, or Artist A–Z ordering. The grid groups three history entries per spring-scroll row and
supports Left/Right movement within a row plus Up/Down by one grid row; the existing list navigation remains one row
per Up/Down. The grid uses accent monograms because the current history records do not retain artwork. Switching view
resets scroll position. The selection is session-only and history rows still do not carry a playable local path.
`ui_shell_test` covers the view toggle, grid-row keyboard movement, wheel scrolling, and reset when returning to List.

Library grid/list gate: Release build succeeded; focused `ui_shell_test` and full CTest **34/34 PASS**; isolated
`--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **86.6–98.6 ms**, working set
**51.2–51.5 MB**, private bytes **46.0–46.2 MB**, and EXE **6.15 MB**.

### Slice 2 playlist cover editing checkpoint

The local playlist editor can choose or remove a JPEG cover. WIC rejects non-JPEG input, files above 64 MiB, and
images larger than 4096 pixels per side; accepted images are center-cropped to a square, resized to at most 640×640,
and encoded with progressively lower JPEG quality and dimensions until they fit the v0.2.1 256 KiB cover limit. The
saved `images` entry retains the existing `{url,width,height}` schema and points into the app's `playlist-covers`
directory. The renderer caches disk images and center-crops them into both collection rows and the editor header.
Removing a cover clears the `images` array. `playlist_test` covers image-array validation, removal and persistence;
`embedded_assets_test` generates a wide JPEG and verifies normalized JPEG dimensions and size; `ui_shell_test` checks
the choose/remove request states. Actual interaction with the Windows file picker and a populated cover editor was
not exercised in this gate.

Playlist cover gate: Release build succeeded; focused `playlist_test`, `ui_shell_test`, and `embedded_assets_test`
passed; full CTest **34/34 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs
measured HWND **90.2–92.8 ms**, working set **51.2–51.4 MB**, private bytes **45.9–46.3 MB**, and EXE **6.15 MB**.

### Slice 2 Playlist track reorder checkpoint

Playlist rows can now be dragged after a 6-DIP pointer threshold; a floating card follows the pointer and dropping
inside the track list persists the new order. The existing up/down controls use the same move operation. The store
returns the inverse permutation so the Undo button or Ctrl+Z restores the previous order; the same single-edit Undo
surface continues to restore the most recently removed track. `playlist_test` covers persisted moves and applying
the inverse order, while `ui_shell_test` covers the drag gesture and source/destination request. Automated shell tests
do not exercise a live Win32 mouse drag or inspect the drag card interactively.

Playlist reorder gate: Release build succeeded; focused `playlist_test` and `ui_shell_test` passed; full CTest
**34/34 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**88.8–103.7 ms**, working set **51.0–51.5 MB**, private bytes **46.0–46.7 MB**, and EXE **6.16 MB**.

### Slice 2 Reduce Motion setting checkpoint

Theme Studio now exposes the existing v0.2.1 `reduceMotion` setting with both pointer and keyboard activation. The
preference loads from and saves to `settings.json`; it disables the Search shimmer and CoverBackdrop timers, suppresses
HeartPop, renders a static shimmer/backdrop, and snaps spring-scroll targets into place. The two lower Theme Studio
controls were compacted so both stay inside the preset card at the captured 720p layout. `ui_shell_test` covers the
toggle through click and Tab/Enter, immediate scroll snapping, and HeartPop suppression. A Theme Studio screenshot was
captured and visually inspected; no live mouse-driven session was used.

Reduce Motion gate: Release build succeeded; focused `settings_test` and `ui_shell_test` passed; full CTest
**34/34 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; the Theme Studio screenshot was captured
and inspected; three `--perf` runs measured HWND **84.9–95.7 ms**, working set **51.0–51.4 MB**, private bytes
**46.1–46.3 MB**, and EXE **6.16 MB**.

### Slice 3 podcast persistence checkpoint

`PodcastStore` reads and writes the v0.2.1 `podcasts/podcasts.json` DTO, including subscriptions, episode progress,
download path records, total saved time, and per-show `SavedTimeMs`. Reads are case-insensitive like `SafeStorage`,
unknown root/show/episode fields survive updates, existing progress and valid downloaded files hydrate episode rows,
feed refreshes merge into the saved show without dropping its overrides, and the legacy
`podcasts/subscriptions.json` list is used when the new state file is absent. Played state uses the v0.2.1 95% or
30-second threshold. Corrupt state is backed up and starts from an empty writable store. Clearing a download reference
does not delete the file; a future download UI owns that action. `podcasts_test` covers migration, state round-trip,
unknown-field preservation, progress, download references, saved-time accounting, BOM output, and corrupt-file backup.
Feed fetching, audio downloads, chapter presentation, and the podcast UI are not implemented or exercised here.

Podcast persistence gate: Release build succeeded; focused `podcasts_test` passed; full CTest **35/35 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **102.8–109.2 ms**,
working set **51.3 MB**, private bytes **46.0–46.2 MB**, and EXE **6.16 MB**.

### Slice 3 podcast chapter metadata checkpoint

`PodcastChapters` parses bounded Podcasting 2.0 chapter JSON (up to 1 MiB and 1,000 accepted entries), ignores
malformed rows and `toc:false`, converts numeric second offsets to milliseconds, and keeps only HTTP(S) image and
chapter links. Normalization sorts by start time, removes duplicate starts, fills missing end times from the next
chapter or episode duration, and drops a lone chapter that describes the whole episode. RSS duration and chapter
time helpers cover decimal seconds and colon-separated forms. `podcasts_test` covers filtering, URL handling,
rounding, normalization and limits. Local ID3/MP4 chapter extraction, feed fetching and podcast UI/data binding remain
open; the parser is currently an offline core helper.

Podcast chapter metadata gate: Release build succeeded; focused `podcasts_test` **1/1 PASS**; full CTest
**35/35 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**99.3–115.2 ms**, working set **49.1–49.4 MB**, private bytes **45.6–46.2 MB**, and EXE **6.16 MB**.

### Slice 4 setup package verification checkpoint

`ot_setup` reads the exact 64-byte little-endian `OTSETUP1` footer used by `tools/package.ps1`, parses the version
and unpacked-size JSON metadata, checks offsets and lengths against the executable size, and bounds metadata and
declared unpacked size. It copies the embedded ZIP to a temporary file in 128 KiB blocks, verifies the payload with
Windows BCrypt SHA-256, then replaces the staged destination only after a match. `setup_payload_test` covers a valid
package, exact payload copy, tampering, absent files, marker mismatch, malformed JSON and invalid unpacked sizes.
Safe ZIP extraction is covered in the following checkpoint. The native setup executable/UI, installer mutex,
registration/shortcuts, uninstall flow and MSI exit codes remain open.

Setup package verification gate: Release build succeeded; focused `setup_payload_test` **1/1 PASS**; full CTest
**36/36 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**76.7–83.7 ms**, working set **48.9–49.0 MB**, private bytes **45.4–45.7 MB**, and EXE **6.16 MB**.

### Slice 4 setup safe extraction checkpoint

`verifyAndUnpackPayload` verifies the appended ZIP before extraction and requires an empty staging directory. Each
entry is CRC-checked as it streams to disk; UTF-8 names must remain under the staging root. Absolute paths, `..`,
alternate data streams, Unix symlinks, the reserved `payload.zip` name, unsupported/encrypted entries, over 50,000
entries, and expansion beyond the declared size or 2 GiB cap are rejected. `setup_test` now also covers a one-letter
filename, which the prior containment helper incorrectly rejected. The test builds ZIPs in memory and verifies valid
files/directories extract while a sibling-directory traversal leaves no outside file. The setup executable/UI,
install/uninstall transaction, registration, and MSI exit-code integration remain open.

Safe extraction gate: Release build succeeded; focused `setup_test` and `setup_payload_test` **2/2 PASS**; full CTest
**36/36 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**. A first un-warmed perf sample in an
earlier attempt was a cold-start outlier at **500.3 ms HWND**; after one warm-up, the final three measured `--perf`
runs were **92.2–95.8 ms HWND**, **49.0–49.1 MB working set**, **45.5–45.7 MB private bytes**, and **6.16 MB EXE**.
All three scored runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 4 setup file deployment checkpoint

`installStagedFiles` installs the already verified extraction into the selected install directory. It uses the v0.2.1
`IsOwnFile` path rules for `assets/`, OmniTune executables, and `.dll`/`.pdb`/`.json` files; unrelated file types stay in
place. Payload entries outside that file set and a package without a root `OmniTune.exe` are rejected before the target
directory is changed. New files are copied to a sibling transaction directory first. Existing owned files are moved to a backup,
staged replacements are moved into place, and a failed move attempts to restore the backup. Staging and install roots
may not overlap, and existing reparse-point path components are rejected. `removeOwnedInstallFiles` applies the same
filter during uninstall cleanup, skips reparse points, and prunes empty directories. `setup_install_test` verifies file
replacement, stale owned-file removal, unexpected-payload and missing-executable rejection, preservation of user
text/audio files, overlap rejection, and cleanup. The
directory-symlink check runs when Windows permits an unprivileged symlink; rollback after an injected disk failure is
not covered yet. Registry/shortcut registration, process shutdown, the native setup executable/UI, and MSI exit codes
remain open.

Setup file deployment gate: Release build succeeded; focused `setup_install_test` **1/1 PASS**; full CTest
**37/37 PASS**; isolated `--test-stream` exited 0 on a fresh retry after the first attempt received a Googlevideo
HTTP 403; parity **84/84 PASS**; three `--perf` runs measured HWND **90.8–97.1 ms**, working set **49.0–49.1 MB**,
private bytes **45.8–46.3 MB**, and EXE **6.16 MB**. All scored runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 4 native setup command-line checkpoint

The Release build now produces a separate GUI-subsystem `OmniTuneSetup.exe` with embedded runtime resources. Its
entry point parses the existing setup contract, loads the requested embedded language, enforces
`Local\OmniTune.Setup`, and maps invalid arguments, concurrent runs and general failures to MSI codes **87**, **1618**
and **1**. Silent install reads its own `OTSETUP1` payload, verifies and extracts it to a unique temporary directory,
then calls the tested deployment layer. `/UNINSTALL` removes only owned install files; `/REMOVEDATA` additionally
removes the current user's `%LOCALAPPDATA%\OmniTune` after path checks. Interactive calls currently use Win32
confirmation/completion message boxes, and `/LAUNCH` starts the installed app.

`setup_cli_test` runs the actual setup executable and checks the 87/1618/1 exit paths. The build-tree setup executable
does not contain an appended payload, so a valid `/S` install correctly returns general failure until package cutover.
Install registration, custom install-path persistence for uninstall, process shutdown, Start menu/desktop shortcuts,
autostart, the full themed installer window, and screenshot capture remain open. The **1602** cancel return is wired to
both confirmation prompts, but no automated interaction test drives those dialogs yet. The shortcut flags are parsed
but report a general failure until those operations are available.

Native setup CLI gate: Release build succeeded; focused `setup_cli_test` **1/1 PASS**; full CTest **38/38 PASS**;
isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND **89.1–91.8 ms**, working
set **48.9–49.2 MB**, private bytes **45.7–46.0 MB**, and EXE **6.16 MB**. All scored runs met the 250 ms / 95 MB /
25 MB limits. The build-tree setup executable still lacks the appended package, so success code **0** has not been
exercised through a real setup installation.

### Slice 4 setup registration primitives checkpoint

`SetupRegistration` provides testable HKCU uninstall registration (`DisplayName`, version, publisher, icon, install
location, uninstall commands, estimated size, `NoModify`, and `NoRepair`), install-location lookup, the `OmniTune` Run
value, and Start menu/desktop shell links with the `OmniTune.Desktop` AppUserModelID. Shortcut and Run-key removal
checks the target executable first, preserving links or startup commands that point elsewhere. `setup_registration_test`
uses a PID-scoped HKCU test subtree and a named temp folder, then verifies registration values, autostart targeting,
shortcut AUMID and target-filtered removal. These primitives are not yet connected to `OmniTuneSetup`'s install flow;
that integration follows as its own checkpoint.

Setup registration primitives gate: Release build succeeded; focused `setup_registration_test` **1/1 PASS**; full CTest
**39/39 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**85.8–91.3 ms**, working set **49.1–49.3 MB**, private bytes **45.8–46.4 MB**, and EXE **6.16 MB**. All scored runs
met the 250 ms / 95 MB / 25 MB limits.

### Slice 4 setup registration integration checkpoint

`OmniTuneSetup` now applies the registration helpers after file deployment: it writes the chosen install location and
version, creates the default Start menu shortcut, honors `/NOSTARTMENU`, `/DESKTOP`, and `/AUTOSTART`, and removes only
old shortcuts/Run values that point to the previous OmniTune executable. `/UNINSTALL` reads the registered custom
location, removes owned files, cleans target-matching shortcuts/startup state, and deletes the uninstall key;
`/REMOVEDATA` still targets only the checked `%LOCALAPPDATA%\OmniTune` directory. When an upgrade moves locations,
it cleans the old owned files only if the old and new roots do not overlap. Locked old files produce a debug warning
and are left for a later cleanup pass.

The full package install path is not yet exercised because the build-tree `OmniTuneSetup.exe` has no appended payload.
At this checkpoint the registered uninstall command still targets an app option that was not wired; the next
checkpoint adds path-filtered process shutdown. The themed wizard and screenshot route remain open.

Setup registration integration gate: Release build succeeded; focused `setup_cli_test`, `setup_install_test`, and
`setup_registration_test` **3/3 PASS**; full CTest **39/39 PASS**; isolated `--test-stream` exited 0; parity
**84/84 PASS**; three `--perf` runs measured HWND **85.3–87.8 ms**, working set **49.0–49.5 MB**, private bytes
**45.7–46.5 MB**, and EXE **6.16 MB**. All scored runs met the 250 ms / 95 MB / 25 MB limits.

### Slice 4 path-filtered process shutdown checkpoint

`closeInstallProcesses` enumerates process IDs, opens each `OmniTune.exe` with query/synchronize/terminate rights, and
compares its canonical image path to exactly `<install directory>\\OmniTune.exe`. It posts `WM_CLOSE` to matching
top-level windows, uses `WM_QUIT` for a matching process without a closeable window, waits three seconds in the setup
flow, and terminates only a still-running process whose image path was verified. The install path checks the selected
target and any different registered previous install before replacing files; uninstall checks the selected registered
install before removing owned files. `setup_process_test` launches two copies of itself under the same basename in
different directories, verifies the selected copy exits from its window close and the outside copy stays running, then
cleans the task-scoped temp root.

The graceful path and outside-path isolation are exercised; the forced-termination fallback is not directly exercised.
The build-tree setup executable still has no appended install package. The registered uninstall command still needs a
packaged installed helper; that is covered by the next checkpoint. The themed setup window and screenshot path remain
open.

### Slice 4 installed uninstaller helper checkpoint

Install deployment now requires both root executables: `OmniTune.exe` and the unbundled `OmniTuneSetup.exe` helper.
Uninstall registration points directly to the installed helper with `/UNINSTALL`, and its quiet command adds `/S`.
When that helper runs from inside the selected install directory, owned-file cleanup preserves the currently mapped
helper long enough to finish; it schedules that image for deletion at reboot after removing the app, shortcuts,
autostart value and uninstall registration. The interactive completion message reports the deferred helper cleanup.
If setup was launched from elsewhere, all installed owned files are removed immediately. `setup_install_test` checks
the helper requirement and its exclusion path; `setup_registration_test` checks both registered commands.

The Release build-tree executable has no appended package, so a full successful install/uninstall cycle and the deferred
self-delete path have not yet been exercised. Native release packaging still must put the unbundled setup helper in the
verified payload; the current release packaging script still targets the .NET baseline and remains untouched until the
final cutover. The themed setup window and screenshot capture remain open.

Installed uninstaller helper gate: Release build succeeded; focused `setup_install_test`, `setup_registration_test`, and
`setup_cli_test` **3/3 PASS**; full CTest **40/40 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three
`--perf` runs measured HWND **85.8–98.8 ms**, working set **49.2–49.3 MB**, private bytes **46.0–46.1 MB**, and EXE
**6.16 MB**. All scored runs met the 250 ms / 95 MB / 25 MB limits.

Path-filtered process shutdown gate: Release build succeeded; focused `setup_process_test` **1/1 PASS**; full CTest
**40/40 PASS**; isolated `--test-stream` exited 0; parity **84/84 PASS**; three `--perf` runs measured HWND
**90.6–94.6 ms**, working set **48.8–49.3 MB**, private bytes **45.5–46.0 MB**, and EXE **6.16 MB**. All scored runs
met the 250 ms / 95 MB / 25 MB limits.

## Final audit — Checkpoint 3I and Slice 4A–4D (2026-12-14)

This section records the completed native rewrite scope and supersedes earlier checkpoint notes that describe these
features, setup integration, updater, package E2E, or release packaging as pending.

### Checkpoint 3I — companion pages, imports, and UI polish

- Added Profile, Artist, and Track Info/Credits routes, reachable from Search, Library, and Now Playing. Track Info
  combines Spotify, MusicBrainz, Genius, and lyric-provider details when those sources are available.
- Added the 10-slide Year Review, local playlist export, and Spotify playlist export request; added SmartLists with a
  nested all/any RuleLists editor and JSON import/export; added ListenBrainz Station Mix controls.
- Added YouTube Music, Deezer, Apple Music, and TIDAL playlist-link import controls and source-specific parsing.
- Added Last.fm and ListenBrainz local history imports, including CSV/TSV/TXT/JSON/JSONL and ZIP-contained exports,
  a ListenBrainz username import request, and per-source history removal controls.
- Added the Theme Studio contrast readout/warnings, bulk BPM analysis progress state, and the queue's SmartOrder
  energy arc. `analytics_import_test`, `playlist_link_test`, `rule_lists_test`, and `ui_shell_test` cover the
  corresponding parsing and UI request/state behavior.

The account and history-dependent pages were captured using an isolated, empty data directory. Profile shows the
disconnected account state; Artist, Track Info, and Year Review show the no-result/no-history states. Live provider
responses and import of a user's own service playlist were not exercised in this audit.

### Slice 4A — native Setup Wizard

`OmniTuneSetup.exe` now hosts the themed Win32/Direct2D wizard: install location and Browse, Start Menu/Desktop/
autostart options, Light/Dark and Reduce Motion preferences, localized labels, install progress, interactive
uninstall, a separate Remove Data confirmation, keyboard navigation, and Escape cancellation with exit code 1602.
`setup_cli_test` exercises the wizard screenshots and cancellation. The four stored captures are
[`setup-install.png`](screenshots/checkpoint-4/setup-install.png),
[`setup-progress.png`](screenshots/checkpoint-4/setup-progress.png),
[`setup-uninstall.png`](screenshots/checkpoint-4/setup-uninstall.png), and
[`setup-uninstall-confirm.png`](screenshots/checkpoint-4/setup-uninstall-confirm.png). They were visually inspected;
the screenshot temp root uses `C:\Windows\Temp` and contains no profile name.

### Slice 4B — in-app updater

The updater checks GitHub Releases after a delay when `updateCheck` is enabled, records `lastUpdateCheck`, displays
release notes, persists `skippedVersion`, downloads the win64 ZIP with progress/cancel, verifies the release SHA-256,
extracts within size/path limits, verifies the setup PE32+ AMD64 image and embedded CompanyName/ProductName/
ProductVersion, then launches Setup with `/S /LAUNCH /UPDATED`. `updater_test` uses mock GitHub metadata, mock
streaming, and synthetic packages; it does not contact the public release service. The embedded publisher metadata
check is a version-resource check; Authenticode signature validation is not implemented, and the release binaries
remain unsigned.

### Slice 4C — setup package end-to-end

`setup_e2e_test` creates versioned `OTSETUP1` packages with the real native app and test-only setup executable, then
performs isolated silent install, upgrade, uninstall, and uninstall with data removal. It checks redirected HKCU
registration, helper self-delete scheduling, preservation/removal of app data, and protection of outside files. Its
temporary roots and registry subtree are isolated and checked before cleanup. The production `OmniTuneSetup.exe` was
also packaged separately and its `OTSETUP1` footer, offsets, version metadata, payload SHA-256, required archive
entries, and release sidecar hashes were parsed and checked in a temporary output directory. No installer was run
against the user's real profile or `%LOCALAPPDATA%\OmniTune`.

### Slice 4D — parity gate and native packaging cutover

The final local Release gate on this checkout:

- `\.\native\build.bat Release` — passed.
- `ctest --test-dir native\build\Release --output-on-failure` — **57/57 passed**, 44.04 seconds.
- `native/parity/test-map.json` and `native/parity/cli.json` — valid JSON; map coverage check found **57/57 registered
  CTest names** covered by the oracle rows and native slice rows.
- Isolated `--dump-parity` plus `check_parity.py --fixture native/tests/fixtures/settings-v0.2.1.json` — **84/84 passed**.
- Isolated `--test-stream` — exit 0; core diagnostics, settings, 7 render endpoints, WASAPI shared/exclusive checks,
  streamed decode, cache reuse, audio-engine output, seek, and dither checks passed.
- Three isolated `--perf` samples: HWND **85.1 / 84.1 / 86.9 ms**; working set **50.4 / 50.5 / 50.4 MB**;
  private bytes **46.3 / 46.2 / 46.2 MB**; EXE **9.30 MB**. All samples are within the 250 ms / 95 MB / 25 MB
  budgets.
- `git diff --quiet cff3c65 -- src tests` — passed; `.NET` source and tests are unchanged. `git rev-parse main` is
  `cff3c65e62e3469ccb4c16171eebeceef2577a7e`.

The three-run side-by-side numbers below use an external PowerShell harness: start each GUI executable, measure until
`MainWindowHandle` becomes nonzero, wait 1.2 seconds, then sample process working set and private bytes. Each run used
a unique isolated data directory. Later starts for each app used the same host with warm filesystem cache. These
process-to-window timings include process-launch overhead and differ from native `--perf`'s internal HWND timer.

| Application | HWND ms (R1 / R2 / R3; median) | Working set MB (R1 / R2 / R3; median) | Private MB (R1 / R2 / R3; median) | EXE MB |
|---|---:|---:|---:|---:|
| Native OmniTune | 407.9 / 410.9 / 442.5 (**410.9**) | 66.7 / 66.9 / 66.3 (**66.7**) | 51.0 / 51.3 / 50.6 (**51.0**) | 9.30 |
| ShadeTube 0.14.5 | 192.1 / 175.8 / 158.9 (**175.8**) | 65.2 / 66.6 / 64.4 (**65.2**) | 41.3 / 42.8 / 40.4 (**41.3**) | 19.30 |
| .NET 10 OmniTune v0.2.1 | 1236.2 / 1260.9 / 1237.9 (**1237.9**) | 444.7 / 440.1 / 440.2 (**440.2**) | 295.0 / 290.2 / 292.1 (**292.1**) | 89.00 |

The .NET comparison was a self-contained single-file Release publish of the unchanged v0.2.1 source/test tree; its
version resource is 0.2.1. ShadeTube 0.14.5 was built as an out-of-source Release executable from the local reference
checkout. These numbers describe this machine and this launch harness.

The native release scripts now package `native/build/Release/src/app/OmniTune.exe` and
`native/build/Release/src/setup/OmniTuneSetup.exe`. The setup SFX appends the inner verified ZIP, UTF-8 version/size
metadata, BCrypt-compatible SHA-256, and the 64-byte `OTSETUP1` footer. Its inner payload has the app and the
unbundled setup helper; license documents are installed under `assets/licenses`. The portable ZIP contains the
standalone app, the SFX setup at its root (the updater's expected entry), a README, and license files. The workflow
builds native Release, runs full CTest and the 84-check parity gate, packages both artifacts, and uploads them only
when triggered for a release tag. `package.ps1` was exercised against a unique temp output directory and its
portable/SFX archive structures and checksum sidecars passed inspection. The final smoke output was a 10,493,417-byte
setup and 11,831,713-byte portable ZIP; the embedded 5,916,542-byte payload hash, `OTSETUP1` footer, version/size
metadata, required inner and outer entries, and both sidecar hashes matched. The GitHub workflow itself has not yet
been run on a hosted runner, and no release has been uploaded. The workflow requires a new tag whose version matches
`native/CMakeLists.txt`; it fails on an existing release instead of silently skipping or overwriting its assets.

### Remaining external validation

Automated/mock coverage does not replace these device/service checks: a physical Chromecast, Sonos, or DLNA target;
a public MQTT broker with separate clients; live public radio stations; a real DAC hotplug/device-transition session;
an external phone browser on the LAN; public GitHub release lookup/download and update launch; and account-backed
Spotify, Genius, MusicBrainz, ListenBrainz, YouTube Music, Deezer, Apple Music, and TIDAL flows. The audit used local
mock data and disconnected/empty account states for these pages. Code signing and Authenticode verification are also
outside the current implementation.
