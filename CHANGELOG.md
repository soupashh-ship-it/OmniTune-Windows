# Changelog

All notable changes to **OmniTune for Windows** are documented in this file.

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
