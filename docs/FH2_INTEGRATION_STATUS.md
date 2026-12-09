# Integration status — v0.3.0-alpha.3 (main) & historical alpha.2 record

2026-12-05. Not a stable release or hardware certification.

## Runtime provenance

- Runtime source: `dda72bbabf918f86e7b198b8443ab10cf6002e1f` ([CI 47530303358](https://github.com/Superl3/Azimuth-DLSS/actions/runs/47530303358), PASS).
- Experimental artifact 15937330460 archive SHA-256: `0855f2ef18b07859a19ac6fee710e3bd4ca0c794d82b37a0b41ecfd04d801f2d`; downloaded archive and 49 manifest files verified.
- Source tree: `299051506982e80d7bf511c4f639add91c9fe754`.
- Previous local game evidence is not evidence of execution of this CI artifact or the alpha.2 package.
- Prior 800p base: `da1a23c729496c72b05bd4f3a2abcb1ab6a3d35b`; automatic FG fix: `4193205c0e6c25256818168c97e94f89430111a5`. Gap tracing added at dda72bb.

## Local real-game evidence (separate runs)

Normal Azimuth 1.0.4 launcher, RTX 4080, HDR, 1920x800 -> 3840x1600 Performance, no unsupported-720 exception. Existing ReShade front, RenoDX, NR and NVIDIA runtime retained. AutoFG=1 requests FG after gameplay and geometry readiness, with FrameGeneration=0 at startup.

| Trial | Successful tag / SDK query pairs | SDK frames-since-query histogram | Final submit / GPU-complete pairs |
| --- | ---: | --- | ---: |
| Automatic 2x | 544 | 1:4, 2:540 | 565 |
| 4x requested, old forced 3x | 1020 | 1:11, 3:1009 | 1036 |
| Automatic 4x, game-controlled | 823 | 1:4, 4:819 | 839 |

Source: original local batch evidence summaries from 2026-12-05, runs ending 230757, 231148 and 232126 respectively; final 4x display-analysis.json was also checked. Private raw logs, proprietary binaries and dumps are not included in this repository.

Final 4x: MFG Unlocker 1.12.1, archive SHA-256 `fc5afd831c1fea5b6c0ecc7a47b0a14b37d78a0f0eecbbfba72459f14a061977`, ForceMultiplier=0 (game request), Streamline 2.14.1, FG 310.9.1. Three generated frames requested. One continuous matched SDK interval of 28.49 s with no OFF event. Matching PID and physical swapchain: PresentMon 2.6.0 counted 3107 unique displayed timestamps across 28.46 s, 109.1 displayed frames/s. Rows labeled Application; no independent per-frame generated/application classification. The earlier forced-3x run reported about 104.9 physical-chain displayed frames/s in a different drive. Do not compare the two drives as a performance benchmark.

The automatic 800p FG change preserves a copy record only for the observed same-queue read pattern, requires actual submission and restores RT state after FG copy. Existing write, fence, generation and physical output conditions remain. Independent coverage review and regression tests are still required.

## Open runtime gates

- SR gaps: Resolve 3879/5498 in earlier tests and 744 in the latest test were preceded by no_fresh_mv before no_group. Resolve 1050 recovered on the same target and completed on GPU. Do not infer scene type from log counts. SRGapTrace and MotionGapTrace must be exercised in an independent run; vendor Evaluate and visual observation do not establish fresh SR inputs. No stale or synthetic zero MV.
- UI: NativeUIReplay=0 in the latest trial; no qualified UI GPU rows. User reported a soft HUD. Verify same-scene HUD/minimap pixels and actual output-resolution GPU composition; no assumed mask or removal of UI.
- FG: Earlier unlocker-combination hangs / exit failures remain unresolved. Validate off/2x/4x in separate processes, same-scene map return, write/queue/generation/state coverage, and actual display attribution. Capture FreezeTrace and dumps before terminating a hung game.
- NativeSR, HDR/HUD/PostFX quality, NR-to-SR color lineage, controlled native-vs-SR application FPS/frame time, long-duration resource stability, and independent review remain NOT_EXERCISED or incomplete for the current candidate.

## Earlier integration record

Baseline fc0e217 / CI 47360830927. PR1-4,7-10,12 already in ancestry.
PR5/6 history merged with ours strategy intentionally: exact current
HUDless output and managed lineage supersede old implementation; legacy
PresentCopyTrace crop readback is retained in original branch history,
NOT enabled or ported into the current GPU lifetime/queue path.
PR11 release package, installer, license/README/templates and controls
integrated, preserving latest runtime mailbox, SR epoch, motion-gap and blur.
Old release two-DLL build retired; CI player and diagnostic artifacts separate.
Do not equate ancestry with runtime validation or merge with publication.
No branch deletion or removal of prior evidence. Main integration requires
successful CI and actual race validation. No stale/zero motion, forced FG
or cross-frame blur mismatch. See FH2_RACE_MOTION_TRACE.md.


## Alpha.3 consolidated checkpoint (2026-12-07; merged to `main`)

`experiment/fh2-v0.3.0-alpha.3` has been merged into `main`. It incorporates the alpha.3 metadata-lifetime and Native UI tail work plus recovered local cutscene/NR/SR/FG changes, with the locally exercised Bokeh delta available through `CutsceneSR=1`. The maintainer reports successful use; all 12 sampled `BOKEH_DELTA_RECORDED` rows match SR Final GPU completion at the same Resolve. Cutscene Bokeh UAV gating and GPU-fence copy retirement (plus owned-mode `mv_tex` GPU-fence retirement) are now implemented and host-verified; real-GPU hardware regression, all-cutscene MV continuity, and exact-candidate runtime validation remain open. See [the recovery and wrap-up report](../reports/parallel/ALPHA3-WRAPUP.md) for provenance, observed local log evidence, and release blockers. Historical alpha.2 numbers above remain historical; no candidate-specific hardware pass is implied.
