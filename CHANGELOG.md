# Changelog

## 0.3.0-alpha.3 - consolidated development checkpoint (2026-12-07)

- Integrate object-lifetime metadata, strict HDR Native UI tail proof, bounded motion discovery and capture requests.
- Recover local cutscene window and DOF delta work, FG toggle/resource-retention policy, jitter-aware bridge ABI, NR and blend-pass evidence.
- Enable the recovered Bokeh DOF delta route through CutsceneSR=1; local sampled delta records match SR Final GPU completions, and the maintainer reports working cutscene SR. Preserve the exact recovered code independently. Retention/jitter/cutscene settings are opt-in; full copy retirement and exact-package runtime verification remain open.
- Correct versioned packaging and include recovered Bokeh policy test in CI.
- Not a stable release: exact-candidate hardware tests, cutscene alternate MV, real HUD pixels, controlled performance and independent review remain open. See [wrap-up report](reports/parallel/ALPHA3-WRAPUP.md).

## 0.3.0-alpha.2 — FH2 800p SR / automatic FG development milestone (2026-12-05)

Unreleased technical preview. Runtime source baseline: [dda72bb](https://github.com/Superl3/Azimuth-DLSS/commit/dda72bbabf918f86e7b198b8443ab10cf6002e1f); [Windows CI 47530303358](https://github.com/Superl3/Azimuth-DLSS/actions/runs/47530303358) PASS. The alpha.2 version update changes documentation and packaging metadata, not the runtime.

### Integrated since alpha.1
- NativeSR / ManagedFG startup separation; strict downstream native-output qualification.
- GPU resource and descriptor pooling, fence reuse, direct SR output, LeanHDR, HUD precompute, exact native Final replacement, opt-in PostFX/blur experiments.
- Expanded SR geometry and quality selection, passive display-pacing evidence, bounded UI replay and safe input-gap diagnostics.
- Exact supported Azimuth 1.0.4 startup selector correction preserves saved FH2 800p; 1920×800 → 3840×1600 Performance admitted without the 720p override.
- Opt-in 800p FG and AutoFG; same-queue, verified submitted backbuffer read preservation and render-target state restoration.
- SRGapTrace captures producer-stage evidence at output-gap entry without admitting stale/zero MV or mismatched inputs.

### Validation
- Baseline Windows CI and 49-file experimental manifest verified. New alpha.2 packaging requires its own CI; exact CI binaries not hardware-tested.
- Earlier local 800p runs observed SR GPU completion and automatic 2×/4× output counts. Latest 4× physical-chain PresentMon measurement: 109.1 displayed frames/s in one 28.46-second segment; individual generated frames not independently classified.
- No certification of sustained FG, cutscene continuity, native-resolution HUD, controlled SR speedup, or full NR-to-SR lineage.
- See [FH2 integration status](docs/FH2_INTEGRATION_STATUS.md) and [release gates](docs/RELEASE_CHECKLIST.md).

### Next planned milestone: 0.3.0-alpha.3
- Fresh same-frame cutscene input recovery, actual output-resolution UI, independent FG regression and map/race transition tests.
- Beta remains gated on performance, visual fidelity, runtime endurance, integration CI and independent review.

## 0.3.0-alpha.1 — preparation candidate (unreleased)
- Player README, compatibility matrix, installation/configuration and known-issue guides.
- Configurable foreground-only F11/F8; F10 FG request and F9 status in direct FH2 profile. Safe fresh-input qualification, no forced FG.
- Disabled experimental defaults; existing direct INIs without FrameGeneration retain prior request ON.
- Minimal player package, manifest, explicit Direct/ReShade installer and restore journal.
- Based on FH2 chain-cache/lock mitigation. Hardware validation and public publication remain pending.

Earlier experiments and original DLAA heritage are retained in [documentation](docs/README.md) and historical branches.

Integrated latest HDR/SR/FG, bounded MV gap diagnostic, experimental blur A/B and release packaging. Runtime race validation pending; no public release.
