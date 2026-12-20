// Sleep timer state machine: timed countdown (with smooth 3 s fade-out) or end-of-track stop.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace ot::core {

enum class SleepTimerMode { Off, Countdown, EndOfTrack };

struct SleepTimerTick {
    bool expired = false;
    float fadeGain = 1.0f;
};

class SleepTimer {
public:
    static constexpr int64_t kFadeOutMs = 3'000;
    static constexpr int kMaxMinutes = 480;

    void setMinutes(int minutes, int64_t nowMs) {
        if (minutes <= 0) {
            cancel();
            return;
        }
        const int clamped = std::clamp(minutes, 1, kMaxMinutes);
        _mode = SleepTimerMode::Countdown;
        _deadlineMs = nowMs + static_cast<int64_t>(clamped) * 60'000LL;
    }

    void setEndOfTrack() {
        _mode = SleepTimerMode::EndOfTrack;
        _deadlineMs = 0;
    }

    void cancel() {
        _mode = SleepTimerMode::Off;
        _deadlineMs = 0;
    }

    bool active() const { return _mode != SleepTimerMode::Off; }
    SleepTimerMode mode() const { return _mode; }
    int64_t deadlineMs() const { return _deadlineMs; }

    int64_t remainingMs(int64_t nowMs) const {
        if (_mode != SleepTimerMode::Countdown) return 0;
        return std::max<int64_t>(0, _deadlineMs - nowMs);
    }

    float fadeGain(int64_t nowMs) const {
        if (_mode != SleepTimerMode::Countdown) return 1.0f;
        const int64_t rem = remainingMs(nowMs);
        if (rem >= kFadeOutMs) return 1.0f;
        if (rem <= 0) return 0.0f;
        return static_cast<float>(rem) / static_cast<float>(kFadeOutMs);
    }

    SleepTimerTick tick(int64_t nowMs, bool trackEnded) {
        if (_mode == SleepTimerMode::Off) return {false, 1.0f};
        if (_mode == SleepTimerMode::EndOfTrack) {
            if (trackEnded) {
                cancel();
                return {true, 1.0f};
            }
            return {false, 1.0f};
        }
        const int64_t rem = remainingMs(nowMs);
        if (rem <= 0) {
            cancel();
            return {true, 0.0f};
        }
        return {false, fadeGain(nowMs)};
    }

    std::wstring shortLabel(int64_t nowMs) const {
        if (_mode == SleepTimerMode::EndOfTrack) return L"End";
        if (_mode != SleepTimerMode::Countdown) return {};
        const int64_t rem = remainingMs(nowMs);
        const int64_t totalSec = (rem + 999) / 1000;
        const int64_t mins = totalSec / 60;
        const int64_t secs = totalSec % 60;
        if (mins >= 60) {
            return std::to_wstring(mins / 60) + L"h" +
                   ((mins % 60) > 0 ? (std::to_wstring(mins % 60) + L"m") : L"");
        }
        if (mins > 0) {
            return std::to_wstring(mins) + L":" + (secs < 10 ? L"0" : L"") + std::to_wstring(secs);
        }
        return std::to_wstring(secs) + L"s";
    }

private:
    SleepTimerMode _mode = SleepTimerMode::Off;
    int64_t _deadlineMs = 0;
};

} // namespace ot::core
