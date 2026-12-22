# OmniTune 0.4.1

New in 0.4.1

🛡️ Crash-free background tasks & clean shutdown: hardened every async worker (scrobbling, Discord Rich Presence, artist follow, lyrics translation, song facts, audio recognition, ListenBrainz verification, YouTube Music home shelves, and Windows shell jump lists) with shared ownership and shutdown guards so closing OmniTune mid-request exits cleanly without crashes or stuck spinners.

🔤 System font picker in Theme Studio: DirectWrite now resolves installed Windows system fonts alongside bundled fonts, letting you pick and preview any font on your PC—with cached font search so typing in the picker stays instant.

🎧 Lock-free WASAPI audio render path: pre-allocated audio mixing and speed-stretch buffers and switched render-thread DSP and slot reads to non-blocking locks, preventing audio glitches and underruns when adjusting EQ, crossfeed, or playback speed.

📡 Faster, safer Phone Remote & Cast streaming: added HTTP `Range` (`206 Partial Content`) support with a 4 MiB chunk cap and 2-stream concurrency limit on the Phone Remote audio endpoint, and hardened Cast media server teardown with bounded client drain, shared client-state ownership, and safe listen-socket shutdown.

💾 Bulletproof local data & cache writes: damaged queue or local playlist files are automatically backed up (`*.corrupt.*`) with a clear recovery toast instead of silently disabling playlists, and audio cache, podcast, Listen Together, LRC sidecar, and custom cover writes now commit atomically without risking half-written files.

🔧 Fixes:

- Fixed an intermittent `0xC0000005` shutdown crash in the YouTube Music client by adding `ot::ytm::shutdown()`, moving global client/cookie/cache-path slots to non-destroying storage, and bounding concurrent YTM search fan-out to 2 active requests.
- Fixed a Windows `STATUS_INVALID_HANDLE` (`0xC0000008`) race in `CastMediaServer::stop()` by joining the accept thread before closing the listen socket.
- Fixed sidebar playlist and queue drawer context menus acting on the wrong item if lists shifted while a menu was open, and replaced fragile widget/page lambda captures across Artist, Collection, and modal overlays with safe weak references (`Widget::weakSelf()`).
- Fixed Scrobble API import silently swallowing malformed Last.fm / ListenBrainz JSON errors, replaced stale `OmniTune/0.2.1` HTTP User-Agent strings with the live build version, and switched deprecated UTF-8 filesystem paths and `std::wcscpy` to safe wide-string APIs.
- Added strict validation for `--restart-after` and `--size` CLI flags (logging and exiting with code `87` on invalid input) and removed an unused reference capture in the video resolver thread.
