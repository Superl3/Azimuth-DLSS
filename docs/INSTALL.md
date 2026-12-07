# Installation / restoration — 0.3.0-alpha.2 candidate

Technical preview only. Install on a known working Windows x64 Azimuth setup with compatible RTX GPU/driver; close all Azimuth instances first. Turn native AA Off. Set game resolution and HDR yourself. No game INI is changed.

## Dependencies and package

Get the candidate artifact named Azimuth-DLSS-v0.3.0-alpha.2-windows-x64 from a successful exact-commit alpha.2 CI run. Extract to a separate folder. Check exact commit.txt, BUILD-MANIFEST.json and SHA256SUMS against the Actions artifact digest. These hashes are integrity checks, not signatures.

Supply compatible official nvngx_dlss.dll beside azimuth.exe yourself. For a qualified FH2 owned profile, supply compatible authentic Streamline 2.14.1 runtime components (PCL, Reflex, DLSS-G/common and dependencies; prior DLSS-G runtime 310.9.1) under azimuth-streamline. Use matching versions from a trusted source; keep Smooth Motion OFF. ReShade, NR Render and multiplier overrides are external, optional where applicable, and not installed or modified. Capability checks remain mandatory.

## Install

PowerShell from extracted package (inspect the script and follow your normal approved script execution policy):

```powershell
.\Manage-AzimuthMod.ps1 -Action Install -GameDir 'C:\Games\Azimuth' -ProxyMode Direct
```

For an **already verified** ReShade chain with both dxgi.dll and dxgi-dlaa.dll:

```powershell
.\Manage-AzimuthMod.ps1 -Action Install -GameDir 'C:\Games\Azimuth' -ProxyMode ReShade -ReplaceExistingProjectFiles
```

Only authorize replacement of DLLs you recognize; the script cannot identify an arbitrary DLL by filename. It verifies payload hashes, saves originals under azimuth-mod-backup, refuses unknown/incomplete chain layouts and never modifies ReShade front in ReShade mode. Existing INIs are preserved. Direct is the legacy DLAA/SR path, not validated for owned FG.

Manual mapping (backup first): package dxgi.dll -> dxgi.dll (Direct) or dxgi-dlaa.dll (existing ReShade). azimuth_ngx.dll and azimuth_streamline_live.dll retain names. Copy config templates only if absent. Do not mix package revisions.

## Run and remove

Start legacy DLAA first. Enable only one experimental profile using [CONFIGURATION.md](CONFIGURATION.md), restart normally. The new owned FG template starts with FG request OFF. Exact-build 800p and AutoFG are opt-in; see CONFIGURATION.md. Prior local tests do not certify the current CI package.

```powershell
.\Manage-AzimuthMod.ps1 -Action Status -GameDir 'C:\Games\Azimuth'
.\Manage-AzimuthMod.ps1 -Action Uninstall -GameDir 'C:\Games\Azimuth'
```

Uninstall restores matching installer-managed DLLs from verified backups; edited new configs and old configs are retained. Externally changed DLLs cause refusal before restoration. Keep backup journals. Uninstall first before installing another version. Interrupted installation/restoration requires manual review of the journal, not another automatic overwrite.

## Support

Report exact commit, Azimuth/game, GPU, driver, runtime, proxy, mode, HDR/render/output and reproduction. Primary log azimuth_dlaa.log; FG azimuth-play-logs/fg-live.log. TransitionTrace=1 adds lock trace; use a bounded diagnostic. Matching PDB is in developer artifact azimuth-sr-experimental-windows-x64. Keep private dumps and proprietary runtimes out of public issues. [Release gates](RELEASE_CHECKLIST.md).
