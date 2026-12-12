#include "lyrics/LyricsSync.h"
#include "TestHarness.h"

#include <array>
#include <vector>

namespace {

void testTimestampingInterpolationAndUndo() {
    using ot::lyrics::SyncLine;
    ot::lyrics::SyncEditor editor;
    EXPECT(editor.load({{0, L"First"}, {std::nullopt, L"Second"}, {std::nullopt, L"Third"},
                        {3'000, L"Fourth"}}));
    EXPECT(editor.interpolateBetween(0, 3));
    EXPECT_EQ(editor.lines()[1].timestampMs.value_or(-1), static_cast<int64_t>(1'000));
    EXPECT_EQ(editor.lines()[2].timestampMs.value_or(-1), static_cast<int64_t>(2'000));
    EXPECT(editor.setTimestamp(1, 1'200));
    EXPECT(!editor.setTimestamp(2, 1'100));
    EXPECT(editor.undo());
    EXPECT_EQ(editor.lines()[1].timestampMs.value_or(-1), static_cast<int64_t>(1'000));
    const std::vector<SyncLine> invalid{{2'000, L"Later"}, {1'000, L"Earlier"}};
    EXPECT(!editor.load(invalid));
    EXPECT_EQ(editor.lines().size(), static_cast<std::size_t>(4));
}

void testLcsAlignmentAndThreeStepFlow() {
    ot::lyrics::SyncEditor editor;
    EXPECT(editor.load({{0, L"Start line"}, {1'000, L"Old middle"}, {2'000, L"End line"}}));
    const std::array<std::wstring, 3> edited{L"Start line", L"Rewritten middle", L"End line"};
    EXPECT(editor.alignEditedText(edited));
    EXPECT_EQ(editor.lines()[0].timestampMs.value_or(-1), static_cast<int64_t>(0));
    EXPECT_EQ(editor.lines()[1].timestampMs.value_or(-1), static_cast<int64_t>(1'000));
    EXPECT_EQ(editor.lines()[1].text, std::wstring(L"Rewritten middle"));
    EXPECT_EQ(editor.lines()[2].timestampMs.value_or(-1), static_cast<int64_t>(2'000));
    EXPECT(editor.advanceStep());
    EXPECT(editor.step() == ot::lyrics::SyncStep::Interpolate);
    EXPECT(editor.advanceStep());
    EXPECT(editor.step() == ot::lyrics::SyncStep::Preview);
    EXPECT(!editor.advanceStep());
    EXPECT(editor.backStep());
    EXPECT(editor.step() == ot::lyrics::SyncStep::Interpolate);
    EXPECT(editor.undo());
    EXPECT_EQ(editor.lines()[1].text, std::wstring(L"Old middle"));
}

void testUndoHistoryIsBounded() {
    ot::lyrics::SyncEditor editor;
    EXPECT(editor.load({{std::nullopt, L"Line"}}));
    for (int64_t value = 1; value <= 205; ++value) EXPECT(editor.setTimestamp(0, value));
    EXPECT_EQ(editor.undoCount(), ot::lyrics::SyncEditor::kMaxUndoEntries);
    for (std::size_t i = 0; i < ot::lyrics::SyncEditor::kMaxUndoEntries; ++i) EXPECT(editor.undo());
    EXPECT_EQ(editor.lines()[0].timestampMs.value_or(-1), static_cast<int64_t>(5));
    EXPECT(!editor.undo());
}

void testPreviewFollowsTimedLinesAroundPlayhead() {
    const std::vector<ot::lyrics::SyncLine> lines{{1'000, L"One"}, {std::nullopt, L"Un-timed note"},
                                                 {3'000, L"Two"}, {5'000, L"Three"}};
    auto preview = ot::lyrics::previewAt(lines, 0);
    EXPECT_EQ(preview.currentLine, static_cast<std::size_t>(0));
    EXPECT_EQ(preview.lines[0], std::wstring(L"One"));
    EXPECT_EQ(preview.lines[1], std::wstring(L"Two"));
    preview = ot::lyrics::previewAt(lines, 2'000);
    EXPECT_EQ(preview.currentLine, static_cast<std::size_t>(0));
    EXPECT_EQ(preview.lines[0], std::wstring(L"One"));
    EXPECT_EQ(preview.lines[1], std::wstring(L"Two"));
    preview = ot::lyrics::previewAt(lines, 4'000);
    EXPECT_EQ(preview.currentLine, static_cast<std::size_t>(2));
    EXPECT_EQ(preview.lines[0], std::wstring(L"Two"));
    EXPECT_EQ(preview.lines[1], std::wstring(L"Three"));
    preview = ot::lyrics::previewAt(lines, 6'000);
    EXPECT_EQ(preview.currentLine, static_cast<std::size_t>(3));
    EXPECT_EQ(preview.lines[0], std::wstring(L"Three"));
    EXPECT(preview.lines[1].empty());
}

} // namespace

int main() {
    testTimestampingInterpolationAndUndo();
    testLcsAlignmentAndThreeStepFlow();
    testUndoHistoryIsBounded();
    testPreviewFollowsTimedLinesAroundPlayhead();
    return ottest::report("lyrics_sync_test");
}
