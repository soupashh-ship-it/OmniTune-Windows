#include "video/VideoByteStream.h"

#include "core/Http.h"
#include "core/Util.h"

#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#include <mfapi.h>
#include <mferror.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <optional>
#include <string_view>

namespace ot::video {

namespace {

using Microsoft::WRL::ComPtr;

constexpr int64_t kChunkBytes = 512LL * 1024;
constexpr GUID kReadResultIid = {0x4f7c8a21, 0x3b6e, 0x4d92, {0xa5, 0x17, 0x9c, 0x2e, 0x6b, 0x84, 0xd1, 0x0f}};

class ComScope {
public:
    explicit ComScope(DWORD flags = COINIT_MULTITHREADED) : hr_(::CoInitializeEx(nullptr, flags)) {}
    ~ComScope() {
        if (SUCCEEDED(hr_)) ::CoUninitialize();
    }

private:
    HRESULT hr_ = E_FAIL;
};

class ReadResult final : public IUnknown {
public:
    ReadResult(ULONG readBytes, HRESULT hr) : readBytes_(readBytes), hr_(hr) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == kReadResultIid) {
            *out = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    ULONG bytes() const { return readBytes_; }
    HRESULT status() const { return hr_; }

private:
    ~ReadResult() = default;
    std::atomic<ULONG> refs_{1};
    ULONG readBytes_ = 0;
    HRESULT hr_ = S_OK;
};

class VideoByteStreamImpl final : public IMFByteStream, public IMFAttributes {
public:
    VideoByteStreamImpl(std::shared_ptr<VideoRangeBuffer> buffer, std::shared_ptr<const ByteStreamView> view,
                        ComPtr<IMFAttributes> attrs)
        : buffer_(std::move(buffer)), view_(std::move(view)), attrs_(std::move(attrs)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFByteStream)) {
            *out = static_cast<IMFByteStream*>(this);
        } else if (iid == __uuidof(IMFAttributes)) {
            *out = static_cast<IMFAttributes*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetCapabilities(DWORD* caps) override {
        if (!caps) return E_POINTER;
        *caps = MFBYTESTREAM_IS_READABLE | MFBYTESTREAM_IS_SEEKABLE |
                (view_ || !buffer_->finished() ? MFBYTESTREAM_HAS_SLOW_SEEK : 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLength(QWORD* length) override {
        if (!length) return E_POINTER;
        const int64_t rawLen = buffer_->length();
        if (rawLen < 0) return MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
        if (view_) {
            const int64_t body = (std::max<int64_t>)(0, rawLen - view_->bodyOffset);
            *length = static_cast<QWORD>(view_->head.size() + static_cast<std::size_t>(body));
        } else {
            *length = static_cast<QWORD>(rawLen);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetLength(QWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCurrentPosition(QWORD* pos) override {
        if (!pos) return E_POINTER;
        std::lock_guard lock(posMutex_);
        *pos = position_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(QWORD pos) override {
        QWORD len = 0;
        if (SUCCEEDED(GetLength(&len)) && pos > len) pos = len;
        std::lock_guard lock(posMutex_);
        position_ = pos;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE IsEndOfStream(BOOL* eos) override {
        if (!eos) return E_POINTER;
        QWORD len = 0;
        if (FAILED(GetLength(&len))) {
            *eos = FALSE;
            return S_OK;
        }
        std::lock_guard lock(posMutex_);
        *eos = position_ >= len ? TRUE : FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Read(BYTE* pb, ULONG cb, ULONG* pcbRead) override {
        if (pcbRead) *pcbRead = 0;
        if (!pb && cb > 0) return E_POINTER;
        if (closed_) return MF_E_INVALIDREQUEST;
        if (cb == 0) return S_OK;
        {
            std::lock_guard lock(activeMutex_);
            if (closed_) return MF_E_INVALIDREQUEST;
            ++activeReads_;
        }
        struct ActiveReadGuard {
            VideoByteStreamImpl* self;
            ~ActiveReadGuard() { self->finishActiveRead(); }
        } guard{this};
        QWORD at = 0;
        {
            std::lock_guard lock(posMutex_);
            at = position_;
        }
        ULONG got = 0;
        const HRESULT hr = readAt(at, pb, cb, &got);
        if (SUCCEEDED(hr) && got > 0) {
            std::lock_guard lock(posMutex_);
            position_ += got;
        }
        if (pcbRead) *pcbRead = got;
        return hr;
    }

    HRESULT STDMETHODCALLTYPE BeginRead(BYTE* pb, ULONG cb, IMFAsyncCallback* cbFn, IUnknown* state) override {
        if (!pb && cb > 0) return E_POINTER;
        if (!cbFn) return E_POINTER;
        {
            std::lock_guard lock(activeMutex_);
            if (closed_) return MF_E_INVALIDREQUEST;
            ++activeReads_;
        }
        QWORD at = 0;
        {
            std::lock_guard lock(posMutex_);
            at = position_;
            QWORD len = 0;
            if (SUCCEEDED(GetLength(&len))) position_ = (std::min)(len, position_ + cb);
        }
        ComPtr<VideoByteStreamImpl> self(this);
        ComPtr<IMFAsyncCallback> callback(cbFn);
        ComPtr<IUnknown> callerState(state);
        ComPtr<IMFAsyncCallback> workItem;
        workItem.Attach(makeWorkItem([self, pb, cb, at, callback, callerState]() mutable {
            struct ActiveReadGuard {
                VideoByteStreamImpl* s;
                ~ActiveReadGuard() { s->finishActiveRead(); }
            } guard{self.Get()};
            ULONG got = 0;
            const HRESULT hr = self->closed_ ? E_ABORT : self->readAt(at, pb, cb, &got);
            ComPtr<ReadResult> res;
            res.Attach(new ReadResult(got, hr));
            ComPtr<IMFAsyncResult> async;
            if (SUCCEEDED(::MFCreateAsyncResult(res.Get(), callback.Get(), callerState.Get(), &async))) {
                ::MFInvokeCallback(async.Get());
            }
        }));
        const HRESULT hr = ::MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION, workItem.Get(), nullptr);
        if (FAILED(hr)) finishActiveRead();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE EndRead(IMFAsyncResult* async, ULONG* pcbRead) override {
        if (pcbRead) *pcbRead = 0;
        if (!async) return E_POINTER;
        ComPtr<IUnknown> obj;
        const HRESULT hr = async->GetObject(&obj);
        if (FAILED(hr) || !obj) return FAILED(hr) ? hr : E_FAIL;
        void* raw = nullptr;
        if (FAILED(obj->QueryInterface(kReadResultIid, &raw)) || !raw) return E_INVALIDARG;
        ComPtr<IUnknown> holder;
        holder.Attach(static_cast<IUnknown*>(raw));
        auto* res = static_cast<ReadResult*>(raw);
        if (pcbRead) *pcbRead = res->bytes();
        return res->status();
    }

    HRESULT STDMETHODCALLTYPE Write(const BYTE*, ULONG, ULONG* written) override {
        if (written) *written = 0;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE BeginWrite(const BYTE*, ULONG, IMFAsyncCallback*, IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EndWrite(IMFAsyncResult*, ULONG* written) override {
        if (written) *written = 0;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Seek(MFBYTESTREAM_SEEK_ORIGIN origin, LONGLONG offset, DWORD, QWORD* current) override {
        QWORD len = 0;
        GetLength(&len);
        const uint64_t ulen = static_cast<uint64_t>(len);
        std::lock_guard lock(posMutex_);
        uint64_t next = 0;
        if (origin == msoBegin) {
            next = offset <= 0 ? 0 : (std::min)(static_cast<uint64_t>(offset), ulen);
        } else {
            if (offset < 0) {
                const uint64_t dist = static_cast<uint64_t>(-(offset + 1)) + 1;
                next = dist > position_ ? 0 : position_ - dist;
            } else {
                const uint64_t dist = static_cast<uint64_t>(offset);
                next = dist > ulen - position_ ? ulen : position_ + dist;
            }
        }
        position_ = next;
        if (current) *current = position_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Flush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Close() override {
        closed_.store(true, std::memory_order_release);
        buffer_->interruptWaiters();
        std::unique_lock lock(activeMutex_);
        activeCv_.wait_for(lock, std::chrono::seconds(2), [&] { return activeReads_ == 0; });
        return S_OK;
    }

    // IMFAttributes forwarded to attrs_
    HRESULT STDMETHODCALLTYPE GetItem(REFGUID k, PROPVARIANT* v) override { return attrs_->GetItem(k, v); }
    HRESULT STDMETHODCALLTYPE GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { return attrs_->GetItemType(k, t); }
    HRESULT STDMETHODCALLTYPE CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* b) override { return attrs_->CompareItem(k, v, b); }
    HRESULT STDMETHODCALLTYPE Compare(IMFAttributes* t, MF_ATTRIBUTES_MATCH_TYPE m, BOOL* b) override { return attrs_->Compare(t, m, b); }
    HRESULT STDMETHODCALLTYPE GetUINT32(REFGUID k, UINT32* v) override { return attrs_->GetUINT32(k, v); }
    HRESULT STDMETHODCALLTYPE GetUINT64(REFGUID k, UINT64* v) override { return attrs_->GetUINT64(k, v); }
    HRESULT STDMETHODCALLTYPE GetDouble(REFGUID k, double* v) override { return attrs_->GetDouble(k, v); }
    HRESULT STDMETHODCALLTYPE GetGUID(REFGUID k, GUID* v) override { return attrs_->GetGUID(k, v); }
    HRESULT STDMETHODCALLTYPE GetStringLength(REFGUID k, UINT32* l) override { return attrs_->GetStringLength(k, l); }
    HRESULT STDMETHODCALLTYPE GetString(REFGUID k, LPWSTR v, UINT32 c, UINT32* l) override { return attrs_->GetString(k, v, c, l); }
    HRESULT STDMETHODCALLTYPE GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override { return attrs_->GetAllocatedString(k, v, l); }
    HRESULT STDMETHODCALLTYPE GetBlobSize(REFGUID k, UINT32* s) override { return attrs_->GetBlobSize(k, s); }
    HRESULT STDMETHODCALLTYPE GetBlob(REFGUID k, UINT8* b, UINT32 s, UINT32* l) override { return attrs_->GetBlob(k, b, s, l); }
    HRESULT STDMETHODCALLTYPE GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* l) override { return attrs_->GetAllocatedBlob(k, b, l); }
    HRESULT STDMETHODCALLTYPE GetUnknown(REFGUID k, REFIID r, LPVOID* p) override { return attrs_->GetUnknown(k, r, p); }
    HRESULT STDMETHODCALLTYPE SetItem(REFGUID k, REFPROPVARIANT v) override { return attrs_->SetItem(k, v); }
    HRESULT STDMETHODCALLTYPE DeleteItem(REFGUID k) override { return attrs_->DeleteItem(k); }
    HRESULT STDMETHODCALLTYPE DeleteAllItems() override { return attrs_->DeleteAllItems(); }
    HRESULT STDMETHODCALLTYPE SetUINT32(REFGUID k, UINT32 v) override { return attrs_->SetUINT32(k, v); }
    HRESULT STDMETHODCALLTYPE SetUINT64(REFGUID k, UINT64 v) override { return attrs_->SetUINT64(k, v); }
    HRESULT STDMETHODCALLTYPE SetDouble(REFGUID k, double v) override { return attrs_->SetDouble(k, v); }
    HRESULT STDMETHODCALLTYPE SetGUID(REFGUID k, REFGUID v) override { return attrs_->SetGUID(k, v); }
    HRESULT STDMETHODCALLTYPE SetString(REFGUID k, LPCWSTR v) override { return attrs_->SetString(k, v); }
    HRESULT STDMETHODCALLTYPE SetBlob(REFGUID k, const UINT8* b, UINT32 l) override { return attrs_->SetBlob(k, b, l); }
    HRESULT STDMETHODCALLTYPE SetUnknown(REFGUID k, IUnknown* u) override { return attrs_->SetUnknown(k, u); }
    HRESULT STDMETHODCALLTYPE LockStore() override { return attrs_->LockStore(); }
    HRESULT STDMETHODCALLTYPE UnlockStore() override { return attrs_->UnlockStore(); }
    HRESULT STDMETHODCALLTYPE GetCount(UINT32* c) override { return attrs_->GetCount(c); }
    HRESULT STDMETHODCALLTYPE GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return attrs_->GetItemByIndex(i, k, v); }
    HRESULT STDMETHODCALLTYPE CopyAllItems(IMFAttributes* d) override { return attrs_->CopyAllItems(d); }

private:
    ~VideoByteStreamImpl() = default;

    template <typename Fn>
    static IMFAsyncCallback* makeWorkItem(Fn&& fn) {
        class WorkCallback final : public IMFAsyncCallback {
        public:
            explicit WorkCallback(Fn&& f) : fn_(std::move(f)) {}
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
                if (!out) return E_POINTER;
                *out = nullptr;
                if (iid == __uuidof(IUnknown) || iid == __uuidof(IMFAsyncCallback)) {
                    *out = static_cast<IMFAsyncCallback*>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }
            ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
            ULONG STDMETHODCALLTYPE Release() override {
                const ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if (n == 0) delete this;
                return n;
            }
            HRESULT STDMETHODCALLTYPE GetParameters(DWORD*, DWORD*) override { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult*) override {
                fn_();
                return S_OK;
            }

        private:
            ~WorkCallback() = default;
            std::atomic<ULONG> refs_{1};
            Fn fn_;
        };
        return new WorkCallback(std::forward<Fn>(fn));
    }

    HRESULT readAt(QWORD offset, BYTE* dst, ULONG size, ULONG* got) {
        *got = 0;
        if (closed_) return MF_E_INVALIDREQUEST;
        if (!view_) {
            const int64_t len = buffer_->length();
            if (len < 0 || static_cast<int64_t>(offset) >= len) return S_OK;
            const std::size_t avail = static_cast<std::size_t>(
                (std::min<int64_t>)(static_cast<int64_t>(size), len - static_cast<int64_t>(offset)));
            const auto st = buffer_->read(static_cast<int64_t>(offset), dst, avail);
            if (st == VideoRangeBuffer::ReadStatus::Ok) {
                *got = static_cast<ULONG>(avail);
                return S_OK;
            }
            return st == VideoRangeBuffer::ReadStatus::Cancelled || st == VideoRangeBuffer::ReadStatus::Interrupted
                       ? E_ABORT
                       : MF_E_NET_READ;
        }

        const int64_t headBytes = static_cast<int64_t>(view_->head.size());
        const int64_t rawLen = buffer_->length();
        const int64_t totalLen = headBytes + (std::max<int64_t>)(0, rawLen - view_->bodyOffset);
        int64_t cur = static_cast<int64_t>(offset);
        if (cur >= totalLen) return S_OK;
        std::size_t rem = static_cast<std::size_t>((std::min<int64_t>)(static_cast<int64_t>(size), totalLen - cur));
        ULONG done = 0;
        if (cur < headBytes) {
            const std::size_t n = static_cast<std::size_t>((std::min<int64_t>)(static_cast<int64_t>(rem), headBytes - cur));
            std::memcpy(dst, view_->head.data() + cur, n);
            done += static_cast<ULONG>(n);
            rem -= n;
            cur += static_cast<int64_t>(n);
        }
        if (rem > 0) {
            const int64_t rawOff = (cur - headBytes) + view_->bodyOffset;
            const auto st = buffer_->read(rawOff, dst + done, rem);
            if (st != VideoRangeBuffer::ReadStatus::Ok) {
                *got = done;
                return st == VideoRangeBuffer::ReadStatus::Cancelled || st == VideoRangeBuffer::ReadStatus::Interrupted
                           ? E_ABORT
                           : MF_E_NET_READ;
            }
            done += static_cast<ULONG>(rem);
        }
        *got = done;
        return S_OK;
    }

    void finishActiveRead() {
        std::lock_guard lock(activeMutex_);
        if (activeReads_ > 0) --activeReads_;
        if (activeReads_ == 0) activeCv_.notify_all();
    }

    std::shared_ptr<VideoRangeBuffer> buffer_;
    std::shared_ptr<const ByteStreamView> view_;
    ComPtr<IMFAttributes> attrs_;
    std::mutex posMutex_;
    QWORD position_ = 0;
    std::mutex activeMutex_;
    std::condition_variable activeCv_;
    int activeReads_ = 0;
    std::atomic<bool> closed_{false};
    std::atomic<ULONG> refs_{1};
};

} // namespace

VideoRangeBuffer::VideoRangeBuffer(VideoSource source) : source_(std::move(source)) {}
VideoRangeBuffer::~VideoRangeBuffer() { release(); }

void VideoRangeBuffer::start() {
    if (started_.exchange(true, std::memory_order_acq_rel)) return;
    if (!source_.localPath.empty()) {
        std::lock_guard lock(mutex_);
        HANDLE h = ::CreateFileW(source_.localPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            error_ = "could not open local video file";
            failed_.store(true, std::memory_order_release);
            finished_.store(true, std::memory_order_release);
            cv_.notify_all();
            return;
        }
        LARGE_INTEGER sz{};
        if (!::GetFileSizeEx(h, &sz) || sz.QuadPart <= 0) {
            ::CloseHandle(h);
            error_ = "empty local video file";
            failed_.store(true, std::memory_order_release);
            finished_.store(true, std::memory_order_release);
            cv_.notify_all();
            return;
        }
        fileHandle_ = h;
        length_.store(sz.QuadPart, std::memory_order_release);
        downloaded_.store(sz.QuadPart, std::memory_order_release);
        spans_.push_back({0, sz.QuadPart});
        finished_.store(true, std::memory_order_release);
        cv_.notify_all();
        return;
    }
    thread_ = std::thread([this] { runHttp(); });
}

void VideoRangeBuffer::cancel() {
    cancelled_.store(true, std::memory_order_release);
    cv_.notify_all();
}

void VideoRangeBuffer::interruptWaiters() {
    {
        std::lock_guard lock(mutex_);
        interrupt_ = true;
    }
    cv_.notify_all();
}

void VideoRangeBuffer::release() {
    cancel();
    if (thread_.joinable()) thread_.join();
    std::lock_guard lock(mutex_);
    if (fileHandle_) {
        ::CloseHandle(static_cast<HANDLE>(fileHandle_));
        fileHandle_ = nullptr;
    }
}

int64_t VideoRangeBuffer::waitForLength() {
    std::unique_lock lock(mutex_);
    cv_.wait(lock, [&] {
        return length_.load(std::memory_order_acquire) >= 0 || failed_.load(std::memory_order_acquire) ||
               cancelled_.load(std::memory_order_acquire);
    });
    if (failed_.load(std::memory_order_acquire) || cancelled_.load(std::memory_order_acquire)) return -1;
    return length_.load(std::memory_order_acquire);
}

std::string VideoRangeBuffer::errorMessage() const {
    std::lock_guard lock(mutex_);
    return error_;
}

float VideoRangeBuffer::fraction() const {
    const int64_t total = length_.load(std::memory_order_acquire);
    if (total <= 0) return 0.0f;
    return std::clamp(static_cast<float>(downloaded_.load(std::memory_order_acquire)) / static_cast<float>(total), 0.0f, 1.0f);
}

bool VideoRangeBuffer::hasRangeLocked(int64_t start, int64_t end) const {
    if (end <= start) return true;
    for (const auto& s : spans_) {
        if (s.start <= start && s.end >= end) return true;
    }
    return false;
}

std::optional<int64_t> VideoRangeBuffer::missingInWindowLocked(int64_t start, int64_t end) const {
    if (start >= end) return std::nullopt;
    int64_t cursor = start;
    for (const auto& s : spans_) {
        if (s.end <= cursor) continue;
        if (s.start > cursor) return cursor < end ? std::optional<int64_t>(cursor) : std::nullopt;
        cursor = (std::max)(cursor, s.end);
        if (cursor >= end) return std::nullopt;
    }
    return cursor < end ? std::optional<int64_t>(cursor) : std::nullopt;
}

void VideoRangeBuffer::recordSpanLocked(int64_t start, int64_t end) {
    if (end <= start) return;
    int64_t added = 0;
    spans_.push_back({start, end});
    std::sort(spans_.begin(), spans_.end(), [](const Span& a, const Span& b) {
        return a.start != b.start ? a.start < b.start : a.end < b.end;
    });
    std::vector<Span> merged;
    merged.reserve(spans_.size());
    for (const auto& s : spans_) {
        if (merged.empty() || s.start > merged.back().end) merged.push_back(s);
        else merged.back().end = (std::max)(merged.back().end, s.end);
    }
    for (const auto& s : merged) added += (s.end - s.start);
    spans_ = std::move(merged);
    downloaded_.store(added, std::memory_order_release);
}

bool VideoRangeBuffer::writeTempAtLocked(int64_t offset, const void* data, std::size_t size) {
    if (size == 0) return true;
    if (!fileHandle_) {
        std::error_code ec;
        const auto dir = std::filesystem::temp_directory_path(ec);
        if (ec || dir.empty()) return false;
        HANDLE h = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 8 && h == INVALID_HANDLE_VALUE; ++attempt) {
            uint8_t rnd[16]{};
            if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
                return false;
            }
            static constexpr wchar_t kHex[] = L"0123456789abcdef";
            std::wstring name = L"omnitune-video-";
            for (uint8_t b : rnd) {
                name.push_back(kHex[b >> 4]);
                name.push_back(kHex[b & 0x0F]);
            }
            name += L".tmp";
            tempPath_ = dir / name;
            h = ::CreateFileW(tempPath_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_NEW,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_RANDOM_ACCESS, nullptr);
            if (h == INVALID_HANDLE_VALUE && ::GetLastError() != ERROR_FILE_EXISTS) return false;
        }
        if (h == INVALID_HANDLE_VALUE) return false;
        fileHandle_ = h;
    }
    LARGE_INTEGER li{};
    li.QuadPart = offset;
    if (!::SetFilePointerEx(static_cast<HANDLE>(fileHandle_), li, nullptr, FILE_BEGIN)) return false;
    const auto* bytes = static_cast<const uint8_t*>(data);
    std::size_t left = size;
    while (left > 0) {
        const DWORD chunk = static_cast<DWORD>((std::min<std::size_t>)(left, 1U << 20));
        DWORD written = 0;
        if (!::WriteFile(static_cast<HANDLE>(fileHandle_), bytes, chunk, &written, nullptr) || written == 0)
            return false;
        bytes += written;
        left -= written;
    }
    return true;
}

bool VideoRangeBuffer::readBackingAtLocked(int64_t offset, void* dst, std::size_t size) {
    if (size == 0) return true;
    if (!fileHandle_) return false;
    LARGE_INTEGER li{};
    li.QuadPart = offset;
    if (!::SetFilePointerEx(static_cast<HANDLE>(fileHandle_), li, nullptr, FILE_BEGIN)) return false;
    auto* out = static_cast<uint8_t*>(dst);
    std::size_t left = size;
    while (left > 0) {
        const DWORD chunk = static_cast<DWORD>((std::min<std::size_t>)(left, 1U << 20));
        DWORD readBytes = 0;
        if (!::ReadFile(static_cast<HANDLE>(fileHandle_), out, chunk, &readBytes, nullptr) || readBytes == 0)
            return false;
        out += readBytes;
        left -= readBytes;
    }
    return true;
}

VideoRangeBuffer::ReadStatus VideoRangeBuffer::read(int64_t offset, void* dst, std::size_t size) {
    if (size == 0) return ReadStatus::Ok;
    std::unique_lock lock(mutex_);
    if (cancelled_.load(std::memory_order_acquire)) return ReadStatus::Cancelled;
    if (failed_.load(std::memory_order_acquire)) return ReadStatus::Failed;
    const int64_t total = length_.load(std::memory_order_acquire);
    if (total < 0 || offset < 0 || offset >= total) return ReadStatus::Failed;
    const uint64_t maxAvail = static_cast<uint64_t>(total - offset);
    const std::size_t need = static_cast<std::size_t>((std::min<uint64_t>)(static_cast<uint64_t>(size), maxAvail));
    const int64_t end = offset + static_cast<int64_t>(need);

    lastReadEnd_ = end;
    desiredOffset_ = offset;
    cv_.notify_all();

    for (;;) {
        if (cancelled_.load(std::memory_order_acquire)) return ReadStatus::Cancelled;
        if (failed_.load(std::memory_order_acquire)) return ReadStatus::Failed;
        if (interrupt_) return ReadStatus::Interrupted;
        if (hasRangeLocked(offset, end)) break;
        desiredOffset_ = offset;
        cv_.notify_all();
        cv_.wait(lock);
    }

    if (!readBackingAtLocked(offset, dst, need)) {
        error_ = "backing read failed";
        failed_.store(true, std::memory_order_release);
        cv_.notify_all();
        return ReadStatus::Failed;
    }
    lastReadEnd_ = end;
    cv_.notify_all();
    return ReadStatus::Ok;
}

void VideoRangeBuffer::runHttp() {
    ComScope com;
    int64_t knownLength = source_.contentLength > 0 ? source_.contentLength : -1;
    if (knownLength > 0) {
        length_.store(knownLength, std::memory_order_release);
        cv_.notify_all();
    }

    int transientRetries = 0;
    while (!cancelled_.load(std::memory_order_acquire)) {
        int64_t fetchStart = -1;
        int64_t fetchEnd = -1;
        {
            std::unique_lock lock(mutex_);
            const int64_t total = length_.load(std::memory_order_acquire);
            if (total > 0 && downloaded_.load(std::memory_order_acquire) >= total) {
                finished_.store(true, std::memory_order_release);
                cv_.notify_all();
                return;
            }
            if (desiredOffset_ >= 0 && total > 0 && desiredOffset_ < total) {
                if (const auto miss = missingInWindowLocked(desiredOffset_, (std::min)(total, desiredOffset_ + kChunkBytes))) {
                    fetchStart = *miss;
                } else {
                    desiredOffset_ = -1;
                }
            }
            if (fetchStart < 0 && total > 0) {
                const int64_t windowEnd =
                    source_.readAheadBytes > 0 ? (std::min)(total, lastReadEnd_ + source_.readAheadBytes) : total;
                if (const auto miss = missingInWindowLocked(lastReadEnd_, windowEnd)) {
                    fetchStart = *miss;
                } else if (source_.readAheadBytes <= 0) {
                    if (const auto tailMiss = missingInWindowLocked(0, total)) fetchStart = *tailMiss;
                }
            } else if (fetchStart < 0 && total < 0) {
                fetchStart = 0;
            }

            if (fetchStart < 0) {
                cv_.wait(lock, [&] {
                    if (cancelled_.load(std::memory_order_acquire)) return true;
                    if (desiredOffset_ >= 0) return true;
                    const int64_t t = length_.load(std::memory_order_acquire);
                    if (t > 0 && source_.readAheadBytes > 0) {
                        const int64_t wEnd = (std::min)(t, lastReadEnd_ + source_.readAheadBytes);
                        if (missingInWindowLocked(lastReadEnd_, wEnd).has_value()) return true;
                    }
                    return false;
                });
                continue;
            }
            fetchEnd = total > 0 ? (std::min)(total - 1, fetchStart + kChunkBytes - 1) : (fetchStart + kChunkBytes - 1);
        }

        int64_t cursor = fetchStart;
        int httpStatus = 0;
        std::string err;
        const std::string rangeHeader =
            "bytes=" + std::to_string(fetchStart) + "-" + std::to_string(fetchEnd);
        const bool ok = ot::core::HttpClient::get().stream(
            source_.url, {{"Range", rangeHeader}},
            [&](const ot::core::HttpStreamInfo& info) {
                httpStatus = info.status;
                if (info.status != 200 && info.status != 206) return false;
                if (info.status == 200 && fetchStart != 0) return false;
                int64_t discoveredLen = -1;
                if (info.contentRangeTotal > 0) discoveredLen = info.contentRangeTotal;
                else if (info.status == 200 && info.contentLength > 0) discoveredLen = info.contentLength;
                if (discoveredLen > 0 && length_.load(std::memory_order_acquire) <= 0) {
                    length_.store(discoveredLen, std::memory_order_release);
                    cv_.notify_all();
                }
                return true;
            },
            [&](std::span<const uint8_t> chunk) {
                if (cancelled_.load(std::memory_order_acquire)) return false;
                if (chunk.empty()) return true;
                constexpr auto kMaxInt64 = (std::numeric_limits<int64_t>::max)();
                if (chunk.size() > static_cast<std::size_t>(kMaxInt64) ||
                    cursor > kMaxInt64 - static_cast<int64_t>(chunk.size())) {
                    std::lock_guard lock(mutex_);
                    error_ = "video stream offset overflow";
                    failed_.store(true, std::memory_order_release);
                    cv_.notify_all();
                    return false;
                }
                std::lock_guard lock(mutex_);
                if (!writeTempAtLocked(cursor, chunk.data(), chunk.size())) {
                    error_ = "temporary file write failed";
                    failed_.store(true, std::memory_order_release);
                    cv_.notify_all();
                    return false;
                }
                const int64_t next = cursor + static_cast<int64_t>(chunk.size());
                recordSpanLocked(cursor, next);
                cursor = next;
                cv_.notify_all();
                if (desiredOffset_ >= 0 && (desiredOffset_ < fetchStart || desiredOffset_ > cursor + kChunkBytes)) {
                    return false; // jump promptly to the seek target
                }
                return true;
            },
            [&] { return cancelled_.load(std::memory_order_acquire); }, &err);

        if (cancelled_.load(std::memory_order_acquire)) break;
        if (failed_.load(std::memory_order_acquire)) break;
        if (cursor > fetchStart) {
            transientRetries = 0;
            continue;
        }
        if (!ok) {
            if (httpStatus == 403 || httpStatus == 404 || httpStatus == 410) {
                expired_.store(true, std::memory_order_release);
                std::lock_guard lock(mutex_);
                error_ = "HTTP " + std::to_string(httpStatus);
                failed_.store(true, std::memory_order_release);
                cv_.notify_all();
                return;
            }
            if (++transientRetries >= 3) {
                std::lock_guard lock(mutex_);
                error_ = err.empty() ? "video HTTP range read failed" : err;
                failed_.store(true, std::memory_order_release);
                cv_.notify_all();
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150 * transientRetries));
        }
    }
}

HRESULT createVideoByteStream(std::shared_ptr<VideoRangeBuffer> buffer, const std::string& mimeType,
                              IMFByteStream** out, std::shared_ptr<const ByteStreamView> view) {
    if (!out || !buffer) return E_INVALIDARG;
    *out = nullptr;
    ComPtr<IMFAttributes> attrs;
    const HRESULT hr = ::MFCreateAttributes(&attrs, 2);
    if (FAILED(hr)) return hr;
    if (!mimeType.empty()) {
        const auto semi = mimeType.find(';');
        const std::string_view shortMime = std::string_view(mimeType).substr(0, semi);
        attrs->SetString(MF_BYTESTREAM_CONTENT_TYPE, ot::core::toWide(shortMime).c_str());
    }
    *out = new VideoByteStreamImpl(std::move(buffer), std::move(view), std::move(attrs));
    return S_OK;
}

} // namespace ot::video
