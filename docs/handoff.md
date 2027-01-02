# Phobos handoff — current state

**Reconciled 2027-01-01 against master `812fde1c6` (PR #393 merged: PSP Core Tests CI fix `1a9bde565` + v2.5.0 docs `84ba16bf3`; v2.5.0 tagged at `407f73830`) plus branch `feat/n64-controller-pak-auto` (N64 Player 1 Controller Pak Auto mode, pending commit after review; RP6-validated at versionCode 216450) plus branch `feat/ps1-gpu-vulkan` at
`99c8e8b00` and branch `feat/global-low-latency-present` (Global Low-Latency Phase 1 committed
at `2b18540a1` / `78831fbc2`, RP6-validated at `versionCode 216421`; Milestone A polish/fixes
and Stage 1 Mario Tennis 4× RP6 profiling committed at `d45559d71` / `2327fb472`, RP6-validated
at `versionCode 216423`; Global Low-Latency Phase 2 shared Android Vulkan blit presenter
committed at `f04b48db4`, RP6-validated at `versionCode 216425`; N64 4× optimization pass
committed at `ee332a831` (base `240b12c12`), RP6-validated at `versionCode 216426` and
post-commit `versionCode 216428`; PS1 Vulkan Wave 1 baseline `216428` (`ee332a831` + docs
`940d723ce`) vs Wave 1 `216429` (`2.4.0-718-g940d723ce`, pre-M1 run), M1/m1/m3 fixes committed at
`61bd2325f`; PS1 Vulkan Wave 2/2b committed at `76d2b5917`, RP6-validated at
`versionCode 216430`; `AGENTS.md` orchestrator rules committed separately at `801d61c7f`, with low-quota/lead-dispatch updates at `f56aa2069` / `dcd738ead`; N64 TMEM OpUndef fix + opt-in RSP Overclock (1x–4x) committed at `40440157f`, RP6-validated at `versionCode 216433`; N64 bounded save-import fix (*Mischief Makers* menu-selection freeze) committed at `c05aa32b3`, RP6-validated at `versionCode 216434`; N64 opt-in Clamp RDP Scissor to VI (*F-Zero ZX Overdrive* race-start/attract deadlock fix) committed at `2b0e5740f` (base `c05aa32b3`), RP6-validated at `versionCode 216435`; N64 VI interlaced even-coincidence fix (*Junkrunner 64* `cfg_pending == 0`) committed at `e73bda3e4` (PR #391, merged to `master` at `2c26781ab`), RP6-validated at `versionCode 216436`; PS1 Windows desktop build fix committed at `0a792bfdf` + `0f5789219` (PR #392, merged to master at `407f73830`, tagged `v2.5.0`)).** This file carries the current active state and recent milestones only. The full September–December 2026
chronology lives in git history: this file's previous versions (the 13,330-line journal through
2026-12-06), the deleted `docs/implementation-history.md` (the September 2026 task archive) and
the deleted `docs/HANDOFF.md` (the December 2026 N64 4x interim notes). `git log --follow`
recovers any of them.

## Resume with another LLM — start here

Repository: https://github.com/pwnedbygary/phobos, branch `master`. Verify the checkout, tools
and device access rather than assuming this environment. Read in order:

1. Root `AGENTS.md` — the rules for every agent (documentation hygiene, the review gate).
2. [Development process](development-process.md) — the per-change gate: independent
   clean-context review before every authored commit, explicit file staging, verified
   test/build evidence, no push without authorization.
3. [Implementation plan](implementation-plan.md) — the authoritative current roadmap and task
   dispositions.
4. [Performance audit](performance-audit.md) — the measurement methodology, the accuracy-vs-speed
   defaults, and the open performance items.

Standing notes:

- The PSP core's PGD/NPDRM code is open to agents (the owner's decision, 2026-10-15):
  `ares/psp/kernel/pgd.cpp`, `pgd.hpp`, io.cpp's sceNpDrm functions, their PGD ioctls and the
  EDATA path are written and maintained by agents like the rest of the core.
- Do not resume the cancelled tasks (Task #2, release APK update safety; Task #4, audio
  drain-buffer reuse) without new authorization.
- Preserve saves; do not assume APK update compatibility; do not uninstall or clear app data to
  run a comparison.
- Phobos's own code is GPL-3.0-or-later (the firmware ares ships stays outside the GPL, so no
  GPL core from elsewhere — PPSSPP, Flycast, Mednafen — has landed; those routes are parked).

## What Phobos is today (master, December 2026)

- **35 systems** in the table (`android/app/src/main/cpp/PhobosJNI.cpp`): N64 (with 64DD),
  PlayStation, PlayStation Portable, Super Famicom/Famicom, Game Boy/Color/Advance, Super Game
  Boy, Mega Drive (with Mega CD, Mega 32X, Mega CD 32X, Game Gear), SG-1000, Master System,
  ColecoVision, Atari 2600, ZX Spectrum 48K/128K, MSX/MSX2, PC Engine (with CD, SuperGrafx,
  LaserActive's Mega LD and PC Engine LD), Neo Geo (with CD), Neo Geo Pocket/Color, WonderSwan/
  Color, Pocket Challenge V2 and Arcade (Aleck64, SG-1000A). README.md has the per-system status;
  `docs/psp-core.md`, `docs/psp-compatibility.md` and `docs/neo-geo-compatibility.md` are the
  per-system deep records.
- **N64:** JIT CPU + RSP and the Vulkan/parallel-RDP renderer. **4x internal upscaling holds
  ~60 FPS across a 16-title litany on the RP6** (December 2026: the PR #379 series, then the
  sync-subsystem revert `39344900c` that restored accurate 4x rendering, the TMEM index fix
  #381, HUD fixes #380, and the audio-crackle/overclock alignment `121a59585`). Upscaling and
  the safe experimental settings apply **live** to a running game (#379, #375). Asynchronous RDP
  and the busy-wait pacing stay opt-in (default off).
- **PSP (experimental since v2.0.0, 2026-10-11):** Phobos's own core — an HLE-emulated kernel,
  the exact software renderer (the default), and the Vulkan renderer (the app's single "Vulkan"
  choice is the fast mode since the 2026-11-06 consolidation; the accurate mode remains the
  tests' reference). ISO/CSO/ZSO/DAX/JSO/CHD read in place, PBP/ELF homebrew, the memory stick,
  the system's dialogs, ATRAC3/MP3/H.264 through an FFmpeg the build makes itself. December
  2026 performance passes (#367, #368, #369, #374, #378) and live graphics settings (#375).
  197 of 266 retail games reach a menu or gameplay in the headless library run
  ([compatibility report](psp-compatibility.md)).
- **UI:** Cartouche is the sole launcher UI (2026-11-27): 3D console and media shelves, system
  pages (Carousel/Grid/Shelf/Tower), the settings hub, style effects trimmed to None/Retrowave/
  Pixel art/XMB waves, 13 themes (Phobos the default), animated backdrops, screensaver, intro,
  box art from libretro's thumbnail server, game records, Continue Playing and Favorites rows.
  The stray Cartouche plinth-shadow dot above platform titles was removed (2026-12-23). The
  performance HUD reports the live renderer resolution and real metrics.
- **Input:** the full hotkey system (Android and desktop: combos, up to three bindings per
  action, per-console and per-game levels), the touch-controls overhaul (per-family layouts,
  multi-touch engine, layout editor), and frontend launch support (ES-DE, Daijisho, Argosy —
  [frontends.md](frontends.md)).
- **Desktop:** a Linux AppImage, a universal macOS app and a Windows `Phobos.exe` running the
  same cores (SDL 3), packaged by CI for every pull request and on `master`.
- **CI:** Android Build (both flavors' release APKs and the modern flavor's JVM unit tests —
  legacy and modern share Kotlin sources; GlassContrastTest is ~23× faster, with new
  EmulationSettingsTest and GameUiLogicTest coverage), Desktop Build (three platforms plus
  `ctest`), PSP Core Tests, PSP Shaders (glslang 16.6.0 pinned), and the N64 rasterizer, NGCD,
  RSP NEON and GE-profile workflows. A nightly pre-release publishes on every push to `master`;
  tagged releases carry the desktop packages; the app updates itself from GitHub (Settings → About).

## Track 4a: Android unbuffered input, off-path touch haptics, dual-motor rumble and analog fallback (2026-12-25, branch `feat/ps1-gpu-vulkan`)

Base `14a1a82f6ef0d8979c316398360cefd591f3d8b0`; committed as
`6035eb57d97febb07c4718c39ab875f95988125e`, device-validated on the RP6 in builds
`216409`–`216411`.

- **Unbuffered input dispatch (`input/UnbufferedInputDispatch.kt`, `MainActivity.kt`):** API 30+
  requests `View.requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_JOYSTICK or
  SOURCE_CLASS_POINTER or SOURCE_CLASS_BUTTON)` (`0x13`, class bits only; never full constants
  such as `SOURCE_GAMEPAD` `0x401`) while the emulator screen is visible, resumed and focused;
  it clears with `SOURCE_CLASS_NONE` when the screen leaves, the activity pauses or is
  destroyed. API 26–29 requests unbuffered dispatch per `ACTION_DOWN`/`ACTION_MOVE` touch event
  (touch-source pointer events only) through `MainActivity.dispatchTouchEvent`. Pure
  `Controller` and `isTouchSource` helpers are JVM-tested.
- **Off-path touch haptics (`TouchControlsOverlay.kt`):** `sink.publish(engine)` →
  `GameInputState` → JNI stays synchronous and first in the pointer loop; press/hold haptic
  triggers now coalesce onto a dedicated `HandlerThread` (rate-limited on the pointer thread,
  vibrator binder IPC on the background thread) and shut down with the overlay, removing
  synchronous binder IPC from touch input latency.
- **Dual-motor sustained rumble (`PhobosRunner.cpp`, `PhobosJNI.cpp`, `PhobosCore.kt`,
  `input/RumbleController.kt`, `input/RumbleOutput.kt`, `MainViewModel.kt`):** native packs
  DualShock/Rumble Pak motors into one atomic `u32` (`strong << 16 | weak`, each 0..65535)
  exposed by `getRumbleMotors()`; `getRumbleState()` remains compatible (`packed != 0`), and the
  word clears on pause/reset/unload. Kotlin polls at ~60 Hz while a rumble-capable game runs,
  computes 75% strong / 25% weak single-motor amplitude (clamped 1..255 when nonzero), and drives
  a sustained `createWaveform(..., repeat = 0)` effect (no 0.7 s decaying cut-off) with
  significant-change restarts and immediate cancel on zero/pause/exit. API 31+ routes to a
  connected gamepad's `VibratorManager` motors when present (two motors: strong/weak; one:
  combined), otherwise falling back to the handheld/device vibrator. PS1 rumble is no longer
  gated on `ps1AnalogMode` (DualShock hardware supports rumble in digital mode once configured);
  N64 still gates on Rumble Pak. (This tree has no separate `rumbleEnabled` preference; the
  existing touch-haptics setting is unchanged.)
- **Analog trigger and right-stick fallback (`GameInputState.kt`):** when L2/R2 has no explicit
  `a:` axis binding, `max(AXIS_LTRIGGER, AXIS_BRAKE)` / `max(AXIS_RTRIGGER, AXIS_GAS)` drive
  L2/R2 with 0.35 press / 0.25 release hysteresis, OR'd safely with physical key L2/R2 bits
  (dual-reporting pads don't chatter; `setButton` preserves fallback-held bits and
  `releaseAllButtons` clears both). Right-stick Z/RZ bindings fall back to RX/RY when the device
  reports no Z/RZ motion range. Removed the pre-existing per-event vararg `maxOf` `FloatArray`
  allocation; `GameInputStateTest` checks the quiet ThreadMXBean allocation window.
- **R2 review fixes:** analog L2/R2 fallback respects `consumedHotkeyKeys` (clears a held
  fallback bit when its keycode is consumed as a hotkey modifier and re-presses cleanly when
  released); axis-bound digital buttons resolve Z/RZ→RX/RY too (N64 C-buttons on RX/RY pads);
  API 26–29 requests guard `view.isAttachedToWindow` and `MainActivity` tracks an explicit
  resumed flag; dual-motor output restarts only the motor whose amplitude changed;
  `VibratorManager` discovery is inside the try/catch guard and the refresh countdown resets on
  disable for immediate hotplug pickup on resume; `TouchHaptics` has a closed guard for
  `hold`/`close`; unused `lastRumbleOnTime` removed and `EventAxes` device cache cleared on reset.
- **Verification:** full desktop build `cmake --build build/linux-x64 -j4` (13 R2 steps, all
  binaries relinked after latest C++ edit); `ctest --test-dir build/linux-x64 --output-on-failure`
  13 tests (12 passed + `sgb-owner-files` skipped); `phobos-desktop-tests` 220/220;
  `ps1-controller` 95/95; `ps1-runahead` 238/238 Software and Vulkan; `ps1-recompiler` 162/162;
  `ps1-gpu` 5,310/5,310 Software and 6,695/6,695 Vulkan, 0 failed. Android JVM (both flavors):
  114 suites / 882 tests / 0 failures / 0 errors / 0 skipped each (`UnbufferedInputDispatchTest`,
  `RumbleControllerTest`, extended `GameInputStateTest`). `:app:assembleModernRelease`:
  `app-modern-release.apk` 41,533,481 bytes, SHA-256
  `a1258d5f44cd6abb4d4eb9723b86a36cde7709a88ebd5f613cee8d9f3efaa7d5`, versionCode `216408`,
  versionName `2.4.0-697-g14a1a82f6`, embedded `lib/arm64-v8a/libphobos_android.so` 21,659,360
  bytes, SHA-256 `92e7326ff3826468be40fd0fc1d71a24e226a90071af7b05329764ff0cc2b058`, GNU Build ID
  `5ed07d7e4b7c0c66b653b84f1ffba3c19a95e4c0`; no Gradle/Kotlin daemon left.
- **Limits:** host tests alone cannot prove vibrator motor routing or subjective sustained-rumble/
  trigger feel; Track 4a's commit `6035eb57d` shipped and was device-validated on the RP6 in
  `216409`–`216411`.

## Track 5 + 5b: hardware triangle and color-attachment Vulkan PS1 renderer / RP6 `216410`→`216411` validation (2026-12-25..26, branch `feat/ps1-gpu-vulkan`)

Base `6035eb57d97febb07c4718c39ab875f95988125e`, committed as `80568b77a` (`versionCode 216410`);
Track 5b fixes the two RP6-216410 defects in commit
`a75a4f1f9c448c100e1db0bab7a7129e2d57d3d3` (`versionCode 216411`) and is RP6-validated at that
build. Defaults remain **Software (exact) / 1x** (optional Vulkan stays opt-in).

- **Hardware draw path (`ares/ps1/gpu/vulkan.cpp`, `shaders/*`):** `Software (exact)` is untouched
  and remains the 63/63 software-golden reference backend. Vulkan draw batches bypass
  `render.execute()`, CPU spans, span buffers and per-pixel cache-tag loops, using batched
  vertex-buffer `VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST` draws with packed per-vertex state and
  scissor clipping. Shaders are `draw.vert`/`draw.frag` plus the `-DPS1_DUAL_SOURCE` variant,
  `resolve`, `unpack` (vertex/fragment and compute), `stencil`, `scan` and `present`: **14
  SPIR-V modules**, glslang 16.7.0 and `spirv-val` Vulkan 1.0 clean.
- **Single-target Nx rendering (Track 5b):** the earlier 2x–4x dual-rendering (`canonicalImage`
  1x mirror + `fbDrawHi` Nx target, two draws per primitive) is removed. There is now **one colour
  target** `vramColorImage` (`RGBA8_UNORM`, `1024*N x 512*N`, exact `c5/31` RGB and mask bit in
  alpha) and one stencil target, with `vramRawImage` (`R16_UINT`, `1024x512`) authoritative for
  texture/CLUT sampling, 24bpp FMV, GP0 C0h readback, save states and Software switches. The Nx
  fragment shader evaluates the exact canonical 12-bit PS1 colour/UV planes at the 1x pixel and
  adds a subpixel interpolation term; coverage is the exact PS1 scanline rule at 1x and at Nx
  subpixel (0,0), with true N-times triangle edges at the other subpixels (raw triangle vertices
  added as vertex attributes). The resolve pass samples subpixel (0,0) of each Nx block, so
  canonical 1x VRAM, save-state wire bytes and GPU-only outputs stay byte-exact to Software at
  2x/3x/4x while draws and render passes at Nx match the 1x counts instead of doubling. The mixed
  host benchmark now uses **6 render passes/frame at 1x/2x/4x** (was 8 at 2x/4x).
- **Defect #1 root cause (RP6 216410 2x/4x black holes):** `runPass()` packed push-key state as
  `(scale << 8) | (hiTarget ? 2 : 0) | (filter & 3)`. The hi-target bit (value 2) collided with
  `passFilter` bit 1, so at N>1 a single-pass hi draw (`filter=0`) immediately after a two-pass
  draw's passB (`filter=2`) reused the stale push constant `passFilter=2`; the fragment shader
  then discarded every non-STP texel, removing whole textured primitives as shifting black holes
  identical at 2x/4x. Track 5b removes the hi-target bit (single target) and keys only
  `(scale << 8) | filter`; the single-target redesign also removes the canonical/hi split-state
  class entirely. New regression tests: exact subpixel-(0,0) resolve vs canonical VRAM for feature
  scenarios at 2x/3x/4x, draw/pass-count equality with 1x, a focused two-pass→single-pass stale
  filter test, and a deterministic mixed rect/mask/semi/RTT fuzz batch.
- **Defect #2 root cause (RP6 216410 +3.65 ms/frame CPU overhead):** with only 2–6% Adreno 740 GPU
  utilisation, every metric carried the same additive cost (paced `avgRunUs` 11.83 vs 8.15 ms,
  uncapped FF 7.42 vs 3.81 ms / 136 vs 266 FPS, input latency +3.73 ms) while all instrumented
  waits totaled ~0.26 ms/frame. The old path submitted every frame twice — the renderer worker
  woke on `renderer.synchronize()` to record+`vkQueueSubmit` the draw batch, then the presenting
  thread recorded+submitted+`vkQueuePresentKHR`ed a present pass — and presented on every emulated
  field even when the 30 fps game had drawn no new content (duplicate presents at 60 Hz / 136 FPS
  vs ~30/70 submits/s). Track 5b records the pending draw batch and present pass into **one command
  buffer and one queue submission** on the presenting thread after a lightweight
  `Renderer::synchronizePending()` wait (no flush round-trip), skips duplicate presents when no
  draw/upload/display-parameter changed, and adds opt-in `vk_stats` breakdown counters
  (`recordUs`, `submitUs`, `presentSubmitUs`, `syncWaitUs`, `scanoutSkip`, `presentSkip`). The
  Screen's 2560x448 reported view in direct present is the passthrough logical view; the CPU
  scanout path is skipped and duplicate-frame presents no longer touch the swapchain.
- **Synchronization validation hygiene:** resolve/unpack passes keep attachment layouts in
  `GENERAL` (no implicit layout transitions), host uploads order prior transfer/colour writes
  before their `vkCmdCopyBufferToImage`, and the offscreen present pass ends in `GENERAL` with an
  all-commands→transfer barrier. `VK_LAYER_VALIDATE_SYNC=1` now reports **0 hazards** in addition
  to 0 standard validation errors/warnings.
- **Recovered infrastructure:** direct present samples the colour target (15bpp) or raw image
  (24bpp) with 4:3 DAR, headless scan path for tests/screenshots, swapchain logging, MAILBOX
  two-slot `PresentFrame`, `ANativeWindow` ownership/lost-safe cleanup, `VK_NO_PROTOTYPES` loader,
  Run-Ahead automatic Software gate, PS1 pause-menu Renderer/Internal Resolution settings,
  save-state wire format, row-granular host uploads, compute unpack, dual-source single-pass semi
  blend modes 0/1/3 with two-pass mode 2/non-dual fallback, lazy stencil mask sync, and
  render-to-texture overlap resolves. Software mode checks `rendererVulkanActive()` before any
  Vulkan lock/atomic work; `git diff -- ares/ps1/cpu/` is empty.
- **RP6 Adreno 740 `216409` → `216410` → `216411` progression:** `216409` (SSBO-span Vulkan)
  ran paced ~30–32 FPS (160–175 Over20ms, ~2,850 callback underruns), uncapped FF
  41.1/37.5/37.3 FPS at 1x/2x/4x, and Vulkan 1x input latency 65.32 ms; `216410` (Track 5,
  `80568b77a`) brought paced 1x/2x/4x to locked 59.89 FPS with 0 Over20ms / 0 underruns / 0 SF
  gaps, fixed the 1x 4:3 strip regression, and cut latency to 19.34 ms, but exposed 2x/4x
  stale-filter black holes (42–47% frame pixels missing) and +3.65 ms/frame CPU overhead
  (FF 136.05/127.43/131.89 FPS); `216411` (Track 5b, `a75a4f1f9`) fixes both.
- **RP6 Adreno 740 `216411` live validation (Turnip Adreno 740, 120.00001 Hz locked,
  `mActiveModeId=2`, 0 samples at 60 Hz):** APK `versionCode 216411`,
  `versionName 2.4.0-700-ga75a4f1f9`, 41,549,793 bytes, SHA-256
  `a468079b8cec9b071e84ae0e7bccd4e6d2f1e3f13d9e5ec9da7748ac379899dd`, installed in place
  (`adb install -r`, data preserved); embedded `lib/arm64-v8a/libphobos_android.so` 21,700,256
  bytes, SHA-256 `e906b752950ddaa78501c283d943a18af406ef1d4abfd3197e73b14b03489029`, GNU Build ID
  `bee2369fb5b7508f1f23210f7b3bf61c447c8f23`. Swapchain identically `presentMode=MAILBOX`,
  `images=5`, 1440x1080, `VK_FORMAT_R8G8B8A8_UNORM`.
  - **Paced MGS dock (`sync_video=1`, RA=0, 120 Hz):** Software 1x 59.885 FPS / 8.158 ms (0
    Over20ms, 0 underruns); Vulkan 1x/2x/4x **59.900 / 59.890 / 59.870 FPS** (10.150 / 11.027 /
    11.495 ms), **0 Over20ms**, **0 callback underruns**, SF mean 16.70–16.77 ms with 0 long gaps
    (GPU 2%/4%/7% at 615 MHz). `vk_stats`: at 2x/4x `draws/s` halved **1,508–1,520 → 757–760**
    (1x flat **754.9 → 753.2**), and `passes/s` dropped **124.6–124.7 → 92.2–92.4** (1x flat
    **92.4 → 92.33**); `submits=0`, `fenceWaitUs=0`, `syncWaitUs` ~16 us/s (15.1–16.8 us/s).
  - **Uncapped FF (`bench.ff=1`, `sync_video=0`, RA=0):** Software 1x 267.28 FPS / 3.762 ms
    (zero regression vs 266.97 in 216409); Vulkan 1x/2x/4x **144.00 / 143.94 / 146.83 FPS**
    (7.096 / 6.974 / 6.854 ms), +6% / +13% / +11% vs 216410, **3.50x / 3.84x / 3.93x** vs
    216409 SSBO Vulkan.
  - **CPU interpreter (`recompiler=off`, Software 1x, `PlayStation: CPU recompiler disabled`
    attested):** paced **59.886 FPS / 10.122 ms** (0 Over20ms, 0 underruns); FF **145.119 FPS /
    6.886 ms** (zero regression vs 216410 59.88 / 10.44 ms and 144.03 / 6.96 ms).
  - **End-to-end input latency (`input_latency_log=1`, 120 Hz, 30 edges, 0 dropped):** per-edge
    `present_us - poll_us` (`n=30`): Vulkan 1x RA=0 **8.92 ms** median (`9.52 ms` mean), Vulkan
    4x RA=0 **10.82 ms** median (`9.95 ms` mean), matched Software 1x RA=0 **7.34 ms** median
    (`8.22 ms` mean), Software 1x RA=1 **11.28 ms** median (`10.59 ms` mean). Reported
    `present_ms` / `poll_ms` medians: Vulkan 1x RA=0 **19.75 / 11.48 ms** (+1.58 ms per-edge
    median vs Software RA=0; 3.3x down from 216409's 65.32 ms), Vulkan 4x RA=0 **17.29 / 6.43
    ms**, matched Software RA=0 **16.21 / 8.23 ms**, Software RA=1 **16.68 / 6.05 ms** (press-edge
    15.35 ms, min 4.11 ms).
  - **Visual proof:** 2x/4x black-hole defect completely fixed — full 1440x1080 4:3 frame at
    1x/2x/4x with **0 black rows** and uniform coverage **0.943–0.944** (thr>12) / **0.890–0.892**
    (thr>16) vs Software 0.950 / 0.913; all 8 multi-frame recaptures (`t1..t4` at 2x and 4x)
    clean with **0 black rows**; sharpness rises monotonically 1x < 2x < 4x (wall-crop `gx`
    1.93 → 2.39 → 2.58, `gy` 2.57 → 3.36 → 3.75, Laplacian variance 276 → 339 → 384).
  - **Stability / integrity:** 0 crashes, 0 ANRs, 0 tombstones, 0 device losses, 0 unexpected
    Software fallbacks, 0 Vulkan errors; 15/15 PS1 and 5/5 GB save states byte-identical;
    `debug.phobos.*` properties restored; Software (exact) / 1x remains the default with
    optional Vulkan opt-in.
- **Host verification (Track 5b):** `ps1-gpu` Software **5,310/5,310** with **63/63 baseline
  goldens byte-exact**; `ps1-gpu --vulkan` **6,974/6,974** including the new exact-resolve,
  single-target count, stale-filter and fuzz regressions, full hardware parity/hazard suite,
  `PHOBOS_PS1_VK_NO_DUAL_SRC=1` and 480i/save-state/Run-Ahead/fallback coverage. Khronos validation
  layer: **0 errors/warnings** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1` and
  `VK_LAYER_VALIDATE_SYNC=1`. `.github/scripts/check-ps1-shaders.sh`: 14/14 modules valid.
  Desktop `cmake --build build/linux-x64` and `ctest` 13 (12 passed, `sgb-owner-files` skipped);
  `ps1-runahead` 238/238 Software and Vulkan 1x/2x/4x with exact `4,421,117` B state;
  `ps1-recompiler` 162/162; `ps1-controller` 95/95. Host mixed benchmark: Software 1.45 ms/frame
  (690.5 FPS); Vulkan **0.98 / 1.04 / 1.18 ms/frame** at 1x/2x/4x (2 submits, 6 passes, 2
  barriers, 2 KiB upload/frame at every scale; was 1.25/1.51 ms and 8 passes at 2x/4x); Vulkan
  GPU triangle microbenchmarks 0.55–1.94 ms vs Software 52–193 ms.
- **Sanitizers / Android (Track 5b):** Clang 23.1.7 ASan+UBSan
  (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined
  -fno-omit-frame-pointer -mllvm -asan-stack=0`, thirdparty C `-O1 -g`): `ps1-gpu` Software
  5,310/5,310 and Vulkan 6,974/6,974 (with leak detection off; separate LSan run shows only the
  pre-existing 3×128 B RADV driver allocations with no Phobos frame), `ps1-runahead` 238/238
  Software/Vulkan 1x/4x, `ps1-controller` 95/95, `ps1-recompiler` 162/162 — zero ASan/UBSan
  findings; LSan only the pre-existing 12×128 KiB `MemoryCard` `Writable` leak plus RADV
  allocations (3×128 B `ps1-gpu`, 6×128 B `ps1-runahead`, no Phobos frame); temp ASan build
  removed before Gradle. Android JVM both flavors: **114 suites / 882 tests / 0 failures / 0
  errors / 0 skipped**; `:app:assembleModernRelease --no-daemon` (BUILD SUCCESSFUL in 33 s):
  `app-modern-release.apk` **41,549,793 bytes**, SHA-256
  `a468079b8cec9b071e84ae0e7bccd4e6d2f1e3f13d9e5ec9da7748ac379899dd`, versionCode `216411`,
  versionName `2.4.0-700-ga75a4f1f9`; embedded `lib/arm64-v8a/libphobos_android.so` **21,700,256
  bytes**, SHA-256 `e906b752950ddaa78501c283d943a18af406ef1d4abfd3197e73b14b03489029`, GNU Build ID
  `bee2369fb5b7508f1f23210f7b3bf61c447c8f23`; no Gradle/Kotlin daemon left. Commit
  `a75a4f1f9c448c100e1db0bab7a7129e2d57d3d3`.
- **Limits:** RP6 validation covers the *Metal Gear Solid* dock scene at 120 Hz (paced 1x/2x/4x,
  uncapped FF, CPU interpreter, input-latency probes and 2x/4x recaptures), not every PS1 title.
  Optional Vulkan remains opt-in (default **Software (exact) / 1x**); hardware-mode analytical
  timing/cache-tag semantics intentionally differ from Software, and accurate per-dot scanout
  stays CPU.

## Track 6 — PS1 Vulkan live-switch collapse, per-frame swapchain rebuild and FillRect readback (2026-12-26, branch `feat/ps1-gpu-vulkan`, base `de5c278b4`, committed `a278f6e7e`)

Host-verified implementation committed as `a278f6e7e`; **RP6 validation is pending device access** (no `adb` or device work was done in this change). Track 6b below extends it. Fixes the three root causes recorded in the
RP6 Ape Escape diagnostic profile:
- **Live Software ↔ Vulkan Surface handoff (`MainViewModel.kt`, `EmulatorScreen.kt`,
  `PhobosCore.kt`, `PhobosHost*`, `PhobosRunner.cpp`, `PhobosJNI.cpp`, `ares/ps1`):** a PS1
  `surfaceEpoch` (the pure `Ps1SurfaceEpochTracker`) increments only on PlayStation transitions
  between CPU-presented and Vulkan-presented modes — live Software ↔ Vulkan, live Run-Ahead
  `0 ↔ >0` while Vulkan is selected, and reloading a PS1 game whose renderer/Run-Ahead surface
  API differs — never for unrelated systems/settings. `EmulatorScreen` keys `AndroidView` by the
  epoch; intentional teardown detaches the old Surface without pausing, and `PhobosCore` passes the
  epoch as a JNI surface-generation token. `PhobosHostAndroid` tracks an explicit
  `WindowOwner {None, Cpu, Vulkan}` associated with the `ANativeWindow`, resetting to `None` when
  the window becomes null, changes pointer, or changes generation (same-pointer ABA safe);
  `lockFrame()` refuses while Vulkan owns the window. `ares::PlayStation::window()` carries the
  generation into `GPUVulkan::window()`, and `GPUVulkan` exposes `surfaceOwned`, wants-window and
  one-shot runtime notice state (`takePs1Notice()` → Toast/log). `PhobosRunner::video()` never
  calls `lockFrame()` while PS1 Vulkan is active or pending (live switch, Run-Ahead resume, first
  frame, transient out-of-date, fresh epoch window), waits for Vulkan's surface release before a
  CPU lock, and detaches a CPU-owned window from the PS1 core before resuming Vulkan.
  Vulkan → Software and Run-Ahead `>0` destroy the swapchain + `VkSurfaceKHR` first (plus the new
  surface epoch). An unrecoverable create/acquire/present failure on a fresh surface now calls
  `suspendForSurfaceFailure()`: `prepareForSoftware()` syncs VRAM once, the surface/swapchain is
  destroyed and Vulkan deactivated, and a clear `pendingNotice` is emitted — no silent
  Vulkan-draw/CPU-scanout hybrid. Native presentation settings update before the epoch change so
  CPU cannot lock a brand-new Vulkan SurfaceView in the pause/resume race.
- **One sync per frame, not per scanline (`scanout.cpp`):** `Scanout::lineStart()` syncs host VRAM
  at most once per frame (`syncedThisFrame`, reset in `Scanout::queue()`/`power()`) and only while
  Vulkan is active on the CPU-scanout path; the direct-Vulkan path remains lock-free/zero-overhead.
- **Run-Ahead suspended fast path (`vulkan.cpp`):** `vulkanBeforeSerialize()`/`vulkanAfterRestore()`
  return immediately while `suspended`, skipping `vkQueueWaitIdle`, `vramSyncToHost` and
  `forceFullUpload` on every look-ahead frame; resume already marks a full upload once.
- **Pre-launch PS1 UI (`Components.kt`, `EmulationSettingsScreen.kt`):** Settings → Emulation now
  has a PlayStation category with Renderer (`Software (exact)`/`Vulkan`) and Internal Resolution
  (1x–4x, enabled only for Vulkan), sharing the persisted `SettingsStore` preferences and labels
  with the pause menu.
- **Swapchain / pipeline cache (`vulkan.cpp`, `system.cpp`, `PhobosRunner.cpp`):** `VK_SUBOPTIMAL_KHR`
  present/acquire is treated as success; only a real extent/format change triggers a rebuild
  (`staleSwapchain()` ignores transform-only Turnip mismatches and handles `0xFFFFFFFF` extents /
  undefined format), bounded by `swapSuboptimalRebuilds < 8` (reset on `VK_SUCCESS`/window
  change), while `VK_ERROR_OUT_OF_DATE_KHR` rebuilds immediately without CPU locking. `presentPass`
  and `presentPipeline` are reused across rebuilds when the format is unchanged (only destroyed on
  format change/destroy). A persistent `VkPipelineCache` is created in device init, passed to
  every graphics/compute pipeline creation, loaded from `ps1_vulkan_pipeline_cache.bin` in the
  configured Vulkan cache dir via the `ares::PlayStation` `"Pipeline Cache"` option (wired in
  `PhobosRunner.cpp`; empty path is a desktop/host no-op), validated by our magic/version/
  device/vendor/driver/UUID/checksum header, saved atomically (`.new` + rename) on unload/destroy,
  and corrupted/truncated files are ignored safely. `swapRebuilds` was added to the 1-second
  `PS1 VK stats` log for RP6 steady-state verification (`swapRebuilds=0`).
- **FillRect without GPU→CPU readback (`gp0.cpp`, `vulkan.cpp`):** `vulkanPrepareFillStart()` no
  longer calls `vramHostPrepareWrite()` (eliminating the per-`GP0(02h)` readback/fence stall);
  `stepFill()` keeps the host mirror exact and `applyPartialFillToHost()` reapplies fill progress
  after any mid-fill readback/sync/save-state, with cancelled-fill readback preserving prior
  GPU-dirty rows; the GPU fill op still executes in exact command order with the 16px alignment,
  wraparound, bit15=0 and interlace parity semantics. `GPU::Stats::enabled` (and the Vulkan stats
  flag) is now `std::atomic<bool>` with relaxed load/store.
- **R2 review fixes (independent Gemini Helium High review):** corrected the inverted interlace
  parity check in `applyPartialFillToHost()` (`==` skips matching parity); removed the full-row
  `cpuDirtyRows` clear after `GP0(02h)` so pending disjoint `GP0(A0h)` uploads on the same rows
  (or interlace-skipped rows) upload before the fill draw in command order; `acquireImage()` takes
  `VkSemaphore&` so `presentFrames[].acquire` is retired in place; `Ps1SuboptimalPolicy` latches
  `transformOnly` so steady `VK_SUBOPTIMAL_KHR` frames do zero surface capability/format queries
  and heap allocations (resets on window/swapchain/OUT_OF_DATE/success), with an extent-first
  stale check and stack format buffer; `Ps1SurfaceEpochController` serializes native setter +
  latest requested renderer/Run-Ahead under one lock before the epoch update (no stale StateFlow
  peer); unique timestamp/serial temporary pipeline-cache filenames.
- **Tests added:** host `ps1-gpu --vulkan`: `testVulkanFillRectNoReadback` (after GPU draw, C0h
  queued during/after fill, 1024×512 wrap, textured sample, 1x/2x/4x parity, partial-fill
  save-state, fill `hostSyncs == 0`), `testVulkanFillRestrictedPartialAndCancel` (interlaced
  partial save-state/readback + GP1-cancelled fill parity vs Software),
  `testVulkanFillAfterUploadDisjointRows` (A0h then 02h on same rows/disjoint X, C0h + textured,
  1x/4x, interlaced skipped parity), `testVulkanSwapchainPolicy` (bounded rebuilds + transform-only
  latch/reset/cap), `testVulkanScanoutSingleSyncPerFrame`, `testVulkanRunAheadSerializeNoop`,
  `testVulkanPipelineCacheRoundTrip`; Android JVM: `Ps1SurfaceEpochTest` (including rapid
  Run-Ahead/renderer toggles and reloads), `Ps1PreLaunchSettingsTest`.
- **Host verification (2026-12-26, base `de5c278b4`):** `ps1-gpu` Software **5,310/5,310** with
  **63/63 goldens byte-exact**; Vulkan **7,078/7,078** on default and
  `PHOBOS_PS1_VK_NO_DUAL_SRC=1` (the `ps1-gpu` suite itself exercises 1x/2x/4x via
  `setPs1Scale()`; only `ps1-runahead` reads `PHOBOS_PS1_GPU_SCALE`), 0 Khronos validation errors/warnings (default, no-dual
  and `VK_LAYER_VALIDATE_SYNC=1`). `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x with
  exact `4,421,117` B state; `ps1-recompiler` 162/162; `ps1-controller` 95/95;
  `phobos-desktop-tests` 220/220; desktop build + `ctest` 13 (12 passed, `sgb-owner-files`
  skipped). Host mixed benchmark: Software **1.41–1.43 ms/frame (699–710 FPS; 3 repeats, no
  regression vs the previous 1.45 ms/690.5 FPS)**; Vulkan **0.98 / 0.97 / 1.15 ms/frame** at 1x/2x/4x (20 frames: 40 submits,
  120 passes, 40 barriers, 40 KiB upload, 0 hostSyncs/fullUploads/swFallbacks). Clang 23.1.7
  ASan+UBSan: `ps1-gpu` Software 5,310/5,310 and Vulkan 7,078/7,078, `ps1-runahead` 238/238
  Software/Vulkan — zero ASan/UBSan findings (leak detection off; LSan only known RADV driver
  allocations with no Phobos frame); temp ASan build removed. Android JVM both flavors: **116
  suites / 890 tests / 0 failures / 0 errors / 0 skipped** each; `:app:assembleModernRelease
  --no-daemon`: `app-modern-release.apk` **41,559,597 bytes**, SHA-256
  `11d6ed82ec427efdd3a5948f47ce9812c7dbb11fbe5a9727b4a4d1ec06c9ce16`, versionCode `216412`,
  versionName `2.4.0-701-gde5c278b4`, embedded `lib/arm64-v8a/libphobos_android.so` **21,710,464
  bytes**, SHA-256 `fcecbea6bb74b55df84d535b4b473a7e2259dd8fd08e1a4fd40ab06edb3d3811`, GNU Build ID
  `5c572449e859ea1e61e77a13c697e52d2e20a656`; no Gradle/Kotlin daemon left.
- **Limits / next:** host tests validate the pure policy, epoch tracking, fill parity and pipeline
  cache round trip, not the Android BufferQueue/Surface lifecycle itself; RP6 validation of the
  live-switch recapture, `swapRebuilds=0`, `hostSyncs` drop and steady FPS is pending a commit and
  in-place install. Default remains **Software (exact) / 1x** (Vulkan opt-in).

## Track 6b — Android 60 Hz present cadence, filtered hi-res present, periodic GPU stats and input `eventTime` telemetry (2026-12-26..27, branch `feat/ps1-gpu-vulkan`, base `a278f6e7e`, committed `f82a96604`, RP6-validated at `versionCode 216414` except periodic GPU stats)

RP6 hardware validation ran on `versionCode 216414` at `f82a96604` (see the RP6 results below).
The periodic `PHOBOS_PS1_GPU_STATS` report was the one Track 6b failure caught on device; Track 7
below fixes its threshold to real GPU dot clocks. Root causes from the read-only RP6
audit:
- **MGS 16–33 ms `vkQueuePresentKHR` stalls (`Over20ms = 110–153`):** stack samples pointed at
  `/system_ext/lib64/libpenguin_impl.so` (`penguinQueueBuffer` -> `usleep`), not Turnip. Android's
  duplicate-frame `presentSkip` dropped 30 FPS games like MGS to ~30 presents/s, where
  `penguinQueueBuffer` sleeps 16–33 ms. The RP6 A/B `E1_skip0` (skip disabled) already measured
  59.89 FPS / `Over20ms = 0`, while `E2_fifo`, `E3_img4`, `E4_nohint` still stalled
  `Over20ms = 111–153`.
- **4x Vulkan looked native-resolution/aliased:** `present.frag` point-sampled one hi-res
  `colorImage` texel via `floor()`/`texelFetch` across non-integer target->viewport ratios
  (e.g. 2560x1792 -> 1440x1080), discarding 4x edge AA while canonical PS1 textures stay 1x.
- **Uncommitted diagnostic scaffolding** left by the interrupted 6b probe (debug props/env vars,
  `/proc/self/mem` + `SIGURG` stack sampler, slow present logs, `debug.phobos.host.hintrate`).

Changes:
- **Android present cadence (`ares/ps1/gpu/vulkan.cpp`):** duplicate-frame `presentSkip` is now
  `#if !defined(__ANDROID__)` only; Android presents every refresh (~60 Hz) so
  `vkQueuePresentKHR` never enters Qualcomm's 30 Hz sleep pacing. Desktop duplicate-present skip
  is unchanged; `presentSkip` remains a stat (always 0 on Android). All temporary diagnostic
  scaffolding was removed (`PHOBOS_PS1_VK_PRESENT_MODE`/`_IMAGES`/`_PRESENT_SKIP`/`_SYSSAMPLE`,
  `debug.phobos.ps1.vk_*` mirrors, `debug.phobos.host.hintrate`, `SIGURG`/`/proc/self/mem`
  sampler, slow queue logs and `statsThreadCpuNs`); the swapchain log is back to its base form.
  `PS1 VK stats` keeps the split `queueSubmitUs` / `queuePresentUs` / `maxQueueSubmitUs` /
  `maxQueuePresentUs` / `presentSubmits` counters (plus `presentSubmitUs`), recorded only while
  `stats.enabled` is true (relaxed atomic check, no clock reads when off); `presentSubmitNs`
  now sums only the two queue calls.
- **Periodic GPU stats (`ares/ps1/gpu/gpu.cpp`, `gpu.hpp`):** `GPU::statsAdvance(clocks)` sums
  stepped GPU clocks only while `stats.enabled` is true (zero work when disabled).
  Track 6b initially compared against the scheduler sentinel `Thread::Second`
  (`0x7FFFFFFFFFFFFFFF`), so the periodic report never printed on RP6; Track 7 below fixes the
  threshold to one real second of GPU dot clocks (NTSC ~53,693,175) and updates
  `testGpuStatsPeriodic` to realistic clock counts.
- **Filtered hi-res present (`ares/ps1/gpu/shaders/present.frag`, `shaders.hpp`, `vulkan.cpp`):**
  the 1x `hiScale <= 1` path is byte-for-byte unchanged (`texelFetch` canonical VRAM; 63/63
  goldens byte-exact). At `scale > 1`, 15bpp resolves from the Nx `colorImage` with a second
  bilinear REPEAT `linearSampler`: upscaling uses one hardware bilinear tap; downsampling uses a
  2x2 box-equivalent grid of bilinear taps with per-axis offset `d = 1 - 1/foot` (max 4 texture
  taps) so 4x edges resolve smoothly without shimmer. Samples are clamped to the unwrapped
  display-rect texel range intersected with the range/display bounds, so adjacent off-screen VRAM
  cannot bleed into border pixels. 24bpp FMV keeps canonical 1x `rawImage` byte addressing
  untouched. `shaders.hpp` regenerated with pinned glslang 16.7.0; `check-ps1-shaders.sh`
  validates 14/14 modules for Vulkan 1.0. Host regressions added: `testVulkanPresent1xBitExact`
  (full 640x480 1x frame exact vs canonical VRAM), `testVulkanPresentHiResFiltered` (2x/3x/4x
  diagonal edge intermediates across non-integer 2560->720 / 896->540 ratios; exact interior and
  exterior), `testVulkanPresentHiResBorderClamp` (bright adjacent VRAM vs dark display rect:
  exact dark at top/bottom/left/right-valid edges at 4x).
- **PS1 Internal Resolution helper text (`Ps1Video.kt`, `Components.kt`, `EmulationMenu.kt`):**
  `Ps1InternalResolution.description()` (used by the pre-launch `EmulationSettingsScreen` item and
  the pause menu) and `Ps1Renderer.description()` now state Vulkan renders 3D geometry at 1x–4x
  with a filtered resolve, canonical 1x VRAM/save states stay exact, and Run-Ahead uses 1x
  Software. `Ps1VideoMenuTest` asserts the wording.
- **Opt-in Android input `eventTime` telemetry (Kotlin + `PhobosRunner`/`PhobosJNI`):**
  under `debug.phobos.ps1.input_latency_log=1` only, `InputLatencyLog.enabled` mirrors the native
  gate at game load (`PhobosCore.ps1InputLatencyEnabled()`); `KeyEvent.eventTime` flows
  `MainActivity` -> `WindowKeys` -> `GameKeys` -> `GameInputState`, and
  `MotionEvent.eventTime` is read in `GameInputState.handleMotionEvent`. `GameInputState.push()`
  passes it through `CoreInput.send(..., eventTimeMs)`; native `setInputWithEventTime` computes
  `eventAgeUs = CLOCK_MONOTONIC arrival - eventTimeMs*1000` at JNI arrival and logs
  `eventAgeUs=` in `PS1 InputLatency:` alongside `input->poll_us`/`input->present_us`. When the
  probe is off nothing reads `event.eventTime` or calls `SystemClock.uptimeMillis()`, no timed
  JNI call is made (original `setInput` is used), and no per-event allocation is added
  (`InputLatencyTelemetryTest` measures zero bytes over 5000 events after warm-up). Touch-only
  updates carry eventTime 0; stale timestamps cannot leak across events.
- **Local host verification (2026-12-27, no adb):** `cmake --build build/linux-x64`; `ctest`
  13 (12 passed, `sgb-owner-files` skipped); `ps1-gpu` Software **5,317/5,317** (base 5,310 + 7
  periodic-stats checks; **63/63 goldens byte-exact**); `ps1-gpu --vulkan` **7,118/7,118** on
  default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, Khronos validation (`VK_LAYER_PATH` host SDK emulator,
  `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`), `VK_LAYER_VALIDATE_SYNC=1`, and sync + no-dual:
  **0 validation errors/warnings, 0 sync hazards**. `ps1-runahead` **238/238** Software and
  Vulkan 1x/2x/4x with exact `4,421,117` B state; `ps1-recompiler` 162/162; `ps1-controller`
  95/95; `phobos-desktop-tests` 220/220; `check-ps1-shaders.sh` 14/14 Vulkan 1.0 modules; desktop
  binary `VK_NO_PROTOTYPES` check (no NEEDED libvulkan, no undefined `vk*` symbols). Host mixed
  benchmark (`PHOBOS_PS1_GPU_BENCH=1`): Software **1.39 ms/frame (717.2 FPS)** (no regression vs
  previous ~1.41–1.45 ms/690–710 FPS); Vulkan **0.95 / 0.97 / 1.14 ms/frame** (1,056.9 / 1,032.3 /
  880.0 FPS) at 1x/2x/4x (20 frames: 40 submits, 120 passes, 40 barriers, 40 KiB upload, 0
  hostSyncs/fullUploads/swFallbacks). Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined
  -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm
  -asan-stack=0`; `ASAN_OPTIONS=detect_stack_use_after_return=0`, leak detection off): `ps1-gpu`
  Software 5,317/5,317 and Vulkan 7,118/7,118, `ps1-runahead` 238/238 Software/Vulkan 1x/4x,
  `ps1-controller` 95/95, zero ASan/UBSan findings; temp ASan build removed. Android JVM both flavors:
  **117 suites / 893 tests / 0 failures / 0 errors / 0 skipped** each
  (`:app:testLegacyDebugUnitTest`, `:app:testModernDebugUnitTest`); `:app:assembleModernRelease
  --no-daemon`: `app-modern-release.apk` **41,570,341 bytes**, SHA-256
  `99194927c17ec155ae1909b81813eee4dc15b53d005b50c3f3dfe7ef1edba2dc`, versionCode `216413`,
  versionName `2.4.0-702-ga278f6e7e`, embedded `lib/arm64-v8a/libphobos_android.so` **21,736,112
  bytes**, SHA-256 `b8ea53c63daa362c275839f14e9d0921ed2e7357e2954a57856bba8b0b7ada33`, GNU Build ID
  `3d6642ddef17368d28d589ddb8e061666459da32`; Android `VK_NO_PROTOTYPES` check (no undefined `vk*`
  symbols; libvulkan.so NEEDED only); no Gradle/Kotlin daemon left.
- **RP6 re-validation pending user clearing RP6 access:** verify on-device MGS (30 FPS game)
  present cadence/`Over20ms` with `presentSkip` off (expect ~60 Hz presents, no 16–33 ms
  `vkQueuePresentKHR` sleep), Ape Escape 60 FPS and fast-forward `sync_video=0` no regression,
  2x/3x/4x filtered edge visuals/border clamp, `PS1 InputLatency ... eventAgeUs=`, and the PS1
  resolution helper text.

- **RP6 hardware validation at `versionCode 216414` (2026-12-27, base `f82a96604`, RP6 1080x1920 at 120.00001 Hz, Turnip):**
  APK `app-modern-release.apk` 41,570,341 B, SHA-256
  `f2c36f52ef2d02eac1bb73666ce057b0aa7fbfb2a733cfa4604bc1c754d1db43`, versionName
  `2.4.0-703-gf82a96604`; embedded `lib/arm64-v8a/libphobos_android.so` 21,736,112 B, SHA-256
  `b8ea53c63daa362c275839f14e9d0921ed2e7357e2954a57856bba8b0b7ada33`, GNU Build ID
  `3d6642ddef17368d28d589ddb8e061666459da32`; in-place `adb install -r` without data clear.
  - **MGS state0 (120 Hz, serialized passes):** paced Software 1x **59.89 FPS / 8.33 ms /
    Over20ms 0** (retest 59.90 / 9.21 ms / 1); CPU interpreter **59.88 / 12.04 / 0** (retest
    59.89 / 10.07 / 0); Vulkan 1x **59.90 FPS / 0 Over20ms / 18.70 ms longest**
    (retest 59.89 / 9.18 ms / 0 / 19.30 ms), Vulkan 4x **59.89 / 0 / 18.60 ms** (retest 59.90 /
    8.98 / 0 / 18.40 ms); `presentSubmits` 60.20/s and 60.16/s (retest 60.20/60.24), `presentSkip`,
    `swapRebuilds` and `hostSyncs` all 0; `queuePresentUs` mean 234,419.92 and 244,982.80 µs/s,
    max single present 13.14/13.29 ms; display stayed 120.00001 Hz. Fast-forward Vulkan 1x/4x
    **254.77 / 250.13 FPS** (-1.03% / -1.38% vs 216413); Software FF 269.8→260.58 (retest
    269.28), interpreter FF 144.4→144.88 (retest 141.83). Track 6b issues: **periodic GPU stats
    0 lines** (fixed in Track 7); `cbUnderruns` **1 per 25 s** at 1x and 4x (retest 2/1),
    audio xruns 0 — vastly improved from 135/158 but not strictly 0.
  - **Ape Escape state1 (current 3D field scene `e98db5...`, not comparable to the older
    `47265e...` cutscene):** paced Software 59.88 / 11.47 ms / 0, interpreter 59.89 / 11.07 / 0,
    Vulkan 1x 59.89 / 12.47 / 0, Vulkan 4x 59.89 / 11.15 / 0, live Software→Vulkan 4x 59.89 /
    11.84 / 0, live Run-Ahead 0→1→0 59.87 / 12.10 / 0; all `swapRebuilds=0`, `hostSyncs=0`,
    `presentSkip=0`, audio xruns 0; FF Software 121.69, interpreter 133.51, Vulkan 1x 123.15,
    Vulkan 4x 122.80 FPS. Live UI switch persisted Software 1x → Vulkan 4x created exactly 1
    swapchain (1440x1080) with 0 `already connected`/`-22` errors and 0 fatal/ANR.
  - **Input-latency probes (30/30 edges each, MGS state0):** `eventAgeUs` mean/median Software 1x
    3560.9/3553.5, Software RA1 3755.1/3790.5, Vulkan 1x 3642.5/3586.5, Vulkan 4x
    4078.1/3821.5; present−poll median 6227.0 (SW RA0), 13121.0 (SW RA1), 5787.0 (VK 1x),
    8335.0 (VK 4x).
  - **Visual/display validation:** MGS 4x crop 272 unique colors / gradient 1.231 / mid-gradient
    0.288 vs 1x 171 / 0.929 / 0.147; Ape 4x 5335 / 2.121 / 0.321 vs 1x 1316 / 1.653 / 0.146;
    live-switch crop tracks 4x; border-edge check clean (monotonic edge blend, off-rect luma
    ≤0.087, no wrap/bleed seam); Settings/pause-menu helper text and persisted prefs verified.
  - **Integrity/cleanup:** PS1 states 17 files, PS1 saves 3 files and GB states 5 files SHA-256
    identical before/after; 0 crashes/ANRs/tombstones/device losses/Vulkan fallbacks across 118
    logs; all temporary `debug.phobos.*` props cleared, no leftover active overrides; **no adb
    or device work was done in the Track 7 change.**

## Track 7 — Optional PS1 Vulkan bilinear/anisotropic texture filtering, GPU dot-clock stats fix and PS1 UI (2026-12-27, branch `feat/ps1-gpu-vulkan`, base `f82a96604`, committed `ab71db0e2`; full RP6 matrix paused for Track 8)

Implemented and committed as `ab71db0e2` (`versionCode 216415`; host-verified and early RP6 `216415` checks confirmed periodic `PHOBOS_PS1_GPU_STATS` and Bilinear/Aniso 8x ~59.9 FPS before pausing the full matrix for Track 8). Defaults stay **Nearest (Exact) / Anisotropic Off** and **Software (exact) / 1x**; default SPIR-V modules `draw.vert`/`draw.frag`/`resolve`/`scan`/`unpack` and the default draw pipelines are untouched (zero hot-path overhead).
- **Additive filtered draw (`ares/ps1/gpu/shaders/draw_filtered.frag`, `compile.sh`, `shaders.hpp`, `vulkan.cpp`):** per-primitive logical (pre-texWindow) UV bounds are packed into the unused `HwVertex.tex2[2]`/`[3]` (`s16 min|max`), keeping `sizeof(HwVertex) == 224`; triangles use min/max vertex UVs, rectangles use unwrapped parameter-space bounds so wrapped rects `& 0xff`/texWindow only after bounds clamping. `HwDrawPush.pad` renamed `filterParams` (bits 0..1 mode: 0 Nearest, 1 Bilinear, 2 Bilinear 3D Only; bits 4..8 anisotropy cap 0/2/4/8/16); `runPass()` uses a collision-free push key `(scale<<16)|(passFilter<<12)|filterParams`. New additive MRT fragment module writes location 0 exact canonical nearest `outColor` (verbatim `draw.frag` math, preserving canonical 1x VRAM/RTT/save states) and location 1 smooth 8-bit `outFiltered` (CLUT-aware 4/8bpp + 15bpp, zero `0x0000` transparent taps skipped with renormalisation, binary STP/mask from the nearest centre tap, `F_FILL`/`F_COPY`/`F_ERROR`/untextured/3D-only rect copied as `outColor`). Bilinear uses PS1 fixed-point continuous UV (texel centres `i + 0.5`), and optional anisotropic sampling derives the UV Jacobian analytically from existing affine vertex attributes divided by target scale, computing `r1/r2` and sampling truncated-Gaussian taps along the major eigenvector (max 16, only when `r1 > 1 && r1/r2 > 1.05`).
- **Lazy MRT target/pipelines and synchronization (`vulkan.cpp`):** Nearest allocates no `colorFilterImage`, `drawFilterPass`, `fbDrawFiltered`, `drawFilteredFrag` or `drawFilteredPipeline[6][3]`; first non-Nearest activation (at a frame boundary after flush/wait-all/present waits) lazily creates them, copies `colorImage → colorFilterImage`, and points `presentSet`/`scanSet` descriptors at `colorFilterView` while `resolve`/`readHiRes` stay strictly on `colorView`. Filtered mode uses the 2-pass alpha path (never dual-source); both MRT attachments have identical blend/write masks; non-draw writes (host upload/unpack/clear/scale change) mirror into the filtered target; subpass dependencies/barriers cover attachment 1 (VK_LAYER_VALIDATE_SYNC=1 = 0 hazards); resources destroy cleanly on mode-off/target recreate/device-lost/`destroy()`. `present.frag` keeps `scale == 1 && !filtered` byte-exact (`texelFetch`/5-bit canonical) and emits smooth 8-bit RGB directly for `scale > 1` or the filtered-target flag, also applying Track 6b Minor #1's non-interleaved interlace `footY` paired-row correction; `PipelineCacheHeader::version` bumped 1→2.
- **Periodic GPU stats threshold fix (`ares/ps1/gpu/gpu.cpp`, `gpu.hpp`, `tests/ps1-gpu/ps1-gpu.cpp`):** `GPU::statsAdvance()` now compares accumulated clocks against one real second of GPU dot clocks (`system.gpuFrequency()`, fallback `53'693'175`; no longer `Thread::Second`), keeping the single relaxed `stats.enabled` gate so off-cost is zero. `testGpuStatsPeriodic` steps ~53.69M dot clocks per second and verifies no report before 1 s, report at 1 s, reset, second report, and disabled no-op.
- **PS1-only settings, live apply and Android UI (`ares/ps1/system/system.cpp`, `ps1.hpp`, `gpu.hpp`; `PhobosRunner.cpp/.hpp`, `PhobosJNI.cpp`, `PhobosCore.kt`, `Ps1Video.kt`, `SettingsStore.kt`, `MainViewModel.kt`, `Components.kt`, `EmulationSettingsScreen.kt`, `EmulationMenu.kt`):** `setTextureFiltering(mode, aniso)` plus `"Texture Filtering"` (`Nearest`/`Bilinear`/`Bilinear (3D Only)`) and `"Anisotropic Filtering"` (`Off`/`2x`/`4x`/`8x`/`16x`) options. Persisted `Ps1TextureFilter` (default Nearest/`Nearest (Exact)` label) and `Ps1Anisotropy` (default Off, choices 0/2/4/8/16; `effective()` returns Off while Nearest; persisted across toggles); `ps1TextureFilterSetting`/`ps1AnisotropySetting` (default 0) with ADB overrides `debug.phobos.ps1.texture_filter=nearest|bilinear|bilinear3d|0|1|2` and `debug.phobos.ps1.anisotropy=off|0|2|4|8|16`, live-applied in `applyPendingPs1GraphicsSettings()` at frame boundaries without touching `ps1SurfaceEpoch`/`ps1SurfaceController` (no SurfaceView recreation). Both controls appear only in PlayStation pre-launch Settings and the PS1 pause menu, enabled only for Vulkan with anisotropy further gated on Texture Filtering != Nearest.
- **R2 review fixes (independent Gemini Helium High cross-family review, 5 items):** (1) semi-transparency mode 3 (`B + F/4`) now scales filtered RGB by 0.25 (`outFiltered` matches `outColor`'s `c5 >>= 2`), with tests for all four textured/untextured semi modes; (2) host upload mirror now uses `mirrorColorRunsToFilterLocked()` with one batched `vkCmdCopyImage` per dirty row runs only (full-target copy reserved for full unpack/init), drawFilterPass attachments use `GENERAL` layout (no end-render-pass layout transition), and the mirror uses one tight barrier per upload; a test renders filtered geometry in region A, uploads a disjoint row in region B, and verifies A keeps smooth filtered pixels while B updates; (3) `Bilinear` (mode 1) now filters magnified `GP0(64h..7Fh)` rectangles at `scale > 1` across subpixels with UV-bounds clamping (respecting flip steps), while `Bilinear (3D Only)` keeps rectangles pixel-exact and canonical `outColor` stays exact; (4) modulated filtered textures now multiply with canonical `c5 * 8` (0..248) scale before clamping to 255 (dither remains off on smooth filtered output, documented in shader), verified by a solid-modulation brightness test; (5) anisotropic taps now span the exact one-pixel footprint `±0.5 * r1`. New tests: `testVulkanFilterSemiModesAndModulation`, `testVulkanFilterRectBilinearMagnification`, `testVulkanFilterPartialUploadPreservesFiltered`.
- **Local host verification R2 (2026-12-27, no adb):** `ps1-gpu` Software **5,319/5,319** (**63/63 goldens byte-exact**) and Vulkan **7,985/7,985** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (both default and no-dual): **0 validation errors/warnings, 0 sync hazards**; default Nearest leaves `vulkanFilterTargetActive() == false` (lazy target unallocated). Tests cover canonical invariance at Bilinear/3D-Only/Aniso 4x/8x/16x (VRAM + hi-res readback byte-identical), 4/8/15bpp CLUT/gradient 8-bit smoothness + texWindow + F_ERROR fallback, transparent `0x0000` no-fringe/all-discard, binary STP under dual-capable and `NO_DUAL_SRC`, UV-bounds triangle/wrapped-rect sentinel rejection, 3D-only rect pixel-identical vs Nearest, bilinear rect magnification with atlas-border clamp, semi 0..3 blend and modulation parity, partial-upload filtered preservation, aniso stripe-detail improvement 2x/4x/8x/16x, live switching across 1x/2x/4x + upload mirroring, smooth 8-bit present at 1x/4x, and realistic-clock `testGpuStatsPeriodic`. `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x with exact `4,421,117` B state; `ps1-recompiler` 162/162; `ps1-controller` 95/95; `phobos-desktop-tests` 220/220; `ctest` 13 (12 passed, `sgb-owner-files` skipped); `check-ps1-shaders.sh` **15/15** SPIR-V modules valid for Vulkan 1.0 (glslang 16.7.0); host `VK_NO_PROTOTYPES` check (no NEEDED libvulkan, no undefined `vk*` symbols); Android lib no undefined `vk*` symbols (NEEDED libvulkan as before). Host mixed benchmark (`PHOBOS_PS1_GPU_BENCH=1`): Software 1.44 ms/frame (692.4 FPS; no SW code path changed, load-varied), Vulkan Nearest 0.92–1.01 / 0.98–1.00 / 1.14–1.15 ms at 1x/2x/4x; filtered 4x `PHOBOS_PS1_GPU_BENCH_FILTER=1`: **barriers 80→60** (one mirror barrier), Bilinear **1.25–1.26 ms (795–799 FPS)**, Aniso 4x/8x/16x 1.43–1.44 / 1.66–1.70 / 1.93–1.94 ms (515–702 FPS; full-target mirror copy eliminated). Clang 23.1.7 ASan+UBSan (`detect_leaks=0`): `ps1-gpu` Software 5,319/5,319 and Vulkan 7,985/7,985, `ps1-runahead` 238/238 SW/VK, `ps1-controller` 95/95, zero findings; temp ASan build removed. Android JVM both flavors (`--continue --no-daemon`): **118 suites / 899 tests / 0 failures / 0 errors / 0 skipped** each. Post-commit `:app:assembleModernRelease --no-daemon` (`216415`): `app-modern-release.apk` **41,602,325 B**, SHA-256 `0f1f7ad8ecb2b55e82389a9b024f18705f1c44ce214e135420829567fdfce7cd`, versionCode `216415`, versionName `2.4.0-704-gab71db0e2`, APK Signature Scheme **v2 verified** (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`); embedded `lib/arm64-v8a/libphobos_android.so` **21,809,360 B**, GNU Build ID `6fcf59c95a416518101a48a883754157a71aee8c`; no Gradle/Kotlin daemon left. (The pre-commit host line above used the `216414` APK identity before Track 7's commit.)
- **Partial RP6 `216415` check / next:** early RP6 `216415` checks confirmed the fixed periodic `PHOBOS_PS1_GPU_STATS` output (~1 s interval; was 0 lines in `216414`) and Bilinear/Aniso 8x paced ~59.9 FPS with 0 visual defects before the full Track 7 RP6 matrix was paused to prioritize the Track 8 MGS sluggishness fix below.

## Track 8 — PS1 recompiler false self-branch idle fix, Vulkan GPU timing calibration, DualShock protocol fix and 120 Hz surface-vote coordination (2026-12-27, branch `feat/ps1-gpu-vulkan`, base `ab71db0e2`, committed `c2f3657ec`; RP6-validated at `versionCode 216416`)

Diagnosed from live RP6 `216415` 60 FPS video captures of *Metal Gear Solid* (`state0`, 1.5 s held D-Pad Left): CPU interpreter (`recompiler=off`) held **locked 30.0 FPS** (`33.3 ms` = 2 VBlanks/game tick), whereas CPU recompiler (`recompiler=on`) dropped to **16.1 FPS** (`50–67 ms` = 3–4 VBlanks/game tick) in both Software and Vulkan while the VBlank HUD reported `59.9 FPS`, making Snake physically move at half speed with doubled input-to-motion delay.
- **R3000A recompiler false `idle()` on normal loops (`ares/ps1/cpu/recompiler.cpp`):** the self-branch idle detector previously tested `isStaticSelfLoop` (`staticTarget == address`, the block head) rather than `isStaticSelfBranch` (`staticTarget == instrs[blockBranch].address`, matching `delay-slots.cpp`'s `delay.branch[0].address == ipu.pc && ipu.pb == ipu.pc + 4`). Every normal multi-instruction loop jumping back to the block head with a `NOP` delay slot jumped into `idleLabel`, burning `relaxedSyncInterval` (4,096 emulated PS1 cycles) per iteration (~4,000 `idleExits/s` ≈ 16M cycles/s of the 33.87 MHz CPU wasted in MGS) and resetting `ipu.pc` to `branchAddress`. Split `isStaticSelfBranch` from `isStaticSelfLoop` (keeping `isStaticSelfLoop` for fast native backward jumps) and guarded `fastBootCheck` target equality too. Added multi-instruction `NOP`-delay counted-loop regression (`idleExits == 0`, `chainHits > 0`, exact register/clock parity) and bumped the multi-instruction static self-branch check to `minIdleExits = 1` in `tests/ps1-recompiler/ps1-recompiler.cpp`.
- **Vulkan GPU `textureCycles` / `textureBlendPixels` calibration (`ares/ps1/gpu/vulkan.cpp`):** replaced the `bbox * 2` `textureCycles` estimate (4–10× above Software's 13-clock cache-miss rate, causing extra 4-VBlank drops under Vulkan) and polygon `textureBlendPixels` inflation with clipped primitive pixel area, depth-scaled cache-line miss estimate, per-backend CLUT tag tracking (`timingClutTag4`/`timingClutTag8`, synced on reset/`0x103`/restore without touching Software caches), and restricted `textureBlendPixels` to textured semi-transparent rectangles (`0x60..0x7f`) only. Added `testVulkanTexturedTimingCalibration` in `tests/ps1-gpu/ps1-gpu.cpp`.
- **DualShock protocol & `Select`/`Mode` fix (`ares/ps1/peripheral/dualshock/dualshock.cpp`, `dualshock.hpp`, `peripheral.hpp`, `port.hpp`, `android/app/src/main/cpp/PhobosRunner.cpp`):** removed the stray `analogMode = 1; configMode = 0;` resets in `DualShock::reset()`, removed `&& input != 0x01` in `DualShock::bus()` (which aborted `0x43 0x01`, `0x44 0x01`, `0x46 0x01`, `0x4C 0x01`, `0x4D ... 0x01`, and `0x42` small-motor rumble `0x01`), fixed `0x4C` `commandStep == 1`, removed the stale `rumbleConfig` wipe inside `0x44` and unused `popResponse()`, and cleared PlayStation's inheritance of the generic Genesis `"Mode" -> Select` button binding in `PhobosRunner.cpp` so pressing Select (MGS Codec) never toggles DualShock Analog Mode or wipes rumble. Added `testDualShockConfigAndRumbleProtocol` in `tests/ps1-controller/ps1-controller.cpp`.
- **120 Hz surface frame-rate coordination (`DisplayRefresh.kt`, `EmulatorScreen.kt`, `PhobosRunner.cpp`):** when `preferHighRefresh` selects an integer-multiple display mode (e.g. 120 Hz for ~60 Hz PS1), `DisplayRefresh.surfaceFrameRate()` returns `0.0` to clear the conflicting 60 Hz `Surface.setFrameRate` vote (which triggered Qualcomm Penguin `penguinQueueBuffer` stalls of 141–515 ms/s and SurfaceFlinger judder at 120 Hz) while `preferredDisplayModeId` holds 120 Hz; `PhobosRunner.cpp` defers PlayStation's surface frame-rate vote to Kotlin's `DisplayRefresh` while keeping 60 Hz / PAL / non-PS1 systems unchanged. Added `surfaceFrameRateClearsConflicting60HzVoteOnHighRefreshMultiple` in `DisplayRefreshTest.kt`. (RP6 `216416` later showed SurfaceFlinger already recorded 120.00 Hz Exact and Penguin still slept at 120 Hz/60 fps, so the surface-vote change alone does not stop the 120 Hz sleep; Track 8b below adds the game declaration and `VK_GOOGLE_display_timing` bypass.)
- **Host verification (2026-12-27, base `ab71db0e2`, no adb):** `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,319/5,319** (**63/63 goldens byte-exact**), Vulkan **7,993/7,993** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 validation errors/warnings, 0 sync hazards**); `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x (`4,421,117` B state exact); `ctest` **13** (12 passed, `sgb-owner-files` skipped); `check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); `VK_NO_PROTOTYPES` clean. Quiet host mixed benchmark (`PHOBOS_PS1_BENCH_ONLY=1 PHOBOS_PS1_GPU_BENCH=1`): Software **1.45 ms/frame (688.5 FPS)**, Vulkan **0.96 / 1.04 / 1.21 ms/frame (1,044.9 / 958.7 / 828.9 FPS)** at 1x/2x/4x (zero Software/Vulkan regression). Clang 23.1.7 ASan+UBSan (`detect_leaks=0`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,319 / VK 7,993, `ps1-runahead` SW/VK 238/238 — **0 findings**; temp build removed. Android JVM both flavors: **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,602,805 B**, SHA-256 `4e2f3847620075c44676c67917f5148ae31e33d88446cdb83dcebe46b1964f13`, versionCode `216415`, versionName `2.4.0-704-gab71db0e2`, APK Signature Scheme **v2 verified**, embedded `lib/arm64-v8a/libphobos_android.so` **21,809,360 B**, SHA-256 `d9d2b73d3afc66be3e4b6b97b423877e2c7d62838ff5d943154fb7f66e7812b3`, GNU Build ID `d55ab598bea8fc55912292b7124b2afdd90fc921`; no Gradle/Kotlin daemon left.
- **RP6 `216416` hardware validation (2026-12-27, HEAD `c2f3657ec`, RP6 120.00001 Hz panel, Turnip Adreno 740; installed versionCode `216416`, versionName `2.4.0-705-gc2f3657ec`):**
  - **MGS state0 PTS-accurate re-analysis of m1..m7:** all 7 passes are locked at MGS's **30.0 game FPS** (27.96–30.62 FPS; `m2` 27.96 FPS vs `m1`/`m3–m7` 29.30–30.62 FPS, median frame delta 33.33–33.53 ms = 4 refreshes @120 Hz or 2 @60 Hz) with **idleExits 0**; first input-driven game tick appears ~32–35 ms after press and the big walk stride 155–214 ms after press due MGS's turn/walk startup animation. The earlier apparent 16 FPS on m1/m3/m5 was purely an ffmpeg default-CFR VFR decode artifact; decoding with `-fps_mode passthrough` and ffprobe PTS shows all passes matched.
  - **DualShock Select / Mode / analog stick:** `KEYCODE_BUTTON_SELECT` opened/closed the MGS Codec (native `buttons=0x4000`); `KEYCODE_BUTTON_MODE` produced zero PS1 edges and did not toggle Analog Mode; stick axes still drove the Codec frequency after Select/Mode (140.84→140.43→140.10) so DualShock analog data remained active. Paced stick vs D-pad input latency is comparable (live 120 Hz stick median eventAge/input→poll/input→present 2.17/12.39/19.64 ms vs D-pad 3.24/12.66/18.86 ms press-edge medians from the `216414` 30-edge D-pad probe, all-30-edge medians 3.82/11.80/18.64 ms; `216416` `m3` single-sample D-pad was 3.67/6.52/22.00 ms), no added deadzone/curve/smoothing cost.
  - **Ape Escape state1 (`a1` VK 4x Nearest, `a2` SW 1x Interpreter, `a3` VK 4x Bilinear+Aniso 8x, all 120 Hz):** all three paced **59.9 FPS** (a1 59.9/58.9, Over20 sum 2/longest 27.8 ms; a2 59.9/59.7, 0/18.8 ms; a3 59.9/59.8, 0/18.1 ms), 120 Hz mode stayed active, saves identical before/after, JIT idleExits 0, `swapRebuilds`/`presentSkip`/`hostSyncs`/`swFallbacks` 0. `queuePresentUs` med/max 183,897/11,888 µs/s (a1) and 155,403/8,141 µs/s (a3); filtered 4x showed more SurfaceFlinger >20 ms cadence gaps than Nearest despite 59.9 FPS.
  - **Penguin 120 Hz finding:** `vendor.perf.framepacing.enable=1` sleeps in `libpenguin_impl` `penguinQueueBuffer` when panel refresh > layer submission rate (multiple=2 at 120 Hz panel / 60 fps layer): live MGS VK `queuePresentUs` 126–385 ms/s (`2.1–6.4 ms avg/present`, `9.3–12.8 ms max`), with `m3` up to 407 ms/s / 14.3 ms max and `m7` up to 450 ms/s / 13.4 ms max, even though SurfaceFlinger recorded 120.00 Hz Exact; 60 Hz has 0.06–0.08 ms/present (`queuePresentUs` 3.7–5.0 ms/s) but doubles SF latency (desired→actual 14.5 vs 30.5 ms, ready→actual 14.4 vs 35.8 ms), so 120 Hz still wins ~18 ms end-to-end. Software pays the same `unlockAndPost` path. Track 8b targets this with Android game classification and `VK_GOOGLE_display_timing`.
- **Follow-up completed:** Track 8b RP6 A/B at `216417` below showed `appCategory="game"` alone did not stop Penguin and `VK_GOOGLE_display_timing` did; Track 8c's steady-deadline follow-up measured slower in single-ring captures at `216418` (raw `now + 0.5 ms` lower at both 120 Hz and 60 Hz) and Track 8d restores the raw timestamp, confirmed out-of-box default on RP6 `216419`; the paused Track 7 filtering RP6 matrix remains pending.

## Track 8b — Neutralize Qualcomm Penguin 120 Hz pacing with Android game classification, `VK_GOOGLE_display_timing` future-timestamp presents, CLUT timing cache sync and DisplayRefresh multiple tightening (2026-12-27, branch `feat/ps1-gpu-vulkan`, base `c2f3657ec`, committed `aa9efcc5b`; RP6-validated at `versionCode 216417`; Track 8c steady-deadline follow-up superseded by Track 8d after `216418`, Track 8d restores raw default)

- **Android game declaration (`android/app/src/main/AndroidManifest.xml`):** added public API 26+ `android:appCategory="game"` and `android:isGame="true"` on `<application>`, classifying Phobos correctly for Android Game Mode and Qualcomm Penguin's `isGameLayer` check.
- **`VK_GOOGLE_display_timing` future-timestamp present (`ares/ps1/gpu/vulkan.cpp`, `gpu.cpp`, `PhobosRunner.cpp`):** on Android the device enumerates `VK_GOOGLE_display_timing` and enables it only when advertised (typical Android platform `libvulkan.so` exposes it on Turnip and stock Adreno). When `displayTimingEnabled && useDisplayTimingTimestamp`, `presentScan` reads `CLOCK_MONOTONIC` immediately before `vkQueuePresentKHR` and chains `VkPresentTimesInfoGOOGLE` with `presentID = ++presentTimingId` and `desiredPresentTime = nowNs + 500000` (+0.5 ms future) via `pNext` (no new function pointers; `VK_NO_PROTOTYPES` stays clean). `PHOBOS_PS1_VK_DISPLAY_TIMING=0|1` and Android `debug.phobos.ps1.vk_display_timing=0|1` (synced to the env in `PhobosRunner.cpp`) gate the timestamp for A/B runs; `=0` leaves `presentInfo.pNext` null, and the struct is never chained when the extension was not enabled. Logs the extension/timestamp state once at device init.
- **CLUT timing cache sync (`ares/ps1/gpu/vulkan.cpp`, `tests/ps1-gpu/ps1-gpu.cpp`):** `accountTexturedTiming()` now updates `timingClutTag4`/`timingClutTag8` and charges the CLUT load for every textured triangle/rectangle, including degenerate, zero-size, fully clipped and invalid-drawing-area early-outs, matching Software's unconditional `Render::loadCLUTCache()`. `invalidateTimingClut()` resets the tags at `0x103`, reset, `materialiseCachesLocked()`, `prepareForSoftware()`, `vramHostModified()`, `vramHostModifiedRect()` and `vulkanNoteHostStateDirty()`, and `noteSoftwareRender()`/`vulkanAfterRestore()` sync them. Extended `testVulkanTexturedTimingCalibration` covers clipped/degenerate/invalid-area CLUT charging and reuse, 8bpp→4bpp tag transitions, `0x103` and VRAM-upload invalidation.
- **DisplayRefresh clean-multiple check (`DisplayRefresh.kt`, `DisplayRefreshTest.kt`):** `surfaceFrameRate()` now clears the surface vote only when `selected` is a clean integer multiple `k >= 2` of `contentHz` within `MULTIPLE_TOLERANCE` (same check as `selectMode()`), so a hypothetical 90 Hz mode for 50 Hz PAL keeps the content-rate vote. Added the 90 Hz-for-PAL/45 Hz clean-multiple assertions.
- **Host/Android verification (2026-12-27, no adb):** desktop build + `ctest` **13** (12 passed, `sgb-owner-files` skipped); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,319/5,319** (**63/63 goldens byte-exact**), Vulkan **8,004/8,004** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 validation errors/warnings/sync hazards**, loader insertion confirmed); `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x (`4,421,117` B exact); `.github/scripts/check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u build/linux-x64/ps1-gpu | grep -E ' vk[A-Z]'` empty (`VK_NO_PROTOTYPES` clean). Quiet host mixed benchmark (`PHOBOS_PS1_BENCH_ONLY=1 PHOBOS_PS1_GPU_BENCH=1`): Software **1.41 ms/frame (708.1 FPS)**, Vulkan **0.94 / 1.04 / 1.22 ms/frame (1,066.5 / 965.3 / 817.8 FPS)** at 1x/2x/4x (40 submits / 120 passes / 40 barriers / 40 KiB upload, 0 hostSyncs; no regression). Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm -asan-stack=0`; `ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,319 / VK 8,004, `ps1-runahead` SW/VK 238/238 — **0 findings**; temp build removed. Android JVM both flavors (`--continue --no-daemon`): **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. Post-commit `:app:assembleModernRelease --no-daemon` (`aa9efcc5b`): `app-modern-release.apk` **41,604,009 B**, SHA-256 `536dcaa231ac68c44bdd590dbeb8a27a2a96670d314060d30a0e34b800e0cb3f`, versionCode `216417`, versionName `2.4.0-706-gaa9efcc5b`, APK Signature Scheme **v2 verified** (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`), embedded `lib/arm64-v8a/libphobos_android.so` SHA-256 `c231b638debe40556ade0bfb8bc116865ccacbc100afd315cecebd693002d122`, GNU Build ID `ff49152e1043cb6fdbaf0db4ca8b652ac924642b`; compiled APK manifest confirmed `android:isGame=true` and `android:appCategory=game` (enum 0); no Gradle/Kotlin daemon left.
- **RP6 `216417` hardware validation (2026-12-27, HEAD `aa9efcc5b`, RP6 120.00001 Hz panel, Turnip Adreno 740; installed versionCode `216417`, versionName `2.4.0-706-gaa9efcc5b`):** nine passes (MGS `state0`: `p1` VK4x Nearest 120 Hz dt=0, `p2` same dt=1, `p3` 60 Hz dt=1, `p4` VK4x Bilinear+Aniso8 120 Hz, `p5` SW 1x Recomp 120 Hz, `p6` SW 1x Interpreter 120 Hz, `p7` SW 1x Interpreter 60 Hz, plus `s1` filtered 60 Hz and `s2` SW Recomp 60 Hz). All passes 30/30 input-probe edges, audio `xruns=0`/`cbUnderruns=0`, `swapRebuilds=0`/`hostSyncs=0`/`swFallbacks=0`, zero Vulkan/FATAL/ANR errors, saves byte-identical, all `debug.phobos.*` props cleared, device left awake/unlocked at 120 Hz, repo unchanged.
  - **Manifest `appCategory="game"`/`isGame="true"` alone did not kill Penguin:** `p1` (`debug.phobos.ps1.vk_display_timing=0`) still had `queuePresentUs` **163,211 µs/s** mean (~2.72 ms/present), `maxQueuePresentUs` **13,026 µs**, `avgRunUs` **8,955 µs**, `avgFrameDelayUs` **3,306 µs**, and only 5 SurfaceFlinger >20 ms gaps.
  - **`VK_GOOGLE_display_timing` killed Penguin on Vulkan:** `p2` dropped `queuePresentUs` **20×** to **8,177 µs/s** (0.136 ms/present), `maxQueuePresentUs` **224 µs** (58× lower), `avgRunUs` **6,403 µs** (-2.55 ms), `avgFrameDelayUs` **6,326 µs** (+3.02 ms); filtered `p4` was the same (`8,316 µs/s`, max 216 µs); 60 Hz `p3` was `9,342 µs/s`. Software has no `VK_GOOGLE_display_timing` path.
  - **120 Hz beat 60 Hz in all four modes** (G2G total = median eventAge + input→present + SF ready→actual; separate captures): VK4x Nearest **32.14 vs 40.21 ms**, Filtered 4x **34.97 vs 51.48 ms**, SW Recomp **36.71 vs 70.24 ms**, SW Interp **36.13 vs 90.71 ms**. Zero Interpreter regression (`p6` `avgRunUs` 11,436 µs vs old `m5` 11,496 µs, `avgFrameTime` 11.63 vs 11.52 ms, JIT `enabled=0`).
  - **Raw `now+0.5 ms` timestamp side effect -> Track 8c:** at 120 Hz the raw timestamp increased SurfaceFlinger >20 ms actual-present gaps to **32** (`p2`) and **56** (`p4`) vs 5/37 before, alternating **25.1 ms** (3 VSyncs) / **8.4 ms** (1 VSync) while averaging 60 fps; 60 Hz stayed uniform at 16.7 ms with 0 gaps. `p3` 60 Hz averaged 27.11 ms desired→actual and 23.84 ms ready→actual; 120 Hz `p2` 14.66 ms ready→actual. Track 8c tried a steady frame deadline; RP6 `216418` showed it was slower and Track 8d restores raw `now+0.5 ms`.

## Track 8c — Steady frame-deadline `VK_GOOGLE_display_timing` present target (2026-12-27, branch `feat/ps1-gpu-vulkan`, base `aa9efcc5b`, committed `48935eb61`; RP6-validated at `versionCode 216418`; superseded by Track 8d)

- **Per-frame deadline hint (`ares/ps1/gpu/gpu.hpp`, `gpu.cpp`, `ps1.hpp`, `system/system.cpp`, `vulkan.cpp`, `PhobosRunner.cpp`):** added `GPU::setVulkanPresentDeadlineNs(u64)` backed by a relaxed `std::atomic<u64>` (0 = unpaced/immediate, cleared on `GPU::power`) and the thin PlayStation namespace wrapper. `PhobosRunner.cpp` computes it immediately before `localRoot->run()` only when `ps1Session && ps1DelayThisFrame` (steady paced PS1 play; excludes fast-forward, slow-motion, load boost, reset, pause and warm-up) and otherwise passes 0: `nextDeadline = frameDeadline + 1e6/refreshRate` (next frame's deadline; `frameDeadline` still holds the previous frame's), `remainingNs` = `nextDeadline - steadyNow` clamped to `[0, 25 ms]`, passed as `monotonicNowNs() + remainingNs`. Non-PS1 cores, Software renderer, fast-forward and pause take no clock reads or extra work.
- **Present-time policy (`ares/ps1/gpu/vulkan.cpp`):** `PHOBOS_PS1_VK_DISPLAY_TIMING` / `debug.phobos.ps1.vk_display_timing` had three case-insensitive modes: `0`/`off`/`false` disables chaining `VkPresentTimesInfoGOOGLE`; `1`/`on`/`true`/default is steady deadline mode (`minFuture = nowNs + 0.5 ms`; use the target deadline when `target > minFuture && target - nowNs <= 25 ms`, otherwise fall back to `minFuture`); `2`/`raw` is the legacy immediate `nowNs + 0.5 ms`. `presentID` is a non-zero `u32` wrapping `UINT32_MAX -> 1` (skipping 0). Log added `mode=steady|raw|off`. Pure helpers `ps1DisplayTimingModeFromEnv()`, `ps1DisplayTimingDesiredPresentTimeNs()` and `ps1NextDisplayTimingPresentId()` were unit-tested in `tests/ps1-gpu/ps1-gpu.cpp` (27 checks).
- **Host/Android verification (2026-12-27, no adb):** desktop build + `ctest` **13** (12 passed, `sgb-owner-files` skipped); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,346/5,346** (**63/63 goldens byte-exact**), Vulkan **8,031/8,031** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 validation errors/warnings/sync hazards**, loader insertion confirmed); `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x (`4,421,117` B exact); `.github/scripts/check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u build/linux-x64/ps1-gpu | grep -E ' vk[A-Z]'` empty (`VK_NO_PROTOTYPES` clean). Quiet host benchmark (`PHOBOS_PS1_BENCH_ONLY=1 PHOBOS_PS1_GPU_BENCH=1`): Software **1.43 ms/frame (700.0 FPS)**, Vulkan **0.96 / 1.03 / 1.17 ms/frame (1,038.6 / 968.9 / 854.8 FPS)** at 1x/2x/4x (40 submits / 120 passes / 40 barriers / 40 KiB upload, 0 hostSyncs). Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer`; `ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,346 / VK 8,031, `ps1-runahead` SW/VK 1x/2x/4x 238/238 — **0 findings**; temp build removed. Android JVM both flavors (`--continue --no-daemon`): **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. Post-commit `:app:assembleModernRelease --no-daemon` (`48935eb61`): `app-modern-release.apk` **41,603,969 B**, SHA-256 `441b99f22c8307f28046927ff2dd9a47050fcadcdb68837db3f00e9bda11d631`, versionCode `216418`, versionName `2.4.0-707-g48935eb61`, APK Signature Scheme **v2 verified** (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`), embedded `lib/arm64-v8a/libphobos_android.so` SHA-256 `e015b02e97634ebec243c0c4cb1f5781572e77ef9ba2cf1526750cacb15d1805`, GNU Build ID `56ef903a3c98069fdfa3a207c9ab8e0d1a076cca`; compiled manifest `isGame=true`/`appCategory=0`; no Gradle/Kotlin daemon left.
- **RP6 `216418` head-to-head A/B (`48935eb61`, 10 s paced windows, Turnip Adreno 740; `c1`/`c3`/`c4`/`c6` steady logged `mode=steady`, `c2` raw logged `mode=raw`):**
  - **120 Hz MGS VK4x Nearest G2G:** same-build raw `c2` (`now + 0.5 ms`) **27.73 ms** (SF ready→actual **10.51 ms**, `queuePresentUs` **8,312.5 µs/s**, max 279 µs mean / 947 µs peak, **26** SF `>20 ms` pairs) was lower than steady `c1` **32.41 ms** (SF ready→actual **14.51 ms**, `queuePresentUs` **8,699.7 µs/s**, **41** gaps) in this single-ring capture: raw was **−4.68 ms lower** with fewer gaps (single-ring SF phase variance means such run deltas are not strictly separated). Filtered steady `c3` was 30.62 ms / 56 gaps.
  - **60 Hz MGS VK4x Nearest G2G:** cross-build raw `216417` `p3` **40.21 ms** (SF ready→actual **23.84 ms**, 0 gaps) measured lower than `216418` steady `c4` **54.38 ms** (SF ready→actual **36.02 ms**, 0 gaps) by **−14.17 ms** in these single-ring captures (cross-build/single-ring phase variance applies; direction matches 120 Hz).
  - **Zero CPU Interpreter regression:** `c5` Software 1x Interpreter 120 Hz **35.13 ms** G2G, `avgRunUs` **11,425 µs**, **59.882 FPS**, 0 emulator Over20 ms, 0 audio xruns/underruns, JIT `enabled=0`/`blocks=0`/`idleExits=0`.
  - **Verified `dt_rdy` 30 fps GPU asymmetry:** raw `*_sf_latency.txt` showed `dt_rdy` (Adreno GPU fence completion) alternates **~25–30 ms** on heavy 3D frames vs **~3–9 ms** on empty duplicate odd VBlanks in 30 fps games (MGS and Ape Escape). Consecutive unique game frames (`Frame 0 -> Frame 2 -> Frame 4`) therefore still scan out at a locked **8.35 + 25.06 = 33.41 ms** (30.000 fps) cadence. Pushing `desiredPresentTime` forward to `frameDeadline` measured **+4.7 ms @ 120 Hz** / **+14.2 ms @ 60 Hz** higher in these single-ring/cross-build captures without eliminating the cadence gaps or fixing the GPU-completion asymmetry.
  - **Penguin stays 100% dead with raw `now + 0.5 ms`:** `queuePresentUs` **8,312.5 µs/s** (max 279 µs mean / 947 µs peak) vs **163,211 µs/s** without display timing; all 6 passes zero Vulkan/FATAL/ANR errors, saves byte-identical, props cleared, device restored to 120 Hz.

## Track 8d — Restore raw `now + 0.5 ms` `VK_GOOGLE_display_timing` present timestamp as the single default (2026-12-27, branch `feat/ps1-gpu-vulkan`, base `48935eb61`, committed `759360597`; RP6-validated out-of-box default at `versionCode 216419`)

- **Removed the counterproductive `frameDeadline` lookahead plumbing:** deleted `GPU::setVulkanPresentDeadlineNs` / `GPU::vulkanPresentDeadlineNs` from `ares/ps1/gpu/gpu.hpp` and `gpu.cpp`, the PlayStation namespace wrapper from `ares/ps1/ps1.hpp` and `ares/ps1/system/system.cpp`, and the per-frame deadline computation plus `monotonicNowNs()` from `android/app/src/main/cpp/PhobosRunner.cpp` (zero per-frame work on non-PS1 cores; resolves the earlier review's deadline-plumbing/Hot-path findings).
- **Raw-only policy (`ares/ps1/gpu/vulkan.cpp`, `gpu.hpp`, `PhobosRunner.cpp`):** `ps1DisplayTimingModeFromEnv()` is case-insensitive `0`/`off`/`false` → disabled `0`, everything else (including unset, `1`/`on`/`true`) → active `1`; `ps1DisplayTimingDesiredPresentTimeNs(nowNs, enabled)` returns `0` when disabled and `nowNs + 500_000 ns` when active; `ps1NextDisplayTimingPresentId(u32&)` remains a non-zero wrapping `u32`. Android `debug.phobos.ps1.vk_display_timing` maps `0`/`off`/`false` → env `0`, `1`/`on`/`true` → env `1`, and unset/other → unset default active. Device init logs once `VK_GOOGLE_display_timing=enabled|disabled displayTimingTimestamp=active|inactive` (no misleading `mode=steady`). Unit tests updated to 16 checks (parsing variants, desired-present-time enabled/disabled, `presentID` wraparound).
- **Host/Android verification (2026-12-27, no adb):** desktop build + `ctest` **13** (12 passed, `sgb-owner-files` skipped); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,335/5,335** (**63/63 goldens byte-exact**), Vulkan **8,020/8,020** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 validation errors/warnings/sync hazards**, loader insertion confirmed); `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x (`4,421,117` B exact); `.github/scripts/check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u build/linux-x64/ps1-gpu | grep -E ' vk[A-Z]'` empty (`VK_NO_PROTOTYPES` clean). Quiet host mixed benchmark (`PHOBOS_PS1_BENCH_ONLY=1 PHOBOS_PS1_GPU_BENCH=1`): Software **1.41 ms/frame (709.1 FPS)**, Vulkan **0.91 / 0.98 / 1.17 ms/frame (1,093.7 / 1,016.4 / 853.4 FPS)** at 1x/2x/4x (40 submits / 120 passes / 40 barriers / 40 KiB upload, 0 hostSyncs). Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm -asan-stack=0`; `ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=0`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,335 / VK 8,020, `ps1-runahead` SW/VK 1x/2x/4x 238/238 — **0 findings**; temp build removed. Android JVM both flavors (`--continue --no-daemon`): **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. Local commit `7593605975351881607b66423080fc759b296278` (no push); post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,604,465 B**, SHA-256 `443ff0bcd7b17875e6436d06a727fec75e12d8c34be3194b8eb29f0fa12c32fe`, versionCode `216419`, versionName `2.4.0-708-g759360597`, APK Signature Scheme **v2 verified** (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`), embedded `lib/arm64-v8a/libphobos_android.so` **21,811,440 B**, SHA-256 `9cfe5bac5e34fc3daa6c58bdd5e8778f8fbc954a8af5f53c8d22b5aec06215de`, GNU Build ID `95063d30f036242c04f8186a18e754cd9269fe0f`; compiled manifest `isGame=true`/`appCategory=0`; no Gradle/Kotlin daemon left.
- **RP6 `216419` out-of-box default confirmation (2026-12-27, HEAD `759360597`, RP6 120.00001 Hz panel, Turnip Adreno 740; installed versionCode `216419`, versionName `2.4.0-708-g759360597`):** three MGS `state0` passes with `debug.phobos.ps1.vk_display_timing` **never set** (`timing_prop_unset=true`, zero prop log lines): `d1` VK 4x Nearest 120 Hz, `d2` VK 4x Bilinear + Aniso 8x 120 Hz, `d3` SW 1x CPU Interpreter 120 Hz. All passed renderer/resolution/filter/recompiler/refresh-rate/timing assertions, 30/30 probe edges, audio `xruns=0`/`cbUnderruns=0`, `swapRebuilds=0`/`hostSyncs=0`/`swFallbacks=0`, zero errors, saves/states 100% byte-identical (17/3/5/4 files across PS1 + GB dirs), all `debug.phobos.*` props cleared, device left awake/unlocked on Argosy at 120 Hz, repo clean.
  - **Default raw display timing active with no property:** `d1` and `d2` both logged `PS1 Vulkan display timing: VK_GOOGLE_display_timing=enabled displayTimingTimestamp=active` with no `mode=` suffix and no debug-prop override line; Penguin stayed dead.
  - **`d1` VK 4x Nearest 120 Hz:** `queuePresentUs` **8,733.42 µs/s** mean (max `1,987 µs`), `avgRunUs` **6,413.8 µs** / `avgFrameDelayUs` **6,338.5 µs**, **59.9 FPS** / **0** Over20 ms, SF ready→actual **11.33 ms**, G2G **28.89 ms** (press 28.91 ms).
  - **`d2` VK 4x Bilinear + Aniso 8x 120 Hz:** `queuePresentUs` mean **9,823.58 µs/s** (median 8,403.5 µs/s; one 5,659 µs present outlier raised the mean, same known rare pattern seen at `216418 c6`), `avgRunUs` **6,443.4 µs** / `avgFrameDelayUs` **6,303.3 µs**, **59.9 FPS** / **0** Over20 ms, SF ready→actual **12.80 ms**, G2G **30.05 ms** (press 30.88 ms).
  - **`d3` SW 1x CPU Interpreter 120 Hz (zero regression):** JIT `enabled=0`, `avgRunUs` **11,608.1 µs** / `avgFrameDelayUs` **2,646.3 µs**, **59.873 FPS** / **10.855 ms** avg / **0** Over20 ms, SF ready→actual **14.41 ms**, G2G **33.65 ms** (press 33.22 ms) vs `216418 c5` `avgRunUs` 11,425 µs / 11.098 ms / 59.882 FPS.
  - **Conclusion:** `216419` reproduces the raw `VK_GOOGLE_display_timing` default out of the box (no property), keeps Penguin neutralized (~8.7–9.8 ms/s present cost, zero rebuilds/syncs/fallbacks), keeps 120 Hz latency consistent with prior raw runs, and shows no Interpreter regression.

## Global Low-Latency Phase 1 — global high-refresh setting, PSP `VK_GOOGLE_display_timing` and cross-core adaptive pre-run delay (2026-12-27, branch `feat/global-low-latency-present`, base `99c8e8b00`, committed `2b18540a1`; RP6-validated at `versionCode 216421`)

- **Global high-refresh setting and Kotlin frame-rate ownership (`SettingsStore.kt`, `MainViewModel.kt`, `VideoSettingsScreen.kt`, `EmulatorScreen.kt`, `PhobosRunner.cpp`):** persistent `lowLatencyHighRefresh` defaults `true`, exposed in Settings → Video as **Low-Latency High Refresh** with a clear subtitle (keep clean-multiple high refresh such as 120 Hz for 60 Hz games to cut Android compositor latency; off downshifts to 60 Hz for battery savings; PAL 50 Hz and other non-multiple systems automatically use their closest rate). `EmulatorScreen` applies it as the default for every core while `debug.phobos.display.prefer_high_refresh=0|1` remains the authoritative A/B override; `surfaceFrameRateHz` initializes with no spurious initial 60 Hz surface vote for high-refresh paths. `PhobosRunner.cpp` defers all cores to Kotlin's `DisplayRefresh.applySurfaceFrameRate` and never calls the native `ANativeWindow_setFrameRate` hint, so 60 Hz / PAL / `lowLatencyHighRefresh=false` still receive the exact content-rate vote. `DisplayRefreshTest` adds clean-multiple 120 Hz vs PAL 50 Hz, Neo Geo 59.19 Hz and WonderSwan 75 Hz safety coverage; `LowLatencyHighRefreshSettingsTest` covers default, persistence and independence.
- **PSP Vulkan `VK_GOOGLE_display_timing` (`ares/psp/ge/gpu/vulkan.cpp`, `gpu.hpp`, `gpu.cpp`, `PhobosRunner.cpp`, `tests/psp/gpu.cpp`):** Android enumerates the device extension and enables it only when advertised alongside a swapchain surface (`VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME` in `deviceExtensions` only when advertised); pure policy helpers cover case-insensitive `PHOBOS_PSP_VK_DISPLAY_TIMING` (`0`/`off`/`false` disabled, else active default), `desiredPresentTime = CLOCK_MONOTONIC now + 500'000` ns and non-zero wrapping `u32` `presentID`. Only when `displayTimingEnabled && displayTimingActive` is `VkPresentTimesInfoGOOGLE` chained before `vkQueuePresentKHR`; device init logs once `PSP Vulkan: VK_GOOGLE_display_timing=enabled|disabled displayTimingTimestamp=active|inactive`. Android `debug.phobos.psp.vk_display_timing` syncs `PHOBOS_PSP_VK_DISPLAY_TIMING`; `debug.phobos.psp.vk_stats` (or existing `PHOBOS_GPU_STATS` / `debug.phobos.psp.gpustats`) enables a per-second `PSP VK stats:` line with `queueSubmitUs`, `queuePresentUs`, max values and recording/submitting/waiting totals. Zero extra Vulkan function pointers (`VK_NO_PROTOTYPES` clean), no desktop or Software PSP impact.
- **Generalized adaptive pre-run frame delay (`PhobosRunner.cpp`):** PS1's proven pre-run delay is now shared by all paced cores: min/max margin 1.5/4.5 ms, instant spike rise with slow 0.05 decay, overrun auto-backoff to zero delay, and 3-frame warm-up. `debug.phobos.frame_delay=0|1` (default `1`) is the A/B switch; `debug.phobos.loop_stats=1` (default off, zero off-path accumulation) logs `Loop Stats: core=%s avgFrameDelayUs=... avgRunUs=... marginUs=...` once per second for PSP, N64, GB/SNES and other cores. **N64 safety:** pre-run delay is gated off while `n64AsyncRdp` is true (it would delay RDP command submission on heavy 4x scenes) and while `busyWaitPacing` is active (that mode deliberately keeps the core busy at frame end); N64's end-of-frame `waitUntil(frameDeadline, spinWait)` and its `WFE` spin path are unchanged, and N64 defaults remain `asyncRDP=off`, `busyWaitPacing=off`. Pause/unpause, soft reset, fast-forward, slow motion, load boost, Run-Ahead and transition into delayed mode all reset `delayWarmFrames` and skip the first delayed transition interval (`haveLastFrameStart = false`) so no synthetic `Over20ms` frame is recorded; the existing `PS1 Loop Stats:` format and fields remain unchanged.
- **Host/Android verification (2026-12-27, no adb):** desktop build + `ctest` **13** (12 passed, `sgb-owner-files` skipped); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,335/5,335** (**63/63 goldens byte-exact**), Vulkan **8,020/8,020** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 validation errors/warnings/hazards**, layer insertion confirmed); `ps1-runahead` **238/238** Software and Vulkan 1x/2x/4x (`4,421,117` B exact); `.github/scripts/check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u build/linux-x64/ps1-gpu | grep -E ' vk[A-Z]'` empty (`VK_NO_PROTOTYPES` clean). PSP host tests: full release-mode `tests/psp/run-tests.sh` **687 groups, 0 failures**; GPU group under GCC ASan+UBSan **102 groups, 0 failures**; new `gpu display timing policy` test passes under Clang ASan+UBSan (`detect_leaks=0`, `-O1`). Two untouched PSP diagnostics remain: the full debug-sanitizer PSP run hits a pre-existing ASan heap-buffer-overflow in `tests/psp/states.cpp:95` (`nall::serializer::integer`), and a PSP Vulkan Khronos VVL GPU run reports pre-existing PSP backend validation diagnostics and aborts before completion; neither file/path was changed here. Android JVM both flavors (`--continue --no-daemon`): **119 suites / 905 tests / 0 failures / 0 errors / 0 skipped** each. Local commit `2b18540a1a5176df472cedf333591781f2eccd3a` (no push); post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,608,441 B**, SHA-256 `e63a10795bbcfca1d4ecfb7fff45639f7635d88ae21b2dc35f1d2fb3c117daea`, versionCode `216421`, versionName `2.4.0-710-g2b18540a1`, APK Signature Scheme **v2 verified** (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`), embedded `lib/arm64-v8a/libphobos_android.so` **21,814,464 B**, SHA-256 `7e9299ae5c45aa2723a77d8f4685b24cb32c155c21ea67ff235801f63f00e17f`, GNU Build ID `8541c0ca370d53106e5e907fa41e44d168f9d9d6`; compiled manifest `isGame=true`/`appCategory=0`; no Gradle/Kotlin daemon left.
- **RP6 `216421` multi-core A/B validation (2026-12-27, HEAD `2b18540a1`, 120.00001 Hz default panel, Turnip Adreno 740; 9 timed passes + read-only Settings → System → Video UI check):** post-commit APK `versionCode=216421` / `versionName=2.4.0-710-g2b18540a1`, **41,608,441 B**, SHA-256 `e63a10795bbcfca1d4ecfb7fff45639f7635d88ae21b2dc35f1d2fb3c117daea`, v2-signed, `isGame=true`/`appCategory=0`, embedded lib GNU Build ID `8541c0ca370d53106e5e907fa41e44d168f9d9d6`; in-place `adb install -r` (no uninstall/data clear).
  - **PS1 VK 4x Nearest (MGS `state0`, 120 Hz default):** G2G **28.19 ms** (press **28.31 ms**), `queuePresentUs` **8,350 µs/s**, `avgFrameDelayUs` **6,486 µs**, **59.9 FPS**, **0** emu Over20ms, **0/0** audio xruns/underruns, SF ready→actual **11.05 ms**.
  - **PS1 SW 1x CPU Interpreter (MGS `state0`, `recompiler=off`, 120 Hz default):** G2G **34.80 ms** (press **35.12 ms**), **59.882 FPS**, **0** emu Over20ms, **0/0** audio, JIT `enabled=0` — zero Interpreter regression.
  - **PSP Vulkan (Chili Con Carnage `state0`):** `VK_GOOGLE_display_timing` cut `queuePresentUs` ~7× (**241,210 → 34,711 µs/s**, max-single mean **10,072 → 3,510 µs**), activated `avgFrameDelayUs` **6,567 µs**, cut SF ready→actual **28.41 → 9.23 ms** (−19.18 ms vs 60 Hz baseline), **60.0 FPS**, **0** emu Over20ms (vs 2 dt0 / 1 60 Hz).
  - **N64 parallel-RDP 2x (Conker's Bad Fur Day `state0`):** **59.873 FPS** identical, **0/0** audio, LongestFrame **23.0 → 19.7 ms**, emu Over20ms **1 → 0**, SF ready→actual **62.96 → 14.41 ms** (−48.55 ms vs 60 Hz baseline); adaptive sleeper safely stayed at `avgFrameDelayUs=0` on the 11.73 ms N64 frame with zero FPS regression.
  - **Game Boy / 2D (Link's Awakening `state0`):** **59.8 FPS** identical, **0** emu Over20ms, **0/0** audio, `avgFrameDelayUs` **9,948 µs** active, SF ready→actual **39.79 → 14.42 ms** (−25.37 ms SF + 9.95 ms pre-run delay).
  - **Settings → System → Video UI check (read-only):** **Low-Latency High Refresh** visible and `checked="true"` by default; no toggle or setting change performed.
  - **Integrity/cleanup:** full recursive save/state integrity **182 states across 21 system dirs + 365 saves across 29 system dirs 100% byte-identical**; all `debug.phobos.*` props cleared; RP6 left awake/unlocked on Argosy; repo clean.

## Task 64 Tier 2 Phase 2b — 2x–4x dual-resolution Vulkan PS1 GPU and PS1-only renderer/resolution UI (2026-12-25, branch `feat/ps1-gpu-vulkan`)

Base `37bab9bb04404e0606858deeb914abb73e21a947` (Phase 2a); later committed and superseded
in the Track 5/5b progression. Default renderer remains **Software** and default internal
resolution **1x** (later RP6-validated in the Track 5/5b `216410` → `216411` progression). Implementation:
- **Canonical 1x invariants preserved:** the 1024×512 `u32` VRAM storage buffer remains the sole
  source of truth for CPU readbacks (GP0 C0h/DMA read), texture/CLUT fetches (nearest, exact 4/8/
  15bpp + texture window/error mask), 24bpp/FMV display, and save-state serialization. At
  `internalScale == 1` no high-resolution render target is allocated and the 63 baseline goldens
  are byte-identical to Phase 2a.
- **Dual-resolution N× target (`scale = 1,2,3,4`):** for N>1 a device-local `R32_UINT`
  `(1024*N)×(512*N)` storage image (at 4× 4096×2048 = 32 MiB, plus an 8 MiB `R8_UNORM` dummy
  attachment for the read-modify-write pass) is allocated with `maxImageDimension2D` /
  `maxFramebufferWidth/Height` / `maxViewportDimensions` and `R32_UINT` storage-format checks;
  allocation failure (or unsupported limits) degrades cleanly to 1× with a notice. A 64×32-pixel
  tile ownership map (16×16 = 256 tiles) marks crisp hi-res-owned VRAM regions. On a draw's first
  claim of a tile, a prepare pass nearest-upscales canonical VRAM into that tile before the N×
  pass; triangles/quads/lines/rectangles then rasterize at true N× resolution with 16.16
  fixed-point Gouraud/texture gradients (`hires.vert/frag`), nearest PS1 texel sampling from
  canonical VRAM/CLUT shadow, 4×4 dithering aligned to source pixels, all four semi-transparency
  modes and mask bits against the N× destination. Canonical 1× VRAM is still updated exactly by
  the original span pass. CPU `GP0 A0h`/DMA upload rows, `fillRect` (`02h`) and VRAM `copyRect`
  (`80h`) invalidate their touched tiles (wrap-aware) so scanout never shows stale hi-res ghosts;
  save-state restore, Software fallback and Run-Ahead suspension clear ownership.
- **GPU scanout/compositing and `shot()`:** `scan.frag` keeps the exact 2812×576 1× path
  byte-for-byte. At N>1 (15bpp) it renders the view at N× PS1 pixel resolution (e.g. 640×448 at
  2× and 1280×896 at 4× for 320×224) and composites owned tiles from the N× target with
  canonical 1× VRAM for everything else; 24bpp modes always read canonical 1× VRAM directly.
  `present.frag` fills the already-aspect-sized SurfaceView swapchain extent for the view-only
  hi-res image (1× keeps its original aspect-fit path). Dynamic scan extent/staging resources are
  recreated per scale, and `shot()`/`readScanPixels()` return readable N× frames at every scale.
- **Live switching and Android exclusive window ownership:** `PlayStation::setInternalResolution`
  (`option("Internal Resolution")`) clamps 1–4 and safely drains/recreates the N× target while
  preserving canonical VRAM; `GPU::vulkanSetInternalResolution` stores the requested scale for a
  later Vulkan start. `vulkanSuspendForSoftware()` synchronizes GPU VRAM back to the CPU mirror,
  materializes caches and destroys the `VkSwapchainKHR`/`VkSurfaceKHR` (waiting GPU idle) before
  Software can `ANativeWindow_lock()` the shared window; `vulkanResumeForRenderer()` restores the
  software gate when Run-Ahead > 0, re-uploads canonical VRAM and reconnects the retained window.
  `PhobosRunner` applies live `ps1Renderer`/`ps1InternalResolution` changes at the frame boundary
  under `runMutex`+`windowMutex`, resets the CPU host's cached buffer geometry on each handoff
  (`PhobosHost::forgetWindowGeometry`), always installs the host Vulkan loader for PS1 loads, and
  supports `debug.phobos.ps1.renderer=vulkan|software` and
  `debug.phobos.ps1.internal_resolution=1|2|3|4` overrides preserved until unload.
- **R2 review fixes:** `vulkanRunAhead()` and `vulkanSuspendForSoftware()` now disconnect the
  `VkSurfaceKHR`/`VkSwapchainKHR` unconditionally even when the backend is lost/failed or fence
  waits fail; every lost/failed transition goes through `failDevice()`, which tears the surface
  down (waits skipped safely on a lost device) and frees the hi-res target, and `destroySwapchain()`
  skips waits on a lost device so Software can always lock the `ANativeWindow`. `ensureScanExtent()`
  builds and clears replacement scan resources into local handles, swaps them only after complete
  success and never permanently latches `scanUnsupported` (a failed hi-res extent leaves the valid
  previous canvas intact and 1× recovers cleanly). `maxInternalScale` also accounts for PAL 480i
  interlaced scanout height `576*N` and requires `R32_UINT` transfer-src support. The hi-res target
  is freed when switching to Software or Run-Ahead > 0 (keeping `desiredScale`), restored on
  re-enable, and resolution changes while inactive only store the desired scale. ADB override
  values are stored before the release presence flags; dead `readVram` GLSL and `writes[0]` alias
  are removed; `EmulationMenu` reuses `showPs1VideoSettings()`. New R2 regressions cover PAL clamp
  limits, 4×→Software target release/restore, Run-Ahead target release/restore and transactional
  scan-extent failure recovery.
- **PS1-only UI/settings:** persisted `ps1Renderer` (`"Software"` default / `"Vulkan"`) and
  `ps1InternalResolution` (1 default to 4) in `SettingsStore`, `PhobosCore`, `MainViewModel`,
  `PhobosJNI`, `PhobosRunner` and `util/Ps1Video.kt`; the Renderer and Internal Resolution rows
  live strictly inside the existing `if (systemName == "PlayStation")` pause-menu block (same
  PlayStation-only block as the DualShock section), with Internal Resolution disabled and
  explained as Vulkan-only under Software. Run-Ahead's description notes it uses Software while
  active. Zero leakage to N64/PSP/SNES/GB/other systems.
- **Verification:** `ps1-gpu` Software **5,310/5,310**; Vulkan **6,695/6,695** (63/63 baseline
  goldens byte-exact at 1×; new Phase 2b tests cover canonical parity at 2×/3×/4×, 4× diagonal
  edge subpixel resolution vs 1× staircase, dual-res A0h upload + hi-res overlay + invalidation,
  fillRect/copyRect tile clearing/propagation, textured/semi-transparent/mask hi-res output,
  24bpp canonical scanout, `shot()` at N×, live 1×→2×→4×→1× and Software↔Vulkan switching,
  clamping, Run-Ahead gating, save-state wire/restore ownership parity, PAL 576-row max-scale
  clamps, Software/Run-Ahead target release and restore, and transactional scan-extent failure
  recovery). **Khronos Vulkan
  validation layer: 0 validation errors** across the full `ps1-gpu --vulkan` run. `ps1-runahead`
  **238/238** Software and Vulkan (also 238/238 at `PHOBOS_PS1_GPU_SCALE=2` and `=4`), with exact
  `4,421,117` B captured / `4,421,658` B full snapshot sizes at every scale; `ps1-recompiler`
  162/162; `ps1-controller` 95/95; desktop `ctest` 13 tests (12 passed, `sgb-owner-files`
  skipped). `.github/scripts/check-ps1-shaders.sh` passes (glslang 16.7.0; 12/12 SPIR-V modules
  valid for Vulkan 1.0). **Clang 23.1.7 ASan+UBSan:** `ps1-gpu` Software 5,310/5,310 and Vulkan
  6,695/6,695, `ps1-runahead` 238/238 (Software, Vulkan 1× and Vulkan 4×), `ps1-controller`
  95/95 — zero ASan/UBSan findings; LSan reports only the pre-existing 12×128 KiB `MemoryCard`
  `Writable` leak and RADV driver allocations (2×128 B `ps1-gpu`, 6×128 B `ps1-runahead`, no
  Phobos frame); the disk-backed ASan build directory was removed immediately after the runs.
  **Android:** both JVM suites (`:app:testLegacyDebugUnitTest`, `:app:testModernDebugUnitTest`)
  each **112 suites / 864 tests / 0 failures / 0 errors / 0 skipped** (new
  `Ps1VideoSettingsTest` and `Ps1VideoMenuTest`); `:app:assembleModernRelease` (NDK
  28.2.13676358 / r28c) `app-modern-release.apk` **41,522,097 bytes**, SHA-256
  `1c58b3ddac67cc2cc23fe63bde85d8013ae3a81760c681c931928ca8eba1428f`, versionCode `216407`,
  versionName `2.4.0-696-g37bab9bb0`, embedded `lib/arm64-v8a/libphobos_android.so` 21,659,168
  bytes, SHA-256 `2d37b778667765339b0e226524fa1c2d836db729cf9972e12b7185731b03fddb`, GNU Build ID
  `60b2b251931fcf7e01fc375d3d1df318e7e6a51f`; no Gradle daemon left. **Limits:** default stays
  Software/1×; Vulkan 1×–4× and live switching were later RP6-validated in the Track 5/5b
  progression (`216410` → `216411`); accurate per-dot scanout (`Pixel Accuracy`) stays CPU.

## Task 64 Tier 2 Phase 2a — opt-in 1x byte-exact Vulkan PS1 GPU and direct Android presentation (2026-12-25, branch `feat/ps1-gpu-vulkan`)

Base `0df5e2214` (`feat/ps1-input-latency-feel`); later committed as `37bab9bb0` and superseded
by Phase 2b/Track 5/5b (RP6-validated at `216411`). **Default renderer stays Software**.
Implementation:
- **Isolated Vulkan backend (`ares/ps1/gpu/vulkan.cpp`, namespace `ares::PlayStation::GPUVulkan`):**
  its own `VK_NO_PROTOTYPES` dynamic loader (`libvulkan.so.1`/`libvulkan.so`, host-provided
  `vkGetInstanceProcAddr` path), instance/device/queue/command pools, 1024×512 VRAM as a
  device-local `u32` storage buffer (one 32-bit word per 16-bit pixel; core Vulkan 1.0 storage
  buffers only — no `shaderInt16`/16-bit storage extensions, no collisions with PSP Vulkan or
  N64 parallel-RDP). Requires and enables `fragmentStoresAndAtomics` on the chosen device and
  enables `VK_KHR_swapchain` only when the Android surface extensions are available. Graceful
  Software fallback on loader/device/pipeline/self-check failure (`debug.phobos.ps1.failcheck`),
  `VK_ERROR_DEVICE_LOST` (and a test hook), and automatic Software routing whenever Run-Ahead > 0
  (re-enabled cleanly at 0).
- **Exact 1x rasterization at CPU span setup + GPU fragment shader:** `ares/ps1/gpu/shaders/`
  (`draw.vert/frag`, `cache.vert/frag`, `scan.vert/frag`, `present.vert/frag`) compile with
  `compile.sh` (glslang 16.7.0, Vulkan 1.0 target) into `shaders.hpp`; `.github/scripts/check-ps1-shaders.sh`
  checks the source SHA-256, byte-for-byte recompilation and `spirv-val` on all 8 SPIR-V modules
  (8/8 valid). `renderer.cpp` feeds the existing exact 20-bit edge/span setup into GPU batches
  with per-span fixed-point starts/increments; `draw.frag` does integer Gouraud/modulate/dither
  (4×4 table)/4-8-15bpp CLUT fetch/texture window/error mask/raw/mask-bit/all four semi-transparency
  formulas. The software texture cache and CLUT cache are mirrored in GPU shadow buffers
  (tags-only invalidation preserves data words; misses/loads refresh from VRAM) so stale-cache
  semantics match byte-for-byte; self-overlapping render-to-texture draws and any draw accessing
  a stale cache index are routed to the exact Software path after materialising GPU state.
  **R2 synchronization:** the draw render pass carries a global (non-`BY_REGION`) subpass
  self-dependency with `src/dstStage = ALL_COMMANDS` and `SHADER_WRITE -> SHADER_READ|SHADER_WRITE`;
  `emitBarrier()` uses the identical stage/access/flags (ALL_COMMANDS is the validation-clean
  superset for a global cross-pixel SSBO barrier, since VUID-srcSubpass-02243 rejects an explicit
  fragment self-dependency without `BY_REGION`). `presentScan()`/`renderScanOffscreen()` always
  issue a fragment shader write→read visibility barrier before the scan pass even when no CPU
  VRAM rows were uploaded.
- **Transactional GPU recording and synchronization:** `tryExecute()` snapshots timing, cache/CLUT
  tags, staleness, dirty rows and active batch state, and commits CPU `textureCycles`/cache tags
  only after every fallible GPU recording/flush call succeeds; failures roll back partial spans,
  ops, pending blend entries and flags before routing the draw to exact Software. `Renderer::synchronize()`
  now always waits for `flushedSequence` after the completion fast path, so scanout/present and
  readbacks never observe VRAM before the worker submits its active batch. New regression tests
  cover the fast-path flush wait and injected recording-failure rollback (no double-counted
  `textureCycles`, corrupted cache tags or lost pending blend state).
- **Lazy VRAM/cache sync and save states:** dirty row bitsets upload CPU writes before GPU use
  and read back GPU-written rows for CPU reads, copies, fills (which stay exact on CPU),
  scanout fallback, and serialization; `gpu.serialize` materialises the software cache shadow
  (including stale invalid-entry data into CPU arrays) and carries **zero Vulkan state**, so
  the serialized wire is byte-identical to Software and both Software→Vulkan and
  Vulkan→Software restores continue identically. `tests/ps1-runahead` in Vulkan mode confirms
  the exact full sizes `4,421,117` B and `4,421,658` B.
- **Direct Android Vulkan swapchain, GPU scanout and lifetime safety:** `scan.frag` reproduces
  the exact non-compact 2812×576 Screen canvas (15/24bpp, all dotclock dividers, display disable,
  interlace fields, persistent untouched pixels) into an `R32_UINT` image; `present.frag`
  nearest-scales the view rectangle into the swapchain with aspect fit and the frontend's
  colour conversion. `PhobosRunner` wires `debug.phobos.ps1.renderer=vulkan|software` (default
  Software), `Renderer Check`, `vulkanLoader(window)`, bypasses `ANativeWindow_lock`/
  `unlockAndPost` while `PlayStation::presenting()`, keeps the present-completion latency hook,
  and uses `PlayStation::settle()/shot()` for pause/UI screenshots under `runMutex` (no frame can
  present between settle and shot). Swapchain uses MAILBOX preferred (FIFO fallback, non-sRGB format
  preferred), one frame in flight, recreate on OUT_OF_DATE/SUBOPTIMAL/resize, surface
  drop/recreate on lifecycle changes, and automatic Software fallback on device loss. `System`
  now protects its retained `ANativeWindow` reference under `windowMutex` (acquired on
  replacement, released after backend switch and on system unload/destruction); the backend
  destroys `VkSurfaceKHR`/swapchain and waits for GPU idle before releasing the old window, and
  `destroy()` releases its window after surface destruction with null-checked partial-init
  device calls. `presentingActive`, `failed`, `surfaceFailed`, `nativeWindow`, `scanUnsupported`
  and `lastShotValid` are atomic; `presentingActive` is set only after a successful present and
  `Scanout::queue()` enables passthrough only after `vulkanPresentScanoutFrame()` succeeds, so a
  failed frame stays on CPU scanout. Persistent `makeSurface()`/`makeSwapchain()` failures set
  `surfaceFailed` (reset on a new window); aborted post-acquire present paths rotate the acquire
  semaphore into a retired list instead of reusing a signaled semaphore and reset the command
  buffer/dirty upload flags. The Track 2 release/acquire ordering in `PhobosRunner.cpp`'s analog
  override publication is fixed too. The screenshot format comment now documents RGBA byte order
  (R in the low byte, `0xAABBGGRR`).
- **Verification:** `ps1-gpu` **5,485 checks / 0 failed in Vulkan mode** (all 63 baseline goldens
  unchanged and matching byte-for-byte in both modes; 5,310 checks / 0 failed in Software mode)
  including the new synchronize-flush and record-failure regression tests, dedicated Vulkan
  feature parity, GPU scanout parity across 10 15/24bpp/divider/disable/interlace cases,
  save-state wire and bidirectional cross-load parity, Run-Ahead 1/2 Software fallback/re-enable,
  and simulated device-loss/forced-check-failure fallbacks. **Khronos Vulkan validation layer
  (host Android SDK emulator layer supplied via `VK_LAYER_PATH`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`):
  0 validation errors** across the full `ps1-gpu --vulkan` run; output contains only two RADV
  non-conformant warnings and `ps1-gpu: 5485 checks, 0 failed`. `ps1-runahead` 238/238 in both
  modes; `ps1-recompiler` 162/162; `ps1-controller` 95/95; desktop `ctest` 13 tests (12 passed,
  `sgb-owner-files` skipped). Host benchmark (software → Vulkan, 200 × ~198.5k-pixel draws):
  textured triangle<12> 4/8/15bpp 191.42/190.92/177.17 ms → 110.47/110.84/112.74 ms
  (**1.57–1.73×**), triangle<6> 4bpp 188.08 → 109.39 ms (**1.72×**), shaded triangle<8>
  52.22 → 2.03 ms (**26×**), dither 68.77 → 2.25 ms (**31×**); textured speedup is bounded by
  the CPU cache-miss/cycle simulation required for exact `textureCycles` goldens.
  **Clang 23.1.7 ASan+UBSan** (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function
  -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm -asan-stack=0`;
  `ASAN_OPTIONS=detect_stack_use_after_return=0`): `ps1-gpu` Software 5,310/5,310,
  `ps1-controller` 95/95 and `ps1-runahead` 238/238 (Software and Vulkan) have zero
  ASan/UBSan findings; LSan is clean apart from the pre-existing 12×128 KiB `MemoryCard`
  `Writable` leak (`leak:ares::PlayStation::MemoryCard::MemoryCard`) and, in the Vulkan-mode
  runs only, RADV driver allocations of 2×128 B (`ps1-gpu`) / 6×128 B (`ps1-runahead`) in an
  unknown module from `realloc` with no Phobos frame (no Phobos leak). The ASan build directory
  was removed immediately after the runs. **Android:** both JVM suites
  (`:app:testLegacyDebugUnitTest` and `:app:testModernDebugUnitTest`) 110 suites / 858 tests /
  0 failures / 0 errors / 0 skipped each; `:app:assembleModernRelease` (NDK 28.2.13676358 /
  r28c) `app-modern-release.apk` **41,491,661 bytes**, SHA-256
  `5b4b856d2ba67ef683f569a243c14bf3d33f714482411018e1d9ff50344cf2f0`, versionCode `216406`,
  versionName `2.4.0-695-g0df5e2214`, embedded `lib/arm64-v8a/libphobos_android.so`
  21,576,624 bytes, SHA-256 `5f3ffa14516e47e8c0dc59eb9266bfdb44e7f3c697d527159d4fc129549797f2`,
  GNU Build ID `1e3d7b59ff085d64c695d5157568a43fba4a6041` (no Gradle daemon left).
  `.github/scripts/check-ps1-shaders.sh` passes (glslang 16.7.0; 8/8 SPIR-V modules valid
  for Vulkan 1.0). **Limits:** GPU rasterization at 1x is opt-in only; accurate per-dot scanout
  (`Pixel Accuracy`) stays CPU; Phase 2b landed above on the same branch (2×–4× dual-resolution
  scaling and PS1-only renderer/resolution UI), and the Track 5/5b progression was RP6-validated
  at `216411`.

## RP6 validation of `0df5e2214` — Track 2 input latency, controller feel and 120 Hz display (2026-12-25, `versionCode 216406`)

Post-commit RP6 validation of branch `feat/ps1-input-latency-feel` at `0df5e2214`
(`versionName 2.4.0-695-g0df5e2214`, APK 41,427,741 bytes, SHA-256
`1a800d467007e435be5b2e6ba931178a24ec8d3d73e39dc6af6383966b09bb3f`, embedded
`lib/arm64-v8a/libphobos_android.so` 21,430,656 bytes, SHA-256
`52d65e76f8e8ba3af80765a7deb452333625ffe0f22d5b5e8ee4a22c3b113b22`, GNU Build ID
`d99195368d666607cab7707e0278329d0dd11fba`; installed with `adb install -r`, data kept):
- **120 Hz default vs 60 Hz override A/B (MGS dock, sync_video=1, recompiler=1, RA0):**
  Pass A stayed on 120 Hz from the first sample to the end (20/20 timeline samples, zero
  mid-boot downshift; `mActiveModeId=2`, SF refresh period 8,333,333 ns), **59.89 FPS**,
  `AvgFrameTime 4.767 ms`, `Over20ms=0`, `avgFrameDelayUs 5,703`, `avgRunUs 4,718`,
  `marginUs 1,799`, 0 xruns (3 callback underruns); Pass B (60 Hz baseline) **59.824 FPS**,
  `AvgFrameTime 15.547 ms`, `Over20ms=15`, `avgFrameDelayUs 229.5`, `avgRunUs 15,443.5`,
  `marginUs 1,508.9`, 0 xruns (6 callback underruns), SF period 16,666,666 ns and 126/126
  intervals in the 16.67 ms bucket. (120 Hz present cadence splits across 8.35/16.70/25.05 ms
  buckets — documented honestly, not claimed jitter-free.)
- **Hybrid wait A/B at 120 Hz (MGS, RA1):** 0 µs: 59.874 FPS, `AvgFrameTime 12.223 ms`,
  `Over20ms=0`, 0 xruns/0 underruns, `avgFrameDelayUs 1,545.5`, `avgRunUs 12,538.1`,
  serialize/unserialize 321.1/290.6 µs. 500 µs: 59.889 FPS, `AvgFrameTime 12.566 ms`,
  `Over20ms=0`, 0 xruns/0 underruns, `avgFrameDelayUs 1,365.2`, `avgRunUs 12,841.7`,
  serialize/unserialize 321.2/281.4 µs. No measured FPS/pacing/audio benefit → **hybrid wait
  stays opt-in, default 0**.
- **End-to-end input latency probe (MGS, 120 Hz, `input_latency_log=1`):** RA0 button-press
  edges median `input->poll_us 6.911 ms`, `input->present_us 15.576 ms` (means 7.58/16.08 ms);
  RA1 button-press median `3.936 / 10.621 ms` (all-edge medians 3.0 ms better poll and
  7.381/15.611 → 4.332/13.961 ms present). Both probes: 0 dropped edges, 0 crashes, device
  stayed on 120 Hz; RA1 reduces median present latency vs RA0 by ~2.5 ms button-press
  (~1.7 ms all-edge) in this probe.
- **PS1 pause menu:** MGS shows `Analog Sensitivity=133%`, `Analog Deadzone=0%`,
  `Analog in Digital Mode` checked with descriptions. Full scroll of a non-PS1 (Game Boy)
  pause menu (40 unique UI texts across Save/Load, Boot, Controller, Touch, Display) has
  **zero** PS1-only tokens (`Analog Sensitivity`, `Analog Deadzone`, `Analog in Digital Mode`,
  `DualShock`, `PlayStation Settings`) — zero leakage.
- **Hygiene/lifecycle:** all passes 0 crashes/ANRs/tombstones, all `debug.phobos.*` properties
  cleared, 15/15 PS1 save-state files and 5/5 Game Boy state files hash-identical to pre-test,
  no user slot written, no Gradle daemon left, repo clean. The device screen was later put to
  sleep during cleanup and RP6 now shows its secure pattern keyguard; the user must enter the
  existing pattern on next wake. All logs/screenshots are outside the repo.

## RP6 validation of `0fc4c4e57` — CHD on-demand boot and PS1 fixes (2026-12-25)

Live RP6 validation of branch `fix/cdrom-chd-on-demand` at `0fc4c4e57` (build `versionCode 216402`,
also carrying reset-recompiler, async memory cards, frame delay and the PS1 GPU/CPU work):

- **Metal Gear Solid Disc 1 cold boot** (387 MB `.chd` on microSD, Interpreter, uncapped FF):
  **0 `PS1 Stall:` lines** (was `4318.3 ms + 8719.6 ms = 13.04 s`), **0 audio xruns** (was 2),
  Konami logo at **~6 s** (was ~19 s), **473–499 MB RAM** (was 1,158 MB, −685 MB), **181–194 FPS**
  (interpreted) / **215–392 FPS** (JIT; `Konami` at `t=6s` at `291.1 FPS`, `Alaska - Bering Sea`
  at `t=11s` at `250.5 FPS`).
- **Ape Escape** (CHD, JIT, uncapped FF): 0 stalls, **437.6 FPS peak**, **462–471 MB RAM**, crisp
  visuals.
- All `debug.phobos.*` properties cleared afterwards, Carousel restored, saves preserved.

## Serializer bulk-copy fast path and Run-Ahead JIT retention (2026-12-25, committed `adaca5699`; branch `fix/ps1-runahead-jit-retention`)

Follow-up to Track A (`6023be73f`, `versionCode 216403`).

- **RP6 hardware proof for `6023be73f` (`versionCode 216403`, Ape Escape, JIT, 60 Hz):**
  - **AAudio low-latency fast path LIVE:** `AudioTrack: createTrack_l: AUDIO_OUTPUT_FLAG_FAST successful; frameCount 0 -> 1536`, `AAudio: sampleRate=48000 framesPerBurst=192 bufferSize=384 bufferCapacity=1536 performanceMode=12 sharingMode=1 setBuffer=384` (**8.0 ms** device buffer, down from ~128 ms!). `AudioDiag` `ring avg=25–28%` (~16–18 ms), total audio lag ~160 ms → ~24–26 ms, `xruns=0`, `cbUnderruns=0` in steady play.
  - **`sync_video=1` vs `0`:** `sync_video=1` (default ON for PS1) ran `59.9–60.0 FPS`, `Over20ms=0`, `avgFrameDelayUs=7,417–8,287 us`, `marginUs=1,583–1,594 us`, `cbUnderruns=0`; `sync_video=0` showed slightly higher ring jitter (`avg=27–36%`, `cbUnderruns+1..3`).
  - **Run-Ahead bottleneck found:** `ra1_sync1` / `ra2_sync1` dropped to `31–37 FPS` / `23–29 FPS` because `nall::serializer` looped byte-by-byte over ~4.4 MB (`avgSerializeUs=14,200 us`, `avgUnserializeUs=9,048 us` = **23.2 ms** per frame on RP6!).
- **Serializer bulk-copy (`adaca5699`, `nall/nall/serializer.hpp`):** added `is_bulk_integral_v<T>` + `rawBytes()` using `memory::copy` for contiguous non-const, non-volatile little-endian integral arrays/spans (excluding `bool` and types with custom `serialize()`, with `<= ~u32(0)` byte-count fallback), preserving identical wire format and `integer()`'s whole-element zero-fill on mid-element `_source` truncation.
  - **RP6 validation (`versionCode 216404`, APK SHA-256 `21ad8615323a13df7b8ea9dd32973d2e1bb9ef86acf84638a33688a49db1b760`, Build ID `c8caf3b4ef48c9bd3da5c93d2359464640f92df`):** `avgSerializeUs 14,200 -> 266–388 us`, `avgUnserializeUs 9,050 -> 274–456 us`, combined `23.2 ms -> ~0.58 ms` (~40× faster).
  - Host `ps1-runahead` (state size unchanged at `4,421,117` bytes): `serialize` `3,060 -> 269–278 us` (~11.3×), `unserialize` `3,111 -> 114–126 us` (~27.4×), total `6.17 ms -> 0.39 ms`.
- **Four Run-Ahead JIT bugs exposed on RP6 `versionCode 216404` (`adaca5699`):**
  - `ra0_sync1` (Run-Ahead Off) steady `59.8–60.0 FPS`, `cbUnderruns+0`, `emits=2–550/s`.
  - `ra1_sync1` dipped to `54.7 FPS` (`emits=8,489–43,550/s`, `cbUnderruns+22/+20`): a full 64 MiB JIT-cache wipe whenever look-ahead emitted even one cold block.
  - `ra2_sync1` held `60.0 FPS`, then collapsed to `5.2 FPS` (`AvgFrameTime=149.05 ms`, `avgRunUs=194,042 us`, `emits=58,579/s > blocks=35,033`, `icacheClears=11`, RAM `609 MB`): libco stack return-address use-after-free (allocator released while the saved Run-Ahead stack held a raw JIT return address), plus a pre-emit budget death spiral (overlapping 256-word blocks emitted at every 4-byte offset before checking the 512-instruction yield / forced-sync budget) and a stuck `writeQueue.stalled` across restore.

- **Fix on branch `fix/ps1-runahead-jit-retention`, reviewed and RP6-validated at `0f60321b1` (`versionCode 216405`; results in the next section):**
  - Deferred code-pool recycle (`inCompiledCode` / `codePoolPinned`): `allocator.release()` never runs while a compiled JIT frame or the Run-Ahead libco stack snapshot is live; `initSectionTables()` keeps `sectionTableData`/`writePagesData` storage stable for suspended frames. `initSectionTables()` and `updateWritePage()` keep every `writePages` entry null while `inCompiledCode || codePoolPinned` and mark `writePagesRebuildPending`; `rebuildWritePages()` restores clean-page inline stores once the pinned compiled frame exits. `resetLifetimeState()` de-duplicates the CPU `unload()`/`power()` lifetime-field resets.
  - Exact per-block look-ahead retention (`beginLookAhead()`/`endLookAhead()`): retains unmodified RAM/BIOS blocks, drops only blocks whose restored RAM/ICache words differ (or all look-ahead emits when `fastBooted`/`ramLimit` changed); `serialization.cpp` clears `ioPoll` and non-busy `writeQueue.stalled` on restore. `endLookAhead(true)` derives `writeQueue.stalled` from the restored queue (a base state stuck `stalled=true` with empty `count|remaining` stays cleared); `endLookAhead(false)` clears non-busy stalled and `icachePoisoned`. The `PhobosRunner.cpp` `LookAheadGuard` now spans the look-ahead `for` loop and restore.
  - Pre-emit budget guard in `Recompiler::emit()` refuses blocks that cannot enter the yield/forced-sync window before `beginFunction()`/`totalEmits`, and `block()` cleans up an empty fresh section.
  - UBSan bounds fix: `cyclesAt[MaxBlock + 2]` covers `blockK <= MaxBlock + 1` and cold-exit `ce.index + 1`.
  - Host tests: `ps1-runahead` 238/238 checks (existing 88 parity checks + exact `4,421,117` B state size + 8 regression groups: unmodified retention, inline-store/SMC modified-RAM drops, deferred recycle across Event::Frame, 256-word NOP-slide budget guard, stuck `writeQueue.stalled` including a stuck base-state restore, real Event::Frame suspended JIT block, and the real Event::Frame suspended same-page SW page-table regression covering `writePages[P] == nullptr`, slow-path invalidation/new instruction and clean-page recovery); `ps1-recompiler` 162/162 checks; desktop `ctest` 11 passed + `sgb-owner-files` skipped (12 total).
  - Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm -asan-stack=0`; `ASAN_OPTIONS=detect_stack_use_after_return=0`): `ps1-runahead` 238/238 and `ps1-recompiler` 162/162, zero ASan/UBSan findings; LSan clean with only the pre-existing 12×128 KiB `MemoryCard` `Memory::Writable` buffer leak suppressed (`leak:ares::PlayStation::MemoryCard::MemoryCard`; `Writable` has no destructor and this branch does not touch it). Reverting the `writePages` guard makes the new regression fail (3 checks), confirming the test detects the bug.
  - Android checks on this uncommitted tree at `adaca5699`: `:app:testModernDebugUnitTest` 838 tests / 0 failures / 0 errors / 0 skipped across 106 suites; `:app:assembleModernRelease` `app-modern-release.apk` 41,415,501 bytes, SHA-256 `dbc68913b090fd9fbb7e407fa32507c85d54a7ee619ab0f2c1ec763007c9fd94`, versionCode `216404`, versionName `2.4.0-693-gadaca5699`, embedded `lib/arm64-v8a/libphobos_android.so` Build ID `7248dbc8017e0dfd3954b680e1c79592343a0613` (NDK 28.2.13676358 / r28c). A post-commit build gets `versionCode 216405`.

## RP6 validation of `0f60321b1` — PS1 Run-Ahead 0/1/2 and display refresh baseline (2026-12-25)

RP6 validation of branch `fix/ps1-runahead-jit-retention` at `0f60321b1` (`versionCode 216405`,
`versionName 2.4.0-694-g0f60321b1`; APK 41,415,505 bytes, SHA-256
`1dbb63d80e2afd4520b2bd229a612ff09e4785147f43a62e1f1fb136fa9b4c3d`; embedded
`lib/arm64-v8a/libphobos_android.so` GNU Build ID
`7248dbc8017e0dfd3954b680e1c79592343a0613`). Method: fresh app process per pass with
`debug.phobos.ps1.stats=1`, `debug.phobos.ps1.recompiler=1`, `debug.phobos.ps1.sync_video=1`
and `debug.phobos.ps1.runahead=0|1|2`; 8 s warmup after loading a heavy in-game state, then
~20 s measured windows (`Ape Escape` live 3D Spike gameplay save; `Metal Gear Solid` Disc 1
in-game dock state). All passes: crash buffer empty, zero `FATAL EXCEPTION`/`Fatal signal`/
`SIGSEGV`/`SIGABRT`/tombstone/ANR, PID unchanged, screenshots crisp and non-corrupted with
intact HUD; touched properties cleared and save states restored afterwards.

- **Ape Escape 0/1/2:** `59.90 / 55.25 / 37.38` mean FPS (min–max `59.9–59.9 / 54.0–55.9 /
  36.7–38.1`), `AvgFrameTime 9.63 / 18.15 / 26.82 ms`, `LongestFrame 16.9 / 20.2 / 33.9 ms`,
  `Over20ms 0 / 2 / 755`, `avgRunUs 9,599 / 18,110 / 26,763`, `avgFrameDelayUs / marginUs
  4,618/1,581 / 0/1,500 / 0/1,500`. JIT cache stayed retained in every pass: `resets=0`,
  `icacheClears=0`, `smc=0`, `overflow=0`, `vbaseDrops=0`, emits bounded ~142–168/s (contrast
  with `216404`: RA1 8,489–43,550/s; RA2 58,579/s, 5.2 FPS collapse). RA1/RA2 miss 60 FPS
  because the software-GPU Ape Escape view is compute-bound (two/three emulated frames exceed
  the 16.67 ms budget; resulting `cbUnderruns 609 / 2,162`, ring ~18%, device `xruns=0`). This
  is a material Run-Ahead limitation on heavy software-GPU scenes, not JIT thrashing.
- **Metal Gear Solid 0/1/2:** `59.88 / 59.90 / 59.90` mean FPS, `AvgFrameTime 7.69 / 8.73 /
  11.77 ms`, `LongestFrame 22.7 / 17.2 / 17.8 ms`, `Over20ms 11 / 0 / 0`, `avgRunUs 8,057 /
  8,682 / 11,787`, RA frame rate `60.0 / 60.0/s`, snapshot serialize/unserialize `289/282` and
  `267/254 µs`. JIT `resets=0`, `icacheClears=0`, emits bounded ~115/s, `xruns=0`,
  `cbUnderruns 14 / 0 / 0`. MGS holds 60 FPS at RA1 and RA2 with the JIT cache retained.
- **Display refresh baseline:** RP6 idle panel is `mActiveModeId=2`, `mActiveSfDisplayMode`
  refreshRate `120.00001 Hz` (supported modes `60.000004 / 120.00001 Hz`). During every Phobos
  PS1 pass the runner logged `PhobosDisplay: preferredDisplayModeId=1 (60.000004 Hz) for content
  60.0 Hz`, and `dumpsys display` confirmed `mActiveModeId=1` / `60.000004 Hz`; SurfaceFlinger
  latency on the Phobos SurfaceView had SF period `16,666,666 ns` and actual-present deltas mean
  and median `16.714 ms` (min 16.709, max 16.720, 125/125 intervals within 15.5–17.8 ms). This
  confirms the old 120 → 60 Hz downshift was active, doubling latch quantization/scanout period.

## PS1 end-to-end input latency and controller feel (Track 2, 2026-12-25, branch `feat/ps1-input-latency-feel`, committed `0df5e2214`)

Track 2 work on branch `feat/ps1-input-latency-feel` (base `0f60321b1`; committed `0df5e2214`;
RP6-validated at `versionCode 216406` — results above):

- **PS1 DualShock controller feel (DuckStation parity, PlayStation-only):**
  `ares/ps1/peripheral/dualshock` maps each stick axis independently with an optional smooth
  per-axis deadzone `(|v|-dz)/(1-dz)` and sensitivity (default **133%**, range 100–150%), exact
  neutral `128`, clean `0..255` clamping and **no circular clamp** (square-gate corners remain
  reachable; diagonal `(0.707, 0.707)` at 133% reaches ≥247 / ≤8). New PlayStation-only
  `DualShock` menu items (strictly inside the PlayStation guard, zero leakage to N64/PSP/SNES):
  `Analog Sensitivity` (100/110/120/125/133/140/150%), `Analog Deadzone`
  (0/5/10/15/20/25/30%, default 0%) and `Analog in Digital Mode` (default on: with the DualShock
  in Digital mode, left-stick deflection past the crisp 0.5 processed threshold drives D-pad
  bits OR'd with physical D-pad with opposite-axis safety; Analog mode keeps pure analog axes
  with zero ghost D-pad). Settings `ps1_analog_sensitivity`, `ps1_analog_deadzone`,
  `ps1_analog_in_digital` persist and apply live through JNI without restarting the game. ADB
  overrides: `debug.phobos.ps1.analog_sensitivity`, `.analog_deadzone`, `.analog_in_digital`
  (unset/empty keeps the SettingsStore value; active load-time overrides are tracked per field
  and preserved when another feel control changes live).
- **Android input micro-latency cleanup:** `GameInputState` hot path no longer allocates per
  motion event (hotkey axis tokens use reusable primitive `IntArray`s plus previous-token
  comparison instead of `toSet()`/list boxing, axis digital latch is an `Int` bitmask,
  `InputBindings.axisFor` indexes a primitive single-bit array), `MainActivity` checks whether
  a capture is active before allocating its axis reader, and `GameInputState.push()` skips
  identical `(lx, ly, rx, ry, buttons)` states while `reset()` invalidates the cache and
  releases active state to neutral; `releaseAllButtons()` clears buttons, sticks and the
  axis-digital latch unconditionally so focus/pause transitions can't stick. Hardware event →
  native atomic dispatch is unchanged (no Compose/VSync hop).
- **High-refresh integer-multiple display mode:** `DisplayRefresh.selectMode` now prefers the
  highest clean integer multiple of content rate within 0.5% tolerance: it accepts RP6
  `120.00001 Hz` for `60.0 Hz` and real PS1 NTSC-I `59.940052 Hz` / NTSC-P `59.826098 Hz`
  (~0.10% / ~0.29% from 2x), rejects PAL-I `50.003429 Hz` / PAL-P `49.764559 Hz` (~17% off
  120 Hz, never selects 120), breaks same-k ties by closest error then higher refresh/mode id,
  and falls back to the previous closest-mode behavior. Enabled by default for PlayStation in
  `EmulatorScreen` and overridable with `debug.phobos.display.prefer_high_refresh=0|1` for paired
  RP6 A/B. This directly targets the measured 216405 120 → 60 Hz downshift; paired RP6 A/B
  pending.
- **Opt-in hybrid pre-run wait and latency telemetry:** `PhobosRunner` adds
  `debug.phobos.ps1.hybrid_wait_us` (`0..2000`, default 0; sleeps to `target - wait`, then
  yield/clock-checks the final slice with a deadline check and iteration cap) and
  `debug.phobos.ps1.input_latency_log` (`0|1`, default 0; records `CLOCK_MONOTONIC` µs at
  `setInput` change arrival, the next `DualShock::readPad` poll hook, and `video()` present
  completion after `unlockFrame`, logging per-edge
  `PS1 InputLatency: seq=… buttons=… axes=… input->poll_us=… input->present_us=…`). Both are off
  by default; the latency gate uses acquire/release atomics only (no `root` dereference on the
  UI thread: set true only after PlayStation root load and hook installation, cleared false
  before root teardown on unload). Track 6b extends the probe with Android `KeyEvent`/
  `MotionEvent.eventTime` -> JNI arrival `eventAgeUs` logging, zero per-event allocation and
  skipped entirely when the probe is off.
- **Host checks:** new `tests/ps1-controller` (`ps1-controller`, 95 checks: 100/133/150%
  mapping, 0/15/30% deadzones, neutral 128, clamping, square-corner diagonal, digital-mode
  stick→D-pad + opposite-axis safety, analog-mode zero ghost D-pad); `ps1-runahead` 238/238,
  `ps1-recompiler` 162/162; desktop `ctest` 13 tests (12 passed + `sgb-owner-files` skipped by
  design); Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined
  -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm
  -asan-stack=0`, `ASAN_OPTIONS=detect_stack_use_after_return=0`): `ps1-controller` 95/95 and
  `ps1-runahead` 238/238, zero ASan/UBSan findings, only the pre-existing 12×128 KiB `MemoryCard`
  `Writable` LSan leak suppressed.
- **Android checks:** `:app:testLegacyDebugUnitTest` and `:app:testModernDebugUnitTest` each
  110 suites / 858 tests / 0 failures / 0 errors / 0 skipped (new `Ps1ControllerSettingsTest`,
  `Ps1ControllerMenuTest`, `GameInputStateTest`, `DisplayRefreshTest`); `:app:assembleModernRelease`
  `app-modern-release.apk` 41,427,737 bytes, SHA-256
  `8b011c8735a3bcee3019734acefde5551f509ce3d38ad4a8a42f35be4c8ef729`, versionCode `216405`,
  versionName `2.4.0-694-g0f60321b1`, embedded `lib/arm64-v8a/libphobos_android.so` GNU Build ID
  `d99195368d666607cab7707e0278329d0dd11fba`. RP6 validation of the post-commit APK
  (`versionCode 216406`, `0df5e2214`) is recorded above: 120 Hz locked 20/20 samples, controller
  feel/pause menu, hybrid wait (kept off, 0), and input latency probe.

## PS1 input/audio latency: AAudio callback, sync present, adaptive frame delay, Run-Ahead (2026-12-25, branch `perf/ps1-input-audio-latency`, committed `6023be73f`)

Reviewed PASS (`bac57ad7-591c-417e-a177-a15e1a3e91b7`, R1+R2) and validated on RP6 (`versionCode 216403`, results above).

- **Android AAudio low-latency callback (`PhobosHostAndroid.cpp`, `PhobosHost.hpp`, desktop host):**
  the stream now uses `AAUDIO_SHARING_MODE_SHARED` + `AAUDIO_PERFORMANCE_MODE_LOW_LATENCY` with a
  real-time data callback and an error callback (reopen on disconnect/error via `audioPoll()`),
  replacing the blocking-write stream that logged `AUDIO_OUTPUT_FLAG_FAST denied by client ...
  TRANSFER_SYNC`. Buffer size is 2 bursts instead of the old 32 bursts (~6144 frames = ~128 ms;
  2 bursts remain, removing ~118–120 ms); open logs actual `sampleRate`, `framesPerBurst`, `bufferSize`, `bufferCapacity`,
  `performanceMode`, `sharingMode`. `closeAudio()` still stops and waits for terminal state.
- **Lock-free audio ring (`PhobosRunner.cpp`):** single-producer/single-consumer ring of atomic
  float samples, 64 ms stereo capacity (6144 floats, was 125 ms), rate-control target 1/3
  (~21 ms, was 25% of 125 ms = ~31.25 ms); the AAudio callback pulls with atomics only (no mutex,
  no allocation), zero-fills a shortfall, counts callback underruns, and emits primed silence on
  start/resume. `setPause()`/`unloadSystem()` stop and wait out the Android callback before
  clearing the ring; the next load restarts the stopped stream lazily; desktop keeps the SDL
  `writeAudio()` thread path (unchanged API additions are no-ops). `AudioDiag` logs `ring`, `avg`,
  `xruns`, `cbUnderruns` and `trim` once/sec from the emulation thread.
- **Per-Screen synchronous presentation (`ares/ares/node/video/screen.*`):** opt-in atomic
  `setSyncPresent(bool)` (default false, so all other cores are untouched); `frame()` swaps under
  `_mutex`, releases it, then calls `refresh()`, which converts and calls `platform->video()`
  without holding `_mutex` — no lock-order cycle with the runner's `windowMutex` (no windowMutex
  holder takes `runMutex`/`systemMutex`). PlayStation opts in at load (default ON); Android
  `debug.phobos.ps1.sync_video` (`0`/off/false turns it off for the RP6 A/B). The Screen's idle
  thread stays alive and joins normally on unload; pause/surface-destroy/rotation were audited.
- **Adaptive frame delay (`PhobosRunner.cpp`):** jitter margin is now adaptive within `[1500,
  4500] us`: an EWMA (0.15) of sleep wake-up overshoot and positive run-cost excess widens it
  smoothly (a quiet JIT stays near ~1.5 ms; a busier interpreter widens), decaying back and
  resetting on overrun/pause/reset. The one-time synthetic `Over20ms` on the first delayed frame
  after warmup is fixed by skipping that phase-shift interval. Under `debug.phobos.ps1.stats=1`,
  `PS1 Loop Stats:` logs avg `frameDelayUs`, avg `runUs`, `marginUs`, and when Run-Ahead is active
  `runAheadFrames` + avg `serializeUs`/`unserializeUs`.
- **PS1 Run-Ahead (`PhobosRunner.cpp`, `ares/ps1`, `nall/nall/serializer.hpp`, Kotlin/JNI):**
  - Settings: `ps1RunAhead` in `SettingsStore` (0 Off default, 1, 2; setter/read clamp 0..2);
    `PhobosCore.setPs1RunAhead` / JNI / `PhobosRunner::setPs1RunAhead` apply live at the frame
    boundary; PlayStation Settings in `EmulationMenu.kt` has a Run-Ahead dropdown (Off / 1 Frame /
    2 Frames, beside CPU Recompiler; zero leakage elsewhere); Android
    `debug.phobos.ps1.runahead` (`0|1|2`) overrides for the load. New
    `Ps1RunAheadSettingsTest` (5 tests).
  - Loop: inside `runMutex`, when PlayStation is running, not paused/reset/fast-forward/slow
    motion/load boost and Run-Ahead > 0: real frame runs with `setRunAhead(true)` (video
    suppressed; audio produced once because `Audio::Stream::frame` now checks separate
    `runAheadAudio()`), then real audio is flushed immediately; snapshot via
    `PlayStation::system.serializeInto(reusedWriter, false)`; look-ahead frames 1..N-1 suppress
    video, frame N calls `screen->frame()` with `setRunAhead(false)` and presents; all look-ahead
    frames set `setRunAheadAudio(true)` so audio streams' resampler state does not advance; restore
    with `root->unserialize` via a zero-copy `serializer::setReadingFrom` reader; global flags reset
    after the block and in `unloadSystem()`. `checkPs1MemoryCards()` runs after the restore (never
    on look-ahead state).
  - Core safety: `System::serializeInto` refactors `serialize(bool)` so the writer buffer is
    reused with no per-frame allocation after warmup; `preserveRecompilerCacheOnUnserialize` skips
    CPU `recompiler.reset()` during run-ahead restore, and the runner resets the cache after restore
    only if look-ahead emitted/recycled blocks (so no look-ahead code survives in the base cache);
    GPU `serialize` synchronizes the renderer before snapshot/restore, locks `vram.mutex` around
    `s(vram)`, and keeps the renderer worker alive for run-ahead (`scheduler.getSynchronize()`
    false) while the full save-state path still calls `renderer.power()`.
  - Host correctness: new `tests/ps1-runahead` (`ps1-runahead`, 88 checks) compares semantic
    state (component bytes with only the coroutine stack region masked), presented-frame count and
    exact audio sample sequence for JIT and interpreter at 1 and 2 look-ahead frames, from a shared
    base snapshot; all pass. Host timing per snapshot: serialize ~2.8–3.1 ms, unserialize
    ~3.1–3.2 ms (x86-64 host, not RP6).
- **Checks:** desktop `cmake --build build/linux-x64`, `ctest` 12 tests: 11 passed,
  `sgb-owner-files` skipped by design; `ps1-runahead` 88/88 checks. Android JVM
  `:app:testModernDebugUnitTest`: 838/838 across 106 suites (`Ps1RunAheadSettingsTest` 5/5).
  `:app:assembleModernRelease` on this uncommitted working tree over `0fc4c4e57`:
  `app-modern-release.apk` **41,395,201 bytes**, SHA-256
  `97fafd13de4c2517327a62269baaa8d87118dd0185ff6f642ca20ff7421b76a8`, versionCode `216402`,
  versionName `2.4.0-691-g0fc4c4e57`, `libphobos_android.so` BuildID
  `cca526024dc7f6d2bee6bb2354ffbf7356f671f3`. This tree was superseded by the serializer and
  JIT-retention commits and RP6 `versionCode 216403` / `216404` / `216405` validations above.
- **Limits:** this 2026-12-25 implementation entry originally had no device end-to-end
  input-to-present measurement; the RP6 Track 2 validation above now records it (`input->present`
  median 15.6 ms button-press RA0 / 10.6 ms RA1). A/B properties are
  `debug.phobos.ps1.sync_video=0`, `debug.phobos.ps1.runahead=0|1|2` (and Track 2's feel/display
  properties); Run-Ahead's extra emulated frames plus snapshot cost may not fit the frame budget
  in the interpreter at 2 frames (description recommends CPU Recompiler). Desktop SDL audio
  behavior is unchanged apart from the shared lock-free ring/atomic underruns.

## PSP Vulkan transform/fog cache and projective `q <= 0` fix (2026-12-24)

From the *007: From Russia with Love* GE/Vulkan audit (see [psp-gpu-renderers.md](psp-gpu-renderers.md)):

- **Fixes:** fast mode's `GPU::transformed()` compares PRIM-owned `weights`, `textureWidth`,
  `textureHeight` and `vertexColor` against the kept `Transform` (set after `transformKept()`
  without bumping the serial, reusing stale `Transformed` blocks); `GPU::kept()` compares
  `depthRange` and `fog`; `draw.frag`/`shaders.hpp` hold coordinates at `HeldCoordinate` for
  projective `q <= 0`/NaN (3D sprites' separate GPU path unchanged, noted in
  `psp-gpu-renderers.md`); boxed suspect textures re-watch full-source boxes.
- **Checks:** five new `tests/psp/gpu.cpp` groups (transform field switches, `FOG_ENABLE` and
  3D→2D `depthRange` toggles, `q = -1, 0` sampling) fail before and pass after; full
  `tests/psp/run-tests.sh` 686/686; shader check clean (`glslang 16.6.0`, 18 modules valid).

## PS1 GPU Milestone 0, Tier 1a and Tier 1b (2026-12-24)

The PS1 software GPU gained a golden parity harness, gated statistics and Tier 1 rasterizer/scanout
optimizations (`ares/ps1/gpu`, `ares/ps1/dma/dma.cpp`, `tests/ps1-gpu`).

- **Golden harness and stats:** deterministic uploads/copies/fills/primitives/scanout,
  save-state round trips, DMA `canSkipWait` and threaded stress cover the GPU; 63 baseline goldens
  stay byte-identical. `PHOBOS_PS1_GPU_STATS=1` (Android `debug.phobos.ps1.gpustats`, also
  redirecting core stderr; disabled loads clear the env) reports wait/loop counters, silent off.
- **Tier 1a:** hybrid bounded-spin + `std::atomic::wait` renderer synchronize, per-primitive draw
  completion, exact chunked `stepFill`, deferred render snapshots, hoisted invariants and
  single-channel DMA fast path; renderer queue 4096 with backpressure. Host microbenchmark: 200
  full 1 MiB fills 93–96 ms → 4.3–4.4 ms (~21×); 1M no-op GP0 words ~1.8×.
- **Tier 1b:** inline bit-exact `Color::from16()` (removed 192 KiB table), rasterizer spans
  specialized by depth/semi/dither/mask with hoisted texture/CLUT/window/dither state and packed
  modulation/clamp/to16, exact 17-pixel lookahead `writeSpan` fast path, incremental 20-bit edge
  stepping, and ARM64 NEON/portable 8-pixel 15/24bpp compact scanout with wrap splitting,
  divider expansion and `readRGB24`. All 63 goldens unchanged; `ps1-gpu` 5,310 checks (3,331
  differential rasterizer cases + 30 scanout checks). Host microbenchmark: `triangle<12>` 4/8/15bpp
  1.85–1.96×, `triangle<6>` 1.72×, `triangle<8>` shade 6.42× / dither 4.86×, compact scanout
  15/24bpp 2.62×/2.41×. `Thread::synchronize`/`SyncQuantum` cadence unchanged.
- **Limits:** host/desktop microbenchmarks only (the code was in the RP6-validated build
  `0fc4c4e57`, but no device microbenchmark or GPU timing claim). ARM64 NEON was compiled and
  instruction-verified but not microbenchmarked on device. Precision timing/cadence changes,
  Vulkan GPU offload and RP6 GPU profiling remain open (Task 64).

## PS1 R3000A SLJIT recompiler — Task 63 (2026-12-24)

The PS1 CPU now has a block-level R3000A SLJIT recompiler (`ares/ps1/cpu/recompiler.cpp`,
`recompiler-ipu.cpp`, behind `Accuracy::CPU::Recompiler` and `option("Recompiler")`), with the
interpreter kept as a fallback. Milestones 2A.1–2A.4b and a `CodeMemory = 64_MiB` follow-up
are merged.

- **Architecture:** unified PSP/N64-style block recompiler with direct inline KUSEG/KSEG0 RAM
  and scratchpad loads/stores guarded by a 4 KiB `writePages[512]` SMC table; compact
  1,920-slot `sectionTable` and 64-bit `codeLines` bitmap; BIOS `FlushCache()` exemption
  (`icachePoisoned`); exact inline `icache.lines[L]` tag/valid checks matching `fetchSlow()`
  (including disabled-icache fills and BIOS mirrors); native `MULT`/`MULTU`/`DIV`/`DIVU` with
  exact cycle tracking, `LWC2`/`SWC2` and in-block GTE commands with pipeline/latch/`LZCR_DELAY`
  parity; compile-time static load-delay tracking, block-level cycle batching and patch-free
  tail-chaining; `CodeMemory` raised to 64 MiB. `<profileable android:shell="true"/>` in
  `AndroidManifest.xml`.
- **UI and overrides:** PS1-only in-game `PlayStation Settings → CPU Recompiler` toggle
  (default ON, `ps1Recompiler` setting; zero leakage to N64/PSP or the global emulation
  settings screen); load-time sync + `PhobosCore.setPs1Recompiler`; Reset System re-applies it
  (2026-12-25, see below); per-load Android override
  `debug.phobos.ps1.recompiler` (`off`/`false` forces interpreter, `1`/`on`/`true` forces JIT,
  unset/""/"0" defers to the setting); `debug.phobos.ps1.stats=1` gates a per-second
  `PS1 JIT Stats:` log. New `Ps1RecompilerSettingsTest` (4 tests).
- **Verification:** `tests/ps1-recompiler` 162/162 checks (differential CPU/COP0/GTE/RAM/
  scratchpad/mulDiv/onDieHalf parity + bounded cycle progress); 4 ~200k-instruction host
  benchmarks (ALU 9.16×, scratchpad 4.95×, mixed RAM 9.64×, mixed RAM+GTE 5.57×). RP6 paired
  A/B (uncapped FF, pre-R2 APK): *Ape Escape* median 157.2 → 215.9 FPS (+37.3%; PS1 CPU ~50%
  → ~18.5%), *Metal Gear Solid* disc 1 165.5 → 304.7 FPS (+84.1%). Raising `CodeMemory`
  16→64 MiB stopped code-cache reset thrash on *Metal Gear Solid* (277.9 FPS median) and
  *Ape Escape* (215.0–226.7 FPS median). JIT↔interpreter save-state cross-load clean.

## PS1 reset recompiler, async memory cards, latency and boot-stall audit (2026-12-25)

Follow-up on the PS1 Reset System, memory-card and latency report (`PhobosRunner.cpp`, Kotlin UI;
no `ares/ps1` change):

- **CPU Recompiler on Reset System:** the reset path now applies `ps1RecompilerSetting` (with
  the Android `debug.phobos.ps1.recompiler` override still authoritative) through
  `::ares::PlayStation::option("Recompiler", ...)` before `localRoot->power(true)` and logs
  `PlayStation: CPU recompiler on reset: JIT|interpreter`. `EmulationMenu.kt`, `PhobosCore.kt`
  and the `MainViewModel` deferred toast now say "Takes effect after Reset System or reloading
  the game", matching N64; the PS1 toggle stays inside `if (systemName == "PlayStation")`.
- **PS1 memory-card writes off the emulation thread:** `checkPs1MemoryCards()` still compares
  and copies the 128 KiB card on the emulation thread, but `Ps1CardWriter` performs the atomic
  temp-file + `fflush` + `fsync` + `rename` (and Windows `_commit`/`std::filesystem::rename`)
  on one background thread. Latest pending write per port wins; a failed write leaves
  `card.saved` unchanged so it retries; a per-load session counter stops a stale write from
  marking a new game's card saved. Pause/unload drop queued snapshots, wait out an in-flight
  write, then write the live card synchronously; `unloadSystem()` joins the writer on both the
  clean and abandon paths.
- **PS1 input latency (auto frame delay):** only on PlayStation during steady non-fast-forward,
  non-slow-motion play (warm after 3 frames; off during pause/reset/fast-forward/load boost and
  every other core), the loop sleeps before `run()` at
  `nextDeadline - (estimated run cost + 1.5 ms margin)`, keeping the existing absolute
  `frameDeadline` advance/wait/snap unchanged. The cost estimate rises immediately on a spike
  and resets to zero delay when a frame overruns a period. This shifts frame production from
  the start of the period to just before its deadline so inputs arriving during the sleep land
  in that frame; desktop build verified at the time. The follow-up
  `perf/ps1-input-audio-latency` branch adds the adaptive jitter margin, warmup interval fix
  and stats; validated on RP6 at `versionCode 216403` (see above).
- **Audio diagnostics and buffer headroom:** `AudioDiag` no longer reads non-atomic
  `audioRingSize` outside `audioMutex`; it logs the atomic snapshot at the post-write phase plus
  the rate control's `avg` smoothed fill (`audioSmoothedFill`). The observed
  `ring=6420/12000 (54%) trim=-0.022%` is not a control-loop bug: the 125 ms ring sawtooths from
  the audio thread's 1024-frame drain/write phase, the snapshot is the post-write high point,
  while `trim=-0.022%` corresponds to the controller's smoothed fill ≈26% (target 25%). The
  25% target is a 31.25 ms cushion vs a 16.67 ms 48 kHz frame (one late 60 Hz frame); the
  follow-up branch replaces the AAudio write path/ring/target with a lock-free 64 ms ring at
  1/3 (~21 ms) and an AAudio callback (validated on RP6 at `versionCode 216403`, 0 audio xruns).
- **Video thread:** `ares::Video::Threaded` adds a non-blocking `Screen` handoff thread
  (`Screen::frame()` swaps buffers and notifies; `Screen::main()` converts and calls
  `platform->video()`); it stays the default for every core, with PlayStation opting into the
  per-Screen synchronous path on the follow-up branch (RP6-validated at `versionCode 216403`).
- **Boot freeze audit and live RP6 proof:** the static audit found the emulation thread's synchronous
  memory-card `fsync`/`rename`/`directory::create` on scoped storage (now moved to the writer)
  and the disc image's `nall::vfs::cdrom::wait(offset)` path: `loadChd()` preloaded the whole
  disc on a helper thread and `wait()` blocked the emulation thread until `_loadOffset` passed
  a requested sector, so an early high-LBA seek waited for LZMA decoding of preceding disc
  data. On RP6 build `76d89978f` (`versionCode 216401`, `debug.phobos.ps1.stats=1`,
  `ps1Recompiler=off`, `bench.ff=1`, *Metal Gear Solid [Disc 1].chd* cold boot from microSD):
  `00:18:38.560` `MIA: Successfully loaded medium .../Metal Gear Solid [Disc 1].chd`;
  `00:18:44.321` `Saves: wrote PS1 memory card 1` (thread 19381); `00:18:48.703`
  `PS1 Stall: run=4318.3ms checkCards=0.0ms frames=109 ff=1`; `00:18:48.721` `Saves: wrote PS1
  memory card 2` (thread 19381); `00:18:57.566` `PS1 Stall: run=8719.6ms checkCards=0.0ms
  frames=28 ff=1`; immediately after the second stall (19.0 s post-open) the Konami logo appeared
  at 185.0 FPS with 0 stalls thereafter. The async writer kept `checkCards=0.0ms`; the remaining
  4.32 + 8.72 = 13.04 s CHD preload stall is fixed by the on-demand `cdrom.hpp` change below.
  Reset System OFF→ON→OFF was verified; `AudioDiag` reported avg=25% with zero play xruns.
  GPU renderer synchronization (`Renderer::synchronize`, `fifo.write` retry), DualShock watchdog,
  Timer/VBlank and `Event::Frame` were also audited; none is wall-clock based or unbounded except
  the renderer waiting on its own worker. Under `debug.phobos.ps1.stats=1` the loop now logs
  `PS1 Stall: run=...ms checkCards=...ms frames=... ff=...` for any >250 ms `run()` or
  card-check spike (zero overhead off).
- **Checks:** desktop build + `ctest` 9/9 passing (`sgb-owner-files` skipped by design);
  `ps1-recompiler` 162 checks and `ps1-gpu` pass; Android `:app:testModernDebugUnitTest`
  833/833 across 105 suites (`Ps1RecompilerSettingsTest` 4/4); modern release APK
  `app-modern-release.apk` 41,389,421 bytes, SHA-256
  `b17daa775b8ec23ec2d7d56136992add136aafb0cefe9287c4cb043ed64b1bf0`, versionCode `216400`,
  versionName `2.4.0-689-gd8c174634`, `libphobos_android.so` BuildID
  `8d328967ac9d8a9df5fe5dd018a25a17fd91fbb1`. RP6 proof used build `76d89978f` (`versionCode
  216401`). The CD-ROM fix below was then RP6-validated at `0fc4c4e57` (`versionCode 216402`):
  see the RP6 validation section above (0 stalls, Konami ~6 s, 0 audio xruns, 473–499 MB).

## VFS CD-ROM CUE wait race and CHD on-demand decoding (2026-12-25)

Branch `fix/cdrom-chd-on-demand` (`nall/nall/vfs/cdrom.hpp`, `nall/nall/decode/chd.hpp`,
`tests/cdrom`, `CMakeLists.txt`; **RP6-validated in build `0fc4c4e57`, `versionCode 216402`**):

- **Root cause (RP6 proof above):** `loadChd()` decompressed the whole disc sequentially on a
  helper thread into a ~700 MB 2448-byte-per-sector `_image`; `wait(offset)` blocked the
  emulation thread until `_loadOffset` passed an early high-LBA seek, freezing *Metal Gear
  Solid* for 4.32 s and 8.72 s (13.04 s total) after `MIA` load. Its `_wantNotify` relaxed store
  / `_loadOffset` acquire-release pair also had an ARM64 lost-wakeup race when a waiter checked
  the predicate after the loader skipped notification.
- **CUE loader:** unchanged sequential thread and byte-for-byte image layout, `loadSub()`
  overlay and `patchSbi()` behavior; wait/loader handshake now serializes `_cancelled` and
  `_loadOffset` state under `_mutex` with a condition-variable predicate and notifies after every
  advance/finish. The fast path keeps an acquire load of `_loadOffset`. The destructor cancels
  under the mutex, notifies and joins (default `thread::join()` handles an unspawned thread).
- **CHD loader (on demand):** `loadChd()` builds the same `CD::Session`, subchannel array and
  size mapping, but creates no preload thread and allocates no `_image` until `data()`/`write()`.
  It keeps only the compact 96-byte/sector subchannel buffer (~25× smaller than the raw image),
  a 16-sector recent-frame cache, and decodes requested disc LBAs via `CHD::read(lba)` (the old
  `lbaFileBase` sequence equals the disc LBA for every index, so track/index/gap mapping is
  unchanged). MODE1 2048-byte frames regenerate the exact sync/MSF/mode-1/RSPC bytes; raw/audio
  frames use the same byte copy/swap; lead-in/lead-out and gap sectors are zeros. Byte-by-byte
  `read()` reuses the active 2352-byte frame without locking or allocating; bulk `read(span)`
  copies whole sectors. `data()` materializes the identical full image for rare raw-pointer
  callers, and `write()` materializes before writing, preserving old semantics.
- **CHD hunk cache:** `Decode::CHD` keeps 4 recently used hunks (LRU) instead of one, preventing
  repeated hunk decompression when audio/data reads alternate; `chd_read` failures return empty
  instead of using a stale hunk buffer.
- **Caller audit:** `mia/medium` (PlayStation, Neo Geo CD, Mega CD, PC Engine CD, Saturn, Arcade,
  Mega LD, PC Engine LD), `ares/ps1/disc` (+ konami-gv), `ares/ng/disc`, `ares/md/mcd`, and
  `ares/pce/pcd` all seek/read via `vfs::file`; only the PS1 `.exe` executable-disc path calls
  `data()`, and that file is `vfs::memory`, not `cdrom`.
- **Tests:** new `tests/cdrom` host suite (ASan+UBSan, `PHOBOS_DESKTOP_TESTS` target `vfs-cdrom`;
  `ctest` name `vfs-cdrom`): 133 checks pass, generating a tiny uncompressed CHD v5 fixture at
  runtime (2 tracks: MODE1 data + AUDIO with in-file pregap, 4-frame padding and out-of-file
  postgap; high-LBA and alternating reads, byte/span crossing, generated subchannel decode,
  `.sub`/`.sbi`, `data()` parity, `write()`, DVD rejection) plus CUE load/overlay parity and
  concurrent wait/read/cancel stress. Desktop `cmake --build build/linux-x64`, `ctest` 11/11
  passing (`sgb-owner-files` skipped by design). Android `:app:testModernDebugUnitTest`
  833/833 across 105 suites; `:app:assembleModernRelease` `app-modern-release.apk` 41,426,948
  bytes, SHA-256 `c4120b97561dac40b2cbcaf2a572b548dd73b2f7e01358f9289d2b09b498ed31`,
  versionCode `216401`, versionName `2.4.0-690-g76d89978f`, `libphobos_android.so` BuildID
  `eaf7e5507d89aefa0723584570aa8f68bc8a68ec`.
- **RP6 observation addressed on the follow-up branch:** on RP6 *Ape Escape* (60 Hz) JIT
  reported `Over20ms=0` (16.8–19.8 ms) while interpreter had `Over20ms=2..9`
  (`LongestFrame=23.7–24.5 ms`, `xruns+0`, `avg=25%`) with `ps1FrameDelayMarginUs=1500`;
  the follow-up `perf/ps1-input-audio-latency` branch makes the margin adaptive
  (`[1500, 4500] us`) and fixes the first-delayed-frame metric artifact (see the top section).

## Non-N64 headroom sweep and Pixel Accuracy default ON — 2026-12-23

The RP6 headroom and accuracy-defaults sweep measured all 23 available non-N64 systems:
every system runs at ≥1.9× its target with the fast defaults (closest: Mega 32X 1.92×,
GBA/Mega CD 2.13×; PS1 *Metal Gear Solid* ≈3× steady). Full methodology and tables:
[performance-audit.md](performance-audit.md#2026-12-23-rp6-non-n64-headroom-and-accuracy-defaults-sweep).

- **Pixel Accuracy now defaults ON** for SNES (dot-based PPU), GBA and WonderSwan/WS
  Color/Pocket Challenge V2, exposed as Settings → Video "Pixel Accuracy" (applies on the
  next game load). Measured cost on the RP6 (uncapped FF, 2× interleaved A/B): SNES −50.4%
  FPS (395.1→196.2), GBA −7.9% (117.7→108.3), WonderSwan Color −50.0% (637.9→318.7); every
  system keeps ≥1.81× headroom accurate. SNES save states made with the scanline PPU are
  rejected while Pixel Accuracy is ON (`ares/sfc/system/serialization.cpp` records
  `ppu.accurate`); turn the setting off, reload the game, then load the state.
- **`PROFILE_PERFORMANCE` vs `PROFILE_ACCURACY`:** `PROFILE_PERFORMANCE` stays default;
  `-Pphobos.profileAccuracy=ON` opts into the accurate PCE and SNES coprocessor paths. Cost:
  PCE −25.4% (271.9→202.7), PCE CD −33.4% (146.0→97.3; 1.62× headroom), SNES 0.0% without
  coprocessor (special-chip ROMs unmeasured). `PHOBOS_PROFILE_ACCURACY` is always defined.
- **Benchmark overrides:** `debug.phobos.bench.ff` latches uncapped fast-forward per session;
  `debug.phobos.accuracy.{sfc_ppu,gba_px,ws_px}` override per load ("1"/"on"/"true" forces
  on, "off"/"false" forces off, unset/""/"0" defers to the setting).
- **Limits:** one ROM per system (Arcade unsupported, ZX folder empty, SNES special-chip ROMs
  unmeasured); the sweep surfaced the GBA RTC and PSP *007* bugs, both since fixed.

## GBA S-3511A RTC rollover fix — 2026-12-23

The GBA's S-3511A RTC (`ares/component/rtc/s3511a/s3511a.cpp`) and the WonderSwan core's copy
(`ares/ws/cartridge/rtc.cpp`) had a month-index bug confirmed in *Pokémon Unbound*: a
12-element days-in-month table was indexed by the one-based BCD `month()`, shifting
January–September by one month and reading out of bounds for October–December (dates reached
"October 81, 2026").

- **Fixes:** decode the BCD month before indexing (corrupted month falls back to 31 days and
  resets to January at rollover); leap years from `BCD::decode(year()) % 4 == 0` (exact through
  2099, fixing 2000/2010/2012/2018/2022/2030); BCD year wraps `0x99 -> 0x00`; 12-hour mode
  advances the calendar at midnight only. 64DD and uPD4990A RTCs were audited and already
  decode before indexing.
- **Self-heal and bounded catch-up:** `S3511A::load()` validates all fields
  (`isValidDateTime()`) and re-seeds a corrupted clock to host time without touching
  `save.flash`; saves claiming more than 27 years (WonderSwan: 31) are re-seeded instead of
  spinning ~2^64 ticks.
- **Tests:** new `tests/s3511a-rtc` host suite (ASan+UBSan, `PHOBOS_DESKTOP_TESTS` target
  `s3511a-rtc`): month boundaries, leap-year traps, rollover, 12-hour advance, corrupted save,
  invalid fields, 69-day catch-up, bounded timestamps and the WonderSwan copy.

## True two-frame interframe blending fix — 2026-12-23

`Screen::refresh()` (`ares/ares/node/video/screen.cpp`) averaged each pixel against the
already-blended `_output` buffer, producing an IIR smear (`50% f_t + 25% f_{t-1} + ...`), 30 Hz
flicker that never locked to 50/50, and a 32-bit carry overflow that turned opaque pixels
translucent once both pixels had alpha `0xff`.

- **Fix:** `Screen` now keeps `_interframeHistory` / `_interframeHistoryValid` (following the
  deinterlace history idiom), invalidated on power, palette/saturation/gamma/luminance/fill/
  colors changes, viewport/size/canvas changes, toggle off (buffer freed), passthrough frames,
  and `unserialize()`. `refresh()` blends each pixel against the previous frame's own pixel with
  the carry-free SWAR average `(current & previous) + (((current ^ previous) & 0xfefefefe) >> 1)`,
  preserving alpha `0xff`; line-override pixels enter the history too. Save-state format
  unchanged; Android's Interframe Blending stays default ON.
- **Tests:** new `tests/video-screen` host suite (wired under `PHOBOS_DESKTOP_TESTS`): exact
  first-frame raw pixel, single-frame impulse with zero tail, 30 Hz flicker locked, alpha across
  SWAR boundary channels, history resets, and scrolling-edge history — 33 checks.

## Recent milestones (newest first)

| Date | Milestone |
|---|---|
| 2027-01-01 | N64 Player 1 Controller Pak Auto mode — branch `feat/n64-controller-pak-auto` (base `812fde1c6`, `master`), pending commit after independent review; RP6-validated at `versionCode 216450` (`versionName 2.5.0`, APK `c3cbbf73…8267`, `41,783,469` B, built from the identical N64/Android sources on base `407f73830`). Scope **13 modified (12 code/test + `CMakeLists.txt`) + 2 untracked** (`android/app/src/main/cpp/N64PakPolicy.hpp`, `tests/n64-pak-policy/n64-pak-policy.cpp`), plus the 3 living docs: `mia/medium/nintendo-64.cpp` ORs the top-level `controllerpak`/`rumblepak`/`transferpak` flags across `cpaks[0..3]`/`rpaks[0..3]`/`tpaks[0..3]` (fixing `tpak` masking `rpak` on *Mario Tennis* `NM8` and the port-split `cpak&&rpak`); pure C++20 `android/app/src/main/cpp/N64PakPolicy.hpp` (16-row `Auto` capability truth table, explicit overrides and their aliases, `[0x300, 0x500)` note-table check mirroring `N64SaveTransfer.isBlankPak()` so a blank 32 KiB `save.pak` does not count as user notes); `PhobosRunner.{hpp,cpp}` + `PhobosJNI.cpp` (`getActiveN64Pak()`, `debug.phobos.n64.pak` Android override, default `"Auto"`, live hot-swap); Kotlin/Compose UI (`PhobosCore.kt`, `SettingsStore.kt` default `"Auto"` preserving existing DataStore prefs, `MainViewModel.kt` synchronous `_activeN64Pak` refresh + rumble loop gating on `getActiveN64Pak() == "Rumble Pak"`, `EmulationMenu.kt` `"Auto ($activePak)"` chip + `"Auto resolved: $activePak."` subtitle, `EmulatorScreen.kt`), `desktop/main.cpp` parity; tests `tests/n64-pak-policy/n64-pak-policy.cpp`, `EmulationSettingsTest.kt`, `GameUiLogicTest.kt`, `CMakeLists.txt`. RP6 9/9 resolution matrix (C1–C9), 0 `N64 STALL`/`FATAL`/`SIGSEGV`: *Blast Corps* `auto` → `Controller Pak` (`rumble` override → `Rumble Pak`), *Army Men - Sarge's Heroes* (`cpak=1 rpak=1 cartSave=0`) → `Controller Pak`, *Bomberman 64: The Second Attack!* (`cpak=1 rpak=1 cartSave=1`) → `Rumble Pak`, *Mario Tennis* (`tpak=1` + existing blank `save.pak`) → `Rumble Pak`, *Mario Kart 64 - Amped Up [v3.21]* (EverDrive `NEDE` header, `0x3f=0x20` → 2 KiB EEPROM + default `rpaks[0]=true`) → `Rumble Pak`, *Ocarina of Time* & *Conker's Bad Fur Day* → `Rumble Pak`, *Mischief Makers* → `None`. Direct post-Start visual A/B: *Blast Corps* under the G6B START/A input cadence reproduced `"CONTROLLER PAK IS DEFECTIVE. POWER OFF AND REMOVE."` with `rumble` and cleared cleanly into file select (`1–4: NEW GAME / ERASE GAME`, 59.9 FPS) with `auto`; *Aidyn Chronicles* (`cpak=1 rpak=0 cartSave=0`) and *40 Winks* (`cpak=1 rpak=1 cartSave=0`) reached their title screens at 59.9 FPS with zero Controller Pak prompts. Live pause-menu UI proof: persisted `Rumble Pak` hot-swapped live to `Auto` (`N64 controller pak set to Auto (resolved active: Controller Pak)`, subtitle `Auto resolved: Controller Pak.`) and restored cleanly. Restore: 85/85 N64 saves/states SHA-256 identical (0 diffs/missing/extras), `debug.phobos.n64.pak` cleared, Argosy focused. Host + Android on `812fde1c6`: desktop build rc 0, `n64-pak-policy` **211 checks, 0 failures**, `nall-serializer` **103 checks, 0 failures**, `ctest` **22 tests: 21 passed, 1 skipped (`sgb-owner-files`), 0 failed**; Android JVM **120 XML / 912 tests** each flavor (0 failures/errors/skipped); `assembleModernRelease` rc 0 + `apksigner verify` rc 0; post-rebase APK `41,780,781` B, SHA-256 `0434ab13…c650`, `versionCode 216453`, `versionName 2.5.0-3-g812fde1c6` (rebuilt, not installed — the device validation above is the `c3cbbf73…8267` build). Detail: [performance-audit.md](performance-audit.md). |
| 2027-01-01 | PSP Core Tests CI fix — committed at `1a9bde565` on branch `fix/serializer-bounds-and-psp-ci` (base `407f73830`, `v2.5.0`; PR #393, merged to `master` at `812fde1c6`): two root causes behind red CI run `53065053872`. (1) Sanitized `kernelStates` ASan `heap-buffer-overflow` at `tests/psp/states.cpp:95`: `nall::serializer` owned reader (`_source == nullptr`) read past `_capacity` 17348 B in `integer<unsigned int>()`; prior fix `6023be73f` only bounds-checked the borrowed (`_source != nullptr`) branch. Unified `rawBytes()`/`integer()`/`real()` on `src`/`srcSize` (`_source ? _source : _data` / `_source ? _sourceSize : (_data ? _capacity : 0)`, `(u64)_size + size <= srcSize`), `capacity()` returns `_source ? _sourceSize : _capacity`, writing via `reserve` + `std::memcpy`, truncated reads zero straddling/past-end values, and the `serializer(data, capacity)` constructor skips `memory::copy` when `capacity == 0`. (2) Release `-O3 -Werror=stringop-overflow=` (`writing 1 byte into a region of size 0`) from `nall::memory::copy` inlined from `rawBytes()` via `ares/psp/ge/ge.hpp:119-120` and `ares/psp/kernel/serialization.cpp:843` (`adaca5699` context): replaced `memory::copy` with `std::memcpy`/`std::memset`; also guarded `ares/psp/kernel/serialization.cpp:1148` against unsigned underflow with `end - std::min(end, s.size())` (patterns at lines 23 and 101). Files: `nall/nall/serializer.hpp`, `ares/psp/kernel/serialization.cpp`, `CMakeLists.txt`, new `tests/nall-serializer/nall-serializer.cpp`, plus these 3 docs. Host verification: `cmake --build build/linux-x64 -j4` rc 0; `nall-serializer` **103 checks, 0 failures** (ASan/UBSan, `-Wall -Wextra -Werror`); `ctest` **21 tests: 20 passed, 1 skipped (`sgb-owner-files`), 0 failed**; `ps1-runahead` **238 checks, 0 failed, state 4,421,117 B**; standalone `-O3 -ftree-vectorize -funroll-loops -Wall -Wextra -Werror` rc 0, 103 checks; `PHOBOS_JOBS=4 tests/psp/run-tests.sh` (sanitized) **687 groups, 0 failures**, rc 0; `PHOBOS_JOBS=4 PHOBOS_TESTS_MODE=release tests/psp/run-tests.sh` **687 groups, 0 failures**, rc 0. No device/Android/Gradle work. Detail: [performance-audit.md](performance-audit.md). |
| 2026-12-31 | PS1 Windows desktop build fix — committed at `0a792bfdf` + `0f5789219` (PR #392, merged to master at `407f73830`, tagged `v2.5.0`; 4 code/test files: `ares/ps1/gpu/gpu.cpp`, `ares/ps1/gpu/vulkan.cpp`, `tests/ps1-gpu/ps1-gpu.cpp`, `nall/nall/vfs/cdrom.hpp`): `#if !defined(_WIN32)` around `<dlfcn.h>`/`dlopen`/`dlsym`/`dlclose` plus macOS dylib fallback names matching `ares/psp/ge/gpu/{gpu,vulkan}.cpp`, and `_putenv_s`-based `setTestEnv`/`unsetTestEnv` helpers in `tests/ps1-gpu/ps1-gpu.cpp`, plus `nall/nall/vfs/cdrom.hpp`: `#if defined(_WIN32)` `\` -> `/` path normalization in `cdrom::open()` (both overloads) so `nall::Location::path()` resolves sibling `.bin`/`.sub`/`.sbi` files for Windows backslash `.cue`/`.chd`/`.mmi` paths, fixing the Windows CI `vfs-cdrom` failures (`FAIL: CUE opens` and `FAIL: stress CUE opens (pass 0)`). Host: `cmake --build build/linux-x64 -j4` rc 0, `ctest` **20 tests: 19 passed, 1 skipped (`sgb-owner-files`), 0 failed**, `ps1-gpu` **5335 checks, 0 failed**, Windows MinGW-w64 syntax checks rc 0 for both `ares/ps1/ps1.cpp` and `tests/ps1-gpu/ps1-gpu.cpp`, Linux build rc 0, `ctest` 20 tests: 19 passed, 1 skipped (`sgb-owner-files`), 0 failed, `vfs-cdrom` 0 failures, native Windows MinGW-w64 syntax check for `tests/cdrom/cdrom.cpp` rc 0, `git diff --check` rc 0, `python3 tools/progress/render.py --check` rc 0. |
| 2026-12-31 | N64 VI interlaced even-coincidence fix (*Junkrunner 64* `cfg_pending == 0`) — committed at `e73bda3e4` (PR #391, merged to `master` at `2c26781ab`) (branch `feat/global-low-latency-present`; 4 code/test files: `ares/n64/vi/coincidence.hpp`, `ares/n64/vi/vi.cpp`, `tests/n64-vi-coincidence/n64-vi-coincidence.cpp`, `CMakeLists.txt`, plus the 3 living docs): leftover 2026-08-10 Conker workaround in `ares/n64/vi/vi.cpp:120-129` compared `upcomingVcounter == io.coincidence` instead of `upcomingHalfline == io.coincidence` for interlaced even coincidences, so with libdragon `VI_V_INTR = 2` during interlaced `hlpf=524, serrate=1` intros (`logo_libdragon` / `logo_t3d`), Field 1 accidentally matched (`1+1==2`) while Field 0 missed line 2 (`1==2` false, firing late at line 4) and tripped `ASSERTION FAILED: cfg_pending == 0` (RP6 `216435` via `cpo=2` `field=0`/`0x001a9240` pass vs `cpo=1` `field=1`/`0x001a8d40` `-0x500` offset crash), and no interlaced even `VI_V_INTR >= 264` could ever fire. Pure C++20 `computeUpcomingViCounter` + `shouldRaiseViCoincidenceIrq` in `ares/n64/vi/coincidence.hpp`, wired into `ares/n64/vi/vi.cpp:92-105`, restores upstream ares's halfline comparison while preserving `4573bf0c5` pre-commit simultaneity and Conker `coincidence == 0` on both fields (`(0,0,0)` and `(262,0,524)` NTSC / `(312,0,624)` PAL). Host: `n64-vi-coincidence` **12217 checks, 0 failures** (ASan/UBSan, `-Wall -Wextra -Werror`), `ctest` **20 tests: 19 passed, 1 skipped (`sgb-owner-files`), 0 failed**. RP6 `216436` (`2.4.0-725-g2b0e5740f`, APK `41,778,253` B, SHA-256 `d81f8f08b58468f817f8ca629b22491fb4907f5e4ea6ed2350f9bdbdf8a97b09`, `apksigner verify` v2 OK; embedded `libphobos_android.so` `22,300,464` B, SHA-256 `41383698a0c83e3b32d53c201c5fa459eae7a3e4818362d128e643461f2ca074`, GNU Build ID `52bc847643bb3cb14d59e7af85f46f7307423208`): V1–V5 **5/5 PASS** — V1 *Junkrunner 64* (`cpo=1`, Debug ON, Recompiler ON): `hlpf=524, serrate=1` x8 → `hlpf=525, serrate=0, width=320` x16 (`dramAddr=0x000ebb40`), 0 `cfg_pending`, last 59.8 FPS, dpSync 24.9/s, live `New game` menu; V2 (`cpo=2` default, Debug OFF, mid-logo skip): 0 `cfg_pending`, last 59.9 FPS, dpSync 60.9/s, Samson cutscene; V3 (`cpo=2` default, Debug OFF, hands-off): 0 `cfg_pending`, last 59.9 FPS, dpSync 20.0/s, animated `New game` menu; V4 *Conker's Bad Fur Day (Uncensored)* (`coincidence == 0` guard): 0 `cfg_pending`, last 59.9 FPS, dpSync 26.9/s; V5 *Star Wars - Rogue Squadron (USA) (Rev 1)* (interlaced menu guard): 0 `cfg_pending`, last 60.0 FPS, dpSync 30.0/s. Restore: 85/85 exact N64 save/state manifest (one extra Junk Runner `save.ram` removed, 0 diffs/extras/missing), all `debug.phobos.*` empty, baseline UI restored (Recompiler ON, Debug OFF, default cpo ON), Argosy focused. Detail: [performance-audit.md](performance-audit.md). |
| 2026-12-31 | N64 opt-in Clamp RDP Scissor to VI (*F-Zero ZX Overdrive* race-start/attract deadlock fix) — committed at `2b0e5740f` (base `c05aa32b3`; branch `feat/global-low-latency-present`; 15 modified (12 code/build/test + 3 docs) + 2 untracked — new `ares/n64/rdp/scissor_clamp.hpp` and `tests/n64-scissor-clamp/n64-scissor-clamp.cpp`; zero `parallel-rdp/` edits): a 256-line `SET_SCISSOR` (`yhi=1024`) vs the 240-line VI overflows the Z/color pointer bands into adjacent slots, deadlocking libultra at `0x800679f8`; the new default-OFF live setting clamps `SET_SCISSOR` `Yhi` to the VI-derived cap (NTSC 240 / PAL 288 lines, ×2 on serrate/yscale), preserving opcode/Xlo/Xhi/field/odd. Host: `n64-scissor-clamp` 46/46 (ASan/UBSan), `ctest` 18 passed + 1 expected skip, JVM 911/911 each flavor. RP6 `216435` (APK `65c7f16b…484f`) H1-H6 7/7 PASS: default OFF reproduces the frozen black race start, ON restores the full race + attract mode at 59.9 FPS with live UI-toggle proof, vanilla *F-Zero X* / *Mischief Makers* / *MK64 Amped Up* regressions clean, 85/85 restore 0 diffs. Detail: [performance-audit.md](performance-audit.md). |
| 2026-12-30 | N64 bounded save-import fix (*Mischief Makers* menu-selection freeze) — committed at `c05aa32b3` (branch `feat/global-low-latency-present`, base `40440157f`); **5 modified (`CMakeLists.txt`, `android/app/src/main/cpp/PhobosRunner.cpp`, 3 docs) + 2 untracked** (`android/app/src/main/cpp/SaveImportPolicy.hpp`, `tests/save-import/save-import.cpp`): `importIntoPak` and 64DD reload `importPak` resized pak save nodes to the on-disk file size, so *Mischief Makers* (USA) (Rev 1) (`NTM`, 512 B / 4 Kbit EEPROM, `mia/medium/nintendo-64.cpp:349`) with a 2048 B `save.eeprom` made `Cartridge::joybusComm()` (`ares/n64/cartridge/joybus.cpp:11-27`) answer `osEepromProbe()` with `0x00,0xC0` (16 Kbit) instead of `0x00,0x80` (4 Kbit), deadlocking `PRESS START` -> File Select (`beq r0,r0,$800008b8`, `rdp1x=0`, `rsp(halt=1 broken=1)`); persisted `Controller Pak = Rumble Pak` exonerated. New `SaveImportPolicy.hpp` (`inline constexpr` `kOversizedBackupSuffix = ".oversized.bak"`, `phobos::saves::isManagedSaveFileName` — exact 11-suffix filter excluding the sidecar — and `phobos::saves::importSaveIntoNode`) mirrors `mia/pak/pak.cpp:99-112` (resize only when declared node size is `0`; `resized` reports a zero-declared node that changed size, `truncated` reports dropped source bytes; reset `seek(0)`, set `"loaded"`) and is wired into `importIntoPak`, `flushNode` (shared 11-suffix filter only, no resize) and 64DD reload `importPak` (64DD non-zero nodes likewise never shrink or grow to on-disk size); on `truncated`, both import sites preserve a one-time `<file>.oversized.bak` sidecar of the full unmodified on-disk bytes before any later `flushSavesToDisk()` shrinks the primary file (an existing backup is never overwritten). Cross-core `"loaded"` audit: only `ares/ws/system/system.cpp:168` (runs inside `::ares::WonderSwan::load()` before `importIntoPak`, unaffected), `ares/n64/controller/gamepad/gamepad.cpp:72` and `ares/ps1/peripheral/memory-card/memory-card.cpp:9` read it; the N64/PS1 sites are served by dedicated `PhobosRunner.cpp` loaders that already set `"loaded"`. Host: `save-import` 112 checks 0 failures (ASan/UBSan; `partialResize512`, `oversizedResize2048`, sidecar-suffix exclusion); `ctest` 17 passed + 1 expected skip; forced post-edit JVM `--rerun-tasks` 120 XML / 910 tests each flavor. RP6 `216434` final APK `0a716ff4…2db0` (29/29 PNGs inspected): MM truncation + `preserved full 2048-byte copy` logs, F12 pause flush to 512 B, byte-identical 2048 B `.oversized.bak` original, relaunch exact 512 B + live `Which ?` File Select (59.9 FPS), repeat launch with existing backup 0 `preserved full` lines; Conker exact-match import, no sidecar; 85/85 manifests 0 diffs / 0 strays (pre-sidecar `199fc42c…b1dd` build separately validated MM new-game/intro 36.59% diff and MK64 Amped Up exact 2048 B import 36.94% diff). Follow-ups: stale 2048 B `save.eeprom` on OoT (`NZL`, SRAM-only, harmless); RP6 N64 compatibility sweep (*F-Zero ZX Overdrive* race-start smear/deadlock addressed by the opt-in Clamp RDP Scissor to VI fix at `216435`, above). Detail: [performance-audit.md](performance-audit.md). |
| 2026-12-30 | N64 TMEM OpUndef fix + opt-in RSP Overclock (1x–4x) — committed at `40440157f` (branch `feat/global-low-latency-present`, base `dcd738ead`); **20 modified (17 code/shader/build/test + 3 docs) + 3 untracked** (`ares/n64/rsp/overclock.hpp`, `tests/n64-rsp-overclock/n64-rsp-overclock.cpp`, `tests/n64-tmem-update/n64-tmem-update.cpp`): `iteration_offset = 0` (`update_tmem_32:225`, `update_tmem_16:406`), native header `0` `OpUndef`s; default-`1x` live RSP-only overclock (`rsp.overclockFactor`, Android wiring, `dpSync`/`rspBusy`). Host: `ctest` 16 passed, 1 skip (`sgb-owner-files`); `n64-tmem-update` 234 checks, 0 failed (default, `PHOBOS_REQUIRE_VK=1`, Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1`): `tmem_update_native_spirv` bit-for-bit against both upstream `slangmosh` (`29448` B) on GPU and an independent CPU reference, plus dual-run determinism on the unreachable `vram_size >= 2` fallthrough pairs. RP6 `216433` (APK `2e0f73a0…3aef8`, byte-identical; `tests/n64-tmem-update` + root `CMakeLists.txt` touch zero `ares/`, `android/`, `tools/`): clean MK64 text; steady-race `TIME` +5.09/+5.10 s at 4x RSP vs +2.30/+2.27 s at 1x (59.48–59.90 FPS); `rspBusy` is an active/total RSP-clock ratio — its ~48× drop at 4x reflects the scaled clock budget, not 48× host-work drop. Fallthrough pairs `(0,2)`, `(0,3)`, `(1,3)` unreachable per `rdp_renderer.cpp:3710-3747`. Follow-ups: m3 (`PhobosRunner.cpp:1181-1182,:1199` `CORE_N64` guard), m5 (`rsp.cpp:47-52` `MaxLead`), m6 (`tests/n64-rsp-overclock` broader coverage), remaining `OpUndef`s, intro dip, *F-Zero ZX Overdrive* race-start smear/deadlock addressed by the opt-in Clamp RDP Scissor to VI fix at `216435` (above) + compatibility sweep (*Mischief Makers* menu-selection freeze fixed at `216434`, above). Detail: [performance-audit.md](performance-audit.md). |
| 2026-12-29 | PS1 Vulkan *Ape Escape* Slot 1 Wave 2 + Wave 2b — committed at `76d2b5917` (branch `feat/global-low-latency-present`, base `61bd2325f`, 11 modified files: 8 code/shader/test + 3 docs), RP6-validated at `versionCode 216430` (APK `1905f3ba…ec134`, `2.4.0-719-g61bd2325f`): Wave 2 moves analytical textured timing to the GPU thread (`GPU::computeVulkanTexturedTiming`, owned `vulkanTimingClutTag4/8`, race-free `vulkanTimingClutResetPending`, transient unserialized `timingPrecomputed`, guarded worker/Software-fallback writes, `workerTimingClutTag4/8` rename); Wave 2/2b adds `SPEC_FILTER_MODE`/`SPEC_ANISO_CAP`, gates 7-scalar `TapCache` to `SPEC_ANISO_CAP <= 1u` with a zero-cache direct path for higher caps (interim W2 regression attributed to hypothesized Adreno 740 register pressure from `TapCache` inside the 16-tap aniso loop; unconfirmed by shader-core profiler counters), passthrough MRT/rebuild/draw-merge, and `renderer.synchronizePending()` active-Vulkan fills/non-overlapping copies with `GPU::vulkanPrepareFillStart()` lock-order/flush guard; tests close `m1b`/`m1c` and add timing, filter specialization and single-batch fill/copy coverage. Post-benchmark Major #1 fix (`materialiseCachesLocked`/`prepareForSoftware` set `vulkanTimingClutResetPending`; direct GPU-thread resets in `vramHostPrepareWrite()`, `vulkanBeforeSerialize()`, `vulkanMaterialiseCachesLocked()`; `invalidateWorkerTimingClut()` rename) landed after the `216430` APK with no rendering/shader change (adds only a single relaxed atomic load per active-Vulkan textured GP0 draw); all checks re-run on the post-fix tree. Verified: shaders PASS (`glslang`, 15/15 valid Vulkan 1.0); `ctest` 15 tests: 14 passed, 1 skipped (`sgb-owner-files`); `ps1-gpu` Software 5,335/5,335 checks covering the 63 golden hashes, Vulkan default/`NO_DUAL_SRC`/Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` **8,291/8,291** (8 validation inserts, 0 errors/warnings/sync hazards); `ps1-runahead` **238/238** (`4,421,117` B); Android JVM 910/910. APK 41,770,573 B SHA-256 `1905f3ba979212a629752dc996c14815b159510ab602b81bc848bbe5883ec134`, lib Build ID `121e648037ea0031abfd2bd0c2ce756ffde1cb89`. RP6 full-log means: `finishWait` 2,029.7/1,726.6 → 0.0 ms (base 1x/4x Near; W1 was `1,863.2/1,838.6 ms`), submits/s -54% to -62%, `vk4x_bilin3d` 47.84 → 51.83 FPS (+8.34%) / `queuePresentUs` -52.70%, `vk4x_bilin_a16` 46.06 → 50.35 FPS (+9.29% vs base, +15.04% vs interim W2) / `queuePresentUs` -44.74% vs base / -57.24% vs W2; 0 crashes/fallbacks/xruns, 20/20 PS1 State/Save restored byte-identical. Full per-mode tables: [performance-audit.md](performance-audit.md). Wave 3 targets: `syncWaitUs` (81.7–154.8 ms), `tryExecUs` (107.4–171.1 ms), 45–68 submits/s, Phase 5 GP0(A0h) 24bpp FMV upload sync/mirror, Phase 6 `alphaFlushes`/`scanoutSkip` telemetry. |
| 2026-12-29 | PS1 Vulkan *Ape Escape* Slot 1 Wave 1 — baseline `216428` (`ee332a831` + docs `940d723ce`) vs `216429` (`2.4.0-718-g940d723ce`, pre-M1 APK `a424b7af…c1ab203512`), committed `61bd2325f` (branch `feat/global-low-latency-present`, 5 files: 2 code/test `ares/ps1/gpu/vulkan.cpp` + `tests/ps1-gpu/ps1-gpu.cpp` plus 3 docs): bounded draw `renderArea` union + `DONT_CARE` unused depth, partial `overlap`-only texture-hazard resolves, page-granular `stencilDirtyPages`, M1 stencil-sync barrier/dependency edges, expanded `testVulkanPartialStencilDirtySync`; `m1b`/`m1c` closed in Wave 2/2b. Host after M1/m1/m3: `ctest` 15 tests (14 passed, 1 skipped `sgb-owner-files`), `ps1-gpu` Software 5,335/5,335 checks covering the 63 golden hashes, Vulkan default/`NO_DUAL_SRC`/Khronos VVL + sync 8,137/8,137 (0 errors/warnings/hazards), `ps1-runahead` 238/238 (`4,421,117` B). RP6 full-log means lowered `recordUs` 5.8%/11.3%/14.0% and `submitUs` 7.1%/12.1%/12.4% at `vk1x_near`/`vk4x_bilin3d`/`vk4x_bilin_a16` (`vk4x_near` +2.9%/+5.1%), no FPS gain; Wave 1 walls were `GPU::finishPendingRender()` blocking ~6.9–7.2k times/s (`214,188` waits over 30.9 s ≈ 6.9k/s at 1x Near) and filtered MRT/`draw_filtered.frag` (42–52% GPU busy, 70.7–109.9 ms `queuePresentUs`); zero visual regressions, 20/20 PS1 State/Save restored. M1 barrier fix landed after the `216429` APK; Wave 2/2b rebuilt/re-checked at `216430`. Full per-mode tables: [performance-audit.md](performance-audit.md). |
| 2026-12-28 | N64 4x optimization pass — committed `ee332a831` on branch `feat/global-low-latency-present` (base `240b12c12`; pass scope 18 modified (15 code + 3 docs) + 5 new files; `AGENTS.md` orchestrator rules committed separately at `801d61c7f`; RP6-validated pre-commit `versionCode 216426` and post-commit `versionCode 216428`): coalesced 32-bit-word-interleaved upscaled RDRAM layout across `memory_interfacing.h`, `extract_vram.comp`, `update_upscaled_domain_pre.comp` and `update_upscaled_domain_resolve.comp` (also fixes `copy_rdram_8` sample indexing); `depth_blend` lazy color/depth loads + `DEPTH_BLEND_NO_DEPTH_ACCESS` specialization constant (`16u`); `rasterizer.comp` shared-memory dedup (`s_dedup[32]`) for `TRIANGLE_SETUP_DISABLE_UPSCALING_BIT` blocks plus field-scoped loads and `uses_shade_rgb`/`need_st` fast paths; `phobos_gpu_busy.hpp` drops `WriteHidden`/`ReadHidden` tracking because `ebusRead`/`ebusWrite` in `io.ebusTestMode` touch hidden RDRAM and each hidden index `h` maps to RDRAM `[2h, 2h+2)`, already covered by the `WriteRdram`/`ReadRdram` 16-byte line marks, and `hostRdramAccessBarrier` retires completed busy banks under `mutex` before draining; native shader bank loaded in `rdp_device.cpp`; new `tests/n64-gpu-busy` (ASan+UBSan) and `tools/parallel-rdp/build_native_shaders.py` + generated `depth_blend_native.hpp`/`upscaled_domain_native.hpp`. Host & APK: `build_native_shaders.py --check` 3/3 byte-identical; `patch_rasterizer.py --check` + `check_rasterizer.py` PASS 24/24 (vulkan1.1/1.3, 7/7); `ctest` 15 tests (14 passed incl. `n64-gpu-busy`, 1 skipped `sgb-owner-files`); Android JVM `legacyDebug`/`modernDebug` 910/910 each (0 fail/err/skip); pre-commit Modern Release `app-modern-release.apk` `41,763,061` B SHA-256 `0a0d968652c2c48f99668abc486d73b6e76414bc305a1c9c86a1533f59edc8d4`, `versionCode 216426`, `versionName 2.4.0-715-g240b12c12`; post-commit `:app:assembleModernRelease --no-daemon` `app-modern-release.apk` `41,763,057` B SHA-256 `ab662b89abfcfb84e3db5972aed2157369e1d103fbce364d4746197444fcf342`, `versionCode 216428`, `versionName 2.4.0-717-gee332a831`, embedded `lib/arm64-v8a/libphobos_android.so` `22,268,832` B SHA-256 `eb23ef96b885d46c8b52f4bb03f50ef9c0bf202f52bb71a0b249981a42e06275`, GNU Build ID `604010c9b84141dc69c22248887bb3a439b4306a`, no Gradle/Kotlin daemon left. RP6 interleaved A/B (clean rerun; base `240b12c12` with `-Pphobos.ffmpeg=OFF` SHA-256 `8fb8af41e4f934d04963ac0795a128f565be3877da41685a620690e530dfa7ca`; 4x/Disable VI 0/Weave 0/Supersample 0/Async RDP ON/Faster CPU sync ON/Skip cache timing ON/RSP task mode ON/fastest-CPU-core pin ON/120 Hz/AC; `barSum` is a window sum of per-second barrier totals, not a per-second mean): Conker ×2 **45.6/46.2 → 57.7/57.4 FPS**, `over20` 33.1/32.4 → 11.8/12.9, `run` 21.96/21.47 → 13.05/13.27 ms, `barSum` 161.06/159.54 → 15.61/16.60 ms, `readWait` 4.40/4.60 → 6.72/7.12 ms while barrier+readWait total drops; MT `state0`/`state3` ×2 unchanged ~59.8–59.9 FPS, `state3` `barSum` 4.42/4.90 → 0.00/0.00 and `run` 9.78/9.76 → 9.17/9.15 ms; Rogue ×1 directional 47.0 → 50.3 FPS, `barSum` 108.55 → 98.04 ms, busy 70.7 → 66.4% (banded canyon terrain pre-existing identically in unmodified `240b12c12` 4x; no new swirl/hole); Naboo ×1 directional 59.7 → 59.8 FPS, `readWait` 10.41 → 9.87 ms, busy 77.3 → 75.5%; 28 s intro ×1 `barSum` 78.56 ms [22/28 s, 9.90/0.03/68.63] → 0.00 ms [0/28 s], `over20` 4.2 → 0.1, `run` 25.18 → 22.77 ms, `readWait` 7.06 → 6.04 ms, `copy` 0.91 → 0.77 ms. Lead visual parity confirmed all 4 game pairs. Post-commit RP6 `216428` confirmation (`post_ee332`, in-place `adb install -r`, `prefer_high_refresh=1`, matched 4x settings): MT `state0` 59.9 FPS / `run` 9.84 ms / `readWait` 10.47 ms / `copy` 0.87 ms / `barSum` 1.09 ms (1/17 non-zero) / `over20` 0.2 / busy 75.9%; MT `state3` 59.9 FPS / `run` 9.19 ms / `readWait` 7.82 ms / `copy` 1.05 ms / `barSum` 0.00 ms (0/18) / `over20` 0.0 / busy 70.0%; Conker 57.7 FPS / `over20` 12.7 / `run` 13.04 ms / `readWait` 6.73 ms / `copy` 0.72 ms / `barSum` 15.50 ms (17/17) / busy 70.8%; 28 s intro 55.7 FPS / `barSum` 0.00 ms (0/28) / `over20` 0.2 / `run` 10.52 ms (drop-first-sample 27 s: 57.7 FPS / `run` 9.90 ms / `readWait` 6.30 ms / `copy` 0.81 ms) / `readWait` 6.08 ms / `copy` 0.78 ms / busy 40.6%; steady-state matches `ab_opt*`. Restored everything on RP6: original user N64 Experimental settings (`1x`, Disable VI ON, Downscale/Supersample ON, Weave ON, Async RDP ON, Faster CPU sync OFF, Skip cache timing OFF, RSP task mode OFF) and `Use the fastest CPU core` OFF (`chk=false`), verified via startup log and uiautomator; 83/83 N64 State/Save SHA-256 byte-identical; all `debug.phobos.*` props empty; RP6 idle on Argosy, 20% battery, 32°C |
| 2026-12-28 | Global Low-Latency Phase 2 — shared Android Vulkan blit presenter (`feat/global-low-latency-present`, base `2327fb472`, committed `f04b48db4`; RP6-validated `versionCode 216425`): adds `PhobosVulkanPresenter` (`PhobosVulkanPresenter.hpp/.cpp`) and pure host-testable policy (`PhobosVulkanPresenterPolicy.hpp`, `tests/host-vk-presenter`) behind `PhobosHostAndroid.cpp` (`WindowOwner::HostVulkan`, `releasePresenterSurface()`) for all 33 non-Vulkan-presenting cores (2D/GB/SNES/GBA/N64/PS1 Software/PSP Software). Uses `VK_NO_PROTOTYPES` runtime-resolved Vulkan entry points (zero direct `vk*` imports), triple-buffered staging ring (`HostMaxFramesInFlight=3`) + per-slot optimal `R8G8B8A8_UNORM` upload images + `vkCmdBlitImage` (requiring both `BLIT_SRC` and `SAMPLED_IMAGE_FILTER_LINEAR` format features), `MAILBOX` preferred over `FIFO`, `preTransform=IDENTITY` with `HostSuboptimalPolicy` transform-only latch, `VK_GOOGLE_display_timing` (`CLOCK_MONOTONIC now + 0.5 ms`, non-zero wrapping `presentID`) when advertised, dynamic Turnip/system loader switching guarded by leaf `hostVkMutex` (`windowMutex` → `hostVkMutex`), `onWindowResized()` for same-window `surfaceChanged` resizes, pending `acquireSem` reset on surface teardown, automatic `ANativeWindow_lock` fallback, and ADB switches `debug.phobos.host_vk_present=0|1` (default `1`), `debug.phobos.host_vk_display_timing=0|1` (default `1`), `debug.phobos.host_vk_stats=1` (read on surface attach/handoff); `PhobosRunner.cpp` coordinates clean `HostVulkan` release/handoff for PS1 Vulkan, PSP Vulkan and `unloadSystem()`. Host & APK: `cmake --build build/linux-x64 -j4` + `ctest` 14 tests (13 passed, 1 skipped `sgb-owner-files`, 0 failed), `host-vk-presenter` 144/144 (ASan+UBSan), `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-runahead` 238/238 SW & VK, `ps1-gpu` SW 5,335/5,335; Android JVM 910/910 each flavor; post-commit APK `216425` (`2.4.0-714-gf04b48db4`) `41,622,137` B SHA-256 `46961c0637e74f9c77d321b505683e9db491a52e10b2876731c0a6973679b472`, lib `21,841,312` B SHA-256 `6f7f01fc6efcaf22e399332c2c791fb6e5209c00ea92c200dd016fba30779b29`, GNU Build ID `78ee3239ec08dc206b00961a0ab6be3cd63f23f7`, `nm -u` zero direct `vk*` symbols. RP6 `216425` multi-core smoke & A/B (in-place `adb install -r`, 120 Hz, cold-boot intro scenes — not heavy in-game benchmarks): 0 errors/crashes/device-lost/BufferQueue conflicts, 0 SF `droppedFrames`/`lateAcquireFrames`/`badDesiredPresentFrames`, 0 audio `xruns`, upright visual parity verified across all 7 captures (+ PSP non-flash recapture). GB *Link's Awakening* (`host_vk_present=0` vs default): both 59.8 FPS / 0 steady `Over20ms`, `present2present` 16.06 ms, `latch2present` 9.92→9.83 ms, `desired2present` 13.32→13.75 ms, `acquire2present` 13.21→13.76 ms, `post2present` 13.21→14.03 ms, `Host VK stats` (n=15) `uploadUs` 823–1,317 / `submitUs` 2,715–3,280 / `queuePresentUs` 9,296–13,874 µs/s (`swapRebuilds=0` steady after `1440×1080`→`1200×1080` resize), one-time cold-init `cbUnderruns+16` (steady +0); N64 *Conker* 4× (`2560×960`, `0` vs default): both 59.9 FPS / `Over20ms=1`, `acquire2present` 13.91→13.07 ms, `desired2present` 13.98→13.47 ms, `post2present` 13.91→13.60 ms, `present` 1.91→2.62 ms, `copy` 0.81→0.84 ms, GPU 22→25%, RAM 2,266→2,281 MB, `Host VK stats` (n=12) `uploadUs` 1,003–1,137 / `submitUs` 2,082–2,836 / `queuePresentUs` 11,433–15,049 µs/s (`swapRebuilds=0`), startup `cbUnderruns` 128 vs 127; PS1 *Ape Escape* Software (`HostVulkan`) 59.9–60.0 FPS / 0 steady `Over20ms`, `Host VK stats` (n=14) `queuePresentUs` 7,644–14,960 µs/s (`swapRebuilds=0`), vs Vulkan (`CoreVulkan`, 0 `HostVulkan` lines) 59.9–60.0 FPS / 0 steady `Over20ms`; PSP *Chili Con Carnage* Vulkan (0 `HostVulkan` lines) 60.0 FPS steady non-flash intro, `PSP VK stats` (n=12) `queuePresentUs` 11,323–15,574 µs/s. All 452 State/Save files across 4 systems 100% byte-identical, all `debug.phobos.*` props cleared, RP6 awake/unlocked on Argosy |
| 2026-12-28 | Milestone A post-`216421` polish & Mario Tennis 4× RP6 profiling (`feat/global-low-latency-present`, base `78831fbc2`, committed `d45559d71`; RP6-validated `versionCode 216423`): (1) RP6 `216421` Mario Tennis 4× (`2560×960`) profiling confirmed `asyncRDP` was enabled (`avgFrameDelayUs=0` throughout; `2b18540a1` did not cause replay drops) and pinned the 10.68–12.99 ms cinematic frame time to `readWait=6.40–7.52 ms`, `barrier=0.50/0.00/1.69–3.03 ms` (~6 ms/hit `drainRdp()`), `copy=0.69–0.77 ms`, `rdp1x=3.8p` + `rdp4x=1.3p` (1.05–1.42M px/frame) and `VK_EXT_external_memory_host` fallback (left for a dedicated `parallel-rdp` pass); (2) PS1 live-switch + Run-Ahead fixes in `PhobosRunner.cpp` (`std::atomic<s32> ps1RunAheadCoreApplied`, Software→Vulkan `WindowOwner` guard while RA>0, pending-suspend guard when enabling RA from Vulkan, `applyPendingPs1RunAhead()` ordered after graphics apply and called in `frameAdvance()`, and adaptive frame-delay reset on RA transition frames); (3) PS1 filter target alloc-fail retry sync (`GPU::setTextureFiltering` / `PlayStation::setTextureFiltering -> bool` + `ps1FilterAllocFailed` guard with `-1` sentinels preventing per-frame retry storms and forcing re-sync on Nearest); (4) `EmulatorScreen` unconditional `0.0` initial `surfaceFrameRateHz` (eliminating spurious initial 60 Hz vote on PAL/WonderSwan with toggle off), `DisplayRefresh.preferContentRate()` clearing stale `preferredDisplayModeId` on null/out-of-range selection (`shouldClearPreferredDisplayMode`), and actual panel refresh rate (`120Hz`/`60Hz` via `DisplayRefresh.currentRefreshRate`) appended cleanly to the Performance HUD `SYS` row (`hudDisplayRefreshRate`, `HudRefreshRateTest`); (5) mathematically equivalent `draw_filtered.frag` micro-optimizations (`tr <= 1.0` early-out before eigen math, unrolled 4-tap `sampleBilinear`, hoisted `TexParams`, `shaders.hpp` rebuilt 15/15 Vulkan 1.0 valid). Host: `ctest` 12/12 + 1 skip, `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,335 (63/63 goldens) / VK 8,020 default + `NO_DUAL_SRC` + Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (8 layer inserts, 0 findings), `ps1-runahead` 238/238 SW & VK (`4,421,117` B), Android JVM 910/910 each flavor (0 failed/skipped); post-commit APK `216423` (`2.4.0-712-gd45559d71`) `41,611,373` B SHA-256 `7dac962eb36f2245bcfd0cf14e24a936bf39d9719ff24d6c18c6eb094f3baf91` lib `21,818,288` B SHA-256 `f18910f95bb917b151de0cd75c3de57ade879647a273cc686812bfbac0466298` GNU Build ID `34456cad727b2c2ed8fdd8e86c64e2fd9e9561a0`. RP6 `216423` Ape Escape cold-boot smoke (3 passes; not an in-game 3D shader benchmark): Pass 1 VK4× Bilinear+Aniso16× 120 Hz (`mActiveModeId=2`, HUD visually `SYS PS1 2560×448 120Hz`, 59.9–60.0 FPS, 0 steady Over20ms, `queuePresentUs` 7,489–9,984 µs/s max 219–243 µs, `avgFrameDelayUs` 6,669–8,454 µs, `swFallbacks=0`/`swapRebuilds=0`); Pass 2 `prefer_high_refresh=0` (`preferredDisplayModeId=1`, `mActiveModeId=1` 60.000004 Hz, HUD visually `SYS PS1 2560×448 60Hz`, 59.9–60.0 FPS, 0 steady Over20ms); Pass 3 VK setting + `runahead=1` (clean Software suspension, `runAheadFrames=60`, 60.0 FPS, 0 steady Over20ms, `avgSerializeUs` 301–374 / `avgUnserializeUs` 271–351 µs, `swFallbacks=0`, 0 crashes/ANRs); 17 PS1 states + 3 PS1 saves 100% byte-identical, all `debug.phobos.*` props cleared, RP6 awake/unlocked on Argosy |
| 2026-12-27 | Global Low-Latency Phase 1 (`feat/global-low-latency-present`, base `99c8e8b00`, committed `2b18540a1`; RP6-validated `versionCode 216421`): global persistent Settings → Video toggle **Low-Latency High Refresh** (`lowLatencyHighRefresh`, default on; Settings → Video UI; `EmulatorScreen` uses it for all cores with `debug.phobos.display.prefer_high_refresh=0|1` authoritative; clean-multiple 120 Hz vs PAL 50 Hz / Neo Geo 59.19 Hz / WonderSwan 75 Hz safety tests; `PhobosRunner` defers every core to Kotlin `DisplayRefresh` and initial surface vote avoids spurious 60 Hz); PSP Vulkan `VK_GOOGLE_display_timing` (`VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME` enabled only when advertised with surface+swapchain; case-insensitive `PHOBOS_PSP_VK_DISPLAY_TIMING` helpers, `now+0.5 ms` desiredPresentTime, non-zero wrapping `presentID`, chaining only when enabled+active, init log, `debug.phobos.psp.vk_display_timing` sync, per-second `PSP VK stats:` `queuePresentUs`/max counters via `debug.phobos.psp.vk_stats`/`PHOBOS_GPU_STATS`, zero new Vulkan pointers); generalized adaptive pre-run frame delay across all paced cores (`debug.phobos.frame_delay=0|1`, `debug.phobos.loop_stats=1` `Loop Stats:` per second; N64 pre-run delay gated off for asyncRDP/busyWaitPacing leaving end-of-frame `waitUntil(frameDeadline, spinWait)` unchanged; pause/reset/FF/slow-motion/load-boost/Run-Ahead reset `delayWarmFrames` and skip first delayed interval). Host: desktop build + `ctest` 13 (12+skip), `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,335 (63/63 goldens) / VK 8,020 default+`NO_DUAL_SRC`+VVL+sync 0 findings, `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B), shaders 15/15, `VK_NO_PROTOTYPES` clean; PSP release `tests/psp/run-tests.sh` 687 groups/0 failures, GPU group GCC ASan+UBSan 102 groups/0 failures, Clang ASan+UBSan display-timing policy pass (full debug sanitizer `states.cpp:95` and PSP Vulkan VVL diagnostics pre-existing/untouched); Android JVM 119 suites/905 tests each flavor (0 failed/skipped); Modern Release APK 41,608,441 B SHA-256 `e63a10795bbcfca1d4ecfb7fff45639f7635d88ae21b2dc35f1d2fb3c117daea` v2-signed versionCode 216421 versionName `2.4.0-710-g2b18540a1` lib SHA-256 `7e9299ae5c45aa2723a77d8f4685b24cb32c155c21ea67ff235801f63f00e17f` GNU Build ID `8541c0ca370d53106e5e907fa41e44d168f9d9d6`; manifest `isGame=true`/`appCategory=0`; no daemons; review snapshot frozen and checksum-verified. RP6 `216421` 9 timed passes + read-only Settings → System → Video UI check (`Low-Latency High Refresh` visible, `checked="true"` default): PS1 VK4x Nearest 120 Hz G2G 28.19 ms (press 28.31), `queuePresentUs` 8,350 µs/s, `avgFrameDelayUs` 6,486 µs, 59.9 FPS, 0 emu Over20ms, 0/0 audio, SF ready→actual 11.05 ms; PS1 SW 1x CPU Interpreter 120 Hz G2G 34.80 ms (press 35.12), 59.882 FPS, 0 Over20ms, 0/0 audio, JIT `enabled=0` (zero regression); PSP Vulkan `VK_GOOGLE_display_timing` cut `queuePresentUs` ~7× 241,210→34,711 µs/s (max-single mean 10,072→3,510 µs), `avgFrameDelayUs` 6,567 µs, SF 28.41→9.23 ms (−19.18 ms), 60.0 FPS, 0 Over20ms (vs 2 dt0 / 1 60 Hz); N64 parallel-RDP 2x 59.873 FPS identical, 0/0 audio, LongestFrame 23.0→19.7 ms, emu Over20ms 1→0, SF 62.96→14.41 ms (−48.55 ms), adaptive sleeper stayed `avgFrameDelayUs=0` on the 11.73 ms frame with zero FPS regression; GB/2D 59.8 FPS identical, 0 Over20ms, 0/0 audio, `avgFrameDelayUs` 9,948 µs active, SF 39.79→14.42 ms (−25.37 ms SF + 9.95 ms pre-run delay); 182 states/21 dirs + 365 saves/29 dirs 100% byte-identical, all `debug.phobos.*` props cleared, RP6 awake/unlocked on Argosy; repo clean |
| 2026-12-27 | Track 8d restore raw `now + 0.5 ms` `VK_GOOGLE_display_timing` present timestamp as the single default (`feat/ps1-gpu-vulkan`, base `48935eb61`, committed `759360597`; RP6-validated out-of-box default at `versionCode 216419`): removed `setVulkanPresentDeadlineNs`/`vulkanPresentDeadlineNs` atomic and per-frame `monotonicNowNs()` deadline lookahead from `gpu.hpp`/`gpu.cpp`/`ps1.hpp`/`system.cpp`/`PhobosRunner.cpp` (zero per-frame work on non-PS1 cores); raw-only case-insensitive policy (`0`/off/false off, otherwise `now + 0.5 ms`), non-zero wrapping `presentID`, clean init log without `mode=steady`, 16 updated policy unit checks. Host: `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,335 (63/63 goldens) / VK 8,020 default/`NO_DUAL_SRC`/VVL+sync 0 hazards, `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B), `ctest` 13 (12+skip), 15/15 shaders, `VK_NO_PROTOTYPES` clean, ASan+UBSan clean, quiet bench SW 1.41 ms / VK 0.91/0.98/1.17 ms, Android JVM 118 suites/900 tests each flavor (0 failed/skipped), locally committed `7593605975351881607b66423080fc759b296278`, post-commit APK 41,604,465 B SHA-256 `443ff0bcd7b17875e6436d06a727fec75e12d8c34be3194b8eb29f0fa12c32fe` versionCode 216419 versionName 2.4.0-708-g759360597 v2-signed lib SHA-256 `9cfe5bac5e34fc3daa6c58bdd5e8778f8fbc954a8af5f53c8d22b5aec06215de` Build ID `95063d30f036242c04f8186a18e754cd9269fe0f`. RP6 `216419` out-of-box default (prop unset): `d1` VK4x Nearest 120 Hz `queuePresentUs` 8,733.42 µs/s max 1,987 µs, `avgRunUs` 6,413.8 / `avgFrameDelayUs` 6,338.5 µs, 59.9 FPS / 0 Over20ms, SF 11.33 ms, G2G 28.89 ms (press 28.91); `d2` VK4x Bilinear+Aniso8 120 Hz `queuePresentUs` mean 9,823.58 µs/s (med 8,403.5), `avgRunUs` 6,443.4 / 6,303.3 µs, 59.9 FPS / 0, SF 12.80 ms, G2G 30.05 ms (30.88); `d3` SW 1x Interpreter 120 Hz JIT `enabled=0`, `avgRunUs` 11,608.1 µs, 59.873 FPS / 10.855 ms / 0 Over20ms, SF 14.41 ms, G2G 33.65 ms (33.22) — zero regression vs `c5`; 0 audio xruns/underruns, 0 rebuilds/syncs/fallbacks, saves 100% byte-identical, props cleared. Rationale: RP6 `216418` single-ring A/B showed raw `c2` **27.73 ms** G2G (SF ready→actual 10.51 ms, `queuePresentUs` 8,312.5 µs/s, 26 pairs) lower than steady `c1` **32.41 ms** (41 pairs) and cross-build 60 Hz raw `216417` `p3` **40.21 ms** lower than steady `c4` **54.38 ms** (single-ring phase variance; direction consistent), Interpreter `c5` 35.13 ms, `dt_rdy` GPU asymmetry explains locked `8.35 + 25.06 = 33.41 ms` unique-frame cadence |
| 2026-12-27 | Track 8c steady frame-deadline `VK_GOOGLE_display_timing` present target (`feat/ps1-gpu-vulkan`, base `aa9efcc5b`, committed `48935eb61`, RP6-validated `versionCode 216418`; superseded by Track 8d): `GPU::setVulkanPresentDeadlineNs` atomic + `PhobosRunner.cpp` next-deadline hint only on paced PS1 frames; `vulkan.cpp` modes `0`/off/false off, `1`/on/true/default steady deadline (`now+0.5 ms` min-future floor, 25 ms cap), `2`/raw legacy immediate, non-zero `u32` `presentID` and pure-policy unit tests (27 checks). Host: `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,346 (63/63 goldens) / VK 8,031 default/`NO_DUAL_SRC`/VVL+sync 0 hazards, `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B), `ctest` 13 (12+skip), 15/15 shaders, ASan+UBSan clean, quiet bench SW 1.43 ms / VK 0.96/1.03/1.17 ms, Android JVM 118 suites/900 tests each flavor, post-commit APK 41,603,969 B SHA-256 `441b99f22c8307f28046927ff2dd9a47050fcadcdb68837db3f00e9bda11d631` v2-signed Build ID `56ef903a3c98069fdfa3a207c9ab8e0d1a076cca`. RP6 `216418` A/B (single-ring / cross-build captures): raw `c2` 27.73 ms G2G vs steady `c1` 32.41 ms; 60 Hz raw `p3` 40.21 ms vs steady `c4` 54.38 ms; filtered steady `c3` 30.62 ms/56 gaps; Interpreter `c5` 35.13 ms zero regression; `dt_rdy` GPU-completion asymmetry explains locked 33.41 ms unique-frame cadence -> Track 8d restores raw |
| 2026-12-27 | Track 8b Android game classification + `VK_GOOGLE_display_timing` future-timestamp present bypass (`feat/ps1-gpu-vulkan`, base `c2f3657ec`, committed `aa9efcc5b`, RP6-validated `versionCode 216417`): `android:appCategory="game"`/`android:isGame="true"`; Android Vulkan enables `VK_GOOGLE_display_timing` only when advertised and chains `VkPresentTimesInfoGOOGLE` (`CLOCK_MONOTONIC` +0.5 ms, incrementing `presentID`) with `PHOBOS_PS1_VK_DISPLAY_TIMING`/`debug.phobos.ps1.vk_display_timing` A/B gates; Vulkan CLUT timing cache sync (clipped/degenerate textured draws + invalidation/reset/restore points) with extended `testVulkanTexturedTimingCalibration`; `DisplayRefresh.surfaceFrameRate()` clean integer-multiple check (90 Hz-for-PAL no longer clears vote). Host: `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,319 (63/63 goldens) / VK 8,004 default/`NO_DUAL_SRC`/VVL+sync 0 hazards, `ps1-runahead` 238/238 SW/VK 1x/2x/4x, `ctest` 13 (12+skip), 15/15 shaders, ASan+UBSan clean, quiet bench SW 1.41 ms / VK 0.94/1.04/1.22 ms, Android JVM 118 suites/900 tests each flavor, post-commit APK 41,604,009 B SHA-256 `536dcaa231ac68c44bdd590dbeb8a27a2a96670d314060d30a0e34b800e0cb3f` v2-signed Build ID `ff49152e1043cb6fdbaf0db4ca8b652ac924642b`. RP6 `216417` A/B: manifest flags alone did not kill Penguin (`p1` dt=0 `queuePresentUs` 163,211 µs/s, max 13,026 µs, `avgRunUs` 8,955 µs, `avgFrameDelayUs` 3,306 µs); `VK_GOOGLE_display_timing` killed it 20× (`p2` dt=1 8,177 µs/s, max 224 µs, `avgRunUs` 6,403 µs, `avgFrameDelayUs` 6,326 µs; `p4` filtered 8,316 µs/s max 216 µs); 120 Hz beat 60 Hz in all four modes (VK4x 32.14 vs 40.21 ms, Filtered 34.97 vs 51.48 ms, SW Recomp 36.71 vs 70.24 ms, SW Interp 36.13 vs 90.71 ms), zero Interpreter regression; raw +0.5 ms timestamp raised 120 Hz SF >20 ms cadence gaps to 32/56 (25.1/8.4 ms alternation) -> Track 8c steady deadline (RP6 `216418` showed steady did not eliminate gaps and measured higher latency; Track 8d restores raw default) |
| 2026-12-27 | Track 8 PS1 recompiler false self-branch idle fix, Vulkan timing calibration, DualShock protocol fix and 120 Hz surface-vote coordination (`feat/ps1-gpu-vulkan`, base `ab71db0e2`, committed `c2f3657ec`; RP6-validated `versionCode 216416`): MGS PTS-accurate m1..m7 all locked 30.0 FPS (27.96–30.62; `m2` 27.96 vs `m1`/`m3–m7` 29.30–30.62, idleExits 0); DualShock Select/Codec and Mode no-toggle/analog stick verified; Ape Escape a1/a2/a3 59.9 FPS; Penguin 120 Hz `penguinQueueBuffer` sleep 2.1–6.4 ms avg/present (live 126–385 ms/s; `m3` 407 / `m7` 450) identified despite SF 120 Hz Exact (60 Hz doubles SF latency; 120 Hz still ~18 ms faster end-to-end) |
| 2026-12-27 | Track 7 Optional PS1 Vulkan bilinear/anisotropic texture filtering + GPU dot-clock stats fix + PS1 UI (`feat/ps1-gpu-vulkan`, base `f82a96604`, committed `ab71db0e2`; host-verified 5,319 SW / 7,985 VK, 15/15 shaders, ASan clean; post-commit APK `216415` 41,602,325 B SHA-256 `0f1f7ad8ecb2b55e82389a9b024f18705f1c44ce214e135420829567fdfce7cd` v2-signed Build ID `6fcf59c95a416518101a48a883754157a71aee8c`; early RP6 `216415` confirmed periodic GPU stats and Bilinear/Aniso 8x ~59.9 FPS; full RP6 matrix paused for Track 8) |
| 2026-12-27 | Track 6b PS1 Vulkan/input telemetry (branch `feat/ps1-gpu-vulkan`, base `a278f6e7e`, uncommitted): disables Android duplicate-frame `presentSkip` (60 Hz present cadence for 30 FPS games, avoiding Qualcomm `penguinQueueBuffer` 16–33 ms `vkQueuePresentKHR` sleep), removes all temporary diagnostic scaffolding, keeps split `queueSubmitUs`/`queuePresentUs`/`maxQueueSubmitUs`/`maxQueuePresentUs`/`presentSubmits` stats; `GPU::statsAdvance` periodic 1s stats; filtered hi-res `present.frag` (unchanged exact 1x; 2x/3x/4x bilinear/2x2 box-equivalent taps clamped to display rect; 24bpp canonical; glslang 16.7.0 14/14 valid); accurate PS1 Internal Resolution/3D geometry/Run-Ahead helper text; opt-in Android KeyEvent/MotionEvent `eventTime` -> JNI arrival `eventAgeUs` telemetry (zero allocation/off-path work). Host: `ps1-gpu` 5,317 Software (63/63 goldens), 7,118 Vulkan default/no-dual/VVL/sync all 0 hazards; `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B); `ctest` 13 (12+skip), `ps1-recompiler` 162, `ps1-controller` 95, `phobos-desktop-tests` 220; mixed bench Software 1.39 ms/717.2 FPS, Vulkan 0.95/0.97/1.14 ms at 1x/2x/4x; Android JVM 117 suites/893 tests each flavor; APK 41,570,341 B SHA-256 `99194927c17ec155ae1909b81813eee4dc15b53d005b50c3f3dfe7ef1edba2dc` versionCode `216413` Build ID `3d6642ddef17368d28d589ddb8e061666459da32`; RP6 re-validation pending user clearing access |
| 2026-12-26 | Track 6 PS1 Vulkan live-switch collapse, per-frame swapchain rebuild and FillRect readback (`feat/ps1-gpu-vulkan`, committed `a278f6e7e` on base `de5c278b4`): PS1 SurfaceView `surfaceEpoch` + native `WindowOwner`/generation guard, clean Vulkan teardown/fallback notice, one scanout sync per frame, Run-Ahead suspended serialize fast path, pre-launch PS1 Renderer/Resolution settings, `VK_SUBOPTIMAL_KHR` stale-only bounded rebuilds, persistent PS1 `VkPipelineCache`, FillRect no pre-readback + partial-fill overlay, atomic `GPU::Stats::enabled`, `swapRebuilds` in `PS1 VK stats`; host-verified `ps1-gpu` 5,310 Software (63/63 goldens) / 7,078 Vulkan (default/no-dual; suite exercises 2x/4x internally, 0 validation/sync hazards), `ps1-runahead` 238/238 SW/VK, ASan+UBSan clean, Android JVM 890/890 each flavor, APK 41,559,597 B SHA-256 `11d6ed82ec427efdd3a5948f47ce9812c7dbb11fbe5a9727b4a4d1ec06c9ce16` Build ID `5c572449e859ea1e61e77a13c697e52d2e20a656`; RP6 validation pending device access |
| 2026-12-26 | Track 5 + 5b PS1 Vulkan (`feat/ps1-gpu-vulkan`, `80568b77a` `216410` -> `a75a4f1f9` `216411`): hardware triangle/color-attachment renderer replacing the CPU-span/SSBO backend, single Nx target + merged draw+present submit fixing 216410 stale-filter black holes and +3.65 ms/frame overhead; **RP6 Adreno 740 `216411` validation:** paced Vulkan 1x/2x/4x **59.900/59.890/59.870 FPS** (10.15/11.03/11.50 ms, 0 Over20ms, 0 cbUnderruns, MAILBOX 5 images 1440x1080, 120.00001 Hz locked), `draws/s` at 2x/4x 1,508–1,520 → 757–760 (1x flat 754.9 → 753.2), `passes/s` at 2x/4x 124.6–124.7 → 92.2–92.4 (1x flat 92.4 → 92.33); uncapped FF **144.00/143.94/146.83 FPS** (+6%/+13%/+11% vs 216410; 3.50x/3.84x/3.93x vs 216409's 41.1/37.5/37.3), Software 1x 267.28 FPS / 3.762 ms and CPU interpreter paced 59.886 / 10.122 ms (zero regression); input latency 19.75/17.29 ms (SW RA0 16.21 ms); 2x/4x black-hole defect fixed (0 black rows, 0.943–0.944 coverage, 8/8 recaptures clean, monotonic 1x<2x<4x sharpness); 0 crashes/ANRs/fallbacks/Vulkan errors; 15/15 PS1 + 5/5 GB saves byte-identical; APK 41,549,793 B SHA-256 `a468079b8cec9b071e84ae0e7bccd4e6d2f1e3f13d9e5ec9da7748ac379899dd` Build ID `bee2369fb5b7508f1f23210f7b3bf61c447c8f23`; Software/1x default, Vulkan opt-in |
| 2026-12-25 | Track 4a Android input/rumble (`feat/ps1-gpu-vulkan`, committed `6035eb57d` on base `14a1a82f6`, R2 review fixes): API 30+ unbuffered dispatch with `0x13` class-only mask + clean clear, API 26–29 touch-only per-event dispatch with attached-window guard; touch haptics on coalesced background HandlerThread with synchronous JNI push first; packed strong/weak rumble at 60 Hz sustained `repeat=0` waveform with API 31+ gamepad `VibratorManager` dual/single routing (per-motor restarts), handheld fallback and immediate cancel; analog-only L2/R2 fallback (0.35/0.25 hysteresis, OR-safe with keys, respects consumed hotkey modifier) and RX/RY right-stick/axis-binding fallback, zero per-event allocations; desktop build + ctest 13, desktop tests 220, `ps1-controller` 95/95, `ps1-runahead` 238/238 both modes, `ps1-recompiler` 162/162, `ps1-gpu` 5,310 Software / 6,695 Vulkan 0 failed; Android JVM 114 suites / 882 tests each flavor, APK 41,533,481 bytes SHA-256 `a1258d5f44cd6abb4d4eb9723b86a36cde7709a88ebd5f613cee8d9f3efaa7d5` Build ID `5ed07d7e4b7c0c66b653b84f1ffba3c19a95e4c0`; device-validated on RP6 in `216409`–`216411` |
| 2026-12-25 | RP6 validation of `0fc4c4e57` (`versionCode 216402`): MGS CHD cold boot 0 stalls (was 13.04 s), Konami ~6 s (was ~19 s), 0 audio xruns, 473–499 MB RAM (was 1,158 MB); Ape Escape 0 stalls, 437.6 FPS peak, 462–471 MB |
| 2026-12-25 | Track 3 PS1 Vulkan Phase 2b (`feat/ps1-gpu-vulkan`, committed `14a1a82f6`): 2×–4× dual-resolution N× storage-image target with 64×32 tile ownership, prepare/invalidation for uploads/fills/copies, true N× 16.16 fixed-point rasterization (`hires`/`prepare` shaders), N× 15bpp scanout compositing + canonical 24bpp, dynamic scan extent/shot at N×, live scale and Software↔Vulkan switching with Android window handoff, PS1-only Renderer/Internal Resolution settings (`Software`/`Vulkan`, 1×–4×) and ADB overrides; 63/63 goldens byte-exact at 1×, `ps1-gpu` 6,695/6,695 Vulkan (5,310 Software), 0 Vulkan validation errors, `ps1-runahead` 238/238 both modes and at 2×/4× with exact `4,421,117` B state, Clang ASan+UBSan clean (known LSan only), Android JVM 864/864 each flavor, APK 41,522,097 bytes SHA-256 `1c58b3ddac67cc2cc23fe63bde85d8013ae3a81760c681c931928ca8eba1428f` Build ID `60b2b251931fcf7e01fc375d3d1df318e7e6a51f`; later RP6-validated in the Track 5/5b `216410` → `216411` progression | 2026-12-25 |
| 2026-12-25 | Track 3 PS1 Vulkan Phase 2a R2 (`feat/ps1-gpu-vulkan`, committed `37bab9bb0`): opt-in 1× byte-exact Vulkan PS1 GPU + GPU scanout + direct Android swapchain; validation-clean global SSBO self-dependency/barriers, flush-awaiting synchronize, transactional tryExecute rollback, retained-window lifetime and rotated acquire semaphores; 63/63 goldens match both modes, `ps1-gpu` 5,485/5,485 Vulkan (5,310 Software), Vulkan validation 0 errors, `ps1-runahead` 238/238 both modes, Clang ASan+UBSan clean (RADV LSan allocations only); Android JVM 858/858 each flavor, APK 41,491,661 bytes SHA-256 `5b4b856d2ba67ef683f569a243c14bf3d33f714482411018e1d9ff50344cf2f0` Build ID `1e3d7b59ff085d64c695d5157568a43fba4a6041`; default Software, later RP6-validated in the Track 5/5b `216410` → `216411` progression | 2026-12-25 |
| 2026-12-25 | Track 2 PS1 input latency/controller feel (`0df5e2214`, RP6 `versionCode 216406`): DualShock 133%/0%/analog-in-digital defaults live, allocation-free input path + JNI dedupe, PS1 high-refresh integer-multiple display selection (120 Hz locked 20/20, `AvgFrameTime 4.767` vs 15.547 ms), opt-in hybrid wait kept default 0, input→present median 15.6/10.6 ms RA0/1, PS1-only pause menu verified; host `ps1-controller` 95/95, `ps1-runahead` 238/238, `ps1-recompiler` 162/162, ctest 13; APK 41,427,741 bytes SHA-256 `1a800d467007e435be5b2e6ba931178a24ec8d3d73e39dc6af6383966b09bb3f`, Build ID `d99195368d666607cab7707e0278329d0dd11fba` |
| 2026-12-25 | Serializer bulk-copy fast path (`adaca5699`, RP6 `versionCode 216404`): `avgSerializeUs 14,200 -> 266–388 us`, `avgUnserializeUs 9,050 -> 274–456 us` (23.2 ms -> ~0.58 ms, ~40×); exposed four Run-Ahead JIT bugs (full cache wipes, libco JIT stack UAF, pre-emit budget spiral, sticky `writeQueue.stalled`); R2 fix on `fix/ps1-runahead-jit-retention` RP6-validated at `0f60321b1` (`versionCode 216405`): Ape Escape 59.90/55.25/37.38 FPS RA0/1/2 (software-GPU compute-bound, JIT resets=0/icacheClears=0), MGS 59.88/59.90/59.90 FPS RA0/1/2 (zero resets/xruns), old 120 → 60 Hz mode downshift measured (SF present 16.714 ms) |
| 2026-12-25 | PS1 input/audio latency (`6023be73f`, `versionCode 216403`, RP6-validated): AAudio low-latency callback live (`AUDIO_OUTPUT_FLAG_FAST`, `bufferSize=384` / 8.0 ms, `ring avg=25–28%`, `xruns=0`), `sync_video=1` `avgFrameDelayUs=7.4–8.3 ms` `Over20ms=0`; Run-Ahead bottleneck (23.2 ms byte-by-byte snapshot) identified |
| 2026-12-25 | PS1 Reset System now applies CPU Recompiler (override-safe), PS1 memory-card writes moved to a background writer with sync pause/unload flush, PS1-only pre-run frame delay, AudioDiag race/avg fix, gated >250 ms stall log; desktop build/tests green |
| 2026-12-24 | PSP Vulkan: fast-mode `Transform` field guard, kept `fog`/`depthRange`, projective `q <= 0` held coordinates; `tests/psp` 686 groups |
| 2026-12-24 | PS1 GPU Tier 1a/1b: golden parity harness (63 baseline goldens intact), gated `debug.phobos.ps1.gpustats`, specialized rasterizer and NEON scanout; `ps1-gpu` 5,310 checks, host 1.7–6.4× |
| 2026-12-24 | PS1 R3000A SLJIT recompiler: default-ON PS1-only CPU Recompiler toggle, 162/162 parity checks, `CodeMemory` 64 MiB; RP6 A/B +37.3% (*Ape Escape*) / +84.1% (*Metal Gear Solid*) median |
| 2026-12-23 | True two-frame interframe blending fix (previous-frame history, carry-free SWAR average, alpha preserved) plus `video-screen` host suite |
| 2026-12-23 | GBA S-3511A RTC month-rollover, BCD leap-year, year-wrap and corrupted-save self-heal fixes (WonderSwan copy too); host `s3511a-rtc` suite |
| 2026-12-23 | Non-N64 headroom sweep; Pixel Accuracy default ON for SNES/GBA/WonderSwan behind a Settings → Video toggle |
| 2026-12-23 | N64: 16-bit TMEM index restored, dynamic shader fallback, 4x perf fixes (#381); HUD horizontal wrap (#380); audio crackle with speed hacks/resume fixed, overclocking aligned with Mupen |
| 2026-12-22 | Live upscaling merged (#379); the sync subsystem reverted (`39344900c`) to restore accurate 4x rendering; GCC 11 desktop builds fixed |
| 2026-12-21 | N64 4x 60 FPS litany work: triple-buffered scanout, GPU-side write-mask clearing, clean RDP state on load, completed RSP VU/NEON coverage, native 16x8 tile rasterizer and TMEM upload shaders |
| 2026-12-15..18 | PSP and PS1 performance passes (#367, #368, #369, #374, #378); live graphics settings (#375); diorama and media UX (#362, #363, #365, #373); XMB color schemes (#377); perf-monitor fixes (#372); CI pruning (#376); 42 ares commits reconciled (#361) |
| 2026-12-06 | ConsoleForge PBR re-import of the Atari 2600 / Game Gear console GLBs (`27eff47e1`); a custom PSP-1000 console diorama followed 2026-12-15 |
| 2026-11-27 | Cartouche as the sole launcher UI; Style effects trimmed; verified on the RP6 |
| 2026-11 | PSP: Vulkan consolidation (one "Vulkan" choice = the fast mode), the GE on its own thread, pipelines made off the frame, slow-operation logging, experimental File I/O "Fast", fast-mode texture filtering above 1x (Chains of Olympus 5x: 28.50 → 24.89 ms a frame); upstream ares merged to 2026-11-06 |
| 2026-10-27..28 | Box art, game records, Continue Playing/Favorites rows (the Cartridge integration's first pull requests) |
| 2026-10-16 / 10-11 | v2.4.0 tagged / v2.0.0 ships the PSP core |
| 2026-10 | The hotkey system (Android and desktop); touch controls out of the edge gestures; MSX tapes and tape saving; ZX tape controls, loading speed and fixed save states; Neo Geo CD sound, faster loading and the CDZ drive; multi-disc games; games load in place; firmware matched by content; LaserActive, Pocket Challenge V2, Mega 32X/Mega CD 32X, Super Game Boy and Arcade exposed; GBC boot ROM and SGB scheduler fixed |
| 2026-09 | The touch-controls overhaul; the N64 performance series (Task 72's follow-ups and Task 68's RSP VU/NEON: 50.6 → ~59.9 FPS in the Mario vs Boo benchmark); themes and style effects; the performance HUD; frontend launch support; the app updater; N64 save import/export |

## Active open roadmap and known issues

The canonical dispositions are in [implementation-plan.md](implementation-plan.md); the headline
open items:

- **Task 63 — PS1 R3000 recompiler.** Shipped 2026-12-24 (default ON, PS1-only toggle,
  interpreter fallback, 162/162 parity checks; see the section above).
- **Task 64 — PS1 GPU off-CPU / Vulkan.** Milestone 0 + Tier 1a (fill/DMA/timing) and Tier 1b
  (bit-exact software rasterizer and NEON scanout) landed 2026-12-24. **Tier 2 Phase 2a**
  (2026-12-25, branch `feat/ps1-gpu-vulkan`) adds the opt-in 1× byte-exact Vulkan PS1 backend
  + direct Android swapchain: all 63 native goldens match byte-for-byte in both modes,
  `ps1-gpu` 5,485/5,485 checks in Vulkan mode (0 Vulkan validation errors), `ps1-runahead`
  238/238 in both modes with exact `4,421,117`/`4,421,658` B save states; default remains
  Software. **Phase 2b** (2026-12-25, same branch) adds 2×–4× dual-resolution upscaling and the
  PS1-only Renderer/Internal Resolution pause-menu settings with live switching; host tests,
  validation and Android builds pass. **Track 5 / 5b** (`80568b77a`, `versionCode 216410` →
  `a75a4f1f9`, `versionCode 216411`)
  replaces the CPU-span/SSBO Vulkan backend with a true hardware triangle + RGBA8/R16 color-attachment
  renderer (lazy tile resolves, exact 1x coverage/fixed-point shading, hardware dual-source and
  two-pass semi blending, stencil mask, compute unpack, direct 15/24bpp present) and fixes the
  `216410` 2x/4x stale-filter black holes and double-submit/duplicate-present overhead with a
  single Nx target, one merged draw+present submission and duplicate-present skip. Host
  `ps1-gpu` 5,310/5,310 Software with 63/63 goldens and 6,974/6,974 Vulkan, 0 Khronos
  validation/sync hazards. **RP6 Adreno 740 `216411` validation:** paced 1x/2x/4x 59.87–59.90
  FPS (0 Over20ms, 0 underruns, MAILBOX 5 images 1440x1080, 120.00001 Hz locked), uncapped FF
  144.00/143.94/146.83 FPS (3.50x/3.84x/3.93x vs 216409 SSBO Vulkan), input latency
  19.75/17.29 ms (matched Software RA0 16.21 ms), full 4:3 visuals at 1x/2x/4x with 0 black rows
  (8/8 recaptures clean) and monotonic sharpness, 0 crashes/fallbacks/Vulkan errors, 15/15 PS1 +
  5/5 GB saves byte-identical. `Software (exact)` remains untouched and default (Vulkan
  opt-in). **Track 6** (2026-12-26, same branch, base `de5c278b4`, uncommitted) fixes the RP6
  Ape Escape diagnostic findings: live Software ↔ Vulkan SurfaceView `surfaceEpoch` + native
  `WindowOwner`/generation guard and unrecoverable-surface Software fallback notice, one scanout
  VRAM sync per frame, Run-Ahead suspended serialize fast path, pre-launch PS1 Renderer/Internal
  Resolution settings, `VK_SUBOPTIMAL_KHR` transform-only staleness fix + bounded rebuilds + reused
  present pass/pipeline + persistent `VkPipelineCache` (`swapRebuilds` in `PS1 VK stats`), and
  FillRect without the pre-fill GPU→CPU readback; host `ps1-gpu` 5,310 Software (63/63 goldens) /
  7,078 Vulkan, `ps1-runahead` 238/238, ASan+UBSan clean, Android JVM 890/890 each flavor, no
  validation/sync hazards. **Next:** independent review, commit and RP6 validation (pending), then
  further device profiling/title coverage before considering a default change.
- **PS1 input/audio latency and Run-Ahead (`6023be73f` RP6-validated; serializer `adaca5699` RP6-validated `versionCode 216404`; JIT retention fix RP6-validated at `0f60321b1` `versionCode 216405`):**
  AAudio low-latency callback (`bufferSize=384` / 8.0 ms, `ring avg=25–28%`, `xruns=0`), PS1 sync
  present and adaptive frame delay (`Over20ms=0`, `avgFrameDelayUs=7.4–8.3 ms`) are validated on
  RP6 (`versionCode 216403`). Serializer bulk-copy cut snapshot cost `23.2 ms -> ~0.58 ms` on RP6
  (`216404`); that build exposed four Run-Ahead JIT bugs (full cache wipes, libco JIT
  return-address UAF, pre-emit budget spiral, sticky `writeQueue.stalled`). The branch
  `fix/ps1-runahead-jit-retention` defers code-pool release while a compiled frame/Run-Ahead stack
  is live, keeps `writePages` null and pends a rebuild until unpinned, retains only verifiably
  unmodified look-ahead blocks, derives post-restore `writeQueue.stalled` from the queue, and
  refuses over-budget emits; host `ps1-runahead` 238/238 (state size `4,421,117` B) and
  `ps1-recompiler` 162/162 pass with Clang 23.1.7 ASan+UBSan (pre-existing `MemoryCard`
  `Writable` leak suppressed); Android JVM 838/838 tests across 106 suites and
  `app-modern-release.apk` 41,415,501 bytes, SHA-256
  `dbc68913b090fd9fbb7e407fa32507c85d54a7ee619ab0f2c1ec763007c9fd94`, Build ID
  `7248dbc8017e0dfd3954b680e1c79592343a0613` on the uncommitted tree (`versionCode 216404`).
  RP6 `versionCode 216405` validated Run-Ahead at `0f60321b1` (`Ape Escape` 59.90/55.25/37.38
  FPS, software-GPU compute-bound; `Metal Gear Solid` 59.88/59.90/59.90 FPS with zero JIT
  resets/icache clears, zero xruns, `cbUnderruns 14/0/0`) and measured the old 120 → 60 Hz
  `DisplayRefresh` downshift (SurfaceFlinger present mean 16.714 ms). Next: independent
  cross-family review of Track 2.
- **Track 4a — Android input dispatch, touch haptics, sustained dual-motor rumble and
  analog/right-stick fallback (`feat/ps1-gpu-vulkan`, committed `6035eb57d`, device-validated on
  RP6 in `216409`–`216411`):** API 30+
  unbuffered dispatch (`0x13` source-class mask, cleared on leave/background) and API 26–29
  touch-only per-event dispatch; touch haptics moved to a coalesced background HandlerThread
  after the synchronous JNI push; native packed strong/weak rumble polled at ~60 Hz with
  sustained `repeat=0` waveform, API 31+ gamepad `VibratorManager` routing and handheld
  fallback; L2/R2 analog-axis fallback (0.35/0.25 hysteresis, OR-safe with keycodes) and
  RX/RY right-stick fallback when Z/RZ motion ranges are absent; desktop build + ctest 13,
  host tests all green, Android JVM 882/882 each flavor, APK `app-modern-release.apk`
  41,533,481 bytes SHA-256 `a1258d5f44cd6abb4d4eb9723b86a36cde7709a88ebd5f613cee8d9f3efaa7d5`
  Build ID `5ed07d7e4b7c0c66b653b84f1ffba3c19a95e4c0`; device-validated on RP6 in `216409`–`216411`.
- **Track 2 — PS1 end-to-end input latency and controller feel (`feat/ps1-input-latency-feel`,
  committed `0df5e2214`; RP6-validated at `versionCode 216406`):** DualShock sensitivity default
  133% / deadzone default 0% / analog-in-digital on (PlayStation-only menu, applied live),
  allocation-free per-event input path with JNI state dedupe, PS1-by-default high-refresh
  integer-multiple `DisplayRefresh` selection with `debug.phobos.display.prefer_high_refresh=0|1`,
  and opt-in `debug.phobos.ps1.hybrid_wait_us` / `.input_latency_log` probes. RP6: 120 Hz locked
  all 20 samples (`AvgFrameTime 4.767 ms` vs 15.547 ms at 60 Hz; SF period 8.333 ms vs
  16.667 ms), 0 xruns/0 Over20ms at 120 Hz, hybrid wait 0 vs 500 µs measured no benefit (kept
  default 0), input→present median 15.6 ms button-press RA0 / 10.6 ms RA1, PS1-only pause menu
  verified with zero non-PS1 leakage. The follow-up Track 3 work above is based on it.
- **N64 ROM-hack bugs, open since 2026-10-03** (found by the boot pass of every game on the
  RP6): *Super Mario 64 B3313 v1.0.2 Hotfix 3* stops at boot — it boots into RAM, then loops at
  PC `0x80246DD8` taking ~210,000 exceptions a second, which reads as an interrupt the game's
  handler can't clear; the CP0 Count/Compare timer (implemented differently from upstream) is
  the first suspect; the hack's UAA2 build runs. In the 2026-12-31 RP6 N64 library sweeps
  (APK `216435`), it stayed black through 38 s after boot and is queued for a 90 s RP6 boot check.
  *F-Zero ZX Overdrive v1.0.2*'s black picture was addressed in `v2.5.0` via the opt-in Clamp
  RDP Scissor to VI (`2b0e5740f` / PR #390).
- **Accuracy-vs-speed defaults:** measured and decided 2026-12-23 — Pixel Accuracy defaults
  ON (Settings → Video toggle) and the `PROFILE_PERFORMANCE` choices stay opt-in; see the
  [audit](performance-audit.md#where-phobos-trades-accuracy-for-speed-today).
- **GBA S3511A RTC October rollover:** fixed 2026-12-23 (BCD month decode, BCD leap-year,
  year wrap, 12-hour advance, corrupted-save self-heal and bounded catch-up; WonderSwan copy
  too; `s3511a-rtc` host suite).
- **PSP *007: From Russia with Love* texture flickering/warping:** fixed 2026-12-24 (fast-mode
  transform field guard, `fog`/`depthRange` in kept pixel state, projective `q <= 0` held
  coordinates, full-source boxed texture re-watch).
- **Deferred tasks:** 13c (several controllers at once), 14/15/18/19 (responsive UI,
  polish/shader menu, video options, UI coloration), 51 (ZX multi-tape swap, multi-file ZIP
  picker), 59 (write-through dcache bypass, parked high-risk), 60 (per-game hash overrides), 61
  (proper release signing — the committed keystore is public; the owner's decision), 65 (SNES
  65816 recompiler), 66 (GBA ARM7TDMI recompiler), 67 (Genesis performance VDP), 70 (ZX Z80
  recompiler), 71 (dynamic speed compensation). See the plan's tables.
- **PSP:** no network play; the God of War games are still slow in the software renderer; the
  library run is a minute per game, not a playthrough; speed work measured on the M1 still waits
  for its RP6 measurements; the ~92–97 ms stall after a warm-cache state load is not pipeline
  work and is unexplained.
- **Neo Geo:** a fresh bounded matrix pass for any remaining game-specific audio/input/graphics
  reports; the core-level fixes are historical, not a blanket compatibility claim.
- **N64 4x caveats** (December 2026 litany): one brief 26–27 ms Conker scene hitch (not
  sustained or repeatable); the Mario Kart 64 slot-state harness artifact (a fresh launch is
  clean at 59.9 FPS).
- **Device checks still owed:** entries the plan records as "no device check yet" (among them
  the 2026-11-25 Cartridge controller fixes — a physical A-hold check on a real device).
- **README showcase rewrite:** planned 2026-09-30, not a priority yet.

## Build, test and device workflow notes

- **Android:** `cd android && ./gradlew assembleDebug` (or `assembleRelease`); JVM unit tests:
  `./gradlew :app:testModernDebugUnitTest` — CI runs this on every pull request, master push and
  tag (legacy and modern share Kotlin sources). The Replit wrapper
  `bash scripts/build-replit.sh <task>` sets that environment's SDK/JDK paths.
- **Desktop:** `cmake --preset linux-x64 && cmake --build build/linux-x64 && ctest --test-dir
  build/linux-x64 --output-on-failure` (presets: `linux-x64`, `windows-x64`,
  `windows-x64-cross`, `macos-universal`).
- **Host suites:** `tests/allegrex/run-tests.sh` and `tests/psp/run-tests.sh`, plus the `ctest`
  suites under `tests/` (Neo Geo CD, RSP VU/NEON, RSP recompiler, GBC boot ROM, SGB scheduler,
  intro, desktop; `PHOBOS_DESKTOP_TESTS` adds `s3511a-rtc`, `ps1-recompiler`, `ps1-gpu`,
  `ps1-runahead`, `ps1-controller`, `video-screen` and `vfs-cdrom`). A host suite is never device evidence.
- **FFmpeg** (the PSP's ATRAC3/MP3/H.264 decoders) is built by `thirdparty/ffmpeg/build.sh`;
  offline, put `ffmpeg-9.0.2.tar.xz` in `.cache/ffmpeg` or build with `-Pphobos.ffmpeg=OFF`
  (Android) / `-DPHOBOS_FFMPEG=OFF` (desktop), which drops the PSP's music and movies.
- **Device (the owner's RP6: Retroid Pocket 6, Snapdragon 8 Gen 2 / Adreno 740):** ADB over
  Wi-Fi; package `com.phobos.emulator`; ROMs on the external SD card; Phobos's data under
  `/storage/emulated/0/Emulation Settings/Phobos/` (save states in `States/<System>/` — do not
  overwrite the player's slots). Serialize all benchmarks; never run while the owner is
  playing; restore any settings, saves or states testing touched.
- **Device measurement properties** (adb `setprop`, read as a game starts; the complete list):
  `debug.phobos.psp.renderer`, `.resolution`, `.gethreads`, `.geoverlap`, `.gpustats`,
  `.slowlog`, `.failcheck`, `.vk_display_timing` (`0|off|false` disables the PSP Vulkan
  `VK_GOOGLE_display_timing` timestamp; default on when advertised), `.vk_stats` (`1` logs
  `PSP VK stats:` per second with `queueSubmitUs`/`queuePresentUs`/max counters); `debug.phobos.bench.ff`;
  `debug.phobos.frame_delay` (`0` disables the cross-core adaptive pre-run delay, default `1`),
  `debug.phobos.loop_stats` (`1` logs `Loop Stats: core=... avgFrameDelayUs=... avgRunUs=...
  marginUs=...` per second, default off); `debug.phobos.accuracy.{sfc_ppu,gba_px, ws_px}`;
  `debug.phobos.ps1.recompiler`, `.ps1.stats`, `.ps1.gpustats`,
  `debug.phobos.ps1.sync_video` (`0`/off disables PS1 synchronous presentation; default on),
  `debug.phobos.ps1.runahead` (`0|1|2` look-ahead frames),
  `debug.phobos.ps1.analog_sensitivity` (`100..150`), `.analog_deadzone` (`0..30`),
  `.analog_in_digital` (`0|1`), `.hybrid_wait_us` (`0..2000`), `.input_latency_log` (`0|1`),
  `.renderer` (`vulkan|software`; default software, exact 1× opt-in), `.internal_resolution`
  (`1|2|3|4`; Vulkan internal upscale, default 1) and `.failcheck`
  (`1`: force the Vulkan start-up check to fail for fallback tests), plus
  `debug.phobos.display.prefer_high_refresh` (`0|1`, authoritative A/B override for the
  Settings → Video **Low-Latency High Refresh** toggle, which defaults on for all cores). The
  PSP's fast file I/O is a live setting (Settings and the pause menu, through JNI), not a
  property; master reads no `debug.phobos.n64.*` properties. The runner's `PHOBOS_GPU_STATS`
  and `--frame-times` are documented in `tools/psp-runner/README.md`.
- **Versioning:** versionCode is 200000/210000 + the commit count (from 2.0/2.1); versionName is
  the tag on a tagged commit, else `<tag>-<commits>-g<hash>`. Nightlies publish on every master
  push; the release keystore is committed (public), so in-place updates keep data but switching
  keys would need one uninstall and reinstall per device.
- **Documentation hygiene:** see root `AGENTS.md` — update the plan, the audit and this handoff
  in the same change; prune rather than append; no private host paths in any repo file.
