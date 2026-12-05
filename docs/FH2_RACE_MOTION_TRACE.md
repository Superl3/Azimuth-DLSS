# FH2 race motion gap: observation build
Base 7a0dcad, including separately preserved local state-pool/lock-trace patch.
PID 14044 Resolve 69001 no recognized MV; recover at 69070 and SDK reset tag 69078.
Later independent state collision at 23:00:12. User did not perceive recovery.
No inference about a missing engine velocity pass from the role counter alone.

MotionGapTrace=1 (explicit diagnostic opt-in in the lean performance candidate). CPU-only, bounded first 8 /
last 24 events per lane for two adjacent CPU recording intervals, emit on
successful SR -> no_fresh_mv / mv_recording_unproven and first successful evaluation recovery, max 12
edges/process. No per-draw file IO, no new GPU commands or replay permission.
Lane 0 recognized MV, 1 matching RT or t0/t1 shapes, 2 indirect/bundle/dispatch,
3 missing state/PSO or exact hash not classified plus list eviction/reset failure,
4 other fullscreen candidates and create/reset/clear observations.
kind 1 direct draw, 2 indexed, 3 indirect (other=signature), 4 bundle (other=bundle),
5 list replacement (oldList/oldPso/epoch), 6 reset attempt, 7 ClearState,
8 create, 9 reset failure, 10 dispatch. PSO origin 1 create, 2 library load,
0 unknown. Epoch identifies observed list incarnation, not native recording.
match bits 1 RT shape, 2 t0/t1 shape, 4 t0/t1 identity, 8 RT identity.
Resource ID is tracked lifetime; 0 unknown. DSV view-map address/format/size
and handle are observational, not verified lifetime or descriptor copy lineage.
bindKind 1 create, 2 reset, 3 SetPipelineState, 4 ClearState; bindSeq and bindQpc
are CPU-side observations. Producer list/epoch/resolve and snapshot boundary
are compared; boundaryMismatch=1 invalidates exact interval association.
Atomic direct/filtered counts can straddle a boundary
with concurrent command recording. Ordinary metadata inspection capped at 512
per interval; recognized MV and matching target/viewport retain priority.
metadataLimited counts skipped detailed metadata; lane loss and filtering are
explicitly distinguished.
C adds a private-data PSO identity stamp before using a pointer-keyed
metadata row. DSV heap, view and descriptor-copy lifetime tracking is enabled
with MotionGapTrace or MotionRecordingGate. If no stable DSV metadata exists,
the legacy view-map observation remains explicitly id=0. Kind 11/12 denotes
a draw from an unconfirmed/non-direct recording; never classify it as a
native MV producer. Indirect signature argument classes, stride, maximum
count and optional count buffer are preserved in the same bounded edge
window (SR MV_INDIRECT_SIGNATURE). The executed count is unknown; the GPU
argument buffer is never read. SR MV_BUNDLE identifies type, not body.
Bundle body, GPU execution/order, unhooked PSO paths and filtered draw
classes remain blind spots. Binding match is not semantic proof.
If lost>0, filtered>0, metadataLimited>0 or metadata incomplete, no exhaustive absence claim.
Fresh-to-stale and recovery must be correlated to native/SDK evidence and video;
do not enable stale/zero motion, alternate PSO replay or forced FG on this basis.

Test matched HDR Quality 2592x1080 -> 3840x1600, HUD Delta, Pre-SR NR, 3x FG.
Preserve normal chain and compare normal race driving, loading, and UI separately.
Collect SR MV_TRACE_EDGE/WINDOW/LANE/EVENT/RESOURCES, SR PRODUCER_EDGE, SR Final
GPU complete, FG reset tags/Present results, PresentMon and actual display.
Check state pool collision separately, including full live pool fail-closed.
No runtime root-cause claim before this trace is exercised.


## FH2 PostFX motion-blur A/B (experimental)

Evidence: FH2_CAPTURE_FINDINGS.md identifies exact PS 479be24a-12d3a1cc-5ae78b8d-e91827a4
and VS 2098e1f9-8e0d8b8e-7bdf6434-4ec0d391, native half-resolution velocity t3 and
a 1920x1080 velocity-to-pixel literal. The game shader assembly/bytecode is not
included. The literal may influence magnitude or sample count, not displacement;
it is deliberately unchanged. No proprietary data is committed.

[Quality] MotionBlurScale=1 (default), 0.75, 0.5, 0.33, 0.25, 0, auto.
Startup-only settings; restart for fixed comparisons. auto selects 0.5 while
the FG user request is ON and 1 when OFF, not on transient SDK arm changes.
An older sidecar without the optional mailbox export falls back to 1 in auto.
Use matched proxy/sidecar artifacts. The native draw, native velocity,
reconstructed NGX/FG vectors, NR and SR history are untouched.

The private SR PostFX variant inserts a multiply after each supported static t3
sample/load to attenuate only sampled velocity x/y values (not other channels).
Exact original PS/VS hashes, valid SM5.0 container/checksum, supported operand
encoding, at most eight t3 reads, exact signed two-channel half-resolution live
SRV and original replay gates are required. If bytecode or view is unsupported,
retain the original position-remapped PSO. 0 means zero sampled XY in this
variant, not proof that all native or artistic blur is disabled. No native
fallback is changed. The high-res SR PostFX surface feeds both HDR/SDR Final and
FG HUDless; the original native pre/post HUD layers remain unmodified for
delta estimation. Other postprocess stages can still produce blur.

Evidence: SR BLUR_CONFIG mode, SR BLUR_PSO samples/ready, SR BLUR_REPLAY
requested/applied/t3Format/t3Compatible, FG HUDLESS_RECORDED blurPermille.
An applied=0 or 500 record establishes recording of a private variant only,
not GPU display or a confirmed perceived quality improvement. Compare same
race/camera/turn/speed, HDR Quality 2592x1080 -> 3840x1600, Pre-SR NR, HUD Delta.
Keep SR preset and LOD fixed at default/off for these trials. Start at 1,
then 0, then 0.5, then auto (F10 toggles the FG request, F11 toggles SR).
Record actual screenshots or video and Final GPU completion, tags/reset,
SDK reported generated frames separately. Exclude performance observations
while another game is running. F11 OFF is an unmodified native baseline,
not a native no-blur option. Existing MV gap diagnostics remain independent.

Quality follow-up after blur is isolated: restore blur=1, compare
SRLodBias=-0.5 versus off with SRPreset=default; then SRPreset=K versus default
with SRLodBias=off. Do not mix jitter with the current FG camera contract.

Applied strength travels with the exact Final packet via optional azslFinalWithBlur
(legacy azslFinal remains ABI-compatible at strength 1000). An older sidecar
cannot authorize attenuated managed output. A change of applied strength is a
history discontinuity: the owned path cuts and requalifies its normal fresh
run, and the direct path resets. No global late lookup of color strength and
no bypass of camera, motion, fence or output lineage. FG BLUR_HISTORY_CUT and
FG OWNED_FG_TAG blurPermille support correlation. This does not prove visual
parity for generated frames; that still requires video/Present evidence.

For same-scene A/B without restarting: set MotionBlurScale=0 (or 0.5) and
[Hotkeys] KeyBlur=118 (F7). F7 switches between that configured variant and
baseline, not between SR or FG ON/OFF. No new variant is compiled on keypress.
Disabled by default, and F8/duplicate key bindings remain reserved. The
existing quality settings and actual applied strength remain independently
logged. With auto, F7 bypasses auto; F10 still owns FG request.

Use the already packaged tools/analyze_fh2_transition.py with both proxy and
sidecar logs, --session and --pid set to the actual capture. New blur_quality
reports sampled requested/applied rows, successful tags by applied strength,
SDK-reported counts, uniquely correlated HUDless metadata and observed
adjacent strength changes without reset. motion_gap preserves edge/window/lane
coverage and never infers missing engine passes. Do not use FPS while a
second game was running; no display parity is inferred from SDK counts.

### Targeted capture on a motion gap

For a separate diagnostic run, use the owned-play `MotionGapCapture=1` option together with `MotionGapTrace=1`, `SRGapTrace=1` and FG OFF. If RenderDoc is already attached and its API is available, one fresh-to-stale edge requests a capture through the existing poll path. Record the queued Resolve/QPC, actual capture file and corresponding producer/resource observations. This is only an evidence tool: it cannot identify a producer from an absent trace, and it does not authorize stale or synthesized MV. See CONFIGURATION.md for limits.

### T4 follow-up coverage

Lane 6 retains half/full learned-extent texture UAV bindings from bounded graphics/compute root-table inspection (all formats). CS hash, dispatch XYZ, indirect buffer lifetime if known and bundle recording identity are captured separately. Descriptor metadata is lifetime-owned and never enters ordinary SRV admission. Direct/root UAVs, buffers, incomplete/unbound/over-budget tables, shader access, indirect executed counts and bundle execution remain unproven. Six samples per episode (offsets 0,1,8,120,360,1200 resolves), maximum twelve per process; per sample 12000 draw examinations and 8192 descriptor-slot inspections. Trace candidates are not SR inputs. MotionGapCapture supports an already-loaded PIX capturer as documented in CONFIGURATION.md, in addition to RenderDoc.
