# Changelog

All notable changes to **OmniTune for Windows** are documented in this file.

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
