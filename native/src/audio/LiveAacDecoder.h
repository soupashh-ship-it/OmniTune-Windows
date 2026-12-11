#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace ot::audio::radio {

class RadioByteStream;

// Demuxes complete ADTS frames from a bounded live byte pipe and decodes them with the Windows AAC decoder MFT.
class LiveAacStream {
public:
    LiveAacStream();
    ~LiveAacStream();
    LiveAacStream(const LiveAacStream&) = delete;
    LiveAacStream& operator=(const LiveAacStream&) = delete;

    bool open(std::shared_ptr<RadioByteStream> stream, std::string* error = nullptr);
    size_t read(float* out, size_t frames);
    bool atEnd() const;
    uint32_t sampleRate() const;
    uint32_t channels() const;
    const std::string& lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::audio::radio
