#include "audio/PcmRing.h"

#include <algorithm>
#include <cstring>

namespace ot::audio {

void PcmRing::configure(size_t capacityFrames, size_t channels) {
    std::lock_guard lock(_resetMutex);
    const size_t ch = std::max<size_t>(1, channels);
    const size_t cap = std::max<size_t>(1, capacityFrames);
    _channels.store(ch, std::memory_order_release);
    _capacity.store(cap, std::memory_order_release);
    _buffer.assign(cap * ch, 0.0f);
    _read.store(0, std::memory_order_release);
    _written.store(0, std::memory_order_release);
}

size_t PcmRing::availableFrames() const {
    const size_t cap = _capacity.load(std::memory_order_acquire);
    const uint64_t w = _written.load(std::memory_order_acquire);
    const uint64_t r = _read.load(std::memory_order_acquire);
    const uint64_t used = w >= r ? (w - r) : 0;
    return static_cast<size_t>(std::min<uint64_t>(used, cap));
}

size_t PcmRing::freeFrames() const {
    const size_t cap = _capacity.load(std::memory_order_acquire);
    const uint64_t w = _written.load(std::memory_order_acquire);
    const uint64_t r = _read.load(std::memory_order_acquire);
    const uint64_t used = w >= r ? (w - r) : 0;
    const size_t avail = static_cast<size_t>(std::min<uint64_t>(used, cap));
    return cap - avail;
}

size_t PcmRing::write(const float* interleaved, size_t frames) {
    if (!interleaved || frames == 0) return 0;
    const size_t cap = _capacity.load(std::memory_order_acquire);
    if (cap == 0) return 0;
    const size_t ch = _channels.load(std::memory_order_acquire);

    const uint64_t w = _written.load(std::memory_order_relaxed);
    const uint64_t r = _read.load(std::memory_order_acquire);
    const uint64_t used = w >= r ? (w - r) : 0;
    const uint64_t space = used >= cap ? 0 : cap - used;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(space, frames));
    if (count == 0) return 0;

    const size_t index = static_cast<size_t>(w % cap);
    const size_t first = std::min(count, cap - index);
    std::memcpy(_buffer.data() + index * ch, interleaved, first * ch * sizeof(float));
    if (count > first) {
        std::memcpy(_buffer.data(), interleaved + first * ch, (count - first) * ch * sizeof(float));
    }
    _written.store(w + count, std::memory_order_release);
    return count;
}

size_t PcmRing::read(float* interleaved, size_t frames) {
    if (!interleaved || frames == 0) return 0;
    std::unique_lock lock(_resetMutex, std::try_to_lock);
    if (!lock.owns_lock()) return 0;
    const size_t cap = _capacity.load(std::memory_order_acquire);
    if (cap == 0) return 0;
    const size_t ch = _channels.load(std::memory_order_acquire);

    const uint64_t r = _read.load(std::memory_order_relaxed);
    const uint64_t w = _written.load(std::memory_order_acquire);
    const uint64_t available = w >= r ? (w - r) : 0;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(available, frames));
    if (count == 0) return 0;

    const size_t index = static_cast<size_t>(r % cap);
    const size_t first = std::min(count, cap - index);
    std::memcpy(interleaved, _buffer.data() + index * ch, first * ch * sizeof(float));
    if (count > first) {
        std::memcpy(interleaved + first * ch, _buffer.data(), (count - first) * ch * sizeof(float));
    }
    _read.store(r + count, std::memory_order_release);
    return count;
}

void PcmRing::clear() {
    std::lock_guard lock(_resetMutex);
    _read.store(0, std::memory_order_release);
    _written.store(0, std::memory_order_release);
}

} // namespace ot::audio
