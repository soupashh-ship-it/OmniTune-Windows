#include "audio/PcmRing.h"

#include <algorithm>
#include <cstring>

namespace ot::audio {

void PcmRing::configure(size_t capacityFrames, size_t channels) {
    std::lock_guard lock(_mutex);
    _channels = std::max<size_t>(1, channels);
    _capacity = std::max<size_t>(1, capacityFrames);
    _buffer.assign(_capacity * _channels, 0.0f);
    _read = 0;
    _written = 0;
}

size_t PcmRing::availableFramesLocked() const {
    const uint64_t used = _written >= _read ? (_written - _read) : 0;
    return static_cast<size_t>(std::min<uint64_t>(used, _capacity));
}

size_t PcmRing::availableFrames() const {
    std::lock_guard lock(_mutex);
    return availableFramesLocked();
}

size_t PcmRing::freeFrames() const {
    std::lock_guard lock(_mutex);
    return _capacity - availableFramesLocked();
}

size_t PcmRing::write(const float* interleaved, size_t frames) {
    if (!interleaved || frames == 0) return 0;
    std::lock_guard lock(_mutex);
    if (_capacity == 0) return 0;

    const uint64_t used = _written >= _read ? (_written - _read) : 0;
    const uint64_t space = used >= _capacity ? 0 : _capacity - used;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(space, frames));
    if (count == 0) return 0;

    const size_t index = static_cast<size_t>(_written % _capacity);
    const size_t first = std::min(count, _capacity - index);
    std::memcpy(_buffer.data() + index * _channels, interleaved, first * _channels * sizeof(float));
    if (count > first) {
        std::memcpy(_buffer.data(), interleaved + first * _channels, (count - first) * _channels * sizeof(float));
    }
    _written += count;
    return count;
}

size_t PcmRing::read(float* interleaved, size_t frames) {
    if (!interleaved || frames == 0) return 0;
    std::lock_guard lock(_mutex);
    if (_capacity == 0) return 0;

    const uint64_t available = _written >= _read ? (_written - _read) : 0;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(available, frames));
    if (count == 0) return 0;

    const size_t index = static_cast<size_t>(_read % _capacity);
    const size_t first = std::min(count, _capacity - index);
    std::memcpy(interleaved, _buffer.data() + index * _channels, first * _channels * sizeof(float));
    if (count > first) {
        std::memcpy(interleaved + first * _channels, _buffer.data(), (count - first) * _channels * sizeof(float));
    }
    _read += count;
    return count;
}

void PcmRing::clear() {
    std::lock_guard lock(_mutex);
    _read = 0;
    _written = 0;
}

} // namespace ot::audio
