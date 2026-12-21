# OmniTune 0.4.0

New in 0.4.0

🎨 Complete visual & retained-UI overhaul: rebuilt the entire interface on a retained Direct2D/DirectWrite architecture with an obsidian dark palette (`#0D0D10` / `#14151A`), cool silver ink (`#F2F3F6`), Chrome (`#E8E8EB`) accent derived from the canonical OmniTune installer icon, crisp 2 px editorial surfaces, pill controls, flat divider-separated Settings cards, and automatic light-mode accent contrast adaptation (>= 3:1 against `#F3F4F6`).

✨ Edge light, corner roundness & Theme Studio: a soft accent-colored edge light travels around the window while music plays, a 0–16 px corner roundness slider rounds both in-app surfaces and Windows 11 window corners live, and the Custom Theme Studio lets you edit, WCAG-check, save, apply, and clipboard import/export custom themes alongside built-in presets (Dark, AMOLED, Nord, Sepia, Graphite, Light, Pastel, Snow).

🎚️ Studio-grade audio engine: added WSOLA pitch-preserving playback speed, AutoMix/crossfade, -7 to -23 LUFS loudness normalization, 10-band EQ + AutoEQ headphone profiles, WASAPI exclusive mode, crossfeed, SponsorBlock segment skipping, sleep timer, 4-mode audio visualizer, and live ICY radio metadata.

🧠 Smart Shuffle, Taste Model & dynamic playlists: on-device listening insights power Smart Shuffle, Playlist Enhance, BPM-aware Smart Reorder, rule-based Smart Lists, Daylist, and custom Station Mixes—plus a multi-queue Queue Switcher (+ / right-click tabs) to juggle separate queues cleanly.

🎤 Lyrics, Share Cards & song recognition: synced lyrics with translation, romanization, LRCLIB Sync Studio, and a 1080 px Share Card generator with a lyric line-range picker (1–6 lines, Square/Story/Wide, copy to clipboard or save PNG), plus built-in microphone/system audio song recognition.

📚 LibriVox Audiobooks, Podcasts & Local Tag Editor: browse and play LibriVox audiobooks, listen to podcasts with chapter markers, per-show Silence Trim and Voice Boost, and edit embedded metadata and cover art directly in .mp3, .flac, .m4a, .mp4, and .m4b files.

🤝 Listen Together (Jam), Taste Blend & Phone Remote web player: host or join encrypted Listen Together rooms (with ECDH P-256 invite rotation so banned peers stay out), create Taste Blends with a real history-backed privacy preview, and stream directly in another computer or phone browser via the Phone Remote's Play in this browser mode.

🔗 Integrations & imports: live Last.fm and ListenBrainz scrobbling + paginated API history import, Discord Rich Presence, YouTube Music one-way sync, Spotify ZIP export/history import (preserving saved albums and followed artists), playlist URL/M3U/JSON import & export, and a local RFC 1928/1929 SOCKS5 proxy bridge for WinHTTP.

🌐 Multilingual & accessibility polish: 11 locale packs including Simplified Chinese (简体中文), customizable keyboard shortcuts with global hotkeys, and an optional Mica window backdrop and sine-wave seek bar.

🔧 Fixes:

- Hydrated and persisted startup settings that previously reset on restart (uiZoom, edgeLight, micaBackdrop, seekWave, taskbarProgress, bpmAnalysis, audioCacheMb, discordEnabled, remotePort, startWithWindows, trayIconMono, songNotifications, and offline sync rules).
- Fixed Settings → Library & Local Folders reading the wrong folder list, fixed Shortcut Reset All & the Global Hotkey double-toggle bug, and wired Download Pause/Resume/Pause All and Clear Blocked & Snoozed directly to their backing stores.
- Moved lyrics translation, song facts, ListenBrainz verification, and 3.5 s audio recognition off the UI thread so the window never freezes, and fixed stuck loading spinners on empty album/artist/podcast requests.
- Normalized mb / musicbrainz catalog switching, wired press-and-hold 20 s audio previews to real playback, added playlist duplicate removal, and showed an explicit empty state in Share Card when idle.
- Hardened Cast SSRF checks, TLS certificate validation, CNG crypto, atomic file writes, crash handling, and cover-image/podcast-row virtualization, cutting cold start to ~140 ms and ~56 MB working set with clean zero-process shutdown.
