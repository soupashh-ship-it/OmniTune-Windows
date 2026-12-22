// Lock-free single-producer / single-consumer ring of interleaved float frames: the decode thread writes, the device
// callback (or a test) reads. Capacity is a fixed frame count, sized to about a second of 48 kHz stereo.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace ot::audio {

class PcmRing {
public:
    void configure(size_t capacityFrames, size_t channels);

    std::size_t channels() const { return _channels.load(std::memory_order_acquire); }
    std::size_t capacityFrames() const { return _capacity.load(std::memory_order_acquire); }
    size_t availableFrames() const;   // readable now
    size_t freeFrames() const;        // writable now

    // Writes up to `frames`; returns how many went in (all of them when there was room).
    // Lock-free SPSC (single decode producer).
    size_t write(const float* interleaved, size_t frames);
    // Reads up to `frames`; returns how many came out (silence is the caller's job when it is short).
    // Never blocks against write(); uses try_lock only against concurrent configure()/clear().
    size_t read(float* interleaved, size_t frames);
    // Drops everything (seek). Synchronized against read() via _resetMutex; call on producer thread.
    void clear();

private:
    mutable std::mutex _resetMutex;
    std::vector<float> _buffer;
    std::atomic<size_t> _capacity{0};
    std::atomic<size_t> _channels{2};
    std::atomic<uint64_t> _written{0};   // frames ever written (producer writes, consumer acquires)
    std::atomic<uint64_t> _read{0};      // frames ever read (consumer writes, producer acquires)
};

} // namespace ot::audio
