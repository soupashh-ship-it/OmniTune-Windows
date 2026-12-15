# Gemini master prompt — close remaining OmniTune parity blockers

Copy this entire prompt into Gemini with the repository available. It reflects the latest diagnostic pass; do not redo work marked complete unless a regression is found.

---

You are completing the final environment-dependent verification for OmniTune's native Windows UI and animation parity.

## Repository and preservation requirements

- Repository: E:\GITHUB\Omnitune Windows\OmniTune
- Branch: native-cpp-rewrite
- Keep main at cff3c65e62e3469ccb4c16171eebeceef2577a7e.
- Keep .NET src and tests unchanged.
- Begin with git status, branch, recent commits, and git rev-parse main.
- The worktree contains intentional modified and untracked source, tests, docs, and screenshots. Preserve them. Never reset, clean, stash, or overwrite unrelated changes.
- Read native/docs/UI_PARITY_PLAN.md and this prompt before acting.
- Do not publish, push, merge, commit, shut down the machine, alter credentials, or change another person's devices or network configuration.

## Current status — completed work

The offline/local visual and interaction pass is complete. The latest reported diagnostic pass also completed all live checks available without Spotify credentials or physical Cast devices:

- Fixed the Windows region trailing NUL that caused YouTube Music HTTP 400, duplicate WinHTTP headers that caused local error 183, nullable LRCLIB JSON crashes, retired Radio Browser mirrors, delayed Artist rendering, missing song thumbnails, and New Releases title wrapping.
- Search → All has bounded completion/cancellation, progressive results, a wrapped Retry error card, and stale-query cancellation. Live offline verification showed a blocked request leaving the shimmer state within 5.5 seconds and Retry restarting it.
- Startup message collisions, resize synchronization, responsive layouts, Radio error text, local playback/karaoke, and MiniPlayer modes/resizing are fixed and visually checked.
- All 24 routes and four overlays were inspected at 960×600. Runtime checks covered pointer hover, forward and reverse route transitions, and Reduce Motion.
- Live YTM Search/moods/categories, Album and Artist details, New Releases open-catalog fallback, LRCLIB, MusicBrainz Catalog, Radio Browser discovery and playback/Pause/Stop, external YouTube video mode/pop-out/return-to-audio, and LAN pairing UI were exercised.
- Evidence is in native/docs/screenshots/checkpoint-7/ and native/docs/screenshots/checkpoint-8/. The latest pass and precise remaining boundaries are recorded in native/docs/UI_PARITY_PLAN.md.

Latest reported verification after the final source edit:
- Release build passed.
- CTest: 57/57 passed in 50.12 seconds.
- Settings/CLI parity: 84/84 passed.
- OmniTune --perf: HwndMs 107.8, WorkingSetMB 59.5, PrivateMB 46.7, ExeMB 10.11.
- OmniTune --test-stream exited 0.
- git diff --quiet cff3c65 -- src tests exited 0; git diff --check exited 0.
These are prior recorded results. Do not present them as newly rerun. Rerun relevant checks only if you make source changes.

## Only remaining blockers

### 1. Spotify OAuth and authenticated screens — blocked unless credentials are available

The Connect to Spotify WebView2 window was verified, but the local account store has zero accounts and login requires user credentials and reCAPTCHA. Authenticated Profile, Spotify playlist detail, Spotify-backed New Releases, and Users search results are therefore unverified.

- If an authorized Spotify session is already available during this pass, verify the populated screens and return/navigation states, without exposing tokens, cookies, account identifiers, or private data.
- Do not attempt to bypass OAuth/reCAPTCHA or create/change credentials.
- If no authorized session is available, record this as blocked and list the single user action required to unblock it.

### 2. Genius lyric snippets — HTTP 403

YTM, MusicBrainz Catalog, and LRCLIB live flows passed, but Genius endpoints returned HTTP 403.

- If a documented, authorized Genius configuration already exists, verify the live lyric-snippet path and the Track Info fallback state.
- Do not work around access controls or fabricate results. If the endpoint remains 403 or no authorized configuration exists, record the exact status and leave only Genius snippets unverified.

### 3. Physical Chromecast, Sonos/DLNA, and LAN playback — no devices found

RemoteQR and CastPicker LAN scanning were verified, but passive SSDP and in-app scanning found zero physical cast renderers on the local network.

- If a suitable device is now available, verify discovery, connection, playback/control, and disconnect without changing device/network settings.
- Otherwise record each unavailable device class and leave physical playback unverified. Do not treat the LAN pairing UI check as proof that hardware playback works.

## Run all remaining work in one pass

1. Recheck whether Spotify credentials, an authorized Genius configuration, or the listed hardware are actually available. Do not stop to ask about one unavailable dependency before checking the others.
2. Complete every check that is possible in the current environment. Do not redo the YTM, MusicBrainz, LRCLIB, Radio Browser, video, Search timeout, responsive, karaoke, or MiniPlayer checks unless a regression appears.
3. If an available environment reveals a concrete defect, make a targeted fix that preserves current behavior and native features. Do not change source just to make the report appear complete.
4. After any source change, run the Release build, relevant focused tests, full CTest, parity checks, git diff --check, and confirm git diff --quiet cff3c65 -- src tests still exits 0. Report fresh results and commands. If no source changes occur, do not claim that old results were rerun.
5. Update native/docs/UI_PARITY_PLAN.md, this prompt, and screenshots only when new evidence changes the recorded status. Avoid account data in screenshots.
6. Finish with a concise status table: Spotify authenticated states, Genius snippets, and each physical device class marked PASS or BLOCKED, with evidence paths or exact blocker. Group all missing credentials/devices into one final list so the user is not asked piecemeal.

## Completion rule

The offline/local pass and all live diagnostics available without external credentials or hardware are already complete. Full end-to-end parity can be signed off only if authenticated Spotify states, Genius snippets, and applicable physical playback are actually observed. If any remain unavailable, state that all accessible work is complete but full sign-off is still blocked, and name only the exact remaining dependencies.