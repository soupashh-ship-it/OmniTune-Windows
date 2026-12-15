#pragma once
#include "audio/StreamDecoder.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ot::audio {

class HttpMediaBuffer;

class XiphDecoder {
public:
    enum class Kind { None, Ogg, Matroska };
    static Kind probe(HttpMediaBuffer& buffer, HRESULT& hr);

    XiphDecoder();
    ~XiphDecoder();
    XiphDecoder(const XiphDecoder&) = delete;
    XiphDecoder& operator=(const XiphDecoder&) = delete;

    HRESULT open(const std::shared_ptr<HttpMediaBuffer>& buffer, Kind kind, const StreamRatePolicy& rates);
    void close();
    bool isOpen() const;

    uint32_t sampleRate() const { return _outRate; }
    uint32_t channels() const { return 2; }
    int64_t durationHns() const { return _durationHns; }
    const char* codecName() const;
    std::optional<float> replayGainDb() const { return _replayGain; }

    HRESULT seek(int64_t hns);
    StreamDecoder::Status read(std::vector<float>& out, int64_t& timestampHns, HRESULT& hr);

private:
    struct Impl;
    HRESULT readFailure() const;
    bool readSource(std::vector<float>& stereo, int64_t& srcPos, bool& eos, HRESULT& hr);

    std::unique_ptr<Impl> _impl;
    uint32_t _srcRate = 0, _outRate = 0;
    int64_t _durationHns = 0;
    std::optional<float> _replayGain;
};

} // namespace ot::audio
