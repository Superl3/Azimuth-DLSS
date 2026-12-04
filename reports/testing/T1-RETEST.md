# T1-R — independent reproduction with direct proxy and native extent diagnostics

## Decision

**Release/runtime gate remains FAIL.** This retest adds independent observations to T1-FINAL.md and does not replace or silently promote the original exploratory performance numbers. The tested E commit is `c2659abd06d32b7bb121f33578a5d4e8061cc43d` (CI 47424572315, experimental artifact 15887814556); the prior evidence commit is `a1616d20ec4777a5c8ee68cf77aa6487e04d36df`. PR #19 was verified to retain the fixed E head before retesting. The existing evidence PR #20 is the destination. No product source was changed.

### Method and limitations

- Fresh 32-file backup plus the UTF-16 game configuration, with SHA-256 verification. Exact E experimental artifact reused from T1 and its manifest hash checked. The direct installation maps the package DXGI proxy to `dxgi.dll`, rather than loading it behind the existing ReShade front as `dxgi-dlaa.dll`. Matched NGX and Streamline bridge binaries for owned SR runs; existing NVIDIA runtime retained. RenoDX NR/MFG addons removed during the runs. No FG enabled.
- Native performance attempt: no DXGI mod or ReShade/NR/MFG loaded; 1600p requested, HDR on, original graphics settings, existing unrelated game utility mods retained. Capture on a live game scene with PresentMon 2.6.0, 65 s, whole-board GPU telemetry, focus logging. Persistent Model List dialog seen in prior T1 not visible at the start of this attempt; Edge became foreground during capture. No force-closing of unrelated apps or repeated foreground stealing to manufacture a valid measurement.
- Separate Native trace-only diagnostics at 1600p and 1080p, E proxy installed directly, explicit process-local `AZIMUTH_SR_MODE=trace`, `AZIMUTH_SR_TRACE_BUDGET=4000`, `AZIMUTH_DEBUG_PRESENT_TRACE=1`, `AZIMUTH_DEBUG_VISIBLE_SR=0`; owned bootstrap intentionally bypassed. Logs explicitly confirm no DLAA/NGX dispatch or injected motion replay. These are instrumented diagnostics, not pure native performance runs.
- Direct ManagedFG and NativeSR Profile 1: exact same E configuration as prior T04/T07 diagnostic runs, HDR/Quality/HUD Delta target, 1080p internal request, FG=0, multiplier=3, ProducerGPUWait=0, SceneCopyLineage=0, MotionRecordingGate=0, FreezeTrace=1, TransitionTrace=1, MotionGapTrace=1, LockTrace=0, GPUTiming=0, ShaderDisasm=0, ReplaceNativePostFX=0, baseline blur/preset/LOD and opt-in visual flags off. No producer wait override or gate relaxation. Startup environment stripped of inherited AZIMUTH_/FH2_ overrides. Direct proxy loading and module lists checked. ManagedFG legitimately loads its sidecar/interposer despite FG OFF; NativeSR does not. ReShade child proxy and RenoDX addons absent from both observed module lists.
- Both direct SR runs reached actual free roam. Separate live FreezeTrace snapshots captured before graceful close. No comparable active-SR race endurance, full HDR capture, or independent repeat performance matrix was obtained. Foreground changes sometimes prevented scripted input; the test never sent inputs to a different PID.

## R01 / R02 — actual native scene extent

| Diagnostic | Scene Color (format 26) | Native velocity (format 34) | HDR/output observation |
|---|---|---|---|
| R01-trace | 3840x1600, 64/64 resolve samples; evaluated=0 | 1920x800, 64 samples | Observed swapchain size 3840x1600 twice; successful PQ color space 12 |
| R02-trace | 2592x1080, 64/64 resolve samples; evaluated=0 | 1296x540, 64 samples | 2592x1080 observed at creation, successful ResizeBuffers request 3840x1600, successful PQ color space 12 |

Both trace-only runs loaded the direct E proxy, no Streamline sidecar/interposer or RenoDX addons, and zero successful NGX probe samples. The actual scene extents are now independently observed, rather than inferred solely from the game INI. These trace-only runs do not independently prove that the pure native performance capture maintained the identical physical backbuffer, nor establish actual monitor output or HDR fidelity. Low-resolution native has a logged successful 3840x1600 resize; no per-Present native low physical buffer inspection is available in this trace-only run.

R01-static (pure native, separate run): 5,685 application frame rows, 64.964 s frame span, 87.510 Application FPS, mean 11.427 ms, P50 10.983 ms, P95 16.627 ms, P99 16.746 ms, 1% low 35.594 FPS, average GPU Busy 11.052 ms, GPU utilization 96.98%, whole-board VRAM 9,460.42 MiB. Only 38/66 foreground samples; 3,310 independent flip and 2,375 composed flip rows. **BLOCKED for formal performance comparison**. No new comparable pure Native Low capture, three-repeat baseline, or supported SR improvement percentage. T1-RETEST-PERFORMANCE.csv preserves the reference capture with comparison_eligible=NO.

## R04-direct — ManagedFG failure independent of ReShade

Profile 1, direct proxy, diagnostics enabled. The original F1 is reproduced:

- 5,921 distinct resolve IDs with `producer_not_ready`; all 5,921 producer samples: submitted state 2, current 0, completed 0, ready 0, gpuDeferred 0, sameList 1, waitAttempted 0. All 5,921 Final candidate rows routed=0, zero Final GPU completion, zero live recovery.
- First live loss Resolve 447, reason producer; producer recording 5023, consumer/final recording 5025, producer state submitted/current 0, finalMissing=0x0.
- New queue correlation: for each producer row, the same Resolve and consumer recording select one distinct list in VISIBLE FINAL_CANDIDATE. Exact (Resolve, consumer recording, list) PREVIEW SUBMITTED rows identify a single observed consumer queue. All **5,921/5,921** such queue values equal the producer queue value; sameList=1 in the producer rows. This is a CPU-observed correlation of logged queue identity, not proof of GPU execution order, legality of resource reuse, or permission to bypass the completion/dependency gate. Review prior submitted recording lifetime, actual fence signal ordering and legal same-queue handoff.
- 12/12 sampled SR PROBE RESULT CPU API returns ok=1; 16/16 sampled NGX input rows ok=1/fresh=1 at 2592x1080 -> 3840x1600. The SR frame descriptors report color/depth/MV/resolve all 2592x1080. These are not proof of visible GPU output or NR execution.
- Last pool sample: directAlloc=1, directReuse=5614, directRecorded=5615, fenceReuse=11227, postfxReuse=0.
- Freeze reader snapshot: begun/completed reservations 2,210,391/2,210,391, zero dropped, unstable, outstanding. This is not a deadlock or GPU-completion proof.
- Sidecar and interposer loaded as expected, no ReShade child or NR/MFG addon modules loaded. Therefore a ReShade-only explanation of the observed producer failure is not supported.

Audit focus: `preview_sr_ready` in src/preview_capture.inl, `azpv_source_ready` and `azpv_source_defer` in src/preview_batch_policy.h, submission/dependency and lifetime/fence paths, `producer_not_ready` in src/replay_bindings.inl. Do not turn a same-queue identity sample into a universal synchronization exemption.

## R07-direct — NativeSR failure independent of ReShade

Profile 1, direct proxy, diagnostics enabled. The original F2 is reproduced:

- Native output generation 4 accepted, 3840x1600, format 24, 3 buffers, color space 12 known, displayVerified=0, retainedRefs=0.
- All 6,265 logged non-test DXGI PRESENT_BEGIN samples have bufferOK=1, 3840x1600, format 24, 3 buffers; 6,265 matching successful PRESENT_END observations. These are call counts, **not Application FPS or display FPS**.
- All 32 native Final-target samples: 3840x1600, outputReady=1, matched=0. Native backbuffer lifetimes 116/118/119; observed Final lifetimes 113/115. Sampled Final resource pointer set has zero overlap with either qualification-buffer pointer set or actual non-test Present buffer pointer set.
- First loss Resolve 459, reason no_group, target lifetime 113, finalMissing=0x80. 6,266 logged Final candidate rows routed=0, zero Final GPU completion, zero live recovery.
- 12/12 sampled NGX API successes and 16/16 sampled valid fresh NGX input rows during initial probe; no inference of continuous SR workload. Actual subsequent copy or composition from native Final to physical output still unproven; distinct Final target is established.
- No mod Streamline sidecar/interposer or ReShade child/addon loaded. Freeze reader snapshot: begun/completed reservations 1,034,012/1,034,012, no dropped, unstable or outstanding rows.

Audit focus: `native_sr_dxgi.inl`, `native_sr_policy.h`, `azn_work_requested`, the direct Final admission in `preview_capture.inl`, and the game's real Final-to-physical-output path. Output qualification alone is not proof that the NGX output was presented; no broad pointer or size-only acceptance.

## Gate and status

| Item | Retest result |
|---|---|
| Fixed E SHA / artifact / direct installation | PASS |
| Native actual render extent diagnostic, both modes | PASS |
| Native low output resize and PQ request | PASS (not monitor/display proof) |
| Controlled native Application FPS baseline | BLOCKED (focus contamination) |
| ManagedFG P1 visible SR, direct proxy | FAIL |
| NativeSR P1 visible SR, direct proxy | FAIL |
| FreezeTrace acquisition and reader, both SR runs | PASS |
| Active SR race/menu freeze and input loss | NOT_EXERCISED (visible SR prerequisite failed) |
| T05 HUD override; T08–T11 strict gates; T12–T14 NR/FG; calibrated quality; GPU scope costs | NOT_EXERCISED / BLOCKED |

The 32/33 restoration comparisons match the fresh backup after test shutdown (only azimuth_dlaa.log changed during testing); all backed-up DLL, INI, addon64 and game data configuration hashes match. Game closed. The new diagnostic logs remain locally, and game position/progress could have changed through live play. No forced termination or source edits. Transient MCP initialization conflicts were rechecked against the actual process state before retrying.

## Evidence and next action

Local private evidence root: `D:\FH2-T1R-c2659abd`; original T1 evidence remains in `D:\FH2-T1-c2659abd`. Retest root has fresh backup, verified artifacts, per-run applied configurations, launch settings, module lists, raw logs, PresentMon/GPU/focus CSVs, snapshots, two 811,072-byte FreezeTrace binaries and reader JSON, restoration verification and local analysis scripts. No raw shader bytecode, memory dumps, private desktop captures or address-bearing logs are uploaded. The sanitized `T1-RETEST-LOG-SUMMARY.json` records hashes and aggregate observations; `T1-RETEST-PERFORMANCE.csv` is a reference-only result.

The next useful gate is independent technical audit on E and both T1 evidence reports. Prioritize the two independently reproduced output blockers; preserve resource lifetime and input validation. Do not spend the full dependent performance/FG/quality matrix on native fallback and call it SR validation. After a separately authorized corrected candidate passes CI, first establish genuine visible SR and output lineage, then collect the controlled Native/SR performance matrix and reproduce the original active-SR race freeze. No merge authorization.
