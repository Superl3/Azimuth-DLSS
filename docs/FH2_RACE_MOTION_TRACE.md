# FH2 race motion gap: observation build
Base 7a0dcad, including separately preserved local state-pool/lock-trace patch.
PID 14044 Resolve 69001 no recognized MV; recover at 69070 and SDK reset tag 69078.
Later independent state collision at 23:00:12. User did not perceive recovery.
No inference about a missing engine velocity pass from the role counter alone.

MotionGapTrace=1 (owned play, default in this build). CPU-only, bounded first 8 /
last 24 events per lane for two adjacent CPU recording intervals, emit on
successful SR -> no_fresh_mv and first successful evaluation recovery, max 12
edges/process. No per-draw file IO, no new GPU commands or replay permission.
Lane 0 recognized MV, 1 matching RT or t0/t1 shapes, 2 indirect/bundle/dispatch,
3 missing state/PSO or exact hash not classified plus list eviction/reset failure,
4 other fullscreen candidates and create/reset/clear observations.
kind 1 direct draw, 2 indexed, 3 indirect (other=signature), 4 bundle (other=bundle),
5 list replacement (oldList/oldPso/epoch), 6 reset attempt, 7 ClearState,
8 create, 9 reset failure, 10 dispatch. PSO origin 1 create, 2 library load,
0 unknown. Epoch identifies observed list incarnation, not native recording.
match bits 1 RT shape, 2 t0/t1 shape, 4 t0/t1 identity, 8 RT identity.
Resource ID is tracked lifetime; 0 unknown. DSV view-map address/format/size
and handle are observational, not verified lifetime or descriptor copy lineage.
bindKind 1 create, 2 reset, 3 SetPipelineState, 4 ClearState; bindSeq and bindQpc
are CPU-side observations. Producer list/epoch/resolve and snapshot boundary
are compared; boundaryMismatch=1 invalidates exact interval association.
Atomic direct/filtered counts can straddle a boundary
with concurrent command recording. Ordinary metadata inspection capped at 512
per interval; recognized MV and matching target/viewport retain priority.
metadataLimited counts skipped detailed metadata; lane loss and filtering are
explicitly distinguished.
Hash/PSO metadata is observational and pointer-keyed. Indirect signature
contents, bundle body, UAV writes, GPU submission/order, unhooked PSO paths and
filtered draw classes remain blind spots. Binding match is not semantic proof.
If lost>0, filtered>0, metadataLimited>0 or metadata incomplete, no exhaustive absence claim.
Fresh-to-stale and recovery must be correlated to native/SDK evidence and video;
do not enable stale/zero motion, alternate PSO replay or forced FG on this basis.

Test matched HDR Quality 2592x1080 -> 3840x1600, HUD Delta, Pre-SR NR, 3x FG.
Preserve normal chain and compare normal race driving, loading, and UI separately.
Collect SR MV_TRACE_EDGE/WINDOW/LANE/EVENT/RESOURCES, SR PRODUCER_EDGE, SR Final
GPU complete, FG reset tags/Present results, PresentMon and actual display.
Check state pool collision separately, including full live pool fail-closed.
No runtime root-cause claim before this trace is exercised.
