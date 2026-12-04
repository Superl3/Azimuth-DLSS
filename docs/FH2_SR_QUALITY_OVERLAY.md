# FH2 SR quality and overlay continuity

Base 8d55aff13960a85094f5094f5fe22ef1be571d8b. Local smoke test passed SR/FG hotkeys. Runtime multiplier changes were accepted by the API but actual reports stayed at 3 presents; dynamic MFG is not a development priority. F9 is disabled by default; explicitly configured legacy mappings remain available. Startup multiplier is unchanged.

## Evidence
Live owned HDR session on RTX 4080, 2592x1080 -> 3840x1600, HUD Delta, no jitter, default SR preset hint. Resolves 9966 and 11669 had SR LIVE_LOSS reason=no_group and FG transition final routed=0/packet=0, followed by FG OFF owned_fg_native_final_gap. Recovery was recorded at 10693; another history gap followed. A later legacy fallback message reported no fresh MV pass. No SR STATE INSERT_FAIL was seen in the inspected session. The visible overlay type and its exact causal boundary were not captured; no inference that all overlays stop velocity or that no_group always means missing motion.

## Scope of this change
- At an owned-session Resolve with no new MV sequence, retain native output, reset SR history and return without the legacy zero-MV clear, barriers or rejected NGX attempt. This does not manufacture an MV or resume FG without valid inputs.
- Bounded SR PRODUCER_EDGE logs classify scene binding/view/format rejection, explicit user transition, user off, input missing, no fresh MV, NGX evaluation rejection/failure and recovery. Report next expected Resolve, recording, trace generation, QPC, matched MV draw and replay-attempt counts; compare with SR LIVE_LOSS and FG transition evidence. Counts are diagnostic only, not frame ownership proof.
- Normal launcher [Quality] SRPreset and SRLodBias expose existing guarded options; default/off preserves visual baseline. Try SRLodBias=-0.5 first, and separately a supported preset hint. Restart between A/B runs; sampler creation persists during runtime SR toggles. Verify actual LOD SAMPLER counters before attributing image improvement. More negative bias may shimmer.
- No new GPU waits, resize, stale packets, unconditional menu-gate bypass or invented motion. Existing Chain Lock, HDR, HUD Delta, ReShade/NR and F10/F11 remain.

## Next live experiments
1. Stable driving vs small known UI pop-up vs full map/pause. Capture precise event QPC and native motion draw/attempt/sequence progression, SR Final GPU completion and FG tag/output. Compare with ReShade overlay independently. If native scene/motion remain valid, investigate the exact final/transfer qualification failing rather than treating all UI as menus. If native motion is absent, identify an alternative *current-frame* verified velocity/camera source; never reuse previous input. Full pauses remain FG off.
2. Compare baseline, LOD -0.5 and a preset hint independently on identical driving/camera, foliage/fences/road detail, and UI text. Distinguish spatial texture detail from temporal shimmer/ghosting. Disable NR only for a separately labelled isolation run, restore normal settings afterward.
3. Temporal jitter is a larger quality issue. Current FG azslCore rejects nonzero jitter and camera constants specify jitterOffset=0 and motionVectorsJittered=false. Do not just enable viewport jitter. Validate projection, motion convention and per-frame jitter association with both NGX and FG before an opt-in combined path. Validate HUDless/UI recomposition independently; current delta alpha is a lower bound, not recovered actual UI opacity.

No live fix for the user's particular overlay has yet been proven. These changes support a controlled diagnosis and avoid unnecessary work on the observed no-motion branch.
