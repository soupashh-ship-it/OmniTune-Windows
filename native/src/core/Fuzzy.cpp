#include "core/Fuzzy.h"

#include <algorithm>

namespace ot::core {
namespace {
bool isSep(wchar_t c) {
    return c == L' ' || c == L'-' || c == L'_' || c == L'/' || c == L'.' || c == L'(' || c == L',' || c == L':' ||
           c == L'·' || c == L'›' || c == L'\'' || c == L'&';
}

// One query word against the text (see fuzzyScore()).
int wordScore(std::wstring_view q, std::wstring_view t) {
    if (t == q) return 1000;
    if (t.size() >= q.size() && t.compare(0, q.size(), q) == 0) return 900 - static_cast<int>(std::min<size_t>(100, t.size() - q.size()));
    int best = -1;
    for (size_t pos = t.find(q); pos != std::wstring_view::npos; pos = t.find(q, pos + 1)) {
        if (pos > 0 && isSep(t[pos - 1])) return 800 - static_cast<int>(std::min<size_t>(100, pos));
        if (best < 0) best = 600 - static_cast<int>(std::min<size_t>(100, pos));
    }
    if (best >= 0) return best;
    // Scattered subsequence ("sdc" in "sonraki dinleme cihazı").
    int score = 0;
    size_t ti = 0;
    long long last = -1;
    for (wchar_t qc : q) {
        while (ti < t.size() && t[ti] != qc) ++ti;
        if (ti == t.size()) return -1;
        if (ti == 0 || isSep(t[ti - 1])) score += 30;
        if (last >= 0) {
            if (static_cast<long long>(ti) == last + 1) score += 15;
            else score -= static_cast<int>(std::min<long long>(10, static_cast<long long>(ti) - last - 1));
        }
        last = static_cast<long long>(ti);
        ++ti;
    }
    return std::clamp(300 + score - static_cast<int>(std::min<size_t>(100, t.size() / 4)), 1, 499);
}

} // namespace

int fuzzyScore(std::wstring_view query, std::wstring_view text) {
    int total = 0, words = 0;
    size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && query[i] == L' ') ++i;
        const size_t start = i;
        while (i < query.size() && query[i] != L' ') ++i;
        if (i == start) break;
        const int s = wordScore(query.substr(start, i - start), text);
        if (s < 0) return -1;
        total += s;
        ++words;
    }
    if (words == 0) return 0;
    int score = total / words;
    // The whole query as typed, at the start of the text: "yerel d" -> "Yerel dosyalar" above "Dosyaları yerel..."
    if (words > 1 && text.size() >= query.size() && text.compare(0, query.size(), query) == 0) score += 150;
    return score;
}

} // namespace ot::core
