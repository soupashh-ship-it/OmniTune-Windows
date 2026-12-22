#!/usr/bin/env python3
"""Parity gate for the OmniTune native rewrite.

Validates the machine-readable contract in native/parity/ and, when a dump from a built binary is supplied,
compares the binary's own idea of defaults/shortcuts/locales against the v0.2.1 oracle.

Usage:
    python native/parity/check_parity.py
    python native/parity/check_parity.py --dump native/build/Release/parity-out \
        --fixture native/tests/fixtures/settings-v0.2.1.json

Exit codes: 0 all checks pass, 1 at least one check failed, 2 bad invocation.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

EXPECTED_V021_SETTINGS_KEYS = 128
# Intentional settings added in the native rewrite after v0.2.1; keep settings-v0.2.1.json as the historical oracle.
KNOWN_POST_V021_KEYS = {
    "catalogChosen",
    "cornerRadius",
    "crossfeed",
    "customThemeActive",
    "edgeLight",
    "lastfmEnabled",
    "lastfmUser",
    "listSort",
    "listenBrainzEnabled",
    "listenBrainzUser",
    "miniX",
    "miniY",
    "remoteWebPlayerEnabled",
    "seekWave",
    "speechDspTotalSavedMs",
    "sponsorBlockCategories",
    "tasteModel",
    "youtubeMaxCookieEnabled",
    "ytmHistoryEnabled",
    "ytmSyncEnabled",
}
EXPECTED_SETTINGS_KEYS = EXPECTED_V021_SETTINGS_KEYS + len(KNOWN_POST_V021_KEYS)
EXPECTED_SHORTCUTS = 56
EXPECTED_LANGUAGES = ["en", "tr", "de", "es", "fr", "pt", "ru", "uk", "id", "ja", "ko", "zh"]
REQUIRED_DEFAULTS = {
    "friend-activity": "Ctrl+Shift+A",
    "listen-together": "Ctrl+Shift+J",
    "next": "Ctrl+Right",
    "previous": "Ctrl+Left",
}

failures: list[str] = []
checks = 0


def check(condition: bool, message: str) -> None:
    global checks
    checks += 1
    if not condition:
        failures.append(message)


def load_json(path: Path):
    with path.open(encoding="utf-8-sig") as handle:
        return json.load(handle)


def check_specs(parity_dir: Path) -> None:
    cli = load_json(parity_dir / "cli.json")
    phases = [flag.get("phase") for flag in cli["app"]["flags"] if "phase" in flag]
    check(bool(cli["app"]["flags"]), "cli.json: no app flags declared")
    check(all(1 <= p <= 4 for p in phases), f"cli.json: phase outside 1..4: {phases}")
    check("--test-stream" in [f["flag"] for f in cli["app"]["flags"]], "cli.json: --test-stream missing")
    check(
        set(cli["setup"]["exitCodes"]) == {"0", "1", "87", "1602", "1618"},
        f"cli.json: unexpected setup exit codes {sorted(cli['setup']['exitCodes'])}",
    )

    test_map = load_json(parity_dir / "test-map.json")
    rows = test_map["rows"]
    check(len(rows) == 12, f"test-map.json: expected 12 rows, found {len(rows)}")
    check(all(1 <= row["phase"] <= 4 for row in rows), "test-map.json: phase outside 1..4")
    check(all(row.get("nativeCtest") for row in rows), "test-map.json: row without nativeCtest")
    check(
        test_map["count"] == len(rows) if "count" in test_map else True,
        f"test-map.json: count {test_map.get('count')} != len(rows) {len(rows)}",
    )


def check_dump(dump_dir: Path, fixture: Path | None) -> None:
    defaults_path = dump_dir / "settings-defaults.json"
    shortcuts_path = dump_dir / "shortcuts.json"
    locales_path = dump_dir / "locales.json"
    for path in (defaults_path, shortcuts_path, locales_path):
        if not path.exists():
            failures.append(f"dump: missing {path.name}")
            return

    defaults = load_json(defaults_path)
    check(
        len(defaults) == EXPECTED_SETTINGS_KEYS,
        f"settings: expected {EXPECTED_SETTINGS_KEYS} keys, got {len(defaults)}",
    )

    # Enums must stay integers on disk (v0.2.1 has no string enum converter).
    for key in ("repeat", "quality", "accentMode", "theme"):
        check(isinstance(defaults.get(key), int), f"settings: {key} must be an integer, got {type(defaults.get(key)).__name__}")

    check(isinstance(defaults.get("eqGains"), list) and len(defaults["eqGains"]) == 10, "settings: eqGains must be 10 numbers")
    check(defaults.get("miniMode") == "wide", "settings: miniMode default drifted")
    check(defaults.get("remotePort") == 48484, "settings: remotePort default drifted")
    check(defaults.get("lyricsSources") == "betterlyrics,apple,lrclib,spotify,kugou,-netease",
          "settings: lyricsSources default drifted")

    if fixture:
        check(fixture.is_file(), f"fixture: file not found: {fixture}")
        if fixture.is_file():
            real = load_json(fixture)
            missing = sorted(set(real) - set(defaults))
            extra = sorted(set(defaults) - set(real) - KNOWN_POST_V021_KEYS)
            check(not missing, f"fixture: native is missing keys present in real v0.2.1 data: {missing}")
            check(not extra, f"fixture: native adds unexpected keys absent from real v0.2.1 data: {extra}")

    actions = load_json(shortcuts_path)
    check(len(actions) == EXPECTED_SHORTCUTS, f"shortcuts: expected {EXPECTED_SHORTCUTS}, got {len(actions)}")
    ids = [action["id"] for action in actions]
    check(len(set(ids)) == len(ids), "shortcuts: duplicate action id")

    by_id = {action["id"]: action for action in actions}
    for action_id, expected in REQUIRED_DEFAULTS.items():
        check(action_id in by_id, f"shortcuts: missing action {action_id}")
        if action_id in by_id:
            check(
                by_id[action_id]["inAppDefault"] == expected,
                f"shortcuts: {action_id} default is {by_id[action_id]['inAppDefault']!r}, expected {expected!r}",
            )

    # Zero default collisions across in-app bindings.
    seen: dict[str, str] = {}
    for action in actions:
        binding = action["inAppDefault"]
        if not binding:
            continue
        check(binding not in seen, f"shortcuts: collision on {binding!r} between {seen.get(binding)} and {action['id']}")
        seen[binding] = action["id"]

    locales = load_json(locales_path)
    codes = [locale["code"] for locale in locales]
    check(codes == EXPECTED_LANGUAGES, f"locales: expected {EXPECTED_LANGUAGES}, got {codes}")
    virtual = [locale["code"] for locale in locales if "virtual" in locale.get("file", "")]
    check(virtual == ["tr"], f"locales: only 'tr' may be virtual, got {virtual}")


def main() -> int:
    parser = argparse.ArgumentParser(description="OmniTune native parity gate")
    parser.add_argument("--parity", type=Path, default=HERE, help="directory holding cli.json/test-map.json")
    parser.add_argument("--dump", type=Path, help="directory written by `OmniTune.exe --dump-parity`")
    parser.add_argument("--fixture", type=Path, help="real v0.2.1 settings.json to compare key sets with")
    args = parser.parse_args()

    if not args.parity.is_dir():
        print(f"bad invocation: {args.parity} is not a directory", file=sys.stderr)
        return 2

    if args.fixture and not args.fixture.is_file():
        print(f"bad invocation: fixture file {args.fixture} does not exist", file=sys.stderr)
        return 2

    check_specs(args.parity)
    if args.dump:
        if not args.dump.is_dir():
            print(f"bad invocation: {args.dump} is not a directory", file=sys.stderr)
            return 2
        check_dump(args.dump, args.fixture)
    else:
        print("note: no --dump given, binary output not compared")

    for failure in failures:
        print(f"FAIL {failure}")

    if failures:
        print(f"{len(failures)} failure(s) out of {checks} check(s)")
        return 1

    print(f"PASS {checks} parity checks")
    return 0


if __name__ == "__main__":
    sys.exit(main())
