# Gemini handoff — native rewrite and UI parity history

For the remaining parity sign-off blockers, use `native/docs/GEMINI_UI_PARITY_REMAINING_PROMPT.md`. For the new post-parity visual refinement request, copy `native/docs/GEMINI_PREMIUM_UI_SMOOTHNESS_PROMPT.md`. The offline/local UI and animation pass and all live diagnostics available in this environment are complete; full parity sign-off remains blocked only by authenticated Spotify access, Genius HTTP 403, and absent physical Cast/Sonos/DLNA devices. `native/docs/UI_PARITY_PLAN.md` contains the current evidence and status; this document retains the broader rewrite and earlier checkpoint history.

> **Current continuation prompt:** Use `native/docs/GEMINI_UI_PARITY_REMAINING_PROMPT.md`. The older task list later in this file is superseded and must not be treated as current work.
>
> **New visual polish prompt:** `native/docs/GEMINI_PREMIUM_UI_SMOOTHNESS_PROMPT.md` covers the separate request to improve surface depth, default themes, and animation/loading responsiveness.

---

## Archived earlier continuation prompt (superseded)

This historical prompt predates the latest live diagnostic pass. Do not execute its old remaining-work checklist; use `native/docs/GEMINI_UI_PARITY_REMAINING_PROMPT.md` instead. The following material is retained as implementation history.

You are resuming the paused but incomplete app-wide UI and animation parity goal for the OmniTune native Windows app. The pause is the current Codex handoff status; this prompt is intended to continue the work in Gemini. Work in `E:\GITHUB\Omnitune Windows\OmniTune` on branch `native-cpp-rewrite`. Start by checking `git status`, `git log -n 8 --oneline`, the current branch, and `git rev-parse main`; the UI parity changes described here are uncommitted worktree changes, so preserve them and do not reset or discard changes. Read `native/docs/UI_PARITY_PLAN.md` before editing.

The native implementation scope through Checkpoint 3I and Slice 4 Checkpoints 4A–4D is complete. The native release packaging cutover is implemented. Do not restart the rewrite or remove completed features. The remaining goal is to audit and improve every screen, shared shell area, and animation until native OmniTune matches or improves on the original WPF UI. Preserve existing native routes, playback, keyboard, accessibility, and settings behavior. The `.NET` v0.2.1 baseline remains read-only: `main` points to `cff3c65e62e3469ccb4c16171eebeceef2577a7e`, and the `src` and `tests` trees match that commit. Do not change `.NET` sources/tests or move `main`.

### Completed work

#### Checkpoint 3I — companion pages, rules, and imports

- Profile, Artist, and Track Info/Credits routes with navigation from Search, Library, and Now Playing; credits use Spotify, MusicBrainz, Genius, and lyric metadata when available.
- Ten-slide Year Review with local playlist export and Spotify export request.
- SmartLists and nested all/any RuleLists builder with JSON import/export.
- ListenBrainz Station Mix controls, queue SmartOrder energy arc, and bulk BPM analysis progress state.
- Playlist link import support for YouTube Music, Deezer, Apple Music, and TIDAL.
- Last.fm and ListenBrainz history import formats: CSV, TSV, TXT, JSON, JSONL, and ZIP members; ListenBrainz username import request; per-source clear controls.
- Theme Studio contrast readout and warnings.
- Tests: `analytics_import_test`, `playlist_link_test`, `rule_lists_test`, and Checkpoint 3I cases in `ui_shell_test`.

#### Slice 4A — native setup wizard

`OmniTuneSetup.exe` has a themed Win32/Direct2D setup and uninstall wizard with install folder browsing, Start Menu/Desktop/autostart choices, Light/Dark and Reduce Motion settings, localization, progress, keyboard navigation, Escape cancellation with exit code 1602, and separate Remove Data confirmation. Setup screens support `--screenshot`.

#### Slice 4B — updater

The app performs a delayed GitHub Releases check when enabled, records `lastUpdateCheck`, shows release notes, persists `skippedVersion`, downloads the win64 ZIP with progress/cancel, checks release SHA-256, extracts within path/size limits, verifies PE32+ AMD64 plus CompanyName/ProductName/ProductVersion resources, and launches the SFX installer silently with `/LAUNCH /UPDATED`. `updater_test` uses mock release metadata and mock streaming; no public GitHub release was contacted.

Publisher validation reads PE version resources. Authenticode signature validation is not implemented. Release binaries are currently unsigned.

#### Slice 4C — setup E2E

`setup_e2e_test` creates real `OTSETUP1` package containers with the app and test-only setup executable, then verifies silent install, upgrade, uninstall, and uninstall with data removal inside isolated temporary paths and redirected HKCU keys. It checks helper self-delete scheduling and protects data outside the selected app directory. The production package format and checksums were also inspected in a temporary package output directory. No setup operation used the user's real `%LOCALAPPDATA%\OmniTune`.

#### Slice 4D — parity, packaging, and documentation

- `tools/package.ps1` builds a self-contained native portable ZIP and a native SFX installer using the 64-byte `OTSETUP1` footer, UTF-8 version/size metadata, and SHA-256 payload digest. The inner setup payload contains `OmniTune.exe`, the unbundled `OmniTuneSetup.exe` helper, optional native assets, and license files under `assets/licenses`.
- The portable ZIP contains the app, the SFX `OmniTuneSetup.exe` at archive root (required by the in-app updater), README, and licenses. Both artifacts receive `.sha256` sidecars.
- `.github/workflows/release.yml` checks out the release tag, builds native Release, runs full CTest and the settings/CLI parity gate, and packages the native artifacts. It requires a new tag matching `native/CMakeLists.txt` and fails if that release already exists.
- `tools/release.ps1` now targets the current native commit and refuses a dirty/non-native worktree. Updating an existing public release requires `-UpdateExisting`.
- Root `README.md`, `CHANGELOG.md`, `tools/generate-release-notes.ps1`, `native/docs/PARITY.md`, and this handoff describe the native build and package.
- The app accepts the v0.2.1 `--route <RouteKind> <id> [sub-id]` form and the shorter native `--route <name>` form. It also supports `--connect`, `--installed`, `--updated`, `--autostart`, and `--lang=<code>`; `app_cli_test` covers these arguments in an isolated data directory.
- No GitHub release was published. The hosted GitHub workflow has not been run yet.

### Verified results on the completed worktree

Last full feature/release verification before the current UI parity edits:

- `.\native\build.bat Release` — passed.
- `ctest --test-dir native\build\Release --output-on-failure` — **57/57 passed** in 44.04 seconds.
- `native/parity/test-map.json` and `native/parity/cli.json` parse as JSON. The map coverage check matches **all 57 registered CTest names**.
- Isolated `--dump-parity` followed by `python native\parity\check_parity.py --dump <dump> --fixture native\tests\fixtures\settings-v0.2.1.json` — **84/84 passed**.
- Isolated `OmniTune.exe --test-stream` — exit 0; local endpoint/WASAPI, streaming, decode, cache reuse, engine output, seek, and audio checks passed.
- Three isolated native `--perf` runs: HWND 85.1 / 84.1 / 86.9 ms; working set 50.4 / 50.5 / 50.4 MB; private 46.3 / 46.2 / 46.2 MB; executable 9.30 MB. All meet the 250 ms / 95 MB / 25 MB budgets.
- `git diff --quiet cff3c65 -- src tests` passes; `.NET` sources/tests are unchanged from the preserved baseline.
- `git diff --check` passed.
- A packaging smoke run used `-SkipBuild -OutputDirectory <unique temp directory>`. It generated a 10,493,417-byte SFX and an 11,831,713-byte portable ZIP. I verified the `OTSETUP1` 64-byte footer, metadata, embedded 5,916,542-byte payload SHA-256, inner/outer archive entries, and both SHA sidecars. These sample artifacts are temporary and are not a published release.

#### Three-run process-to-window comparison

The comparison used unique isolated app data directories. A common external PowerShell harness measured from process launch until `MainWindowHandle` was available, waited 1.2 seconds, then sampled memory. Later launches for each app used warm filesystem cache. Native `--perf` uses an internal HWND timer and has separate numbers above.

| App | HWND ms (R1 / R2 / R3; median) | Working set MB (R1 / R2 / R3; median) | Private MB (R1 / R2 / R3; median) | EXE MB |
|---|---:|---:|---:|---:|
| Native OmniTune | 407.9 / 410.9 / 442.5 (**410.9**) | 66.7 / 66.9 / 66.3 (**66.7**) | 51.0 / 51.3 / 50.6 (**51.0**) | 9.30 |
| ShadeTube 0.14.5 | 192.1 / 175.8 / 158.9 (**175.8**) | 65.2 / 66.6 / 64.4 (**65.2**) | 41.3 / 42.8 / 40.4 (**41.3**) | 19.30 |
| .NET 10 OmniTune v0.2.1 | 1236.2 / 1260.9 / 1237.9 (**1237.9**) | 444.7 / 440.1 / 440.2 (**440.2**) | 295.0 / 290.2 / 292.1 (**292.1**) | 89.00 |

The .NET comparison was a self-contained single-file Release publish of the unchanged v0.2.1 source tree. ShadeTube was built in Release from the local ShadeTube 0.14.5 checkout. These measurements describe this host and launch harness.

### Screenshots already captured and visually inspected

Checkpoint 3Q (`native/docs/screenshots/checkpoint-3q/`) contains refreshed Release captures for all 24 native routes: Home, Search, Library, Album, Local Files, Stats, New Releases, Year Review, Artist, Track Info, Profile, Smart Lists, Station Mix, Radio, Liked Songs, Playlists, Downloads, Settings, Now Playing, Equalizer, Theme Studio, Sync Studio, Podcasts, and Social. All 24 were generated from the same Release executable in one isolated profile at 1440×900. The set predates the later Artist-thumbnail, local Playlist-flight, and Spotify Profile playlist-detail source changes; the captured Artist screen is empty, so that populated visual state is not captured, and static frames do not show motion. Album is a distinct detail route with track rows, queue actions, and Back navigation. Local Files is a dedicated cached folder scanner with Songs/Albums/Artists/Folders views and local playback. Stats has period tabs, Last.fm/ListenBrainz import and clear actions, summaries, a 7×24 heatmap, and ranked lists; Year Review remains separate. New Releases is a distinct More-menu route: it uses Spotify's What's New feed when signed in, falls back to open-catalog shelves, and sends album selections to Album detail. Radio has a distinct Radio Browser discovery page with name search, country/genre filters, Discover/Favorites/Recently Played tabs, custom stream entry, and persisted favorites. Radio station selection starts asynchronously through the main playback controller and shared WASAPI audio path; live stream playback was not exercised. The Radio page now restores the WPF “Your Stations (StationMix · ListenBrainz)” heading, empty-state panel, and a working route into native Station Mix. At this checkpoint, the saved multi-seed StationMix model, cards, and editor had not yet been implemented; see the latest StationMix update below. Radio, Album, and Local Files captures show empty/offline states because the isolated profile has no Radio Browser results or local data. Home restores playlist-aware shortcuts and local shelves, its mixed bold/light greeting, and the original Liked Songs, Local Files, and Radio shortcut icons. Library restores the old 260 px filter and All Smart Mixes action; its 156 px artwork and 176 px card width now match the old capture. The player transport and seek group align more closely to the old center column; active playback and right-side tool grouping still need review. The Settings capture displays `C:\Windows\Temp\OmniTune` as its downloads path. The shell has 240 ms shared-cover flights from Search/New Releases/Artist releases into Album detail and from Home/Library/Playlist-list cards into local Playlist detail. Spotify Profile playlist cards now open an in-app collection detail that loads playlist pages and offers queue and Open in Spotify actions; its cover flight reverses on Back. A separate Release UI check with an isolated logo-backed playlist visibly exercised local Playlist list/detail and reverse-to-list motion. [`checkpoint-3r/spotify-playlist-loading.png`](screenshots/checkpoint-3r/spotify-playlist-loading.png) captures the new detail's loading header and skeleton at 1440×900 with no Spotify account; it does not validate loaded playlist data or animation. The new Spotify route compiles but was not visually inspected with an authenticated account. Static captures do not validate animation timing, connection states, or full parity. Only Home and Library have old-version captures.

The original WPF screenshots are included in `native/docs/screenshots/reference-wpf/old-home.png` and `old-library.png`; compare them against the corresponding native captures in `native/docs/screenshots/checkpoint-3o/`.

Search follow-up (`native/docs/screenshots/checkpoint-4/search.png` and `search-recent-fixture.png`) was generated from the updated Release binary at 1440×900. The Search landing now has the full-width pill, separate filter row, Recent searches, and Moods & genres. Recent queries persist in `recent_searches.json`; a synthetic three-query fixture demonstrates one-line recent chips with remove/clear/replay actions. Mood tiles use the existing YouTube Music mood endpoint and open asynchronously loaded mood shelves with Back, loading/error states, and native card actions. Screenshot mode suppresses provider requests, so those captures show mood skeletons; loaded YTM mood tiles and a mood detail screen have not been visually captured. The stale app window available for live inspection was older than the built Release executable, so do not treat it as verification of this Search work. The current Search filter parity update is documented below. The old Search screenshot is unavailable, so use the WPF source in `src/OmniTune.App/Views/PagesPart1.cs` as the reference.

Setup captures (`native/docs/screenshots/checkpoint-4/`): `setup-install.png`, `setup-progress.png`, `setup-uninstall.png`, and `setup-uninstall-confirm.png`. They were recaptured to use `C:\Windows\Temp`, visually inspected, and do not expose the Windows profile name.

### Latest Radio / Station Mix update — 2026-12-14

The Radio page loads and saves the WPF-compatible stations.json structure in the active Spotify account folder (or the base data file when no account is selected). It displays paged saved StationMix cards with 156 px cover mosaics, discovery percentage, seed summary, and an Edit affordance. Create, edit, Save, Delete, card-to-queue, and account-switch loading are wired. The Station Mix editor has a name field, asynchronous artist/song search with a 350 ms typing debounce, removable selected-seed chips, all 18 WPF genre chips, nine mood chips, custom genre/tag text input, Familiar–Discovery tuning, optional era fields, and route-aware Back navigation to Radio or Smart Lists. Search requests up to four YTM artists and four tracks and retains provider IDs/artwork. Typed queries remain unselected until the user chooses a result chip. Same-title Track seeds are distinguished by ID, and selected Track IDs are queued as exact YTM videos ahead of generated related-radio results. Mood tags use the WPF expansion map; known recording years are filtered by the saved era range while unknown years are retained. Editing preserves IDs, MBIDs, and image metadata for selected seeds. The StationMix search and bulk-analysis progress handlers now use distinct Win32 message IDs.

Card selection generates the saved mix and resolves up to 12 YouTube Music matches into Queue; it does not start playback. The empty Radio frame, a synthetic three-station Radio fixture, and the Station Mix editor are captured at `native/docs/screenshots/checkpoint-5/radio-empty/radio.png`, `radio-saved/radio.png`, and `station-mix/station-mix.png`. The Station Mix frame was refreshed from the latest Release binary at 1440×900 with an isolated data directory; it shows the empty selected-seed hint, all 18 genres, and nine moods. The saved fixture has no cover URLs, so its mosaic fallback is shown. A live Release window was opened with isolated data and typed-query behavior was exercised; YouTube Music returned HTTP 400 before results could be checked. That live check found and led to fixing the query-as-implicit-seed behavior. The refreshed frame now shows 0/5 seeds, but post-fix keyboard/pointer behavior has not been rechecked. Live artwork, account-backed persistence, YTM results, ListenBrainz generation, and queue resolution remain unverified. `build.bat Release .\build\Release --target OmniTune` passed after the latest picker, selection, and message-ID changes. No UI tests or CTest were run in this pass.

### Search parity update — 2026-12-14

Search now defaults to All, with the WPF filter order All/Songs/Artists/Albums/Playlists/Users and a Find by Lyric Line control; native Catalog remains as an extra filter. All aggregates playable YouTube Music tracks, artists, albums, and playlists, and appends Spotify profiles when connected. Users invokes Spotify profile search and opens results in the existing Profile route. The Profile loader accepts a requested user URI while retaining the existing own-profile behavior. Without a Spotify account, Users reports that Spotify must be connected. The command palette stays on its existing song-search path.

The Search screenshot at `native/docs/screenshots/checkpoint-6/search.png` was generated from the Release executable at 1440×900 with an isolated data directory and visually inspected. The filter row fits at this resolution. Screenshot mode suppresses provider requests, so the capture verifies layout and loading skeletons only; YTM/Spotify results, profile loading, narrow widths, and live input remain unverified. The source changes compiled with `build.bat Release .\build\Release --target OmniTune`. No UI tests or CTest were run.

### Archived recommended continuation order (superseded by the current master prompt)

1. Inspect the current branch and dirty worktree; preserve all existing changes. Read `native/docs/UI_PARITY_PLAN.md` and this handoff before editing.
2. Finish the shared-player comparison first. Original WPF references are now portable in `native/docs/screenshots/reference-wpf/old-home.png` and `old-library.png`; current native Home/Library frames are in `checkpoint-3o/`. The center transport/seek group looks close at 1440×900, but the right-side tools differ in grouping/order. Map each control and verify its action before moving it. The old Home has a populated hero while the native comparison uses an offline fallback, so compare equivalent content before changing that layout.
3. Work through every route in the parity table. Compare the same viewport and equivalent empty, loading, and populated data states; use the WPF source listed in `UI_PARITY_PLAN.md` when an old screenshot is unavailable. Preserve native-only features and routes.
4. Continue the Search checks: verify All and category results, Spotify Users and profile navigation with an authenticated account, the no-account Users message, keyboard/pointer interactions, and a narrow window. The screenshot at `checkpoint-6/search.png` only verifies the 1440×900 landing layout; no provider result was checked.
5. Continue StationMix/Radio checks: exercise post-fix artist/song search and explicit seed selection, exact Track identity/queue order, account-backed save/edit, provider generation, and real station playback when services are available. Current YTM interaction was blocked by HTTP 400, and no public stream was played.
6. Review transitions, cover flights, hover/press feedback, scrolling, overlays, and Reduce Motion across routes. Static screenshots cannot prove motion or interaction parity. Build the Release target after source changes and record actual checks/results in the plan; do not claim full parity while any route or major interaction remains unaudited.


### Archived remaining work and boundaries (superseded)

The app-wide parity goal is paused at the user's request on 2026-12-14 and remains incomplete; this document is the Gemini handoff to resume it. Continue from `native/docs/UI_PARITY_PLAN.md` and the current working tree. The completed parity work preserves the native feature set while improving Home shelf behavior and mixed-weight greeting, quick-link icons, Library filtering and card geometry, distinct Album and Local Files destinations, distinct Stats and New Releases routes, a distinct Radio discovery route, and Search landing/recent/mood browsing plus the WPF All/Users/Find-by-Lyric-Line filters and profile navigation. Album detail loads through catalog providers and supports queue actions. Spotify Profile playlist cards open an in-app detail using the Album route, load playlist metadata and track pages asynchronously, preserve queue controls, retain an explicit Open in Spotify action, and animate the cover from Profile with a reverse flight on Back; authenticated rendering and animation remain unverified. Local Files scans watched roots into a cache and offers folder drill-down, grouping, filters, and local playback. Radio Browser search supports name, country, and genre filters; favorites, custom streams, and Recently Played entries persist in `radio.json`. Radio station selection connects asynchronously through the shared audio engine, DSP/settings, and WASAPI output, with cancellable connecting and Now Playing states; no public stream was played. StationMix presets are WPF-compatible and per-account. The editor now matches the WPF seed set with asynchronous artist/song search, all 18 genres, nine moods, removable selections, provider-ID identity, exact Track queue seeding, custom tags, discovery tuning, and era filtering. The 350 ms StationMix search flow, provider responses, and interaction behavior still need a live check; saved-card generation queues without immediate playback to preserve the native queue flow. The shell has a 220 ms directional route slide/fade with reverse Back direction and Reduce Motion support, eased hover/press/release feedback across shared controls and focus targets, a reduced-motion-aware radio live indicator, and closer player transport/seek alignment. A 240 ms shared-cover flight runs from Search/New Releases/Artist releases into Album and reverses on Back; local Playlist flights run from Home/Library/list cards into detail and back; Profile Spotify playlist covers also fly into detail and back. Stats exposes Last 7 Days / Last 30 Days / All Time summaries, history import/clear actions, a 7×24 heatmap, and ranked artists/songs/albums. New Releases uses Spotify's What's New feed with open-catalog shelves as fallback; album cards open Album detail. The Release target build passed after the StationMix picker, 18-genre grid, Track identity, unique message-ID, and Search filter/profile changes. [`checkpoint-5/station-mix/station-mix.png`](screenshots/checkpoint-5/station-mix/station-mix.png) and [`checkpoint-6/search.png`](screenshots/checkpoint-6/search.png) were visually inspected at 1440×900; screenshot mode does not exercise provider results or input. Search now has the WPF All/Users/Find-by-Lyric-Line controls; provider results, profile routing, loaded mood data/detail, narrow widths, and live interactions still need review. A prior album search was blocked by YouTube Music HTTP 400 and MusicBrainz provider error 183, so album flight motion remains visually unverified; the Spotify playlist flight needs an authenticated check. Static frames do not verify animation timing or populated/service states. No UI tests or CTest were run in this pass. Do not claim full parity. Continue route-by-route visual comparison, populated local/service states, authenticated Spotify playlist review plus editing/reordering/enhancement and remote discovery outside Profile, pointer-only interactions outside the focus model, responsive review across every route, and live animation/Radio timing checks. Existing old Home and Library screenshots are the only old-version captures available.

The completed feature/release work remains available. If you take follow-up action:

1. Independently inspect the current commit and rerun build/tests only if source changes or the checkout differs from this handoff.
2. Run the new GitHub Actions workflow on the hosted Windows runner and fix concrete CI failures. The workflow includes full CTest and settings/CLI parity; local `--test-stream` is also verified above.
3. Before publishing, confirm the intended release version/tag and check whether that tag already has the earlier .NET artifact set. The current native CMake/resource version is `0.2.1`; packaging and workflow enforce a tag match. Do not replace an existing release unless explicitly requested.
4. Complete any desired live-device/service checks when access is available: physical Chromecast/Sonos/DLNA, separate clients on a public MQTT broker, public radio playback, DAC hotplug transitions, external phone browser, live GitHub update download/launch, and account-backed provider/playlist import flows.
5. Decide whether to add code signing and Authenticode verification. Current updater checks release checksum and PE metadata only.

The current report and remaining external blockers are recorded in `native/docs/GEMINI_UI_PARITY_REMAINING_PROMPT.md` and `native/docs/UI_PARITY_PLAN.md`. Historical statements in this section are not the current status. No public release, external message, or account-backed operation should be started without the user's explicit request.

### Review instructions

Read `native/docs/PARITY.md`, `native/parity/test-map.json`, `native/parity/cli.json`, and `.github/workflows/release.yml` before editing. Preserve `main` at `cff3c65e62e3469ccb4c16171eebeceef2577a7e` and keep `.NET` sources/tests read-only. Avoid reimplementing completed 3I/4A–4D work; make a targeted change only if review uncovers a concrete defect.

---

## End of copy-ready prompt
