# AGENTS.md — rules for AI agents working on Phobos

Phobos is a multi-system emulator for **Android** and **desktop** (Linux, macOS, Windows), forked
from [ares](https://github.com/ares-emulator/ares). It runs 35 systems, including an N64 core with
a Vulkan/parallel-RDP renderer that holds 60 FPS at 4x internal resolution, and Phobos's own PSP
core (high-level-emulated kernel, an exact software renderer and two Vulkan renderers). The same
cores run in the desktop SDL 3 program. [README.md](README.md) describes what Phobos is; the docs
below describe how to change it.

## Where things are

| Path | What it holds |
|---|---|
| `ares/` | Emulator cores and components (the ares fork), including the PSP core (`ares/psp`) |
| `android/` | The Android app: Kotlin + Jetpack Compose UI, the C++ runner (`PhobosRunner.cpp`) and the JNI bridge |
| `desktop/` | The desktop program (SDL 3) |
| `nall/`, `mia/`, `libco/` | ares's standard library, ROM/image loader, cooperative threads |
| `tests/` | Host test suites (Allegrex, PSP, N64 RSP, Neo Geo CD, GBC boot ROM, and more) |
| `tools/` | The PSP runner and measuring programs, the progress renderer, asset pipelines |
| `docs/` | The living documentation — keep it per the rules below |

## Documentation maintenance & hygiene

Mandatory for every agent change in this repository:

1. **Keep docs current on every change.** Whenever code changes land, a bug is fixed, or a task
   finishes or changes direction, update the relevant entry in
   [docs/implementation-plan.md](docs/implementation-plan.md),
   [docs/performance-audit.md](docs/performance-audit.md) and
   [docs/handoff.md](docs/handoff.md) **in the same change**.
2. **Replace and prune — do not endlessly append.** Remove obsolete plans, superseded draft
   statuses ("not yet tested on device") and ancient logs instead of growing multi-megabyte
   append-only journals. `docs/handoff.md` carries the current active state and recent
   milestones only; git history is the archive.
3. **No temporary or duplicate docs, no private paths.** Never commit duplicate handoffs (an
   uppercase `docs/HANDOFF.md` beside `docs/handoff.md`, for example), one-off scratch notes, or
   host-specific paths (`/home/...`, `/tmp/...`, `.gemini/...`, worktree paths). A doc must read
   the same on every machine.
4. **Keep links and CI references intact.** Before deleting or renaming any doc, grep
   `README.md`, `.github/` and `tools/` (and the rest of `docs/`) to verify nothing references
   it, and update any stale cross-links you find.

After a documentation change, verify: zero broken relative Markdown links, `git diff --check`
clean, and `python3 tools/progress/render.py --check` passing when anything under the progress
generation was touched.

## Development process

[docs/development-process.md](docs/development-process.md) is the per-change gate. In brief:

- **Independent review in a clean context** (a separate agent/session or a human) before every
  authored commit; the reviewer recomputes hashes and reruns the relevant checks rather than
  accepting the author's summary.
- **Explicit file staging** only — never broad `git add -A` or `git add -u` sweeps.
- **Verified test/build evidence only.** A host build or test is never device validation; an edit
  is not landed until its result has been inspected.
- **No push without authorization**; no force-push; preserve unrelated work and never reset it.
- **Measure before changing a hot path.** Never claim a speedup from source inspection, FPS
  anecdotes or an unpaced run alone.
- **Orchestrator / lead session delegation.** In a lead or orchestrator session (managing or
  controlling subagents), delegate investigation, coding, builds, tests, device benchmarks and
  other execution grunt work to DeepSeek, DeepSeek free, or a smaller free worker model; keep the
  lead focused on planning, decomposition, prompting, inspecting verified artifacts/diffs/visuals,
  and gating reviews and commits. Always dispatch workers through OpenChamber **lead dispatch**
  (`lead.brief` + `lead.digest` tracks + `session.create` with `ownWork: true` and `directionId`)
  instead of the legacy `subagent` tool so every worker and track is visible and managed in the UI.
  Before creating any new child session (especially after an interrupted tool call), scan existing
  sessions (`mine: true` and `children: true`, `withStatus: true`) to confirm no session is already
  doing the same work. Individual solo sessions that are not acting as an orchestrator or being
  controlled by another session may do all of the work directly.
- **Low-quota local fallback & cross-family review.** When cloud token/quota usage is running low,
  route delegated grunt work to local worker models to preserve quota: prefer Nemochonk Nano
  (smarter, slower) for multi-step investigation, non-trivial edits and verification, or Qwen4
  (fast) only for tightly scoped, well-specified tasks with strict guidance. Avoid running
  different local models concurrently so local VRAM is not thrashed. Always pair weaker/local
  worker outputs (especially Qwen4) with an independent clean-context cross-family and adversarial
  review before committing.

## Quick build & test commands

Android (from `android/`; needs JDK 17+, an Android SDK with NDK 28.x and CMake 3.22.1, and
`git submodule update --init --recursive` first):

```sh
./gradlew assembleDebug          # debug APKs, both flavors (Legacy, Modern)
./gradlew assembleRelease        # release APKs, both flavors
./gradlew :app:testLegacyDebugUnitTest :app:testModernDebugUnitTest --continue   # JVM unit tests
```

`bash scripts/build-replit.sh <gradle task>` is the same wrapper with the Replit environment's
SDK/JDK paths set (used by `scripts/post-merge.sh`).

Desktop (from the repository root):

```sh
cmake --preset linux-x64                          # or windows-x64, windows-x64-cross, macos-universal
cmake --build build/linux-x64
ctest --test-dir build/linux-x64 --output-on-failure
```

Host suites for the cores: `tests/allegrex/run-tests.sh` and `tests/psp/run-tests.sh`, plus the
`ctest` suites under `tests/` (Neo Geo CD, RSP VU/NEON, GBC boot ROM, SGB scheduler, intro, and
others) that the desktop build registers.

Releases and progress: edit `docs/progress/data.json`, then run `python3 tools/progress/render.py`
to refresh README.md's Development progress section, `docs/progress.md` and the charts
(`--check` verifies they match the data).

## Device rules (RP6 and other Android targets)

- **Serialize all device benchmarks and profiling.** Never run them while the user is playing or
  another benchmark is active; check the device is idle first and never force-stop an active
  session. Restore any configs, save data or state files testing touched.
- Benchmark heavy in-game save states, not menus or title screens; use the same state/scene for
  A/B comparisons, interleave the runs on matched thermal state, and treat unpaired single-run
  deltas of a few percent as noise until reproduced.
- Verify what is actually rendered on screen, not what configs or logs claim; a passing host test
  does not prove a visual fix works.
- Keep saves; do not uninstall or clear app data to run a comparison.
