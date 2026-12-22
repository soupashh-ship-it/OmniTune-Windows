// Minimal WebM / Matroska reader for the A_OPUS track YouTube serves (itag 251 and friends), plus a decode helper that
// turns it into interleaved float PCM with libopus. Only what playback needs: Tracks (CodecID, CodecPrivate, channels,
// CodecDelay) and Cluster/SimpleBlock/BlockGroup packets, including Xiph, fixed and EBML lacing.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ot::audio {

struct OpusTrackInfo {
    uint32_t sampleRate = 48000;   // Opus always outputs 48 kHz
    uint8_t channels = 2;
    int64_t preSkip = 0;           // from OpusHead (0..65535); must be discarded at the start
    int64_t codecDelayNs = 0;
    bool valid = false;
};

class WebmOpusReader {
public:
    bool open(const std::filesystem::path& file, std::string* error = nullptr);
    const OpusTrackInfo& track() const { return _track; }

    // The next packet of the Opus track, with its absolute timestamp in ms. False at the end of the file.
    bool nextPacket(std::vector<uint8_t>& packet, int64_t& timestampMs);
    int packetCount() const { return _packets; }

private:
    bool parseTracks();
    bool parseCluster();
    bool readBlock(const uint8_t* payload, size_t size, int64_t clusterTimeMs);
    void emitFrame(const uint8_t* data, size_t size, int64_t timeMs);

    std::vector<uint8_t> _data;
    size_t _pos = 0;
    size_t _clusterEnd = 0;
    bool _inCluster = false;
    uint64_t _trackNumber = 1;
    OpusTrackInfo _track;
    int64_t _clusterTimeMs = 0;
    int _packets = 0;

    struct Pending {
        std::vector<uint8_t> data;
        int64_t timeMs = 0;
    };
    std::vector<Pending> _queue;
    size_t _queueIndex = 0;
};

// Decodes up to maxPackets packets into interleaved float PCM at 48 kHz. Returns the frame count written (0 on failure)
// and reports the RMS of what was decoded, which is how --test-stream proves real audio came out.
struct OpusDecodeResult {
    size_t frames = 0;
    double rms = 0.0;
    float peak = 0.0f;
    uint32_t sampleRate = 48000;
    uint8_t channels = 0;
    int packets = 0;
    bool ok = false;
    std::string error;
};

OpusDecodeResult decodeOpusWebm(const std::filesystem::path& file, size_t maxPackets = 200,
                                std::vector<float>* pcmOut = nullptr);

} // namespace ot::audio
