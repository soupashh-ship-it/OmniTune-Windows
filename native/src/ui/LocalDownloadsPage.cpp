#include "ui/LocalDownloadsPage.h"

#include "core/I18n.h"
#include "ui/Controls.h"
#include "ui/ShellInternal.h"
#include "ui/TrackTable.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ot::ui::detail {
namespace {

using gfx::Rect;

constexpr size_t kMaxLocalGroupCards = 300;

struct LocalFileGroup {
    std::wstring name;
    std::wstring subtitle;
    std::wstring artist;
    int count = 0;
};

std::wstring localPathKey(std::wstring path) {
    for (wchar_t& ch : path) {
        if (ch == L'/') ch = L'\\';
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    return path;
}

bool containsInsensitive(std::wstring_view text, std::wstring_view query) {
    if (query.empty()) return true;
    if (query.size() > text.size()) return false;
    return std::search(text.begin(), text.end(), query.begin(), query.end(), [](wchar_t a, wchar_t b) {
        return std::towlower(a) == std::towlower(b);
    }) != text.end();
}

bool localFilterMatches(const ShellState& state, const LocalFileTrackState& track) {
    return state.localFilesFilter.empty() || containsInsensitive(track.title, state.localFilesFilter) ||
           containsInsensitive(track.artist, state.localFilesFilter) ||
           containsInsensitive(track.album, state.localFilesFilter);
}

bool sameName(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    return true;
}

std::wstring groupKey(std::wstring_view name) {
    std::wstring key(name);
    for (wchar_t& ch : key) ch = static_cast<wchar_t>(std::towlower(ch));
    return key;
}

std::wstring localAlbumArtist(const LocalFileTrackState& track) {
    return track.albumArtist.empty() ? track.artist : track.albumArtist;
}

std::vector<LocalFileGroup> buildGroups(const ShellState& state, bool album) {
    std::vector<LocalFileGroup> groups;
    std::unordered_map<std::wstring, size_t> groupIndices;
    groupIndices.reserve(state.localFileTracks.size());
    for (const auto& track : state.localFileTracks) {
        if (!localFilterMatches(state, track)) continue;
        const std::wstring name = album ? (track.album.empty() ? L"Unknown Album" : track.album)
                                        : (track.artist.empty() ? L"Unknown Artist" : track.artist);
        const std::wstring artist = album ? localAlbumArtist(track) : std::wstring{};
        std::wstring key = groupKey(name);
        if (album) key += L'\x1f' + groupKey(artist);
        const auto [found, inserted] = groupIndices.try_emplace(std::move(key), groups.size());
        if (inserted) {
            groups.push_back({name, album ? artist : track.album, artist, 1});
        } else {
            ++groups[found->second].count;
        }
    }
    std::stable_sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) {
        return std::lexicographical_compare(a.name.begin(), a.name.end(), b.name.begin(), b.name.end(),
            [](wchar_t x, wchar_t y) { return std::towlower(x) < std::towlower(y); });
    });
    return groups;
}

std::vector<std::wstring> childFolders(const ShellState& state) {
    if (state.localFilesCurrentFolder.empty()) return state.localFilesFolders;
    const std::wstring parent = localPathKey(state.localFilesCurrentFolder);
    std::vector<std::wstring> result;
    for (const auto& track : state.localFileTracks) {
        const std::wstring trackParent = localPathKey(std::filesystem::path(track.path).parent_path().wstring());
        if (trackParent.size() <= parent.size() || trackParent.compare(0, parent.size(), parent) != 0 ||
            trackParent[parent.size()] != L'\\') continue;
        const std::wstring relative = trackParent.substr(parent.size() + 1);
        const std::wstring name = relative.substr(0, relative.find(L'\\'));
        if (name.empty()) continue;
        const std::wstring path = (std::filesystem::path(state.localFilesCurrentFolder) / name).wstring();
        if (std::none_of(result.begin(), result.end(), [&](const auto& existing) {
                return localPathKey(existing) == localPathKey(path);
            })) result.push_back(path);
    }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
            [](wchar_t x, wchar_t y) { return std::towlower(x) < std::towlower(y); });
    });
    return result;
}

std::vector<size_t> visibleTrackIndices(const ShellState& state) {
    std::vector<size_t> result;
    const std::wstring folder = localPathKey(state.localFilesCurrentFolder);
    for (size_t i = 0; i < state.localFileTracks.size(); ++i) {
        const auto& track = state.localFileTracks[i];
        if (!localFilterMatches(state, track)) continue;
        if (state.localFilesTab == LocalFilesTab::Folders &&
            (folder.empty() || localPathKey(std::filesystem::path(track.path).parent_path().wstring()) != folder))
            continue;
        if (!state.localFilesSelectedGroup.empty()) {
            const std::wstring name = state.localFilesTab == LocalFilesTab::Albums
                ? (track.album.empty() ? L"Unknown Album" : track.album)
                : (track.artist.empty() ? L"Unknown Artist" : track.artist);
            if (!sameName(name, state.localFilesSelectedGroup)) continue;
            if (state.localFilesTab == LocalFilesTab::Albums &&
                !sameName(localAlbumArtist(track), state.localFilesSelectedGroupArtist)) continue;
        }
        result.push_back(i);
    }
    return result;
}

void resetLocalFilesScroll(ShellState& state) {
    state.scrolls[scrollIndexFor(ScrollSurface::LocalFiles)] = {};
}

Label* addLabel(Widget& parent, std::wstring text, Rect rect, gfx::TextStyle style, Tone tone = Tone::Primary) {
    auto* label = parent.add<Label>(std::move(text), style, tone);
    label->setRect(rect);
    return label;
}

Button* addButton(Widget& parent, std::wstring text, Rect rect, ButtonKind kind,
                  std::function<void()> action, bool active = false) {
    auto* button = parent.add<Button>(kind, std::move(text));
    button->setRect(rect);
    button->setActive(active);
    button->onClick = std::move(action);
    return button;
}

class LocalGroupButton final : public Button {
public:
    explicit LocalGroupButton(std::wstring name, std::wstring sub, int count)
        : Button(ButtonKind::Secondary, std::move(name)) {
        setTrailing(std::to_wstring(count) + L" tracks");
        setTooltip(std::move(sub));
    }

    bool onKeyDown(const KeyEvent& e) override {
        if (e.ctrl || e.alt || !parent()) return Button::onKeyDown(e);
        const auto* grid = dynamic_cast<const Grid*>(parent());
        if (!grid || (e.vk != VK_LEFT && e.vk != VK_RIGHT && e.vk != VK_UP && e.vk != VK_DOWN))
            return Button::onKeyDown(e);
        const auto& children = grid->children();
        const auto current = std::find_if(children.begin(), children.end(), [this](const auto& child) {
            return child.get() == this;
        });
        if (current == children.end()) return Button::onKeyDown(e);
        const int index = static_cast<int>(current - children.begin());
        const int columns = (std::max)(1, grid->columnsFor(grid->rect().width()));
        int next = index;
        if (e.vk == VK_LEFT && index % columns > 0) --next;
        else if (e.vk == VK_RIGHT && index + 1 < static_cast<int>(children.size()) && index % columns < columns - 1) ++next;
        else if (e.vk == VK_UP && index >= columns) next -= columns;
        else if (e.vk == VK_DOWN && index + columns < static_cast<int>(children.size())) next += columns;
        else return false;
        if (auto* target = dynamic_cast<Widget*>(children[static_cast<size_t>(next)].get()); target && window()) {
            window()->focusByKeyboard(target);
            return true;
        }
        return false;
    }
};

class DownloadRowInfo final : public Widget {
public:
    DownloadRowInfo(ShellState& state, size_t index, uint64_t id) : state_(&state), index_(index), id_(id) {
        hitTestVisible = false;
    }

    void paint(Canvas& c) override {
        const DownloadRowState* item = row();
        if (!item) return;
        const auto& palette = colors();
        const Rect r = rect();
        c.fillRounded(r, radii().surface, palette.bgRaised);
        c.strokeRounded(r, radii().surface, palette.hairSubtle);
        const float right = (std::max)(r.left, r.right - 126.0f);
        c.text(item->title, gfx::type::body, {r.left + 16, r.top + 8, right, r.top + 29},
               palette.fgPrimary, gfx::VAlign::Center);
        std::wstring status = item->status;
        if (item->status == L"Running" || item->status == L"Queued") {
            const int percent = static_cast<int>(std::clamp(item->progress, 0.0f, 1.0f) * 100.0f);
            status += L"  " + std::to_wstring(percent) + L"%";
        }
        const gfx::Color statusColor = item->status == L"Failed" ? palette.error :
            item->status == L"Completed" ? palette.success : accent().base;
        c.text(status, gfx::type::caption, {r.left + 16, r.top + 30, right, r.top + 48},
               statusColor, gfx::VAlign::Center);
        std::wstring detail = item->detail;
        if (detail.empty() && !item->artist.empty()) detail = item->artist;
        if (detail.empty() && item->durationMs > 0) detail = formatDuration(item->durationMs);
        if (!detail.empty())
            c.text(detail, gfx::type::tiny, {r.left + 16, r.top + 48, right, r.top + 65},
                   palette.fgTertiary, gfx::VAlign::Center);
        const Rect bar{r.left + 16, r.bottom - 10, right, r.bottom - 7};
        c.fillRounded(bar, 1.5f, palette.hairDefault);
        const float progress = std::clamp(item->progress, 0.0f, 1.0f);
        const float progressRight = bar.left + bar.width() * progress;
        if (progressRight > bar.left)
            c.fillRounded({bar.left, bar.top, progressRight, bar.bottom}, 1, accent().base);
    }

private:
    const DownloadRowState* row() const {
        if (!state_ || index_ >= state_->downloads.size()) return nullptr;
        const auto& item = state_->downloads[index_];
        return item.id == id_ ? &item : nullptr;
    }
    ShellState* state_ = nullptr;
    size_t index_ = 0;
    uint64_t id_ = 0;
};

class DownloadActionButton final : public Button {
public:
    DownloadActionButton(std::wstring label, bool visible)
        : Button(ButtonKind::Secondary, std::move(label)) {
        setVisible(visible);
        setEnabled(visible);
        setTooltip(ot::core::trW(L"Download action"));
    }

    bool onKeyDown(const KeyEvent& e) override {
        if (!e.ctrl && !e.alt && (e.vk == VK_UP || e.vk == VK_DOWN)) {
            Widget* row = parent();
            Widget* list = row ? row->parent() : nullptr;
            if (list) {
                const auto& children = list->children();
                const auto current = std::find_if(children.begin(), children.end(), [row](const auto& child) {
                    return child.get() == row;
                });
                if (current != children.end()) {
                    const int direction = e.vk == VK_UP ? -1 : 1;
                    for (int i = static_cast<int>(current - children.begin()) + direction;
                         i >= 0 && i < static_cast<int>(children.size()); i += direction) {
                        const auto& candidateRow = children[static_cast<size_t>(i)];
                        for (const auto& candidateChild : candidateRow->children()) {
                            auto* candidate = dynamic_cast<DownloadActionButton*>(candidateChild.get());
                            if (candidate && candidate->visible() && candidate->enabled() && candidate->window()) {
                                candidate->window()->focusByKeyboard(candidate);
                                return true;
                            }
                        }
                    }
                }
            }
        }
        return Button::onKeyDown(e);
    }

private:
};

void requestLocalPlayback(ShellState& state, std::string_view id) {
    const auto found = std::find_if(state.localFileTracks.begin(), state.localFileTracks.end(), [&](const auto& track) {
        return track.id == id;
    });
    if (found == state.localFileTracks.end()) return;
    state.requestPlaybackPath = found->path;
    state.requestPlaybackTitle = found->title;
    state.requestPlaybackArtist = found->artist;
    state.requestPlaybackDurationMs = found->durationMs;
}

void addLocalTrackTable(Column& body, ShellState& state, const std::vector<size_t>& indices) {
    TrackTable::Options options;
    options.showHeader = true;
    options.showLike = false;
    options.showMenu = false;
    options.singleClickPlay = true;
    auto* table = body.add<TrackTable>(options);
    table->enableFullContextMenu(state, false);
    table->setCompactRows(state.windowWidth < 600);
    std::vector<TrackTableRow> rows;
    rows.reserve(indices.size());
    for (size_t index : indices) {
        if (index >= state.localFileTracks.size()) continue;
        const auto& track = state.localFileTracks[index];
        TrackTableRow row;
        row.id = track.id;
        row.key = "local:" + track.id;
        row.title = track.title.empty() ? std::filesystem::path(track.path).stem().wstring() : track.title;
        row.artist = track.artist;
        row.album = track.album;
        row.localPath = track.path;
        row.cover = track.coverSource;
        row.durationMs = track.durationMs;
        row.year = static_cast<int>(track.year);
        row.number = static_cast<int>(track.trackNumber);
        row.playable = !track.path.empty();
        rows.push_back(std::move(row));
    }
    table->setRows(std::move(rows));
    table->onAction = [&state](TrackAction action, const std::vector<TrackTableRow>& selected) {
        if ((action == TrackAction::Play || action == TrackAction::TogglePlayback) && !selected.empty())
            requestLocalPlayback(state, selected.front().id);
    };
}

} // namespace

LocalFilesHeaderLayout populateLocalFilesHeader(Widget& parent, ShellState& state, const Rect& content) {
    const bool narrow = content.width() < 700.0f;
    const float actionTop = content.top + (narrow ? 84.0f : 24.0f);
    const float tabsTop = content.top + (narrow ? 136.0f : 82.0f);
    const float filterTop = content.top + (narrow ? 186.0f : 136.0f);
    const float rootsTop = content.top + (narrow ? 264.0f : 202.0f);
    const float footerTop = content.top + (narrow ? 304.0f : 236.0f);
    const float listTop = content.top + (narrow ? 334.0f : 268.0f);

    addLabel(parent, L"LOCAL FILES  ·  INCREMENTAL INDEX  ·  FOLDER TREE",
             {content.left, content.top, content.right, content.top + 18}, gfx::type::monoLabel, Tone::Tertiary);
    addLabel(parent, L"Local Files", {content.left, content.top + 20, content.right, content.top + 60},
             gfx::type::displayS.withSize(narrow ? 30.0f : 36.0f));
    const std::wstring summary = std::to_wstring(state.localFileTracks.size()) + L" tracks indexed  ·  " +
        std::to_wstring(state.localFilesFolders.size()) + L" folders" +
        (state.localFilesScanReused > 0 ? L"  ·  " + std::to_wstring(state.localFilesScanReused) + L" reused" : L"");
    addLabel(parent, summary, {content.left, content.top + 61, content.right, content.top + 79},
             gfx::type::caption, Tone::Secondary);

    const float gap = 8.0f;
    const float half = (std::max)(0.0f, (content.width() - gap) * 0.5f);
    const Rect addRect = narrow ? Rect{content.left, actionTop, content.left + half, actionTop + 40}
                                : Rect{content.right - 286, actionTop, content.right - 148, actionTop + 40};
    const Rect rescanRect = narrow ? Rect{content.left + half + gap, actionTop, content.right, actionTop + 40}
                                   : Rect{content.right - 136, actionTop, content.right, actionTop + 40};
    addButton(parent, L"+  Add Music Folder", addRect, ButtonKind::Primary, [&state] {
        state.requestChooseLocalFilesFolder = true;
    });
    addButton(parent, state.localFilesLoading ? L"Scanning…" : L"Rescan", rescanRect, ButtonKind::Secondary, [&state] {
        state.requestRescanLocalFiles = true;
    });

    if (state.localFilesFolders.empty() && state.localFileTracks.empty() && !state.localFilesLoading)
        return {{}, content.top + (narrow ? 142.0f : 104.0f)};

    constexpr LocalFilesTab tabs[] = {LocalFilesTab::Songs, LocalFilesTab::Albums,
                                      LocalFilesTab::Artists, LocalFilesTab::Folders};
    constexpr const wchar_t* labels[] = {L"Songs", L"Albums", L"Artists", L"Folders"};
    float tabX = content.left;
    for (size_t i = 0; i < 4; ++i) {
        const float tw = std::ceil(gfx::Text(labels[i], gfx::type::body).measure().w) + 8.0f;
        const Rect rect{tabX, tabsTop, tabX + tw, tabsTop + 36};
        addButton(parent, labels[i], rect, ButtonKind::Tab, [&state, tab = tabs[i]] {
            if (state.localFilesTab == tab) return;
            state.localFilesTab = tab;
            state.localFilesSelectedGroup.clear();
            state.localFilesSelectedGroupArtist.clear();
            resetLocalFilesScroll(state);
            state.requestLocalFilesPreferencesChange = true;
        }, state.localFilesTab == tabs[i]);
        tabX += tw + 24.0f;
    }

    const float filterWidth = narrow ? (std::min)(280.0f, content.width() * 0.55f) : 280.0f;
    const Rect filter{content.left, filterTop, content.left + filterWidth, filterTop + 38};
    const std::wstring status = state.localFilesLoading ? L"Scanning folders…" :
        !state.localFilesStatus.empty() ? state.localFilesStatus :
        state.localFilesLoaded ? L"Index is up to date" : L"Add a music folder to build your index";
    addLabel(parent, status,
             {filter.right + 14, filterTop + 2, content.right, filterTop + 36}, gfx::type::tiny,
             state.localFilesLoading ? Tone::Accent : Tone::Tertiary)->setWrap(true, 2);

    addLabel(parent, L"WATCHED FOLDERS", {content.left, rootsTop - 18, content.left + 180, rootsTop},
             gfx::type::monoLabel, Tone::Tertiary);
    const size_t visibleRoots = (std::min<size_t>)(state.localFilesFolders.size(), 5);
    float chipX = content.left;
    for (size_t i = 0; i < visibleRoots; ++i) {
        const std::wstring folder = state.localFilesFolders[i];
        const std::wstring folderName = std::filesystem::path(folder).filename().wstring();
        const float textW = std::ceil(gfx::Text(folderName, gfx::type::caption).measure().w);
        const float chipW = std::clamp(textW + 68.0f, 112.0f, (std::min)(260.0f, content.width() * 0.4f));
        if (chipX > content.left && chipX + chipW > content.right) break;
        const Rect root{chipX, rootsTop, chipX + chipW, rootsTop + 32};
        auto* open = addButton(parent, folderName, {root.left, root.top, root.right - 30.0f, root.bottom},
                               ButtonKind::Secondary, [&state, folder] {
            state.localFilesTab = LocalFilesTab::Folders;
            state.localFilesCurrentFolder = folder;
            state.localFilesSelectedGroup.clear();
            state.localFilesSelectedGroupArtist.clear();
            resetLocalFilesScroll(state);
            state.requestLocalFilesPreferencesChange = true;
        });
        open->setTooltip(folder);
        const Rect remove{root.right - 28.0f, root.top + 2.0f, root.right, root.bottom - 2.0f};
        auto* rm = addButton(parent, L"", remove, ButtonKind::Icon, [&state, folder] {
            state.requestRemoveLocalFilesFolder = folder;
        });
        rm->setIcon("close");
        rm->setTooltip(ot::core::trW(L"Remove folder"));
        chipX += chipW + 10.0f;
    }
    if (state.localFilesFolders.size() > visibleRoots) {
        addLabel(parent, L"+ " + std::to_wstring(state.localFilesFolders.size() - visibleRoots) + L" more",
                 {chipX, rootsTop, content.right, rootsTop + 32}, gfx::type::tiny, Tone::Tertiary);
    }

    if (!state.localFilesMissingFolders.empty()) {
        addLabel(parent, std::to_wstring(state.localFilesMissingFolders.size()) +
                         L" folder(s) are offline; cached tracks are retained.",
                 {content.left, footerTop, content.right, footerTop + 22}, gfx::type::tiny, Tone::Accent);
    } else if (!state.localFilesSelectedGroup.empty()) {
        const std::wstring label = L"‹  All " +
            std::wstring(state.localFilesTab == LocalFilesTab::Albums ? L"albums" : L"artists") + L"   /   " +
            state.localFilesSelectedGroup +
            (state.localFilesTab == LocalFilesTab::Albums && !state.localFilesSelectedGroupArtist.empty()
                ? L"  ·  " + state.localFilesSelectedGroupArtist : L"");
        addButton(parent, label, {content.left, footerTop, content.left + content.width() * 0.72f, footerTop + 26},
                  ButtonKind::Link, [&state] {
            state.localFilesSelectedGroup.clear();
            state.localFilesSelectedGroupArtist.clear();
            resetLocalFilesScroll(state);
        });
    } else if (state.localFilesTab == LocalFilesTab::Folders) {
        const std::wstring crumb = state.localFilesCurrentFolder.empty()
            ? L"FOLDER TREE  ·  Choose a watched folder to browse"
            : L"‹  All folders   /   " + std::filesystem::path(state.localFilesCurrentFolder).filename().wstring();
        addButton(parent, crumb, {content.left, footerTop, content.right, footerTop + 26}, ButtonKind::Link, [&state] {
            state.localFilesCurrentFolder.clear();
            resetLocalFilesScroll(state);
            state.requestLocalFilesPreferencesChange = true;
        });
    } else {
        const std::wstring metrics = L"INCREMENTAL INDEX  ·  ADDED " + std::to_wstring(state.localFilesScanRead) +
            L"  ·  REUSED " + std::to_wstring(state.localFilesScanReused) +
            L"  ·  FAILED " + std::to_wstring(state.localFilesScanFailed);
        addLabel(parent, metrics, {content.left, footerTop, content.right, footerTop + 22},
                 gfx::type::monoLabel, Tone::Tertiary);
    }
    return {filter, listTop};
}

DownloadsHeaderLayout populateDownloadsHeader(Widget& parent, ShellState& state, const Rect& content) {
    const bool narrow = content.width() < 720.0f;
    addLabel(parent, L"Downloads", {content.left, content.top + (narrow ? 16.0f : 26.0f), content.right,
                                     content.top + (narrow ? 54.0f : 72.0f)},
             gfx::type::title.withSize(narrow ? 26.0f : 30.0f));
    addLabel(parent, L"Queue a YouTube link or transcode an audio file from this device.",
             {content.left, content.top + (narrow ? 58.0f : 84.0f), content.right,
              content.top + (narrow ? 84.0f : 112.0f)}, gfx::type::bodyRegular, Tone::Secondary);

    Rect url{};
    if (narrow) {
        url = {content.left, content.top + 96, content.right, content.top + 138};
        const float gap = 10.0f;
        const float half = (std::max)(0.0f, (content.width() - gap) * 0.5f);
        addButton(parent, L"Queue link", {content.left, content.top + 146, content.left + half, content.top + 188},
                  ButtonKind::Primary, [&state] { state.requestYouTubeDownload = true; });
        addButton(parent, L"Add local file", {content.left + half + gap, content.top + 146, content.right,
                                              content.top + 188}, ButtonKind::Secondary,
                  [&state] { state.requestAddDownload = true; });
        if (!state.downloadInputError.empty())
            addLabel(parent, state.downloadInputError, {content.left, content.top + 192, content.right,
                                                         content.top + 216}, gfx::type::tiny, Tone::Error);
        return {url, content.top + (state.downloadInputError.empty() ? 210.0f : 234.0f)};
    }

    const float addWidth = (std::min)(174.0f, (std::max)(110.0f, content.width() * 0.20f));
    const float queueWidth = (std::min)(150.0f, (std::max)(100.0f, content.width() * 0.18f));
    const float formTop = content.top + 132;
    const float formBottom = content.top + 176;
    const float addLeft = content.right - 14.0f - addWidth;
    const float queueLeft = addLeft - 10.0f - queueWidth;
    url = {content.left, formTop, (std::max)(content.left, queueLeft - 10.0f), formBottom};
    addButton(parent, L"Queue link", {queueLeft, formTop, queueLeft + queueWidth, formBottom}, ButtonKind::Primary,
              [&state] { state.requestYouTubeDownload = true; });
    addButton(parent, L"Add local file", {addLeft, formTop, addLeft + addWidth, formBottom}, ButtonKind::Secondary,
              [&state] { state.requestAddDownload = true; });
    if (!state.downloadInputError.empty())
        addLabel(parent, state.downloadInputError, {content.left, content.top + 181, content.right,
                                                     content.top + 203}, gfx::type::tiny, Tone::Error);
    return {url, content.top + 214};
}

void addEmptyEmblem(Column& body, std::string_view iconName) {
    auto* emblem = body.add<Box>();
    emblem->onPreferredHeight = [](float) { return 88.f; };
    const std::string icon(iconName);
    emblem->onPaint = [icon](Box& b, Canvas& c) {
        const Rect r = b.rect();
        const float cx = r.cx(), cy = r.cy() + 8.f;
        c.fillCircle({cx, cy}, 34.f, colors().bgRaised);
        c.strokeCircle({cx, cy}, 34.f, colors().hairDefault, 1.5f);
        c.strokeCircle({cx, cy}, 25.f, colors().hairSubtle, 1.0f);
        c.icon(icon, {cx - 12.f, cy - 12.f, cx + 12.f, cy + 12.f}, colors().fgSecondary);
    };
}

void populateLocalFilesBody(Column& body, ShellState& state) {
    if (state.localFilesFolders.empty() && state.localFileTracks.empty() && !state.localFilesLoading) {
        addEmptyEmblem(body, "folder");
        auto* title = body.add<Label>(ot::core::trW(L"Add music from your computer"), gfx::type::sectionTitle);
        title->setAlign(gfx::TextAlign::Center);
        auto* description = body.add<Label>(ot::core::trW(L"Choose a folder to index your songs and artwork for offline listening."),
                                            gfx::type::bodyRegular, Tone::Secondary);
        description->setAlign(gfx::TextAlign::Center);
        description->setWrap(true, 2);
        auto* actions = body.add<Box>();
        actions->onPreferredHeight = [](float) { return 48.f; };
        auto* add = actions->add<Button>(ButtonKind::Primary, ot::core::trW(L"Add Music Folder"));
        add->onClick = [&state] { state.requestChooseLocalFilesFolder = true; };
        actions->onLayout = [add](Box& owner) {
            const float width = (std::min)(190.f, owner.rect().width());
            add->setRect({(owner.rect().width()-width)*.5f, 0, (owner.rect().width()+width)*.5f, 42});
        };
        return;
    }
    if (state.localFilesTab == LocalFilesTab::Albums || state.localFilesTab == LocalFilesTab::Artists) {
        const bool album = state.localFilesTab == LocalFilesTab::Albums;
        if (state.localFilesSelectedGroup.empty()) {
            const auto groups = buildGroups(state, album);
            if (groups.empty()) {
                addLabel(body, state.localFilesLoading ? L"Indexing your music folders…" :
                         L"No local groups match this view. Try another tab or clear the filter.",
                         {0, 0, 0, 40}, gfx::type::bodyRegular, Tone::Secondary);
                return;
            }
            auto* grid = body.add<Grid>(220.0f, 14.0f, [](float) { return 72.0f; });
            const size_t shown = (std::min)(groups.size(), kMaxLocalGroupCards);
            for (size_t i = 0; i < shown; ++i) {
                const auto& group = groups[i];
                auto* button = grid->add<LocalGroupButton>(group.name,
                    group.subtitle.empty() ? L"Local Files" : group.subtitle, group.count);
                button->onClick = [&state, name = group.name, artist = group.artist, album] {
                    state.localFilesSelectedGroup = name;
                    state.localFilesSelectedGroupArtist = album ? artist : L"";
                    resetLocalFilesScroll(state);
                };
            }
            if (groups.size() > shown)
                addLabel(body, L"First 300 groups shown. Narrow the filter to find more.",
                         {0, 0, 0, 22}, gfx::type::tiny, Tone::Tertiary);
            return;
        }
        const auto indices = visibleTrackIndices(state);
        if (indices.empty()) {
            addLabel(body, L"No local tracks match this group and filter.", {0, 0, 0, 40},
                     gfx::type::bodyRegular, Tone::Secondary);
            return;
        }
        addLocalTrackTable(body, state, indices);
        return;
    }

    if (state.localFilesTab == LocalFilesTab::Folders) {
        const auto folders = childFolders(state);
        for (const auto& folder : folders) {
            auto* row = body.add<Box>();
            row->onPreferredHeight = [](float) { return 54.0f; };
            auto* button = row->add<Button>(ButtonKind::Secondary, std::filesystem::path(folder).filename().wstring());
            button->setTrailing(L"›");
            button->setTooltip(folder);
            button->onClick = [&state, folder] {
                state.localFilesCurrentFolder = folder;
                state.localFilesSelectedGroup.clear();
                state.localFilesSelectedGroupArtist.clear();
                resetLocalFilesScroll(state);
                state.requestLocalFilesPreferencesChange = true;
            };
            row->onLayout = [button](Box& box) {
                button->setRect({0, 0, box.rect().width(), box.rect().height()});
            };
        }
    }

    const auto indices = visibleTrackIndices(state);
    if (!indices.empty()) {
        addLocalTrackTable(body, state, indices);
        return;
    }
    if (state.localFilesTab == LocalFilesTab::Folders && !childFolders(state).empty()) return;

    std::wstring empty;
    if (state.localFilesLoading) empty = L"Indexing your music folders…";
    else if (state.localFilesFolders.empty()) empty = L"Add a music folder to get started.";
    else if (!state.localFilesMissingFolders.empty()) empty = L"This folder is offline. Cached tracks remain available.";
    else empty = L"No local tracks match this view. Try another tab or clear the filter.";
    addLabel(body, std::move(empty), {0, 0, 0, 44}, gfx::type::bodyRegular, Tone::Secondary);
}

void populateDownloadsBody(Column& body, ShellState& state) {
    if (!state.downloads.empty()) {
        const auto active = std::count_if(state.downloads.begin(), state.downloads.end(),
            [](const auto& item) { return item.status == L"Running" || item.status == L"Queued" || item.paused; });
        auto* bar = body.add<Box>();
        bar->onPreferredHeight = [](float) { return 36.0f; };
        auto* countLbl = bar->add<Label>(std::to_wstring(active) + L" IN QUEUE  ·  " +
            std::to_wstring(state.downloads.size() - active) + L" FINISHED", gfx::type::monoLabel, Tone::Tertiary);
        auto* pauseAllBtn = bar->add<Button>(ButtonKind::Secondary,
            state.downloadsAllPaused ? ot::core::trW(L"Resume Queue") : ot::core::trW(L"Pause Queue"));
        pauseAllBtn->onClick = [&state] { state.requestTogglePauseAllDownloads = true; };
        bar->onLayout = [countLbl, pauseAllBtn](Box& b) {
            const float w = b.rect().width();
            const float bw = 132.0f;
            countLbl->setRect({0.0f, 8.0f, (std::max)(0.0f, w - bw - 12.0f), 28.0f});
            pauseAllBtn->setRect({(std::max)(0.0f, w - bw), 0.0f, w, 34.0f});
        };
    }
    if (state.downloads.empty()) {
        addEmptyEmblem(body, "download");
        auto* title = body.add<Label>(ot::core::trW(L"No downloads yet"), gfx::type::sectionTitle);
        title->setAlign(gfx::TextAlign::Center);
        auto* desc = addLabel(body, L"Queue a YouTube link above or add a local audio file to transcode it.",
                              {0, 0, 0, 40}, gfx::type::bodyRegular, Tone::Secondary);
        desc->setAlign(gfx::TextAlign::Center);
        desc->setWrap(true, 2);
    } else {
        bool activeHeading = false, finishedHeading = false;
        std::vector<size_t> order;
        for (size_t i = 0; i < state.downloads.size(); ++i)
            if (state.downloads[i].status == L"Running" || state.downloads[i].status == L"Queued" || state.downloads[i].paused)
                order.push_back(i);
        for (size_t i = 0; i < state.downloads.size(); ++i)
            if (state.downloads[i].status != L"Running" && state.downloads[i].status != L"Queued" && !state.downloads[i].paused)
                order.push_back(i);
        for (size_t index : order) {
            const bool active = state.downloads[index].status == L"Running" || state.downloads[index].status == L"Queued" || state.downloads[index].paused;
            if (active && !activeHeading) { body.add<Label>(ot::core::trW(L"In progress"), gfx::type::sectionTitle); activeHeading = true; }
            if (!active && !finishedHeading) { body.add<Label>(ot::core::trW(L"Completed and recent"), gfx::type::sectionTitle); finishedHeading = true; }
            const auto item = state.downloads[index];
            auto* row = body.add<Box>();
            row->onPreferredHeight = [](float) { return 82.0f; };
            auto* info = row->add<DownloadRowInfo>(state, index, item.id);
            const bool showPause = item.canPause || item.paused;
            DownloadActionButton* pauseBtn = nullptr;
            if (showPause) {
                pauseBtn = row->add<DownloadActionButton>(item.paused ? L"Resume" : L"Pause", true);
                pauseBtn->onClick = [&state, id = item.id] { state.pauseResumeDownloadId = id; };
            }
            const bool canAct = item.canCancel || item.canRetry || item.canPlay;
            const std::wstring label = item.canCancel ? L"Cancel" : item.canRetry ? L"Retry" : item.canPlay ? L"Play" : L"—";
            auto* action = row->add<DownloadActionButton>(label, canAct);
            action->onClick = [&state, id = item.id] {
                const auto found = std::find_if(state.downloads.begin(), state.downloads.end(), [id](const auto& row) {
                    return row.id == id;
                });
                if (found == state.downloads.end()) return;
                if (found->canCancel) state.cancelDownloadId = id;
                else if (found->canRetry) state.retryDownloadId = id;
                else if (found->canPlay && !found->filePath.empty()) {
                    state.requestPlaybackPath = found->filePath;
                    state.requestPlaybackTitle = found->title;
                    state.requestPlaybackArtist = found->artist;
                    state.requestPlaybackDurationMs = found->durationMs;
                }
            };
            row->onLayout = [info, action, pauseBtn](Box& box) {
                const Rect r = box.rect();
                info->setRect({0, 0, r.width(), r.height()});
                const float width = 96.0f;
                const float right = r.width() - 12.0f;
                action->setRect({(std::max)(0.0f, right - width), (r.height() - 38.0f) * 0.5f,
                                 right, (r.height() + 38.0f) * 0.5f});
                if (pauseBtn) {
                    const float pRight = (std::max)(0.0f, right - width - 8.0f);
                    pauseBtn->setRect({(std::max)(0.0f, pRight - width), (r.height() - 38.0f) * 0.5f,
                                       pRight, (r.height() + 38.0f) * 0.5f});
                }
            };
        }
    }

    // Wave 2C (D7-24): Storage Management & Auto-Sync Rules
    body.add<Label>(ot::core::trW(L"Storage & Auto-Sync"), gfx::type::sectionTitle);
    {
        auto* row = body.add<Box>();
        row->onPreferredHeight = [](float) { return 38.0f; };
        auto* likedBtn = row->add<Button>(state.autoSyncLikedSongs ? ButtonKind::Primary : ButtonKind::Secondary,
            state.autoSyncLikedSongs ? ot::core::trW(L"Auto-Sync Liked Songs: ON") : ot::core::trW(L"Auto-Sync Liked Songs: OFF"));
        likedBtn->onClick = [&state] {
            state.autoSyncLikedSongs = !state.autoSyncLikedSongs;
            state.requestAutoSyncSettingsChange = true;
        };
        const std::wstring capLabel = L"Storage Cap: " +
            (state.autoSyncStorageCapMb >= 1024
                ? std::to_wstring(state.autoSyncStorageCapMb / 1024) + L" GB"
                : std::to_wstring(state.autoSyncStorageCapMb) + L" MB");
        auto* capBtn = row->add<Button>(ButtonKind::Secondary, capLabel);
        capBtn->onClick = [&state] {
            static constexpr uint64_t kCaps[] = {512, 2048, 5120, 10240};
            std::size_t idx = 0;
            for (std::size_t i = 0; i < 4; ++i) if (kCaps[i] == state.autoSyncStorageCapMb) { idx = (i + 1) % 4; break; }
            state.autoSyncStorageCapMb = kCaps[idx];
            state.requestAutoSyncSettingsChange = true;
        };
        auto* refreshBtn = row->add<Button>(ButtonKind::Ghost, ot::core::trW(L"Scan Storage"));
        refreshBtn->onClick = [&state] { state.requestRefreshStorageUsage = true; };
        row->onLayout = [likedBtn, capBtn, refreshBtn](Box& b) {
            const float w = b.rect().width();
            const float gap = 8.0f;
            const float w1 = (std::min)(230.0f, w * 0.42f);
            const float w2 = (std::min)(175.0f, w * 0.32f);
            const float w3 = (std::min)(124.0f, (std::max)(80.0f, w - w1 - w2 - gap * 2));
            likedBtn->setRect({0.0f, 0.0f, w1, 36.0f});
            capBtn->setRect({w1 + gap, 0.0f, w1 + gap + w2, 36.0f});
            refreshBtn->setRect({w1 + gap + w2 + gap, 0.0f, (std::min)(w, w1 + gap + w2 + gap + w3), 36.0f});
        };

        if (!state.storageTotalText.empty()) {
            (void)body.add<Label>(L"TOTAL DISK USAGE  ·  " + state.storageTotalText,
                gfx::type::monoLabel, Tone::Tertiary);
        }
        for (const auto& cat : state.storageCategories) {
            auto* crow = body.add<Box>();
            crow->onPreferredHeight = [](float) { return 36.0f; };
            auto* lbl = crow->add<Label>(cat.label + L"  ·  " + cat.sizeText + L" (" +
                std::to_wstring(cat.fileCount) + L" files)", gfx::type::secondary, Tone::Secondary);
            auto* clr = crow->add<Button>(ButtonKind::Ghost, ot::core::trW(L"Clear"));
            clr->onClick = [&state, id = cat.id] { state.requestClearStorageCategoryId = id; };
            crow->onLayout = [lbl, clr](Box& b) {
                const float w = b.rect().width();
                const float bw = 76.0f;
                lbl->setRect({0.0f, 6.0f, (std::max)(0.0f, w - bw - 8.0f), 28.0f});
                clr->setRect({(std::max)(0.0f, w - bw), 2.0f, w, 32.0f});
            };
        }
    }
}

} // namespace ot::ui::detail
