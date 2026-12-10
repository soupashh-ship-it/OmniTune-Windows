// Lock-free single-producer / single-consumer ring of interleaved float frames: the decode thread writes, the device
// callback (or a test) reads. Capacity is a fixed frame count, sized to about a second of 48 kHz stereo.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ot::audio {

class PcmRing {
public:
    void configure(size_t capacityFrames, size_t channels);

    size_t channels() const { return _channels; }
    size_t capacityFrames() const { return _capacity; }
    size_t availableFrames() const;   // readable now
    size_t freeFrames() const;        // writable now

    // Writes up to `frames`; returns how many went in (all of them when there was room).
    size_t write(const float* interleaved, size_t frames);
    // Reads up to `frames`; returns how many came out (silence is the caller's job when it is short).
    size_t read(float* interleaved, size_t frames);
    // Drops everything (seek). Safe from either side.
    void clear();

private:
    std::vector<float> _buffer;
    size_t _capacity = 0;
    size_t _channels = 2;
    std::atomic<uint64_t> _written{0};   // frames ever written
    std::atomic<uint64_t> _read{0};      // frames ever read
    std::atomic<uint64_t> _reset{0};     // bumped by clear(); a side that sees a change restarts its index
    uint64_t _writtenSeen = 0;
    uint64_t _readSeen = 0;
    uint64_t _resetSeen = 0;
};

} // namespace ot::audio
