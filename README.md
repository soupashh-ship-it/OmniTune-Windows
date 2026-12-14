<div align="center">

<img src="assets/logo/omnitune-logo.png" width="96" alt="OmniTune logo" />

# OmniTune for Windows

**Your Spotify library, played from YouTube - in a fast, native Windows desktop app.**<br/>
No ads. No Premium. Built with C++20, Win32, Direct2D 1.1, Direct3D 11 & WASAPI.

[![Release](https://img.shields.io/github/v/release/soupashh-ship-it/OmniTune-Windows?style=flat-square&color=E8E8EB&labelColor=101013)](https://github.com/soupashh-ship-it/OmniTune-Windows/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/soupashh-ship-it/OmniTune-Windows/total?style=flat-square&color=E8E8EB&labelColor=101013)](https://github.com/soupashh-ship-it/OmniTune-Windows/releases)
[![Platform](https://img.shields.io/badge/Windows-10%20%7C%2011%20(x64)-E8E8EB?style=flat-square&labelColor=101013)](#-download)
[![C++](https://img.shields.io/badge/C%2B%2B-20-E8E8EB?style=flat-square&labelColor=101013)](#-building-from-source)
[![License](https://img.shields.io/badge/license-BSD--4--Clause-E8E8EB?style=flat-square&labelColor=101013)](LICENSE)

[**Download**](https://github.com/soupashh-ship-it/OmniTune-Windows/releases/latest) ·
[Features](#-features) ·
[Building from Source](#-building-from-source) ·
[Changelog](CHANGELOG.md)

</div>

---

OmniTune is a native music player for Windows. Sign in with your Spotify account to access your playlists, Liked Songs, saved albums, followed artists, and personalized home feed - or browse YouTube Music and MusicBrainz without an account. Every track plays ad-free from its matching YouTube stream through a custom WASAPI audio pipeline.

## ✨ Features

- 🎧 **Your Spotify library** - Playlists (with folders), Liked Songs, saved albums, followed artists, and Home shelves. Liking, saving, following, and playlist edits sync back to your account.
- 🎵 **Browse without Spotify** -Full YouTube Music catalog (search, albums, artist discographies, moods & genres, home feed) and MusicBrainz discovery out of the box.
- 🚫 **Ad-free playback & "Wrong match?"** - Audio resolves automatically from YouTube (with optional fallback instances / SoundCloud); swap any track's video match with one click or paste a link directly.
- 🎚️ **Custom WASAPI audio engine** - Direct WASAPI Shared & Exclusive output, 10-band equalizer with presets, AutoEq parametric headphone profiles, Kaiser-windowed sinc resampling, smart crossfade, AutoMix beat-matched transitions, WSOLA pitch-preserving playback speed, and loudness normalization.
- 🎤 **Synced & word-by-word lyrics** - LRCLIB, Spotify, Apple Music (TTML), KuGou (KRC), NetEase (YRC), and local `.lrc` files. Includes translation, romanization, interactive sync studio (with LRCLIB publishing), fullscreen karaoke, and shareable lyric cards.
- ⬇️ **Offline downloads & local files** - Download tracks, playlists, and albums with embedded metadata & cover art, SponsorBlock segment skipping, and manage local MP3, FLAC, M4A, WAV, and WMA folders.
- 🎙️ **Podcasts & internet radio** - Subscribe via Apple Podcasts or RSS feeds with chapters, synced transcripts, silence trimming, and voice boost, plus thousands of live stations from `radio-browser.info`.
- 👥 **Social, Cast & Phone Remote** - End-to-end encrypted Listen Together sessions over MQTT, Taste Blend playlists, Last.fm / ListenBrainz scrobbling, Discord Rich Presence, Chromecast / DLNA / Sonos casting, and a QR-paired web remote on your local network.
- 📊 **Listening stats & smart playlists** - Listening time, top tracks/artists/albums, hourly heatmap, year-in-review story, rule-based smart playlists, BPM & Camelot key detection, and Smart Reorder.
- 🎨 **Theme Studio & Windows integration** - Built-in presets (AMOLED, Graphite, Nocturne Volt, Nord, Pastel, Sepia, Snow) plus dynamic album-art accents, optional Windows 11 Mica backdrop, 11 UI languages, 3-size mini player, system tray, media keys/SMTC, and command palette (`Ctrl+K`).
- 🔒 **Private & self-updating** - No telemetry. Credentials and session tokens are encrypted locally via Windows DPAPI, and in-app updates are verified against SHA-256 checksums from GitHub Releases.

---

## ⬇ Download

Download either edition from the [latest release](https://github.com/soupashh-ship-it/OmniTune-Windows/releases/latest):

| Edition | File | Notes |
|---|---|---|
| **Windows Installer** | `OmniTune-<version>-setup.exe` | Native per-user setup with Start Menu & optional Desktop shortcut, an Apps & Features uninstaller, and silent install (`/S`). |
| **Portable Archive** | `OmniTune-<version>-win64.zip` | Extract anywhere and run `OmniTune.exe` directly, or run the included `OmniTuneSetup.exe`. The build is self-contained. |

> **SmartScreen note:** Releases are currently unsigned, so Windows SmartScreen may show an *Unknown publisher* prompt on first launch — click **More info → Run anyway**.

### Requirements
- **OS:** Windows 10 (build 19041 / 2004+) or Windows 11 (64-bit)
- **WebView2 Runtime:** Required only for Spotify sign-in (pre-installed on Windows 11; [available for Windows 10](https://developer.microsoft.com/microsoft-edge/webview2/))

### Verify Checksums
Each release includes `.sha256` files and release-note hashes:
```powershell
Get-FileHash .\OmniTune-0.2.1-setup.exe -Algorithm SHA256
Get-FileHash .\OmniTune-0.2.1-win64.zip -Algorithm SHA256
```

### Data & Uninstall
- **User data & cache:** `%LOCALAPPDATA%\OmniTune` (create a `portable.txt` next to `OmniTune.exe` to store data in `.\data` instead).
- **Uninstall:** Use **Windows Settings → Apps → Installed apps → OmniTune** or run the installed `OmniTuneSetup.exe /UNINSTALL`. Saved data remains unless you select **Also remove saved settings and data**. Portable users can remove the extracted folder and `%LOCALAPPDATA%\OmniTune` separately.

---

## 🛠 Building from Source

### Prerequisites
- Visual Studio 2022 with the **Desktop development with C++** workload and the Windows 10/11 SDK
- CMake 3.25 or later, Ninja, Python 3, and Git
- WebView2 Runtime for Spotify sign-in

### Build & Package
```powershell
git clone https://github.com/soupashh-ship-it/OmniTune-Windows.git
cd OmniTune-Windows

# Build the native C++20 application and test targets
.\native\build.bat Release

# Run all native tests
ctest --test-dir native\build\Release --output-on-failure

# Package native portable ZIP, OTSETUP1 installer, and .sha256 files
powershell -ExecutionPolicy Bypass -File .\tools\package.ps1
```

Outputs are written to `dist/`:
- `dist\OmniTune-<version>-setup.exe` (+ `.sha256`)
- `dist\OmniTune-<version>-win64.zip` (+ `.sha256`), with the updater-ready SFX setup at its root
- `dist\RELEASE_NOTES.md` (auto-generated patch notes from `CHANGELOG.md`, commits since the last tag, and SHA-256 checksums)

### Publishing a Release
```powershell
# Update the VERSION in native/CMakeLists.txt and add a ## [<version>] section to CHANGELOG.md, then commit the native source.
# Create or update a GitHub release from the current native commit:
powershell -ExecutionPolicy Bypass -File .\tools\release.ps1 -Version <version>
```
Or push a matching version tag from the native release commit to let GitHub Actions build, verify, package, and attach the artifacts. The tag must match the version in `native/CMakeLists.txt`.

---

## 📄 License & Acknowledgments

Licensed under the [BSD 4-Clause License](LICENSE). See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [assets/fonts/OFL.txt](assets/fonts/OFL.txt) for third-party library and font licenses. Inspired in part by [ShadeTube](https://github.com/shadesofdeath/ShadeTube).
