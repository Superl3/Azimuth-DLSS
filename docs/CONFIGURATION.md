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
for a short capture of the actual native Present calls and Final-to-output
edges, and inspect SR NATIVE_CHAIN/OUTPUT/BUFFER/FINAL_TARGET rows.
PerformanceProfile and overrides remain; ReplaceNativePostFX is explicitly
blocked in NativeSR pending a current-frame downstream Final proof. It stays
unchanged in ManagedFG. Other profile optimizations remain available.
Enable only for 2592x1080 -> 3840x1600 Quality/HUD Delta/no jitter. Explicit
Multiplier=3 for the existing test baseline. TransitionTrace=1 for short tests;
LockTrace=0 and MotionGapTrace=0 normally; enable MotionGapTrace=1 for bounded CPU observations. All trace options off selects compact informational logging.
[Quality] SRPreset=default, SRLodBias=off, MotionBlurScale=1 (baseline).
PerformanceProfile=0 retains baseline replay with compact logging and retired snapshot reuse. PerformanceProfile=1 enables direct HDR, resource pools, direct SR output, lean FG, HUD precompute and exact native Final replacement. PerformanceProfile=2 additionally enables experimental native PostFX substitution. Individual flags override profile defaults; remove old explicit overrides for profile-only testing. GPUTiming=1 in [Play] samples GPU stage intervals. Restart required. See FH2_SR_COST_AUDIT.md for limitations.
Scale 0, .25, .33, .5, .75, 1 or auto as documented in FH2_RACE_MOTION_TRACE.md
(use leading zero for decimals). Scale 0 is a private sampled XY experiment,
not a guarantee of all blur removal. Test separately from LOD/preset.
[Hotkeys] numeric legacy keys are supported when no explicit named override.
F7 requires ToggleBlur=F7 or legacy KeyBlur=118 and nonbaseline blur strength.

azimuth_sr.ini: standalone SR only; see SR_PLAY.md and SR_PROFILES.md.
Runtime jitter combined with FG remains unverified and disabled.
