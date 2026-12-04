# FH2 owned launcher runtime controls

Requires the matching dxgi.dll and azimuth_streamline_live.dll from this commit. Start the usual Azimuth launcher with azimuth_owned_play.ini [Play] Enabled=1 and the existing validated render/output profile. Controls are available after VISIBLE OWNED_SESSION_BEGIN. No game restart between toggles; initial DLL installation still requires a fresh process.

| Default | Action |
| --- | --- |
| F11 | SR off/on. FG is inhibited while SR is off; its independent preference is remembered. |
| F10 | FG off/on without changing SR. |
| F9 | Cycle 2x/3x/4x according to current-generation SDK capability; unknown caps leave multiplier unchanged. |
| F8 | Existing diagnostic behavior; AutoTest does not allow manual debug capture. |

Edit [Hotkeys] in azimuth_owned_play.ini: KeySR=122, KeyFG=121, KeyMultiplier=120 (decimal VK codes F1-F24 = 112-135; 0 disables; F8 reserved; earlier valid assignments win duplicates). Read once on startup. Foreground process only, rising edge only. NR/ReShade, HDR, HUD, render dimensions and startup multiplier are unchanged. Standalone SR with viewport jitter and bounded diagnostic modes are deliberately not enabled for hot switching.

The input thread publishes requests only. SR applies at a Resolve, resets temporal state and skips the transition Resolve, excluding the old MV sequence and SR group epoch. FG applies at managed Present, cuts all prior packets and invalidates the qualification run; existing stage retirement and SDK consumption fences remain authoritative. The next SDK tag requires fresh qualification and reset. No new queue wait or resize. Permanent error, capability and output-preflight latches are not cleared.

## Live acceptance (not yet exercised)
- Same HDR Quality 2592x1080 -> 3840x1600, HUD Delta, NR/ReShade, initial 3x. Wait for first real FG input and SDK output.
- F10 off: FG USER_APPLIED + FG OFF, SR Final continues; no later SDK tags/owned output copies while off. F10 on: new packet above cut, reset=1 on first successful tag.
- F11 off: SR USER_APPLIED + native path, FG off; F11 on: transition Resolve skipped, new motion sequence and SR Final GPU completion, new packet and SDK reset. Repeat with FG preference off; SR resumes alone.
- F9 cycles only supported multipliers, preserves pause preference, no old packet after each transition. Rapid double presses must still cut old history; holding a key or switching focus must not repeat.
- Verify no changes to ReShade/NR, HDR or HUD. Test map entry/return and 30 minute endurance separately from hotkeys; record all failures. Race/cutscene remain separate.
- Logs distinguish request, boundary application, and actual SR GPU/SDK output. USER_APPLIED means preference application, not proof of displayed success.
