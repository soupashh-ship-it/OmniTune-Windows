// MP4 / M4A / AAC decoding through Media Foundation's SourceReader. YouTube's itag 140 and local downloads are MP4
// with AAC; Media Foundation resamples them to interleaved float at 48 kHz stereo so the engine's mix stage sees the
// same format as WebM/Opus and Ogg. The SourceReader also honours the container's edit list and priming samples.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ot::audio {

namespace radio {
class RadioByteStream;
}

struct Mp4DecodeResult {
    bool ok = false;
    size_t frames = 0;
    uint32_t sampleRate = 0;
    uint32_t channels = 0;
    double rms = 0.0;
    float peak = 0.0f;
    int64_t durationMs = -1;
    std::string error;
};

class Mp4AudioSource {
public:
    Mp4AudioSource();
    ~Mp4AudioSource();
    Mp4AudioSource(const Mp4AudioSource&) = delete;
    Mp4AudioSource& operator=(const Mp4AudioSource&) = delete;

    bool open(const std::filesystem::path& file, std::string* error = nullptr,
              uint32_t outputSampleRate = 48000, uint32_t outputChannels = 2);
    // Opens a non-seekable MP3/ADTS stream through Media Foundation. The byte source may block between reads.
    bool openRadioStream(std::shared_ptr<radio::RadioByteStream> stream, std::string* error = nullptr,
                         uint32_t outputSampleRate = 48000, uint32_t outputChannels = 2);
    // Interleaved float frames in the requested format; returns what it could produce (0 at the end).
    size_t read(float* out, size_t frames);
    bool seekMs(int64_t ms);
    bool atEnd() const;
    int64_t durationMs() const;
    uint32_t sampleRate() const;
    uint32_t channels() const;
    const std::string& lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

// Decodes the first `maxFrames` frames (0 = the whole file) into `pcmOut` when given.
Mp4DecodeResult decodeMp4File(const std::filesystem::path& file, size_t maxFrames = 0,
                              std::vector<float>* pcmOut = nullptr);

} // namespace ot::audio
