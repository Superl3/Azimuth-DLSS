# Alpha.3 wrap-up: recovered local source, 2026-12-07

## Provenance

- Prior alpha.3 runtime implementation: 5ca0e6d0b7a2b0b27a63bbaa577d7e1b5694383c, Windows CI [47551477907](https://github.com/Superl3/Azimuth-DLSS/actions/runs/47551477907) PASS.
- Recovery base: 566d13dc0164307ca228214015677c4abf3b22a6.
- Exact recovered source commit: [c31a456e901a0869d1722126beaebc5ad8b238d0](https://github.com/Superl3/Azimuth-DLSS/commit/c31a456e901a0869d1722126beaebc5ad8b238d0), branch `recovery/fh2-alpha3-local-20261207`. An orphaned local worktree was found with a missing parent Git directory. All 25 changed source/test/doc files were compared against the remote base and copied into a fresh clone; source byte hashes were recorded locally. No commit authorship or Claude-session history is inferred from the worktree pathname.
- Consolidation includes the alpha.2 versioned packaging commit 0ac273ae07b15b78c5f5460389a47579f109012c and main documentation d6571678c1d0f3c0159712a9d68771ae83f4a026. No older experimental branches were blindly merged. Raw recovered source is retained independently.

## Recovered implementation

- Cutscene SR window extension, shader/producer and compute evidence, and Bokeh DOF extraction/source delta replay.
- User FG toggle qualification, optional resource retention when off, and a jitter-aware bridge ABI (legacy ABI retained).
- Opt-in viewport jitter, dynamic sampler quality controls, NR input/CPU observation trace and blend-pass diagnostics.
- Bokeh lineage and FG menu-gate regression source, including diagnostic-only evidence. This does not implement a verified reactive mask or an alternate motion producer.

## Local evidence, not exact-candidate certification

The last installed runtime log was 159,565,046 bytes (SHA-256 `088a546b88e6397f3b54905d91ab19e921486305d8f423138af5d8c32b561596`). It contains 20,218 VISIBLE FINAL_GPU_COMPLETE lines, 13 BOKEH_DELTA matches, and 12 BOKEH_ALIAS matches; the last sampled BOKEH_DELTA_RECORDED was row 1200, Resolve 19461, recording 219977, size 3840x1600. These are sampled log counts, not proof of 1200 displayed frames or independently identified generated frames. Jitter and reactive tracing were enabled. The log contains 15 no_fresh_mv matches and zero UI NATIVE_GPU_COMPLETE matches. The NR chain's last record explicitly states nrLinkVerified=0, gpuVerified=0. No complete cutscene alignment or displayed HUD evidence was found.

Installed proxy SHA-256 `035627faa6f4f925277c8b873a82c498842f839c759d664832a7bda25b9e9214` differs from the recovered worktree's remaining local proxy `dd65a5044fcafbcf7f8e37fb87da310970a86f14d6114b59c5348cf019924198`. Exact source-to-installed-binary provenance is unproven. Raw logs, DLLs, dumps, game assets and personal paths are not published. Game installation was not changed.

## Consolidation decisions

The recovered Bokeh source rotates eight extraction copies without a proven retirement contract and its lineage permits unknown compute writes. It must not be treated as a finished GPU-safe implementation. The consolidated candidate hard-holds only this delta path (including old opt-in INIs), while retaining the exact recovery source and the separate opt-in cutscene SR window. No fresh-MV gate is relaxed. The original small SR diagnostic budget is restored unless NR tracing is explicitly enabled. FG resource retention remains available, but is opt-in rather than a new default. No runtime setting is changed on the user's installed game.

## Status

| Item | Status |
| --- | --- |
| Exact source recovery and remote preservation | PASS |
| Packaging/README consolidation | implementation completed; see exact CI |
| Prior 800p/HDR/SR/automatic FG observations | historical evidence, not re-certified |
| Recovered Bokeh delta | HOLD in consolidated candidate |
| Fresh alternate cutscene MV / displayed Native UI | NOT_EXERCISED for this candidate |
| Jitter-aware FG, NR lineage, latency/retention, endurance | NOT_EXERCISED for this candidate |
| Controlled native-vs-SR performance and independent review | NOT_EXERCISED |
| Stable release | HOLD |

The branch is a versioned development checkpoint. CI success does not imply real-game success. Do not publish a stable release or merge the experimental code to main as a finished feature without independent review of the remaining gates.
