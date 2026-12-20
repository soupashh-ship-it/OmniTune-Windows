#include "core/SingleInstance.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <cwctype>

namespace ot::core {

namespace {

constexpr uint16_t kFlagPlay = 1u << 0;
constexpr uint16_t kFlagMini = 1u << 1;
constexpr uint16_t kFlagFocus = 1u << 2;

uint64_t fnv1a64(std::wstring_view text) {
    uint64_t h = 14695981039346656037ULL;
    for (wchar_t ch : text) {
        const auto c = static_cast<uint16_t>(towlower(ch));
        h ^= static_cast<uint64_t>(c & 0xFFu);
        h *= 1099511628211ULL;
        h ^= static_cast<uint64_t>((c >> 8) & 0xFFu);
        h *= 1099511628211ULL;
    }
    return h;
}

bool validUtf8Clean(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x20 || c == 0x7F) return false; // reject NUL/CR/LF/control chars
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size() &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 && c >= 0xC2) {
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size() &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) & 0xC0) == 0x80) {
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size() &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 3]) & 0xC0) == 0x80 && c <= 0xF4) {
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

std::wstring SingleInstance::mutexNameForProfile(std::wstring_view customProfileDir) {
    if (customProfileDir.empty()) return L"Local\\OmniTune.SingleInstance";
    wchar_t hex[20]{};
    swprintf_s(hex, L"%016llX", static_cast<unsigned long long>(fnv1a64(customProfileDir)));
    return std::wstring(L"Local\\OmniTune.SingleInstance.") + hex;
}

bool SingleInstance::isAllowedOpenLink(std::string_view url) {
    if (url.empty() || url.size() > kMaxLinkBytes) return false;
    if (!validUtf8Clean(url)) return false;
    for (char ch : url) {
        if (ch == ' ' || ch == '\t' || ch == '\\' || ch == '"' || ch == '\'' || ch == '<' || ch == '>') return false;
    }
    const std::string low = lowerAscii(url);
    if (low.rfind("https://", 0) == 0) {
        const std::string_view rest = std::string_view(url).substr(8);
        if (rest.empty() || rest.front() == '/' || rest.front() == '@' || rest.find('@') < rest.find('/'))
            return false;
        return true;
    }
    if (low.rfind("omnitune://", 0) == 0) {
        return url.size() > 11;
    }
    return false;
}

std::vector<uint8_t> SingleInstance::serialize(const InstanceCommand& cmd) {
    InstancePacketHeader hdr{};
    hdr.flags = static_cast<uint16_t>((cmd.play ? kFlagPlay : 0) | (cmd.mini ? kFlagMini : 0) |
                                      (cmd.focus ? kFlagFocus : 0));
    hdr.restartAfterPid = cmd.restartAfterPid;
    std::string link;
    if (!cmd.openLink.empty() && isAllowedOpenLink(cmd.openLink)) link = cmd.openLink;
    hdr.linkByteLen = static_cast<uint32_t>(link.size());
    std::vector<uint8_t> out(sizeof(hdr) + link.size());
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    if (!link.empty()) std::memcpy(out.data() + sizeof(hdr), link.data(), link.size());
    return out;
}

std::optional<InstanceCommand> SingleInstance::deserialize(const void* data, size_t size) {
    if (!data || size < sizeof(InstancePacketHeader) || size > kMaxPacketBytes) return std::nullopt;
    InstancePacketHeader hdr{};
    std::memcpy(&hdr, data, sizeof(hdr));
    if (hdr.magic != 0x4F544931u || hdr.version != 1) return std::nullopt;
    if ((hdr.flags & ~0x7u) != 0) return std::nullopt; // reject unknown flag bits
    if (hdr.linkByteLen > kMaxLinkBytes) return std::nullopt;
    if (sizeof(hdr) + hdr.linkByteLen != size) return std::nullopt;

    InstanceCommand cmd;
    cmd.play = (hdr.flags & kFlagPlay) != 0;
    cmd.mini = (hdr.flags & kFlagMini) != 0;
    cmd.focus = (hdr.flags & kFlagFocus) != 0;
    cmd.restartAfterPid = hdr.restartAfterPid;
    if (hdr.linkByteLen > 0) {
        const char* start = static_cast<const char*>(data) + sizeof(hdr);
        std::string_view link(start, hdr.linkByteLen);
        if (!isAllowedOpenLink(link)) return std::nullopt;
        cmd.openLink.assign(link);
    }
    return cmd;
}

SingleInstance::SingleInstance(std::wstring_view customProfileDir)
    : mutexName_(mutexNameForProfile(customProfileDir)) {
    mutex_ = ::CreateMutexW(nullptr, FALSE, mutexName_.c_str());
    if (mutex_ && ::GetLastError() == ERROR_ALREADY_EXISTS) {
        primary_ = false;
    }
}

SingleInstance::~SingleInstance() {
    if (mutex_) {
        ::CloseHandle(mutex_);
        mutex_ = nullptr;
    }
}

bool SingleInstance::forwardCommand(HWND target, const InstanceCommand& cmd) {
    if (!target || !::IsWindow(target)) return false;
    const auto payload = serialize(cmd);
    COPYDATASTRUCT cds{};
    cds.dwData = kCopyDataTag;
    cds.cbData = static_cast<DWORD>(payload.size());
    cds.lpData = const_cast<uint8_t*>(payload.data());
    DWORD_PTR result = 0;
    const LRESULT ok = ::SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                             SMTO_ABORTIFHUNG | SMTO_NORMAL, 2500, &result);
    return ok != 0 && result == 1;
}

namespace {
struct FindCtx {
    std::wstring cls;
    std::wstring propKey;
    HWND found = nullptr;
};
} // namespace

HWND SingleInstance::findExistingWindow(std::wstring_view windowClass, std::wstring_view profileTag) {
    FindCtx ctx{std::wstring(windowClass), std::wstring(profileTag), nullptr};
    ::EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<FindCtx*>(lp);
            wchar_t clsBuf[128]{};
            if (::GetClassNameW(hwnd, clsBuf, 128) <= 0) return TRUE;
            if (c->cls != clsBuf) return TRUE;
            DWORD pid = 0;
            ::GetWindowThreadProcessId(hwnd, &pid);
            if (pid == ::GetCurrentProcessId()) return TRUE;
            if (!c->propKey.empty() && !::GetPropW(hwnd, c->propKey.c_str())) return TRUE;
            c->found = hwnd;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

} // namespace ot::core
