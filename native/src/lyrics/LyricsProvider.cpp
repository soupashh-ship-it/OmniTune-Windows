#include "lyrics/LyricsProvider.h"

#include "core/JsonSafe.h"
#include "core/Log.h"
#include "core/Util.h"

#include <miniz.h>
#include <nlohmann/json.hpp>

#include <windows.h>
#include <objbase.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <map>
#include <set>

namespace ot::lyrics {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using nlohmann::json;

namespace {

constexpr const char* kLrclibAgent = "OmniTune/0.2.1 (https://github.com/soupashh-ship-it/OmniTune-Windows)";
constexpr int kMatchDurationToleranceSec = 4;
constexpr std::size_t kMaxLyricsLinesCap = 5'000;
constexpr std::size_t kMaxWordsPerLineCap = 500;
constexpr std::size_t kMaxProviderCandidates = 5;
constexpr int64_t kMaxLyricsOffsetMs = 3'600'000;

int64_t addSatInt64(int64_t a, int64_t b) {
    if (b > 0 && a > (std::numeric_limits<int64_t>::max)() - b) return (std::numeric_limits<int64_t>::max)();
    if (b < 0 && a < (std::numeric_limits<int64_t>::min)() - b) return (std::numeric_limits<int64_t>::min)();
    return a + b;
}

int64_t subSatInt64(int64_t a, int64_t b) {
    if (b < 0 && a > (std::numeric_limits<int64_t>::max)() + b) return (std::numeric_limits<int64_t>::max)();
    if (b > 0 && a < (std::numeric_limits<int64_t>::min)() + b) return (std::numeric_limits<int64_t>::min)();
    return a - b;
}

std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && static_cast<unsigned char>(s.front()) <= ' ') s.remove_prefix(1);
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') s.remove_suffix(1);
    return s;
}

std::wstring trimWide(std::wstring_view s) {
    while (!s.empty() && std::iswspace(s.front())) s.remove_prefix(1);
    while (!s.empty() && std::iswspace(s.back())) s.remove_suffix(1);
    return std::wstring(s);
}

bool isDigitChar(char c) { return c >= '0' && c <= '9'; }

std::string jsonStr(const json& obj, const char* key, std::string_view fallback = {}) {
    if (!obj.is_object()) return std::string(fallback);
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : std::string(fallback);
}

int64_t jsonInt(const json& obj, const char* key, int64_t fallback = 0) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    if (it->is_number_unsigned()) {
        const auto n = it->get<uint64_t>();
        return n <= static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()) ? static_cast<int64_t>(n) : fallback;
    }
    if (it->is_number_integer()) return it->get<int64_t>();
    if (it->is_number()) {
        const double n = it->get<double>();
        if (std::isfinite(n) && n >= -9223372036854775808.0 && n < 9223372036854775808.0)
            return static_cast<int64_t>(std::llround(n));
    }
    return fallback;
}

double jsonNum(const json& obj, const char* key, double fallback = 0.0) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_number()) ? it->get<double>() : fallback;
}

bool jsonFlag(const json& obj, const char* key, bool fallback = false) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : fallback;
}

ot::core::HttpResponse performGet(std::string_view url,
                                  const std::vector<std::pair<std::string, std::string>>& headers,
                                  const HttpGetFn& transport) {
    if (transport) return transport(url, headers);
    return ot::core::HttpClient::get().get(url, headers);
}

int64_t parseTimestampTagMs(std::string_view t) {
    std::size_t i = 0;
    int64_t minutes = 0, seconds = 0, frac = 0;
    std::size_t digits = 0;
    while (i < t.size() && isDigitChar(t[i]) && digits < 4) {
        minutes = minutes * 10 + (t[i++] - '0');
        ++digits;
    }
    if (digits == 0 || i >= t.size() || t[i] != ':') return -1;
    ++i;
    digits = 0;
    while (i < t.size() && isDigitChar(t[i]) && digits < 2) {
        seconds = seconds * 10 + (t[i++] - '0');
        ++digits;
    }
    if (digits == 0 || seconds > 59) return -1;
    if (i < t.size() && (t[i] == '.' || t[i] == ':')) {
        ++i;
        digits = 0;
        while (i < t.size() && isDigitChar(t[i])) {
            if (digits < 3) frac = frac * 10 + (t[i] - '0'), ++digits;
            ++i;
        }
        if (digits == 0) return -1;
        if (digits == 1) frac *= 100;
        else if (digits == 2) frac *= 10;
    }
    if (i != t.size()) return -1;
    return (minutes * 60 + seconds) * 1000 + frac;
}

std::string decodeXmlEntities(std::string_view s) {
    if (s.find('&') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        const auto semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 10) {
            out.push_back('&');
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") out.push_back('&');
        else if (ent == "lt") out.push_back('<');
        else if (ent == "gt") out.push_back('>');
        else if (ent == "quot") out.push_back('"');
        else if (ent == "apos") out.push_back('\'');
        else if (ent == "nbsp") out.push_back(' ');
        else if (ent.size() >= 2 && ent[0] == '#') {
            uint32_t cp = 0;
            bool hex = (ent[1] == 'x' || ent[1] == 'X');
            const std::string_view num = ent.substr(hex ? 2 : 1);
            const auto res = std::from_chars(num.data(), num.data() + num.size(), cp, hex ? 16 : 10);
            if (res.ec == std::errc{} && cp > 0 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                if (cp <= 0x7F) {
                    out.push_back(static_cast<char>(cp));
                } else if (cp <= 0x7FF) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else if (cp <= 0xFFFF) {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            } else {
                out.append(s.substr(i, semi - i + 1));
            }
        } else {
            out.append(s.substr(i, semi - i + 1));
        }
        i = semi;
    }
    return out;
}

int64_t parseTtmlClockMs(std::string_view raw) {
    raw = trimAscii(raw);
    if (raw.empty()) return -1;
    if (raw.ends_with('s') || raw.ends_with('S')) raw.remove_suffix(1);
    const auto c1 = raw.find(':');
    if (c1 == std::string_view::npos) {
        double sec = 0.0;
        const auto [end, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), sec);
        if (ec != std::errc{} || end != raw.data() + raw.size() || !std::isfinite(sec) ||
            sec < 0 || sec >= 9223372036854775808.0 / 1000.0) return -1;
        return static_cast<int64_t>(std::llround(sec * 1000.0));
    }
    const auto c2 = raw.find(':', c1 + 1);
    if (c2 == std::string_view::npos) return parseTimestampTagMs(raw);
    int64_t hrs = 0;
    const auto [end, ec] = std::from_chars(raw.data(), raw.data() + c1, hrs);
    if (ec != std::errc{} || end != raw.data() + c1 || hrs < 0) return -1;
    const int64_t rest = parseTimestampTagMs(raw.substr(c1 + 1));
    if (rest < 0 || hrs > ((std::numeric_limits<int64_t>::max)() - rest) / 3'600'000) return -1;
    return hrs * 3'600'000 + rest;
}

std::string stripParensTail(std::string_view text) {
    std::string out;
    int depth = 0;
    for (char c : text) {
        if (c == '(' || c == '[') ++depth;
        else if ((c == ')' || c == ']') && depth > 0) --depth;
        else if (depth == 0) out.push_back(c);
    }
    if (const auto dash = out.find(" - "); dash != std::string::npos && dash > 0) out.resize(dash);
    return out;
}

bool isLetterOrDigitW(wchar_t c) {
    if ((c >= 0x2000 && c <= 0x206F) || (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFF0F))
        return false;
    return std::iswalnum(c) != 0 || c > 0x2FF;
}

std::vector<std::string> splitWords(std::string_view folded) {
    std::vector<std::string> words;
    std::string cur;
    for (char c : folded) {
        if (c == ' ') {
            if (!cur.empty()) words.push_back(std::move(cur));
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) words.push_back(std::move(cur));
    return words;
}

std::vector<std::string> splitArtists(std::string_view text) {
    std::vector<std::string> out;
    std::string cur;
    for (std::size_t i = 0; i < text.size();) {
        const char c = text[i];
        if (c == ',' || c == '&' || c == '/' || c == ';') {
            if (auto t = trimAscii(cur); !t.empty()) out.emplace_back(t);
            cur.clear();
            ++i;
        } else if (i + 3 < text.size() && (text.substr(i, 4) == " x " || text.substr(i, 4) == " X ")) {
            if (auto t = trimAscii(cur); !t.empty()) out.emplace_back(t);
            cur.clear();
            i += 4;
        } else {
            cur.push_back(c);
            ++i;
        }
    }
    if (auto t = trimAscii(cur); !t.empty()) out.emplace_back(t);
    return out;
}

int scoreCandidateMatch(const LyricsQuery& q, std::string_view title, std::string_view artist,
                        int64_t durationMs) {
    const std::string qt = foldLyricsTitle(q.title, true);
    const std::string ct = foldLyricsTitle(title, true);
    if (qt.empty() || ct.empty()) return -1;

    int titlePts = 0;
    if (qt == ct) titlePts = 50;
    else if (ct.starts_with(qt + " ") || qt.starts_with(ct + " ")) titlePts = 36;
    else {
        const auto qw = splitWords(qt);
        const auto cw = splitWords(ct);
        int matched = 0;
        for (const auto& w : qw) {
            if (std::find(cw.begin(), cw.end(), w) != cw.end()) ++matched;
        }
        if (matched * 2 >= static_cast<int>((std::max)(qw.size(), cw.size())) && matched > 0) titlePts = 24;
        else return -1;
    }

    int artistPts = 0;
    std::vector<std::string> queryArtists = q.artists;
    if (queryArtists.empty() && !q.artist.empty()) queryArtists = splitArtists(q.artist);
    const auto candArtists = splitArtists(artist);
    for (const auto& qa : queryArtists) {
        const std::string fqa = foldLyricsTitle(qa, false);
        for (const auto& ca : candArtists) {
            const std::string fca = foldLyricsTitle(ca, false);
            if (fqa == fca) {
                artistPts = 40;
                break;
            }
            if (!fqa.empty() && !fca.empty() && (fca.starts_with(fqa) || fqa.starts_with(fca))) {
                artistPts = (std::max)(artistPts, 28);
            }
        }
    }
    if (!queryArtists.empty() && artistPts == 0) return -1;

    int durPts = 10;
    if (q.durationSec > 0 && durationMs > 0) {
        const int64_t diffSec = std::llabs(durationMs / 1000 - static_cast<int64_t>(q.durationSec));
        if (diffSec > kMatchDurationToleranceSec * 3) return -1;
        durPts = diffSec <= 1 ? 15 : diffSec <= kMatchDurationToleranceSec ? 10 : 3;
    }
    return titlePts + artistPts + durPts;
}

bool isCreditLine(std::wstring_view text) {
    const std::string utf8 = ot::core::toUtf8(text);
    const std::string_view t = trimAscii(utf8);
    if (t.empty()) return false;
    static constexpr const char* kPrefixes[] = {
        "作词", "作曲", "编曲", "制作人", "混音", "母带", "词：", "曲：", "Composed by", "Written by", "Lyrics by"};
    for (const char* p : kPrefixes) {
        if (t.starts_with(p)) return true;
    }
    return t.front() == '{' && t.back() == '}';
}

void dropCreditAndBannerLines(RichLyrics& l, std::string_view title, std::string_view artist) {
    std::erase_if(l.lines, [&](const RichLine& line) { return isCreditLine(line.text); });
    if (!l.lines.empty() && !title.empty() && !artist.empty()) {
        const std::string first = foldLyricsTitle(ot::core::toUtf8(l.lines.front().text), true);
        if (!first.empty() && first.find(foldLyricsTitle(title, true)) != std::string::npos &&
            first.find(foldLyricsTitle(artist, false)) != std::string::npos && l.lines.front().words.empty()) {
            l.lines.erase(l.lines.begin());
        }
    }
}

std::string base64DecodeBytes(std::string_view in) {
    static const auto table = [] {
        std::array<int8_t, 256> t{};
        t.fill(-1);
        const char* alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) t[static_cast<uint8_t>(alpha[i])] = static_cast<int8_t>(i);
        t['-'] = 62;
        t['_'] = 63;
        return t;
    }();
    std::string out;
    out.reserve(in.size() * 3 / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (char c : in) {
        const int v = table[static_cast<uint8_t>(c)];
        if (v < 0) continue;
        buf = (buf << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buf >> bits) & 0xFF));
        }
    }
    return out;
}

bool decodeEnhancedLrcLine(std::string_view body, int64_t lineMs, std::wstring& plainOut,
                           std::vector<WordSpan>& wordsOut) {
    wordsOut.clear();
    struct Piece {
        int64_t timeMs = 0;
        std::string text;
        int64_t endMs = -1;
    };
    std::vector<Piece> pieces{{lineMs, {}}};
    bool hasWordMarks = false;
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] == '<') {
            const auto close = body.find('>', i + 1);
            if (close != std::string_view::npos) {
                const int64_t t = parseTimestampTagMs(body.substr(i + 1, close - i - 1));
                if (t >= 0) {
                    hasWordMarks = true;
                    if (!pieces.back().text.empty() && pieces.back().endMs < 0) pieces.back().endMs = t;
                    if (pieces.back().text.empty() && pieces.size() == 1) pieces.back().timeMs = t;
                    else pieces.push_back({t, {}});
                    i = close;
                    continue;
                }
            }
        }
        pieces.back().text.push_back(body[i]);
    }
    if (!hasWordMarks) {
        plainOut = trimWide(ot::core::toWide(trimAscii(body)));
        return false;
    }
    std::string combined;
    for (std::size_t idx = 0; idx < pieces.size(); ++idx) {
        if (pieces[idx].text.empty()) continue;
        combined += pieces[idx].text;
        WordSpan w;
        w.timeMs = pieces[idx].timeMs;
        w.endMs = pieces[idx].endMs;
        w.text = ot::core::toWide(pieces[idx].text);
        if (w.endMs < 0 && idx + 1 < pieces.size() && pieces[idx + 1].timeMs >= w.timeMs) {
            w.endMs = pieces[idx + 1].timeMs;
        }
        wordsOut.push_back(std::move(w));
    }
    plainOut = trimWide(ot::core::toWide(trimAscii(combined)));
    return !wordsOut.empty();
}

std::string buildRichPreview(const RichLyrics& l, std::size_t maxLines = 2) {
    std::string out;
    std::size_t count = 0;
    for (const auto& line : l.lines) {
        const std::wstring w = trimWide(line.text);
        if (w.empty()) continue;
        if (!out.empty()) out += " / ";
        out += ot::core::toUtf8(w);
        if (++count >= maxLines) break;
    }
    return out;
}

uint32_t readBeU32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint32_t readSynchsafe(const uint8_t* p) {
    return ((static_cast<uint32_t>(p[0]) & 0x7Fu) << 21) | ((static_cast<uint32_t>(p[1]) & 0x7Fu) << 14) |
           ((static_cast<uint32_t>(p[2]) & 0x7Fu) << 7) | (static_cast<uint32_t>(p[3]) & 0x7Fu);
}

std::wstring decodeId3String(uint8_t encoding, std::span<const uint8_t> data) {
    if (data.empty()) return {};
    if (encoding == 0) { // ISO-8859-1 / ANSI fallback
        std::wstring out;
        out.reserve(data.size());
        for (uint8_t b : data) out.push_back(static_cast<wchar_t>(b));
        return out;
    }
    if (encoding == 1 || encoding == 2) { // UTF-16
        bool be = (encoding == 2);
        std::size_t start = 0;
        if (data.size() >= 2) {
            if (data[0] == 0xFE && data[1] == 0xFF) {
                be = true;
                start = 2;
            } else if (data[0] == 0xFF && data[1] == 0xFE) {
                be = false;
                start = 2;
            }
        }
        std::wstring out;
        for (std::size_t i = start; i + 1 < data.size(); i += 2) {
            const uint16_t u = be ? static_cast<uint16_t>((data[i] << 8) | data[i + 1])
                                  : static_cast<uint16_t>(data[i] | (data[i + 1] << 8));
            if (u == 0) break;
            out.push_back(static_cast<wchar_t>(u));
        }
        return out;
    }
    std::size_t len = data.size();
    while (len > 0 && data[len - 1] == 0) --len;
    return ot::core::toWide(std::string_view(reinterpret_cast<const char*>(data.data()), len));
}

} // namespace

const std::vector<SourceInfo>& knownLyricsSources() {
    static const std::vector<SourceInfo> sources{
        {kSourceBetterLyrics, "BetterLyrics", true, true},
        {kSourceApple, "Apple Music", true, true},
        {kSourceLrclib, "LRCLIB", false, true},
        {kSourceSpotify, "Spotify", false, true},
        {kSourceKugou, "KuGou KRC", true, true},
        {kSourceNetease, "NetEase YRC", true, false},
    };
    return sources;
}

std::vector<SourceSetting> parseSourceOrder(std::string_view setting) {
    const auto& known = knownLyricsSources();
    auto knownIndex = [&](std::string_view id) -> int {
        for (std::size_t i = 0; i < known.size(); ++i) {
            if (id == known[i].id) return static_cast<int>(i);
        }
        return -1;
    };
    std::vector<SourceSetting> out;
    std::size_t start = 0;
    while (start <= setting.size()) {
        std::size_t comma = setting.find(',', start);
        if (comma == std::string_view::npos) comma = setting.size();
        std::string_view tok = trimAscii(setting.substr(start, comma - start));
        start = comma + 1;
        if (tok.empty()) continue;
        const bool on = tok.front() != '-';
        if (!on) tok = trimAscii(tok.substr(1));
        if (knownIndex(tok) < 0) continue;
        if (std::any_of(out.begin(), out.end(), [&](const SourceSetting& s) { return s.id == tok; })) continue;
        out.push_back({std::string(tok), on});
    }
    for (std::size_t i = 0; i < known.size(); ++i) {
        if (std::any_of(out.begin(), out.end(), [&](const SourceSetting& s) { return s.id == known[i].id; })) continue;
        out.insert(out.begin() + static_cast<std::ptrdiff_t>((std::min)(i, out.size())),
                   {known[i].id, known[i].defaultOn});
    }
    return out;
}

std::string formatSourceOrder(std::span<const SourceSetting> order) {
    std::string out;
    for (const auto& s : order) {
        if (!out.empty()) out.push_back(',');
        if (!s.on) out.push_back('-');
        out += s.id;
    }
    return out;
}

std::vector<std::string> enabledLyricsSources(std::string_view setting) {
    std::vector<std::string> out;
    for (const auto& s : parseSourceOrder(setting)) {
        if (s.on) out.push_back(s.id);
    }
    return out;
}

std::vector<std::string> defaultLyricsOrder() {
    return enabledLyricsSources("betterlyrics,apple,lrclib,spotify,kugou,-netease");
}

std::optional<RichLyrics> parseRichLrc(std::string_view utf8, std::string source) {
    if (utf8.starts_with("\xEF\xBB\xBF")) utf8.remove_prefix(3);
    if (trimAscii(utf8).empty()) return std::nullopt;

    RichLyrics out;
    out.source = std::move(source);
    int64_t offsetMs = 0;
    std::vector<RichLine> plainLines;

    std::size_t pos = 0;
    while (pos < utf8.size()) {
        std::size_t nl = utf8.find('\n', pos);
        if (nl == std::string_view::npos) nl = utf8.size();
        std::string_view line = utf8.substr(pos, nl - pos);
        if (line.ends_with('\r')) line.remove_suffix(1);
        pos = nl + 1;

        line = trimAscii(line);
        std::vector<int64_t> times;
        std::size_t cursor = 0;
        bool skippedMeta = false;
        while (cursor < line.size() && line[cursor] == '[') {
            const std::size_t close = line.find(']', cursor + 1);
            if (close == std::string_view::npos) break;
            const std::string_view tag = line.substr(cursor + 1, close - cursor - 1);
            if (const int64_t t = parseTimestampTagMs(tag); t >= 0) {
                times.push_back(t);
                cursor = close + 1;
                continue;
            }
            if (tag.starts_with("offset:") || tag.starts_with("OFFSET:")) {
                int64_t val = 0;
                std::string_view num = trimAscii(tag.substr(7));
                if (num.starts_with('+')) num.remove_prefix(1);
                if (std::from_chars(num.data(), num.data() + num.size(), val).ec == std::errc{})
                    offsetMs = std::clamp<int64_t>(val, -kMaxLyricsOffsetMs, kMaxLyricsOffsetMs);
                skippedMeta = true;
                cursor = close + 1;
                break;
            }
            const auto colon = tag.find(':');
            if (colon != std::string_view::npos && colon <= 4) {
                skippedMeta = true;
                cursor = close + 1;
                break;
            }
            break;
        }
        const std::string_view body = trimAscii(line.substr(cursor));
        if (times.empty()) {
            if (!skippedMeta && plainLines.size() < kMaxLyricsLinesCap) {
                RichLine pl;
                pl.text = ot::core::toWide(body);
                plainLines.push_back(std::move(pl));
            }
            continue;
        }
        for (int64_t rawT : times) {
            if (out.lines.size() >= kMaxLyricsLinesCap) break;
            RichLine rl;
            rl.timeMs = (std::max<int64_t>)(0, subSatInt64(rawT, offsetMs));
            if (decodeEnhancedLrcLine(body, rl.timeMs, rl.text, rl.words)) {
                out.wordSynced = true;
                if (rl.words.size() > kMaxWordsPerLineCap) rl.words.resize(kMaxWordsPerLineCap);
                for (auto& w : rl.words) {
                    w.timeMs = (std::max<int64_t>)(0, subSatInt64(w.timeMs, offsetMs));
                    if (w.endMs >= 0) w.endMs = (std::max<int64_t>)(w.timeMs, subSatInt64(w.endMs, offsetMs));
                }
            }
            out.lines.push_back(std::move(rl));
        }
    }

    if (!out.lines.empty()) {
        std::stable_sort(out.lines.begin(), out.lines.end(),
                         [](const RichLine& a, const RichLine& b) { return a.timeMs < b.timeMs; });
        out.synced = true;
        return out;
    }
    if (!plainLines.empty()) {
        out.synced = false;
        out.lines = std::move(plainLines);
        return out;
    }
    return std::nullopt;
}

std::optional<RichLyrics> parseTtml(std::string_view xml, std::string source, int* durationMs) {
    constexpr std::size_t kMaxTtmlBytes = 4 * 1024 * 1024;
    constexpr std::size_t kMaxTtmlLines = 10000;
    if (xml.empty() || xml.size() > kMaxTtmlBytes) return std::nullopt;
    RichLyrics out;
    out.source = std::move(source);

    auto getAttr = [](std::string_view attrs, std::string_view name) -> std::string {
        std::size_t pos = 0;
        while ((pos = attrs.find(name, pos)) != std::string_view::npos) {
            if (pos > 0 && !std::isspace(static_cast<unsigned char>(attrs[pos - 1])) && attrs[pos - 1] != ':') {
                pos += name.size();
                continue;
            }
            std::size_t eq = pos + name.size();
            while (eq < attrs.size() && std::isspace(static_cast<unsigned char>(attrs[eq]))) ++eq;
            if (eq >= attrs.size() || attrs[eq] != '=') {
                pos += name.size();
                continue;
            }
            std::size_t qStart = eq + 1;
            while (qStart < attrs.size() && attrs[qStart] != '"' && attrs[qStart] != '\'') ++qStart;
            if (qStart >= attrs.size()) break;
            char q = attrs[qStart];
            std::size_t qEnd = attrs.find(q, qStart + 1);
            if (qEnd == std::string_view::npos) break;
            return decodeXmlEntities(attrs.substr(qStart + 1, qEnd - qStart - 1));
        }
        return {};
    };

    if (durationMs) *durationMs = 0;
    if (const auto bodyPos = xml.find("<body"); bodyPos != std::string_view::npos) {
        if (const auto gt = xml.find('>', bodyPos); gt != std::string_view::npos) {
            const int64_t dur = parseTtmlClockMs(getAttr(xml.substr(bodyPos + 5, gt - bodyPos - 5), "dur"));
            if (dur > 0 && dur <= (std::numeric_limits<int>::max)() && durationMs) *durationMs = static_cast<int>(dur);
        }
    }

    bool wordTiming = false;
    if (xml.find("itunes:timing=\"Word\"") != std::string_view::npos ||
        xml.find("timing=\"Word\"") != std::string_view::npos) {
        wordTiming = true;
    }
    bool inHead = false;
    bool inP = false;
    int skipDepth = 0;
    bool inBg = false;
    int spanDepth = 0;
    bool activeWord = false;
    WordSpan currentWord;
    RichLine currentLine;
    std::string divAgent;
    std::string firstPersonAgent;

    std::size_t pos = 0;
    while (pos < xml.size()) {
        if (xml[pos] != '<') {
            std::size_t nextTag = xml.find('<', pos);
            if (nextTag == std::string_view::npos) nextTag = xml.size();
            if (inP && !inHead && skipDepth == 0) {
                const std::string text = decodeXmlEntities(xml.substr(pos, nextTag - pos));
                if (activeWord) {
                    currentWord.text += ot::core::toWide(text);
                } else {
                    const std::string_view tv = trimAscii(text);
                    std::wstring& dst = inBg ? currentLine.bgText : currentLine.text;
                    if (!tv.empty()) {
                        if (!dst.empty() && !std::iswspace(dst.back())) dst.push_back(L' ');
                        dst += ot::core::toWide(tv);
                    } else if (!text.empty() && !dst.empty() && !std::iswspace(dst.back())) {
                        dst.push_back(L' ');
                    }
                }
            }
            pos = nextTag;
            continue;
        }
        if (xml.substr(pos).starts_with("<!--")) {
            const auto endC = xml.find("-->", pos + 4);
            pos = endC == std::string_view::npos ? xml.size() : endC + 3;
            continue;
        }
        const auto gt = xml.find('>', pos + 1);
        if (gt == std::string_view::npos) break;
        std::string_view rawTag = trimAscii(xml.substr(pos + 1, gt - pos - 1));
        pos = gt + 1;
        if (rawTag.empty() || rawTag.front() == '?' || rawTag.front() == '!') continue;

        const bool closing = rawTag.front() == '/';
        const bool selfClose = !closing && rawTag.back() == '/';
        if (closing) rawTag.remove_prefix(1);
        if (selfClose) rawTag.remove_suffix(1);
        rawTag = trimAscii(rawTag);
        std::size_t sp = 0;
        while (sp < rawTag.size() && !std::isspace(static_cast<unsigned char>(rawTag[sp]))) ++sp;
        std::string_view name = rawTag.substr(0, sp);
        if (const auto colon = name.rfind(':'); colon != std::string_view::npos) name.remove_prefix(colon + 1);
        const std::string_view attrs = sp < rawTag.size() ? rawTag.substr(sp) : std::string_view{};

        if (!closing) {
            if (name == "tt") {
                if (out.language.empty()) out.language = getAttr(attrs, "lang");
            } else if (name == "head") {
                if (!selfClose) inHead = true;
            } else if (name == "div") {
                divAgent = getAttr(attrs, "agent");
            } else if (name == "p" && !inHead && !selfClose) {
                inP = true;
                skipDepth = 0;
                inBg = false;
                spanDepth = 0;
                activeWord = false;
                currentLine = {};
                currentLine.timeMs = parseTtmlClockMs(getAttr(attrs, "begin"));
                currentLine.endMs = parseTtmlClockMs(getAttr(attrs, "end"));
                std::string agent = getAttr(attrs, "agent");
                if (agent.empty()) agent = divAgent;
                if (!agent.empty()) {
                    if (agent.find("v1000") != std::string::npos || agent.find("group") != std::string::npos) {
                        currentLine.voice = LyricsVoice::Both;
                    } else {
                        if (firstPersonAgent.empty()) firstPersonAgent = agent;
                        currentLine.voice = (agent == firstPersonAgent) ? LyricsVoice::One : LyricsVoice::Two;
                    }
                }
            } else if (inP && name == "span") {
                ++spanDepth;
                const std::string role = getAttr(attrs, "role");
                if (role == "x-translation" || role == "x-roman") {
                    ++skipDepth;
                } else if (role == "x-bg") {
                    inBg = true;
                } else if (skipDepth == 0) {
                    const int64_t wb = parseTtmlClockMs(getAttr(attrs, "begin"));
                    const int64_t we = parseTtmlClockMs(getAttr(attrs, "end"));
                    if (wb >= 0) {
                        activeWord = true;
                        currentWord = {wb, we, {}};
                    }
                }
                if (selfClose) {
                    if (skipDepth > 0) --skipDepth;
                    inBg = false;
                    activeWord = false;
                    --spanDepth;
                }
            }
        } else {
            if (name == "head") {
                inHead = false;
            } else if (name == "div") {
                divAgent.clear();
            } else if (name == "p" && inP) {
                inP = false;
                currentLine.text = trimWide(currentLine.text);
                currentLine.bgText = trimWide(currentLine.bgText);
                if (currentLine.bgText.size() >= 2 && currentLine.bgText.front() == L'(' &&
                    currentLine.bgText.back() == L')') {
                    currentLine.bgText = trimWide(
                        std::wstring_view(currentLine.bgText).substr(1, currentLine.bgText.size() - 2));
                }
                if (currentLine.endMs > 0 && currentLine.endMs <= (std::numeric_limits<int>::max)() &&
                    durationMs && currentLine.endMs > *durationMs) {
                    *durationMs = static_cast<int>(currentLine.endMs);
                }
                if (!currentLine.words.empty()) wordTiming = true;
                if ((!currentLine.text.empty() || currentLine.timeMs >= 0) && out.lines.size() < kMaxTtmlLines) {
                    out.lines.push_back(std::move(currentLine));
                    if (out.lines.size() >= kMaxTtmlLines) break;
                }
            } else if (inP && name == "span") {
                if (activeWord) {
                    activeWord = false;
                    if (inBg) {
                        if (!currentLine.bgText.empty() && !std::iswspace(currentLine.bgText.back()) &&
                            !currentWord.text.empty() && !std::iswspace(currentWord.text.front()))
                            currentLine.bgText.push_back(L' ');
                        currentLine.bgText += currentWord.text;
                        currentLine.bgWords.push_back(std::move(currentWord));
                    } else {
                        if (!currentLine.text.empty() && !std::iswspace(currentLine.text.back()) &&
                            !currentWord.text.empty() && !std::iswspace(currentWord.text.front()))
                            currentLine.text.push_back(L' ');
                        currentLine.text += currentWord.text;
                        currentLine.words.push_back(std::move(currentWord));
                    }
                }
                if (skipDepth > 0) --skipDepth;
                if (spanDepth > 0) --spanDepth;
                if (spanDepth == 0) inBg = false;
            }
        }
    }

    if (out.lines.empty()) return std::nullopt;
    std::stable_sort(out.lines.begin(), out.lines.end(),
                     [](const RichLine& a, const RichLine& b) { return a.timeMs < b.timeMs; });
    out.synced = std::all_of(out.lines.begin(), out.lines.end(), [](const RichLine& l) { return l.timeMs >= 0; });
    out.wordSynced = wordTiming;
    if (!out.synced) {
        for (auto& l : out.lines) l.timeMs = l.endMs = -1;
    }
    return out;
}

std::optional<std::string> decryptKrc(std::string_view bytes) {
    static constexpr uint8_t kKey[16] = {
        0x40, 0x47, 0x61, 0x77, 0x5e, 0x32, 0x74, 0x47, 0x51, 0x36, 0x31, 0x2d, 0xce, 0xd2, 0x6e, 0x69};
    if (bytes.size() < 10 || !bytes.starts_with("krc1")) return std::nullopt;
    std::string xored(bytes.substr(4));
    for (std::size_t i = 0; i < xored.size(); ++i) {
        xored[i] = static_cast<char>(static_cast<uint8_t>(xored[i]) ^ kKey[i % 16]);
    }
    mz_stream stream{};
    if (::mz_inflateInit(&stream) != MZ_OK) return std::nullopt;
    stream.next_in = reinterpret_cast<const unsigned char*>(xored.data());
    stream.avail_in = static_cast<unsigned int>(xored.size());
    std::string out;
    std::array<unsigned char, 16384> chunk{};
    constexpr std::size_t kMaxOut = 4u * 1024u * 1024u;
    int status = MZ_OK;
    do {
        stream.next_out = chunk.data();
        stream.avail_out = static_cast<unsigned int>(chunk.size());
        status = ::mz_inflate(&stream, MZ_NO_FLUSH);
        if (status != MZ_OK && status != MZ_STREAM_END) {
            ::mz_inflateEnd(&stream);
            return std::nullopt;
        }
        const std::size_t produced = chunk.size() - stream.avail_out;
        if (out.size() + produced > kMaxOut) {
            ::mz_inflateEnd(&stream);
            return std::nullopt;
        }
        out.append(reinterpret_cast<const char*>(chunk.data()), produced);
    } while (status != MZ_STREAM_END);
    ::mz_inflateEnd(&stream);
    return out;
}

std::optional<RichLyrics> parseKrc(std::string_view text) {
    RichLyrics out;
    out.source = kSourceKugou;
    int64_t offsetMs = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        std::string_view line = trimAscii(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.size() < 3 || line.front() != '[') continue;
        const auto close = line.find(']');
        if (close == std::string_view::npos) continue;
        const std::string_view tag = line.substr(1, close - 1);
        if (tag.starts_with("offset:") || tag.starts_with("OFFSET:")) {
            int64_t val = 0;
            if (std::from_chars(tag.data() + 7, tag.data() + tag.size(), val).ec == std::errc{})
                offsetMs = std::clamp<int64_t>(val, -kMaxLyricsOffsetMs, kMaxLyricsOffsetMs);
            continue;
        }
        const auto comma = tag.find(',');
        if (comma == std::string_view::npos) continue;
        int64_t startMs = 0, durMs = 0;
        if (std::from_chars(tag.data(), tag.data() + comma, startMs).ec != std::errc{}) continue;
        std::from_chars(tag.data() + comma + 1, tag.data() + tag.size(), durMs);
        if (out.lines.size() >= kMaxLyricsLinesCap) break;

        RichLine rl;
        rl.timeMs = (std::max<int64_t>)(0, addSatInt64(startMs, offsetMs));
        rl.endMs = durMs > 0 ? addSatInt64(rl.timeMs, durMs) : -1;
        const std::string_view body = line.substr(close + 1);
        std::size_t b = 0;
        while (b < body.size()) {
            const auto lt = body.find('<', b);
            if (lt == std::string_view::npos) break;
            const auto gt = body.find('>', lt + 1);
            if (gt == std::string_view::npos) break;
            const std::string_view wTag = body.substr(lt + 1, gt - lt - 1);
            const auto c1 = wTag.find(',');
            const auto c2 = c1 == std::string_view::npos ? std::string_view::npos : wTag.find(',', c1 + 1);
            int64_t wOff = 0, wDur = 0;
            if (c1 != std::string_view::npos &&
                std::from_chars(wTag.data(), wTag.data() + c1, wOff).ec == std::errc{}) {
                std::from_chars(wTag.data() + c1 + 1,
                                wTag.data() + (c2 == std::string_view::npos ? wTag.size() : c2), wDur);
                const auto nextLt = body.find('<', gt + 1);
                const std::string_view wRaw =
                    body.substr(gt + 1, (nextLt == std::string_view::npos ? body.size() : nextLt) - (gt + 1));
                const std::wstring wText = ot::core::toWide(decodeXmlEntities(wRaw));
                rl.text += wText;
                if (rl.words.size() < kMaxWordsPerLineCap) {
                    const int64_t wTime = (std::max<int64_t>)(0, addSatInt64(rl.timeMs, wOff));
                    rl.words.push_back({wTime, wDur > 0 ? addSatInt64(wTime, wDur) : -1, wText});
                }
                out.wordSynced = true;
                b = nextLt == std::string_view::npos ? body.size() : nextLt;
            } else {
                b = gt + 1;
            }
        }
        if (rl.words.empty()) rl.text = trimWide(ot::core::toWide(decodeXmlEntities(body)));
        else rl.text = trimWide(rl.text);
        if (!isCreditLine(rl.text)) out.lines.push_back(std::move(rl));
    }
    if (out.lines.empty()) return std::nullopt;
    out.synced = true;
    return out;
}

std::optional<RichLyrics> parseYrc(std::string_view text) {
    RichLyrics out;
    out.source = kSourceNetease;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        std::string_view line = trimAscii(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line.front() == '{') continue;
        if (line.front() != '[') continue;
        const auto close = line.find(']');
        if (close == std::string_view::npos) continue;
        const std::string_view tag = line.substr(1, close - 1);
        const auto comma = tag.find(',');
        if (comma == std::string_view::npos) continue;
        int64_t startMs = 0, durMs = 0;
        if (std::from_chars(tag.data(), tag.data() + comma, startMs).ec != std::errc{}) continue;
        std::from_chars(tag.data() + comma + 1, tag.data() + tag.size(), durMs);
        if (out.lines.size() >= kMaxLyricsLinesCap) break;

        RichLine rl;
        rl.timeMs = (std::max<int64_t>)(0, startMs);
        rl.endMs = durMs > 0 ? addSatInt64(rl.timeMs, durMs) : -1;
        const std::string_view body = line.substr(close + 1);
        std::size_t b = 0;
        while (b < body.size()) {
            const auto lp = body.find('(', b);
            if (lp == std::string_view::npos) break;
            const auto rp = body.find(')', lp + 1);
            if (rp == std::string_view::npos) break;
            const std::string_view wTag = body.substr(lp + 1, rp - lp - 1);
            const auto c1 = wTag.find(',');
            const auto c2 = c1 == std::string_view::npos ? std::string_view::npos : wTag.find(',', c1 + 1);
            int64_t wStart = 0, wDur = 0;
            if (c1 != std::string_view::npos &&
                std::from_chars(wTag.data(), wTag.data() + c1, wStart).ec == std::errc{}) {
                std::from_chars(wTag.data() + c1 + 1,
                                wTag.data() + (c2 == std::string_view::npos ? wTag.size() : c2), wDur);
                const auto nextLp = body.find('(', rp + 1);
                const std::string_view wRaw =
                    body.substr(rp + 1, (nextLp == std::string_view::npos ? body.size() : nextLp) - (rp + 1));
                const std::wstring wText = ot::core::toWide(wRaw);
                rl.text += wText;
                if (rl.words.size() < kMaxWordsPerLineCap) {
                    const int64_t wTime = (std::max<int64_t>)(0, wStart);
                    rl.words.push_back({wTime, wDur > 0 ? addSatInt64(wTime, wDur) : -1, wText});
                }
                out.wordSynced = true;
                b = nextLp == std::string_view::npos ? body.size() : nextLp;
            } else {
                b = rp + 1;
            }
        }
        rl.text = trimWide(rl.text);
        if (!isCreditLine(rl.text)) out.lines.push_back(std::move(rl));
    }
    if (out.lines.empty()) return std::nullopt;
    out.synced = true;
    return out;
}

std::optional<RichLyrics> parseSpotifyLyricsJson(std::string_view jsonText) {
    const json root = json::parse(jsonText, nullptr, false);
    if (!root.is_object()) return std::nullopt;
    const json* obj = &root;
    if (const auto it = root.find("lyrics"); it != root.end() && it->is_object()) obj = &(*it);
    const auto linesIt = obj->find("lines");
    if (linesIt == obj->end() || !linesIt->is_array() || linesIt->empty()) return std::nullopt;

    RichLyrics out;
    out.source = kSourceSpotify;
    out.language = ot::core::jsonStr(*obj, "language");
    const std::string syncType = ot::core::jsonStr(*obj, "syncType");
    out.synced = (syncType == "LINE_SYNCED");
    for (const auto& item : *linesIt) {
        if (!item.is_object()) continue;
        if (out.lines.size() >= 5000) break;
        RichLine rl;
        if (out.synced) {
            const std::string msText = ot::core::jsonStr(item, "startTimeMs", "0");
            int64_t ms = 0;
            const auto [ptr, ec] = std::from_chars(msText.data(), msText.data() + msText.size(), ms);
            rl.timeMs = (ec == std::errc{} && ptr == msText.data() + msText.size() && ms >= 0) ? ms : 0;
        }
        rl.text = trimWide(ot::core::toWide(ot::core::jsonStr(item, "words")));
        out.lines.push_back(std::move(rl));
    }
    if (out.lines.empty()) return std::nullopt;
    return out;
}

std::string serializeRichLrc(const RichLyrics& lyrics, std::string_view title, std::string_view artist,
                             std::string_view album) {
    std::string out;
    if (!title.empty()) out += "[ti:" + std::string(title) + "]\n";
    if (!artist.empty()) out += "[ar:" + std::string(artist) + "]\n";
    if (!album.empty()) out += "[al:" + std::string(album) + "]\n";
    for (const auto& line : lyrics.lines) {
        if (line.timeMs >= 0) {
            const int64_t totalCs = (line.timeMs + 5) / 10;
            const int64_t mins = totalCs / 6000;
            const int64_t secs = (totalCs / 100) % 60;
            const int64_t cs = totalCs % 100;
            char buf[32]{};
            std::snprintf(buf, sizeof(buf), "[%02lld:%02lld.%02lld]", mins, secs, cs);
            out += buf;
        }
        if (!line.words.empty()) {
            for (const auto& w : line.words) {
                if (w.timeMs >= 0) {
                    const int64_t wCs = (w.timeMs + 5) / 10;
                    char wbuf[32]{};
                    std::snprintf(wbuf, sizeof(wbuf), "<%02lld:%02lld.%02lld>", wCs / 6000, (wCs / 100) % 60,
                                  wCs % 100);
                    out += wbuf;
                }
                out += ot::core::toUtf8(w.text);
            }
        } else {
            out += ot::core::toUtf8(line.text);
        }
        out.push_back('\n');
    }
    return out;
}

std::optional<RichLyrics> readId3v2Lyrics(std::span<const uint8_t> bytes) {
    if (bytes.size() < 10 || bytes[0] != 'I' || bytes[1] != 'D' || bytes[2] != '3') return std::nullopt;
    const uint8_t verMajor = bytes[3];
    if (verMajor != 3 && verMajor != 4) return std::nullopt;
    const uint8_t flags = bytes[5];
    const uint32_t tagSize = readSynchsafe(&bytes[6]);
    const std::size_t limit = (std::min<std::size_t>)(bytes.size(), 10u + static_cast<std::size_t>(tagSize));
    std::size_t pos = 10;
    if ((flags & 0x40) != 0 && limit - pos >= 4) { // extended header
        const uint32_t extSize = (verMajor >= 4) ? readSynchsafe(&bytes[pos]) : readBeU32(&bytes[pos]);
        const uint64_t extSkip = (verMajor >= 4) ? static_cast<uint64_t>(extSize) : (static_cast<uint64_t>(extSize) + 4u);
        if (extSkip > limit - pos) return std::nullopt;
        pos += static_cast<std::size_t>(extSkip);
    }

    std::optional<RichLyrics> syltFound;
    std::optional<RichLyrics> usltFound;
    while (pos <= limit && limit - pos >= 10 && bytes[pos] != 0) {
        const std::string id(reinterpret_cast<const char*>(&bytes[pos]), 4);
        const uint32_t frameSize = (verMajor >= 4) ? readSynchsafe(&bytes[pos + 4]) : readBeU32(&bytes[pos + 4]);
        pos += 10;
        if (frameSize == 0 || frameSize > limit - pos) break;
        const std::span<const uint8_t> payload = bytes.subspan(pos, frameSize);
        pos += frameSize;

        if (id == "USLT" && payload.size() > 4 && !usltFound) {
            const uint8_t enc = payload[0];
            std::size_t txtStart = 4;
            if (enc == 1 || enc == 2) {
                while (txtStart + 1 < payload.size() && (payload[txtStart] != 0 || payload[txtStart + 1] != 0))
                    txtStart += 2;
                txtStart += 2;
            } else {
                while (txtStart < payload.size() && payload[txtStart] != 0) ++txtStart;
                ++txtStart;
            }
            if (txtStart < payload.size()) {
                const std::wstring w = decodeId3String(enc, payload.subspan(txtStart));
                if (auto parsed = parseRichLrc(ot::core::toUtf8(w), kSourceTag)) usltFound = std::move(parsed);
            }
        } else if (id == "SYLT" && payload.size() > 6 && !syltFound) {
            const uint8_t enc = payload[0];
            const uint8_t timeFmt = payload[4]; // 2 = milliseconds
            std::size_t p = 6;
            if (enc == 1 || enc == 2) {
                while (p + 1 < payload.size() && (payload[p] != 0 || payload[p + 1] != 0)) p += 2;
                p += 2;
            } else {
                while (p < payload.size() && payload[p] != 0) ++p;
                ++p;
            }
            RichLyrics res;
            res.source = kSourceTag;
            res.synced = (timeFmt == 2);
            while (p < payload.size() && res.lines.size() < kMaxLyricsLinesCap) {
                const std::size_t start = p;
                if (enc == 1 || enc == 2) {
                    while (p + 1 < payload.size() && (payload[p] != 0 || payload[p + 1] != 0)) p += 2;
                    if (p + 6 > payload.size()) break;
                    const std::wstring text = decodeId3String(enc, payload.subspan(start, p - start));
                    p += 2;
                    const uint32_t ts = readBeU32(&payload[p]);
                    p += 4;
                    res.lines.push_back({res.synced ? static_cast<int64_t>(ts) : -1, -1, trimWide(text)});
                } else {
                    while (p < payload.size() && payload[p] != 0) ++p;
                    if (p + 5 > payload.size()) break;
                    const std::wstring text = decodeId3String(enc, payload.subspan(start, p - start));
                    p += 1;
                    const uint32_t ts = readBeU32(&payload[p]);
                    p += 4;
                    res.lines.push_back({res.synced ? static_cast<int64_t>(ts) : -1, -1, trimWide(text)});
                }
            }
            if (!res.lines.empty()) syltFound = std::move(res);
        }
    }
    return syltFound ? syltFound : usltFound;
}

std::optional<RichLyrics> readMp4Lyrics(std::span<const uint8_t> bytes) {
    // Locate canonical iTunes metadata atom sequence \xA9lyr -> data
    static constexpr std::array<uint8_t, 4> kLyrAtom{0xA9, 'l', 'y', 'r'};
    for (std::size_t i = 4; i + 24 < bytes.size(); ++i) {
        if (bytes[i] != kLyrAtom[0] || bytes[i + 1] != kLyrAtom[1] || bytes[i + 2] != kLyrAtom[2] ||
            bytes[i + 3] != kLyrAtom[3]) {
            continue;
        }
        const uint32_t atomSize = readBeU32(&bytes[i - 4]);
        if (atomSize < 24 || atomSize > bytes.size() - (i - 4)) continue;
        if (bytes.size() - i > 16 && std::memcmp(&bytes[i + 8], "data", 4) == 0) {
            const uint32_t dataSize = readBeU32(&bytes[i + 4]);
            const uint32_t dataType = readBeU32(&bytes[i + 12]);
            if (dataType == 1 && dataSize > 16 && dataSize <= bytes.size() - (i + 4)) {
                const std::string_view txt(reinterpret_cast<const char*>(&bytes[i + 20]), dataSize - 16);
                if (auto parsed = parseRichLrc(txt, kSourceTag)) return parsed;
            }
        }
    }
    return std::nullopt;
}

std::optional<RichLyrics> readLocalEmbeddedLyrics(const fs::path& audioPath) {
    if (audioPath.empty()) return std::nullopt;
    std::error_code ec;
    fs::path sidecar = audioPath;
    sidecar.replace_extension(L".lrc");
    if (fs::exists(sidecar, ec) && !ec) {
        if (const auto raw = ot::core::readFileUtf8(sidecar)) {
            if (auto parsed = parseRichLrc(*raw, kSourceFile)) return parsed;
        }
    }
    if (!fs::exists(audioPath, ec) || ec) return std::nullopt;

    {
        std::ifstream in(audioPath, std::ios::binary);
        if (in) {
            const std::size_t maxHead = 512u * 1024u;
            std::vector<uint8_t> buf(maxHead);
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            buf.resize(static_cast<std::size_t>(in.gcount()));
            if (auto id3 = readId3v2Lyrics(buf)) return id3;
            if (auto mp4 = readMp4Lyrics(buf)) return mp4;
        }
    }

    // Fallback via Windows Shell Property System (M4A/FLAC/WMA System.Music.Lyrics)
    const HRESULT co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IPropertyStore> store;
    std::optional<RichLyrics> shellRes;
    if (SUCCEEDED(::SHGetPropertyStoreFromParsingName(audioPath.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store)))) {
        PROPVARIANT pv{};
        if (SUCCEEDED(store->GetValue(PKEY_Music_Lyrics, &pv))) {
            if (pv.vt == VT_LPWSTR && pv.pwszVal) {
                shellRes = parseRichLrc(ot::core::toUtf8(pv.pwszVal), kSourceTag);
            }
            ::PropVariantClear(&pv);
        }
    }
    if (SUCCEEDED(co)) ::CoUninitialize();
    return shellRes;
}

std::vector<SyncLine> toSyncLines(const RichLyrics& lyrics) {
    std::vector<SyncLine> out;
    out.reserve(lyrics.lines.size());
    for (const auto& l : lyrics.lines) {
        SyncLine s;
        if (l.timeMs >= 0) s.timestampMs = l.timeMs;
        s.text = l.text;
        out.push_back(std::move(s));
    }
    return out;
}

RichLyrics fromSyncLines(std::span<const SyncLine> lines, std::string source) {
    RichLyrics out;
    out.source = std::move(source);
    bool anyTimed = false;
    for (const auto& l : lines) {
        RichLine rl;
        if (l.timestampMs) {
            rl.timeMs = *l.timestampMs;
            anyTimed = true;
        }
        rl.text = l.text;
        out.lines.push_back(std::move(rl));
    }
    out.synced = anyTimed;
    return out;
}

int activeRichLineIndex(const RichLyrics& lyrics, int64_t adjustedPosMs) {
    if (!lyrics.synced || lyrics.lines.empty()) return -1;
    int active = -1;
    for (int i = 0; i < static_cast<int>(lyrics.lines.size()); ++i) {
        const auto& l = lyrics.lines[static_cast<std::size_t>(i)];
        if (l.timeMs >= 0 && l.timeMs <= adjustedPosMs) active = i;
        else if (l.timeMs > adjustedPosMs) break;
    }
    return active;
}

float karaokeCharProgress(const RichLyrics& lyrics, std::size_t lineIndex, int64_t adjustedPosMs, bool smooth) {
    if (lineIndex >= lyrics.lines.size()) return 0.0f;
    const auto& line = lyrics.lines[lineIndex];
    if (line.text.empty()) return 0.0f;
    const float len = static_cast<float>(line.text.size());
    if (line.timeMs < 0) return 0.0f;
    if (adjustedPosMs < line.timeMs) return 0.0f;

    int64_t lineEnd = line.endMs;
    if (lineEnd <= line.timeMs) {
        if (lineIndex + 1 < lyrics.lines.size() && lyrics.lines[lineIndex + 1].timeMs > line.timeMs) {
            lineEnd = lyrics.lines[lineIndex + 1].timeMs;
        } else {
            lineEnd = line.timeMs + 6000;
        }
    }
    if (adjustedPosMs >= lineEnd) return len;

    if (!line.words.empty()) {
        std::size_t charOffset = 0;
        for (std::size_t wi = 0; wi < line.words.size(); ++wi) {
            const auto& w = line.words[wi];
            const std::size_t wLen = w.text.size();
            const int64_t wEnd = w.endMs > w.timeMs
                                     ? w.endMs
                                     : (wi + 1 < line.words.size() && line.words[wi + 1].timeMs > w.timeMs
                                            ? line.words[wi + 1].timeMs
                                            : lineEnd);
            if (adjustedPosMs < w.timeMs) return static_cast<float>(charOffset);
            if (adjustedPosMs < wEnd && wEnd > w.timeMs) {
                if (!smooth) return static_cast<float>(charOffset + wLen);
                const float frac = static_cast<float>(adjustedPosMs - w.timeMs) / static_cast<float>(wEnd - w.timeMs);
                return static_cast<float>(charOffset) + std::clamp(frac, 0.0f, 1.0f) * static_cast<float>(wLen);
            }
            charOffset += wLen;
        }
        return static_cast<float>((std::min)(charOffset, line.text.size()));
    }

    if (!smooth) return len;
    const float frac = static_cast<float>(adjustedPosMs - line.timeMs) / static_cast<float>(lineEnd - line.timeMs);
    return std::clamp(frac, 0.0f, 1.0f) * len;
}

std::string foldLyricsTitle(std::string_view text, bool dropBrackets) {
    std::string raw(text);
    if (dropBrackets) raw = stripParensTail(raw);
    return ot::core::foldForSearch(raw);
}

bool looksLikeLyricsQuery(std::wstring_view query) {
    int words = 0;
    int letters = 0;
    bool inWord = false;
    for (wchar_t c : query) {
        if (isLetterOrDigitW(c)) {
            ++letters;
            if (!inWord) {
                ++words;
                inWord = true;
            }
        } else if (std::iswspace(c)) {
            inWord = false;
        }
    }
    return words >= 3 || letters >= 18;
}

std::pair<std::wstring, std::vector<std::pair<uint32_t, uint32_t>>>
bestLyricsSnippet(std::wstring_view value, const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
    struct Span {
        uint32_t start = 0, end = 0, marked = 0;
    };
    std::vector<Span> lines;
    std::size_t lineStart = 0;
    for (std::size_t i = 0; i <= value.size(); ++i) {
        if (i == value.size() || value[i] == L'\n') {
            lines.push_back({static_cast<uint32_t>(lineStart), static_cast<uint32_t>(i), 0});
            lineStart = i + 1;
        }
    }
    for (auto& l : lines) {
        for (const auto& [a, b] : ranges) {
            const uint32_t s = (std::max)(a, l.start);
            const uint32_t e = (std::min)(b, l.end);
            if (e > s) l.marked += e - s;
        }
    }
    std::size_t bestIdx = 0, bestCount = 1;
    uint32_t bestMarks = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].marked > bestMarks) {
            bestIdx = i;
            bestCount = 1;
            bestMarks = lines[i].marked;
        }
        if (i + 1 < lines.size() && lines[i].marked > 0 && lines[i + 1].marked > 0 &&
            lines[i].marked + lines[i + 1].marked > bestMarks) {
            bestIdx = i;
            bestCount = 2;
            bestMarks = lines[i].marked + lines[i + 1].marked;
        }
    }
    if (bestMarks == 0) {
        for (const auto& l : lines) {
            const std::wstring trimmed = trimWide(value.substr(l.start, l.end - l.start));
            if (!trimmed.empty()) return {trimmed, {}};
        }
        return {};
    }
    std::wstring out;
    std::vector<std::pair<uint32_t, uint32_t>> marks;
    for (std::size_t k = bestIdx; k < bestIdx + bestCount && k < lines.size(); ++k) {
        uint32_t s = lines[k].start;
        uint32_t e = lines[k].end;
        while (s < e && std::iswspace(value[s])) ++s;
        while (e > s && std::iswspace(value[e - 1])) --e;
        if (s == e) continue;
        if (!out.empty()) out += L" / ";
        const uint32_t base = static_cast<uint32_t>(out.size());
        out.append(value.substr(s, e - s));
        for (const auto& [a, b] : ranges) {
            const uint32_t rs = (std::max)(a, s);
            const uint32_t re = (std::min)(b, e);
            if (re > rs) marks.push_back({base + (rs - s), base + (re - s)});
        }
    }
    return {out, marks};
}

std::vector<GeniusMatch> parseGeniusLyricSearch(std::string_view body) {
    std::vector<GeniusMatch> out;
    const json root = json::parse(body, nullptr, false);
    if (!root.is_object()) return out;
    const auto resp = root.find("response");
    if (resp == root.end() || !resp->is_object()) return out;
    const auto sections = resp->find("sections");
    if (sections == resp->end() || !sections->is_array()) return out;

    for (const auto& section : *sections) {
        const auto hits = section.find("hits");
        if (!section.is_object() || hits == section.end() || !hits->is_array()) continue;
        for (const auto& h : *hits) {
            if (!h.is_object()) continue;
            const std::string hitType = jsonStr(h, "type");
            if (!hitType.empty() && hitType != "song" && hitType != "lyric") continue;
            const auto resIt = h.find("result");
            if (resIt == h.end() || !resIt->is_object()) continue;
            const json& r = *resIt;
            if (jsonFlag(r, "instrumental")) continue;
            GeniusMatch m;
            m.title = jsonStr(r, "title");
            if (const auto pa = r.find("primary_artist"); pa != r.end() && pa->is_object())
                m.mainArtist = jsonStr(*pa, "name");
            m.artist = jsonStr(r, "primary_artist_names");
            if (m.artist.empty()) m.artist = jsonStr(r, "artist_names");
            if (m.mainArtist.empty()) m.mainArtist = m.artist;
            if (m.title.empty() || m.mainArtist.empty() || m.mainArtist.starts_with("Genius ") ||
                m.mainArtist == "Genius") {
                continue;
            }
            m.imageUrl = jsonStr(r, "song_art_image_thumbnail_url");
            if (m.imageUrl.find("default_cover") != std::string::npos) m.imageUrl.clear();
            m.exactWords = static_cast<int>(std::clamp<int64_t>(jsonInt(h, "nb_exact_words"), 0, 1000000));
            m.typos = static_cast<int>(std::clamp<int64_t>(jsonInt(h, "nb_typos"), 0, 1000000));
            if (const auto st = r.find("stats"); st != r.end() && st->is_object())
                m.popularity = jsonInt(*st, "pageviews");
            if (const auto hl = h.find("highlights"); hl != h.end() && hl->is_array()) {
                for (const auto& x : *hl) {
                    if (!x.is_object() || jsonStr(x, "property") != "lyrics") continue;
                    std::vector<std::pair<uint32_t, uint32_t>> ranges;
                    if (const auto rgs = x.find("ranges"); rgs != x.end() && rgs->is_array()) {
                        for (const auto& y : *rgs) {
                            const int64_t a = jsonInt(y, "start", -1);
                            const int64_t b = jsonInt(y, "end", -1);
                            if (a >= 0 && b > a && b <= UINT32_MAX) ranges.push_back({static_cast<uint32_t>(a), static_cast<uint32_t>(b)});
                        }
                    }
                    auto [text, marks] = bestLyricsSnippet(ot::core::toWide(jsonStr(x, "value")), ranges);
                    m.snippet = ot::core::toUtf8(text);
                    m.highlights = std::move(marks);
                    break;
                }
            }
            out.push_back(std::move(m));
        }
    }
    if (out.empty()) return out;
    auto quality = [](const GeniusMatch& m) { return m.exactWords * 2 - m.typos; };
    const int bestQ = quality(*std::max_element(
        out.begin(), out.end(), [&](const GeniusMatch& a, const GeniusMatch& b) { return quality(a) < quality(b); }));
    std::erase_if(out, [&](const GeniusMatch& m) { return quality(m) < bestQ - 2; });
    std::stable_sort(out.begin(), out.end(), [&](const GeniusMatch& a, const GeniusMatch& b) {
        if (quality(a) != quality(b)) return quality(a) > quality(b);
        return a.popularity > b.popularity;
    });
    return out;
}

std::optional<std::vector<GeniusMatch>> searchGeniusLyrics(std::string_view query, const HttpGetFn& transport) {
    const std::string_view q = trimAscii(query);
    if (q.empty()) return std::vector<GeniusMatch>{};
    const auto resp = performGet("https://genius.com/api/search/lyric?q=" + ot::core::urlEncode(q) + "&per_page=10",
                                 {{"Accept", "application/json"}}, transport);
    if (!resp.ok()) return std::nullopt;
    return parseGeniusLyricSearch(resp.body);
}

std::vector<LyricsHit> parseLrclibSearch(std::string_view body) {
    std::vector<LyricsHit> hits;
    const json arr = json::parse(body, nullptr, false);
    if (!arr.is_array()) return hits;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        LyricsHit h;
        h.id = jsonInt(item, "id");
        h.title = jsonStr(item, "trackName");
        h.artist = jsonStr(item, "artistName");
        h.album = jsonStr(item, "albumName");
        const double duration = jsonNum(item, "duration");
        h.durationSec = std::isfinite(duration) && duration >= 0 && duration <= (std::numeric_limits<int>::max)()
                            ? static_cast<int>(std::llround(duration)) : 0;
        h.instrumental = jsonFlag(item, "instrumental");
        h.source = kSourceLrclib;
        const std::string synced = jsonStr(item, "syncedLyrics");
        const std::string plain = jsonStr(item, "plainLyrics");
        if (h.instrumental) {
            h.lyrics.instrumental = true;
            h.lyrics.source = kSourceLrclib;
            h.lyrics.lrclibId = h.id;
            hits.push_back(std::move(h));
        } else if (!synced.empty()) {
            if (auto l = parseRichLrc(synced, kSourceLrclib)) {
                l->lrclibId = h.id;
                h.synced = l->synced;
                h.preview = buildRichPreview(*l);
                h.lyrics = std::move(*l);
                hits.push_back(std::move(h));
            }
        } else if (!plain.empty()) {
            if (auto l = parseRichLrc(plain, kSourceLrclib)) {
                l->lrclibId = h.id;
                h.synced = false;
                h.preview = buildRichPreview(*l);
                h.lyrics = std::move(*l);
                hits.push_back(std::move(h));
            }
        }
    }
    return hits;
}

void rankLyricsHits(std::vector<LyricsHit>& hits, int durationSec) {
    if (durationSec <= 0) return;
    std::stable_sort(hits.begin(), hits.end(), [durationSec](const LyricsHit& a, const LyricsHit& b) {
        const int da = a.durationSec > 0 ? std::abs(a.durationSec - durationSec) : 9999;
        const int db = b.durationSec > 0 ? std::abs(b.durationSec - durationSec) : 9999;
        const bool closeA = da <= 5;
        const bool closeB = db <= 5;
        if (closeA != closeB) return closeA > closeB;
        if (a.synced != b.synced) return a.synced > b.synced;
        return da < db;
    });
}

std::optional<std::vector<LyricsHit>> searchLrclib(std::string_view query, int durationSec,
                                                   const HttpGetFn& transport) {
    const std::string_view q = trimAscii(query);
    if (q.empty()) return std::vector<LyricsHit>{};
    const auto resp = performGet("https://lrclib.net/api/search?q=" + ot::core::urlEncode(q),
                                 {{"User-Agent", kLrclibAgent}, {"Accept", "application/json"}}, transport);
    if (!resp.ok()) return std::nullopt;
    auto hits = parseLrclibSearch(resp.body);
    rankLyricsHits(hits, durationSec);
    return hits;
}

ProviderReply fetchLrclibById(int64_t id, const HttpGetFn& transport) {
    if (id <= 0) return {ProviderStatus::NotFound, {}};
    const auto resp = performGet("https://lrclib.net/api/get/" + std::to_string(id),
                                 {{"User-Agent", kLrclibAgent}, {"Accept", "application/json"}}, transport);
    if (resp.status == 404) return {ProviderStatus::NotFound, {}};
    if (!resp.ok()) return {ProviderStatus::Failed, {}};
    const auto hits = parseLrclibSearch("[" + resp.body + "]");
    if (hits.empty()) return {ProviderStatus::NotFound, {}};
    return {ProviderStatus::Found, hits.front().lyrics};
}

namespace {

ProviderReply fetchLrclibForTrack(const LyricsQuery& q, const HttpGetFn& transport) {
    if (q.title.empty()) return {ProviderStatus::NotFound, {}};
    std::string url = "https://lrclib.net/api/get?track_name=" + ot::core::urlEncode(q.title) +
                      "&artist_name=" + ot::core::urlEncode(q.artist);
    if (!q.album.empty()) url += "&album_name=" + ot::core::urlEncode(q.album);
    if (q.durationSec > 0) url += "&duration=" + std::to_string(q.durationSec);
    const auto resp = performGet(url, {{"User-Agent", kLrclibAgent}, {"Accept", "application/json"}}, transport);
    if (resp.ok()) {
        if (auto hits = parseLrclibSearch("[" + resp.body + "]"); !hits.empty())
            return {ProviderStatus::Found, hits.front().lyrics};
    }
    if (auto hits = searchLrclib(q.title + " " + q.artist, q.durationSec, transport)) {
        for (const auto& h : *hits) {
            if (scoreCandidateMatch(q, h.title, h.artist, static_cast<int64_t>(h.durationSec) * 1000) >= 0) {
                return {ProviderStatus::Found, h.lyrics};
            }
        }
        return {ProviderStatus::NotFound, {}};
    }
    return {ProviderStatus::Failed, {}};
}

ProviderReply fetchBetterLyrics(const LyricsQuery& q, const HttpGetFn& transport) {
    if (q.title.empty()) return {ProviderStatus::NotFound, {}};
    std::string qs = "s=" + ot::core::urlEncode(q.title) + "&a=" + ot::core::urlEncode(q.artist);
    if (!q.album.empty()) qs += "&al=" + ot::core::urlEncode(q.album);
    if (q.durationSec > 0) qs += "&d=" + std::to_string(q.durationSec);
    bool hadTransientFailure = false;
    for (const char* host : {"https://api.betterlyrics.org", "https://lyrics-api.boidu.dev"}) {
        const auto resp = performGet(std::string(host) + "/getLyrics?" + qs, {{"Accept", "application/json"}}, transport);
        if (resp.status == 404 || resp.status == 401) continue;
        if (!resp.ok()) {
            hadTransientFailure = true;
            continue;
        }
        const json j = json::parse(resp.body, nullptr, false);
        const std::string ttml = jsonStr(j, "ttml");
        if (ttml.empty()) continue;
        if (auto l = parseTtml(ttml, kSourceBetterLyrics)) return {ProviderStatus::Found, std::move(*l)};
    }
    return {hadTransientFailure ? ProviderStatus::Failed : ProviderStatus::NotFound, {}};
}

ProviderReply fetchApplePaxsenix(const LyricsQuery& q, const HttpGetFn& transport) {
    if (q.title.empty()) return {ProviderStatus::NotFound, {}};
    const std::string searchUrl =
        "https://itunes.apple.com/search?term=" + ot::core::urlEncode(q.title + " " + q.artist) + "&entity=song&limit=5";
    const auto sResp = performGet(searchUrl, {{"Accept", "application/json"}}, transport);
    if (!sResp.ok()) return {ProviderStatus::Failed, {}};
    const json sj = json::parse(sResp.body, nullptr, false);
    const auto results = sj.find("results");
    if (!sj.is_object() || results == sj.end() || !results->is_array()) return {ProviderStatus::NotFound, {}};

    int64_t bestTrackId = 0;
    int bestScore = -1;
    for (const auto& r : *results) {
        const int score = scoreCandidateMatch(q, jsonStr(r, "trackName"),
                                              jsonStr(r, "artistName"),
                                              jsonInt(r, "trackTimeMillis"));
        if (score > bestScore) {
            bestScore = score;
            bestTrackId = jsonInt(r, "trackId");
        }
    }
    if (bestTrackId <= 0) return {ProviderStatus::NotFound, {}};
    const auto pResp = performGet("https://lyrics.paxsenix.org/apple-music/lyrics?id=" + std::to_string(bestTrackId),
                                  {{"Accept", "application/json"}}, transport);
    if (pResp.status == 404) return {ProviderStatus::NotFound, {}};
    if (!pResp.ok()) return {ProviderStatus::Failed, {}};
    const json pj = json::parse(pResp.body, nullptr, false);
    const std::string ttml = jsonStr(pj, "ttmlContent");
    if (ttml.empty()) return {ProviderStatus::NotFound, {}};
    if (auto l = parseTtml(ttml, kSourceApple)) return {ProviderStatus::Found, std::move(*l)};
    return {ProviderStatus::NotFound, {}};
}

ProviderReply fetchKugouProvider(const LyricsQuery& q, const HttpGetFn& transport) {
    if (q.title.empty()) return {ProviderStatus::NotFound, {}};
    std::string url = "https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword=" +
                      ot::core::urlEncode(q.artist + " - " + q.title);
    if (q.durationSec > 0) url += "&duration=" + std::to_string(q.durationSec * 1000);
    const auto resp = performGet(url, {{"Accept", "application/json"}}, transport);
    if (!resp.ok()) return {ProviderStatus::Failed, {}};
    const json j = json::parse(resp.body, nullptr, false);
    const auto cands = j.find("candidates");
    if (!j.is_object() || cands == j.end() || !cands->is_array() || cands->empty())
        return {ProviderStatus::NotFound, {}};
    struct ScoredCand {
        int score = 0;
        std::string id;
        std::string key;
    };
    std::vector<ScoredCand> ranked;
    for (const auto& c : *cands) {
        if (!c.is_object()) continue;
        const std::string id = jsonStr(c, "id");
        const std::string key = jsonStr(c, "accesskey");
        if (id.empty() || key.empty()) continue;
        const int score = scoreCandidateMatch(q, jsonStr(c, "song"), jsonStr(c, "singer"), jsonInt(c, "duration"));
        if (score < 0) continue;
        ranked.push_back({score, id, key});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const ScoredCand& a, const ScoredCand& b) {
        return a.score > b.score;
    });
    if (ranked.size() > kMaxProviderCandidates) ranked.resize(kMaxProviderCandidates);
    bool hadTransientFailure = false;
    for (const auto& rc : ranked) {
        const auto dl = performGet("https://lyrics.kugou.com/download?ver=1&client=pc&id=" + ot::core::urlEncode(rc.id) +
                                       "&accesskey=" + ot::core::urlEncode(rc.key) + "&fmt=krc&charset=utf8",
                                   {{"Accept", "application/json"}}, transport);
        if (!dl.ok()) {
            if (dl.status != 404) hadTransientFailure = true;
            continue;
        }
        const json dj = json::parse(dl.body, nullptr, false);
        const std::string contentB64 = jsonStr(dj, "content");
        if (const auto rawKrc = decryptKrc(base64DecodeBytes(contentB64))) {
            if (auto l = parseKrc(*rawKrc)) {
                dropCreditAndBannerLines(*l, q.title, q.artist);
                return {ProviderStatus::Found, std::move(*l)};
            }
        }
    }
    return {hadTransientFailure ? ProviderStatus::Failed : ProviderStatus::NotFound, {}};
}

ProviderReply fetchNeteaseProvider(const LyricsQuery& q, const HttpGetFn& transport) {
    if (q.title.empty()) return {ProviderStatus::NotFound, {}};
    const auto sResp = performGet(
        "https://music.163.com/api/cloudsearch/pc?s=" + ot::core::urlEncode(q.title + " " + q.artist) +
            "&type=1&limit=5",
        {{"Referer", "https://music.163.com/"}}, transport);
    if (!sResp.ok()) return {ProviderStatus::Failed, {}};
    const json sj = json::parse(sResp.body, nullptr, false);
    if (!sj.is_object()) return {ProviderStatus::NotFound, {}};
    const auto resIt = sj.find("result");
    if (resIt == sj.end() || !resIt->is_object()) return {ProviderStatus::NotFound, {}};
    const auto songs = resIt->find("songs");
    if (songs == resIt->end() || !songs->is_array()) return {ProviderStatus::NotFound, {}};
    struct ScoredSong {
        int score = 0;
        int64_t id = 0;
    };
    std::vector<ScoredSong> ranked;
    for (const auto& s : *songs) {
        if (!s.is_object()) continue;
        const int64_t id = jsonInt(s, "id");
        if (id <= 0) continue;
        std::string artistName;
        if (const auto ar = s.find("ar"); ar != s.end() && ar->is_array() && !ar->empty() && (*ar)[0].is_object()) {
            artistName = jsonStr((*ar)[0], "name");
        }
        const int score = scoreCandidateMatch(q, jsonStr(s, "name"), artistName, jsonInt(s, "dt"));
        if (score < 0) continue;
        ranked.push_back({score, id});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const ScoredSong& a, const ScoredSong& b) {
        return a.score > b.score;
    });
    if (ranked.size() > kMaxProviderCandidates) ranked.resize(kMaxProviderCandidates);
    bool hadTransientFailure = false;
    for (const auto& rs : ranked) {
        const auto lResp = performGet(
            "https://music.163.com/api/song/lyric/v1?id=" + std::to_string(rs.id) + "&cp=false&yv=1&lv=1&tv=0",
            {{"Referer", "https://music.163.com/"}}, transport);
        if (!lResp.ok()) {
            if (lResp.status != 404) hadTransientFailure = true;
            continue;
        }
        const json lj = json::parse(lResp.body, nullptr, false);
        if (lj.contains("yrc") && lj["yrc"].is_object()) {
            const std::string yrc = jsonStr(lj["yrc"], "lyric");
            if (auto l = parseYrc(yrc)) {
                dropCreditAndBannerLines(*l, q.title, q.artist);
                return {ProviderStatus::Found, std::move(*l)};
            }
        }
        if (lj.contains("lrc") && lj["lrc"].is_object()) {
            const std::string lrc = jsonStr(lj["lrc"], "lyric");
            if (auto l = parseRichLrc(lrc, kSourceNetease)) {
                dropCreditAndBannerLines(*l, q.title, q.artist);
                return {ProviderStatus::Found, std::move(*l)};
            }
        }
    }
    return {hadTransientFailure ? ProviderStatus::Failed : ProviderStatus::NotFound, {}};
}

} // namespace

ProviderReply fetchOnlineProvider(std::string_view sourceId, const LyricsQuery& query, const HttpGetFn& transport) {
    if (sourceId == kSourceBetterLyrics) return fetchBetterLyrics(query, transport);
    if (sourceId == kSourceApple) return fetchApplePaxsenix(query, transport);
    if (sourceId == kSourceLrclib) return fetchLrclibForTrack(query, transport);
    if (sourceId == kSourceKugou) return fetchKugouProvider(query, transport);
    if (sourceId == kSourceNetease) return fetchNeteaseProvider(query, transport);
    if (sourceId == kSourceSpotify && query.spotifyFetcher) {
        if (auto res = query.spotifyFetcher(query.trackUri.empty() ? query.cacheKey : query.trackUri)) {
            return {ProviderStatus::Found, std::move(*res)};
        }
        return {ProviderStatus::NotFound, {}};
    }
    return {ProviderStatus::NotFound, {}};
}

std::vector<LyricsHit> searchAllLyricsSources(const LyricsQuery& query, std::string_view customText,
                                              const HttpGetFn& transport) {
    const std::string term = !trimAscii(customText).empty()
                                 ? std::string(trimAscii(customText))
                                 : (query.title + (query.artist.empty() ? "" : " " + query.artist));
    std::vector<LyricsHit> out;
    if (auto lr = searchLrclib(term, query.durationSec, transport)) {
        for (auto& h : *lr) {
            if (out.size() >= 8) break;
            out.push_back(std::move(h));
        }
    }
    if (!trimAscii(customText).empty()) return out;
    for (const char* src : {kSourceBetterLyrics, kSourceApple, kSourceKugou}) {
        const auto rep = fetchOnlineProvider(src, query, transport);
        if (rep.status == ProviderStatus::Found && !rep.lyrics.lines.empty()) {
            LyricsHit h;
            h.title = query.title;
            h.artist = query.artist;
            h.album = query.album;
            h.durationSec = query.durationSec;
            h.synced = rep.lyrics.synced;
            h.instrumental = rep.lyrics.instrumental;
            h.source = rep.lyrics.source;
            h.preview = buildRichPreview(rep.lyrics);
            h.lyrics = rep.lyrics;
            out.push_back(std::move(h));
        }
    }
    return out;
}

} // namespace ot::lyrics
