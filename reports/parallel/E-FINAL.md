# E — Integrated FH2 rendering pipeline

## Base, ancestry and scope

Target experiment/fh2-integrated at a816957040563da92530e31bcd4c9194faa079d5 (PR #13). Separate E branch starts from S. Verified exact push CI successes for all five inputs:

| Session | SHA | PR | CI |
|---|---|---|---|
| S | 182f2758cd368f2b855f95530321a2d80c5e5d90 | #14 | 47394578325 |
| B | bd03fdc13573fdb0b2fa2f3f55c035e8e604736f | #16 | 47402232774 |
| C | f40f77f3eae4d06b4ebe82c8f0bcaa5061b5d422 | #17 | 47402016394 |
| A | 23bfcb7ed4aec90b422a7d4ac5ba6215102c4247 | #18 | 47415726671 |
| D | 55cc4de3f2c7dcdee81c0bae92e40a6c02df1b28 | #15 | 47409301677 |

Merge order B 9536e89, C 361d743, A 4cae8e1, D 93bbd9fd3ab8d5c6f57c76df60e582424e47362a. Common merge base S. All exact inputs must be ancestors of E. Final SHA is the commit containing this report; record exact head, CI and artifact IDs in the independent PR validation comment (avoid changing the tested commit to embed its own SHA).
S/A/B/C/D reports read; S/A PR verification comments read. B/C/D comment query returned no comments; their actual workflow runs establish CI status.

## Implementation and conflict resolution

- hooks.c: B successful-only Reset and preview retirement coexist with C direct-recording and lifetime/copy tracking. S compact write-hazard tracking remains active even with SceneCopyLineage off, including unknown draw state.
- list_state_registry.inl: replace 4096/16-probe victim eviction with bounded stable chained nodes; attach unique private COM tags only on observed successful Create/Reset. Reclaim retired zero-reference metadata only; TLS fast hits invalidated on retirement. No live entry eviction, no callback GPU operations. Unknown aliases, foreign raw private data and full live capacity fail native-only. COM retirement is CPU identity evidence, not GPU completion.
- hooks.c: a recognized skipped/failed MV replay invalidates previously unconsumed generation; check actual texture, producer validity and sequence under mv_lock before NGX. Log quarantine capacity failures. Skip useless owned-mode retirement lock/16-slot scan; legacy behavior unchanged.
- present_trace.inl: B boundary tracking integrated into A native Present/Present1 (exactly one native forward; no sidecar dispatch), Resize/Resize1/colorspace/fullscreen/ResizeTarget. Unify native/diagnostic fullscreen vtable hooks so earlier diagnostic install cannot block candidate; require both ResizeTarget hooks for native qualification.
- owned_play_bootstrap.inl, release/azimuth_owned_play.ini, docs/CONFIGURATION.md: preserve PerformanceProfile 0/1/2 and independent overrides. Change ProducerGPUWait default 1->0; ReplaceNativePostFX default 0 even in profile 2. Explicit experimental overrides remain; destructive replacement blocked in NativeSR. Old INI explicit 1 remains explicit. Other optimizations retained; D experiments off by default.
- workflow: retain all independent tests; add real WARP command-list test and 5 E source-wiring regressions. Isolate WARP executables from build/dxgi.dll; actual local fixture previously loaded adjacent game proxy, which had already attached its own private tag. New test asserts system DXGI path. Experimental package includes FreezeTrace reader and C input-lineage docs. Minimal player package remains minimal.

## Remaining correctness and performance risks

Queue Wait: default 0 rejects incomplete cross-recording consumer BEFORE recording it. Explicit 1 retains B bounded recovery/fail-stop if live-device Wait fails after consumer already recorded; no proven safe rollback at that point, and a driver call itself may hang. Not a general freeze fix; never run unverified consumer. Default change may reduce SR coverage.

MV retirement: 16 parked textures retained in owned mode. Preview fence alone cannot prove completion of all producers and failed/partial NGX evaluations before group publication, or repeated list submission. Need full use ledger with exact submission, fence identity/value/generation and successful Reset/abandon; no safe general retirement established. Cap failure preserves native rendering. MotionRecordingGate strict opt-in; sequence alone not GPU cross-list proof. B submitting/abandoned, generation, fence and FG HUDless contracts retained. PSO/descriptor tracking remains bounded; game interface aliases may reject. Existing resource private-data key assumes exclusive ownership; audit foreign raw data risk.

Native output: docs/FH2_CAPTURE_FINDINGS.md records second chain creation request 2592x1080, 3840x1600 format-24 Final target, no matching low-setting copy destinations to creation-time backbuffer identities. Even 88 native capture copies to backbuffers do not prove Final-to-backbuffer path. C scene copy proof and HDR t2 pre-overlay scene copy are not output proof. No indirect output route enabled; exact physical output gate retained. No performance claim for smaller/unverified physical output.

Native PostFX: writes original low-res target before later consumers. Cannot guarantee exact native pixels if later Final fails; off by default even profile 2. Optional area downsample remains experimental. D HUDDeltaFastPath, HUDPrecomputeFP16, MotionBlurExactOff and ShaderDisasm retained; estimated alpha not real UI alpha, FP16 not bitwise equivalent, unsupported shader retains native branch. No new jitter/LOD/preset default. FG history preserved by unchanged contracts.

Cost review: preserve scene-producing native Resolve. Native velocity plus replay and native PostFX plus SR replay remain as needed. LeanHDR direct independent SRVs saves prior array copy/identity draw (nominal 46,970,880 bytes copy payload, not measured GPU bandwidth). DirectSROutput avoids eligible snapshot; fallback keeps validated copy. ResourcePool, FenceReuse, SnapshotReuse, HDRHeapReuse, DirectOutputReuse independent with exact retirement; FG HUDless excluded. HUDPrecompute adds native-resolution pass, test 0 vs 1. ManagedFG with FG OFF retains managed chain, lean FG skips unneeded work; NativeSR avoids chain/sidecar and repeated speculative producer work once physical output proof fails. S compact logging preserves hazards. E eliminates owned MV scan/lock; TLS avoids common registry lookup lock, actual CPU gain unknown. No new unconditional GPU Wait or full-screen pass. Descriptor/state costs, contention and GPU timing require real measurements.

## Verification

- PASS local original Windows Zig proxy build (-Werror); pinned Zig 0.15.2 archive SHA256 3a0ed1e8799a2f8ce2a6e6290a9ff22e6906f8227865911fb7ddedc3cc14cb0c.
- PASS complete workflow host C and metadata tests, real D3DCompile and DXBC disassembly, freeze concurrency, isolated actual WARP COM list lifetime (72 creations beyond 64 test nodes, live collisions/exhaustion, failed attach, raw private data). WARP not retail GPU proof.
- PASS Python unittest discovery: 118 tests including 5 E regressions.
- PASS PowerShell automatic launcher packaging, transition marker, player installer/restore in temporary dummy game fixtures only.
- BLOCKED pending exact E push CI: integrated MSVC NGX/Streamline/FG bridge, isolated B WARP tests, three artifact uploads. Record actual result in PR comment.
- NOT_EXERCISED: RTX 4080 gameplay, native physical output, freeze, new MV/scene loss, HDR/HUD/blur/NR/FG live behavior, long GPU resource lifetime and application FPS/frame time. No main or integration changes, no game install by E.

## T test matrix after independent review

RTX4080, HDR 3840x1600 output, internal Quality 2592x1080, HUD Delta; no competing game. Same route/camera/settings, warmed shaders and identical limits. Start NR OFF/FG OFF. Native full resolution, native low render at same physical output, then SR profile 0 and 1. Check actual Final GPU completion and physical 3840x1600; unsupported output = BLOCKED, not performance evidence. Use actual application FPS and p50/p95/p99 frame times, not FG or Present callback counts.

Initial [Play] Enabled=1, HDR=1, PresentationMode=ManagedFG, FrameGeneration=0, Multiplier=3, ProducerGPUWait=0, SceneCopyLineage=0, MotionRecordingGate=0, FreezeTrace=0, TransitionTrace=0, LockTrace=0, MotionGapTrace=0, GPUTiming=0, ShaderDisasm=0.
[Quality] PerformanceProfile=0, ReplaceNativePostFX=0, MotionBlurScale=1, MotionBlurExactOff=0, SRPreset=default, SRLodBias=off, HUDDeltaFastPath=0, HUDPrecomputeFP16=0, PostFXAreaDownsample=0. Other overrides omitted to inherit profile; inspect old explicit values. F7 optional KeyBlur=118 for non-baseline blur.
1. Profile1 with HUDPrecompute=0 vs 1; isolate pool/direct/LeanHDR options separately. Restart startup-only settings. Diagnostic timings separate from performance runs.
2. Separate NativeSR restart; verify no managed chain/sidecar, exact physical output, F11 and F10 restart behavior.
3. Race/menu/cutscene/overlay transitions; F11 and F10 ManagedFG. Short FreezeTrace=1 capture, last outstanding call and thread stacks if stalled; preserve first input loss recording/fence/PSO/lifetime IDs. Separately enable strict MotionRecordingGate and SceneCopyLineage.
4. Aligned HDR/HUD screenshots, blur/F7 and shader log; D options separately. After baseline stable test Pre-SR NR and FG3x separately then together; verify history/HUDless. No destructive PostFX or deferred wait in initial matrix.
5. Long runs/resolution churn; check resource growth and MV retention; stop on failure and preserve evidence. Record PASS/FAIL/NOT_EXERCISED/BLOCKED.

Independent GPT-6 Pro audit: pre-record fallback vs exceptional fail-stop, complete producer GPU lifetimes, COM registry/TLS/aliases and PSO tracking, direct/indirect native output proof, destructive PostFX fallback, exact color/MV, shader/FG history, default/override and artifact provenance. No main/integration merge or release authorization.
