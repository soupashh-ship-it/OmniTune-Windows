# OmniTune 0.3.0

## A more complete, more polished OmniTune for Windows

OmniTune 0.3.0 brings the desktop app to its native Windows experience: a custom C++20 interface, a broader music and playback toolkit, and a more cohesive visual system across the app.

### ✨ A refined native interface

- Rebuilt the desktop shell with **Win32, Direct2D 1.1, and Direct3D 11**, with 24 routes, a shared player, sidebar navigation, overlays, and a responsive layout that remains usable at 960×600.
- Refined the default dark and light palettes and all seven built-in themes with clearer surface layers, stronger text contrast, and more consistent focus and control states.
- Added directional page transitions, shared album-art flights, animated hover and press feedback, and **Reduce Motion** support.
- Improved the resizable mini-player with Wide, Strip, and Square modes, scaling artwork and controls from 168–480 px.
- Added native SVG icon rendering and polished shared controls across the title bar, sidebar, player, and route screens.

### 🔎 Discover and organize music

- Search YouTube Music across songs, artists, albums, playlists, moods, and genres, with progressive results, bounded waits, cancellation of stale searches, and a Retry action when requests fail.
- Search lyrics through LRCLIB and browse the MusicBrainz catalog; open artist and album details, credits, facts, and catalog releases.
- Added dedicated Home, Library, Liked Songs, Playlists, Local Files, New Releases, Profile, Smart Lists, Radio, Station Mix, Stats, Year Review, Podcasts, Social, and other native destinations.
- Scan local music folders, browse tracks by artist or album, manage playlists, import listening history, and build rule-based lists and multi-seed Station Mixes.

### 🎧 Playback, video, and lyrics

- Expanded native playback with WASAPI output, queue controls, downloads, equalizer and AutoEq tools, and support for local music and online catalog playback.
- Play live Radio Browser stations with favorites and Recently Played, and switch supported YouTube tracks between audio and hardware-accelerated video, including a pop-out video window.
- Improved synced lyrics and karaoke playback, fullscreen lyrics, backdrop motion, and Sync Studio timing controls.

### 🛠️ Reliability and Windows integration

- Added a themed native Setup Wizard, portable packaging, and an in-app updater that verifies downloaded release checksums.
- Improved account-data isolation, settings migration, crash recovery, notifications, tray integration, and remote-control pairing.
- Fixed provider and loading issues including malformed region data, duplicate HTTP headers, nullable lyric fields, unavailable Radio Browser mirrors, slow Artist rendering, and overlapping New Releases titles.

### Notes

Some services require an account or depend on third-party availability. Spotify’s authenticated screens require sign-in; Genius lyric snippets may be unavailable when its API returns HTTP 403; and Chromecast, Sonos, and DLNA playback still need validation with physical devices.
