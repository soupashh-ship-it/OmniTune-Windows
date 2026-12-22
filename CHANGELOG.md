# Changelog

All notable changes to **OmniTune for Windows** are documented in this file.

## [0.4.1] — 2026-12-22

### New in 0.4.1

🛡️ Crash-free background tasks & clean shutdown: hardened every async worker (scrobbling, Discord Rich Presence, artist follow, lyrics translation, song facts, audio recognition, ListenBrainz verification, YouTube Music home shelves, and Windows shell jump lists) with shared ownership and shutdown guards so closing OmniTune mid-request exits cleanly without crashes or stuck spinners.

🔤 System font picker in Theme Studio: DirectWrite now resolves installed Windows system fonts alongside bundled fonts, letting you pick and preview any font on your PC—with cached font search so typing in the picker stays instant.

🎧 Lock-free WASAPI audio render path: pre-allocated audio mixing and speed-stretch buffers and switched render-thread DSP and slot reads to non-blocking locks, preventing audio glitches and underruns when adjusting EQ, crossfeed, or playback speed.

📡 Faster, safer Phone Remote & Cast streaming: added HTTP `Range` (`206 Partial Content`) support with a 4 MiB chunk cap and 2-stream concurrency limit on the Phone Remote audio endpoint, and hardened Cast media server teardown with bounded client drain, shared client-state ownership, and safe listen-socket shutdown.

💾 Bulletproof local data & cache writes: damaged queue or local playlist files are automatically backed up (`*.corrupt.*`) with a clear recovery toast instead of silently disabling playlists, and audio cache, podcast, Listen Together, LRC sidecar, and custom cover writes now commit atomically without risking half-written files.

### Fixes

- Fixed an intermittent `0xC0000005` shutdown crash in the YouTube Music client by adding `ot::ytm::shutdown()`, moving global client/cookie/cache-path slots to non-destroying storage, and bounding concurrent YTM search fan-out to 2 active requests.
- Fixed a Windows `STATUS_INVALID_HANDLE` (`0xC0000008`) race in `CastMediaServer::stop()` by joining the accept thread before closing the listen socket.
- Fixed sidebar playlist and queue drawer context menus acting on the wrong item if lists shifted while a menu was open, and replaced fragile widget/page lambda captures across Artist, Collection, and modal overlays with safe weak references (`Widget::weakSelf()`).
- Fixed Scrobble API import silently swallowing malformed Last.fm / ListenBrainz JSON errors, replaced stale `OmniTune/0.2.1` HTTP User-Agent strings with the live build version, and switched deprecated UTF-8 filesystem paths and `std::wcscpy` to safe wide-string APIs.
- Added strict validation for `--restart-after` and `--size` CLI flags (logging and exiting with code `87` on invalid input) and removed an unused reference capture in the video resolver thread.

## [0.4.0] — 2026-12-22

### New in 0.4.0

🎨 Complete visual & retained-UI overhaul: rebuilt the entire interface on a retained Direct2D/DirectWrite architecture with an obsidian dark palette (`#0D0D10` / `#14151A`), cool silver ink (`#F2F3F6`), Chrome (`#E8E8EB`) accent derived from the canonical OmniTune installer icon, crisp 2 px editorial surfaces, pill controls, flat divider-separated Settings cards, and automatic light-mode accent contrast adaptation (>= 3:1 against `#F3F4F6`).

✨ Edge light, corner roundness & Theme Studio: a soft accent-colored edge light travels around the window while music plays, a 0–16 px corner roundness slider rounds both in-app surfaces and Windows 11 window corners live, and the Custom Theme Studio lets you edit, WCAG-check, save, apply, and clipboard import/export custom themes alongside built-in presets (Dark, AMOLED, Nord, Sepia, Graphite, Light, Pastel, Snow).

🎚️ Studio-grade audio engine: added WSOLA pitch-preserving playback speed, AutoMix/crossfade, -7 to -23 LUFS loudness normalization, 10-band EQ + AutoEQ headphone profiles, WASAPI exclusive mode, crossfeed, SponsorBlock segment skipping, sleep timer, 4-mode audio visualizer, and live ICY radio metadata.

🧠 Smart Shuffle, Taste Model & dynamic playlists: on-device listening insights power Smart Shuffle, Playlist Enhance, BPM-aware Smart Reorder, rule-based Smart Lists, Daylist, and custom Station Mixes—plus a multi-queue Queue Switcher (+ / right-click tabs) to juggle separate queues cleanly.

🎤 Lyrics, Share Cards & song recognition: synced lyrics with translation, romanization, LRCLIB Sync Studio, and a 1080 px Share Card generator with a lyric line-range picker (1–6 lines, Square/Story/Wide, copy to clipboard or save PNG), plus built-in microphone/system audio song recognition.

📚 LibriVox Audiobooks, Podcasts & Local Tag Editor: browse and play LibriVox audiobooks, listen to podcasts with chapter markers, per-show Silence Trim and Voice Boost, and edit embedded metadata and cover art directly in .mp3, .flac, .m4a, .mp4, and .m4b files.

🤝 Listen Together (Jam), Taste Blend & Phone Remote web player: host or join encrypted Listen Together rooms (with ECDH P-256 invite rotation so banned peers stay out), create Taste Blends with a real history-backed privacy preview, and stream directly in another computer or phone browser via the Phone Remote's Play in this browser mode.

🔗 Integrations & imports: live Last.fm and ListenBrainz scrobbling + paginated API history import, Discord Rich Presence, YouTube Music one-way sync, Spotify ZIP export/history import (preserving saved albums and followed artists), playlist URL/M3U/JSON import & export, and a local RFC 1928/1929 SOCKS5 proxy bridge for WinHTTP.

🌐 Multilingual & accessibility polish: 11 locale packs including Simplified Chinese (简体中文), customizable keyboard shortcuts with global hotkeys, and an optional Mica window backdrop and sine-wave seek bar.

### Fixes

- Hydrated and persisted startup settings that previously reset on restart (uiZoom, edgeLight, micaBackdrop, seekWave, taskbarProgress, bpmAnalysis, audioCacheMb, discordEnabled, remotePort, startWithWindows, trayIconMono, songNotifications, and offline sync rules).
- Fixed Settings → Library & Local Folders reading the wrong folder list, fixed Shortcut Reset All & the Global Hotkey double-toggle bug, and wired Download Pause/Resume/Pause All and Clear Blocked & Snoozed directly to their backing stores.
- Moved lyrics translation, song facts, ListenBrainz verification, and 3.5 s audio recognition off the UI thread so the window never freezes, and fixed stuck loading spinners on empty album/artist/podcast requests.
- Normalized mb / musicbrainz catalog switching, wired press-and-hold 20 s audio previews to real playback, added playlist duplicate removal, and showed an explicit empty state in Share Card when idle.
- Hardened Cast SSRF checks, TLS certificate validation, CNG crypto, atomic file writes, crash handling, and cover-image/podcast-row virtualization, cutting cold start to ~140 ms and ~56 MB working set with clean zero-process shutdown.

## [0.3.0] — 2026-12-15

### What's New
- **Complete Native C++20 Windows Rewrite** — Replaced the .NET/WPF runtime with a self-contained native C++20 application powered by Win32, Direct2D 1.1, Direct3D 11, WASAPI, and Media Foundation for faster startup (~85–115 ms to window), lower memory usage (~50–65 MB), and a ~10 MB footprint.
- **Refined Visual System & Polished Motion** — Unified light/dark themes and contrast tokens across all 24 routes, overlays, Mini-Player modes, and Theme Studio; improved frameless title-bar dragging, resize synchronization, VSync-paced transitions, shared cover flights, and Reduce Motion support.
- **Reliable YouTube Music Playback & Audio Pipeline** — Fixed stream resolution, progressive HTTP/Media Foundation buffering, and QuickJS cipher handling so tracks start reliably without skipping; preserved WASAPI Shared/Exclusive output, 10-band & AutoEq parametric EQ, AutoMix crossfading, WSOLA speed control, and offline MP3 downloads.
- **Animated Native Installer (`OmniTuneSetup.exe`)** — Rebuilt the per-user setup and uninstall wizard in native Direct2D with the animated spinning Platinum vinyl dial, 72-tick radial gauge, wavy progress indicator, wavy step badges, toggle switches, Light/Dark & Reduce Motion toggles, and automatic single-source version syncing.
- **Code Review, Hardening & Full Feature Parity** — Completed a full native security, UI, audio/video, and cast code review pass covering bounded search requests, SSRF/path safety, DPAPI credential storage, Lyrics/Sync Studio, Podcasts, Radio Browser, Station Mix, Phone Remote, Listen Together, Cast/DLNA/Sonos, and SHA-256 verified in-app updates.

## [0.2.1] — 2026-12-10

### What's New
- **Native Windows Rewrite & Installer** — Replaced the WPF/SkiaSharp desktop shell with a native C++20 Win32, Direct2D 1.1, and Direct3D 11 application, plus a themed per-user Setup Wizard, SHA-256 verified in-app updater, and self-extracting `OTSETUP1` release installer.
- **Profiles, Credits & Listening Review** — Added Profile, Artist, and Track Info pages, a 10-slide Year Review, ListenBrainz Station Mix, service playlist import links, rule-based SmartLists, and Last.fm / ListenBrainz history imports.
- **Micro-Interactions, Overlays & Resizable Mini-Player** — Upgraded the Heart burst animation, added hover timestamps, chapters, buffer progress, and keyboard seeking to `WaveSeekBar`, added an animated album-art `CoverBackdrop`, synchronized shimmer loading skeletons, a 3-toast notification stack, drag-and-drop ghost cards, live `Ctrl+K` catalog search + `Shift+Enter` enqueue in the Command Palette, and Strip / resizable Square / 2-line Wide Mini-Player modes with edge snapping.
- **Full Keyboard Navigation & Accessibility** — Added visible theme-aware focus rings, modal focus trapping, arrow-key grid/table navigation, global `Friend Activity` (`Ctrl+Shift+A`) and `Listen Together` (`Ctrl+Shift+J`) hotkeys, and international keyboard layout shortcut resolution (`ToUnicodeEx`).
- **Upgraded Lyrics & History Imports** — Added feathered word-by-word karaoke highlighting, Sync Studio live preview & 200-step undo with smart interpolation, WinRT Kanji readings, contextual Ukrainian/Russian Cyrillic romanization, native Windows ELS language detection, Genius lyric-line search, full-history Last.fm / ListenBrainz API & CSV/JSON/ZIP imports with per-source removal, and Library recent/track-count/natural sorting.
- **Complete Settings & Multi-Account Isolation** — Wired Release notifications, metered-sync control, MusicBrainz genre lookup, disconnected output-device memory, proxy credentials, and global Podcast Voice Boost & Silence Trimming toggles (with total saved-time stats), while isolating Spotify accounts into per-account folders with pre-switch token validation.
- **Windows Shell Integration & Crash Recovery** — Improved system tray tooltips and dark context menus, theme-adaptive taskbar & jump-list icons, rich WinRT notifications with artwork (skipping full-screen apps), sandboxed `OMNITUNE_DATA_DIR` support, and automatic minidump crash recovery prompts on next launch.
- **Hardened Installer, Brand Assets & Test Suite** — Added Setup single-instance locking, safer upgrade/uninstall cleanup with interactive confirmation, light/dark themes, `--lang=` localization, MSI-standard exit codes, official brand & equalizer SVG assets, and an automated verification test suite.

## [0.2.0] — 2026-12-10

### What's New
- **In-App Music Videos (`Video Mode`)** — Switch seamlessly between audio and native hardware-accelerated music videos inline or in a pop-out window, complete with automatic audio alignment and SponsorBlock skipping.
- **More Personal Mixes, Concerts & Radio** — Added User Profiles, dynamic Smart Mixes (`Daily Mix 1–3`, `Rediscover`, `Discoveries`, `Forgotten`, `Year` mixes, `This Month's Favorites`, `All-Time Best`), an interactive 10-slide **Year Review** story with playlist saving, Artist Concerts & upcoming release calendars, Custom Radio Stations (`StationMix` & `LbRadio`), and a live Theme Studio.
- **Playlists, Rules & Rich Track Metadata** — Added nested Smart Rule playlists with live preview and JSON import/export, a playlist importer for YouTube Music, Deezer, Apple Music & TIDAL, cover/details editing with drag-to-reorder and Undo, full Track Credits & Song Facts, and customizable track columns with multi-select and Snooze badges.
- **8,800+ Headphone Profiles & Live EQ Curves** — Added searchable online **AutoEq** calibration for over 8,800 headphones and IEMs with automatic switching per output device, interactive 20 Hz–20 kHz frequency curve plots for both the 10-band EQ and Parametric EQ, automatic EQ clipping protection, and a transparent 5 ms look-ahead limiter.
- **Bit-Perfect Hardware Audio & Smart Transitions** — Exclusive audio mode now matches your DAC's native sample rate and bit depth cleanly (with clear status alerts if another app is using the device), adds click-free play/pause/seek fades and smooth cubic volume control, upgrades `AutoMix` beat/phrase matching, and introduces a visual **Smart Order** dialog with energy-arc preview and on-demand `"Analyse now"` BPM/Key scanning.
- **Expanded Streaming & Live Radio Support** — Added native WebM/Opus & Ogg Vorbis streaming alongside AAC/MP4, dedicated background audio buffering for instant seeks, stronger YouTube & fallback stream resolution, and broad live radio compatibility (`.pls`/`.m3u`/`.asx`, encrypted HLS streams, Shoutcast fallback, and AAC/Ogg stations).

## [0.1.5] — 2026-12-09

### Highlights
- **Liquid-Smooth Motion & Responsive Scrolling** — VSync-synchronized composition frame pacing, spring-physics deceleration, and async artwork decoding across pages; restored crisp single-notch vertical scrolling speed and reliable scrollbar thumb click-and-drag interaction.
- **Audio Engine & Playback Fixes** — Corrected ReplayGain alignment to `-18 LUFS` with peak-clipping guards, isolated per-slot mix gain across crossfades and previews, upgraded Audio Focus to COM endpoint/ducking notifications with explicit output-device & 30-minute headset resume rules, added explicit Sleep Timer pause control (including 90m and End of Track/Chapter modes), and replaced the podcast silence trimmer stub with a look-ahead trimmer that physically drops silent frames alongside soft-knee VoiceBoost.
- **Real Track Previews & Offline Downloads** — Track Preview (`20 s`) now seeks to ~35% while skipping SponsorBlock segments, stops automatically with fadeout and a floating countdown badge, and supports collection card hold-to-preview. Offline downloads now encode MP3 at configured bitrates via Media Foundation, physically splice SponsorBlock segments, reuse `AudioCache`, and embed `TKEY`, `TSSE`, `REPLAYGAIN_TRACK_GAIN`, `APIC`, and cut-shifted `SYLT`/`USLT`/`.lrc` lyrics.
- **Phone Remote, Localization & Content Filtering** — Rebuilt Phone Remote hosting on `TcpListener` with DPAPI-persisted `remote.dat` pairing secrets, continuous SSE `/api/events`, brute-force throttling, `Host` DNS-rebinding guard, LAN adapter switching, device revocation, and theme/library/search/collection routes. Wired 11-language localization (`I18n` with CLDR plurals & reverse lookup) across UI and Setup, and added AI artist blocklist filtering (`Off` / `Mark` / `Hide`) with local overrides.
- **Reliable In-App & Setup Updates** — Zip updates now refresh disk `assets/` and docs alongside `OmniTune.exe`, verify PE64 `ProductName`/`ProductVersion`, check automatically on startup, and support cancellation, Release Notes preview, and Skip-version preferences.

## [0.1.0] — 2026-12-07

### Highlights
- **Streaming & Library** — Spotify account integration alongside an open YouTube Music & MusicBrainz catalog, offline downloads, and local audio folder scanning.
- **Audio Engine** — Direct WASAPI Shared & Exclusive output, 10-band equalizer with AutoEq headphone profiles, Kaiser resampling, loudness normalization, and smart transitions.
- **Lyrics & Companion Features** — Synced & word-by-word lyrics with translation and romanization, Podcasts, live Radio, Listen Together, Chromecast/DLNA/Sonos casting, and Phone Remote.
- **Native Windows Interface** — Adaptive dark/light theme system with live album-art accents, smooth animations across pages and controls, themed native widgets, and horizontal volume slider.
- **Animated Setup & Auto-Updates** — Custom dark-mode Windows setup installer (`OmniTune-0.1.0-setup.exe`), portable archive (`OmniTune-0.1.0-win64.zip`), and SHA-256 verified updates.
