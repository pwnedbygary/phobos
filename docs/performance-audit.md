# Phobos performance audit — current

**Reconciled 2027-01-01 against master `812fde1c6` (PR #393 merged: PSP Core Tests CI fix `1a9bde565` + v2.5.0 docs `84ba16bf3`; v2.5.0 tagged at `407f73830`) plus branch `feat/n64-controller-pak-auto` (N64 Player 1 Controller Pak Auto mode, pending commit after review; RP6-validated at versionCode 216450; see the newest entry below) plus branch `feat/ps1-gpu-vulkan` at
`99c8e8b00` and branch `feat/global-low-latency-present` (Global Low-Latency Phase 1 committed
at `2b18540a1` / `78831fbc2`, RP6-validated at `versionCode 216421`; Milestone A polish/fixes
and Stage 1 Mario Tennis 4× RP6 profiling committed at `d45559d71` / `2327fb472`, RP6-validated
at `versionCode 216423`; Global Low-Latency Phase 2 shared Android Vulkan blit presenter
committed at `f04b48db4`, RP6-validated at `versionCode 216425`; N64 4× optimization pass
committed at `ee332a831` (base `240b12c12`), RP6-validated at `versionCode 216426` and
post-commit `versionCode 216428`; PS1 Vulkan Wave 1 baseline `216428` (`ee332a831` + docs
`940d723ce`) vs Wave 1 `216429` (`2.4.0-718-g940d723ce`, pre-M1 run), M1/m1/m3 fixes committed at
`61bd2325f`; PS1 Vulkan Wave 2/2b committed at `76d2b5917`, RP6-validated at
`versionCode 216430`; `AGENTS.md` orchestrator rules committed separately at `801d61c7f`, with low-quota/lead-dispatch updates at `f56aa2069` / `dcd738ead`; N64 TMEM OpUndef fix + opt-in RSP Overclock (1x–4x) committed at `40440157f`, RP6-validated at `versionCode 216433`; N64 bounded save-import fix (*Mischief Makers* menu-selection freeze) committed at `c05aa32b3`, RP6-validated at `versionCode 216434`; N64 opt-in Clamp RDP Scissor to VI (*F-Zero ZX Overdrive* race-start/attract deadlock fix) committed at `2b0e5740f` (base `c05aa32b3`), RP6-validated at `versionCode 216435`; N64 VI interlaced even-coincidence fix (*Junkrunner 64* `cfg_pending == 0`) committed at `e73bda3e4` (PR #391, merged to `master` at `2c26781ab`), RP6-validated at `versionCode 216436`; PS1 Windows desktop build fix committed at `0a792bfdf` + `0f5789219` (PR #392, merged to master at `407f73830`, tagged `v2.5.0`)).** This document carries the measurement
methodology, the accuracy-vs-speed defaults Phobos inherits, the N64 performance history in
summary, and the open performance items. The superseded September 2026 drafts ("no speedup
established", the pre-measurement investigation backlog, the per-day follow-up essays) are
preserved in git history; this file's previous versions include them.

## Identity and scope

- Repository: https://github.com/pwnedbygary/phobos, branch `master`. The measurement device is
  the owner's **Retroid Pocket 6** (RP6: Snapdragon 8 Gen 2 — Cortex-X3 prime at 3.19 GHz, 2×
  A715, 2× A710, 3× A510; Adreno 740), Android, with the Turnip driver unless stated.
- The pinned user-supplied reference is
  [mupen64plus-ae-turnip](https://github.com/pwnedbygary/mupen64plus-ae-turnip) stable tag
  `v336` (`dc955483a97daa99cb1f9db06e2334464fa1664d`; debug/DD branches excluded). Its app
  profiles default `SynchronousRDP=False`; its "Parallel" profile is new_dynarec +
  `rsp-parallel` at 1x. A source tag does not identify an installed APK: device, driver, ROM,
  settings, APK identity and traces are all required before any comparison.
- Upstream [ares](https://github.com/ares-emulator/ares) is context, not a drop-in performance
  or behavior reference.
- **A matched Phobos/v336 comparison (attested APKs, same device, driver, ROM, scene, settings,
  paced runs, repeated traces) has still not been made, and no overall speedup or parity is
  claimed.** Historical device reports remain regression targets, not current measurements.

## Measurement methodology

The rules every performance claim in this repository must satisfy:

1. **Serialize device work.** Never run headless runs while the user is playing or another
   benchmark is active; check the device is idle first; never force-stop an active session;
   restore any configs, saves or state files testing touched.
2. **Benchmark in-game save states, not menus or title screens**, and use the same state and
   scene for A/B comparisons. The standing N64 benchmark is the owner's slot-0 **Mario vs Boo**
   save state (Mario Tennis): launch, load the state with Z+L1, sample 30 s, two runs per build.
   The Mario Tennis attract loop is not reliable (the demo diverges after 25–45 s).
3. **Interleave A/B runs on matched thermal state and repeat.** Treat unpaired single-run deltas
   of a few percent as noise until reproduced interleaved. Record thermal status.
4. **Build with the CI toolchain.** Release builds from NDK 28.2 (a local NDK 26.1 build ran
   10–15% slower and was not used for comparisons). Verify the actual APK identity
   (versionCode/versionName, SHA-256) before and after a measurement series.
5. **External profiling first.** CPU profiles from `simpleperf` against local builds carrying
   `<profileable android:shell="true"/>` (never committed); per-thread CPU from
   `/proc/<pid>/task/*/stat`; FPS and frame times from the 1 Hz `Emulation Stats` log. If
   external traces cannot attribute a candidate, add only a separate reviewed, opt-in,
   fixed-size stage recorder with measured overhead. Keep emulated timing unchanged.
6. **Separate cold from steady state.** The first seconds after a state load include JIT
   recompiling and (for the PSP's Vulkan renderer) pipeline compilation; note or warm up
   first-run effects before reporting. Let a scene settle 18–45 s before measuring, then record
   30 s (litany) or 90–110 s (long runs) of continuous gameplay with no interruptions.
7. **Presented frames, not just emulation stats.** SurfaceFlinger timestats / present-interval
   histograms catch pacing problems the 1 Hz stats hide; the December 2026 4x work measured both
   (blink metrics plus screenrecord-separated perf windows).
8. **Host suites are never device evidence**, and a passing unit test does not prove a visual fix.
   Verify what is actually rendered on screen (full-resolution crops of the 3D geometry, not the
   scaled HUD) when a rendering claim depends on it.

Device-side tooling:

- **N64/Android:** the `Emulation Stats` log, SurfaceFlinger timestats and screenrecord-based
  present-interval measurement; the December 2026 litany harnesses were out-of-repo adb scripts.
  Master reads no `debug.phobos.n64.*` properties.
- **PSP:** `tools/psp-runner` with `--frame-times FILE` (each frame's host time in milliseconds,
  flushed as the frame ends) and `PHOBOS_GPU_STATS=1|time|draws` (counts, per-kind GPU time,
  per-draw CSV; full descriptions in `tools/psp-runner/README.md`); the measurement properties
  `debug.phobos.psp.renderer`, `.resolution`, `.gethreads`, `.geoverlap`, `.gpustats`,
  `.slowlog` (core stdout/stderr to logcat; the Vulkan backend logs every operation of 5 ms or
  more), `.failcheck`, `.vk_display_timing` (`0|off|false` disables the Android PSP Vulkan
  `VK_GOOGLE_display_timing` timestamp; default on when advertised) and `.vk_stats` (`1` emits a
  per-second `PSP VK stats:` line with `queueSubmitUs`/`queuePresentUs`/max and recording/
  submitting/waiting totals), read as a game starts (`docs/psp-core.md` records them).
- **PS1/Android:** `debug.phobos.ps1.recompiler`, `.stats`, `.gpustats`, `.vk_stats`,
  `.sync_video`, `.runahead`, `.analog_sensitivity`, `.analog_deadzone`, `.analog_in_digital`,
  `.hybrid_wait_us`, `.input_latency_log`, `.renderer` (`vulkan|software`),
  `.internal_resolution` (`1|2|3|4`), and `debug.phobos.display.prefer_high_refresh`
  (documented in `docs/handoff.md`); plus cross-core `debug.phobos.frame_delay` (`0` disables
  the generalized adaptive pre-run delay, default on) and `debug.phobos.loop_stats` (`1` logs
  `Loop Stats: core=... avgFrameDelayUs=... avgRunUs=... marginUs=...` per second, default off;
  the existing `PS1 Loop Stats:` format is unchanged); `PS1 Loop Stats:`/`PS1 JIT Stats:`/
  `PS1 InputLatency:`/`PS1 VK stats:`/`Loop Stats:`/`PSP VK stats:` lines and `dumpsys
  SurfaceFlinger --latency` for present timing.

## SyncFull correctness gate

`ares/n64/rdp/render.cpp` raises the MI DP interrupt and clears busy state; Phobos waits for the
timeline first. The renderer receives live RDRAM and exposes hidden RDRAM; the CPU fallback reads
RDRAM directly. Changing interrupt timing without a GPU completion/visibility ownership model can
expose stale framebuffer data. Audit CPU reads/writes, DP DMA, hidden data, readback barriers,
command boundaries and interrupt acknowledgement together; require tests for framebuffer effects,
reset, state save/restore, quit/reload, GPU timeout and DP interrupts before considering an async
design. No blind removal of synchronization, watchdog additions or fake completion. Never
acquire `vulkan.mutex` in an abandon path.

The user authorized the opt-in **Asynchronous RDP** setting (N64 Experimental, default off) on
2026-09-24; its path drains the GPU (bounded 2 s timeline wait, never on an abandon path) before
state save, state load and reset. The default stays synchronous. The 2026-09-25 profiling then
showed the SyncFull wait was *not* the N64 bottleneck (the emulation thread stayed 86% busy with
it on) — the real costs are listed below.

## N64: what made it slow, and what shipped (2026-09 to 2026-12)

Measured on the RP6 against the owner's Mupen64Plus-AE `Parallel` profile (same Turnip driver):
Mupen presented 59–62 FPS with the emulation thread at ~22% of a core; Phobos's baseline (CI
build `373cec0`, the Mario vs Boo match) was **50.6 FPS average, worst second 27.1, frame-time
p90 26.2 ms, emulation thread 84–86% of the X3**. The costs, in order:

1. **A full synchronize after every JIT block.** The JIT budget was clamped at zero once CP0
   Count passed Compare (~92 s at the default countPerOp), so every block ended in
   `CPU::synchronize()` (~3 million times a second in the match) and the RSP ran in tiny slices.
   *Fixed:* the budget uses the distance to Compare modulo 2³³ (syncs ~3 M/s → ~46 k/s).
2. **A futex syscall per audio sample and per RDP command** (~15% of the emulation thread).
   *Fixed:* audio handed over in blocks (every 256 stereo frames); the RDP ring wakes only a
   sleeping worker, at most once per 128 words within a batch.
3. **Per-dispatch block lookup** (~9 million dispatches/s; the state key rebuilt ~25 fields per
   lookup). *Fixed:* cached state-key mode bits, a 4096-entry inline fast lookup, `-fvisibility=hidden`.
4. **PLT/GOT indirection** on internal calls. *Fixed* with the visibility change.
5. **Frame-boundary waits** (`Screen::frame` spinning on `usleep(1)`; the screen mutex held
   across the platform present, capping fast-forward at 60 FPS). *Fixed:* the handoff is now a
   mailbox (fast-forward 90–134 FPS in Mario Tennis).

The follow-up series (September–October 2026, each measured one at a time on the Mario vs Boo
state or its litany): same-section unconditional `J` linking (~59.8 FPS mean); the emulation
thread pinned to the fastest core, re-applied every frame (59.4/59.5, default on); the RSP
pipeline-hash skip restored to upstream's unconditional copy (59.9/59.9, worst second 59.6,
~90% fewer frames over 20 ms); taken branches to earlier instructions of the same block stay in
the JIT block (fast-forward 89.2 → 95.4 FPS); an exact idle-loop skip while fast-forwarding
(103 → ~111 FPS); the opt-in busy-wait between frames, executing `WFE` (intervals over 20 ms
46–56 → 36–37 per 30 s; battery draw 4.76 → 4.15 W); binary fences on Turnip; parallel-RDP
keeping up to 256 render contexts in flight (showcase frames over 20 ms 11–16 → 0–2 with the
opt-ins on); the VI pacing at its registers' field rate with dynamic audio rate control (ring
drift +0.79 → +0.06%/s); and the RP6's 120 Hz panel switched to 60 Hz for ~60 Hz cores
(presented intervals over 18 ms: 0% of 1200, all at 16 ms). Asynchronous RDP and the busy-wait
stay opt-in; at the defaults the match runs ~59.9 FPS with 7–11 ms of emulation-thread work per
frame.

Task 68 (N64 RSP VU/NEON) shipped separately: the multiply/multiply-accumulate family and then
the accumulator in NEON registers across consecutive operations (~95 million host checks, no
mismatch; per-frame work 3.0% then another 2.3% lower).

## N64 4x upscaling (December 2026): state and caveats

**State:** 4x internal (2560×960) holds ~59.9–60.0 FPS steady-state across a 16-title litany on
the RP6 (Rogue Squadron title and a 110 s Slot-1 run, Battle for Naboo 90 s, Indiana Jones 100 s,
Mario Tennis 90 s, Conker, Ocarina of Time, F-Zero X, Paper Mario, SM64 Plexus, Mischief
Makers, Hybrid Heaven, GT64, Bangaioh, HSV, Wave Race; Mario Kart 64 clean on a fresh launch).
Before the final fixes the same titles ran 42.9–58.3 average at 4x. What made 4x hold: the
write-mask race fixed with a GPU-side `clear_write_mask` dispatch in command order; multiple
Vulkan frame contexts begun before the scanout submission; a triple-buffered scanout under a
dedicated presentation lock (removing ~8.5–9 ms of serialized fence wait — `Vulkan::mapScanoutRead`
holds `vulkan.mutex` only while snapshotting and mapping, never across the bounded 100 ms fence
wait); clean RDP/renderer state on load (the Rogue Squadron Slot-1
freeze); offscreen and native-resolution passes skipped; deferred per-primitive loads and
specialization constants in the RDP shaders; a native 16×8 tile rasterizer and TMEM upload
shaders; completed RSP VU/NEON coverage with an O(1) halted-loop fast-forward. Upscaling and the
safe experimental settings apply live to a running game, and the HUD reports the actual live
renderer resolution.

**Caveats (recorded, not resolved):**

1. Conker's Bad Fur Day: one brief 26–27 ms scene hitch in a 30 s run (avg 59.84, min 58.7);
   not sustained or repeatable — likely a scene/asset transition.
2. Mario Kart 64: the slot-state harness records only 19 samples and hits a pre-existing
   stats-logging artifact after a state load; a fresh launch/probe is clean (59.9 FPS, one brief
   46.5 ms transition frame). A test-harness issue, not a renderer regression.
3. The GPU max frequency cannot be pinned without root; the RP6 boosts to ~615–680 MHz under
   load depending on thermal state.
4. The checked-in native shader headers
   (`ares/n64/vulkan/parallel-rdp/parallel-rdp/shaders/rasterizer_native.hpp`,
   `tmem_update_native.hpp`, `depth_blend_native.hpp` and `upscaled_domain_native.hpp`) are
   precompiled SPIR-V generated by `tools/parallel-rdp/build_native_shaders.py`: regenerate them
   from source rather than hand-editing, keeping the bank reflection's layout offsets consistent.
   The 2026-12-30 TMEM fix regenerated `tmem_update_native.hpp` with zero `OpUndef`s; the generator
   now checks all four native headers and enforces zero `OpUndef`s on `tmem_update_native_spirv`.
   Follow-up audits remain for pre-existing `OpUndef`s in `depth_blend_native.hpp` (`3`–`4` per
   variant) and `rasterizer_native.hpp` (`7`); `upscaled_domain_native.hpp` and
   `tmem_update_native.hpp` are at zero.

**Open N64 items (not implemented):**

- RSP vector instructions: the frequent ones are already emitted inline as NEON
  (`ares/n64/rsp/vu-neon.hpp`: VMUDL/M/N/H, VMADL/M/N/H, VMULF, VMULU, VADD, VSUB, VABS, VADDC,
  VSUBC, VAND, VOR, VXOR, VNAND, VNOR, VNXOR, VEQ, VNE, VLT, VGE, VMRG, VSAR, VMOV). Of the
  eight the old list named, only **VMACF** remains a C++ helper called from the RSP JIT
  (`ares/n64/rsp/recompiler.cpp`), beside the rarer ops (VMACU, VRNDP/N, VMULQ, VZERO,
  VCL/VCH/VCR, VRCP/VRCPL/VRCPH, VRSQ). Inlining VMACF is the remaining candidate — sample its
  share first.
- Taken branches to other blocks, `JAL` and `JR` still return to the dispatcher (~0.11 million a
  second each in Mario vs Boo).

## PSP: current performance state

The PSP core's speed is measured on the RP6 as the work goes; `docs/psp-core.md` has the tables
part by part and [psp-gpu-renderers.md](psp-gpu-renderers.md#speed) gathers the renderer
figures. Summary of the current state (November–December 2026):

- The app and the runner offer two renderers: the exact software renderer (the default) and the
  Vulkan renderer (the fast mode; the accurate mode remains the tests' reference).
- Fast-mode texture filtering by the GPU above 1x took Chains of Olympus at 5x from 28.50 to
  24.89 ms a frame on the RP6 (the phone's own frame 15.93 → 14.07); the swapchain is presented
  as it is (Chains of Olympus reaches 59.94 at 5x); fast mode's 16-bit frame buffers read in the
  shader with no dither above 1x; fast mode writes and tests the rasterizer's depth (early depth
  test returns, −13.2% on Ghost of Sparta at 5x); the GE runs on its own thread with range-based
  handover checks (God of War at 5x: 147 → 32 ms a frame with the option on).
- Pipeline compilation moved off the frame to a worker thread: the cold-cache worst frame fell
  from ~1349 ms to ~199–219 ms (2–3× less stall time). Remaining stalls: the software fallback
  for heavy PRIMs (~200 ms, the next target) and a ~92–97 ms stall after a warm-cache state load
  that is not pipeline work and is unexplained.
- December 2026 performance passes (#367, #368, #369, #374, #378) and live graphics settings
  (#375) landed; the emulation's frames are smooth, so device unevenness was its presentation
  path, measurable with the now-honoured `debug.phobos.psp.*` properties.
- Still slow: the God of War games in the software renderer; no network play.

### 2027-01-01 PSP Core Tests CI fix (branch `fix/serializer-bounds-and-psp-ci`, committed at `1a9bde565`; merged to `master` at `812fde1c6`, PR #393)

Two root causes behind red CI run `53065053872` on master `407f73830` (`v2.5.0`, PR #392):

- **Bug 1 — owned-reader OOB (sanitized lane).** `kernelStates` (`tests/psp/states.cpp:95`) ASan `heap-buffer-overflow`: owned reader (`_source == nullptr`) in `nall::serializer::integer<unsigned int>()` read past `_capacity` 17348 B. Prior fix `6023be73f` bounds-checked only the borrowed (`_source != nullptr`) branch and removed `reserve()`. Fix: unify `rawBytes()`/`integer()`/`real()` on `const u8* src = _source ? _source : _data;` / `u32 srcSize = _source ? _sourceSize : (_data ? _capacity : 0);` with `(u64)_size + size <= srcSize`; `capacity()` returns `_source ? _sourceSize : _capacity`; truncated reads zero straddling/past-end values whole-element; constructor skips `memory::copy` when `capacity == 0`.
- **Bug 2 — GCC `-O3 -Werror=stringop-overflow=` (release lane).** `nall::memory::copy` byte loop inlined from `rawBytes()` via `ares/psp/ge/ge.hpp:119-120` (`returnAddress[2]`/`returnOffset[2]`) and `ares/psp/kernel/serialization.cpp:843` (`u8[7]`): `writing 1 byte into a region of size 0` (`adaca5699` bulk-copy context). Fix: writing path `reserve` + `std::memcpy`; reading path `std::memcpy`/`std::memset`. Also `ares/psp/kernel/serialization.cpp:1148`: `end - std::min(end, s.size())` guard (as at lines 23 and 101) instead of `s.capacity() - s.size()`, avoiding unsigned underflow.
- **Files:** `nall/nall/serializer.hpp`, `ares/psp/kernel/serialization.cpp`, `CMakeLists.txt`, new `tests/nall-serializer/nall-serializer.cpp` (scalar/array/span round-trips, exact-boundary, straddling and past-end truncation, `capacity()` parity, zero-length, moved-from), plus these 3 docs.
- **Verification (verbatim):** `cmake --build build/linux-x64 -j4` rc 0, 0 new warnings; `./build/linux-x64/nall-serializer` — `nall-serializer: 103 checks, 0 failures`, rc 0; `ctest --test-dir build/linux-x64 --output-on-failure` — 21 tests, 20 passed, 1 skipped (`sgb-owner-files`), 0 failed, rc 0; `./build/linux-x64/ps1-runahead` — `ps1-runahead: 238 checks, 0 failed`, state `4,421,117` B, rc 0; standalone `-O3 -ftree-vectorize -funroll-loops -Wall -Wextra -Werror` build+run rc 0, 103 checks; `PHOBOS_JOBS=4 tests/psp/run-tests.sh` (sanitized) — `687 groups, 0 failures`, rc 0; `PHOBOS_JOBS=4 PHOBOS_TESTS_MODE=release tests/psp/run-tests.sh` — `687 groups, 0 failures`, rc 0.

## Where Phobos trades accuracy for speed today

These follow upstream ares's defaults and are not Phobos bugs, but they bear on the
accuracy-first goal (found 2026-09-29; the owner's decision):

| Where | What | Source |
|---|---|---|
| SNES video | The scanline renderer (`ppu-performance`) instead of the dot-based PPU | `PhobosRunner.cpp` sets `ppu.implementation = &ppuPerformanceImpl` for every Super Famicom load |
| SNES coprocessors | The SA-1, SuperFX, DSPs and the other cartridge chips synchronize with the S-CPU once per scanline and on bus access, not after every CPU step | `PROFILE_PERFORMANCE` in the root `CMakeLists.txt`; `ares/sfc/cpu/timing.cpp` |
| PC Engine audio | The PSG's output is taken every 64 clocks (about 56 kHz) instead of every clock; its internal state still advances exactly | `PROFILE_PERFORMANCE`; `ares/pce/psg/psg.cpp` |
| GBA video, WonderSwan video and audio | ares's Pixel Accuracy option is left off, so they render by scanline | `ares/gba/system/system.cpp`, `ares/ws/system/system.cpp`; Phobos never sets the option |
| PS1 input latency | Opt-in Run-Ahead (0/1/2 look-ahead frames, **default Off**) simulates ahead and presents the future frame while audio stays real-time; best with CPU Recompiler on. DualShock sensitivity 133% / deadzone 0% defaults (DuckStation parity) and PS1 high-refresh integer-multiple display selection are default ON as Track 2 | PlayStation Settings → Run-Ahead / DualShock; `PhobosRunner.cpp`, `dualshock.cpp`, `DisplayRefresh.kt` |

The Mega Drive and PC Engine keep ares's accurate VDPs (the Mega Drive's performance VDP is
compiled out; the PC Engine sets `vdp.setAccurate(true)`). All four gaps were measured on the
RP6 on 2026-12-23 (see [the sweep](#2026-12-23-rp6-non-n64-headroom-and-accuracy-defaults-sweep)):
Pixel Accuracy now defaults ON for SNES, GBA and WonderSwan behind a Settings → Video toggle, and
`PROFILE_PERFORMANCE` stays the default compile profile with `-Pphobos.profileAccuracy=ON` as the
accurate opt-in.

## Open performance items

Ranked by the benefit where a core is short of speed, then by how many systems gain; all keep
emulated behavior identical (the 2026-09-29 scan of every core, re-checked against the source;
estimates come from reading code, not profiles — no non-N64 core has been profiled yet):

1. **Measure each core's headroom first.** Uncapped fast-forward speed per system on the RP6
   shows which cores come near their frame budget; the four accurate variants above belong in
   the same measurement.
2. **A PS1 recompiler** ([Task 63](implementation-plan.md#open-tasks)). `ares/ps1` has only the
   interpreter. An exact sljit recompiler with the N64's block cache, invalidation on writes,
   block linking and cycle accounting would be the largest single CPU gain for the PS1. Large.
3. **ZX Spectrum (and MSX) key polling.** `ULA::in` polls one keyboard row for each selected row
   bit on every read of port `$FE`, and each key poll in `PhobosRunner.cpp`'s `input()` takes two
   mutexes and two `std::set<string>` lookups. A ROM's tape loader reads that port about 59,000
   times a second at normal speed: an estimated 5–10% of a core at 1x, rising with fast tape
   loading. A lock-free snapshot of the pressed keys removes it. Small to medium.
4. **The 32X's SH-2 recompiler.** ares has one but keeps it off unless asked; both 32X systems
   now load with it on (done 2026-09-29 with the 32X's Library entries). Small.
5. **Cothread switches.** The arm64 `libco` switch goes through a function pointer; the Game
   Boy, Master System, NES, Mega Drive and PC Engine synchronize every cycle or dot, so
   switches run in the millions a second there. A direct call and a leaner `Thread::synchronize`
   fast path help every core. Count the switches first. Small.
6. **Instruction dispatch in the 68000 and ARM7TDMI.** Both keep `std::function` tables, so
   every instruction pays a type-erased call. Large (the bind matrices generate the tables).
7. **The PC Engine's accurate VDC.** Per-dot VRAM re-reads for backgrounds and sprites; latching
   per 8-pixel tile and building a sprite line buffer would remove most of the traffic, with
   golden-frame tests (mid-line VRAM writes included). Medium.
8. **The GBA's CPU step.** Every clock runs the IRQ synchronizer and all four timers with their
   latch checks even when disabled. Skipping disabled timers in bulk needs tests. Medium.
9. **Smaller PS1 items.** `DMA::active()`'s channel scan (a running count makes it
   constant-time); rectangles/sprites as axis-aligned quads; NEON for the pixel, gaussian,
   reverb and blitter loops with the same integer math; MDEC's float IDCT only if an integer
   version matches bit for bit. Small to medium each.
10. **Build flags.** `-mtune=cortex-x3` for the modern flavor, `-fno-plt`, and profile-guided
    optimization (training runs on the device). Already right: `-O3` with ThinLTO at `-O3`,
    hidden visibility, static libc++, `NDEBUG`, the aarch64 libco backend; no fast-math (the
    PS1 GPU and the N64 FPU depend on exact float results).
11. **Smaller host and core items.** Release-build 1 Hz logging regardless of the log level;
    the Kotlin-side 500 ms stats poll with the HUD hidden; `getNewLogs`' JNI lookups per call;
    the YM2612's algorithm `if` chain; the Mega Drive VDP's per-pixel DAC branches; the GBA's
    per-pixel window-enable copies; the SNES scanline PPU's per-line window-mask rebuilds.

Also open from the N64 side: the three items in
[N64 4x upscaling (December 2026)](#n64-4x-upscaling-december-2026-state-and-caveats), and the
PSP items in [PSP: current performance state](#psp-current-performance-state).

## Checked and not worth changing, or already efficient

- Software frames are written twice (converted into `lastFrameBuffer`, then copied or doubled
  into the window), but on the Screen thread from cached lines, and the buffer also serves
  screenshots and save-state previews: a small saving. Doubling frames up to 320 pixels wide
  keeps small systems sharp under the compositor's filtering; dropping it needs a GPU
  presentation path with nearest-neighbor or integer scaling first.
- The audio path's one thread-local lookup per sample and the per-frame affinity call each cost
  well under 0.1% of a core, and the affinity call is deliberate.
- `Screen`'s per-line override arrays are sized width × height where the height would do
  (about 2.7 MB at 640×480), but they are filled only at power-on: memory, not time.
- The multi-stream mixer counts each frame twice, halving its per-call cap to 4,096 frames;
  harmless, to fix when the code is next touched.
- Already efficient: the lock-free audio ring (Android callback / desktop audio thread), the
  stream registry cache, the bind-once pad cache, deadline pacing, NEON pixel conversion, the
  threaded `Screen` (PS1 optionally synchronous), the PS1 GPU's render thread and lookup tables,
  the PS1 CPU's 1,024-cycle sync batching and GTE divide table, the Mega Drive's sprite cache and
  slot schedule, the GBA's linear background latch, and the SNES DSP's schedule.

## Out of bounds

Coarser synchronization or skipped cycles (the other cores' equivalents of the N64 Experimental
speed hacks), extending `PROFILE_PERFORMANCE`, scanline renderers in place of dot-based ones,
HLE, and anything that changes float rounding (fast-math, `-ffp-contract=fast`, or fixed-point
rewrites that don't match bit for bit). The PS1 CPU's hardware breakpoints
(`Accuracy::CPU::Breakpoints` in `ares/ps1/accuracy.hpp`) stay on: turning them off would drop a
hardware feature that cheat devices use. The Mega Drive's performance VDP
([Task 67](implementation-plan.md#deferred-and-parked-tasks), which the owner wants eventually)
renders by scanline, so it belongs with the opt-in choices, not this list.

### 2026-12-23 RP6 non-N64 headroom and accuracy-defaults sweep

The headroom run ranked first above was executed on the RP6 (Android 13/SDK 33, AC power,
battery 30–32 °C, no throttling) with `debug.phobos.bench.ff=1` uncapped fast-forward, a
6-row warmup, and steady-state stats rows (10 baseline / 12 per A/B run, 2× interleaved per
system); every run self-attests its configuration. 23 non-N64 systems loaded: **every system
runs at ≥1.9× its target with the fast defaults** (tightest: Mega 32X 1.92×, GBA and Mega CD
2.13×, PC Engine CD 2.44×; PS1 *Metal Gear Solid* ≈3× steady). Arcade `radikalb.zip` failed to
load (MIA Result 3, unsupported board) and the ZX Spectrum folder was empty. Full per-system
tables and per-run JSONs (scratch) were captured during the sweep; the summary numbers below
are the decision record.

**Runtime Pixel Accuracy A/B** (pooled means of 2× interleaved A/B; A = fast default, B =
`debug.phobos.accuracy.*=1`):

| System | A mean FPS / frame | B mean FPS / frame | Δ FPS | B headroom |
|---|---|---:|---:|---:|
| Super Famicom (Chrono Trigger) | 395.13 / 2.612 ms | 196.16 / 5.046 ms | −50.4% | 3.26× |
| Game Boy Advance (Pokémon Unbound) | 117.65 / 8.625 ms | 108.32 / 9.190 ms | −7.9% | 1.81× |
| WonderSwan Color (Blue Wing Blitz) | 637.88 / 1.602 ms | 318.71 / 3.150 ms | −50.0% | 4.22× |

**Compile-time `PROFILE_ACCURACY` A/B** (`-Pphobos.profileAccuracy=ON`, runtime accuracy
overrides off):

| System | PERF mean FPS / frame | ACC mean FPS / frame | Δ FPS | ACC headroom |
|---|---|---:|---:|---:|
| Super Famicom (no coprocessor) | 388.10 / 2.658 ms | 388.08 / 2.666 ms | −0.01% | 6.46× |
| PC Engine (Final Lap Twin) | 271.92 / 3.712 ms | 202.72 / 4.945 ms | −25.4% | 3.38× |
| PC Engine CD (Rondo of Blood) | 145.99 / 6.872 ms | 97.26 / 10.296 ms | −33.4% | 1.62× |

The SNES row isolates the `PROFILE_PERFORMANCE` coprocessor-sync axis; Chrono Trigger has no
SA-1/SuperFX/DSP, so the cost stays unmeasured until special-chip ROMs (Yoshi's Island, Kirby
Super Star, Star Fox 2) are added. The PC Engine rows measure the PSG axis (per-clock `frame<1>`
vs decimated `frame<64>`); PC Engine CD keeps only 1.62× headroom accurate, the sweep's tightest.

**Decision (owner, 2026-12-23).** Pixel Accuracy defaults **ON** for SNES (dot-based PPU), GBA
and WonderSwan/WS Color/Pocket Challenge V2, exposed as Settings → Video "Pixel Accuracy"
(applies on next game load). `debug.phobos.accuracy.{sfc_ppu,gba_px,ws_px}` remain per-load
overrides ("1"/"on"/"true" forces on, "off"/"false" forces off, unset/""/"0" defers to the
setting). `PROFILE_PERFORMANCE` stays the default compile profile, with
`-Pphobos.profileAccuracy=ON` available for the accurate opt-in. SNES save states made with the
scanline PPU are rejected while Pixel Accuracy is ON (`ares/sfc/system/serialization.cpp`
records `ppu.accurate` and rejects a mismatch before reading the rest of the state); turn the
setting off, reload the game, then load the state. Baseline methodology notes: the MSX2 re-run
replaced an MSX misload, *Metal Gear Solid*'s steady rows hold ≈3× headroom with a 5.56 ms
median frame, and the GBA baseline vs A/B runs are separate cold sessions (internally paired).

### 2026-12-24 Task 63: PS1 R3000A SLJIT recompiler RP6 A/B & simpleperf

The PS1 CPU recompiler (branch `perf/ps1-r3000-recompiler`, Task 63) is a block-level R3000A
SLJIT JIT with the interpreter as fallback: direct inline KUSEG/KSEG0 RAM and scratchpad
loads/stores behind a 4 KiB `writePages[512]` SMC table, `CodeMemory = 64_MiB`, compact
1,920-slot `sectionTable` and 64-bit `codeLines` SMC bitmap, zero-wipe BIOS `FlushCache()`
exemption (`icachePoisoned`), exact inline `icache.lines[L]` tag/valid checks, native
`MULT`/`MULTU`/`DIV`/`DIVU` (7/10/14/37-cycle tracking), `LWC2`/`SWC2` and in-block GTE with
exact pipeline/latch/`LZCR_DELAY` parity, compile-time static load-delay tracking, block-level
cycle batching and patch-free tail-chaining. Default ON via a PS1-only in-game `CPU Recompiler`
toggle (`debug.phobos.ps1.recompiler=off|on` override).

- **Host parity and benchmarks (`./build/linux-x64/ps1-recompiler`):** 162 checks, 0 failed
  (architectural CPU/COP0/GTE/RAM/scratchpad/mulDiv/onDieHalf parity + bounded cycle progress;
  sub-cycle bus/write-queue/prefetch/ioPoll internals abstracted by the block JIT). Four
  ~200k-instruction host benchmarks (wall-clock ratios vary slightly per run): ALU **9.16×**,
  scratchpad **4.95×**, mixed RAM (`loadScheduling=1`) **9.64×**, mixed RAM+GTE (`LWC2`/`SWC2`)
  **5.57×**.
- **RP6 verification and `CodeMemory = 64_MiB` follow-up:** default ON confirmed without adb
  properties; PS1 pause menu shows PS1-only `PlayStation Settings → CPU Recompiler` and
  `DualShock` with zero N64 leakage, and the N64 menu shows zero PlayStation leakage;
  JIT↔interpreter save-state cross-load clean. With `CodeMemory = 16_MiB`, inline icache checks
  grew compiled blocks to ~4 KiB and caused 12×/s resets (`45,869 emits/s`) on *Metal Gear
  Solid* (dropping it to 95.9 FPS) and 1×/s (`4,904 emits/s`) on *Ape Escape*. Raising
  `CodeMemory` to `64_MiB` eliminated resets (`resets = 0`, `emits = 50–262/s`), restoring
  *Metal Gear Solid* to **277.9 FPS median / 325.7 FPS peak** and *Ape Escape* to
  **215.0–226.7 FPS median / 336.3 FPS peak** (with Task 64 Tier 1a+1b).
- **Unlocked RP6 paired A/B** (pre-R2 APK, `/top-app` 3.18 GHz, A/B/A/B, uncapped fast-forward):
  - *Ape Escape*: interpreter **157.2 FPS** median (6.44 ms, mean 165.9) → JIT **215.9 FPS**
    median (4.68 ms, mean 213.2, peak 270.2) = **+37.3% median (+28.5% mean)**. `simpleperf`:
    PS1 CPU dropped from ~50% (`CPU::main` 42.6%) to ~18.5% (JIT + `Recompiler::run` +
    `stepOnce`), zero recompilation thrash (`vbaseDrops=0`, `smcDrops=0`, `icacheClears=0`);
    the PS1 software GPU is now #1 at ~48.4% of total CPU (`GPU::main` 19.2%,
    `Renderer::main` 8.0%, `triangle<*>` 16.1%, `texel` 4.2%, `stepFill` 1.0%). 3D title
    screenshot clean (77 °C / 5.7 W vs 85 °C / 5.9 W).
  - *Metal Gear Solid (Disc 1)*: interpreter **165.5 FPS** median (6.01 ms, mean 156.2) → JIT
    **304.7 FPS** median (3.04 ms, mean 309.3, peak 344.7) = **+84.1% median (+98.1% mean)**.
    `simpleperf`: CHD LZMA streaming 21.5%, PS1 GPU ~17%, CPU JIT ~17%, SPU 8.4%. 3D intro
    cutscene screenshot clean (78 °C / 5.3 W vs 84 °C / 6.1 W).

### 2026-12-25 PS1 reset, memcard and latency follow-up

Branch `fix/ps1-reset-memcard-latency` (`PhobosRunner.cpp`, Kotlin UI; no `ares/ps1` change) was
RP6-checked on build `76d89978f` (`versionCode 216401`). The follow-up branch
`fix/cdrom-chd-on-demand` (`nall/nall/vfs/cdrom.hpp`, `nall/nall/decode/chd.hpp`, tests) was then
**RP6-validated at `0fc4c4e57` (`versionCode 216402`)**: the CHD preload stall below is gone and
the follow-up build is the new PS1 boot baseline.

- **Live RP6 proof (old build, MGS CHD cold boot):** with `debug.phobos.ps1.stats=1`,
  `ps1Recompiler=off`, `bench.ff=1`, *Metal Gear Solid [Disc 1].chd* on microSD:
  `00:18:38.560` `MIA: Successfully loaded medium .../Metal Gear Solid [Disc 1].chd`;
  `00:18:44.321` `Saves: wrote PS1 memory card 1` (thread 19381);
  `00:18:48.703` `PS1 Stall: run=4318.3ms checkCards=0.0ms frames=109 ff=1`;
  `00:18:48.721` `Saves: wrote PS1 memory card 2` (thread 19381);
  `00:18:57.566` `PS1 Stall: run=8719.6ms checkCards=0.0ms frames=28 ff=1`.
  Immediately after the second stall (19.0 s post-open) the Konami logo appeared at 185.0 FPS
  with 0 stalls thereafter. The two stalls total 4.32 + 8.72 = 13.04 s; `checkCards=0.0ms`
  confirms the async memcard writer was off the emulation thread, and the 19.0 s cold boot
  matches `loadChd()` sequentially decompressing the whole 387 MB CHD on its helper thread while
  `wait(offset)` blocked the emulation thread on the requested early high-LBA sector.
- **RP6 validation of `0fc4c4e57` (`versionCode 216402`, MGS Disc 1 cold boot, 387 MB `.chd` on
  microSD, Interpreter FF):** **0 `PS1 Stall:` lines** (was 4.32 + 8.72 = 13.04 s), **0 audio
  xruns** (was 2), Konami logo at **~6 s** (was ~19 s), **473–499 MB RAM** (was 1,158 MB,
  −685 MB), **181–194 FPS** (interp) / **215–392 FPS** (JIT; `Konami` at `t=6s` at `291.1 FPS`,
  `Alaska - Bering Sea` at `t=11s` at `250.5 FPS`). **Ape Escape** (CHD, JIT FF): 0 stalls,
  **437.6 FPS peak**, **462–471 MB RAM**, crisp visuals. All `debug.phobos.*` properties were
  cleared afterwards, Carousel restored, saves preserved.
- **Reset System and CPU Recompiler:** `resetRequestedAtomic` applies `ps1RecompilerSetting`
  (honoring `debug.phobos.ps1.recompiler` on Android) through
  `PlayStation::option("Recompiler", ...)` before `power(true)`; RP6 Reset System `OFF→ON→OFF`
  verified. UI/comment/toast wording matches N64 ("Takes effect after Reset System or reloading
  the game").
- **Async memory-card writer:** the emulation thread compares the 128 KiB card and copies a
  snapshot; `Ps1CardWriter` owns the atomic temp-file + `fflush` + `fsync` + `rename` write on
  one thread. Latest-wins pending slot per port, failed writes leave `saved` untouched so they
  retry, per-load session guard; pause/unload drop queued snapshots, wait for in-flight writes,
  then flush synchronously, and `unloadSystem()` joins the writer on clean and abandon paths.
  The earlier 22.2–28.3 ms `Over20ms=1` FUSE `fsync`/`rename` hitches are removed
  (`checkCards=0.0ms` in the RP6 boot log above).
- **Input latency (auto frame delay):** PS1 only, steady normal-speed play: sleep
  `nextDeadline - (runEstimate + 1.5 ms)` before `run()`; existing absolute deadline wait/snap
  unchanged. Estimate rises immediately on spikes and resets to zero delay if a frame overran a
  period; disabled for other cores, fast-forward, slow motion, load boost, pause, reset, and
  the 3-frame warmup. On RP6 *Ape Escape* (60 Hz, `ps1FrameDelayMarginUs=1500`) JIT logged
  `Over20ms=0` (16.8–19.8 ms) while interpreter logged `Over20ms=2..9` (`LongestFrame=23.7–24.5
  ms`, `xruns+0`, `avg=25%`); the follow-up branch below makes the margin adaptive
  (`[1500, 4500] us`) and fixes the first-delayed-frame metric artifact.
- **Audio:** `AudioDiag` uses `audioRingFill` (fixing an unsynchronized read of `audioRingSize`)
  and prints `avg` from `audioSmoothedFill`. RP6 reported `avg=25%` with zero play xruns.
  `ring=6420/12000 (54%)` is the post-write phase high point of the drain/write sawtooth;
  `trim=-0.022%` corresponds to the controller's smoothed fill ≈26% around its 25% target
  (≈31.25 ms of a 125 ms ring). The follow-up branch below replaces the AAudio write path and
  ring/target (lock-free 64 ms ring, 1/3 target ≈21 ms, AAudio callback 2 bursts); later RP6
  latency results are recorded in the Track 2 section below.
- **Video:** `ares::Video::Threaded` stayed the default for all cores in this build; the follow-up
  branch adds a per-Screen opt-in synchronous path for PlayStation only (`debug.phobos.ps1.sync_video`
  A/B); later RP6 validation is recorded below.
- **CD-ROM root cause and fix:** synchronous card FUSE writes are backgrounded;
  `nall::vfs::cdrom` now serializes `_cancelled`/`_loadOffset` under `_mutex` with a
  condition-variable predicate (eliminating the ARM64 lost wakeup in the old relaxed
  `_wantNotify` handshake), keeps CUE preload bytes and `.sub`/`.sbi` overlays byte-identical,
  and replaces CHD's sequential preload with on-demand `CHD::read(lba)` sector decoding. The
  CHD path keeps only the 96-byte/sector subchannel image (not the 2448-byte/sector ~808 MB raw
  image), uses a 16-sector recent-frame cache plus `Decode::CHD`'s 4-hunk LRU cache, regenerates
  MODE1 sync/MSF/mode-1/RSPC and audio swap identically, and materializes `_image` only for
  `data()`/`write()`. The `debug.phobos.ps1.stats=1` `PS1 Stall` logger remains gated for
  >250 ms `run()`/card-check spikes (zero overhead off) to confirm the fix on RP6.
- **Checks:** desktop `cmake --build build/linux-x64`, `ctest` 11/11 passing (`sgb-owner-files`
  skipped by design); new `vfs-cdrom` host suite (ASan+UBSan) 133 checks pass (CUE
  wait/read/cancel stress, generated CHD v5 multi-track fixture, overlays,
  materialization/write, DVD rejection). Android `:app:testModernDebugUnitTest` passes 833/833
  across 105 suites; `:app:assembleModernRelease` `app-modern-release.apk` 41,426,948 bytes,
  SHA-256 `c4120b97561dac40b2cbcaf2a572b548dd73b2f7e01358f9289d2b09b498ed31`, versionCode
  `216401`, versionName `2.4.0-690-g76d89978f`, `libphobos_android.so` BuildID
  `eaf7e5507d89aefa0723584570aa8f68bc8a68ec`. This branch was subsequently RP6-validated at
  `0fc4c4e57` (`versionCode 216402`), recorded above.

### 2026-12-25 PS1 input/audio latency, sync present and Run-Ahead (branch `perf/ps1-input-audio-latency`)

Committed `6023be73f` (R1+R2 review PASS) and RP6-validated at `versionCode 216403` (*Ape Escape*,
JIT, 60 Hz):

- **RP6 live results (`6023be73f`, `versionCode 216403`):**
  - **AAudio low-latency callback live:** `AudioTrack: createTrack_l: AUDIO_OUTPUT_FLAG_FAST successful; frameCount 0 -> 1536`, `AAudio: sampleRate=48000 framesPerBurst=192 bufferSize=384 bufferCapacity=1536 performanceMode=12 sharingMode=1 setBuffer=384` (**8.0 ms** device buffer vs ~128 ms). `AudioDiag`: `ring avg=25–28%` (~16–18 ms), total audio lag ~160 ms → ~24–26 ms, `xruns=0`, `cbUnderruns=0` in steady play.
  - **`sync_video=1` vs `0`:** `sync_video=1` (default ON for PS1) ran `59.9–60.0 FPS`, `Over20ms=0`, `avgFrameDelayUs=7,417–8,287 us`, `marginUs=1,583–1,594 us`, `cbUnderruns=0`; `sync_video=0` had higher ring jitter (`avg=27–36%`, `cbUnderruns+1..3`).
  - **Run-Ahead bottleneck caught:** `ra1_sync1` / `ra2_sync1` ran `31–37 FPS` / `23–29 FPS` because `nall::serializer` looped byte-by-byte (`avgSerializeUs=14,200 us`, `avgUnserializeUs=9,048 us` = **23.2 ms** per frame on RP6) and lookahead triggered `emits=16,015/s` JIT cache resets.

### 2026-12-25 Serializer bulk-copy fast path and Run-Ahead JIT retention (committed `adaca5699`; branch `fix/ps1-runahead-jit-retention`)

- `nall/nall/serializer.hpp` adds `is_bulk_integral_v<T>` + `rawBytes()` (`memory::copy`) for contiguous non-const, non-volatile little-endian integral arrays/spans (excluding `bool` and custom `serialize()`, with `<= ~u32(0)` fallback and whole-element zero-fill on mid-element `_source` truncation).
- Host `ps1-runahead` (state size unchanged at `4,421,117` bytes): before (`6023be73f`) `serialize=2,925–3,061 us`, `unserialize=3,043–3,140 us` (~6.17 ms total); after `serialize=269–278 us` (~11.3×), `unserialize=114–126 us` (~27.4×), **~0.39 ms** total.
- **RP6 validation (`adaca5699`, `versionCode 216404`, APK SHA-256 `21ad8615323a13df7b8ea9dd32973d2e1bb9ef86acf84638a33688a49db1b760`, Build ID `c8caf3b4ef48c9bd3da5c93d2359464640f92df`):** `avgSerializeUs 14,200 -> 266–388 us`, `avgUnserializeUs 9,050 -> 274–456 us`, combined `23.2 ms -> ~0.58 ms` (~40× faster).
- **Four Run-Ahead JIT bugs exposed on RP6 `versionCode 216404`:** `ra0_sync1` steady `59.8–60.0 FPS` (`cbUnderruns+0`, `emits=2–550/s`); `ra1_sync1` dipped to `54.7 FPS` (`emits=8,489–43,550/s`, `cbUnderruns+22/+20`) from a full 64 MiB JIT-cache wipe whenever look-ahead emitted a cold block; `ra2_sync1` held `60.0 FPS` then collapsed to `5.2 FPS` (`AvgFrameTime=149.05 ms`, `avgRunUs=194,042 us`, `emits=58,579/s > blocks=35,033`, `icacheClears=11`, RAM `609 MB`) from the libco stack JIT return-address use-after-free, pre-emit budget death spiral and stuck `writeQueue.stalled`.
- **Fix on `fix/ps1-runahead-jit-retention` (R2, reviewed and RP6-validated at `0f60321b1` `versionCode 216405`; validation below):**
  - Deferred code-pool recycle while `inCompiledCode` or `codePoolPinned`; `initSectionTables()` keeps `sectionTableData`/`writePagesData` pointers stable for suspended compiled frames.
  - `initSectionTables()`/`updateWritePage()` keep every `writePages` entry null while `inCompiledCode || codePoolPinned` and set `writePagesRebuildPending`; `rebuildWritePages()` restores clean-page inline stores once the pinned compiled frame exits. `resetLifetimeState()` de-duplicates the CPU `unload()`/`power()` lifetime resets.
  - Exact per-block look-ahead retention via `beginLookAhead()`/`endLookAhead()`: keeps unmodified RAM/BIOS blocks, drops only blocks whose restored RAM/ICache words differ (or all emits when `fastBooted`/`ramLimit` changed); restore clears `ioPoll`, derives `writeQueue.stalled` from restored `count|remaining` (so a stuck empty base-state flag stays cleared), and `endLookAhead(false)` clears non-busy stalled and `icachePoisoned`. The runner's `LookAheadGuard` spans the look-ahead loop and restore.
  - Pre-emit yield/forced-sync budget guard before `beginFunction()`/`totalEmits`; `block()` removes empty fresh sections; `cyclesAt[MaxBlock + 2]` fixes the UBSan out-of-bounds read for `blockK <= MaxBlock + 1` and cold-exit `ce.index + 1`.
  - Host checks: `ps1-runahead` 238/238 (8 regression groups incl. real Event::Frame suspended JIT block, suspended same-page SW page-table regression, stuck base-state `writeQueue.stalled`, exact state size `4,421,117` B), `ps1-recompiler` 162/162, desktop `ctest` 11 passed + `sgb-owner-files` skipped (12 total), Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm -asan-stack=0`; `ASAN_OPTIONS=detect_stack_use_after_return=0`): zero ASan/UBSan findings, LSan clean except the pre-existing 12×128 KiB `MemoryCard` `Writable` buffer leak (`leak:ares::PlayStation::MemoryCard::MemoryCard`). Reverting the `writePages` guard makes the new regression fail (3 checks).
  - Android checks on this uncommitted tree at `adaca5699`: `:app:testModernDebugUnitTest` 838 tests / 0 failures / 0 errors / 0 skipped (106 suites); `:app:assembleModernRelease` `app-modern-release.apk` 41,415,501 bytes, SHA-256 `dbc68913b090fd9fbb7e407fa32507c85d54a7ee619ab0f2c1ec763007c9fd94`, versionCode `216404`, versionName `2.4.0-693-gadaca5699`, embedded `lib/arm64-v8a/libphobos_android.so` Build ID `7248dbc8017e0dfd3954b680e1c79592343a0613` (NDK 28.2.13676358 / r28c).
- **RP6 validation of the fix at `0f60321b1` (`versionCode 216405`, versionName `2.4.0-694-g0f60321b1`, APK 41,415,505 bytes, SHA-256 `1dbb63d80e2afd4520b2bd229a612ff09e4785147f43a62e1f1fb136fa9b4c3d`, `libphobos_android.so` Build ID `7248dbc8017e0dfd3954b680e1c79592343a0613`):**
  - **Ape Escape RA0/1/2:** `59.90 / 55.25 / 37.38` mean FPS (min–max `59.9–59.9 / 54.0–55.9 / 36.7–38.1`), `AvgFrameTime 9.63 / 18.15 / 26.82 ms`, `LongestFrame 16.9 / 20.2 / 33.9 ms`, `Over20ms 0 / 2 / 755`, `avgRunUs 9,599 / 18,110 / 26,763`, `avgFrameDelayUs/marginUs 4,618/1,581 / 0/1,500 / 0/1,500`. JIT cache retained every pass: `resets=0`, `icacheClears=0`, `smc=0`, `overflow=0`, `vbaseDrops=0`, emits bounded ~142–168/s (vs `216404` RA1 `8,489–43,550/s` and RA2 `58,579/s`/5.2 FPS collapse). RA1/RA2 miss 60 FPS because the software-GPU Ape Escape frame is compute-bound (two/three emulated frames exceed 16.67 ms; `cbUnderruns 609 / 2,162`, ring ~18%, device `xruns=0`). Material Run-Ahead limitation on heavy software-GPU scenes, not JIT thrashing.
  - **Metal Gear Solid RA0/1/2:** `59.88 / 59.90 / 59.90` mean FPS, `AvgFrameTime 7.69 / 8.73 / 11.77 ms`, `LongestFrame 22.7 / 17.2 / 17.8 ms`, `Over20ms 11 / 0 / 0`, `avgRunUs 8,057 / 8,682 / 11,787`, RA frame rate `60.0 / 60.0/s`, snapshot serialize/unserialize `289/282` and `267/254 µs`; JIT `resets=0`, `icacheClears=0`, emits bounded ~115/s, `xruns=0`, `cbUnderruns 14 / 0 / 0`. Holds 60 FPS at RA1 and RA2 with the JIT cache retained.
  - **Crash/lifecycle/visuals:** all passes crash buffer empty, zero `FATAL EXCEPTION`/`Fatal signal`/`SIGSEGV`/`SIGABRT`/tombstone/ANR, PID unchanged; inspected screenshots of both scenes crisp, non-black, non-corrupted with intact HUD; touched properties cleared and saves restored.
  - **Display refresh baseline:** RP6 idle panel is `mActiveModeId=2`, `mActiveSfDisplayMode` `120.00001 Hz` (supported modes `60.000004 / 120.00001 Hz`). Every Phobos PS1 pass logged `preferredDisplayModeId=1 (60.000004 Hz) for content 60.0 Hz`, `dumpsys display` confirmed active mode 1, and SurfaceFlinger `--latency` on the Phobos SurfaceView showed SF period `16,666,666 ns` with actual-present deltas mean/median `16.714 ms` (min 16.709, max 16.720; 125/125 in 15.5–17.8 ms) — confirming the old 120 → 60 Hz downshift.

### 2026-12-25 PS1 input/audio latency implementation notes (`6023be73f`)

- **AAudio callback + lock-free ring:** `PhobosHostAndroid.cpp` opens a `SHARED`,
  `PERFORMANCE_MODE_LOW_LATENCY` stream with real-time data/error callbacks (fixes the observed
  `AUDIO_OUTPUT_FLAG_FAST denied ... TRANSFER_SYNC` warning), 2-burst buffer instead of 32, logs
  actual `sampleRate`/`framesPerBurst`/`bufferSize`/`bufferCapacity`/`performanceMode`/`sharingMode`,
  and reopens on error via `audioPoll()`. `PhobosRunner.cpp` uses an atomic single-producer/
  single-consumer ring (64 ms capacity, 1/3 target ≈21 ms, overwrite oldest on lap) that the
  callback drains lock-free/allocation-free (silence on shortfall, callback underrun count,
  priming window); `AudioDiag` logs `ring`, `avg`, `xruns`, `cbUnderruns`, `trim`. Pause/unload
  stop and wait out the callback before clearing the ring; next load restarts lazily; desktop
  SDL keeps its `writeAudio()` thread path.
- **Sync present + adaptive delay:** per-Screen `setSyncPresent` (default false) lets PlayStation
  present synchronously on the emulation thread (default ON, `debug.phobos.ps1.sync_video=0`
  disables) without holding Screen `_mutex` across `platform->video()` or creating a
  `windowMutex` lock cycle. PS1 frame-delay margin adapts `[1500, 4500] us` from sleep overshoot
  and run-cost excess; the warmup-to-delay interval artifact is skipped; `PS1 Loop Stats` logs
  avg `frameDelayUs`, avg `runUs`, `marginUs`, and run-ahead `serializeUs`/`unserializeUs`.
- **Run-Ahead:** PS1-only 0/1/2 (default Off) with real frame audio once, N look-ahead frames
  with audio suppressed at the stream level (`runAheadAudio`), last look-ahead frame presented,
  reusable non-synchronizing snapshot restored through a zero-copy reader; JIT cache preserved
  unless look-ahead emitted/recycled blocks; GPU serialize synchronizes the renderer and guards
  VRAM with `vram.mutex` while keeping its worker thread; memory-card check runs after restore.
  UI: PlayStation Settings `Run-Ahead` dropdown; live `setPs1RunAhead`; Android
  `debug.phobos.ps1.runahead` override.
- **Checks:** new `tests/ps1-runahead` 88 checks pass (JIT/interpreter × 1/2 frames: semantic
  state, exact audio sequence and one presentation per real frame from a shared base snapshot);
  host timing serialize ~2.8–3.1 ms and unserialize ~3.1–3.2 ms per snapshot (x86-64 host;
  not device). Desktop `ctest`: 11 passed + `sgb-owner-files` skipped; Android JVM 838/838 across
  106 suites (`Ps1RunAheadSettingsTest` 5/5). Modern release APK on this uncommitted tree over
  `0fc4c4e57`: `app-modern-release.apk` 41,395,201 bytes, SHA-256
  `97fafd13de4c2517327a62269baaa8d87118dd0185ff6f642ca20ff7421b76a8`, versionCode `216402`,
  versionName `2.4.0-691-g0fc4c4e57`, `libphobos_android.so` BuildID
  `cca526024dc7f6d2bee6bb2354ffbf7356f671f3`; later RP6-validated at `versionCode 216403`
  (results above).

### 2026-12-25 PS1 end-to-end input latency, controller feel and high-refresh display (Track 2, branch `feat/ps1-input-latency-feel`)

Committed `0df5e2214`; later RP6 validation at `versionCode 216406` is recorded above (120 Hz
locked 20/20 samples, `AvgFrameTime 4.767` vs 15.547 ms, hybrid wait kept default 0,
input→present median 15.6/10.6 ms RA0/1, PS1-only pause menu verified).

- **PS1 DualShock feel (DuckStation parity):** `ares/ps1/peripheral/dualshock` maps each axis
  with optional smooth per-axis deadzone `(|v| - dz)/(1 - dz)` and sensitivity (default **133%**,
  100–150%), exact neutral `128`, clean `0..255` clamp and no circular clamp (square-gate
  diagonal `(0.707, 0.707)` at 133% reaches ≥247/≤8; full corners stay 0/255). New
  PlayStation-only menu items `Analog Sensitivity` (100/110/120/125/133/140/150%),
  `Analog Deadzone` (0/5/10/15/20/25/30%, default 0%) and `Analog in Digital Mode` (default on:
  in Digital mode the left stick past the crisp 0.5 processed threshold drives D-pad bits with
  opposite-axis safety; Analog mode leaves pure axes with no ghost D-pad). Persisted
  `ps1_analog_*`, applied live via JNI, ADB overrides `debug.phobos.ps1.analog_*` (unset/empty
  keeps SettingsStore value; active load-time overrides are tracked per field and preserved when
  another feel control changes live).
- **Android input path:** per-motion-event allocations removed (`GameInputState` hotkey axis
  tokens via reusable primitive `IntArray`s + previous-token comparison; axis latch as `Int`
  bitmask; primitive `InputBindings.axisFor` index; `MainActivity` only allocates its capture
  axis reader when a capture is active); `GameInputState.push()` dedupes identical state vectors
  and `reset()`/`releaseAllButtons()` release active state to neutral while invalidating dedupe;
  `releaseAllButtons()` clears buttons, sticks and the axis-digital latch unconditionally.
  Direct hardware-event → JNI atomic dispatch unchanged.
- **High-refresh display selection:** `DisplayRefresh.selectMode` prefers the highest clean
  integer multiple of content rate within 0.5% relative tolerance: accepts RP6 `120.00001 Hz`
  for `60.0 Hz`, PS1 NTSC-I `59.940052 Hz` (~0.10% from 2x) and NTSC-P `59.826098 Hz` (~0.29%),
  rejects PAL-I `50.003429 Hz` / PAL-P `49.764559 Hz` (~17% off 120 Hz, never selects 120), breaks
  same-k ties by closest error then higher refresh/mode id, and falls back to previous closest
  mode. Enabled by default for PlayStation in `EmulatorScreen` with
  `debug.phobos.display.prefer_high_refresh=0|1` for matched RP6 A/B against the measured `216405`
  120 → 60 Hz downshift.
- **Opt-in probes:** `debug.phobos.ps1.hybrid_wait_us` (0..2000, default 0) sleeps to
  `target - wait` then yield/clock-checks the final slice with a deadline check and iteration
  cap; `debug.phobos.ps1.input_latency_log` (0|1, default 0) timestamps `CLOCK_MONOTONIC` µs at
  `setInput` change arrival, next `DualShock::readPad` poll and `video()` present completion after
  `unlockFrame`, logging `input->poll_us` and `input->present_us` per edge. Both off by default;
  the latency gate uses acquire/release atomics with no `root` dereference on the UI thread
  (published true after PlayStation root load + hook install, cleared false before root teardown
  on unload). Track 6b adds Android `KeyEvent`/`MotionEvent.eventTime` -> JNI arrival
  `eventAgeUs` logging for both event paths (opt-in; no eventTime/system clock/timed JNI work and
  zero per-event allocation when disabled).
- **Checks:** new `tests/ps1-controller` (`ps1-controller`) 95/95 checks; `ps1-runahead` 238/238;
  `ps1-recompiler` 162/162; desktop `ctest` 13 tests (12 passed + `sgb-owner-files` skipped by
  design); Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined
  -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm
  -asan-stack=0`; `ASAN_OPTIONS=detect_stack_use_after_return=0`): `ps1-controller` 95/95 and
  `ps1-runahead` 238/238, zero ASan/UBSan findings, LSan clean except the pre-existing
  12×128 KiB `MemoryCard` `Writable` buffer leak
  (`leak:ares::PlayStation::MemoryCard::MemoryCard`). Android
  `:app:testLegacyDebugUnitTest` + `:app:testModernDebugUnitTest`: each 110 suites / 858 tests /
  0 failures / 0 errors / 0 skipped (new `Ps1ControllerSettingsTest`, `Ps1ControllerMenuTest`,
  `GameInputStateTest`, `DisplayRefreshTest`). `:app:assembleModernRelease`:
  `app-modern-release.apk` 41,427,737 bytes, SHA-256
  `8b011c8735a3bcee3019734acefde5551f509ce3d38ad4a8a42f35be4c8ef729`, versionCode `216405`,
  versionName `2.4.0-694-g0f60321b1`, `lib/arm64-v8a/libphobos_android.so` Build ID
  `d99195368d666607cab7707e0278329d0dd11fba`. **RP6 validation at `0df5e2214`
  (`versionCode 216406`):** 120 Hz default held 20/20 timeline samples (zero 60 Hz downshift;
  SF period 8,333,333 ns) with **59.89 FPS**, `AvgFrameTime 4.767 ms`, `Over20ms=0`,
  `avgFrameDelayUs 5,703`/`avgRunUs 4,718` vs 60 Hz baseline **59.824 FPS**,
  `AvgFrameTime 15.547 ms`, `Over20ms=15`, `avgFrameDelayUs 229.5`/`avgRunUs 15,443.5`
  (120 Hz cadence split across 8.35/16.70/25.05 ms buckets, documented honestly); hybrid
  wait 0 vs 500 µs at 120 Hz/RA1 had no FPS/pacing/audio gain (0 xruns, `Over20ms=0`) →
  kept opt-in default 0; MGS dock input probe median button-press `input->poll_us
  6.911/3.936 ms` and `input->present_us 15.576/10.621 ms` (RA0/RA1, 15 edges each); PS1
  pause menu showed 133%/0%/analog-in-digital, non-PS1 pause menu full scroll zero PS1 token
  leakage; 0 crashes/ANRs, 15/15 PS1 + 5/5 GB states hash-identical, properties cleared.

### 2026-12-25 Track 4a: Android unbuffered input, off-path touch haptics, dual-motor rumble and analog fallback

Branch `feat/ps1-gpu-vulkan` (base `14a1a82f6ef0d8979c316398360cefd591f3d8b0`; committed as
`6035eb57d97febb07c4718c39ab875f95988125e`, device-validated on RP6 in `216409`–`216411`).
Host build/test and APK-build evidence below.

- **Unbuffered input dispatch:** the emulator screen now requests unbuffered dispatch on API 30+
  with only `@InputSourceClass` bits (`SOURCE_CLASS_JOYSTICK | SOURCE_CLASS_POINTER |
  SOURCE_CLASS_BUTTON` = `0x13`, never full `SOURCE_GAMEPAD` `0x401`) while visible, resumed and
  focused, and clears with `SOURCE_CLASS_NONE` on leave/background/destroy. API 26–29 requests
  per `ACTION_DOWN`/`ACTION_MOVE` touch events through `MainActivity.dispatchTouchEvent` only
  while emulation is active. Pure helpers (`UnbufferedInputDispatch.Controller`,
  `isTouchSource`) are JVM-tested, including the exact mask and touch-only guard. On RP6 this
  removes Android's up-to-8.3–16.7 ms VSync batching on sticks/touch; commit `6035eb57d`
  shipped in the device-validated `216409`–`216411` builds.
- **Off-path touch haptics:** `TouchControlsOverlay` keeps `sink.publish(engine)` →
  `GameInputState` → JNI synchronous and first in the pointer loop. `TouchHaptics.press/hold`
  now coalesce triggers onto a dedicated `HandlerThread` (rate limit on the pointer thread,
  vibrator binder IPC on the background thread), closing the thread with the overlay, so touch
  input no longer stalls on synchronous binder IPC.
- **Sustained dual-motor rumble:** `PhobosRunner.cpp` packs the ares `Node::Input::Rumble`
  `strong`/`weak` values into one `std::atomic<u32>` (`strong << 16 | weak`, each 0..65535),
  exposed as `PhobosCore.getRumbleMotors(): Int` while `getRumbleState()` remains `packed != 0`;
  the word clears on pause/reset/unload. Kotlin (`RumbleController`, `AndroidRumbleController`)
  polls at ~60 Hz while a rumble-capable game runs, computes a 75% strong / 25% weak combined
  amplitude (clamped 1..255 when nonzero), drives a repeating `VibrationEffect.createWaveform
  (..., repeat = 0)` (no decaying 0.7 s hit envelope), restarts only on significant amplitude
  changes, and cancels immediately when both motors are zero or on pause/exit. API 31+ routes to
  a connected gamepad `VibratorManager` when it reports motors (two: strong/weak separately; one:
  combined), falling back to the handheld/device vibrator. PS1 rumble is no longer gated on
  `ps1AnalogMode` (DualShock supports rumble in digital mode once configured); N64 remains gated
  on the Rumble Pak. This tree has no separate `rumbleEnabled` preference.
- **Analog trigger and right-stick fallback, zero hot-path allocations:** when L2/R2 has no
  explicit `a:` axis binding, `max(AXIS_LTRIGGER, AXIS_BRAKE)` / `max(AXIS_RTRIGGER,
  AXIS_GAS)` drive L2/R2 with 0.35 press / 0.25 release hysteresis and OR safely with physical
  L2/R2 key bits (`keyButtons` tracking; dual-reporting controllers don't chatter and
  `releaseAllButtons()` clears both). Right-stick `AXIS_Z`/`AXIS_RZ` bindings fall back to
  `AXIS_RX`/`AXIS_RY` when the device has no Z/RZ motion ranges, including axis-bound digital
  buttons (N64 C-buttons). The per-motion-event path keeps zero heap allocations; the
  pre-existing vararg `maxOf` `FloatArray` was removed and the JVM test measures the quiet
  ThreadMXBean windows.
- **R2 review fixes:** analog L2/R2 fallback now checks `consumedHotkeyKeys` per trigger keycode
  (clears a held fallback bit when consumed as a hotkey modifier and re-presses cleanly on
  release); axis-bindings loop resolves Z/RZ→RX/RY; API 26–29 per-event requests guard
  `view.isAttachedToWindow` and `MainActivity` tracks its own resumed flag; `DualVibratorRumbleOutput`
  tracks each motor's last amplitude so only a changed motor restarts; gamepad `VibratorManager`
  discovery sits inside the try/catch guard and the refresh countdown resets when disabled for
  immediate hotplug pickup on resume; `TouchHaptics` guards `hold` with a closed flag and clears
  pending state on close; unused `lastRumbleOnTime` removed and `EventAxes` caches cleared on reset.
- **Verification:** full desktop build `cmake --build build/linux-x64 -j4` (13 R2 steps, all
  binaries relinked after latest C++ edit); `ctest --test-dir build/linux-x64 --output-on-failure`
  13 tests (12 passed + `sgb-owner-files` skipped); `phobos-desktop-tests` 220 checks;
  `ps1-controller` 95/95; `ps1-runahead` 238/238 Software and Vulkan; `ps1-recompiler` 162/162;
  `ps1-gpu` 5,310/5,310 Software and 6,695/6,695 Vulkan, 0 failed. Android JVM
  (`:app:testLegacyDebugUnitTest` and `:app:testModernDebugUnitTest`): 114 suites / 882 tests /
  0 failures / 0 errors / 0 skipped each, including new `UnbufferedInputDispatchTest`,
  `RumbleControllerTest` and extended `GameInputStateTest` (including consumed-hotkey fallback
  and N64 RX/RY digital-axis cases). `:app:assembleModernRelease` (NDK 28.2.13676358):
  `app-modern-release.apk` 41,533,481 bytes, SHA-256
  `a1258d5f44cd6abb4d4eb9723b86a36cde7709a88ebd5f613cee8d9f3efaa7d5`, versionCode `216408`,
  versionName `2.4.0-697-g14a1a82f6`, embedded `lib/arm64-v8a/libphobos_android.so` 21,659,360
  bytes, SHA-256 `92e7326ff3826468be40fd0fc1d71a24e226a90071af7b05329764ff0cc2b058`, GNU Build ID
  `5ed07d7e4b7c0c66b653b84f1ffba3c19a95e4c0`; no Gradle/Kotlin daemon left.
- **Limits:** host tests alone cannot prove vibrator motor routing or subjective sustained-rumble/
  trigger feel; Track 4a's commit `6035eb57d` was device-validated on RP6 in `216409`–`216411`.

### 2026-12-26 Track 5 + 5b: hardware triangle/color-attachment Vulkan PS1 renderer and RP6 `216410`→`216411` validation

Branch `feat/ps1-gpu-vulkan` (Track 5 base `6035eb57d97febb07c4718c39ab875f95988125e`, committed
as `80568b77a`; Track 5b fixes in commit `a75a4f1f9c448c100e1db0bab7a7129e2d57d3d3`,
`versionCode 216411`). Defaults remain **Software (exact) / 1x** (optional Vulkan stays opt-in);
the RP6 `216411` validation below is live device evidence.

- **RP6 Adreno 740 `216409` → `216410` baseline:** `216409` (SSBO-span Vulkan) ran paced ~30–32
  FPS with 160–175 Over20ms and ~2,850 callback underruns, uncapped FF 41.13/37.45/37.33 FPS at
  1x/2x/4x, and Vulkan 1x input latency 65.32 ms. `216410` (Track 5) brought paced 1x/2x/4x to
  locked 59.885/59.890/59.890 FPS (11.667/12.228/12.951 ms, 0 Over20ms, 0 cbUnderruns, 0 SF gaps,
  MAILBOX 5 images 1440x1080, Turnip Adreno 740, 0 crashes/fallbacks), fixed the 1x 4:3 strip
  regression (matches Software 1440x1080, diff 2.54/255), kept Software 1x (59.885 FPS / 8.412 ms)
  and CPU interpreter (`recompiler=off`, 59.880 FPS / 10.440 ms) at zero regression, and cut
  Vulkan 1x input latency 3.38× from 65.32 ms to **19.34 ms** (4x 20.89 ms, SW RA1 15.91 ms).
  It exposed the two defects below, both fixed in Track 5b.
  - **Defect #1 (2x/4x visual black holes):** 42–47% of frame pixels missing as shifting
    full-width/rectangular black holes, identical at 2x and 4x and shifting with game content.
    Root cause: `runPass()` push-key `(scale << 8) | (hiTarget ? 2 : 0) | (spec.filter & 3)`;
    the hi-target bit (2) collided with `passFilter` bit 1. At N>1 a single-pass hi draw
    (`filter=0`) after a two-pass draw's passB (`filter=2`) reused the stale `passFilter=2` push
    constant; `draw.frag` then discarded every non-STP texel, removing whole textured primitives.
  - **Defect #2 (+3.65 ms/frame CPU overhead):** GPU utilisation was only 2–6% at 615 MHz and all
    instrumented waits summed to ~0.26 ms/frame, yet every metric carried the same added cost
    (paced `avgRunUs` 11.83 vs 8.15 ms, uncapped FF 7.42 vs 3.81 ms / 136 vs 266 FPS, input
    latency +3.73 ms). The old path made two queue submissions per frame (renderer-worker flush
    wake + draw `vkQueueSubmit`, then a separate present `vkQueueSubmit`/`vkQueuePresentKHR`) and
    presented on every emulated field even when the 30 fps game had drawn no new content
    (~30 submits/s vs 60 presents/s paced; ~70 vs 136 FF). The 2560x448 OSD value is the logical
    passthrough Screen view, not CPU scanout (CPU scanout is skipped).
- **Track 5b architecture — single-target Nx rendering:** removed the N>1 `canonicalImage` 1x
  mirror and `fbDrawHi` dual rendering; one `RGBA8_UNORM` `1024*N x 512*N` colour target and one
  stencil target remain. `draw.frag` evaluates the exact canonical 12-bit colour/UV planes at the
  1x pixel plus a subpixel interpolation term (zero at subpixel 0,0, so it is bit-identical to
  canonical 1x); coverage uses exact PS1 scanline parts at 1x and at Nx subpixel (0,0), with true
  N-times triangle edges (raw triangle vertices as vertex attributes) at the other subpixels.
  `resolve.frag` samples subpixel (0,0) of each Nx block into `R16_UINT` `vramRawImage`, keeping
  canonical VRAM and save-state wire bytes byte-exact to Software at 2x/3x/4x while Nx draw and
  render-pass counts match 1x. Push-key is now `(scale << 8) | filter` (no hi-target collision).
  Sync validation fixes: resolve/unpack attachments stay in `GENERAL` layout (no implicit layout
  transitions), host uploads order prior transfer/colour writes before copy, offscreen present
  ends in `GENERAL` with an all-commands→transfer barrier.
- **Track 5b performance — single-submission present + duplicate skip:** draw batch and present pass
  are recorded into one command buffer and submitted once on the presenting thread after a
  lightweight `Renderer::synchronizePending()` wait (no renderer flush round-trip/second submit);
  frames with no new draw/upload/display-parameter change skip `vkAcquireNextImageKHR`/submit/
  `vkQueuePresentKHR` and keep the current swapchain image. New opt-in `vk_stats` breakdown
  counters: `recordUs`, `submitUs`, `presentSubmitUs`, `syncWaitUs`, `scanoutSkip`, `presentSkip`.
- **Shaders / blending:** 14 SPIR-V modules (`draw` + dual variant, `resolve`, `unpack`
  vertex/fragment/compute, `stencil`, `scan`, `present`), glslang 16.7.0 and `spirv-val` Vulkan 1.0
  clean; dual-source single-pass semi modes 0/1/3 with two-pass mode 2/non-dual fallback; lazy
  stencil mask sync; 16x8-tile dirty tracking with lazy RTT/readback/save resolves; row-granular
  host uploads and compute unpack. Dead `cache`/`prepare`/`hires` shaders removed.
- **Host benchmark** (`PHOBOS_PS1_GPU_BENCH=1 PHOBOS_PS1_VK_STATS=1`, RX 9070 XT RADV, 2,000
  triangles + semi/alpha rects + mid-frame 1-row upload; 20 measured frames after warmup;
  GPU-completed Vulkan):

| Benchmark | Software | Vulkan |
|---|---:|---:|
| mixed 1x | 1.45 ms/frame (690.5 FPS) | **0.98 ms/frame (1,016.0 FPS)** |
| mixed 2x | — | **1.04 ms/frame (963.5 FPS)** |
| mixed 4x | — | **1.18 ms/frame (850.9 FPS)** |
| `triangle<12>` 4bpp | 191.14 ms | **0.55 ms** |
| `triangle<12>` 8bpp | 192.64 ms | **1.94 ms** |
| `triangle<12>` 15bpp | 176.92 ms | **1.45 ms** |
| `triangle<6>` 4bpp | 188.21 ms | **1.05 ms** |
| `triangle<8>` shade | 52.03 ms | **0.81 ms** |
| `triangle<8>` dither | 68.56 ms | **0.79 ms** |
| scanout 15bpp compact | 1.31 ms | 1.37 ms |
| scanout 24bpp compact | 1.35 ms | 1.45 ms |

  Mixed Vulkan counters (20 frames): **2 submits, 6 render passes, 2 barriers, 2 KiB upload per
  frame at 1x/2x/4x** (was 8 passes and 1.25/1.51 ms at 2x/4x; draws at Nx now equal 1x, verified
  by `testVulkanHiResSingleTargetCounts`); 0 host readbacks/full uploads/alpha flushes/swFallbacks;
  total fence waits 3,420/4,404/7,966 us (1x/2x/4x).
- **Zero-regression baseline checks:** Software path unchanged (`git diff -- ares/ps1/cpu/` empty;
  `executeRender()` gates Vulkan work on `rendererVulkanActive()`); Software `ps1-gpu`
  **5,310/5,310** with **63/63 baseline goldens byte-exact**; host software microbenchmarks match
  the pre-Track-5 baseline (`triangle<12>` 4bpp 191.14 ms vs ~192 ms, shade 52.03 vs ~52 ms, mixed
  1.45 vs ~1.54 ms). `ps1-runahead` 238/238 Software and Vulkan 1x/2x/4x with exact `4,421,117` B
  captured / `4,421,658` B full state; `ps1-recompiler` 162/162; `ps1-controller` 95/95.
- **Verification:** `ps1-gpu --vulkan` **6,974/6,974** (new `testVulkanHiResExactResolve`,
  `testVulkanHiResSingleTargetCounts`, `testVulkanHiResFilterStateRegression`,
  `testVulkanHiResSingleTargetFuzz` plus full prior parity/hazard/no-dual/RTT/scanout/save-state
  suite). Khronos validation layer: **0 errors/warnings** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`
  and `VK_LAYER_VALIDATE_SYNC=1` (sync hazards fixed). `.github/scripts/check-ps1-shaders.sh`:
  14/14 valid. Desktop `cmake --build build/linux-x64` + `ctest` 13 tests (12 passed,
  `sgb-owner-files` skipped).
- **Sanitizers / Android:** Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined
  -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer
  -mllvm -asan-stack=0`, thirdparty C `-O1 -g`): `ps1-gpu` Software 5,310/5,310 and Vulkan
  6,974/6,974 (with leak detection off; separate LSan shows only known RADV 3×128 B allocations
  with no Phobos frame), `ps1-runahead` 238/238 Software/Vulkan 1x/4x, `ps1-controller` 95/95,
  `ps1-recompiler` 162/162; zero ASan/UBSan findings; LSan only the pre-existing 12×128 KiB
  `MemoryCard` `Writable` leak plus RADV driver allocations (3×128 B `ps1-gpu`, 6×128 B
  `ps1-runahead`); temp ASan build removed before Gradle. Android JVM both flavors: **114 suites /
  882 tests / 0 failures / 0 errors / 0 skipped** each; `:app:assembleModernRelease --no-daemon`
  (NDK 28.2.13676358, BUILD SUCCESSFUL in 33 s): `app-modern-release.apk` **41,549,793 bytes**,
  SHA-256 `a468079b8cec9b071e84ae0e7bccd4e6d2f1e3f13d9e5ec9da7748ac379899dd`, versionCode `216411`,
  versionName `2.4.0-700-ga75a4f1f9`; embedded `lib/arm64-v8a/libphobos_android.so` **21,700,256
  bytes**, SHA-256 `e906b752950ddaa78501c283d943a18af406ef1d4abfd3197e73b14b03489029`, GNU Build ID
  `bee2369fb5b7508f1f23210f7b3bf61c447c8f23`; no Gradle/Kotlin daemon left.
- **RP6 Adreno 740 `216411` live validation (Track 5b):** installed in place (`adb install -r`,
  data preserved) on the RP6 (`kalama`, Turnip Adreno 740), display locked at **120.00001 Hz**
  (`mActiveModeId=2`, 0 samples at 60 Hz in all 14 measured passes/probes); every Vulkan pass
  self-attested `PlayStation: renderer Vulkan` and `GPU renderer Vulkan active`, every Software
  pass `GPU renderer Software`. Swapchain identically `presentMode=MAILBOX`, `images=5`,
  `extent=1440x1080`, `format=37` (`VK_FORMAT_R8G8B8A8_UNORM`). CPU interpreter passes ran with
  `recompiler=off` and self-attested `PlayStation: CPU recompiler disabled`.
  - **Paced steady MGS dock (`sync_video=1`, RA=0, 120 Hz, 15 s measured):** Software 1x
    **59.885 FPS / 8.158 ms** (0 Over20ms, 0 underruns); Vulkan 1x/2x/4x **59.900 / 59.890 /
    59.870 FPS** (**10.150 / 11.027 / 11.495 ms**, **0 Over20ms**, **0 cbUnderruns**), SF mean
    **16.70–16.77 ms** with 0 long gaps, GPU 2%/4%/7% at 615 MHz. `vk_stats` per 1 s window: at
    2x/4x `draws/s` halved **1,508–1,520 → 757–760** (1x flat **754.9 → 753.2**), `passes/s` dropped
    **124.6–124.7 → 92.2–92.4** (1x flat **92.4 → 92.33**); **`submits=0`**, **`fenceWaitUs=0`**,
    `syncWaitUs` **~16 us/s** (15.1–16.8 us/s), `presentSubmitUs` 213.5/278.2/267.8 ms/s, `recordUs`
    4.87/4.89/4.95 ms/s.
  - **Uncapped FF (`bench.ff=1`, `sync_video=0`, RA=0, 10 s measured):** Software 1x **267.28
    FPS / 3.762 ms** (zero regression vs 266.97 in `216409`); Vulkan 1x/2x/4x **144.00 / 143.94 /
    146.83 FPS** (**7.096 / 6.974 / 6.854 ms**), **+6% / +13% / +11%** vs `216410`, **3.50x /
    3.84x / 3.93x** vs `216409` SSBO Vulkan.
  - **CPU interpreter (`recompiler=off`, Software 1x):** paced **59.886 FPS / 10.122 ms** (0
    Over20ms, 0 underruns); FF **145.119 FPS / 6.886 ms** (zero regression vs `216410` 59.88 /
    10.44 ms and 144.03 / 6.96 ms).
  - **End-to-end input latency (`input_latency_log=1`, 120 Hz, 30 edges, 0 dropped):** per-edge
    `present_us - poll_us` (`n=30`): Vulkan 1x RA=0 **8.92 ms** median (`9.52 ms` mean), Vulkan
    4x RA=0 **10.82 ms** median (`9.95 ms` mean), matched Software 1x RA=0 **7.34 ms** median
    (`8.22 ms` mean), Software 1x RA=1 **11.28 ms** median (`10.59 ms` mean). Reported
    `present_ms` / `poll_ms` medians: Vulkan 1x RA=0 **19.75 / 11.48 ms** (+1.58 ms per-edge
    median vs Software RA=0; 3.3x down from `216409`'s 65.32 ms), Vulkan 4x RA=0 **17.29 / 6.43
    ms**, matched Software RA=0 **16.21 / 8.23 ms**, Software RA=1 **16.68 / 6.05 ms** (press-edge
    15.35 ms, min 4.11 ms).
  - **Visual verification (2x/4x black-hole defect completely fixed):** full 1440x1080 4:3 frame
    at 1x/2x/4x with **0 black rows**, uniform coverage **0.943–0.944** (thr>12) / **0.890–0.892**
    (thr>16) vs Software 0.950 / 0.913; all 8 multi-frame recaptures (`t1..t4` at 2x and 4x) clean
    with **0 black rows**; monotonic sharpness 1x < 2x < 4x (wall-crop `gx`: 1.93 → 2.39 → 2.58,
    `gy`: 2.57 → 3.36 → 3.75, Laplacian variance 276 → 339 → 384).
  - **Stability and integrity:** **0 crashes, 0 ANRs, 0 tombstones, 0 device losses, 0 unexpected
    Software fallbacks, 0 Vulkan errors**; **15/15 PS1 + 5/5 GB save states byte-identical**;
    all touched `debug.phobos.*` properties restored; optional Vulkan remains opt-in (default
    Software (exact) / 1x).
- **Limits:** RP6 validation covers the *Metal Gear Solid* dock scene at 120 Hz (paced 1x/2x/4x,
  uncapped FF, CPU interpreter, input-latency probes and 2x/4x recaptures), not every PS1 title.
  Optional Vulkan remains opt-in (default **Software (exact) / 1x**); hardware-mode analytical
  timing/cache-tag semantics intentionally differ from Software, and accurate per-dot scanout
  stays CPU.

### 2026-12-26 Track 6: PS1 Vulkan live-switch collapse, per-frame swapchain rebuild and FillRect readback

Branch `feat/ps1-gpu-vulkan`, base `de5c278b4`, committed `a278f6e7e`; **host-verified only, RP6
validation pending device access** (Track 6b below extends it; no adb was run). The RP6 Ape Escape diagnostic profile recorded three
separate failures: a live Software → Vulkan switch (and Run-Ahead `0 ↔ >0` with Vulkan selected)
tried `vkCreateSwapchainKHR` on a CPU-connected `SurfaceView` (`already connected (cur=2 req=1)`),
then sat in a silent Vulkan-draw/CPU-scanout hybrid at 10–11 FPS; Turnip returned
`VK_SUBOPTIMAL_KHR` on every present (1,209 MGS / 901 Ape Escape rebuilds per window) because the
swapchain uses `preTransform = IDENTITY` on the rotated panel; and every `GP0(02h)` FillRect
forced a GPU→CPU readback (`27.9 hostSyncs/s`, ~50 ms/s host+fence wait on host) with `uploadKB=0`.
- **Live-switch/Surface lifecycle fix:** PS1 `surfaceEpoch` in `MainViewModel`/`EmulatorScreen`
  recreates the keyed `SurfaceView` only on PlayStation CPU-presented ↔ Vulkan-presented
  transitions (live renderer/Run-Ahead, or a PS1 reload with a changed surface API); native
  `WindowOwner {None, Cpu, Vulkan}` + JNI generation token in `PhobosHostAndroid`/`PhobosRunner`
  (passed to `ares::PlayStation::window`/`GPUVulkan::window`, ABA-safe) prevents any CPU
  `ANativeWindow_lock` while Vulkan owns/pends the window and waits for surface release after
  teardown; switching to Software/Run-Ahead destroys swapchain + `VkSurfaceKHR` first; an
  unrecoverable fresh-surface failure calls `suspendForSurfaceFailure()` (sync VRAM once via
  `prepareForSoftware`, destroy surface, deactivate Vulkan, `pendingNotice` → Toast/log) instead
  of the hybrid. Native presentation settings update before the epoch change to close the
  pause/resume race. `Scanout::lineStart()` syncs CPU-scanout VRAM at most once per frame
  (`syncedThisFrame`), not 240×; `vulkanBeforeSerialize`/`vulkanAfterRestore` are no-ops while
  Run-Ahead has Vulkan suspended; pre-launch Settings → Emulation gained the PlayStation
  Renderer/Internal Resolution controls sharing `SettingsStore` with the pause menu.
- **Swapchain/pipeline-cache fix:** `VK_SUBOPTIMAL_KHR` present/acquire is a successful present;
  only a real extent/format change is stale (`staleSwapchain()` ignores transform-only mismatch,
  handles `0xFFFFFFFF`/undefined format, bounded by `swapSuboptimalRebuilds < 8`, reset on
  `VK_SUCCESS`/window change), `VK_ERROR_OUT_OF_DATE_KHR` rebuilds immediately without CPU lock,
  `presentPass`/`presentPipeline` are reused when the format is unchanged, and a persistent
  `VkPipelineCache` (device init, all graphics/compute pipelines, `"Pipeline Cache"` option wired
  to `ps1_vulkan_pipeline_cache.bin`, validated header/vendor/driver/UUID/checksum, atomic
  `.new`+rename save on destroy, safe corrupt/truncated ignore) removes uncached pipeline
  creation. `swapRebuilds` is logged in the 1-second `PS1 VK stats` line.
- **FillRect/readback + stats fix:** `vulkanPrepareFillStart()` no longer calls
  `vramHostPrepareWrite()`; `stepFill` keeps the host mirror exact and `applyPartialFillToHost()`
  re-applies partial fill progress after any mid-fill readback/sync/save-state (and cancelled-fill
  readback preserves prior GPU-dirty rows). Exact 16px alignment, 1024×512 wrap, bit15=0,
  interlace parity, command-order GPU fill op, post-fill C0h and textured sampling remain
  bit-exact. `GPU::Stats::enabled` (and Vulkan stats) is `std::atomic<bool>` with relaxed
  load/store.
- **R2 review fixes (independent Gemini Helium High review):** fixed restricted-fill partial
  overlay parity (`==` skips matching parity), removed the full-row `cpuDirtyRows` clear after
  `GP0(02h)` so pending disjoint `GP0(A0h)` uploads survive in command order, made `acquireImage`
  take `VkSemaphore&`, added the `Ps1SuboptimalPolicy` transform-only latch (zero surface queries
  / heap allocations on steady `VK_SUBOPTIMAL_KHR`, resets on window/swapchain/OUT_OF_DATE/success)
  with extent-first staleness and a stack format buffer, synchronized the latest requested PS1
  renderer/Run-Ahead state and native/epoch updates in `Ps1SurfaceEpochController`, and gave the
  pipeline-cache test a unique temp filename. Added `testVulkanFillRestrictedPartialAndCancel`,
  `testVulkanFillAfterUploadDisjointRows`, extended `testVulkanSwapchainPolicy`, and rapid-toggle
  controller JVM tests.
- **Host verification (2026-12-26):** `ps1-gpu` Software **5,310/5,310** with **63/63 goldens
  byte-exact**; Vulkan **7,078/7,078** on default and `PHOBOS_PS1_VK_NO_DUAL_SRC=1` (the `ps1-gpu`
  suite itself exercises 1x/2x/4x via `setPs1Scale()`; only `ps1-runahead` reads
  `PHOBOS_PS1_GPU_SCALE`); Khronos validation 0 errors/warnings on default/no-dual and
  `VK_LAYER_VALIDATE_SYNC=1` (0 sync hazards). New host regressions:
  `testVulkanFillRectNoReadback` (after GPU draw, C0h during/after fill, 1024×512 wrap, textured
  sample, 1x/2x/4x parity, partial-fill save-state, fill `hostSyncs == 0`),
  `testVulkanFillRestrictedPartialAndCancel` (interlaced partial save-state/readback + GP1
  cancellation parity), `testVulkanFillAfterUploadDisjointRows` (A0h + 02h same rows/disjoint X,
  C0h + textured, 1x/4x, interlaced skipped parity), `testVulkanSwapchainPolicy` (transform-only
  latch/zero repeated queries/reset/cap; extent/format stale; zero extent),
  `testVulkanScanoutSingleSyncPerFrame` (1 sync per frame, Software 0),
  `testVulkanRunAheadSerializeNoop`, `testVulkanPipelineCacheRoundTrip` (write, reload, corrupt,
  truncated). `ps1-runahead` **238/238** Software/Vulkan 1x/2x/4x, exact `4,421,117` B state;
  `ps1-recompiler` 162/162; `ps1-controller` 95/95; `phobos-desktop-tests` 220/220; ctest 13
  (12 passed, `sgb-owner-files` skipped). Host mixed benchmark: Software **1.41–1.43 ms/frame
  (699–710 FPS; 3 repeats, no regression vs the previous 1.45 ms/690.5 FPS)**; Vulkan **0.98 / 0.97 / 1.15 ms/frame**
  (1,016.8 / 1,028.4 / 869.5 FPS) at 1x/2x/4x, 20 frames = 40 submits / 120 renderPasses /
  40 barriers / 40 KiB upload, 0 hostSyncs/fullUploads/swFallbacks. Clang 23.1.7 ASan+UBSan:
  `ps1-gpu` Software 5,310/5,310 and Vulkan 7,078/7,078, `ps1-runahead` 238/238 Software/Vulkan
  clean (leak detection off; LSan only known RADV driver allocations, no Phobos frame). Android
  JVM both flavors: **116 suites / 890 tests / 0 failures / 0 errors / 0 skipped** each;
  `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,559,597 bytes**, SHA-256
  `11d6ed82ec427efdd3a5948f47ce9812c7dbb11fbe5a9727b4a4d1ec06c9ce16`, versionCode `216412`,
  versionName `2.4.0-701-gde5c278b4`, embedded `lib/arm64-v8a/libphobos_android.so` **21,710,464
  bytes**, SHA-256 `fcecbea6bb74b55df84d535b4b473a7e2259dd8fd08e1a4fd40ab06edb3d3811`, GNU Build ID
  `5c572449e859ea1e61e77a13c697e52d2e20a656`; no Gradle/Kotlin daemon left.
- **Limits:** host tests do not exercise the Android `SurfaceView`/BufferQueue lifecycle itself;
  RP6 validation of the live-switch recapture, `swapRebuilds=0`, `hostSyncs` drop and steady FPS
  is pending device access. Default remains **Software (exact) / 1x** (Vulkan opt-in).

### 2026-12-26..27 Track 6b: Android 60 Hz present cadence, filtered hi-res present, periodic GPU stats and input eventTime telemetry

Branch `feat/ps1-gpu-vulkan`, base `a278f6e7e`, committed `f82a96604`; **RP6 hardware validated
at `versionCode 216414`** (periodic GPU stats fixed in Track 7 below). Findings from the
read-only RP6 audit:
- **MGS 16–33 ms `vkQueuePresentKHR` stalls (`Over20ms = 110–153`):** stack samples pointed at
  `/system_ext/lib64/libpenguin_impl.so` (`penguinQueueBuffer` -> `usleep`), not Turnip. Duplicate
  frame `presentSkip` reduced 30 FPS games like MGS to ~30 presents/s, where
  `penguinQueueBuffer` sleeps 16–33 ms. RP6 A/B `E1_skip0` (skip disabled) already measured
  59.89 FPS with `Over20ms = 0`; `E2_fifo`/`E3_img4`/`E4_nohint` still had `Over20ms = 111–153`.
- **4x Vulkan looked native-resolution/aliased:** `present.frag` point-sampled a single hi-res
  `colorImage` texel with `floor()` + `texelFetch` across non-integer target->viewport ratios
  (e.g. 2560x1792 -> 1440x1080), discarding supersampled edge AA.
- **Diagnostic scaffolding** left by the interrupted 6b probe was removed: debug env/props
  (`PHOBOS_PS1_VK_PRESENT_MODE`/`_IMAGES`/`_PRESENT_SKIP`/`_SYSSAMPLE`, `debug.phobos.ps1.vk_*`,
  `debug.phobos.host.hintrate`), `SIGURG`/`/proc/self/mem` stack sampler, slow queuePresent/Submit
  logs (`statsThreadCpuNs`).

Implementation / evidence:
- **Android present cadence (`vulkan.cpp`):** duplicate-frame `presentSkip` is compiled/used only
  on desktop (`#if !defined(__ANDROID__)`); Android presents every refresh (~60 Hz). `presentSkip`
  stays a stat (0 on Android); `PS1 VK stats` keeps split `queueSubmitUs`, `queuePresentUs`,
  `maxQueueSubmitUs`, `maxQueuePresentUs`, `presentSubmits` and `presentSubmitUs`, recorded only
  when `stats.enabled` is true (no clock reads when off); `presentSubmitNs` now sums just those
  two queue calls. 60 FPS and `sync_video=0` fast-forward behavior unchanged in host suites.
- **Periodic GPU stats (`gpu.cpp`/`gpu.hpp`):** Track 6b added gated `GPU::statsAdvance(clocks)`
  (zero work when disabled) but compared against the scheduler sentinel `Thread::Second`, so
  `debug.phobos.ps1.gpustats=1` still printed **0 lines** on RP6 `216414`; Track 7 fixes the
  threshold to real GPU dot clocks (NTSC ~53,693,175) and updates `testGpuStatsPeriodic`.
- **Filtered hi-res resolve (`present.frag`, `shaders.hpp`, `vulkan.cpp`):** the `scale <= 1`
  path is unchanged and canonical 1x bit-exact (63/63 goldens). At `scale > 1`, 15bpp samples
  the Nx `colorImage` through a new bilinear REPEAT `linearSampler`: single hardware bilinear tap
  when upscaling; 2x2 box-equivalent bilinear taps with offset `d = 1 - 1/foot` per downsampled
  axis (max 4 texture taps) so supersampled edges smooth without shimmer. All sample coordinates
  are clamped inside the unwrapped display-rect texel range intersected with the display/range
  bounds, preventing off-screen VRAM bleed at frame borders. 24bpp FMV keeps canonical 1x
  `rawImage` `byteAt` addressing. `check-ps1-shaders.sh` (glslang 16.7.0) 14/14 SPIR-V valid for
  Vulkan 1.0. New host tests: `testVulkanPresent1xBitExact` (640x480 1x full-frame exact vs
  canonical VRAM), `testVulkanPresentHiResFiltered` (2x/3x/4x diagonal edges at non-integer
  2560->720 / 896->540 ratios: intermediate pixels/rows, exact interior/exterior),
  `testVulkanPresentHiResBorderClamp` (4x bright adjacent VRAM vs dark display rect: exact dark
  at top/bottom/left/right-valid edges).
- **PS1 Internal Resolution text (`Ps1Video.kt`, `Components.kt`, `EmulationMenu.kt`):**
  `Ps1InternalResolution.description()` (pre-launch `EmulationSettingsScreen` item and pause
  menu) and `Ps1Renderer.description()` now state Vulkan renders 3D geometry at 1x–4x with a
  filtered resolve, canonical 1x VRAM/save states stay exact, and Run-Ahead uses 1x Software;
  `Ps1VideoMenuTest` asserts the wording.
- **Opt-in input eventTime telemetry (`GameInputState.kt`, `GameKeys.kt`, `WindowKeys.kt`,
  `MainActivity.kt`, `InputLog.kt`, `PhobosRunner.*`, `PhobosJNI.cpp`):** only under
  `debug.phobos.ps1.input_latency_log=1` (`InputLatencyLog.enabled` refreshed at game load from
  native `ps1InputLatencyEnabled()`), Android `KeyEvent.eventTime` and `MotionEvent.eventTime`
  travel with `CoreInput.send(..., eventTimeMs)` to native `setInputWithEventTime`, which computes
  `eventAgeUs` at JNI arrival (`CLOCK_MONOTONIC - eventTimeMs*1000`) and logs it in
  `PS1 InputLatency: ... eventAgeUs=`. Off-path: no eventTime read from events, no
  `SystemClock.uptimeMillis()`, no timed JNI call (original `setInput`), zero per-event allocation
  (`InputLatencyTelemetryTest` measures 0 bytes/5000 events after warm-up).
- **Local host verification (2026-12-27, no adb):** desktop build + `ctest` 13 (12 passed,
  `sgb-owner-files` skipped); `ps1-gpu` Software **5,317/5,317** (base 5,310 + 7 stats checks,
  **63/63 goldens byte-exact**) and Vulkan **7,118/7,118** on default,
  `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, Khronos validation, and `VK_LAYER_VALIDATE_SYNC=1` (also
  sync+no-dual): **0 validation errors/warnings, 0 sync hazards**. `ps1-runahead` **238/238**
  Software and Vulkan 1x/2x/4x with exact `4,421,117` B state; `ps1-recompiler` 162/162;
  `ps1-controller` 95/95; `phobos-desktop-tests` 220/220; 14/14 shaders valid; desktop
  `VK_NO_PROTOTYPES` check clean (no NEEDED libvulkan, no undefined `vk*` symbols). Host mixed
  benchmark: Software **1.39 ms/frame (717.2 FPS)** (no regression vs prior ~1.41–1.45 ms);
  Vulkan **0.95 / 0.97 / 1.14 ms/frame** (1,056.9 / 1,032.3 / 880.0 FPS) at 1x/2x/4x with 40
  submits / 120 passes / 40 barriers / 40 KiB upload over 20 frames and 0
  hostSyncs/fullUploads/swFallbacks. Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined
  -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm
  -asan-stack=0`; `ASAN_OPTIONS=detect_stack_use_after_return=0`, leak detection off): `ps1-gpu`
  Software 5,317/5,317 and Vulkan 7,118/7,118, `ps1-runahead` 238/238 Software/Vulkan 1x/4x,
  `ps1-controller` 95/95, zero ASan/UBSan findings; temp ASan build removed. Android JVM both
  flavors: **117 suites / 893 tests / 0 failures / 0 errors / 0 skipped** each; release APK
  `app-modern-release.apk` **41,570,341 bytes**, SHA-256
  `99194927c17ec155ae1909b81813eee4dc15b53d005b50c3f3dfe7ef1edba2dc`, versionCode `216413`,
  versionName `2.4.0-702-ga278f6e7e`, embedded `lib/arm64-v8a/libphobos_android.so` **21,736,112
  bytes**, SHA-256 `b8ea53c63daa362c275839f14e9d0921ed2e7357e2954a57856bba8b0b7ada33`, GNU Build ID
  `3d6642ddef17368d28d589ddb8e061666459da32`; Android `VK_NO_PROTOTYPES` check clean; no
  Gradle/Kotlin daemon left.
- **Limits / next:** host tests do not exercise Qualcomm `penguinQueueBuffer` or Android
  BufferQueue directly; **RP6 hardware re-validation is pending the user clearing RP6 access**
  (30 FPS MGS present cadence/`Over20ms`, 60 FPS Ape Escape and `sync_video=0` FF, 2x/3x/4x
  filtered edges/border clamp, `eventAgeUs` log, PS1 resolution helper text). Default remains
  **Software (exact) / 1x** (Vulkan opt-in).

### 2026-12-27 RP6 `216414` hardware validation of Track 6b and Track 7 host verification

**RP6 `216414` (base `f82a96604`, 120.00001 Hz, Turnip; APK 41,570,341 B SHA-256
`f2c36f52ef2d02eac1bb73666ce057b0aa7fbfb2a733cfa4604bc1c754d1db43`, versionName
`2.4.0-703-gf82a96604`, lib 21,736,112 B SHA-256
`b8ea53c63daa362c275839f14e9d0921ed2e7357e2954a57856bba8b0b7ada33` Build ID
`3d6642ddef17368d28d589ddb8e061666459da32`):**
- **MGS state0:** paced Software 1x 59.89 FPS / 8.33 ms / Over20ms 0 (retest 59.90 / 9.21 / 1),
  interpreter 59.88 / 12.04 / 0 (retest 59.89 / 10.07 / 0); Vulkan 1x **59.90 FPS, Over20ms 0,
  18.70 ms longest** (retest 59.89 / 9.18 / 0 / 19.30), Vulkan 4x **59.89 / 0 / 18.60 ms**
  (retest 59.90 / 8.98 / 0 / 18.40) vs 216413's 117/150 Over20ms frames; `presentSubmits`
  60.20/60.16/s (retest 60.20/60.24), `presentSkip`/`swapRebuilds`/`hostSyncs` 0;
  `queuePresentUs` mean 234,419.92/244,982.80 µs/s; display stayed 120.00001 Hz. Fast-forward
  Vulkan 1x/4x 254.77/250.13 FPS (-1.03%/-1.38% vs 216413); Software FF 269.8→260.58 (retest
  269.28); interpreter FF 144.4→144.88 (retest 141.83). Caveats: primary SW/interpreter avg-frame
  passes ran while CPU was 2.80 GHz vs 3.19 GHz in retest; **periodic GPU stats 0 lines**
  (threshold used `Thread::Second`; fixed in Track 7); `cbUnderruns` 1 per 25 s at 1x/4x (retest
  2/1) with audio xruns 0 — 135–158× below 216413 but not strictly 0.
- **Ape Escape state1 (`e98db5...` current 3D field scene; old `47265e...` cutscene artifact not
  comparable):** paced Software 59.88 / 11.47 ms / 0, interpreter 59.89 / 11.07 / 0, Vulkan 1x
  59.89 / 12.47 / 0, Vulkan 4x 59.89 / 11.15 / 0, live SW→VK4x 59.89 / 11.84 / 0, live RA
  0→1→0 59.87 / 12.10 / 0; `swapRebuilds`/`hostSyncs`/`presentSkip` 0, audio xruns 0; FF SW
  121.69, interpreter 133.51, VK 1x 123.15, VK 4x 122.80. Live UI switch created exactly 1
  swapchain (1440x1080), 0 `already connected`/`-22` errors.
- **Input probes (30/30 edges):** `eventAgeUs` mean/median SW 1x 3560.9/3553.5, SW RA1
  3755.1/3790.5, VK 1x 3642.5/3586.5, VK 4x 4078.1/3821.5; present−poll median 6227.0 (SW RA0),
  13121.0 (SW RA1), 5787.0 (VK 1x), 8335.0 (VK 4x).
- **Visual/integrity:** MGS 4x crop 272 colors/gradient 1.231/mid 0.288 vs 1x 171/0.929/0.147;
  Ape 4x 5335/2.121/0.321 vs 1x 1316/1.653/0.146; live-switch crop tracks 4x; border-edge check
  clean (monotonic edge blend, off-rect luma ≤0.087, no wrap/bleed); helper text and persisted
  prefs verified; PS1 states 17/PS1 saves 3/GB states 5 files SHA-256 identical; 0
  crashes/ANRs/tombstones/device-losses/fallbacks across 118 logs; temporary `debug.phobos.*`
  props cleared.

**Track 7 optional PS1 Vulkan bilinear/anisotropic filtering + dot-clock stats fix + PS1 UI
(2026-12-27, branch `feat/ps1-gpu-vulkan`, base `f82a96604`, committed `ab71db0e2`, host-verified;
early RP6 `216415` verified periodic `PHOBOS_PS1_GPU_STATS` and Bilinear/Aniso 8x ~59.9 FPS before pausing full matrix for Track 8; post-commit APK `216415` 41,602,325 B SHA-256 `0f1f7ad8ecb2b55e82389a9b024f18705f1c44ce214e135420829567fdfce7cd` v2-signed Build ID `6fcf59c95a416518101a48a883754157a71aee8c`):**
- **Architecture:** additive `draw_filtered.frag` MRT shader writes attachment 0 exactly as
  `draw.frag` (canonical 1x nearest, 63/63 goldens) and attachment 1 smooth 8-bit filtered RGB
  (4/8bpp CLUT + 15bpp, zero `0x0000` tap skip with renormalisation, binary STP/mask from the
  centre tap, `F_FILL`/`F_COPY`/`F_ERROR`/untextured/3D-only rect copy `outColor`); per-primitive
  pre-texWindow UV bounds packed into `HwVertex.tex2[2]/[3]` (224 B unchanged) with wrapped-rect
  unwrapped parameter bounds; `HwDrawPush.filterParams` bits 0..1 mode, bits 4..8 aniso cap and
  collision-free push key. Bilinear uses 12.12 fixed-point continuous UV with texel centres
  `i+0.5`; anisotropy derives the UV Jacobian analytically from affine vertex UV planes divided
  by target scale, computes `r1/r2` and samples up to 16 truncated-Gaussian taps along the major
  eigenvector only when `r1 > 1 && r1/r2 > 1.05`. Lazy MRT `colorFilterImage`/render pass/
  framebuffers/pipelines/descriptor retarget allocate only on first non-Nearest activation
  (Nearest allocates nothing); uploads/unpack/clear/scale changes mirror into the filter target;
  present writes smooth 8-bit RGB for scale>1 or filtered flag while keeping `scale==1&&!filtered`
  bit-exact; non-interleaved interlace `footY` paired-row fix; pipeline-cache header version 1→2.
- **Stats fix:** `GPU::statsAdvance()` now uses one second of GPU dot clocks
  (`system.gpuFrequency()` fallback 53,693,175), single relaxed gate when disabled; realistic
  clock `testGpuStatsPeriodic`.
- **Settings/UI:** core `setTextureFiltering` + `"Texture Filtering"`/`"Anisotropic Filtering"`
  options; persisted defaults Nearest (Exact)/Off, choices Bilinear/Bilinear (3D Only) and
  0/2/4/8/16, `effective()` forces Off while Nearest and persists aniso across toggles; ADB
  overrides `debug.phobos.ps1.texture_filter`/`.anisotropy`; live-applied at frame boundaries
  without `ps1SurfaceEpoch`/`ps1SurfaceController`; PS1-only pre-launch and pause-menu rows gated
  on Vulkan and non-Nearest filtering.
- **R2 review fixes (Gemini Helium High cross-family):** semi mode 3 scales `outFiltered` by 0.25; upload mirror copies only dirty row runs (one batched `vkCmdCopyImage`, `GENERAL` render-pass attachment layouts, one tight barrier; full copy only for full unpack/init); `Bilinear` (mode 1) magnifies `GP0(64h..7Fh)` rects across subpixels with UV-bounds clamping while mode 2 rects stay exact; modulated filtered RGB uses canonical `c5*8` multiply scale (dither off, documented); anisotropic taps span `±0.5*r1`. New tests: `testVulkanFilterSemiModesAndModulation`, `testVulkanFilterRectBilinearMagnification`, `testVulkanFilterPartialUploadPreservesFiltered`.
- **Verification R2:** `ps1-gpu` Software 5,319/5,319 (63/63 goldens), Vulkan 7,985/7,985 default/`NO_DUAL_SRC=1`/VVL+sync 0 errors/warnings/hazards; `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B), `ps1-recompiler` 162, `ps1-controller` 95, `phobos-desktop-tests` 220, ctest 13 (12+skip); shaders 15/15 Vulkan 1.0 (glslang 16.7.0); host `VK_NO_PROTOTYPES` no NEEDED libvulkan/undefined `vk*`; ASan+UBSan (`detect_leaks=0`) clean on gpu SW 5,319/VK 7,985, runahead 238 SW/VK, controller 95; temp ASan build removed. Host mixed benchmark: Software 1.44 ms (692.4 FPS; no SW path changed); Vulkan Nearest 0.92–1.01/0.98–1.00/1.14–1.15 ms at 1x/2x/4x; filtered 4x barriers **80→60** (one mirror barrier), Bilinear 1.25–1.26 ms (795–799 FPS), Aniso 4x/8x/16x 1.43–1.44/1.66–1.70/1.93–1.94 ms (515–702 FPS; 40 submits/120 passes/60 barriers/40 KiB upload over 20 frames). Android JVM 118 suites/899 tests/0 failures/errors/skipped each flavor; post-commit release APK `216415` 41,602,325 B SHA-256 `0f1f7ad8ecb2b55e82389a9b024f18705f1c44ce214e135420829567fdfce7cd` versionName `2.4.0-704-gab71db0e2`, APK Signature Scheme v2 verified, GNU Build ID `6fcf59c95a416518101a48a883754157a71aee8c`; no Gradle/Kotlin daemon left.
- **Limits/pending:** full RP6 Track 7 matrix (1x/2x/4x filtered visual/FF/audio/thermal/Ape UI) was paused after confirming periodic `PHOBOS_PS1_GPU_STATS` (~1 s interval) and Bilinear/Aniso 8x ~59.9 FPS on `216415` so Track 8 could land first. Default remains Nearest (Exact)/Off and Software (exact)/1x.

### 2026-12-27 Track 8: PS1 recompiler false self-branch idle fix, Vulkan timing calibration, DualShock protocol fix and 120 Hz surface-vote coordination

Branch `feat/ps1-gpu-vulkan`, base `ab71db0e2`, committed `c2f3657ec`; RP6-validated at `versionCode 216416`.
- **Root-cause diagnosis on RP6 `216415` (`Metal Gear Solid` `state0`, 60 FPS video + `SurfaceFlinger --latency`):** CPU interpreter (`recompiler=off`) ran MGS at **locked 30.0 FPS** (`33.3 ms` = 2 VBlanks/game tick), while CPU recompiler (`recompiler=on`) collapsed to **16.1 FPS** (`50–67 ms` = 3–4 VBlanks/game tick) in both Software and Vulkan (`~4,000 idleExits/s` × `relaxedSyncInterval` 4,096 cycles ≈ 16M PS1 cycles/s wasted). In addition, `vulkan.cpp`'s `bbox * 2` `textureCycles` inflated `io.pcounter` 4–10× over Software (increasing 4-VBlank drops on Vulkan), `DualShock::reset()`/`bus()` corrupted `0x43`/`0x44`/`0x4C`/`0x4D`/`0x42` (`0x01`) packets while PlayStation inherited `"Mode" -> Select`, and voting 60 Hz on `Surface`/`ANativeWindow` at 120 Hz triggered Qualcomm `penguinQueueBuffer` stalls (`141–515 ms/s` in `queuePresentUs`, `11–20/126` `>20 ms` judder frames vs `4.9 ms/s` and `0/125` at 60 Hz).
- **Fixes:** (1) split `isStaticSelfBranch` (`staticTarget == instrs[blockBranch].address`) from `isStaticSelfLoop` (`staticTarget == address`) in `ares/ps1/cpu/recompiler.cpp` and guarded `fastBootCheck` target equality; (2) calibrated Vulkan `textureCycles` using clipped area + depth-scaled cache/CLUT tags (`timingClutTag4`/`timingClutTag8`) and restricted `textureBlendPixels` to textured semi-transparent rectangles only; (3) restored upstream `DualShock::reset()`/`bus()` protocol behavior, removed unused `popResponse()`, and unmapped PlayStation `"Mode"` from `Select` in `PhobosRunner.cpp`; (4) added `DisplayRefresh.surfaceFrameRate()`/`applySurfaceFrameRate()` to clear conflicting 60 Hz surface votes on 120 Hz integer-multiple modes and deferred PlayStation's native `hintFrameRate()` vote to Kotlin's `DisplayRefresh`.
- **Host verification:** `ps1-recompiler` **163/163** (new multi-instruction `NOP`-delay counted-loop check verifying `idleExits == 0`, `chainHits > 0`, and clock parity); `ps1-controller` **111/111** (full `0x43`/`0x44`/`0x45`/`0x46`/`0x4C`/`0x4D`/`0x42` dual-motor rumble protocol suite); `ps1-gpu` Software **5,319/5,319** (**63/63 goldens byte-exact**), Vulkan **7,993/7,993** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 errors/warnings/hazards**); `ps1-runahead` **238/238** SW & VK 1x/2x/4x (`4,421,117` B exact); `ctest` **13** (12 passed, `sgb-owner-files` skipped); shaders **15/15** valid Vulkan 1.0 (glslang 16.7.0); `VK_NO_PROTOTYPES` clean. Quiet host mixed benchmark (`PHOBOS_PS1_BENCH_ONLY=1 PHOBOS_PS1_GPU_BENCH=1`): Software **1.45 ms/frame (688.5 FPS)**, Vulkan **0.96 / 1.04 / 1.21 ms/frame (1,044.9 / 958.7 / 828.9 FPS)** at 1x/2x/4x (40 submits / 120 passes / 40 barriers / 40 KiB upload, 0 hostSyncs). Clang 23.1.7 ASan+UBSan (`detect_leaks=0`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,319 / VK 7,993, `ps1-runahead` SW/VK 238/238 — **0 findings**; temp build removed. Android JVM both flavors: **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each (including `DisplayRefreshTest.surfaceFrameRateClearsConflicting60HzVoteOnHighRefreshMultiple`). `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,602,805 B**, SHA-256 `4e2f3847620075c44676c67917f5148ae31e33d88446cdb83dcebe46b1964f13`, versionCode `216415`, versionName `2.4.0-704-gab71db0e2`, v2-signed, embedded `libphobos_android.so` **21,809,360 B**, SHA-256 `d9d2b73d3afc66be3e4b6b97b423877e2c7d62838ff5d943154fb7f66e7812b3`, GNU Build ID `d55ab598bea8fc55912292b7124b2afdd90fc921`; no Gradle/Kotlin daemon left.
- **RP6 `216416` validation (HEAD `c2f3657ec`, 120.00001 Hz, Turnip Adreno 740; versionName `2.4.0-705-gc2f3657ec`):**
  - **MGS state0 PTS-accurate m1..m7 re-analysis:** all 7 passes locked at **30.0 game FPS** (27.96–30.62 FPS; `m2` 27.96 FPS vs `m1`/`m3–m7` 29.30–30.62 FPS, median frame delta 33.33–33.53 ms = 4 refreshes @120 Hz / 2 @60 Hz), **idleExits 0**; first game tick ~32–35 ms after press, big walk stride 155–214 ms after press (MGS turn/walk startup animation). The earlier 16 FPS on m1/m3/m5 was an ffmpeg default-CFR VFR decode artifact; `-fps_mode passthrough` + ffprobe PTS shows all passes matched.
  - **DualShock Select/Mode/stick:** Select opens/closes the MGS Codec (native `buttons=0x4000`); Mode produced zero PS1 edges and did not toggle Analog Mode; stick axes drove the Codec frequency after Select/Mode (140.84→140.43→140.10). Stick vs D-pad input latency comparable (stick median 2.17/12.39/19.64 ms eventAge/poll/present vs D-pad 3.24/12.66/18.86 ms press-edge medians from the `216414` 30-edge D-pad probe, all-30-edge medians 3.82/11.80/18.64 ms; `216416` `m3` single-sample D-pad 3.67/6.52/22.00 ms), no added deadzone/curve cost.
  - **Ape Escape state1:** `a1` VK 4x Nearest **59.9/58.9 FPS** (Over20 sum 2/longest 27.8 ms; `queuePresentUs` med 183,897/max 11,888 µs/s), `a2` SW 1x Interpreter **59.9/59.7 FPS** (0/18.8 ms), `a3` VK 4x Bilinear+Aniso8 **59.9/59.8 FPS** (0/18.1 ms; max single 8,141 µs; `queuePresentUs` med 155,403); all 120 Hz stayed active, saves identical, idleExits 0, `swapRebuilds`/`presentSkip`/`hostSyncs`/`swFallbacks` 0. Filtered 4x showed more SF >20 ms cadence gaps than Nearest despite 59.9 FPS.
  - **Penguin 120 Hz finding:** at 120 Hz panel / 60 fps layer (multiple=2), `vendor.perf.framepacing.enable=1` sleeps in `libpenguin_impl` `penguinQueueBuffer` (live MGS `queuePresentUs` 126–385 ms/s, `2.1–6.4 ms avg/present`, `9.3–12.8 ms max`; `m3` up to 407 ms/s / 14.3 ms max; `m7` up to 450 ms/s / 13.4 ms max) even though SF recorded 120.00 Hz Exact; 60 Hz has 0.06–0.08 ms/present (`queuePresentUs` 3.7–5.0 ms/s) but doubles SF latency (desired→actual 14.5 vs 30.5 ms, ready→actual 14.4 vs 35.8 ms), so 120 Hz still saves ~18 ms end-to-end. Software pays the same `unlockAndPost` queueBuffer path.
- **Limits/pending:** Track 8b below (RP6-validated at `216417`) addresses the Penguin 120 Hz stall; Track 8c's steady-deadline follow-up measured slower in single-ring captures at `216418` and Track 8d restores raw `now+0.5 ms` (RP6-confirmed out-of-box default at `216419`); the paused Track 7 filtering RP6 matrix remains pending.

### 2026-12-27 Track 8b: Android game classification, `VK_GOOGLE_display_timing` future-timestamp presents, CLUT timing cache sync and DisplayRefresh multiple tightening

Branch `feat/ps1-gpu-vulkan`, base `c2f3657ec`, committed `aa9efcc5b`; host-verified and RP6-validated at `versionCode 216417`; Track 8c's steady-deadline follow-up (superseded by Track 8d raw default).
- **Android game declaration (`AndroidManifest.xml`):** public API 26+ `android:appCategory="game"` and `android:isGame="true"` on `<application>` (Game Mode; Qualcomm Penguin `isGameLayer` signalled games).
- **`VK_GOOGLE_display_timing` present path (`vulkan.cpp`, `gpu.cpp`, `PhobosRunner.cpp`):** Android enumerates the device extension, enables it only when advertised alongside `VK_KHR_swapchain`, logs once, and when `displayTimingEnabled && useDisplayTimingTimestamp` chains `VkPresentTimesInfoGOOGLE` on `VkPresentInfoKHR::pNext` with `CLOCK_MONOTONIC` `desiredPresentTime = nowNs + 500000` (+0.5 ms, 16× below 120 Hz VSync) and `presentID = ++presentTimingId`. No function pointers added (`VK_NO_PROTOTYPES` clean); never chained when extension disabled. A/B gates: `PHOBOS_PS1_VK_DISPLAY_TIMING=0|1` and Android `debug.phobos.ps1.vk_display_timing=0|1` (synced to env in `PhobosRunner.cpp`).
- **CLUT timing sync (`vulkan.cpp`, `tests/ps1-gpu/ps1-gpu.cpp`):** textured primitive timing updates CLUT tags/load cycles unconditionally (including degenerate/clipped/zero-size/invalid-drawing-area early-outs matching Software `loadCLUTCache()`), resets tags at `0x103`/reset/`materialiseCachesLocked`/`prepareForSoftware`/`vramHostModified`/`vramHostModifiedRect`/`vulkanNoteHostStateDirty`, and syncs from Software/restore. Extended `testVulkanTexturedTimingCalibration`.
- **DisplayRefresh (`DisplayRefresh.kt`, `DisplayRefreshTest.kt`):** `surfaceFrameRate()` clears the vote only for a clean integer multiple `k >= 2` within `MULTIPLE_TOLERANCE`, not any mode above 1.5× (tested 90 Hz for PAL 50.003429 Hz stays content-rate; 90 Hz for 45 Hz clears).
- **Host/Android verification (2026-12-27, no adb):** `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,319/5,319** (**63/63 goldens byte-exact**), Vulkan **8,004/8,004** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 errors/warnings/sync hazards**, layer insertion confirmed); `ps1-runahead` **238/238** SW & VK 1x/2x/4x (`4,421,117` B exact); `ctest` **13** (12 passed, `sgb-owner-files` skipped); shaders **15/15** valid Vulkan 1.0 (glslang 16.7.0); `VK_NO_PROTOTYPES` clean. Quiet host mixed benchmark: Software **1.41 ms/frame (708.1 FPS)**, Vulkan **0.94 / 1.04 / 1.22 ms/frame (1,066.5 / 965.3 / 817.8 FPS)** at 1x/2x/4x (0 hostSyncs; no regression). Clang 23.1.7 ASan+UBSan (`detect_leaks=0`, `-O1`, `-mllvm -asan-stack=0`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,319 / VK 8,004, `ps1-runahead` SW/VK 238/238 — **0 findings**; temp build removed. Android JVM both flavors: **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. Post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,604,009 B**, SHA-256 `536dcaa231ac68c44bdd590dbeb8a27a2a96670d314060d30a0e34b800e0cb3f`, versionCode `216417`, versionName `2.4.0-706-gaa9efcc5b`, v2-signed (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`), embedded `lib/arm64-v8a/libphobos_android.so` SHA-256 `c231b638debe40556ade0bfb8bc116865ccacbc100afd315cecebd693002d122`, GNU Build ID `ff49152e1043cb6fdbaf0db4ca8b652ac924642b`; compiled manifest `isGame=true`/`appCategory=game`; no Gradle/Kotlin daemon left.
- **RP6 `216417` hardware validation (2026-12-27, HEAD `aa9efcc5b`, RP6 120.00001 Hz panel, Turnip Adreno 740; installed versionCode `216417`, versionName `2.4.0-706-gaa9efcc5b`):** nine MGS `state0` passes (`p1` VK4x Nearest 120 Hz dt=0, `p2` same dt=1, `p3` 60 Hz dt=1, `p4` VK4x Bilinear+Aniso8 120 Hz, `p5` SW 1x Recomp 120 Hz, `p6` SW 1x Interpreter 120 Hz, `p7` SW 1x Interpreter 60 Hz, plus `s1` filtered 60 Hz and `s2` SW Recomp 60 Hz). All passes 30/30 probe edges, `xruns=0`/`cbUnderruns=0`, `swapRebuilds=0`/`hostSyncs=0`/`swFallbacks=0`, zero Vulkan/FATAL/ANR errors, saves byte-identical, all `debug.phobos.*` props cleared, repo clean.
  - **Manifest flags alone did not kill Penguin:** `p1` (`appCategory="game"`/`isGame="true"`, `vk_display_timing=0`) still showed `queuePresentUs` **163,211 µs/s** mean (~2.72 ms/present), `maxQueuePresentUs` **13,026 µs**, `avgRunUs` **8,955 µs**, `avgFrameDelayUs` **3,306 µs**, 5 SF >20 ms gaps, 115/126 clean 16.70 ms deltas.
  - **`VK_GOOGLE_display_timing` killed Penguin 20× on Vulkan:** `p2` dt=1 dropped `queuePresentUs` to **8,177 µs/s** (0.136 ms/present), `maxQueuePresentUs` **224 µs** (58× lower), `avgRunUs` **6,403 µs** (-2.55 ms), `avgFrameDelayUs` **6,326 µs** (+3.02 ms); filtered `p4` `8,316 µs/s` max 216 µs; 60 Hz `p3` `9,342 µs/s`. Software has no `VK_GOOGLE_display_timing` present path.
  - **120 Hz beats 60 Hz in all four modes** (G2G total = median eventAge + input→present + SF ready→actual; separate captures): VK4x Nearest **32.14 vs 40.21 ms**, Filtered 4x **34.97 vs 51.48 ms**, SW Recomp **36.71 vs 70.24 ms**, SW Interp **36.13 vs 90.71 ms**. Zero Interpreter regression (`p6` `avgRunUs` 11,436 µs vs old `m5` 11,496 µs; `avgFrameTime` 11.63 vs 11.52 ms; JIT `enabled=0`).
  - **Raw `now+0.5 ms` timestamp cadence:** at 120 Hz SurfaceFlinger >20 ms actual-present gaps rose to **32** (`p2`) and **56** (`p4`) vs 5/37 before; actual-present deltas mostly alternate **25.1 ms** (3 VSyncs) / **8.4 ms** (1 VSync) while averaging 60 fps. 60 Hz passes were uniform 16.7 ms with 0 gaps; `p3` 60 Hz desired→actual 27.11 ms / ready→actual 23.84 ms, `p2` ready→actual 14.66 ms. Track 8c tried a steady frame deadline; RP6 `216418` showed it was slower and Track 8d restores raw `now+0.5 ms`.

### 2026-12-27 Track 8c: Steady frame-deadline `VK_GOOGLE_display_timing` present target

Branch `feat/ps1-gpu-vulkan`, base `aa9efcc5b`, committed `48935eb61`; host-verified and RP6-validated at `versionCode 216418`; superseded by Track 8d.
- **Deadline hint (`gpu.hpp`, `gpu.cpp`, `ps1.hpp`, `system/system.cpp`, `PhobosRunner.cpp`):** relaxed `GPU::vulkanPresentDeadlineNs` atomic (`0` unpaced, cleared on `GPU::power`) behind `GPU::setVulkanPresentDeadlineNs()` and the PlayStation namespace wrapper. `PhobosRunner.cpp` sets it right before `localRoot->run()` only when `ps1Session && ps1DelayThisFrame` (excludes fast-forward, slow-motion, load boost, reset, pause, warm-up): `frameDeadline` still holds the previous frame deadline, so `nextDeadline = frameDeadline + 1e6/refreshRate`, `remainingNs` = `(nextDeadline > steadyNow) ? nextDeadline - steadyNow : 0` capped at 25 ms, passed as `monotonicNowNs() + remainingNs`; 0 otherwise.
- **Policy (`vulkan.cpp`):** `PHOBOS_PS1_VK_DISPLAY_TIMING`/`debug.phobos.ps1.vk_display_timing` parsed case-insensitively: `0`/`off`/`false` off (no `VkPresentTimesInfoGOOGLE`), `1`/`on`/`true`/default steady deadline (`minFuture = now + 0.5 ms`; `desiredPresentTime = target` when `target > minFuture && target - now <= 25 ms`, else `minFuture`), `2`/`raw` legacy `now + 0.5 ms`. `presentID` is a non-zero `u32` wrapping `UINT32_MAX -> 1`; log adds `mode=steady|raw|off`. Pure `ps1DisplayTimingModeFromEnv()`, `ps1DisplayTimingDesiredPresentTimeNs()`, `ps1NextDisplayTimingPresentId()` tested by 27 new checks in `ps1-gpu` (parsing, modes 0/1/2, in-window/past/near/unpaced/25 ms boundary/far-future deadlines, presentID wraparound).
- **Host/Android verification (2026-12-27, no adb):** `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,346/5,346** (**63/63 goldens byte-exact**), Vulkan **8,031/8,031** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 errors/warnings/sync hazards**, layer insertion confirmed); `ps1-runahead` **238/238** SW & VK 1x/2x/4x (`4,421,117` B exact); `ctest` **13** (12 passed, `sgb-owner-files` skipped); shaders **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u ... | grep -E ' vk[A-Z]'` empty. Quiet host benchmark: Software **1.43 ms/frame (700.0 FPS)**, Vulkan **0.96 / 1.03 / 1.17 ms/frame (1,038.6 / 968.9 / 854.8 FPS)** at 1x/2x/4x (0 hostSyncs). Clang 23.1.7 ASan+UBSan (`detect_leaks=0`, `-O1`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,346 / VK 8,031, `ps1-runahead` SW/VK 1x/2x/4x 238/238 — **0 findings**; temp build removed. Android JVM both flavors: **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. Post-commit `:app:assembleModernRelease --no-daemon` (`48935eb61`): `app-modern-release.apk` **41,603,969 B**, SHA-256 `441b99f22c8307f28046927ff2dd9a47050fcadcdb68837db3f00e9bda11d631`, versionCode `216418`, versionName `2.4.0-707-g48935eb61`, v2-signed, embedded `lib/arm64-v8a/libphobos_android.so` SHA-256 `e015b02e97634ebec243c0c4cb1f5781572e77ef9ba2cf1526750cacb15d1805`, GNU Build ID `56ef903a3c98069fdfa3a207c9ab8e0d1a076cca`; manifest `isGame=true`/`appCategory=0`; no Gradle/Kotlin daemon left.
- **RP6 `216418` hardware A/B (2026-12-27, HEAD `48935eb61`, 120.00001 Hz and 60 Hz modes, Turnip Adreno 740; 10 s paced windows):** raw `now + 0.5 ms` (`c2`) **27.73 ms** G2G (SF ready→actual **10.51 ms**, `queuePresentUs` **8,312.5 µs/s**, max 279 µs mean / 947 µs peak, **26** SF `>20 ms` pairs) was lower than steady `c1` **32.41 ms** (SF ready→actual **14.51 ms**, **41** pairs) on 120 Hz MGS VK4x Nearest; 60 Hz cross-build raw `216417` `p3` **40.21 ms** was lower than steady `c4` **54.38 ms**; filtered steady `c3` 30.62 ms / 56 gaps. These single-ring/cross-build captures carry phase variance, so deltas are directional rather than strictly separated, but the direction is consistent. Zero Interpreter regression (`c5` 35.13 ms G2G, `avgRunUs` 11,425 µs, 59.882 FPS, 0 emulator Over20 ms, 0 audio xruns/underruns). Raw `*_sf_latency.txt` proved `dt_rdy` (Adreno GPU fence completion) alternates ~25–30 ms on heavy 3D frames vs ~3–9 ms on empty odd VBlanks, so unique 30 fps frames scan out at locked `8.35 + 25.06 = 33.41 ms`; the steady deadline measured +4.7 ms @120 Hz / +14.2 ms @60 Hz higher in these single-ring/cross-build captures without reducing cadence gaps or changing GPU-completion asymmetry. Penguin stayed dead (8,312.5 µs/s vs 163,211 µs/s without timing); all 6 passes clean, saves byte-identical, props cleared, device restored.
- **Limits/pending:** steady deadline did not eliminate the SF `>20 ms` alternation and measured slower; Track 8d below restores raw `now + 0.5 ms` as the single clean default (confirmed out-of-box on RP6 `216419`). The paused Track 7 filtering matrix also remains pending.

### 2026-12-27 Track 8d: Restore raw `now + 0.5 ms` `VK_GOOGLE_display_timing` present timestamp

Branch `feat/ps1-gpu-vulkan`, base `48935eb61`, committed `759360597`; RP6-validated out-of-box default at `versionCode 216419`.
- **Removed lookahead plumbing:** deleted `GPU::setVulkanPresentDeadlineNs` / `GPU::vulkanPresentDeadlineNs` from `ares/ps1/gpu/gpu.hpp` and `gpu.cpp`, the PlayStation wrapper from `ares/ps1/ps1.hpp` and `ares/ps1/system/system.cpp`, and the per-frame deadline computation plus `monotonicNowNs()` from `android/app/src/main/cpp/PhobosRunner.cpp` (zero per-frame work on non-PS1 cores).
- **Raw-only policy (`ares/ps1/gpu/vulkan.cpp`, `gpu.hpp`, `PhobosRunner.cpp`):** `ps1DisplayTimingModeFromEnv()` is case-insensitive `0`/`off`/`false` → disabled `0`, all else (unset, `1`/`on`/`true`, unknown) → active `1`; `ps1DisplayTimingDesiredPresentTimeNs(nowNs, enabled)` returns `0` or `nowNs + 500_000`; `ps1NextDisplayTimingPresentId(u32&)` remains non-zero wrapping `u32`. Android `debug.phobos.ps1.vk_display_timing` maps `0`/`off`/`false` → `0`, `1`/`on`/`true` → `1`, unset/other → unset default active. Init log is `VK_GOOGLE_display_timing=enabled|disabled displayTimingTimestamp=active|inactive`; no `mode=steady`. Unit tests updated to 16 checks in `ps1-gpu` (parsing variants, enabled/disabled desired present time, presentID wraparound).
- **Host/Android verification (2026-12-27, no adb):** `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,335/5,335** (**63/63 goldens byte-exact**), Vulkan **8,020/8,020** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 errors/warnings/sync hazards**, layer insertion confirmed); `ps1-runahead` **238/238** SW & VK 1x/2x/4x (`4,421,117` B exact); `ctest` **13** (12 passed, `sgb-owner-files` skipped); shaders **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u build/linux-x64/ps1-gpu | grep -E ' vk[A-Z]'` empty. Quiet host benchmark: Software **1.41 ms/frame (709.1 FPS)**, Vulkan **0.91 / 0.98 / 1.17 ms/frame (1,093.7 / 1,016.4 / 853.4 FPS)** at 1x/2x/4x (0 hostSyncs). Clang 23.1.7 ASan+UBSan (`detect_leaks=0`, `-O1`): `ps1-recompiler` 163/163, `ps1-controller` 111/111, `ps1-gpu` SW 5,335 / VK 8,020, `ps1-runahead` SW/VK 1x/2x/4x 238/238 — **0 findings**; temp build removed. Android JVM both flavors: **118 suites / 900 tests / 0 failures / 0 errors / 0 skipped** each. Local commit `7593605975351881607b66423080fc759b296278` (no push); post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,604,465 B**, SHA-256 `443ff0bcd7b17875e6436d06a727fec75e12d8c34be3194b8eb29f0fa12c32fe`, versionCode `216419`, versionName `2.4.0-708-g759360597`, v2-signed, embedded `lib/arm64-v8a/libphobos_android.so` **21,811,440 B**, SHA-256 `9cfe5bac5e34fc3daa6c58bdd5e8778f8fbc954a8af5f53c8d22b5aec06215de`, GNU Build ID `95063d30f036242c04f8186a18e754cd9269fe0f`; manifest `isGame=true`/`appCategory=0`; no Gradle/Kotlin daemon left.
- **RP6 `216419` out-of-box default confirmation (2026-12-27, HEAD `759360597`, 120.00001 Hz mode, Turnip Adreno 740; installed versionCode `216419`, versionName `2.4.0-708-g759360597`):** three MGS `state0` 10 s paced passes with `debug.phobos.ps1.vk_display_timing` never set (`timing_prop_unset=true`, 0 prop log lines): `d1` VK 4x Nearest 120 Hz, `d2` VK 4x Bilinear + Aniso 8x 120 Hz, `d3` SW 1x CPU Interpreter 120 Hz. `d1`/`d2` logged `VK_GOOGLE_display_timing=enabled displayTimingTimestamp=active` with no `mode=` suffix; Penguin stayed dead (`swapRebuilds=0`/`hostSyncs=0`/`swFallbacks=0`, `presentSubmits=60/s`). `d1`: `queuePresentUs` **8,733.42 µs/s** (max `1,987 µs`), `avgRunUs` **6,413.8 µs** / `avgFrameDelayUs` **6,338.5 µs**, **59.9 FPS** / **0** Over20 ms, SF ready→actual **11.33 ms**, G2G **28.89 ms** (press 28.91 ms). `d2`: `queuePresentUs` mean **9,823.58 µs/s** (median 8,403.5; one 5,659 µs outlier), `avgRunUs` **6,443.4 µs** / `avgFrameDelayUs` **6,303.3 µs**, **59.9 FPS** / **0** Over20 ms, SF ready→actual **12.80 ms**, G2G **30.05 ms** (press 30.88 ms). `d3`: JIT `enabled=0`, `avgRunUs` **11,608.1 µs** / `avgFrameDelayUs` **2,646.3 µs**, **59.873 FPS** / **10.855 ms** avg / **0** Over20 ms, SF ready→actual **14.41 ms**, G2G **33.65 ms** (press 33.22 ms) — zero Interpreter regression vs `216418 c5` (`avgRunUs` 11,425 µs, 11.098 ms, 59.882 FPS). All 3 passes: 30/30 probe edges, 0 audio xruns/underruns, 0 error/Vulkan/device-lost lines, saves/states 100% byte-identical (17/3/5/4 files), all `debug.phobos.*` props cleared, device restored awake/unlocked on Argosy at 120 Hz, repo clean.

### 2026-12-27 Global Low-Latency Phase 1: global high-refresh setting, PSP `VK_GOOGLE_display_timing` and cross-core adaptive pre-run delay

Branch `feat/global-low-latency-present`, base `99c8e8b00`, committed `2b18540a1`; RP6-validated
at `versionCode 216421`.
- **Global high-refresh setting (`SettingsStore.kt`, `MainViewModel.kt`, `VideoSettingsScreen.kt`, `EmulatorScreen.kt`, `PhobosRunner.cpp`):** persistent `lowLatencyHighRefresh` defaults on and appears as Settings → Video **Low-Latency High Refresh** (subtitle explains clean multiple 120 Hz for 60 Hz cuts compositor latency; off downshifts to 60 Hz for battery; PAL 50 Hz and other non-multiples use their closest rate). `EmulatorScreen` applies it to every core while `debug.phobos.display.prefer_high_refresh=0|1` stays the authoritative override; `surfaceFrameRateHz` starts at `0.0` for the high-refresh path so no spurious initial 60 Hz `Surface.setFrameRate` vote is emitted before the effect reads the live hint. `PhobosRunner.cpp` removed the native `ANativeWindow_setFrameRate` hint entirely so Kotlin's `DisplayRefresh.applySurfaceFrameRate` owns the exact vote or clear for all cores, never conflicting with a 120 Hz `preferredDisplayModeId`. `DisplayRefreshTest` adds clean-multiple 120 Hz vs PAL 50 Hz, Neo Geo 59.19 Hz (1.36% from 2x, outside the 0.5% tolerance) and WonderSwan 75 Hz (25% off) safety assertions; `LowLatencyHighRefreshSettingsTest` covers default, persistence and independence.
- **PSP Vulkan `VK_GOOGLE_display_timing` (`ares/psp/ge/gpu/vulkan.cpp`, `gpu.hpp`, `gpu.cpp`, `PhobosRunner.cpp`, `tests/psp/gpu.cpp`):** extension enabled only when advertised beside `VK_KHR_swapchain`; pure helpers mirror PS1's case-insensitive `PHOBOS_PSP_VK_DISPLAY_TIMING` policy (`0`/`off`/`false` disabled, else active default), `CLOCK_MONOTONIC now + 500'000` ns desired present time, and non-zero wrapping `u32` `presentID`. `VkPresentTimesInfoGOOGLE` is chained on `VkPresentInfoKHR::pNext` only when `displayTimingEnabled && displayTimingActive`; once-at-init log is `PSP Vulkan: VK_GOOGLE_display_timing=enabled|disabled displayTimingTimestamp=active|inactive`. Android `debug.phobos.psp.vk_display_timing` maps to the env; `debug.phobos.psp.vk_stats` (or `PHOBOS_GPU_STATS`) enables per-second `PSP VK stats:` with `queueSubmitUs`, `queuePresentUs`, max values and recording/submitting/waiting deltas. No new Vulkan function pointers (`VK_NO_PROTOTYPES` clean), no desktop/Software PSP changes.
- **Adaptive pre-run frame delay (`PhobosRunner.cpp`):** generalized PS1's algorithm (margin floor/ceiling 1.5/4.5 ms, immediate rise on run-cost spikes, 0.05 decay, overrun backoff to 0 + re-warm, 3-frame warm-up) to all paced cores. `debug.phobos.frame_delay=0|1` (default `1`) A/Bs it; `debug.phobos.loop_stats=1` (default off, zero off-path accumulation) logs `Loop Stats: core=%s avgFrameDelayUs=... avgRunUs=... marginUs=...` per second while `PS1 Loop Stats:` keeps its exact format. **N64 decision:** pre-run delay is skipped and reset while `n64AsyncRdp` is active (pre-run sleep would delay RDP command submission on heavy 4x scenes) and while `busyWaitPacing` is active (that opt-in mode keeps the core busy at frame end via `waitUntil(frameDeadline, spinWait)` WFE/spin, which stays unchanged); default N64 settings (`asyncRDP=off`, `busyWaitPacing=off`) use the generalized delay. Pause/unpause, soft reset, fast-forward, slow motion, load boost, Run-Ahead and first delayed frame all reset `delayWarmFrames`/estimator and set `haveLastFrameStart=false` across the phase transition so no synthetic `Over20ms` spike is counted.
- **Host/Android verification (2026-12-27, no adb):** desktop build + `ctest` **13** (12 passed, `sgb-owner-files` skipped); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` Software **5,335/5,335** (**63/63 goldens byte-exact**), Vulkan **8,020/8,020** on default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (**0 validation errors/warnings/hazards**, loader insertion confirmed); `ps1-runahead` **238/238** SW & VK 1x/2x/4x (`4,421,117` B exact); `.github/scripts/check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); `nm -u build/linux-x64/ps1-gpu | grep -E ' vk[A-Z]'` empty. PSP host tests: full release-mode `tests/psp/run-tests.sh` **687 groups, 0 failures**; GPU group under GCC ASan+UBSan **102 groups, 0 failures**; Clang ASan+UBSan display-timing policy pass. Limits: full debug-sanitizer PSP run hits a pre-existing unrelated ASan heap-buffer-overflow at `tests/psp/states.cpp:95` (`nall::serializer::integer`), and a PSP Vulkan Khronos VVL run reports pre-existing PSP backend validation diagnostics and aborts before completion; neither is in modified code. Android JVM both flavors (`--continue --no-daemon`): **119 suites / 905 tests / 0 failures / 0 errors / 0 skipped** each. Local commit `2b18540a1a5176df472cedf333591781f2eccd3a` (no push); post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,608,441 B**, SHA-256 `e63a10795bbcfca1d4ecfb7fff45639f7635d88ae21b2dc35f1d2fb3c117daea`, versionCode `216421`, versionName `2.4.0-710-g2b18540a1`, v2-signed (cert SHA-256 `99ceec16f275ccdd7c37f3b9bd0dc3ca95f5f34be51d6b40159deda7df23343d`), embedded `lib/arm64-v8a/libphobos_android.so` **21,814,464 B**, SHA-256 `7e9299ae5c45aa2723a77d8f4685b24cb32c155c21ea67ff235801f63f00e17f`, GNU Build ID `8541c0ca370d53106e5e907fa41e44d168f9d9d6`; manifest `isGame=true`/`appCategory=0`; no Gradle/Kotlin daemon left.
- **RP6 `216421` multi-core A/B validation (2026-12-27, HEAD `2b18540a1`, 120.00001 Hz default panel, Turnip Adreno 740; 9 timed passes + read-only Settings → System → Video UI check):** post-commit APK `versionCode=216421` / `versionName=2.4.0-710-g2b18540a1`, **41,608,441 B**, SHA-256 `e63a10795bbcfca1d4ecfb7fff45639f7635d88ae21b2dc35f1d2fb3c117daea`, v2-signed, `isGame=true`/`appCategory=0`, embedded lib GNU Build ID `8541c0ca370d53106e5e907fa41e44d168f9d9d6`; in-place `adb install -r` (no uninstall/data clear). All 120 Hz passes left `debug.phobos.display.prefer_high_refresh` unset for the default clean-multiple 120 Hz mode; 60 Hz baselines set it to `0`.
  - **PS1 VK 4x Nearest (MGS `state0`, 120 Hz default):** G2G **28.19 ms** (press **28.31 ms**), `queuePresentUs` **8,350 µs/s**, `avgFrameDelayUs` **6,486 µs**, **59.9 FPS**, **0** emu Over20ms, **0/0** audio xruns/underruns, SF ready→actual **11.05 ms**.
  - **PS1 SW 1x CPU Interpreter (MGS `state0`, `recompiler=off`, 120 Hz default):** G2G **34.80 ms** (press **35.12 ms**), **59.882 FPS**, **0** emu Over20ms, **0/0** audio, JIT `enabled=0` — zero Interpreter regression.
  - **PSP Vulkan (Chili Con Carnage `state0`):** `VK_GOOGLE_display_timing` cut `queuePresentUs` ~7× (**241,210 → 34,711 µs/s**, max-single mean **10,072 → 3,510 µs**), activated `avgFrameDelayUs` **6,567 µs**, cut SF ready→actual **28.41 → 9.23 ms** (−19.18 ms vs 60 Hz baseline), **60.0 FPS**, **0** emu Over20ms (vs 2 dt0 / 1 60 Hz).
  - **N64 parallel-RDP 2x (Conker's Bad Fur Day `state0`):** **59.873 FPS** identical, **0/0** audio, LongestFrame **23.0 → 19.7 ms**, emu Over20ms **1 → 0**, SF ready→actual **62.96 → 14.41 ms** (−48.55 ms vs 60 Hz baseline); adaptive sleeper safely stayed at `avgFrameDelayUs=0` on the 11.73 ms N64 frame with zero FPS regression.
  - **Game Boy / 2D (Link's Awakening `state0`):** **59.8 FPS** identical, **0** emu Over20ms, **0/0** audio, `avgFrameDelayUs` **9,948 µs** active, SF ready→actual **39.79 → 14.42 ms** (−25.37 ms SF + 9.95 ms pre-run delay).
  - **Settings → System → Video UI check (read-only):** **Low-Latency High Refresh** visible and `checked="true"` by default; no toggle or setting change performed.
  - **Integrity/cleanup:** full recursive save/state integrity **182 states across 21 system dirs + 365 saves across 29 system dirs 100% byte-identical**; all `debug.phobos.*` props cleared; RP6 left awake/unlocked on Argosy; repo clean.

### 2026-12-28 Milestone A polish, PS1 filtered-shader micro-optimizations and Mario Tennis 4× RP6 profiling

Branch `feat/global-low-latency-present`, base `78831fbc2`, committed `d45559d71`; RP6-validated at `versionCode 216423`.
- **RP6 `216421` Mario Tennis 4× (`2560×960`) profiling (2026-12-28, Turnip Adreno 740, 120.00001 Hz):** profiled on the owner's `Mario Tennis (USA).zip.state.auto` cinematic intro with `debug.phobos.frame_delay=1` and `debug.phobos.loop_stats=1`; `asyncRDP` was enabled, so `avgFrameDelayUs=0` throughout (ruling out `2b18540a1` as a cause of replay drops). Heavy cinematic seconds held 59.9 FPS at `run=10.68–12.99 ms` with **`readWait=6.40–7.52 ms`**, **`barrier=0.50/0.00/1.69–3.03 ms`** (~6 ms per `hostRdramAccessBarrier` `drainRdp()` hit every 2 frames), `copy=0.69–0.77 ms`, `rdp1x=3.8p/555–867t/110–134k px`, `rdp4x=1.3p/426–738t/1.05–1.42M px`, and `VK_EXT_external_memory_host` fallback; heavier close-up replay frames in the owner's `2560×960` capture pushed GPU utilization to 81% @ 615–680 MHz and dropped to 30.7 FPS / 47.3 ms (`CPU 24%`). All 41 N64 state files restored 100% byte-identical (`state.auto` + `.thumb` restored from backup), saves untouched, all `debug.phobos.*` props cleared, RP6 left on Argosy. `parallel-rdp` left untouched for a dedicated design pass.
- **Fixes & micro-optimizations:** (1) `PhobosRunner.cpp` PS1 live-switch + Run-Ahead fixes (`std::atomic<s32> ps1RunAheadCoreApplied`, Software→Vulkan `WindowOwner` guard when RA>0, Vulkan→RA pending-suspend guard, `applyPendingPs1RunAhead()` ordered after graphics apply and wired into `frameAdvance()`, adaptive frame-delay reset on RA transition frames); (2) `GPU::setTextureFiltering` / `PlayStation::setTextureFiltering -> bool` + `ps1FilterAllocFailed` storm guard with `-1` applied sentinels so filtered-target allocation failure forces re-sync on the next choice (including Nearest) without per-frame spam; (3) `EmulatorScreen.kt` unconditional `0.0` initial `surfaceFrameRateHz` (eliminating spurious 60 Hz vote on PAL/WonderSwan when toggle is off) and `DisplayRefresh.kt` clearing stale `preferredDisplayModeId` on null or out-of-range selection (`shouldClearPreferredDisplayMode`); (4) actual panel refresh rate (`120Hz`/`60Hz` via `DisplayRefresh.currentRefreshRate`) appended to the Performance HUD `SYS` row (`hudDisplayRefreshRate`, `HudRefreshRateTest`); (5) mathematically equivalent `ares/ps1/gpu/shaders/draw_filtered.frag` micro-optimizations (`tr <= 1.0` early-out skipping eigen math on magnified pixels, unrolled 4-tap `sampleBilinear`, hoisted `TexParams`; `shaders.hpp` regenerated and validated 15/15 Vulkan 1.0).
- **Host & APK verification (2026-12-28):** `cmake --build build/linux-x64 -j4` + `ctest` **12 passed, 0 failed, 1 skipped** (`sgb-owner-files`); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-gpu` SW **5,335/5,335** (**63/63 goldens**), VK **8,020/8,020** across default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL (`VK_LAYER_KHRONOS_validation` + `VK_LAYER_VALIDATE_SYNC=1`, 8 confirmed layer insertions, **0 findings**); `ps1-runahead` **238/238** SW & VK (`4,421,117` B); `.github/scripts/check-ps1-shaders.sh` **15/15** valid Vulkan 1.0 (glslang 16.7.0); Android JVM both flavors (`--continue --no-daemon`): **120 suites / 910 tests / 0 failures / 0 errors / 0 skipped** each (including new `DisplayRefreshTest.nullSelectionClearsPriorPreferredDisplayMode` and `HudRefreshRateTest`); local commit `d45559d710fbf9088e6a8a1388732363d698bef7` (no push); post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,611,373 B**, SHA-256 `7dac962eb36f2245bcfd0cf14e24a936bf39d9719ff24d6c18c6eb094f3baf91`, `versionCode=216423`, `versionName=2.4.0-712-gd45559d71`, embedded `lib/arm64-v8a/libphobos_android.so` **21,818,288 B**, SHA-256 `f18910f95bb917b151de0cd75c3de57ade879647a273cc686812bfbac0466298`, GNU Build ID `34456cad727b2c2ed8fdd8e86c64e2fd9e9561a0`; no Gradle daemon left.
- **RP6 `216423` Ape Escape cold-boot smoke validation (2026-12-28, in-place `adb install -r`, 3 passes; Sony boot screen, not an in-game 3D shader speedup claim):**
  - **Pass 1 (VK 4× Bilinear + Aniso 16×, 120 Hz default):** `mActiveModeId=2` (`120.00001 Hz`), screenshot visually confirmed **`SYS PS1 2560×448 120Hz`**, **59.9–60.0 FPS**, **0** steady `Over20ms`, `queuePresentUs` **7,489–9,984 µs/s** (max `219–243 µs`), `avgFrameDelayUs` **6,669–8,454 µs**, `swFallbacks=0`, `swapRebuilds=0`.
  - **Pass 2 (`debug.phobos.display.prefer_high_refresh=0`, 60 Hz):** `PhobosDisplay: preferredDisplayModeId=1 (60.000003814697266 Hz)`, `mActiveModeId=1` (`60.000004 Hz`), screenshot visually confirmed **`SYS PS1 2560×448 60Hz`**, **59.9–60.0 FPS**, **0** steady `Over20ms`.
  - **Pass 3 (Vulkan 4× Bilinear + Aniso 16× setting persisted + `debug.phobos.ps1.runahead=1`):** clean Software suspension (`runAheadFrames=60`), **60.0 FPS**, **0** steady `Over20ms`, `avgSerializeUs` **301–374 µs** / `avgUnserializeUs` **271–351 µs**, `swFallbacks=0`, zero crashes/ANRs/surface-owner errors.
  - **Integrity/cleanup:** `Ape Escape.chd.state.auto` (+ `.thumb`) restored; all **17** PS1 state files + **3** PS1 save files **100% byte-identical**; all `debug.phobos.*` props cleared; RP6 awake/unlocked on Argosy.

### 2026-12-28 Global Low-Latency Phase 2: shared Android Vulkan blit presenter (`VK_GOOGLE_display_timing`)

Branch `feat/global-low-latency-present`, base `2327fb472`, committed `f04b48db4`; RP6-validated at `versionCode 216425`.
- **Shared Android host presenter (`PhobosVulkanPresenter.hpp/.cpp`, `PhobosVulkanPresenterPolicy.hpp`, `PhobosHost.hpp`, `PhobosHostAndroid.cpp`, `PhobosRunner.cpp`, `desktop/PhobosHostDesktop.cpp`):** replaces `ANativeWindow_lock` / `unlockAndPost` for all 33 non-Vulkan-presenting cores (2D systems, N64 CPU/parallel-RDP readback scanout, PS1 Software, PSP Software) with a shared Vulkan blit presenter using `VK_NO_PROTOTYPES` runtime-resolved symbols (zero direct `vk*` imports). Keeps CPU-owned frame writes into a triple-buffered host-visible staging ring (`HostMaxFramesInFlight=3`, non-coherent flush aligned to `nonCoherentAtomSize`, automatic shrink heuristic), uploads into per-slot `VK_FORMAT_R8G8B8A8_UNORM` optimal images (so no in-flight submission's upload image is reused), and `vkCmdBlitImage` scales to a `MAILBOX`-preferred (`FIFO` fallback) swapchain with `preTransform=IDENTITY`, `HostSuboptimalPolicy` transform-only latch, and `VK_GOOGLE_display_timing` (`CLOCK_MONOTONIC now + 500'000` ns, non-zero wrapping `presentID`) when advertised.
- **Safety, ownership & controls:** `WindowOwner::HostVulkan` and `releasePresenterSurface()` release the swapchain and `VkSurfaceKHR` synchronously before `ANativeWindow_release`, `unloadSystem()`, or PS1/PSP Vulkan handoff; leaf `hostVkMutex` (`windowMutex` → `hostVkMutex`) serializes `loadVulkan()` dynamic Turnip/system driver switches against surface callbacks; `onWindowResized()` resets suboptimal state and marks stale swapchains dirty on same-window `surfaceChanged` resizes; pending `acquireSem` slots are recreated on surface teardown to preserve unsignaled semaphore invariants; any setup/present failure automatically falls back to `ANativeWindow_lock` for that window. Runtime A/B switches (read on surface attach/handoff): `debug.phobos.host_vk_present=0|1` (default `1`), `debug.phobos.host_vk_display_timing=0|1` (default `1`), `debug.phobos.host_vk_stats=1` (per-second `Host VK stats:`). Desktop keeps a no-op `releasePresenterSurface()`.
- **Host & APK verification (2026-12-28):** `cmake --build build/linux-x64 -j4` + `ctest --test-dir build/linux-x64 --output-on-failure` **14 tests (13 passed, 1 skipped `sgb-owner-files`, 0 failed)**; `host-vk-presenter` **144/144 checks** (ASan+UBSan); `ps1-recompiler` **163/163**; `ps1-controller` **111/111**; `ps1-runahead` **238/238** SW & VK; `ps1-gpu` SW **5,335/5,335**; Android JVM both flavors (`--no-daemon`) **910/910 tests each**; local commit `f04b48db460efa96a53ff7a39d89fc79e6c2065c` (no push); post-commit `:app:assembleModernRelease --no-daemon`: `app-modern-release.apk` **41,622,137 B**, SHA-256 `46961c0637e74f9c77d321b505683e9db491a52e10b2876731c0a6973679b472`, `versionCode=216425`, `versionName=2.4.0-714-gf04b48db4`, embedded `lib/arm64-v8a/libphobos_android.so` **21,841,312 B**, SHA-256 `6f7f01fc6efcaf22e399332c2c791fb6e5209c00ea92c200dd016fba30779b29`, GNU Build ID `78ee3239ec08dc206b00961a0ab6be3cd63f23f7`; `nm -u` on `PhobosVulkanPresenter.cpp.o` confirms **zero direct `vk*` symbols**; `git diff --check` clean; no Gradle daemon left.
- **RP6 `216425` multi-core smoke & A/B validation (2026-12-28, in-place `adb install -r`, 120.00001 Hz panel, Turnip Adreno 740, cold-boot intro scenes — not heavy in-game 3D benchmarks):** zero errors/crashes/device-lost/BufferQueue conflicts, zero SF `droppedFrames`/`lateAcquireFrames`/`badDesiredPresentFrames`, zero audio `xruns`, and upright visual parity verified across all 7 captures plus a steady non-flash PSP recapture.
  - **GB *Link's Awakening* (`host_vk_present=0` vs default):** both **59.8 FPS** / **0** steady `Over20ms`, `present2present` **16.06 ms**, `latch2present` **9.92 → 9.83 ms**, `desired2present` **13.32 → 13.75 ms**, `acquire2present` **13.21 → 13.76 ms**, `post2present` **13.21 → 14.03 ms** (single-run phase variance <1 ms on an 8.33 ms 120 Hz panel); GPU 0% → 1%. `Host VK stats` (n=15 steady 60-present s): `uploadUs` **823–1,317**, `submitUs` **2,715–3,280**, `queuePresentUs` **9,296–13,874 µs/s** (max `270–3,926 µs`), `acquireUs` **1,030–1,310**, `swapRebuilds=0` after initial `1440×1080` → `1200×1080` resize. Notable cold-init cost: one-time `cbUnderruns+16` during lazy Vulkan init, then `+0` steady.
  - **N64 *Conker's Bad Fur Day* 4× (`2560×960`, `host_vk_present=0` vs default):** both **59.9 FPS** / `Over20ms=1`, `acquire2present` **13.91 → 13.07 ms**, `desired2present` **13.98 → 13.47 ms**, `post2present` **13.91 → 13.60 ms**, `present` **1.91 → 2.62 ms**, `copy` **0.81 → 0.84 ms**, GPU 22% → 25%, RAM 2,266 → 2,281 MB; startup `cbUnderruns` **128** vs **127** (identical boot stall). `Host VK stats` (n=12): `uploadUs` **1,003–1,137**, `submitUs` **2,082–2,836**, `queuePresentUs` **11,433–15,049 µs/s** (max `305–2,102 µs`), `acquireUs` **1,749–2,017**, `swapRebuilds=0`.
  - **PS1 *Ape Escape* Software (`HostVulkan`) vs Vulkan (`CoreVulkan`):** Software (`HostVulkan`) **59.9–60.0 FPS** / **0** steady `Over20ms`, `acquire2present` **13.39 ms**, `post2present` **13.66 ms**, `Host VK stats` (n=14): `uploadUs` **1,033–1,665**, `submitUs` **2,488–4,073**, `queuePresentUs` **7,644–14,960 µs/s** (max `215–420 µs`), `acquireUs` **1,212–2,376**, `swapRebuilds=0`. Vulkan (`CoreVulkan`) attached **0** `HostVulkan` lines, **59.9–60.0 FPS** / **0** steady `Over20ms`, `acquire2present` **13.06 ms**, `post2present` **14.23 ms**.
  - **PSP *Chili Con Carnage* Vulkan smoke:** **0** `HostVulkan` lines, `PSP Vulkan: VK_GOOGLE_display_timing=enabled displayTimingTimestamp=active`, **60.0 FPS** steady non-flash intro, `PSP VK stats` (n=12): `submits=90`, `queueSubmitUs` **4,014–4,709**, `queuePresentUs` **11,323–15,574 µs/s** (max `316–3,118 µs`).
  - **Follow-up note:** on 120 Hz where Phase 1 already cleared `Surface.setFrameRate`, `ANativeWindow_lock` avoids `libpenguin_impl`, so single-run cold-boot SF deltas are small (<1 ms in both directions); interleaved heavy in-game benchmarks (plus optional lazy-init pre-warm to remove GB's one-time `cbUnderruns+16`) can evaluate default-on vs opt-in if needed.
  - **Integrity/cleanup:** all 4 `state.auto` (+ `.thumb`) backups restored; all **452** State/Save files across `Game Boy`, `Nintendo 64`, `PlayStation`, and `PlayStation Portable` **100% byte-identical**; all `debug.phobos.*` props cleared; RP6 awake/unlocked on Argosy.

### 2026-12-28 N64 4x optimization pass: coalesced upscaled RDRAM, `depth_blend` specialization, rasterizer/shading fast paths and GPU-busy hazard ring (`ee332a831`, base `240b12c12`)

Branch `feat/global-low-latency-present`, base `240b12c12`, committed `ee332a831` (`perf(n64): coalesce upscaled RDRAM, optimize depth_blend/rasterizer, retire busy ring`; pass scope 18 modified (15 code + 3 docs) + 5 new files; `AGENTS.md` orchestrator rules committed separately at `801d61c7f`); RP6-validated pre-commit at `versionCode 216426` (pre-commit Modern Release APK `41,763,061` B, SHA-256 `0a0d968652c2c48f99668abc486d73b6e76414bc305a1c9c86a1533f59edc8d4`, `versionName 2.4.0-715-g240b12c12`) and post-commit at `versionCode 216428`. Code tree clean after commit `ee332a831`.
- **Changed files:** modified `CMakeLists.txt`, `ares/n64/vulkan/vulkan.hpp`, `ares/n64/vulkan/vulkan.cpp`, `ares/n64/vulkan/parallel-rdp/parallel-rdp/rdp_device.cpp`, `rdp_renderer.cpp`, `rdp_renderer.hpp`, `shaders/depth_blend.comp`, `shaders/extract_vram.comp`, `shaders/interpolation.h`, `shaders/memory_interfacing.h`, `shaders/rasterizer.comp`, `shaders/rasterizer_native.hpp`, `shaders/shading.h`, `shaders/update_upscaled_domain_pre.comp`, `shaders/update_upscaled_domain_resolve.comp`; new `ares/n64/vulkan/parallel-rdp/parallel-rdp/phobos_gpu_busy.hpp` (self-contained hazard ring), generated `shaders/depth_blend_native.hpp` and `shaders/upscaled_domain_native.hpp`, `tests/n64-gpu-busy/n64-gpu-busy.cpp` (ASan+UBSan host test), and `tools/parallel-rdp/build_native_shaders.py` (deterministic generator).
- **Rendering changes:** coalesced 32-bit-word-interleaved upscaled RDRAM layout across `memory_interfacing.h`, `extract_vram.comp`, `update_upscaled_domain_pre.comp` and `update_upscaled_domain_resolve.comp` (also fixes `copy_rdram_8` sample indexing in resolve); `depth_blend` lazy color/depth loads plus `DEPTH_BLEND_NO_DEPTH_ACCESS` specialization constant (`16u`, when `!ubershader && fb.addr != fb.depth_addr` and no blend state uses depth test/update); `rasterizer.comp` shared-memory deduplication (`s_dedup[32]`) for `TRIANGLE_SETUP_DISABLE_UPSCALING_BIT` blocks plus field-scoped loads and `uses_shade_rgb`/`need_st` fast paths in `shading.h`/`interpolation.h`; native shader bank loaded in `rdp_device.cpp` for non-ubershader non-debug variants.
- **GPU-busy hazard ring (`phobos_gpu_busy.hpp`):** drops `WriteHidden`/`ReadHidden` tracking because `ebusRead`/`ebusWrite` in `io.ebusTestMode` touch hidden RDRAM and each hidden index `h` maps to RDRAM `[2h, 2h+2)`, already covered by the `WriteRdram`/`ReadRdram` 16-byte line marks; `hostRdramAccessBarrier` now runs `retireCompletedBusyBanksLocked()` under `mutex` before draining.
- **Host & Android verification (already passed on this tree):** `python3 -B tools/parallel-rdp/build_native_shaders.py --check` (all 3 headers match byte-for-byte); `python3 -B tools/parallel-rdp/patch_rasterizer.py --check && python3 -B tools/parallel-rdp/check_rasterizer.py` (**PASS 24/24**, vulkan1.1/1.3, 7/7); `cmake --build build/linux-x64 -j4 && ctest --test-dir build/linux-x64 --output-on-failure` (**15 tests: 14 passed** incl. `n64-gpu-busy`, **1 skipped** `sgb-owner-files`, 0 failed); Android JVM `:app:testLegacyDebugUnitTest` **910/910** and `:app:testModernDebugUnitTest` **910/910** (0 failed/errors/skipped); pre-commit Modern Release `app-modern-release.apk` **41,763,061 B**, SHA-256 `0a0d968652c2c48f99668abc486d73b6e76414bc305a1c9c86a1533f59edc8d4`, `versionCode=216426`, `versionName=2.4.0-715-g240b12c12`.
- **Post-commit build & RP6 confirmation (2026-12-28):** `:app:assembleModernRelease --no-daemon` (JDK 17) built `app-modern-release.apk` **41,763,057 B**, SHA-256 `ab662b89abfcfb84e3db5972aed2157369e1d103fbce364d4746197444fcf342`, `versionCode=216428`, `versionName=2.4.0-717-gee332a831`; embedded `lib/arm64-v8a/libphobos_android.so` **22,268,832 B**, SHA-256 `eb23ef96b885d46c8b52f4bb03f50ef9c0bf202f52bb71a0b249981a42e06275`, GNU Build ID `604010c9b84141dc69c22248887bb3a439b4306a`; no Gradle/Kotlin daemon left. In-place `adb install -r` on RP6 confirmed installed `versionCode=216428` / `versionName=2.4.0-717-gee332a831` and APK SHA-256; `debug.phobos.display.prefer_high_refresh=1` temporarily with matched 4x settings (startup log confirmed 4x, Disable VI 0, Weave 0, Supersample 0, Async RDP ON, Faster CPU sync ON, Skip cache timing ON, RSP task mode ON, fastest-CPU-core pin ON). `post_ee332` confirmation matches `ab_opt*`: MT `state0` **59.9 FPS** / `run` 9.84 ms / `readWait` 10.47 ms / `copy` 0.87 ms / `barSum` 1.09 ms (1/17 non-zero) / `over20` 0.2 / busy 75.9%; MT `state3` **59.9 FPS** / `run` 9.19 ms / `readWait` 7.82 ms / `copy` 1.05 ms / `barSum` 0.00 ms (0/18) / `over20` 0.0 / busy 70.0%; Conker **57.7 FPS** / `over20` 12.7 / `run` 13.04 ms / `readWait` 6.73 ms / `copy` 0.72 ms / `barSum` 15.50 ms (17/17) / busy 70.8%; 28 s intro **55.7 FPS** / `barSum` 0.00 ms (0/28) / `over20` 0.2 / `run` 10.52 ms (drop-first-sample 27 s: 57.7 FPS / `run` 9.90 ms / `readWait` 6.30 ms / `copy` 0.81 ms) / `readWait` 6.08 ms / `copy` 0.78 ms / busy 40.6%.
- **RP6 interleaved A/B (clean rerun, `versionCode 216426`, branch `feat/global-low-latency-present`, base `240b12c12` built with `-Pphobos.ffmpeg=OFF` SHA-256 `8fb8af41e4f934d04963ac0795a128f565be3877da41685a620690e530dfa7ca` vs opt SHA-256 `0a0d968652c2c48f99668abc486d73b6e76414bc305a1c9c86a1533f59edc8d4`; matched 4x, Disable VI 0, Weave 0, Supersample 0, Async RDP ON, Faster CPU sync ON, Skip cache timing ON, RSP task mode ON, fastest-CPU-core pin ON, 120 Hz via `debug.phobos.display.prefer_high_refresh=1`, AC powered; `base1`→`opt1`→`base2`→`opt2`, 3 s settle + 15 s windows; duplicate session cancelled before the clean rerun; `barSum` is a **window sum of per-second barrier totals**, not a per-second mean):**
  - **Mario Tennis `state0` (interleaved ×2):** base vs opt FPS 59.8/59.9 → 59.9/59.9; `run` 10.49/10.50 → 9.74/9.95 ms; `readWait` 10.22/10.31 → 10.53/10.53 ms; `copy` 0.89/0.89 → 0.85/0.86 ms; `barSum` 1.15/1.35 → 1.10/1.18 ms; `over20` 0.1/0.0 → 0.2/0.2; kgsl busy 77.1/77.1 → 76.2/77.1%.
  - **Mario Tennis `state3` (interleaved ×2):** FPS 59.8/59.8 → 59.9/59.9; `run` 9.78/9.76 → 9.17/9.15 ms; `readWait` 8.04/7.96 → 7.81/7.74 ms; `copy` 1.09/1.06 → 1.02/1.02 ms; `barSum` 4.42/4.90 (3/17 [`base1`] and 3/18 [`base2`] non-zero) → 0.00/0.00; `over20` 0.5/0.4 → 0.0/0.0; kgsl busy 73.8/73.2 → 69.4/69.4%.
  - **Conker (interleaved ×2):** FPS **45.6/46.2 → 57.7/57.4** (~45.9→57.6); `over20` **33.1/32.4 → 11.8/12.9** (~32.8→12.4); `run` **21.96/21.47 → 13.05/13.27 ms** (~21.7→13.2); `barSum` **161.06/159.54 → 15.61/16.60 ms** (~160→16); `readWait` 4.40/4.60 → 6.72/7.12 ms while total barrier+`readWait` drops sharply (≈12.2→6.7 ms); `copy` 1.05/1.02 → 0.71/0.73 ms; kgsl avg/max 401/417 → 573/551 MHz, busy 72.8/71.7 → 71.0/74.0%.
  - **Star Wars: Rogue Squadron (single pair, directional only):** 47.0 → 50.3 FPS; `over20` 17.9 → 18.9; `run` 19.35 → 18.23 ms; `readWait` 10.09 → 9.25 ms; `copy` 0.85 → 0.79 ms; `barSum` 108.55 → 98.04 ms; kgsl avg/max 406/475 → 401/401 MHz, busy **70.7 → 66.4%**. The banded/speckled distant canyon terrain is **pre-existing identically in unmodified `240b12c12` 4x**: clean `ab_base1` vs `ab_opt1` right-canyon box `x[1250:1760] y[470:730]` mean_abs=3.14, PSNR 29.42 dB, no new concentric swirl/hole, and `ab_opt1` is nearly identical to the earlier `opt4x_c7` capture (mean_abs 0.46). Lead visual parity inspection confirmed all 4 game pairs.
  - **Star Wars: Battle for Naboo (single pair, directional only):** 59.7 → 59.8 FPS; `over20` 0.4 → 0.3; `run` 14.60 → 14.49 ms; `readWait` 10.41 → 9.87 ms; `copy` 0.70 → 0.67 ms; `barSum` 1.20 → 0.71 ms; kgsl avg/max 576/680 → 522/615 MHz, busy 77.3 → 75.5%.
  - **28 s Mario Tennis intro (single pair, directional only):** `barSum` **78.56 ms [22/28 s, components 9.90/0.03/68.63] → 0.00 ms [0/28 s]** (window sum of per-second barrier totals); `over20` 4.2 → 0.1; `run` 25.18 → 22.77 ms; `readWait` 7.06 → 6.04 ms; `copy` 0.91 → 0.77 ms; FPS 55.7/55.7; kgsl busy 49.5 → 43.2%.
  - **Post-commit images:** `post_ee332_state0.png`, `post_ee332_state3.png`, `post_ee332_conker.png`, `post_ee332_intro.png`.
  - **Integrity/cleanup:** restored original user N64 Experimental settings (`1x`, Disable VI ON, Downscale/Supersample ON, Weave ON, Async RDP ON, Faster CPU sync OFF, Skip cache timing OFF, RSP task mode OFF) and `Use the fastest CPU core` OFF (`chk=false`), verified via startup log (`Emulation thread placed by the scheduler`) and uiautomator; restored all `state.auto*` and `save.*` backups (13 files); **83/83** N64 State/Save SHA-256 byte-identical against the pre-run manifest; `debug.phobos.display.prefer_high_refresh` and all other `debug.phobos.*` props empty; RP6 idle on Argosy, 20% battery, 32°C. Do not claim a speedup beyond these matched interleaved numbers.
- **Known minor follow-ups (deferred doc-only review findings; no code change in this pass):**
  - **M1 (comment):** add a clarifying comment at `ares/n64/vulkan/vulkan.cpp:621-631` that hidden-RDRAM marks are subsumed by the RDRAM 16-byte line marks; deferred to avoid changing the validated APK hash.
  - **M2 (planar `depth_blend` fallback):** the planar fallback (used only when `debug_channel` is set or native selection is skipped) lacks the `& 7` mask on `SCALING_LOG2`, so bit 16 (`DEPTH_BLEND_NO_DEPTH_ACCESS`) should be gated on native `depth_blend` selection in a follow-up.
  - **M3 (control-flow portability):** the early return in `depth_blend.comp:106-107` makes `memoryBarrierBuffer()` under `RDRAM_UNSCALED_WRITE_MASK` (1x incoherent path only) reachable from non-uniform control flow (Metal/MoltenVK portability risk; Vulkan/Adreno unaffected).
  - **M6 (invariants):** `s_dedup[32]` (`rasterizer.comp:158`) lacks a `static_assert` for the 16×8 workgroup (exact fit at 2x), and `phobos_gpu_busy.hpp` assumes `total_size` is a power of two `<= 8 MiB`.
  - **M7 (test coverage):** `tests/n64-gpu-busy` lacks `bytes >= total_size` full-sweep and concurrency test cases.

### 2027-01-01 N64 Player 1 Controller Pak Auto mode (branch `feat/n64-controller-pak-auto`; RP6-validated at versionCode 216450)

Branch `feat/n64-controller-pak-auto`, base `812fde1c6` (`master`, PR #393 merged); pending commit after independent review. RP6-validated at `versionCode 216450`, `versionName 2.5.0` — APK `c3cbbf73e29edb0e38fe33fc8eb19dc26a2f8d9cf8990ba94df3f2df9adf8267`, `41,783,469` B — built from the identical N64/Android sources on base `407f73830`. This resolves the Controller Pak auto-selection follow-up deferred in the 2026-12-31 library sweep (*Blast Corps (USA) (Rev 1)* "CONTROLLER PAK IS DEFECTIVE. POWER OFF AND REMOVE." halt under global Rumble Pak + 6 Batch 1 prompts; see the follow-ups recorded under the 2026-12-31 entries below).

- **Scope:** 13 modified (12 code/test + `CMakeLists.txt`) + 2 untracked (`android/app/src/main/cpp/N64PakPolicy.hpp`, `tests/n64-pak-policy/n64-pak-policy.cpp`), plus the 3 living docs. `mia/medium/nintendo-64.cpp`: the top-level `controllerpak`/`rumblepak`/`transferpak` flags are OR'd across `cpaks[0..3]`/`rpaks[0..3]`/`tpaks[0..3]`, fixing `tpak` masking `rpak` on *Mario Tennis* (`NM8`) and the port-split `cpak&&rpak`. New pure C++20 `android/app/src/main/cpp/N64PakPolicy.hpp`: the 16-row `Auto` capability truth table, explicit overrides and their aliases, and a `[0x300, 0x500)` note-table check mirroring `N64SaveTransfer.isBlankPak()` so a blank 32 KiB `save.pak` does not count as user notes. `PhobosRunner.{hpp,cpp}` + `PhobosJNI.cpp`: `getActiveN64Pak()`, the `debug.phobos.n64.pak` Android override, default `"Auto"`, live hot-swap. Kotlin/Compose UI: `PhobosCore.kt`, `SettingsStore.kt` (default `"Auto"`, preserving existing DataStore prefs), `MainViewModel.kt` (synchronous `_activeN64Pak` refresh; rumble loop gated on `getActiveN64Pak() == "Rumble Pak"`), `EmulationMenu.kt` (`"Auto ($activePak)"` chip + `"Auto resolved: $activePak."` subtitle), `EmulatorScreen.kt`; `desktop/main.cpp` parity. Tests: new `tests/n64-pak-policy` host suite registered in `CMakeLists.txt`, `EmulationSettingsTest.kt`, `GameUiLogicTest.kt`.
- **RP6 9/9 resolution matrix (C1–C9), 0 `N64 STALL`/`FATAL`/`SIGSEGV`:**

  | case | game / condition | resolved |
  |---|---|---|
  | C1 | *Blast Corps*, setting `auto` | `Controller Pak` |
  | C2 | *Blast Corps*, `rumble` override | `Rumble Pak` |
  | C3 | *Army Men - Sarge's Heroes* (`cpak=1 rpak=1 cartSave=0`) | `Controller Pak` |
  | C4 | *Bomberman 64: The Second Attack!* (`cpak=1 rpak=1 cartSave=1`) | `Rumble Pak` |
  | C5 | *Mario Tennis* (`tpak=1` + existing blank `save.pak`) | `Rumble Pak` |
  | C6 | *Mario Kart 64 - Amped Up [v3.21]* (EverDrive `NEDE` header, `0x3f=0x20` → 2 KiB EEPROM + default `rpaks[0]=true`) | `Rumble Pak` |
  | C7 | *Ocarina of Time* | `Rumble Pak` |
  | C8 | *Conker's Bad Fur Day* | `Rumble Pak` |
  | C9 | *Mischief Makers* | `None` |

- **Direct post-Start visual A/B proof:** *Blast Corps* under the G6B START/A input cadence reproduced `"CONTROLLER PAK IS DEFECTIVE. POWER OFF AND REMOVE."` with `rumble` and cleared cleanly into file select (`1–4: NEW GAME / ERASE GAME`, 59.9 FPS) with `auto`; *Aidyn Chronicles* (`cpak=1 rpak=0 cartSave=0`) and *40 Winks* (`cpak=1 rpak=1 cartSave=0`) reached their title screens at 59.9 FPS with zero Controller Pak prompts.
- **Live pause-menu UI proof:** two-tap menu reveal → `N64 Settings` → `Controller Pak` showed the persisted `Rumble Pak`, hot-swapped live to `Auto` (`N64 controller pak set to Auto (resolved active: Controller Pak)`, subtitle `Auto resolved: Controller Pak.`), and restored cleanly to `Rumble Pak`.
- **Restore:** 85/85 N64 saves/states SHA-256 identical (0 diffs/missing/extras), `debug.phobos.n64.pak` cleared, Argosy focused.
- **Host + Android verification on the `812fde1c6` base:** `cmake --build build/linux-x64 -j4` rc 0; `./build/linux-x64/n64-pak-policy` — `n64-pak-policy: 211 checks, 0 failures`, rc 0; `./build/linux-x64/nall-serializer` — `nall-serializer: 103 checks, 0 failures`, rc 0; `ctest --test-dir build/linux-x64 --output-on-failure` — **22 tests: 21 passed, 1 skipped (`sgb-owner-files`), 0 failed**, rc 0; Android JVM `:app:testLegacyDebugUnitTest` + `:app:testModernDebugUnitTest --continue` rc 0 — **120 XML suites / 912 tests each flavor, 0 failures, 0 errors, 0 skipped**; `:app:assembleModernRelease` rc 0; `apksigner verify --print-certs` rc 0 (signer `CN=Phobos Emulator, OU=Emulation, O=Phobos, L=OpenSource, ST=NA, C=US`); post-rebase `ModernRelease` APK `41,780,781` B, SHA-256 `0434ab131de45afc83f51e0ae276a849ae62f863161996339f13c74dbd45c650`, `versionCode 216453`, `versionName 2.5.0-3-g812fde1c6` — rebuilt but **not installed** (the RP6 validation above is the `c3cbbf73…8267` build); Gradle/Kotlin daemons stopped, none left.

### 2026-12-31 PS1 Windows desktop build fix

Branch `fix/ps1-windows-desktop-build`; **committed at `0a792bfdf` + `0f5789219` (PR #392, merged to master at `407f73830`, tagged `v2.5.0`)** (master at `2c26781ab`, PRs #382-#391 merged, including the *Junkrunner 64* VI interlaced even-coincidence fix committed at `e73bda3e4`).

- Files: `ares/ps1/gpu/gpu.cpp`, `ares/ps1/gpu/vulkan.cpp`, `tests/ps1-gpu/ps1-gpu.cpp`, `nall/nall/vfs/cdrom.hpp`.
- `nall/nall/vfs/cdrom.hpp`: `#if defined(_WIN32)` `\` -> `/` path normalization in `cdrom::open()` (both overloads) so `nall::Location::path()` resolves sibling `.bin`/`.sub`/`.sbi` files for Windows backslash `.cue`/`.chd`/`.mmi` paths, fixing the Windows CI `vfs-cdrom` failures (`FAIL: CUE opens` and `FAIL: stress CUE opens (pass 0)`).
- `#if !defined(_WIN32)` around `<dlfcn.h>`/`dlopen`/`dlsym`/`dlclose`, plus macOS dylib fallback names matching `ares/psp/ge/gpu/{gpu,vulkan}.cpp`.
- `_putenv_s`-based `setTestEnv`/`unsetTestEnv` helpers in `tests/ps1-gpu/ps1-gpu.cpp`.
- Verification: `cmake --build build/linux-x64 -j4` rc 0; `ctest` 20 tests: 19 passed, 1 skipped (`sgb-owner-files`), 0 failed; `ps1-gpu` 5335 checks, 0 failed; Windows MinGW-w64 syntax checks rc 0 for both `ares/ps1/ps1.cpp` and `tests/ps1-gpu/ps1-gpu.cpp`; Linux build rc 0, `ctest` 20 tests: 19 passed, 1 skipped (`sgb-owner-files`), 0 failed, `vfs-cdrom` 0 failures, native Windows MinGW-w64 syntax check for `tests/cdrom/cdrom.cpp` rc 0, `git diff --check` rc 0, `python3 tools/progress/render.py --check` rc 0.

### 2026-12-31 N64 VI interlaced even-coincidence fix (Junkrunner 64 `cfg_pending == 0`)

Branch `feat/global-low-latency-present`; **committed at `e73bda3e4` (PR #391, merged to `master` at `2c26781ab`), RP6-validated at versionCode 216436** (`2.4.0-725-g2b0e5740f`).

- **Scope:** 4 code/test files (`ares/n64/vi/coincidence.hpp`, `ares/n64/vi/vi.cpp`, `tests/n64-vi-coincidence/n64-vi-coincidence.cpp`, `CMakeLists.txt`); the same change also updates the 3 living docs.
- **Root cause:** leftover 2026-08-10 Conker workaround in `ares/n64/vi/vi.cpp:120-129` compared `upcomingVcounter == io.coincidence` instead of `upcomingHalfline == io.coincidence` for interlaced even coincidences. With libdragon's `VI_V_INTR = 2` during interlaced `hlpf=524, serrate=1` intros (`logo_libdragon` / `logo_t3d`), Field 1 accidentally matched (`1+1==2`) while Field 0 missed line 2 (`1==2` false, firing late at line 4) and tripped `ASSERTION FAILED: cfg_pending == 0` (proven on RP6 `216435` via `cpo=2` `field=0`/`0x001a9240` pass vs `cpo=1` `field=1`/`0x001a8d40` `-0x500` offset crash); also prevented any interlaced even `VI_V_INTR >= 264` from ever firing.
- **Implementation:** pure C++20 `computeUpcomingViCounter` + `shouldRaiseViCoincidenceIrq` in `ares/n64/vi/coincidence.hpp` wired into `ares/n64/vi/vi.cpp:92-105`, restoring upstream ares's halfline comparison while preserving `4573bf0c5` pre-commit simultaneity and Conker `coincidence == 0` firing on both fields (`(0,0,0)` and `(262,0,524)` NTSC / `(312,0,624)` PAL).
- **Host verification:** `n64-vi-coincidence` **12217 checks, 0 failures** (`-Wall -Wextra -Werror`, ASan/UBSan); `ctest --test-dir build/linux-x64 --output-on-failure` **20 tests: 19 passed, 1 skipped (`sgb-owner-files`), 0 failed**; `ninja -C build/linux-x64 -n` reports `no work to do`.
- **Verified RP6 APK `216436` (`2.4.0-725-g2b0e5740f`):** `41,778,253` B, SHA-256 `d81f8f08b58468f817f8ca629b22491fb4907f5e4ea6ed2350f9bdbdf8a97b09` (`apksigner verify` v2 OK); embedded `libphobos_android.so` `22,300,464` B, SHA-256 `41383698a0c83e3b32d53c201c5fa459eae7a3e4818362d128e643461f2ca074`, GNU Build ID `52bc847643bb3cb14d59e7af85f46f7307423208`.
- **RP6 5/5 PASS (V1–V5):**

  | case | game / condition | result | verified evidence |
  |---|---|---|---|
  | V1 | *Junkrunner 64* (`cpo=1`, Debug ON, Recompiler ON) | PASS | `hlpf=524, serrate=1` x8 → `hlpf=525, serrate=0, width=320` x16 (`dramAddr=0x000ebb40`), 0 `cfg_pending`, last 59.8 FPS, dpSync 24.9/s, live `New game` menu |
  | V2 | *Junkrunner 64* (`cpo=2` default, Debug OFF, mid-logo skip) | PASS | 0 `cfg_pending`, last 59.9 FPS, dpSync 60.9/s, advanced into Samson cutscene ("He is all I have") |
  | V3 | *Junkrunner 64* (`cpo=2` default, Debug OFF, hands-off) | PASS | 0 `cfg_pending`, last 59.9 FPS, dpSync 20.0/s, animated `New game` menu |
  | V4 | *Conker's Bad Fur Day (Uncensored)* (`coincidence == 0` guard) | PASS | 0 `cfg_pending`, last 59.9 FPS, dpSync 26.9/s, live 3D Conker scenes |
  | V5 | *Star Wars - Rogue Squadron (USA) (Rev 1)* (interlaced menu guard) | PASS | 0 `cfg_pending`, last 60.0 FPS, dpSync 30.0/s, full-screen interlaced Hoth / Death Star, no squish |

- **Restore:** 85/85 exact N64 save/state manifest (one extra Junk Runner `save.ram` removed, 0 diffs/extras/missing), all `debug.phobos.*` empty, baseline UI restored (Recompiler ON, Debug OFF, default cpo ON), Argosy focused.
- **Library sweep status & post-push follow-ups:** Phase 1 installed sweep (15/15: 13 GREEN, 1 slow-boot WARN *SM64 B3313 Hotfix 3*, 1 FAIL *Junkrunner 64* — now fixed at 216436) and Phase 2 Argosy Batch 1 (20/20 downloaded & kept; 39 ROMs on device). Deferred post-push on a fresh branch: (1) minor random errant triangle flicker observed after "I can't let Samson die" in *Junkrunner 64*, (2) remaining ~171 Argosy N64 catalog titles, and (3) harmless OoT stale-save observation. The former Controller Pak auto-selection follow-up (*Blast Corps (USA) (Rev 1)* "CONTROLLER PAK IS DEFECTIVE. POWER OFF AND REMOVE." halt under global Rumble Pak + 6 Batch 1 prompts) is resolved by the N64 Player 1 Controller Pak Auto mode (RP6-validated at versionCode 216450; see the 2027-01-01 entry above).

### 2026-12-31 N64 opt-in Clamp RDP Scissor to VI (F-Zero ZX Overdrive fix)

Branch `feat/global-low-latency-present`; **committed at `2b0e5740f` (base `c05aa32b3`), RP6-validated at versionCode 216435**.

- **Scope:** 15 modified (12 code/build/test + 3 docs) + 2 untracked (`ares/n64/rdp/scissor_clamp.hpp`, `tests/n64-scissor-clamp/n64-scissor-clamp.cpp`); **zero edits under `ares/n64/vulkan/parallel-rdp/`**. Modified code/build/test: `CMakeLists.txt`, `ares/n64/vulkan/vulkan.hpp`, `ares/n64/vulkan/vulkan.cpp`, `android/app/src/main/cpp/PhobosJNI.cpp`, `android/app/src/main/cpp/PhobosRunner.cpp`, `android/app/src/main/cpp/PhobosRunner.hpp`, `android/app/src/main/java/com/phobos/emulator/PhobosCore.kt`, `android/app/src/main/java/com/phobos/emulator/data/SettingsStore.kt`, `android/app/src/main/java/com/phobos/emulator/ui/EmulationMenu.kt`, `android/app/src/main/java/com/phobos/emulator/ui/MainViewModel.kt`, `android/app/src/main/java/com/phobos/emulator/ui/N64ExperimentalSettingsScreen.kt`, `android/app/src/test/java/com/phobos/emulator/data/EmulationSettingsTest.kt`; plus `docs/handoff.md`, `docs/implementation-plan.md` and this file.
- **Root cause (*F-Zero ZX Overdrive* [v1.0.2]):** the 256-line `SET_SCISSOR` (`yhi=1024`) vs the 240-line VI (`0..960`) expands the framebuffer height and overflows the Z-buffer band `0x25C00..0x28400` and the color bands `0x225800..0x228000`, `0x1FF000..0x201800`, `0x400000..0x402800` into adjacent pointer slots, triggering misaligned word loads (`AdEL` `code=4` at `0x800aba0c`/`0x800abaec`) that degenerate into the libultra idle self-loop deadlock at `0x800679f8` (race-start smear/black road freeze and attract-mode deadlock).
- **Fix (opt-in, default OFF, live-applied "Clamp RDP Scissor to VI"; default hardware accuracy preserved):** pure policy header `ares/n64/rdp/scissor_clamp.hpp` (C++20, zero ares/nall/Vulkan deps): `ScissorClampViState`, `computeViScissorYhiCap` (64-bit fixed-point math; NTSC 240 / PAL 288 nominal lines, ×2 when `serrate || yscale > 1024`; gated on `colorDepth >= 2 && width > 0 && yscale > 0 && (colorImageWidth == 0 || colorImageWidth == width)`) and `clampSetScissorWords` (preserves opcode/Xlo/Xhi/field/odd; folds degenerate `origYlo > capYhi` to `capYhi` so `Ylo <= Yhi`). Bit layout: `w0=[unused:31-30][opcode:29-24][Xlo:23-12][Ylo:11-0]`, `w1=[unused:31-26][field:25][odd:24][Xhi:23-12][Yhi:11-0]`. Core Vulkan wiring: `ares/n64/vulkan/vulkan.hpp` adds `std::atomic<bool> clampScissorToViHeight = false` and `u32 lastColorImageWidth = 0`; `ares/n64/vulkan/vulkan.cpp:373-423` tracks `lastColorImageWidth` unconditionally on `0x3f` `SET_COLOR_IMAGE` (live mid-game toggles apply immediately), resets it in `load()`/`unload()`/`resetScanoutFence()`/`applyUpscaleSettings()`, and clamps `0x2d` `SET_SCISSOR` into stack `clampedWords[2]` on the emulation thread before `enqueue_command()` (race-free under `asynchronousRdp=true`). Android/JNI/Compose: `SettingsStore.kt` (`N64_CLAMP_SCISSOR_TO_VI`, default `false`), `PhobosCore.kt`, `MainViewModel.kt`, `N64ExperimentalSettingsScreen.kt` ("Clamp RDP Scissor to VI"), `EmulationMenu.kt` ("Clamp RDP Scissor"), `PhobosJNI.cpp:570`, `PhobosRunner.hpp:115`, `PhobosRunner.cpp` (bidirectional `debug.phobos.n64.clamp_scissor_to_vi` `0|1` override at line 1219; live apply at 2121; reset/lifecycle/boot paths at 2450/5268/5312/6334/7059; `clampScissor=%d` in boot/live logs).
- **Release LTO lifetime UB caught & fixed:** on the initial `216435` APK (`ef2190c7`, superseded), `u32 clampedWords[2]` was declared inside `if(code == 0x2d && clampScissor)` while `cmdPtr = clampedWords` escaped to `enqueue_command()` outside that block. Direct PNG inspection caught a flat lavender/orange occlusion rectangle (`top_frac` `0.561-0.574` in H2, `0.956-0.965` in H4); NDK `llvm-dis` confirmed Release LTO Clang emitted `llvm.lifetime.end` before `enqueue_command()` and DSE-deleted both writes. Fix: hoisted `u32 clampedWords[2];` into the enclosing `if(code >= 8)` scope in `ares/n64/vulkan/vulkan.cpp`. Re-verified at both pre-link and final-link stages: (1) pre-link thin-LTO bitcode `vulkan.cpp.o` (mtime `04:04:44`, newer than `vulkan.cpp` `04:03:24`; no GNU Build ID) via `llvm-dis` confirms both raw and clamped word stores survive and every `@llvm.lifetime.end` on that alloca follows `enqueue_command()` on normal and unwind edges; (2) final linked APK `lib/arm64-v8a/libphobos_android.so` (GNU Build ID `a463191d6ee721b61dd3ea163d4998c1c93cf47f`, `.text` SHA-256 `53626e0b79013c7e47e03fcc6aa967eeaefa283e24c6149d7c621e9741149ca6`, byte-identical `.text` to the unstripped ELF) via `llvm-objdump -d` on `_ZN4ares10Nintendo646Vulkan6renderEv` (`0x146a9cc..0x146af98`) confirms `add x2, sp, #0x10` (`0x146ae44`) and `stp w8, w9, [sp, #0x10]` (`0x146ae50`) execute immediately before branching (`0x146ae54`) to `bl 0x148c2c4` (`_ZN3RDP16CommandProcessor15enqueue_commandEjPKj`, `0x146ad38`).
- **Host & Android checks:** desktop build clean (`ninja -C build/linux-x64 -n` reports `no work to do`); `n64-scissor-clamp` (ASan/UBSan, `-Wall -Wextra -Werror`) **46 checks, 0 failures**; `ctest --test-dir build/linux-x64 --output-on-failure` **19 tests: 18 passed, 1 expected skip (`sgb-owner-files`), 0 failed**; Android JVM unit tests `LegacyDebug` **911/911** and `ModernDebug` **911/911** (0 failures/errors/skipped; ran on the final Kotlin/Java/test tree before the subsequent C++-only comment/LF polish and `vulkan.cpp` lifetime fix; no Kotlin/Java/test files changed afterward; 0 lingering Gradle/Kotlin daemons).
- **Final verified RP6 APK:** clean non-diag `ModernRelease`, `versionCode 216435`, `versionName 2.4.0-724-gc05aa32b3`; **41,777,737 B**, SHA-256 `65c7f16bc309fb82fed0ab8e022b3f1fd247c23cb5ea4173170b1811590c484f`, `apksigner` v2 verified; embedded `lib/arm64-v8a/libphobos_android.so` **22,300,320 B**, SHA-256 `1f8b8901ca98631aadf03de438028e5df737bb9d302c5a140ea1b66cefb6e330`, GNU Build ID `a463191d6ee721b61dd3ea163d4998c1c93cf47f` (all 3 distinct feature strings present across 4 matching lines, 0 diagnostic strings).
- **RP6 H1-H6 validation (fixed APK `65c7f16b…484f`; in-place `adb install -r`, byte-identical installed `base.apk`; flat-block guard `top_frac < 0.35` over quantized-8 `arr[300:700, 500:1400]`; direct PNG inspection by worker and lead; all 7/7 PASS):**

  | hypothesis | game / condition | result | verified evidence |
  |---|---|---|---|
  | H1 | *F-Zero ZX Overdrive*, clamp OFF (default), 1x | PASS | expected black frozen race start reproduced (all race pairs byte-identical diff `0.0`; `rdp1x` and `dpSync` drop to `0` while FPS reads `59.9`; boot `clampScissor=0`) |
  | H2 | *F-Zero ZX Overdrive*, clamp ON, 1x | PASS | full Mute City X-pattern road to ~25-30% horizon, start gate, AI machines, Blue Falcon, full HUD; **59.9 FPS**, `dpSync 59.9/s` (max `61.3`), `rdp1x 143360 px` (peak `213277`), `rspBusy 2.3%`, all diffs > 0; guard `top_frac` **`0.0925-0.1350`** (vs old UB `0.561-0.574`) |
  | H3 | *F-Zero ZX Overdrive*, live UI toggle OFF→ON→OFF at 4x | PASS | XML+PNG+log proof (`checked=false -> true -> false`, boot `clampScissor=0`, live `clampScissor=1` then `clampScissor=0`); crisp 4x UHD (`2560x960`) Mute City race at **59.9 FPS**, `dpSync` max `61.6/s`, `rdp4x 1.23-1.35M px` (peak `2419417`); guard `top_frac` **`0.1066-0.1591`** |
  | H4 | *F-Zero ZX Overdrive*, attract mode, clamp ON, 1x | PASS | live desert/green attract races + 2P split-screen demo; **59.9 FPS**, `dpSync 59.9/s` (max `60.9`), `rdp1x 147200 px` (peak `221355`), `rspBusy 2.2%`, diffs `0.90-0.99`; guard `top_frac` **`0.0966-0.2506`** (vs old UB `0.956-0.965`) |
  | H5 | vanilla *F-Zero X (USA)* control, clamp ON, 1x | PASS | clean Mute City road + horizon projection, zero regression; **59.9 FPS**, `dpSync 59.9/s` (max `61.0`), `rdp1x 133120 px` (peak `211515`), `rspBusy 1.2%`; guard `top_frac` **`0.0696-0.0722`** |
  | H6a | *Mischief Makers (USA) (Rev 1)* regression, clamp OFF, 1x | PASS | live `Which ?` File Select with Mari save icons, **59.9 FPS**, `dpSync 59.9/s` (max `60.9`), `rdp1x 76800 px` (peak `158923`), `rspBusy 2.1%`, boot `clampScissor=0` |
  | H6b | *MK64 Amped Up [v3.21]* Slot 1 regression, 4x/rsp4, clamp OFF | PASS | ungarbled `FLOWER CUP` / `TOAD'S TURNPIKE` / `AMPED UP` banners and crisp t15 live 4x race at **59.9 FPS** (t02 start-grid fly-in 42.3 FPS), `dpSync 29.9/s`, `rdp4x 1126400 px` (peak `1747665`), `rspBusy 1.6%`, `t2->t15` diff `0.97`, boot `clampScissor=0` |

- **Restore:** `debug.phobos.*` cleared, persisted Clamp RDP Scissor OFF verified on fresh boot, test `.oversized.bak` removed, **85/85** N64 save/state manifest `0 diffs`, Argosy focused.
- **Remaining follow-ups:** the RP6 N64 compatibility gamut sweep across installed ROMs and the user-authorized Argosy catalog, plus the earlier non-F-Zero follow-ups recorded below (the stale 2048 B `save.eeprom` on *Ocarina of Time*, the m3/m5/m6 Haiku items, the remaining native-shader `OpUndef`s and the MK64 intro dip).

### 2026-12-30 N64 bounded save-import fix (Mischief Makers freeze)

Branch `feat/global-low-latency-present`; **committed at `c05aa32b3` (base `40440157f`), RP6-validated at versionCode 216434** (`2.4.0-723-g40440157f`; final sidecar APK `0a716ff4…2db0`, superseding the earlier pre-sidecar `199fc42c…b1dd` build of the same versionCode).

- **Scope:** 5 modified (`CMakeLists.txt`, `android/app/src/main/cpp/PhobosRunner.cpp`, `docs/handoff.md`, `docs/implementation-plan.md`, `docs/performance-audit.md`) + 2 untracked (`android/app/src/main/cpp/SaveImportPolicy.hpp`, `tests/save-import/save-import.cpp`), committed at `c05aa32b3` (`feat/global-low-latency-present`, base `40440157f`).
- **Root cause:** `PhobosRunner.cpp` (`importIntoPak` and 64DD reload `importPak`) unconditionally resized pak save nodes to the on-disk file size. On *Mischief Makers (USA) (Rev 1)* (`NTM`, declared 512 B / 4 Kbit EEPROM at `mia/medium/nintendo-64.cpp:349`), a 2048 B `save.eeprom` caused `Cartridge::joybusComm()` (`ares/n64/cartridge/joybus.cpp:11-27`) to answer `osEepromProbe()` with `0x00,0xC0` (16 Kbit) instead of `0x00,0x80` (4 Kbit), deadlocking `PRESS START` -> File Select (`beq r0,r0,$800008b8`, `rdp1x=0`, `rsp(halt=1 broken=1)`). Persisted `Controller Pak = Rumble Pak` was independently exonerated.
- **Fix (bounded import + `.oversized.bak` sidecar):** added `android/app/src/main/cpp/SaveImportPolicy.hpp`, which defines `inline constexpr` `kOversizedBackupSuffix = ".oversized.bak"`, `phobos::saves::isManagedSaveFileName` (an exact 11-suffix filter — `.ram`, `.srm`, `.eeprom`, `.card`, `.sav`, `.fla`, `.flash`, `.rtc`, `.disk`, `.disk.error`, `.cartrom` — that deliberately excludes `.oversized.bak` itself) and `phobos::saves::importSaveIntoNode`, mirroring `mia/pak/pak.cpp:99-112`: a node is resized only when its declared size is `0`; otherwise writes are bounded to `min(data.size(), node.size())`, `seek(0)` is reset and `"loaded"` is set. `SaveImportResult.resized` reports whether a zero-declared node actually changed size; `.truncated` reports whether any source bytes were dropped. Wired into `importIntoPak` (`PhobosRunner.cpp:5677`, called at `:5717-5723`), `flushNode` (`:5927` — shared 11-suffix filter only, no resize) and the 64DD reload `importPak` (`:7046`): 64DD non-zero nodes likewise no longer shrink or grow to the on-disk size, matching `mia/pak/pak.cpp:99-112`. On `res.truncated`, both import sites preserve a one-time sidecar copy `<file>.oversized.bak` of the full unmodified on-disk bytes before any later `flushSavesToDisk()` shrinks the primary file; an existing backup is never overwritten.
- **Cross-core `"loaded"` audit:** exactly three sites in `ares/` read the `"loaded"` attribute. `ares/ws/system/system.cpp:168` (`WonderSwan::System::load()`) was verified to run inside `::ares::WonderSwan::load()` (`PhobosRunner.cpp:5604/5607/5610`) *before* `importIntoPak` executes (`:5677`, called `:5717-5723`), so WonderSwan boot-EEPROM behavior is unaffected. `ares/n64/controller/gamepad/gamepad.cpp:72` (`save.pak`) and `ares/ps1/peripheral/memory-card/memory-card.cpp:9` (`save.card`) are both handled by dedicated loaders in `PhobosRunner.cpp` that already set `"loaded"` (`loadPs1MemoryCards()` `:1951` with `setAttribute("loaded", true)` at `:1967`; the N64 save.pak VFS attach at `:3854`).
- **Host & Android checks (post-final-edit):** desktop build clean (`ninja -C build/linux-x64 -n` reports `no work to do`); standalone ASan/UBSan `tests/save-import/save-import.cpp` (`-Wall -Wextra -Werror`, including `partialResize512`, `oversizedResize2048` and `.oversized.bak` suffix exclusion) **112 checks, 0 failures**; desktop `ctest --test-dir build/linux-x64 --output-on-failure` **18 tests: 17 passed, 1 expected skip (`sgb-owner-files`), 0 failed**; forced post-edit Android JVM `--rerun-tasks` **120 XML / 910 tests** on `LegacyDebug` and **120 XML / 910 tests** on `ModernDebug` (0 failures/errors/skipped; 0 lingering Gradle/Kotlin daemons).
- **Final verified RP6 APK:** `ModernRelease` `versionCode 216434`, `versionName 2.4.0-723-g40440157f`, **41,776,761 B**, SHA-256 `0a716ff454a5b0959dc44e851032d9a9814c27f3de6e86a76763d5c676162db0`, `apksigner` v2 verified (1 signer); embedded `lib/arm64-v8a/libphobos_android.so` **22,298,736 B**, SHA-256 `ed430f46ffc912002c8a526e299bb4e193643faf00d77941e0ce1f890e4d1bb1`, GNU Build ID `9f9630b600e70be52583db21bc71c5599eef93c0`. This supersedes the earlier pre-sidecar `216434` build `199fc42c…b1dd` (41,776,409 B), which predated the `.oversized.bak` sidecar change.
- **RP6 validation (final APK `0a716ff4…2db0`, installed in-place, byte-identical `base.apk`; persisted `Rumble Pak`, `Debug Logging = OFF`, `debug.phobos.loop_stats=1` only; 29/29 PNGs visually inspected):**
  - *Mischief Makers (USA) (Rev 1)* (unmodified 2048 B `save.eeprom`, `b8eb02ba…`): emitted verbatim `Saves: save.eeprom on disk is 2048 bytes, pak expects 512 bytes — importing first 512 bytes` and `Saves: preserved full 2048-byte copy at save.eeprom.oversized.bak`; live Stage 1 gameplay (`59.9 FPS`); pause entry (via F12) flushed `save.eeprom` to `512` B (`4ae1807c…`, SHA-256 of the original's first 512 B) while `save.eeprom.oversized.bak` preserved the byte-identical `2048` B original (`b8eb02ba…`, mtime `15:41:06.897311449 -0500`); subsequent relaunch exact-matched `512` B and rendered live `Which ?` File Select (`59.9 FPS`); a repeat truncated launch with a restored `2048` B `save.eeprom` alongside the existing `.oversized.bak` emitted `0` `preserved full` lines with unchanged SHA-256 and mtime (epoch `1798663266`).
  - *Conker's Bad Fur Day (Uncensored)* (`NFU` 16 Kbit / 2048 B `save.eeprom`): exact-match `Saves: imported save.eeprom (2048 bytes) for Nintendo 64`, `0` truncation/`preserved full` lines, no `.oversized.bak` created, live boot sequence.
  - Restore: test `.oversized.bak` deleted, MM `save.eeprom` restored (`b8eb02ba…`), `debug.phobos.*` cleared, **85/85** N64 save/state manifest `0 diffs / 0 strays`, Argosy focused, Phobos stopped.
- **Pre-sidecar `216434` validation (earlier build `199fc42c…b1dd`, superseded by the sidecar change):** additionally verified *Mischief Makers* full new-game setup + intro cutscene (`36.59%` game-area frame diff, `dpSync=59.9/s`) and *Mario Kart 64 - Amped Up [v3.21]* exact-match `2048` B import (`0` truncation warnings; the ROM hack declares a 2048 B EEPROM on device, unlike vanilla `NKT` 512 B; live MOD intro `36.94%` diff).
- **Remaining follow-ups:** stale 2048 B `save.eeprom` observed on *Ocarina of Time (USA) (Rev 2)* (`NZL`, SRAM-only cart — harmless, no `save.eeprom` pak node) and the user-authorized RP6 N64 compatibility sweep; *F-Zero ZX Overdrive [v1.0.2]* live race-start smear/deadlock (`0x800679f8` after low-RDRAM `WriteRdram` barrier at `0x00025d60` / `0x80000180` `EPC=0x800abaec`, missing black 3D road) is addressed by the opt-in Clamp RDP Scissor to VI fix at `216435` (see the 2026-12-31 section above).

### 2026-12-30 N64 TMEM OpUndef fix & opt-in RSP Overclock (1x–4x)

Branch `feat/global-low-latency-present`, base `dcd738ead`; **committed at `40440157f`, RP6-validated at versionCode 216433** (`2.4.0-722-gdcd738ead`). Scope: **20 modified (17 code/shader/build/test + 3 docs) + 3 untracked** (`ares/n64/rsp/overclock.hpp`, `tests/n64-rsp-overclock/n64-rsp-overclock.cpp`, `tests/n64-tmem-update/n64-tmem-update.cpp`).

- **TMEM fix:** initialized `int iteration_offset = 0;` in `ares/n64/vulkan/parallel-rdp/parallel-rdp/shaders/tmem_update.comp` (`update_tmem_32:225`, `update_tmem_16:406`), eliminating the loop-carried `OpUndef` Phi that Turnip miscompiled. Regenerated `tmem_update_native.hpp` with `0` `OpUndef`s, retaining `upload_info[1000]` and `spirv-opt -O`; updated `tools/parallel-rdp/build_native_shaders.py` to check all four native headers and enforce zero `OpUndef` on `tmem_update_native_spirv`.
- **Opt-in RSP overclock:** added `ares/n64/rsp/overclock.hpp`, `rsp.overclockFactor`, RSP-only scaling in `ares/n64/cpu/cpu.cpp`, `rdp.statSyncFullCount`, Android JNI/Kotlin/DataStore/Compose wiring, live settings/property overrides, boot/live logs, and `dpSync`/`rspBusy` telemetry. The default remains `1x`. `rspBusy` is an active/total RSP-clock ratio, so the ~48× drop at 4x RSP (78.08% → 1.64–1.68%) reflects the scaled clock budget, not a 48× drop in host work; the primary speed proof is in-game `TIME` (+5.09/+5.10 s at 4x RSP vs +2.30/+2.27 s at 1x RSP, steady race).
- **Host verification:** shader `--check` commands and `spirv-val` Vulkan 1.1/1.3 passed; desktop `ctest` had **16 passed, 1 expected skip (`sgb-owner-files`), 0 failed**; `n64-rsp-overclock` had **27 checks, 0 failures**; `n64-tmem-update` (new standalone desktop Vulkan differential, `tests/n64-tmem-update/n64-tmem-update.cpp` + root `CMakeLists.txt` only — zero `ares/`, `android/`, `tools/` touch, so the RP6-tested `216433` APK stays byte-identical) had **234 checks, 0 failed** on default, `PHOBOS_REQUIRE_VK=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1` (0 errors/warnings/sync hazards), comparing `tmem_update_native_spirv` bit-for-bit against both upstream `slangmosh` (`29448` B) on GPU and an independent CPU reference, plus dual-run determinism on the unreachable `vram_size >= 2` fallthrough pairs. `rdp_renderer.cpp:3710-3747` rejects `vram_size == 0` (`Bpp4`) and non-TLUT pairs `(0,2)`, `(0,3)`, `(1,3)` before dispatch, so the `tmem_update.comp` fallthrough pairs are unreachable in production. Android JVM `--rerun-tasks` passed `LegacyDebug` **910/910** and `ModernDebug` **910/910**, with `EmulationSettingsTest` **6/6** in each flavor. These JVM runs preceded the later `PhobosRunner.cpp`-only logging/stats-baseline polish; there were no subsequent Kotlin/Java/test changes.
- **RP6 artifact:** `ModernRelease` `versionCode 216433`, `versionName 2.4.0-722-gdcd738ead`; APK **41,775,257 B**, SHA-256 `2e0f73a007a47bb03233b8087a4e72ebb59d8c2e93b0e3bb4c7783b6b5f3aef8`; embedded `lib/arm64-v8a/libphobos_android.so` **22,299,584 B**, SHA-256 `296f10854ad16fa1a6b51f1b032a803432eb990f9fc5d5676fceb46c440fdc14`, GNU Build ID `a4b0286ed95f7b6481f54119f6a3f5cf5732ff46`.
- **MK64 Amped Up [v3.21] Slot 1 steady race:** `t15–t20`, `n=5`, 1 Hz samples.

  | case | FPS | avgFrame / run / readWait (ms) | dpSync/s | rspBusy | in-game TIME |
  |---|---:|---:|---:|---:|---:|
  | `f1_1x_rsp1` | 59.90 | 11.41 / 11.61 / 0.48 | 13.00 | 78.08% | +2.30 s / 5.14 s = 44.8% |
  | `f2_1x_rsp4` | 59.90 | 11.89 / 11.93 / 0.56 | 29.90 | 1.64% | +5.09 s / 5.13 s = 99.3% |
  | `f3_4x_rsp1` | 59.48 | 11.98 / 11.92 / 2.23 | 13.00 | 78.08% | +2.27 s / 5.12 s = 44.4% |
  | `f4_4x_rsp4` | 59.90 | 12.03 / 11.96 / 2.40 | 29.90 | 1.68% | +5.10 s / 5.12 s = 99.6% |

- **Intro fly-in:** `t0–t15`, `n=14`; at 4x RSP under stock CPU settings, brief host-CPU dips were `f2` **52.49 FPS**, run **15.45 ms**, `Over20ms` sum **148**, and `f4` **49.31 FPS**, run **17.07 ms**, `Over20ms` sum **213**. Racing subsequently locked to **59.90 FPS** with `Over20ms` sum **0** — for the 4x RSP cases (`f2_1x_rsp4`, `f4_4x_rsp4`); the 1x RSP cases were `f1_1x_rsp1` 59.90 FPS / `Over20ms` sum **1** and `f3_4x_rsp1` 59.48 FPS / sum **3**.
- **Visual and live-setting checks:** full-resolution review confirmed clean, unstriped `FLOWER CUP` / `TOAD'S TURNPIKE` banners and pause-menu text in all four cases; earlier screenrecord checks found zero frame ping-pong hits. Live RP6 UI switching `1x` → `4x` → `1x` was verified with screenshots and logs and zero debug properties set.
- **N64 4x regression smoke check:** used `internal=4x`, `output=1x`, `supersample=1`, `rspOverclock=1x`, `asyncRdp=1`.

  | game / slot | FPS | avgFrame / run / readWait (ms) | rspBusy | KGSL |
  |---|---:|---:|---:|---:|
  | Mario Tennis Slot 0 | 59.90 | 9.05 / 8.91 / 10.38 | 7.38% | 623 MHz (615–680) / 67.1% |
  | Mario Tennis Slot 3 | 59.69 | 7.60 / 7.94 / 6.67 | 5.53% | 623 MHz (615–680) / 47.9% |
  | Conker Slot 0 | 59.27 | 11.75 / 11.93 / 4.66 | 6.12% | 623 MHz (615–680) / 50.9% |

  Conker also recorded `barSum` **8.58 ms (17/17)**. Because `supersample=1` differs from `post_ee332`’s `supersample=0`, these are smoke/visual checks, not an apples-to-apples speedup claim.
- **Restoration and follow-ups:** all 41 `debug.phobos.*` properties were empty, Argosy was focused, MK64 `7/7` and N64 `15/15` manifests matched with `0` restores, and all three regression screenshots were visually clean. Audit pre-existing `OpUndef`s in `depth_blend_native.hpp` (`3`–`4` per variant) and `rasterizer_native.hpp` (`7`); `upscaled_domain_native.hpp` and `tmem_update_native.hpp` are at `0`. Investigate the MK64 intro dip, and queue the RP6 N64 library compatibility sweep (*F-Zero ZX Overdrive* race-start duplication/smearing addressed by the opt-in Clamp RDP Scissor to VI fix at `216435` — see above; *Mischief Makers* menu-selection freeze fixed at `216434` — see the bounded save-import fix above). Haiku follow-ups: m3 (`PhobosRunner.cpp:1181-1182,:1199` `#if defined(CORE_N64)` guard), m5 (`rsp.cpp:47-52` `MaxLead` in RSP-clock units with `rspTaskMode` + RSP Overclock > 1x), m6 (`tests/n64-rsp-overclock` broader integration coverage), and coordinated `docs/handoff.md` pruning (m2).

### 2026-12-29 PS1 Vulkan Wave 2 + Wave 2b: non-blocking Vulkan timing, filtered shader specialization/direct-aniso path, and non-flushing fills/copies (Ape Escape Slot 1 216428 → 216429 → 216430, committed `76d2b5917`)

Branch `feat/global-low-latency-present`, base `61bd2325f` (`perf(ps1): bound draw renderArea, partial hazard resolves, page-granular stencil sync`), committed `76d2b5917`. The committed scope is exactly **11 modified files (8 code/shader/test + 3 docs)**: `ares/ps1/gpu/{gpu.hpp,gpu.cpp,gp0.cpp,renderer.cpp,vulkan.cpp,shaders/draw_filtered.frag,shaders/shaders.hpp}`, `tests/ps1-gpu/ps1-gpu.cpp`, plus `docs/{handoff,implementation-plan,performance-audit}.md`.

- **Monster #1 (Wave 2 — non-blocking Vulkan textured timing):** eliminates `GPU::finishPendingRender()` waits in active Vulkan by moving analytical textured timing to the GPU thread (`GPU::computeVulkanTexturedTiming`, GPU-thread-owned `vulkanTimingClutTag4/8` with `invalidateVulkanTimingClut()` synced across `queueCacheInvalidation()`, `power()`, `vramHostModified*()`, `vulkanNoteHostStateDirty()`, `vulkanAfterRestore()`, `vulkanResumeForRenderer()`, `vulkanRunAhead()`, and transient unserialized `GPU::Render::timingPrecomputed`). `GPUVulkan::materialiseCachesLocked()` / `prepareForSoftware()` sync the GPU-thread CLUT tags via the race-free `vulkanTimingClutResetPending` atomic consumed on the next active-Vulkan textured draw by `consumeVulkanTimingClutReset()`, plus direct GPU-thread `invalidateVulkanTimingClut()` resets in the already-synchronized callers `vramHostPrepareWrite()`, `vulkanBeforeSerialize()`, and `vulkanMaterialiseCachesLocked()`, so the cache/host-write/serialize invalidation claim is exact from either thread. All worker writes in `renderer.cpp` are guarded, including zero-branch dummy pointers in `RenderTexelState`/`TriangleSpanPainter`, so Software fallback never races or double-counts. `GPUVulkan` tags are renamed to `workerTimingClutTag4/8` (invalidator `invalidateWorkerTimingClut()`) for direct `renderer.queue()` callers (`!timingPrecomputed`), and dead `vulkanCollectBlend`/`collectBlend`/`completedBlend` are removed.
- **Monster #2 (Wave 2 + Wave 2b — filtered shader specialization, direct aniso path, passthrough MRT):** adds `SPEC_FILTER_MODE` (`0` passthrough, `1` bilinear, `2` bilinear 3D only) and `SPEC_ANISO_CAP` (`1/2/4/8/16`) specialization constants in `ares/ps1/gpu/shaders/draw_filtered.frag` (regenerated `shaders.hpp`). The 7-scalar `TapCache` is restricted strictly to `SPEC_ANISO_CAP <= 1u` (the `vk4x_bilin3d` win), while `SPEC_ANISO_CAP > 1u` uses lean zero-cache `fetchTapRGBDirect`/`sampleBilinearDirect`, addressing the interim W2 regression on `vk4x_bilin_a16`, attributed to hypothesized Adreno 740 register pressure from the 7-scalar `TapCache` inside the 16-tap aniso loop; unconfirmed by shader-core profiler counters. Adds `HwDraw::rect`/`filterError`, `drawFilteredPassthroughPipeline` (`SPEC_FILTER_MODE=0, SPEC_ANISO_CAP=1`), `rebuildFilteredActivePipelinesLocked()` preserving `colorFilterImage` on live mode/aniso switches, and `PassSpec::filtered` in the `PendingRun` draw-merge check.
- **Wave 2b (single-batch fill & copy):** replaces `renderer.synchronize()` with `renderer.synchronizePending()` in active Vulkan for `GP0(02h)` fills and non-overlapping `GP0(80h..9Fh)` VRAM-to-VRAM copies, retaining `renderer.synchronize()` fallback when self-overlapping CPU fallback triggers. `GPU::vulkanPrepareFillStart()` guards the path with lock order `vram.mutex` → `backendMutex`, flushing only when `allCpuDirty || hostDirtyRowsAny()`.
- **Tests (`tests/ps1-gpu/ps1-gpu.cpp`):** closes Wave 1 follow-ups `m1b` (Software masked-copy bit-15 parity cross-check) and `m1c` (`submits == 1` assertion); adds `testVulkanPerDrawTimingNoWait` (including record-failure fallback no-double-count plus Major #1 host-write/before-serialize/worker-fallback CLUT tag reset checks), `testVulkanFilterPassthroughAndSpecialization` (byte-for-byte `outFiltered` comparison against `fpNearest` plus live specialization rebuilds), and `testVulkanFillAndCopySingleBatch` (1x/4x `submits == 1`, exact Software parity, and self-overlapping copy fallback). Forces Software in `testPerDrawCompletion` and `testReadTransferFifoTextured`.
- **Verified host/shader/Android checks:** `compile.sh --check` and `.github/scripts/check-ps1-shaders.sh` PASS with `glslang`; **15/15** modules are valid for Vulkan 1.0. Desktop `cmake --build build/linux-x64 -j4` plus `ctest`: **15 tests: 14 passed, 1 skipped (`sgb-owner-files`)**. `ps1-gpu` Software: **5,335/5,335** checks covering the 63 golden hashes. Vulkan default, `PHOBOS_PS1_VK_NO_DUAL_SRC=1`, and Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1`: **8,291/8,291** each; VVL recorded **8** `VK_LAYER_KHRONOS_validation` inserts and **0** validation errors/warnings/sync hazards. `ps1-runahead` Software + Vulkan 1x/2x/4x: **238/238**, exact **4,421,117 B**. Android `:app:testModernDebugUnitTest`: **910/910** across **120 XML files**, with 0 failures/errors/skipped.
- **Post-benchmark Major #1 timing note:** the Major #1 CLUT-tag invalidation fix (`materialiseCachesLocked()`/`prepareForSoftware()` arming `vulkanTimingClutResetPending`, consumed by `consumeVulkanTimingClutReset()`, plus direct GPU-thread `invalidateVulkanTimingClut()` resets in `vramHostPrepareWrite()`, `vulkanBeforeSerialize()`, and `vulkanMaterialiseCachesLocked()`) and the `invalidateWorkerTimingClut()` rename landed **after** the RP6-benchmarked `216430` APK (`1905f3ba…ec134`, `2.4.0-719-g61bd2325f`), with no rendering/shader change (adds only a single relaxed atomic load per active-Vulkan textured GP0 draw); all host/shader/VVL+SYNC checks above were re-run on the post-fix tree (Software 5,335/5,335; Vulkan 8,291/8,291 (including 13 new Major #1 `CHECK` sites in `testVulkanPerDrawTimingNoWait`); shader `compile.sh --check` + `.github/scripts/check-ps1-shaders.sh`; `ctest`; `ps1-runahead`), exactly like Wave 1's M1 timing note.
- **Verified Android artifacts:** `android/app/build/outputs/apk/modern/release/app-modern-release.apk` is **41,770,573 B**, SHA-256 `1905f3ba979212a629752dc996c14815b159510ab602b81bc848bbe5883ec134`, `versionCode 216430`, `versionName 2.4.0-719-g61bd2325f`. Embedded `lib/arm64-v8a/libphobos_android.so` is **22,295,856 B**, SHA-256 `d3a2512724cebdabf3ae699200f094dfbc0ef71542661b7499b4fefbe8232b81`, GNU Build ID `121e648037ea0031abfd2bd0c2ce756ffde1cb89`. Note: this APK (`1905f3ba…ec134`, `versionCode 216430`) and its embedded `libphobos_android.so` (`d3a25127…232b81`) were built and RP6-benchmarked **before** the post-review Major #1 CLUT-tag invalidation fix; the post-fix tree has host/shader/VVL+SYNC verification only (no rebuilt APK or RP6 re-run yet).
- **RP6 protocol:** same *Ape Escape* Slot 1 protocol as baseline/Wave 1: pause-menu Slot 1 load, 3 s settle + 20 s window, 120 Hz, `recompiler=1`, `runahead=0`, `sync_video=1`, `Use the fastest CPU core=OFF`. There were 0 crashes, 0 `swFallbacks`, 0 `xruns`, and 0 measurement `swapRebuilds`.
- **Aggregation rule:** every per-sample cell below is the **full-log arithmetic mean over all matching lines in each complete `.log` file** (startup and measurement included; no windowing or skipping), with exact `n=` counts. `n_loop` counts only `PS1 Loop Stats:` (or only plain `Loop Stats:`), so paired loop tags are not double-counted. `finishWait` is the final cumulative ms **and final `finishWaits`** from the last `PHOBOS_PS1_GPU_STATS` line (`n_gpu`); `cbUnderruns` is the final cumulative total from the last `AudioDiag` line (`n_audio`). GPU busy % and KGSL MHz avg/max use all **18** `*_kgsl.txt` rows; GPU busy % is `busy / total * 100`. `SF missed` is the exact `missedFrames = N` line from `*_sf.txt` (`n=1`). `submits`, `passes`, and `draws` are per-1 s stats-window counts; `queuePresentUs`, `recordUs`, `submitUs`, `fenceWaitUs`, `syncWaitUs`, and `tryExecUs` are per-1 s stats-window totals in µs averaged over the stated `n_vk` lines, consistent with Wave 1's full-log mean-per-1-s-window wording.

Each table cell is **Base 216428 → Wave 1 216429 → Wave 2b 216430**. Values are full-log means except the explicitly final cumulative fields.

| mode | FPS (n_emu) | avgRun µs (n_loop) | submits/s (n_vk) | recordUs / submitUs (n_vk) | finishWait final cumulative ms (n_gpu) | fenceWaitUs (n_vk) | queuePresentUs (n_vk) | GPU busy % & MHz (n=18) | cbUnderruns final cumulative (n_audio) | SF missed (n=1) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| sw1x | 56.840000 (n=30) → 56.651613 (n=31) → 56.603125 (n=32) | 11327.566667 (n=30) → 11385.419355 (n=31) → 11385.656250 (n=32) | – (n=0) → – (n=0) → – (n=0) | – / – (n=0) → – / – (n=0) → – / – (n=0) | 113.074474 ms / finishWaits=223895 (n=30) → 106.055441 ms / finishWaits=223895 (n=28) → 121.282006 ms / finishWaits=223895 (n=29) | – (n=0) → – (n=0) → – (n=0) | – (n=0) → – (n=0) → – (n=0) | 2.057392% @ 401.000000/401.000000 MHz → 2.068498% @ 401.000000/401.000000 MHz → 2.055663% @ 401.000000/401.000000 MHz | 10 (n=30) → 5 (n=30) → 20 (n=30) | 0 → 0 → 0 |
| vk1x_near | 55.590000 (n=30) → 55.540000 (n=30) → 56.513333 (n=30) | 12738.866667 (n=30) → 12910.133333 (n=30) → 12125.600000 (n=30) | 177.133333 (n=30) → 163.642857 (n=28) → 68.000000 (n=29) | 35499.033333 / 4006.833333 (n=30) → 33425.321429 / 3723.571429 (n=28) → 34031.275862 / 2237.344828 (n=29) | 2029.727738 ms / finishWaits=214188 (n=28) → 1863.196775 ms / finishWaits=214188 (n=27) → 0.000000 ms / finishWaits=0 (n=28) | 20907.300000 (n=30) → 18743.285714 (n=28) → 3969.931034 (n=29) | 12050.566667 (n=30) → 11504.857143 (n=28) → 11503.689655 (n=29) | 7.397192% @ 401.000000/401.000000 MHz → 8.001938% @ 401.000000/401.000000 MHz → 7.608130% @ 401.000000/401.000000 MHz | 211 (n=29) → 189 (n=29) → 40 (n=29) | 0 → 2 → 3 |
| vk4x_near | 52.822581 (n=31) → 52.412903 (n=31) → 54.345161 (n=31) | 14024.612903 (n=31) → 14330.354839 (n=31) → 13213.806452 (n=31) | 145.032258 (n=31) → 147.620690 (n=29) → 63.033333 (n=30) | 31775.451613 / 3613.193548 (n=31) → 32692.965517 / 3798.000000 (n=29) → 34533.066667 / 2279.566667 (n=30) | 1726.598583 ms / finishWaits=198961 (n=26) → 1838.555524 ms / finishWaits=198961 (n=27) → 0.000000 ms / finishWaits=0 (n=28) | 54223.064516 (n=31) → 59972.827586 (n=29) → 35111.533333 (n=30) | 10975.000000 (n=31) → 11098.793103 (n=29) → 11425.733333 (n=30) | 21.990502% @ 401.000000/401.000000 MHz → 23.364921% @ 401.000000/401.000000 MHz → 24.137180% @ 401.000000/401.000000 MHz | 664 (n=30) → 730 (n=30) → 465 (n=30) | 3 → 2 → 6 |
| vk4x_bilin3d | 47.838710 (n=31) → 46.953333 (n=30) → 51.829032 (n=31) | 17682.290323 (n=31) → 22207.666667 (n=30) → 14455.516129 (n=31) | 116.206897 (n=29) → 105.366667 (n=30) → 53.100000 (n=30) | 24036.137931 / 3219.068966 (n=29) → 21323.866667 / 2829.300000 (n=30) → 33916.266667 / 2185.966667 (n=30) | 397.113149 ms / finishWaits=153312 (n=24) → 404.878277 ms / finishWaits=153312 (n=24) → 0.000000 ms / finishWaits=0 (n=27) | 121260.275862 (n=29) → 144211.833333 (n=30) → 71428.833333 (n=30) | 64734.586207 (n=29) → 70722.533333 (n=30) → 30621.066667 (n=30) | 42.206889% @ 401.000000/401.000000 MHz → 45.219196% @ 405.111111/475.000000 MHz → 39.071073% @ 436.666667/680.000000 MHz | 1373 (n=30) → 1523 (n=29) → 768 (n=30) | 42 → 43 → 31 |
| vk4x_bilin_a16 | 46.064516 (n=31) → 45.132258 (n=31) → 50.345161 (n=31) | 18921.483871 (n=31) → 19767.354839 (n=31) → 15588.354839 (n=31) | 100.551724 (n=29) → 85.800000 (n=30) → 45.000000 (n=31) | 20100.448276 / 2935.965517 (n=29) → 17295.466667 / 2571.566667 (n=30) → 29916.774194 / 1878.451613 (n=31) | 62.131150 ms / finishWaits=139892 (n=23) → 60.898182 ms / finishWaits=139892 (n=23) → 0.000000 ms / finishWaits=0 (n=26) | 133877.482759 (n=29) → 150260.633333 (n=30) → 90115.903226 (n=31) | 101425.137931 (n=29) → 109910.600000 (n=30) → 56049.903226 (n=31) | 49.384806% @ 416.500000/680.000000 MHz → 51.655066% @ 405.111111/475.000000 MHz → 47.181057% @ 447.500000/680.000000 MHz | 1639 (n=30) → 1769 (n=30) → 975 (n=30) | 114 → 141 → 63 |

- **Exact sample-count summary:** `emu/loop/vk/gpu/kgsl/audio`; `loop` is single-tag `PS1 Loop Stats:` only, and every case has `SF n=1`.
  - `sw1x`: base=30/30/0/30/18/30 → w1=31/31/0/28/18/30 → w2=30/30/0/29/18/29 → w2b=32/32/0/29/18/30
  - `vk1x_near`: base=30/30/30/28/18/29 → w1=30/30/28/27/18/29 → w2=30/30/29/27/18/29 → w2b=30/30/29/28/18/29
  - `vk4x_near`: base=31/31/31/26/18/30 → w1=31/31/29/27/18/30 → w2=31/31/30/26/18/30 → w2b=31/31/30/28/18/30
  - `vk4x_bilin3d`: base=31/31/29/24/18/30 → w1=30/30/30/24/18/29 → w2=31/31/31/24/18/30 → w2b=31/31/30/27/18/30
  - `vk4x_bilin_a16`: base=31/31/29/23/18/30 → w1=31/31/30/23/18/30 → w2=31/31/30/23/18/30 → w2b=31/31/31/26/18/30
- **Interim W2 `TapCache` insight:** on `vk4x_bilin_a16`, interim W2 regressed to **43.761290 FPS (n_emu=31)** and **131084.166667 µs `queuePresentUs` (n_vk=30)**; the regression is attributed to hypothesized Adreno 740 register pressure from the 7-scalar `TapCache` inside the 16-tap aniso loop (unconfirmed by shader-core profiler counters). Gating `TapCache` to `SPEC_ANISO_CAP <= 1u`, adding the direct path, and non-flushing fills/copies lifted W2b to **50.345161 FPS (n_emu=31)** and cut `queuePresentUs` to **56049.903226 µs (n_vk=31)**: FPS deltas **+9.29% vs base, +11.55% vs W1, +15.04% vs W2**; `queuePresentUs` deltas **-44.74% vs base, -49.00% vs W1, -57.24% vs W2**.
- **Visual parity and RP6 restore proof:** all five Wave 2b captures (`ae_w2b_{sw1x,vk1x_near,vk4x_near,vk4x_bilin3d,vk4x_bilin_a16}.png`) were inspected directly; `STAGE CLEARED!` frames were clean with zero new visual regressions. Horizontal combing on moving arms/background is authentic pre-existing 480i interlacing. All **15** `debug.phobos.*` properties were cleared (`getprop | grep phobos` empty), `com.phobos.emulator` was force-stopped, backups were restored, and **20/20** PS1 State/Save SHA-256 values matched the pre-run manifest. RP6 was idle on Argosy with AC powered, 20% battery, and 33°C.
- **Wave 3 remaining targets (honest full-log W2b values):** `syncWaitUs` remains **81.7–154.8 ms** per 1 s stats window: `vk1x_near` 81667.068966 µs (n_vk=29), `vk4x_near` 117222.300000 µs (n_vk=30), `vk4x_bilin3d` 144565.300000 µs (n_vk=30), `vk4x_bilin_a16` 154774.225806 µs (n_vk=31). `tryExecUs` remains 107374.793103 µs (n_vk=29), 140182.833333 µs (n_vk=30), 164016.466667 µs (n_vk=30), and 171135.290323 µs (n_vk=31) on those same modes. Remaining `submits/s` are 68.000000, 63.033333, 53.100000, and 45.000000 respectively (approximately 45–68/s). Phase 5 remains GP0(A0h) 24bpp FMV upload sync/mirror; Phase 6 remains `alphaFlushes`/`scanoutSkip` telemetry.

### 2026-12-29 PS1 Vulkan Wave 1: bounded draw render areas, partial hazard/stencil tracking and M1 sync edges (`Ape Escape` Slot 1 `216428` → `216429`, fixes committed 61bd2325f; m1b/m1c follow-ups closed in Wave 2/2b)

Branch `feat/global-low-latency-present`, baseline `216428` (`ee332a831` + docs `940d723ce`) vs Wave 1 `216429` (`2.4.0-718-g940d723ce`, pre-M1 APK SHA-256 `a424b7afad9d9ef0da917cb8766a0d05fae5481797dfd5354d48a3c1ab203512`). M1/m1/m3 fixes are committed at `61bd2325f`; Wave 2/2b closed follow-ups `m1b` and `m1c` in `ares/ps1/gpu/vulkan.cpp` and `tests/ps1-gpu/ps1-gpu.cpp`.
- **Wave 1 changes:** bounded draw `renderArea` union + `DONT_CARE` unused depth attachment; partial `overlap`-only texture-hazard resolves; page-granular `stencilDirtyPages`; M1 stencil-sync barrier/dependency edges covering compute/transfer/early-late-fragment-tests; expanded `testVulkanPartialStencilDirtySync` covering clean-page-between-dirty, masked copy, and GP0(A0h) upload words followed immediately by a `checkMask` draw without an intervening pump (batch count not asserted; noted as follow-up); removed the redundant append-time mark in `appendFillOpLocked`.
- **Wave 2/2b closed follow-ups:** `m1b` (masked-copy bit-15 Software parity cross-check) and `m1c` (`submits == 1` assertion).
- **Host checks after M1/m1/m3 fixes:** `ctest` 15 tests: 14 passed, 1 skipped (`sgb-owner-files`); `ps1-gpu` Software **5,335/5,335** checks covering the 63 golden hashes; Vulkan default / `NO_DUAL_SRC` / Khronos VVL + `VK_LAYER_VALIDATE_SYNC=1`: **8,137/8,137** (**0 errors/warnings/hazards**); `ps1-runahead` SW + VK 1x/2x/4x **238/238** (`4,421,117` B).
- **RP6 `216428` → `216429` *Ape Escape* Slot 1 protocol:** identical pause-menu Slot 1 load, 3 s settle + 20 s window, 120 Hz, `recompiler=1`, `runahead=0`, `sync_video=1`, `Use the fastest CPU core=OFF`; all 15 `debug.phobos.*` properties cleared afterward; 20/20 PS1 State/Save restored byte-identical (17 states + 3 saves); no crashes/fallbacks/xruns; startup logs confirmed exact renderer/resolution/filter/anisotropy/recompiler/runahead for all 5 modes.
- **Aggregation rule:** every per-sample cell below is the **full-log arithmetic mean over all matching sample lines in each `.log` file** (startup + measurement, no filtering/windowing); exact `n=` is stated per cell. `finishWait` is **final cumulative ms** from the last `PHOBOS_PS1_GPU_STATS` sample (`n_gpu` stated). `cbUnderruns` is the **final cumulative total** from the last `AudioDiag` sample (`n_audio` stated). `GPU busy %` is the mean over all `*_kgsl.txt` samples (`n=18` each; avg/max MHz also noted for `vk4x_bilin_a16`). `SF missed` is the single SurfaceFlinger dump's legacy `missedFrames` (`n=1`).

| mode | FPS (n_emu) | avgRun µs (n_loop) | recordUs (n_vk) | submitUs (n_vk) | finishWait final cumulative ms (n_gpu) | queuePresentUs (n_vk) | GPU busy % (n=18) | cbUnderruns final cumulative (n_audio) | SF missed (n=1) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| sw1x | 56.84 (n=30) → 56.65 (n=31) | 11327.57 (n=30) → 11385.42 (n=31) | – | – | 113.1 (n=30) → 106.1 (n=28) | – | 2.06 → 2.07 | 10 (n=30) → 5 (n=30) | 0 → 0 |
| vk1x_near | 55.59 (n=30) → 55.54 (n=30) | 12738.87 (n=30) → 12910.13 (n=30) | 35499.03 (n=30) → 33425.32 (n=28) | 4006.83 (n=30) → 3723.57 (n=28) | 2029.7 (n=28) → 1863.2 (n=27) | 12050.57 (n=30) → 11504.86 (n=28) | 7.40 → 8.00 | 211 (n=29) → 189 (n=29) | 0 → 2 |
| vk4x_near | 52.82 (n=31) → 52.41 (n=31) | 14024.61 (n=31) → 14330.35 (n=31) | 31775.45 (n=31) → 32692.97 (n=29) | 3613.19 (n=31) → 3798.00 (n=29) | 1726.6 (n=26) → 1838.6 (n=27) | 10975.00 (n=31) → 11098.79 (n=29) | 21.99 → 23.36 | 664 (n=30) → 730 (n=30) | 3 → 2 |
| vk4x_bilin3d | 47.84 (n=31) → 46.95 (n=30) | 17682.29 (n=31) → 22207.67 (n=30) | 24036.14 (n=29) → 21323.87 (n=30) | 3219.07 (n=29) → 2829.30 (n=30) | 397.1 (n=24) → 404.9 (n=24) | 64734.59 (n=29) → 70722.53 (n=30) | 42.21 → 45.22 | 1373 (n=30) → 1523 (n=29) | 42 → 43 |
| vk4x_bilin_a16 | 46.06 (n=31) → 45.13 (n=31) | 18921.48 (n=31) → 19767.35 (n=31) | 20100.45 (n=29) → 17295.47 (n=30) | 2935.97 (n=29) → 2571.57 (n=30) | 62.1 (n=23) → 60.9 (n=23) | 101425.14 (n=29) → 109910.60 (n=30) | 49.38 → 51.66 (416.50/680 → 405.11/475 MHz avg/max) | 1639 (n=30) → 1769 (n=30) | 114 → 141 |

- **Sample-count summary (base → w1, `emu/loop/vk/kgsl/audio`):** `sw1x` `30/30/0/18/30 → 31/31/0/18/30`; `vk1x_near` `30/30/30/18/29 → 30/30/28/18/29`; `vk4x_near` `31/31/31/18/30 → 31/31/29/18/30`; `vk4x_bilin3d` `31/31/29/18/30 → 30/30/30/18/29`; `vk4x_bilin_a16` `31/31/29/18/30 → 31/31/30/18/30`. `avgRun` at `vk4x_bilin3d` includes the w1 first-sample startup outlier (156,911 µs) under the full-log rule.
- **Conclusion:** full-log means show Wave 1 lowered `recordUs` by **5.8% at `vk1x_near`**, **11.3% at `vk4x_bilin3d`** and **14.0% at `vk4x_bilin_a16`**, and `submitUs` by **7.1%/12.1%/12.4%** on those same modes; `vk4x_near` rose slightly (**+2.9% `recordUs`**, **+5.1% `submitUs`**). Zero visual regressions on stationary surfaces; horizontal shifts on Natalie's moving arms in `ae_w1_vk4x_bilin3d` are authentic 480i interlaced combing. FPS did not improve because the two real walls remain for Wave 2: (1) `GPU::finishPendingRender()` blocking ~6.9–7.2k times/s (`214,188` final cumulative waits over 30.9 s ≈ 6.9k/s at 1x Near / `1,863.2 ms` final cumulative) solely to read analytical `textureCycles`/`textureBlendPixels`, and (2) filtered MRT + 2-pass alpha + `draw_filtered.frag` (42–52% GPU busy, 70.7–109.9 ms full-log mean per 1 s stats window `queuePresentUs`). At `vk4x_bilin_a16`, `finishWait` final cumulative is only 60.9 ms because the GPU thread stalls in `queuePresentUs` enough for the renderer worker to complete queued work before the timing sync. Phase 5 (GP0 A0h 24bpp upload sync/mirror) is deferred to Wave 3.
- **M1 timing note:** Wave 1's M1 barrier fix landed **after** the `216429` APK (`a424b7afad9d9ef0da917cb8766a0d05fae5481797dfd5354d48a3c1ab203512`) was benchmarked; the host checks above are on the post-M1/m1/m3 tree. Wave 2/2b subsequently provided the fresh APK rebuild/re-check at `versionCode 216430`.

### 2026-12-25 Task 64 Tier 2 Phase 2b: 2x–4x dual-resolution Vulkan PS1 GPU and PS1-only UI

Branch `feat/ps1-gpu-vulkan` (base `37bab9bb04404e0606858deeb914abb73e21a947`); later committed
and superseded in the Track 5/5b progression. Defaults remain **Software / 1x** (later
RP6-validated in the `216410` → `216411` progression).

- **Dual-resolution architecture (`ares/ps1/gpu/vulkan.cpp`, `renderer.cpp`,
  `shaders/{hires,prepare}.{vert,frag}`, `scan.frag`, `present.frag`):** canonical 1× 1024×512
  `u32` VRAM remains authoritative for CPU readback, texture/CLUT fetches, 24bpp/FMV scanout and
  save-state bytes; at `scale == 1` no hi-res target is allocated and all 63 baseline goldens
  match byte-for-byte. For `scale ∈ {2,3,4}`, a device-local `R32_UINT` `(1024*N)×(512*N)`
  storage-image target (32 MiB at 4×) plus an 8 MiB `R8_UNORM` dummy attachment is allocated and
  checked against `maxImageDimension2D`, `maxFramebufferWidth/Height`, `maxViewportDimensions`
  and `R32_UINT` storage/transfer support; limits clamp 1–4 and allocation failure falls back to
  1× with a notice. A 256-bit 64×32-pixel tile ownership map tracks hi-res-owned VRAM; newly
  claimed tiles are prepared by a nearest-upscale pass from canonical VRAM before the N× draw.
  Triangles/quads/lines/rectangles re-rasterize at true N× resolution with 16.16 fixed-point
  Gouraud/texture gradients, nearest PS1 texel/CLUT sampling, texture windows/error mask,
  source-aligned dither, all four semi-transparency modes and mask bits against the N×
  destination, while the original 1× span pass still updates canonical VRAM exactly. CPU A0h/DMA
  uploads, `fillRect` (02h) and `copyRect` (80h) wrap-aware invalidate touched tiles; save-state
  restore, software fallback and Run-Ahead suspension clear ownership. 15bpp scanout at N>1
  renders a view-only N× image (e.g. 640×448 at 2×, 1280×896 at 4× for 320×224) compositing owned
  tiles from the N× target with canonical 1× VRAM elsewhere; 24bpp always reads canonical VRAM.
  Dynamic scan extent/staging and `shot()` return clean RGBA frames at every scale.
- **R2 review fixes:** every lost/failed path now calls `failDevice()` (surface/swapchain
  teardown safe on a lost device, hi-res target freed) and suspend paths disconnect the surface
  unconditionally; `ensureScanExtent()` reallocates transactionally into local handles (old valid
  canvas kept on failure, no permanent `scanUnsupported` latch); `maxInternalScale` accounts for
  PAL 480i `576*N` rows and `R32_UINT` transfer-src; the hi-res target is freed while Software or
  Run-Ahead > 0 is active and restored from `desiredScale` on return; ADB override values publish
  before their release flags; dead shader/descriptor alias code removed; `EmulationMenu` reuses
  `showPs1VideoSettings()`. Regression tests cover PAL limit clamps, 4×↔Software and Run-Ahead
  target release/restore and injected transactional scan-extent failure recovery.
- **Live switching and Android window handoff:** `option("Internal Resolution")` /
  `PlayStation::setInternalResolution` clamps 1–4 and drains/recreates the N× target preserving
  canonical VRAM; `vulkanSuspendForSoftware()` syncs VRAM back to CPU and destroys the
  `VkSwapchainKHR`/`VkSurfaceKHR` (device idle) before Software can lock the shared
  `ANativeWindow`; `vulkanResumeForRenderer()` respects the Run-Ahead > 0 Software gate,
  re-uploads canonical VRAM and reconnects the retained window. `PhobosRunner` applies live
  renderer/resolution updates at frame boundaries under `runMutex`+`windowMutex`, resets CPU host
  geometry on handoff (`PhobosHost::forgetWindowGeometry`), always supplies the PS1 host Vulkan
  loader, and honors `debug.phobos.ps1.renderer` / `.internal_resolution` overrides until unload.
  The `drain retiredAcquireSemaphores` cleanup now also runs inside `destroySwapchain()` after
  device idle.
- **PS1-only UI/settings:** `ps1_renderer` (`"Software"` default / `"Vulkan"`) and
  `ps1_internal_resolution` (1 default–4, clamped) in `SettingsStore`/`MainViewModel`/`PhobosCore`/
  `PhobosJNI`/`PhobosRunner`, with `util/Ps1Video.kt` helpers. Renderer and Internal Resolution
  rows sit strictly inside the PlayStation-only pause-menu block; Internal Resolution is disabled
  with a Vulkan-only explanation when Software is selected, and Run-Ahead notes it uses Software.
- **Verification:** `ps1-gpu` Software 5,310/5,310; Vulkan **6,695/6,695** (63/63 goldens
  byte-exact at 1×; new tests: canonical parity at 2×/3×/4×, 4× diagonal subpixel edge proof,
  dual-res upload + hi-res overlay + A0h invalidation, fill/copy tile handling, textured/semi/
  mask hi-res output, 24bpp canonical scanout, `shot()` at 2×, live 1×→2×→4×→1× and
  Software↔Vulkan switching, clamping, Run-Ahead gate, save-state wire/restore ownership).
  **Khronos validation layer** (`VK_LAYER_PATH` from host Android SDK emulator,
  `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`): **0 validation errors** across the full
  `ps1-gpu --vulkan` run (6,695 checks). `.github/scripts/check-ps1-shaders.sh`: glslang 16.7.0, 12/12 SPIR-V
  modules valid for Vulkan 1.0 (source hash, byte-for-byte recompile, `spirv-val`).
  `ps1-runahead` **238/238** Software and Vulkan, and 238/238 at `PHOBOS_PS1_GPU_SCALE=2`/`=4`,
  exact `4,421,117` B captured / `4,421,658` B full state; `ps1-recompiler` 162/162;
  `ps1-controller` 95/95; desktop `ctest` 13 (12 passed + `sgb-owner-files` skipped).
  **Clang 23.1.7 ASan+UBSan** (`-O1 -g -fsanitize=address,undefined -fno-sanitize=function
  -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm -asan-stack=0`): `ps1-gpu`
  Software 5,310/5,310 and Vulkan 6,695/6,695, `ps1-runahead` 238/238 (Software, Vulkan 1× and
  4×), `ps1-controller` 95/95 — zero ASan/UBSan findings; LSan only the pre-existing 12×128 KiB
  `MemoryCard` `Writable` leak and RADV driver allocations (2×128 B `ps1-gpu`, 6×128 B
  `ps1-runahead`, no Phobos frame); ASan build dir removed immediately. **Android:** both JVM
  suites each **112 suites / 864 tests / 0 failures / 0 errors / 0 skipped**; release APK
  `app-modern-release.apk` 41,522,097 bytes, SHA-256
  `1c58b3ddac67cc2cc23fe63bde85d8013ae3a81760c681c931928ca8eba1428f`, versionCode `216407`,
  versionName `2.4.0-696-g37bab9bb0`, embedded `lib/arm64-v8a/libphobos_android.so` 21,659,168
  bytes SHA-256 `2d37b778667765339b0e226524fa1c2d836db729cf9972e12b7185731b03fddb` GNU Build ID
  `60b2b251931fcf7e01fc375d3d1df318e7e6a51f` (no Gradle daemon left). **Limits:** default stays
  Software/1×; Vulkan 1×–4× and live switching were later RP6-validated in the Track 5/5b
  progression (`216410` → `216411`); accurate per-dot scanout stays CPU.

### 2026-12-25 Task 64 Tier 2 Phase 2a: opt-in 1x byte-exact Vulkan PS1 GPU and direct Android swapchain

Branch `feat/ps1-gpu-vulkan` (base `0df5e2214`; R2 fixes, later committed as `37bab9bb0` and
superseded by Phase 2b/Track 5/5b, RP6-validated at `216411`). Default renderer remains
**Software**.

- **Backend (`ares/ps1/gpu/vulkan.cpp`):** isolated `ares::PlayStation::GPUVulkan` with its own
  `VK_NO_PROTOTYPES` dynamic loader/instance/device/queue (no volk/parallel-RDP/PSP collisions).
  Authoritative VRAM is a device-local `u32` storage buffer (1024×512 pixels, low 16 bits per
  pixel) so core Vulkan 1.0 storage buffers suffice (no optional 16-bit storage/shaderInt16);
  the device enables `fragmentStoresAndAtomics` and only enables `VK_KHR_swapchain` when Android
  surface extensions are available. Texture and CLUT caches are GPU shadows mirroring the
  software caches (tags/data, tags-only invalidation preserving data words, misses/loads
  refreshed from VRAM, stale-entry eviction detection falls back to Software). Shaders: 8 GLSL
  modules (`draw/cache/scan/present`) compiled reproducibly by `compile.sh` with **glslang
  16.7.0**, Vulkan 1.0 target, validated by `.github/scripts/check-ps1-shaders.sh` (source
  SHA-256, byte-for-byte recompile, `spirv-val` 8/8 valid). CPU keeps the exact 20-bit
  geometry/clipping/edge/span setup; the fragment shader performs exact integer
  Gouraud/modulate/4×4 dither/4-8-15bpp CLUT fetch/texture window/error mask/raw/mask-bit/
  semi-transparency formulas. Self-overlapping render-to-texture, CPU-fill-active draws,
  stale-cache eviction cases, forced check failure, runtime device loss, and Run-Ahead > 0
  automatically fall back to the exact Software path (GPU state materialised/re-uploaded at the
  boundary; zero Vulkan state in save states).
- **R2 synchronization, transaction and lifetime fixes:** the draw render pass has a global
  (non-`BY_REGION`) subpass self-dependency with `ALL_COMMANDS` stage scopes and
  `SHADER_WRITE -> SHADER_READ|SHADER_WRITE`; `emitBarrier()` uses the identical stage/access/
  flags (ALL_COMMANDS is the validation-clean global superset; explicit fragment self-dependency
  without `BY_REGION` is rejected by VUID-srcSubpass-02243). `presentScan()` and
  `renderScanOffscreen()` always emit a fragment write→read visibility barrier before the scan
  pass even without CPU uploads. `Renderer::synchronize()` always waits `flushedSequence` after
  its completion fast path. `tryExecute()` snapshots timing, cache/CLUT tags, staleness, dirty
  rows and batch state and commits CPU state only after all fallible GPU recording/flush calls
  succeed; failures roll back partial ops/spans/pending blends before exact Software fallback.
  `System` retains its `ANativeWindow` reference under `windowMutex` across replacement and
  unload/destruction; the backend destroys surface/swapchain before releasing the old window,
  null-checks partial-init device teardown, and uses atomic presentation/failed/surface/shot
  flags. `PhobosRunner` holds `runMutex` across `presenting()/settle()/shot()`. Persistent
  `makeSurface()`/`makeSwapchain()` failures set `surfaceFailed` (reset on a new window),
  passthrough is enabled only after a successful present, non-sRGB swapchain formats are
  preferred, and aborted post-acquire present paths retire/rotate the signaled acquire semaphore,
  reset the command buffer and restore dirty upload flags. The screenshot comment now documents
  RGBA byte order (`0xAABBGGRR`, R in the low byte).
- **Save states:** `gpu.serialize` materialises cache data too; Vulkan and Software wire bytes are
  identical for the same state, and both restore directions continue identically. `ps1-runahead`
  run with `PHOBOS_PS1_GPU_RENDERER=vulkan` passes 238/238 in both interpreter/JIT cases with
  the exact `4,421,117` B captured state and `4,421,658` B full snapshot sizes.
- **GPU scanout + direct Android present:** `scan.frag` reproduces the exact full 2812×576
  non-compact Screen canvas (15/24bpp, dotclock dividers 10/8/5/4/7, display disable, interlace
  fields, persistent untouched pixels); `present.frag` aspect-fits nearest-sampled output into the
  swapchain with the frontend colour conversion. Offscreen GPU vs Software canvas parity is
  byte-exact in 10/10 cases (15/24bpp, all dividers, disable, interlace fields). `PhobosRunner`
  wires `debug.phobos.ps1.renderer=vulkan|software` (default software), `.failcheck`, core
  `vulkanLoader()/window()`, bypasses `ANativeWindow_lock/unlockAndPost` while presenting, keeps
  the input-latency present hook and `settle()/shot()` pause screenshots, uses MAILBOX preferred
  (FIFO fallback) with one frame in flight, swapchain rebuild on OUT_OF_DATE/SUBOPTIMAL/resize,
  lifecycle surface drop/recreate and Software fallback on device loss. Also fixes Track 2's
  release/acquire ordering of the PS1 analog override value/flag pair.
- **Host parity/tests:** all **63 baseline goldens unchanged and byte-exact in both modes**;
  Software `ps1-gpu` 5,310/5,310 checks, **Vulkan `ps1-gpu` 5,485/5,485 checks** (dedicated
  feature parity vs Software, scanout parity, wire/cross-load parity, Run-Ahead 1/2 fallback and
  re-enable, simulated device-lost and forced start-up-check-failure fallbacks, plus new
  synchronize-flush and injected record-failure rollback tests). **Khronos Vulkan validation
  layer** (loaded from the host Android SDK emulator layer via `VK_LAYER_PATH`,
  `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`): **0 validation errors** across the full
  `ps1-gpu --vulkan` suite; output is two RADV non-conformant warnings plus `ps1-gpu: 5485 checks,
  0 failed`. Host benchmark (RX 9070 XT RADV Vulkan 1.4, 200 × ~198.5k-pixel draws): Software →
  Vulkan `triangle<12>` 4bpp 191.42 → 110.47 ms (1.73×), 8bpp 190.92 → 110.84 ms (1.72×), 15bpp
  177.17 → 112.74 ms (1.57×), `triangle<6>` 4bpp 188.08 → 109.39 ms (1.72×), `triangle<8>` shade
  52.22 → 2.03 ms (26×), dither 68.77 → 2.25 ms (31×); textured draws are bounded by the CPU
  cache-miss/tag simulation needed for exact `textureCycles` goldens. lavapipe not installed on
  this host (unavailable); desktop `ctest` 13 tests (12 passed + `sgb-owner-files` skipped);
  `ps1-recompiler` 162/162; `ps1-controller` 95/95; `ps1-runahead` 238/238 both modes.
- **Build/sanitizer/Android results:** Clang 23.1.7 ASan+UBSan (`-O1 -g -fsanitize=address,undefined
  -fno-sanitize=function -fno-sanitize-recover=undefined -fno-omit-frame-pointer -mllvm
  -asan-stack=0`, `ASAN_OPTIONS=detect_stack_use_after_return=0`): `ps1-gpu` Software
  5,310/5,310, `ps1-controller` 95/95, `ps1-runahead` 238/238 (Software and Vulkan) with zero
  ASan/UBSan findings; LSan suppresses only the pre-existing 12×128 KiB
  `ares::PlayStation::MemoryCard::MemoryCard` leak (`Writable` has no destructor), plus in
  Vulkan-mode runs RADV driver allocations of 2×128 B (`ps1-gpu`) and 6×128 B (`ps1-runahead`)
  in an unknown module from `realloc` with no Phobos frame; the ASan temp build directory was
  removed immediately after the runs. `.github/scripts/check-ps1-shaders.sh` (glslang 16.7.0)
  recompiles shaders byte-for-byte and `spirv-val --target-env vulkan1.0` accepts 8/8 modules.
  Android: `:app:testLegacyDebugUnitTest` and `:app:testModernDebugUnitTest` each **110 suites /
  858 tests / 0 failures / 0 errors / 0 skipped**; `:app:assembleModernRelease` (NDK
  28.2.13676358 / r28c) `app-modern-release.apk` **41,491,661 bytes**, SHA-256
  `5b4b856d2ba67ef683f569a243c14bf3d33f714482411018e1d9ff50344cf2f0`, versionCode `216406`,
  versionName `2.4.0-695-g0df5e2214`, embedded `lib/arm64-v8a/libphobos_android.so` 21,576,624
  bytes, SHA-256 `5f3ffa14516e47e8c0dc59eb9266bfdb44e7f3c697d527159d4fc129549797f2`, GNU Build
  ID `1e3d7b59ff085d64c695d5157568a43fba4a6041`; no Gradle daemon left.
- **Limits:** 1× exact only in the original entry, accurate per-dot scanout stays CPU, default
  Software; RP6 Adreno 740 visual/FPS/latency validation was later completed in the Track 5/5b
  progression (`216410` → `216411`), covering Phase 2b's 1×–4× scaling and PS1-only UI/settings
  above.

### 2026-12-24 Task 64: PS1 GPU Tier 1a and Tier 1b

Host-only optimization of the PS1 software GPU (`ares/ps1/gpu`, `ares/ps1/dma/dma.cpp`); no device
or FPS claim. Milestone 0/Tier 1a added a deterministic golden parity harness (`tests/ps1-gpu`;
all 63 baseline goldens unchanged), gated statistics (`PHOBOS_PS1_GPU_STATS=1` / Android
`debug.phobos.ps1.gpustats`, which also redirects core stderr), hybrid bounded-spin +
`std::atomic::wait` renderer synchronize, per-draw completion, exact chunked `stepFill`, deferred
render snapshots, invariant hoists and a single-channel DMA fast path: 200 full 1 MiB fills fell
from 93–96 ms to 4.3–4.4 ms (~21×), 1M no-op GP0 words 4.4–5.0 → 2.5–2.6 ms (~1.8×). Tier 1b
removed the 192 KiB `Color` table for inline bit-exact `Color::from16()` (exhaustively checked
over 65,536 inputs), specialized rasterizer spans by texture depth/semi-transparency/dither/mask
with hoisted state and packed modulation/clamp/to16, added a no-wrap `writeSpan` fast path with
the exact 17-pixel lookahead, incremental 20-bit edge stepping, and ARM64 NEON/portable 8-pixel
15/24bpp compact scanout with wrap splitting, divider expansion and `readRGB24`.
`ps1-gpu`: 5,310 checks (3,331 differential rasterizer cases + 30 scanout checks), 10/10 runs,
ASan+UBSan clean. Host microbenchmark (x86-64 release, same host, clean `d124d25ef` vs Tier 1b):
`triangle<12>` 4/8/15bpp 1.85–1.96×, `triangle<6>` 1.72×, `triangle<8>` shade 6.42× / dither
4.86×, compact scanout 15/24bpp 2.62×/2.41×. `Thread::synchronize`/`SyncQuantum` cadence is
unchanged; RP6 measurement, cadence changes and Vulkan GPU offload remain open.
