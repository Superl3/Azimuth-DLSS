# Release gate — 0.3.0-alpha.1 (unreleased)

Base 5cb245da3d3fe24e575d6213a182c156b90b467b / CI 46831028441 PASS. The reported free-roam freeze on 2c8c663 motivated the lock fix. Hardware verification of the mitigation and new controls is pending.

- [ ] Exact candidate Windows CI and artifact manifest verified.
- [ ] Clean install/restore, FH2/FH3 legacy DLAA, existing ReShade chain.
- [ ] Config validation, foreground/hold behavior, F10 startup OFF -> ON -> OFF -> ON, F9 requested/armed status. Fresh cutoff, no stale tags/copies, no force-on.
- [ ] FH2 long free roam beyond earlier hang boundary, map return, trace on/off, SR/NR regressions.
- [ ] Separate race loading, cutscene, driving/return, natural resize/color change. Not exercised in prior freeze.
- [ ] Actual displayed frames, pacing, HUD/color/NR quality, latency and memory endurance; SDK counts are not scan-out proof.
- [ ] Independent GPU/driver/runtime matrix.
- [ ] License and dependency review; no proprietary runtimes, game assets, dumps or personal diagnostics in package.
- [ ] Maintainer approval before promotion/public pre-release tag.

Known limits: fixed owned profile only; FH3/DLC SR/FG unvalidated; no live SR/multiplier switching, overlay, in-place updater, unknown proxy chain support or automated runtime download. Other SDK/driver lock edges may remain.

Suggested GitHub About (admin setting):
Experimental DLAA, DLSS Super Resolution and Frame Generation for Forza via Azimuth; FH2-focused, derived from Azimuth-DLAA.

Topics: azimuth, forza-horizon, dlss, dlaa, directx-12, frame-generation, game-modding.
