# Gemini handoff — completed OmniTune native rewrite

Copy the prompt below into Gemini with this repository available. The worktree is `E:\GITHUB\Omnitune Windows\OmniTune` on branch `native-cpp-rewrite`. This handoff reflects the committed native rewrite completion; `native/docs/PARITY.md` contains the detailed chronological parity ledger and final audit record.

---

## Prompt

You are taking over the final review of the OmniTune native Windows rewrite. Work in `E:\GITHUB\Omnitune Windows\OmniTune` on branch `native-cpp-rewrite`. Start by checking `git status`, `git log -n 8 --oneline`, the current branch, and `git rev-parse main`.

The native implementation scope through Checkpoint 3I and Slice 4 Checkpoints 4A–4D is complete. The native release packaging cutover is implemented. Do not restart the rewrite or recreate completed features. The `.NET` v0.2.1 baseline remains read-only: `main` points to `cff3c65e62e3469ccb4c16171eebeceef2577a7e`, and the `src` and `tests` trees match that commit. Do not change `.NET` sources/tests or move `main`.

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

Latest local verification on Windows:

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

Checkpoint 3I pages (`native/docs/screenshots/checkpoint-3i/`): `profile.png`, `artist.png`, `track-info.png`, `smart-lists.png`, `station-mix.png`, `year-review.png`, `library.png`, `playlists.png`, `theme-studio.png`, and `settings.png`. These show isolated/offline or empty-data states where a user account, local history, or service response is absent. The Settings “About & Updates” panel was also visually inspected in a live app session with automatic checks disabled.

Setup captures (`native/docs/screenshots/checkpoint-4/`): `setup-install.png`, `setup-progress.png`, `setup-uninstall.png`, and `setup-uninstall-confirm.png`. They were recaptured to use `C:\Windows\Temp`, visually inspected, and do not expose the Windows profile name.

### Remaining work and boundaries

No planned native feature checkpoint remains. If you take follow-up action:

1. Independently inspect the current commit and rerun build/tests only if source changes or the checkout differs from this handoff.
2. Run the new GitHub Actions workflow on the hosted Windows runner and fix concrete CI failures. The workflow includes full CTest and settings/CLI parity; local `--test-stream` is also verified above.
3. Before publishing, confirm the intended release version/tag and check whether that tag already has the earlier .NET artifact set. The current native CMake/resource version is `0.2.1`; packaging and workflow enforce a tag match. Do not replace an existing release unless explicitly requested.
4. Complete any desired live-device/service checks when access is available: physical Chromecast/Sonos/DLNA, separate clients on a public MQTT broker, public radio playback, DAC hotplug transitions, external phone browser, live GitHub update download/launch, and account-backed provider/playlist import flows.
5. Decide whether to add code signing and Authenticode verification. Current updater checks release checksum and PE metadata only.

Hardware and live provider checks above were not exercised in the automated audit. No public release, external message, or account-backed operation should be started without the user's explicit request.

### Review instructions

Read `native/docs/PARITY.md`, `native/parity/test-map.json`, `native/parity/cli.json`, and `.github/workflows/release.yml` before editing. Preserve `main` at `cff3c65e62e3469ccb4c16171eebeceef2577a7e` and keep `.NET` sources/tests read-only. Avoid reimplementing completed 3I/4A–4D work; make a targeted change only if review uncovers a concrete defect.

---

## End of copy-ready prompt
