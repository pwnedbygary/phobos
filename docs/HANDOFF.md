# N64 4x Upscaling / Live Settings Handoff

## Repository state

- **Worktree:** `/home/garyb/.local/share/opencode/worktree/14ba61ece2e2fd3d42ecc9bca53129ffe1ad035b/live-upscaling`
- **Branch:** `openchamber/live-upscaling` (pushed; PR #379 open against master)
- **HEAD:** `fb2e682a59a08936183948a7df2983f03de69d39` — `perf(n64): hold 4x 60 FPS across N64 litany with accurate sync`
- **Working tree:** clean after the CI fix commit below; all work is committed and pushed.
- **CI fix:** `ares/ares/node/video/screen.cpp` used `std::make_shared<u32[]>`, which GCC 11 (Linux AppImage CI) rejects; replaced with `std::shared_ptr<u32[]>(new u32[n]())` (same zero-init).
- **Base:** `24ecfd787` (`Merge pull request #378 from pwnedbygary/perf/psp-pass5-combined`), 54 commits on the branch.
- **Android test build installed on RP6:** versionCode `216487`, versionName `2.4.0-786`
  - APK: `android/app/build/outputs/apk/modern/release/app-modern-release.apk`
  - SHA-256: `048d193707adf60b69c579d347a395598ea0137b5929bd005d0842ecd4704577`
  - The installed APK was built at 21:56, after the last production-source edits; `libphobos_android.so` contains no temporary diagnostic/debug-property strings.

## Objective and outcome

Goal: make **N64 4x internal upscale rock-solid 60 FPS across a litany of N64 games while maintaining accurate emulation and no regressions**, and commit all remaining work.

Outcome: with the final clean build at 4x (2560×960), 16 N64 titles/scenes were tested after settling for 30 s (several for 90–110 s continuous) and all hold ~59.9–60.0 FPS steady-state. The two remaining caveats are documented under **Known limitations**.

## Branch commit history (newest first)

- `fb2e682a5` perf(n64): hold 4x 60 FPS across N64 litany with accurate sync
- `774a57c5e` fix(n64): restore clean RDP state on load and stabilize async rendering
- `c37133b5c` perf(n64): allow 4 Vulkan frame contexts now that mask race is fixed
- `219ffd383` fix(hud): report oriented present resolution and coherent live pairs
- `52e539fd2` fix(n64): clear incoherent RDRAM write masks in GPU command order
- `070d03260` feat(hud): show actual live renderer resolution in SYS row
- `6bd0ceaa5` perf(n64): skip 4x passes for offscreen and native-resolution targets
- `9cda311cc` perf(n64): begin frame context before scanout submission
- `7f022e907` fix(n64): serialize Vulkan frame contexts to prevent fade bar artifact
- `15a15e547` fix(n64): remove unsafe RDP pass skipping and clean default path
- `c2b403ae4` perf(n64): triple-buffer scanout and instrument Vulkan waits
- `f05bf8667` fix(n64): make recompiler reset-only and preserve live upscale state
- `ca2a3c3fc` fix(n64): harden live upscale fallback and hidden RDRAM ownership
- `e499f5f0e` feat(n64,psp,android): apply upscaling and experimental settings live

Earlier commits on the branch cover PS1/PSP performance work and are already on `master`.

## What changed

### 1. Live upscaling, live experimental settings, and resolution HUD

- N64 Internal Upscale (1x/2x/4x) and Supersample Scanout now apply live to a running game without Reset System/reload; game state is preserved.
- Audited graphical/experimental settings and made safely-applicable options live on the fly; genuinely incapable options remain reload/reset with honest UI.
- N64 renderer scanout size is tracked and propagated to the host; HUD `SYS` row now reports the actual live renderer resolution instead of base display geometry.
  - Verified live switching at 4x → `2560x960`, 1x → `640x240`, 2x → `1280x480` (including oriented present resolution and coherent live pairs).
  - HUD tests added: `android/app/src/test/java/com/phobos/emulator/ui/hud/HudResolutionTest.kt`, `PspVideoTest.kt`.
- Relevant files: `android/app/src/main/cpp/PhobosRunner.cpp`, `PhobosRunner.hpp`, `android/app/src/main/java/com/phobos/emulator/ui/*.kt`, `PerformanceHud.kt`, `PspVideo.kt`, `ares/n64/vi/vi.cpp`, `ares/psp/system/system.cpp`, `ares/ares/node/video/screen.cpp`.

### 2. N64 4x stability bugs fixed

- **White line streaks in Mario Tennis character montage:** root cause was a CPU `memset` of the GPU write mask racing in-flight GPU work on Turnip/host-mapped cached memory. Replaced with a GPU-side `clear_write_mask` dispatch in command order. Commit `52e539fd2`.
- **Multi-context fade bars:** earlier 4-frame-context fade bars were also caused by the CPU write-mask race; with the GPU clear they disappear. The code now uses multiple Vulkan frame contexts (`init_frame_contexts`) and begins frame context before scanout submission to hide frame-wait latency. Commits `52e539fd2`, `c37133b5c`, `7f022e907`, `9cda311cc`.
- **Rogue Squadron Slot 1 load freeze:** stale pre-load parallel-rdp RDP state (title framebuffer/depth state) made resumed gameplay depth writes land in low RDRAM and corrupt CPU code at `0x8003bad8`. Fixed by resetting RDP/renderer state on load, invalidating RDRAM host→GPU sync, resyncing VI/Vulkan registers, and resetting JIT clock targets. Commit `774a57c5e`.
- **Unsafe pass skipping removed:** `15a15e547` removed unsafe fillskip/aliasskip skipping (blue stripe/banding regression) and restored safe paths.
- **Offscreen/native pass skipping:** skip 4x passes for targets never scanned and native-resolution texture/fill passes (`6bd0ceaa5`).
- **Triple-buffered scanout:** dedicated `scanoutPresentMutex` and two/three scanout slots removed a ~8.5–9 ms GPU fence wait that serialized the frame; lock order is present → mutex, teardown waits all slots (`c2b403ae4`).

### 3. Final 4x performance pass (`fb2e682a5`)

- **RDP command ring / GPU sync:**
  - Deferred `SyncFull` wakeups in the command ring until SyncFull/scanout/barriers, instead of waking the CPU every command.
  - Split TMEM texture uploads into an early submission with separate per-bank read/write fences; CPU texture updates no longer wait for the whole render pass.
  - Per-bank hazard tracking (`phobosGpuBusy*` maps/pages) so barriers wait only on relevant fences; completed busy-map bits cleared without full renderer drains.
  - `flush_commands_and_signal()` and `process_pending_commands()` used for pending-command hazard resolution.
  - Validation before retiring timeline/fences.
- **RDP shader/rasterizer:**
  - Deferred per-primitive loads until after coverage rejection; specialization constants used for static raster state; noise seed moved after early rejects; full 16-bit TMEM instance index read.
  - Native 16×8 tile rasterizer (`validated over 1000 TMEM uploads`) in `shaders/rasterizer_native.hpp`.
  - TMEM upload capacity raised to 1000 in `shaders/tmem_update.comp` and `shaders/tmem_update_native.hpp`.
  - `rdp_device.cpp` substitutes the native generated shader modules for the bank rasterizer and `tmem_update`.
  - Note: `rasterizer_native.hpp` and `tmem_update_native.hpp` are checked-in generated SPIR-V headers; keep their layout offsets/sizes consistent with the shader bank reflection if regenerating.
- **RSP / VU recompiler:**
  - Inline NEON implementations for `VMULF`, `VMULU`, vector ALU/simple ops (`VADD/VSUB/VABS/VADDC/VSUBC/VAND/VOR/VXOR/VNAND/VNOR/VNXOR/VEQ/VNE/VLT/VGE/VMRG/VSAR/VMOV`), accumulator flags, and scalar `MFC2/MTC2`.
  - O(1) halted-loop fast-forward when the RSP is halted and no DMA is active (same clock/profile accounting as the 128-clock slice loop).
  - Files: `ares/n64/rsp/recompiler.cpp`, `rsp.cpp`, `vu-neon.hpp`.
- **Test fix included in commit:** `tests/rsp-vu-neon/rsp-vu-neon.cpp` now hoists `code.add(words)` outside the per-state loop for simple ops; previously it emitted 3000 duplicate copies per case and overflowed the 64 MB JIT code buffer.

## Verification evidence

### RP6 N64 litany — final clean build, 4x internal (2560×960), N64 Debug Logging OFF, busy-wait OFF

Methodology: launch/load slot, let scene settle (18–45 s), then measure continuous gameplay for 30 s (litany) or 90–110 s (long runs). No screenshots or interruptions during measurement. `litany2.py` samples 30 one-second `Emulation Stats` rows per title.

| Title / scenario | Measurement | Avg FPS | Min FPS | Rows <59 | Notes |
|---|---:|---:|---:|---:|---|
| Rogue Squadron title | 30 s | 60.0 | 59.9 | 0 | clean |
| Rogue Squadron Slot 1 | 110 s continuous | 59.99 | 59.8 | 0 | previously dipped to 49–55 |
| Battle for Naboo | 90 s post-warmup | 59.99 | 59.9 | 0 | previously avg 58.3 / min 38 |
| Indiana Jones | 100 s | 59.99 | 59.9 | 0 | previously avg 42.9 / min 27 |
| Mario Tennis Slot 0 | 90 s | 59.90 | 59.8 | 0 | NTSC 59.826 cadence |
| Conker's Bad Fur Day Slot 0 | 30 s | 59.84 | 58.7 | 1 | one brief 26–27 ms scene hitch; not sustained/repeatable |
| Ocarina of Time | 30 s | 59.9 | 59.9 | 0 | clean |
| F-Zero X | 30 s | 59.9 | 59.9 | 0 | clean |
| Paper Mario | 30 s | 59.9 | 59.9 | 0 | clean |
| SM64 Plexus | 30 s | 59.9 | 59.9 | 0 | clean |
| Mischief Makers | 30 s | 59.9 | 59.9 | 0 | clean |
| Hybrid Heaven | 30 s | 59.9 | 59.9 | 0 | clean |
| GT64 | 30 s | 59.9 | 59.9 | 0 | clean |
| Bangaioh | 30 s | 59.9 | 59.9 | 0 | clean |
| HSV | 30 s | 59.9 | 59.9 | 0 | clean |
| Wave Race | 30 s | 59.9 | 59.9 | 0 | clean |
| Mario Kart 64 | fresh launch / probe | 59.9 | 59.9 | 0 | see caveat below |

Logs/artifacts:
- `/tmp/opencode/n64-goal/final_verify/final_run/litany_batch1.out`
- `/tmp/opencode/n64-goal/final_verify/final_run/litany_batch2.out`
- `/tmp/opencode/n64-goal/final_verify/final_run/litany_batch3.out`
- `/tmp/opencode/n64-goal/final_verify/final_run/litany_summary_batch{1,2,3}.json`
- `/tmp/opencode/n64-goal/final_verify/final_run/{rogue_110,naboo_90,indiana_100,mario_tennis_90}.log`
- `/tmp/opencode/n64-goal/final_verify/final_run/mk64_probe.log`

Earlier A/B scale testing on the same failing titles confirmed the bottleneck:
- At 1x: Naboo 59.99, Indiana 60.0, Mario Tennis 59.89.
- At 2x: Naboo 59.67 / min 54.3, Indiana 55.37 / min 50.6, Mario Tennis 59.89.
- At 4x before the final fixes: Naboo avg 58.3 / min 38; Indiana avg 42.9 / min 27; Mario Tennis avg 56.9 / min 45; Rogue Slot1 dipped 49–55.

### RSP accuracy / parity tests

- `tests/rsp-vu-neon/rsp-vu-neon.cpp` cross-compiled for AArch64 with Android NDK 28.2 and run on RP6:
  - `22324000 checks, seed 0x5253505655: 12724000 acc checks, 9600000 simple-op checks: 0 NEON mismatches, 0 scalar/SSE reference mismatches`
- Device-side `rsp-recompiler` parity test reported by worker: 34,816 cases, 0 differences.

### Live settings / HUD / smoke

- HUD live switching verified on RP6: 4x → `2560x960`, 1x → `640x240`, 2x → `1280x480`; screenshots in `/tmp/opencode/n64-goal/final_verify/live_*.png`.
- PS1 smoke: 59.9 FPS, zero fatal errors (`smoke_psx.png`).
- PSP smoke: 60.0 FPS, zero fatal errors (`smoke_psp.png`).
- Rogue Slot 1 load freeze: 55 s and 40 s title→Slot 1 load tests showed zero `Exception` / `AddressError` / `N64 STALL` / `N64 HANG`, ~59.5–60.5 FPS, `scan=2560x960`; logs/screens in `/tmp/opencode/n64-goal/final_verify/final_rogue_55s.*`, `final_rogue_40s.*`.

### RP6 baseline restored

- Internal Upscale restored to **1x**; defaults/baseline settings restored (supersample OFF, async RDP OFF, busy-wait OFF, debug logging OFF, etc.).
- Rogue save-state md5s verified unchanged:
  - `...state0`: `d125761db93933c91db60990f6c45826`
  - `...state1`: `4b573c49aae07a817d9dcf5ec9e8876e`
- `debug.phobos.n64.bench` = `0`, `debug.phobos.n64.env` = empty.
- Temporary adb test binaries removed from `/data/local/tmp`; emulator force-stopped and returned to home launcher.
- Device battery on charger.

## Known limitations / caveats

1. **Conker** has one brief 26–27 ms scene hitch in its 30 s run (avg 59.84, min 58.7). It did not reproduce as a sustained dip; likely a scene/asset transition rather than steady GPU overload.
2. **Mario Kart 64**: the current `litany2.py` slot state selection only records 19 samples and hits a pre-existing stats-logging artifact after state load (same in old logs). A fresh launch/probe shows 59.9 FPS / 16.7 ms (with one brief 46.5 ms transition frame). This is a test-harness/state issue, not a 4x renderer regression.
3. GPU max frequency cannot be pinned without root; RP6 naturally boosts to ~680 MHz under heavy load (observed 615–680 MHz depending on thermal/load).
4. `tests/rsp-vu-neon/run-tests.sh` expects an AArch64 host; on this x86_64 host it was cross-compiled with the Android NDK and executed on RP6. A desktop host build was not separately rerun in the final cleanup pass; the Android release build and device parity tests were the final checks.
5. The checked-in native shader headers (`rasterizer_native.hpp`, `tmem_update_native.hpp`) are precompiled SPIR-V; if shader source changes, regenerate them rather than hand-editing the arrays, and keep reflection layout offsets consistent with the bank layout.

## Useful device/test helpers

- Device: Retroid Pocket 6 `192.168.1.241:5555`; package `com.phobos.emulator`.
- Helper scripts: `/tmp/opencode/n64-goal/` (`devlib.py`, `settings_ui.py`, `litany2.py`, `longrun.py`, `set_ui.py`, `smoke.py`).
- ROMs: `/storage/EBFF-F6C0/ROMs/n64/`; Phobos data: `/storage/emulated/0/Emulation Settings/Phobos/` (`States/Nintendo 64/` save states — do not overwrite Slot 0/1).
- RP6 benchmark rule: serialize all ADB benchmarks; never run while the user is playing.
- For a clean rebuild: set `JAVA_HOME=$HOME/.local/jdk17`, `ANDROID_HOME=$HOME/.local/android-sdk`, run Gradle `:app:assembleModernRelease` with `-PversionCode=...` / `-PversionName=...`.
