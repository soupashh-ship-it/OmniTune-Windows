#pragma once

#include <string_view>

namespace ot::core {
// Rank already-folded query and text, or return -1 when they do not match.
int fuzzyScore(std::wstring_view query, std::wstring_view text);
}
