# T1 — integrated FH2 runtime evidence and SR output blockers

## Decision

**Runtime release gate: FAIL.** The E integration build launched and rendered native gameplay, but no successful visible SR Final GPU completion was observed in any of the four SR configurations or the additional diagnostic run. Two different output gates explain the observed failures. Do not interpret successful NGX evaluation, direct-output allocation/reuse, native output qualification, Present callbacks, or fallback FPS as working visible SR. No performance improvement, original race-freeze resolution, or release readiness is claimed.

This is a completed evidence handoff for the attempted scope, not a completed T01–T14 matrix. Continue independent audit before selecting a corrective implementation. No product source, main branch, E worktree, game save rollback, or unsafe gate override was performed.

## Provenance — PASS

- Integration PR: #19; branch experiment/fh2-e-integration.
- Tested commit: c2659abd06d32b7bb121f33578a5d4e8061cc43d; CI run 47424572315, push event, exact head SHA and Windows build successful.
- Experimental artifact 15887814556: SHA-256 a8c29fa5a66f365082bd1b18c4f8cfe3ac34d0e9c8843734f6f277d4e6f307d2.
- Release artifact 15887849491: SHA-256 48b7d428c91fb806fd703ac4bb702c7a7cb600719998579d77cd36de134a59bd.
- Debug artifact 15890047819: SHA-256 f78139d1fd7fa1e7194312156e3c343818788840268987c2bc465dbcae58896e.
- All three archive digests checked against remote metadata; experimental/release manifests checked for 48/20 entries. Debug DXGI binary hash matches. Installed experimental binaries verified against manifest:
  - dxgi.dll (installed as dxgi-dlaa.dll in the original ReShade chain): 8ae2663d7394a81d8a05394259a5a097d1a94ca818cfdd4f00a383da8a6d2e62
  - azimuth_ngx.dll: a7a375833e8e22252867eb276bfa510a4933466e628671526aaf4db65c2b4d35
  - azimuth_streamline_live.dll: 4f52a77c143f6203b95267a708532d7dfbe0ac0a45fbe35c9c9074ff72a2f25b
- Existing NVIDIA runtime binaries were retained rather than silently substituted. DLSS 310.9.16.0; DLSS-G 310.9.1.0; Streamline 2.14.1.0. Existing ReShade front (6.8.0) retained on SR runs; NR and MFG Unlocker addons temporarily removed.

## Test environment / method

RTX 4080, driver 621.24, desktop 3840x1600 HDR. Game launcher configured fullscreen, HDR on, 120 fps target, display aspect, AA off, ultra graphics/shadows/reflections/scenery/car/blur, 16x filtering. Original UTF-16LE game INI retained, only requested resolution height changed to 1600 for T01 or 1080 for subsequent runs. Native test removed the proxy/ReShade front and both NR/MFG addons; T01 verified system DXGI was loaded. Existing unrelated FH2 ExtraOptions and mouse/keyboard mods remained, so this was not a completely vanilla game. All runs used NR OFF, FG OFF, requested multiplier 3. No other game observed in initial/probe process check; no continuous process-wide audit.

For T03/04/06/07 and diagnostic, exact E binary trio, Play Enabled=1 HDR=1, mode and profile per matrix, FrameGeneration=0, Multiplier=3, ProducerGPUWait=0, SceneCopyLineage=0, MotionRecordingGate=0. Quality defaults/explicit baseline: ReplaceNativePostFX=0, MotionBlurScale=1, MotionBlurExactOff=0, SRPreset=default, SRLodBias=off, HUDDeltaFastPath=0, HUDPrecomputeFP16=0, PostFXAreaDownsample=0. Other optimizations inherited profile; HUD Delta target. No explicit HUDPrecompute override tested. Diagnostics only T07 and additional T04-diagnostic: FreezeTrace=1, TransitionTrace=1, MotionGapTrace=1, LockTrace=0, GPUTiming=0, ShaderDisasm=0. Other runs disabled trace flags. Existing hotkeys F11/F10/F7; F11 and NativeSR F10 actually exercised.

PresentMon 2.6.0 official portable executable, existing Azimuth PID, V2 metrics, dominant swapchain. Average app FPS = 1000 * frame count / sum of FrameTime; 1% low = 1000 / mean of slowest 1% FrameTime; P50/P95/P99 and GPU busy/time, CPU busy/wait from app rows. GPU utilization and VRAM are whole-board nvidia-smi readings, not per-process dedicated memory allocations. Focus sampled during capture. PresentMon warned it was not elevated, but successful existing-PID captures returned real frame rows and exit 0. Capture UTC metadata retained separately; PresentMon absolute date/time alignment not independently calibrated. No displayed-FPS or latency claims.

Concurrent desktop window/focus changes and persistent topmost dialog contaminated baseline and changed composition modes. Actual native T01/T02 physical backbuffer extents were not independently queried. T02 static was a different scene/camera. Thus all timing rows are exploratory/reference only; no controlled same-scene comparison or three-repeat baseline. The six actual captures are in T1-PERFORMANCE.csv; every row explicitly ineligible for SR comparison. No percentages computed.

## Matrix

| ID | Configuration | Result | Evidence / limitation |
|---|---|---|---|
| T01 | Full native, requested 1600p | BLOCKED | Actual gameplay/captures PASS; focus loss, menu contamination, physical extent unverified |
| T02 | Low native, requested 1080p | BLOCKED | 64.942 s capture PASS, different scene/overlay and physical extent unverified |
| T03 | ManagedFG P0 | FAIL | NGX input evaluation OK; no visible Final completion, producer gate |
| T04 | ManagedFG P1 | FAIL | Same producer gate; direct-output/fence reuse does not establish correct output |
| T05 | ManagedFG P1 HUDPrecompute=0 | NOT_EXERCISED | Healthy SR prerequisite absent |
| T06 | NativeSR P0 | FAIL | Native output accepted; actual Final target does not match physical backbuffer |
| T07 | NativeSR P1 | FAIL | Same mismatch in diagnostic run |
| T08 | Gate-off diagnostic baseline | BLOCKED | Free roam/menu/drive exercised, but active SR and race condition not established |
| T09 | Strict scene-copy comparison | NOT_EXERCISED | Baseline failed |
| T10 | Strict motion-recording comparison | NOT_EXERCISED | Baseline failed |
| T11 | Combined strict gates | NOT_EXERCISED | Baseline failed |
| T12 | NR integration | BLOCKED | SR-only prerequisite failed |
| T13 | FG integration | BLOCKED | SR-only prerequisite failed |
| T14 | NR + FG integration | BLOCKED | SR-only prerequisite failed |

### F1 — ManagedFG producer-to-consumer ordering

Full archived log counts, not callback FPS. T03: 5,053 distinct resolves with producer_not_ready; T04: 2,716; T04-diagnostic: 8,953. First losses: T03 resolve 459 (producer recording 8500, consumer 8501); T04 resolve 430 (7521 -> 7522); diagnostic resolve 437 (5546 -> 5547). All sampled POSTFX SR_PRODUCER rows (41, 37, 8,953 respectively) show state=2 (submitted), current=0, completed=0, ready=0, gpuDeferred=0, sameList=1, waitAttempted=0. Same command-list object does not imply same recording. The prior submitted producer's fence was not proven complete at the consumer decision. All logged Final candidates routed=0 (41, 37, 14,807); zero visible Final GPU completions and zero logged live recovery. All 16 sampled NGX-input evaluations in each performance run, and 18 in the diagnostic, reported ok=1. NR INPUT_EVALUATE naming is not proof of NR execution (addon removed).

Profile 1 final sampled allocation counters: directAlloc=1, directReuse=2441, directRecorded=2442, fenceReuse=4882. Diagnostic final sample: 1, 8705, 8706, 17408 respectively. These are optimization activity, not visible SR benefit. Managed swapchain initially requested 2592x1080; successful resize and HDR PQ color-space setting observed, but no independent physical buffer identity audit for that mode.

Source-grounded cause of this rejection: preview_sr_ready in src/preview_capture.inl, azpv_source_ready and azpv_source_defer in src/preview_batch_policy.h, producer_not_ready in src/replay_bindings.inl. With ProducerGPUWait=0, incomplete retired/submitted producer cannot be deferred into the consumer. Evidence proves this decision prevented SR routing; it does not prove the actual GPU producer never completes or the original freeze root cause. Need review recording/submission/fence ordering and legal nonblocking dependency, not simply turn on an unsafe override. ProducerGPUWait=1 and native replacement remained OFF as directed.

### F2 — NativeSR Final is not a physical backbuffer

T06 and T07 both logged accepted native output generation 4, size 3840x1600, format 24 (RGB10A2), 3 buffers, known color space 12 (HDR PQ), directFinalRequired=1, displayVerified=0. Actual native buffer identities validated by native output qualification. Neither run loaded the mod's azimuth_streamline_live.dll or Streamline interposer/common/DLSS-G modules (driver-internal NGX modules alone do not prove FG dispatch).

- T06 native buffer lifetimes 116/117/118; Final target 114/115. All 32 native Final match samples matched=0. First loss 517, reason=no_group, finalMissing=0x80. Logged Final candidates 42, routed=0.
- T07 native buffer lifetimes 117/118/119; Final target 115/116. All 32 native Final match samples matched=0. First loss 472, reason=no_group, finalMissing=0x80. Logged Final candidates 2884, routed=0.

Both had 16/16 NGX input samples ok=1 but zero visible Final GPU completion. Evidence confirms a distinct intermediate Final target in these runs; exact subsequent game copy/composite relationship to the presented buffer has NOT been established. NativeSR qualification is not visible SR qualification. Audit native_sr_dxgi.inl/native_sr_policy.h, streamline_live.inl, preview_capture.inl final target gate and hooks.c work admission. Investigate legitimate Final-to-output chain proof without broadening the identity gate blindly or adding unsafe copies.

### Controls / freeze / transitions

T06 F11 requests applied OFF epoch 1 and ON epoch 2 with reset and transition resolve skip. NativeSR F10 correctly ignored with reason=native_sr_requires_ManagedFG restartRequired=1. ManagedFG diagnostic F11 OFF/ON also applied with epochs 1/2. Control application PASS, visible SR toggle remains FAIL/unverified because no healthy output.

ManagedFG diagnostic: title -> free roam -> pause -> map -> waypoint -> back -> resume, actual car movement with keyboard in three segments, F11 OFF/ON. Game remained responding, no freeze observed, graceful close. No race start/finish, race-menu, active-SR cutscene, or meaningful active-SR overlay reproduction completed. Do not infer the earlier race freeze is solved. Diagnostic log contains 17,087 successful DXGI PRESENT_FORWARD rows (not measured FPS).

FreezeTrace acquisition PASS: 811072-byte raw buffers and reader JSON saved for both diagnostic runs. Live reader T07: begun/completed reservations 475722/475722, dropped 0, unstable rows 0, outstanding empty; T04 diagnostic: 5086153/5086153, dropped 0, unstable rows 0, outstanding empty. These are best-effort snapshots, not deadlock proof; no freeze dump/stack/device-removal reproduction. Full raw traces kept locally.

## Performance / image quality

| Capture | App FPS | Mean ms | P95 ms | P99 ms | 1% low FPS | GPU Busy ms | Valid SR comparison |
|---|---:|---:|---:|---:|---:|---:|---|
| T01 static | 85.414 | 11.708 | 16.652 | 16.775 | 41.256 | 11.638 | NO |
| T01 drive | 83.925 | 11.915 | 13.385 | 14.264 | 62.534 | 11.882 | NO |
| T02 static | 95.208 | 10.503 | 16.670 | 16.743 | 59.456 | 10.430 | NO |
| T03 exploratory | 79.798 | 12.532 | 16.810 | 16.937 | 58.737 | 12.521 | NO |
| T04 exploratory | 81.603 | 12.254 | 16.805 | 16.932 | 57.300 | 12.235 | NO |
| T06 exploratory | 92.920 | 10.762 | 16.651 | 16.742 | 59.585 | 10.676 | NO |

T01 static foreground 41/66 samples, mixed independent/composed flip; driving capture 161/260 foreground samples, 37.2 s frame span. T02 foreground 65/65, 64.942 s, composed flip, overlay and scene confounds. T03/T04/T06 ~20 s exploratory runs, 21/21 foreground, composed flip, SR failed. Do not compare the 92.920 FPS native fallback to ManagedFG as an SR win. Raw screenshot conversion was not calibrated HDR capture; HDR fidelity, HUD/blur/temporal quality, NR, FG3x, and scoped GPU costs NOT_EXERCISED/BLOCKED. No controlled visual-quality or display FPS result.

## Evidence and restoration

Private evidence root D:\FH2-T1-c2659abd on the test PC. Includes artifact archives/manifests, original-sha256.csv, original files, runs/<test>/prepare.json and exact INIs, module lists, raw logs, screenshots, PresentMon/GPU/focus CSVs and capture metadata, FreezeTrace binaries and reader results, tools (prepare.py/capture.py/summarize.py/finalize_evidence.py), measurement-summary-local.csv, runs/restoration/verification.json. Raw proprietary game/screenshot/log/address-bearing material remains local; only sanitized aggregate data and report are committed. Hashes of archived log files included in T1-LOG-SUMMARY.json for traceability. The CSV contains app measurements and validity reasons, not invented missing metrics.

Original 32-file backup validated against pre-change SHA-256. Restored original game DLLs, NR/MFG addons, ReShade and controls/owned INIs and original data/azimuth.ini (1080 request, HDR on). Final verification: game closed, 30/33 original-file comparisons match, all backed-up DLL/INI/addon64 files and game data INI match; only azimuth_dlaa.log, FH2_ExtraOptions.log, ReShade.log changed during play. New diagnostic logs remain; prior logs backed up. Game progress/position/waypoint may have changed through actual gameplay; no save rollback or purchase attempted. Original runtime mods are again installed; do not mistake restored binaries for E. No forced game termination required. Tool limitations (unavailable Get-FileHash and transient MCP conflicts) bypassed using Python hashes and reconnected tools; no safety validation skipped.

## Independent audit priorities / next gate

1. Treat F1 and F2 as separate P0 runtime blockers. Review exact E source and the sanitized/log-backed evidence. For F1 establish the legal recording/queue/fence dependency and lifetime; for F2 capture Final-to-physical-output lineage. Preserve safe fallback and no stale MV.
2. After a separately built and CI-verified candidate, require actual visible Final GPU completions, correct scene/MV generation and HDR output proof for both supported modes before restarting performance matrix. Do not relax strict safety for the sake of a PASS.
3. Re-run native full/low and viable SR on exclusive test desktop, no unrelated overlay or focus change, same output/render extents verified, same route/camera/settings, warm-up, >=60 s and three repeat runs. Measure Application FPS and GPU costs, not callbacks. Only then isolate HUDPrecompute, strict gates, quality and NR/FG.
4. Reproduce the actual original race-menu/input-loss case while verified SR is active, capture trace and stacks if frozen, verify repeated transitions and long-run lifetime. A no-freeze diagnostic run in native fallback is insufficient.

No product code changes; this branch contains evidence only.
