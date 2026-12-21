#include "core/Wave3CHelpers.h"

#include "core/Util.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <sstream>

#pragma comment(lib, "bcrypt.lib")

namespace ot::core {

namespace {

struct KnownSource {
    std::string_view id;
    const wchar_t* label;
    bool defaultEnabled;
    bool wordSynced;
};

constexpr std::array<KnownSource, 6> kKnownLyricsSources{{
    {"betterlyrics", L"Better Lyrics", true, true},
    {"apple",        L"Apple Music",   true, true},
    {"lrclib",       L"LRCLIB",        true, false},
    {"spotify",      L"Spotify",       true, false},
    {"kugou",        L"KuGou",         true, true},
    {"netease",      L"NetEase",       false, true},
}};

std::string trimAscii(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        sv.remove_suffix(1);
    return std::string(sv);
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool parseHex32(std::string_view hex, std::array<uint8_t, 32>& out) {
    if (hex.size() != 64) return false;
    for (std::size_t i = 0; i < 32; ++i) {
        const int hi = hexVal(hex[i * 2]);
        const int lo = hexVal(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool sha256Bytes(std::string_view data, std::array<uint8_t, 32>& out) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    const NTSTATUS st = ::BCryptHash(alg, nullptr, 0,
                                     reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                                     static_cast<ULONG>(data.size()), out.data(), static_cast<ULONG>(out.size()));
    ::BCryptCloseAlgorithmProvider(alg, 0);
    return st == 0;
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    return out;
}

} // namespace

std::string defaultLyricsSourcesCsv() {
    return "betterlyrics,apple,lrclib,spotify,kugou,-netease";
}

std::vector<LyricsSourceEntry> parseLyricsSourcesCsv(std::string_view csv) {
    std::vector<LyricsSourceEntry> result;
    std::vector<std::string> seen;

    std::size_t pos = 0;
    while (pos <= csv.size()) {
        const std::size_t comma = csv.find(',', pos);
        const std::string_view tok = comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
        std::string cleaned = trimAscii(tok);
        if (!cleaned.empty()) {
            bool enabled = true;
            if (cleaned.front() == '-') {
                enabled = false;
                cleaned.erase(cleaned.begin());
            }
            for (const auto& k : kKnownLyricsSources) {
                if (cleaned == k.id && std::find(seen.begin(), seen.end(), cleaned) == seen.end()) {
                    seen.push_back(cleaned);
                    result.push_back({std::string(k.id), k.label, enabled, k.wordSynced});
                    break;
                }
            }
        }
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }

    // Append any missing known sources in default order
    for (const auto& k : kKnownLyricsSources) {
        if (std::find(seen.begin(), seen.end(), std::string(k.id)) == seen.end()) {
            result.push_back({std::string(k.id), k.label, k.defaultEnabled, k.wordSynced});
        }
    }
    return result;
}

std::string serializeLyricsSourcesCsv(const std::vector<LyricsSourceEntry>& entries) {
    std::string out;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) out.push_back(',');
        if (!entries[i].enabled) out.push_back('-');
        out += entries[i].id;
    }
    return out;
}

bool toggleLyricsSource(std::vector<LyricsSourceEntry>& entries, std::string_view id) {
    for (auto& e : entries) {
        if (e.id == id) {
            e.enabled = !e.enabled;
            return true;
        }
    }
    return false;
}

bool moveLyricsSourceUp(std::vector<LyricsSourceEntry>& entries, std::size_t index) {
    if (index == 0 || index >= entries.size()) return false;
    std::swap(entries[index - 1], entries[index]);
    return true;
}

bool moveLyricsSourceDown(std::vector<LyricsSourceEntry>& entries, std::size_t index) {
    if (index + 1 >= entries.size()) return false;
    std::swap(entries[index], entries[index + 1]);
    return true;
}

bool verifyLrclibPow(std::string_view prefix, uint64_t nonce, std::string_view targetHex) {
    std::array<uint8_t, 32> target{};
    if (!parseHex32(targetHex, target)) return false;

    std::string candidate;
    candidate.reserve(prefix.size() + 24);
    candidate.append(prefix);
    candidate.push_back(':');
    candidate.append(std::to_string(nonce));

    std::array<uint8_t, 32> digest{};
    if (!sha256Bytes(candidate, digest)) return false;

    for (std::size_t i = 0; i < 32; ++i) {
        if (digest[i] < target[i]) return true;
        if (digest[i] > target[i]) return false;
    }
    return true;
}

LrclibPowSolution solveLrclibPow(std::string_view prefix, std::string_view targetHex, uint64_t maxIterations) {
    LrclibPowSolution sol{};
    std::array<uint8_t, 32> target{};
    if (!parseHex32(targetHex, target)) return sol;

    BCRYPT_ALG_HANDLE alg = nullptr;
    if (::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return sol;

    std::string buf;
    buf.reserve(prefix.size() + 24);
    std::array<uint8_t, 32> digest{};

    for (uint64_t nonce = 0; nonce < maxIterations; ++nonce) {
        buf.assign(prefix);
        buf.push_back(':');
        buf.append(std::to_string(nonce));
        if (::BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(buf.size()),
                         digest.data(), static_cast<ULONG>(digest.size())) != 0) {
            break;
        }
        bool ok = true;
        for (std::size_t i = 0; i < 32; ++i) {
            if (digest[i] < target[i]) { ok = true; break; }
            if (digest[i] > target[i]) { ok = false; break; }
        }
        if (ok) {
            sol.solved = true;
            sol.nonce = nonce;
            sol.token = buf;
            break;
        }
    }

    ::BCryptCloseAlgorithmProvider(alg, 0);
    return sol;
}

std::string buildLrclibPublishJson(const LrclibPublishRequest& req) {
    std::ostringstream oss;
    oss << "{\"trackName\":\"" << jsonEscape(req.trackName) << "\","
        << "\"artistName\":\"" << jsonEscape(req.artistName) << "\","
        << "\"albumName\":\"" << jsonEscape(req.albumName) << "\","
        << "\"duration\":" << req.durationSec << ","
        << "\"plainLyrics\":\"" << jsonEscape(req.plainLyrics) << "\","
        << "\"syncedLyrics\":\"" << jsonEscape(req.syncedLyrics) << "\"}";
    return oss.str();
}

std::wstring formatExclusiveAudioStatus(const AudioOutputStatusInfo& info) {
    std::wstring out;
    if (info.exclusiveActive) {
        out = L"WASAPI Exclusive active";
    } else if (info.exclusiveRequested) {
        out = L"WASAPI Shared (Exclusive fallback)";
    } else {
        out = L"WASAPI Shared";
    }
    if (info.sampleRateHz > 0) {
        wchar_t fmt[48]{};
        const double khz = static_cast<double>(info.sampleRateHz) / 1000.0;
        if (info.bitDepth > 0) {
            std::swprintf(fmt, std::size(fmt), L" · %.1f kHz / %u-bit", khz, static_cast<unsigned>(info.bitDepth));
        } else {
            std::swprintf(fmt, std::size(fmt), L" · %.1f kHz", khz);
        }
        out += fmt;
    }
    if (!info.deviceName.empty()) {
        out += L" · " + info.deviceName;
    }
    if (!info.fallbackReason.empty() && !info.exclusiveActive) {
        out += L" (" + info.fallbackReason + L")";
    }
    return out;
}

std::wstring formatSpeechSavedTime(uint64_t savedMs) {
    const uint64_t totalSec = savedMs / 1000;
    const uint64_t hours = totalSec / 3600;
    const uint64_t mins = (totalSec % 3600) / 60;
    const uint64_t secs = totalSec % 60;
    wchar_t buf[96]{};
    if (hours > 0) {
        std::swprintf(buf, std::size(buf), L"Total silence trimmed: %lluh %llum %llus",
                      static_cast<unsigned long long>(hours), static_cast<unsigned long long>(mins),
                      static_cast<unsigned long long>(secs));
    } else if (mins > 0) {
        std::swprintf(buf, std::size(buf), L"Total silence trimmed: %llum %llus",
                      static_cast<unsigned long long>(mins), static_cast<unsigned long long>(secs));
    } else {
        std::swprintf(buf, std::size(buf), L"Total silence trimmed: %llus",
                      static_cast<unsigned long long>(secs));
    }
    return buf;
}

} // namespace ot::core
