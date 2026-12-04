# FH2 SR cost audit / direct HDR candidate

Base 2e25d5029e0c434090b898a0419b1199b0046103. Goal: a real native-to-SR
frame-time improvement at the same output and scene, with FG off, not an SDK
generated-frame count. No native FPS baseline measured in this development session.

## External architecture
NVIDIA Streamline DLSS guide uses actual lower render extent and replaces the
upscale pass, rather than replaying a complete native final chain:
https://github.com/NVIDIA-RTX/Streamline/blob/main/docs/ProgrammingGuideDLSS.md
OptiScaler maps existing upscaler parameters and resources to backend evaluation:
https://github.com/optiscaler/OptiScaler/blob/master/OptiScaler/inputs/FfxApiExe_Dx12.cpp
FH2 has no such native upscaler API. The current mod must reconstruct motion and
preserve original postprocess/HUD. The fixed 2592x1080 profile does not itself
change engine render resolution (SR_PLAY.md). Verify actual render extent.

## Proven duplicate work in the old source
- hooks.c native Resolve runs then NGX; native MV and a replay for dense MV.
- preview_capture.inl copies NGX UAV into a private 3840x1600 snapshot; prior
  snapshot cache only enabled in standalone play, not owned preview.
- postfx_replay.inl original PostFX plus full-output SR replay.
- visible_sr.inl visible_begin allocates 3x output-sized R10 array, copies SR
  scene; HDR Final copies original native clean/composite into other slices.
- hdr_replay.inl draws HDR merge, separate hdr_scene, native Final replay, and
  optional FG HUDless. In delta mode with no marker, AZVIS_SCENE returns the
  same SR PostFX texel; separate identity draw is redundant.
- Per-group committed textures/RTV heaps/fences, plus synchronous logs;
  no cost attribution without GPU timing. Do not pool FG HUDless or remove
  snapshot/fences until consumption and recording ownership are proven.

## Patch
Snapshot cache uses the same existing reaper (all batches retired and fences
complete) for owned live slots; never reuse capture or outstanding groups.
SR PERF_SNAPSHOT shows allocated/reused counts. Default MotionGapTrace=0;
set it to 1 for diagnosis. When all three tracing options are off, only selected
high-volume informational proxy rows are sampled; edge/loss/blur/final rows
remain. No debug capture/FG state gate changed.

[Quality] LeanHDR=1 enables experimental direct HDR delta PSO, exact native
Final pair and pre-existing same-recording/readable-input contract. Three
independent 2D SRVs replace array slices. The merge shader uses unchanged
clamps and overlay math; native clean and composite are read in their already
verified PSR states. The native HDR final's t2 reads the existing SR PostFX
texture instead of a copied identity scene. t1 LUT, CB0, native Final, HUD
math, NR and MV/FG validity retained. Restore the SR image to RTV after final
and optional FG HUDless. If the direct PSO is unavailable, reconstruct the old
array and replay at the validated same-recording Final boundary. Captures,
non-delta, marker and SDR remain on old path. Default LeanHDR=0 until A/B.
SR LEAN_HDR_PSO and SR LEAN_HDR_RECORDED direct=1 establish recorded commands,
not actual displayed equivalence or performance. No stale input relaxation.

At 3840x1600/2592x1080, one 32-bit output slice is 24,576,000 bytes and each
native slice copy is 11,197,440 bytes. Direct saves 46,970,880 bytes of copy
payload per routed frame (about twice that read+write traffic, before
compression/cache effects), the separate full-size identity draw, and
3+1 full-size intermediate allocation slices (98,304,000 nominal bytes per
live group before alignment, tiling and compression). Actual GPU time is unmeasured.

## Acceptance
Compare the same scene/camera, output, HDR and game settings, with FG OFF.
A: native 3840x1600, mod/NR off. B: native internal 2592x1080, native scale,
mod/NR off. C: 2592x1080→3840x1600 SR, NR off, FG off, LeanHDR=0.
D: same C with LeanHDR=1. E: add Pre-SR NR; compare with C/D separately.
Then FG on, validate exact Final/HUDless, reset, no color/HUD regression.
Use PresentMon real application present intervals and GPU timestamp/profiler
where available; no FPS from SDK counts and no competing game. Prefer
identical scripted camera/track runs, warmed shaders, same refresh/limits.
The target is C/D outperforming A, with quality compared against A; B
isolates the available render savings. Compare screenshots/video with fixed
blur scale, LOD and preset. Confirm zero regression in native fallback, SR
Final GPU completion, and correct MV/FG epoch. No claim of achieved speedup
before the actual A/B.

## Integrated performance candidate
Profiles 0/1/2 are selectable in the same binary, with startup overrides.
Profile 1 reserves a per-live-group UAV before NGX evaluation, publishes
only successful outputs with matching recording and epoch, and retains
the old snapshot fallback. Pools reuse retired, completed recordings only.
Fence values are monotonic; dependencies retain their actual values.
FG HUDless resources are excluded from reuse. FG request OFF skips
unneeded camera/core/final acquisition while preserving the managed chain,
SDK transitions, required metadata and freshness gates. SR OFF skips
private MV replay, not native velocity generation. HUD precompute uses
a native-resolution FP32 overlay buffer and can be slower; measure separately.
Exact native HDR Final replacement requires a current live group and
successful replay; failure executes the original draw before observation.
Profile 2 substitutes a downsample of the SR PostFX into the original
low-resolution target using a separate descriptor region. It may alter
the base for native HUD and later effects; if a later stage fails this is
not an exact native fallback. Keep opt-in pending visual validation.
Native scene Resolve remains mandatory; it produces the actual input.
GPUTiming samples every 120th resolve using private timestamp queries and
existing retirement fences. sr_eval includes direct output publication,
postfx_replay includes any downsample, final_merge includes optional HUD
estimate and FG HUDless. Do not treat them as isolated model timings.
No added waits. Disable timing for final performance comparisons.
Evidence: SR PERF_OPTIONS, PERF_POOL, DIRECT_OUTPUT, LEAN_HDR_RECORDED,
NATIVE_FINAL_REPLACED, NATIVE_POSTFX_REPLACED, GPU_STAGE. Recorded commands
do not prove displayed parity or speedup. Compare actual native full-res
without SR/NR/FG, then native internal-res and profiles 0/1/2 with FG/NR OFF,
identical game settings and camera. Test FG and NR separately afterwards.
