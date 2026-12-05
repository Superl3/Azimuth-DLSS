# Azimuth-DLSS

**Unofficial NVIDIA DLAA, experimental DLSS Super Resolution and Frame Generation for Forza games running through [Azimuth](https://almost-there-games.itch.io/azimuth).**

> **Development milestone: v0.3.0-alpha.2 — FH2 800p SR + automatic FG (2026-12-05).** Technical preview, not a stable release. The main branch retains the inherited DLAA baseline; follow the [alpha.2 development branch](https://github.com/Superl3/Azimuth-DLSS/tree/experiment/fh2-v0.3.0-alpha.2) and [active runtime integration](https://github.com/Superl3/Azimuth-DLSS/tree/experiment/fh2-renderheight-integration) for new functionality. Hardware evidence below comes from earlier local builds, not certification of the alpha.2 package.

[Development changelog](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/CHANGELOG.md) · [Installation](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/INSTALL.md) · [Configuration](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/CONFIGURATION.md) · [Release gates](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/RELEASE_CHECKLIST.md) · [Issues](https://github.com/Superl3/Azimuth-DLSS/issues)

## Current development progress

FH2 is the primary development target. The current path uses engine-aware scene color, depth, motion vectors and native HDR post-processing, with a managed Streamline DLSS-G presentation path.

| Feature | Status |
| --- | --- |
| Legacy DLAA | Inherited FH2/FH3 support |
| FH2 DLSS SR + native HDR | Observed in local hardware runs; continuity not yet guaranteed |
| FH2 800p Performance | 1920×800 → 3840×1600; observed on the exact supported Azimuth 1.0.4 build, without the 720p exception |
| Automatic FG | Opt-in 2× and 4× requests observed in separate local tests; 4× depended on an external multiplier unlocker |
| Pre-SR NR / RenoDX | Existing chain retained; exact same-frame NR-to-SR color lineage is not yet proven |
| Motion blur | Experimental velocity attenuation with FG-aware strength; independent visual validation pending |
| Native-resolution HUD / UI | Experimental; no verified full-resolution displayed HUD yet |
| NativeSR without managed swapchain | Implemented experimentally; actual output still requires verification |
| Stability and performance | Map, race, cutscene, freeze, endurance, and controlled native-vs-SR performance tests remain open |

### Latest hardware evidence — FH2 800p

RTX 4080, HDR 3840×1600, internal 1920×800, Performance, existing ReShade front / RenoDX / NR configuration. Normal Azimuth startup retains the saved 800p height through an exact-build, process-local selector correction. The executable on disk is unchanged.

| Local trial | Matched successful SDK queries | SR final GPU-completed pairs |
| --- | --- | --- |
| Automatic 2× | 540 of 544 reported 2 outputs | 565 |
| 4× request with old forced 3× override | 1,009 of 1,020 reported 3 outputs | 1,036 |
| Automatic 4×, game-controlled multiplier | 819 of 823 reported 4 outputs | 839 |

In the last 4× run, PresentMon 2.6.0 measured 3,107 distinct display timestamps on the matching physical swapchain over 28.46 s (109.1 displayed frames/s). PresentMon labeled those rows Application; it could not independently distinguish individual generated frames. SDK counts are not display attribution. These were separate drives, not a comparative benchmark or proof of a native-vs-SR speedup.

The 4× observation used external MFG Unlocker 1.12.1 with ForceMultiplier=0, Streamline 2.14.1 and FG runtime 310.9.1. The unlocker is not bundled, required for ordinary SR, or a project-wide compatibility goal.

**Latest verified runtime source:** [`dda72bb`](https://github.com/Superl3/Azimuth-DLSS/commit/dda72bbabf918f86e7b198b8443ab10cf6002e1f) · [Windows CI #47530303358 (PASS)](https://github.com/Superl3/Azimuth-DLSS/actions/runs/47530303358). The CI archive and all 49 manifest files were checked; that exact package has not been exercised in-game.

[Detailed milestone evidence and limitations](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/FH2_INTEGRATION_STATUS.md)

## Development history and roadmap

These are development milestones, not a retroactive list of published releases.

| Milestone | Scope |
| --- | --- |
| Original DLAA | [Upstream foundation](https://github.com/a42-git/Azimuth-DLAA): FH2/FH3 DLAA |
| SR experiments (v0.2 workstream) | [PR #1](https://github.com/Superl3/Azimuth-DLSS/pull/1), [PR #3](https://github.com/Superl3/Azimuth-DLSS/pull/3): actual NGX SR, engine input and native HDR investigations |
| v0.3.0-alpha.1 | [PR #10](https://github.com/Superl3/Azimuth-DLSS/pull/10), [PR #11](https://github.com/Superl3/Azimuth-DLSS/pull/11): DLSS-G prototypes, owned frame pipeline, controls and first player-package preparation |
| Integration phase | [PR #13](https://github.com/Superl3/Azimuth-DLSS/pull/13), [PR #19](https://github.com/Superl3/Azimuth-DLSS/pull/19), [PR #21](https://github.com/Superl3/Azimuth-DLSS/pull/21): lifetime, fence and pool reuse, native presentation separation, input lineage, HDR and quality work |
| **v0.3.0-alpha.2** | [800p startup](https://github.com/Superl3/Azimuth-DLSS/commit/a3fa1b063312d7d03fee7c3525b4dd1668bf11e7), [automatic FG](https://github.com/Superl3/Azimuth-DLSS/commit/4193205c0e6c25256818168c97e94f89430111a5), [SR-gap tracing](https://github.com/Superl3/Azimuth-DLSS/commit/dda72bbabf918f86e7b198b8443ab10cf6002e1f): exact 800p and opt-in automatic FG |
| v0.3.0-alpha.3 (planned) | Cutscene SR continuity, fresh MV/depth/color, real native-resolution HUD output, FG transition and lifetime regression tests |
| v0.3.0-beta (planned) | Stable long-run gameplay, race/menu/cutscene transitions, NR/FG cooperation, controlled performance and quality measurements, independent review |

No dates or release guarantees are assigned to planned milestones.

## Compatibility

| Game | DLAA | SR | FG |
| --- | --- | --- | --- |
| Forza Horizon 2 | Upstream support | Experimental | Experimental, qualified profiles only |
| FH2 Storm Island / Fast & Furious | Upstream support | Not separately verified | Not verified |
| Forza Horizon 3 | Upstream support | Not verified | Not supported by FH2 path |
| Forza Motorsport 5/6 | Not supported | Not supported | Not supported |

Inherited DLAA was validated upstream on Azimuth 1.0.3/1.0.4 for FH2 and 1.0.4 for FH3. Exact 800p support is not a general resolution or executable patch; unknown builds and unsupported inputs must fall back.

## Developer / test packages

There is no stable SR/FG release. For experienced testers, see the [alpha.2 Windows CI](https://github.com/Superl3/Azimuth-DLSS/actions/workflows/sr-build.yml?query=branch%3Aexperiment%2Ffh2-v0.3.0-alpha.2). Use a successful exact-commit run and verify its artifact digest, BUILD-MANIFEST.json and SHA256SUMS before installation. The player artifact is `Azimuth-DLSS-v0.3.0-alpha.2-windows-x64`; the separate developer artifact is `azimuth-sr-experimental-windows-x64`. Earlier dda72bb packages still carry the alpha.1 label; do not rename them or treat them as the new version.

Back up your working installation. Preserve an existing ReShade front and known child proxy; use the explicit [installation and restoration guide](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/INSTALL.md). Supply compatible official NVIDIA runtimes separately. Experimental SR and owned-play modes start disabled in new templates; enable only one. FG starts OFF, and automatic FG is opt-in.

The package does not include NVIDIA runtime binaries, game assets, ReShade, NR addons or multiplier unlockers.

## Controls and configuration

| Binding | Action |
| --- | --- |
| F11 | SR toggle in owned mode; legacy DLAA elsewhere |
| F10 | Request FG pause/resume in ManagedFG |
| F8 | Eligible manual debug capture |
| F7 / F9 (optional) | Blur comparison / log FG status when configured |

`azimuth_controls.ini` overrides legacy hotkeys. `azimuth_sr.ini` is standalone SR; `azimuth_owned_play.ini` is experimental FH2 managed SR/FG. F10 cannot force qualification or recover a stuck Present. No stale/zero MV, unsupported geometry or fake UI masks are accepted as valid inputs.

For the exact 800p experiment, see [RenderHeight and AutoFG configuration](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/CONFIGURATION.md#experimental-800p-fg-and-combined-runtime-validation). NativeUIReplay remains opt-in and is restricted during FG.

## Repository layout

| Path | Purpose |
| --- | --- |
| src/ | D3D12 integration, game profiles, SR, controls |
| bridge/ | NGX/Streamline backend and frame ownership |
| release/ | Player configuration and install helper |
| docs/ | User guides and development history |
| tests/ | Host, GPU and evidence tests |
| debug/, tools/ | Capture, analyzers and packaging |

Build with pinned SDK sources through GitHub Actions. Player and developer artifacts are separate. [Development index](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/fh2-v0.3.0-alpha.2/docs/README.md).

## Credits and licenses

Fork of [a42-git/Azimuth-DLAA](https://github.com/a42-git/Azimuth-DLAA), based on [FH2-FSR4](https://github.com/aranhoso/FH2-FSR4) by aranhoso / Guilherme Fernandes Medeiros. Azimuth is by Almost There Games. The project retains the original profile architecture and credits.

Project code is MIT licensed ([LICENSE](LICENSE)). NVIDIA DLSS/NGX and Streamline are governed by their own licenses; SDK components are not relicensed. RenderDoc notices are retained. Unofficial community mod; no affiliation with NVIDIA, Microsoft, Xbox, Playground Games, Turn 10 Studios or Almost There Games.
