# OmniTune 0.4.5

New in 0.4.5

📜 Live podcast transcripts: OmniTune now fetches and caches episode transcripts (up to 4 MiB on disk) with a searchable transcript viewer and a live follow-along view in Now Playing.

🎹 Musical key detection & harmonic notation: ported Temperley/EDMA key analysis into the audio engine with Camelot, Musical, and OpenKey notation across library tables and Smart Order workflows.

🎧 Streaming 20 s track previews: added a dedicated `PreviewSession` state machine with smooth ducking, 10–25 ms fade-in/fade-out ramps to prevent clicks, clean cancellation while buffering, and error toasts if a preview fails to start.

👋 First-run Connect onboarding screen: added a dedicated `ConnectScreen` overlay on first launch with 5 source choices and an inline language picker so new installs feel guided from the first second.

🌐 Full UI localization & live language reload: localized app and shell screens with `trW()`, added localized dates (`I18nDates.inc`), switched region formatting to valid BCP-47 `zh-Hans`/`pt` tags with native country names, refreshed tooltips live on language change, and expanded `i18n_test` to check key parity across both UI and app sources.

🔐 Encrypted Listen Together & TLS networking: upgraded `MqttLite` to Schannel TLS 1.2/1.3 over port `8883` with certificate/hostname verification (blocking plaintext non-loopback `1883`), stopped sending rotated invites under old room keys, preserved ban lists across room rotation, rejected ECDH downgrades and bare 8-hex-char room codes, and anonymized the default Jam display name.

🛡️ Hardened binaries & cryptographic update checks: enabled MSVC Release security mitigations (`/GS`, `/guard:cf`, `/DYNAMICBASE`, `/HIGHENTROPYVA`, `/NXCOMPAT`, `/CETCOMPAT`, `/PDBALTPATH:%_PDB%`, `/BREPRO`), added CNG ECDSA P-256 signature verification alongside `WinVerifyTrust` Authenticode checks in the updater, and added optional signing support to the release scripts.

⚡ Faster, tighter runtime & modular codebase: optimized real-time audio/DSP, GPU rendering, cover caching, command palette, and localization hot paths (111–120 ms cold start, ~59.5 MB working set, 16.12 MiB exe), cleared every MSVC compiler and linker warning to 0, and split `Shell.h` (1,936 → 73 lines) and `main.cpp` (16,615 → 14,106 lines) into cohesive modules with zero behavior changes.

🔧 Fixes:

- Fixed use-after-free, double-close, and shutdown races across `ListenTogether`, `Socks5Bridge`, `MqttLite`, `DiscordRpc`, `HttpMediaBufferWin`, `CrashHandler`, `PlaybackController`, `SpotifyLoginWindow`, `SocialPodcastController`, `YtMusic`, `Mp4Audio`/`LiveAacDecoder`, `VideoByteStream`/`VideoDecoder`/`VideoPlayer`, `OggDecode`, `ProgressiveBuffer`, `Fmp4Index`/`WebmOpus`, and `LyricsProvider`.
- Moved retired WASAPI playback slots off the real-time audio thread into a worker-drained queue, snapshotted `audioFocusWatcher` settings safely, replaced detached `RemoteController` request threads with an owned bounded pool and `weak_from_this()` guards, and routed `main.cpp` background `PostMessageW` workers through `AsyncDispatcher` for clean, leak-free shutdown.
- Hardened proxy routing (`Http` and per-session `Proxy-Authorization` in `Socks5Bridge`), IPv6 SSRF and HTTPS-to-HTTP redirect blocking (`Http`, `HttpMediaBufferWin`), Apple Music/TIDAL HTTPS allowlists (`PlaylistImport`), `BlendService` broker host pinning, `CastMediaServer`/`CastRenderer`/`CastDiscovery`/`CastProtocol`, and `CoverImageCache` URI/device-path filtering.
- Hardened Phone Remote (single-use pairing codes, separate rate-limit buckets, `streamUrl` validation, `POLLRDNORM` SSE disconnect detection, outbound buffer caps, and accepting 8-character manual pairing codes), `SpotifyLoginWindow` HTTPS popup and `sp_dc` cookie handling (`SecureZeroMemory`), `Secret::write` atomic replacement and `Secret::unprotect` wiping, `UninstallString`/Spotify ID/Explorer reveal launches, `StorageSync` reparse-point skipping, `SetupArchive`/`SafeZip` symlink and reserved-name checks, `SetupInstall`/`SetupMain` non-throwing filesystem ops, CSPRNG `CREATE_NEW` temp files, narrow UIPI filtering, and updated `THIRD_PARTY_NOTICES.md`.
- Added memory/disk cache caps, parser size/item/depth limits, retry backoff with jitter, and arithmetic overflow guards across podcasts, lyrics, translation, MusicBrainz, social, YTM, remote, audio containers, and video decoding/playback.
- Fixed Play Next inserting multi-selected tracks at the back of the queue, stray audio metadata clears in `playCloudTrack()`, retained-UI topology signature hashing, `bandCenter()` underflow, `Scrobbler::flushQueue()` dropping concurrent scrobbles, manual clipboard paths, non-atomic `writeFileUtf8` fallbacks, and dropped `signedInHeaders` in `MusicClient::send()`.
- Fixed `PodcastService` null COM checks and download size/collision/path safety, `SponsorBlock` escaping and UI-thread joins, `SpotifySession` single-flight 401 refresh and 429 backoff, `ArtistGenresStore` caching empty lists on outages, `MusicBrainz` UUID/Wikidata validation, `DiscordRpc` SQOS pipe flags, `SongFacts` empty-string scoring, type-checked JSON getters, `VideoPlayer` DXGI device-lost recovery, `Window` teardown and `dpi == 0` fallback, modal picker and per-import cancel tokens, CLI flag validation, and audiobook download action handling.
- Fixed `Wasapi` format validation and lock contention, `LookAheadLimiter` dynamic channels and NaN sanitization, `Equalizer`/`ParametricEq` NaN and denormal flushing, `Key` non-finite energy guards, `AudioEngine`/`OggDecode` zero sample-rate guards and Unicode `_wfopen` paths, `ConnectScreen` layout-in-paint, and `zh.json`/non-English i18n key parity and missing UI strings.
- Hardened CI and supply chain by pinning GitHub Actions to 40-character commit SHAs with least-privilege permissions, passing `GH_REPO` to the split publish job, verifying the WebView2 `.nupkg` SHA-256 hash, switching `build_wgc_capture.ps1` to direct `& $cmake` calls, updating the parity gate (`148` keys, `12` locales incl. `zh`), and fixing CI animation test flags.
