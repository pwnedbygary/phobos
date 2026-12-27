# Phobos implementation plan — canonical roadmap and status

**Last reconciled: 2026-12-27** against master `091c3d82a` plus branch `feat/ps1-gpu-vulkan` at
`a278f6e7e` (`versionCode 216412`; uncommitted Track 6b; Track 5/5b validated at `a75a4f1f9`,
`versionCode 216411`).
This is the authoritative current
roadmap: what is open, what is deferred, and what has shipped. It is deliberately compact; the
dated September–October 2026 essays, the former 1,874-line plan and the task archive
(`docs/implementation-history.md`, since deleted) are preserved in git history. A historical
report is not fresh verification, and an open task is not authorization to change code.

## How to use this plan

1. Read root `AGENTS.md` and [development-process.md](development-process.md) before any change.
2. Use this document for current status, priority, disposition, prerequisites and stop
   conditions.
3. Use [performance-audit.md](performance-audit.md) for the measurement methodology, the
   accuracy-vs-speed defaults and the ranked open performance items.
4. Use [handoff.md](handoff.md) for the current state summary and recent milestones; git history
   is the archive for everything older.
5. Update this plan, the audit and the handoff **in the same change** (root `AGENTS.md`,
   "Documentation maintenance & hygiene").

## Current evidence boundary

By kind of evidence, as of this reconciliation:

- **Implemented on master:** the cores, the Android app and the desktop shell as
  [handoff.md](handoff.md) and the per-system docs describe them. Some of it CI only builds: CI
  never launches the desktop packages or installs the APKs; device and desktop runs are recorded
  by date in the handoff and the per-system docs.
- **Checked on CI's hosts:** Android Build builds both flavors' release APKs and runs both
  flavors' JVM unit tests; Desktop Build packages Linux, Windows and universal macOS and runs
  `ctest`; PSP Core Tests run `tests/allegrex` and `tests/psp` (the GPU's on lavapipe) with the
  address and undefined-behavior sanitizers on changes to its paths; the PSP Shaders workflow
  recompiles every shader against the pinned glslang 16.6.0. Not yet in CI: any test run on
  ARM64, and a desktop package launched.
- **Measured on the RP6, dated:** the N64 profiling and its changes from 2026-09-25 on and the
  December 2026 4x upscaling work (the
  [audit](performance-audit.md#n64-what-made-it-slow-and-what-shipped-2026-09-to-2026-12)); the
  PSP core's speed on the RP6 in many of its parts (recorded in `docs/psp-core.md` part by part,
  gathered in [psp-gpu-renderers.md](psp-gpu-renderers.md#speed)).
- **On branches:** open PRs and branches the handoff names; not master until merged.
- **Proposed:** the ranked roadmap below and the
  [test plan's open packages](#test-and-performance-plan-2026-10-13--status).

The user-supplied reference for any matched comparison is
[mupen64plus-ae-turnip](https://github.com/pwnedbygary/mupen64plus-ae-turnip) stable tag `v336`
(resolved read-only to `dc955483a97daa99cb1f9db06e2334464fa1664d`; debug/DD branches excluded;
upstream [ares](https://github.com/ares-emulator/ares) is context, not a drop-in reference). A
matched Phobos/v336 comparison (attested APK identities, device, driver, ROM, scene, settings and
traces) has still not been made, and no overall speedup or parity is claimed.

## Non-negotiable safeguards

- **Measure before changing a hot path.** Do not claim a speedup from source inspection, FPS
  anecdotes, a different emulator, or an unpaced run.
- **Preserve timing defaults and guest-cycle policy.** The historical 60-FPS floor is a
  compatibility requirement, not permission to overclock or alter timing.
- **SyncFull is not eligible for a blind async bypass.** The user-authorized opt-in *Asynchronous
  RDP* setting (N64 Experimental, default off) drains the GPU before state save/load and reset.
  Any further async proposal first audits DP interrupt ordering, live/hidden RDRAM visibility,
  framebuffer reads, readback barriers, reset, state save/load, quit/reload, unload/abandon and
  timeout ownership.
- **RSP SIMD is not a proven native-NEON advantage**, and **presentation is not a proven
  reference advantage**: inspect the exact release objects and measure each stage separately
  before proposing an instruction rewrite or a path redesign.
- **Never acquire `vulkan.mutex` in an abandon path.** Preserve race-free framebuffer ownership
  and DP interrupt order.
- **No blind timing, cache-coherency, renderer or RSP replacement.** Profiling must be bounded,
  opt-in and overhead-tested; preserve normal release behavior.
- Do not uninstall, clear app data, overwrite unbacked saves, or publish ROMs, firmware, keys,
  raw captures or diagnostic binaries without explicit authorization.
- **Task #4, audio-buffer drain reuse, is cancelled.** It is not authorized and must not become
  the next automatic change. Reopen only with explicit scope and measurements.

## Open tasks

### Active open items

| Task | Area | Status, next step and stop conditions |
|---|---|---|
| **63** | PS1 R3000 recompiler | **Shipped 2026-12-24** (branch `perf/ps1-r3000-recompiler`): block-level R3000A SLJIT recompiler with interpreter fallback, `CodeMemory = 64_MiB`, inline RAM/scratchpad loads/stores, SMC/section invalidation and exact GTE/mulDiv/icache timing parity; PS1-only `CPU Recompiler` toggle default ON (`debug.phobos.ps1.recompiler` override). `ps1-recompiler` 162 checks; RP6 paired A/B +37.3% (*Ape Escape*) and +84.1% (*Metal Gear Solid*) median FPS over the interpreter. Reset System now applies the setting too (2026-12-25). [Handoff](handoff.md#ps1-r3000a-sljit-recompiler--task-63-2026-12-24), [audit](performance-audit.md#2026-12-24-task-63-ps1-r3000a-sljit-recompiler-rp6-ab--simpleperf). |
| — | PS1 reset recompiler, async memory cards, latency | **Implemented 2026-12-25 on branch `fix/ps1-reset-memcard-latency` and RP6-checked on build `76d89978f` (`versionCode 216401`).** Reset System applies `ps1RecompilerSetting` under the `debug.phobos.ps1.recompiler` override (OFF→ON→OFF verified); PS1 memory-card disk writes run on a background writer with latest-wins jobs (`checkCards=0.0ms` during MGS boot; `Saves` thread 19381); PS1-only pre-run frame delay (estimated run cost + 1.5 ms margin, zero backoff on spikes); `AudioDiag` atomic snapshot + smoothed avg (`avg=25%`, zero play xruns); gated `PS1 Stall` log for >250 ms `run()`/card-check spikes under `debug.phobos.ps1.stats=1` pinned MGS boot stalls of 4.32 s + 8.72 s = 13.04 s to `nall::vfs::cdrom` CHD preload (now fixed on `fix/cdrom-chd-on-demand` below). Audio buffer target/ring and `ares::Video::Threaded` left unchanged. [Handoff](handoff.md#ps1-reset-recompiler-async-memory-cards-latency-and-boot-stall-audit-2026-12-25), [audit](performance-audit.md#2026-12-25-ps1-reset-memcard-and-latency-follow-up). |
| — | VFS CD-ROM CUE wait / CHD boot stall | **Implemented 2026-12-25 on branch `fix/cdrom-chd-on-demand`, RP6-validated at `0fc4c4e57` (`versionCode 216402`).** `wait()`/`advanceLoadOffset()` serialize state under `_mutex` (fixes the ARM64 lost-wakeup race); CUE preload/layout and `.sub`/`.sbi` overlays byte-identical; `loadChd()` decodes requested LBAs on demand via `CHD::read(lba)` with a 16-sector cache and 4-hunk LRU cache, keeps only the compact 96-byte/sector subchannel buffer, and materializes `_image` only for `data()`/`write()`. New `tests/cdrom` (`vfs-cdrom`) 133 checks (ASan+UBSan). **RP6 proof:** MGS Disc 1 cold boot (387 MB CHD on microSD, Interpreter FF) had 0 `PS1 Stall:` lines (was 4.32 + 8.72 = 13.04 s), 0 audio xruns (was 2), Konami at ~6 s (was ~19 s), 473–499 MB RAM (was 1,158 MB, −685 MB), 181–194 FPS (interp) / 215–392 FPS (JIT; `Konami` 291.1 FPS at t=6s, `Alaska - Bering Sea` 250.5 FPS at t=11s); Ape Escape 0 stalls, 437.6 FPS peak, 462–471 MB RAM, crisp visuals; all `debug.phobos.*` cleared, Carousel restored, saves preserved. Still uncommitted for independent review. [Handoff](handoff.md#vfs-cd-rom-cue-wait-race-and-chd-on-demand-decoding-2026-12-25), [audit](performance-audit.md#2026-12-25-ps1-reset-memcard-and-latency-follow-up). |
| — | PS1 input/audio latency, sync present and Run-Ahead | **Committed `6023be73f` + `adaca5699` and RP6-validated (`versionCode 216403` / `216404`); Run-Ahead JIT retention R2 fix RP6-validated at `0f60321b1` (`versionCode 216405`).** Android AAudio low-latency callback live (`AUDIO_OUTPUT_FLAG_FAST successful`, `bufferSize=384` / 8.0 ms vs ~128 ms, `ring avg=25–28%`, `xruns=0`, `cbUnderruns=0` steady play), PS1 `sync_video=1` + adaptive frame-delay hit `59.9–60.0 FPS`, `Over20ms=0`, `avgFrameDelayUs=7.4–8.3 ms`. Serializer bulk-copy (`adaca5699`) cut RP6 snapshot cost `avgSerializeUs 14,200 -> 266–388 us`, `avgUnserializeUs 9,050 -> 274–456 us` (`23.2 ms -> ~0.58 ms`, ~40×). `versionCode 216404` exposed four Run-Ahead JIT bugs (`ra1_sync1` 54.7 FPS full-cache wipe, `ra2_sync1` 5.2 FPS libco JIT return-address UAF, pre-emit budget spiral, sticky `writeQueue.stalled`); the fix defers code-pool release while a compiled frame/Run-Ahead stack is live, keeps `writePages` null while pinned and rebuilds clean pages once the frame exits, retains only verifiably unmodified look-ahead blocks, derives restored `writeQueue.stalled` from the queue, refuses over-budget emits before `beginFunction()`, sizes `cyclesAt[MaxBlock + 2]` for the UBSan bounds, de-duplicates CPU unload/power lifetime resets, and spans the runner `LookAheadGuard` over the look-ahead loop. Host: `ps1-runahead` 238/238 (state size unchanged `4,421,117` B, incl. real Event::Frame suspended same-page SW page-table regression), `ps1-recompiler` 162/162, `ctest` 11 passed + 1 skipped, Clang 23.1.7 ASan+UBSan clean (pre-existing `MemoryCard` `Writable` LSan leak suppressed). Android on this uncommitted tree: `:app:testModernDebugUnitTest` 838 tests / 0 failures / 0 errors / 0 skipped across 106 suites; `:app:assembleModernRelease` `app-modern-release.apk` 41,415,501 bytes, SHA-256 `dbc68913b090fd9fbb7e407fa32507c85d54a7ee619ab0f2c1ec763007c9fd94`, versionCode `216404`, versionName `2.4.0-693-gadaca5699`, `lib/arm64-v8a/libphobos_android.so` Build ID `7248dbc8017e0dfd3954b680e1c79592343a0613` (NDK 28.2.13676358 / r28c). **RP6 validation at `0f60321b1` (`versionCode 216405`):** Ape Escape RA0/1/2 `59.90/55.25/37.38` FPS (JIT `resets=0, icacheClears=0`, emits bounded; software-GPU compute-bound so RA1/2 miss 60 FPS, `cbUnderruns 609/2,162`, `xruns=0`); Metal Gear Solid `59.88/59.90/59.90` FPS (`Over20ms 11/0/0`, `xruns=0`, `cbUnderruns 14/0/0`, RA `60.0/s`); display baseline measured old 120 → 60 Hz mode downshift (SF present 16.714 ms, modes 120.00001/60.000004 Hz). Next: Task 64 Tier 2 Vulkan PS1 GPU; Track 2 below. [Handoff](handoff.md#serializer-bulk-copy-fast-path-and-run-ahead-jit-retention-2026-12-25-committed-adaca5699-branch-fixps1-runahead-jit-retention), [audit](performance-audit.md#2026-12-25-serializer-bulk-copy-fast-path-and-run-ahead-jit-retention-committed-adaca5699-branch-fixps1-runahead-jit-retention). |
| — | PS1 end-to-end input latency and controller feel (Track 2) | **Committed `0df5e2214`; RP6-validated at `versionCode 216406`.** DualShock per-axis sensitivity default **133%** (100–150%), deadzone default **0%** (0–30%), exact neutral 128, no circular clamp; PlayStation-only live `DualShock` menu items Analog Sensitivity / Analog Deadzone / Analog in Digital Mode (default on, digital-mode stick→D-pad with opposite-axis safety; analog mode zero ghost D-pad), persisted (`ps1_analog_*`) and ADB-overridable (`debug.phobos.ps1.analog_*`). Allocation-free input path, JNI dedupe, PS1 high-refresh integer-multiple `DisplayRefresh` default ON for PlayStation with `debug.phobos.display.prefer_high_refresh=0|1`. Host: `ps1-controller` 95/95, `ps1-runahead` 238/238, `ps1-recompiler` 162/162, ctest 13 (12 passed + skipped), Clang ASan+UBSan clean. **RP6 `216406`:** 120 Hz locked all 20/20 samples (zero mid-boot downshift; `AvgFrameTime 4.767 ms` vs `15.547 ms` at 60 Hz, SF period `8.333 ms` vs `16.667 ms`, `Over20ms=0`, 0 xruns); hybrid wait 0 vs 500 µs measured no benefit (kept opt-in default 0); input→present median `15.6 ms` button-press RA0 / `10.6 ms` RA1; PS1 pause menu shows 133%/0%/analog-in-digital, non-PS1 pause menu zero PS1-token leakage; 0 crashes/ANRs; 15/15 PS1 states + 5/5 GB states hash-identical, properties cleared. |
| — | Android unbuffered input, touch haptics, sustained DualShock/N64 rumble and analog fallback (Track 4a) | **Committed `6035eb57d` on base `14a1a82f6`, device-validated on RP6 in `216409`–`216411` (R2 review fixes applied).** API 30+ `View.requestUnbufferedDispatch` with class-only mask `0x13` (joystick\|pointer\|button; never `SOURCE_GAMEPAD`), clean `SOURCE_CLASS_NONE` clear on leave/pause/destroy; API 26–29 touch-only `ACTION_DOWN`/`ACTION_MOVE` per-event dispatch with attached-window guard and explicit activity-resumed tracking; touch haptics moved to a coalesced background `HandlerThread` with synchronous JNI push still first and closed guard; native packed strong/weak rumble (`getRumbleMotors()`, `getRumbleState()` compatible, cleared on pause/reset/unload) polled at ~60 Hz with sustained `repeat=0` waveform (75% strong / 25% weak combined amplitude, significant-change restarts, immediate zero/pause cancel), API 31+ gamepad `VibratorManager` dual/single-motor routing with handheld fallback, per-motor restarts and guarded discovery/refresh resets, PS1 no longer gated on `ps1AnalogMode`; analog-only L2/R2 fallback (`AXIS_LTRIGGER`/`BRAKE`, `AXIS_RTRIGGER`/`GAS`, 0.35 press / 0.25 release, OR-safe with keycodes, respects `consumedHotkeyKeys`) and RX/RY right-stick fallback (including axis-bound digital buttons) when Z/RZ ranges are absent, zero per-event allocations; unused `lastRumbleOnTime` removed and device cache cleared on reset. Evidence: desktop `cmake --build build/linux-x64 -j4` 13 R2 steps; `ctest` 13 (12 passed + `sgb-owner-files` skipped); `phobos-desktop-tests` 220, `ps1-controller` 95/95, `ps1-runahead` 238/238 Software/Vulkan, `ps1-recompiler` 162/162, `ps1-gpu` 5,310/5,310 Software and 6,695/6,695 Vulkan; Android JVM 114 suites / 882 tests / 0 failures / 0 errors / 0 skipped each flavor; `app-modern-release.apk` 41,533,481 bytes, SHA-256 `a1258d5f44cd6abb4d4eb9723b86a36cde7709a88ebd5f613cee8d9f3efaa7d5`, versionCode `216408`, versionName `2.4.0-697-g14a1a82f6`, embedded `libphobos_android.so` SHA-256 `92e7326ff3826468be40fd0fc1d71a24e226a90071af7b05329764ff0cc2b058`, Build ID `5ed07d7e4b7c0c66b653b84f1ffba3c19a95e4c0`; device-validated on RP6 in `216409`–`216411`. [Handoff](handoff.md#track-4a-android-unbuffered-input-off-path-touch-haptics-dual-motor-rumble-and-analog-fallback-2026-12-25-branch-featps1-gpu-vulkan), [audit](performance-audit.md#2026-12-25-track-4a-android-unbuffered-input-off-path-touch-haptics-dual-motor-rumble-and-analog-fallback). |
| **64** | PS1 GPU off-CPU / Vulkan | **Milestone 0 + Tier 1a/1b (2026-12-24, branch `perf/ps1-gpu-tier1`):** golden parity harness (`tests/ps1-gpu`; all 63 baseline goldens unchanged), gated stats, hybrid renderer wait/chunked fill, specialized rasterizer and ARM64 NEON compact scanout. **Phase 2a R2 (`37bab9bb0`) / Phase 2b (`14a1a82f6`):** opt-in byte-exact Vulkan PS1 backend, GPU scanout, direct Android swapchain, PS1-only Renderer/Internal Resolution UI; 1x–4x live switching. **Track 5 (`80568b77a`, `versionCode 216410`)** replaced the CPU-span/SSBO renderer with hardware triangle + color-attachment rendering (14 SPIR-V modules, lazy tile resolves, dual-source/two-pass semi blending, stencil mask, compute unpack, direct 15/24bpp present). **RP6 progression `216409` → `216410` → `216411`:** `216409` (SSBO-span) paced ~30–32 FPS and FF 41.1/37.5/37.3 FPS with Vulkan 1x latency 65.32 ms; `216410` reached locked 59.89 FPS, fixed 1x 4:3 and cut latency to 19.34 ms, but exposed 2x/4x stale-filter black holes (42–47% pixels missing) and +3.65 ms/frame CPU overhead (FF 136.05/127.43/131.89 FPS). **Track 5b (`a75a4f1f9c448c100e1db0bab7a7129e2d57d3d3`, `versionCode 216411`)**: single Nx target (exact canonical planes + PS1 coverage at subpixel (0,0), true Nx edges elsewhere; resolve samples (0,0) so canonical VRAM/save states stay byte-exact), push-key `(scale << 8) | filter` (no stale filter collision), draw batch + present recorded into one submission on the presenting thread after `synchronizePending()` with duplicate-present skip, `vk_stats` breakdown (`recordUs submitUs presentSubmitUs syncWaitUs scanoutSkip presentSkip`), sync-validation hazard fixes. **RP6 Adreno 740 `216411` live validation (Turnip Adreno 740, 120.00001 Hz locked, `mActiveModeId=2`, 0 samples at 60 Hz):** APK `versionCode 216411`, versionName `2.4.0-700-ga75a4f1f9`, 41,549,793 B, SHA-256 `a468079b8cec9b071e84ae0e7bccd4e6d2f1e3f13d9e5ec9da7748ac379899dd`, embedded `libphobos_android.so` 21,700,256 B SHA-256 `e906b752950ddaa78501c283d943a18af406ef1d4abfd3197e73b14b03489029`, GNU Build ID `bee2369fb5b7508f1f23210f7b3bf61c447c8f23`; swapchain `presentMode=MAILBOX`, `images=5`, 1440x1080. Paced MGS dock (`sync_video=1`, RA=0): Software 1x **59.885 FPS / 8.158 ms** (0 Over20ms, 0 underruns); Vulkan 1x/2x/4x **59.900 / 59.890 / 59.870 FPS** (10.150/11.027/11.495 ms, **0 Over20ms**, **0 cbUnderruns**, SF mean 16.70–16.77 ms, 0 long gaps, GPU 2%/4%/7% at 615 MHz), `draws/s` at 2x/4x halved **1,508–1,520 → 757–760** (1x flat **754.9 → 753.2**), `passes/s` at 2x/4x dropped **124.6–124.7 → 92.2–92.4** (1x flat **92.4 → 92.33**), `submits=0`, `fenceWaitUs=0`, `syncWaitUs` ~16 us/s (15.1–16.8 us/s). Uncapped FF (`bench.ff=1`, `sync_video=0`): Software 1x **267.28 FPS / 3.762 ms** (zero regression vs 266.97 in 216409); Vulkan 1x/2x/4x **144.00 / 143.94 / 146.83 FPS** (7.096/6.974/6.854 ms, +6%/+13%/+11% vs 216410; **3.50x/3.84x/3.93x** vs 216409). CPU interpreter (`recompiler=off`, `PlayStation: CPU recompiler disabled` attested): paced **59.886 / 10.122 ms** (0 Over20ms, 0 underruns), FF **145.119 / 6.886 ms** (zero regression vs 216410 59.88/10.44 and 144.03/6.96). End-to-end input latency (`input_latency_log=1`, 30 edges/0 dropped; per-edge `present_us - poll_us` n=30): Vulkan 1x RA0 **8.92 ms** median (9.52 ms mean), Vulkan 4x RA0 **10.82 ms** median (9.95 ms mean), matched Software RA0 **7.34 ms** median (8.22 ms mean; +1.58 ms vs VK1x), Software RA1 **11.28 ms** median (10.59 ms mean); reported `present_ms`/`poll_ms` medians: VK1x RA0 **19.75 / 11.48 ms** (3.3x down from 216409 65.32 ms), VK4x RA0 **17.29 / 6.43 ms**, SW RA0 **16.21 / 8.23 ms**, SW RA1 **16.68 / 6.05 ms** (press-edge 15.35 ms, min 4.11 ms). Visuals: 2x/4x black-hole defect completely fixed — full 1440x1080 4:3 frame at 1x/2x/4x **0 black rows**, coverage 0.943–0.944 thr>12 / 0.890–0.892 thr>16 (vs SW 0.950/0.913), all 8 recaptures clean 0 black rows, monotonic sharpness 1x<2x<4x (wall gx 1.93→2.39→2.58, gy 2.57→3.36→3.75, Laplacian var 276→339→384). Stability: 0 crashes/ANRs/tombstones/device losses/unexpected Software fallbacks/Vulkan errors; 15/15 PS1 + 5/5 GB save states byte-identical; `debug.phobos.*` properties restored. Host: Software `ps1-gpu` **5,310/5,310** with **63/63 goldens byte-exact**, Vulkan **6,974/6,974**, 0 Khronos validation errors/warnings and 0 sync hazards; `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B state), `ps1-recompiler` 162/162, `ps1-controller` 95/95, ctest 13 (12 passed + skipped); Clang 23.1.7 ASan+UBSan clean (known `MemoryCard`/RADV LSan only); Android JVM 114 suites/882 tests each flavor; no Gradle/Kotlin daemon left. **Limits:** validation covers the MGS dock scene at 120 Hz, not every PS1 title; `Software (exact) / 1x` remains default with optional Vulkan opt-in; hardware-mode analytical timing/cache-tag semantics differ from Software; accurate per-dot scanout stays CPU. **Track 6 (2026-12-26, base `de5c278b4`, uncommitted):** fixes the RP6 Ape Escape live-switch collapse, per-frame swapchain rebuild and FillRect readback findings: PS1 SurfaceView `surfaceEpoch` + native `WindowOwner`/generation guard, clean Vulkan teardown/fallback notice, one scanout VRAM sync per frame, Run-Ahead suspended serialize fast path, pre-launch PS1 Renderer/Internal Resolution settings, `VK_SUBOPTIMAL_KHR` staleness/bounded rebuild + reused present pass/pipeline + persistent PS1 `VkPipelineCache`, FillRect no pre-readback with exact partial-fill overlay, atomic `GPU::Stats::enabled`, `swapRebuilds` in `PS1 VK stats`; R2 review fixes corrected restricted-fill parity, kept pending disjoint A0h uploads across 02h fills, passed the acquire semaphore by reference, added the transform-only suboptimal latch/stack format buffer, and made the surface-epoch controller lock-synchronized. Host: `ps1-gpu` 5,310/5,310 Software (63/63 goldens byte-exact) and 7,078/7,078 Vulkan default/no-dual (suite exercises 2x/4x internally), 0 validation/sync hazards; `ps1-runahead` 238/238 SW/VK 1x/2x/4x (state `4,421,117` B), `ps1-recompiler` 162/162, `ps1-controller` 95/95, ctest 13 (12 passed + skipped), ASan+UBSan clean, Android JVM 116 suites/890 tests each flavor, APK 41,559,597 B SHA-256 `11d6ed82ec427efdd3a5948f47ce9812c7dbb11fbe5a9727b4a4d1ec06c9ce16` versionCode `216412` Build ID `5c572449e859ea1e61e77a13c697e52d2e20a656`; RP6 validation pending. **Track 6b (2026-12-27, base `a278f6e7e`, uncommitted):** disables Android duplicate-frame `presentSkip` (60 Hz present cadence avoids Qualcomm `penguinQueueBuffer` 16–33 ms `vkQueuePresentKHR` sleeps), strips probe scaffolding, retains split queue stats, adds periodic `GPU::statsAdvance` 1s reports, filtered hi-res `present.frag` (exact 1x unchanged, bilinear/2x2 box-equivalent clamped to display rect, 24bpp canonical, 14/14 shaders valid), accurate 3D-geometry/Run-Ahead UI helper text, and opt-in Android KeyEvent/MotionEvent `eventTime` -> JNI arrival `eventAgeUs` (zero allocation/off-path work); host `ps1-gpu` 5,317 Software / 7,118 Vulkan (default/no-dual/VVL/sync 0 hazards), `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B), ctest 13 (12+skip), `ps1-recompiler` 162, `ps1-controller` 95, `phobos-desktop-tests` 220, bench Software 1.39 ms / Vulkan 0.95/0.97/1.14 ms, Android JVM 117 suites/893 tests each flavor, APK 41,570,341 B SHA-256 `99194927c17ec155ae1909b81813eee4dc15b53d005b50c3f3dfe7ef1edba2dc` versionCode `216413` Build ID `3d6642ddef17368d28d589ddb8e061666459da32`; RP6 re-validation pending user clearing access. |

| — | Accuracy defaults sweep (SNES, PC Engine, GBA, WonderSwan) | **Measured and decided 2026-12-23.** All 23 available non-N64 systems run at ≥1.9× target with the fast defaults. Pixel Accuracy now defaults **ON** for SNES (dot-based PPU), GBA and WonderSwan/WS Color/Pocket Challenge V2 (Settings → Video toggle, applies on next game load; per-load `debug.phobos.accuracy.*` overrides). RP6 cost: SNES −50.4% FPS, GBA −7.9%, WonderSwan Color −50.0% (all ≥1.81× accurate); SNES scanline save states are rejected while accurate (reload with Pixel Accuracy off). `PROFILE_PERFORMANCE` stays default (`-Pphobos.profileAccuracy=ON` keeps the opt-in PCE/SNES-coprocessor accurate paths: PCE −25.4%, PCE CD −33.4% leaving 1.62×, SNES coprocessor unmeasured). [Audit](performance-audit.md#where-phobos-trades-accuracy-for-speed-today), [sweep](performance-audit.md#2026-12-23-rp6-non-n64-headroom-and-accuracy-defaults-sweep). |
| — | GBA S3511A RTC October rollover | **Fixed 2026-12-23.** BCD month decoded before indexing; BCD leap-year, `0x99 -> 0x00` year wrap, 12-hour midnight-only advance, corrupted-save self-heal and bounded catch-up in `s3511a.cpp` and the WonderSwan copy; `s3511a-rtc` host suite (ASan+UBSan) wired under `PHOBOS_DESKTOP_TESTS`. |
| — | PSP *007: From Russia with Love* texture flickering/warping | **Fixed 2026-12-24.** Fast-mode `Transformed` guard covers PRIM-owned `weights`/`textureWidth`/`textureHeight`/`vertexColor`; `GPU::kept()` covers `fog`/`depthRange`; `draw.frag` holds `q <= 0` at `HeldCoordinate`; boxed suspect textures re-watch full-source boxes. Five new `tests/psp` groups; full suite 686/686. [renderers](psp-gpu-renderers.md). |
| — | SM64 B3313 v1.0.2 Hotfix 3 stops at boot | **Open, found 2026-10-03** by the boot pass of every game on the RP6. The game boots into RAM, then loops at PC `0x80246DD8` taking ~210,000 exceptions a second with interrupts enabled and none pending; the RSP is halted and the RDP/PI/SI idle. Reads as an interrupt the game's handler can't clear; the CP0 Count/Compare timer (implemented differently from upstream) is the first suspect. Asynchronous RDP off changes nothing. Next: the hack in upstream ares on a desktop, and the Cause bits at each exception. |
| — | F-Zero ZX Overdrive's picture | **Open, found 2026-10-03** by the same pass. Runs at 59.9 FPS with steady audio, but the picture stays black but for a few columns of colored dots. The game runs its main loop and the VI scans out a 320-pixel 16-bit framebuffer at `0x3DAA80` that never receives what the game draws. Next: the same build in upstream ares, and the buffers the RDP draws to. |
| — | Neo Geo compatibility matrix | **Open, bounded matrix pass.** The core-level fixes are historical (every RP6 set reached its title at 59.2 FPS on 2026-10-03; [neo-geo-compatibility.md](neo-geo-compatibility.md) records them), so do not claim all sets verified; remaining game-specific audio/input/graphics reports need a fresh bounded pass. |
| — | Matched Phobos/v336 comparison (P0) | **Open.** The pinned reference source is identified, but the attested reference APK, Phobos APK identity, target device/driver/settings, legal ROM hash and traces are still missing. Stop on correctness, shader, lifecycle, thermal or audio regressions. |
| — | Device checks owed | Various entries the git-history handoff records as "no device check yet" (among them the 2026-11-25 Cartridge controller fixes: a physical A-hold check on a real device). |
| — | README showcase rewrite | **Planned 2026-09-30, not a priority yet.** Rewrite README.md to show everything Phobos does with current screenshots; refresh the GitHub page's description, topics and linked docs. |

### Deferred and parked tasks

"Deferred" means retained, not deleted; a parked task needs explicit reopening.

| Task | Area | Disposition |
|---|---|---|
| 13c | Several controllers at once | **Deferred** (13b/13d shipped 2026-10-01 as the global → console → game hierarchy). |
| 14, 15, 18, 19 | Responsive UI, polish/shader menu, video options, UI coloration | **Deferred QoL, retained.** Portrait picture placement changed with the touch work; no other instruction. |
| 51 | ZX multi-tape swap, multi-file ZIP picker | **Deferred QoL, retained.** |
| 59 | Write-through dcache bypass | **Parked high-risk.** Task 58's direct bypass broke DMA; no default/per-game enablement; parked pending a coherent write-through design. |
| 60 | Per-game hash overrides | **Parked.** Revisit only with a demonstrated, measured need and explicit timing review. |
| 61 | Proper release APK signing | **In-place upgrades work; the signing key is public** (committed since the first commit, so anyone can sign an APK that installs as an update). Proper signing needs a private key in CI secrets; switching keys means one uninstall and reinstall per device. The owner's decision. |
| 65 | SNES 65816 recompiler | **Deferred, profile first.** |
| 66 | GBA ARM7TDMI recompiler | **Deferred, profile first.** |
| 67 | Genesis performance VDP | **Deferred, flag/wiring and compatibility review first; wanted eventually (the owner).** Renders by scanline, so it belongs with the opt-in choices, not the accuracy-preserving list. |
| 70 | ZX Z80 recompiler | **Deferred/likely skip.** Profile before touching. |
| 71 | Dynamic speed compensation | **Deferred product/accuracy decision.** Not a generic speedup. |
| #2 | Release APK update safety | **Cancelled.** Compatibility remains unverified; not reopened here. |
| #4 | Audio drain-buffer reuse | **Cancelled.** Not authorized; see the safeguards above. |

### New systems not started

The owner's direction (2026-09-29): the popular retro systems in one app, each as accurate as the
best available emulator; the PS2/GameCube generation is out, the Dreamcast is in. Routes,
licensing and keys decisions are in [new-systems.md](new-systems.md). Shipped since: the PSP (as
Phobos's own core, not PPSSPP), Mega 32X/Mega CD 32X, Super Game Boy, Arcade (Aleck64,
SG-1000A), LaserActive (Mega LD, PC Engine LD) and Pocket Challenge V2. Still candidates:
Dreamcast/NAOMI/Atomiswave (Flycast), Saturn (Mednafen), Nintendo DS (melonDS), arcade boards
beyond Neo Geo (native CPS-1/2 first), the smaller consoles and handhelds, and the retro
computers. A libretro host is proposed but not built; the PSP shipped without it.

## Test and performance plan (2026-10-13) — status

Android JVM CI now runs the modern flavor once (legacy and modern share Kotlin sources);
`GlassContrastTest` is ~23× faster (46.2 s → 1.9 s) and `EmulationSettingsTest` (6 tests) plus
`GameUiLogicTest` (9 tests) cover settings persistence and extracted UI logic helpers (2026-12-23).

An outside audit of master proposed 25 packages for testing the PSP's throughput and guarding
against regressions. **Packages 01–08 were addressed by PRs #238–#250** (October 2026):
reconciling the evidence, gating Android builds with the unit tests and dropping the SDK cache,
trustworthy host test builds, explicit skipped coverage, the missing host suites in CI,
ARM64/release-path coverage (package 06's extra system lane stayed a draft), verified compiled
shader artifacts, and reproducible PSP runs. The rest remain open at their recorded
dispositions; re-verify before scheduling any of them:

| # | Package | Prio. | Disposition (as recorded 2026-10-13) |
|---|---|---|---|
| 09 | Automate PSP throughput comparisons | P0 | Later (waits on 08) |
| 10 | Protect high-resolution Vulkan output | P0 | Later (parts 117 and 119 test frames above 1x) |
| 11 | Remove timing-sensitive thread tests | P1 | Later |
| 12 | Test historical PSP state compatibility | P1 | Later |
| 13 | Measure the actual Android driver | P0 | Later, on the RP6 (the December 2026 work measured on the RP6; re-verify the package's scope) |
| 14 | Expand replayable JIT differential tests | P1 | Later |
| 15 | Retain PSP dialog interaction tests | P1 | Later |
| 16 | Protect settings and input persistence | P2 | Later |
| 17 | Test Android launch and storage | P2 | Later |
| 18 | Test native save failure safety | P1 | Later (an extracted write helper first) |
| 19 | Fuzz PSP input boundaries | P2 | Later |
| 20 | Test APK update artifact contracts | P1 | Later |
| 21 | Smoke-test packaged desktop builds | P2 | Later |
| 22 | Guard N64 Vulkan lifecycle invariants | P2 | Not now (no seam short of a redesign) |
| 23 | Restore legacy CPU harness entrypoints | P3 | Not now |
| 24 | Measure coverage without inflating it | P2 | Later |
| 25 | Automate the reviewed-change evidence | P2 | Later |

The current testing priority remains the PSP: throughput and fast-forward, and Vulkan at 1x, 2x,
4x and 5x, accurate and fast modes measured apart. The N64 and Mario Tennis regressions stay
protected.

## Completed major milestones

One line per major shipped feature; the dated detail is in git history and the per-system docs.

| Milestone | Shipped |
|---|---|
| Track 6b Android 60 Hz present cadence, filtered hi-res present and input eventTime telemetry (`feat/ps1-gpu-vulkan`, base `a278f6e7e`, uncommitted): disables Android duplicate-frame `presentSkip` (60 Hz presents avoid Qualcomm `penguinQueueBuffer` 16–33 ms `vkQueuePresentKHR` sleeps), strips diagnostic scaffolding, split `queueSubmitUs`/`queuePresentUs`/`maxQueueSubmitUs`/`maxQueuePresentUs`/`presentSubmits` stats; periodic `GPU::statsAdvance` 1s stats; filtered hi-res `present.frag` (exact 1x unchanged, bilinear + 2x2 box-equivalent downsampling taps clamped to display rect, 24bpp canonical, glslang 16.7.0 14/14 valid); accurate 3D-geometry/Run-Ahead helper text; opt-in Android KeyEvent/MotionEvent `eventTime` -> JNI arrival `eventAgeUs` (zero allocation/off-path work). Host: `ps1-gpu` 5,317 Software (63/63 goldens), 7,118 Vulkan default/no-dual/VVL/sync 0 hazards; `ps1-runahead` 238/238 SW/VK 1x/2x/4x (`4,421,117` B); ctest 13 (12+skip), `ps1-recompiler` 162, `ps1-controller` 95, `phobos-desktop-tests` 220; bench Software 1.39 ms/717.2 FPS, Vulkan 0.95/0.97/1.14 ms; Android JVM 117 suites/893 tests each flavor, APK 41,570,341 B SHA-256 `99194927c17ec155ae1909b81813eee4dc15b53d005b50c3f3dfe7ef1edba2dc` versionCode `216413` Build ID `3d6642ddef17368d28d589ddb8e061666459da32`; RP6 re-validation pending user clearing access | 2026-12-27 |
| Track 6 PS1 Vulkan live-switch/swapchain/FillRect fixes (branch `feat/ps1-gpu-vulkan`, base `de5c278b4`, committed `a278f6e7e`): PS1 `surfaceEpoch` + native `WindowOwner`/generation guard, clean fallback notice, one scanout sync/frame, Run-Ahead no-op serialize, pre-launch PS1 video settings, `VK_SUBOPTIMAL_KHR` stale-only bounded rebuilds + reused present pipeline + persistent `VkPipelineCache`, FillRect without pre-readback, `swapRebuilds` stat; host `ps1-gpu` 5,310 Software / 7,078 Vulkan, `ps1-runahead` 238/238, ASan+UBSan clean, Android JVM 890/890 each flavor, APK 41,559,597 B SHA-256 `11d6ed82ec427efdd3a5948f47ce9812c7dbb11fbe5a9727b4a4d1ec06c9ce16` Build ID `5c572449e859ea1e61e77a13c697e52d2e20a656`; RP6 validation pending device access | 2026-12-26 |
| Track 5 + 5b PS1 Vulkan hardware renderer (`80568b77a` `216410` → `a75a4f1f9` `216411`): single Nx target + merged draw+present submit fixed the 216410 stale-filter 2x/4x black holes and +3.65 ms/frame overhead; RP6-validated at `216411` (paced Vulkan 1x/2x/4x 59.900/59.890/59.870 FPS, 0 Over20ms/0 underruns; FF 144.00/143.94/146.83 FPS, 3.50x/3.84x/3.93x vs 216409; latency 19.75/17.29 ms vs SW RA0 16.21 ms; full 4:3 visuals 0 black rows, 8/8 recaptures clean, monotonic 1x<2x<4x sharpness; 0 crashes/fallbacks, 15/15 PS1 + 5/5 GB saves byte-identical; APK 41,549,793 B SHA-256 `a468079b8cec9b071e84ae0e7bccd4e6d2f1e3f13d9e5ec9da7748ac379899dd` Build ID `bee2369fb5b7508f1f23210f7b3bf61c447c8f23`; Software/1x default, Vulkan opt-in) | 2026-12-26 |
| RP6 validation of `0fc4c4e57` (`versionCode 216402`): MGS Disc 1 CHD cold boot 0 stalls (was 13.04 s), Konami ~6 s, 0 audio xruns, 473–499 MB RAM (was 1,158 MB); Ape Escape 0 stalls, 437.6 FPS peak, 462–471 MB | 2026-12-25 |
| Track 3 PS1 Vulkan Phase 2a R2 (`37bab9bb0`, committed): opt-in 1× byte-exact Vulkan PS1 backend + GPU scanout + direct Android swapchain; validation-clean global SSBO barriers, transactional rollback, window/acquire lifetime; 63/63 goldens, `ps1-gpu` 5,485 Vulkan/5,310 Software, 0 validation errors, `ps1-runahead` 238/238 both modes; Android JVM 858/858 each flavor | 2026-12-25 |
| Track 3 PS1 Vulkan Phase 2b (`feat/ps1-gpu-vulkan`, committed `14a1a82f6`; later superseded by Track 5/5b): 2×–4× dual-resolution N× target with 64×32 tile ownership, prepare/invalidation for uploads/fills/copies, true N× 16.16 fixed-point rasterization and N× 15bpp scanout compositing with canonical 24bpp, dynamic scan extent/shot at N×, live scale and Software↔Vulkan switching with Android window handoff; PS1-only Renderer (`Software`/`Vulkan`) and Internal Resolution (1×–4×) pause-menu settings + ADB overrides; `ps1-gpu` 6,695/6,695 Vulkan (5,310 Software), 0 Vulkan validation errors, `ps1-runahead` 238/238 both modes and 2×/4× with exact `4,421,117` B state, Clang ASan+UBSan clean, Android JVM 864/864 each flavor, APK 41,522,097 bytes SHA-256 `1c58b3ddac67cc2cc23fe63bde85d8013ae3a81760c681c931928ca8eba1428f` Build ID `60b2b251931fcf7e01fc375d3d1df318e7e6a51f`; later RP6-validated in the Track 5/5b `216410` → `216411` progression | 2026-12-25 |
| PS1 end-to-end input latency and controller feel (Track 2, `feat/ps1-input-latency-feel`, committed `0df5e2214`, RP6 `versionCode 216406`): DualShock 133%/0%/analog-in-digital live settings, allocation-free input path + JNI dedupe, PS1 high-refresh integer-multiple display selection, opt-in hybrid wait/latency log; host `ps1-controller` 95, `ps1-runahead` 238, `ps1-recompiler` 162, ctest 13 (12 passed + skipped), Clang ASan+UBSan clean; RP6: 120 Hz locked 20/20 samples (`AvgFrameTime 4.767` vs 15.547 ms), hybrid wait kept off, input→present median 15.6/10.6 ms RA0/1, zero PS1 pause-menu leakage; APK 41,427,741 bytes SHA-256 `1a800d467007e435be5b2e6ba931178a24ec8d3d73e39dc6af6383966b09bb3f` Build ID `d99195368d666607cab7707e0278329d0dd11fba` | 2026-12-25 |
| PS1 input/audio latency: AAudio low-latency callback + lock-free 64 ms ring, PS1 sync present, adaptive frame delay, PS1 Run-Ahead 0/1/2; serializer bulk-copy `adaca5699` RP6-validated `versionCode 216404` (snapshot `23.2 ms -> ~0.58 ms`); Run-Ahead JIT retention R2 fix RP6-validated at `0f60321b1` (`versionCode 216405`): Ape Escape 59.90/55.25/37.38 FPS RA0/1/2 (JIT resets=0/icacheClears=0, software-GPU compute-bound), MGS 59.88/59.90/59.90 FPS (zero xruns/resets), old 120 → 60 Hz display downshift measured (SF present 16.714 ms) | 2026-12-25 |
| PSP Vulkan fast-mode transform/fog/depth-range cache fixes and projective `q <= 0` held coordinates; `tests/psp` 686/686 | 2026-12-24 |
| PS1 GPU Milestone 0/Tier 1a/1b: golden parity harness, gated stats, chunked fill/DMA/timing, specialized rasterizer and ARM64 NEON compact scanout (63 baseline goldens intact, host 1.7–6.4×; ran in RP6 build `0fc4c4e57` without device microbenchmark) | 2026-12-24 |
| PS1 R3000A SLJIT recompiler (default ON, PS1-only toggle, 162/162 parity checks; RP6 +37%/+84% median on *Ape Escape* / *Metal Gear Solid*); GBA S-3511A RTC rollover fix; true two-frame interframe blending; Pixel Accuracy default ON for SNES/GBA/WonderSwan | 2026-12-23..24 |
| N64 4x upscaling at ~60 FPS across a 16-title litany: parallel-RDP series, triple-buffered scanout, GPU-side write-mask clearing, clean RDP state on load, native rasterizer/TMEM shaders, completed RSP VU/NEON coverage, live upscaling and settings, TMEM index and HUD fixes | 2026-12 (PR #379, with follow-ups #380, #381) |
| PSP and PS1 performance passes; live graphics settings; XMB color schemes; diorama and media UX; perf-monitor, portrait-layout, game-menu and driver fixes; CI pruning | 2026-12 (PRs #362–#378) |
| ConsoleForge PBR console re-imports (Atari 2600, Game Gear) and the custom PSP-1000 diorama | 2026-12-06, 2026-12-15 |
| Cartouche as the sole launcher UI (3D console/media shelves, system pages, settings hub), Style effects trimmed | 2026-11-27 |
| PSP: Vulkan consolidation (one "Vulkan" choice = the fast mode), the GE on its own thread, pipelines made off the frame, slow-operation logging, experimental File I/O "Fast", fast-mode texture filtering above 1x | 2026-11 |
| Upstream ares merged to 2026-09-22 (Atari 2600 overhaul, NES/GBA/N64 fixes) and to 2026-11-06 (PS1 timing/SIO/GPU/MDEC, N64 JIT, SFC/GBA/Atari fixes); 42 further ares commits reconciled in 2026-12 | 2026-09-30, 2026-11-06, 2026-12-15 (#361) |
| Box art from libretro's thumbnail server; game records (plays, play time); Continue Playing and Favorites rows; game menu | 2026-10-27..28 |
| v2.4.0 tagged; v2.0.0 ships the PSP core | 2026-10-16; 2026-10-11 |
| The hotkey system on Android and desktop: combos, up to three bindings per action, capture, conflict questions, per-console and per-game levels, slow motion, frame advance showing its frames | 2026-10-19..23 |
| Touch-controls overhaul: per-family layouts, multi-touch engine (8-way D-pad, sliding, corridor double press), layout editor, settings; edge-gesture exclusion; accidental-menu guard | 2026-09-24, 2026-09-30, 2026-10-03 |
| MSX: on-screen keyboard, tapes (load, speed, saving, BASIC-BIOS requirement), 40-column text, 212-line MSX2 pictures, one cartridge slot | 2026-10-01..03 |
| ZX Spectrum: control schemes per game, the 48K keyboard, tape controls (automatic/manual), tape loading speed, fixed save states, held-key fixes | 2026-09-30..10-26 |
| Neo Geo CD: sound, faster loading, the CDZ's double-speed drive, save states, borderless picture; Neo Geo Z80 banks for M ROMs over 64 KiB | 2026-09-30, 2026-10-03 |
| Multi-disc games as one Library entry with in-game disc swap; games load from where they are; firmware matched by content; CHD pregaps fixed; per-system firmware copying | 2026-09-30..10-03 |
| Systems exposed: Mega 32X and Mega CD 32X, LaserActive (Mega LD, PC Engine LD), Pocket Challenge V2, Super Game Boy, Arcade (Aleck64, SG-1000A); CD backup RAM kept | 2026-09-29..10-24 |
| Desktop builds: Linux AppImage, universal macOS app, Windows `Phobos.exe`, packaged by CI | 2026-10 |
| N64 performance series (Task 72's follow-ups: the JIT-budget clamp fix, audio handed over in blocks, ring wakes, hidden visibility, cached state keys, inline block lookup, taken links, the idle-loop skip, the WFE busy-wait, 256 in-flight render contexts, VI field-rate pacing with dynamic audio rate control, present at the display rate); Task 68's RSP VU/NEON | 2026-09-25..10-02 |
| Themes (13, Phobos the default), style effects (Retrowave, Pixel art, CRT terminal, 16-bit RPG, Manga ink, XMB waves), animated backdrops, screensaver with preview, intro, MangoHud-style performance HUD with placement/edit mode, platform tiles | 2026-09-26..10-24 |
| Frontend launch support (ES-DE, Daijisho, Argosy — [frontends.md](frontends.md)); in-app updates from GitHub; N64 save import/export; save-state previews; PS1 memory cards saved | 2026-09-28..30 |
| F-Zero X Expansion Kit cart hack (64drive emulation, writable cartridge ROM); Rogue Squadron transition hold; GBC boot ROM fix; SGB scheduler fix; scheduler-exit use-after-free fix | 2026-10-02..26 |
| Licensing: Phobos's own code under GPL-3.0-or-later; LICENSE notices completed; the APK carries them | 2026-10-03 |

## Evidence-backed experiment acceptance

Before an implementation task leaves "deferred" or "parked," record:

- exact source revision, APK/native-library identity, device/OS/driver, ROM identity, settings,
  scene, thermal state, and cache state;
- baseline and candidate runs with repeated paired order, presented-frame distributions,
  CPU/RSP/renderer/pacing/wait stages, audio xruns/latency, visual correctness, and lifecycle
  tests;
- the actual commands, toolchain, unavailable checks, limitations, and independent review result;
- a rollback path and a clear stop condition. No source-only "2–3×", "massive", "native NEON",
  or "direct presentation" claim is sufficient.
