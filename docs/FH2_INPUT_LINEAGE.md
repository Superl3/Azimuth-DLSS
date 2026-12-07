# FH2 C ? Input lineage experiments

Both controls are startup-only, opt-in, independent of PerformanceProfile:

    [Play]
    SceneCopyLineage=0
    MotionRecordingGate=0
    MotionGapTrace=0

## SceneCopyLineage

The original Scene Color pointer test could reject an exact native copy and
could not distinguish a reused address from the same lifetime. The C path
retains lifetime IDs for original scene, PostFX, composite and the native HDR
pre-overlay t2 copy. It adds an optional bounded current-resolve proof for
a different native t0. No new GPU copies, resources, barriers, waits or
descriptor changes are introduced by the tracker.

The seed is the native scene associated with successful SR in that resolve.
For CopyResource / CopyTextureRegion, a candidate is admitted only if all
conditions hold: current direct recording, known nonpredicated bindings,
same full single-subresource R11G11B10_FLOAT texture, exact compatible
layout/extent/sample count, observed COPY_SOURCE and COPY_DEST states in
that recording, live source/destination lifetime IDs, and no unknown or
root write. Explicit full-size boxes are supported; partial, placed
footprint, other formats, UAV/simultaneous access and MSAA resolves are not.
The destination is invalidated before the native copy and revalidated only
by a successful proof; alias barriers, subsequent writes and unknown
Dispatch/Indirect/Bundle invalidate. The four-slot table fails closed.
The final t0 must be a live simple SRV with exact read state and matching
lifetime and recording. The matching SR group must have the same native
scene ID and same producer recording. Replay preflight independently
checks the proof. No alternate hash or shape-only match can authorize it.

Same-recording ordering relies on valid native D3D12 execution. This is not
a general cross-list/cross-queue write graph; enhanced/unhooked operations,
descriptor mutation after recording and actual GPU completion are not
proved by a CPU log. Existing native candidate fallback, fence/dependency
gates and HDR replay remain in place. No claim that a real race mismatch
was caused by this particular copy pattern.

Evidence: SR SCENE_COPY_PROOF (verified record), SR SCENE_COPY_ACCEPT
(candidate claim, not GPU completion), SR SCENE_COPY_GAP (first loss
snapshot; flags 1 active, 2 poisoned, 4 root unmodified, 8 same list/recording,
16 input address observed in graph, 32 input proof passed; validSlots).
Also collect POSTFX_CANDIDATE, SR LIVE_LOSS/RECOVERY and Final GPU completion.

## MotionRecordingGate

The sequence sampled before mv_lock is rechecked under the lock before SR;
a mismatch resets history and keeps native rendering. The opt-in gate
additionally matches the recorded MV list, recording, resolve and sequence,
only after a successful private replay. The known full FH2 native PS is
required, actual VS hash must be present, and live R16G16_FLOAT half-size
RTV / float depth and unsigned stencil t0/t1 bindings must match the
observed geometry. Unknown topology, predication, binding state, zero or
non-fullscreen draw arguments are rejected. No new MV producer hash is
approved. Full VS whitelist and actual t0/t1 format observations remain
needed for race alternate-PSO analysis. Strict mode may reject legitimate
cross-recording producers; default OFF until GPU evidence.

A recognized native PSO is recorded even if the variant build fails,
allowing no replay to be distinguished from no recognized native draw.
Exact role PSO identities are retained in a bounded 128-entry registry;
no eviction of those references while the proxy can replay them. This
trades bounded additional PSO memory for no stale-address role inheritance.
PostFX candidates additionally verify actual PSO private-data identity.
Unknown/non-direct list states preserve the native draw. The older
4096/16 command-list tracking table still has a collision-eviction risk;
it is not treated as proof of the first MV loss.

Evidence: SR PRODUCER_EDGE reason=mv_recording_unproven, SR MV_GATE_REJECT,
SR ROLE_PSO_CAPACITY, existing SR MV_TRACE_* windows and the new indirect
signature/DSV lifetime evidence. A rejected MV causes native fallback and
existing history reset, not zero/stale input or a fabricated FG tag.

## T test matrix

1. Existing profile, all three options OFF, NR OFF and FG OFF. Compare native
   (F11 off) and SR (F11 on), identical race/camera/settings. Record actual
   Application FPS/frame time and GPU timing separately.
2. MotionGapTrace=1 only. Reproduce race MV loss; compare adjacent windows
   around the first no_fresh_mv edge, native draw/role/PSO/RTV/DSV/t0/t1
   identity, indirect signature classes, reset/eviction and GPU evidence.
3. SceneCopyLineage=1 only with TransitionTrace=1. Reproduce first t0 mismatch.
   Record proof/accept/gap, expected/observed ID, exact PS/VS, native PostFX,
   composite, HDR t2 copy and Final GPU completion. Confirm native path
   remains if the proof is absent. Never treat CPU records as displayed FPS.
4. MotionRecordingGate=1 with MotionGapTrace=1. Compare SR coverage; if a
   legitimate producer is rejected, retain strict fallback and capture its
   full native bindings and actual queue ordering instead of relaxing.
5. Only after NR/FG-off baselines, repeat HDR/HUD Delta with Pre-SR NR and
   FG 3x and menu/race transitions. No forced MFG compatibility expansion.

Use T's matched proxy and sidecar artifacts, not a local debug DLL copied
into the installation. C does not install or run the game.
