#include "audio/ProgressiveBuffer.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>

#pragma comment(lib, "bcrypt.lib")

namespace ot::audio {

namespace {
std::filesystem::path randomBufferPath() {
    uint8_t rnd[16]{};
    if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string name = "omnitune-buffer-";
    name.reserve(name.size() + 36);
    for (uint8_t b : rnd) {
        name.push_back(kHex[b >> 4]);
        name.push_back(kHex[b & 0xF]);
    }
    name += ".bin";
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path(ec);
    if (ec || dir.empty()) return {};
    return dir / name;
}
} // namespace

ProgressiveBuffer::ProgressiveBuffer(int64_t initialCapacity) {
    _path = randomBufferPath();
    std::unique_lock lock(_mutex);
    ensureCapacityLocked(std::max<int64_t>(initialCapacity, kPieceSize));
}

ProgressiveBuffer::~ProgressiveBuffer() {
    std::unique_lock lock(_mutex);
    releaseLocked();
}

bool ProgressiveBuffer::valid() const {
    std::shared_lock lock(_mutex);
    return _view != nullptr;
}

bool ProgressiveBuffer::mapped() const {
    std::shared_lock lock(_mutex);
    return _view != nullptr;
}

int64_t ProgressiveBuffer::size() const {
    std::shared_lock lock(_mutex);
    return _size;
}

int64_t ProgressiveBuffer::capacity() const {
    std::shared_lock lock(_mutex);
    return _capacity;
}

void ProgressiveBuffer::releaseLocked() {
    if (_view) {
        ::UnmapViewOfFile(_view);
        _view = nullptr;
    }
    if (_mapping) {
        ::CloseHandle(static_cast<HANDLE>(_mapping));
        _mapping = nullptr;
    }
    if (_file && _file != INVALID_HANDLE_VALUE) {
        ::CloseHandle(static_cast<HANDLE>(_file));
        _file = nullptr;
    }
    _capacity = 0;
}

bool ProgressiveBuffer::ensureCapacityLocked(int64_t required) {
    if (required <= 0) return false;
    if (required <= _capacity && _view) return true;

    constexpr int64_t kMaxInt64 = (std::numeric_limits<int64_t>::max)();
    int64_t next = std::max<int64_t>(_capacity > 0 ? _capacity : kPieceSize, kPieceSize);
    while (next < required) {
        if (next > kMaxInt64 / 2) {
            next = required;
            break;
        }
        next *= 2;
    }

    // Growing a file mapping means: unmap, extend the file, remap.
    if (_view) {
        ::UnmapViewOfFile(_view);
        _view = nullptr;
    }
    if (_mapping) {
        ::CloseHandle(static_cast<HANDLE>(_mapping));
        _mapping = nullptr;
    }

    if (!_file || _file == INVALID_HANDLE_VALUE) {
        HANDLE h = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (_path.empty()) _path = randomBufferPath();
            if (_path.empty()) break;
            h = ::CreateFileW(_path.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (h != INVALID_HANDLE_VALUE) break;
            if (::GetLastError() != ERROR_FILE_EXISTS && ::GetLastError() != ERROR_ALREADY_EXISTS) break;
            _path = randomBufferPath();
        }
        if (h == INVALID_HANDLE_VALUE) {
            _file = nullptr;
            _capacity = 0;
            return false;
        }
        _file = h;
    }

    LARGE_INTEGER size{};
    size.QuadPart = next;
    if (!::SetFilePointerEx(static_cast<HANDLE>(_file), size, nullptr, FILE_BEGIN) ||
        !::SetEndOfFile(static_cast<HANDLE>(_file))) {
        _capacity = 0;
        return false;
    }

    const uint64_t mapBytes = static_cast<uint64_t>(next);
    _mapping = ::CreateFileMappingW(static_cast<HANDLE>(_file), nullptr, PAGE_READWRITE,
                                    static_cast<DWORD>(mapBytes >> 32),
                                    static_cast<DWORD>(mapBytes & 0xFFFFFFFFULL), nullptr);
    if (!_mapping) {
        _mapping = nullptr;
        _capacity = 0;
        return false;
    }
    _view = static_cast<unsigned char*>(::MapViewOfFile(static_cast<HANDLE>(_mapping), FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!_view) {
        ::CloseHandle(static_cast<HANDLE>(_mapping));
        _mapping = nullptr;
        _capacity = 0;
        return false;
    }
    _capacity = next;
    return true;
}

bool ProgressiveBuffer::append(std::span<const std::byte> data) {
    if (data.empty()) return true;
    constexpr auto kMaxInt64 = (std::numeric_limits<int64_t>::max)();
    if (data.size() > static_cast<std::size_t>(kMaxInt64)) return false;
    const int64_t addBytes = static_cast<int64_t>(data.size());
    std::unique_lock lock(_mutex);
    if (_size > kMaxInt64 - addBytes) return false;
    if (!ensureCapacityLocked(_size + addBytes)) return false;
    std::memcpy(_view + _size, data.data(), data.size());
    _size += addBytes;
    return true;
}

std::size_t ProgressiveBuffer::readAt(int64_t offset, std::span<std::byte> destination) const {
    std::shared_lock lock(_mutex);
    if (!_view || offset < 0 || offset >= _size || destination.empty()) return 0;
    const int64_t available = _size - offset;
    const std::size_t count = static_cast<std::size_t>(std::min<int64_t>(available, static_cast<int64_t>(destination.size())));
    std::memcpy(destination.data(), _view + offset, count);
    return count;
}

} // namespace ot::audio
