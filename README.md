# Azimuth-DLSS

Unofficial NVIDIA DLAA, experimental DLSS Super Resolution and Frame Generation for Forza games running through [Azimuth](https://almost-there-games.itch.io/azimuth).

> **Development checkpoint: v0.3.0-alpha.3 (2026-12-07).** Consolidated candidate, not a stable or published release. [Candidate branch](https://github.com/Superl3/Azimuth-DLSS/tree/experiment/fh2-v0.3.0-alpha.3) | [Windows CI](https://github.com/Superl3/Azimuth-DLSS/actions/workflows/sr-build.yml?query=branch%3Aexperiment%2Ffh2-v0.3.0-alpha.3) | [Recovery and wrap-up report](reports/parallel/ALPHA3-WRAPUP.md)

[Changelog](CHANGELOG.md) | [Installation](docs/INSTALL.md) | [Configuration](docs/CONFIGURATION.md) | [Release gates](docs/RELEASE_CHECKLIST.md) | [Development index](docs/README.md)

## Current status

FH2 is the main development target. The engine-aware SR path uses scene color, depth and motion vectors with native HDR post-processing. ManagedFG integrates Streamline DLSS-G.

| Feature | State |
| --- | --- |
| FH2/FH3 DLAA | Inherited upstream support |
| FH2 DLSS SR / HDR / 800p Performance | Observed in prior local runs on the exact supported Azimuth 1.0.4 build |
| FG 2x/4x | Historical automatic request / SDK and physical-chain observations; 4x used an external unlocker |
| Resource and descriptor lifetime | Object/generation-aware tracking, recycling and regression work integrated |
| Native UI | Output-size replay and strict HDR tail proof implemented; actual displayed HUD not yet verified |
| Cutscene SR | Fresh-input window experiment; missing-MV cases remain; recovered Bokeh delta held for GPU safety |
| SR Jitter and FG | Opt-in scene jitter, jitter-aware ABI and toggle policy; real regression pending |
| RenoDX / NR | Existing chain retained; exact NR-to-SR lineage unverified |
| NativeSR / performance | Experimental; independent native output and controlled performance verification pending |

### Hardware evidence (historical, not candidate certification)

Earlier 800p runs: RTX 4080, 1920x800 -> 3840x1600 HDR Performance. AutoFG 2x reported two outputs in 540/544 successful queries; 4x (game-controlled multiplier) reported four in 819/823. The latter physical-chain run measured 109.1 displayed frames/s over 28.46 seconds; PresentMon classified rows as Application, so individual generated frames were not independently identified. Different drives are not a performance benchmark. The unlocker is not required for ordinary SR, bundled, or a project-wide goal.

T4 and subsequent local work recorded SR GPU completions and Bokeh replay evidence, but not confirmed native-resolution displayed HUD or complete cutscene MV continuity. The exact source-to-installed-DLL match for the last recovered local run is unknown. The consolidated build does not enable the recovered unretired Bokeh-copy path. Read the [detailed evidence and limits](docs/FH2_INTEGRATION_STATUS.md) and [wrap-up report](reports/parallel/ALPHA3-WRAPUP.md).

## Development milestones

| Milestone | Scope |
| --- | --- |
| Original DLAA | [Upstream FH2/FH3 baseline](https://github.com/a42-git/Azimuth-DLAA) |
| SR v0.2 experiments | Actual NGX SR, HDR, input tracing |
| v0.3.0-alpha.1 | Owned-frame DLSS-G, controls, early packaging |
| v0.3.0-alpha.2 | Exact-build 800p startup, auto FG, local 2x/4x evidence |
| **v0.3.0-alpha.3** | Metadata lifetime, HDR UI tail, cutscene/NR evidence, local source recovery and consolidated packaging |
| Beta (planned) | Exact runtime stability, HDR/HUD quality, controlled performance and independent review |

Original local changes are preserved in [the recovery commit](https://github.com/Superl3/Azimuth-DLSS/commit/c31a456e901a0869d1722126beaebc5ad8b238d0). These are development milestones, not retroactively published releases.

## Compatibility

| Game | DLAA | SR | FG |
| --- | --- | --- | --- |
| FH2 | Upstream support | Experimental | Qualified experimental profiles |
| FH2 DLC | Upstream support | Not separately verified | Not verified |
| FH3 | Upstream support | Not verified | No FH2-path support |
| Forza Motorsport 5/6 | Not supported | Not supported | Not supported |

Inherited DLAA was validated upstream on Azimuth 1.0.3/1.0.4 (FH2) and 1.0.4 (FH3). Unknown geometry or unsupported input must fall back; do not force a 720p exception.

## Developer / test packages

There is no stable SR/FG release. Use an exact successful candidate CI run. The versioned player artifact is `Azimuth-DLSS-v0.3.0-alpha.3-windows-x64`; the developer artifact is `azimuth-sr-experimental-windows-x64`. Verify archive digest, BUILD-MANIFEST.json, SHA256SUMS and source commit before installation. A CI pass is not hardware certification. Preserve an existing ReShade front/child chain and back up the installation. Follow [INSTALL.md](docs/INSTALL.md).

New templates default to inherited DLAA; enable only one SR experiment. FG starts OFF. AutoFG, Native UI, CutsceneSR, SRJitter and FG resource retention are opt-in. Recovered Bokeh delta is disabled pending fence/lineage proof. NVIDIA runtime DLLs, ReShade, NR addons, unlockers and game assets are not bundled.

## Controls

| Default | Action |
| --- | --- |
| F11 | Owned SR / legacy DLAA toggle |
| F10 | Managed FG pause/resume request |
| F8 | Eligible manual debug capture |
| F7 / F9 (optional) | Configured blur comparison / FG status |

`azimuth_controls.ini` overrides legacy hotkeys. The FG toggle cannot force qualification or recover a stuck Present. See [CONFIGURATION.md](docs/CONFIGURATION.md).

## Repository layout and credits

`src/`: D3D12 integration; `bridge/`: NGX/Streamline; `release/`: package/installer; `tests/`: regressions; `docs/`, `reports/`: evidence and development history; `tools/`, `debug/`: capture and packaging. Windows CI uses pinned SDK sources.

Fork of [a42-git/Azimuth-DLAA](https://github.com/a42-git/Azimuth-DLAA), based on [FH2-FSR4](https://github.com/aranhoso/FH2-FSR4) by aranhoso / Guilherme Fernandes Medeiros. Azimuth by Almost There Games. [MIT project license](LICENSE); NVIDIA SDKs and RenderDoc have separate notices. Unofficial community mod, not affiliated with NVIDIA, Microsoft, Xbox, Playground Games, Turn 10 Studios or Almost There Games.
