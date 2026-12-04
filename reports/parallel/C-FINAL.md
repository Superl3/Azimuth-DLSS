# C ? MV and Scene Color input lineage

## Status and ancestry

- Base SHA: 182f2758cd368f2b855f95530321a2d80c5e5d90
- S complete push CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47394578325
- Branch: experiment/fh2-c-input-lineage
- Implementation SHA: 655ff547b492ce8683fe64afbaab714093eea0ba
- Final SHA: exact immutable commit containing this report; the matching push
  run and verified final SHA are recorded in the independent PR handoff.
- Local Windows proxy build and host regressions: PASS.
- Remote full push CI (including bridge, C++ and packaging): BLOCKED until
  exact candidate run completes. No fabricated PASS.
- Real game, GPU submission, race and menu recovery: NOT_EXERCISED (T only).
- No direct change to main or experiment/fh2-integrated, no merge of A/B/D,
  no changes to F:\\Games\\Azimuth.

## Root-cause assessment

1. At Resolve 69001 the existing evidence proves no newly recognized
   replay sequence (previous 3798, next at 69070). It does not prove
   the game omitted its velocity pass, which alternate PSO was used, or
   what an indirect/bundle actually executed. Later state-table exhaustion
   is a distinct observation, not a demonstrated cause of the first gap.
2. At Resolve 9929 the previous preoverlay t0 comparison was raw pointer
   equality; replay binding validation repeated that limitation. An exact
   native copy into a different live texture was necessarily rejected.
   A stale address could also masquerade as the same logical surface.
   The actual mismatch has not been shown to be a full copy; no new
   alternate scene or shader hash is asserted as fact.
3. Full-shader metadata could survive original PSO address reuse; the
   role table also lost new entries when its capacity was exceeded.
   Registry retention/stamping fixes those bounded identity issues but
   does not prove that either happened at Resolve 69001.
4. A sampled global MV sequence could race the private MV texture before
   acquiring mv_lock. The actual locked sequence now must agree before SR.

## Changes and integration surface

- src/hooks.c: remember_pso, consider_pso, hook_Reset, hook_ClearState,
  hook_CreateCommandList, the Draw hooks, record_mv_pass[_indexed],
  run_dlss; original role PSO retained with bounded capacity (128),
  exact native role counted even if replay variant creation fails,
  unconfirmed/non-direct recordings retained as native only, locked
  sequence and optional same-recording MV validation; native resolve
  remains intact. S's explicit compact-owned sr_trace_draw argument kept.
- src/fh2_input_lineage_policy.h: independent bounded four-slot copy proof,
  per-resolve/recording/lifetime identity, monotonic root/unknown-write
  poisoning, invalidated destination versions, strict motion stamp.
- src/sr_route.inl: azc_scene_begin/copy/input_locked, azc_pso_live,
  sr_trace_pso, sr_trace_draw/write/barriers/reset, optional DSV metadata.
  No relaxation of the original SR_ROUTE gate or S write-hazard tracking.
- src/sr_route_hooks.inl: actual CopyResource/full CopyTextureRegion
  observation; ResolveSubresource only invalidates (no MSAA equivalence),
  opaque Dispatch/Indirect/Bundle invalidate. Creation-time signature
  metadata is held on its live object. Bundle PSO uncertainty retained.
- src/fh2_motion_trace.inl: private-stamp-verified full PS/VS metadata,
  live DSV lifetime when available, indirect signature argument classes
  and bundle type in the existing bounded loss-window ring. Executed
  argument count and bundle body remain explicitly unknown.
- src/preview_capture.inl: group scene/PostFX/composite/HDR-copy IDs;
  candidate chain checks lifetime; optional same-recording verified
  full-copy alias with matching core batch; replay preflight gets exact
  candidate ID and optional original root ID; bounded copy gap telemetry.
- src/replay_bindings.inl: azrp_prepare_bindings signature adds scene_id,
  copy_root_id. Rechecks live t0, format, current proof and state under
  existing lock. Other shader and descriptor handling unchanged.
- src/hdr_contract.inl: AzHdrContract carries scene/image lifetime IDs;
  no HDR math change. HDR preoverlay copy now requires matching lifetime.
- src/owned_play_bootstrap.inl, release/azimuth_owned_play.ini: independent
  SceneCopyLineage=0 and MotionRecordingGate=0. No profile defaults changed.
- tests/test_trace_metadata.c, tests/trace_stub.h: real implementation
  with host doubles storing actual private data; stamp mismatch,
  full/partial box, predication, stale recording/state, chained copies,
  lifetime reuse, compact hazard, DSV descriptor copies and retirement.
- tests/test_fh2_input_lineage_policy.c: bounded slots, bad identities,
  wrong recording/resolve, overwrite, copy chain, poison and motion stamp.
  .github/workflows/sr-build.yml runs it with -Werror.
- docs/FH2_INPUT_LINEAGE.md and docs/FH2_RACE_MOTION_TRACE.md explain
  test matrix and telemetry, evidence boundaries, and opt-in behavior.

## Verification

| Check | Status |
|---|---|
| Common ancestry and exact S CI | PASS |
| Official Zig 0.15.2 archive SHA-256 | PASS |
| Windows DXGI proxy Zig -Werror (implementation tree) | PASS |
| C/host + actual D3DCompile shader + Python workflow commands (39) | PASS |
| Python unittest discovery (103 tests) | PASS |
| git diff --check | PASS |
| Local C++ bridge and Windows packaging (entire workflow) | NOT_EXERCISED |
| Exact final remote Windows CI | BLOCKED until matching run observed |
| Real game SR/FG/NR, HDR/HUD quality, race recovery | NOT_EXERCISED |
| Native vs SR Application FPS / Frame Time | NOT_EXERCISED |

Local proxy SHA-256: 8c0b5190b1e92ad7fd77bc00ad29e50b2b8bca39df041f557509a9d5ca3f882a.
This is a development DLL, not the final player artifact. T must use
matched CI proxy/sidecar artifacts.

## Integration contracts / risks for E

- A/B may touch hooks.c, preview_capture.inl, sr_route_hooks.inl,
  owned_play_bootstrap.inl and release/azimuth_owned_play.ini. Preserve
  C's identity and recording gates; B's fence/lifetime/submit guarantees
  remain authoritative. C adds no queue wait, synchronization relaxation,
  new copy commands or new GPU surface allocations.
- D may touch preview_capture.inl, replay_bindings.inl, hdr_contract.inl,
  release/azimuth_owned_play.ini and docs/FH2_RACE_MOTION_TRACE.md.
  Preserve IDs and t0 preflight arguments, HDR copy ID, and D's shader
  math, profile and blur overrides. Do not infer true UI alpha from IDs.
- Keep the C workflow test entry when combining CI changes. Merge S
  ancestry first. Independent PR is for E review, not authorization to merge.
- Copy recovery is opt-in, same recording only. A real valid cross-list or
  cross-queue copy may be rejected; CPU evidence cannot certify later
  GPU ordering or unhooked/enhanced operations. No proof of the actual
  9929 mechanism or complete downstream write-version history.
- Native-role retention increases the old bounded PSO capacity from 32
  to 128 and holds those original references for process lifetime.
  Memory/startup CPU cost and gameplay performance are not measured.
- Existing ListState 4096/16 collision eviction, generic PSO/root table
  exhaustion, descriptor mutation after recording, and unhooked PSO APIs
  remain risks. An unknown/non-direct state must not authorize replay.
- Strict MV gate's native RTV and t0/t1 restrictions are based on the
  known shader's types and observed 2x geometry; full VS whitelist,
  actual bound formats in the race, and cross-recording execution
  proof are still needed. Strict mode may reduce coverage and is OFF.
- Local transport intermittently returned MCP HTTP 429 and initialization
  errors. Work resumed in the isolated checkout; actual compile and
  regressions were rerun after final source edits.

## T handoff

Follow docs/FH2_INPUT_LINEAGE.md. Begin NR OFF, FG OFF, native vs SR with
all new controls OFF. Then one option per test, MotionGapTrace=1 on first
race loss, SceneCopyLineage=1 with TransitionTrace=1 on t0 mismatch,
MotionRecordingGate=1 with trace to test same-recording coverage.
Collect SR PRODUCER_EDGE, MV_TRACE windows, MV_INDIRECT_SIGNATURE,
MV_BUNDLE, SCENE_COPY_PROOF/ACCEPT/GAP, POSTFX_CANDIDATE, LIVE_LOSS/RECOVERY,
Final GPU completion, actual Present/FG and video; separate first loss
from later state exhaustion. Confirm normal native fallback without
stale or zero MV. Repeat HDR/HUD Delta, Pre-SR NR, FG 3x only after the
controlled initial baseline. No MFG unlocker requirement.
