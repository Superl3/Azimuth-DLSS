# Native-resolution UI suffix experiment
- Base SHA: 18f640b25b7a2d7303ac2f4114899175bb912006 (PR #22)
- Final SHA: the commit containing this report; see exact-head CI manifest.
- Branch: experiment/fh2-native-ui-replay. Independent worktree, no integration merge.
- Status: implementation and local tests PASS; FH2 RTX runtime NOT_EXERCISED.

## Evidence and actual change
The preserved 720p run has 29 HUD PSO creation records / 18 distinct combinations; nine creations match the three allowlisted PS/VS combinations with disabled depth and stencil, one color RTV, ONE / INV_SRC_ALPHA / ADD. These are PSO creation records, not proof of a displayed HUD draw. The same shader pairs also occur with depth enabled, which are excluded. Local shader inspection found interpolated pixel inputs, no SV_Position pixel input or UAV writes; the e792b40f variant uses derivatives for edge coverage, dceb99b4 is a premultiplied shape/gradient variant, and 6fe1ad18 samples a texture. Full 128-bit PS/VS hashes are in native_ui_policy.h. Raw log, game bytecode and captures remain local.

Instead of treating all native UI as a low-resolution before/after delta, the candidate actually records the original draw arguments and original shaders at the output extent on private black/white backgrounds with real source-over alpha accumulation. The native draw still executes normally. Snapshot the existing prefix immediately before a contiguous eligible suffix. If the known native composite and HDR final follow with the required recording/order proofs, merge the earlier prefix with SR, then apply the native-size suffix with the new combine shader. Preserve the native HDR Final PS, curve and levels. Do not re-add the same low-resolution suffix. If a gate fails, continue ordinary Delta; no weaker SR input identity, motion, fence, or native Final gates.

The dual-background equation models a composition of clamped source-over writes as min(white,black+(1-alpha)*base). It preserves normalized source-over coverage without estimating alpha from a native image difference, subject to quantization and the admitted shaders' semantics. The prefix still uses estimated alpha. No claim of exact brightness, complete HUD, native texture detail, or 3D scene lettering.

## Integration
- native_ui_policy.h / native_ui_replay.inl / native_ui_shader.h: exact PSO contract, private prefix and output-size surfaces, capped contiguous replay, compose.
- visible_sr.inl / hdr_replay.inl / preview_capture.inl: group-owned allocation and final selection, reuse only after existing trusted all-fences retirement, normal Delta fallback, applied/GPU-complete counters.
- hooks.c / visible_trace.inl / sr_route_hooks.inl: opt-in native draw interception and observed work serial, render-pass API coverage required on successful Create/Reset, original bindings and viewport restored. Unrecognized work prevents suffix continuity; this is not a claim of complete coverage of every newer D3D12 API.
- owned_play_bootstrap.inl / release/azimuth_owned_play.ini: [Quality] NativeUIReplay=0 default, eligible only for HDR ManagedFG, FG OFF at startup, LeanHDR enabled, no replacement native PostFX. FG requested during play prevents native UI admission. Existing PR22 generalization stays intact.
- No new queue submit or fence bypass. Only exact no-depth/stencil PSO variants. Two additional rasterizations per admitted draw, up to 48 draws / 3 suffix restarts per group and one additional full-output combine. Four live groups; at 3840x1600 and 1728x720 the four private images total about 122 MiB/group before driver allocation overhead (~488 MiB across four groups), recycled by proven retirement when pooling enabled. Real performance cost is NOT_EXERCISED.

## Verification
PASS: local Windows proxy build, host C suites, 120 Python regressions, D3DCompile (actual new shader), 10,000 deterministic blend cases, exact pair mutation and suffix gap/cap tests.
PASS: synthetic D3D11 WARP actual rasterization, original source-over draws and production combine HLSL. 48x48 output versus native 48x48 reference max RGB error 1/65535; 166 pixels differ materially from nearest upscale of 16x16. No FH2 runtime, game resources, or proprietary shader fixtures used. This does not validate FH2 D3D12 bindings, actual draw coverage, HDR appearance, or measured RTX cost.
Remote Windows full CI: use exact-head run status; do not label PASS from local tests.
NOT_EXERCISED: actual 720p/1080p play, UI admission/visible quality, HDR paper-white, race transitions, performance delta. UITrace alone is not proof of replay; check UI NATIVE_FINAL applied=1 and UI NATIVE_GPU_COMPLETE. If no such markers, this experiment may have no visible effect. Use same exact build with NativeUIReplay=0 versus 1 and otherwise identical 720p settings.
No game install changes. Existing 720p snapshot and original branch retained. User-operated test setup must verify exact CI package and backup before applying. Do not start, stop or play game on behalf of user.
