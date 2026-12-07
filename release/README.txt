Azimuth-DLSS 0.3.0-alpha.3 - consolidated FH2 development candidate

Read INSTALL.md and CONFIGURATION.md. The default remains inherited DLAA.
SR and FG are experimental, not a stable release. No real-game validation
of this exact candidate is implied by CI.

Close Azimuth, verify BUILD-MANIFEST.json and SHA256SUMS, then run:
  .\Manage-AzimuthMod.ps1 -Action Install -GameDir 'C:\Games\Azimuth' -ProxyMode Direct
For an existing working ReShade front + child chain use:
  -ProxyMode ReShade -ReplaceExistingProjectFiles
Only authorize replacement of files you recognize as the mod.
Status and Uninstall use the same GameDir. Existing INIs are preserved.

Supply trusted compatible NVIDIA runtimes yourself. Turn native AA Off.
F11 owned SR / legacy DLAA | F10 request FG pause/resume
Optional F9 log FG status and F7 blur comparison when configured.
F8 manual diagnostic capture only. Edit azimuth_controls.ini before launch.
New SR and owned-play profiles start disabled. Do not enable both.
FG control does not force ON or recover freezes. Qualified profiles only.
Exact 800p AutoFG is opt-in; default FG remains OFF.
Prior local evidence is described in FH2_INTEGRATION_STATUS.md.
This is a development checkpoint, not a public release. CutsceneSR and SRJitter
are opt-in. CutsceneSR=1 enables the recovered Bokeh DOF delta route.
The maintainer observed working cutscene SR; local Bokeh samples match SR Final
GPU completions. Exact package hardware regression and copy retirement remain open.
See RELEASE_CHECKLIST.md before qualifying a deployment.

Primary log: azimuth_dlaa.log; FG: azimuth-play-logs\fg-live.log.
Report exact commit, hardware/runtime, config, and redacted logs.

Original Azimuth-DLAA by a42-git, based on FH2-FSR4 by aranhoso.
Azimuth by Almost There Games. MIT project code; separate SDK notices.
Unofficial; no affiliation with NVIDIA or Forza rights holders.
