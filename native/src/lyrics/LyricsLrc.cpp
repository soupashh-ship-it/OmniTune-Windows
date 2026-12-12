#include "lyrics/LyricsLrc.h"

#include "core/Util.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <windows.h>

namespace ot::lyrics {

namespace {

constexpr std::size_t kMaxLrcBytes = 16u * 1024u * 1024u;

std::optional<std::wstring> toWide(std::string_view text) {
    if (text.empty()) return std::wstring{};
    if (text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) return std::nullopt;
    const int inputLength = static_cast<int>(text.size());
    const int needed = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), inputLength, nullptr, 0);
    if (needed <= 0) return std::nullopt;
    std::wstring result(static_cast<std::size_t>(needed), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), inputLength, result.data(), needed) != needed)
        return std::nullopt;
    return result;
}

std::optional<std::string> toUtf8(std::wstring_view text) {
    if (text.empty()) return std::string{};
    if (text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) return std::nullopt;
    const int inputLength = static_cast<int>(text.size());
    const int needed = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), inputLength, nullptr, 0,
                                              nullptr, nullptr);
    if (needed <= 0) return std::nullopt;
    std::string result(static_cast<std::size_t>(needed), '\0');
    if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), inputLength, result.data(), needed,
                              nullptr, nullptr) != needed) return std::nullopt;
    return result;
}

bool parseUnsigned(std::string_view text, int64_t& result) {
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && result >= 0;
}

bool parseTimestamp(std::string_view tag, int64_t& timestampMs) {
    const std::size_t colon = tag.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    const std::size_t dot = tag.find('.', colon + 1);
    const std::string_view minutesText = tag.substr(0, colon);
    const std::string_view secondsText = tag.substr(colon + 1,
        (dot == std::string_view::npos ? tag.size() : dot) - colon - 1);
    int64_t minutes = 0;
    int64_t seconds = 0;
    if (!parseUnsigned(minutesText, minutes) || !parseUnsigned(secondsText, seconds) || seconds >= 60) return false;

    int64_t fractionMs = 0;
    if (dot != std::string_view::npos) {
        const std::string_view fraction = tag.substr(dot + 1);
        if (fraction.empty() || fraction.size() > 3) return false;
        int64_t value = 0;
        if (!parseUnsigned(fraction, value)) return false;
        fractionMs = value * (fraction.size() == 1 ? 100 : fraction.size() == 2 ? 10 : 1);
    }
    constexpr int64_t kMsPerMinute = 60'000;
    if (minutes > ((std::numeric_limits<int64_t>::max)() - seconds * 1000 - fractionMs) / kMsPerMinute)
        return false;
    timestampMs = minutes * kMsPerMinute + seconds * 1000 + fractionMs;
    return true;
}

std::string_view trimAscii(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r'))
        value.remove_suffix(1);
    return value;
}

bool offsetTag(std::string_view line, int64_t& offsetMs) {
    line = trimAscii(line);
    if (line.size() < 10 || line.front() != '[' || line.back() != ']') return false;
    std::string_view inner = line.substr(1, line.size() - 2);
    if (inner.size() < 8) return false;
    constexpr std::string_view prefix = "offset:";
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (static_cast<char>(std::tolower(static_cast<unsigned char>(inner[i]))) != prefix[i]) return false;
    }
    std::string_view number = inner.substr(prefix.size());
    if (number.starts_with('+')) number.remove_prefix(1);
    if (number.empty()) return false;
    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), offsetMs);
    return parsed.ec == std::errc{} && parsed.ptr == number.data() + number.size();
}

void appendTwo(std::string& output, int64_t value) {
    if (value < 10) output.push_back('0');
    output += std::to_string(value);
}

void appendThree(std::string& output, int64_t value) {
    if (value < 100) output.push_back('0');
    if (value < 10) output.push_back('0');
    output += std::to_string(value);
}

} // namespace

std::optional<LrcDocument> parseLrc(std::string_view utf8) {
    if (utf8.size() > kMaxLrcBytes || utf8.find('\0') != std::string_view::npos) return std::nullopt;
    if (utf8.size() >= 3 && static_cast<unsigned char>(utf8[0]) == 0xEF &&
        static_cast<unsigned char>(utf8[1]) == 0xBB && static_cast<unsigned char>(utf8[2]) == 0xBF)
        utf8.remove_prefix(3);
    if (!toWide(utf8)) return std::nullopt;

    std::vector<std::string_view> sourceLines;
    for (std::size_t start = 0; start < utf8.size();) {
        const std::size_t end = utf8.find('\n', start);
        sourceLines.push_back(trimAscii(utf8.substr(start,
            (end == std::string_view::npos ? utf8.size() : end) - start)));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }

    LrcDocument document;
    for (const auto line : sourceLines) {
        int64_t parsedOffset = 0;
        if (offsetTag(line, parsedOffset)) document.offsetMs = parsedOffset;
    }

    for (const auto line : sourceLines) {
        if (line.empty()) continue;
        int64_t ignoredOffset = 0;
        if (offsetTag(line, ignoredOffset)) continue;

        std::vector<int64_t> timestamps;
        std::size_t textStart = 0;
        while (textStart < line.size() && line[textStart] == '[') {
            const std::size_t close = line.find(']', textStart + 1);
            if (close == std::string_view::npos) break;
            int64_t timeMs = 0;
            if (!parseTimestamp(line.substr(textStart + 1, close - textStart - 1), timeMs)) break;
            timestamps.push_back(timeMs);
            textStart = close + 1;
        }

        if (timestamps.empty()) {
            document.metadataLines.emplace_back(line);
            continue;
        }
        const auto text = toWide(line.substr(textStart));
        if (!text) return std::nullopt;
        for (const int64_t rawTimestamp : timestamps) {
            const long double shifted = static_cast<long double>(rawTimestamp) + document.offsetMs;
            const int64_t timestamp = shifted <= 0.0L ? 0 :
                shifted >= static_cast<long double>((std::numeric_limits<int64_t>::max)())
                    ? (std::numeric_limits<int64_t>::max)() : static_cast<int64_t>(shifted);
            document.lines.push_back({timestamp, *text});
            if (document.lines.size() > SyncEditor::kMaxAlignmentLines) return std::nullopt;
        }
    }
    std::stable_sort(document.lines.begin(), document.lines.end(), [](const SyncLine& a, const SyncLine& b) {
        return a.timestampMs.value_or(0) < b.timestampMs.value_or(0);
    });
    return document;
}

std::string serializeLrc(const LrcDocument& document, std::span<const SyncLine> lines) {
    std::string output;
    output.reserve(lines.size() * 32);
    for (const std::string& metadata : document.metadataLines) {
        if (!metadata.empty()) output += metadata;
        output.push_back('\n');
    }
    if (document.offsetMs != 0) {
        output += "[offset:";
        if (document.offsetMs > 0) output.push_back('+');
        output += std::to_string(document.offsetMs);
        output += "]\n";
    }

    std::vector<const SyncLine*> timed;
    timed.reserve(lines.size());
    for (const SyncLine& line : lines) if (line.timestampMs && *line.timestampMs >= 0) timed.push_back(&line);
    std::stable_sort(timed.begin(), timed.end(), [](const SyncLine* a, const SyncLine* b) {
        return *a->timestampMs < *b->timestampMs;
    });
    for (const SyncLine* line : timed) {
        int64_t rawMs = *line->timestampMs;
        if (document.offsetMs > 0) rawMs = rawMs < document.offsetMs ? 0 : rawMs - document.offsetMs;
        else if (document.offsetMs < 0 && rawMs <= (std::numeric_limits<int64_t>::max)() + document.offsetMs)
            rawMs -= document.offsetMs;
        else if (document.offsetMs < 0) rawMs = (std::numeric_limits<int64_t>::max)();
        const int64_t minutes = rawMs / 60'000;
        const int64_t seconds = (rawMs / 1000) % 60;
        const int64_t fractionMs = rawMs % 1000;
        output.push_back('[');
        if (minutes < 10) output.push_back('0');
        output += std::to_string(minutes);
        output.push_back(':');
        appendTwo(output, seconds);
        output.push_back('.');
        if (fractionMs % 10 == 0) appendTwo(output, fractionMs / 10);
        else appendThree(output, fractionMs);
        output.push_back(']');

        std::wstring safeText = line->text;
        std::replace(safeText.begin(), safeText.end(), L'\r', L' ');
        std::replace(safeText.begin(), safeText.end(), L'\n', L' ');
        const auto utf8Text = toUtf8(safeText);
        if (utf8Text) output += *utf8Text;
        output.push_back('\n');
    }
    return output;
}

std::optional<LrcDocument> readLrcFile(const std::filesystem::path& path) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxLrcBytes) return std::nullopt;
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    std::string text(kMaxLrcBytes + 1, '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    const std::streamsize count = input.gcount();
    if (input.bad() || count < 0 || static_cast<uintmax_t>(count) > kMaxLrcBytes) return std::nullopt;
    text.resize(static_cast<std::size_t>(count));
    return parseLrc(text);
}

bool writeLrcFile(const std::filesystem::path& path, const LrcDocument& document,
                  std::span<const SyncLine> lines) {
    const std::string text = serializeLrc(document, lines);
    if (text.size() > kMaxLrcBytes) return false;
    return ot::core::writeFileUtf8(path, text, /*withBom=*/false);
}

} // namespace ot::lyrics
