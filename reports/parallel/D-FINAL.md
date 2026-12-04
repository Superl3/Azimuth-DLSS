# D — Visual quality and PostFX handoff

## Identity and release gate

- Base SHA: 182f2758cd368f2b855f95530321a2d80c5e5d90
- S baseline CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47394578325 (PASS)
- Branch: experiment/fh2-d-visual-quality
- PR: https://github.com/Superl3/Azimuth-DLSS/pull/15 (base: experiment/fh2-s-common; E integrates)
- First implementation: 4175a06dd6b252eebd2b158ab4ce4bb72460414e
- First implementation full Windows CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47396750181 (PASS)
- Final source SHA: 44f72ec28d801fb6f6afccd9b0011fd2b8359304
- Final handoff SHA: the documentation-only child commit containing this report.
  Exact immutable SHA and matching final CI result are recorded in PR #15.
  E must require a successful full push workflow for that SHA, not just the earlier CI.
  https://github.com/Superl3/Azimuth-DLSS/actions?query=branch%3Aexperiment%2Ffh2-d-visual-quality

## Implemented changes

Every option below is startup-only, independently defaults to 0, and does not
change the PerformanceProfile 0/1/2 defaults, existing overrides, or F7/F10/F11.
No change to game installation or other sessions' branches.

| Option | Scope | Implementation |
|---|---|---|
| HUDDeltaFastPath | LeanHDR + HUDPrecompute + Delta, precompute reader | Defer the four native post loads until estimated alpha is positive; preserve original RGB calculation, alpha choice and marker/scene/native paths. |
| HUDPrecomputeFP16 | Same private overlay producer/consumer | Check D3D12 texture2D/RT/load support after device creation; immutable startup format shared by PSO, resource, RTV and SRV. Otherwise FP32. No new lifetime rules. |
| PostFXAreaDownsample | ReplaceNativePostFX=1 only | Exact integer-weight footprint average in the existing encoded PostFX domain. Guard supported extents and ratios, otherwise original bilinear. No HDR LUT/exposure changes. |
| ShaderDisasm | Owned play, diagnostic only | Explicit opt-in to existing bounded selected local disassembly. No data upload. |
| MotionBlurExactOff | MotionBlurScale=0 only | Exact retail hash/PSO validation, one t3 read immediately after IF_NZ, one unextended temp-to-temp MOV in ELSE, balanced IF structure, intact checksum. Replace condition operand with literal zero in private PS, then existing position remap. Unsupported input leaves baseline SR PostFX. |

## Evidence and causal conclusions

Read-only inspection of 185 existing local selected retail PS disassemblies
for 479be24a-12d3a1cc-5ae78b8d-e91827a4: all same SHA-256
1202b95156955555a8010353dd4cb59a814c061b3c2924436dffa64eb5ade8b2
(469 lines, 21,131 bytes). No proprietary shader source, disassembly or
bytecode is committed. Evidence is local, not a newly executed game test.
The observed matching VS hash used by the runtime is
2098e1f9-8e0d8b8e-7bdf6434-4ec0d391.

The actual t3 read is a single explicit LOD-0 sample. Its XY velocity
feeds two separate paths: magnitude in reference 1920x1080 pixels controls
sample count (integer conversion, minimum, game CB cap), while the game
velocity-strength constant controls UV displacement. The loop traverses
positive and negative offsets and checks boundary compatibility. The
native disabled branch copies pre-existing center color and then continues
the rest of PostFX. Thus a zero-velocity rewrite still enters the blur path
and is not identical to its disabled branch. Preserve 1920x1080 reference
constants; no assumed output-size conversion, changes to SR/FG MV, or
changes to game constants. The new option selects the existing disabled
arm only on the private SR shader; actual retail DXBC acceptance and image
parity still need T. Generated DXBC fixtures are not the retail blob.

HUD alpha is a lower-bound estimate, not recovered true UI opacity.
Two composited RGB images do not uniquely identify the foreground:
background .4, composite .5, SR .8 can yield .8333, .7 or .5 for valid
different opacities. Preserve existing Delta math. The preflight CPU
FP32 model tested 200,000 footprints, zero differences. New CI and local
CPU model: 24,000 footprints, 12,857 zero-alpha, maximum FP16 RGB error
0.000420174041; observed rounded 10-bit code differences <=1, alpha
selection unchanged in the sample. Analytical error bound is 2^-11 for
convex interpolation of premultiplied color and opacity rounded to FP16.
Not proof of rendered-pixel parity or real GPU throughput. Logical
overlay allocation at 2592x1080: 42.71 MiB FP32 vs 21.36 MiB FP16
(excludes allocation alignment, compression and residency). Precompute
still adds a native-resolution draw. Area resampling may increase work.

HDR Final still runs with existing exact LUT, exposure and root bindings.
FG HUDless still uses the high-res PostFX and native Final; no true
UIColorAndAlpha tag is manufactured. Jitter remains off (existing bridge
rejects mismatched jitter; non-jittered MV contract). SRPreset remains a
hint, not proof of selected model. SRLodBias=off baseline; auto is about
-1.567 at .675 ratio, only test bounded additive -0.5 first with restart.
No external source imported; NVIDIA SDK, OptiScaler and RenoDX were
reviewed as references during preflight.

## Verification

| Check | Status |
|---|---|
| Common S ancestry | PASS |
| First implementation full Windows CI (C policy/metadata, shader fixture, Python, Zig proxy, MSVC bridge, packaging) | PASS |
| Final source local Windows MSVC C fixtures test_postfx_dxbc and test_postfx_compiler | PASS |
| D3DCompile and D3DDisassemble actual generated branch fixture, zero condition, checksum | PASS |
| Branch mutation/negative cases: polarity, missing ELSE, wrong MOV/op/operand, wrong texture, unclosed IF, non-temp condition, corrupt checksum, short capacity, aliasing output | PASS |
| Final source local test_d_visual_quality.py (4 tests) | PASS |
| Final source full Windows CI/packaging | Release gate: consult exact handoff SHA run and PR #15 |
| Actual retail blob patch and PSO creation | NOT_EXERCISED |
| HDR/HUD pixel parity, live F7, FG 3x, performance and menu/race stability | NOT_EXERCISED |

An initial compiler fixture had two MOVs in its ELSE and correctly
rejected; the positive fixture now deliberately generates a single MOV
with a separate condition. The transformer rejects unsupported structures
rather than relaxing the gate. Local Windows connector briefly failed;
recovered and ran the tests with installed MSVC. No local full Zig
proxy/bridge build is asserted for the final source.

## Integration contract

- src/visible_merge_shader.h (azvis_merge_hlsl): conditional native-post
  load deferral only on private precompute reader, no new descriptor slots.
- src/visible_sr.inl (visible_init, visible_pso, azvis_get_overlay) and
  src/hdr_replay.inl (azhdr_final_bindings, HDR record log): one startup
  format invariant. B retains all pool/fence ownership; E must not allow
  mixed formats or mutable per-frame format. No changes to retirement.
- src/postfx_downsample_shader.h (azrp_down_shader) and
  src/postfx_replay.inl (postfx_replay_init, postfx_replay_pso,
  postfx_replay_draw): optional area filter; private shader variant.
  Existing AzrpSurface.blur_permille, F7 bypass and history support gate
  preserved. ExactOff and old zero attenuation cannot switch without
  restart; F7 changes between configured variant and baseline.
- src/fh2_blur_dxbc.h (azblur_skip_branch): checked container,
  unchanged length, only IF operand and retail digest modified. Runtime
  still requires exact PS/VS hashes, compatible t3 view and existing
  history/version gate. No changes to replay bindings, input freshness,
  scene lineage, MV producer, native Resolve, swapchain or Streamline API.
- src/owned_play_bootstrap.inl: five new default-off INI options map to
  process environment. A/E must preserve these when splitting bootstrap.
- tests/test_postfx_dxbc.c, tests/test_postfx_compiler.c,
  tests/test_d_visual_quality.py and .github/workflows/sr-build.yml:
  retain all tests and D Python invocation in integrated CI.
- docs/CONFIGURATION.md and release/azimuth_owned_play.ini: retain new
  options, comments and defaults alongside A/B/C changes.

Likely merge intersections with A: owned_play_bootstrap.inl, player INI;
B: visible_sr.inl/hdr_replay.inl (format and binding changes only);
C: postfx replay/visible paths (no change to their routing gates);
all sessions: CI/config docs. No other branch was merged. E resolves.

## Remaining issues and T test request

Profile 2 substitutes the native PostFX target before Final can qualify.
If Final later fails, the surviving native draw may consume an SR-derived
base. That is not exact native fallback. The option remains experimental
and its existing default is unchanged; keep ReplaceNativePostFX=0 for
baseline and first integrated A/B. Do not attempt to restore an earlier
frame or bypass lineage gates. Exact restoration needs an architectural
decision with C/B/E, since intervening native consumers have already read
the modified resource. True HUD alpha and actual DLSS preset selection
also remain unresolved. No new jitter or guessed constants.

T (only T changes the game installation):
1. RTX 4080, HDR 3840x1600, render 2592x1080 Quality, Delta; NR OFF and FG
   OFF. Compare native full resolution vs SR, equal scene/camera/settings.
   Keep shader dump and expensive diagnostics OFF for timing. At least
   repeated comparable runs, report application FPS, frame-time p50/p95/p99,
   GPU timing and whether native fallback occurred, not Present callbacks.
2. Keep existing Profile 1 and test HUDPrecompute=0 vs 1, then FastPath
   alone with FP32, then FP16 alone; identical restart/route. Verify logged
   actual overlay format (FP16=10 / FP32=2), precompute use and GPU costs.
   Check HUD thin edges, translucent overlays, tachometer, bright skies,
   bloom/exposure, HDR tone and scene-only FG color. Save aligned captures.
3. With baseline profile, compare MotionBlurScale=1, 0.5, 0, and 0 +
   MotionBlurExactOff=1. Log exactOff=1, applied=0, t3Compatible=1 and
   PSO ready, otherwise mark NOT_EXERCISED rather than successful.
   Test high-speed corners, cockpit stencil and vehicles, F7 and F11.
   Verify the sidecar resets the required history and never uses stale
   MV. Enable FG 3x and then NR Pre-SR after SR-only results.
4. Only later try Profile 2 bilinear vs area. Inject a normal menu/overlay
   transition and check both visual failure and fallback. No promotion to
   default without measured quality and performance benefit.
5. LOD -0.5 and preset hints: one change per restart, examine foliage,
   fences, road textures and temporal shimmer. Do not enable jitter.
6. If a real shader patch rejects: collect local selected shader identity,
   BLUR_PSO/BLUR_REPLAY logs, actual t3 SRV format/extent and recorded
   shader instruction structure. Do not upload proprietary disassembly.

## Disposition

Implementation and independent regression work complete; E may review
the PR and integrate only the matching CI-passing handoff SHA. Game
installation, long-run GPU/render quality, native vs SR performance and
full race/menu/FG stability remain NOT_EXERCISED. No claim of project
completion or live visual improvement. No direct main/integration writes,
force push, branch deletion, other branch merge or game modification.

