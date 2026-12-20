#include "core/PrivateSession.h"

#include <chrono>
#include <vector>

namespace ot::core::privsession {

namespace {

int64_t systemNowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::function<int64_t()> g_clock;
State g_state;
std::vector<std::function<void()>> g_listeners;

void notify() {
    for (auto& fn : g_listeners) {
        if (fn) fn();
    }
}

} // namespace

Ends endsFromSetting(std::string_view value) {
    return value == "restart" ? Ends::AtRestart : Ends::AfterHours;
}

const char* settingValue(Ends e) {
    return e == Ends::AtRestart ? "restart" : "6h";
}

State begin(int64_t nowSec, Ends ends) {
    State s;
    s.on = true;
    s.startedAt = nowSec;
    s.endsAt = ends == Ends::AfterHours ? nowSec + kHours * 3600 : 0;
    return s;
}

bool activeAt(const State& s, int64_t nowSec) {
    if (!s.on) return false;
    if (s.endsAt > 0 && nowSec >= s.endsAt) return false;
    return true;
}

int64_t persisted(const State& s, int64_t nowSec) {
    if (!activeAt(s, nowSec)) return 0;
    return s.endsAt > 0 ? s.endsAt : 0;
}

State restore(int64_t savedEndsAt, int64_t nowSec) {
    if (savedEndsAt > nowSec) {
        State s;
        s.on = true;
        s.startedAt = savedEndsAt - kHours * 3600;
        s.endsAt = savedEndsAt;
        return s;
    }
    return {};
}

bool recordsWith(const State& s, Recorder, int64_t nowSec) {
    return !activeAt(s, nowSec);
}

void setClock(std::function<int64_t()> clock) { g_clock = std::move(clock); }

int64_t now() { return g_clock ? g_clock() : systemNowSec(); }

void init(int64_t savedEndsAt) {
    g_state = restore(savedEndsAt, now());
}

bool active() { return activeAt(g_state, now()); }

const State& state() { return g_state; }

void start(Ends ends) {
    g_state = begin(now(), ends);
    notify();
}

void stop() {
    if (!g_state.on) return;
    g_state = {};
    notify();
}

void toggle(Ends ends) {
    if (active()) stop();
    else start(ends);
}

bool records(Recorder r) { return recordsWith(g_state, r, now()); }

bool tick() {
    if (g_state.on && !activeAt(g_state, now())) {
        g_state = {};
        notify();
        return true;
    }
    return false;
}

int64_t persistValue() { return persisted(g_state, now()); }

void onChanged(std::function<void()> fn) {
    if (fn) g_listeners.push_back(std::move(fn));
}

} // namespace ot::core::privsession
