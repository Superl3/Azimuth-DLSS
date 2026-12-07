#!/usr/bin/env python3
"""Summarize a single FH2 run with user phase markers. No display/FPS inference."""
import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
import json
from pathlib import Path
import re

KINDS = ("SR USER_PHASE", "UI TRACE_BEGIN", "UI TRACE_END", "UI DRAW_STATE",
         "UI DRAW", "UI BIND_LIMIT", "UI BIND", "UI SUBMIT_RETURN", "UI SUBMIT",
         "SR LIVE_LOSS", "SR LIVE_RECOVERY", "SR PRODUCER_EDGE",
         "SR BINDING_FAILURE", "VISIBLE FINAL_CANDIDATE", "VISIBLE FINAL_SUBMITTED",
         "VISIBLE FINAL_GPU_COMPLETE", "SR FINAL_COUNTS", "SR RESOLUTION_READY")
PAT = re.compile(r"\b(" + "|".join(map(re.escape, KINDS)) + r")(?=\s|$)")
FIELDS = re.compile(r"([A-Za-z][A-Za-z0-9_]*)=([^\s]+)")

def rows(path):
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            m = PAT.search(line)
            if m:
                yield m.group(1), dict(FIELDS.findall(line[m.end():]))

def analyze(path):
    marks = []
    windows = {}
    pids = set()
    for k, f in rows(path):
        if k == "SR USER_PHASE" and f.get("qpc", "").isdigit():
            pids.add(f.get("pid"))
            marks.append((int(f["qpc"]), f.get("phase", "unspecified")))
        elif k == "UI TRACE_BEGIN":
            windows[f.get("window")] = {"phase": f.get("phase"), "draws": Counter(),
                                         "recordings": set(), "submitted": set(),
                                         "returned": set(), "end": None, "limits": 0}
    if len(pids) > 1:
        raise ValueError("Use a separate log for each game process")
    marks.sort()
    times = [q for q, _ in marks]
    intervals = [{"start_qpc": q, "phase": phase, "events": Counter(), "reasons": Counter()}
                 for q, phase in marks]
    unknown = Counter()
    last_counts = {}
    call_records = defaultdict(set)
    for k, f in rows(path):
        w = windows.get(f.get("window"))
        rec = (f.get("list"), f.get("recording"))
        if w is not None and k == "UI DRAW":
            w["draws"][(f.get("size"), f.get("blend"), f.get("depth"),
                         f.get("ps"), f.get("vs"))] += 1
            w["recordings"].add(rec)
        elif w is not None and k == "UI SUBMIT":
            w["submitted"].add(rec)
            call_records[f.get("call")].add((f.get("window"), rec))
        elif k == "UI SUBMIT_RETURN":
            for wid, record in call_records.get(f.get("call"), ()):
                windows[wid]["returned"].add(record)
        elif w is not None and k == "UI TRACE_END":
            w["end"] = f
        elif w is not None and k == "UI BIND_LIMIT":
            w["limits"] += 1
        if k == "SR FINAL_COUNTS":
            last_counts = f
        if not k.startswith(("SR LIVE_", "SR PRODUCER_EDGE", "SR BINDING_FAILURE",
                             "VISIBLE FINAL_", "SR RESOLUTION_READY")):
            continue
        qpc = f.get("qpc", "")
        i = bisect_right(times, int(qpc)) - 1 if qpc.isdigit() else -1
        if i < 0:
            unknown[k] += 1
            continue
        intervals[i]["events"][k] += 1
        if "reason" in f:
            intervals[i]["reasons"][k + ":" + f["reason"]] += 1
    result = []
    for wid, w in windows.items():
        result.append({"window": wid, "phase": w["phase"], "end": w["end"],
                       "binding_limits": w["limits"], "recording_count": len(w["recordings"]),
                       "recordings_with_submit": len(w["recordings"] & w["submitted"]),
                       "recordings_with_return": len(w["recordings"] & w["returned"]),
                       "draw_groups": [{"size": key[0], "blend": key[1], "depth": key[2],
                                        "ps": key[3], "vs": key[4], "rows": n}
                                       for key, n in w["draws"].most_common()]})
    return {"status": "MARKED_OBSERVATIONS" if marks else "UNMARKED",
            "intervals": intervals, "unclassified_events": unknown, "last_counts": last_counts,
            "windows": result,
            "limitations": ["User markers only, no automatic scene classification.",
              "Event time is not the scene/resolve time for delayed GPU retirement.",
              "Counts may include sampled, duplicate or truncated events; not FPS/coverage.",
              "Draws/bound resources and Execute return do not prove UI semantics or GPU completion."]}

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    report = json.dumps(analyze(args.log), indent=2)
    if args.output:
        args.output.write_text(report + "\n", encoding="utf-8")
    else:
        print(report)
