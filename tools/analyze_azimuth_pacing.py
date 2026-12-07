#!/usr/bin/env python3
"""Summarize one Azimuth session from an append-only watchdog log.

A watchdog describes the observed stall boundary, not its root cause.
No watchdog in an observed session is not proof that Alt+Tab was exercised.
The optional proxy log must belong to the SAME process/session; it is not
automatically correlated across processes or reused handles.
"""
import argparse
import json
from pathlib import Path
import re

BEGIN = re.compile(r"^\d+\s+tid=\d+\s+session\s+(\S+)\s+began\s+(.*)$")
END = re.compile(r"\bsession ended:.*?\bafter\s+(\d+)\s+frames\b", re.I)
FENCE = re.compile(r"GPU fence at (\d+) \(published (\d+)\)")
EXECUTED = re.compile(r"(\d+) executed of (\d+) submitted")
QUEUE = re.compile(r"queue thread ran (\d+) of (\d+) items")
PACED = re.compile(r"completion thread (\d+) of (\d+) paced")
NO_PRESENT = re.compile(r"no Present for ([\d.]+) s after frame (\d+)", re.I)
DISPLAY_WAIT = re.compile(r"thread (\d+) waits ([\d.]+) s for the display to take frame (\d+) \(DXGI's frame latency object\)")
FIELD = re.compile(r"([A-Za-z][A-Za-z0-9_]*)=([^\s]+)")


def pair(pattern, line):
    m = pattern.search(line)
    return list(map(int, m.groups())) if m else None


def watchdog(line):
    m = NO_PRESENT.search(line)
    wait = DISPLAY_WAIT.search(line)
    f, exe, queue, paced = (pair(p, line) for p in (FENCE, EXECUTED, QUEUE, PACED))
    done = bool(f and exe and queue and f[0] == f[1] and exe[0] == exe[1] and queue[0] == queue[1])
    return {
        "no_present_seconds": float(m[1]) if m else None,
        "last_frame": int(m[2]) if m else None,
        "fence_current_published": f,
        "executed_submitted": exe,
        "queue_ran_total": queue,
        "paced_total": paced,
        "display_wait": {"tid": int(wait[1]), "seconds": float(wait[2]), "frame": int(wait[3])} if wait else None,
        "reported_gpu_queue_complete": done,
        "boundary": "display_latency_wait_with_reported_gpu_queue_complete" if wait and done else
                    "display_latency_wait" if wait else "watchdog_other_or_unclassified",
        "cause_verified": False,
    }


def sessions(path):
    rows = []
    current = None
    unscoped = 0
    with path.open(encoding="utf-8-sig", errors="replace") as stream:
        for lineno, line in enumerate(stream, 1):
            m = BEGIN.match(line)
            if m:
                current = {"id": m[1], "begin_line": lineno, "end_line": None,
                           "reported_frames": None, "watchdogs": []}
                rows.append(current)
                continue
            if "graphics watchdog:" in line.lower():
                if current is None:
                    unscoped += 1
                else:
                    current["watchdogs"].append(dict(watchdog(line), line=lineno))
            if current:
                end = END.search(line)
                if "session ended:" in line.lower():
                    current["reported_frames"] = int(end[1]) if end else None
                    current["end_line"] = lineno
                    current = None
    return rows, unscoped


def proxy(path):
    counts, requests, chains, apis = {}, [], [], []
    with path.open(encoding="utf-8-sig", errors="replace") as stream:
        for line in stream:
            for key, dest in (("DXGI PACING_REQUEST", requests), ("DXGI PACING_CHAIN", chains), ("DXGI PACING_API", apis)):
                if key not in line:
                    continue
                counts[key] = counts.get(key, 0) + 1
                # Local numeric identities only; no independent lifetime proof.
                if len(dest) < 256:
                    dest.append(dict(FIELD.findall(line.split(key, 1)[1])))
                break
    return {"counts": counts, "requests": requests, "chains": chains, "api_samples": apis,
            "coverage_verified": False, "wait_consumption_verified": False,
            "limits": "Sampled observed calls; exact session matching is the caller's responsibility."}


def analyze(path, session_id=None, proxy_path=None):
    rows, unscoped = sessions(path)
    if not rows:
        raise ValueError("No identifiable Azimuth session; refuse historical/unscoped watchdog attribution")
    if session_id is None:
        selected = rows[-1]
    else:
        matches = [r for r in rows if r["id"] == session_id]
        if len(matches) != 1:
            raise ValueError("Requested session absent or ambiguous")
        selected = matches[0]
    result = {"selected": selected, "session_count": len(rows),
              "unscoped_watchdogs": unscoped,
              "watchdog_count": len(selected["watchdogs"]),
              "cause_verified": False, "alt_tab_exercised_verified": False,
              "limitations": ["Frames are a game session count, not application/display FPS.",
                              "A missing watchdog does not prove stability or actual Alt+Tab.",
                              "Observed wait boundary does not establish the component causing the stall."]}
    if proxy_path:
        result["proxy_observation"] = proxy(proxy_path)
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("log", type=Path)
    p.add_argument("--session")
    p.add_argument("--proxy-log", type=Path)
    p.add_argument("--output", type=Path)
    a = p.parse_args()
    result = json.dumps(analyze(a.log, a.session, a.proxy_log), indent=2)
    if a.output:
        a.output.write_text(result + "\n", encoding="utf-8")
    else:
        print(result)
