# Touch controls — reference for the shipped behavior

Status: **shipped** (implemented 2026-09-24; compiles for both flavors; the 41 host unit tests
pass; refined through October 2026). This document is the current reference for what Phobos's
touch controls do. The design history, the 24-finding table from the overhaul and the session
records are in git history (this file's previous versions and `docs/handoff.md`).

It covers implementation-plan tasks 13a (per-core layouts), 15a (pause-menu quick actions), 16
(resize/reposition) and 31 (PS1 authentic shapes), plus the input-mapping gaps found while
mapping every core's controls. References consulted, read-only: the owner's
[mupen64plus-ae-turnip](https://github.com/pwnedbygary/mupen64plus-ae-turnip) touch controller
and [Argosy Launcher](https://github.com/rommapp/argosy-launcher). No code was copied from
either; every borrowed behavior was re-implemented from a written description.

## Where the code lives

All under `android/app/src/main/java/com/phobos/emulator/`:

| File | Responsibility |
|---|---|
| `ui/touch/TouchModel.kt` | Pure data: anchors/placements, elements (D-pad, analog stick, button cluster), buttons (bits and/or keyboard key, shape, glyph, accent, action, toggle), per-element overrides + codec, global `TouchPrefs`, palette. |
| `ui/touch/TouchLayouts.kt` | `TouchFamily` (systems sharing one layout/customization) and the default layout of every family. |
| `ui/touch/TouchPlacement.kt` | Resolves default placements + user overrides to screen positions; avoids display cutouts; clamps on screen. |
| `ui/touch/TouchEngine.kt` | Pure-Kotlin multi-touch state machine: per-pointer capture, sliding, between-buttons double press, 8-way D-pad with hysteresis, fixed/floating sticks, toggles, actions, background tap. Unit-testable (no Android types). |
| `ui/touch/TouchRenderer.kt` | `TouchPainter`: glass material (shadow, gradient body, lit rim, gloss), pressed accent fill + glow, vector glyphs (PlayStation symbols, arrows, menu, fast-forward, keyboard), cached text layouts and D-pad paths. |
| `ui/touch/TouchControlsOverlay.kt` | Compose overlay: one pointer handler for the whole screen, one Canvas redrawn per gesture event without recomposition; forwards diffs to `GameInputState` / `PhobosCore.setKeyboardKey`; rate-limited haptics. |
| `ui/touch/TouchLayoutEditor.kt` | Editor: drag to move, pinch or −/+ to resize, hide/show (hidden controls drawn as ghosts), reset one/all, snap-to-8dp grid, cancel/save; per orientation. |
| `ui/TouchSettingsScreen.kt` | Settings → Inputs → Touch Controls (all `TouchPrefs`, per-family "customize layout", reset all) and the Settings-side editor screen over a stand-in game picture. |
| `input/InputBindings.kt` | Parsed controller mappings (`k:`/`a:` bindings) and `mapKeyCodeToBit`. |
| `input/GameInputState.kt` | Shared input state, `setTouchStick`, `onPhysicalInput` for auto-hide. |
| `input/Hotkeys.kt` | Hotkey action ids plus shared combo matching; the emulator screen's key path and hat path use one dispatcher. |

Native (`android/app/src/main/cpp/PhobosRunner.cpp`), input only — no emulation change:

- `resolveButtonBit()`: Atari 2600 Reset→Start, Left/Right Difficulty→L1/R1, TV Type→L2;
  Master System Pause→Start; Neo Geo Pocket Option→Start.
- The on-screen keyboard state (`keyboardKeysPressed`/`keyboardMutex`, an atomic count) serves
  the ZX Spectrum plus MSX/MSX2/ColecoVision: held keys OR with the button's bit mapping for
  those systems (ZX keeps keyboard-only sourcing); cleared on unload.

## Input rules (TouchEngine)

- A finger that lands on the D-pad or a stick keeps it until lifted (it may leave the
  element's area); a stick takes only one finger. Fingers on buttons may slide to other
  buttons when sliding is on; sliding off every button releases. A pressed button stays
  pressed 8% past its edge so a resting thumb does not chatter into the neighbouring
  pair, and sliding never newly presses an action button (menu, fast-forward, keyboard).
- A gesture the system takes over (for example a navigation swipe) is cancelled: no
  tap, menu or auto-hold effect.
- Each control's touch area (`touchAreas` in `TouchEngine.kt`), and the ZX Spectrum and MSX
  keyboards while the game runs, are excluded from Android's edge gestures. With gesture
  navigation, a swipe that starts at the left or right edge and moves inward otherwise brings
  the system bars in over the game in immersive mode; a swipe from an edge where there's no
  control still brings them in.
- Hit priority on finger down: direct button hit → between-buttons corridor (clusters
  with `multiHit`, neighbours only) → D-pad → fixed stick → near-miss button (18% slop,
  and never less than 24 dp from the center on each axis, i.e. a 48 dp target) →
  floating-stick zone (1.8× radius) → background. The nearest button wins where padded
  targets overlap, so small keys (ColecoVision keypad, Neo Geo combos) stay reachable
  without stealing touches from their neighbours.
- D-pad: 18% center dead zone; 8-way diagonal zone width 20°–70° (`dpadDiagonal`
  0..1, 0.5 = eight equal sectors on first touch); 4° hysteresis toward the held
  direction; 4-way mode.
- Sticks: full deflection at 80% of the radius (× sensitivity), optional radial dead
  zone (default 0, because cores apply their own, e.g. N64 7/85 axial dead zone and
  octagonal gate in `ares/n64/controller/gamepad/gamepad.cpp`). Screen-down positive,
  matching the physical-axis path. Fixed or floating origin.
- Toggle buttons latch on press. Actions: fast-forward and keyboard fire on press; menu
  fires on release over the button.
- A quick tap on empty space (≤350 ms, ≤12 dp travel, outside every control's bounds) is
  reported as a background tap. A tap that misses the buttons inside a cluster is not.
- The pause menu is opened by the on-screen menu button. When no menu button is on screen
  (touch controls off, or the button turned off in Touch settings or hidden in the layout
  editor), a tap on the game shows a Menu button at the top center for 3 seconds and only
  that button opens the menu, so a thumb brushing the screen next to the D-pad can't
  (2026-09-30). With touch controls hidden for a controller, the first tap brings them back.
- The stick thumb graphic shows the output: it reaches its travel limit exactly at full
  deflection. Idle fade starts only after the last finger lifts.
- Editor: a tap only selects; dragging starts past the system touch slop.
- Auto-hold (off by default): releasing a single ordinary button held ≥800 ms latches it
  (double-click haptic); tapping it again unlatches. D-pad, sticks, toggles and action
  buttons never latch. Auto-hold latches clear when the layout changes (rotation,
  settings) or the overlay goes away (pause, editor, hidden for a controller, leaving
  the game); toggle latches survive a relayout.
- The performance monitor shares touches with what is under it: a finger that lands on a
  control goes to the control; only a finger on the monitor's free part drags it, and the
  monitor keeps to the space above an open ZX Spectrum or MSX keyboard (2026-10-01).

## Features and defaults (`TouchPrefs`)

| Setting | Default | Notes |
|---|---|---|
| Landscape / portrait opacity | 0.8 / 1.0 | Separate because portrait controls sit below the picture. |
| Control size | 1.0 | Global; per-element scale 0.5–2.0 in the editor. |
| Haptics | Light | Off / Light / Medium / Strong map to predefined TICK / CLICK / HEAVY_CLICK effects, rate-limited to one per 25 ms; also on D-pad direction changes. |
| Slide between buttons | On | Across clusters, not only within one. |
| Auto-hold | Off | Long-press latch. |
| Swap hands | Off | Mirrors element positions left↔right (whole groups move; button order inside a group is kept). The editor stores unmirrored positions. |
| Idle fade | Off | Dims to 25% after 5 s without a new touch; any touch restores. |
| D-pad | 8-way, diagonal 0.5 | Angle sectors with 4° hysteresis; 4-way mode available. |
| Sticks | Fixed, dead zone 0, sensitivity 1.0 | Floating mode recenters under the finger. No extra dead zone by default because cores apply their own. |
| Hide with controller | On | Hides on the first physical controller input, not on connect, so handhelds with built-in pads keep touch until the pad is actually used. |
| Menu / fast-forward buttons | On / Off | On-screen buttons; the menu fires on release. |

## Layout model and persistence

- Default position = anchor point + (dx, dy) dp; offsets scale with the global control
  size so larger controls move away from the edges together.
- User override per element: normalized center (fraction of overlay width/height),
  element scale (0.5–2.0) and hidden flag. Stored per family and orientation as
  `id|fx|fy|scale|hidden;…` (`TouchLayoutCodec`), DataStore key
  `touch_layout_<familyKey>_<land|port>`; global preferences use `touch_*` keys
  (`SettingsStore.updateTouchPrefs`, a read-modify-write in one DataStore transaction).
- Default positions stay inside the display-cutout insets; every element, including
  custom positions, is clamped on screen.
- Editors: pause menu → Touch Controls → Edit layout (over the paused game), or
  Settings → Inputs → Touch Controls → a system (over a stand-in picture, in the
  current orientation).

## Bit mapping used by the layouts

Derived from `resolveButtonBit()` (virtual bits in `PhobosCore.Input`):

| Family | Touch button → virtual bit |
|---|---|
| N64 | A→A, B→B, Z→L2, L→L1, R→R1, Start→START, C-Up/Down/Left/Right→RS_UP/DOWN/LEFT/RIGHT, stick→left axes (octagonal gate drawn) |
| PlayStation | Cross→A, Circle→B, Square→X, Triangle→Y, L1/L2/R1/R2, Select, Start; sticks (when DualShock analog mode is on; hidden by default in portrait), L3/R3 (hidden by default) |
| Super Famicom | A, B, X, Y, L→L1, R→R1, Select, Start (SFC colors) |
| Famicom | B, A, Select, Start |
| Game Boy / Color, GBA | B, A, Select, Start (+ L/R on GBA) |
| Mega Drive / Mega CD | A→A, B→B, C→R1, X→X, Y→Y, Z→R2, Start, Mode→SELECT (hidden) — six-button Fighting Pad is what the bridge connects |
| Master System | 1→A, 2→B, Pause→START |
| SG-1000 | 1→A, 2→B |
| Game Gear | 1→A, 2→B, Start |
| PC Engine / CD / SuperGrafx | II→B, I→A, Select, Run→START |
| Neo Geo / CD | A→X, B→Y, C→A, D→B; combos AB→R1, CD→R2, BC→L1, ABC→L2, BCD→R3 (hidden) |
| Neo Geo Pocket | A, B, Option→START |
| WonderSwan | horizontal: X pad = D-pad, B, A, Y1..Y4→L1/R1/X/Y, Start; vertical: D-pad (Y pad), X1..X4→X/Y/B/A, Start |
| Atari 2600 | joystick, Fire→A, Reset→START, Select→SELECT; L/R difficulty→L1/R1 and TV→L2 (hidden) |
| ColecoVision | fire L→L1, R→R1 (as the hardware map), keypad keys via the keyboard path |
| MSX / MSX2 | joystick, A, B, SPACE / RETURN keys, F1–F5/ESC (hidden) |
| ZX Spectrum | Kempston joystick, Fire→A, ENTER / SPACE keys, keyboard toggle |

## Verification

Host unit tests (41 at the overhaul, plus the tests added since) in
`android/app/src/test/java/com/phobos/emulator/ui/touch/` — `TouchEngineTest` (D-pad sectors,
hysteresis and 4-way mode; stick math; press, slide, corridor double press, D-pad capture,
multi-touch, background tap, toggle, menu action, stick release, floating stick, `releaseAll`;
auto-hold latch, short press and default-off; minimum touch target; cancelled gestures; sliding
never pressing an action button; the edge-gesture exclusions), `TouchLayoutCodecTest` (round
trip and malformed input) and `TouchLayoutsTest` (unique ids, family mapping, PS1 bits, and no
overlapping elements and everything on screen at 740×360, 851×393, 915×412, 972×437 and
1280×800 dp plus the portrait transposes, for every family). Run with
`./gradlew :app:testModernDebugUnitTest` (CI runs both flavors' unit tests on every pull
request).

Checked on the RP6, dated: the layout editor and the pause menu's way into it, and the
quick-action row (save, load, screenshot, reset, slot delete) — 2026-09-28; the accidental-menu
guard — 2026-09-30; the performance monitor sharing touches — 2026-10-01; the edge-gesture
exclusions with gesture navigation — 2026-10-03. The full device checklist from the overhaul
(PS1 face-button labels against in-game prompts, floating stick, auto-hold, swap hands, idle
fade, per-family passes, the ColecoVision keypad and MSX SPACE paths, the N64 screenshot path)
was never recorded as a complete on-device pass; treat any individual item as unverified until
checked.
