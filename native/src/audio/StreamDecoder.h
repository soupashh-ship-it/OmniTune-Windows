#pragma once
// Compressed audio -> interleaved float32 stereo PCM over HttpMediaBuffer:
// - XiphDecoder: built-in Ogg Opus, Ogg Vorbis, and WebM/Matroska Opus/Vorbis (instant start on progressive range reads).
// - Media Foundation Source Reader fallback via MfByteStream + Fmp4Index edit-list fix for MP4/AAC, MP3, FLAC, WAV.

#include <windows.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ot::audio {

class HttpMediaBuffer;
class XiphDecoder;

struct StreamRatePolicy {
    uint32_t fixed = 0;
    std::vector<uint32_t> accepted;
    uint32_t pick(uint32_t native) const;
};

class StreamDecoder {
public:
    enum class Status { Ok, EndOfStream, Error };

    StreamDecoder();
    ~StreamDecoder();
    StreamDecoder(const StreamDecoder&) = delete;
    StreamDecoder& operator=(const StreamDecoder&) = delete;

    HRESULT open(const std::shared_ptr<HttpMediaBuffer>& buffer, const std::string& mimeType, bool& unsupported,
                 const StreamRatePolicy& rates = {});
    void close();
    bool isOpen() const;

    uint32_t sampleRate() const { return _sampleRate; }
    uint32_t channels() const { return _channels; }
    int64_t durationHns() const { return _durationHns; }
    bool builtIn() const { return _xiph != nullptr; }
    float tagGainDb() const;

    HRESULT seek(int64_t hns);
    Status read(std::vector<float>& out, int64_t& timestampHns, bool& formatChanged, HRESULT& hr);

private:
    HRESULT configureOutput(const StreamRatePolicy& rates);

    std::unique_ptr<XiphDecoder> _xiph;
    int64_t _editHns = 0;
    Microsoft::WRL::ComPtr<IMFMediaSource> _source;
    Microsoft::WRL::ComPtr<IMFSourceReader> _reader;
    Microsoft::WRL::ComPtr<IMFByteStream> _stream;
    uint32_t _sampleRate = 0;
    uint32_t _channels = 0;
    int64_t _durationHns = 0;
};

} // namespace ot::audio
