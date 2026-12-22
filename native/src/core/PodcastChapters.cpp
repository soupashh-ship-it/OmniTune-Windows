#include "core/PodcastChapters.h"
#include "core/JsonSafe.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

namespace ot::core {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxTranscriptBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxTranscriptCues = 20'000;

std::string_view trim(std::string_view text) {
    const auto whitespace = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!text.empty() && whitespace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && whitespace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

const Json* property(const Json& object, std::string_view name) {
    if (!object.is_object()) return nullptr;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().size() != name.size()) continue;
        bool equal = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(it.key()[i])) !=
                std::tolower(static_cast<unsigned char>(name[i]))) {
                equal = false;
                break;
            }
        }
        if (equal) return &it.value();
    }
    return nullptr;
}

bool parseDecimal(std::string_view text, double& value) {
    text = trim(text);
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && std::isfinite(value);
}

bool parseInteger(std::string_view text, int64_t& value) {
    text = trim(text);
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

int64_t milliseconds(double seconds, bool round) {
    const long double value = static_cast<long double>(seconds) * 1000.0L;
    if (value >= static_cast<long double>((std::numeric_limits<int64_t>::max)()))
        return (std::numeric_limits<int64_t>::max)();
    if (value <= static_cast<long double>((std::numeric_limits<int64_t>::min)()))
        return (std::numeric_limits<int64_t>::min)();
    return static_cast<int64_t>(round ? std::nearbyint(value) : value);
}

bool isHttpUrl(std::string_view url) {
    url = trim(url);
    const auto startsWithInsensitive = [url](std::string_view prefix) {
        if (url.size() < prefix.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(url[i])) !=
                std::tolower(static_cast<unsigned char>(prefix[i]))) return false;
        return true;
    };
    std::size_t prefixLength = 0;
    if (startsWithInsensitive("https://")) prefixLength = 8;
    else if (startsWithInsensitive("http://")) prefixLength = 7;
    if (prefixLength == 0) return false;
    const std::size_t authEnd = url.find_first_of("/?#", prefixLength);
    const std::string_view authority = authEnd == std::string_view::npos
                                           ? url.substr(prefixLength)
                                           : url.substr(prefixLength, authEnd - prefixLength);
    return !authority.empty() && authority.find('@') == std::string_view::npos;
}

std::string textProperty(const Json& object, std::string_view name) {
    const Json* value = property(object, name);
    return value && value->is_string() ? value->get<std::string>() : std::string{};
}

int64_t numericMilliseconds(const Json* value) {
    if (!value || !value->is_number()) return -1;
    try {
        const double seconds = value->get<double>();
        return std::isfinite(seconds) ? milliseconds(seconds, true) : -1;
    } catch (...) {
        return -1;
    }
}

int64_t chapterStart(const Json& chapter) {
    const Json* value = property(chapter, "startMs");
    if (!value || !value->is_number()) return -1;
    try {
        if (value->is_number_integer()) return value->get<int64_t>();
        const double number = value->get<double>();
        if (!std::isfinite(number) || number < static_cast<double>((std::numeric_limits<int64_t>::min)()) ||
            number > static_cast<double>((std::numeric_limits<int64_t>::max)())) return -1;
        return static_cast<int64_t>(std::nearbyint(number));
    } catch (...) {
        return -1;
    }
}

uint32_t readBE32(std::span<const uint8_t> b, std::size_t off) {
    return (static_cast<uint32_t>(b[off]) << 24) |
           (static_cast<uint32_t>(b[off + 1]) << 16) |
           (static_cast<uint32_t>(b[off + 2]) << 8) |
           static_cast<uint32_t>(b[off + 3]);
}

uint64_t readBE64(std::span<const uint8_t> b, std::size_t off) {
    return (static_cast<uint64_t>(readBE32(b, off)) << 32) | static_cast<uint64_t>(readBE32(b, off + 4));
}

uint32_t readSynchsafe32(std::span<const uint8_t> b, std::size_t off) {
    return ((static_cast<uint32_t>(b[off]) & 0x7Fu) << 21) |
           ((static_cast<uint32_t>(b[off + 1]) & 0x7Fu) << 14) |
           ((static_cast<uint32_t>(b[off + 2]) & 0x7Fu) << 7) |
           (static_cast<uint32_t>(b[off + 3]) & 0x7Fu);
}

std::string decodeId3Text(std::span<const uint8_t> payload) {
    if (payload.empty()) return {};
    const uint8_t enc = payload[0];
    payload = payload.subspan(1);
    if (enc == 0 || enc == 3) {
        std::size_t len = 0;
        while (len < payload.size() && payload[len] != 0) ++len;
        return std::string(reinterpret_cast<const char*>(payload.data()), len);
    }
    if ((enc == 1 || enc == 2) && payload.size() >= 2) {
        bool littleEndian = (enc == 1);
        std::size_t pos = 0;
        if (enc == 1 && payload.size() >= 2) {
            if (payload[0] == 0xFF && payload[1] == 0xFE) {
                littleEndian = true;
                pos = 2;
            } else if (payload[0] == 0xFE && payload[1] == 0xFF) {
                littleEndian = false;
                pos = 2;
            }
        }
        std::wstring ws;
        while (pos + 1 < payload.size()) {
            const wchar_t ch = littleEndian
                ? static_cast<wchar_t>(payload[pos] | (payload[pos + 1] << 8))
                : static_cast<wchar_t>((payload[pos] << 8) | payload[pos + 1]);
            if (ch == 0) break;
            ws.push_back(ch);
            pos += 2;
        }
        if (ws.empty()) return {};
        const int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0) return {};
        std::string utf8(static_cast<std::size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), utf8.data(), needed, nullptr, nullptr);
        return utf8;
    }
    return {};
}

int64_t parseCueTimestampMs(std::string_view ts) {
    ts = trim(ts);
    if (ts.empty()) return -1;
    std::string normalized(ts);
    for (char& c : normalized) {
        if (c == ',') c = '.';
    }
    const int64_t ms = parsePodcastDurationMs(normalized);
    return ms >= 0 ? ms : -1;
}

std::string stripVttTags(std::string_view text, std::string& speakerOut) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '<') {
            const std::size_t close = text.find('>', i + 1);
            if (close == std::string_view::npos) break;
            const std::string_view tag = text.substr(i + 1, close - i - 1);
            if (speakerOut.empty() && tag.size() > 2 && (tag[0] == 'v' || tag[0] == 'V') && tag[1] == ' ') {
                speakerOut = std::string(trim(tag.substr(2)));
            }
            i = close + 1;
        } else {
            out.push_back(text[i++]);
        }
    }
    return std::string(trim(out));
}

} // namespace

std::vector<Json> parsePodcastChaptersJson(std::string_view document) {
    std::vector<Json> chapters;
    if (document.empty() || document.size() > 1'048'576) return chapters;
    const Json root = Json::parse(document, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return chapters;
    const Json* entries = property(root, "chapters");
    if (!entries || !entries->is_array()) return chapters;
    chapters.reserve((std::min<std::size_t>)(entries->size(), 1'000));
    for (const Json& entry : *entries) {
        if (chapters.size() >= 1'000) break;
        if (!entry.is_object()) continue;
        const Json* toc = property(entry, "toc");
        if (toc && toc->is_boolean() && !toc->get<bool>()) continue;
        const Json* start = property(entry, "startTime");
        if (!start || !start->is_number()) continue;
        const int64_t startMs = numericMilliseconds(start);
        if (startMs < 0) continue;
        const Json* end = property(entry, "endTime");
        const int64_t endMs = end && end->is_number() ? numericMilliseconds(end) : -1;
        const std::string image = textProperty(entry, "img");
        const std::string url = textProperty(entry, "url");
        chapters.push_back({{"title", textProperty(entry, "title")}, {"startMs", startMs}, {"endMs", endMs},
                            {"imageUrl", isHttpUrl(image) ? Json(image) : Json(nullptr)},
                            {"url", isHttpUrl(url) ? Json(url) : Json(nullptr)}});
    }
    return chapters;
}

std::vector<Json> parseId3Chapters(std::span<const uint8_t> bytes) {
    std::vector<Json> chapters;
    if (bytes.size() < 10) return chapters;
    if (bytes[0] != 'I' || bytes[1] != 'D' || bytes[2] != '3') return chapters;
    const uint8_t major = bytes[3];
    if (major != 3 && major != 4) return chapters;
    const uint32_t tagSize = readSynchsafe32(bytes, 6);
    const std::size_t tagEnd = (std::min<std::size_t>)(bytes.size(), 10u + tagSize);

    std::size_t pos = 10;
    while (pos + 10 <= tagEnd && chapters.size() < 1'000) {
        if (bytes[pos] == 0) break;
        const std::string_view frameId(reinterpret_cast<const char*>(bytes.data() + pos), 4);
        const uint32_t frameSize = (major == 4) ? readSynchsafe32(bytes, pos + 4) : readBE32(bytes, pos + 4);
        pos += 10;
        if (frameSize == 0 || frameSize > tagEnd - pos) break;
        const auto body = bytes.subspan(pos, frameSize);
        pos += frameSize;

        if (frameId != "CHAP") continue;
        // element_id (null-terminated) + startMs(4) + endMs(4) + startOff(4) + endOff(4) + optional sub-frames
        std::size_t nul = 0;
        while (nul < body.size() && body[nul] != 0) ++nul;
        if (nul + 1 + 16 > body.size()) continue;
        const std::string elementId(reinterpret_cast<const char*>(body.data()), nul);
        const std::size_t hdr = nul + 1;
        const int64_t startMs = static_cast<int64_t>(readBE32(body, hdr));
        const int64_t endMs = static_cast<int64_t>(readBE32(body, hdr + 4));

        std::string title;
        std::size_t sub = hdr + 16;
        while (sub + 10 <= body.size()) {
            if (body[sub] == 0) break;
            const std::string_view subId(reinterpret_cast<const char*>(body.data() + sub), 4);
            const uint32_t subSize = (major == 4) ? readSynchsafe32(body, sub + 4) : readBE32(body, sub + 4);
            sub += 10;
            if (subSize == 0 || subSize > body.size() - sub) break;
            if (subId == "TIT2") {
                title = decodeId3Text(body.subspan(sub, subSize));
            }
            sub += subSize;
        }
        if (title.empty()) title = elementId;
        chapters.push_back({{"title", title}, {"startMs", startMs}, {"endMs", endMs},
                            {"imageUrl", nullptr}, {"url", nullptr}});
    }
    return chapters;
}

std::vector<Json> parseMp4Chapters(std::span<const uint8_t> bytes) {
    std::vector<Json> chapters;
    if (bytes.size() < 16) return chapters;

    // Locate Nero/QuickTime 'chpl' atom safely (bounded scan up to 4 MB).
    const std::size_t limit = (std::min<std::size_t>)(bytes.size(), 4 * 1024 * 1024);
    for (std::size_t i = 4; i + 12 <= limit; ++i) {
        if (bytes[i] == 'c' && bytes[i + 1] == 'h' && bytes[i + 2] == 'p' && bytes[i + 3] == 'l') {
            const uint32_t atomSize = readBE32(bytes, i - 4);
            if (atomSize < 16 || atomSize > bytes.size() - (i - 4)) continue;
            const auto payload = bytes.subspan(i + 4, atomSize - 8);
            if (payload.size() < 9) continue;
            // FullBox: version(1) + flags(3) + reserved(4) + count(1) [v1] or version(1)+flags(3)+count(1) [v0]
            const uint8_t version = payload[0];
            std::size_t off = (version == 1) ? 8 : 4;
            if (off >= payload.size()) continue;
            const uint8_t count = payload[off++];
            for (uint8_t c = 0; c < count && chapters.size() < 1'000; ++c) {
                if (off + 9 > payload.size()) break;
                const uint64_t ts100ns = readBE64(payload, off);
                off += 8;
                const uint8_t titleLen = payload[off++];
                if (off + titleLen > payload.size()) break;
                std::string title(reinterpret_cast<const char*>(payload.data() + off), titleLen);
                off += titleLen;
                const int64_t startMs = static_cast<int64_t>(ts100ns / 10'000ull);
                chapters.push_back({{"title", std::move(title)}, {"startMs", startMs}, {"endMs", -1},
                                    {"imageUrl", nullptr}, {"url", nullptr}});
            }
            if (!chapters.empty()) break;
        }
    }
    return chapters;
}

void finishPodcastChapters(std::vector<Json>& chapters, int64_t durationMs) {
    std::erase_if(chapters, [](const Json& chapter) { return !chapter.is_object() || chapterStart(chapter) < 0; });
    std::stable_sort(chapters.begin(), chapters.end(), [](const Json& left, const Json& right) {
        return chapterStart(left) < chapterStart(right);
    });
    for (std::size_t index = 1; index < chapters.size();) {
        if (chapterStart(chapters[index]) == chapterStart(chapters[index - 1]))
            chapters.erase(chapters.begin() + static_cast<std::ptrdiff_t>(index));
        else
            ++index;
    }
    for (std::size_t index = 0; index + 1 < chapters.size(); ++index)
        chapters[index]["endMs"] = chapterStart(chapters[index + 1]);
    if (!chapters.empty()) {
        const Json* end = property(chapters.back(), "endMs");
        int64_t endMs = -1;
        if (end && end->is_number()) {
            try { endMs = end->get<int64_t>(); } catch (...) { endMs = -1; }
        }
        if (endMs < 0) chapters.back()["endMs"] = durationMs > 0 ? durationMs : chapterStart(chapters.back()) + 60'000;
    }
    if (chapters.size() == 1 && chapterStart(chapters.front()) == 0) {
        const Json* end = property(chapters.front(), "endMs");
        int64_t endMs = -1;
        if (end && end->is_number()) {
            try { endMs = end->get<int64_t>(); } catch (...) { endMs = -1; }
        }
        if (durationMs <= 0 || endMs >= durationMs - 2'000) chapters.clear();
    }
}

int64_t parsePodcastDurationMs(std::string_view text) {
    text = trim(text);
    if (text.empty()) return 0;
    const std::size_t firstColon = text.find(':');
    if (firstColon == std::string_view::npos) {
        double seconds = 0;
        return parseDecimal(text, seconds) ? milliseconds(seconds, false) : 0;
    }
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t colon = text.find(':', start);
        parts.push_back(text.substr(start, colon == std::string_view::npos ? text.size() - start : colon - start));
        if (parts.size() > 3) return 0;
        if (colon == std::string_view::npos) break;
        start = colon + 1;
    }
    if (parts.size() != 2 && parts.size() != 3) return 0;
    int64_t first = 0;
    if (!parseInteger(parts[0], first)) return 0;
    int64_t hours = 0;
    int64_t minutes = first;
    if (parts.size() == 3) {
        hours = first;
        if (!parseInteger(parts[1], minutes)) return 0;
    }
    double seconds = 0;
    if (!parseDecimal(parts.back(), seconds)) return 0;
    const long double totalSeconds = static_cast<long double>(hours) * 3'600.0L +
                                     static_cast<long double>(minutes) * 60.0L + seconds;
    if (totalSeconds >= static_cast<long double>((std::numeric_limits<int64_t>::max)()) / 1'000.0L)
        return (std::numeric_limits<int64_t>::max)();
    if (totalSeconds <= static_cast<long double>((std::numeric_limits<int64_t>::min)()) / 1'000.0L)
        return (std::numeric_limits<int64_t>::min)();
    return static_cast<int64_t>(totalSeconds * 1'000.0L);
}

int64_t parsePodcastChapterTimeMs(std::string_view text) {
    text = trim(text);
    if (text.empty()) return 0;
    const std::size_t firstColon = text.find(':');
    if (firstColon == std::string_view::npos) {
        double seconds = 0;
        return parseDecimal(text, seconds) ? milliseconds(seconds, true) : 0;
    }
    return parsePodcastDurationMs(text);
}

std::vector<TranscriptCue> parsePodcastTranscriptVtt(std::string_view vtt) {
    std::vector<TranscriptCue> cues;
    if (vtt.empty() || vtt.size() > kMaxTranscriptBytes) return cues;
    if (vtt.size() >= 3 && static_cast<uint8_t>(vtt[0]) == 0xEF &&
        static_cast<uint8_t>(vtt[1]) == 0xBB && static_cast<uint8_t>(vtt[2]) == 0xBF) {
        vtt.remove_prefix(3);
    }

    std::size_t pos = 0;
    while (pos < vtt.size() && cues.size() < kMaxTranscriptCues) {
        const std::size_t eol = vtt.find('\n', pos);
        const std::string_view line = trim(eol == std::string_view::npos ? vtt.substr(pos) : vtt.substr(pos, eol - pos));
        pos = (eol == std::string_view::npos) ? vtt.size() : eol + 1;

        const std::size_t arrow = line.find("-->");
        if (arrow == std::string_view::npos) continue;
        const std::string_view left = trim(line.substr(0, arrow));
        std::string_view right = trim(line.substr(arrow + 3));
        if (auto sp = right.find(' '); sp != std::string_view::npos) right = right.substr(0, sp);

        const int64_t startMs = parseCueTimestampMs(left);
        const int64_t endMs = parseCueTimestampMs(right);
        if (startMs < 0) continue;

        constexpr std::size_t kMaxCueTextBytes = 16 * 1024;
        std::string rawText;
        while (pos < vtt.size()) {
            const std::size_t nextEol = vtt.find('\n', pos);
            const std::string_view tLine = trim(nextEol == std::string_view::npos ? vtt.substr(pos) : vtt.substr(pos, nextEol - pos));
            pos = (nextEol == std::string_view::npos) ? vtt.size() : nextEol + 1;
            if (tLine.empty()) break;
            if (rawText.size() >= kMaxCueTextBytes) continue;
            if (!rawText.empty()) rawText.push_back(' ');
            const std::size_t take = (std::min)(tLine.size(), kMaxCueTextBytes - rawText.size());
            rawText.append(tLine.substr(0, take));
        }
        std::string speaker;
        std::string clean = stripVttTags(rawText, speaker);
        if (!clean.empty()) {
            cues.push_back({startMs, endMs >= startMs ? endMs : startMs + 3000, std::move(speaker), std::move(clean)});
        }
    }
    return cues;
}

std::vector<TranscriptCue> parsePodcastTranscriptSrt(std::string_view srt) {
    // SRT shares the same `start --> end` cue block syntax as VTT with comma decimals.
    return parsePodcastTranscriptVtt(srt);
}

std::vector<TranscriptCue> parsePodcastTranscriptJson(std::string_view jsonText) {
    std::vector<TranscriptCue> cues;
    if (jsonText.empty() || jsonText.size() > kMaxTranscriptBytes) return cues;
    const Json root = Json::parse(jsonText, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return cues;
    const Json* segs = property(root, "segments");
    if (!segs || !segs->is_array()) return cues;
    for (const auto& s : *segs) {
        if (cues.size() >= kMaxTranscriptCues) break;
        if (!s.is_object()) continue;
        const int64_t startMs = numericMilliseconds(property(s, "startTime"));
        const int64_t endMs = numericMilliseconds(property(s, "endTime"));
        const std::string body = textProperty(s, "body");
        if (startMs < 0 || body.empty()) continue;
        cues.push_back({startMs, endMs >= startMs ? endMs : startMs + 3000, textProperty(s, "speaker"), body});
    }
    return cues;
}

std::vector<TranscriptCue> parsePodcastTranscriptAuto(std::string_view content, std::string_view mimeOrUrl) {
    const std::string_view trimmed = trim(content);
    if (trimmed.empty()) return {};
    std::string hint;
    hint.reserve(mimeOrUrl.size());
    for (unsigned char c : mimeOrUrl) hint.push_back(static_cast<char>(std::tolower(c)));
    if (trimmed.front() == '{' || hint.find("json") != std::string::npos) {
        auto jsonCues = parsePodcastTranscriptJson(trimmed);
        if (!jsonCues.empty()) return jsonCues;
    }
    return parsePodcastTranscriptVtt(trimmed);
}

int activeTranscriptCueIndex(std::span<const TranscriptCue> cues, int64_t positionMs) {
    if (cues.empty() || positionMs < 0) return -1;
    int active = -1;
    for (std::size_t i = 0; i < cues.size(); ++i) {
        if (cues[i].startMs <= positionMs) active = static_cast<int>(i);
        else break;
    }
    return active;
}

PodcastShowPrefsStore::PodcastShowPrefsStore(std::filesystem::path filePath) : _path(std::move(filePath)) {}

void PodcastShowPrefsStore::setPath(std::filesystem::path filePath) {
    std::lock_guard<std::mutex> lock(_mutex);
    _path = std::move(filePath);
    _loaded = false;
    _prefs.clear();
}

void PodcastShowPrefsStore::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty() || !std::filesystem::exists(_path)) return;
    std::ifstream in(_path, std::ios::binary);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > 2 * 1024 * 1024) return;
    const Json root = Json::parse(raw, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("shows") || !root["shows"].is_object()) return;

    for (auto it = root["shows"].begin(); it != root["shows"].end(); ++it) {
        if (!it.value().is_object()) continue;
        PodcastShowSpeechOverride p;
        p.hasOverride = true;
        p.silenceTrim = jsonBool(it.value(), "silenceTrim", false);
        p.voiceBoost = jsonBool(it.value(), "voiceBoost", false);
        p.speed = (std::clamp)(jsonFloat(it.value(), "speed", 1.0f), 0.5f, 3.0f);
        p.skipBackSec = (std::clamp)(jsonInt(it.value(), "skipBackSec", 15), 5, 60);
        p.skipForwardSec = (std::clamp)(jsonInt(it.value(), "skipForwardSec", 30), 5, 90);
        _prefs[it.key()] = p;
    }
}

std::optional<PodcastShowSpeechOverride> PodcastShowPrefsStore::get(std::string_view showKey) {
    if (showKey.empty()) return std::nullopt;
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    auto it = _prefs.find(std::string(showKey));
    if (it == _prefs.end()) return std::nullopt;
    return it->second;
}

void PodcastShowPrefsStore::set(std::string_view showKey, const PodcastShowSpeechOverride& pref) {
    if (showKey.empty()) return;
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    PodcastShowSpeechOverride copy = pref;
    copy.hasOverride = true;
    copy.speed = (std::clamp)(copy.speed, 0.5f, 3.0f);
    copy.skipBackSec = (std::clamp)(copy.skipBackSec, 5, 60);
    copy.skipForwardSec = (std::clamp)(copy.skipForwardSec, 5, 90);
    _prefs[std::string(showKey)] = copy;
}

void PodcastShowPrefsStore::remove(std::string_view showKey) {
    std::lock_guard<std::mutex> lock(_mutex);
    ensureLoadedLocked();
    _prefs.erase(std::string(showKey));
}

bool PodcastShowPrefsStore::save() {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_path.empty()) return false;
    ensureLoadedLocked();

    Json shows = Json::object();
    for (const auto& [key, p] : _prefs) {
        shows[key] = {
            {"silenceTrim", p.silenceTrim},
            {"voiceBoost", p.voiceBoost},
            {"speed", p.speed},
            {"skipBackSec", p.skipBackSec},
            {"skipForwardSec", p.skipForwardSec},
        };
    }
    Json root = {{"version", 1}, {"shows", std::move(shows)}};
    std::error_code ec;
    if (_path.has_parent_path()) std::filesystem::create_directories(_path.parent_path(), ec);
    const std::filesystem::path tmp = _path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        const std::string s = root.dump();
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!out.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), _path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace ot::core
