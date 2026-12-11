#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ot::audio::radio {

// Converts AAC samples in HLS fragmented-MP4 media segments to ADTS for the live AAC MFT path.
// The demuxer accepts an ftyp/moov initialization segment followed by moof/mdat segments.
class Fmp4AacDemuxer {
public:
    bool setInitializationSegment(std::span<const uint8_t> bytes, std::string* error = nullptr);
    bool feed(std::span<const uint8_t> segment, std::vector<uint8_t>& adts, std::string* error = nullptr) const;
    bool initialized() const { return _trackId != 0; }

private:
    uint32_t _trackId = 0;
    uint32_t _defaultSampleSize = 0;
    uint8_t _audioObjectType = 0;
    uint8_t _sampleRateIndex = 0;
    uint8_t _channelConfiguration = 0;
};

} // namespace ot::audio::radio
