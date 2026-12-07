#!/usr/bin/env python3
"""Single-run CPU/GPU/SDK evidence; never infer displayed FPS or NR reception.

Caller must supply exact current process logs, not concatenated history.
Rows may be sampled; unmatched UI rows do not imply a missing GPU completion.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re

FIELDS = re.compile(r"([A-Za-z][A-Za-z0-9_]*)=([^\s]+)")
PROXY = (
    "SR RANGE_DECISION", "SR FINAL_COUNTS", "VISIBLE FINAL_SUBMITTED",
    "VISIBLE FINAL_GPU_COMPLETE", "SR LIVE_LOSS", "SR LIVE_RECOVERY",
    "SR RECOVERY_GPU_COMPLETE", "UI NATIVE_CONFIG", "UI NATIVE_PSO",
    "UI NATIVE_DRAW_GATE", "UI NATIVE_GATE_COUNT", "UI NATIVE_ROOT_COUNT", "UI NATIVE_FINAL_GATE",
    "UI NATIVE_FINAL", "UI NATIVE_GPU_COMPLETE", "UI NATIVE_COUNTS",
    "SR BLUR_REPLAY", "NR CHAIN_BEGIN", "NR CHAIN_COMMAND", "NR CHAIN_END",
    "SR NGX_BOUNDARY", "SR INPUT_LINEAGE", "FG 800_CONFIG",
    "FG 800_PROFILE_BLOCKED",
)
FG = ("FG OWNED_FG_TAG", "FG PRESENT_RESULT", "FG 800_CAPS",
      "FG 800_GEOMETRY", "FG USER_APPLIED", "FG OFF", "FG 800_CONFIG_REJECT")


def rows(path, kinds):
    if path is None:
        return
    pattern = re.compile(r"\b(" + "|".join(map(re.escape, kinds)) + r")(?=\s|$)")
    with path.open(encoding="utf-8", errors="replace") as stream:
        for line in stream:
            match = pattern.search(line)
            if match:
                yield match.group(1), dict(FIELDS.findall(line[match.end():]))


def integer(text, fallback=-1):
    try:
        return int(text)
    except (ValueError, TypeError):
        return fallback


def ids_pair(a, b):
    # Exact unique resolve IDs only, within the same process/run.
    common = set(a) & set(b)
    return dict(rows_a=sum(a.values()), rows_b=sum(b.values()),
                unique_pairs=sum(a[x] == b[x] == 1 for x in common),
                unmatched_a=sum((a-b).values()), unmatched_b=sum((b-a).values()),
                duplicate_ids_a=sum(v > 1 for v in a.values()),
                duplicate_ids_b=sum(v > 1 for v in b.values()))


def analyze(proxy, fg=None, reshade=None):
    counts, reasons, ui_gates, ui_roots, blur = Counter(), Counter(), {}, {}, Counter()
    submitted, retired, ui_recorded, ui_gpu = (Counter() for _ in range(4))
    last = {}
    nr_commands = Counter()
    for kind, f in rows(proxy, PROXY):
        counts[kind] += 1
        last[kind] = f
        rid = f.get("resolve")
        if kind == "VISIBLE FINAL_SUBMITTED" and integer(rid)>0:
            submitted[rid] += 1
        if kind == "VISIBLE FINAL_GPU_COMPLETE" and integer(rid)>0:
            retired[rid] += 1
        if kind == "UI NATIVE_FINAL" and integer(rid)>0 and f.get("applied")=="1" and integer(f.get("replayedDraws"))>0:
            ui_recorded[rid] += 1
        if (kind == "UI NATIVE_GPU_COMPLETE" and integer(rid)>0
                and integer(f.get("draws"))>0 and f.get("allFences")=="1"
                and all(f.get(k)=="3840x1600" for k in ("blackSize","whiteSize","composedSize"))):
            ui_gpu[rid] += 1
        if kind == "UI NATIVE_GATE_COUNT":
            ui_gates[f.get("gate","unknown")] = integer(f.get("count"))
        if kind == "UI NATIVE_ROOT_COUNT":
            ui_roots[f.get("condition","unknown")] = integer(f.get("count"))
        if kind in ("SR LIVE_LOSS", "UI NATIVE_DRAW_GATE", "UI NATIVE_FINAL_GATE"):
            reasons[kind+":"+f.get("reason","unknown")] += 1
        if kind == "SR BLUR_REPLAY":
            blur[f.get("applied","unknown")] += 1
        if kind == "NR CHAIN_COMMAND":
            nr_commands[f.get("kind","unknown")] += 1

    tags, results = defaultdict(list), defaultdict(list)
    fg_counts, tag_blur, sdk_frames = Counter(), Counter(), Counter()
    fg_last = {}
    def key(f):
        v = tuple(integer(f.get(k)) for k in ("generation","call","resolve","packet","token"))
        return v if all(x>0 for x in v) and v[1]<2**64-1 else None
    for kind, f in rows(fg, FG):
        fg_counts[kind] += 1
        fg_last[kind] = f
        k = key(f)
        if k is not None:
            if kind == "FG OWNED_FG_TAG":
                tags[k].append(f)
            elif kind == "FG PRESENT_RESULT":
                results[k].append(f)
    exact = multi = with_fence = duplicates = 0
    for k, ts in tags.items():
        rs = results.get(k,[])
        if len(ts)!=1 or len(rs)!=1:
            duplicates += int(len(ts)>1 or len(rs)>1)
            continue
        t, v = ts[0], rs[0]
        if (t.get("result"),t.get("mode"),v.get("mode"),v.get("hr"),
            v.get("sdkResult"),v.get("sdkStatus")) != ("0","1","1","00000000","0","0"):
            continue
        exact += 1
        n = integer(v.get("framesSinceQuery"))
        sdk_frames[str(n)] += 1
        tag_blur[t.get("blurPermille","unknown")] += 1
        multi += n>1
        with_fence += integer(v.get("consumptionValue"))>0
    vendor = Counter()
    if reshade is not None:
        with reshade.open(encoding="utf-8",errors="replace") as stream:
            for line in stream:
                if "NR vendor evaluate end:" in line:
                    vendor[dict(FIELDS.findall(line)).get("result","unknown")] += 1
    return {
        "scope":"caller_supplied_single_process_logs",
        "proxy_rows":counts,"proxy_last":last,"sampled_reasons":reasons,
        "sr_final_pairs":ids_pair(submitted,retired),
        "ui_sampled_pairs":ids_pair(ui_recorded,ui_gpu),
        "ui_qualified_gpu_rows":sum(ui_gpu.values()),
        "ui_gate_cumulative_last":ui_gates,"ui_root_cumulative_last_overlapping":ui_roots,"sampled_blur_applied":blur,
        "fg_rows":fg_counts,"fg_last":fg_last,
        "fg_exact_successful_tag_result_pairs":exact,
        "fg_pairs_reporting_multiple_frames_since_query":multi,
        "fg_pairs_with_consumption_fence_value":with_fence,
        "fg_ambiguous_duplicate_keys":duplicates,
        "fg_sdk_frames_since_query_histogram":sdk_frames,
        "fg_matched_tag_blur_permille":tag_blur,
        "nr_vendor_result_samples":vendor,"nr_observed_commands":nr_commands,
        "actual_display_proof":False,"nr_to_sr_color_proof":False,
        "limitations":[
            "Do not combine histories or infer scene coverage from counts.",
            "UI logs are sampled; exact-size fence completion does not prove displayed pixels.",
            "FG SDK frames since query are not token-level display attribution or FPS.",
            "NR vendor success and observed copies do not establish color lineage alone."
        ]
    }


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("proxy",type=Path)
    p.add_argument("--fg",type=Path)
    p.add_argument("--reshade",type=Path)
    p.add_argument("--output",type=Path)
    a=p.parse_args()
    text=json.dumps(analyze(a.proxy,a.fg,a.reshade),indent=2)
    if a.output:
        a.output.write_text(text+"\n",encoding="utf-8")
    else:
        print(text)
