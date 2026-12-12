#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ot::lyrics {

enum class RomanizeScript { None, Japanese, Korean, Cyrillic };

// Detects the predominant lyric script, then uses offline ELS language recognition for Latin text with the
// v0.2.1 stopword profiles as a deterministic fallback.
std::string detectLanguage(std::span<const std::wstring_view> lines, std::wstring_view explicitLanguage = {});
RomanizeScript detectScript(std::span<const std::wstring_view> lines);
// Returns no value when the input has no supported script to transform.
// Set japanese=true when the caller has identified Japanese; this disambiguates Japanese kanji from Chinese Han.
std::optional<std::wstring> romanize(std::wstring_view text, bool ukrainianCyrillic = false,
                                     bool japanese = false);

} // namespace ot::lyrics
