# Gemini implementation prompt — premium OmniTune UI and smoothness pass

Copy this prompt into Gemini with the OmniTune repository available. This is a new visual-quality and performance-polish pass on the completed native UI parity work.

---

You are improving the real native Windows OmniTune application. Implement the changes in the existing C++20 / Win32 / Direct2D 1.1 / Direct3D 11 app. Do not stop after writing recommendations, a design plan, or mockups: inspect, implement, verify, capture, and document the improvements.

## Product goal

Make OmniTune feel polished, premium, calm, and immediately responsive while preserving its music-player identity, information density, and existing behavior. The user reports three main problems:

1. Much of the interface feels blocky and over-divided into hard rectangles.
2. The default palettes and built-in themes feel flat, with too little contrast between the background, surfaces, controls, and text.
3. Route changes, loading states, and other animations feel laggy or disconnected rather than seamless.

Improve the full native application: shared title bar, sidebar, player bar, all 24 routes, overlays, pop-ups, mini-player modes, settings, and every built-in/default theme. Treat the original WPF UI and existing captures as reference material, not a limit on refinement. Keep the app recognizably OmniTune and preserve every existing feature and route.

## Repository safety and current state

- Work in `E:\GITHUB\Omnitune Windows\OmniTune`, branch `native-cpp-rewrite`.
- Keep `main` at `cff3c65e62e3469ccb4c16171eebeceef2577a7e` and leave the .NET `src` and `tests` trees unchanged.
- Start by checking `git status`, branch, recent commits, and `git rev-parse main`. This worktree contains intentional modified and untracked files. Preserve them. Never reset, clean, stash, or overwrite unrelated changes.
- Read `native/docs/UI_PARITY_PLAN.md`, `native/docs/GEMINI_UI_PARITY_REMAINING_PROMPT.md`, and this prompt. Inspect the existing renderer, theme tokens, animation clock, route drawing, settings, and tests before choosing an implementation.
- The offline/local UI and animation parity pass is already complete. Its latest reported Release build, CTest (57/57), settings parity (84/84), `--perf`, and `--test-stream` results are recorded in the parity plan. These are previous results, not fresh measurements.
- The separate parity sign-off still has three external blockers: Spotify authorization, Genius HTTP 403, and physical Cast/Sonos/DLNA devices. Those blockers do not prevent this polish work. Do not spend this pass trying to bypass credentials, access controls, or device availability.
- Do not publish, push, merge, commit, shut down the machine, change accounts/devices/network configuration, or modify .NET code/tests.

## Inspect before changing things

1. Review the original references in `native/docs/screenshots/reference-wpf/`, the route and overlay captures in `native/docs/screenshots/checkpoint-7/`, the live provider captures in `native/docs/screenshots/checkpoint-8/`, and any newer captures or working-tree changes. Verify the actual file sets before relying on a path.
2. Run the current Release app with isolated data and inspect the same routes at 1440×900 and 960×600. Include empty, populated-fixture, active-playback, loading, hover, pressed, selected, disabled, dialog, and overlay states where applicable.
3. Inspect every built-in theme and the default dark/light appearance. Record the concrete visual and performance problems you observe, ranked by user impact. Avoid rewriting an area that already reads clearly unless the shared system requires a consistent fix.
4. Measure the current app before optimizing motion. `--perf` records startup/resource figures, but it is not by itself proof of animation frame pacing. Use available profiling or temporary instrumentation for UI frame time, input-to-feedback delay, repeated redraws, and the specific states that feel slow. Remove temporary instrumentation or keep only useful, low-overhead diagnostics.

## Visual direction

Create a coherent desktop music interface with depth and restraint. It should feel carefully crafted and tactile, not like a web dashboard, a stack of generic cards, or a blur-heavy glass template.

- Reduce the blocky feeling by removing unnecessary nested boxes, hard separators, and repeated full-outline borders. Use grouping, spacing, alignment, typography, and subtle surface changes to show hierarchy. Preserve dense track lists and useful controls; do not add oversized whitespace that makes a desktop player slower to scan.
- Establish a small shared visual system in the existing native architecture: canvas/background, base surface, raised surface, interactive surface, separator, focus ring, accent, and semantic status colors. Centralize corner radii, spacing steps, type hierarchy, border strengths, and elevation rules instead of scattering unrelated values through route painters.
- Give surfaces visible but restrained depth. Use small, purposeful luminance steps and selective highlights, gradients, or soft shadows where the Direct2D implementation can render them cheaply. Keep cards, sidebar, player bar, popovers, and dialogs on clear layers. Do not apply a shadow, gradient, glow, or rounded container to every element.
- Improve the default dark and light palettes and every supplied theme so text and controls separate clearly from their surfaces. Keep accent colors intentional and consistent. Check text and non-text contrast, selected/focused states, muted labels, disabled controls, slider tracks, and error/success states. Target WCAG AA contrast for readable text and clear non-text controls where applicable; do not “fix” contrast by making every color harsh or saturated.
- Use the existing fonts and embedded SVG icon library unless inspection finds a specific deficiency. Refine type sizes, weights, line spacing, and icon alignment as a system. Do not add large dependencies or replace the native renderer with a web stack.
- Make buttons, chips, toggles, sliders, tabs, rows, and text fields feel related without making them all identical pills. Keep hover, focus, selected, pressed, and disabled states distinct and legible. Preserve keyboard navigation and visible focus.
- Preserve artwork as the visual anchor. Improve clipping, spacing, and surrounding surfaces without obscuring or distorting album art.
- Keep all theme choices, Theme Studio edits, and saved settings functional. A palette change must not regress custom theme persistence or route-specific states.

## Motion and loading quality

Make motion feel direct, continuous, and light. Animation must clarify state changes; it must not make the application appear to wait.

- Audit and unify durations/easing for route transitions, cover flights, overlays, player state changes, hover/press feedback, menus, queue changes, sliders, and loading placeholders. Reuse the existing frame clock and motion settings where practical rather than creating competing timers.
- Preserve the established directional route transitions, cover flights, karaoke/backdrop motion, and Reduce Motion support unless profiling or review finds a concrete defect. Refine timing and easing only after observing the current behavior. Prefer short, controlled easing with no distracting overshoot or bounce.
- Give every control immediate press/focus feedback. Keep transitions continuous across navigation and overlay open/close. Avoid animation that shifts surrounding layout, delays click handling, or hides the current state.
- Improve loading states: show stable, low-noise skeletons or progress feedback immediately; reveal partial results as they arrive; avoid flashing, jitter, large opacity pulses, unnecessary stagger, and indefinite decorative motion. Keep existing timeouts, retries, cancellation, and progressive result behavior intact.
- Separate actual latency from visual motion. Do not use a longer animation to disguise slow data. Find and fix UI-thread blocking, synchronous waits, repeated expensive text layouts, uncached image/effect creation, excessive full-window invalidations, or other concrete bottlenecks if they cause the observed lag.
- Drive motion from elapsed time rather than assuming a fixed timer tick. Coalesce redraws and invalidate only while a state is changing. The app should not continuously repaint at idle. Avoid expensive full-window blur or per-frame bitmap/resource recreation.
- Treat Reduce Motion as a real preference: suppress nonessential travel, shimmer, pulses, and repeated movement while keeping immediate and understandable state feedback.
- Measure before and after on the same machine and window size. Report observed frame-time/input-latency results honestly; do not claim 60 FPS or “zero lag” without evidence. Keep startup and memory usage within the recorded baseline unless a measured improvement justifies a change.

## Implementation plan

1. Create a short baseline issue list from the actual app, grouped into shared design-system issues, route-specific issues, theme/contrast issues, and performance/motion issues.
2. Fix shared tokens and common surfaces first, then apply them consistently across all routes and overlays. Avoid a Home-only makeover that leaves the rest of the app visually inconsistent.
3. Profile and fix the concrete causes of animation/loading lag. Keep provider work asynchronous and preserve cancellation, deadlines, retries, and current user-visible behavior.
4. Iterate with before/after captures from the same executable, window size, data fixture, and theme. Inspect the rendered images rather than treating a successful build as visual approval.
5. Keep screenshots and fixtures isolated from the user’s normal account data. Do not include private account information, tokens, or cookies in captures.
6. Update `native/docs/UI_PARITY_PLAN.md` with this separate polish pass, the design-system decisions, screen/theme coverage, measurable performance results, screenshots, commands, and any remaining concrete defects. Do not rewrite historical checkpoint records as if they were current results.

## Verification and acceptance

After source changes:

- Build Release and run focused UI/rendering tests plus full CTest.
- Run the 84-check settings parity tool, `--perf`, and `--test-stream` where available. Compare with the recorded baseline and state which values were newly measured.
- Run `git diff --check`; confirm `git diff --quiet cff3c65 -- src tests` still passes and `main` remains at the required commit.
- Inspect screenshots at 1440×900 and 960×600 across every route/overlay and every built-in/default theme. Check text clipping, focus visibility, hit targets, and controls with long labels and loaded/empty states.
- Test route motion, hover/press response, overlays, loading/result transitions, active playback, and Reduce Motion at runtime. Do not infer animation quality from static screenshots alone.
- Preserve the current working-tree changes and report exact commands, fresh results, screenshot paths, measurable improvements, and any limitations.

The pass is complete when the interface has a consistent visual hierarchy and layered default themes, the blocky/over-boxed appearance is visibly reduced without sacrificing music-list density, controls and text remain clearly legible in every theme, motion feels responsive without creating idle work or delayed interaction, loading states feel stable and progressive, and all existing native features continue to work. If a screen still looks or feels rough, fix it before handing off; do not stop at a proposal.
