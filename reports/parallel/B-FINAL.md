# B ? Freeze & resource lifetime handoff

## Identity / state
- Base (verified S): 182f2758cd368f2b855f95530321a2d80c5e5d90
- Base CI: https://github.com/Superl3/Azimuth-DLSS/actions/runs/47394578325 (PASS).
- Implementation SHA: a529506c0b60d1afe1cfb5c43a8266a246ddda87
- Candidate: experiment/fh2-b-freeze-lifetime. The final report-containing
  commit is the implementation SHA plus this report; its immutable Final SHA
  and matching push-CI run are recorded in the independent PR handoff.
  A report cannot contain the hash of the commit that contains itself.
- Do not take this as proof of real GPU/game stability. No game file, other
  development branch, main or integration branch was changed.

## Root cause assessment
The prior freeze evidence remains: GPU-completed Final 9928, Scene/PostFX
mismatch at 9929, 523 further successful Present callbacks over about
5.33 s, last Resolve 10453 / successful Present 25071, RSYNC / Independent
Flip changes and F11 request received but not applied. The first input loss
is not the same event as the later freeze. No thread dump or exact outstanding
native call was established. Actual freeze cause: NOT_EXERCISED.

Confirmed source defects, not an assertion that these caused that incident:
- B-01: preview_execute formerly held azpv_lock across Queue Wait, Execute
  and Signal. Failed queue Wait could enter synchronous
  SetEventOnCompletion(NULL) or unbounded Sleep polling under that lock.
- B-02: a successfully reset, never-submitted recording became PV_FAILED.
  Live retirement only accepted PV_SUBMITTED with reset + complete fence;
  this permanently occupied live groups even when no GPU reference existed.
- B-03: hook_Reset cleared ListState and pending SR route before knowing
  Reset succeeded; failed Reset is not a new recording.
- B-04: bridge execute unlocked metadata for native Execute then wrote
  submitted to Record pointers which could now represent a new Reset.
  Repeated native submissions could overwrite a prior fence with a later
  fence on another queue. A completed later queue is not a completion proof
  for the first queue. Old-generation recorded stages could be treated as
  never submitted after actually executing.
- B-05: abandoned bridge Final discarded hud but not owned_color state.
  A never-executed initial COPY_DEST -> shader-resource transition must
  not be assumed at the next allocation. Proxy-private HUDless clone input
  did not have an independent native-stage reference.
- B-06: eight Resolve/Present ticks are not proof that an old MV texture
  is no longer in use. Owned FH2 no longer releases those generations on
  elapsed frame counts. The existing 16-slot cap is a conservative fallback,
  not full producer retirement; see risks.

## Implemented changes and ownership
| File / function | Behavior |
|---|---|
| src/preview_batch_policy.h | PV_SUBMITTING reservation; PV_ABANDONED distinct from PV_FAILED; exact fence generation and completion; explicit queue-Wait recovery classification |
| src/preview_capture.inl: preview_execute, preview_submit_dependency, preview_reset | reserve under azpv_lock; forward external Wait/Execute/Signal outside it; publish actual signal outcome under lock; repeat/ambiguous signal failure pins resources; device removal is not completion; no infinite NULL-event wait |
| src/preview_capture.inl: preview_reap_live, preview_poll, preview_timing_retire | every recording must be abandoned or retired + exact completed fence; release resources of mixed/discarded groups instead of pooling assumed resource states; do not map abandoned timing readbacks; no false Final_GPU_COMPLETE on discarded group |
| src/preview_capture.inl: preview_init, preview_batch, hooks_preview_acquire_output, preview_sr_snapshot | independent fence, snapshot, HDR heap, direct-output reuse switches; monotonic private fence values, no sentinel overflow; existing defaults preserved |
| src/hooks.c: hook_Reset, hook_Close, hook_D3D12CreateDevice, hook_CreateSwapChainForHwnd, count_frame | successful Reset is sole recording reset; optional Close / create / Resolve trace; bounded old-MV retention for owned runtime only |
| bridge/streamline_live.cpp: execute, begin_stage_submit, retire, packet_stages_safe, reset_metadata, add, azsl_final_impl | publish exact IDs before native forward; no post-forward Record* writes; preserve stale-generation submitted stage until fence; repeat/unknown/overflow quarantine; discard abandoned owned_color and hud states; hold private HUDless clone source until actual native stages retire |
| src/freeze_trace.inl + freeze_trace_api.h | independent 811072-byte AZFREEZ1 memory-mapped recorder, 256 active + 8192 history, no blocking trace locks or per-Draw synchronous I/O, dropped/unstable rows visible |
| src/debug_trace.inl, src/present_trace.inl, src/streamline_live.inl, bridge/streamline_transfer_probe.inl | wrapper/native boundary calls; actual Present/Present1, before/after, resize, colorspace, fullscreen/target, Execute, Signal, Wait, Reset, Close, retirement and private CPU fence recovery; optional azslSetBoundaryTrace ABI |
| src/owned_play_bootstrap.inl, release/azimuth_owned_play.ini | independent opt-in FreezeTrace and lifetime switches, original profiles unchanged |
| tools/read_freeze_trace.py | external live reader, stable row snapshots, outstanding and recent events, QPC/TID/object/list/fence/expected value/recording/resolve |
| tests + .github/workflows/sr-build.yml | actual Windows threaded recorder, reader fixture, real WARP bridge implementation test, expanded preview lifetime policy |

## Native Final / pool audit
- Direct output only returns to the direct cache after every group batch
  is completed and retired and the UAV was published as a PSR snapshot.
  An abandoned or unpublished UAV is not cached. Normal non-direct snapshots
  have immutable group ownership; aborted group recorded transitions are not
  treated as actual resource states.
- PostFX surface/RTV/SRV, HDR layers, merged, HUD overlay and RTV cache
  retain the existing routed-only condition plus the all-batches-complete
  criterion. The private HDR heap has no resource state; a group cannot
  reuse it until all recording refs are discarded/complete. With HDRHeapReuse=0
  it is per-frame owned and released with the group.
- FG HUDless is not a general visible cache surface. Bridge holds the
  proxy-private source until native-stage completion, not just until a
  wrapper Execute returns. SDK-owned packet clone continues to use existing
  consumption fences. No permanent swapchain/backbuffer COM ref added.
- Native Final/PostFX replacement gates, shaders, root-binding semantics,
  predication/viewport/scissor/recording checks and native fallback are
  unchanged. Visible/HDR preflight can record private work before a later
  failed check; those batches still need retirement. Final native target
  writes occur only after final binding preflight. Original Draw is retained
  on failure. No native scene-producing Resolve removal.
- Existing non-direct shared NGX out_tex size-change retention and legacy
  DLAA retirement were not redesigned. Exact safety for every game-owned
  resource and wrapper/native queue relationship is NOT_EXERCISED.

## Exceptional Queue Wait behavior
Existing ProducerGPUWait=1 remains the default to preserve the established
path. If the consumer has already recorded the deferred SR read, a failed
Queue Wait cannot safely be undone. Outside azpv_lock, try exact producer
completion for up to 2 seconds of polling, provided driver queries return.
On live device without a proven completion, mark fatal boundary and
RaiseFailFastException/TerminateProcess instead of unsafe execution or
unbounded polling. This is a deliberate B design decision, not an actual
freeze fix or a user-requested normal exit behavior. A driver call that
itself never returns is not bounded by this software deadline. Device
removal is logged separately and is not a normal completion. To avoid
recording the deferred path entirely use ProducerGPUWait=0; native fallback
on unavailable producer remains required. No extra GPU wait on normal
successful submission. Existing explicit ProducerWaitMs<=12 alpha wait
remains optional, separately traced, not enabled by owned default.

## Verification
| Check | Result |
|---|---|
| Exact base and S push CI | PASS |
| Windows x64 Zig 0.15.2 proxy, -Werror | PASS |
| CI-equivalent local host C / Python / actual Windows D3DCompile tests (27 commands running tests) | PASS |
| Python unittest discovery (106 tests) | PASS |
| MSVC x64 Visual Studio 18.8.1 Streamline 2.14.1 pinned 2122257e0fce486f91b385aa63b9a09b0a34b363 sidecar DLL | PASS |
| test_preview_batch_policy: submitting/reset/repeat/signal/device removal/discard/fence overflow and recovery policy | PASS |
| test_freeze_trace: actual file mapping, 4 Windows threads / 100000 calls, ring wrap, preserved outstanding call and saturated active table | PASS |
| test_freeze_trace_reader: layout/IDs, malformed/duplicate/partial entries, enum ABI; actual test mapping parsed | PASS |
| test_streamline_lifetime_warp: actual Stage/Packet/retire functions using WARP device, queues, fences and textures; stale generation, zero/old expected fence, repeat, abandoned final, quarantine, source-release proof | PASS |
| Full remote Windows push CI incl pinned NGX/C++/packaging | BLOCKED until matching candidate run completes; result and URL in PR handoff |
| Actual driver fault injection, freeze reproduction, race/menu/cutscene, application FPS/frametime, NR/FG stability | NOT_EXERCISED |

Local MCP transient errors (429 / not initialized) recovered; local test
and build outcomes above were verified after reconnect. No claim that
Windows WARP is actual RTX 4080 runtime validation. No unverified artifact
is to be installed.

## Trace and T handoff
Set [Play] FreezeTrace=1 in a T-controlled candidate install. With the
existing managed-chain path, the recorder works regardless of compact
text log sampling. Output: azimuth_freeze_<PID>_<tick>.bin next to executable.
It is a live mapping, not a guaranteed durable post-crash log. Read it from
a different process WHILE frozen (do not rely on the hotkey thread or close
the game first):
    python tools/read_freeze_trace.py "<actual bin path>" --recent 150 --repeat 3 --interval 1
Take a full process dump with all thread stacks before restarting, record
PID, QPC time, dxgi.dll/sidecar source build manifest, azimuth_dlaa.log,
Streamline logs, PresentMon/ETW, DRED if already enabled. Preserve the
binary and snapshots. Compare outstanding call ids across snapshots.
An outstanding call is evidence of an unreturned boundary, not alone a
deadlock. Capture fatal boundary and WER dump if fail-fast occurs.
Only trace CPU fence events/waits owned by this implementation. Arbitrary
game OS waits/fence calls outside the hooked paths remain a dump question.
Native SR trial's existing no-Present-hook policy is preserved; A owns its
new startup path. Hook eligibility/alternate wrappers may limit coverage.
No trace file at all with FreezeTrace=0. No COM deref by reader.

Controlled test order on RTX 4080 / HDR 3840x1600 / quality 2592x1080 / HUD Delta:
1. T compares candidate against S and native full resolution: NR OFF, FG OFF,
   identical conditions, free drive then repeat race-entry/menu/cutscene
   and overlay transitions. For stability use FreezeTrace=1; for actual
   application FPS/frametime comparison use FreezeTrace=0. Distinguish
   application/rendered frames and physical displayed frames.
2. If freeze reproduces, compare the same route first with ProducerGPUWait=0.
   Only change one independent override at a time (use explicit values to
   avoid FenceReuse inheriting ResourcePool): FenceReuse=0, ResourcePool=0
   with FenceReuse=1, SnapshotReuse=0, HDRHeapReuse=0,
   DirectOutputReuse=0, DirectSROutput=0, ReplaceNativeFinal=0,
   ReplaceNativePostFX=0, HUDPrecompute=0. For full private pool-off control,
   set ResourcePool, FenceReuse, SnapshotReuse, HDRHeapReuse and
   DirectOutputReuse to 0. These switches do not all disable the underlying
   rendering feature. Do not compare against unrelated game sessions.
3. A's separate native SR startup vs managed FG chain will be E's integrated
   isolation; do not merge A into B or imply SR/Streamline separation here.
4. After basic stability, enable Pre-SR NR and FG 3x separately and together,
   including hotkeys F7/F10/F11 and overlay transition, long run. Require
   no resource release-before-retirement, device removal or stale input
   acceptance; monitor ring busy, failed batches, memory and fence counts.

## Integration / conflict contracts
- A: may edit src/owned_play_bootstrap.inl, src/streamline_live.inl,
  src/present_trace.inl, src/hooks.c and bridge/streamline_live.cpp.
  Preserve optional trace initialization after bootstrap and optional
  callback registration before native hooks. Keep current native SR no
  Present takeover unless independently verified. Expose equivalent trace
  / pool switches in new startup modes. Do not replace real native resource
  or fence identities with wrapper identities.
- C: src/hooks.c Reset is successful-only; preserve S's explicit
  compact_owned parameter and scene write-hazard tracking. src/preview_capture.inl
  batch state/recording semantics are part of the input freshness contract.
  SUBMITTING/FAILED/ABANDONED are never valid producer-ready.
  C must not bypass exact recording/fence checks. Retired MV 16-slot cap
  needs a genuine producer/consumer completion contract, not frame counts.
- D: src/preview_capture.inl retains native replacement decisions; preserve
  new retirement and HDR heap override. No shader/merge changes in B;
  src/visible_sr.inl and src/hdr_replay.inl not rewritten.
- E: merge shared source hunks semantically, add all CI test commands,
  preserve optional sidecar ABI. Review exceptional fail-fast decision
  explicitly before release. No main/integration writes by B.

## Remaining limitations / release risks
- Actual freeze root cause not established. Existing bridge submit_lock and
  queue_submit_lock serialize native execution; SDK operations under
  metadata lock remain. Native trace distinguishes those waits from native
  driver calls; removing serialization without ordering proof is unsafe.
- Driver GetCompletedValue / Signal / SDK can still stall; the new polling
  timeout is not a driver timeout. No new per-draw log or GPU sync on
  normal path. Trace cost is opt-in and its performance overhead is unmeasured.
- Failed/repeated/ambiguous batches/packets quarantine bounded slots rather
  than pretend a later fence covers earlier queues; if repeated legitimate
  submits are frequent, capacity may be exhausted and native fallback/FG
  unavailable. Quarantine is not general recovery.
- Old owned MV allocations are retained up to existing 16 slots; repeated
  resolution changes may stop allocating new sizes. Exact safe producer
  retirement remains work for C/E. Private HUDless source ref can increase
  transient memory; released when all native stages are proven retired,
  except quarantine. Legacy non-owned path still has its original
  frame-count retirement. No assertion of whole-engine lifetime correctness.
- Existing profiles/defaults preserved except corrected safety and rare
  failed-Wait fail-fast behavior. Validate all quality/performance tradeoffs
  on real hardware. B status is source/build/test completion, not project
  or game stability completion.
