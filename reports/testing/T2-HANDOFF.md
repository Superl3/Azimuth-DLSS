# T2 - E2 runtime evidence protocol

Use exact E2 CI artifact verified against the PR head and build manifest,
not a local development DLL or earlier E artifact. T2 owns installation,
backup, restoration, modules and evidence. No merge authorization.

## Gate A - actual SR output, before performance

Use HDR 3840x1600, actual scene 2592x1080 Quality, HUD Delta, NR OFF,
FG OFF, jitter OFF, no external overlay or unrelated game. Keep the
existing direct/ReShade loading mode explicit, verify loaded modules;
repeat direct mode if needed. Preserve original INIs. Start each case
with a fresh process. Record game/DLL hashes, settings, video, logs,
actual dimensions and timings. Do not use a cropped static scene as the
only evidence. Drive, race entry, menu/cutscene transitions.

1. ManagedFG control: profile 0, ProducerGPUWait=0, ProducerQueueOrder=0,
   ReplaceNativePostFX=0. Verify baseline behavior. Repeat profile 1.
2. ManagedFG E2: profile 0 and profile 1 separately,
   [Play] ProducerQueueOrder=1, ProducerGPUWait=0, NativeOutputTrace=0,
   FrameGeneration=0. Use short TransitionTrace=1 and FreezeTrace=1
   diagnostic run, not a performance run. Do not add unrelated overrides.
   Capture SR PRODUCER_ORDER and SR FINAL_COUNTS (delta of cumulative
   counters over the interval), POSTFX SR_PRODUCER, SR_DEPENDENCY_SUBMIT,
   PREVIEW SUBMITTED, LIVE_LOSS/RECOVERY, FINAL_CANDIDATE,
   FINAL_SUBMITTED, FINAL_GPU_COMPLETE, physical Present results.
   For queue-order admissions prove actual sameQueue or explicit queueWait,
   no unexpected untrustedSubmit/removal, and increasing all-fence-retired
   routed groups. Verify actual output pixels change correctly with F11;
   a recorded route, successful fence or Present alone does not establish
   displayed pixels. Native fallback remains required on rejected inputs.
   If no routed output, stop performance comparison and report exact first
   loss reason, producer/consumer list/recording/queue and all gate bits.
3. NativeSR diagnostic: same game/render/output settings, profile 0,
   [Play] PresentationMode=NativeSR, FrameGeneration=0,
   ProducerQueueOrder=0, ProducerGPUWait=0, NativeOutputTrace=1.
   Run until the first qualified native Final triggers the bounded
   diagnostic. Collect entire NATIVE_TAIL_BEGIN..END segment with
   NATIVE_OUTPUT/BUFFER/FINAL_TARGET and paired DXGI PRESENT_BEGIN/END.
   Match lifetime IDs and output generation, not address or size alone.
   NATIVE_TAIL_EVENT kind=1 Final,2 copy,3 bound draw,4 barrier,5 other
   write,6 resolve. NATIVE_TAIL_COPY records source size/subresource/box;
   DRAW records input and uncertainty; GAP/WRITE/BARRIER denote unknown
   access or mutations; SUBMIT matches recording/index/queue and
   SUBMIT_RETURN establishes return only. PRESENT identifies the live
   buffer before the actual result. Preserve dropped, hit>1, truncated,
   unknown access, failed Present and generation-change evidence. A
   bound-only draw is not a proven shader input. Neither a CPU trace nor
   an inferred graph authorizes a Final write. If bounded trace cannot
   establish the consumer, T2 must obtain a private real GPU capture of
   the tail (same Final, consumer, physical output and submission). Do not
   upload proprietary shader/RAW/RDC assets. Keep the strict NativeSR
   fallback; use the evidence for the next implementation.
4. Confirm F11 off/on, normal native fallback, no stale/zero MV.
   If ManagedFG fails or freezes, use the B FreezeTrace reader while frozen:
       python tools/read_freeze_trace.py "<actual bin>" --recent 150 --repeat 3 --interval 1
   Capture thread dump and actual last outstanding call before stopping.
   If FATAL_DEPENDENCY / WER, preserve dump, exact error, and compare control
   ProducerQueueOrder=0. Do not call a fail-stop successful recovery.

## Gate B - only after Gate A has real routed output

Disable TransitionTrace, LockTrace, MotionGapTrace, NativeOutputTrace,
FreezeTrace, shader dumps, and GPU timing during headline timing.
Compare native full 3840x1600, native low 2592x1080, and verified SR
profile 0/1 on the same route, weather/time, vehicle, camera, settings,
output, present mode, frame limit and warmup. At least 60 seconds valid
steady driving per sample, at least 3 comparable repeats. Record
application FPS, frame time p50/p95/p99, GPU busy, GPU time and display FPS
separately; avoid mixed native fallback intervals and other games.
Record the actual SR coverage alongside timings. GPU timing/profile
overrides are separate diagnostic comparisons; measure no guessed savings.
No claim of SR improvement if Gate A failed.

## Gate C - stability and visual/FG/NR

Only after actual SR output: compare HDR highlights, HUD transparency,
temporal shimmer, motion blur and native fallback at repeatable locations.
Exercise race/menu/cutscene/overlay, F7/F11, F10 where ManagedFG supported,
long drive, monitor GPU memory/failed batches, first and recovered MV/Scene
Color gaps, actual application/displayed FPS. Then Pre-SR NR OFF/ON and
FG OFF/3x separately and combined with same conditions. Preserve existing
profile and independent overrides. No MFG Unlocker target. Capture failures
as failures, not as proof of no regression. NativeSR F10 should log
restartRequired. Use T1's actual game restoration procedure; verify hashes
after restoration. Provide raw evidence privately and a sanitized report.

Report PASS/FAIL/NOT_EXERCISED/BLOCKED per gate, exact SHA/CI artifact,
actual runtime results, counts with denominator, first loss and next
needed observation. Return to E2/development only with specific remaining
blockers; do not promote to release or merge.
