#include "audio/ProgressiveBuffer.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>

namespace ot::audio {

namespace {
std::atomic<int> g_bufferCounter{0};
}

ProgressiveBuffer::ProgressiveBuffer(int64_t initialCapacity) {
    _path = fs::temp_directory_path() /
            ("omnitune-buffer-" + std::to_string(::GetCurrentProcessId()) + "-" +
             std::to_string(g_bufferCounter.fetch_add(1)) + ".bin");
    ensureCapacity(std::max<int64_t>(initialCapacity, kPieceSize));
}

ProgressiveBuffer::~ProgressiveBuffer() { release(); }

void ProgressiveBuffer::release() {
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
}

bool ProgressiveBuffer::ensureCapacity(int64_t required) {
    if (required <= _capacity && _view) return true;

    int64_t next = std::max<int64_t>(_capacity > 0 ? _capacity : kPieceSize, kPieceSize);
    while (next < required) next *= 2;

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
        _file = ::CreateFileW(_path.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (_file == INVALID_HANDLE_VALUE) {
            _file = nullptr;
            return false;
        }
    }

    LARGE_INTEGER size{};
    size.QuadPart = next;
    if (!::SetFilePointerEx(static_cast<HANDLE>(_file), size, nullptr, FILE_BEGIN) ||
        !::SetEndOfFile(static_cast<HANDLE>(_file))) {
        return false;
    }

    _mapping = ::CreateFileMappingW(static_cast<HANDLE>(_file), nullptr, PAGE_READWRITE, 0,
                                    static_cast<DWORD>(next), nullptr);
    if (!_mapping) {
        _mapping = nullptr;
        return false;
    }
    _view = static_cast<unsigned char*>(::MapViewOfFile(static_cast<HANDLE>(_mapping), FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!_view) {
        ::CloseHandle(static_cast<HANDLE>(_mapping));
        _mapping = nullptr;
        return false;
    }
    _capacity = next;
    return true;
}

bool ProgressiveBuffer::append(std::span<const std::byte> data) {
    if (data.empty()) return true;
    if (!ensureCapacity(_size + static_cast<int64_t>(data.size()))) return false;
    std::memcpy(_view + _size, data.data(), data.size());
    _size += static_cast<int64_t>(data.size());
    return true;
}

std::size_t ProgressiveBuffer::readAt(int64_t offset, std::span<std::byte> destination) const {
    if (!_view || offset < 0 || offset >= _size || destination.empty()) return 0;
    const int64_t available = _size - offset;
    const std::size_t count = static_cast<std::size_t>(std::min<int64_t>(available, static_cast<int64_t>(destination.size())));
    std::memcpy(destination.data(), _view + offset, count);
    return count;
}

} // namespace ot::audio
