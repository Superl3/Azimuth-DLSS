# Release gates — v0.3.0-alpha.3 (development checkpoint)

Historical runtime baseline dda72bb / CI 47530303358 PASS; earlier local 800p SR and automatic FG evidence is documented in [FH2_INTEGRATION_STATUS.md](FH2_INTEGRATION_STATUS.md). A documentation/version change does not promote the runtime to stable.

- [ ] Exact alpha.3 Windows CI, archive digest and manifest verified (dda72bb baseline CI and manifest already PASS).
- [ ] Exact candidate clean install/restore, FH2/FH3 legacy DLAA and existing ReShade-chain regression.
- [ ] FH2 normal-launch 800p SR on the exact supported build; unsupported builds and geometry safely fall back.
- [ ] Fresh independent FG OFF, automatic 2x / 4x where runtime supports them, F10/F11 and map-return tests; no forced or stale inputs.
- [ ] Real race/loading/menu/cutscene SR continuity, fresh MV/depth/color and safe recovery. Capture FreezeTrace and dump before ending hangs.
- [ ] Native-resolution HUD/minimap GPU composition and displayed pixels; HDR/PostFX/blur/texture quality and NR-to-SR color lineage.
- [ ] NativeSR output verification independent of Streamline-managed presentation.
- [ ] Same-scene, FG-off native vs SR application FPS/frame-time baseline; then FG display pacing and latency, with frame-type limitations reported.
- [ ] Long-duration resource/queue/fence stability, independent GPU/driver/runtime matrix and independent review.
- [ ] License/dependency review; no proprietary runtimes, game assets, dumps or private diagnostics in package.
- [ ] Maintainer approval before publishing a GitHub Release or promoting to beta/stable.

Known limits: only qualified profiles; 800p FG is an exact-build opt-in experiment, not arbitrary resolution support. FH3/DLC SR/FG unvalidated. No in-place updater or automated runtime download. No blanket multiplier-unlocker compatibility promise.

## Alpha.3 remaining validation (not a ban on development integration)

- [ ] Bokeh extraction snapshots: implement explicit retirement/recording ownership, not a rotating unretired ring. Prove copy and target write coverage including compute, aliasing and cross-list/queue use before certifying the enabled opt-in delta for stable release.
- [ ] Match actual cutscene SR GPU completion and images to an exact recovered-source build; resolve remaining fresh-MV gaps, not merely DOF output transfer.
- [ ] Verify real Native UI final composition and displayed HUD pixels; previous WARP and CPU record evidence do not suffice.
- [ ] Regress jitter-aware FG constants, user toggle qualification, retain-resources opt-in and NR lineage with the exact candidate.
- [ ] Confirm build hashes and user-data-free release packaging. No stable declaration while these gates are open. Development integration is distinct from stable certification.
