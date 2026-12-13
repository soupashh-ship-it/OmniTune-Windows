# Gemini handoff prompt — OmniTune native rewrite

Copy the prompt below into Gemini with this repository available. It is written against the current checkout and
the user's original continuation plan. Treat the detailed parity ledger as the authority for implementation and test
details.

---

## Prompt

You are continuing the **native C++20 / Win32 / Direct2D 1.1 / Direct3D 11 rewrite** of OmniTune for Windows. Work in
`E:\GITHUB\Omnitune Windows\OmniTune` on branch **`native-cpp-rewrite`**. The latest native implementation
checkpoint is **`a40d23d`**; this handoff adds documentation after that code checkpoint. Verify the current HEAD and
work from the current branch tip. The untouched `.NET 10` v0.2.1 baseline is on `main` at **`cff3c65`**.

Continue the rewrite until the remaining planned native scope is implemented, verified, and documented. Do not start
over. Do not modify or delete the `.NET` baseline, change `main`, or switch release packaging to native binaries until
the final parity audit passes. The current checkpoint is solid but is not full parity or release readiness.

### Current verified state

Before handoff documentation was added, the implementation tree was clean at `a40d23d`. The latest Release gate
passed:

- `native\build.bat Release`
- Focused `ssrf_test`: 1/1 passed
- Full CTest: 40/40 passed
- Isolated `OMNITUNE_DATA_DIR` `OmniTune.exe --test-stream`: exit 0
- `--dump-parity` plus `native\parity\check_parity.py`: 84/84 passed
- Three `--perf` runs: HWND 93.4–104.0 ms, working set 49.1–49.5 MB, private bytes 45.9–46.4 MB, EXE 6.17 MB
- All scored perf runs met HWND <= 250 ms, working set <= 95 MB, EXE <= 25 MB.

The most recent commit, `a40d23d`, applies `proxyBypassLocal` to custom WinHTTP proxy configuration shared by GET,
stream, and download paths. `ssrf_test` verifies the enabled `<local>` and disabled bypass-list mapping. It does **not**
exercise a live custom proxy, prove a real bypass decision, or prove authenticated proxy traffic. The native Settings UI
does not yet edit proxy mode, host, port, username, password, or bypass.

The current CTest suite has 40 tests; inspect the generated list with
`ctest --test-dir native\build\Release --show-only` instead of guessing target names. The 12 oracle rows and native
slice tests are recorded in `native\parity\test-map.json`. The parity checker currently reports 84 checks. Keep the
map and the human ledger synchronized with actual CTest names and actual coverage.

### Read these sources before changing code

1. `native\docs\PARITY.md` — behavioral/data contract and chronological checkpoint ledger. Later checkpoint entries
   supersede limitations written in older entries; do not mistake historical notes for current status.
2. `native\parity\cli.json`, `native\parity\test-map.json`, and `native\parity\check_parity.py`.
3. v0.2.1 implementation and tests on `main`: `src\`, `tests\OmniTune.Tests\UnitTests.cs`, and the real settings
   fixture `native\tests\fixtures\settings-v0.2.1.json`. Read-only reference only; do not edit `main`.
4. Native C++/D2D/Win32 architecture reference:
   `E:\GITHUB\Omnitune Windows\ShadeTube-0.14.5\ShadeTube-0.14.5\`.
5. The original remaining scope is represented in the checklist below. Preserve compatibility with every existing
   checkpoint before extending it.

### What is already implemented

Use the relevant source and latest `PARITY.md` entries for exact behavior and test limits. These are implemented
areas, not a claim that every feature in the surrounding v0.2.1 subsystem is complete.

#### Core, data, audio and Slice 1B

- Native CMake/MSVC C++20 application and setup targets, static CRT Release build, D3D11/DXGI flip swapchain,
  Direct2D 1.1, DirectWrite, WIC, and a frameless DPI-aware Win32 window.
- `AppPaths`, `Settings`, `Secret`/DPAPI, i18n, shortcut normalization, crash handling, history, SSRF host checks,
  guarded WinHTTP and setup logic. Existing v0.2.1 settings shape remains 128 keys with integer enums and BOM writes.
- Audio DSP includes 10-band and parametric EQ, AutoEq text/profile support, silence trimming, VoiceBoost, spectrum/
  FFT, ReplayGain, WSOLA up to 3x, SmartOrder, track previews, and Multi-slot `AudioEngine` (`main`/`fade`/`preview`).
- WebM/Opus, Ogg Opus/Vorbis and MP4/M4A/AAC decoding, fMP4 index parsing, progressive mapped buffers, cache,
  crossfade, AutoMix beat-grid/phrase planning, anchored time stretch and post-overlap ramp.
- Tempo/BPM analysis and v0.2.1 `bpm.json` compatibility; AutoEq catalog search/cache/profile binding and curve
  sampling; Media Foundation CBR MP3 output, physical SponsorBlock cuts, ID3v2.4 tags, and shifted lyric output;
  background download queue and cancellation.
- Radio parsing/playback building blocks: PLS/M3U/ASX, HLS/AES-128, ADTS AAC, Ogg, MPEG-TS and fMP4 AAC demux,
  ICY metadata, raw HTTP sockets, guarded redirect handling and cancellation. `YoutubeExplode` has offline age-gate
  and signature-cipher coverage.

#### Slice 2 shell, assets and UI features

- Assets are embedded as Win32 resources, including tokens, locales, fonts, icons, SVGs, web assets, and noise texture;
  DirectWrite uses embedded Bricolage Grotesque/JetBrains Mono with fallback. WebView2 loader/auth foundations exist.
- Current shell routes include Home, Search, Library, Liked Songs, Playlists, Downloads, Settings, Now Playing,
  Equalizer, Theme Studio and Sync Studio. Routes are not equivalent to full page parity.
- Search has debounced YouTube video results and queue actions. Command Palette supports Ctrl+K, focus, fuzzy local
  matches, route recents and Shift+Enter queue behavior.
- Library has Recent/Track A-Z/Artist A-Z sorting, grid/list mode and persisted preferences. Local liked tracks and
  local playlists have storage and UI; playlist editing includes covers, drag reorder and Undo.
- Downloads accepts local files and YouTube URLs and is wired to the queue. Basic local playback/Now Playing, output
  settings, volume, WASAPI exclusive mode, 10-band EQ, AutoEq picker, download controls, theme selection, Theme Studio,
  Reduce Motion, mini-player modes/placement, and local LRC Sync Studio are implemented to varying degrees.
- Tested UI primitives include spring-scrolled clipped lists and scrollbars, keyboard focus, WaveSeekBar behavior,
  shimmer, ToastHost, HeartPop, DragGhost, CoverBackdrop, global 4% grain, and mini-player Strip/Square/Wide layouts.

#### Slice 3 and Slice 4 foundations

- Lyrics language detection and kana/Cyrillic/Hangul romanization; a Windows Japanese phonetic analyzer adapter;
  `SyncEditor` with timestamp/interpolation/preview model, LCS alignment, and bounded 200-edit Undo; LRC read/write.
- Last.fm and ListenBrainz text imports, ZIP import, duplicate windows and per-source removal; SmartOrder tests;
  video `TimeMap`/AudioAlign/scheduler math; podcast state compatibility and chapter JSON parsing.
- Setup package footer verification, BCrypt SHA-256, safe ZIP extraction, staged installation, ownership-filtered
  cleanup, setup command-line/mutex/MSI error codes, registration, shortcuts, autostart, exact-path process shutdown,
  and installed uninstaller helper.

### Remaining work — finish in small sequential checkpoints

Audit the latest `PARITY.md` notes before touching each item. Where the implementation exists but a live/device test
does not, keep the feature marked implemented and record that concrete verification limit; do not report live behavior
as tested.

#### Slice 1B follow-through

- Audit live radio and YouTube integration against the complete v0.2.1 behavior. Known limits in the ledger include:
  no public station contacted; live station/HTTPS interoperability unverified; direct Media Foundation SourceReader
  decoding of concatenated fMP4 remains unsupported by the current adapter; HE-AAC v2 is not verified. Offline fixture
  coverage for many radio formats already exists, so extend only genuine gaps.
- Preserve the exact MP3 output/tag/cut behavior already covered by `transcoder_test`; verify the plan's individual
  tag requirements against source and tests before claiming each one. Do not duplicate completed work.
- Physical DAC hotplug, live hardware transitions during a fade, and similar device-dependent paths need explicit
  limits or a safe test where available.

#### Slice 2 — complete the native app surface

- Add the missing Network/Proxy Settings editor. The core transport now consumes `proxyBypassLocal`, but the UI has
  no controls for proxy mode, host, port, username, password, or bypass. Persist non-secret values in the existing
  v0.2.1 `settings.json` keys and keep the proxy password in `proxy.dat` via DPAPI. Add shell/service tests and avoid
  weakening `PublicHostGuard`. Add a local/mock transport test if practical; the current unit only checks option
  mapping.
- Finish all remaining v0.2.1 Settings controls/statistics: `PodcastTrimSilence`, `VoiceBoost`, `SavedTimeMs`,
  `SyncOnMetered`, `NewReleaseNotifications`, `GenreLookup`, `RemoteAddress`, the AI Artist filter (`Off`/`Mark`/`Hide`)
  and its blocklist downloader; audit the existing output-device name/ID persistence and EQ curve/AutoEq UI against
  v0.2.1. Avoid creating duplicate or incompatible settings keys.
- Complete remaining primary services and page behavior: Spotify Web/Internal API and `SpotifyHashRegistry`, safe
  account switching based on verified `sp_dc`, YouTube Music browse, MusicBrainz metadata/genre lookup, Home support
  card, full Search/Library/Now Playing/Queue parity, and a rich `TrackTable` (custom columns, click-sort, BPM presets,
  multi-select, batch actions, Snooze badges). Cloud tracks must not be represented as locally playable unless wired.
- Finish UI-engine gaps recorded in the ledger: live cover-art accent extraction (current playback state lacks real
  cover pixels/path); present-synchronized scroll timing; missing interactive route widgets; verify the implemented
  focus, modal, table/grid, backdrop, toast, mini-player and lyrics behaviors at screenshot/live-window level where
  the plan requires it.
- Complete Windows shell behavior: HKCU guard for `OMNITUNE_DATA_DIR`; theme-aware ThumbBar/JumpList icons; native
  tray icon/context menu and taskbar recreation messages; live settings/DPI refresh; WinRT rich notifications with
  256px art, Next/Like and DWM occlusion checks; SMTC proxy; global/local shortcut dispatch; and next-boot
  `unreported.txt` recovery prompt.

#### Slice 3 — video, lyrics and companion features

- Implement the actual zero-copy video path under `native/src/video`: Media Foundation DXVA2/D3D11 SourceReader for
  H.264/VP9/AV1; present `ID3D11Texture2D` via D2D/DXGI with NV12-to-BGRA conversion and no CPU frame copy; wire
  `TimeMap`, audio correlation, A/V/SponsorBlock/speed `SyncScheduler`, official-video picker/pop-out and the
  `VideoQuality`/`VideoOfficial`/`RememberVideoMode` settings. Current video work is synchronization math only.
- Finish Lyrics UI/providers: karaoke word sweep, fullscreen lyrics with CoverBackdrop, lyrics-by-line search for
  Genius/LRCLIB, end-to-end Sync Studio preview and edit alignment, Japanese Kanji/UK/RU romanization in playback,
  language detection/cache integration. Current language and Sync Studio foundations are not full lyrics parity.
- Add the phone remote service: WinSock/IOCP HTTP, continuous SSE `/api/events`, DPAPI `remote.dat`, rate limits,
  DNS-rebinding guard, `/theme.css` and embedded fonts/icons, APIs and device revocation UI.
- Add Chromecast/DLNA/Sonos casting and local handoff; Listen Together E2E rooms/invites; Blend; podcast feed fetch,
  downloads, chapters UI, metered sync and `SavedTimeMs` display. Podcast persistence and chapter parsing exist but
  no feed/download/UI flow is wired.
- Complete companion pages/features: interactive profiles, full SmartLists, nested RuleLists builder/import/export,
  animated 10-slide Year Review and playlist export, Credits/Genius facts, service import (YTM/Deezer/Apple/TIDAL),
  Artist page, StationMix/LB Radio, WCAG Theme Studio requirements, and visual SmartOrder arc/Analyse Now.
- Extend analytics import/UI as needed after auditing current CSV/TSV/TXT/JSON/JSONL/ZIP coverage; network imports and
  import UI remain open in the ledger.

#### Slice 4 — installer, updater and final cutover

- Complete the full themed native setup wizard (Light/Dark, Reduce Motion, `--lang=`), interactive uninstall and
  `RemoveData` confirmation, screenshots, error/cancel behavior and accessibility. Current setup uses message-box
  flows rather than the planned full installer window.
- Build an actual package containing root `OmniTune.exe` and `OmniTuneSetup.exe` with the `OTSETUP1` trailer. The
  build-tree setup executable currently lacks the appended payload, so successful end-to-end install/upgrade/uninstall
  and deferred self-delete have not been exercised.
- Add the in-app updater: delayed GitHub release poll, ZIP download, asset freshness, PE64 product/version checks,
  progress/cancel, release notes, skipped version and `--updated` flow.
- Only after full parity passes, update `tools/package.ps1` and `.github/workflows/release.yml` to package native
  EXEs. These scripts still target the `.NET` baseline and must remain untouched until then.
- Perform the final full parity audit across every `test-map.json` row, CTest, audio/video/UI/setup behavior; capture
  final side-by-side 3-run perf for Native vs ShadeTube 0.14.5 vs OmniTune v0.2.1; publish a concise report with no
  unverified claims.

### Required work protocol and gate

1. Start by checking branch, HEAD and working tree. Stay on `native-cpp-rewrite`; do not alter `.NET` `main`. The user
   authorized local native implementation, verification, documentation and checkpoint commits; do not ask for routine
   confirmation to continue within that scope.
2. Work sequentially in thin, reviewable checkpoints. Implement one coherent behavior, add/update CTest coverage,
   update `native\docs\PARITY.md` and `native\parity\test-map.json` when relevant, then run the gate and commit. Do
   not leave cross-module half-wired changes.
3. Build in Windows PowerShell with `native\build.bat Release` (from repository root: `.\native\build.bat Release`).
   Then run `ctest --test-dir native\build\Release --output-on-failure`.
4. Set `OMNITUNE_DATA_DIR` to a unique directory under `%TEMP%` for CLI validation. Never point a test at the real
   `%LOCALAPPDATA%\OmniTune`; remove only the exact generated temp directory after verifying its absolute path and
   that it contains no reparse points.
5. Run `native\build\Release\src\app\OmniTune.exe --test-stream` and require exit 0. If the external media host
   returns a transient 403, retry once with a fresh isolated data directory and record both attempts accurately.
6. Run `--dump-parity <temp-dump>` and
   `python native\parity\check_parity.py --dump <temp-dump> --fixture native\tests\fixtures\settings-v0.2.1.json`;
   require all 84 checks to pass. Also validate edited JSON and run `git diff --check`.
7. Run three `OmniTune.exe --perf` samples from isolated data and record each metric/range. Every scored run must stay
   within HWND <= 250 ms, working set <= 95 MB, and EXE <= 25 MB. Record private bytes too.
8. For Phase 2/3 visual work, capture the routes/screens specified by the plan using `--screenshot`, inspect the actual
   images, and record what was viewed. A successful screenshot command alone is not visual inspection.
9. State device, live-network, WebView, installer-package, and UI limits honestly. Never write “tested” unless the
   build/test ran after the final code edit. Do not cut over release packaging before Phase 4 final audit.

Start with the proxy Settings editor or another single remaining vertical slice, and continue until the full planned
native scope is complete. Do not stop after summarizing this prompt; make the next implementation checkpoint.

---

## End of copy-ready prompt
