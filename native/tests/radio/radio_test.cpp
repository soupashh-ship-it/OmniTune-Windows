#include "audio/LiveRadioStream.h"
#include "audio/AudioEngine.h"
#include "audio/RadioPlayback.h"
#include "core/Http.h"
#include "TestHarness.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <chrono>
#include <filesystem>
#include <vector>

namespace {

using ot::audio::radio::ParsedPlaylist;
using ot::audio::radio::PlaylistKind;

std::vector<uint8_t> encryptFixture(const std::string& text, const std::array<uint8_t, 16>& key,
                                   const std::array<uint8_t, 16>& iv) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE keyHandle = nullptr;
    ULONG objectLength = 0, returned = 0, required = 0, written = 0;
    EXPECT(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) >= 0);
    EXPECT(BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
        static_cast<ULONG>((wcslen(BCRYPT_CHAIN_MODE_CBC) + 1) * sizeof(wchar_t)), 0) >= 0);
    EXPECT(BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                             sizeof(objectLength), &returned, 0) >= 0);
    std::vector<uint8_t> object(objectLength);
    EXPECT(BCryptGenerateSymmetricKey(algorithm, &keyHandle, object.data(), objectLength,
        const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0) >= 0);
    std::array<uint8_t, 16> ivCopy = iv;
    EXPECT(BCryptEncrypt(keyHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),
        static_cast<ULONG>(text.size()), nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()),
        nullptr, 0, &required, BCRYPT_BLOCK_PADDING) >= 0);
    std::vector<uint8_t> cipher(required);
    ivCopy = iv;
    EXPECT(BCryptEncrypt(keyHandle, reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),
        static_cast<ULONG>(text.size()), nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()),
        cipher.data(), required, &written, BCRYPT_BLOCK_PADDING) >= 0);
    cipher.resize(written);
    if (keyHandle) BCryptDestroyKey(keyHandle);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    return cipher;
}

std::vector<uint8_t> makeAdtsFrame() {
    constexpr size_t frameLength = 10;
    return {0xFF, 0xF1, 0x4C, 0x80,
            static_cast<uint8_t>(frameLength >> 3),
            static_cast<uint8_t>((frameLength & 7) << 5),
            0x00, 0x11, 0x22, 0x33};
}

uint32_t oggCrc(const std::vector<uint8_t>& page) {
    uint32_t crc = 0;
    for (size_t i = 0; i < page.size(); ++i) {
        crc ^= static_cast<uint32_t>(i >= 22 && i < 26 ? 0 : page[i]) << 24;
        for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
    }
    return crc;
}

void testPlaylistParsing() {
    const std::string master =
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=128000\naudio/low.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=256000\naudio/high.m3u8\n";
    const auto masterParsed = ot::audio::radio::parsePlaylist("https://radio.example/live/master.m3u8", "application/vnd.apple.mpegurl", master);
    EXPECT(masterParsed.kind == PlaylistKind::HlsMaster);
    EXPECT_EQ(masterParsed.entries.size(), static_cast<size_t>(1));
    EXPECT(masterParsed.entries[0] == "https://radio.example/live/audio/high.m3u8");

    const std::string media =
        "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:41\n"
        "#EXT-X-KEY:METHOD=AES-128,URI=\"../key.bin\",IV=0x0000000000000000000000000000002A\n"
        "#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:5.5,\nseg/one.ts\n"
        "#EXT-X-KEY:METHOD=NONE\n#EXTINF:6.0,\nseg/two.ts\n#EXT-X-ENDLIST\n";
    const auto parsed = ot::audio::radio::parsePlaylist("https://radio.example/live/list.m3u8", "", media);
    EXPECT(parsed.kind == PlaylistKind::HlsMedia);
    EXPECT_EQ(parsed.targetDurationSeconds, 6);
    EXPECT_EQ(parsed.mediaSequence, static_cast<int64_t>(41));
    EXPECT(parsed.endList);
    EXPECT_EQ(parsed.segments.size(), static_cast<size_t>(2));
    EXPECT_EQ(parsed.segments[0].sequence, static_cast<int64_t>(41));
    EXPECT(parsed.segments[0].url == "https://radio.example/live/seg/one.ts");
    EXPECT(parsed.segments[0].keyUrl == "https://radio.example/key.bin");
    EXPECT(parsed.segments[0].iv.has_value() && parsed.segments[0].iv->back() == 0x2A);
    EXPECT(parsed.segments[0].mapUrl == "https://radio.example/live/init.mp4");
    EXPECT(!parsed.segments[1].keyUrl.has_value());

    const auto pls = ot::audio::radio::parsePlaylist("https://radio.example/station.pls", "audio/x-scpls",
        "[playlist]\nFile1=http://a.example/live\nTitle1=One\nFile2=/backup\n");
    EXPECT(pls.kind == PlaylistKind::Pls);
    EXPECT_EQ(pls.entries.size(), static_cast<size_t>(2));
    EXPECT(pls.entries[1] == "https://radio.example/backup");

    const auto m3u = ot::audio::radio::parsePlaylist("https://radio.example/list.m3u", "audio/x-mpegurl",
        "#EXTM3U\n# station\nstreams/live.ogg\n");
    EXPECT(m3u.kind == PlaylistKind::M3u);
    EXPECT(m3u.entries[0] == "https://radio.example/streams/live.ogg");

    const auto asx = ot::audio::radio::parsePlaylist("https://radio.example/list.asx", "video/x-ms-asf",
        "<ASX><ENTRY><REF HREF=\"/live.mp3\" /></ENTRY></ASX>");
    EXPECT(asx.kind == PlaylistKind::Asx);
    EXPECT(asx.entries[0] == "https://radio.example/live.mp3");
}

void testPlaylistResolutionAndSsrf() {
    std::map<std::string, ot::audio::radio::PlaylistDocument> documents;
    documents["https://1.1.1.1/start.pls"] = {
        "https://1.1.1.1/redirect/list.pls", "audio/x-scpls", "[playlist]\nFile1=../lists/next.m3u\n"};
    documents["https://1.1.1.1/lists/next.m3u"] = {
        "https://1.1.1.1/lists/next.m3u", "audio/x-mpegurl", "#EXTM3U\n../audio/live.aac\n"};
    std::vector<std::string> requested;
    const auto fetch = [&](std::string_view url, std::string& fetchError)
        -> std::optional<ot::audio::radio::PlaylistDocument> {
        requested.emplace_back(url);
        const auto found = documents.find(std::string(url));
        if (found == documents.end()) {
            fetchError = "fixture playlist not found";
            return std::nullopt;
        }
        return found->second;
    };
    std::string error;
    const auto resolved = ot::audio::radio::resolveStationPlaylist("https://1.1.1.1/start.pls", fetch, &error);
    EXPECT(resolved.has_value());
    EXPECT(resolved && !resolved->hls);
    EXPECT(resolved && resolved->url == "https://1.1.1.1/audio/live.aac");
    EXPECT_EQ(requested.size(), static_cast<size_t>(2));
    EXPECT(error.empty());

    documents["https://1.1.1.1/radio.m3u8"] = {
        "https://1.1.1.1/cdn/radio.m3u8", "application/vnd.apple.mpegurl",
        "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\nseg.aac\n#EXT-X-ENDLIST\n"};
    const auto hlsFetch = [&](std::string_view url, std::string& fetchError)
        -> std::optional<ot::audio::radio::PlaylistDocument> {
        const auto found = documents.find(std::string(url));
        if (found == documents.end()) {
            fetchError = "fixture playlist not found";
            return std::nullopt;
        }
        return found->second;
    };
    const auto hls = ot::audio::radio::resolveStationPlaylist("https://1.1.1.1/radio.m3u8", hlsFetch, &error);
    EXPECT(hls.has_value());
    EXPECT(hls && hls->hls);
    EXPECT(hls && hls->url == "https://1.1.1.1/cdn/radio.m3u8");

    documents["https://1.1.1.1/private.pls"] = {
        "https://1.1.1.1/private.pls", "audio/x-scpls", "[playlist]\nFile1=http://127.0.0.1/internal\n"};
    size_t privateFetchCount = 0;
    const auto privateFetch = [&](std::string_view url, std::string& fetchError)
        -> std::optional<ot::audio::radio::PlaylistDocument> {
        ++privateFetchCount;
        return hlsFetch(url, fetchError);
    };
    const auto blocked = ot::audio::radio::resolveStationPlaylist("https://1.1.1.1/private.pls", privateFetch, &error);
    EXPECT(!blocked.has_value());
    EXPECT(error.find("SSRF guard") != std::string::npos);
    EXPECT_EQ(privateFetchCount, static_cast<size_t>(1));
}

void testAesAdtsAndOgg() {
    std::array<uint8_t, 16> key{};
    std::array<uint8_t, 16> iv{};
    for (size_t i = 0; i < key.size(); ++i) key[i] = static_cast<uint8_t>(i * 7 + 3);
    for (size_t i = 0; i < iv.size(); ++i) iv[i] = static_cast<uint8_t>(0xA0 + i);
    const std::string plain = "HLS segment AES-128 test payload";
    const auto cipher = encryptFixture(plain, key, iv);
    const auto decrypted = ot::audio::radio::decryptAes128Cbc(cipher, key, iv);
    EXPECT(decrypted.has_value());
    EXPECT(decrypted && std::string(decrypted->begin(), decrypted->end()) == plain);

    auto frame = makeAdtsFrame();
    std::vector<uint8_t> adts{0x00, 0x23, 0x45};
    adts.insert(adts.end(), frame.begin(), frame.end());
    adts.insert(adts.end(), frame.begin(), frame.end());
    const auto frames = ot::audio::radio::parseAdtsFrames(adts);
    EXPECT_EQ(frames.size(), static_cast<size_t>(2));
    EXPECT_EQ(frames[0].offset, static_cast<size_t>(3));
    EXPECT_EQ(frames[0].frameBytes, static_cast<size_t>(10));
    EXPECT_EQ(frames[0].headerBytes, static_cast<size_t>(7));
    EXPECT_EQ(frames[0].sampleRate, static_cast<uint32_t>(48'000));
    EXPECT_EQ(frames[0].channels, static_cast<uint8_t>(2));
    EXPECT_EQ(frames[0].audioObjectType, static_cast<uint8_t>(2)); // ADTS profile; SBR may be signalled in-band.
    EXPECT_EQ(frames[0].frequencyIndex, static_cast<uint8_t>(3));
    EXPECT_EQ(frames[0].channelConfiguration, static_cast<uint8_t>(2));
    EXPECT_EQ(frames[0].sampleFrames, static_cast<uint16_t>(1024));
    EXPECT(ot::audio::radio::detectAudioFormat(frame) == ot::audio::radio::LiveAudioFormat::AacAdts);
    const std::array<uint8_t, 4> oggPrefix{'O', 'g', 'g', 'S'};
    const std::array<uint8_t, 3> id3Prefix{'I', 'D', '3'};
    const std::array<uint8_t, 2> mp3Sync{0xff, 0xfb};
    const std::array<uint8_t, 8> fmp4Prefix{0, 0, 0, 16, 'f', 't', 'y', 'p'};
    const std::array<uint8_t, 2> unknown{0x12, 0x34};
    EXPECT(ot::audio::radio::detectAudioFormat(oggPrefix) == ot::audio::radio::LiveAudioFormat::Unknown);
    EXPECT(ot::audio::radio::detectAudioFormat(id3Prefix) == ot::audio::radio::LiveAudioFormat::Mp3);
    EXPECT(ot::audio::radio::detectAudioFormat(mp3Sync) == ot::audio::radio::LiveAudioFormat::Mp3);
    EXPECT(ot::audio::radio::detectAudioFormat(fmp4Prefix) == ot::audio::radio::LiveAudioFormat::FragmentedMp4);
    EXPECT(ot::audio::radio::detectAudioFormat(unknown) == ot::audio::radio::LiveAudioFormat::Unknown);

    std::vector<uint8_t> ogg(27 + 1 + 8, 0);
    ogg[0] = 'O'; ogg[1] = 'g'; ogg[2] = 'g'; ogg[3] = 'S';
    ogg[4] = 0;
    ogg[26] = 1;
    ogg[27] = 8;
    const char signature[] = "OpusHead";
    std::copy(signature, signature + 8, ogg.begin() + 28);
    const uint32_t crc = oggCrc(ogg);
    for (int i = 0; i < 4; ++i) ogg[22 + i] = static_cast<uint8_t>(crc >> (8 * i));
    EXPECT(ot::audio::radio::detectAudioFormat(ogg) == ot::audio::radio::LiveAudioFormat::OggOpus);
    EXPECT(ot::audio::radio::verifyOggPage(ogg));
    ogg.back() ^= 1;
    EXPECT(!ot::audio::radio::verifyOggPage(ogg));

    std::vector<uint8_t> vorbis(27 + 1 + 7, 0);
    vorbis[0] = 'O'; vorbis[1] = 'g'; vorbis[2] = 'g'; vorbis[3] = 'S';
    vorbis[26] = 1;
    vorbis[27] = 7;
    vorbis[28] = 1;
    std::copy_n("vorbis", 6, vorbis.begin() + 29);
    EXPECT(ot::audio::radio::detectAudioFormat(vorbis) == ot::audio::radio::LiveAudioFormat::OggVorbis);
    EXPECT(ot::audio::radio::detectAudioFormat(std::span<const uint8_t>(vorbis).first(30)) ==
           ot::audio::radio::LiveAudioFormat::Unknown);
}

void testHlsSession() {
    std::array<uint8_t, 16> key{};
    std::array<uint8_t, 16> iv{};
    for (size_t i = 0; i < key.size(); ++i) key[i] = static_cast<uint8_t>(i + 1);
    for (size_t i = 0; i < iv.size(); ++i) iv[i] = static_cast<uint8_t>(0x10 + i);
    const std::string plain = "decrypted HLS audio segment";
    const auto encrypted = encryptFixture(plain, key, iv);
    const std::string master = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=128000\n/media.m3u8\n";
    const std::string media =
        "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:9\n"
        "#EXT-X-KEY:METHOD=AES-128,URI=\"/key.bin\",IV=0x101112131415161718191A1B1C1D1E1F\n"
        "#EXT-X-MAP:URI=\"/init.mp4\"\n#EXTINF:6,\n/segment.ts\n#EXT-X-ENDLIST\n";
    std::map<std::string, std::vector<uint8_t>> resources;
    auto bytes = [](std::string_view value) {
        return std::vector<uint8_t>(value.begin(), value.end());
    };
    resources["https://1.1.1.1/master.m3u8"] = bytes(master);
    resources["https://1.1.1.1/media.m3u8"] = bytes(media);
    resources["https://1.1.1.1/key.bin"] = std::vector<uint8_t>(key.begin(), key.end());
    resources["https://1.1.1.1/init.mp4"] = {0, 1, 2};
    resources["https://1.1.1.1/segment.ts"] = encrypted;

    ot::audio::radio::HlsSession session;
    std::vector<std::pair<bool, std::vector<uint8_t>>> received;
    std::string error;
    const auto fetch = [&](std::string_view url, std::string& fetchError) -> std::optional<std::vector<uint8_t>> {
        const auto found = resources.find(std::string(url));
        if (found == resources.end()) {
            fetchError = "fixture URL not found";
            return std::nullopt;
        }
        return found->second;
    };
    const auto onChunk = [&](std::string_view, bool initialization, std::span<const uint8_t> data) {
        received.emplace_back(initialization, std::vector<uint8_t>(data.begin(), data.end()));
        return true;
    };
    EXPECT(ot::audio::radio::parsePlaylist("https://1.1.1.1/media.m3u8", "application/vnd.apple.mpegurl", media).endList);
    EXPECT(session.poll("https://1.1.1.1/master.m3u8", fetch, onChunk, &error));
    EXPECT(session.endList());
    EXPECT_EQ(received.size(), static_cast<size_t>(2));
    EXPECT(received.size() > 0 && received[0].first);
    EXPECT(received.size() > 1 && !received[1].first);
    EXPECT(received.size() > 1 && std::string(received[1].second.begin(), received[1].second.end()) == plain);
    EXPECT(session.poll("https://1.1.1.1/master.m3u8", fetch, onChunk, &error));
    EXPECT_EQ(received.size(), static_cast<size_t>(2)); // sequence+URL dedup on playlist refresh
    EXPECT(session.endList());
    EXPECT_EQ(session.refreshIntervalMs(), 3000);
}

void testIcyAndRedirectSafety() {
    ot::audio::radio::RadioByteStream byteStream;
    const std::array<uint8_t, 8> prefixBytes{'O', 'g', 'g', 'S', 1, 2, 3, 4};
    EXPECT(byteStream.push(prefixBytes));
    const auto peeked = byteStream.peek(4, std::chrono::milliseconds(0));
    EXPECT_EQ(peeked.size(), static_cast<size_t>(4));
    EXPECT(std::equal(peeked.begin(), peeked.end(), prefixBytes.begin()));
    std::array<unsigned char, 8> streamRead{};
    EXPECT_EQ(byteStream.read(streamRead.data(), static_cast<int>(streamRead.size())), static_cast<int>(streamRead.size()));
    EXPECT(std::equal(prefixBytes.begin(), prefixBytes.end(), streamRead.begin()));

    std::vector<uint8_t> audio;
    std::string title;
    ot::audio::radio::IcyDemuxer demux(4,
        [&](std::span<const uint8_t> data) { audio.insert(audio.end(), data.begin(), data.end()); },
        [&](std::string_view value) { title.assign(value); });
    const std::string metadata = "StreamTitle='Now Playing';";
    const size_t padded = ((metadata.size() + 15) / 16) * 16;
    std::vector<uint8_t> wire{'A', 'B', 'C', 'D', static_cast<uint8_t>(padded / 16)};
    wire.insert(wire.end(), metadata.begin(), metadata.end());
    wire.resize(5 + padded, 0);
    wire.insert(wire.end(), {'E', 'F', 'G', 'H'});
    for (size_t i = 0; i < wire.size();) {
        const size_t n = std::min<size_t>(3, wire.size() - i);
        demux.feed(std::span<const uint8_t>(wire).subspan(i, n));
        i += n;
    }
    EXPECT(std::string(audio.begin(), audio.end()) == "ABCDEFGH");
    EXPECT(title == "Now Playing");

    const auto redirect = ot::audio::radio::resolveUrl("https://radio.example/live", "http://127.0.0.1/internal");
    EXPECT(redirect.has_value());
    std::string reason;
    EXPECT(!ot::audio::radio::validateStationUrl(*redirect, &reason));
    EXPECT(!reason.empty());
    EXPECT(!ot::audio::radio::validateStationUrl("file:///C:/Windows/win.ini"));
    EXPECT(!ot::audio::radio::validateStationUrl("https://user:password@radio.example/live"));

    std::atomic<bool> stop{false};
    std::string rawError;
    EXPECT(!ot::audio::radio::readRawShoutcastTcp("http://127.0.0.1:48999/live", stop,
        [](std::span<const uint8_t>) {}, [](std::string_view) {}, &rawError));
    EXPECT(rawError.find("private") != std::string::npos);
}

void testRadioPlaybackRejectsPrivateStationBeforeConnecting() {
    ot::audio::AudioEngine engine;
    ot::audio::radio::RadioPlayback playback;
    std::string error;
    EXPECT(!playback.start(engine, "http://127.0.0.1:48999/live", {}, &error));
    EXPECT(!error.empty());
    EXPECT(!playback.active());
    EXPECT(!engine.playing());

    error.clear();
    EXPECT(!playback.start(engine, "https://127.0.0.1:48999/live", {}, &error));
    EXPECT(error.find("station URL blocked") != std::string::npos);
    EXPECT(!playback.active());
    EXPECT(!engine.playing());
}

void testHttpStreamHonorsCancellationBeforeConnecting() {
    wchar_t previousBuffer[32'768]{};
    const DWORD previousLength = ::GetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", previousBuffer,
                                                            static_cast<DWORD>(std::size(previousBuffer)));
    const bool hadPrevious = previousLength > 0 && previousLength < std::size(previousBuffer);
    const std::wstring previousPath = hadPrevious ? std::wstring(previousBuffer, previousLength) : std::wstring{};
    const std::filesystem::path isolated = std::filesystem::temp_directory_path() /
        (L"omnitune-radio-http-stream-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code filesystemError;
    std::filesystem::remove_all(isolated, filesystemError);
    filesystemError.clear();
    std::filesystem::create_directories(isolated, filesystemError);
    EXPECT(!filesystemError);
    EXPECT(::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", isolated.c_str()));

    std::atomic<bool> stop{false};
    std::string privateHostError;
    EXPECT(!ot::audio::radio::readShoutcastHttp("https://127.0.0.1:48999/live", stop,
        [](std::span<const uint8_t>) {}, {}, &privateHostError));
    EXPECT(privateHostError.find("blocked by PublicHostGuard") != std::string::npos);

    bool receivedHeaders = false;
    std::string error;
    const bool completed = ot::core::HttpClient::get().stream(
        "https://radio.example/live", {},
        [&](const ot::core::HttpStreamInfo&) { receivedHeaders = true; return true; },
        [](std::span<const uint8_t>) { return true; }, [] { return true; }, &error);
    EXPECT(completed);
    EXPECT(!receivedHeaders);
    EXPECT(error.empty());

    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", hadPrevious ? previousPath.c_str() : nullptr);
    filesystemError.clear();
    std::filesystem::remove_all(isolated, filesystemError);
    EXPECT(!filesystemError);
}

} // namespace

int main() {
    testPlaylistParsing();
    testPlaylistResolutionAndSsrf();
    testAesAdtsAndOgg();
    testHlsSession();
    testIcyAndRedirectSafety();
    testRadioPlaybackRejectsPrivateStationBeforeConnecting();
    testHttpStreamHonorsCancellationBeforeConnecting();
    return ottest::report("radio_test");
}
