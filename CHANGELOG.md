# Changelog

All notable changes to **OmniTune for Windows** are documented in this file.

## [0.14.6] — 2026-12-07

### Highlights
- **Synchronized Settings & Native Dark/Light Controls** — Styled `ComboBox`, `ComboBoxItem`, horizontal & vertical `Slider`, `ProgressBar`, `CheckBox`, `ContextMenu`, `MenuItem`, `Separator`, and `ToolTip` using `{DynamicResource}` theme tokens (replacing bright unstyled Windows Aero controls across Settings, Now Playing, Library, and Cast); fixed 17 no-op Settings/page refreshes via scroll-preserving `RebuildInPlace()` + `AppController.RefreshCurrentRoute()`, added live `Theme mode` (`Dark / Light / System`), circular `Custom accent swatch`, EQ preset/`Custom`/slider sync, output format/AutoEq sync, and converted C#-built views (`UiBind`) + `OnAccentChanged` crossfading so theme, accent, corner radius, and font updates stay synchronized in real time.
- **Smooth App-Wide Animations (`Motion`)** — Added centralized `Motion` tokens, KeySpline easings, and `ReduceMotion` / `PageTransitions` / system animation gates powering directional page transitions, `AnimatedToggleSwitch`, sliding-pill `AnimatedSegmentedControl`, smooth Settings accordions with rotating chevrons, `EqualizerBars` now-playing equalizer, animated `WaveSeekBar` playing wave, `VolumeBar` hover/drag halo, card hover lift & edge hairline glow, floating play FAB transitions, heart pulse, Command Palette/dialog/overlay reveals, Toast countdown bar, collapsible sidebar & side panel glides, active lyrics transitions, and smooth wheel scrolling (`SmoothScroll`).
- **Isolated Profile Mutex & Screenshot Safety** — Keyed the single-instance mutex on `OMNITUNE_DATA_DIR` and isolated `--screenshot` runs so diagnostics never interfere with user preferences or active sessions.

## [0.14.5] — 2026-12-07

### Highlights
- **Fixed WASAPI Playback & Track Taps** — Fixed cross-apartment COM `InvalidCastException` (`Specified cast is not valid`) in `DirectWasapiOutput` when audio initialization ran from the WPF STA UI thread, moved decoder opening (`BuildSlotAsync`) off the UI thread, aligned `ProgressiveBuffer` user-agent headers, and fixed card/row tap handling (`UiFactory`) so tapping any song starts playback immediately.
- **Custom Animated Platinum Setup Installer (`OmniTune.Setup`)** — Built a dedicated borderless dark-mode Windows installer matching OmniTune's Platinum Monochrome palette (`#050507` / `#0D0D10` / `#E8E8EB`), featuring an animated rotating disc & 72-tick radial progress dial, sine-wave progress bar, repair/update/uninstall flows, and silent `/S` CLI support.
- **Horizontal PlayerBar Volume Control (`VolumeBar`)** — Replaced the rotary knob with a practical horizontal slider styled 1:1 with `WaveSeekBar`, complete with dynamic speaker/mute glyph (`mute`, `volume-1..3`), click-to-jump, drag, mouse-wheel adjustment, and live `JetBrains Mono` percentage readout.
- **Native Windows Client (.NET 10 / WPF / SkiaSharp)** — Fast, lightweight desktop music player with adaptive album-art accents, optional Windows 11 Mica backdrop, and 11 UI languages.
- **Spotify Library + Ad-Free YouTube Playback** — Connect your Spotify account (or browse YouTube Music & MusicBrainz without signing in) with automatic stream matching and "Wrong match?" replacement.
- **High-Precision Audio Engine** — Direct WASAPI Shared & Exclusive output, 10-band EQ + AutoEq parametric headphone correction, Kaiser-windowed sinc resampling, smart crossfade & AutoMix beat-matched transitions, WSOLA pitch-preserving speed control, and loudness normalization.
- **Synced & Word-by-Word Lyrics** — LRCLIB, Spotify, Apple Music (TTML), KuGou (KRC), NetEase (YRC), and local `.lrc` files, plus translation, romanization, interactive sync studio, fullscreen karaoke, and share cards.
- **Offline Downloads, Podcasts & Radio** — Download tracks/playlists/albums with embedded tags & cover art, SponsorBlock segment skipping, local MP3/FLAC/M4A/WAV/WMA folders, Apple Podcasts / RSS with chapters & transcripts, `radio-browser.info` live stations, and built-in song recognition.
- **Social, Cast & Remote** — Listen Together (end-to-end encrypted via MQTT), Taste Blend, Last.fm / ListenBrainz scrobbling, Discord Rich Presence, Chromecast / DLNA / Sonos casting, and QR-paired Phone Remote.
- **Portable & Self-Updating Distribution** — Standalone self-contained `OmniTune-0.14.5-setup.exe` and portable `OmniTune-0.14.5-win64.zip` with SHA-256 verified in-app updates from GitHub Releases.
