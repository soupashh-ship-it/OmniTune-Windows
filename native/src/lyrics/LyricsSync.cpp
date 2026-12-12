#include "lyrics/LyricsSync.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <utility>
#include <vector>

namespace ot::lyrics {

namespace {

std::wstring normalizeLine(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    bool pendingSpace = false;
    for (const wchar_t ch : text) {
        if (std::iswspace(ch) != 0) {
            pendingSpace = !result.empty();
            continue;
        }
        if (pendingSpace) result.push_back(L' ');
        pendingSpace = false;
        result.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return result;
}

bool sameLines(const std::vector<SyncLine>& a, const std::vector<SyncLine>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].timestampMs != b[i].timestampMs || a[i].text != b[i].text) return false;
    }
    return true;
}

int64_t interpolate(int64_t first, int64_t last, std::size_t position, std::size_t span) {
    const long double ratio = static_cast<long double>(position) / static_cast<long double>(span);
    const long double value = static_cast<long double>(first) +
                              ratio * (static_cast<long double>(last) - static_cast<long double>(first));
    return static_cast<int64_t>(std::llround(value));
}

} // namespace

SyncPreview previewAt(std::span<const SyncLine> lines, int64_t positionMs) {
    SyncPreview preview;
    std::optional<std::size_t> firstTimed;
    std::optional<std::size_t> active;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (!lines[index].timestampMs) continue;
        if (!firstTimed) firstTimed = index;
        if (*lines[index].timestampMs <= positionMs) {
            active = index;
            continue;
        }
        if (active) {
            preview.currentLine = *active;
            preview.lines[0] = lines[*active].text;
            preview.lines[1] = lines[index].text;
        } else {
            preview.currentLine = index;
            preview.lines[0] = lines[index].text;
            for (std::size_t next = index + 1; next < lines.size(); ++next) {
                if (!lines[next].timestampMs) continue;
                preview.lines[1] = lines[next].text;
                break;
            }
        }
        return preview;
    }
    if (active) {
        preview.currentLine = *active;
        preview.lines[0] = lines[*active].text;
        for (std::size_t next = *active + 1; next < lines.size(); ++next) {
            if (!lines[next].timestampMs) continue;
            preview.lines[1] = lines[next].text;
            break;
        }
    } else if (firstTimed) {
        preview.currentLine = *firstTimed;
        preview.lines[0] = lines[*firstTimed].text;
        for (std::size_t next = *firstTimed + 1; next < lines.size(); ++next) {
            if (!lines[next].timestampMs) continue;
            preview.lines[1] = lines[next].text;
            break;
        }
    }
    return preview;
}

bool SyncEditor::load(std::vector<SyncLine> lines) {
    if (lines.size() > kMaxAlignmentLines) return false;
    std::optional<int64_t> previous;
    for (const auto& line : lines) {
        if (!line.timestampMs) continue;
        if (*line.timestampMs < 0 || (previous && *line.timestampMs < *previous)) return false;
        previous = *line.timestampMs;
    }
    _lines = std::move(lines);
    _undo.clear();
    _step = SyncStep::Timestamp;
    return true;
}

void SyncEditor::rememberUndo() {
    _undo.push_back(_lines);
    if (_undo.size() > kMaxUndoEntries) _undo.erase(_undo.begin());
}

bool SyncEditor::setTimestamp(std::size_t lineIndex, int64_t timestampMs) {
    if (lineIndex >= _lines.size() || timestampMs < 0) return false;
    for (std::size_t i = lineIndex; i > 0; --i) {
        if (_lines[i - 1].timestampMs) {
            if (timestampMs < *_lines[i - 1].timestampMs) return false;
            break;
        }
    }
    for (std::size_t i = lineIndex + 1; i < _lines.size(); ++i) {
        if (_lines[i].timestampMs) {
            if (timestampMs > *_lines[i].timestampMs) return false;
            break;
        }
    }
    if (_lines[lineIndex].timestampMs == timestampMs) return true;
    rememberUndo();
    _lines[lineIndex].timestampMs = timestampMs;
    return true;
}

bool SyncEditor::interpolateBetween(std::size_t firstAnchor, std::size_t lastAnchor) {
    if (firstAnchor >= _lines.size() || lastAnchor >= _lines.size() || lastAnchor <= firstAnchor ||
        !_lines[firstAnchor].timestampMs || !_lines[lastAnchor].timestampMs ||
        *_lines[lastAnchor].timestampMs <= *_lines[firstAnchor].timestampMs) return false;

    auto updated = _lines;
    const int64_t firstMs = *_lines[firstAnchor].timestampMs;
    const int64_t lastMs = *_lines[lastAnchor].timestampMs;
    const std::size_t span = lastAnchor - firstAnchor;
    for (std::size_t index = firstAnchor + 1; index < lastAnchor; ++index) {
        updated[index].timestampMs = interpolate(firstMs, lastMs, index - firstAnchor, span);
    }
    if (sameLines(_lines, updated)) return true;
    rememberUndo();
    _lines = std::move(updated);
    return true;
}

bool SyncEditor::alignEditedText(std::span<const std::wstring> newText) {
    if (newText.size() > kMaxAlignmentLines || _lines.size() > kMaxAlignmentLines) return false;
    const std::size_t oldCount = _lines.size();
    const std::size_t newCount = newText.size();
    const std::size_t columns = newCount + 1;
    std::vector<uint8_t> direction((oldCount + 1) * columns, 0);
    std::vector<std::size_t> previous(columns, 0), current(columns, 0);
    std::vector<std::wstring> oldNormalized;
    std::vector<std::wstring> newNormalized;
    oldNormalized.reserve(oldCount);
    newNormalized.reserve(newCount);
    for (const auto& line : _lines) oldNormalized.push_back(normalizeLine(line.text));
    for (const auto& line : newText) newNormalized.push_back(normalizeLine(line));

    for (std::size_t i = 1; i <= oldCount; ++i) {
        current[0] = 0;
        for (std::size_t j = 1; j <= newCount; ++j) {
            const std::size_t cell = i * columns + j;
            if (oldNormalized[i - 1] == newNormalized[j - 1]) {
                current[j] = previous[j - 1] + 1;
                direction[cell] = 1; // matched diagonal
            } else if (previous[j] >= current[j - 1]) {
                current[j] = previous[j];
                direction[cell] = 2; // discard old line
            } else {
                current[j] = current[j - 1];
                direction[cell] = 3; // insert edited line
            }
        }
        std::swap(previous, current);
    }

    std::vector<std::optional<std::size_t>> matches(newCount);
    std::size_t i = oldCount;
    std::size_t j = newCount;
    while (i > 0 && j > 0) {
        const uint8_t step = direction[i * columns + j];
        if (step == 1) {
            matches[j - 1] = i - 1;
            --i;
            --j;
        } else if (step == 2) {
            --i;
        } else {
            --j;
        }
    }

    std::vector<SyncLine> updated;
    updated.reserve(newCount);
    for (std::size_t index = 0; index < newCount; ++index) {
        SyncLine line;
        line.text = newText[index];
        if (matches[index]) line.timestampMs = _lines[*matches[index]].timestampMs;
        updated.push_back(std::move(line));
    }

    std::optional<std::size_t> firstTimed;
    for (std::size_t index = 0; index < newCount; ++index) {
        if (!updated[index].timestampMs) continue;
        if (firstTimed) {
            const int64_t firstMs = *updated[*firstTimed].timestampMs;
            const int64_t lastMs = *updated[index].timestampMs;
            if (lastMs > firstMs) {
                const std::size_t span = index - *firstTimed;
                for (std::size_t gap = *firstTimed + 1; gap < index; ++gap) {
                    if (!updated[gap].timestampMs) {
                        updated[gap].timestampMs = interpolate(firstMs, lastMs, gap - *firstTimed, span);
                    }
                }
            }
        }
        firstTimed = index;
    }

    if (sameLines(_lines, updated)) return true;
    rememberUndo();
    _lines = std::move(updated);
    return true;
}

bool SyncEditor::undo() {
    if (_undo.empty()) return false;
    _lines = std::move(_undo.back());
    _undo.pop_back();
    return true;
}

bool SyncEditor::advanceStep() {
    if (_step == SyncStep::Preview) return false;
    _step = _step == SyncStep::Timestamp ? SyncStep::Interpolate : SyncStep::Preview;
    return true;
}

bool SyncEditor::backStep() {
    if (_step == SyncStep::Timestamp) return false;
    _step = _step == SyncStep::Preview ? SyncStep::Interpolate : SyncStep::Timestamp;
    return true;
}

} // namespace ot::lyrics
