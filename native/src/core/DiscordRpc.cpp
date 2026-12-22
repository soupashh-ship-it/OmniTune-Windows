#include "core/DiscordRpc.h"

#include "core/PrivateSession.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace ot::core {

namespace {
using Json = nlohmann::json;
}

bool isValidDiscordAppId(std::string_view appId) {
    if (appId.size() < 17 || appId.size() > 20) return false;
    for (unsigned char c : appId) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

std::vector<uint8_t> encodeDiscordIpcFrame(DiscordIpcOp op, std::string_view jsonPayload) {
    const uint32_t opVal = static_cast<uint32_t>(op);
    const uint32_t lenVal = static_cast<uint32_t>(jsonPayload.size());
    std::vector<uint8_t> out(8 + jsonPayload.size());
    std::memcpy(out.data(), &opVal, 4);
    std::memcpy(out.data() + 4, &lenVal, 4);
    if (!jsonPayload.empty()) {
        std::memcpy(out.data() + 8, jsonPayload.data(), jsonPayload.size());
    }
    return out;
}

std::optional<std::pair<DiscordIpcOp, std::string>> decodeDiscordIpcFrame(std::span<const uint8_t> bytes) {
    if (bytes.size() < 8) return std::nullopt;
    uint32_t opVal = 0, lenVal = 0;
    std::memcpy(&opVal, bytes.data(), 4);
    std::memcpy(&lenVal, bytes.data() + 4, 4);
    if (lenVal > 1024 * 1024 || bytes.size() < 8 + static_cast<std::size_t>(lenVal)) return std::nullopt;
    std::string payload(reinterpret_cast<const char*>(bytes.data() + 8), lenVal);
    return std::make_pair(static_cast<DiscordIpcOp>(opVal), std::move(payload));
}

std::string buildDiscordSetActivityJson(const DiscordPresence& presence,
                                        uint32_t pid,
                                        std::string_view nonce) {
    Json activity = {
        {"type", 2}, // Listening
        {"details", presence.title.empty() ? "OmniTune" : presence.title},
        {"state", presence.artist.empty() ? "Listening on OmniTune" : ("by " + presence.artist)},
        {"assets", {
            {"large_text", presence.album.empty() ? "OmniTune" : presence.album},
            {"small_text", presence.playing ? "Playing" : "Paused"},
        }},
    };
    if (presence.playing && presence.durationMs > 0) {
        const int64_t nowSec = presence.nowUnixSec > 0 ? presence.nowUnixSec : (nowUnixMs() / 1000);
        const int64_t startSec = nowSec - (presence.positionMs / 1000);
        const int64_t endSec = startSec + (presence.durationMs / 1000);
        activity["timestamps"] = {{"start", startSec}, {"end", endSec}};
    }
    Json root = {
        {"cmd", "SET_ACTIVITY"},
        {"args", {{"pid", pid}, {"activity", activity}}},
        {"nonce", std::string(nonce)},
    };
    return root.dump();
}

std::string buildDiscordClearActivityJson(uint32_t pid, std::string_view nonce) {
    Json root = {
        {"cmd", "SET_ACTIVITY"},
        {"args", {{"pid", pid}, {"activity", nullptr}}},
        {"nonce", std::string(nonce)},
    };
    return root.dump();
}

DiscordRpcClient::~DiscordRpcClient() {
    disconnect();
}

void DiscordRpcClient::setEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(_mutex);
    _enabled = enabled;
    if (!_enabled && _pipe) {
        const std::string clearJson = buildDiscordClearActivityJson(::GetCurrentProcessId(), std::to_string(_nonce++));
        writeFrameLocked(DiscordIpcOp::Frame, clearJson);
        ::CloseHandle(static_cast<HANDLE>(_pipe));
        _pipe = nullptr;
    }
}

bool DiscordRpcClient::setAppId(std::string_view appId) {
    if (!appId.empty() && !isValidDiscordAppId(appId)) return false;
    std::lock_guard<std::mutex> lock(_mutex);
    if (_appId != appId) {
        _appId = std::string(appId);
        if (_pipe) {
            ::CloseHandle(static_cast<HANDLE>(_pipe));
            _pipe = nullptr;
        }
    }
    return true;
}

bool DiscordRpcClient::enabled() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _enabled;
}

std::string DiscordRpcClient::appId() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _appId;
}

bool DiscordRpcClient::ensureConnectedLocked() {
    if (_pipe) return true;
    if (!isValidDiscordAppId(_appId)) return false;
    for (int i = 0; i < 10; ++i) {
        const std::wstring pipeName = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
        HANDLE h = ::CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                 OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            _pipe = h;
            const Json hs = {{"v", 1}, {"client_id", _appId}};
            if (!writeFrameLocked(DiscordIpcOp::Handshake, hs.dump())) {
                // writeFrameLocked() already closed and cleared _pipe on failure.
                continue;
            }
            return true;
        }
    }
    return false;
}

bool DiscordRpcClient::writeFrameLocked(DiscordIpcOp op, std::string_view payload) {
    if (!_pipe) return false;
    const auto frame = encodeDiscordIpcFrame(op, payload);
    HANDLE pipe = static_cast<HANDLE>(_pipe);
    HANDLE event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event) {
        ::CloseHandle(pipe);
        _pipe = nullptr;
        return false;
    }
    OVERLAPPED ov{};
    ov.hEvent = event;
    DWORD written = 0;
    BOOL ok = ::WriteFile(pipe, frame.data(), static_cast<DWORD>(frame.size()), &written, &ov);
    if (!ok) {
        if (::GetLastError() == ERROR_IO_PENDING) {
            if (::WaitForSingleObject(event, 250) == WAIT_OBJECT_0) {
                ok = ::GetOverlappedResult(pipe, &ov, &written, FALSE);
            } else {
                ::CancelIoEx(pipe, &ov);
                DWORD dummy = 0;
                (void)::GetOverlappedResult(pipe, &ov, &dummy, TRUE);
                ok = FALSE;
            }
        }
    }
    ::CloseHandle(event);
    if (!ok || written != frame.size()) {
        ::CloseHandle(pipe);
        _pipe = nullptr;
        return false;
    }
    drainPipeLocked();
    return true;
}

void DiscordRpcClient::drainPipeLocked() {
    if (!_pipe) return;
    HANDLE pipe = static_cast<HANDLE>(_pipe);
    std::array<char, 4096> buf{};
    size_t drained = 0;
    constexpr size_t kMaxDrainBytes = 64 * 1024;
    while (drained < kMaxDrainBytes) {
        DWORD avail = 0;
        if (!::PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
        const DWORD want = static_cast<DWORD>(
            (std::min<size_t>)(buf.size(), (std::min<size_t>)(avail, kMaxDrainBytes - drained)));
        HANDLE ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ev) break;
        OVERLAPPED ov{};
        ov.hEvent = ev;
        DWORD got = 0;
        BOOL ok = ::ReadFile(pipe, buf.data(), want, &got, &ov);
        if (!ok && ::GetLastError() == ERROR_IO_PENDING) {
            if (::WaitForSingleObject(ev, 50) == WAIT_OBJECT_0) {
                ok = ::GetOverlappedResult(pipe, &ov, &got, FALSE);
            } else {
                ::CancelIoEx(pipe, &ov);
                DWORD dummy = 0;
                (void)::GetOverlappedResult(pipe, &ov, &dummy, TRUE);
                ok = FALSE;
            }
        }
        ::CloseHandle(ev);
        if (!ok || got == 0) break;
        drained += got;
    }
}

bool DiscordRpcClient::updatePresence(const DiscordPresence& presence, bool privateSessionActive) {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_enabled || privateSessionActive || privsession::active()) {
        if (_pipe) {
            const std::string clearJson = buildDiscordClearActivityJson(::GetCurrentProcessId(), std::to_string(_nonce++));
            writeFrameLocked(DiscordIpcOp::Frame, clearJson);
        }
        return true;
    }
    if (!ensureConnectedLocked()) return false;
    const std::string payload = buildDiscordSetActivityJson(presence, ::GetCurrentProcessId(), std::to_string(_nonce++));
    return writeFrameLocked(DiscordIpcOp::Frame, payload);
}

bool DiscordRpcClient::clearPresence() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (!_pipe) return true;
    const std::string payload = buildDiscordClearActivityJson(::GetCurrentProcessId(), std::to_string(_nonce++));
    return writeFrameLocked(DiscordIpcOp::Frame, payload);
}

void DiscordRpcClient::disconnect() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_pipe) {
        ::CloseHandle(static_cast<HANDLE>(_pipe));
        _pipe = nullptr;
    }
}

} // namespace ot::core
