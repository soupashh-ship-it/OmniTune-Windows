#include "audio/WebmOpus.h"

#include <opus.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>

namespace ot::audio {

namespace {

// ---- EBML primitives -----------------------------------------------------------------------------

constexpr uint32_t kEbml = 0x1A45DFA3;
constexpr uint32_t kSegment = 0x18538067;
constexpr uint32_t kTracks = 0x1654AE6B;
constexpr uint32_t kTrackEntry = 0xAE;
constexpr uint32_t kTrackNumber = 0xD7;
constexpr uint32_t kCodecId = 0x86;
constexpr uint32_t kCodecPrivate = 0x63A2;
constexpr uint32_t kCodecDelay = 0x56AA;
constexpr uint32_t kAudio = 0xE1;
constexpr uint32_t kChannels = 0x9F;
constexpr uint32_t kSamplingFrequency = 0xB5;
constexpr uint32_t kCluster = 0x1F43B675;
constexpr uint32_t kTimestamp = 0xE7;
constexpr uint32_t kSimpleBlock = 0xA3;
constexpr uint32_t kBlockGroup = 0xA0;
constexpr uint32_t kBlock = 0xA1;

struct Element {
    uint32_t id = 0;
    uint64_t size = 0;       // ~0ull = unknown size
    size_t headerSize = 0;
};

size_t advanceClamped(size_t base, uint64_t delta, size_t limit) {
    if (base >= limit) return limit;
    return delta > static_cast<uint64_t>(limit - base) ? limit : base + static_cast<size_t>(delta);
}

bool readId(const uint8_t* data, size_t size, size_t& pos, uint32_t& id) {
    if (pos >= size) return false;
    const uint8_t first = data[pos];
    int length = 0;
    for (int bit = 7; bit >= 0; --bit) {
        if (first & (1u << bit)) {
            length = 8 - bit;
            break;
        }
    }
    if (length < 1 || length > 4 || static_cast<size_t>(length) > size - pos) return false;
    uint32_t value = 0;
    for (int i = 0; i < length; ++i) value = (value << 8) | data[pos + static_cast<size_t>(i)];
    id = value;
    pos += static_cast<size_t>(length);
    return true;
}

bool readSize(const uint8_t* data, size_t size, size_t& pos, uint64_t& value) {
    if (pos >= size) return false;
    const uint8_t first = data[pos];
    int length = 0;
    for (int bit = 7; bit >= 0; --bit) {
        if (first & (1u << bit)) {
            length = 8 - bit;
            break;
        }
    }
    if (length < 1 || length > 8 || static_cast<size_t>(length) > size - pos) return false;

    uint64_t result = static_cast<uint64_t>(first) & ((1u << (8 - length)) - 1u);
    bool allOnes = result == ((1u << (8 - length)) - 1u);
    for (int i = 1; i < length; ++i) {
        const uint8_t byte = data[pos + static_cast<size_t>(i)];
        if (byte != 0xFF) allOnes = false;
        result = (result << 8) | byte;
    }
    pos += static_cast<size_t>(length);
    value = allOnes ? ~0ull : result;   // unknown size
    return true;
}

bool readElement(const uint8_t* data, size_t size, size_t& pos, Element& element) {
    const size_t start = pos;
    if (!readId(data, size, pos, element.id)) return false;
    if (!readSize(data, size, pos, element.size)) return false;
    element.headerSize = pos - start;
    return true;
}

uint64_t readUnsigned(const uint8_t* data, size_t size) {
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i) value = (value << 8) | data[i];
    return value;
}

double readFloat(const uint8_t* data, size_t size) {
    if (size == 4) {
        float value = 0;
        std::memcpy(&value, data, 4);
        return value;
    }
    if (size == 8) {
        double value = 0;
        std::memcpy(&value, data, 8);
        return value;
    }
    return 0.0;
}

// SimpleBlock / Block payload: track vint, int16 relative timecode, flags, then lacing.
bool parseBlockPayload(const uint8_t* data, size_t size, uint8_t flags, std::vector<std::pair<const uint8_t*, size_t>>& frames,
                       size_t& consumed) {
    if (size < 4) return false;
    size_t pos = 0;
    uint64_t trackNumber = 0;
    size_t trackBytes = 0;
    if (!readSize(data, size, pos, trackNumber)) return false;
    trackBytes = pos;

    // The track number uses the same vint form as a size but never "unknown".
    (void)trackBytes;
    if (pos > size || size - pos < 3) return false;
    pos += 2;   // int16 timecode relative to the cluster
    pos += 1;   // flags byte already given by the caller
    (void)flags;

    const uint8_t lacing = data[pos - 1] & 0x06;
    if (pos >= size) return false;
    frames.clear();

    if (lacing == 0) {
        frames.emplace_back(data + pos, size - pos);
        consumed = size;
        return true;
    }

    if (pos >= size) return false;
    const uint8_t countByte = data[pos++];
    const size_t count = static_cast<size_t>(countByte) + 1;

    if (lacing == 0x02) {   // Xiph lacing: sizes in 255-byte runs, last frame inferred
        std::vector<size_t> sizes;
        for (size_t i = 0; i + 1 < count; ++i) {
            size_t frameSize = 0;
            while (pos < size) {
                const uint8_t byte = data[pos++];
                frameSize += byte;
                if (byte != 255) break;
            }
            sizes.push_back(frameSize);
        }
        const uint8_t* cursor = data + pos;
        size_t remaining = size - pos;
        for (const size_t frameSize : sizes) {
            if (frameSize > remaining) return false;
            frames.emplace_back(cursor, frameSize);
            cursor += frameSize;
            remaining -= frameSize;
        }
        frames.emplace_back(cursor, remaining);
        consumed = size;
        return true;
    }

    if (lacing == 0x04) {   // fixed: equal sizes
        const size_t remaining = size - pos;
        if (count == 0 || remaining % count != 0) return false;
        const size_t frameSize = remaining / count;
        for (size_t i = 0; i < count; ++i) frames.emplace_back(data + pos + i * frameSize, frameSize);
        consumed = size;
        return true;
    }

    // EBML lacing: first size unsigned, then signed deltas.
    std::vector<size_t> sizes;
    if (pos >= size) return false;
    uint64_t first = 0;
    size_t length = 0;
    if (!readSize(data, size, pos, first)) return false;
    (void)length;
    sizes.push_back(static_cast<size_t>(first));
    for (size_t i = 1; i + 1 < count; ++i) {
        if (pos >= size) return false;
        const uint8_t firstByte = data[pos];
        int vintLength = 0;
        for (int bit = 7; bit >= 0; --bit) {
            if (firstByte & (1u << bit)) {
                vintLength = 8 - bit;
                break;
            }
        }
        if (vintLength < 1 || vintLength > 8 || static_cast<size_t>(vintLength) > size - pos) return false;
        uint64_t raw = firstByte & ((1u << (8 - vintLength)) - 1u);
        for (int k = 1; k < vintLength; ++k) raw = (raw << 8) | data[pos + static_cast<size_t>(k)];
        const uint64_t bias = (1ull << (7 * vintLength - 1)) - 1;
        const int64_t delta = static_cast<int64_t>(raw) - static_cast<int64_t>(bias);
        pos += static_cast<size_t>(vintLength);
        const int64_t next = static_cast<int64_t>(sizes.back()) + delta;
        if (next < 0) return false;
        sizes.push_back(static_cast<size_t>(next));
    }
    size_t used = pos;
    const uint8_t* cursor = data + pos;
    for (const size_t frameSize : sizes) {
        if (used > size || frameSize > size - used) return false;
        frames.emplace_back(cursor, frameSize);
        cursor += frameSize;
        used += frameSize;
    }
    frames.emplace_back(cursor, size - used);
    consumed = size;
    return true;
}

} // namespace

// ---- reader --------------------------------------------------------------------------------------

bool WebmOpusReader::open(const std::filesystem::path& file, std::string* error) {
    constexpr uintmax_t kMaxWebmFileBytes = 256ULL * 1024 * 1024;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec) || ec) {
        if (error) *error = "cannot open " + file.string();
        return false;
    }
    const auto fsize = std::filesystem::file_size(file, ec);
    if (ec || fsize < 4 || fsize > kMaxWebmFileBytes) {
        if (error) *error = fsize > kMaxWebmFileBytes ? "file exceeds size limit" : "file too small";
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        if (error) *error = "cannot open " + file.string();
        return false;
    }
    _data.resize(static_cast<size_t>(fsize));
    in.read(reinterpret_cast<char*>(_data.data()), static_cast<std::streamsize>(fsize));
    _data.resize(static_cast<size_t>((std::max<std::streamsize>)(0, in.gcount())));
    if (_data.size() < 4) {
        if (error) *error = "file too small";
        return false;
    }
    _pos = 0;
    _clusterEnd = 0;
    _inCluster = false;
    _trackNumber = 1;
    _queue.clear();
    _queueIndex = 0;
    _packets = 0;
    _track = {};
    if (!parseTracks()) {
        if (error) *error = "no A_OPUS track found";
        return false;
    }
    return true;
}

bool WebmOpusReader::parseTracks() {
    // Walk the top level to the Segment, then to Tracks, and read the first Opus TrackEntry.
    while (_pos < _data.size()) {
        Element element;
        const size_t before = _pos;
        if (!readElement(_data.data(), _data.size(), _pos, element)) {
            _pos = before + 1;   // resynchronise on junk between elements
            continue;
        }
        if (element.id == kSegment && element.size != ~0ull) {
            // Descend: keep scanning inside the segment (the loop walks it linearly).
            continue;
        }
        if (element.id != kTracks) {
            if (element.size == ~0ull) continue;   // unknown size container: keep walking
            _pos = advanceClamped(_pos, element.size, _data.size());
            continue;
        }
        const size_t end = element.size == ~0ull ? _data.size() : advanceClamped(_pos, element.size, _data.size());
        size_t cursor = _pos;
        while (cursor <= end && end - cursor >= 2) {
            Element entry;
            size_t probe = cursor;
            if (!readElement(_data.data(), end, probe, entry)) {
                ++cursor;
                continue;
            }
            if (entry.id != kTrackEntry) {
                cursor = entry.size == ~0ull ? probe : advanceClamped(probe, entry.size, end);
                continue;
            }
            const size_t trackEnd = entry.size == ~0ull ? end : advanceClamped(probe, entry.size, end);
            size_t inner = probe;
            std::string codec;
            std::vector<uint8_t> privateData;
            uint64_t trackNumber = 1;
            uint64_t channels = 0;
            while (inner <= trackEnd && trackEnd - inner >= 2) {
                Element field;
                size_t fieldPos = inner;
                if (!readElement(_data.data(), trackEnd, fieldPos, field)) break;
                const size_t payloadEnd = field.size == ~0ull ? trackEnd
                                                              : advanceClamped(fieldPos, field.size, trackEnd);
                if (field.id == kTrackNumber) {
                    const uint64_t num = readUnsigned(_data.data() + fieldPos, payloadEnd - fieldPos);
                    if (num > 0) trackNumber = num;
                } else if (field.id == kCodecId) {
                    const size_t len = (std::min<size_t>)(payloadEnd - fieldPos, 128);
                    codec.assign(reinterpret_cast<const char*>(_data.data() + fieldPos), len);
                } else if (field.id == kCodecPrivate) {
                    constexpr size_t kMaxCodecPrivateBytes = 64 * 1024;
                    if (payloadEnd - fieldPos <= kMaxCodecPrivateBytes) {
                        privateData.assign(_data.begin() + static_cast<std::ptrdiff_t>(fieldPos),
                                           _data.begin() + static_cast<std::ptrdiff_t>(payloadEnd));
                    }
                } else if (field.id == kCodecDelay) {
                    _track.codecDelayNs = static_cast<int64_t>(readUnsigned(_data.data() + fieldPos, payloadEnd - fieldPos));
                } else if (field.id == kAudio) {
                    // Nested: read Channels / SamplingFrequency.
                    size_t audioPos = fieldPos;
                    while (audioPos <= payloadEnd && payloadEnd - audioPos >= 2) {
                        Element audioField;
                        size_t probe2 = audioPos;
                        if (!readElement(_data.data(), payloadEnd, probe2, audioField)) break;
                        const size_t audioEnd = audioField.size == ~0ull
                                                    ? payloadEnd
                                                    : advanceClamped(probe2, audioField.size, payloadEnd);
                        if (audioField.id == kChannels) {
                            channels = readUnsigned(_data.data() + probe2, audioEnd - probe2);
                        } else if (audioField.id == kSamplingFrequency) {
                            _track.sampleRate = static_cast<uint32_t>(readFloat(_data.data() + probe2, audioEnd - probe2));
                        }
                        audioPos = audioEnd;
                    }
                }
                inner = payloadEnd;
            }

            if (codec == "A_OPUS") {
                _track.channels = static_cast<uint8_t>(channels == 0 ? 2 : std::min<uint64_t>(channels, 8));
                _track.sampleRate = 48000;
                // OpusHead: "OpusHead", version, channels, pre-skip (LE16), input rate...
                if (privateData.size() >= 12 && std::memcmp(privateData.data(), "OpusHead", 8) == 0) {
                    const uint8_t headCh = privateData[9];
                    if (headCh >= 1 && headCh <= 8) _track.channels = headCh;
                    _track.preSkip = static_cast<int64_t>(
                        static_cast<uint16_t>(privateData[10] | (privateData[11] << 8)));
                }
                _track.valid = true;
                _trackNumber = trackNumber;
                _pos = end;
                return true;
            }
            cursor = trackEnd;
        }
        _pos = end;
    }
    return false;
}

void WebmOpusReader::emitFrame(const uint8_t* data, size_t size, int64_t timeMs) {
    if (size == 0) return;
    Pending pending;
    pending.data.assign(data, data + size);
    pending.timeMs = timeMs;
    _queue.push_back(std::move(pending));
}

bool WebmOpusReader::readBlock(const uint8_t* payload, size_t size, int64_t clusterTimeMs) {
    if (size < 4) return true;
    size_t pos = 0;
    uint64_t trackNumber = 0;
    if (!readSize(payload, size, pos, trackNumber)) return true;
    if (trackNumber != _trackNumber) return true;   // skip non-selected tracks
    if (pos > size || size - pos < 3) return true;
    pos += 2;
    const uint8_t flags = payload[pos++];
    const int16_t relative = static_cast<int16_t>(
        (static_cast<uint16_t>(payload[pos - 3]) << 8) | static_cast<uint16_t>(payload[pos - 2]));
    const int64_t timeMs = clusterTimeMs + relative;
    (void)flags;

    const uint8_t lacing = flags & 0x06;
    if (lacing == 0) {
        emitFrame(payload + pos, size - pos, timeMs);
        return true;
    }
    if (pos >= size) return true;
    const size_t count = static_cast<size_t>(payload[pos++]) + 1;

    if (lacing == 0x02) {
        std::vector<size_t> sizes;
        for (size_t i = 0; i + 1 < count; ++i) {
            size_t frameSize = 0;
            while (pos < size) {
                const uint8_t byte = payload[pos++];
                if (frameSize > size || byte > size - frameSize) return true;
                frameSize += byte;
                if (byte != 255) break;
            }
            sizes.push_back(frameSize);
        }
        size_t remaining = size - pos;
        const uint8_t* cursor = payload + pos;
        for (const size_t frameSize : sizes) {
            if (frameSize > remaining) return true;
            emitFrame(cursor, frameSize, timeMs);
            cursor += frameSize;
            remaining -= frameSize;
        }
        emitFrame(cursor, remaining, timeMs);
        return true;
    }
    if (lacing == 0x04) {
        const size_t remaining = size - pos;
        if (count == 0 || remaining % count != 0) return true;
        const size_t frameSize = remaining / count;
        for (size_t i = 0; i < count; ++i) emitFrame(payload + pos + i * frameSize, frameSize, timeMs);
        return true;
    }

    // EBML lacing
    std::vector<size_t> sizes;
    uint64_t first = 0;
    if (!readSize(payload, size, pos, first) || first > size) return true;
    sizes.push_back(static_cast<size_t>(first));
    for (size_t i = 1; i + 1 < count; ++i) {
        if (pos >= size) return true;
        const uint8_t firstByte = payload[pos];
        int length = 0;
        for (int bit = 7; bit >= 0; --bit) {
            if (firstByte & (1u << bit)) {
                length = 8 - bit;
                break;
            }
        }
        if (length < 1 || length > 8 || static_cast<size_t>(length) > size - pos) return true;
        uint64_t raw = firstByte & ((1u << (8 - length)) - 1u);
        for (int k = 1; k < length; ++k) raw = (raw << 8) | payload[pos + static_cast<size_t>(k)];
        pos += static_cast<size_t>(length);
        const int64_t bias = static_cast<int64_t>((1ull << (7 * length - 1)) - 1);
        const int64_t delta = static_cast<int64_t>(raw) - bias;
        const int64_t prev = static_cast<int64_t>(sizes.back());
        if (delta > 0 && prev > static_cast<int64_t>(size) - delta) return true;
        const int64_t next = prev + delta;
        if (next < 0 || static_cast<uint64_t>(next) > size) return true;
        sizes.push_back(static_cast<size_t>(next));
    }
    size_t used = pos;
    const uint8_t* cursor = payload + pos;
    for (const size_t frameSize : sizes) {
        if (used > size || frameSize > size - used) return true;
        emitFrame(cursor, frameSize, timeMs);
        cursor += frameSize;
        used += frameSize;
    }
    emitFrame(cursor, size - used, timeMs);
    return true;
}

bool WebmOpusReader::parseCluster() {
    // Parse elements within the current Cluster until at least one Opus frame is queued or the cluster ends.
    const size_t limit = std::min(_data.size(), _clusterEnd);
    while (_pos < limit && _queue.empty() && _queueIndex >= _queue.size()) {
        Element element;
        const size_t elemStart = _pos;
        if (!readElement(_data.data(), limit, _pos, element)) return false;
        if (element.id == kCluster || element.id == kSegment || element.id == kTracks) {
            _pos = elemStart;   // belongs to outer container
            return false;
        }
        const size_t payload = _pos;
        const size_t payloadEnd = (element.size == ~0ull || element.size > static_cast<uint64_t>(limit - payload))
                                      ? limit
                                      : payload + static_cast<size_t>(element.size);
        if (element.id == kTimestamp) {
            _clusterTimeMs = static_cast<int64_t>(readUnsigned(_data.data() + payload, payloadEnd - payload));
        } else if (element.id == kSimpleBlock) {
            readBlock(_data.data() + payload, payloadEnd - payload, _clusterTimeMs);
        } else if (element.id == kBlockGroup) {
            size_t inner = payload;
            while (payloadEnd - inner >= 2) {
                Element child;
                size_t childPos = inner;
                if (!readElement(_data.data(), payloadEnd, childPos, child)) break;
                const size_t childEnd = (child.size == ~0ull || child.size > static_cast<uint64_t>(payloadEnd - childPos))
                                            ? payloadEnd
                                            : childPos + static_cast<size_t>(child.size);
                if (child.id == kBlock) readBlock(_data.data() + childPos, childEnd - childPos, _clusterTimeMs);
                inner = childEnd;
            }
        }
        _pos = payloadEnd;
    }
    return _pos < limit || !_queue.empty();
}

bool WebmOpusReader::nextPacket(std::vector<uint8_t>& packet, int64_t& timestampMs) {
    auto popQueued = [&] {
        packet = std::move(_queue[_queueIndex].data);
        timestampMs = _queue[_queueIndex].timeMs;
        ++_queueIndex;
        if (_queueIndex >= _queue.size()) {
            _queue.clear();
            _queueIndex = 0;
        }
        ++_packets;
        return true;
    };
    if (_queueIndex < _queue.size()) return popQueued();
    _queue.clear();
    _queueIndex = 0;

    while (_pos < _data.size()) {
        if (_inCluster) {
            if (_pos >= _clusterEnd) {
                _inCluster = false;
                continue;
            }
            if (!parseCluster()) _inCluster = false;
            if (_queueIndex < _queue.size()) return popQueued();
            continue;
        }
        Element element;
        const size_t start = _pos;
        if (!readElement(_data.data(), _data.size(), _pos, element)) {
            _pos = start + 1;
            continue;
        }
        if (element.id == kCluster) {
            _clusterTimeMs = 0;
            _inCluster = true;
            _clusterEnd = (element.size == ~0ull || element.size > static_cast<uint64_t>(_data.size() - _pos))
                              ? _data.size()
                              : _pos + static_cast<size_t>(element.size);
            continue;
        }
        _pos = element.size == ~0ull
                   ? _pos
                   : (element.size > static_cast<uint64_t>(_data.size() - _pos)
                          ? _data.size()
                          : _pos + static_cast<size_t>(element.size));
    }
    return false;
}

// ---- decode --------------------------------------------------------------------------------------

OpusDecodeResult decodeOpusWebm(const std::filesystem::path& file, size_t maxPackets, std::vector<float>* pcmOut) {
    OpusDecodeResult result;
    WebmOpusReader reader;
    if (!reader.open(file, &result.error)) return result;

    result.channels = reader.track().channels;
    result.sampleRate = 48000;

    int errorCode = 0;
    OpusDecoder* decoder = opus_decoder_create(48000, result.channels, &errorCode);
    if (!decoder || errorCode != OPUS_OK) {
        result.error = "opus_decoder_create failed";
        if (decoder) opus_decoder_destroy(decoder);
        return result;
    }

    std::vector<float> pcm(5760 * 8);
    std::vector<uint8_t> packet;
    int64_t timestamp = 0;
    int skip = static_cast<int>(std::clamp<int64_t>(reader.track().preSkip, 0, 65535));
    double sumSquares = 0.0;
    size_t counted = 0;

    while (result.packets < static_cast<int>(maxPackets) && reader.nextPacket(packet, timestamp)) {
        const int frames = opus_decode_float(decoder, packet.data(), static_cast<opus_int32>(packet.size()), pcm.data(),
                                             static_cast<int>(pcm.size() / result.channels), 0);
        if (frames < 0) continue;
        ++result.packets;

        size_t offset = 0;
        if (skip > 0) {
            const size_t dropped = std::min<size_t>(static_cast<size_t>(skip), static_cast<size_t>(frames));
            skip -= static_cast<int>(dropped);
            offset = dropped;
        }
        const size_t produced = static_cast<size_t>(frames) - offset;
        for (size_t i = 0; i < produced * result.channels; ++i) {
            const float sample = pcm[offset * result.channels + i];
            sumSquares += static_cast<double>(sample) * sample;
            result.peak = std::max(result.peak, std::fabs(sample));
            ++counted;
        }
        if (pcmOut) {
            pcmOut->insert(pcmOut->end(), pcm.begin() + static_cast<std::ptrdiff_t>(offset * result.channels),
                           pcm.begin() + static_cast<std::ptrdiff_t>(frames * result.channels));
        }
        result.frames += produced;
    }

    opus_decoder_destroy(decoder);
    result.rms = counted ? std::sqrt(sumSquares / static_cast<double>(counted)) : 0.0;
    result.ok = result.frames > 0;
    if (!result.ok && result.error.empty()) result.error = "no decodable Opus packets";
    return result;
}

} // namespace ot::audio
