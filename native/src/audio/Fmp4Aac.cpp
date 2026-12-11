#include "audio/Fmp4Aac.h"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <utility>

namespace ot::audio::radio {
namespace {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) |
           static_cast<uint32_t>(static_cast<uint8_t>(d));
}

uint32_t readU32(const uint8_t* value) {
    return (static_cast<uint32_t>(value[0]) << 24) | (static_cast<uint32_t>(value[1]) << 16) |
           (static_cast<uint32_t>(value[2]) << 8) | static_cast<uint32_t>(value[3]);
}

uint64_t readU64(const uint8_t* value) {
    return (static_cast<uint64_t>(readU32(value)) << 32) | readU32(value + 4);
}

struct Box {
    uint32_t type = 0;
    std::span<const uint8_t> payload;
    size_t offset = 0; // relative to the byte span passed to readBoxes
    size_t size = 0;
    size_t header = 0;
};

bool readBoxes(std::span<const uint8_t> bytes, std::vector<Box>& result, std::string* error) {
    result.clear();
    size_t offset = 0;
    while (offset < bytes.size()) {
        if (bytes.size() - offset < 8) {
            if (error) *error = "truncated ISO BMFF box header";
            return false;
        }
        uint64_t size = readU32(bytes.data() + offset);
        const uint32_t type = readU32(bytes.data() + offset + 4);
        size_t header = 8;
        if (size == 1) {
            if (bytes.size() - offset < 16) {
                if (error) *error = "truncated large ISO BMFF box header";
                return false;
            }
            size = readU64(bytes.data() + offset + 8);
            header = 16;
        } else if (size == 0) {
            size = bytes.size() - offset;
        }
        if (size < header || size > bytes.size() - offset) {
            if (error) *error = "invalid ISO BMFF box size";
            return false;
        }
        const size_t boxSize = static_cast<size_t>(size);
        result.push_back({type, bytes.subspan(offset + header, boxSize - header), offset, boxSize, header});
        offset += boxSize;
    }
    return true;
}

const Box* findBox(const std::vector<Box>& boxes, uint32_t type) {
    const auto found = std::find_if(boxes.begin(), boxes.end(), [type](const Box& box) { return box.type == type; });
    return found == boxes.end() ? nullptr : &*found;
}

bool readDescriptor(std::span<const uint8_t> bytes, size_t& offset, uint8_t& tag,
                    std::span<const uint8_t>& body) {
    if (offset >= bytes.size()) return false;
    tag = bytes[offset++];
    uint32_t length = 0;
    bool terminated = false;
    for (int i = 0; i < 4; ++i) {
        if (offset >= bytes.size()) return false;
        const uint8_t part = bytes[offset++];
        length = (length << 7) | (part & 0x7f);
        if ((part & 0x80) == 0) {
            terminated = true;
            break;
        }
    }
    if (!terminated || length > bytes.size() - offset) return false;
    body = bytes.subspan(offset, length);
    offset += length;
    return true;
}

bool findAudioSpecificConfig(std::span<const uint8_t> descriptors, std::vector<uint8_t>& asc, int depth = 0) {
    if (depth > 4) return false;
    size_t offset = 0;
    while (offset < descriptors.size()) {
        uint8_t tag = 0;
        std::span<const uint8_t> body;
        if (!readDescriptor(descriptors, offset, tag, body)) return false;
        if (tag == 0x05) {
            asc.assign(body.begin(), body.end());
            return !asc.empty();
        }

        size_t nestedOffset = 0;
        if (tag == 0x03) {
            if (body.size() < 3) return false;
            const uint8_t flags = body[2];
            nestedOffset = 3;
            if (flags & 0x80) nestedOffset += 2; // streamDependenceFlag
            if (flags & 0x40) {
                if (nestedOffset >= body.size()) return false;
                nestedOffset += 1 + body[nestedOffset]; // URL_Flag
            }
            if (flags & 0x20) nestedOffset += 2; // OCRstreamFlag
        } else if (tag == 0x04) {
            nestedOffset = 13; // DecoderConfigDescriptor's fixed fields
        } else {
            continue;
        }
        if (nestedOffset > body.size()) return false;
        if (findAudioSpecificConfig(body.subspan(nestedOffset), asc, depth + 1)) return true;
    }
    return false;
}

class BitReader {
public:
    explicit BitReader(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    bool read(unsigned count, uint32_t& value) {
        if (count > 32 || bitOffset_ + count > bytes_.size() * 8) return false;
        value = 0;
        for (unsigned i = 0; i < count; ++i) {
            const size_t index = bitOffset_++;
            value = (value << 1) | ((bytes_[index / 8] >> (7 - index % 8)) & 1);
        }
        return true;
    }

private:
    std::span<const uint8_t> bytes_;
    size_t bitOffset_ = 0;
};

struct AacConfig {
    uint8_t objectType = 0;
    uint8_t sampleRateIndex = 0;
    uint8_t channelConfiguration = 0;
};

std::optional<uint8_t> sampleRateToIndex(uint32_t sampleRate) {
    static constexpr std::array<uint32_t, 13> rates{
        96'000, 88'200, 64'000, 48'000, 44'100, 32'000, 24'000,
        22'050, 16'000, 12'000, 11'025, 8'000, 7'350,
    };
    const auto found = std::find(rates.begin(), rates.end(), sampleRate);
    if (found == rates.end()) return std::nullopt;
    return static_cast<uint8_t>(found - rates.begin());
}

bool parseAudioSpecificConfig(std::span<const uint8_t> asc, AacConfig& config) {
    BitReader bits(asc);
    uint32_t objectType = 0;
    uint32_t rateIndex = 0;
    uint32_t channelConfiguration = 0;
    if (!bits.read(5, objectType)) return false;
    if (objectType == 31) {
        uint32_t extended = 0;
        if (!bits.read(6, extended)) return false;
        objectType = 32 + extended;
    }
    if (!bits.read(4, rateIndex)) return false;
    if (rateIndex == 15) {
        uint32_t explicitRate = 0;
        if (!bits.read(24, explicitRate)) return false;
        const auto indexed = sampleRateToIndex(explicitRate);
        if (!indexed) return false;
        rateIndex = *indexed;
    }
    if (!bits.read(4, channelConfiguration)) return false;
    if (objectType == 5 || objectType == 29) {
        if (!bits.read(4, rateIndex)) return false;
        if (rateIndex == 15) {
            uint32_t explicitRate = 0;
            if (!bits.read(24, explicitRate)) return false;
            const auto indexed = sampleRateToIndex(explicitRate);
            if (!indexed) return false;
            rateIndex = *indexed;
        }
        if (!bits.read(5, objectType)) return false;
        if (objectType == 31) {
            uint32_t extended = 0;
            if (!bits.read(6, extended)) return false;
            objectType = 32 + extended;
        }
    }
    // The live Media Foundation AAC decoder accepts mono/stereo ADTS. Unsupported layouts remain explicit errors.
    if (objectType < 1 || objectType > 4 || rateIndex >= 13 || channelConfiguration < 1 || channelConfiguration > 2)
        return false;
    config.objectType = static_cast<uint8_t>(objectType);
    config.sampleRateIndex = static_cast<uint8_t>(rateIndex);
    config.channelConfiguration = static_cast<uint8_t>(channelConfiguration);
    return true;
}

struct TrackInfo {
    uint32_t id = 0;
    bool audio = false;
    AacConfig aac;
};

bool parseTrack(const Box& trackBox, TrackInfo& track) {
    std::vector<Box> trackChildren;
    if (!readBoxes(trackBox.payload, trackChildren, nullptr)) return false;
    const Box* tkhd = findBox(trackChildren, fourcc('t', 'k', 'h', 'd'));
    const Box* mdia = findBox(trackChildren, fourcc('m', 'd', 'i', 'a'));
    if (!tkhd || !mdia || tkhd->payload.empty()) return false;
    const uint8_t version = tkhd->payload[0];
    const size_t trackOffset = version == 1 ? 20 : 12;
    if (tkhd->payload.size() < trackOffset + 4) return false;
    track.id = readU32(tkhd->payload.data() + trackOffset);

    std::vector<Box> mediaChildren;
    if (!readBoxes(mdia->payload, mediaChildren, nullptr)) return false;
    const Box* handler = findBox(mediaChildren, fourcc('h', 'd', 'l', 'r'));
    const Box* minf = findBox(mediaChildren, fourcc('m', 'i', 'n', 'f'));
    if (!handler || handler->payload.size() < 12 || !minf) return false;
    track.audio = readU32(handler->payload.data() + 8) == fourcc('s', 'o', 'u', 'n');
    if (!track.audio) return true;

    std::vector<Box> minfChildren;
    if (!readBoxes(minf->payload, minfChildren, nullptr)) return false;
    const Box* stbl = findBox(minfChildren, fourcc('s', 't', 'b', 'l'));
    if (!stbl) return false;
    std::vector<Box> stblChildren;
    if (!readBoxes(stbl->payload, stblChildren, nullptr)) return false;
    const Box* stsd = findBox(stblChildren, fourcc('s', 't', 's', 'd'));
    if (!stsd || stsd->payload.size() < 8) return false;
    std::vector<Box> descriptions;
    if (!readBoxes(stsd->payload.subspan(8), descriptions, nullptr)) return false;
    for (const Box& description : descriptions) {
        if (description.type != fourcc('m', 'p', '4', 'a') || description.payload.size() < 28) continue;
        std::vector<Box> audioEntryChildren;
        if (!readBoxes(description.payload.subspan(28), audioEntryChildren, nullptr)) return false;
        const Box* esds = findBox(audioEntryChildren, fourcc('e', 's', 'd', 's'));
        if (!esds || esds->payload.size() < 4) continue;
        std::vector<uint8_t> asc;
        if (!findAudioSpecificConfig(esds->payload.subspan(4), asc)) continue;
        return parseAudioSpecificConfig(asc, track.aac);
    }
    return false;
}

bool makeAdtsHeader(const AacConfig& config, size_t payloadBytes, std::array<uint8_t, 7>& header) {
    const size_t frameBytes = payloadBytes + header.size();
    if (frameBytes > 0x1fff) return false;
    const uint8_t profile = static_cast<uint8_t>(config.objectType - 1);
    header[0] = 0xff;
    header[1] = 0xf1; // MPEG-4, layer 0, no CRC
    header[2] = static_cast<uint8_t>((profile << 6) | (config.sampleRateIndex << 2) |
                                     ((config.channelConfiguration >> 2) & 1));
    header[3] = static_cast<uint8_t>(((config.channelConfiguration & 3) << 6) | ((frameBytes >> 11) & 3));
    header[4] = static_cast<uint8_t>((frameBytes >> 3) & 0xff);
    header[5] = static_cast<uint8_t>(((frameBytes & 7) << 5) | 0x1f);
    header[6] = 0xfc; // buffer fullness 0x7ff, one raw data block
    return true;
}

bool fail(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool skipBytes(size_t& offset, size_t count, size_t size) {
    if (offset > size || count > size - offset) return false;
    offset += count;
    return true;
}

bool addSignedOffset(int64_t base, int32_t relative, int64_t& result) {
    if (relative > 0 && base > std::numeric_limits<int64_t>::max() - relative) return false;
    if (relative < 0 && base < std::numeric_limits<int64_t>::min() - relative) return false;
    result = base + relative;
    return true;
}

} // namespace

bool Fmp4AacDemuxer::setInitializationSegment(std::span<const uint8_t> bytes, std::string* error) {
    _trackId = 0;
    _defaultSampleSize = 0;
    _audioObjectType = 0;
    _sampleRateIndex = 0;
    _channelConfiguration = 0;

    std::vector<Box> root;
    if (!readBoxes(bytes, root, error)) return false;
    if (!findBox(root, fourcc('f', 't', 'y', 'p'))) return fail(error, "HLS fMP4 initialization is missing ftyp");
    const Box* moov = findBox(root, fourcc('m', 'o', 'o', 'v'));
    if (!moov) return fail(error, "HLS fMP4 initialization is missing moov");
    std::vector<Box> moovChildren;
    if (!readBoxes(moov->payload, moovChildren, error)) return false;

    TrackInfo selected;
    for (const Box& child : moovChildren) {
        if (child.type != fourcc('t', 'r', 'a', 'k')) continue;
        TrackInfo candidate;
        if (parseTrack(child, candidate) && candidate.id != 0 && candidate.audio) {
            selected = candidate;
            break;
        }
    }
    if (selected.id == 0) return fail(error, "HLS fMP4 has no supported AAC audio track");

    for (const Box& child : moovChildren) {
        if (child.type != fourcc('m', 'v', 'e', 'x')) continue;
        std::vector<Box> defaults;
        if (!readBoxes(child.payload, defaults, error)) return false;
        for (const Box& trex : defaults) {
            if (trex.type != fourcc('t', 'r', 'e', 'x') || trex.payload.size() < 24) continue;
            if (readU32(trex.payload.data() + 4) == selected.id)
                _defaultSampleSize = readU32(trex.payload.data() + 16);
        }
    }
    _trackId = selected.id;
    _audioObjectType = selected.aac.objectType;
    _sampleRateIndex = selected.aac.sampleRateIndex;
    _channelConfiguration = selected.aac.channelConfiguration;
    return true;
}

bool Fmp4AacDemuxer::feed(std::span<const uint8_t> segment, std::vector<uint8_t>& adts, std::string* error) const {
    if (!initialized()) return fail(error, "HLS fMP4 initialization must be read before media segments");
    std::vector<Box> root;
    if (!readBoxes(segment, root, error)) return false;

    for (size_t boxIndex = 0; boxIndex < root.size(); ++boxIndex) {
        const Box& moof = root[boxIndex];
        if (moof.type != fourcc('m', 'o', 'o', 'f')) continue;
        const Box* mdat = nullptr;
        for (size_t next = boxIndex + 1; next < root.size(); ++next) {
            if (root[next].type == fourcc('m', 'd', 'a', 't')) {
                mdat = &root[next];
                break;
            }
            if (root[next].type == fourcc('m', 'o', 'o', 'f')) break;
        }
        if (!mdat) return fail(error, "HLS fMP4 fragment has no mdat box");
        const size_t mdatStart = mdat->offset + mdat->header;
        const size_t mdatEnd = mdat->offset + mdat->size;
        if (mdatEnd > static_cast<size_t>(std::numeric_limits<int64_t>::max()))
            return fail(error, "HLS fMP4 segment is too large");

        std::vector<Box> trafs;
        if (!readBoxes(moof.payload, trafs, error)) return false;
        for (const Box& traf : trafs) {
            if (traf.type != fourcc('t', 'r', 'a', 'f')) continue;
            std::vector<Box> trafChildren;
            if (!readBoxes(traf.payload, trafChildren, error)) return false;
            const Box* tfhd = findBox(trafChildren, fourcc('t', 'f', 'h', 'd'));
            if (!tfhd || tfhd->payload.size() < 8) return fail(error, "HLS fMP4 traf is missing tfhd");
            const uint32_t tfhdFlags = (static_cast<uint32_t>(tfhd->payload[1]) << 16) |
                                       (static_cast<uint32_t>(tfhd->payload[2]) << 8) | tfhd->payload[3];
            size_t tfhdOffset = 4;
            const uint32_t trackId = readU32(tfhd->payload.data() + tfhdOffset);
            tfhdOffset += 4;
            int64_t baseOffset = static_cast<int64_t>(moof.offset);
            if (tfhdFlags & 0x000001) {
                if (tfhd->payload.size() - tfhdOffset < 8) return fail(error, "truncated tfhd base offset");
                const uint64_t value = readU64(tfhd->payload.data() + tfhdOffset);
                if (value > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
                    return fail(error, "HLS fMP4 base offset is too large");
                baseOffset = static_cast<int64_t>(value);
                tfhdOffset += 8;
            } else if ((tfhdFlags & 0x020000) == 0) {
                // HLS media segments are independently addressable; use their moof as the fragment base.
                baseOffset = static_cast<int64_t>(moof.offset);
            }
            if ((tfhdFlags & 0x000002) && !skipBytes(tfhdOffset, 4, tfhd->payload.size()))
                return fail(error, "truncated tfhd sample description index");
            uint32_t defaultSampleSize = _defaultSampleSize;
            if ((tfhdFlags & 0x000008) && !skipBytes(tfhdOffset, 4, tfhd->payload.size()))
                return fail(error, "truncated tfhd default sample duration");
            if (tfhdFlags & 0x000010) {
                if (tfhdOffset > tfhd->payload.size() || tfhd->payload.size() - tfhdOffset < 4)
                    return fail(error, "truncated tfhd default sample size");
                defaultSampleSize = readU32(tfhd->payload.data() + tfhdOffset);
                tfhdOffset += 4;
            }
            if ((tfhdFlags & 0x000020) && !skipBytes(tfhdOffset, 4, tfhd->payload.size()))
                return fail(error, "truncated tfhd default sample flags");
            if (tfhdOffset > tfhd->payload.size()) return fail(error, "invalid tfhd optional fields");
            if (trackId != _trackId) continue;

            int64_t nextSampleOffset = -1;
            for (const Box& trun : trafChildren) {
                if (trun.type != fourcc('t', 'r', 'u', 'n')) continue;
                if (trun.payload.size() < 8) return fail(error, "truncated HLS fMP4 trun");
                const uint32_t trunFlags = (static_cast<uint32_t>(trun.payload[1]) << 16) |
                                           (static_cast<uint32_t>(trun.payload[2]) << 8) | trun.payload[3];
                size_t trunOffset = 4;
                const uint32_t sampleCount = readU32(trun.payload.data() + trunOffset);
                trunOffset += 4;
                if (sampleCount > 1'000'000) return fail(error, "HLS fMP4 trun sample count is too large");
                int64_t sampleOffset = nextSampleOffset >= 0 ? nextSampleOffset : static_cast<int64_t>(mdatStart);
                if (trunFlags & 0x000001) {
                    if (trun.payload.size() - trunOffset < 4) return fail(error, "truncated trun data offset");
                    const int32_t dataOffset = static_cast<int32_t>(readU32(trun.payload.data() + trunOffset));
                    trunOffset += 4;
                    if (!addSignedOffset(baseOffset, dataOffset, sampleOffset))
                        return fail(error, "HLS fMP4 sample offset overflows");
                }
                if ((trunFlags & 0x000004) && !skipBytes(trunOffset, 4, trun.payload.size()))
                    return fail(error, "truncated trun first sample flags");

                for (uint32_t sample = 0; sample < sampleCount; ++sample) {
                    if ((trunFlags & 0x000100) && !skipBytes(trunOffset, 4, trun.payload.size()))
                        return fail(error, "truncated trun sample duration");
                    uint32_t sampleSize = defaultSampleSize;
                    if (trunFlags & 0x000200) {
                        if (trunOffset > trun.payload.size() || trun.payload.size() - trunOffset < 4)
                            return fail(error, "truncated trun sample size");
                        sampleSize = readU32(trun.payload.data() + trunOffset);
                        trunOffset += 4;
                    }
                    if ((trunFlags & 0x000400) && !skipBytes(trunOffset, 4, trun.payload.size()))
                        return fail(error, "truncated trun sample flags");
                    if ((trunFlags & 0x000800) && !skipBytes(trunOffset, 4, trun.payload.size()))
                        return fail(error, "truncated trun composition time offset");
                    if (trunOffset > trun.payload.size()) return fail(error, "invalid trun optional fields");
                    if (sampleSize == 0 || sampleOffset < static_cast<int64_t>(mdatStart) ||
                        sampleOffset > static_cast<int64_t>(mdatEnd) ||
                        sampleSize > mdatEnd - static_cast<size_t>(sampleOffset))
                        return fail(error, "HLS fMP4 sample points outside its mdat box");

                    const std::span<const uint8_t> payload = segment.subspan(static_cast<size_t>(sampleOffset), sampleSize);
                    std::array<uint8_t, 7> header{};
                    AacConfig config{_audioObjectType, _sampleRateIndex, _channelConfiguration};
                    if (!makeAdtsHeader(config, payload.size(), header))
                        return fail(error, "HLS fMP4 AAC sample exceeds the ADTS frame limit");
                    adts.insert(adts.end(), header.begin(), header.end());
                    adts.insert(adts.end(), payload.begin(), payload.end());
                    if (sampleSize > static_cast<uint64_t>(std::numeric_limits<int64_t>::max() - sampleOffset))
                        return fail(error, "HLS fMP4 sample offset overflows");
                    sampleOffset += sampleSize;
                }
                nextSampleOffset = sampleOffset;
            }
        }
    }
    return true;
}

} // namespace ot::audio::radio
