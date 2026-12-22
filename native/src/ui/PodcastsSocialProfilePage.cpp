#include "core/PodcastChapters.h"
#include "core/I18n.h"
#include "ui/PodcastsSocialProfilePage.h"

#include "ui/Controls.h"
#include "ui/CollapsingHeader.h"
#include "ui/ShellInternal.h"
#include "ui/TextBox.h"
#include "ui/Window.h"
#include "ui/Tokens.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>
#include <functional>
#include <map>
#include <vector>
#include <string>
#include <string_view>
#include <utility>

namespace ot::ui::detail {
namespace {

using gfx::Rect;

constexpr float kPanelGap = 16.0f;
constexpr float kSocialSplitWidth = 760.0f;

class NaturalButtonRow final : public Widget {
public:
    NaturalButtonRow(ButtonKind kind, std::wstring label, std::function<void()> action,
                     bool enabled, bool active, float height)
        : height_(height) {
        hitTestVisible = false;
        button_ = add<Button>(kind, std::move(label));
        button_->setEnabled(enabled);
        button_->setActive(active);
        button_->onClick = std::move(action);
    }

    float preferredHeight(float) override { return height_; }
    void layout() override {
        const float w = (std::min)(rect().width(), (std::max)(112.0f, button_->naturalWidth() + 4.0f));
        button_->setRect({0.0f, 0.0f, w, height_});
    }

private:
    Button* button_ = nullptr;
    float height_ = 38.0f;
};

void addAction(Column& column, ButtonKind kind, std::wstring label, std::function<void()> action,
               bool enabled = true, bool active = false, float height = 38.0f) {
    column.add<NaturalButtonRow>(kind, std::move(label), std::move(action), enabled, active, height);
}

Label* addMessage(Column& column, std::wstring text, Tone tone = Tone::Tertiary, int maxLines = 0) {
    auto* label = column.add<Label>(std::move(text), gfx::type::secondary, tone);
    label->setWrap(true, maxLines);
    label->setRect({0.0f, 0.0f, 0.0f, 0.0f});
    return label;
}

class Panel final : public Widget {
public:
    explicit Panel(float gap = 8.0f) : content_(add<Column>(gap, 16.0f, 14.0f, 16.0f)) {
        hitTestVisible = false;
    }

    Column& content() { return *content_; }
    float preferredHeight(float width) override { return content_->preferredHeight(width); }
    void layout() override { content_->setRect({0.0f, 0.0f, rect().width(), rect().height()}); }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), radii().surface, colors().bgRaised);
        c.strokeRounded(rect().inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        paintChildren(c);
    }

private:
    Column* content_;
};

class PodcastShowCard final : public Widget {
public:
    PodcastShowCard(ShellState& state, ShellState::PodcastShowUiState show)
        : state_(&state), show_(std::move(show)),
          title_(add<Label>(show_.name, gfx::type::sectionTitle)),
          publisher_(add<Label>(show_.publisher.empty() ? ot::core::trW(L"Podcast") : show_.publisher,
                                gfx::type::caption, Tone::Tertiary)),
          description_(add<Label>(show_.description, gfx::type::secondary, Tone::Secondary)) {
        hitTestVisible = false;
        image_ = show_.imageUrl;
        title_->setWrap(true, 2);
        description_->setWrap(true, 2);
        open_ = add<Button>(ButtonKind::Secondary, ot::core::trW(L"Open show"));
        open_->setTooltip(ot::core::trW(L"Open podcast episodes"));
        const std::string feed = show_.feedUrl;
        open_->onClick = [state = state_, feed] {
            if (feed.empty()) return;
            state->selectedPodcastFeedUrl = feed;
            if (!state->expandedChaptersEpisodeId.empty()) {
                state->expandedChaptersEpisodeId.clear();
                ++state->podcastDataRevision;
            }
            state->scrolls[scrollIndexFor(ScrollSurface::Podcasts)] = {};
            state->requestPodcastOpenFeedUrl = feed;
        };
        subscribe_ = add<Button>(show_.subscribed ? ButtonKind::Chip : ButtonKind::Primary,
                                 show_.subscribed ? ot::core::trW(L"Subscribed") : ot::core::trW(L"Subscribe"));
        subscribe_->setActive(show_.subscribed);
        subscribe_->onClick = [state = state_, feed] { state->requestPodcastToggleSubscribeUrl = feed; };
    }

    float preferredHeight(float) override { return 142.0f; }
    void layout() override {
        const float width = rect().width();
        title_->setRect({82.0f, 14.0f, width - 14.0f, 58.0f});
        publisher_->setRect({82.0f, 66.0f, width - 14.0f, 84.0f});
        description_->setLayoutVisible(false);
        const float buttonTop = rect().height() - 46.0f;
        open_->setRect({12.0f, buttonTop, width * 0.56f - 6.0f, rect().height() - 12.0f});
        subscribe_->setRect({width * 0.56f + 4.0f, buttonTop,
                             width - 12.0f, rect().height() - 12.0f});
    }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), radii().surface, colors().bgRaised);
        c.strokeRounded(rect(), radii().surface, colors().hairDefault);
        const Rect art{rect().left + 12, rect().top + 14, rect().left + 72, rect().top + 74};
        if (image_.empty() || !c.renderer().drawCachedCover(image_, art, 1, radii().art)) c.fillRounded(art, radii().art, colors().bgElevated);
        paintChildren(c);
    }

private:
    std::wstring image_;
    ShellState* state_;
    ShellState::PodcastShowUiState show_;
    Label *title_, *publisher_, *description_;
    Button *open_ = nullptr, *subscribe_ = nullptr;
};

class PlaybackProgress final : public Widget {
public:
    explicit PlaybackProgress(float ratio) : ratio_(ratio) {
        setTooltip(L"podcast.episode-progress");
        hitTestVisible = false;
    }

    float preferredHeight(float) override { return 4.0f; }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), 2.0f, colors().hairDefault);
        if (ratio_ <= 0.0f) return;
        Rect played = rect();
        played.right = played.left + played.width() * ratio_;
        c.fillRounded(played, 2.0f, accent().base);
    }

private:
    float ratio_;
};

// Fixed line slots keep row heights independent of text measurement for offscreen episodes.
class EpisodeStack final : public Widget {
public:
    EpisodeStack() { hitTestVisible = false; }
    template<class T, class... Args> T* slot(float height, Args&&... args) {
        auto* child = add<T>(std::forward<Args>(args)...);
        slots_.push_back({child, height});
        return child;
    }
    float preferredHeight(float width) override {
        float h = 23.0f;
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            if (i) h += 7.0f;
            h += slots_[i].second > 0 ? slots_[i].second : slots_[i].first->preferredHeight((std::max)(0.f, width - 26.f));
        }
        return h;
    }
    void layout() override {
        const float width = (std::max)(0.f, rect().width() - 26.f);
        float y = 11.f;
        for (auto [child, fixed] : slots_) {
            const float h = fixed > 0 ? fixed : child->preferredHeight(width);
            child->setRect({13.f, y, 13.f + width, y + h});
            y += h + 7.f;
        }
    }
private:
    std::vector<std::pair<Widget*, float>> slots_;
};

float episodeHeight(const ShellState::PodcastEpisodeUiState& ep, bool expanded, float width) {
    const float inner = (std::max)(0.f, width - 26.f);
    const int columns = (std::max)(1, static_cast<int>((inner + 8.f) / 134.f));
    const int actions = (!ep.chapters.empty() || !ep.chaptersUrl.empty()) ? 4 : 3;
    const float actionHeight = ((actions + columns - 1) / columns) * 36.f +
                               ((actions + columns - 1) / columns - 1) * 8.f;
    int slots = 3;
    float height = 23.f + 44.f + 36.f + actionHeight;
    if (ep.progressMs > 0 || ep.completed) { ++slots; height += 22.f; }
    if (ep.durationMs > 0 && ep.progressMs > 0) { ++slots; height += 4.f; }
    if (expanded) {
        ++slots; height += 22.f;
        if (ep.chapters.empty()) { ++slots; height += 36.f; }
        else { slots += static_cast<int>(ep.chapters.size()); height += 34.f * static_cast<float>(ep.chapters.size()); }
    }
    height += 7.f * static_cast<float>(slots - 1);
    return height;
}

class PodcastEpisodeCard final : public Widget {
public:
    PodcastEpisodeCard(ShellState& state, const ShellState::PodcastEpisodeUiState& episode)
        : state_(&state), episode_(episode), content_(add<EpisodeStack>()) {
        hitTestVisible = false;
        auto* title = content_->slot<Label>(44.f, episode_.title, gfx::type::sectionTitle);
        title->setWrap(true, 2);
        std::wstring meta = episode_.showName;
        if (!episode_.dateLabel.empty()) meta += (meta.empty() ? L"" : L"  ·  ") + episode_.dateLabel;
        if (!episode_.durationLabel.empty()) meta += (meta.empty() ? L"" : L"  ·  ") + episode_.durationLabel;
        auto* details = content_->slot<Label>(36.f, std::move(meta), gfx::type::caption, Tone::Tertiary);
        details->setWrap(true, 2);

        if (episode_.progressMs > 0 || episode_.completed) {
            const std::wstring progress = episode_.completed
                ? L"Played"
                : L"Resume at " + formatPlaybackTime(episode_.progressMs) +
                      (episode_.durationMs > 0 ? L" of " + formatPlaybackTime(episode_.durationMs) : L"");
            content_->slot<Label>(22.f, progress, gfx::type::caption, episode_.completed ? Tone::Accent : Tone::Secondary);
        }
        if (episode_.durationMs > 0 && episode_.progressMs > 0) {
            const double ratio = static_cast<double>(episode_.progressMs) /
                                 static_cast<double>(episode_.durationMs);
            content_->slot<PlaybackProgress>(4.f, static_cast<float>(std::clamp(ratio, 0.0, 1.0)));
        }

        auto* actions = content_->slot<Grid>(0.f, 126.0f, 8.0f, [](float) { return 36.0f; });
        auto* play = actions->add<Button>(ButtonKind::Primary, episode_.progressMs > 0 ? ot::core::trW(L"Resume") : ot::core::trW(L"Play"));
        play->onClick = [state = state_, id = episode_.id, start = episode_.progressMs] {
            state->requestPodcastPlayEpisodeId = id;
            state->requestPodcastPlayStartMs = start > 0 ? start : 0;
        };
        auto* download = actions->add<Button>(ButtonKind::Secondary,
            episode_.downloaded ? ot::core::trW(L"Delete download") : ot::core::trW(L"Download"));
        download->onClick = [state = state_, id = episode_.id, downloaded = episode_.downloaded] {
            if (downloaded) state->requestPodcastDeleteDownloadEpisodeId = id;
            else state->requestPodcastDownloadEpisodeId = id;
        };
        auto* played = actions->add<Button>(ButtonKind::Secondary, episode_.completed ? ot::core::trW(L"Mark unplayed") : ot::core::trW(L"Mark done"));
        played->onClick = [state = state_, id = episode_.id] { state->requestPodcastTogglePlayedEpisodeId = id; };
        if (!episode_.chapters.empty() || !episode_.chaptersUrl.empty()) {
            auto* chapters = actions->add<Button>(ButtonKind::Chip,
                state.expandedChaptersEpisodeId == episode_.id ? L"Hide chapters" : ot::core::trW(L"Chapters"));
            chapters->setActive(state.expandedChaptersEpisodeId == episode_.id);
            chapters->onClick = [state = state_, id = episode_.id, url = episode_.chaptersUrl] {
                if (state->expandedChaptersEpisodeId == id) {
                    state->expandedChaptersEpisodeId.clear();
                    ++state->podcastDataRevision;
                    return;
                }
                state->expandedChaptersEpisodeId = id;
                ++state->podcastDataRevision;
                for (const auto& current : state->podcastEpisodes) {
                    if (current.id == id && current.chapters.empty() && !url.empty()) {
                        state->requestPodcastLoadChaptersEpisodeId = id;
                        break;
                    }
                }
            };
        }

        if (episode_.hasTranscripts) {
            auto* transcript = actions->add<Button>(ButtonKind::Chip,
                state.podcastTranscriptEpisodeId == episode_.id && !state.podcastTranscriptCues.empty()
                    ? ot::core::trW(L"Transcript (open)") : ot::core::trW(L"Transcript"));
            transcript->setActive(state.podcastTranscriptEpisodeId == episode_.id);
            transcript->onClick = [state = state_, id = episode_.id] {
                state->requestPodcastLoadTranscriptEpisodeId = id;
            };
        }
        if (state.expandedChaptersEpisodeId == episode_.id) {
            content_->slot<Label>(22.f, ot::core::trW(L"Chapters · select a timestamp to seek"), gfx::type::monoLabel, Tone::Tertiary);
            if (episode_.chapters.empty()) {
                content_->slot<Label>(36.f, ot::core::trW(L"No chapter timestamps were found for this episode."), gfx::type::secondary, Tone::Tertiary);
            } else {
                for (const auto& chapter : episode_.chapters) {
                    auto* jump = content_->slot<Button>(34.f, ButtonKind::Ghost,
                        formatPlaybackTime(chapter.startMs) + L"  ·  " + chapter.title);
                    jump->setRect({0.0f, 0.0f, 0.0f, 34.0f});
                    jump->onClick = [state = state_, id = episode_.id, start = chapter.startMs] {
                        state->requestPodcastPlayEpisodeId = id;
                        state->requestPodcastPlayStartMs = start;
                    };
                }
            }
        }
    }

    float preferredHeight(float width) override { return content_->preferredHeight(width); }
    void layout() override { content_->setRect({0.0f, 0.0f, rect().width(), rect().height()}); }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), radii().surface, colors().bgRaised);
        c.strokeRounded(rect().inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        paintChildren(c);
    }

private:
    ShellState* state_;
    ShellState::PodcastEpisodeUiState episode_;
    EpisodeStack* content_;
};

class VirtualEpisodes final : public PodcastEpisodeList {
public:
    explicit VirtualEpisodes(ShellState& state) : state_(state) { hitTestVisible = false; }

    float preferredHeight(float width) override {
        if (width != width_ || offsets_.empty()) {
            width_ = width;
            offsets_.assign(1, 0.f);
            for (const auto& ep : state_.podcastEpisodes) {
                const float h = episodeHeight(ep, state_.expandedChaptersEpisodeId == ep.id, width);
                offsets_.push_back(offsets_.back() + h + 16.f);
            }
        }
        return offsets_.size() > 1 ? offsets_.back() - 16.f : 0.f;
    }

    void layout() override {
        preferredHeight(rect().width());
        updateViewport(top_, bottom_);
    }

    void updateViewport(float top, float bottom) override {
        top_ = top; bottom_ = bottom;
        if (offsets_.size() < 2) return;
        const std::size_t n = offsets_.size() - 1;
        auto locate = [&](float y) {
            const auto it = std::upper_bound(offsets_.begin(), offsets_.end(), (std::max)(0.f, y));
            return (std::min)(n - 1, static_cast<std::size_t>(it - offsets_.begin() - 1));
        };
        const std::size_t first = locate(top - 240.f), last = locate(bottom + 240.f);
        Widget* focus = window() ? window()->focusedWidget() : nullptr;
        Widget* capture = window() ? window()->capturedWidget() : nullptr;
        auto contains = [](Widget* card, Widget* target) {
            for (Widget* w = target; w; w = w->parent()) if (w == card) return true;
            return false;
        };
        // Preserve both keyboard focus and an active pointer gesture during scrolling.
        for (auto it = cards_.begin(); it != cards_.end();) {
            if ((it->first < first || it->first > last) &&
                !contains(it->second, focus) && !contains(it->second, capture)) {
                removeChild(it->second);
                it = cards_.erase(it);
            } else ++it;
        }
        for (std::size_t i = first; i <= last; ++i) materialize(i);
    }

    bool advanceVirtualFocus(Widget* from, bool forward) override {
        for (const auto& [index, card] : cards_) {
            std::vector<Widget*> stops;
            collect(card, stops);
            auto it = std::find(stops.begin(), stops.end(), from);
            if (it == stops.end()) continue;
            if (forward && it + 1 != stops.end()) return false;
            if (!forward && it != stops.begin()) return false;
            if ((forward && index + 1 >= state_.podcastEpisodes.size()) || (!forward && index == 0)) return false;
            auto* next = materialize(forward ? index + 1 : index - 1);
            stops.clear();
            collect(next, stops);
            if (stops.empty() || !window()) return false;
            window()->focusByKeyboard(forward ? stops.front() : stops.back());
            return true;
        }
        return false;
    }

private:
    static void collect(Widget* node, std::vector<Widget*>& stops) {
        if (!node->visible() || !node->enabled()) return;
        if (node->focusable) stops.push_back(node);
        for (const auto& child : node->children()) collect(child.get(), stops);
    }
    Widget* materialize(std::size_t i) {
        if (auto it = cards_.find(i); it != cards_.end()) return it->second;
        auto next = cards_.lower_bound(i);
        auto* card = add<PodcastEpisodeCard>(state_, state_.podcastEpisodes[i]);
        if (next != cards_.end()) moveChildBefore(card, next->second);
        cards_[i] = card;
        card->setRect({0.f, offsets_[i], width_, offsets_[i + 1] - 16.f});
        return card;
    }
    ShellState& state_;
    float width_ = -1.f, top_ = 0.f, bottom_ = 0.f;
    std::vector<float> offsets_;
    std::map<std::size_t, Widget*> cards_;
};

void addJamPanel(Panel& panel, ShellState& state) {
    auto& body = panel.content();
    body.add<Label>(ot::core::trW(L"Listen Together"), gfx::type::sectionTitle);
    const std::wstring status = !state.jamActive ? L"Idle"
        : state.jamConnected ? L"Connected" : L"Connecting";
    body.add<Label>(L"Jam · " + status, gfx::type::monoLabel,
                    state.jamConnected ? Tone::Accent : Tone::Tertiary);

    if (!state.jamActive) {
        addAction(body, ButtonKind::Primary, ot::core::trW(L"Start Jam"), [&state] { state.requestJamStartHost = true; });
        auto* invite = body.add<TextBox>(TextBox::Look::Field, L"Paste Jam invite link or code");
        invite->setTooltip(L"social.jam-invite");
        invite->setConfig({2048, false, false, true, false});
        invite->setText(state.jamInviteInput);
        invite->setRect({0.0f, 0.0f, 0.0f, 40.0f});
        invite->onChange = [&state](const std::wstring& value) { state.jamInviteInput = value; };
        invite->onFocus = [&state] { state.jamInviteFocused = true; };
        invite->onBlur = [&state] { state.jamInviteFocused = false; };
        invite->onSubmit = [&state](const std::wstring&) { state.requestJamJoin = true; };
        addAction(body, ButtonKind::Secondary, ot::core::trW(L"Join Jam"), [&state] { state.requestJamJoin = true; });
        return;
    }

    const std::wstring kindLabel = state.jamMediaKind == "podcast" ? L"Podcast"
                                 : state.jamMediaKind == "radio"   ? L"Live Radio"
                                                                   : L"Music";
    wchar_t speedBuf[24]{};
    std::swprintf(speedBuf, 24, L"%.2gx", state.jamPlaybackSpeed);
    body.add<Label>(L"Room " + (state.jamRoomCode.empty() ? L"—" : state.jamRoomCode) +
                        (state.jamIsHost ? L" · Host" : L" · Listening along") +
                        L" · " + kindLabel + L" · " + speedBuf,
                    gfx::type::secondary, Tone::Secondary);
    if (!state.jamInviteLink.empty()) {
        auto* link = body.add<Label>(state.jamInviteLink, gfx::type::caption, Tone::Tertiary);
        link->setWrap(true, 3);
    }
    addAction(body, ButtonKind::Primary, ot::core::trW(L"Copy invite"), [&state] { state.requestJamCopyInvite = true; });
    if (state.jamIsHost) {
        addAction(body, ButtonKind::Secondary, ot::core::trW(L"New invite link"), [&state] { state.requestJamRotateInvite = true; });
        addAction(body, ButtonKind::Chip,
                  state.jamGuestsCanControl ? ot::core::trW(L"Guests control: On") : ot::core::trW(L"Guests control: Off"),
                  [&state] { state.requestJamToggleGuestsControl = true; }, true, state.jamGuestsCanControl);
    } else {
        addAction(body, ButtonKind::Secondary, ot::core::trW(L"Wrong match? Sync videoId"),
                  [&state] { state.requestJamGuestMatchOverride = true; });
    }
    addAction(body, ButtonKind::Secondary, ot::core::trW(L"Leave Jam"), [&state] { state.requestJamLeave = true; });

    body.add<Label>(ot::core::trW(L"Members"), gfx::type::monoLabel, Tone::Tertiary);
    if (state.jamMembers.empty()) addMessage(body, L"No members are currently listed.");
    for (const auto& member : state.jamMembers) {
        const std::wstring role = member.host ? L" · Host" : member.online ? L" · Online" : L" · Away";
        const std::wstring name = member.name + role;
        if (state.jamIsHost && !member.host) {
            auto* row = body.add<Grid>(132.0f, 8.0f, [](float) { return 36.0f; });
            row->add<Label>(name, gfx::type::secondary, member.online ? Tone::Secondary : Tone::Tertiary);
            auto* kick = row->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Remove member"));
            const std::string id = member.deviceId;
            kick->onClick = [&state, id] { state.requestJamKickMemberId = id; };
        } else {
            body.add<Label>(name, gfx::type::secondary, member.online ? Tone::Secondary : Tone::Tertiary);
        }
    }
    if (!state.jamSyncStatus.empty()) addMessage(body, state.jamSyncStatus);
}

void addBlendPanel(Panel& panel, ShellState& state) {
    auto& body = panel.content();
    body.add<Label>(ot::core::trW(L"Taste Blend"), gfx::type::sectionTitle);
    addAction(body, ButtonKind::Primary, state.blendBusy ? ot::core::trW(L"Creating or syncing…") : ot::core::trW(L"New Blend"),
              [&state] { state.requestBlendCreate = true; }, !state.blendBusy);
    addAction(body, ButtonKind::Secondary, ot::core::trW(L"See what will be shared"),
              [&state] { state.requestBlendPreviewPrivacy = true; }, !state.blendBusy);
    if (state.blendPrivacyPreviewOpen) {
        auto* note = body.add<Label>(state.blendPrivacyPreviewNote, gfx::type::caption, Tone::Accent);
        note->setWrap(true, 4);
        if (!state.blendPrivacyTopTracks.empty()) {
            body.add<Label>(ot::core::trW(L"Top tracks included"), gfx::type::monoLabel, Tone::Tertiary);
            for (const auto& t : state.blendPrivacyTopTracks) {
                body.add<Label>(L"• " + t, gfx::type::caption, Tone::Secondary);
            }
        }
        if (!state.blendPrivacyTopArtists.empty()) {
            std::wstring artistsLine = L"Top artists: ";
            for (std::size_t i = 0; i < state.blendPrivacyTopArtists.size(); ++i) {
                if (i > 0) artistsLine += L", ";
                artistsLine += state.blendPrivacyTopArtists[i];
            }
            auto* al = body.add<Label>(artistsLine, gfx::type::caption, Tone::Secondary);
            al->setWrap(true, 2);
        }
        addAction(body, ButtonKind::Primary, ot::core::trW(L"Confirm & Create Blend"),
                  [&state] { state.requestBlendConfirmConsent = true; }, !state.blendBusy);
    }
    auto* invite = body.add<TextBox>(TextBox::Look::Field, L"Paste omnitune://blend/... invite");
    invite->setTooltip(L"social.blend-invite");
    invite->setConfig({2048, false, false, true, false});
    invite->setText(state.blendInviteInput);
    invite->setRect({0.0f, 0.0f, 0.0f, 40.0f});
    invite->onChange = [&state](const std::wstring& value) { state.blendInviteInput = value; };
    invite->onFocus = [&state] { state.blendInviteFocused = true; };
    invite->onBlur = [&state] { state.blendInviteFocused = false; };
    invite->onSubmit = [&state](const std::wstring&) { state.requestBlendJoin = true; };
    addAction(body, ButtonKind::Secondary, ot::core::trW(L"Join Blend"), [&state] { state.requestBlendJoin = true; }, !state.blendBusy);

    body.add<Label>(ot::core::trW(L"Your Blends"), gfx::type::monoLabel, Tone::Tertiary);
    if (state.blendRecords.empty()) {
        addMessage(body, L"Create a Taste Blend and share its encrypted invite with a friend.");
        return;
    }
    for (const auto& blend : state.blendRecords) {
        const std::wstring label = blend.membersLabel.empty() ? L"Blend" : blend.membersLabel;
        auto* select = body.add<Button>(ButtonKind::Secondary, label);
        select->setRect({0.0f, 0.0f, 0.0f, 40.0f});
        select->setActive(blend.id == state.selectedBlendId);
        select->onClick = [&state, id = blend.id] {
            state.selectedBlendId = id;
            state.scrolls[scrollIndexFor(ScrollSurface::Social)] = {};
        };
        if (blend.id != state.selectedBlendId) continue;

        const std::wstring match = blend.matchPercent >= 0
            ? std::to_wstring(blend.matchPercent) + L"% Taste Match · " +
                  std::to_wstring(blend.sharedCount) + L" shared tracks"
            : L"Waiting for friend profile sync…";
        body.add<Label>(match, gfx::type::secondary,
                        blend.matchPercent >= 0 ? Tone::Accent : Tone::Tertiary);
        auto* actions = body.add<Grid>(132.0f, 8.0f, [](float) { return 38.0f; });
        auto* play = actions->add<Button>(ButtonKind::Primary, ot::core::trW(L"Play Mix"));
        play->setEnabled(!blend.rows.empty());
        play->onClick = [&state, id = blend.id] { state.requestBlendPlayId = id; };
        auto* refresh = actions->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Refresh"));
        refresh->setEnabled(!state.blendBusy);
        refresh->onClick = [&state, id = blend.id] { state.requestBlendRefreshId = id; };
        auto* leave = actions->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Leave"));
        leave->setDestructive(true);
        leave->onClick = [&state, id = blend.id] { state.requestBlendLeaveId = id; };

        if (blend.rows.empty()) {
            addMessage(body, L"No shared playlist rows are available yet.");
        } else {
            addAction(body, ButtonKind::Secondary, ot::core::trW(L"Open Blend playlist"), [&state, blend] {
                state.albumId = "blend:" + blend.id;
                state.albumName = blend.membersLabel.empty() ? L"Taste Blend" : blend.membersLabel;
                state.albumArtist = L"Taste Blend";
                state.albumIsPlaylist = true; state.albumBackRoute = Route::Social;
                state.albumCover.clear(); state.albumDate.clear(); state.albumLabel.clear(); state.albumStatus.clear();
                state.albumTracks.clear();
                for (const auto& row : blend.rows)
                    state.albumTracks.push_back({row.id, {}, {}, row.title, row.artist, row.durationMs,
                                                 static_cast<int>(state.albumTracks.size() + 1)});
                state.route = Route::Album;
            });
            body.add<Label>(ot::core::trW(L"Blend tracks"), gfx::type::monoLabel, Tone::Tertiary);
            for (const auto& track : blend.rows) {
                std::wstring line = track.title;
                if (!track.artist.empty()) line += L" · " + track.artist;
                if (!track.subtitle.empty()) line += L" · " + track.subtitle;
                if (track.shared) line += L" · Shared";
                body.add<Label>(std::move(line), gfx::type::secondary,
                                track.shared ? Tone::Accent : Tone::Secondary);
            }
        }
    }
}

class SocialPanels final : public Widget {
public:
    explicit SocialPanels(ShellState& state) {
        hitTestVisible = false;
        jam_ = add<Panel>();
        blend_ = add<Panel>();
        addJamPanel(*jam_, state);
        addBlendPanel(*blend_, state);
    }

    float preferredHeight(float width) override {
        if (width >= kSocialSplitWidth) {
            const float cell = (width - kPanelGap) * 0.5f;
            return (std::max)(jam_->preferredHeight(cell), blend_->preferredHeight(cell));
        }
        return jam_->preferredHeight(width) + kPanelGap + blend_->preferredHeight(width);
    }

    void layout() override {
        const float width = rect().width();
        if (width >= kSocialSplitWidth) {
            const float cell = (width - kPanelGap) * 0.5f;
            const float height = preferredHeight(width);
            jam_->setRect({0.0f, 0.0f, cell, height});
            blend_->setRect({cell + kPanelGap, 0.0f, width, height});
        } else {
            const float jamHeight = jam_->preferredHeight(width);
            jam_->setRect({0.0f, 0.0f, width, jamHeight});
            const float blendHeight = blend_->preferredHeight(width);
            blend_->setRect({0.0f, jamHeight + kPanelGap, width, jamHeight + kPanelGap + blendHeight});
        }
    }

private:
    Panel *jam_ = nullptr, *blend_ = nullptr;
};

class CoverArt final : public Widget {
public:
    CoverArt(ShellState& state, std::wstring source, float radius)
        : state_(&state), source_(std::move(source)), radius_(radius) {
        hitTestVisible = false;
    }
    void paint(Canvas& c) override {
        paintCoverArt(c.renderer(), *state_, rect(), source_, radius_);
    }

private:
    ShellState* state_;
    std::wstring source_;
    float radius_;
};

class ProfileHero final : public Widget {
public:
    explicit ProfileHero(ShellState& state) {
        hitTestVisible = false;
        cover_ = add<CoverArt>(state, state.profileImage, 46.0f);
        name_ = add<Label>(state.profileName + (state.profileVerified ? L"  ✓" : L""), gfx::type::title);
        std::wstring identity = state.profileUsername.empty() ? L"Spotify user" : L"@" + state.profileUsername;
        identity += L"  ·  " + countOrUnavailable(state.profileFollowers, L"followers");
        identity += L"  ·  " + countOrUnavailable(state.profileFollowing, L"following");
        details_ = add<Label>(std::move(identity), gfx::type::secondary, Tone::Secondary);
        const std::wstring playlists = state.profilePublicPlaylists >= 0
            ? std::to_wstring(state.profilePublicPlaylists) + L" public playlists"
            : L"Public playlist count unavailable";
        count_ = add<Label>(playlists, gfx::type::caption, Tone::Tertiary);
        details_->setWrap(true, 2);
    }

    float preferredHeight(float) override { return 144.0f; }
    void layout() override {
        const float height = rect().height();
        const float coverSize = (std::min)(112.0f, height - 28.0f);
        cover_->setRect({14.0f, (height - coverSize) * 0.5f, 14.0f + coverSize,
                         (height + coverSize) * 0.5f});
        const float left = 142.0f;
        name_->setRect({left, 22.0f, rect().width() - 16.0f, 54.0f});
        details_->setRect({left, 60.0f, rect().width() - 16.0f, 100.0f});
        count_->setRect({left, 104.0f, rect().width() - 16.0f, 128.0f});
    }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), radii().surface, colors().bgRaised);
        c.strokeRounded(rect().inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        paintChildren(c);
    }

private:
    static std::wstring countOrUnavailable(int64_t count, std::wstring_view label) {
        if (count < 0) return std::wstring(label) + L" unavailable";
        return std::to_wstring(count) + L" " + std::wstring(label);
    }
    CoverArt* cover_ = nullptr;
    Label *name_ = nullptr, *details_ = nullptr, *count_ = nullptr;
};

class ProfilePlaylistCard final : public Widget {
public:
    ProfilePlaylistCard(ShellState& state, ProfilePlaylistUiState playlist)
        : state_(&state), playlist_(std::move(playlist)) {
        hitTestVisible = false;
        cover_ = add<CoverArt>(state, playlist_.cover, radii().art);
        open_ = add<Button>(ButtonKind::Ghost, playlist_.title);
        open_->setTrailing(L"Open");
        open_->setTooltip(ot::core::trW(L"Open playlist in Spotify"));
        details_ = add<Label>(playlist_.owner + L"  ·  " + std::to_wstring(playlist_.trackCount) + L" tracks",
                              gfx::type::caption, Tone::Tertiary);
        open_->onClick = [this] { open(); };
    }

    float preferredHeight(float) override { return 82.0f; }
    void layout() override {
        cover_->setRect({10.0f, 10.0f, 62.0f, 72.0f});
        open_->setRect({72.0f, 8.0f, rect().width() - 10.0f, 42.0f});
        details_->setRect({76.0f, 45.0f, rect().width() - 10.0f, 72.0f});
    }
    void paint(Canvas& c) override {
        c.fillRounded(rect(), radii().surface, colors().bgRaised);
        c.strokeRounded(rect().inset(0.5f, 0.5f), radii().surface, colors().hairDefault);
        paintChildren(c);
    }

private:
    void open() {
        if (playlist_.id.empty()) return;
        std::string id = playlist_.id;
        if (id.find(':') == std::string::npos && id.size() == 22) id = "spotify:album:" + id;
        const Rect art = cover_->toWindow(cover_->rect());
        armCollectionCoverFlight(*state_, Route::Album, art, playlist_.cover, 7.0f);
        state_->requestOpenAlbumId = id;
        state_->albumId = id;
        state_->albumBackRoute = Route::Profile;
        state_->albumIsPlaylist = id.rfind("spotify:playlist:", 0) == 0;
        state_->albumName.clear();
        state_->albumArtist.clear();
        state_->albumDate.clear();
        state_->albumLabel.clear();
        state_->albumCover.clear();
        state_->albumTracks.clear();
        state_->albumLoading = true;
        state_->albumStatus = state_->albumIsPlaylist ? L"Loading playlist tracks…" : L"Loading album details…";
        state_->scrolls[scrollIndexFor(ScrollSurface::Album)] = {};
        state_->route = Route::Album;
    }

    ShellState* state_;
    ProfilePlaylistUiState playlist_;
    CoverArt* cover_ = nullptr;
    Button* open_ = nullptr;
    Label* details_ = nullptr;
};

void addPodcastQuery(Panel& panel, ShellState& state) {
    auto& body = panel.content();
    auto* query = body.add<TextBox>(TextBox::Look::Search, L"Search podcasts or paste an RSS feed URL");
    query->setTooltip(L"podcast.query");
    query->setConfig({512, false, false, false, false});
    query->setText(state.podcastQuery);
    query->setRect({0.0f, 0.0f, 0.0f, 40.0f});
    query->onChange = [&state](const std::wstring& value) { state.podcastQuery = value; };
    query->onFocus = [&state] { state.podcastQueryFocused = true; };
    query->onBlur = [&state] { state.podcastQueryFocused = false; };
    query->onSubmit = [&state](const std::wstring&) { state.requestPodcastSearch = true; };
}

void openProfileRetry(ShellState& state, bool connect) {
    if (connect) {
        state.requestSpotifyLogin = true;
        return;
    }
    state.profileLoading = true;
    state.profileStatus = L"Loading Spotify profile…";
    state.requestLoadProfile = true;
}

} // namespace

class PodcastTranscriptViewer final : public Widget {
public:
    explicit PodcastTranscriptViewer(ShellState& state) : state_(state) {
        hitTestVisible = true;
    }

    float preferredHeight(float) override {
        return state_.podcastTranscriptCues.empty() ? 56.0f : 320.0f;
    }

    void paint(Canvas& c) override {
        const Rect bounds = rect();
        auto& r = c.renderer();
        const auto& th = state_.theme;
        r.fillRect(bounds, th.bgSunken, 2.0f);
        r.strokeRect(bounds.inset(0.5f, 0.5f), th.hairlineSubtle, 1.0f, 2.0f);

        rebuildFiltered();
        if (filteredIndices_.empty()) {
            const wchar_t* msg = state_.podcastTranscriptLoading
                ? L"Loading transcript..."
                : state_.podcastTranscriptCues.empty()
                    ? (state_.podcastTranscriptStatus.empty() ? L"No transcript loaded yet." : state_.podcastTranscriptStatus.c_str())
                    : L"No cues match your search.";
            r.drawText(msg, bounds.inset(16.0f, 12.0f), 12.0f, th.fgTertiary, TextAlign::Center);
            return;
        }

        const int activeCue = activeCueIndex();
        if (state_.podcastTranscriptFollowPlayback && activeCue >= 0) {
            auto it = std::find(filteredIndices_.begin(), filteredIndices_.end(), static_cast<std::size_t>(activeCue));
            if (it != filteredIndices_.end()) {
                const float activeY = static_cast<float>(it - filteredIndices_.begin()) * kRowHeight;
                const float viewH = bounds.height();
                if (activeY < scrollY_ + kRowHeight || activeY + kRowHeight > scrollY_ + viewH - kRowHeight) {
                    scrollY_ = activeY - viewH * 0.35f;
                }
            }
        }
        const float contentH = static_cast<float>(filteredIndices_.size()) * kRowHeight;
        const float maxScroll = (std::max)(0.0f, contentH - bounds.height());
        scrollY_ = std::clamp(scrollY_, 0.0f, maxScroll);

        r.pushClip(bounds);
        const std::size_t firstRow = static_cast<std::size_t>((std::max)(0.0f, std::floor(scrollY_ / kRowHeight)));
        const std::size_t visibleCount = static_cast<std::size_t>(std::ceil(bounds.height() / kRowHeight)) + 2;
        const std::size_t endRow = (std::min)(filteredIndices_.size(), firstRow + visibleCount);

        for (std::size_t row = firstRow; row < endRow; ++row) {
            const std::size_t cueIdx = filteredIndices_[row];
            const auto& [ms, line] = state_.podcastTranscriptCues[cueIdx];
            const bool isActive = static_cast<int>(cueIdx) == activeCue;
            const bool isHover = static_cast<int>(row) == hoveredRow_;
            const float y = bounds.top + static_cast<float>(row) * kRowHeight - scrollY_;
            const Rect rr{bounds.left, y, bounds.right - 8.0f, y + kRowHeight};
            if (isActive) {
                r.fillRect(rr, th.accent.withAlpha(0.14f), 0.0f);
                r.fillRect({rr.left, rr.top + 4.0f, rr.left + 3.0f, rr.bottom - 4.0f}, th.accent, 0.0f);
            } else if (isHover) {
                r.fillRect(rr, th.bgRaised, 0.0f);
            }
            if (row > firstRow) {
                r.fillRect({rr.left + 12.0f, rr.top, rr.right - 8.0f, rr.top + 1.0f}, th.hairlineSubtle, 0.0f);
            }
            r.drawText(formatPlaybackTime(ms),
                       {rr.left + 12.0f, rr.top + 6.0f, rr.left + 68.0f, rr.bottom - 6.0f},
                       10.5f, isActive ? th.accent : th.fgTertiary, TextAlign::Left, isActive, false, TextFont::Monospace);
            r.drawText(line,
                       {rr.left + 74.0f, rr.top + 4.0f, rr.right - 12.0f, rr.bottom - 4.0f},
                       12.0f, isActive ? th.fgPrimary : th.fgSecondary, TextAlign::Left, isActive, true);
        }

        if (maxScroll > 1.0f) {
            const float barH = (std::max)(24.0f, bounds.height() * (bounds.height() / contentH));
            const float barY = bounds.top + (scrollY_ / maxScroll) * (bounds.height() - barH);
            r.fillRect({bounds.right - 5.0f, barY, bounds.right - 2.0f, barY + barH}, th.hairlineStrong, 999.0f);
        }
        r.popClip();
    }

    bool onWheel(float deltaY, float, const MouseEvent&) override {
        rebuildFiltered();
        const float contentH = static_cast<float>(filteredIndices_.size()) * kRowHeight;
        const float maxScroll = (std::max)(0.0f, contentH - rect().height());
        if (maxScroll <= 0.0f) return false;
        const float next = std::clamp(scrollY_ - deltaY * kRowHeight * 0.9f, 0.0f, maxScroll);
        if (std::abs(next - scrollY_) > 0.5f) {
            scrollY_ = next;
            state_.podcastTranscriptFollowPlayback = false;
            invalidate();
            return true;
        }
        return false;
    }

    void onMouseMove(const MouseEvent& e) override {
        rebuildFiltered();
        const float relY = e.pos.y - rect().top + scrollY_;
        const int next = relY >= 0.0f ? static_cast<int>(relY / kRowHeight) : -1;
        const int clamped = (next >= 0 && static_cast<std::size_t>(next) < filteredIndices_.size()) ? next : -1;
        if (clamped != hoveredRow_) {
            hoveredRow_ = clamped;
            invalidate();
        }
    }

    void onMouseLeave() override {
        if (hoveredRow_ != -1) {
            hoveredRow_ = -1;
            invalidate();
        }
    }

    bool onMouseDown(const MouseEvent& e) override {
        if (e.button != MouseButton::Left) return false;
        rebuildFiltered();
        const float relY = e.pos.y - rect().top + scrollY_;
        if (relY < 0.0f) return false;
        const std::size_t row = static_cast<std::size_t>(relY / kRowHeight);
        if (row >= filteredIndices_.size()) return false;
        const std::size_t cueIdx = filteredIndices_[row];
        if (cueIdx >= state_.podcastTranscriptCues.size()) return false;
        state_.requestSeekMs = state_.podcastTranscriptCues[cueIdx].first;
        state_.podcastTranscriptFollowPlayback = true;
        invalidate();
        return true;
    }

private:
    static constexpr float kRowHeight = 46.0f;

    static std::wstring toLowerW(std::wstring_view s) {
        std::wstring out;
        out.reserve(s.size());
        for (wchar_t ch : s) out.push_back(static_cast<wchar_t>(std::towlower(ch)));
        return out;
    }

    void rebuildFiltered() {
        const std::wstring needle = toLowerW(state_.podcastTranscriptSearch);
        const std::size_t count = state_.podcastTranscriptCues.size();
        if (cacheCount_ == count && cacheQuery_ == needle && cacheEp_ == state_.podcastTranscriptEpisodeId) return;
        cacheCount_ = count;
        cacheQuery_ = needle;
        cacheEp_ = state_.podcastTranscriptEpisodeId;
        filteredIndices_.clear();
        filteredIndices_.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            if (needle.empty() || toLowerW(state_.podcastTranscriptCues[i].second).find(needle) != std::wstring::npos) {
                filteredIndices_.push_back(i);
            }
        }
        cueTimesCache_.clear();
        cueTimesCache_.reserve(count);
        for (const auto& [ms, _] : state_.podcastTranscriptCues) {
            ot::core::TranscriptCue cue;
            cue.startMs = ms;
            cueTimesCache_.push_back(std::move(cue));
        }
    }

    int activeCueIndex() const {
        return ot::core::activeTranscriptCueIndex(cueTimesCache_, state_.playbackPositionMs);
    }

    ShellState& state_;
    float scrollY_ = 0.0f;
    int hoveredRow_ = -1;
    std::size_t cacheCount_ = 0;
    std::wstring cacheQuery_;
    std::string cacheEp_;
    std::vector<std::size_t> filteredIndices_;
    std::vector<ot::core::TranscriptCue> cueTimesCache_;
};

void populatePodcastsPage(Column& body, ShellState& state) {
    if (state.selectedPodcastFeedUrl.empty()) {
    body.add<Label>(ot::core::trW(L"APPLE PODCASTS \u00B7 RSS"), gfx::type::monoLabel, Tone::Tertiary);
    body.add<Label>(ot::core::trW(L"Podcasts"), gfx::type::displayM.withSize(40));
    std::wstring subtitle = ot::core::trW(L"Subscriptions, chapters, and offline downloads");
    if (state.podcastSavedTimeMs > 0)
        subtitle += L" · " + formatPlaybackTime(state.podcastSavedTimeMs) + L" saved by silence trimming";
    if (state.podcastMeteredConnection) subtitle += L" · Metered connection";
    body.add<Label>(std::move(subtitle), gfx::type::secondary, Tone::Tertiary);

    auto* toolbar = body.add<Panel>();
    addPodcastQuery(*toolbar, state);
    auto* searches = toolbar->content().add<Grid>(130.0f, 8.0f, [](float) { return 38.0f; });
    auto* search = searches->add<Button>(ButtonKind::Primary, state.podcastLoading ? ot::core::trW(L"Searching…") : ot::core::trW(L"Search"));
    search->setEnabled(!state.podcastLoading);
    search->onClick = [&state] { state.requestPodcastSearch = true; };
    auto* charts = searches->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Top Charts"));
    charts->setEnabled(!state.podcastLoading);
    charts->onClick = [&state] {
        state.podcastTab = 1;
        state.requestPodcastCharts = true;
    };
    auto* import = searches->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Import OPML"));
    import->onClick = [&state] { state.requestPodcastImportOpml = true; };
    auto* exportOpml = searches->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Export OPML"));
    exportOpml->onClick = [&state] { state.requestPodcastExportOpml = true; };

    auto* tabs = body.add<Grid>(140.0f, 8.0f, [](float) { return 36.0f; });
    constexpr std::array<std::pair<int, std::wstring_view>, 3> labels{{
        {0, L"Subscriptions"}, {1, L"Discover"}, {2, L"Downloaded"}
    }};
    for (const auto& [tab, label] : labels) {
        auto* button = tabs->add<Button>(ButtonKind::Tab, std::wstring(label));
        button->setActive(state.podcastTab == tab);
        button->onClick = [&state, tab] {
            state.podcastTab = tab;
            if (!state.expandedChaptersEpisodeId.empty()) {
                state.expandedChaptersEpisodeId.clear();
                ++state.podcastDataRevision;
            }
            state.scrolls[scrollIndexFor(ScrollSurface::Podcasts)] = {};
        };
    }
    if (!state.podcastStatus.empty()) addMessage(body, state.podcastStatus,
        state.podcastLoading ? Tone::Tertiary : Tone::Secondary, 2);

    }

    const auto& shows = state.podcastTab == 1 ? state.podcastDiscoverShows : state.podcastShows;
    if (!state.selectedPodcastFeedUrl.empty()) {
        const auto show = std::find_if(shows.begin(), shows.end(), [&](const auto& s) { return s.feedUrl == state.selectedPodcastFeedUrl; });
        if (show != shows.end()) {
            auto* header = body.add<DetailHeader>();
            DetailHeaderData data;
            data.standalone = true;
            data.stacked = state.windowWidth < 600;
            data.label = ot::core::trW(L"PODCAST SHOW");
            data.title = show->name;
            data.description = show->description;
            data.metadata = show->publisher;
            data.cover = show->imageUrl;
            const auto feed = show->feedUrl;
            data.actions.push_back({show->subscribed ? L"Subscribed" : L"Subscribe",
                            show->subscribed ? "check" : "plus", true, true,
                [&state, feed] { state.requestPodcastToggleSubscribeUrl = feed; }});
            data.actions.push_back({L"All shows", "arrow-back", false, true, [&state] {
                state.selectedPodcastFeedUrl.clear();
                state.scrolls[scrollIndexFor(ScrollSurface::Podcasts)] = {};
            }});
            header->setData(std::move(data));
        }
    }
    if (state.selectedPodcastFeedUrl.empty()) body.add<Label>(state.podcastTab == 1 ? L"Popular podcasts \u00B7 APPLE PODCASTS CHART" : ot::core::trW(L"Your subscriptions"), gfx::type::sectionTitle);
    if (shows.empty()) {
        const std::wstring empty = state.podcastTab == 1
            ? L"Search for a show or open Top Charts to browse podcasts."
            : L"No podcast subscriptions yet. Search or import an OPML file to get started.";
        addMessage(body, empty);
    } else if (state.selectedPodcastFeedUrl.empty()) {
        auto* showGrid = body.add<Grid>(260.0f, 12.0f, [](float) { return 142.0f; });
        for (const auto& show : shows) showGrid->add<PodcastShowCard>(state, show);
    }

    // Wave 2C (D7-06, D7-07, D7-09): Podcast Skip Controls, Per-Show SpeechDsp Overrides & Synced Transcript
    {
        auto* ctrlPanel = body.add<Panel>();
        auto* strip = ctrlPanel->content().add<Grid>(128.0f, 8.0f, [](float) { return 36.0f; });
        auto* back15 = strip->add<Button>(ButtonKind::Secondary, L"-15s");
        back15->onClick = [&state] { state.requestPodcastSkipDeltaMs = -15'000; };
        auto* fwd30 = strip->add<Button>(ButtonKind::Secondary, L"+30s");
        fwd30->onClick = [&state] { state.requestPodcastSkipDeltaMs = 30'000; };
        auto* prevCh = strip->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Prev Chapter"));
        prevCh->onClick = [&state] { state.requestPodcastChapterDelta = -1; };
        auto* nextCh = strip->add<Button>(ButtonKind::Secondary, ot::core::trW(L"Next Chapter"));
        nextCh->onClick = [&state] { state.requestPodcastChapterDelta = 1; };
        auto* trimBtn = strip->add<Button>(state.podcastShowSilenceTrim ? ButtonKind::Primary : ButtonKind::Secondary,
            state.podcastShowSilenceTrim ? ot::core::trW(L"Silence Trim: ON") : ot::core::trW(L"Silence Trim"));
        trimBtn->onClick = [&state] {
            state.podcastShowSilenceTrim = !state.podcastShowSilenceTrim;
            state.requestPodcastShowSpeechSave = true;
        };
        auto* boostBtn = strip->add<Button>(state.podcastShowVoiceBoost ? ButtonKind::Primary : ButtonKind::Secondary,
            state.podcastShowVoiceBoost ? ot::core::trW(L"Voice Boost: ON") : ot::core::trW(L"Voice Boost"));
        boostBtn->onClick = [&state] {
            state.podcastShowVoiceBoost = !state.podcastShowVoiceBoost;
            state.requestPodcastShowSpeechSave = true;
        };
        if (!state.podcastTranscriptCues.empty() || state.podcastTranscriptLoading ||
            !state.podcastTranscriptStatus.empty()) {
            std::wstring heading = ot::core::trW(L"SYNCED TRANSCRIPT");
            if (!state.podcastTranscriptEpisodeTitle.empty()) {
                heading += L"  ·  " + state.podcastTranscriptEpisodeTitle;
            }
            if (!state.podcastTranscriptStatus.empty()) {
                heading += L"  (" + state.podcastTranscriptStatus + L")";
            }
            ctrlPanel->content().add<Label>(std::move(heading), gfx::type::monoLabel, Tone::Tertiary);

            auto* bar = ctrlPanel->content().add<Box>();
            bar->onPreferredHeight = [](float) { return 36.0f; };
            bar->setRect({0.0f, 0.0f, 0.0f, 36.0f});
            auto* searchBox = bar->add<TextBox>(TextBox::Look::Search, L"Search transcript...");
            searchBox->setText(state.podcastTranscriptSearch, false);
            searchBox->onChange = [&state](const std::wstring& txt) {
                state.podcastTranscriptSearch = txt;
                ++state.podcastDataRevision;
            };
            auto* followBtn = bar->add<Button>(
                state.podcastTranscriptFollowPlayback ? ButtonKind::Primary : ButtonKind::Secondary,
                state.podcastTranscriptFollowPlayback ? ot::core::trW(L"Following") : ot::core::trW(L"Follow playback"));
            followBtn->setActive(state.podcastTranscriptFollowPlayback);
            followBtn->onClick = [&state] {
                state.podcastTranscriptFollowPlayback = !state.podcastTranscriptFollowPlayback;
                ++state.podcastDataRevision;
            };
            bar->onLayout = [searchBox, followBtn](Box& owner) {
                const float w = owner.rect().width();
                const float fw = (std::min)(150.0f, (std::max)(118.0f, followBtn->naturalWidth() + 8.0f));
                const float sw = (std::max)(120.0f, w - fw - 8.0f);
                searchBox->setRect({0.0f, 0.0f, sw, 36.0f});
                followBtn->setRect({sw + 8.0f, 0.0f, w, 36.0f});
            };
            ctrlPanel->content().add<PodcastTranscriptViewer>(state);
        }
    }

    std::wstring episodeHeading = state.podcastTab == 2 ? L"Downloaded episodes" : L"Episodes";
    body.add<Label>(std::move(episodeHeading), gfx::type::sectionTitle);
    if (state.podcastEpisodes.empty()) {
        const std::wstring empty = state.podcastTab == 2
            ? L"Downloaded episodes will appear here."
            : state.selectedPodcastFeedUrl.empty()
                ? L"Select a show to inspect its episodes, or browse recent episodes from your subscriptions."
                : L"No episodes are available for this show.";
        addMessage(body, empty);
    } else {
        body.add<VirtualEpisodes>(state);
    }
}

void populateSocialPage(Column& body, ShellState& state) {
    body.add<Label>(ot::core::trW(L"Social"), gfx::type::title);
    body.add<Label>(ot::core::trW(L"Listen Together sessions and Taste Blend mixes"),
                    gfx::type::secondary, Tone::Tertiary);
    body.add<SocialPanels>(state);
}

void populateProfilePage(Column& body, ShellState& state) {
    body.add<Label>(ot::core::trW(L"Spotify Profile"), gfx::type::title);
    if (state.profileLoading) {
        auto* loading = body.add<Label>(ot::core::trW(L"Loading your Spotify profile…"), gfx::type::secondary, Tone::Tertiary);
        loading->setRect({0.0f, 0.0f, 0.0f, 48.0f});
        body.add<Spinner>(20.0f);
        return;
    }
    if (state.profileName.empty()) {
        auto* message = body.add<Panel>();
        const std::wstring status = state.profileStatus.empty()
            ? L"Connect Spotify to open your user profile."
            : state.profileStatus;
        addMessage(message->content(), status, Tone::Secondary, 3);
        const bool disconnected = state.profileId.empty() ||
            state.profileStatus.find(L"Connect Spotify") != std::wstring::npos;
        addAction(message->content(), ButtonKind::Primary,
                  disconnected ? ot::core::trW(L"Connect Spotify") : ot::core::trW(L"Retry profile"),
                  [&state, disconnected] { openProfileRetry(state, disconnected); });
        return;
    }

    body.add<ProfileHero>(state);
    body.add<Label>(ot::core::trW(L"Public playlists"), gfx::type::sectionTitle);
    const std::size_t count = (std::min<std::size_t>)(6, state.profilePlaylists.size());
    if (count == 0) addMessage(body, L"No public playlists were returned for this profile.");
    for (std::size_t i = 0; i < count; ++i)
        body.add<ProfilePlaylistCard>(state, state.profilePlaylists[i]);
    if (!state.profileStatus.empty()) addMessage(body, state.profileStatus, Tone::Tertiary, 2);
}

} // namespace ot::ui::detail
