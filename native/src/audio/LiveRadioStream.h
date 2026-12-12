#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ot::audio::radio {

enum class PlaylistKind { DirectStream, Pls, M3u, HlsMaster, HlsMedia, Asx };
enum class LiveAudioFormat { Unknown, OggOpus, OggVorbis, Mp3, AacAdts, FragmentedMp4 };

struct HlsSegment {
    std::string url;
    int64_t sequence = 0;
    double durationSeconds = 0;
    std::optional<std::string> keyUrl;
    std::optional<std::array<uint8_t, 16>> iv;
    std::optional<std::string> mapUrl;
};

struct ParsedPlaylist {
    PlaylistKind kind = PlaylistKind::DirectStream;
    std::vector<std::string> entries;
    std::vector<HlsSegment> segments;
    int targetDurationSeconds = 6;
    int64_t mediaSequence = 0;
    bool endList = false;
};

struct PlaylistDocument {
    std::string effectiveUrl;
    std::string contentType;
    std::string body;
};

struct ResolvedRadioTarget {
    std::string url;
    bool hls = false;
};

using PlaylistFetch = std::function<std::optional<PlaylistDocument>(std::string_view url, std::string& error)>;

struct AdtsFrame {
    size_t offset = 0;
    size_t frameBytes = 0;
    size_t headerBytes = 0;
    uint32_t sampleRate = 0;
    uint8_t channels = 0;
    uint8_t audioObjectType = 0;
    bool mpeg2 = false;
    uint8_t frequencyIndex = 0;
    uint8_t channelConfiguration = 0;
    uint16_t sampleFrames = 1024;
};

// Parses PLS, M3U/M3U8, HLS master/media, ASX and direct station URLs.
ParsedPlaylist parsePlaylist(std::string_view url, std::string_view contentType, std::string_view body);
// Resolves nested PLS/M3U/ASX links with a guarded fetcher; returns HLS targets for the HLS player path.
std::optional<ResolvedRadioTarget> resolveStationPlaylist(std::string_view url, const PlaylistFetch& fetch,
                                                           std::string* error = nullptr);
std::optional<std::string> resolveUrl(std::string_view baseUrl, std::string_view relativeOrAbsoluteUrl);
bool validateStationUrl(std::string_view url, std::string* reason = nullptr);

// Decrypts HLS AES-128-CBC with PKCS#7 padding using Windows CNG.
std::optional<std::vector<uint8_t>> decryptAes128Cbc(
    std::span<const uint8_t> cipher, const std::array<uint8_t, 16>& key,
    const std::array<uint8_t, 16>& iv, std::string* error = nullptr);

// Returns complete, validated ADTS frames and skips bytes preceding the first sync word.
std::vector<AdtsFrame> parseAdtsFrames(std::span<const uint8_t> bytes);
LiveAudioFormat detectAudioFormat(std::span<const uint8_t> prefix);
bool looksLikeMpegTransportStream(std::span<const uint8_t> prefix);

// Extracts ADTS AAC from 188-byte MPEG-TS packets by following PAT/PMT and AAC PES packets.
// Feed complete HLS media segments; finish() flushes the final PES at end of stream.
class MpegTsAacDemuxer {
public:
    bool feed(std::span<const uint8_t> bytes, std::vector<uint8_t>& adts, std::string* error = nullptr);
    bool finish(std::vector<uint8_t>& adts, std::string* error = nullptr);

private:
    void feedPsi(std::vector<uint8_t>& section, std::span<const uint8_t> payload, bool startsSection,
                 bool isPat);
    bool finishPes(std::vector<uint8_t>& adts, std::string* error);

    int pmtPid_ = -1;
    int aacPid_ = -1;
    std::vector<uint8_t> transportBytes_;
    std::vector<uint8_t> patSection_;
    std::vector<uint8_t> pmtSection_;
    std::vector<uint8_t> pes_;
    bool finished_ = false;
};

// Checks a complete Ogg page, including its non-reflected Ogg CRC-32 checksum.
bool verifyOggPage(std::span<const uint8_t> page);

// Bounded, non-seekable byte pipe for a live audio stream. Its read callback blocks on the decoder worker until
// bytes arrive or finish() signals end-of-stream; producers receive backpressure instead of growing memory forever.
class RadioByteStream {
public:
    bool push(std::span<const uint8_t> bytes);
    int read(unsigned char* destination, int maxBytes);
    // Copies available bytes without consuming them; waits up to `timeout` for the requested prefix.
    std::vector<uint8_t> peek(size_t maxBytes, std::chrono::milliseconds timeout);
    void finish();
    bool finished() const;
    size_t bufferedBytes() const;

private:
    static constexpr size_t kMaxBufferedBytes = 2 * 1024 * 1024;
    mutable std::mutex mutex_;
    std::condition_variable dataReady_;
    std::condition_variable spaceReady_;
    std::vector<uint8_t> bytes_;
    size_t readOffset_ = 0;
    bool finished_ = false;
};

class IcyDemuxer {
public:
    using AudioCallback = std::function<void(std::span<const uint8_t>)>;
    using TitleCallback = std::function<void(std::string_view)>;

    IcyDemuxer(int metadataInterval, AudioCallback audio, TitleCallback title);
    void feed(std::span<const uint8_t> bytes);

private:
    void emitMetadata();

    int metadataInterval_ = 0;
    int audioRemaining_ = 0;
    int metadataRemaining_ = -1;
    std::vector<uint8_t> metadata_;
    AudioCallback audio_;
    TitleCallback title_;
};

class HlsSession {
public:
    using FetchBytes = std::function<std::optional<std::vector<uint8_t>>(std::string_view, std::string&)>;
    using ChunkCallback = std::function<bool(std::string_view, bool initialization, std::span<const uint8_t>)>;

    // Fetches one playlist snapshot and emits newly seen init/media chunks. The fetcher should use the
    // guarded HttpClient so every HTTP redirect is revalidated before connecting.
    bool poll(std::string_view playlistUrl, const FetchBytes& fetch, const ChunkCallback& onChunk,
              std::string* error = nullptr);
    bool endList() const { return _endList; }
    int refreshIntervalMs() const { return _refreshIntervalMs; }

private:
    std::vector<std::string> seenSegments_;
    std::string keyUrl_;
    std::vector<uint8_t> key_;
    std::string mapUrl_;
    int _refreshIntervalMs = 3000;
    bool _endList = false;
};

// Raw HTTP Shoutcast/ICY fallback. Audio and title callbacks run on the calling thread until the stream
// closes, fails, or stop becomes true. HTTPS streams should use WinHTTP instead.
bool readRawShoutcastTcp(std::string_view url, const std::atomic<bool>& stop,
                         const IcyDemuxer::AudioCallback& audio,
                         const IcyDemuxer::TitleCallback& title,
                         std::string* error = nullptr);
// Guarded WinHTTP stream path for HTTPS stations and HTTPS redirect targets.
bool readShoutcastHttp(std::string_view url, const std::atomic<bool>& stop,
                       const IcyDemuxer::AudioCallback& audio,
                       const IcyDemuxer::TitleCallback& title,
                       std::string* error = nullptr);

} // namespace ot::audio::radio
