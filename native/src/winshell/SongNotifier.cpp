// Stateful WinRT song-change notification manager with 256px PNG artwork rendering & toast button dispatch.
#include "winshell/SongNotifier.h"

#include "core/AppPaths.h"
#include "winshell/WinShell.h"

#include <unknwn.h>
#include <winrt/base.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <mutex>
#include <vector>

namespace ot::winshell {
namespace {

namespace fs = std::filesystem;
namespace wun = winrt::Windows::UI::Notifications;

constexpr UINT_PTR kDebounceTimerId = 0xD20;

double steadyMs() {
    return static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count());
}

struct QueuedAction {
    SongNotifier::Action action = SongNotifier::Action::Open;
    std::string trackId;
};

} // namespace

struct SongNotifier::Impl : public std::enable_shared_from_this<SongNotifier::Impl> {
    HWND mainHwnd = nullptr;
    UINT callbackMsg = 0;
    bool enabled = false;
    bool winrtUnavailable = false;
    std::string pendingId;
    double pendingAt = 0.0;
    std::string lastJudged;
    TrackInfo activeTrack{};
    std::deque<double> changes;
    double mediaControlAt = -1e12;
    int imageSlot = 0;

    wun::ToastNotifier notifier{nullptr};
    wun::ToastNotification shown{nullptr};
    std::function<void(const std::wstring& title, const std::wstring& text)> fallbackBalloon;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::mutex actionMutex;
    std::vector<QueuedAction> actions;

    fs::path writeCoverPng(const std::wstring& source) {
        const auto bytes = squareCoverPng(source, 256);
        if (bytes.empty()) return {};
        const fs::path file = shellDir() / (L"now-playing-" + std::to_wstring((imageSlot++) % 2) + L".png");
        if (!writeIfChanged(file, bytes)) return {};
        return file;
    }

    void showToast(const TrackInfo& t) {
        if (winrtUnavailable || !registrationAllowed()) {
            if (fallbackBalloon) {
                std::wstring msg = t.artist;
                if (!t.album.empty()) msg += (msg.empty() ? L"" : L" \u00B7 ") + t.album;
                fallbackBalloon(t.title, msg);
            }
            return;
        }
        songnotify::Content c;
        c.title = t.title;
        c.artist = t.artist;
        c.album = t.album;
        c.image = writeCoverPng(t.coverSource);
        c.likeButton = t.canLike && !t.liked;
        const int64_t dur = t.durationMs > 0 ? t.durationMs : 180'000;
        const int64_t leftSec = std::clamp<int64_t>((dur - t.positionMs) / 1000, 60, 900);

        try {
            if (!notifier) notifier = wun::ToastNotificationManager::CreateToastNotifier(kAppUserModelId);
            const auto setting = notifier.Setting();
            if (setting != wun::NotificationSetting::Enabled) {
                if (setting == wun::NotificationSetting::DisabledByManifest) {
                    winrtUnavailable = true;
                    if (fallbackBalloon) fallbackBalloon(t.title, t.artist);
                }
                return;
            }
            winrt::Windows::Data::Xml::Dom::XmlDocument doc;
            doc.LoadXml(songnotify::toastXml(c));
            wun::ToastNotification n(doc);
            n.Tag(L"song");
            n.Group(L"now-playing");
            n.ExpirationTime(winrt::clock::now() + std::chrono::seconds(leftSec));
            std::weak_ptr<Impl> weakSelf = weak_from_this();
            std::string tid = t.id;
            HWND hwnd = mainHwnd;
            UINT msg = callbackMsg;
            n.Activated([weakSelf, tid, hwnd, msg](
                            const wun::ToastNotification&, const winrt::Windows::Foundation::IInspectable& args) {
                auto self = weakSelf.lock();
                if (!self || !self->alive->load() || !hwnd || msg == 0) return;
                std::wstring argStr;
                if (const auto ta = args.try_as<wun::ToastActivatedEventArgs>()) argStr = ta.Arguments().c_str();
                Action act = Action::Open;
                if (argStr == L"next") act = Action::Next;
                else if (argStr == L"like") act = Action::Like;
                {
                    std::lock_guard lock(self->actionMutex);
                    if (!self->alive->load()) return;
                    self->actions.push_back({act, tid});
                }
                ::PostMessageW(hwnd, msg, 0, 0);
            });
            notifier.Show(n);
            shown = n;
        } catch (...) {
            notifier = nullptr;
            winrtUnavailable = true;
            if (fallbackBalloon) fallbackBalloon(t.title, t.artist);
        }
    }
};

SongNotifier::SongNotifier() : impl_(std::make_shared<Impl>()) {}

SongNotifier::~SongNotifier() {
    if (!impl_) return;
    impl_->alive->store(false);
    if (impl_->mainHwnd) ::KillTimer(impl_->mainHwnd, kDebounceTimerId);
    clearNotification();
}

void SongNotifier::init(HWND mainHwnd, UINT callbackMsg) {
    impl_->mainHwnd = mainHwnd;
    impl_->callbackMsg = callbackMsg;
}

void SongNotifier::setFallbackBalloon(std::function<void(const std::wstring& title, const std::wstring& text)> fn) {
    impl_->fallbackBalloon = std::move(fn);
}

void SongNotifier::setEnabled(bool enabled) {
    impl_->enabled = enabled;
}

void SongNotifier::noteMediaControl() {
    impl_->mediaControlAt = steadyMs();
}

void SongNotifier::updateActiveTrack(const TrackInfo& track) {
    impl_->activeTrack = track;
}

void SongNotifier::onTrackChanged(const TrackInfo& track) {
    impl_->activeTrack = track;
    const double now = steadyMs();
    impl_->changes.push_back(now);
    while (!impl_->changes.empty() && impl_->changes.front() < now - songnotify::kStormWindowMs) {
        impl_->changes.pop_front();
    }
    if (!impl_->enabled || track.id.empty() || !impl_->mainHwnd) return;
    impl_->pendingId = track.id;
    impl_->pendingAt = now;
    ::SetTimer(impl_->mainHwnd, kDebounceTimerId, songnotify::kDebounceMs, nullptr);
}

void SongNotifier::handleTimer(UINT_PTR timerId) {
    if (timerId != kDebounceTimerId || !impl_->mainHwnd) return;
    ::KillTimer(impl_->mainHwnd, kDebounceTimerId);
    const auto& cur = impl_->activeTrack;
    if (cur.id.empty() || cur.id != impl_->pendingId) return;
    const double now = steadyMs();
    while (!impl_->changes.empty() && impl_->changes.front() < now - songnotify::kStormWindowMs) {
        impl_->changes.pop_front();
    }
    songnotify::Input in;
    in.enabled = impl_->enabled;
    in.song = cur.isSong;
    in.playing = cur.playing;
    in.repeat = impl_->pendingId == impl_->lastJudged;
    in.inView = songnotify::isAnyThreadWindowInView();
    in.sinceMediaControlMs = impl_->pendingAt - impl_->mediaControlAt;
    in.recentChanges = static_cast<int>(impl_->changes.size());
    in.busy = songnotify::isUserNotificationBusy();
    const auto verdict = songnotify::decide(in);
    impl_->lastJudged = impl_->pendingId;
    if (verdict == songnotify::Verdict::Show) impl_->showToast(cur);
}

void SongNotifier::pollActions() {
    std::vector<QueuedAction> batch;
    {
        std::lock_guard lock(impl_->actionMutex);
        batch.swap(impl_->actions);
    }
    for (const auto& qa : batch) {
        if (onAction) onAction(qa.action, qa.trackId);
    }
}

void SongNotifier::clearNotification() {
    if (impl_->shown && registrationAllowed()) {
        try {
            wun::ToastNotificationManager::History().RemoveGroup(L"now-playing", kAppUserModelId);
        } catch (...) {
        }
    }
    impl_->shown = nullptr;
    impl_->notifier = nullptr;
}

} // namespace ot::winshell
