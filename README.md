# Azimuth-DLSS

**Unofficial NVIDIA DLAA, experimental DLSS Super Resolution and Frame Generation for Forza games running through [Azimuth](https://almost-there-games.itch.io/azimuth).**

> **v0.3.0-alpha.1 — release preparation.** The main branch retains the upstream-derived DLAA baseline until integration. New functionality is on the [release candidate branch](https://github.com/Superl3/Azimuth-DLSS/tree/experiment/release-prep-v0.3.0); CI is not real-game validation. There is no stable release of the new SR/FG path yet.

[Installation](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/INSTALL.md) · [Configuration and hotkeys](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/CONFIGURATION.md) · [Release gates](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/RELEASE_CHECKLIST.md) · [Development documentation](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/README.md) · [Issues](https://github.com/Superl3/Azimuth-DLSS/issues)

## Features and compatibility

Engine-aware temporal inputs, inherited DLAA, experimental lower-resolution DLSS SR and an owned-input Streamline DLSS-G path. The FH2 implementation preserves the existing native HDR post-processing route and the tested ReShade-chain workflow.

| Game | DLAA | SR | FG |
| --- | --- | --- | --- |
| Forza Horizon 2 | Upstream support | Experimental | Experimental fixed profile |
| FH2 Storm Island / Fast & Furious | Upstream support | Not separately verified | Not verified |
| Forza Horizon 3 | Upstream support | Not verified | Not supported by FH2 path |
| Forza Motorsport 5/6 | Not supported | Not supported | Not supported |

Upstream DLAA was validated on Azimuth 1.0.3/1.0.4 for FH2 and 1.0.4 for FH3. These are inherited results, not new alpha tests. The owned FH2 profile is fixed at **2592×1080 → 3840×1600, Quality, HUD Delta, NoJitter**. Prior free-roam evidence does not certify the latest build: a CPU lock-order risk caused a reported hang; the mitigation builds, but endurance, map return, natural resize and race/cutscene tests remain open.

## Install the candidate

1. Verify the original Azimuth installation launches, then close it.
2. Download **Azimuth-DLSS-v0.3.0-alpha.1-windows-x64** from a successful [candidate Windows CI run](https://github.com/Superl3/Azimuth-DLSS/actions/workflows/sr-build.yml?query=branch%3Aexperiment%2Frelease-prep-v0.3.0). Extract separately and verify manifest and hashes.
3. Use the supplied installer with explicit Direct or existing ReShade proxy mode. Do not overwrite an unknown front proxy. See [installation guide](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/INSTALL.md).
4. Supply compatible official NVIDIA runtime binaries separately and turn native AA Off. Launch normally. Experimental SR and owned-play templates are disabled by default; enable only one and restart.

The package does not contain NVIDIA runtime binaries, game assets, ReShade, NR addons or multiplier unlockers.

## Controls

| Default | Action |
| --- | --- |
| F11 | Legacy DLAA toggle (original behavior) |
| F10 | Request FG pause/resume in direct FH2 owned-play |
| F9 | Log FG request, mode and capabilities |
| F8 | Capture in eligible manual debug mode |

Change bindings in azimuth_controls.ini: F1–F24, optional Ctrl/Alt/Shift, or None. Foreground only; no key repeat. F10 never forces FG ON or recovers a stuck Present. FG resume needs fresh qualified inputs and valid SDK capabilities. SR resolution, quality, HDR and multiplier remain restart-only. No in-game overlay yet.

## Configuration

- azimuth_controls.ini — hotkeys.
- azimuth_sr.ini — standalone experimental SR.
- azimuth_owned_play.ini — fixed FH2 owned SR + FG; new template requests FG OFF.
- azimuth_debug.ini — developer-only diagnostics.

Existing INIs are preserved by the installer. See [configuration](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/CONFIGURATION.md).

## Repository layout

| Path | Purpose |
| --- | --- |
| src/ | D3D12 integration, game profiles, SR, controls |
| bridge/ | NGX/Streamline backend and frame ownership |
| release/ | Player configuration and install helper |
| docs/ | User guides and development history |
| tests/ | Host, GPU and evidence tests |
| debug/, tools/ | Capture, analyzers and packaging |

Build with pinned SDK sources through GitHub Actions. Player and developer artifacts are separate. The [development index](https://github.com/Superl3/Azimuth-DLSS/blob/experiment/release-prep-v0.3.0/docs/README.md) preserves historical evidence links.

## Credits and licenses

Fork of [a42-git/Azimuth-DLAA](https://github.com/a42-git/Azimuth-DLAA), based on [FH2-FSR4](https://github.com/aranhoso/FH2-FSR4) by aranhoso / Guilherme Fernandes Medeiros. Azimuth is by Almost There Games. The project retains the original profile architecture and credits.

Project code is MIT licensed ([LICENSE](LICENSE)). NVIDIA DLSS/NGX and Streamline are governed by their own licenses; SDK components are not relicensed. RenderDoc notices are retained. Unofficial community mod; no affiliation with NVIDIA, Microsoft, Xbox, Playground Games, Turn 10 Studios or Almost There Games.
