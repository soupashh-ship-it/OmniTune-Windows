#include "ui/AudiobooksPage.h"

#include "core/I18n.h"
#include "core/Audiobooks.h"
#include "core/Util.h"
#include "ui/Canvas.h"
#include "ui/Controls.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <cstdio>

namespace ot::ui::detail {

namespace {

using gfx::TextAlign;
using gfx::TextFont;

std::wstring formatDurationMono(int64_t ms) {
    if (ms <= 0) return L"--:--";
    const int64_t totalSec = ms / 1000;
    const int64_t h = totalSec / 3600;
    const int64_t m = (totalSec % 3600) / 60;
    const int64_t s = totalSec % 60;
    wchar_t buf[32]{};
    if (h > 0) std::swprintf(buf, 32, L"%lldh %02lldm", static_cast<long long>(h), static_cast<long long>(m));
    else std::swprintf(buf, 32, L"%lld:%02lld", static_cast<long long>(m), static_cast<long long>(s));
    return buf;
}

class AudiobookCard final : public Widget {
public:
    AudiobookCard(ShellState& state, ShellState::AudiobookCardUi card)
        : state_(state), card_(std::move(card)) {
        focusable = true;
        setTooltip(card_.title);
    }

    float preferredHeight(float width) override {
        const float art = (std::max)(80.0f, width - 20.0f);
        return art + 78.0f;
    }

    void paint(Canvas& c) override {
        auto& r = c.renderer();
        const Rect b = rect();
        const auto& th = state_.theme;
        r.fillRect(b, hovered() ? th.bgOverlay : th.bgRaised, radii().surface);
        r.strokeRect(b, hovered() ? th.accent.withAlpha(0.55f) : th.hairlineDefault, 1.0f, radii().surface);

        const float pad = 10.0f;
        const float artSide = (std::max)(40.0f, b.width() - pad * 2.0f);
        const Rect art{b.left + pad, b.top + pad, b.left + pad + artSide, b.top + pad + artSide};
        r.fillRect(art, th.bgBase, radii().art);
        if (card_.coverUrl.empty() || !r.drawCachedCover(card_.coverUrl, art, 1.0f, radii().art)) {
            // Clean Obsidian + Volt typographic monogram fallback.
            r.fillVerticalGradient(art, th.bgOverlay, th.bgBase, radii().art);
            r.strokeRect(art, th.accent.withAlpha(0.28f), 1.0f, radii().art);
            const wchar_t initial = card_.title.empty() ? L'B' : card_.title.front();
            std::wstring glyph(1, initial);
            r.drawText(glyph, {art.left, art.top + artSide * 0.28f, art.right, art.bottom - artSide * 0.28f},
                       (std::max)(22.0f, artSide * 0.26f), th.accent.withAlpha(0.85f),
                       TextAlign::Center, true);
            r.drawText(L"AUDIOBOOK", {art.left + 8.0f, art.bottom - 24.0f, art.right - 8.0f, art.bottom - 8.0f},
                       9.0f, th.fgTertiary, TextAlign::Center, true, false, TextFont::Monospace);
        }

        const float textTop = art.bottom + 8.0f;
        r.drawText(card_.title, {b.left + pad, textTop, b.right - pad, textTop + 20.0f},
                   12.5f, th.fgPrimary, TextAlign::Left, true);
        r.drawText(card_.author.empty() ? ot::core::trW(L"LibriVox Volunteer") : card_.author,
                   {b.left + pad, textTop + 20.0f, b.right - pad, textTop + 38.0f},
                   11.0f, th.fgSecondary);
        std::wstring meta = formatDurationMono(card_.totalMs);
        if (!card_.language.empty()) meta += L"  \u2022  " + card_.language;
        r.drawText(meta, {b.left + pad, textTop + 39.0f, b.right - pad, textTop + 56.0f},
                   9.5f, th.fgTertiary, TextAlign::Left, false, false, TextFont::Monospace);

        if (card_.progress > 0.001) {
            const Rect bar{b.left + pad, b.bottom - 8.0f, b.right - pad, b.bottom - 4.0f};
            r.fillRect(bar, th.bgBase, 2.0f);
            const float fw = bar.width() * static_cast<float>(std::clamp(card_.progress, 0.0, 1.0));
            r.fillRect({bar.left, bar.top, bar.left + fw, bar.bottom}, th.accent, 2.0f);
        }
    }

    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        invalidate();
        return true;
    }

    void onMouseUp(const MouseEvent& e) override {
        if (e.button == MouseButton::Left && rect().contains(e.pos)) {
            state_.requestOpenAudiobookId = card_.id;
        }
    }

    void onMouseEnter() override { invalidate(); }
    void onMouseLeave() override { invalidate(); }
    LPCWSTR cursor() const override { return IDC_HAND; }

private:
    ShellState& state_;
    ShellState::AudiobookCardUi card_;
};

class AudiobookGrid final : public Box {
public:
    AudiobookGrid(ShellState& state, const std::vector<ShellState::AudiobookCardUi>& items) {
        for (const auto& item : items) add<AudiobookCard>(state, item);
        onPreferredHeight = [this](float width) {
            const int cols = columnsFor(width);
            const float gap = 14.0f;
            const float cardW = (width - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
            const float cardH = (std::max)(80.0f, cardW - 20.0f) + 78.0f;
            const size_t n = children().size();
            const size_t rows = (n + cols - 1) / cols;
            return rows == 0 ? 0.0f : static_cast<float>(rows) * cardH + static_cast<float>(rows - 1) * gap;
        };
        onLayout = [this](Box& owner) {
            const float width = owner.rect().width();
            const int cols = columnsFor(width);
            const float gap = 14.0f;
            const float cardW = (width - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
            const float cardH = (std::max)(80.0f, cardW - 20.0f) + 78.0f;
            for (size_t i = 0; i < children().size(); ++i) {
                const int r = static_cast<int>(i / cols);
                const int c = static_cast<int>(i % cols);
                const float x = static_cast<float>(c) * (cardW + gap);
                const float y = static_cast<float>(r) * (cardH + gap);
                children()[i]->setRect({x, y, x + cardW, y + cardH});
            }
        };
    }

private:
    static int columnsFor(float width) {
        if (width >= 1040.0f) return 5;
        if (width >= 820.0f) return 4;
        if (width >= 600.0f) return 3;
        return 2;
    }
};

class ChapterRowWidget final : public Widget {
public:
    ChapterRowWidget(ShellState& state, ShellState::AudiobookChapterUi ch, int index)
        : state_(state), ch_(std::move(ch)), index_(index) {
        focusable = true;
    }

    float preferredHeight(float) override { return 52.0f; }

    void paint(Canvas& c) override {
        auto& r = c.renderer();
        const Rect b = rect();
        const auto& th = state_.theme;
        if (ch_.current || hovered()) {
            r.fillRect(b, ch_.current ? th.accent.withAlpha(0.14f) : th.bgOverlay, radii().surface);
            r.strokeRect(b, ch_.current ? th.accent.withAlpha(0.55f) : th.hairlineSubtle, 1.0f, radii().surface);
        } else {
            r.fillRect({b.left + 8.0f, b.bottom - 1.0f, b.right - 8.0f, b.bottom}, th.hairlineSubtle, 0.0f);
        }

        const std::wstring numText = ch_.played ? L"\u2713" : std::to_wstring(ch_.number > 0 ? ch_.number : index_ + 1);
        r.drawText(numText, {b.left + 12.0f, b.top + 16.0f, b.left + 44.0f, b.bottom - 14.0f},
                   11.5f, (ch_.current || ch_.played) ? th.accent : th.fgTertiary,
                   TextAlign::Center, ch_.current || ch_.played, false, TextFont::Monospace);

        r.drawText(ch_.title, {b.left + 52.0f, b.top + 7.0f, b.right - 150.0f, b.top + 28.0f},
                   13.0f, ch_.current ? th.accent : th.fgPrimary, TextAlign::Left, ch_.current);
        std::wstring sub = ch_.readers.empty() ? L"LibriVox Reader" : (L"Read by " + ch_.readers);
        if (ch_.current) sub += L"  \u2022  RESUME";
        r.drawText(sub, {b.left + 52.0f, b.top + 28.0f, b.right - 150.0f, b.bottom - 6.0f},
                   11.0f, th.fgTertiary);

        r.drawText(formatDurationMono(ch_.durationMs),
                   {b.right - 138.0f, b.top + 17.0f, b.right - 56.0f, b.bottom - 14.0f},
                   10.5f, th.fgSecondary, TextAlign::Right, false, false, TextFont::Monospace);

        const Rect dlBtn = downloadRect(b);
        r.fillRect(dlBtn, hovered() ? th.bgRaised : th.bgBase, dlBtn.height() * 0.5f);
        r.strokeRect(dlBtn, th.hairlineDefault, 1.0f, dlBtn.height() * 0.5f);
        r.drawText(L"\u2193", {dlBtn.left, dlBtn.top + 6.0f, dlBtn.right, dlBtn.bottom - 4.0f},
                   12.0f, th.fgSecondary, TextAlign::Center, true);
    }

    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        invalidate();
        return true;
    }

    void onMouseUp(const MouseEvent& e) override {
        if (e.button != MouseButton::Left || !rect().contains(e.pos)) return;
        if (downloadRect(rect()).contains(e.pos)) {
            state_.requestDownloadAudiobookChapter = index_;
        } else {
            state_.requestPlayAudiobookChapter = index_;
        }
    }

    void onMouseEnter() override { invalidate(); }
    void onMouseLeave() override { invalidate(); }
    LPCWSTR cursor() const override { return IDC_HAND; }

private:
    static Rect downloadRect(const Rect& b) {
        return {b.right - 44.0f, b.top + 11.0f, b.right - 12.0f, b.bottom - 11.0f};
    }

    ShellState& state_;
    ShellState::AudiobookChapterUi ch_;
    int index_ = 0;
};

class DetailHeroCard final : public Widget {
public:
    explicit DetailHeroCard(ShellState& state) : state_(state) {}

    float preferredHeight(float width) override { return width < 640.0f ? 290.0f : 210.0f; }

    void paint(Canvas& c) override {
        auto& r = c.renderer();
        const Rect b = rect();
        const auto& th = state_.theme;
        r.fillVerticalGradient(b, th.accent.withAlpha(0.10f), th.bgRaised, radii().surface);
        r.strokeRect(b, th.hairlineDefault, 1.0f, radii().surface);

        const float coverSide = b.width() < 640.0f ? 112.0f : 168.0f;
        const Rect cover{b.left + 20.0f, b.top + 20.0f, b.left + 20.0f + coverSide, b.top + 20.0f + coverSide};
        r.fillRect(cover, th.bgBase, radii().art);
        if (state_.audiobookDetailCover.empty() || !r.drawCachedCover(state_.audiobookDetailCover, cover, 1.0f, radii().art)) {
            r.fillVerticalGradient(cover, th.bgOverlay, th.bgBase, radii().art);
            r.strokeRect(cover, th.accent.withAlpha(0.35f), 1.0f, radii().art);
            const wchar_t ch = state_.audiobookDetailTitle.empty() ? L'B' : state_.audiobookDetailTitle.front();
            r.drawText(std::wstring(1, ch), {cover.left, cover.top + coverSide * 0.25f, cover.right, cover.bottom - coverSide * 0.25f},
                       44.0f, th.accent, TextAlign::Center, true);
        }

        const float tx = cover.right + 22.0f;
        const float tr = b.right - 20.0f;
        r.drawText(ot::core::trW(L"LIBRIVOX AUDIOBOOK  \u2022  PUBLIC DOMAIN  \u2022  EXCLUDED FROM MUSIC STATS"),
                   {tx, b.top + 22.0f, tr, b.top + 38.0f},
                   9.5f, th.accent, TextAlign::Left, true, false, TextFont::Monospace);
        r.drawText(state_.audiobookDetailTitle.empty() ? ot::core::trW(L"Loading audiobook\u2026") : state_.audiobookDetailTitle,
                   {tx, b.top + 42.0f, tr, b.top + 80.0f},
                   26.0f, th.fgPrimary, TextAlign::Left, true);
        std::wstring meta = state_.audiobookDetailAuthor;
        if (!state_.audiobookDetailYear.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + state_.audiobookDetailYear;
        if (!state_.audiobookDetailLanguage.empty()) meta += (meta.empty() ? L"" : L"  \u2022  ") + state_.audiobookDetailLanguage;
        meta += L"  \u2022  " + formatDurationMono(state_.audiobookDetailTotalMs);
        r.drawText(meta, {tx, b.top + 82.0f, tr, b.top + 104.0f},
                   11.5f, th.fgSecondary, TextAlign::Left, false, false, TextFont::Monospace);
        if (!state_.audiobookDetailReaders.empty()) {
            r.drawText(L"Read by: " + state_.audiobookDetailReaders,
                       {tx, b.top + 106.0f, tr, b.top + 126.0f}, 11.5f, th.fgTertiary);
        }
        if (!state_.audiobookDetailDescription.empty()) {
            r.drawText(state_.audiobookDetailDescription,
                       {tx, b.top + 130.0f, tr, b.bottom - 20.0f},
                       12.0f, th.fgSecondary, TextAlign::Left, false, true);
        }
    }

private:
    ShellState& state_;
};

void addRowButtons(Column& body, std::vector<std::tuple<std::wstring, std::function<void()>, ButtonKind>> items) {
    auto* row = body.add<Box>();
    std::vector<Button*> btns;
    for (auto& [label, fn, kind] : items) {
        auto* btn = row->add<Button>(kind, std::move(label));
        btn->onClick = std::move(fn);
        btns.push_back(btn);
    }
    row->onPreferredHeight = [btns](float width) {
        float x = 0, y = 0;
        for (auto* b : btns) {
            const float bw = (std::max)(82.0f, b->naturalWidth());
            if (x > 0 && x + bw > width) { x = 0; y += 40.0f; }
            x += bw + 8.0f;
        }
        return y + 36.0f;
    };
    row->onLayout = [btns](Box& owner) {
        const float w = owner.rect().width();
        float x = 0, y = 0;
        for (auto* b : btns) {
            const float bw = (std::max)(82.0f, b->naturalWidth());
            if (x > 0 && x + bw > w) { x = 0; y += 40.0f; }
            b->setRect({x, y, x + bw, y + 34.0f});
            x += bw + 8.0f;
        }
    };
}

} // namespace

void populateAudiobooksPage(Column& body, ShellState& state) {
    body.setGap(14.0f);

    if (!state.selectedAudiobookId.empty()) {
        addRowButtons(body, {
            {L"\u2190 Back to Audiobooks", [&state] { state.selectedAudiobookId.clear(); }, ButtonKind::Ghost},
        });
        body.add<DetailHeroCard>(state);

        const int resumeIdx = state.audiobookDetailResumeChapter;
        const std::wstring playLabel = (resumeIdx > 0 || state.audiobookDetailResumeMs > 0)
                                           ? (L"Resume Chapter " + std::to_wstring(resumeIdx + 1))
                                           : L"Play Chapter 1";
        addRowButtons(body, {
            {playLabel, [&state, resumeIdx] { state.requestPlayAudiobookChapter = resumeIdx; }, ButtonKind::Primary},
            {state.audiobookDetailSaved ? L"\u2713 In Your Books" : L"Save to Your Books",
             [&state] { state.requestToggleSaveAudiobook = true; }, ButtonKind::Secondary},
            {L"Download Book", [&state] { state.requestDownloadAudiobookAll = true; }, ButtonKind::Secondary},
        });

        const int chCount = static_cast<int>(state.audiobookDetailChapters.size());
        int playedCount = 0;
        for (const auto& c : state.audiobookDetailChapters) if (c.played) ++playedCount;
        std::wstring hdr = L"CHAPTERS  \u2022  " + std::to_wstring(chCount) + L" TOTAL";
        if (playedCount > 0) hdr += L"  \u2022  " + std::to_wstring(playedCount) + L" PLAYED";
        body.add<Label>(hdr, gfx::type::monoLabel, Tone::Tertiary);

        if (state.audiobookDetailLoading) {
            body.add<Label>(ot::core::trW(L"Loading chapters from LibriVox\u2026"), gfx::type::secondary, Tone::Secondary);
        } else if (state.audiobookDetailChapters.empty()) {
            body.add<Label>(ot::core::trW(L"No chapters available yet."), gfx::type::secondary, Tone::Tertiary);
        } else {
            for (int i = 0; i < chCount; ++i) {
                body.add<ChapterRowWidget>(state, state.audiobookDetailChapters[static_cast<size_t>(i)], i);
            }
        }
        return;
    }

    body.add<Label>(ot::core::trW(L"LIBRIVOX  \u2022  FREE PUBLIC-DOMAIN AUDIOBOOKS"), gfx::type::monoLabel, Tone::Tertiary);
    body.add<Label>(ot::core::trW(L"Audiobooks"), gfx::type::displayS);

    addRowButtons(body, {
        {L"Discover", [&state] { state.audiobooksTab = ShellState::AudiobooksTab::Discover; },
         state.audiobooksTab == ShellState::AudiobooksTab::Discover ? ButtonKind::Primary : ButtonKind::Secondary},
        {L"Search", [&state] { state.audiobooksTab = ShellState::AudiobooksTab::Search; },
         state.audiobooksTab == ShellState::AudiobooksTab::Search ? ButtonKind::Primary : ButtonKind::Secondary},
        {L"Your Books (" + std::to_wstring(state.audiobookSaved.size()) + L")",
         [&state] { state.audiobooksTab = ShellState::AudiobooksTab::YourBooks; },
         state.audiobooksTab == ShellState::AudiobooksTab::YourBooks ? ButtonKind::Primary : ButtonKind::Secondary},
    });

    if (state.audiobooksTab == ShellState::AudiobooksTab::Search) {
        auto* row = body.add<Box>();
        row->onPreferredHeight = [](float) { return 46.0f; };
        auto* input = row->add<TextBox>(TextBox::Look::Search, L"Search LibriVox by title or author\u2026");
        input->setConfig({200, false, false, true, false});
        input->setText(state.audiobooksSearchQuery, false);
        input->onChange = [&state](const std::wstring& q) { state.audiobooksSearchQuery = q; };
        input->onSubmit = [&state](const std::wstring&) { state.requestAudiobooksSearch = true; };
        auto* btn = row->add<Button>(ButtonKind::Primary, ot::core::trW(L"Search"));
        btn->onClick = [&state] { state.requestAudiobooksSearch = true; };
        row->onLayout = [input, btn](Box& owner) {
            const float w = owner.rect().width();
            const float bw = 96.0f;
            input->setRect({0.0f, 2.0f, (std::max)(120.0f, w - bw - 10.0f), 42.0f});
            btn->setRect({w - bw, 4.0f, w, 40.0f});
        };
    }

    if (state.audiobooksTab == ShellState::AudiobooksTab::Discover) {
        std::vector<std::tuple<std::wstring, std::function<void()>, ButtonKind>> chips;
        for (const auto g : ot::core::audiobook::browseGenres()) {
            const std::string gStr(g);
            chips.emplace_back(ot::core::toWide(gStr), [&state, gStr] {
                state.audiobooksGenre = gStr;
                state.requestAudiobooksBrowse = true;
            }, state.audiobooksGenre == gStr ? ButtonKind::Primary : ButtonKind::Secondary);
        }
        addRowButtons(body, std::move(chips));
    }

    if (!state.audiobooksStatus.empty()) {
        body.add<Label>(state.audiobooksStatus, gfx::type::secondary, Tone::Secondary);
    }

    const auto& list = state.audiobooksTab == ShellState::AudiobooksTab::Search
                           ? state.audiobookSearchResults
                           : (state.audiobooksTab == ShellState::AudiobooksTab::YourBooks
                                  ? state.audiobookSaved
                                  : state.audiobookDiscover);
    if (state.audiobooksLoading && list.empty()) {
        body.add<Label>(ot::core::trW(L"Loading audiobooks from LibriVox\u2026"), gfx::type::secondary, Tone::Secondary);
    } else if (list.empty()) {
        const wchar_t* emptyMsg = state.audiobooksTab == ShellState::AudiobooksTab::YourBooks
                                      ? L"No saved audiobooks yet. Open any book from Discover or Search to save and resume it."
                                      : (state.audiobooksTab == ShellState::AudiobooksTab::Search
                                             ? L"Search LibriVox above to find free public-domain audiobooks."
                                             : L"No audiobooks loaded yet.");
        body.add<Label>(emptyMsg, gfx::type::secondary, Tone::Tertiary);
    } else {
        body.add<AudiobookGrid>(state, list);
    }
}

} // namespace ot::ui::detail
