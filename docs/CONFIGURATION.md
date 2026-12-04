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
