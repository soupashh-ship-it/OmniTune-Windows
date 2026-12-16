Do these three tasks in order:

## Task 1: Create `docs/PASS_RUNNER.md`
Write the following exact content to `E:\GITHUB\Omnitune Windows\OmniTune\docs\PASS_RUNNER.md`:

```markdown
# OmniTune Pass 5–7 Batch Execution Protocol

## Roots
- **Reference tree (ST — strictly read-only):** `C:\Users\soupa\Downloads\Compressed\ShadeTube-main\ShadeTube-main`
- **Target tree (OT — modify here):** `E:\GITHUB\Omnitune Windows\OmniTune`
- **Build directory:** `E:\GITHUB\Omnitune Windows\OmniTune\native\build\Release`
- **Master spec & batch table:** `docs/pass4-screen-audit.md`

## Mandatory Execution Rules (Apply to Every Batch)
1. **Single-batch scope only:** Implement ONLY the requested batch ID from `docs/pass4-screen-audit.md` (`5.1`–`7.9`). Do not bleed into future batches or delete `paintShellChromeAndRoute` / `collectRouteControls` before Batch `7.9`.
2. **Full pre-read before editing:** `docs/pass4-screen-audit.md` only slice-read several large ST and OT files. Before writing code, read the **complete** relevant ST `.h`/`.cpp` files and OT target regions for this batch in full. Never approximate unread code.
3. **Batch 5.2+ compact breakpoint note:** When implementing `<600` DIP compact mode (`5.2` / `5.4`), update the main window's `960×600` minimum client width in `native/src/app/main.cpp:2673-2679` so compact layouts are actually reachable and testable.
4. **Hardened Pass 3–5 contracts (do NOT regress):**
   - `ot::ui::Acrylic::needsCapture` compares against un-inset `area_` and handles `gfx::Acrylic::kMarginDip` internally. Do not double-inset `kMarginDip`, do not draw duplicate `hairStrong` borders on top of `paintOverlaySurface`, and release `material_` / stop `invalidateAfter` once overlays or animations settle.
   - Verify every icon name against actual SVGs under `assets/icons/`.
   - Preserve `enqueueBatchAndPlay`, `queueItemFromFields` (including deduplicated `libraryHistory` album lookup), and the lock-free `std::atomic<bool>` `aiFilter` / `MusicBrainz` palette snapshots in `native/src/app/main.cpp`.
   - Keep `native/src/winshell/Tray.cpp` as the ONLY `TrackPopupMenu` site and keep zero `MessageBoxW` calls in app code.
   - Preserve all Pass 3 retained `ui::Window` / modal overlays (`ShellOverlays.cpp`) and every `[OT-ONLY-KEEP]` route, filter, and feature listed in `docs/pass4-screen-audit.md` (Energy Arc, standalone mini-player, BPM/Key/Snooze tools, local playlist editor, extended Search filters, More routes, etc.).
   - Never destroy a `Widget` synchronously inside its own event dispatch (`Window::forget` + `Window::deferDelete`).

## Required Verification & Built-In 5-Axis Review (Before Finishing)
1. **Deterministic tests:** Add focused geometry, focus, and input tests for the batch using a virtual frame clock (**zero wall-clock sleeps**; exit non-zero on failure). Keep all existing CTest suites passing.
2. **Five-axis self-review:** Audit your own batch diff across **Correctness, Readability & Simplicity, Architecture, Security, and Performance** (explicitly checking idle `invalidateAfter` wakeups, focus leaks/restoration, pointer capture/cancel resets, DPI scaling, and stale widget pointers). Fix all Critical and Required findings immediately and add regression tests for each fix.
3. **Final gates (re-run AFTER final edit):**
   - Clean Release build: `cmake --build "E:\GITHUB\Omnitune Windows\OmniTune\native\build\Release" --parallel` (exit 0)
   - Targeted CTest for affected suites: `ctest --test-dir "E:\GITHUB\Omnitune Windows\OmniTune\native\build\Release" --output-on-failure -R "<relevant_suites>"`
   - Full CTest (required at pass boundaries `5.6`, `6.4`, `7.9` — recommended whenever shared UI/shell code changes): `ctest --test-dir "E:\GITHUB\Omnitune Windows\OmniTune\native\build\Release" --output-on-failure`
   - Parity CLI: `OmniTune.exe --dump-parity <tempdir>` (exit 0, 56 shortcuts)

## Handoff Output Format
Report concisely:
1. Batch ID completed + files added/modified.
2. Key metrics/behaviors verified + any `[OT-ONLY-KEEP]` features preserved.
3. 5-axis self-review findings fixed.
4. Exact build, CTest, and `--dump-parity` results.
5. Any handoff notes for the next batch.
