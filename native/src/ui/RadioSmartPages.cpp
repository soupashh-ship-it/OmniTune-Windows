#include "ui/RadioSmartPages.h"

#include "core/I18n.h"
#include "core/Util.h"
#include "ui/Controls.h"
#include "ui/ShellInternal.h"
#include "ui/ShellOverlays.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::ui::detail {
namespace {

using gfx::Rect;

constexpr std::array<std::pair<std::string_view, std::wstring_view>, 12> kRadioGenres{{
    {"pop", L"Pop"}, {"rock", L"Rock"}, {"jazz", L"Jazz"}, {"classical", L"Classical"},
    {"electronic", L"Electronic"}, {"hiphop", L"Hip-Hop"}, {"lofi", L"Lo-Fi"},
    {"chillout", L"Chill"}, {"news", L"News"}, {"80s", L"80s"},
    {"90s", L"90s"}, {"indie", L"Indie"}
}};

constexpr std::array<std::wstring_view, 9> kStationMoods{
    L"chill", L"happy", L"energetic", L"melancholic", L"romantic", L"dark", L"uplifting", L"dreamy", L"party"
};
constexpr std::array<std::wstring_view, 18> kStationGenres{
    L"pop", L"rock", L"indie", L"electronic", L"hip hop", L"jazz", L"soul", L"house", L"ambient",
    L"metal", L"folk", L"classical", L"r&b", L"techno", L"trip hop", L"punk", L"reggae", L"blues"
};

bool equalInsensitive(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (std::towlower(left[i]) != std::towlower(right[i])) return false;
    return true;
}

bool sameSeed(const StationMixSeedUiState& left, const StationMixSeedUiState& right) {
    if (left.kind != right.kind) return false;
    if (!left.id.empty() && !right.id.empty()) return left.id == right.id;
    if (left.kind == 1 && !left.artistName.empty() && !right.artistName.empty())
        return equalInsensitive(left.name, right.name) && equalInsensitive(left.artistName, right.artistName);
    return equalInsensitive(left.name, right.name);
}

std::vector<StationMixSeedUiState> selectedSeeds(const ShellState& state) {
    if (!state.stationMixDraftSeedsDirty && !state.stationMixDraft.seeds.empty())
        return state.stationMixDraft.seeds;

    std::vector<StationMixSeedUiState> result;
    const auto add = [&](StationMixSeedUiState seed) {
        if (seed.name.empty() || result.size() >= 5) return;
        if (std::any_of(result.begin(), result.end(), [&](const auto& current) { return sameSeed(current, seed); })) return;
        const auto original = std::find_if(state.stationMixDraft.seeds.begin(), state.stationMixDraft.seeds.end(),
            [&](const auto& current) { return sameSeed(current, seed); });
        result.push_back(original == state.stationMixDraft.seeds.end() ? std::move(seed) : *original);
    };
    for (const auto& seed : state.stationMixDraft.seeds)
        if (seed.kind == 0 || seed.kind == 1 || seed.kind == 3) add(seed);

    std::size_t begin = 0;
    while (begin <= state.stationMixTags.size()) {
        const std::size_t end = state.stationMixTags.find(L',', begin);
        const std::size_t first = state.stationMixTags.find_first_not_of(L" \t\r\n", begin);
        if (first != std::wstring::npos && (end == std::wstring::npos || first < end)) {
            const std::size_t last = state.stationMixTags.find_last_not_of(L" \t\r\n",
                end == std::wstring::npos ? state.stationMixTags.size() - 1 : end - 1);
            if (last != std::wstring::npos && last >= first) {
                StationMixSeedUiState seed;
                seed.name.assign(state.stationMixTags.data() + first, last - first + 1);
                const bool mood = std::any_of(kStationMoods.begin(), kStationMoods.end(), [&](auto candidate) {
                    return equalInsensitive(candidate, seed.name);
                });
                seed.kind = mood ? 3 : 2;
                add(std::move(seed));
            }
        }
        if (end == std::wstring::npos) break;
        begin = end + 1;
    }
    return result;
}

void setBackRoute(ShellState& state, Route route) {
    state.routeTransitionDirection = -1;
    state.routeTransitionDirectionExplicit = true;
    state.route = route;
}

void startNewStationMix(ShellState& state, Route backRoute) {
    state.stationMixDraft = {};
    state.stationMixDraftSeedsDirty = false;
    state.stationMixSearchResults.clear();
    state.stationMixSearchLoading = false;
    state.stationMixSearchScheduledAtMs = 0;
    ++state.stationMixSearchRequestId;
    state.stationMixName.clear();
    state.stationMixArtist.clear();
    state.stationMixTags.clear();
    state.stationMixEraFrom.clear();
    state.stationMixEraTo.clear();
    state.stationMixDiscovery = 45;
    state.stationMixRecordings.clear();
    state.stationMixStatus.clear();
    state.stationMixQueueOnComplete = false;
    state.stationMixBackRoute = backRoute;
    state.stationMixNameFocused = false;
    state.stationMixArtistFocused = false;
    state.stationMixTagsFocused = false;
    state.stationMixEraFromFocused = false;
    state.stationMixEraToFocused = false;
    state.route = Route::StationMix;
}

void openStationMix(ShellState& state, const SavedStationMixUiState& station, Route backRoute, bool play) {
    state.stationMixDraft = station;
    state.stationMixName = station.name;
    state.stationMixArtist.clear();
    state.stationMixTags.clear();
    for (const auto& seed : station.seeds) {
        if (seed.kind == 0 && state.stationMixArtist.empty()) state.stationMixArtist = seed.name;
        else if (seed.kind == 2) {
            if (!state.stationMixTags.empty()) state.stationMixTags += L", ";
            state.stationMixTags += seed.name;
        }
    }
    state.stationMixDiscovery = station.discovery;
    state.stationMixEraFrom = station.eraFrom > 0 ? std::to_wstring(station.eraFrom) : L"";
    state.stationMixEraTo = station.eraTo > 0 ? std::to_wstring(station.eraTo) : L"";
    state.stationMixDraftSeedsDirty = false;
    state.stationMixBackRoute = backRoute;
    state.stationMixRecordings.clear();
    state.stationMixSearchResults.clear();
    state.stationMixSearchLoading = false;
    state.stationMixSearchScheduledAtMs = 0;
    ++state.stationMixSearchRequestId;
    state.stationMixStatus.clear();
    state.stationMixNameFocused = false;
    state.stationMixArtistFocused = false;
    state.stationMixTagsFocused = false;
    state.stationMixEraFromFocused = false;
    state.stationMixEraToFocused = false;
    state.stationMixQueueOnComplete = play;
    state.requestStationMixGenerate = play;
    state.route = Route::StationMix;
}

void removeSeed(ShellState& state, const StationMixSeedUiState& seed) {
    std::erase_if(state.stationMixDraft.seeds, [&](const auto& current) { return sameSeed(current, seed); });
    if (seed.kind == 0 && equalInsensitive(state.stationMixArtist, seed.name)) state.stationMixArtist.clear();
    if (seed.kind == 2 || seed.kind == 3) {
        std::vector<std::wstring> kept;
        std::size_t begin = 0;
        while (begin <= state.stationMixTags.size()) {
            const std::size_t end = state.stationMixTags.find(L',', begin);
            const std::size_t first = state.stationMixTags.find_first_not_of(L" \t\r\n", begin);
            if (first != std::wstring::npos && (end == std::wstring::npos || first < end)) {
                const std::size_t last = state.stationMixTags.find_last_not_of(L" \t\r\n",
                    end == std::wstring::npos ? state.stationMixTags.size() - 1 : end - 1);
                if (last != std::wstring::npos && last >= first) {
                    std::wstring name(state.stationMixTags.data() + first, last - first + 1);
                    if (!equalInsensitive(name, seed.name)) kept.push_back(std::move(name));
                }
            }
            if (end == std::wstring::npos) break;
            begin = end + 1;
        }
        state.stationMixTags.clear();
        for (const auto& name : kept) {
            if (!state.stationMixTags.empty()) state.stationMixTags += L", ";
            state.stationMixTags += name;
        }
    }
    state.stationMixDraftSeedsDirty = true;
    ++state.stationMixSeedRevision;
    state.stationMixSearchResults.clear();
}

void toggleTag(ShellState& state, int kind, std::wstring_view name) {
    StationMixSeedUiState seed;
    seed.kind = kind;
    seed.name = name;
    const auto current = selectedSeeds(state);
    const auto found = std::find_if(current.begin(), current.end(), [&](const auto& item) { return sameSeed(item, seed); });
    if (found != current.end()) {
        removeSeed(state, *found);
        return;
    }
    if (current.size() >= 5) {
        state.stationMixStatus = L"Maximum five seeds allowed.";
        return;
    }
    if (kind == 2) {
        if (!state.stationMixTags.empty()) state.stationMixTags += L", ";
        state.stationMixTags += name;
    } else {
        state.stationMixDraft.seeds.push_back(std::move(seed));
    }
    state.stationMixDraftSeedsDirty = true;
    ++state.stationMixSeedRevision;
    state.stationMixStatus.clear();
}

Button* addSizedButton(Column& parent, ButtonKind kind, std::wstring label, float height = 40.0f) {
    auto* button = parent.add<Button>(kind, std::move(label));
    button->setRect({0.0f, 0.0f, 0.0f, height});
    return button;
}

class PaneCard final : public Widget {
public:
    PaneCard() : content_(add<Column>(10.0f, 12.0f, 12.0f, 12.0f)) { hitTestVisible = false; }
    Column& content() { return *content_; }
    float preferredHeight(float width) override { return content_->preferredHeight((std::max)(0.0f, width - 24.0f)) + 24.0f; }
    void layout() override { content_->setRect({12.0f, 12.0f, rect().width() - 12.0f, rect().height() - 12.0f}); }
    void paint(Canvas& canvas) override {
        canvas.fillRounded(rect(), radii().surface, colors().bgRaised);
        canvas.strokeRounded(rect(), radii().surface, colors().hairDefault);
        paintChildren(canvas);
    }
private:
    Column* content_;
};

class AdaptiveSplit final : public Widget {
public:
    AdaptiveSplit() : left_(add<PaneCard>()), right_(add<PaneCard>()) { hitTestVisible = false; }
    PaneCard& left() { return *left_; }
    PaneCard& right() { return *right_; }
    float preferredHeight(float width) override {
        if (width >= 880.0f) {
            const float leftWidth = (std::min)(300.0f, width * 0.34f);
            const float rightWidth = (std::max)(0.0f, width - leftWidth - 16.0f);
            return (std::max)(left_->preferredHeight(leftWidth), right_->preferredHeight(rightWidth));
        }
        return left_->preferredHeight(width) + 14.0f + right_->preferredHeight(width);
    }
    void layout() override {
        const float width = rect().width();
        if (width >= 880.0f) {
            const float leftWidth = (std::min)(300.0f, width * 0.34f);
            left_->setRect({0.0f, 0.0f, leftWidth, rect().height()});
            right_->setRect({leftWidth + 16.0f, 0.0f, width, rect().height()});
        } else {
            const float leftHeight = left_->preferredHeight(width);
            left_->setRect({0.0f, 0.0f, width, leftHeight});
            right_->setRect({0.0f, leftHeight + 14.0f, width, rect().height()});
        }
    }
private:
    PaneCard* left_;
    PaneCard* right_;
};

class RadioGenreGrid;

class RadioGenreChip final : public Button {
public:
    RadioGenreChip(RadioGenreGrid& owner, std::size_t index, std::wstring label)
        : Button(ButtonKind::Chip, std::move(label)), owner_(&owner), index_(index) {}
    bool onKeyDown(const KeyEvent& event) override;
    void onFocusChanged(bool focused) override;
private:
    RadioGenreGrid* owner_;
    std::size_t index_;
};

class RadioGenreGrid final : public Widget {
public:
    explicit RadioGenreGrid(ShellState& state) : state_(&state) {
        std::vector<std::pair<std::string, std::wstring>> tags;
        if (!state.radioDynamicTags.empty()) {
            const std::size_t limit = (std::min<std::size_t>)(16, state.radioDynamicTags.size());
            tags.reserve(limit);
            for (std::size_t i = 0; i < limit; ++i) {
                const auto& [name, count] = state.radioDynamicTags[i];
                std::wstring label = core::toWide(name);
                if (!label.empty()) label[0] = static_cast<wchar_t>(std::towupper(label[0]));
                if (count > 0) label += L" (" + std::to_wstring(count) + L")";
                tags.emplace_back(name, std::move(label));
            }
        } else {
            tags.reserve(kRadioGenres.size());
            for (const auto& [tag, label] : kRadioGenres) {
                tags.emplace_back(std::string(tag), std::wstring(label));
            }
        }
        for (std::size_t i = 0; i < tags.size(); ++i) {
            const std::string tag = tags[i].first;
            auto* chip = add<RadioGenreChip>(*this, i, std::move(tags[i].second));
            chip->setActive(state.radioActiveTag == core::toWide(tag));
            chip->onClick = [this, i, tag] {
                state_->radioGenreFocusIndex = static_cast<int>(i);
                updateRovingFocus();
                const std::wstring wideTag = core::toWide(tag);
                state_->radioActiveTag = state_->radioActiveTag == wideTag ? L"" : wideTag;
                state_->radioTab = RadioTab::Discover;
                state_->radioSearchOffset = 0;
                state_->scrolls[scrollIndexFor(ScrollSurface::Radio)] = {};
                if (!state_->radioLoading) state_->requestRadioSearch = true;
            };
            chips_.push_back(chip);
        }
        updateRovingFocus();
    }
    float preferredHeight(float width) override {
        const int columns = columnsFor(width);
        const int rows = (static_cast<int>(chips_.size()) + columns - 1) / columns;
        return rows * 34.0f + (std::max)(0, rows - 1) * 6.0f;
    }
    void layout() override {
        constexpr float gap = 6.0f;
        constexpr float minWidth = 78.0f;
        const int columns = columnsFor(rect().width());
        const float cellWidth = (rect().width() - static_cast<float>(columns - 1) * gap) / columns;
        for (std::size_t i = 0; i < chips_.size(); ++i) {
            const int row = static_cast<int>(i) / columns;
            const int column = static_cast<int>(i) % columns;
            const float x = static_cast<float>(column) * (cellWidth + gap);
            const float y = static_cast<float>(row) * 40.0f;
            chips_[i]->setRect({x, y, x + (std::max)(minWidth, cellWidth), y + 34.0f});
        }
        updateRovingFocus();
    }
    bool moveFocus(std::size_t index, UINT key) {
        if (chips_.empty()) return false;
        const int columns = columnsFor(rect().width());
        const int row = static_cast<int>(index) / columns;
        int column = static_cast<int>(index) % columns;
        int target = static_cast<int>(index);
        if (key == VK_LEFT && column > 0) --target;
        else if (key == VK_RIGHT && index + 1 < chips_.size() && column + 1 < columns) ++target;
        else if (key == VK_UP && row > 0) target -= columns;
        else if (key == VK_DOWN && index + static_cast<std::size_t>(columns) < chips_.size()) target += columns;
        else return false;
        state_->radioGenreFocusIndex = target;
        updateRovingFocus();
        if (auto* window = this->window()) window->focusByKeyboard(chips_[static_cast<std::size_t>(target)]);
        return true;
    }
    void focused(std::size_t index) {
        state_->radioGenreFocusIndex = static_cast<int>(index);
        updateRovingFocus();
    }
private:
    static int columnsFor(float width) {
        return std::clamp(static_cast<int>((width + 6.0f) / 84.0f), 1, 12);
    }
    void updateRovingFocus() {
        const int index = std::clamp(state_->radioGenreFocusIndex, 0, static_cast<int>(chips_.size()) - 1);
        state_->radioGenreFocusIndex = index;
        for (std::size_t i = 0; i < chips_.size(); ++i) chips_[i]->focusable = static_cast<int>(i) == index;
    }
    ShellState* state_;
    std::vector<RadioGenreChip*> chips_;
};

bool RadioGenreChip::onKeyDown(const KeyEvent& event) {
    if (!event.ctrl && !event.alt && !event.shift &&
        (event.vk == VK_LEFT || event.vk == VK_RIGHT || event.vk == VK_UP || event.vk == VK_DOWN))
        return owner_->moveFocus(index_, event.vk);
    return Button::onKeyDown(event);
}

void RadioGenreChip::onFocusChanged(bool focused) {
    if (focused) owner_->focused(index_);
}

class RadioStationCard final : public Widget {
public:
    RadioStationCard(ShellState& state, RadioStationUiState station, int index, bool favorite)
        : state_(&state), index_(index), cover_(core::toWide(station.favicon)),
          title_(add<Label>(std::move(station.name), gfx::type::body)),
          details_(add<Label>(std::move(station.country), gfx::type::caption, Tone::Tertiary)),
          badge_(station.codec.empty() ? L"" : core::toWide(station.codec) +
                 (station.bitrate > 0 ? L" \u00B7 " + std::to_wstring(station.bitrate) : L"")),
          play_(add<Button>(ButtonKind::Icon, L"", active_ ? "pause" : "play")),
          favorite_(add<Button>(ButtonKind::Icon, L"", favorite ? "heart-filled" : "heart")) {
        active_ = state.playbackIsRadio && state.nowPlayingTitle == title_->text();
        play_->setTooltip(active_ ? ot::core::trW(L"On air") : ot::core::trW(L"Play station"));
        play_->setActive(active_);
        play_->onClick = [this] { state_->requestPlayRadioIndex = index_; };
        favorite_->setTooltip(favorite ? ot::core::trW(L"Remove from favorites") : ot::core::trW(L"Favorite station"));
        favorite_->setActive(favorite);
        favorite_->onClick = [this] { state_->requestToggleRadioFavoriteIndex = index_; };
    }
    float preferredHeight(float) override { return 64.0f; }
    void layout() override {
        const float width = rect().width();
        const float badgeW = badge_.empty() ? 0.0f : 92.0f;
        const float rightEdge = width - 84.0f - badgeW;
        title_->setRect({64.0f, 12.0f, (std::max)(80.0f, rightEdge), 34.0f});
        details_->setRect({64.0f, 34.0f, (std::max)(80.0f, rightEdge), 54.0f});
        play_->setRect({width - 72.0f, 16.0f, width - 40.0f, 48.0f});
        favorite_->setRect({width - 38.0f, 16.0f, width - 6.0f, 48.0f});
    }
    void paint(Canvas& canvas) override {
        const Rect r = rect();
        canvas.fillRounded(r, radii().surface, active_ ? accent().tint06 : colors().bgRaised);
        const Rect art{r.left + 10.0f, r.cy() - 22.0f, r.left + 54.0f, r.cy() + 22.0f};
        canvas.fillRounded(art, radii().art, colors().bgOverlay);
        if (cover_.empty() || !canvas.renderer().drawCachedCover(cover_, art, 1.f, radii().art))
            canvas.icon("radio", {art.cx() - 9.0f, art.cy() - 9.0f, art.cx() + 9.0f, art.cy() + 9.0f}, colors().fgSecondary);
        if (!badge_.empty()) {
            const Rect pill{r.right - 166.0f, r.cy() - 10.0f, r.right - 82.0f, r.cy() + 10.0f};
            canvas.fillRounded(pill, radii().badge, colors().bgOverlay);
            canvas.strokeRounded(pill, radii().badge, colors().hairSubtle);
            canvas.text(badge_, gfx::type::monoBadge, pill, colors().fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Center);
        }
        canvas.strokeRounded(r, radii().surface, active_ ? accent().base : colors().hairSubtle);
        paintChildren(canvas);
    }
private:
    ShellState* state_;
    int index_;
    bool active_ = false;
    std::wstring cover_;
    Label* title_;
    Label* details_;
    std::wstring badge_;
    Button* play_;
    Button* favorite_;
};

class SavedStationCard final : public Widget {
public:
    SavedStationCard(ShellState& state, SavedStationMixUiState station)
        : state_(&state), station_(std::move(station)),
          title_(add<Label>(station_.name, gfx::type::sectionTitle)),
          summary_(add<Label>(L"")), play_(add<Button>(ButtonKind::Primary, ot::core::trW(L"Generate and queue"))),
          edit_(add<Button>(ButtonKind::Secondary, ot::core::trW(L"Edit station"))) {
        std::wstring seeds;
        for (const auto& seed : station_.seeds) {
            if (seed.name.empty()) continue;
            if (!seeds.empty()) seeds += L" · ";
            seeds += seed.name;
        }
        summary_->setText(seeds.empty() ? ot::core::trW(L"ListenBrainz station") : seeds);
        play_->onClick = [this] { openStationMix(*state_, station_, Route::Radio, true); };
        edit_->onClick = [this] { openStationMix(*state_, station_, Route::Radio, false); };
    }
    float preferredHeight(float) override { return 212.0f; }
    void layout() override {
        const float width = rect().width();
        title_->setRect({12.0f, 10.0f, width - 12.0f, 38.0f});
        summary_->setRect({12.0f, 44.0f, width - 12.0f, 88.0f});
        play_->setRect({12.0f, 104.0f, width - 12.0f, 144.0f});
        edit_->setRect({12.0f, 154.0f, width - 12.0f, 194.0f});
    }
    void paint(Canvas& canvas) override {
        canvas.fillRounded(rect(), radii().surface, colors().bgRaised);
        canvas.strokeRounded(rect(), radii().surface, colors().hairDefault);
        paintChildren(canvas);
    }
private:
    ShellState* state_;
    SavedStationMixUiState station_;
    Label* title_;
    Label* summary_;
    Button* play_;
    Button* edit_;
};

std::wstring radioCountryLabel(const ShellState& state) {
    for (const auto& [code, name] : radioCountries())
        if (code == state.radioCountryCode) return std::wstring(name);
    return L"All Countries";
}

void requestRadioSearch(ShellState& state) {
    if (state.radioLoading) return;
    state.radioSearchOffset = 0;
    state.scrolls[scrollIndexFor(ScrollSurface::Radio)] = {};
    state.requestRadioSearch = true;
}

std::wstring stationMeta(const RadioStationUiState& station) {
    std::wstring value;
    if (!station.codec.empty()) value = core::toWide(station.codec);
    if (station.bitrate > 0) {
        if (!value.empty()) value += L" · ";
        value += std::to_wstring(station.bitrate) + L" kbps";
    }
    if (!station.countryCode.empty()) {
        if (!value.empty()) value += L" · ";
        value += core::toWide(station.countryCode);
    }
    return value;
}

class SmartListRuleControls final : public Widget {
public:
    explicit SmartListRuleControls(ShellState& state) : state_(&state) {
        hitTestVisible = false;
        static constexpr std::array<std::string_view, 10> fields{
            "plays", "title", "artist", "album", "year", "bpm", "duration", "genre", "liked", "downloaded"};
        static constexpr std::array<std::string_view, 6> operators{"gt", "lt", "eq", "contains", "is", "known"};
        auto* field = add<Button>(ButtonKind::Secondary, L"Field: " + core::toWide(state.smartListField));
        field->onClick = [this] {
            const auto found = std::find(fields.begin(), fields.end(), state_->smartListField);
            const std::size_t next = found == fields.end() ? 0 :
                (static_cast<std::size_t>(found - fields.begin()) + 1) % fields.size();
            state_->smartListField = fields[next];
        };
        buttons_.push_back(field);
        auto* op = add<Button>(ButtonKind::Secondary, L"Op: " + core::toWide(state.smartListOperator));
        op->onClick = [this] {
            const auto found = std::find(operators.begin(), operators.end(), state_->smartListOperator);
            const std::size_t next = found == operators.end() ? 0 :
                (static_cast<std::size_t>(found - operators.begin()) + 1) % operators.size();
            state_->smartListOperator = operators[next];
        };
        buttons_.push_back(op);
        auto* allGroup = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Add All group"));
        allGroup->onClick = [this] {
            state_->smartListAnyGroup = false;
            state_->requestSmartListToggleGroup = true;
        };
        buttons_.push_back(allGroup);
        auto* anyGroup = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Add Any group"));
        anyGroup->onClick = [this] {
            state_->smartListAnyGroup = true;
            state_->requestSmartListToggleGroup = true;
        };
        buttons_.push_back(anyGroup);
        auto* addRule = add<Button>(ButtonKind::Primary, ot::core::trW(L"Add rule"));
        addRule->onClick = [this] {
            if (state_->smartListSelectedIndex >= 0) state_->requestSmartListAddRule = true;
        };
        buttons_.push_back(addRule);
        auto* remove = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Delete list"));
        remove->setDestructive(true);
        remove->setEnabled(state.smartListSelectedIndex >= 0);
        remove->onClick = [this] { if (state_->smartListSelectedIndex >= 0) state_->requestSmartListDelete = true; };
        buttons_.push_back(remove);
    }
    float preferredHeight(float width) override { return place(width, false); }
    void layout() override { (void)place(rect().width(), true); }
private:
    float place(float width, bool apply) {
        constexpr float kH = 36.0f, kGap = 8.0f;
        float x = 0.0f, y = 0.0f;
        const float maxW = (std::max)(120.0f, width);
        for (auto* btn : buttons_) {
            const float bw = (std::min)(maxW, (std::max)(78.0f, btn->naturalWidth() + 4.0f));
            if (x > 0.0f && x + bw > maxW) {
                x = 0.0f;
                y += kH + kGap;
            }
            if (apply) btn->setRect(gfx::makeRect(x, y, bw, kH));
            x += bw + kGap;
        }
        return y + kH;
    }
    ShellState* state_;
    std::vector<Button*> buttons_;
};

void addSmartListEditor(PaneCard& pane, ShellState& state) {
    auto& content = pane.content();
    content.add<Label>(ot::core::trW(L"Rule editor"), gfx::type::sectionTitle);
    if (state.smartListSelectedIndex < 0 || state.smartListSelectedIndex >= static_cast<int>(state.smartRuleLists.size())) {
        content.add<Label>(ot::core::trW(L"Choose a rule list or create one to edit its conditions and preview matching tracks."),
                           gfx::type::secondary, Tone::Tertiary);
        return;
    }

    const auto& list = state.smartRuleLists[static_cast<std::size_t>(state.smartListSelectedIndex)];
    content.add<Label>(core::toWide(list.name) + L" · " + std::to_wstring(list.lastCount) + L" matches",
                       gfx::type::body, Tone::Secondary);
    auto* value = content.add<TextBox>(TextBox::Look::Field, L"Rule value");
    value->setTooltip(L"smartlist.value");
    value->setConfig({80, false, false, false, false});
    value->setText(state.smartListValueInput);
    value->onChange = [&state](const std::wstring& text) { state.smartListValueInput = text; };
    value->onFocus = [&state] { state.smartListValueFocused = true; };
    value->onBlur = [&state] { state.smartListValueFocused = false; };
    value->onSubmit = [&state](const std::wstring&) {
        if (state.smartListSelectedIndex >= 0) state.requestSmartListAddRule = true;
    };
    content.add<SmartListRuleControls>(state);
    if (list.groups.empty() && list.rules.empty()) {
        content.add<Label>(ot::core::trW(L"Add an All or Any group, then add a rule. Results update from your listening history."),
                           gfx::type::secondary, Tone::Tertiary);
    }
    for (const auto& group : list.groups) {
        content.add<Label>(group.matchAny ? ot::core::trW(L"ANY OF THESE") : ot::core::trW(L"ALL OF THESE"), gfx::type::monoLabel, Tone::Accent);
        for (const auto& rule : group.rules) {
            const std::string text = rule.field + "  " + rule.op + "  " + rule.value1;
            content.add<Label>(core::toWide(text), gfx::type::secondary, Tone::Secondary);
        }
    }
    for (const auto& rule : list.rules) {
        const std::string text = rule.field + "  " + rule.op + "  " + rule.value1;
        content.add<Label>(core::toWide(text), gfx::type::secondary, Tone::Secondary);
    }
    content.add<Label>(L"Matching tracks · " + std::to_wstring(state.smartListResults.size()),
                       gfx::type::monoLabel, Tone::Tertiary);
    const std::size_t shown = (std::min<std::size_t>)(state.smartListResults.size(), 10);
    for (std::size_t i = 0; i < shown; ++i) {
        const auto& track = state.smartListResults[i];
        content.add<Label>(core::toWide(track.title + "  ·  " + track.artist), gfx::type::secondary, Tone::Secondary);
    }
    if (state.smartListResults.empty())
        content.add<Label>(ot::core::trW(L"No tracks currently match these rules."), gfx::type::secondary, Tone::Tertiary);
    if (!state.smartListStatus.empty()) content.add<Label>(state.smartListStatus, gfx::type::caption, Tone::Tertiary);
}

} // namespace

void populateRadioPage(Column& body, ShellState& state) {
    body.add<Label>(ot::core::trW(L"LIVE RADIO \u00B7 RADIO-BROWSER.INFO"), gfx::type::monoLabel, Tone::Tertiary);
    auto* heading = body.add<Label>(ot::core::trW(L"Radio"), gfx::type::displayM.withSize(40));
    heading->setWrap(false);

    if (state.playbackIsRadio)
        body.add<Label>(L"ON AIR  ·  " + state.nowPlayingTitle, gfx::type::monoLabel, Tone::Accent);
    if (!state.savedStationMixes.empty()) body.add<Label>(ot::core::trW(L"Your stations"), gfx::type::sectionTitle);
    auto* createMix = body.add<Grid>(176.0f, 10.0f, [](float) { return 42.0f; });
    auto* create = createMix->add<Button>(ButtonKind::Primary, ot::core::trW(L"Create custom station"));
    create->onClick = [&state] { startNewStationMix(state, Route::Radio); };
    auto* openSmartLists = createMix->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Smart Lists"));
    openSmartLists->onClick = [&state] { state.route = Route::SmartLists; };

    if (!state.savedStationMixes.empty()) {
        auto* mixes = body.add<Grid>(196.0f, 12.0f, [](float) { return 212.0f; });
        const std::size_t count = (std::min<std::size_t>)(state.savedStationMixes.size(), 50);
        for (std::size_t i = 0; i < count; ++i) mixes->add<SavedStationCard>(state, state.savedStationMixes[i]);
    }

    body.add<Label>(ot::core::trW(L"Discover live radio"), gfx::type::sectionTitle);
    auto* search = body.add<TextBox>(TextBox::Look::Search, L"Search stations by name");
    search->setTooltip(L"radio.search");
    search->setConfig({128, false, false, false, false});
    search->setText(state.radioSearchQuery);
    search->onChange = [&state](const std::wstring& text) { state.radioSearchQuery = text; };
    search->onFocus = [&state] { state.radioSearchFocused = true; };
    search->onBlur = [&state] { state.radioSearchFocused = false; };
    search->onSubmit = [&state](const std::wstring&) { requestRadioSearch(state); };

    auto* controls = body.add<Grid>(142.0f, 8.0f, [](float) { return 38.0f; });
    auto* searchButton = controls->add<Button>(ButtonKind::Primary, ot::core::trW(L"Search stations"));
    searchButton->setEnabled(!state.radioLoading);
    searchButton->onClick = [&state] { requestRadioSearch(state); };
    auto* country = controls->add<Button>(ButtonKind::Secondary, radioCountryLabel(state));
    country->setDropdown(true);
    country->onClick = [&state] { openShellOverlay(state, ShellOverlayId::RadioCountryMenu); };
    auto* custom = controls->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Add custom stream"));
    custom->onClick = [&state] {
        state.radioCustomNameFocused = true;
        state.radioCustomUrlFocused = false;
        state.radioCustomName.clear();
        state.radioCustomUrl.clear();
        state.radioSearchStatus.clear();
        openShellOverlay(state, ShellOverlayId::RadioCustomDialog);
    };

    auto* tabs = body.add<Grid>(112.0f, 8.0f, [](float) { return 36.0f; });
    constexpr std::array<std::pair<RadioTab, std::wstring_view>, 3> labels{{
        {RadioTab::Discover, L"Discover"}, {RadioTab::Favorites, L"Favorites"}, {RadioTab::Recent, L"Recently played"}
    }};
    for (const auto& [tab, label] : labels) {
        auto* button = tabs->add<Button>(ButtonKind::Tab, std::wstring(label));
        button->setActive(state.radioTab == tab);
        button->onClick = [&state, tab] {
            state.radioTab = tab;
            state.scrolls[scrollIndexFor(ScrollSurface::Radio)] = {};
            if (tab == RadioTab::Discover && state.radioStations.empty() && !state.radioLoading &&
                state.radioSearchStatus.empty()) state.requestRadioSearch = true;
        };
    }

    body.add<Label>(ot::core::trW(L"Browse by genre"), gfx::type::sectionTitle);
    body.add<RadioGenreGrid>(state);
    const auto& stations = state.radioTab == RadioTab::Favorites ? state.radioFavorites :
                           state.radioTab == RadioTab::Recent ? state.radioRecent : state.radioStations;
    if (!state.radioSearchStatus.empty()) body.add<Label>(state.radioSearchStatus, gfx::type::caption, Tone::Tertiary);
    if (state.radioLoading) {
        body.add<Label>(ot::core::trW(L"Loading stations…"), gfx::type::secondary, Tone::Tertiary);
    } else if (stations.empty()) {
        const std::wstring empty = state.radioTab == RadioTab::Favorites ? L"Your favorites will appear here." :
            state.radioTab == RadioTab::Recent ? L"Stations you play will appear here." :
            L"Choose a genre or search for a station to begin browsing.";
        body.add<Label>(empty, gfx::type::secondary, Tone::Tertiary);
    } else {
        auto* stationGrid = body.add<Grid>(360.0f, 12.0f, [](float) { return 64.0f; });
        for (std::size_t i = 0; i < stations.size(); ++i) {
            const auto& station = stations[i];
            const bool favorite = std::any_of(state.radioFavorites.begin(), state.radioFavorites.end(),
                [&](const auto& item) { return item.id == station.id; });
            RadioStationUiState display = station;
            const std::wstring meta = stationMeta(station);
            if (display.country.empty()) display.country = meta;
            else if (!meta.empty()) display.country += L" · " + meta;
            stationGrid->add<RadioStationCard>(state, std::move(display), static_cast<int>(i), favorite);
        }
    }
    if (state.radioTab == RadioTab::Discover && state.radioHasMore) {
        auto* more = body.add<Button>(ButtonKind::Secondary, ot::core::trW(L"Load more stations"));
        more->setRect({0.0f, 0.0f, 0.0f, 40.0f});
        more->setEnabled(!state.radioLoading);
        more->onClick = [&state] { if (!state.radioLoading) state.requestRadioLoadMore = true; };
    }
}

void populateStationMixPage(Column& body, ShellState& state) {
    auto* back = body.add<Button>(ButtonKind::Ghost,
        state.stationMixBackRoute == Route::SmartLists ? L"Back to Smart Lists" : ot::core::trW(L"Back to Radio"));
    back->setRect({0.0f, 0.0f, 0.0f, 36.0f});
    back->onClick = [&state] { setBackRoute(state, state.stationMixBackRoute); };
    body.add<Label>(state.stationMixDraft.id.empty() ? ot::core::trW(L"Create a Station Mix") : ot::core::trW(L"Edit Station Mix"), gfx::type::title);
    body.add<Label>(ot::core::trW(L"Build a ListenBrainz station from up to five seeds, then queue its resolved tracks."),
                    gfx::type::secondary, Tone::Tertiary);

    body.add<Label>(ot::core::trW(L"Station name"), gfx::type::monoLabel, Tone::Tertiary);
    auto* name = body.add<TextBox>(TextBox::Look::Field, L"Name this station");
    name->setTooltip(L"stationmix.name");
    name->setConfig({80, false, false, false, false});
    name->setText(state.stationMixName);
    name->onChange = [&state](const std::wstring& text) { state.stationMixName = text; };
    name->onFocus = [&state] { state.stationMixNameFocused = true; };
    name->onBlur = [&state] { state.stationMixNameFocused = false; };

    body.add<Label>(ot::core::trW(L"Find an artist or track"), gfx::type::monoLabel, Tone::Tertiary);
    auto* artistSearch = body.add<Grid>(180.0f, 8.0f, [](float) { return 40.0f; });
    auto* artist = artistSearch->add<TextBox>(TextBox::Look::Search, L"Artist or song name");
    artist->setTooltip(L"stationmix.artist");
    artist->setConfig({180, false, false, false, false});
    artist->setText(state.stationMixArtist);
    artist->onChange = [&state](const std::wstring& text) {
        state.stationMixArtist = text;
        state.stationMixDraftSeedsDirty = true;
        state.stationMixSearchResults.clear();
    };
    artist->onFocus = [&state] { state.stationMixArtistFocused = true; };
    artist->onBlur = [&state] { state.stationMixArtistFocused = false; };
    artist->onSubmit = [&state](const std::wstring&) {
        if (!state.stationMixArtist.empty() && !state.stationMixSearchLoading)
            state.requestStationMixSearch = true;
    };
    auto* find = artistSearch->add<Button>(ButtonKind::Primary,
        state.stationMixSearchLoading ? ot::core::trW(L"Searching…") : ot::core::trW(L"Find"));
    find->setEnabled(!state.stationMixSearchLoading);
    find->onClick = [&state] {
        if (!state.stationMixArtist.empty() && !state.stationMixSearchLoading)
            state.requestStationMixSearch = true;
    };
    if (state.stationMixSearchLoading) body.add<Label>(ot::core::trW(L"Searching YouTube Music…"), gfx::type::caption, Tone::Tertiary);
    for (std::size_t i = 0; i < state.stationMixSearchResults.size() && i < 8; ++i) {
        const auto seed = state.stationMixSearchResults[i];
        auto* result = body.add<Button>(ButtonKind::Ghost,
            seed.name + (seed.artistName.empty() ? L"" : L" · " + seed.artistName));
        result->setRect({0.0f, 0.0f, 0.0f, 38.0f});
        result->onClick = [&state, seed] {
            const auto current = selectedSeeds(state);
            if (std::any_of(current.begin(), current.end(), [&](const auto& item) { return sameSeed(item, seed); })) {
                state.stationMixSearchResults.clear();
                state.stationMixStatus.clear();
                return;
            }
            if (current.size() >= 5) {
                state.stationMixStatus = L"Maximum five seeds allowed.";
                return;
            }
            state.stationMixDraft.seeds.push_back(seed);
            state.stationMixDraftSeedsDirty = true;
            ++state.stationMixSeedRevision;
            state.stationMixArtist = seed.kind == 0 ? seed.name : L"";
            state.stationMixSearchResults.clear();
            state.stationMixStatus.clear();
        };
    }

    body.add<Label>(ot::core::trW(L"Tags"), gfx::type::monoLabel, Tone::Tertiary);
    auto* tags = body.add<TextBox>(TextBox::Look::Field, L"Tags separated by commas");
    tags->setTooltip(L"stationmix.tags");
    tags->setConfig({180, false, false, false, false});
    tags->setText(state.stationMixTags);
    tags->onChange = [&state](const std::wstring& text) {
        state.stationMixTags = text;
        state.stationMixDraftSeedsDirty = true;
    };
    tags->onFocus = [&state] { state.stationMixTagsFocused = true; };
    tags->onBlur = [&state] { state.stationMixTagsFocused = false; };
    body.add<Label>(ot::core::trW(L"Genres"), gfx::type::caption, Tone::Tertiary);
    auto* genres = body.add<Grid>(88.0f, 6.0f, [](float) { return 32.0f; });
    for (const auto genre : kStationGenres) {
        auto* chip = genres->add<Button>(ButtonKind::Chip, std::wstring(genre));
        const auto seeds = selectedSeeds(state);
        chip->setActive(std::any_of(seeds.begin(), seeds.end(), [&](const auto& seed) {
            return seed.kind == 2 && equalInsensitive(seed.name, genre);
        }));
        chip->onClick = [&state, genre] { toggleTag(state, 2, genre); };
    }
    body.add<Label>(ot::core::trW(L"Moods"), gfx::type::caption, Tone::Tertiary);
    auto* moods = body.add<Grid>(88.0f, 6.0f, [](float) { return 32.0f; });
    for (const auto mood : kStationMoods) {
        auto* chip = moods->add<Button>(ButtonKind::Chip, std::wstring(mood));
        const auto seeds = selectedSeeds(state);
        chip->setActive(std::any_of(seeds.begin(), seeds.end(), [&](const auto& seed) {
            return seed.kind == 3 && equalInsensitive(seed.name, mood);
        }));
        chip->onClick = [&state, mood] { toggleTag(state, 3, mood); };
    }
    body.add<Label>(L"Selected seeds · " + std::to_wstring(selectedSeeds(state).size()) + L"/5",
                    gfx::type::monoLabel, Tone::Tertiary);
    for (std::size_t i = 0; i < selectedSeeds(state).size(); ++i) {
        const auto seed = selectedSeeds(state)[i];
        auto* remove = body.add<Button>(ButtonKind::Ghost, L"Remove  ·  " + seed.name);
        remove->setRect({0.0f, 0.0f, 0.0f, 34.0f});
        remove->onClick = [&state, seed] { removeSeed(state, seed); };
    }

    body.add<Label>(ot::core::trW(L"Familiar  ↔  Discovery"), gfx::type::monoLabel, Tone::Tertiary);
    auto* discoveryValue = body.add<Label>(std::to_wstring(state.stationMixDiscovery) + L"% discovery",
                                            gfx::type::secondary, Tone::Secondary);
    auto* slider = body.add<Slider>(Slider::Look::Plain);
    slider->setRect({0.0f, 0.0f, 0.0f, 28.0f});
    slider->keyStep = 0.05f;
    slider->setValue(static_cast<float>(state.stationMixDiscovery) / 100.0f);
    const auto updateDiscovery = [&state, discoveryValue](float value) {
        state.stationMixDiscovery = std::clamp(static_cast<int>(std::lround(value * 100.0f)), 0, 100);
        discoveryValue->setText(std::to_wstring(state.stationMixDiscovery) + L"% discovery");
    };
    slider->onScrub = updateDiscovery;
    slider->onCommit = updateDiscovery;

    body.add<Label>(ot::core::trW(L"Era range"), gfx::type::monoLabel, Tone::Tertiary);
    auto* eraFrom = body.add<TextBox>(TextBox::Look::Field, L"From year");
    eraFrom->setTooltip(L"stationmix.era-from");
    eraFrom->setConfig({4, true, false, false, false});
    eraFrom->setText(state.stationMixEraFrom);
    eraFrom->onChange = [&state](const std::wstring& text) { state.stationMixEraFrom = text; };
    eraFrom->onFocus = [&state] { state.stationMixEraFromFocused = true; };
    eraFrom->onBlur = [&state] { state.stationMixEraFromFocused = false; };
    auto* eraTo = body.add<TextBox>(TextBox::Look::Field, L"To year");
    eraTo->setTooltip(L"stationmix.era-to");
    eraTo->setConfig({4, true, false, false, false});
    eraTo->setText(state.stationMixEraTo);
    eraTo->onChange = [&state](const std::wstring& text) { state.stationMixEraTo = text; };
    eraTo->onFocus = [&state] { state.stationMixEraToFocused = true; };
    eraTo->onBlur = [&state] { state.stationMixEraToFocused = false; };
    eraTo->onSubmit = [&state](const std::wstring&) {
        if (!state.stationMixLoading) state.requestStationMixGenerate = true;
    };
    eraFrom->onSubmit = [eraTo](const std::wstring&) {
        if (auto* window = eraTo->window()) window->focusByKeyboard(eraTo);
    };

    auto* actions = body.add<Grid>(146.0f, 8.0f, [](float) { return 40.0f; });
    auto* generate = actions->add<Button>(ButtonKind::Primary, state.stationMixLoading ? ot::core::trW(L"Generating…") : ot::core::trW(L"Generate station"));
    generate->setEnabled(!state.stationMixLoading);
    generate->onClick = [&state] { if (!state.stationMixLoading) state.requestStationMixGenerate = true; };
    auto* save = actions->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Save station"));
    save->onClick = [&state] { state.requestSaveStationMix = true; };
    if (!state.stationMixDraft.id.empty()) {
        auto* remove = actions->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Delete station"));
        remove->setDestructive(true);
        remove->onClick = [&state] { state.requestDeleteStationMix = true; };
    }
    auto* queue = actions->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Queue generated tracks"));
    queue->setEnabled(!state.stationMixRecordings.empty() && !state.stationMixLoading);
    queue->onClick = [&state] { if (!state.stationMixRecordings.empty()) state.requestStationMixQueue = true; };

    if (!state.stationMixStatus.empty()) body.add<Label>(state.stationMixStatus, gfx::type::caption, Tone::Tertiary);
    if (state.stationMixRecordings.empty()) {
        body.add<Label>(state.stationMixLoading ? ot::core::trW(L"Resolving station tracks…") : ot::core::trW(L"Generated tracks will appear here."),
                        gfx::type::secondary, Tone::Tertiary);
    } else {
        body.add<Label>(L"Generated tracks · " + std::to_wstring(state.stationMixRecordings.size()),
                        gfx::type::sectionTitle);
        const std::size_t count = (std::min<std::size_t>)(state.stationMixRecordings.size(), 30);
        for (std::size_t i = 0; i < count; ++i) {
            const auto& track = state.stationMixRecordings[i];
            body.add<Label>(track.title + L"  ·  " + track.artist, gfx::type::secondary, Tone::Secondary);
        }
    }
}

void populateSmartListsPage(Column& body, ShellState& state) {
    auto* heading = body.add<Label>(ot::core::trW(L"Smart Lists & Rule Builder"), gfx::type::title);
    heading->setWrap(false);
    body.add<Label>(ot::core::trW(L"Build dynamic playlists from your listening history, saved tracks, downloads, and local library."),
                    gfx::type::secondary, Tone::Tertiary);

    auto* nav = body.add<Grid>(150.0f, 8.0f, [](float) { return 38.0f; });
    auto* back = nav->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Back to Library"));
    back->onClick = [&state] {
        setBackRoute(state, Route::Library);
        state.smartListNameFocused = false;
        state.smartListValueFocused = false;
    };
    auto* stationMix = nav->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Station Mix"));
    stationMix->onClick = [&state] { startNewStationMix(state, Route::SmartLists); };
    auto* import = nav->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Import JSON"));
    import->onClick = [&state] { state.requestSmartListImport = true; };
    auto* exportButton = nav->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Export JSON"));
    exportButton->setEnabled(state.smartListSelectedIndex >= 0 && state.smartListSelectedIndex <
                        static_cast<int>(state.smartRuleLists.size()));
    exportButton->onClick = [&state] { state.requestSmartListExport = true; };

    auto* name = body.add<TextBox>(TextBox::Look::Field, L"List name");
    name->setTooltip(L"smartlist.name");
    name->setConfig({100, false, false, false, false});
    name->setText(state.smartListNameInput);
    name->onChange = [&state](const std::wstring& text) { state.smartListNameInput = text; };
    name->onFocus = [&state] { state.smartListNameFocused = true; };
    name->onBlur = [&state] { state.smartListNameFocused = false; };
    name->onSubmit = [&state](const std::wstring&) { state.requestSmartListAdd = true; };
    class NaturalPrimaryRow final : public Widget {
    public:
        NaturalPrimaryRow(std::wstring label, std::function<void()> onClick) {
            hitTestVisible = false;
            button_ = add<Button>(ButtonKind::Primary, std::move(label));
            button_->onClick = std::move(onClick);
        }
        float preferredHeight(float) override { return 40.0f; }
        void layout() override {
            const float w = (std::min)(rect().width(), (std::max)(140.0f, button_->naturalWidth() + 4.0f));
            button_->setRect({0.0f, 0.0f, w, 40.0f});
        }
    private:
        Button* button_ = nullptr;
    };
    body.add<NaturalPrimaryRow>(L"Create smart list", [&state] { state.requestSmartListAdd = true; });

    auto* split = body.add<AdaptiveSplit>();
    auto* lists = &split->left();
    lists->content().add<Label>(ot::core::trW(L"Your rule lists"), gfx::type::sectionTitle);
    if (state.smartRuleLists.empty()) {
        lists->content().add<Label>(ot::core::trW(L"Create a list to start building a dynamic playlist."),
                                    gfx::type::secondary, Tone::Tertiary);
    }
    for (std::size_t i = 0; i < state.smartRuleLists.size(); ++i) {
        const auto& list = state.smartRuleLists[i];
        auto* row = addSizedButton(lists->content(), ButtonKind::Secondary, core::toWide(list.name), 48.0f);
        row->setActive(static_cast<int>(i) == state.smartListSelectedIndex);
        row->setTrailing(std::to_wstring(list.lastCount) + L" matches");
        row->onClick = [&state, index = static_cast<int>(i)] {
            state.smartListSelectedIndex = index;
            state.requestSmartListSave = true;
        };
    }
    auto* editor = &split->right();
    addSmartListEditor(*editor, state);
}

} // namespace ot::ui::detail
