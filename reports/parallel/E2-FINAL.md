# E2 - Runtime correctness and output-lineage handoff

## Identity and release gate

- Base: c2659abd06d32b7bb121f33578a5d4e8061cc43d (E PR #19).
- Base CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47424572315 (PASS).
- Evidence: 78364868c4fe9bdff07ea262a517ebefa64039bd (T1/T1-R PR #20).
- Branch: experiment/fh2-e2-runtime-correctness; base branch experiment/fh2-e-integration.
- Final SHA: exact report-containing commit/PR head; matching push CI and artifact
  provenance recorded in PR. The report cannot contain its own commit hash.
- Worktree: D:/FH2-E2-runtime-correctness; no product changes in E, evidence,
  main, integrated, or game installation.

## Independent evidence

Read local T1-R original R04-direct and R07-direct logs, correlating resolve,
producer/consumer recordings, list and actual PREVIEW SUBMITTED queue IDs.
R04: 5,921 unique preoverlay producer rejects; 5,921/5,921 exact producer-
consumer queue matches. Producer state=SUBMITTED,current=0, completed=0,
ready=0, gpuDeferred=0, sameList=1, waitAttempted=0. Zero FINAL_GPU_COMPLETE.
This establishes the E policy's over-conservative incomplete-producer rejection
in these samples, not the older race freeze root cause or the absence of
potential cross-queue execution on a different run.

R07: 6,266 final candidate observations, zero FINAL_GPU_COMPLETE.
Qualified output generation 4 has lifetime IDs 116/118/119; the first 32
recognized Final targets were IDs 113 and 115 (16 each). No VISIBLE EDGE
rows in that log. Physical output is qualified, but Final is not a physical
backbuffer. Direct-copy or draw/compute consumer lineage after Final is
not established. Never use equality of dimensions, format, address alone,
or previous-frame observations as current indirect routing proof.

## Implemented

- preview_batch_policy.h / preview_capture.inl: independent default-off
  ProducerQueueOrder option. A retired live-group producer can be admitted
  if a different recording of the same command list is consuming the
  immutable private SR snapshot and actual producer queue identity is pinned.
  Successful Close, returned Execute, successful private Signal and a live
  device observation are necessary; missing proof quarantines a batch in
  this experimental path. Same recording rules and old conservative
  defaults remain. The consumer records exact producer fence generation,
  producer recording and, for this option only, retained queue identity.
  At actual submission verify group and dependency identity. A completed
  producer needs no wait; distinct Execute calls on the identical retained
  queue are ordered; a different queue requires the real private Wait.
  Queue refs released with group retirement, only after all relevant
  recordings have been retired and fences completed or abandoned.
  Legacy explicit ProducerGPUWait does not gain the same-queue bypass.
- hooks.c: opt-in successful Close observation. Aggregate final-stage
  and producer-order telemetry independent of sampled detailed messages.
  No unconditional CPU waits, stale inputs, native Resolve removal,
  destructive substitution or settings changes.
- native_output_trace.inl / native_output_trace_policy.h / debug_trace.inl /
  sr_route_hooks.inl / visible_trace.inl / present_trace.inl:
  NativeOutputTrace=1 is a bounded CPU-only diagnostic, separate from SR
  admission. Log exact lifetime/generation/recording, actual copy parameters,
  known Final, bound SRV/draw candidates, observed destructive writes,
  unknown-access gaps, transition barriers, original Execute begin/return
  and current physical buffer identity with correlated Present result.
  Caps: 16 resolves, 384 events, 32 ordinary Presents, 5s, whichever limits
  the window; capped input/submit observations. Latest observed write
  supersedes prior candidate; multiple bound SRVs in one draw are grouped.
  Recording order is not cross-list execution proof. No GPU commands,
  retained swapchain/backbuffer/queue references, or new authorization
  for indirect Final. NativeSR remains blocked on the T1-R indirect path.
- Bootstrap / release INI / configuration docs: both flags startup-only
  default 0, no profile or hotkey changes. Existing performance optimizations,
  input freshness, SceneCopyLineage, MotionRecordingGate, quality options,
  and FG/NR contracts retained.

## Verification

| Check | Status |
|---|---|
| E exact base and full CI | PASS |
| T1-R raw log correlations | PASS |
| Windows Zig 0.15.2 proxy, -Werror | PASS |
| Existing local host policy, metadata, actual D3DCompile/disassembly fixtures | PASS |
| Python unittest discovery 118 tests | PASS |
| PowerShell capture/transition marker/player installer fixtures in temporary directories | PASS |
| New policy tests: generation, queue/Close, failure, removal, retirement | PASS |
| New WARP queue fixture: same reused list, distinct allocators/recordings, gated unfinished producer, actual 256-byte readback; same-queue no dependency Wait and cross-queue Wait | PASS |
| Bounded Native output policy: lifetimes, generation, exact recordings, overwrite, repeated submit, capacity | PASS |
| Remote full Windows C/C++/NGX/Streamline/package workflow | BLOCKED until exact matching push CI is confirmed in PR |
| ManagedFG actual SR Final GPU completion/display | NOT_EXERCISED |
| NativeSR indirect Final-to-backbuffer routing | BLOCKED (missing actual current-frame consumer proof) |
| Live race/menu/MV/scene recovery, HDR/HUD/blur, NR and FG 3x | NOT_EXERCISED |
| Controlled native vs real SR application FPS and frame time | NOT_EXERCISED |

Local development proxy SHA-256: 1f443eb8a1062705d015e988913707a0928e1047927b61f7419d137cf89b091c.
Local build is not a distributable artifact. Use exact CI package for T2.

## Safety and outstanding decisions

D3D12 ExecuteCommandLists returns void. A successful Close, private Signal
and observed live device do not prove every native driver validation or
future device state. Same queue admission is opt-in until T2 and independent
audit. Queue Wait failure after consumer recording uses B's bounded
recovery; if completion cannot be proved on a live device, fail-stop
rather than submit unsafe work. Invalid dependency identity also fail-stops.
There is no general safe native rollback after recording, nor a general
solution for ambiguous/repeated consumer submissions. Quarantined groups
may exhaust bounded slots; restart and collect evidence, do not relax gates.
A driver call that never returns is not bounded by the software deadline.

Native diagnostic is evidence only. Partial copies, predication, bound
but unused SRVs, shader access, indirect/bundle/dispatch, enhanced or
unhooked operations, cross-list submission order and later writes must be
reviewed separately. Bounded windows may miss the true consumer. CPU
observation does not prove pixels or GPU completion. Real indirect routing
requires capture-confirmed current-frame lifetime/state/consumer proof
and independent design review before enabling it.

E2 does not claim the earlier 16-slot retired MV generation cap is a
completed retirement solution. No safe exact last-use proof was added.
Do not increase the cap or accept stale MV simply to keep SR active.
No new guessed producer PSO or Scene Color matching was introduced.
No new visual shader, NR or FG feature is justified until basic SR works.
No native-to-SR performance improvement or real freeze fix is claimed.

Initial local MCP 429/initialization errors recovered through alternate
authorized Desktop Commander transport. No evidence files, proprietary
shaders, captures or private logs are committed.

See reports/testing/T2-HANDOFF.md. Independent GPT-6 Pro review follows
actual T2 evidence, not a claimed successful deployment.
