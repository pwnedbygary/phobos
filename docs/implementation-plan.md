# Phobos implementation plan — canonical roadmap and status

**Last reconciled: 2026-12-25** against master `091c3d82a` plus the uncommitted 2026-12-25
branches below. This is the authoritative current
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
| — | Android unbuffered input, touch haptics, sustained DualShock/N64 rumble and analog fallback (Track 4a) | **Implemented 2026-12-25 on branch `feat/ps1-gpu-vulkan` (uncommitted on `14a1a82f6`; R2 review fixes applied).** API 30+ `View.requestUnbufferedDispatch` with class-only mask `0x13` (joystick\|pointer\|button; never `SOURCE_GAMEPAD`), clean `SOURCE_CLASS_NONE` clear on leave/pause/destroy; API 26–29 touch-only `ACTION_DOWN`/`ACTION_MOVE` per-event dispatch with attached-window guard and explicit activity-resumed tracking; touch haptics moved to a coalesced background `HandlerThread` with synchronous JNI push still first and closed guard; native packed strong/weak rumble (`getRumbleMotors()`, `getRumbleState()` compatible, cleared on pause/reset/unload) polled at ~60 Hz with sustained `repeat=0` waveform (75% strong / 25% weak combined amplitude, significant-change restarts, immediate zero/pause cancel), API 31+ gamepad `VibratorManager` dual/single-motor routing with handheld fallback, per-motor restarts and guarded discovery/refresh resets, PS1 no longer gated on `ps1AnalogMode`; analog-only L2/R2 fallback (`AXIS_LTRIGGER`/`BRAKE`, `AXIS_RTRIGGER`/`GAS`, 0.35 press / 0.25 release, OR-safe with keycodes, respects `consumedHotkeyKeys`) and RX/RY right-stick fallback (including axis-bound digital buttons) when Z/RZ ranges are absent, zero per-event allocations; unused `lastRumbleOnTime` removed and device cache cleared on reset. Evidence: desktop `cmake --build build/linux-x64 -j4` 13 R2 steps; `ctest` 13 (12 passed + `sgb-owner-files` skipped); `phobos-desktop-tests` 220, `ps1-controller` 95/95, `ps1-runahead` 238/238 Software/Vulkan, `ps1-recompiler` 162/162, `ps1-gpu` 5,310/5,310 Software and 6,695/6,695 Vulkan; Android JVM 114 suites / 882 tests / 0 failures / 0 errors / 0 skipped each flavor; `app-modern-release.apk` 41,533,481 bytes, SHA-256 `a1258d5f44cd6abb4d4eb9723b86a36cde7709a88ebd5f613cee8d9f3efaa7d5`, versionCode `216408`, versionName `2.4.0-697-g14a1a82f6`, embedded `libphobos_android.so` SHA-256 `92e7326ff3826468be40fd0fc1d71a24e226a90071af7b05329764ff0cc2b058`, Build ID `5ed07d7e4b7c0c66b653b84f1ffba3c19a95e4c0`; RP6 device validation pending unlock. [Handoff](handoff.md#track-4a-android-unbuffered-input-off-path-touch-haptics-dual-motor-rumble-and-analog-fallback-2026-12-25-branch-featps1-gpu-vulkan), [audit](performance-audit.md#2026-12-25-track-4a-android-unbuffered-input-off-path-touch-haptics-dual-motor-rumble-and-analog-fallback). |
| **64** | PS1 GPU off-CPU / Vulkan | **Milestone 0 + Tier 1a/1b (2026-12-24, branch `perf/ps1-gpu-tier1`):** golden parity harness (`tests/ps1-gpu`; all 63 baseline goldens unchanged), gated stats, hybrid renderer wait/chunked fill, specialized rasterizer and ARM64 NEON compact scanout. **Tier 2 Phase 2a R2 (committed `37bab9bb0`, branch `feat/ps1-gpu-vulkan`):** opt-in 1× byte-exact Vulkan PS1 backend (`vulkan.cpp`, own `VK_NO_PROTOTYPES` loader, core 1.0 u32 VRAM/cache shadows, validation-clean global SSBO barriers/subpass self-dependency, transactional `tryExecute()` rollback, flush-awaiting synchronize, retained Android window/surface lifecycle, MAILBOX preferred direct swapchain, GPU scanout parity 15/24bpp/divider/disable/interlace), wire-identical save states (`4,421,117`/`4,421,658` B). **Tier 2 Phase 2b (2026-12-25, uncommitted on `37bab9bb0`):** 2×–4× dual-resolution N× `R32_UINT` target `(1024*N)×(512*N)` with 64×32 tile ownership map and prepare/upscale-on-claim, canonical 1× VRAM always authoritative (GP0 C0h, textures/CLUTs, 24bpp, save states); true N× 16.16 fixed-point triangle/quad/line/rectangle rasterization (`hires`/`prepare` GLSL, 12 SPIR-V modules validated by `spirv-val`), semi-transparency/mask against N× destination, A0h/fillRect/copyRect wrap-aware tile invalidation, N× 15bpp scanout compositing with canonical 24bpp read, dynamic scan extent and `shot()` at N×, scale/device-limit clamping and allocation-failure 1× fallback; live `1×↔2×↔3×↔4×` and Software↔Vulkan switching with VRAM sync + Android `VkSurface`/swapchain teardown before `ANativeWindow_lock()` and retained-window reconnect; persisted PS1-only `ps1Renderer` (`Software` default/`Vulkan`) and `ps1InternalResolution` (1 default–4) UI strictly inside the PlayStation pause-menu block, ADB overrides `.renderer`/`.internal_resolution` preserved until unload; **R2 fixes:** unconditional surface teardown on suspend/lost (`failDevice()` + lost-safe `destroySwapchain()`), transactional `ensureScanExtent()` recovery, PAL 576-row `maxInternalScale` clamp + R32 transfer-src, hi-res target freed while Software/Run-Ahead and restored from `desiredScale`, override publication ordering, dead shader/descriptor cleanup, UI helper reuse. `ps1-gpu` **6,695/6,695 Vulkan** (5,310 Software), 63/63 baseline goldens byte-exact at 1×, **0 Khronos validation errors**; `ps1-runahead` 238/238 Software/Vulkan and at scale 2/4 with exact `4,421,117` B state; `ps1-recompiler` 162/162, `ps1-controller` 95/95, ctest 13 (12 passed + skipped); Clang ASan+UBSan clean (known LSan only); Android JVM 112 suites / 864 tests each flavor, APK 41,522,097 bytes SHA-256 `1c58b3ddac67cc2cc23fe63bde85d8013ae3a81760c681c931928ca8eba1428f` Build ID `60b2b251931fcf7e01fc375d3d1df318e7e6a51f`. **Track 5 (2026-12-25, R2 2026-12-26, uncommitted on `6035eb57d`):** replaced the Track 4b CPU-span/SSBO backend with a true hardware triangle + color-attachment Vulkan renderer: batched vertex-buffer triangle draws bypassing `render.execute()`/`hi.execute()`/span/cache-tag loops; `RGBA8_UNORM` N× color target (`c5/31` RGB + mask alpha) plus authoritative `R16_UINT` raw VRAM with lazy 16×8-tile resolves; exact 1x PS1 coverage/fixed-point planes in `draw.frag` (`imulExtended`) and conservative expanded triangle superset; hardware dual-source single-pass semi blend for modes 0/1/3 and two-pass for mode 2/fallback; stencil check-mask with lazy sync; compute unpack, row-granular host sync, GPU raw-direct copy with exact overlapping fallback, O(1) analytical timing; 14 SPIR-V modules (`draw`+dual, `resolve`, `unpack` vertex/fragment/compute, `stencil`, `scan`, `present`; glslang 16.7.0/`spirv-val` clean), dead `cache`/`prepare`/`hires` shaders removed; direct 15/24bpp present with 4:3 DAR and recovered Track 4b present/stats/window/save-state/Run-Ahead/UI infrastructure. **R2 fixes:** source+destination wraparound raw `vkCmdCopyImage` splitting with regression cases; dual-source pipelines created only from dual shader when supported plus `PHOBOS_PS1_VK_NO_DUAL_SRC=1` two-pass fallback test; 480i `present.frag` weaves both fields from VRAM (no black scanlines) and 2x/4x present keeps 4:3 pillarbox; Nx temporal RTT hi-res chunks flush at canonical hazard boundaries only for aliasing pending draws (2x/4x A→sample→B→sample regression); compute unpack syncs color-attachment writes; Software `renderer.cpp` hot path unchanged (64-op worker cap/no flush atomics unless Vulkan active); dead stencil dummy removed and C0h `vulkanSynced` only on successful readback. `Software (exact)` remains untouched/default: `ps1-gpu` Software 5,310/5,310 with 63/63 goldens byte-exact, Vulkan 6,810/6,810 with hardware parity/hazard suite, 0 Khronos validation errors; `ps1-runahead` 238/238 Software/Vulkan/1x/2x/4x with exact `4,421,117`/`4,421,658` B state; zero `ares/ps1/cpu/` edits and zero Software benchmark regression (`triangle<12>` 4bpp 192.29 ms vs ~192 ms, shade 51.80 vs ~52 ms, mixed 1.44 vs ~1.54 ms; interpreter 1/2-frame serialize/unserialize 272.5/110.7 and 285.5/113.3 µs). Host mixed benchmark: Software 1.44 ms/frame vs Vulkan 0.89/1.25/1.51 ms/frame at 1x/2x/4x (2 submits, 2 barriers, 6/8/8 passes, 2 KiB upload per frame; GPU triangle 0.54–1.53 ms vs 178–193 ms Software); desktop build + ctest 13 (12 passed + skipped); Clang ASan+UBSan clean (known MemoryCard/RADV LSan only); Android JVM 114 suites/882 tests each flavor; final `app-modern-release.apk` 41,547,749 bytes SHA-256 `dd9b518509d062b00acbcfc047d838776f862599b3d8ef1e20498ff9ba99bf09` versionCode 216409 versionName `2.4.0-698-g6035eb57d`, embedded `libphobos_android.so` 21,686,592 bytes SHA-256 `1744c19bc2ea02b7d8f64a4e6988d2ecd8e5af78ef7fc4b4a58c45d7a6212ed1` Build ID `e2be0dea2d55bac77be67593dfa2259e2e4b2bd4`; all desktop binaries/APK postdate final source edit; no Gradle/Kotlin daemon left. **Next:** RP6 Adreno 740 device validation of Track 5 (1x–4x pacing, 4:3 visual, latency, vk_stats); keep Software/1× defaults until that gate passes. |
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
| RP6 validation of `0fc4c4e57` (`versionCode 216402`): MGS Disc 1 CHD cold boot 0 stalls (was 13.04 s), Konami ~6 s, 0 audio xruns, 473–499 MB RAM (was 1,158 MB); Ape Escape 0 stalls, 437.6 FPS peak, 462–471 MB | 2026-12-25 |
| Track 3 PS1 Vulkan Phase 2a R2 (`37bab9bb0`, committed): opt-in 1× byte-exact Vulkan PS1 backend + GPU scanout + direct Android swapchain; validation-clean global SSBO barriers, transactional rollback, window/acquire lifetime; 63/63 goldens, `ps1-gpu` 5,485 Vulkan/5,310 Software, 0 validation errors, `ps1-runahead` 238/238 both modes; Android JVM 858/858 each flavor | 2026-12-25 |
| Track 3 PS1 Vulkan Phase 2b (`feat/ps1-gpu-vulkan`, uncommitted on `37bab9bb0`): 2×–4× dual-resolution N× target with 64×32 tile ownership, prepare/invalidation for uploads/fills/copies, true N× 16.16 fixed-point rasterization and N× 15bpp scanout compositing with canonical 24bpp, dynamic scan extent/shot at N×, live scale and Software↔Vulkan switching with Android window handoff; PS1-only Renderer (`Software`/`Vulkan`) and Internal Resolution (1×–4×) pause-menu settings + ADB overrides; `ps1-gpu` 6,695/6,695 Vulkan (5,310 Software), 0 Vulkan validation errors, `ps1-runahead` 238/238 both modes and 2×/4× with exact `4,421,117` B state, Clang ASan+UBSan clean, Android JVM 864/864 each flavor, APK 41,522,097 bytes SHA-256 `1c58b3ddac67cc2cc23fe63bde85d8013ae3a81760c681c931928ca8eba1428f` Build ID `60b2b251931fcf7e01fc375d3d1df318e7e6a51f`; RP6 Adreno validation pending unlock | 2026-12-25 |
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
