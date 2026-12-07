# Configuration and hotkeys

All INIs live beside azimuth.exe, read at startup. Explicit developer
AZIMUTH_SR_MODE retains precedence. One input thread, exact modifier matching,
foreground rising edge only; invalid/duplicate bindings are disabled.
F8 is reserved for manual debug. No keys are consumed from the game.

azimuth_controls.ini: explicit entries override legacy numeric owned-play keys.
Missing entries inherit KeySR/KeyFG/KeyMultiplier/KeyBlur, or F11/F10/None/None.
F1-F24, optional Ctrl+, Alt+, Shift+ (no spaces), None disables.

    [Hotkeys]
    ToggleDLAA=F11
    DebugCapture=F8
    ToggleFG=F10
    CycleMultiplier=None
    ToggleBlur=F7
    FGStatus=None

F11 toggles SR in owned mode (legacy DLAA otherwise); F10 changes FG request.
Optional multiplier and blur toggles preserve existing mailbox/history rules.
FGStatus (e.g. F9) requests status on the next ordinary managed Present.
Default status and blur keys are disabled. Input thread never calls SDK.

azimuth_owned_play.ini [Play]: Enabled=0, HDR=1, Multiplier=2, FrameGeneration=0
in the shipped template. A missing FrameGeneration retains legacy ON behavior.

**PresentationMode (startup only):**
- ManagedFG (default, including older INIs): existing Streamline-managed chain,
  even if FrameGeneration=0. F10 and multiplier requests retain runtime behavior.
- NativeSR (experimental): no Streamline sidecar/interposer dependency or FG
  camera/core/final/SDK dispatch by this proxy. FrameGeneration is ignored.
  F11 and configured F7 remain independent; F10 and multiplier requests log
  restartRequired. FGStatus reports SR epoch and native output state.

NativeSR does not change the game's creation/resize parameters. It accepts the
known FH2 three-buffer RGB10 flip-discard windowed candidate only after a
successful non-test Present, explicit matching SetColorSpace1 (PQ for HDR,
P709 for SDR), actual 3840x1600 dimensions and matching live buffer descriptors.
Final must independently match a live backbuffer and its lifetime identity.
Prior direct-target evidence only admits producer work; it never bypasses
the current exact Final/recording/input gates. NGX and MV replay suspend after
warmup if no recent direct Final exists; fresh direct evidence permits retry.
Resize/fullscreen/color changes after proof block SR output until restart.
No native output or displayed-FPS claim is made for a 2592x1080 actual chain,
unknown colorspace, or unverified intermediate/copy path. Use TransitionTrace=1
for a short capture of the actual native Present calls, and inspect
SR NATIVE_CHAIN/OUTPUT/BUFFER/FINAL_TARGET rows. E2 adds NativeOutputTrace=1
for a bounded, native-only capture starting at the first recognized Final
with qualified output. See reports/testing/T2-HANDOFF.md. The exact
direct-backbuffer requirement remains; observed copies and bound SRVs
do not establish a safe indirect replacement.
PerformanceProfile and overrides remain; ReplaceNativePostFX is explicitly
blocked in NativeSR pending a current-frame downstream Final proof. In ManagedFG
it requires explicit ReplaceNativePostFX=1, even for profile 2. Other profile
optimizations remain available. This prevents an implicit non-native fallback.
The earlier tested profile was 2592x1080 -> 3840x1600 Quality/HUD Delta/no jitter. For the separate exact-build 800p experiment, see RenderHeight below. Explicit
Multiplier=3 for the existing test baseline. TransitionTrace=1 for short tests;
LockTrace=0 and MotionGapTrace=0 normally; enable MotionGapTrace=1 for bounded CPU observations. All trace options off selects compact informational logging.
[Quality] SRPreset=default, SRLodBias=off, MotionBlurScale=1 (baseline).
PerformanceProfile=0 retains baseline replay with compact logging and retired snapshot reuse. PerformanceProfile=1 enables direct HDR, resource pools, direct SR output, lean FG, HUD precompute and exact native Final replacement. PerformanceProfile=2 retains the profile 1 optimizations; experimental native PostFX substitution requires explicit ReplaceNativePostFX=1. Individual flags override profile defaults; remove old explicit overrides for profile-only testing. GPUTiming=1 in [Play] samples GPU stage intervals. Restart required. See FH2_SR_COST_AUDIT.md for limitations.
Scale 0, .25, .33, .5, .75, 1 or auto as documented in FH2_RACE_MOTION_TRACE.md
(use leading zero for decimals). Scale 0 is a private sampled XY experiment,
not a guarantee of all blur removal. Test separately from LOD/preset.
[Hotkeys] numeric legacy keys are supported when no explicit named override.
F7 requires ToggleBlur=F7 or legacy KeyBlur=118 and nonbaseline blur strength.

azimuth_sr.ini: standalone SR only; see SR_PLAY.md and SR_PROFILES.md.
Runtime jitter combined with FG remains unverified and disabled.

### D visual-quality experiments (startup only)

All options below default to 0 independently of PerformanceProfile; F7/F10/F11
are unchanged. In E, ProducerGPUWait=0 is the safe owned default: a consumer
requiring an unfinished cross-recording producer is rejected before it is recorded.
Explicit ProducerGPUWait=1 is diagnostic-only, with B's bounded recovery and
fail-stop on a live device when already-recorded reads cannot be rolled back.

E2 startup options, independent of profiles (both default OFF):

- [Play] ProducerQueueOrder=1: owned live groups only. Incomplete producers
  are eligible only after a successful, observed Close, returned Execute,
  successful private Signal, observed live device, successful Reset of the
  old recording, and same-list/new-recording identity. Retains the exact
  submitted queue and immutable group. The actual consumer queue decides:
  identical retained queue needs no additional Wait; different queue must
  enqueue the exact private-fence Wait. ProducerGPUWait remains 0 for the
  initial T2 comparison. Missing Close/Signal/device evidence quarantines
  the batch; do not combine experiments in the first run. This is not a
  complete native rollback mechanism: failure after a consumer was recorded
  can still fail-stop. WARP verification is not RTX/game verification.
- [Play] NativeOutputTrace=1: NativeSR only, bounded first 16 resolve
  intervals / 384 events / 32 ordinary Presents / 5 seconds. Captures
  observed Final, copy/resolve parameters, draw bindings, candidate writes,
  barriers, exact recording/queue submission and live presented buffer
  identity. No GPU commands or route relaxation; unknown/omitted access and
  saturation are explicitly limitations. Keep OFF for performance runs.

SR FINAL_COUNTS is cumulative CPU candidate/routed/fallback and submitted/
all-batch-fence-retired observations, not displayed FPS. SR PRODUCER_ORDER
reports admissions, rejection, sameQueue, alreadyComplete, queueWait,
removed and untrustedSubmit. Do not infer unique displayed frames or
success from these totals alone.

- `MotionBlurExactOff=1`: with `MotionBlurScale=0` only, try skipping the
  exact private SR PostFX velocity branch. Native PSO, MV and all resource
  bindings remain unchanged; existing FG history protection and F7 bypass
  still apply. If exact hash/state/bytecode/velocity/history gates fail, the
  baseline SR PostFX shader is used. The artistic no-blur path is not the
  same as zero-attenuated velocity; neither disables unrelated effects.
  Restart to change the option; live visual validation still required.
- `HUDDeltaFastPath=1`: only active on the existing LeanHDR HUD Delta
  precompute path. Skip reading native post alpha if estimated overlay alpha
  is not positive. Preserve RGB calculation and original alpha selection.
  Intended mathematical equivalence; GPU/compiler parity and speed unverified.
- `HUDPrecomputeFP16=1`: request R16G16B16A16_FLOAT for the private overlay
  (RTV, SRV, PSO and startup-only pool format agree). Fall back to FP32 if
  format support is missing. Per-surface logical size 21.36 MiB vs 42.71 MiB
  at 2592x1080. Reduced precision can change a quantized output code; test
  HUD edges and HDR before using. No actual UI alpha is recovered.
- `PostFXAreaDownsample=1`: requires ReplaceNativePostFX=1. Integrates the
  bounded source pixel footprint in existing encoded PostFX domain, instead
  of point-centered bilinear. May reduce resampling aliasing but costs extra
  taps/integer math; no claim of faster rendering. No change to SR/FG MV,
  HDR Final/LUT/exposure, or later HUD blend draws. Profile 2 still cannot
  restore exact native PostFX after a subsequent Final routing failure.
- `[Play] ShaderDisasm=1`: opt-in local selected shader disassembly in the
  game directory, even in owned startup. Do not publish proprietary shader
  contents. Keep off for timing runs.

For A/B: change only one setting per restart; start with NR and FG OFF.
Keep existing LOD off/default preset/no-jitter baseline. See D-FINAL.md.


### FH2 RenderHeight integration

Set `[Play] UseAzimuthRenderHeight=1` to use the saved FH2 height from
`data/azimuth.ini`. Set the launcher height through RenderHeight when using a
custom option. Restart Azimuth after changing it. In this mode DLSS derives the
expected internal width from the selected output aspect and uses the saved
height for startup validation. A missing or unsupported value uses native
fallback. Set `UseAzimuthRenderHeight=0` to use the explicit DLSS dimensions or
the existing auto profile.

For an experimental 800p run at 3840×1600, use ManagedFG,
`FrameGeneration=0`, `AllowUnsupported720=0`, `ReplaceNativePostFX=0` and
`[Quality] SRQuality=performance`. The expected scene is 1920×800. When Azimuth
requests a different size, the proxy records the configured height, actual
swapchain dimensions and available executable return addresses as RVAs in
`azimuth_dlaa.log`. The existing geometry and NGX checks still decide whether
to apply SR. For the verified Azimuth 1.0.4 build, the FH2 1920×800 → 3840×1600
profile installs a process-local correction at the title-start resolution
selector. It keeps 800 only when that selector returns 720 for a request of
800. Check `OWNED AZIMUTH_HEIGHT_FIX installed=1` and the actual scene
resource sizes after Play. The correction is limited to FH2 HDR ManagedFG, startup FG off, with the saved
height enabled, no unsupported-720 exception and no native PostFX
replacement. It requires the exact supported Azimuth.exe SHA-256 and
an independent hash of the mapped selector/call-site code window before
publication. The native selector is called with its original arguments;
only the 800 request / 720 result pair is changed. The thunk has a
registered x64 unwind table and a normal stack epilogue. It is installed
once at the early D3D12 bootstrap, not during live driving. An unknown
file, changed mapped code, or failed installation skips the owned profile
and uses the native path. If publication itself fails, rollback is attempted
and any potentially reachable thunk is retained until process exit.
This is not an arbitrary-version or general-purpose live code patch.
The on-disk Azimuth executable is unchanged. Check
OWNED AZIMUTH_HEIGHT_FIX_PROOF for the verified guards; installation
alone is not evidence of invocation or SR output.


### Experimental 800p FG and combined runtime validation

The default 800p route remains SR-only. With the exact saved FH2 800p
profile, HDR ManagedFG, SRQuality=performance, AllowUnsupported720=0,
FrameGeneration=0 and successful executable correction, set
[Play] Experiment800pFG=1 to permit a runtime F10 FG request. Set
[Play] AutoFG=1 to request FG once after gameplay and geometry are ready,
with FrameGeneration=0 retained for chain initialization. A later manual
OFF stays off. Multiplier=4 requests three generated frames and requires
compatible runtime support. If an MFG add-on is installed, let it
follow the game request. This does not generalize FG to 720p, auto or
other resolutions. The historical
FH2_OWNED_SR_ONLY internal environment continues to select strict
geometry checks; FG permission is separate.

The experiment requires current managed-buffer/physical-generation
qualification and the existing completed-input, owned-copy, menu and
SDK tag contracts. FG 800_CAPS reports the actual SDK minimum and
status; unknown minimum or any supplied dimension below it is rejected
conservatively. FG 800_GEOMETRY reports current-buffer qualification.
A permanent SR profile disable also blocks further experimental FG
requests; OFF is applied at the existing managed Present boundary.
There is no new wait or forced FG path. Do not equate configuration,
an ON request or a managed swapchain with actual frame generation.

For blur comparison, MotionBlurScale=auto uses native 1000 permille
while FG is not requested and the verified 500-permille variant while
FG is requested. F7 toggles configured versus native, not generic
motion-blur ON/OFF. Read SR BLUR_REPLAY and the matched FG packet's
blurPermille; history changes must requalify before rearming FG.
Keep NativeUIReplay and RootArgumentRestore OFF in the initial FG run.
UI Replay remains restricted while FG is requested. All changes are
experimental until independently exercised on real hardware.

### Motion-gap GPU capture (diagnostic, opt-in)

Set `MotionGapTrace=1`, `SRGapTrace=1` and `MotionGapCapture=1` in the owned-play configuration for a separate capture run with FG OFF. The first observed fresh-to-stale MV edge queues at most one request per process. The existing hotkey poll checks for an already loaded RenderDoc API before requesting a capture. No RenderDoc injection, installation or new GPU synchronization is performed. A missing API or an FG/mode change skips the capture. Correlate `SR MV_CAPTURE_QUEUED` and the request result with the actual capture, Resolve and QPC; the next captured frame need not be the first affected frame. A request alone does not prove capture, MV contents or GPU completion. Return all trace/capture options to 0 for performance testing.

#### PIX alternative for the same motion-gap request

In a separate FG-off diagnostic process launched for GPU capture using PIX/pixtool, set MotionGapCapture=1 with MotionGapTrace=1 and SRGapTrace=1, and set FH2_MOTION_PIX_CAPTURE_DIR to an existing local evidence directory before launch. If RenderDoc is not loaded, the already-loaded PIX capturer can queue one Present-to-Present frame via its CaptureNextFrame export (PIXGpuCaptureNextFrames wrapper). No DLL is injected or loaded by Azimuth-DLSS. The returned HRESULT, requested Resolve and QPC are diagnostic only; confirm the actual .wpix file and frame contents. Do not run both capture tools together. See https://learn.microsoft.com/en-us/windows/pix/get-started/programmatic-capture . If startup or capture fails, keep ordinary runtime settings and record the failure rather than removing existing addons or relaxing guards.

- `[Quality] SRJitter=1` (default 0, restart required): sub-pixel viewport jitter on the
  scene pass for SR (Halton, motion vectors stay unjittered). Pair with `SRLodBias=-1.0`
  (allowed -2.5..0). Off = previous no-jitter baseline.

### Recovered alpha.3 work (development only)

- `[Play] CutsceneSR=1`: experimental extension of the managed SR window beyond qualified gameplay. Fresh same-frame inputs and existing output guards remain required; FG is still gameplay-gated. Default 0. The recovered Bokeh delta path runs with this option when its recorded source/target lineage and replay conditions qualify; copy retirement and broader write coverage still need independent regression.
- `[Quality] SRJitter=1`: opt-in, restart-only. The new Streamline ABI carries scene jitter into FG constants; missing new ABI preserves the legacy no-jitter contract. Exact hardware regression is pending.
- `[Quality] SRReactiveTrace=1`: diagnostic blend-pass evidence, not a reactive-mask implementation. Default 0.
- `[Play] NRChainTrace=1`: up to 8192 bounded CPU observations; off keeps the original small SR guide log budget. Neither vendor evaluation nor matching addresses prove NR-to-SR lineage. Disable for performance tests.
- Environment `FH2_FG_RETAIN_OFF=1`: explicit opt-in to retain DLSS-G resources while off. Default off in the consolidated candidate pending resource/transition regression. This is not a guarantee of reduced hitching.

### Alpha.3 cutscene SR and Bokeh DOF

To try the recovered locally exercised 800p HDR profile, edit the existing owned-play INI (do not overwrite a working configuration). Use the supported Azimuth build and actual matching resources. These are the relevant SR settings observed in the maintainer's current installation; other unrelated settings and external addons remain unchanged.

```ini
[Play]
Enabled=1
HDR=1
PresentationMode=ManagedFG
RenderWidth=1920
RenderHeight=800
UseAzimuthRenderHeight=1
OutputWidth=3840
OutputHeight=1600
FrameGeneration=0
AutoFG=0
Experiment800pFG=1
SceneCopyLineage=1
CutsceneSR=1

[Quality]
PerformanceProfile=1
SRQuality=performance
SRPreset=K
SRLodBias=-1.0
SRJitter=1
NativeUIReplay=0
```

Start with FG off to isolate SR and Bokeh. The actual historical installation had AutoFG=1; the example sets 0 intentionally for an isolated comparison. Restore the preferred automatic FG setting only after the SR path is confirmed. CutsceneSR=0 disables the recovered path at restart. Jitter and preset are independent experiments, not requirements for the Bokeh algorithm. The mod still requires valid same-frame SR inputs; it does not synthesize missing motion vectors. The Bokeh extraction-copy ring and broader compute/cross-recording hazards have not been independently certified. For a freeze or regression, preserve logs, restore the previous working build/config, and report the exact commit.
