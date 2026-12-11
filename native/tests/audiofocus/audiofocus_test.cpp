// AudioFocus decision rules: the pure state machine behind headphone / Bluetooth / call handling (no devices needed).
#include "audio/AudioFocus.h"
#include "TestHarness.h"

#include <string>

using namespace ot::audio::focus;

namespace {

const Device kSpeakers{L"speakers", false};
const Device kHeadphones{L"headphones", true};
const Device kBluetooth{L"bt", true};

void testSettingsParsing() {
    EXPECT(callModeFromSetting("duck") == CallMode::Duck);
    EXPECT(callModeFromSetting("pause") == CallMode::Pause);
    EXPECT(callModeFromSetting("none") == CallMode::Nothing);
    EXPECT(callModeFromSetting("") == CallMode::Nothing);
    EXPECT_EQ(std::string(settingValue(CallMode::Duck)), std::string("duck"));
    EXPECT_EQ(std::string(settingValue(CallMode::Pause)), std::string("pause"));
    EXPECT_EQ(std::string(settingValue(CallMode::Nothing)), std::string("none"));
    EXPECT_EQ(std::string(actionName(Action::Pause)), std::string("pause"));
}

void testLossPauses() {
    Rules rules;
    EXPECT(rules.options.pauseOnLoss);
    rules.init(kHeadphones, L"", false);
    EXPECT(rules.inUse() == L"headphones");

    // Away from personal headphones to room speakers pauses, and remembers what it paused for.
    EXPECT(rules.defaultChanged(kSpeakers, /*playing=*/true, /*paused=*/false, 1000) == Action::Pause);
    EXPECT(rules.pausedFor() == L"headphones");

    // Coming back resumes only when resumeOnReturn is on and still inside the window.
    rules.options.resumeOnReturn = true;
    EXPECT(rules.defaultChanged(kHeadphones, /*playing=*/false, /*paused=*/true, 2000) == Action::Resume);
    EXPECT(rules.pausedFor().empty());
}

void testResumeWindow() {
    Rules rules;
    rules.options.resumeOnReturn = true;
    rules.init(kBluetooth, L"", false);
    EXPECT(rules.defaultChanged(kSpeakers, true, false, 0) == Action::Pause);
    // Past 30 minutes the device coming back does not start playback on its own.
    EXPECT(rules.defaultChanged(kBluetooth, false, true, rules.options.resumeWindowMs + 1) == Action::None);
    EXPECT(rules.pausedFor().empty());   // the pending resume was cleared either way
}

void testSpeakerToHeadphonesNeverPauses() {
    Rules rules;
    rules.init(kSpeakers, L"", false);
    EXPECT(rules.defaultChanged(kHeadphones, true, false, 0) == Action::None);
    // Headphones to other headphones play on as well.
    EXPECT(rules.defaultChanged(kBluetooth, true, false, 1) == Action::None);
}

void testPauseOnLossOff() {
    Rules rules;
    rules.options.pauseOnLoss = false;
    rules.init(kHeadphones, L"", false);
    EXPECT(rules.defaultChanged(kSpeakers, true, false, 0) == Action::None);
    EXPECT(rules.pausedFor().empty());
    // Not playing is not worth pausing.
    Rules idle;
    idle.init(kHeadphones, L"", false);
    EXPECT(idle.defaultChanged(kSpeakers, false, false, 0) == Action::None);
}

void testDeviceRemoved() {
    Rules rules;
    rules.init(kHeadphones, L"", false);
    EXPECT(rules.deviceState(kHeadphones, /*active=*/false, true, false, 500) == Action::Pause);
    EXPECT(rules.pausedFor() == L"headphones");

    // Another device disappearing is not ours.
    Rules other;
    other.init(kHeadphones, L"", false);
    EXPECT(other.deviceState(kBluetooth, false, true, false, 0) == Action::None);

    // The default moved first, then the old device is reported gone: still ours within the 3 s attribution window.
    Rules late;
    late.init(kHeadphones, L"", false);
    EXPECT(late.defaultChanged(kSpeakers, true, false, 100) == Action::Pause);
    EXPECT(late.pausedFor() == L"headphones");
    EXPECT(late.deviceState(kHeadphones, false, true, false, 200) == Action::None);   // already paused
}

void testPreferredDevice() {
    Rules rules;
    rules.init(kSpeakers, L"usb-dac", /*preferredActive=*/true);
    EXPECT(!rules.followsDefault());
    EXPECT(rules.inUse() == L"usb-dac");
    // The default moving is moot while the picked device plays.
    EXPECT(rules.defaultChanged(kHeadphones, true, false, 0) == Action::None);
    // The picked device going away pauses even though the default is fine.
    EXPECT(rules.deviceState({L"usb-dac", false}, false, true, false, 10) == Action::Pause);
    // Falling back to the default follows it again.
    EXPECT(rules.followsDefault());
    EXPECT(rules.inUse() == L"headphones");
}

void testCalls() {
    Rules duck;
    duck.options.calls = CallMode::Duck;
    duck.init(kSpeakers, L"", false);
    EXPECT(duck.callStarted(true) == Action::Duck);
    EXPECT(duck.ducked());
    EXPECT(duck.callStarted(true) == Action::None);   // already ducked
    EXPECT(duck.callEnded(false) == Action::Unduck);
    EXPECT(!duck.ducked());

    Rules pause;
    pause.options.calls = CallMode::Pause;
    pause.init(kSpeakers, L"", false);
    EXPECT(pause.callStarted(true) == Action::Pause);
    EXPECT(pause.pausedForCall());
    EXPECT(pause.callEnded(/*paused=*/true) == Action::Resume);
    EXPECT(!pause.pausedForCall());
    // A call starting while the player is stopped does nothing.
    Rules stopped;
    stopped.options.calls = CallMode::Pause;
    stopped.init(kSpeakers, L"", false);
    EXPECT(stopped.callStarted(false) == Action::None);

    Rules none;
    none.options.calls = CallMode::Nothing;
    none.init(kSpeakers, L"", false);
    EXPECT(none.callStarted(true) == Action::None);
    EXPECT(none.callEnded(true) == Action::None);
}

void testUserChangedPlayback() {
    Rules rules;
    rules.options.calls = CallMode::Pause;
    rules.init(kHeadphones, L"", false);
    EXPECT(rules.defaultChanged(kSpeakers, true, false, 0) == Action::Pause);
    rules.userChangedPlayback();
    EXPECT(rules.pausedFor().empty());
    EXPECT(rules.callEnded(true) == Action::None);
}

} // namespace

int main() {
    testSettingsParsing();
    testLossPauses();
    testResumeWindow();
    testSpeakerToHeadphonesNeverPauses();
    testPauseOnLossOff();
    testDeviceRemoved();
    testPreferredDevice();
    testCalls();
    testUserChangedPlayback();
    return ottest::report("audiofocus_test");
}
