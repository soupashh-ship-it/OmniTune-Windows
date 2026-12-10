// Mirrors v0.2.1 Shortcuts_IncludesFriendActivityAndNormalizesConflicts and
// Shortcuts_ResolveVirtualKey_PreservesStandardKeys.
#include "core/Shortcuts.h"
#include "TestHarness.h"

#include <set>

using namespace ot::core;
using namespace ot::core::shortcuts;

int main() {
    // Actions the parity work added must exist with the documented defaults.
    EXPECT(find("friend-activity") != nullptr);
    EXPECT(find("listen-together") != nullptr);
    EXPECT_EQ(getBinding(nullptr, "friend-activity"), std::string("Ctrl+Shift+A"));
    EXPECT_EQ(getBinding(nullptr, "listen-together"), std::string("Ctrl+Shift+J"));
    EXPECT_EQ(getBinding(nullptr, "next"), std::string("Ctrl+Right"));
    EXPECT_EQ(getBinding(nullptr, "previous"), std::string("Ctrl+Left"));

    // Built-in defaults must have zero collisions: normalizing an empty override set changes nothing.
    Bindings overrides;
    normalize(overrides);
    EXPECT(overrides.empty());

    // ...and every non-empty default is unique across in-app bindings.
    std::set<std::string> seen;
    for (const auto& action : actions()) {
        const std::string binding = getBinding(nullptr, action.id);
        if (binding.empty()) continue;
        EXPECT(seen.insert(binding).second);
    }

    // ResolveVirtualKey never rewrites standard keys (no ToUnicodeEx round trip for letters).
    EXPECT_EQ(resolveVirtualKey('K'), static_cast<unsigned>('K'));
    EXPECT_EQ(resolveVirtualKey(0x20), static_cast<unsigned>(0x20));
    EXPECT_EQ(resolveVirtualKey('5'), static_cast<unsigned>('5'));

    // Parse/format round trip, and display formatting.
    const ShortcutCombo combo = parse("Ctrl+Shift+A");
    EXPECT(combo.valid());
    EXPECT_EQ(combo.modifiers, kModControl | kModShift);
    EXPECT_EQ(format(combo), std::string("Ctrl+Shift+A"));
    EXPECT_EQ(display("Ctrl+Left"), std::string("Ctrl+\u2190"));

    // Reserved / media / global-only rules. A bare "MediaPlayPause" name is not parseable in v0.2.1 either (its
    // key table has no media names), so the media rule is reached through the VK_ form.
    EXPECT(check(parse("Tab"), false) == ShortcutProblem::Reserved);
    EXPECT(!parse("MediaPlayPause").valid());
    EXPECT(check(parse("VK_B3"), false) == ShortcutProblem::MediaKey);
    EXPECT(check(parse("A"), true) == ShortcutProblem::NeedsModifier);
    EXPECT(check(parse("Ctrl+Alt+K"), true) == ShortcutProblem::None);

    // Assigning a combo steals it from the previous owner and reports the displacement.
    Bindings assigned;
    const auto displaced = assign(assigned, "next", false, "Ctrl+Shift+A");
    EXPECT_EQ(assigned.count("next"), static_cast<size_t>(1));
    EXPECT_EQ(getBinding(&assigned, "next"), std::string("Ctrl+Shift+A"));
    EXPECT(getBinding(&assigned, "friend-activity").empty());
    EXPECT_EQ(displaced.size(), static_cast<size_t>(1));

    // Normalizing an override that collides with a default unbinds the default, not the override.
    Bindings colliding;
    colliding["next"] = "Ctrl+Shift+A";
    normalize(colliding);
    EXPECT_EQ(getBinding(&colliding, "next"), std::string("Ctrl+Shift+A"));
    EXPECT(getBinding(&colliding, "friend-activity").empty());

    return ottest::report("shortcuts_test");
}
