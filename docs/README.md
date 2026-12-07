# Documentation index

## Player guides
- [Install / remove](INSTALL.md)
- [Configuration](CONFIGURATION.md)
- [Known issues / release gates](RELEASE_CHECKLIST.md)
- [Changelog](../CHANGELOG.md)
- [Alpha.3 cutscene/Bokeh configuration](CONFIGURATION.md#alpha3-cutscene-sr-and-bokeh-dof)
- [Current integration status](FH2_INTEGRATION_STATUS.md), [recovery report](../reports/parallel/ALPHA3-WRAPUP.md)

## Developer references
- [Game profiles](ADDING_A_GAME.md), [SR experiments](SR_EXPERIMENT.md), [SR play](SR_PLAY.md), [SR profiles](SR_PROFILES.md)
- [FH2 capture](CAPTURE_FH2.md), [findings](FH2_CAPTURE_FINDINGS.md), [debug capture](DEBUG_CAPTURE.md)
- [FG integration](FG_INTEGRATION.md), [replay](FG_DIRECT_REPLAY.md), [Streamline](FG_STREAMLINE_LIVE.md)
- [Owned GPU prototype](FG_OWNED_GPU_PROTOTYPE.md), [D12 mode-off](FG_D12_STREAMLINE_MODE_OFF.md), [menu gate](FG_OWNED_MENU_GATE.md)
- [Transition audit](FH2_DIRECT_TRANSITION_AUDIT.md), [lock fix](FH2_CHAIN_LOCK_FIX.md), [test prompt](FH2_TRANSITION_TEST_PROMPT.md)

Historical evidence and paths are preserved for reproducibility. They are not player instructions. Developer artifacts retain diagnostics and PDB; the player package is an explicit allowlist.

## Building

The proxy uses Zig 0.15.2 (ZIG=zig ./build.sh). From a Visual Studio x64 tools prompt, use bridge\\build_bridge.bat for NGX and bridge\\build_streamline_live.bat for Streamline with the SDK revisions pinned in .github/workflows/sr-build.yml. The CI also builds the developer replay and tests. The old build.sh release target intentionally refuses to produce an incomplete legacy two-DLL package on this branch. tools/package_release.py repackages a verified exact-commit CI developer artifact; the official candidate player artifact is produced only after the pinned build and manifest checks. No automatic tag or GitHub Release publication.
