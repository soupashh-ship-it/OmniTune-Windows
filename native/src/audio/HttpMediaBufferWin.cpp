#include "audio/HttpMediaBuffer.h"

#include "core/Http.h"
#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <memory>

namespace ot::audio {

namespace {

constexpr int64_t kChunk = 1 << 20;
constexpr DWORD kPiece = 64 * 1024;

constexpr wchar_t kUserAgent[] =
    L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 "
    L"Safari/537.36 OmniTune/0.2.1";

struct RequestContext {
    std::atomic<LONG> refs{1};
    HANDLE done = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<DWORD> bytes{0};
    std::atomic<DWORD> error{0};
    RequestContext() = default;
    RequestContext(const RequestContext&) = delete;
    RequestContext& operator=(const RequestContext&) = delete;
    void addRef() noexcept { refs.fetch_add(1, std::memory_order_relaxed); }
    void release() noexcept {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
    }
private:
    ~RequestContext() {
        if (done) ::CloseHandle(done);
        if (closed) ::CloseHandle(closed);
    }
};

void CALLBACK onWinHttpStatus(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length) {
    auto* ctx = reinterpret_cast<RequestContext*>(context);
    if (!ctx) return;
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        ctx->error.store(0, std::memory_order_relaxed);
        if (ctx->done) ::SetEvent(ctx->done);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        ctx->bytes.store(length, std::memory_order_relaxed);
        ctx->error.store(0, std::memory_order_relaxed);
        if (ctx->done) ::SetEvent(ctx->done);
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: {
        const auto* r = static_cast<const WINHTTP_ASYNC_RESULT*>(info);
        ctx->error.store((r && r->dwError) ? r->dwError : ERROR_WINHTTP_INTERNAL_ERROR, std::memory_order_relaxed);
        if (ctx->done) ::SetEvent(ctx->done);
        break;
    }
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        if (ctx->closed) ::SetEvent(ctx->closed);
        ctx->release();
        break;
    default:
        break;
    }
}

struct InternetHandle {
    HINTERNET h = nullptr;
    InternetHandle() = default;
    explicit InternetHandle(HINTERNET v) : h(v) {}
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
    ~InternetHandle() {
        if (h) ::WinHttpCloseHandle(h);
    }
};

std::string winHttpError(const char* what, DWORD code) {
    return std::string(what) + " failed (WinHTTP error " + std::to_string(code) + ")";
}

std::wstring withRangeParam(const std::wstring& pathQuery, int64_t first, int64_t last) {
    const auto q = pathQuery.find(L'?');
    std::wstring out = q == std::wstring::npos ? pathQuery + L"?" : pathQuery.substr(0, q + 1);
    bool any = false;
    if (q != std::wstring::npos) {
        size_t pos = q + 1;
        while (pos <= pathQuery.size()) {
            size_t amp = pathQuery.find(L'&', pos);
            if (amp == std::wstring::npos) amp = pathQuery.size();
            const std::wstring param = pathQuery.substr(pos, amp - pos);
            if (!param.empty() && param.rfind(L"range=", 0) != 0) {
                if (any) out.push_back(L'&');
                out += param;
                any = true;
            }
            pos = amp + 1;
        }
    }
    if (any) out.push_back(L'&');
    out += L"range=" + std::to_wstring(first) + L"-" + std::to_wstring(last);
    return out;
}

bool guardedCopy(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

std::wstring temporaryPath() {
    static std::atomic<uint32_t> counter{0};
    wchar_t dir[MAX_PATH + 1] = {};
    const DWORD n = ::GetTempPathW(MAX_PATH, dir);
    if (n == 0 || n > MAX_PATH) return {};
    return std::wstring(dir) + L"OmniTune-stream-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
           std::to_wstring(counter.fetch_add(1)) + L".tmp";
}

std::wstring queryHeader(HINTERNET req, DWORD info) {
    DWORD size = 0;
    ::WinHttpQueryHeaders(req, info, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size,
                          WINHTTP_NO_HEADER_INDEX);
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return {};
    std::wstring value(size / sizeof(wchar_t), L'\0');
    if (!::WinHttpQueryHeaders(req, info, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &size, WINHTTP_NO_HEADER_INDEX))
        return {};
    value.resize(size / sizeof(wchar_t));
    return value;
}

} // namespace

struct HttpMediaBuffer::HttpState {
    InternetHandle session;
    InternetHandle connection;
    std::wstring pathQuery;
    bool secure = false;
    bool googlevideo = false;
    uint64_t proxyGeneration = 0;
    bool stale() const { return proxyGeneration != ot::core::HttpClient::get().proxyGeneration(); }
};

bool HttpMediaBuffer::stale(const HttpState& http) { return http.stale(); }

bool HttpMediaBuffer::copyMapped(void* dst, const uint8_t* src, size_t n) { return guardedCopy(dst, src, n); }

std::shared_ptr<HttpMediaBuffer::HttpState> HttpMediaBuffer::connect() {
    const auto check = ot::core::PublicHostGuard::validateUrl(_url);
    if (!check.allowed) {
        fail("blocked URL: " + check.reason, true);
        return nullptr;
    }
    const std::wstring wideUrl = ot::core::toWide(_url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &parts)) {
        fail("invalid URL", true);
        return nullptr;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const INTERNET_PORT port = parts.nPort;

    auto http = std::make_shared<HttpState>();
    http->pathQuery.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.lpszExtraInfo) http->pathQuery.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (http->pathQuery.empty()) http->pathQuery = L"/";
    http->secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    http->googlevideo = host.find(L"googlevideo.com") != std::wstring::npos;
    const wchar_t* agent = _userAgent.empty() ? kUserAgent : _userAgent.c_str();
    unsigned long long gen = 0;
    http->session.h = static_cast<HINTERNET>(
        ot::core::HttpClient::get().openWinHttpSession(agent, WINHTTP_FLAG_ASYNC, &gen));
    http->proxyGeneration = gen;
    if (!http->session.h) {
        fail(winHttpError("WinHttpOpen", ::GetLastError()), false);
        return nullptr;
    }
    DWORD http2 = WINHTTP_PROTOCOL_FLAG_HTTP2;
    ::WinHttpSetOption(http->session.h, WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &http2, sizeof http2);
    ::WinHttpSetTimeouts(http->session.h, 10000, 10000, 10000, 15000);
    if (::WinHttpSetStatusCallback(http->session.h, onWinHttpStatus,
                                   WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
                                   0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        fail(winHttpError("WinHttpSetStatusCallback", ::GetLastError()), false);
        return nullptr;
    }
    http->connection.h = ::WinHttpConnect(http->session.h, host.c_str(), port, 0);
    if (!http->connection.h) {
        fail(winHttpError("WinHttpConnect", ::GetLastError()), false);
        return nullptr;
    }
    return http;
}

void HttpMediaBuffer::unmap() {
    if (_mapped && _data) ::UnmapViewOfFile(_data);
    if (_mapping) ::CloseHandle(static_cast<HANDLE>(_mapping));
    if (_file) ::CloseHandle(static_cast<HANDLE>(_file));
    _mapping = _file = nullptr;
    _mapped = false;
}

bool HttpMediaBuffer::mapTemporary(int64_t length) {
    const std::wstring path = temporaryPath();
    if (path.empty()) return false;
    HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    size.QuadPart = length;
    HANDLE mapping = nullptr;
    void* view = nullptr;
    if (::SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && ::SetEndOfFile(file)) {
        mapping = ::CreateFileMappingW(file, nullptr, PAGE_READWRITE, size.HighPart, size.LowPart, nullptr);
        if (mapping) view = ::MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, static_cast<SIZE_T>(length));
    }
    if (!view) {
        if (mapping) ::CloseHandle(mapping);
        ::CloseHandle(file);
        return false;
    }
    std::lock_guard lock(_mutex);
    _file = file;
    _mapping = mapping;
    _data = static_cast<uint8_t*>(view);
    _mapped = true;
    _allocated = length;
    _length.store(length, std::memory_order_release);
    if (_memCounter) {
        _memCounter->fetch_add(length);
        _counted = true;
    }
    _cv.notify_all();
    return true;
}

bool HttpMediaBuffer::mapLocal(void* file, int64_t length) {
    if (length <= 0) return false;
    HANDLE mapping = ::CreateFileMappingW(static_cast<HANDLE>(file), nullptr, PAGE_READONLY, 0, 0, nullptr);
    void* view = mapping ? ::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (!view) {
        if (mapping) ::CloseHandle(mapping);
        return false;
    }
    std::lock_guard lock(_mutex);
    _file = file;
    _mapping = mapping;
    _data = static_cast<uint8_t*>(view);
    _mapped = true;
    _allocated = length;
    _length.store(length, std::memory_order_release);
    addRangeLocked(0, length);
    _downloaded.store(length);
    _cv.notify_all();
    return true;
}

void HttpMediaBuffer::runLocal() {
    HANDLE file = ::CreateFileW(_localPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        fail("cannot open " + ot::core::toUtf8(_localPath), false);
        return;
    }
    LARGE_INTEGER size{};
    ::GetFileSizeEx(file, &size);
    if (mapLocal(file, size.QuadPart)) return;
    if (allocate(size.QuadPart)) {
        int64_t pos = 0;
        while (pos < size.QuadPart && !_cancelled.load()) {
            const DWORD want = static_cast<DWORD>(std::min<int64_t>(kChunk, size.QuadPart - pos));
            DWORD got = 0;
            if (!::ReadFile(file, _data + pos, want, &got, nullptr) || got == 0) {
                fail("read error: " + ot::core::toUtf8(_localPath), false);
                break;
            }
            {
                std::lock_guard lock(_mutex);
                addRangeLocked(pos, pos + got);
            }
            pos += got;
            _downloaded.store(pos);
            _cv.notify_all();
        }
    }
    ::CloseHandle(file);
}

int HttpMediaBuffer::waitOp(void* doneEvent, bool side) {
    HANDLE handles[2] = {static_cast<HANDLE>(doneEvent), static_cast<HANDLE>(side ? _cancelEvent : _attention)};
    for (;;) {
        const DWORD w = ::WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) return 0;
        if (_cancelled.load()) return 1;
        if (side) continue;
        std::lock_guard lock(_mutex);
        if (_restart) return 2;
    }
}

HttpMediaBuffer::Fetch HttpMediaBuffer::fetch(HttpState& http, int64_t start, int64_t end, bool side, int64_t& got,
                                              std::string& error) {
    got = 0;
    if (http.stale()) return Fetch::Restart;
    const bool probe = end < 0;
    const bool useParam = http.googlevideo && !probe;
    const std::wstring path = useParam ? withRangeParam(http.pathQuery, start, end - 1) : http.pathQuery;
    std::wstring headers;
    if (!useParam) {
        const int64_t last = probe ? start + kChunk - 1 : end - 1;
        headers = L"Range: bytes=" + std::to_wstring(start) + L"-" + std::to_wstring(last) + L"\r\n";
    }

    auto* ctx = new RequestContext();
    if (!ctx->done || !ctx->closed) {
        ctx->release();
        error = "CreateEventW failed for HTTP stream";
        return Fetch::Retry;
    }
    HINTERNET req = ::WinHttpOpenRequest(http.connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, http.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!req) {
        ctx->release();
        error = winHttpError("WinHttpOpenRequest", ::GetLastError());
        return Fetch::Retry;
    }
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!::WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof redirectPolicy)) {
        error = "could not disable automatic HTTP redirects";
        ::WinHttpCloseHandle(req);
        ctx->release();
        return Fetch::Fatal;
    }
    ot::core::HttpClient::get().applyProxyCredentials(req);
    auto ctxValue = reinterpret_cast<DWORD_PTR>(ctx);
    ctx->addRef(); // Owned by WinHTTP until WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING.
    if (!::WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &ctxValue, sizeof ctxValue)) {
        error = winHttpError("WinHttpSetOption", ::GetLastError());
        ctx->release(); // callback ref not attached
        ::WinHttpCloseHandle(req);
        ctx->release(); // caller ref
        return Fetch::Retry;
    }
    bool reqClosed = false;
    auto closeReq = [&] {
        if (reqClosed) return;
        reqClosed = true;
        ::WinHttpCloseHandle(req);
        ::WaitForSingleObject(ctx->closed, 10000);
        ctx->release(); // Safe even if HANDLE_CLOSING arrives after the 10s timeout.
    };
    auto finishWait = [&](const char* what) -> Fetch {
        switch (waitOp(ctx->done, side)) {
        case 1:
            closeReq();
            return Fetch::Cancelled;
        case 2:
            closeReq();
            return Fetch::Restart;
        default:
            break;
        }
        const DWORD err = ctx->error.load(std::memory_order_relaxed);
        if (err) {
            error = winHttpError(what, err);
            closeReq();
            return Fetch::Retry;
        }
        return Fetch::Ok;
    };

    if (!::WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                              headers.empty() ? 0 : static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0,
                              ctxValue)) {
        error = winHttpError("WinHttpSendRequest", ::GetLastError());
        closeReq();
        return Fetch::Retry;
    }
    if (auto r = finishWait("send"); r != Fetch::Ok) return r;
    if (!::WinHttpReceiveResponse(req, nullptr)) {
        error = winHttpError("WinHttpReceiveResponse", ::GetLastError());
        closeReq();
        return Fetch::Retry;
    }
    if (auto r = finishWait("receive"); r != Fetch::Ok) return r;

    DWORD status = 0, statusSize = sizeof status;
    ::WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                          &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (status == 403 || status == 404 || status == 410) {
        error = std::format("HTTP {} (stream URL expired or refused)", status);
        _expired.store(true);
        closeReq();
        return Fetch::Fatal;
    }
    if (status != 200 && status != 206) {
        error = std::format("HTTP {}", status);
        closeReq();
        return status == 416 ? Fetch::Fatal : Fetch::Retry;
    }
    const bool wholeBody = status == 200 && !useParam;
    if (wholeBody && start > 0) {
        error = "server does not support range requests";
        closeReq();
        return Fetch::Fatal;
    }
    if (_allocated <= 0) {
        int64_t total = -1;
        const std::wstring range = queryHeader(req, WINHTTP_QUERY_CONTENT_RANGE);
        if (const auto slash = range.rfind(L'/'); status == 206 && slash != std::wstring::npos)
            total = _wtoi64(range.c_str() + slash + 1);
        if (total <= 0) total = _wtoi64(queryHeader(req, WINHTTP_QUERY_CONTENT_LENGTH).c_str());
        if (total <= 0) {
            error = "unknown content length";
            closeReq();
            return Fetch::Fatal;
        }
        if (!allocate(total)) {
            closeReq();
            return Fetch::Cancelled;
        }
    }
    const int64_t limit = wholeBody ? _allocated : std::min(probe ? start + kChunk : end, _allocated);

    Fetch result = Fetch::Ok;
    int64_t pos = start;
    for (;;) {
        int64_t stop = 0;
        if (http.stale()) {
            result = Fetch::Restart;
            break;
        }
        {
            std::lock_guard lock(_mutex);
            if (!side && _restart) {
                result = Fetch::Restart;
                break;
            }
            stop = std::min(limit, nextRangeStartLocked(pos));
        }
        if (pos >= stop) break;
        const DWORD want = static_cast<DWORD>(std::min<int64_t>(kPiece, stop - pos));
        ctx->bytes.store(0, std::memory_order_relaxed);
        if (!::WinHttpReadData(req, _data + pos, want, nullptr)) {
            error = winHttpError("WinHttpReadData", ::GetLastError());
            result = Fetch::Retry;
            break;
        }
        if (auto r = finishWait("read"); r != Fetch::Ok) return r;
        const DWORD bytesRead = ctx->bytes.load(std::memory_order_relaxed);
        if (bytesRead == 0) {
            if (pos < stop) {
                error = "connection closed early";
                result = Fetch::Retry;
            }
            break;
        }
        {
            std::lock_guard lock(_mutex);
            addRangeLocked(pos, pos + bytesRead);
            if (!side) _reqPos = pos + bytesRead;
        }
        pos += bytesRead;
        got += bytesRead;
        _downloaded.fetch_add(bytesRead);
        _cv.notify_all();
        if (_cancelled.load()) {
            result = Fetch::Cancelled;
            break;
        }
    }
    closeReq();
    return result;
}

} // namespace ot::audio
