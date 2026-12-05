# Managed SR resolution and UI/continuity evidence candidate

Base: b1f636efc2e8332d3af08159509376e12bde2896 (PR 21). Independent branch
experiment/fh2-sr-resolution. Final source identity is the report-containing
commit and matching CI manifest, not the base SHA. No integration merge.

## Evidence already exercised (previous installed builds, not this candidate)

* 1728x720 -> 3840x1600 HDR, FG off: exact opt-in override outside the
  reported Performance input range (optimal/min 1920x800). Evaluation succeeded.
  User confirmed the visible improvement. Last counters: 33,215 candidates,
  17,472 routed/submitted, 17,471 all-fence retirements. Queue-order admissions:
  17,407 (15,507 same queue; 1,900 completed), 0 wait/untrusted/removed/rejected.
* Previous 2592x1080 -> 3840x1600 performance drive: 18,027 submitted/retired,
  18,024 same queue, 3 completed. Neither log proves display FPS or coverage
  during driving; phases were not explicitly marked.
* 720p log SHA256:
  10eb5264525b0b8ff2d06f34909b3fa1b16f3c4e080bf2030e2695a825863d16.
  Twelve loss/recovery pairs: no_group at 290 (uncertain), 470/533/569
  (user_transition), 617/8329/16289/22025/24842 (no_fresh_mv);
  candidate_claim at 2380/2718, unrelated Scene Color lifetime 68 vs 67;
  bindings at 2681, descriptorErrors=0x80000, requirement 19 = VS CBV b13.
  The latter does not prove the CBV value or precisely which subgate failed.
  Existing SceneCopyLineage experiment found no validated copy. No alias,
  stale motion, zero motion or guessed PSO is now accepted.
* Existing captures show low-resolution blended draws between known preoverlay
  and composite passes; see docs/FH2_CAPTURE_FINDINGS.md. The current HUD Delta
  estimates alpha from image differences and scales low-resolution content.
  Native HDR Final is retained. This is not native-resolution UI. Exact UI
  draw separation, geometry/constants/atlas and complete ordering plus
  color-space and paper-white evidence are missing. Some 3D letters may be
  actual scene geometry. No sharpening, UI replay or guessed HDR conversion
  was added.

## Implementation and integration contract

* Shared src/owned_resolution_policy.h, replay_profile.h, owned_play_bootstrap.inl:
  explicit sizes or startup automatic selection; geometry 320x200..3840x2160,
  approximately matched aspect (1%), both inputs smaller and >= one third
  of output. This envelope is not a claim of game/NGX support. Auto still
  requires real scene/MV/depth/resolve dimensions, actual chain request,
  runtime quality range and stable profile. Output is configured then verified
  against actual chain; not automatically chosen from a display list.
* dlss.c / bridge/ngx_bridge.cpp: exact 720 exception shared by both,
  AllowUnsupported720 off by default. Other input sizes retain reported
  NGX support checks. Automatic quality remains runtime queried. No 720
  exception for another output or mode.
* streamline_live.inl / bridge/streamline_live.cpp / present_trace.inl /
  hooks.c / visible_sr.inl: candidate SR-only profile latches the creation
  input and qualifies actual managed/physical output, resource identity and
  generation, color and present checks. SDK bridge atomic readiness export;
  no COM lifetime retention in new proxy identity checks. Missing required
  hooks or differing interface identity refuse experimental routing.
  Resize/color/fullscreen/target changes after gameplay require restart
  for new profiles. Initial chain resize is allowed for qualification.
  New sizes and auto block FG and destructive native PostFX replacement;
  legacy explicit 2592x1080 path remains the default. F10/F11 semantics
  otherwise unchanged. Never mix bridge/proxy versions.
* ui_evidence.inl / mod_controls.inl / debug_trace.inl / hooks.c /
  preview_capture.inl: opt-in user-marked short observation windows, full
  shader hashes, exact target lifetimes and geometry, draw/blend/depth,
  root/CBV and bounded bound-SRV metadata, matching recording/queue submit
  observations. Three resolves, 384 rows, 12 windows, 1.5s deadline each;
  no replay or extra GPU work. Coverage limited to observed single-RTV
  candidates, RGB10 or matching-size blend draws; not all MRT, indirect,
  compute, copy or bundled UI. Bound SRVs are not confirmed samples;
  Execute return is not GPU completion. QPC added to final counters and
  retirement. Binding failure trace reports actual rejected requirement
  (bounded 96 rows), not a modified acceptance policy.
* tools/analyze_resolution_ui.py: explicitly marked phase-event summary and
  draw-group observations; no coverage/FPS or inferred driving. Delayed
  GPU completion may fall after a phase boundary.

## Verification

Local host suite, 118 pre-existing Python tests, D3DCompile, WARP metadata
fixtures and new shared-resolution C policy test passed during development.
Final exact-SHA Windows workflow is required before installing any candidate.
Actual new-size/automatic routing, 720p/1080p regression on RTX, UI quality,
driving-only continuity, native full resolution performance, NR/FG and menu
freeze: NOT_EXERCISED on this candidate. Native-resolution UI implementation:
BLOCKED by missing exact replay/semantic proof. No claim of continuity fix.
The original dirty experiment workspace and installed game were not modified.
No raw logs, shaders, captures, game binaries or private resource identifiers
beyond anonymized lifetime counts in this report are included.

## Manual test request (T owns installation)

Use matching verified CI artifact. Back up three project DLLs plus INI with
SHA-256 and preserve the ReShade front, controls, NVIDIA runtimes and addons.
Do not close a running game automatically. Compare same car/road and output
3840x1600 HDR, profile 1, FG off, NR off initially (user-controlled).
1. Explicit 1728x720 (RenderWidth=1728, RenderHeight=720,
   OutputWidth=3840, OutputHeight=1600, AllowUnsupported720=1).
2. Explicit 2592x1080 (AllowUnsupported720=0).
3. Auto (RenderWidth=0, RenderHeight=0), first with known 1080p, override off.
   Repeat known 720 with exact override only if authorized; new sizes separately.
Each profile requires a fresh process. UITrace=1, TransitionTrace=1,
ProducerQueueOrder=1, ProducerGPUWait=0, ReplaceNativePostFX=0.
F6 = driving, Shift+F6 = transition/cutscene, Ctrl+F6 = menu. Release the
key before the next marker; keep at least 2s between UI trace windows.
Mark again when returning to driving. Toggle SR via F11 at matching positions;
record UI crops and observations locally. Compare UI paper white/alpha,
HUD/map and 3D letters independently. Mark any unexpected on-road loss.
No performance comparisons with UITrace/TransitionTrace enabled.
Use a fresh local log per run. Do not publish raw data.
