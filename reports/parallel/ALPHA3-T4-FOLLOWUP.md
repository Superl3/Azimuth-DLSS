# Alpha.3 T4 follow-up — HDR Native UI tail and motion discovery

## Provenance
- T4 evidence / base HEAD: 36fbde16757a2a125375715d59612c648d12e752
- Runtime implementation: 5ca0e6d0b7a2b0b27a63bbaa577d7e1b5694383c
- Branch: experiment/fh2-alpha3-cutscene-ui; draft PR #28.
- Windows CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47551477907 — PASS.
- Player artifact 15945004625, archive SHA-256 abb046ad5ec9e4c483b7f3c0aa4d8b042a95fa2970b06820bca4cd265ea9e191.
- Developer artifact 15945004621, archive SHA-256 3f6ae285499bcb995e4793aa31911a6d69209fc1722a96ab3390e1b7502d181a.
- Above digests are GitHub-reported; these new archives were not downloaded or installed in the game. The player filename retains alpha.1 packaging metadata, not the runtime revision.
- T4 attachment manifest: 12 entries verified. Local source log size 31,008,727 bytes, SHA-256 bc073b9710bad3da25c69ccda2f6fcd84dba07450854e68950af35d65ad4b123.

## Evidence and decisions
T4 reports 3,281 SR Final GPU-completion log lines; this is not independent display verification. Resolve 3978 / recording 37558 reports sealed suffix, one replayed draw, ten total recorded draws, three restarts, then final_not_adjacent. All 51 sampled NATIVE_FINAL rows applied=0; 33 have replayedDraws>0. No T4 UI GPU completion. Neither the exact intervening operation nor a particular HUD element is established.

Motion fresh-to-stale/recovery: 3627–3879, 3.7147582 s; 7935–13524, 80.7656137 s. QPC/scene synchronized footage and GPU captures are absent. Lane 5 had no candidate in the observed samples; coverage/filtering/loss do not establish the absence of an alternate producer.

## Implemented
- Native UI: retain existing strict adjacency and SDR proof. Add a separate bounded HDR full-output-clear proof. The composite source must transition to pixel-readable state; one validated full output clear and exact following final draw must refer to the same live output generation, recording and matching independently inspected final input/target. Output transition ordering is represented explicitly. Unknown work/barriers or identity failures fall back to existing full Delta. No generic increase in allowed serial gap. The new proof is a hypothesis-driven safe admissible case, not a finding that T4's observed gap used this sequence.
- Bounded UI tail/work-event evidence records counters, resources, operation kinds, first failed condition, and actual final outcome. No assertion of display from replay recording.
- Motion discovery: diagnostic texture UAV metadata is separate from SRV admission and follows descriptor overwrite/copy/heap retirement; compute dispatch XYZ and CS hash, root table/heap generation and resource lifetime, indirect argument/count identities when tracked, and bundle recording epoch are retained. Candidate shape/format or binding alone does not prove motion data or execution. Six scheduled samples per episode, at most twelve per process; scans bounded per sample.
- MotionGapCapture=1 can request one frame through an already loaded PIX capturer when an existing FH2_MOTION_PIX_CAPTURE_DIR is provided; existing RenderDoc path retained. No tool injection by the mod. Record capture request separately from actual capture file/contents. No alternate producer is admitted without data and same-frame proof; stale MV and synthetic zero MV remain prohibited.

## Validation
- PASS: local original Zig DXGI build; C/C++/Python host regression suite; new HDR proof positive/negative cases; descriptor diagnostic lifetime and motion policy regressions. Final source build passed.
- PASS: exact runtime SHA Windows CI 47551477907 (including CI GPU-independent/WARP tests per workflow).
- PIX real launch attempt: local PIX 2611.19, pixtool launch of original T4 installation. CLI accepted launch; game PID 18664 exited before usable gameplay/capture, during startup. No capture file; cause unproven. Logs and freeze trace retained locally under build/T4-PIX-probe.
- Normal launch probe: candidate local DXGI SHA-256 5050906e95d50b53b1996e3dc93e60215f001665a797b219183aa43369cc8c2a. Only child proxy temporarily changed, existing T4 NGX/Streamline/ReShade/RenoDX/config retained. PID 35500 ran about 105 seconds; responsive window, no resolve recorded, zero SR/UI GPU completions, no qualified image comparison. Graceful exit return code 0. Journal restoration true (all 11 recorded hashes restored). Evidence: build/T4-UI-probe-20261206-030505/journal.json and saved logs. This was a local build, not the CI artifact.
- No game capture, motion contents, native UI application, HUD pixel comparison, or FG 2x/4x runtime regression established for the new revision.

## Status and integration
| Item | Status |
|---|---|
| HDR proof implementation / regression | PASS |
| Actual T4 final_not_adjacent resolution | NOT_EXERCISED |
| Compute/UAV/indirect discovery implementation | PASS (source/CI) |
| Verified alternate MV producer and selection | NOT_EXERCISED / unresolved |
| PIX capture attempt | FAIL (no usable capture; startup exit) |
| Normal startup/clean exit and installation restoration | PASS |
| Game SR Final / Native UI GPU completion / displayed image | NOT_EXERCISED |
| HDR / NR / FG 2x/4x actual regression | NOT_EXERCISED |

No changes to main or the shared integration branch. The existing runtime input and fallback contracts remain required. Next real test should install the exact CI artifact after verifying its manifest, enter a known HUD-bearing scene, and collect actual NATIVE_TAIL / NATIVE_WORK_EVENT plus NATIVE_FINAL / NATIVE_GPU_COMPLETE and matching original-size pixels. For motion, obtain short, actual synchronized GPU captures or bounded in-engine evidence of shader output contents and same-frame Color/Depth/MV lineage. If PIX startup remains incompatible, do not remove the existing production addons or accept an unproven producer. Treat current work as PARTIAL, not completed cutscene SR or native HUD rendering.
