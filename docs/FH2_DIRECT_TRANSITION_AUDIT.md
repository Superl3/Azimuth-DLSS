# FH2 direct-play transition audit — 2026-12-02

## Source and validation boundary

This change starts at `26682074a21ef7aceb056eb383a4e8bc88129078` on
`codex/fh2-play-mfg-stability`. Its parent is the installed sidecar source
`6ce903c6a9c498916ec553992668a249d9853d52`, including the Final-fence recovery
change `ebc86b7` and its WARP/hardware test changes `346b1c9`. The development
branch is `experiment/fh2-direct-race-transition`; PR #10 is not changed.

All newly packaged DLLs are built from the same new checkout. The old handoff
manifest's CI run `46696808061` identifies the earlier NGX base, not the source
of the installed direct-play proxy and sidecar. `BUILD-MANIFEST.json` now records
the full source commit/tree, SDK source revisions, Actions run, and each file's
size and SHA-256. `SHA256SUMS` also covers the manifest.

**The development session runs source, policy, evidence-analysis and CI checks.
It does not launch Azimuth or modify the existing game installation. Race
cutscenes and actual displayed-frame recovery remain NOT_RUN for this build.**

## Evidence coverage

The new direct-play light ZIP and all 20 earlier attachments were inspected.
Raw private evidence is not copied into this repository. These counts include
repeated files across packages and are not independent experiments or frames.

| Scope | Result |
| --- | --- |
| Earlier attachments | 16 ZIPs and 4 standalone documents/JSON |
| Earlier top-level/nested ZIP CRC | 16/16 and 8/8 pass |
| Extracted historical files hashed | 1,534 files; 1,168,968,342 bytes |
| Historical supplied SHA-256 manifests | 11 manifests; all 1,343 entries match |
| Historical raw log structure/event scan | 282 logs; 4,590,369 lines |
| Historical CSV structure parsing | 57 CSVs; 342,240 rows; zero parse errors |
| Historical JSON parsing | 695 valid; 8 empty failed-verifier outputs |
| Historical images structurally decoded | 238; zero decode errors |
| Historical Markdown read | 25 documents, including 19 reports/handoffs |
| New direct-play ZIP | 16 files; all 15 manifest payload hashes match |

The log scan is programmatic coverage, not a claim that every raw line was
individually interpreted. Image structure checks are not image-quality passes.
The two new ReShade comparison images were also visually inspected; they are
scaled static free-roam images, not evidence of cutscene or generated-frame
quality. The eight empty `verified.json` files belong to explicitly failed D12
and D12.1 runs; the reports do not treat their empty output as PASS.

The standalone gzip/base64 patch reconstructs the exact 125,806-byte, 13-commit
owned-output patch in the earlier handoff. Its SHA-256 is
`2aecbe58d63c72c15be04425a3638c4914f55fbbee5b14e8ad556f2d7794f81b`.
The new direct-play ZIP SHA-256 is
`6ab874f72d822f391a6989f7d479dfdcac8e0df677d68c4b5852ff92dd11b337`.

## What the latest handoff establishes

The handoff reports 1,232 tags paired with SR Final, 1,231 successful SDK/Present
observations, 1,226 SDK observations reporting three outputs and five reporting
one, plus 3,723 PresentMon display events. Those full-run totals cannot be
independently recounted from the light ZIP's excerpts. The 12 installation hash
records are internally consistent, but the current game directory was not
rehashed in this development session.

The excerpts directly establish representative same-generation recovery:
generation 3, excluded packet 24, new packet 26 / Resolve 2816 with reset=1,
and the matching successful SDK/Present-result observation. Their QPC deltas
are reproducible at the explicitly supplied 10 MHz rate, which is consistent
with all adjacent QPC/FrameTime pairs in the selected CSV. Future captures
record the real frequency and do not assume that rate.

| Measurement | Final-pending episode | ReShade-close episode |
| --- | ---: | ---: |
| Episode marker to first new FG tag | 79.8623 ms | 50.2040 ms |
| Episode marker to `FG PRESENT_RESULT` | 289.8215 ms | 222.4612 ms |
| Tag to `FG PRESENT_RESULT` | 209.9592 ms | 172.2572 ms |
| Exact forwarded Present return | Not present in excerpts | Not present in excerpts |
| Matching displayed-pixel recovery | Not established | Not established |

`FG PRESENT_RESULT` is logged **after SDK state query and completion handling**.
Its timestamp is not the exact return of the forwarded Present call. The older
handoff calls the second row "Present return"; use the narrower interpretation
above. The selected 37-row PresentMon CSV contains 27 positive DisplayedTime
values, maximum FrameTime 226.8134 ms and maximum DisplayedTime 204.8052 ms.
Fast tag recovery therefore does not prove smooth display recovery. The SDK
sum 3,683 and the separately reported 3,723 display events are not equivalent
metrics or proven identical windows.

Historical race Final candidates at Resolves 5295, 5418 and 10504 **do contain
QPC**. What is missing is a synchronized loading/cutscene boundary. Each shows
an HDR Final candidate but `chain=0`, `routed=0`, `snapshotMatch=0`. This proves
the scene/input route was not established; it does not identify the first
cause or prove a cutscene-specific failure. Prior NR/overlay changes cannot
be combined with the new isolated race test.

## Confirmed source defects addressed

### 1. An unrelated PostFX candidate could consume the real chain's attempt

`preview_after_draw()` previously set `postfx_seen` before checking whether the
draw's input belonged to the current resolve's scene chain. An unrelated known
shader draw could prevent a later correctly linked draw from being examined.
An unrelated Final could also close that group.

The selection policy now ignores only candidates with a **known disjoint
target**. It still requires the original exact chain and every existing draw,
state, HDR, HUD, producer and binding check before replay. A candidate that
may write a tracked scene/intermediate/snapshot, or has an unknown target,
invalidates the remaining attempt budget. This avoids accepting a later
address match against an SR snapshot predating an intervening write. A related
candidate that fails a safety gate still gets only one attempt.

`POSTFX_CANDIDATE` records expected/input/target, shader, recording, chain,
missing bits, claim decision and invalidation. Its 16-row per-group diagnostic
limit does not limit functional candidate selection. `postfxSeen` is an
attempt-budget mask, not proof of completed routing; use routed/submitted
evidence to determine actual SR work.

### 2. A transient camera reject could permanently cancel owned FG

The old boolean return combined camera validation and SDK-token failures. The
caller cancelled the entire FG session when it had already copied output,
including when the actual failure was an unsupported or invalid camera.

Camera validation now precedes output copy and SDK token creation. A rejected
input is marked bad, closes the current history, establishes a new cutoff and
requires ordinary fresh-input qualification. It cannot tag or copy that bad
packet. SDK operation failures retain session cancellation. Existing GPU,
output and SDK-consumption fences still govern retirement and slot reuse.
Camera checks are not relaxed. Detailed rejection reasons and finite
determinant checks make invalid arithmetic fail closed.

The existing fast recovery for a pending next Final is preserved. Camera
rejection is a separate case and does not inherit a shortcut around normal
qualification. A policy regression exercises input rejection before copy/SDK,
fresh cutoff qualification and fatal SDK failures.

### 3. The native startup log reader could stall on an 8 KiB backlog

The original reader kept its initial offset and read only while total growth
was less than 8,192 bytes. A larger startup log could remain unread forever.
The new reader advances in bounded 8 KiB chunks, retains partial lines, and
resets unmatched load state on file replacement/truncation. An old log prefix,
unpaired completion, oversized line or embedded NUL cannot authorize startup.

The native gameplay signal remains a **one-time startup latch**. It does not
close just because a race loading event arrives. Later lifecycle polling is
passive and enabled only for the transition trace; it neither overrides FG
nor identifies a 3D cutscene by itself.

## New measurements and their limits

Set `[Play] TransitionTrace=1` in the existing direct-play INI for the short
test, or `FH2_TRANSITION_TRACE=1` in an explicitly configured launcher session.
Use `LockTrace=1` in the normal launcher INI or `FH2_LOCK_TRACE=1` in an
explicit launcher session for short lock investigations. The lock log can grow
quickly.
The default is zero. This trace is independent of broad per-draw tracing and
does not alter HDR, NR, HUD, multiplier or rendering dimensions.

| Event | Meaning |
| --- | --- |
| `TRANSITION_CLOCK` | Process-start-derived session, PID, QPC frequency and UTC anchor |
| `PREVIEW NATIVE_LIFECYCLE` | Time a source log line was read, with poll interval/backlog; engine event time unknown |
| `PREVIEW POSTFX_CANDIDATE` | Candidate selection or invalidation; an ignored unrelated candidate is not itself a failed frame |
| `FG TRANSITION_FINAL` | Per-Final route/packet/recording/menu-gate checks |
| `FG OWNED_INPUT_READY phase=candidate` | First observed completed, camera-valid candidate; not the exact instant the GPU became ready |
| `FG OWNED_OUTPUT_SUBMIT` | The current packet's output copy submission; not its GPU completion |
| `FG TRANSITION_COVERAGE` | First observed unknown-list coverage loss; no coverage bypass |
| `DXGI PRESENT_FORWARD` | QPC captured immediately around the original managed Present/Present1 call |
| `FG PRESENT_RESULT` | SDK result, plus callback-entry and SDK-query begin/end timestamps |

Output preflight is historical verification within the current generation and
is distinct from the current output-copy submission. `analyze_fh2_transition.py`
preserves this distinction and refuses ambiguous session/call/token/generation
joins. It reports missing clocks as unknown milliseconds, missing input or
return evidence as null, and never promotes SDK counts into display proof.
Its `--completeness full` flag records a caller declaration, not an automatic
proof that every relevant event was captured.

Exact-return timestamps are captured before SDK callbacks but emitted after
them. If that callback hangs before the log is emitted, absence of the line
does not prove that the original Present failed to return. External traces
remain necessary for that case and for actual display timing.

## Historical constraints retained

- D8's nonblocking readiness and independent monotonic queue fences remain.
  No new queue wait, CPU wait or extra Present is introduced here.
- The local fixes for native-buffer inventory, retired HDR descriptor heaps,
  compact logging, pending Final recovery and fresh D9 epochs are retained.
- D9 unknown-list/internal-capacity failures remain fail-closed. The existing
  null-Final epoch recovery does not imply that every coverage loss can safely
  resume. New telemetry identifies that case for a later evidence-based change.
- D12.1's Streamline ResizeBuffers1 DEVICE_REMOVED/ACCESS_DENIED remains an
  unresolved compatibility finding; this build does not bypass that API.
- Valid transient 3D frames are allowed. Loading without valid current inputs
  does not justify a forced tag or reuse of an excluded packet.
- MFG remains a requested multiplier subject to the current runtime capability
  and the user's existing unlocker. No runtime, unlocker or signature override
  is installed or updated by this development work.
- Long-run memory, pacing and real race/cutscene output remain hardware tests.

See `FH2_TRANSITION_TEST_PROMPT.md` for the separate operator test session.
