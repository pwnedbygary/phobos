# Phobos development process

Applies to every agent-authored code, test, documentation, diagnostics, fix,
amendment and release commit in Phobos. Root `AGENTS.md` is the authoritative summary for
every AI agent working in this repository (documentation hygiene, the review gate, the
device rules); this file is the per-change workflow agreement, not an installed hook.
Platform-generated checkpoints and unrelated repositories are excluded; copying the
portable template elsewhere requires explicit adoption.

## Documentation maintenance & hygiene

Mandated by root `AGENTS.md` and binding on every change here:

1. **Keep docs current on every change:** whenever code changes land, a bug is fixed, or a
   task finishes/changes direction, update the relevant entry in `docs/implementation-plan.md`,
   `docs/performance-audit.md` and `docs/handoff.md` in the same change.
2. **Replace/prune — do not endlessly append:** remove obsolete plans, superseded draft
   statuses ("not yet tested on device") and ancient logs rather than growing multi-megabyte
   append-only journals. Keep `docs/handoff.md` focused on current active state and recent
   milestones; git history is the archive.
3. **No temporary/duplicate docs or private paths:** never commit duplicate handoffs (e.g.
   an uppercase `docs/HANDOFF.md`), one-off scratch notes, or host-specific paths
   (`/home/...`, `/tmp/...`, `.gemini/...`, worktree paths).
4. **Keep links and CI references intact:** before deleting or renaming any doc, grep
   `README.md`, `.github/`, `tools/` and `docs/` to verify nothing references it, and update
   any stale cross-links found.

After a documentation change, verify zero broken relative Markdown links, a clean
`git diff --check`, and `python3 tools/progress/render.py --check` when progress generation
was touched.

## Per-change gate

1. State one coherent scope, files, prerequisites, invariants and stop conditions.
   Verify branch, HEAD, dirty/staged/untracked files, upstream and dependencies.
   Preserve unrelated work and the reconciled import; never reset or force-push.
2. Implement only the minimum evidence-justified change. Preserve saves, signing
   identity, timing defaults and verified multi-system behavior. For performance,
   classify observations, derived results, pinned comparisons, hypotheses and unknowns.
   Comments and historical handoffs are not fresh native evidence.
3. Run proportionate checks through the real production path. For behavior changes,
   prefer failing-before/passing-after fixtures with independent expected results.
   Compile affected translation units with the actual Android configuration.
   Record exact commands, toolchains, outcomes, failures and unavailable checks.
   Host tests/builds never substitute for device validation.
4. Update `docs/handoff.md`, `docs/implementation-plan.md` and `docs/performance-audit.md` in
   the same change (root `AGENTS.md`, "Documentation maintenance & hygiene") with scope,
   source/APK identity, observations, hypotheses, actual checks, limitations and next eligible
   experiment. Do not claim an edit landed without inspecting it.
5. Freeze the snapshot: base HEAD, explicit intended paths, full binary-capable
   tracked diff, deletions/modes, and SHA-256 of every intended existing/new file.
   Include untracked and ignored-new intended files explicitly: plain `git diff`
   omits them. Save the manifest and diff outside the snapshot to avoid recursive
   self-hashing. Record the diff's SHA-256 too.
6. Obtain independent read-only review from a separate agent/session or human.
   Supply exact base, manifest, diff, full new files, requirements, source context
   and check results. Reviewer must recompute hashes and rerun relevant checks,
   not accept the author's summary. No reviewer edits, commits, pushes or device actions.
7. Require PASS / NEEDS CHANGES / BLOCKED, severity and evidence for each finding,
   actual verification, and separate nonblocking suggestions. Resolve every finding
   by correction or evidence-backed disposition. If the reviewer expires, give a
   fresh reviewer the previous findings. Any subsequent edit requires delta review.
   Unavailable independent review means COMMIT BLOCKED; retain the patch.
8. Only PASS for the exact final snapshot permits commit. Recheck hashes and scope;
   stage explicit paths (never broad `git add -A` or `git add -u` sweeps).
   Check the staged diff matches the review. Include reviewer/verdict, manifest and
   diff hashes, and rerun results in the commit message or durable external review
   record referenced there. PASS is not proof of speedup or release readiness.
9. Publish non-force to the agreed branch after an approved commit when publication
   is authorized. If remote advanced, stop, safely reconcile, retest and re-review.
   If credentials/publication are unavailable, report local commit and PUSH BLOCKED.
   Managed task merge/publication may perform this step; do not independently push
   around that workflow.

## Phobos checks and invariants

- Documentation-only changes: whitespace/diff checks, link/path checks and
  independent citation/claim review; an APK rebuild provides no extra doc evidence.
- Delegated shell workers follow bounded waits: every device/process wait is bounded, the
  prerequisite process is confirmed to exist before waiting, a repeated failure exits with the
  verbatim error, final reports carry deliverables only, and the coordinator verifies hangs
  from the host side (`ps`, `adb devices`, `file`, `losetup`) and cleans up leftover
  PIDs/loop devices before a retry. (The former `docs/coordinator-prompt.md` carried the
  detailed patterns; it is superseded by this file and root `AGENTS.md`, and its text is in
  git history.)
- Android builds: `bash scripts/build-replit.sh assembleLegacyDebug` (or the exact
  requested flavor). The wrapper currently pins Gradle 9.6.0, AGP 9.3.2, JDK 17,
  CMake 3.22.1; SDK setup requests NDK 28.2.13676358. Verify actual versions each run.
  Do not copy the supplied Mupen guide's Gradle 8.4 / AGP 8.2.2 or DD test commands.
- Android unit tests (JVM, both flavors):
  `bash scripts/build-replit.sh :app:testLegacyDebugUnitTest :app:testModernDebugUnitTest --continue`
  (or the same tasks with `./gradlew` in `android/`). CI's Android Build runs them on every
  pull request, master push and tag, and publishes neither its release nor the nightly when
  they fail.
- Releases: update `docs/progress/data.json` and run `python3 tools/progress/render.py` to refresh README.md's
  Development progress section, docs/progress.md and their charts (`--check` confirms they match the data).
- Missing submodules/SDK/device are explicit blockers for their respective checks.
  Use repository tests applicable to touched paths; never invent suite results.
- Keep Vulkan SyncFull waiting and DP interrupt order. Before any async proposal,
  audit RDRAM/hidden-memory visibility, framebuffer reads, reset, unload and states.
  Never acquire `vulkan.mutex` in the abandon path.
- No blind timing, cache-coherency, renderer or RSP replacement. Profiling must be
  bounded, opt-in and overhead-tested; preserve normal release behavior.
- Never publish keys, private workspace metadata, copyrighted games/firmware,
  raw captures or diagnostic binaries without explicit appropriate authorization. Authorized by the owner on
  2026-10-06: the PSP core's built test programs (`tests/psp/programs`, built from `tools/psp-test-programs`) and
  their PSP's round-3 GE measurements (`tests/psp/measurements/ge-round3`), kept so any machine runs every test.
  Authorized by the owner's task on 2026-10-11: round 6's GE measurements from the same PSP
  (`tests/psp/measurements/ge-round6`, packed with xz), for the same reason.
  By the owner's task on 2026-10-18 (round 8's results, its measured8 test and the GE timing's fit from the
  repository): round 8's measurements from the same PSP (`tests/psp/measurements/ge-round8`, packed with xz).
  Authorized by the owner on 2026-10-18: round 9's GE measurements from the same PSP
  (`tests/psp/measurements/ge-round9`, packed with xz), for the same reason.
  Authorized by the owner on 2026-10-18: round 10's GE measurements from the same PSP
  (`tests/psp/measurements/ge-round10`, packed with xz), for the same reason.
  Authorized by the owner on 2026-10-18: the re-runs of rounds 2 to 9 in round 10's session on the same PSP
  (`tests/psp/measurements/ge-reruns-round10`, packed with xz), for the same reason.
  Authorized by the owner on 2026-10-18: round 10b's GE measurements from the same PSP
  (`tests/psp/measurements/ge-round10b`, packed with xz), for the same reason.
  Authorized by the owner on 2026-10-18: round 10c's GE measurements from the same PSP
  (`tests/psp/measurements/ge-round10c`, packed with xz), for the same reason.
  Authorized by the owner on 2026-10-18: his GE profiler captures of games on the same PSP
  (`tests/psp/measurements/ge-captures`, packed with xz: timing records, game IDs and thread names, the firmware's
  and ARK's versions; no game content), so the GE timing's 15% check runs from the repository.
  Do not uninstall or clear app data to run a comparison.

See root `AGENTS.md` and the
[performance baseline](performance-audit.md).
