# Third-Party Notices

OmniTune (Windows native C++20) uses the following vendored or linked open-source libraries and assets:

- **nlohmann/json** v3.11.3 (MIT License) — JSON parsing and serialization (`native/external/nlohmann`)
- **libogg** (BSD-3-Clause) — Ogg bitstream framing (`native/external/libogg`)
- **libopus** (BSD-3-Clause) — Opus audio decoding (`native/external/libopus`)
- **opusfile** (BSD-3-Clause) — Ogg Opus stream decoding (`native/external/opusfile`)
- **libvorbis** (BSD-3-Clause) — Ogg Vorbis audio decoding (`native/external/libvorbis`)
- **miniz** (MIT License) — Bounded ZIP archive reading and extraction (`native/external/miniz`)
- **QR Code generator library (qrcodegen)** by Project Nayuki (MIT License) — Phone Remote pairing QR codes (`native/external/qrcodegen`)
- **QuickJS-ng** (MIT License) — Sandboxed JS execution for stream decipher helpers (`native/external/quickjs-ng`)
- **YoutubeExplode (C++ port)** (MIT License) — YouTube stream metadata resolution (`native/external/YoutubeExplode`)
- **Microsoft Edge WebView2 SDK** v1.0.2792.45 (Microsoft Software License) — Static loader and headers for embedded Spotify sign-in (`native/cmake/WebView2.cmake`; Evergreen Runtime provided by Windows)
- **Bricolage Grotesque & JetBrains Mono** (SIL Open Font License 1.1 — see `assets/fonts/OFL.txt`)
- Inspired by and ported in part from [ShadeTube](https://github.com/shadesofdeath/ShadeTube) (BSD-4-Clause)

## Operating System APIs

OmniTune relies on inbox Windows platform APIs (not redistributed): WASAPI, Media Foundation, Direct2D 1.1, Direct3D 11, DirectWrite, WinHTTP, WinSock2, Schannel/SSPI, Cryptography API: Next Generation (CNG/BCrypt), and DPAPI.
