#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ot::lyrics {

struct SyncLine {
    std::optional<int64_t> timestampMs;
    std::wstring text;
};

struct SyncPreview {
    std::array<std::wstring, 2> lines{};
    std::size_t currentLine = std::numeric_limits<std::size_t>::max();
};

// Chooses the lyric at or immediately before the playhead plus the next timed line.
SyncPreview previewAt(std::span<const SyncLine> lines, int64_t positionMs);

enum class SyncStep { Timestamp, Interpolate, Preview };

// Editing model for the three-stage lyrics Sync Studio. The UI remains a separate layer.
class SyncEditor {
public:
    static constexpr std::size_t kMaxUndoEntries = 200;
    static constexpr std::size_t kMaxAlignmentLines = 2'048;

    bool load(std::vector<SyncLine> lines);
    const std::vector<SyncLine>& lines() const { return _lines; }

    bool setTimestamp(std::size_t lineIndex, int64_t timestampMs);
    bool interpolateBetween(std::size_t firstAnchor, std::size_t lastAnchor);
    // Replaces line text, transfers matched timestamps via LCS, then interpolates gaps between matches.
    bool alignEditedText(std::span<const std::wstring> newText);

    bool undo();
    std::size_t undoCount() const { return _undo.size(); }

    SyncStep step() const { return _step; }
    bool advanceStep();
    bool backStep();

private:
    void rememberUndo();

    std::vector<SyncLine> _lines;
    std::vector<std::vector<SyncLine>> _undo;
    SyncStep _step = SyncStep::Timestamp;
};

} // namespace ot::lyrics
