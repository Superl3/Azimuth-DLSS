# S — Common development baseline

## Status and base
- Original base: `a816957040563da92530e31bcd4c9194faa079d5`
- Original failed CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47379015615
- Candidate branch: `experiment/fh2-s-common`
- Common SHA: the exact immutable candidate commit containing this report, **only after its complete push CI succeeds**. Before that, A/B/C/D remain BLOCKED.
- Do not use the current integration branch HEAD as the common base; it retains the failed original commit until coordinated integration.
- Final verified SHA and matching CI run will be recorded in the PR handoff.

## Root cause and fix
The compact consumer-discovery early return in sr_trace_draw referenced proxy-owned
symbols azperf_compact_log and dlss_owned_runtime_supported from the independent
metadata test translation unit. It also skipped the existing required RTV write
hazard observation. The separate log-budget early return had the same ordering issue.
- src/hooks.c: azperf_compact_owned evaluates actual production runtime state.
  Both DrawInstanced and DrawIndexedInstanced pass the explicit compact_owned
  policy to sr_trace_draw.
- src/sr_route.inl: sr_trace_draw observes pending-scene writes before optional
  consumer discovery. A known disjoint target preserves unmodified; matching,
  unknown or ambiguous targets invalidate it. The dirty bit remains monotonic until
  the next resolve. Compact non-route mode and zero log budget still skip the
  generic SRV scan. AZSR_ROUTE's actual routing gate is not disabled by compact
  mode or budget exhaustion. No synthetic success shim was added.
- tests/test_trace_metadata.c: exercises the actual implementation with both
  compact and regular policy inputs, known/disjoint, same-scene, unknown,
  multi-RTV, exhausted budget, dirty persistence and route gate checks. Existing
  metadata lifetime and collision regressions remain intact.

## Verification
| Check | Status |
|---|---|
| Original compile regression reproduced by original CI | FAIL (original base) |
| Windows Zig proxy build, -Werror | PASS |
| All host C tests in sr-build.yml | PASS |
| Actual Windows D3DCompile/disassembly shader fixtures | PASS |
| Workflow Python test commands | PASS |
| Python discovery (103 tests) | PASS |
| Full Windows CI including C++/bridge, packaging | BLOCKED until matching run completes |
| Game installation and real GPU/race validation | NOT_EXERCISED |

## Integration contract
This is the S baseline only. No changes to resource pool, fences, descriptors,
Direct SR Output, Native Final or PostFX replacement, Swapchain mode, FG
runtime, shaders, motion producer recognition or the profiles/overrides.
The seventh parameter of sr_trace_draw is the explicit compact-owned policy
and must be preserved by changes in either Draw hook. The existing
azt_pending.unmodified observation is not a proof of complete GPU write
lineage or a replacement for the owned preview's own routing gates.

A/B/C/D must branch from the identical final, CI-passing S SHA, not from
each other's branches. Preserve existing preflight reports; do not repeat
investigation unnecessarily. E must incorporate S ancestry before the
parallel changes. No direct edits to main or experiment/fh2-integrated,
no forced pushes, no branch deletion.

- A: independent NativeSR/ManagedFG startup paths.
- B: keep B-01 Queue Wait failure/CPU wait and B-02 never-submitted Reset
  distinct from actual GPU-in-flight failures. Diagnose last outstanding call.
- C: retain exact resource lifetime, recording and motion freshness; use
  copy/write provenance, not pointer/extent equivalence. The S change
  restores only the existing draw-side hazard observation.
- D: preserve real input semantics; do not claim true alpha from two
  composited images. Profile 2 fallback and precompute costs require validation.

## Open risks and T test request
Race/menu freeze, alternate MV producer and Scene Color lineage, visual parity,
and native-vs-SR performance remain NOT_EXERCISED by S. C++/packaging CI is the
remaining baseline gate. No changes to F:\Games\Azimuth. T should validate the
integrated A-D candidate, first with NR and FG OFF, then with NR and FG 3x.
