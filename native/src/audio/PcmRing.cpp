#include "audio/PcmRing.h"

#include <algorithm>
#include <cstring>

namespace ot::audio {

void PcmRing::configure(size_t capacityFrames, size_t channels) {
    _channels = std::max<size_t>(1, channels);
    _capacity = std::max<size_t>(1, capacityFrames);
    _buffer.assign(_capacity * _channels, 0.0f);
    clear();
}

size_t PcmRing::availableFrames() const {
    const uint64_t written = _written.load(std::memory_order_acquire);
    const uint64_t read = _read.load(std::memory_order_acquire);
    const uint64_t used = written - read;
    return static_cast<size_t>(std::min<uint64_t>(used, _capacity));
}

size_t PcmRing::freeFrames() const { return _capacity - availableFrames(); }

size_t PcmRing::write(const float* interleaved, size_t frames) {
    if (!interleaved || frames == 0 || _capacity == 0) return 0;

    // The producer owns _writtenSeen; a reset from the consumer side moves the origin.
    const uint64_t reset = _reset.load(std::memory_order_acquire);
    if (reset != _resetSeen) {
        _resetSeen = reset;
        _writtenSeen = 0;
    }

    const uint64_t written = _written.load(std::memory_order_relaxed);
    const uint64_t read = _read.load(std::memory_order_acquire);

    // clear() rebases both counters; follow it.
    if (read > written) {
        _written.store(read, std::memory_order_release);
        return write(interleaved, frames);
    }

    const uint64_t used = written - read;
    const uint64_t space = used >= _capacity ? 0 : _capacity - used;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(space, frames));
    if (count == 0) return 0;

    const size_t index = static_cast<size_t>(written % _capacity);
    const size_t first = std::min(count, _capacity - index);
    std::memcpy(_buffer.data() + index * _channels, interleaved, first * _channels * sizeof(float));
    if (count > first) {
        std::memcpy(_buffer.data(), interleaved + first * _channels, (count - first) * _channels * sizeof(float));
    }
    _written.store(written + count, std::memory_order_release);
    return count;
}

size_t PcmRing::read(float* interleaved, size_t frames) {
    if (!interleaved || frames == 0 || _capacity == 0) return 0;

    const uint64_t reset = _reset.load(std::memory_order_acquire);
    if (reset != _resetSeen) {
        _resetSeen = reset;
        _readSeen = 0;
    }

    const uint64_t read = _read.load(std::memory_order_relaxed);
    const uint64_t written = _written.load(std::memory_order_acquire);
    if (written < read) {   // clear() happened under us
        _read.store(written, std::memory_order_release);
        return 0;
    }

    const uint64_t available = written - read;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(available, frames));
    if (count == 0) return 0;

    const size_t index = static_cast<size_t>(read % _capacity);
    const size_t first = std::min(count, _capacity - index);
    std::memcpy(interleaved, _buffer.data() + index * _channels, first * _channels * sizeof(float));
    if (count > first) {
        std::memcpy(interleaved + first * _channels, _buffer.data(), (count - first) * _channels * sizeof(float));
    }
    _read.store(read + count, std::memory_order_release);
    return count;
}

void PcmRing::clear() {
    _read.store(0, std::memory_order_release);
    _written.store(0, std::memory_order_release);
    _reset.fetch_add(1, std::memory_order_acq_rel);
    _readSeen = _reset.load(std::memory_order_acquire);
    _writtenSeen = _readSeen;
}

} // namespace ot::audio
