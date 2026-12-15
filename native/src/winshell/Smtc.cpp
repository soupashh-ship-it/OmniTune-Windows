// C++/WinRT System Media Transport Controls adapter marshalling events safely to the HWND UI thread.
#include "winshell/Smtc.h"

#include "core/Log.h"

#include <unknwn.h>
#include <SystemMediaTransportControlsInterop.h>
#include <shcore.h>
#include <shlwapi.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace ot::winshell {
namespace {

namespace wf = winrt::Windows::Foundation;
namespace wm = winrt::Windows::Media;
namespace wss = winrt::Windows::Storage::Streams;

wf::TimeSpan toTimeSpan(int64_t ms) {
    return std::chrono::duration_cast<wf::TimeSpan>(std::chrono::milliseconds(ms));
}

wss::RandomAccessStreamReference thumbnailFromBytes(const std::vector<uint8_t>& bytes) {
    winrt::com_ptr<IStream> mem;
    mem.attach(::SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (!mem) winrt::throw_hresult(E_OUTOFMEMORY);
    wss::IRandomAccessStream stream{nullptr};
    winrt::check_hresult(::CreateRandomAccessStreamOverStream(
        mem.get(), BSOS_DEFAULT, winrt::guid_of<wss::IRandomAccessStream>(), winrt::put_abi(stream)));
    return wss::RandomAccessStreamReference::CreateFromStream(stream);
}

struct QueuedEvent {
    bool isSeek = false;
    Smtc::Button button = Smtc::Button::Play;
    int64_t seekMs = 0;
};

} // namespace

struct Smtc::Impl {
    wm::SystemMediaTransportControls controls{nullptr};
    winrt::event_token buttonToken{};
    winrt::event_token seekToken{};
    HWND wakeHwnd = nullptr;
    UINT wakeMsg = 0;

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::mutex eventMutex;
    std::vector<QueuedEvent> events;

    bool enabled = false;
    std::string trackId;
    std::string trackKey;
    int playing = -1;
    int canPrevious = -1;
    int canNext = -1;
    int64_t position = -1;
    int64_t duration = -1;

    template <class F>
    bool call(F&& fn) {
        try {
            fn();
            return true;
        } catch (const winrt::hresult_error&) {
        } catch (...) {
        }
        return false;
    }

    void resetCache() {
        trackId.clear();
        trackKey.clear();
        playing = canPrevious = canNext = -1;
        position = duration = -1;
    }
};

Smtc::Smtc() : impl_(std::make_shared<Impl>()) {}

Smtc::~Smtc() {
    if (!impl_) return;
    impl_->alive->store(false);
    if (impl_->controls) {
        auto& c = impl_->controls;
        impl_->call([&] {
            if (impl_->buttonToken.value) c.ButtonPressed(impl_->buttonToken);
            if (impl_->seekToken.value) c.PlaybackPositionChangeRequested(impl_->seekToken);
            c.DisplayUpdater().ClearAll();
            c.DisplayUpdater().Update();
            c.PlaybackStatus(wm::MediaPlaybackStatus::Closed);
            c.IsEnabled(false);
        });
        c = nullptr;
    }
}

bool Smtc::ready() const {
    return impl_ && static_cast<bool>(impl_->controls);
}

bool Smtc::init(HWND window, UINT eventWakeMsg) {
    if (ready()) return true;
    if (!window || !::IsWindow(window) || eventWakeMsg == 0) return false;
    APTTYPE apt{};
    APTTYPEQUALIFIER qual{};
    if (FAILED(::CoGetApartmentType(&apt, &qual))) return false;

    wm::SystemMediaTransportControls controls{nullptr};
    winrt::event_token buttonToken{};
    winrt::event_token seekToken{};
    auto revoke = [&]() noexcept {
        if (!controls) return;
        try {
            if (buttonToken.value) controls.ButtonPressed(buttonToken);
            if (seekToken.value) controls.PlaybackPositionChangeRequested(seekToken);
        } catch (...) {
        }
    };

    try {
        auto interop = winrt::get_activation_factory<wm::SystemMediaTransportControls,
                                                     ISystemMediaTransportControlsInterop>();
        winrt::check_hresult(interop->GetForWindow(window, winrt::guid_of<wm::SystemMediaTransportControls>(),
                                                   winrt::put_abi(controls)));
        if (!controls) return false;
        controls.IsEnabled(false);
        controls.IsPlayEnabled(true);
        controls.IsPauseEnabled(true);
        controls.IsStopEnabled(true);
        controls.IsNextEnabled(true);
        controls.IsPreviousEnabled(true);
        controls.IsFastForwardEnabled(false);
        controls.IsRewindEnabled(false);
        controls.PlaybackStatus(wm::MediaPlaybackStatus::Closed);

        std::weak_ptr<Impl> weakImpl = impl_;
        buttonToken = controls.ButtonPressed(
            [weakImpl, window, eventWakeMsg](
                const wm::SystemMediaTransportControls&,
                const wm::SystemMediaTransportControlsButtonPressedEventArgs& args) {
                auto self = weakImpl.lock();
                if (!self || !self->alive->load()) return;
                try {
                    Button b = Button::Play;
                    switch (args.Button()) {
                        case wm::SystemMediaTransportControlsButton::Play: b = Button::Play; break;
                        case wm::SystemMediaTransportControlsButton::Pause: b = Button::Pause; break;
                        case wm::SystemMediaTransportControlsButton::Next: b = Button::Next; break;
                        case wm::SystemMediaTransportControlsButton::Previous: b = Button::Previous; break;
                        case wm::SystemMediaTransportControlsButton::Stop: b = Button::Stop; break;
                        default: return;
                    }
                    {
                        std::lock_guard lock(self->eventMutex);
                        if (!self->alive->load()) return;
                        self->events.push_back({false, b, 0});
                    }
                    ::PostMessageW(window, eventWakeMsg, 0, 0);
                } catch (...) {
                }
            });

        seekToken = controls.PlaybackPositionChangeRequested(
            [weakImpl, window, eventWakeMsg](
                const wm::SystemMediaTransportControls&,
                const wm::PlaybackPositionChangeRequestedEventArgs& args) {
                auto self = weakImpl.lock();
                if (!self || !self->alive->load()) return;
                try {
                    const int64_t ms = (std::max<int64_t>)(
                        0, std::chrono::duration_cast<std::chrono::milliseconds>(args.RequestedPlaybackPosition())
                               .count());
                    {
                        std::lock_guard lock(self->eventMutex);
                        if (!self->alive->load()) return;
                        self->events.push_back({true, Button::Play, ms});
                    }
                    ::PostMessageW(window, eventWakeMsg, 0, 0);
                } catch (...) {
                }
            });
    } catch (...) {
        revoke();
        return false;
    }

    impl_->wakeHwnd = window;
    impl_->wakeMsg = eventWakeMsg;
    impl_->buttonToken = buttonToken;
    impl_->seekToken = seekToken;
    impl_->controls = std::move(controls);
    impl_->enabled = false;
    impl_->resetCache();
    impl_->canPrevious = impl_->canNext = 1;
    return true;
}

void Smtc::setTrack(const TrackMetadata& meta) {
    if (!ready()) return;
    const std::string key = meta.id + '\x1f' + meta.title + '\x1f' + meta.artist + '\x1f' + meta.album + '\x1f' +
                            meta.coverSource;
    if (impl_->enabled && key == impl_->trackKey) return;

    auto& c = impl_->controls;
    const bool ok = impl_->call([&] {
        if (!impl_->enabled) {
            c.IsEnabled(true);
            impl_->enabled = true;
        }
        auto du = c.DisplayUpdater();
        du.ClearAll();
        du.Type(wm::MediaPlaybackType::Music);
        auto mp = du.MusicProperties();
        mp.Title(winrt::to_hstring(meta.title));
        mp.Artist(winrt::to_hstring(meta.artist));
        mp.AlbumTitle(winrt::to_hstring(meta.album));
        if (meta.trackNumber > 0) mp.TrackNumber(static_cast<uint32_t>(meta.trackNumber));
        if (meta.coverSource.rfind("https://", 0) == 0 || meta.coverSource.rfind("http://", 0) == 0) {
            impl_->call([&] {
                du.Thumbnail(wss::RandomAccessStreamReference::CreateFromUri(
                    wf::Uri(winrt::to_hstring(meta.coverSource))));
            });
        }
        du.Update();
    });
    if (ok) {
        impl_->trackId = meta.id;
        impl_->trackKey = key;
        impl_->position = impl_->duration = -1;
    }
}

void Smtc::setThumbnailPng(const std::string& trackId, const std::vector<uint8_t>& pngBytes) {
    if (!ready() || pngBytes.empty() || trackId != impl_->trackId) return;
    impl_->call([&] {
        auto du = impl_->controls.DisplayUpdater();
        du.Thumbnail(thumbnailFromBytes(pngBytes));
        du.Update();
    });
}

void Smtc::setPlaying(bool playing) {
    if (!ready() || impl_->playing == static_cast<int>(playing)) return;
    if (impl_->call([&] {
            impl_->controls.PlaybackStatus(playing ? wm::MediaPlaybackStatus::Playing
                                                   : wm::MediaPlaybackStatus::Paused);
        })) {
        impl_->playing = playing ? 1 : 0;
    }
}

void Smtc::setTimeline(int64_t positionMs, int64_t durationMs) {
    if (!ready()) return;
    if (durationMs <= 0) durationMs = positionMs = 0;
    positionMs = std::clamp<int64_t>(positionMs, 0, durationMs);
    if (durationMs == impl_->duration && impl_->position >= 0 && std::abs(positionMs - impl_->position) < 250) return;
    if (impl_->call([&] {
            wm::SystemMediaTransportControlsTimelineProperties tl;
            tl.StartTime(toTimeSpan(0));
            tl.MinSeekTime(toTimeSpan(0));
            tl.EndTime(toTimeSpan(durationMs));
            tl.MaxSeekTime(toTimeSpan(durationMs));
            tl.Position(toTimeSpan(positionMs));
            impl_->controls.UpdateTimelineProperties(tl);
        })) {
        impl_->position = positionMs;
        impl_->duration = durationMs;
    }
}

void Smtc::setNavigation(bool canPrevious, bool canNext) {
    if (!ready()) return;
    if (impl_->canPrevious == static_cast<int>(canPrevious) && impl_->canNext == static_cast<int>(canNext)) return;
    if (impl_->call([&] {
            impl_->controls.IsPreviousEnabled(canPrevious);
            impl_->controls.IsNextEnabled(canNext);
        })) {
        impl_->canPrevious = canPrevious ? 1 : 0;
        impl_->canNext = canNext ? 1 : 0;
    }
}

void Smtc::clear() {
    if (!ready() || (!impl_->enabled && impl_->trackKey.empty())) return;
    auto& c = impl_->controls;
    impl_->call([&] {
        auto du = c.DisplayUpdater();
        du.ClearAll();
        du.Update();
        c.PlaybackStatus(wm::MediaPlaybackStatus::Closed);
        c.IsEnabled(false);
    });
    const int prev = impl_->canPrevious;
    const int next = impl_->canNext;
    impl_->enabled = false;
    impl_->resetCache();
    impl_->canPrevious = prev;
    impl_->canNext = next;
}

void Smtc::pollEvents() {
    if (!impl_) return;
    std::vector<QueuedEvent> batch;
    {
        std::lock_guard lock(impl_->eventMutex);
        batch.swap(impl_->events);
    }
    for (const auto& ev : batch) {
        if (ev.isSeek) {
            if (onSeek) onSeek(ev.seekMs);
        } else {
            if (onButton) onButton(ev.button);
        }
    }
}

} // namespace ot::winshell
