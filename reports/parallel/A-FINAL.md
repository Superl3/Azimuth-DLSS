# A — Native SR Presentation & Streamline Decoupling

## Base / implementation
- Base SHA: `182f2758cd368f2b855f95530321a2d80c5e5d90` (S common).
- Base CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47394578325 (completed SUCCESS).
- Branch: `experiment/fh2-a-native-sr`.
- Implementation SHA: `ca1705de13b343fe14ec88ea9b0cd59390464a38`.
- Final SHA: the report-containing descendant of the implementation SHA, recorded
  by immutable commit/PR head. No circular self-hash in this file.

## Implemented
- Startup-only `PresentationMode=NativeSR|ManagedFG` in owned-play INI;
  omitted/default is ManagedFG, existing explicit developer launcher precedence
  preserved. NativeSR does not depend on the FG sidecar, interposer or log
  directory and returns before the sidecar loader. Inherited managed-only
  flags are zeroed and the chain probe/runtime/log env removed.
- NativeSR forwards original Present/Present1 exactly once with original
  arguments and HRESULT, without Streamline before/after/physical callbacks.
  No FG camera/core/final SDK work, FG diagnostic input capture or FG
  diagnostic draw scan. Shared exact shader matcher and value-only creation
  snapshot remain. External injected modules are not controlled by this proxy.
- Existing F11 and configured F7 use SR epoch/blur mailboxes without sidecar;
  F10 and multiplier log restartRequired, even before gameplay ready.
  ManagedFG hotkeys and sidecar mailbox stay unchanged. NativeSR status logs
  requested/applied SR state and physical output readiness, not a display claim.
- Preserve existing native gameplay-ready latch and fresh SR warmup, NGX native
  interface unwrap (FH2_STREAMLINE_NATIVE_SR), Pre-SR NR, HUD Delta, existing
  HDR/SDR Final and independent quality options. Auto blur sees FG OFF in
  NativeSR; no shader changes.
- NativeSR output proof: known FH2 three-buffer windowed RGB10 flip-discard
  candidate request, independent actual GetDesc1 and resource descriptors
  after successful non-test native Present, successful matching SetColorSpace1
  (HDR PQ/P2020 or SDR P709), unique existing AztLifetime IDs for all actual
  3840x1600 buffers. No retained swapchain or buffer COM refs across Present.
  Identity/lifetime values are generation-scoped. Exact Final additionally
  matches its live backbuffer identity and existing descriptor lifetime, twice
  before routing. All pre-existing shader/recording/state/scene/producer gates
  remain necessary. No resolution rewrite or arbitrary resource copy.
- Real resize/fullscreen/color change after proof permanently closes native
  output until restart. Initial resize needs new explicit color evidence.
  Failed/multiple candidate registration, failed change and ambiguous identities
  fail closed. Only early boot and a generation change trigger full sampling.
  Other native swapchain creation during the active trial retains the existing
  conservative chain-changed guard.
- Work scheduling: prior direct-Final observation no older than one previous
  resolve admits NGX and MV replay after warmup, not a proof of the next
  frame. Exact Final observation also runs without a preview group and can
  restore work admission; skip consumes sequence only and calls existing
  dlss_end_frame(0), never supplies stale/zero MV. Before warmup, retain
  fresh NGX readiness. NativeSR skips private MV replay when SR is off.
  ManagedFG behavior and S draw-side write-hazard observation preserved.
- Profile/override INI retained. ReplaceNativePostFX is explicitly blocked
  in NativeSR, including profile 2, pending current-frame downstream proof;
  it is unchanged in ManagedFG. Final replacement, direct SR, resource pooling,
  LeanHDR, HUD precompute and GPU timing retain their existing gates.

## Evidence and limitation
Existing docs/FH2_CAPTURE_FINDINGS.md show the Quality game's second
swapchain request 2592x1080 while the recognized HDR Final texture is
3840x1600. They do not establish the actual native presented buffer size
or exact Final-to-present lineage. bridge/streamline_live.cpp passes the
original request into the upgraded factory; its independent managed
chain geometry checks do not prove the native factory's output.
A deliberately does not force a higher-resolution swapchain or accept
an indirect Final based on address/shape or previous-frame copy evidence.
If the real native chain remains 2592x1080, or the exact Final is an
intermediate texture, this candidate preserves native output and suspends
speculative SR work. Independent full-resolution NativeSR in that configuration
is therefore NOT_EXERCISED / potentially BLOCKED_BY_PHYSICAL_OUTPUT; it may
require another implementation for proven same-frame copy/consumer routing.
Successful native Present is not displayed-pixel proof, nor proof of
same-frame GPU completion; T must correlate independent presentation evidence.
SDR also requires observed explicit matching color (no guessed default).
Resource generation changes are conservative restart-only, not seamless
resize recovery. ReShade wrapper identity differences may reject output safely.
A no longer owns the actual freeze, MV loss, scene color lineage, shader
quality or resource/fence fixes; no root cause is asserted for the freeze.

## Shared-file integration contract for E/B/C/D
- src/native_sr_policy.h: pure startup selection, native generation and buffer
  identity/lifetime proof, work-admission hint. Independent C tests use actual
  implementation, not synthetic success values.
- src/streamline_live.inl: immutable azp_mode, azp_native_sr(), azn_output_ready(),
  azn_target_ok(), azn_note_direct(), azsl_fg_requested_for_blur(). Native lock
  only protects value state. Never acquire azt_lock or call COM under azn_lock.
- src/native_sr_dxgi.inl and src/present_trace.inl: azdx_install(sc,native_candidate),
  native guarded forwarded calls; preserve B original-call/last-outstanding
  instrumentation and no waits. Native output sample calls azt_life_get only
  on a live GetBuffer ref, under existing azt_lock, and releases both.
- src/hooks.c: azn_work_requested(), run_dlss admission, two MV replay guards,
  native candidate factory install. Preserve S compact_owned parameter and C
  producer/consumer gates; B retains submit/lifetime ownership.
- src/preview_capture.inl: native output bit 128 on failed Final target;
  exact live target/lifetime check and work observation before replay;
  final calls recheck target; PostFX substitution held only in NativeSR.
  Keep C input lineage and B batch/fence changes; D retains shader algorithms.
- src/visible_sr.inl, src/fg_trace.inl: exclude FG diagnostics only in NativeSR;
  shared exact PSO classifier and creation snapshot remain.
- src/postfx_replay.inl: only FG-request source abstraction; no shader changes.
- src/mod_controls.inl and src/owned_play_bootstrap.inl: preserve existing
  runtime ownership and profile/override names. No ManagedFG sidecar ABI change.
- .github/workflows/sr-build.yml, docs/CONFIGURATION.md, release/INI and tests:
  keep other sessions' independent additions. No other branch was merged.
- Anticipated overlap: hooks.c, present_trace.inl (B), preview_capture.inl (B/C/D),
  visible_sr.inl and postfx_replay.inl (D), shared CI. E should reconcile
  small function-level edits rather than take an entire file from one branch.

## Verification
| Check | Status |
|---|---|
| S baseline SHA and matching full CI | PASS |
| New NativeSR policy test with actual policy header (Windows Zig 0.15.2) | PASS |
| New Python wiring regressions (3 tests) | PASS |
| All Windows host C/metadata and shader fixture commands from CI | PASS |
| Workflow Python tests and discovery (106 tests) | PASS |
| Actual Windows DXGI proxy build, -Werror | PASS |
| Auto-capture, marker and installer fixture scripts using pwsh (temporary fixture directories) | PASS |
| Remote full Windows C/C++/bridge/package CI | BLOCKED until exact candidate run completes |
| Real native full-resolution output and actual GPU completion | NOT_EXERCISED |
| HDR/SDR parity, NR, F7/F11 runtime and external module enumeration | NOT_EXERCISED |
| Race/menu freeze, FG 3x, controlled FPS/frametime | NOT_EXERCISED |

The local Windows proxy used the existing Zig 0.15.2 compiler executable
read-only from C's toolchain directory with an A-private compiler cache.
No C source, artifacts, branch, or game installation was modified.
The first local legacy PowerShell packaging invocation lacked Get-FileHash;
pwsh rerun emitted all three PASS markers and returned exit code 0.
Local built proxy SHA-256:
`aea29eef77ce4d57833661cf62ef76360ab03b87b14b07fc1fcba5e96e19a5cc`.
This is a development build, not a distributable CI package.

## T test request (fresh process for every configuration)
HDR 3840x1600, Quality scene 2592x1080, HUD Delta, NR OFF and FG OFF first;
no concurrent other game, same route/settings; collect application FPS,
frame time P50/P99, GPU busy, actual displayed FPS independently.
1. Native full 3840x1600 (mod SR/NR/FG off).
2. Native low 2592x1080 without SR.
3. NativeSR, FrameGeneration=0, profile 0 then 1, TransitionTrace=1 for a
   short diagnostic run only. Enumerate loaded modules; verify no own FG
   sidecar/interposer dispatch, collect SR NATIVE_CHAIN, NATIVE_OUTPUT_CHANGE,
   NATIVE_OUTPUT, NATIVE_BUFFER, NATIVE_FINAL_TARGET, visible recording,
   FINAL_GPU_COMPLETE, and actual native Present evidence. If unsupported,
   capture full original Final-to-backbuffer copy/draw/submit/Present
   lineage and report actual physical size and explicit color, not an FPS win.
   If accepted, retest compact for performance; F11 off/on, configured F7,
   F10 logs restartRequired; natural display/mode changes fail closed.
4. ManagedFG with FrameGeneration=0, same profile and overrides; compare
   with supported NativeSR. Then FG=3x and toggle F10/F11.
5. Supported modes with NR Pre-SR; free drive -> race/menu/cutscene ->
   free drive; capture B/C evidence, HDR/HUD and motion blur parity.
Do not modify game files in A. T owns live testing and E final integration.

