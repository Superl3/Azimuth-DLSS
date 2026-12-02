# Configuration and hotkeys

All INIs live beside azimuth.exe, read at launch. Restart to apply edits. Explicit developer AZIMUTH_SR_MODE takes precedence; otherwise direct owned bootstrap precedes standalone SR. Enable only one experimental profile.

## azimuth_controls.ini

```ini
[Hotkeys]
ToggleDLAA=F11
DebugCapture=F8
ToggleFG=F10
FGStatus=F9
```

F1–F24, optional Ctrl+, Alt+, Shift+ in any order before F-key, case insensitive, no spaces; None disables. Exact modifiers (including no Windows key) required. Invalid and duplicate bindings are disabled/logged; missing keys use defaults. No held-key repetition, modifier-release action, or focus-return activation. Existing input polling thread only enqueues FG requests; it never invokes SDK/DXGI/queue work. Keys are not consumed from the game or other overlays.

| Binding | Scope |
| --- | --- |
| ToggleDLAA | legacy non-preview/non-trace/non-AutoTest mode |
| DebugCapture | manual debug only, not AutoTest |
| ToggleFG | explicit direct FH2 owned profile |
| FGStatus | same; log request, armed, capabilities, generation, fatal/cancelled |

F10 OFF cuts current input history and blocks new owned substitutions/tags at next ordinary managed Present; already submitted output may drain. F10 ON cuts again and allows fresh qualification with existing input/ownership/SDK checks. No forced enable, cancellation-latch reset or recovery from a freeze. F9 writes FG USER_STATUS to fg-live.log; no overlay.

## azimuth_sr.ini

[SR] Enabled=0 initially. Render=auto or actual WxH; Output=actual WxH (default 1920x1080); Quality=quality/balanced/performance/ultraperformance/auto; HDR=0/1; Jitter=0/1; Preset=default/J/K/L/M (hint); HUD=native/delta; LodBias=off/auto/-2.5..0. Advanced guide calibration (DepthInverted, MVJittered, MVScaleX/Y, PreExposure, ExposureScale) should retain defaults without evidence. NGX range and actual engine dimensions must match. No live route/quality switching. See SR_PLAY.md in the repository.

## azimuth_owned_play.ini

```ini
[Play]
Enabled=0
HDR=1
Multiplier=2
FrameGeneration=0
TransitionTrace=0
```

Enable only for the fixed 2592x1080 -> 3840x1600 Quality / HUD Delta / NoJitter FH2 profile, with existing ReShade chain. HDR must match display. Multiplier=2..6 is a request; SDK capability must support it, not an advertised hardware feature. FrameGeneration=0/1 startup request (missing in older INI retains prior ON behavior). TransitionTrace=1 for short diagnostics only. This mode uses a managed chain even with FG OFF, distinct from standalone SR. Game and output settings, quality and multiplier are restart-only.

No game INI, driver or NR addon changes; no runtime downloads or bundled MFG unlocker.
