#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ot::lyrics {

enum class RomanizeScript { None, Japanese, Korean, Cyrillic };

// Detects the predominant lyric script, then applies the v0.2.1 Latin-language stopword profiles.
// ELS-based language recognition is intentionally not part of this portable classifier checkpoint.
std::string detectLanguage(std::span<const std::wstring_view> lines, std::wstring_view explicitLanguage = {});
RomanizeScript detectScript(std::span<const std::wstring_view> lines);
// Returns no value when the input has no supported script to transform.
std::optional<std::wstring> romanize(std::wstring_view text, bool ukrainianCyrillic = false);

} // namespace ot::lyrics
