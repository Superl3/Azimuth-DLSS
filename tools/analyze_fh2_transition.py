#!/usr/bin/env python3
"""Audit FH2 transition evidence without equating SDK counts with displayed frames.

Reads input files line by line and retains only transition-relevant events. Logs
without an explicit session are source-local: use --session to declare that
separate proxy/sidecar logs belong to one capture. --completeness is a caller
declaration, never a conclusion about whether logging actually covered all work.

Markers JSON: {"session":"capture-id", "pid":123, "qpc_frequency":10000000,
"markers":[{"qpc":123456, "label":"race_cutscene"}, ...]}.
JSONL clock/phase records from Write-FH2TransitionMarker.ps1 are also accepted.
QPC frequency must be supplied or logged; this tool never assumes 10 MHz.

FG OWNED_INPUT_READY phase=candidate requires cameraDone/coreDone/finalDone/
cameraValid/generationCurrent/sdkSafe=1, packet > cutPacket, and either
sdkReferenced=0 or consumptionDone=1 for a referenced packet. It identifies
generation, resolve and packet before menu qualification. transferValid and
outputPreflight describe separate gates; neither proves the current output
copy. OWNED_OUTPUT_SUBMIT is current copy submission, not GPU completion.
The generic FG TRANSITION_INPUT_READY schema requires
valid/cameraComplete/coreComplete/finalComplete/sameFrame/outputVerified/
sdkReady=1 with the same identities. A Final submission, FINAL_CANDIDATE,
DEFERRED_READY or successful SDK result alone is not that proof.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import csv
from dataclasses import dataclass
import json
import math
from pathlib import Path
import re
from typing import Iterable


FIELD = re.compile(r"([A-Za-z][A-Za-z0-9_]*)=([^\s]+)")
EVENT = re.compile(r"\b(FG|DXGI|VISIBLE|PREVIEW|OWNED|SR)\s+([A-Z][A-Z0-9_]*)\b")
TAGS = {"FG OWNED_FG_TAG", "FG PRESENT_TAG"}
INPUTS = {"FG INPUT_READY", "FG TRANSITION_INPUT_READY", "FG OWNED_INPUT_READY"}
EXACT_RETURN = {"DXGI PRESENT_FORWARD", "DXGI PRESENT_FORWARD_RETURN"}
BLOCKS = {"FG OFF", "FG MENU_GATE_INPUT_RECOVERY", "FG MENU_GATE_TRANSFER_RECOVERY",
          "FG OWNED_FG_REJECT", "FG OWNED_FG_SKIP", "FG TRANSITION_BLOCK",
          "FG OWNED_COPY_REJECT", "FG OWNED_INPUT_REJECT", "FG INPUT_BLOCKED", "VISIBLE SKIP",
          "FG MENU_GATE_SUSPEND", "FG OWNED_OUTPUT_FAILURE", "FG MFG_REJECT"}
KEEP = TAGS | INPUTS | EXACT_RETURN | BLOCKS | {
    "FG PRESENT_RESULT", "FG PRESENT_SKIP", "FG MENU_GATE_FINAL", "FG MENU_GATE_READY",
    "VISIBLE FINAL_SUBMITTED", "VISIBLE FINAL_CANDIDATE", "PREVIEW POSTFX_GATE",
    "DXGI D61_PRESENT_PHASE", "PREVIEW NATIVE_LIFECYCLE", "FG DEFERRED_READY",
    "PREVIEW POSTFX_CANDIDATE", "VISIBLE POSTFX_CANDIDATE",
    "FG TRANSITION_FINAL", "FG TRANSITION_CANDIDATE", "FG OWNED_OUTPUT_SUBMIT",
    "FG OWNED_INPUT_CANDIDATE", "FG MENU_TRANSITION_PERMIT",
    "SR BLUR_CONFIG", "SR BLUR_PSO", "SR BLUR_REPLAY", "SR BLUR_HOTKEY",
    "FG BLUR_HISTORY_CUT", "FG HUDLESS_RECORDED", "FG FINAL_RECORD",
    "SR MV_TRACE_EDGE", "SR MV_TRACE_WINDOW", "SR MV_TRACE_LANE"}
INPUT_BITS = ("valid", "cameraComplete", "coreComplete", "finalComplete",
              "sameFrame", "outputVerified", "sdkReady")


def integer(value):
    if isinstance(value, bool) or isinstance(value, float):
        return None
    try:
        s = str(value)
        return int(s, 16 if s.lower().startswith("0x") else 10)
    except (TypeError, ValueError):
        return None


def positive_frequency(value):
    n = integer(value)
    if n is None or n <= 0:
        raise ValueError("QPC frequency must be a positive integer")
    return n


@dataclass
class Event:
    name: str
    fields: dict
    source: str
    line: int
    scope: tuple
    qpc: int | None
    order: int

    def ref(self):
        return {"event": self.name, "source": self.source, "line": self.line,
                "session": self.scope[0], "pid": self.scope[1], "qpc": self.qpc,
                "fields": self.fields}


def blocker(e):
    f = e.fields
    if e.name in BLOCKS:
        return f.get("reason", e.name.split(" ", 1)[1].lower())
    if e.name == "FG MENU_TRANSITION_PERMIT" and f.get("allowed") == "0":
        return "external_transition_inhibit"
    if e.name == "FG PRESENT_SKIP" and f.get("reason") != "uav_probe_only":
        return f.get("reason", "present_skip")
    if e.name == "PREVIEW POSTFX_GATE" and (
            f.get("chain") == "0" or integer(f.get("missing")) not in (None, 0)):
        return "sr_scene_chain_or_draw_gate"
    if e.name == "FG MENU_GATE_READY" and f.get("qualified") == "0":
        return "menu_candidate_not_qualified"
    if e.name == "FG MENU_GATE_FINAL" and f.get("valid") == "0":
        return "menu_native_final_invalid"
    if e.name.endswith(("_BLOCK", "_BLOCKED")) and f.get("reason"):
        return f["reason"]
    return None


def complete_input(e):
    if e.name not in INPUTS or any(integer(e.fields.get(k)) is None
                                  for k in ("generation", "resolve", "packet")):
        return False
    f = e.fields
    if e.name == "FG OWNED_INPUT_READY":
        ready = all(f.get(k) == "1" for k in ("cameraDone", "coreDone", "finalDone",
                                             "cameraValid", "generationCurrent", "sdkSafe"))
        sdk_safe = f.get("sdkReferenced") == "0" or (f.get("sdkReferenced") == "1" and f.get("consumptionDone") == "1")
        cut = integer(f.get("cutPacket"))
        return ready and sdk_safe and cut is not None and integer(f["packet"]) > cut
    return all(f.get(k) == "1" for k in INPUT_BITS)


def timing(a, b, clocks):
    if a is None or b is None or a.scope != b.scope or a.qpc is None or b.qpc is None:
        return None
    if b.qpc < a.qpc:
        return None
    values = clocks.get(a.scope, set())
    frequency = next(iter(values)) if len(values) == 1 else None
    return {"ticks": b.qpc - a.qpc,
            "milliseconds": (b.qpc - a.qpc) * 1000 / frequency if frequency else None,
            "qpc_frequency": frequency,
            "clock_status": "known" if frequency else "conflict" if values else "missing"}


def event_span(e, start_key, end_key, clocks):
    if e is None:
        return None
    begin, end = integer(e.fields.get(start_key)), integer(e.fields.get(end_key))
    if begin is None or end is None or begin <= 0 or end < begin:
        return None
    a = Event(e.name, e.fields, e.source, e.line, e.scope, begin, e.order)
    b = Event(e.name, e.fields, e.source, e.line, e.scope, end, e.order)
    return timing(a, b, clocks)


def read_markers(path):
    text = Path(path).read_text(encoding="utf-8-sig")
    try:
        value = json.loads(text)
    except json.JSONDecodeError:
        value = [json.loads(line) for line in text.splitlines() if line.strip()]
    if isinstance(value, dict) and "markers" in value:
        return value
    records = value if isinstance(value, list) else [value]
    clocks, markers = [], []
    for record in records:
        if not isinstance(record, dict):
            raise ValueError("each marker JSONL record must be an object")
        row = dict(record)
        for old, new in (("type", "event"), ("processId", "pid"),
                         ("frequency", "qpcFrequency"), ("phase", "label")):
            if old in row and new not in row:
                row[new] = row[old]
        if row.get("event") == "clock":
            positive_frequency(row.get("qpcFrequency"))
            clocks.append(row)
        elif row.get("event") == "phase":
            markers.append(row)
        else:
            raise ValueError("marker JSONL records must have event=clock or event=phase")
    result = {"markers": markers, "clock_records": clocks}
    for key in ("session", "pid"):
        values = {str(r[key]) for r in clocks + markers if key in r}
        if len(values) == 1:
            result[key] = next(iter(values))
    return result


def load_markers(value):
    if value is None:
        return {}, []
    if not isinstance(value, dict) or not isinstance(value.get("markers", []), list):
        raise ValueError("markers must be an object containing a markers array")
    clock_records = value.get("clock_records", [])
    if not isinstance(clock_records, list):
        raise ValueError("clock_records must be an array")
    identities, frequencies = defaultdict(set), defaultdict(set)
    for row in [value] + clock_records + value.get("markers", []):
        if not isinstance(row, dict):
            raise ValueError("marker and clock records must be objects")
        session, pid = row.get("session", value.get("session")), row.get("pid", value.get("pid"))
        scope = (str(session) if session is not None else None, str(pid) if pid is not None else None)
        start = row.get("processStartFileTime", value.get("processStartFileTime"))
        if start is not None:
            if integer(start) is None or integer(start) <= 0:
                raise ValueError("processStartFileTime must be a positive integer")
            identities[scope].add(integer(start))
        canonical = re.fullmatch(r"(\d+)_(\d+)", str(session)) if session is not None else None
        if canonical and ((pid is not None and integer(pid) != int(canonical[1]))
                          or (start is not None and integer(start) != int(canonical[2]))):
            raise ValueError("marker identity conflicts with canonical session PID/process start")
        for key in ("qpc_frequency", "qpcFrequency"):
            if key in row:
                frequencies[scope].add(positive_frequency(row[key]))
    if any(len(starts) > 1 for starts in identities.values()):
        raise ValueError("marker processStartFileTime changes within one session/PID")
    if any(len(values) > 1 for values in frequencies.values()):
        raise ValueError("marker QPC frequency changes within one session/PID")
    for row in value.get("markers", []):
        if (not isinstance(row, dict) or integer(row.get("qpc")) is None
                or integer(row["qpc"]) < 0 or not isinstance(row.get("label"), str) or not row["label"]):
            raise ValueError("every marker requires an integer qpc and a nonempty label")
        uncertainty = row.get("observationUncertaintyMs")
        if uncertainty is not None and (isinstance(uncertainty, bool)
                or not isinstance(uncertainty, (int, float))
                or not math.isfinite(uncertainty) or uncertainty < 0):
            raise ValueError("marker observationUncertaintyMs must be null or a nonnegative finite number")
    return value, value.get("markers", [])


def parse_sources(sources, *, session=None, pid=None, qpc_frequency=None, markers=None):
    meta, marker_rows = load_markers(markers)
    if pid is not None and meta.get("pid") is not None and str(pid) != str(meta["pid"]):
        raise ValueError("selected PID conflicts with the marker capture PID")
    declared_session = session or meta.get("session")
    declared_pid = str(pid) if pid is not None else str(meta["pid"]) if "pid" in meta else None
    declared_frequencies = set()
    for value in (qpc_frequency, meta.get("qpc_frequency", meta.get("qpcFrequency"))):
        if value is not None:
            declared_frequencies.add(positive_frequency(value))
    events, issues, stats = [], [], []
    clocks = defaultdict(set)
    scopes = set()
    for source, lines in sources:
        context_session, context_pid = declared_session, declared_pid
        count, selected, excluded = 0, 0, 0
        for lineno, line in enumerate(lines, 1):
            count += 1
            fields = dict(FIELD.findall(line))
            match = EVENT.search(line)
            name = " ".join(match.groups()) if match else None
            if fields.get("session"):
                context_session = fields["session"]
            if fields.get("pid"):
                context_pid = fields["pid"]
            if declared_pid is not None and context_pid not in (None, declared_pid):
                excluded += 1
                continue
            scope = (context_session or "source:" + str(source), context_pid)
            scopes.add(scope)
            clocks[scope].update(declared_frequencies)
            for key in ("qpcFrequency", "qpc_frequency"):
                if key in fields:
                    try:
                        clocks[scope].add(positive_frequency(fields[key]))
                    except ValueError:
                        issues.append({"issue": "invalid_clock", "source": str(source), "line": lineno})
            if name is None and "LOCAL DESIGNS:" in line and (
                    "loading gate entered" in line or "loading complete" in line):
                name = "PREVIEW NATIVE_LIFECYCLE_LEGACY"
                fields["observation"] = "untimed_log_text"
                fields["text"] = line.strip()
            if (name not in KEEP and name != "PREVIEW NATIVE_LIFECYCLE_LEGACY"
                    and not (name and (name.endswith(("_BLOCK", "_BLOCKED"))
                                      or name.startswith("FG TRANSITION_") and name != "FG TRANSITION_CLOCK"))):
                continue
            qpc = integer(fields.get("qpcEnd" if name == "DXGI PRESENT_FORWARD" else "qpc"))
            if qpc is not None and qpc < 0:
                issues.append({"issue": "negative_qpc", "source": str(source), "line": lineno})
                qpc = None
            events.append(Event(name, fields, str(source), lineno, scope, qpc, len(events)))
            selected += 1
        stats.append({"source": str(source), "lines": count, "retained_events": selected,
                      "pid_excluded_lines": excluded})
    marker_events = []
    for row in meta.get("clock_records", []):
        scope = (str(row.get("session", declared_session or "markers:unscoped")),
                 str(row.get("pid", declared_pid)) if row.get("pid", declared_pid) is not None else None)
        if pid is not None and scope[1] not in (None, str(pid)):
            continue
        clocks[scope].add(positive_frequency(row.get("qpcFrequency")))
        clocks[scope].update(declared_frequencies)
        scopes.add(scope)
    for i, row in enumerate(marker_rows):
        scope = (str(row.get("session", declared_session or "markers:unscoped")),
                 str(row.get("pid", declared_pid)) if row.get("pid", declared_pid) is not None else None)
        if pid is not None and scope[1] not in (None, str(pid)):
            continue
        clocks[scope].update(declared_frequencies)
        for key in ("qpc_frequency", "qpcFrequency"):
            if key in row:
                clocks[scope].add(positive_frequency(row[key]))
        scopes.add(scope)
        marker_events.append(Event("MARKER", dict(row),
                                   "markers", i + 1, scope, integer(row["qpc"]), i))
    marker_keys = Counter((e.scope, e.qpc) for e in marker_events)
    if any(count > 1 for count in marker_keys.values()):
        raise ValueError("duplicate marker QPC within one session/PID is ambiguous")
    for scope in scopes:
        if len(clocks[scope]) > 1:
            issues.append({"issue": "conflicting_qpc_frequencies", "session": scope[0],
                           "pid": scope[1], "frequencies": sorted(clocks[scope])})
    return events, marker_events, clocks, issues, stats


def correlated_tags(events, clocks, issues):
    tags = [e for e in events if e.name in TAGS]
    indexes = {keys: defaultdict(list) for keys in (("call",), ("resolve",),
               ("call", "resolve", "token"), ("generation", "resolve", "packet"),
               ("generation", "call", "resolve", "packet"))}
    for e in events:
        for keys, index in indexes.items():
            if all(k in e.fields for k in keys):
                index[(e.scope, e.name, tuple(e.fields[k] for k in keys))].append(e)
    calls = Counter((e.scope, e.fields.get("call")) for e in tags)
    resolves = Counter((e.scope, e.fields.get("resolve")) for e in tags)
    result = []
    internals = {}
    for tag in tags:
        errors = []
        if any(integer(tag.fields.get(k)) is None for k in ("generation", "call", "resolve", "packet", "token")):
            errors.append("incomplete_tag_identity")
        if calls[(tag.scope, tag.fields.get("call"))] != 1:
            errors.append("ambiguous_or_reused_tag_call")
        successful = tag.fields.get("result") == "0" and tag.fields.get("mode") == "1"
        if not successful:
            errors.append("tag_not_successfully_enabled")

        def match(names, keys, label, before=False, predicate=None):
            candidates = [e for name in names
                          for e in indexes[keys].get((tag.scope, name, tuple(tag.fields.get(k) for k in keys)), [])
                          if predicate is None or predicate(e)]
            wrong = []
            for e in candidates:
                for key in ("generation", "call", "token", "resolve", "packet"):
                    if key in e.fields and key in tag.fields and e.fields[key] != tag.fields[key]:
                        errors.append(label + "_" + key + "_mismatch")
                        wrong.append(e)
                        break
            candidates = [e for e in candidates if e not in wrong]
            if len(candidates) > 1:
                errors.append(label + "_ambiguous")
                return None
            if not candidates:
                return None
            e = candidates[0]
            if e.qpc is not None and tag.qpc is not None:
                if (before and e.qpc > tag.qpc) or (not before and e.qpc < tag.qpc):
                    errors.append(label + "_time_order_invalid")
                    return None
            return e

        sdk = exact = submitted = ready = output = None
        if not errors:
            sdk = match({"FG PRESENT_RESULT"}, ("call", "resolve", "token"), "after_present")
            # New measurement supersedes the old D61 observation if both exist.
            has_new = any(indexes[("call",)].get((tag.scope, name, (tag.fields.get("call"),)))
                          for name in EXACT_RETURN)
            exact = match(EXACT_RETURN if has_new else {"DXGI D61_PRESENT_PHASE"},
                          ("call",), "forward_return", predicate=None if has_new else
                          lambda e: e.fields.get("phase") == "forward_return")
            # Resolve-only proxy records cannot be joined when that ID is reused.
            if resolves[(tag.scope, tag.fields.get("resolve"))] == 1:
                submitted = match({"VISIBLE FINAL_SUBMITTED"}, ("resolve",), "final_submission", before=True)
            else:
                errors.append("final_submission_resolve_reused")
            ready = match(INPUTS, ("generation", "resolve", "packet"), "complete_input",
                          before=True, predicate=complete_input)
            output = match({"FG OWNED_OUTPUT_SUBMIT"}, ("generation", "call", "resolve", "packet"),
                           "output_submission", before=True,
                           predicate=lambda e: e.fields.get("fg") == "1" and
                           integer(e.fields.get("value")) is not None and integer(e.fields["value"]) > 0)
        row = {"tag": tag.ref(), "successful_tag": successful,
               "identity_unambiguous": not any(x in errors for x in ("incomplete_tag_identity", "ambiguous_or_reused_tag_call")),
               "correlation_issues": errors,
               "complete_input": ready.ref() if ready else None,
               "complete_input_scope": ready.fields.get("phase", "unspecified") if ready else None,
               "complete_input_to_tag": timing(ready, tag, clocks),
               "current_output_copy_submission": output.ref() if output else None,
               "current_output_copy_to_tag": timing(output, tag, clocks),
               "current_output_gpu_completion_proven": False,
               "final_submission_only": submitted.ref() if submitted else None,
               "final_submission_to_tag": timing(submitted, tag, clocks),
               "forwarded_present_return": exact.ref() if exact else None,
               "tag_to_forwarded_present_return": timing(tag, exact, clocks),
               "forwarded_present_duration": event_span(exact, "qpcBegin", "qpcEnd", clocks),
               "after_present_sdk_observation": sdk.ref() if sdk else None,
               "tag_to_after_present_sdk_observation": timing(tag, sdk, clocks),
               "sdk_query_duration": event_span(sdk, "sdkQueryBeginQpc", "sdkQueryEndQpc", clocks),
               "sdk_frames_since_query": integer(sdk.fields.get("framesSinceQuery")) if sdk else None,
               "sdk_success": (sdk.fields.get("hr") in ("00000000", "0", "0x00000000")
                               and sdk.fields.get("sdkResult") == "0" and sdk.fields.get("sdkStatus") == "0") if sdk else None,
               "actual_display_qpc": None, "displayed_frame_attribution": "unverified"}
        result.append(row)
        internals[tag.order] = (row, ready, exact, sdk)
    return result, internals


def blocked_intervals(events, internals, clocks):
    by_scope = defaultdict(list)
    for e in events:
        if e.qpc is not None:
            by_scope[e.scope].append(e)
    results = []
    for scope, rows in by_scope.items():
        rows.sort(key=lambda e: (e.qpc, e.order))
        pending = None
        recent_input = {}

        def finish(tag=None, status="no_observed_resume"):
            first = pending["first"]
            row = {"first_observed_blocker": first.ref(), "first_blocker_reason": blocker(first),
                   "blocker_count": pending["count"], "generation": pending["generation"],
                   "cut_packet": pending["cut"], "rejected_tags": pending["rejected"],
                   "resume_status": status, "resume_tag": tag.ref() if tag else None,
                   "blocker_to_tag": timing(first, tag, clocks), "first_complete_input": None,
                   "first_complete_input_scope": None, "first_input_precedes_blocker": False,
                   "first_complete_input_to_tag": None, "blocker_to_forwarded_present_return": None,
                   "blocker_to_after_present_sdk_observation": None,
                   "actual_display_qpc": None, "actual_display_status": "unverified"}
            if tag:
                ready_candidates = [e for e in pending["inputs"] if e.qpc <= tag.qpc
                                    and (e.qpc >= first.qpc or e.fields.get("call") is not None
                                         and e.fields.get("call") == first.fields.get("call"))
                                    and e.fields.get("generation") == tag.fields.get("generation")
                                    and ("call" not in e.fields or integer(e.fields["call"]) is not None
                                         and integer(e.fields["call"]) <= integer(tag.fields["call"]))
                                    and (pending["cut"] is None or integer(e.fields["packet"]) > pending["cut"])]
                identities = Counter((e.fields["generation"], e.fields["resolve"], e.fields["packet"]) for e in ready_candidates)
                ready_candidates = [e for e in ready_candidates if identities[(e.fields["generation"], e.fields["resolve"], e.fields["packet"])] == 1]
                ready = ready_candidates[0] if ready_candidates else None
                _, _, exact, sdk = internals[tag.order]
                row.update(first_complete_input=ready.ref() if ready else None,
                           first_complete_input_scope=ready.fields.get("phase", "unspecified") if ready else None,
                           first_input_precedes_blocker=bool(ready and ready.qpc < first.qpc),
                           first_complete_input_to_tag=timing(ready, tag, clocks),
                           blocker_to_forwarded_present_return=timing(first, exact, clocks),
                           blocker_to_after_present_sdk_observation=timing(first, sdk, clocks))
            results.append(row)

        for e in rows:
            if blocker(e):
                generation = e.fields.get("generation")
                if pending and generation and pending["generation"] and generation != pending["generation"]:
                    finish(status="generation_changed_before_resume")
                    pending = None
                if pending is None:
                    pending = {"first": e, "count": 0, "generation": generation,
                               "cut": None, "rejected": [], "inputs": []}
                    # The candidate's READY may precede its menu-decision log.
                    # Include only that same call/generation, never a previous frame.
                    prior_input = recent_input.get((generation, e.fields.get("call")))
                    if prior_input is not None:
                        pending["inputs"].append(prior_input)
                pending["count"] += 1
                pending["generation"] = pending["generation"] or generation
                cut = integer(e.fields.get("cutPacket"))
                if cut is not None:
                    pending["cut"] = max(cut, pending["cut"] if pending["cut"] is not None else cut)
            if pending is not None and complete_input(e):
                pending["inputs"].append(e)
            if complete_input(e):
                recent_input[(e.fields.get("generation"), e.fields.get("call"))] = e
            if pending is None or e.name not in TAGS:
                continue
            row, _, _, _ = internals[e.order]
            reasons = []
            if not row["identity_unambiguous"] or not row["successful_tag"]:
                reasons.append("invalid_or_ambiguous_tag")
            if pending["generation"] and e.fields.get("generation") != pending["generation"]:
                reasons.append("generation_mismatch")
            if pending["cut"] is not None and (integer(e.fields.get("packet")) is None or integer(e.fields["packet"]) <= pending["cut"]):
                reasons.append("packet_not_after_cutoff")
            if e.fields.get("reset") != "1":
                reasons.append("resume_without_reset")
            if reasons:
                pending["rejected"].append({"tag": e.ref(), "reasons": reasons})
                continue
            finish(e, "same_generation_reset_tag_observed" if pending["generation"] else "tag_observed_blocker_generation_unknown")
            pending = None
        if pending:
            finish()
    return sorted(results, key=lambda x: (x["first_observed_blocker"]["session"], x["first_observed_blocker"]["qpc"]))


def marker_periods(markers, events):
    periods = []
    grouped = defaultdict(list)
    for m in markers:
        grouped[m.scope].append(m)
    for scope, rows in grouped.items():
        rows.sort(key=lambda e: e.qpc)
        for i, m in enumerate(rows):
            end = rows[i + 1].qpc if i + 1 < len(rows) else None
            inside = [e for e in events if e.scope == scope and e.qpc is not None
                      and e.qpc >= m.qpc and (end is None or e.qpc < end)]
            inside.sort(key=lambda e: (e.qpc, e.order))
            first = next((e for e in inside if blocker(e)), None)
            counts = Counter(e.name for e in inside)
            periods.append({"marker": m.ref(), "end_qpc_exclusive": end,
                            "first_observed_blocker": first.ref() if first else None,
                            "event_counts": dict(counts),
                            "explicit_complete_input_observations": sum(complete_input(e) for e in inside),
                            "cutscene_label_explicit": "cutscene" in m.fields["label"].lower() or "컷신" in m.fields["label"],
                            "cutscene_pass": False, "display_verification": "unverified",
                            "note": "Markers are caller observations; counts do not certify a cutscene PASS."})
    return periods


def blur_quality_summary(events, tags):
    """Count recorded quality states, not actual pixels, FPS or display parity.

    SR replay rows may be sampled. Join a HUDless record only within the
    same capture/PID and unique resolve, with a valid observed QPC order.
    Missing metadata is unknown, not native=1000.
    """
    replay = Counter()
    strengths = defaultdict(lambda: {"successful_tags": 0, "sdk_success_observations": 0,
                                    "sdk_reported_counts": Counter(), "hudless_match": 0,
                                    "hudless_mismatch": 0, "hudless_unknown": 0})
    hudless = defaultdict(list)
    issues = []
    for e in events:
        if e.name == "SR BLUR_REPLAY":
            requested, applied = integer(e.fields.get("requested")), integer(e.fields.get("applied"))
            if requested is not None and applied is not None and 0 <= requested <= 1000 and 0 <= applied <= 1000:
                replay[(requested, applied)] += 1
        elif e.name == "FG HUDLESS_RECORDED":
            hudless[(e.scope, e.fields.get("resolve"))].append(e)
    seen_resolves = Counter((t["tag"]["session"], t["tag"]["pid"], t["tag"]["fields"].get("resolve")) for t in tags)
    histories = defaultdict(list)
    unknown = 0
    for t in tags:
        if not t["successful_tag"] or not t["identity_unambiguous"]:
            continue
        tag = t["tag"]
        f = tag["fields"]
        scale = integer(f.get("blurPermille"))
        if scale is None or not 0 <= scale <= 1000:
            unknown += 1
            continue
        row = strengths[scale]
        row["successful_tags"] += 1
        if t["sdk_success"]:
            row["sdk_success_observations"] += 1
            n = t["sdk_frames_since_query"]
            if n is not None:
                row["sdk_reported_counts"][n] += 1
        identity = (tag["session"], tag["pid"], f.get("resolve"))
        candidates = hudless.get(((tag["session"], tag["pid"]), f.get("resolve")), [])
        if (seen_resolves[identity] == 1 and len(candidates) == 1 and
                candidates[0].qpc is not None and tag["qpc"] is not None and candidates[0].qpc <= tag["qpc"] and
                integer(candidates[0].fields.get("blurPermille")) is not None):
            same = integer(candidates[0].fields["blurPermille"]) == scale
            row["hudless_match" if same else "hudless_mismatch"] += 1
            if not same and len(issues) < 32:
                issues.append({"issue": "observed_hudless_strength_mismatch", "tag": tag, "hudless": candidates[0].ref()})
        else:
            row["hudless_unknown"] += 1
        if tag["qpc"] is not None and integer(f.get("resolve")) is not None:
            histories[(tag["session"], tag["pid"], f.get("generation"))].append((tag, scale))
    unreset = 0
    for history in histories.values():
        history.sort(key=lambda x: x[0]["qpc"])
        for (before, old), (after, new) in zip(history, history[1:]):
            b, a = before["fields"], after["fields"]
            # Only adjacent, uniquely observed resolves. Gaps are not evidence.
            if (before["qpc"] < after["qpc"] and integer(a.get("resolve")) == integer(b.get("resolve")) + 1
                    and old != new and a.get("reset") == "0"
                    and seen_resolves[(after["session"], after["pid"], a.get("resolve"))] == 1
                    and seen_resolves[(before["session"], before["pid"], b.get("resolve"))] == 1):
                unreset += 1
                if len(issues) < 32:
                    issues.append({"issue": "adjacent_observed_strength_change_without_reset", "before": before, "after": after})
    return {"sampled_replay_requested_applied": [{"requested": a, "applied": b, "rows": n}
                                               for (a, b), n in sorted(replay.items())],
            "psos": [e.ref() for e in events if e.name == "SR BLUR_PSO"][:32],
            "history_cuts": [e.ref() for e in events if e.name == "FG BLUR_HISTORY_CUT"][:32],
            "history_cut_count": sum(e.name == "FG BLUR_HISTORY_CUT" for e in events),
            "by_applied_permille": {str(k): {**v, "sdk_reported_counts": dict(v["sdk_reported_counts"])}
                                    for k, v in sorted(strengths.items())},
            "successful_tags_without_blur_metadata": unknown,
            "observed_adjacent_strength_changes_without_reset": unreset,
            "issues": issues, "display_parity_proven": False, "visual_improvement_proven": False,
            "note": "SDK reports and sampled replay/metadata do not prove actual displayed pixels or blur quality."}


def motion_gap_summary(events):
    """Keep first/last CPU observation coverage explicit, never infer GPU absence."""
    edges = []
    current = {}
    for e in events:
        if e.name == "SR MV_TRACE_EDGE":
            row = {"edge": e.ref(), "windows": [], "lanes": [], "engine_pass_absence_proven": False}
            edges.append(row)
            current[(e.scope, e.source)] = row
        elif e.name in ("SR MV_TRACE_WINDOW", "SR MV_TRACE_LANE"):
            row = current.get((e.scope, e.source))
            if row is not None:
                row["windows" if e.name.endswith("WINDOW") else "lanes"].append(e.ref())
    for row in edges:
        windows = row["windows"]
        row["coverage_incomplete_or_unknown"] = (
            row["edge"]["fields"].get("boundaryMismatch") != "0" or len(windows) != 2 or
            any(integer(w["fields"].get(k)) != 0 for w in windows
                for k in ("filtered", "lost", "metadataLimited", "metadataIncomplete")))
    return {"edges": edges, "engine_pass_absence_proven": False,
            "note": "CPU recording intervals are not GPU frame ownership; indirect/bundle internals may be unobserved."}


def analyze_sources(sources: Iterable, *, session=None, pid=None, qpc_frequency=None,
                    markers=None, completeness="excerpt"):
    if completeness not in ("excerpt", "full"):
        raise ValueError("completeness must be excerpt or full")
    events, marker_events, clocks, issues, sources_stats = parse_sources(
        sources, session=session, pid=pid, qpc_frequency=qpc_frequency, markers=markers)
    tags, internals = correlated_tags(events, clocks, issues)
    return {"schema_version": 1, "completeness_declared_by_caller": completeness,
            "coverage_independently_verified": False, "sources": sources_stats,
            "clocks": [{"session": s[0], "pid": s[1], "frequencies": sorted(f),
                        "status": "known" if len(f) == 1 else "conflict" if f else "missing"}
                       for s, f in sorted(clocks.items(), key=lambda x: (x[0][0], x[0][1] or ""))],
            "issues": issues, "event_counts": dict(Counter(e.name for e in events)),
            "untimed_blockers": [e.ref() for e in events if e.qpc is None and blocker(e)],
            "lifecycle_observations": [e.ref() for e in events if "NATIVE_LIFECYCLE" in e.name],
            "candidate_observations": [e.ref() for e in events if e.name in
                ("VISIBLE FINAL_CANDIDATE", "PREVIEW POSTFX_CANDIDATE", "VISIBLE POSTFX_CANDIDATE")],
            "transition_diagnostics": [e.ref() for e in events if e.name.startswith("FG TRANSITION_")],
            "input_observations": [{"observation": e.ref(), "complete_input_proven": complete_input(e)}
                                   for e in events if e.name in INPUTS or e.name == "FG OWNED_INPUT_CANDIDATE"],
            "forwarded_present_observations": [
                {"observation": e.ref(), "duration": event_span(e, "qpcBegin", "qpcEnd", clocks)}
                for e in events if e.name in EXACT_RETURN or
                e.name == "DXGI D61_PRESENT_PHASE" and e.fields.get("phase") == "forward_return"],
            "tags": tags, "blocked_intervals": blocked_intervals(events, internals, clocks),
            "blur_quality": blur_quality_summary(events, tags),
            "motion_gap": motion_gap_summary(events),
            "marker_periods": marker_periods(marker_events, events),
            "actual_display_proof": False, "cutscene_pass": False,
            "interpretation": [
                "No clock frequency means ticks only; missing or conflicting clocks never produce milliseconds.",
                "First observed blocker is not proof of the first engine failure or its cause.",
                "Rejected draw candidates are observations, not proof that the entire frame lost its SR route.",
                "Final submission is not GPU completion or complete same-frame input proof.",
                "Input readiness and output readiness are separate; output preflight is not the current copy, and copy submission is not GPU completion.",
                "FG PRESENT_RESULT is an after-present SDK-query observation, not exact Present return.",
                "SDK framesSinceQuery and PresentMon aggregate rows do not identify generated pixels.",
                "Untimed lifecycle text is not aligned to timed events; missing events do not prove absence."]}


def display_summary(path, *, pid=None, swapchain=None):
    result = {"source": str(path), "rows_seen": 0, "rows_selected": 0, "displayed_rows": 0,
              "filters": {"pid": str(pid) if pid is not None else None, "swapchain": swapchain},
              "issues": [], "groups": [], "actual_display_proof": False,
              "note": "Aggregate observations only; no token/Resolve or generated-pixel attribution."}
    groups = defaultdict(lambda: {"rows": 0, "displayed_rows": 0, "frame_types": Counter(),
                                  "qpc_min": None, "qpc_max": None,
                                  "max_frame_time_ms": None, "max_displayed_time_ms": None})

    def number(value):
        try:
            value = float(value)
            return value if math.isfinite(value) and value >= 0 else None
        except (TypeError, ValueError):
            return None

    with Path(path).open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        cols = reader.fieldnames or []
        pid_key = next((x for x in ("ProcessID", "ProcessId", "PID", "pid") if x in cols), None)
        chain_key = next((x for x in ("SwapChainAddress", "SwapChain", "swapchain") if x in cols), None)
        if pid is not None and not pid_key:
            result["issues"].append("requested_pid_filter_column_missing")
        if swapchain is not None and not chain_key:
            result["issues"].append("requested_swapchain_filter_column_missing")
        if result["issues"]:
            return result
        for row in reader:
            result["rows_seen"] += 1
            rp, rc = row.get(pid_key) if pid_key else None, row.get(chain_key) if chain_key else None
            if pid is not None and rp != str(pid):
                continue
            if swapchain is not None:
                if integer(rc) is None or integer(swapchain) is None or integer(rc) != integer(swapchain):
                    continue
            result["rows_selected"] += 1
            g = groups[(rp, rc)]
            g["rows"] += 1
            g["frame_types"][row.get("FrameType", "unknown")] += 1
            qpc = integer(row.get("CPUStartQPC"))
            if qpc is not None:
                g["qpc_min"] = min(g["qpc_min"], qpc) if g["qpc_min"] is not None else qpc
                g["qpc_max"] = max(g["qpc_max"], qpc) if g["qpc_max"] is not None else qpc
            for column, target in (("FrameTime", "max_frame_time_ms"), ("DisplayedTime", "max_displayed_time_ms")):
                value = number(row.get(column))
                if value is not None:
                    g[target] = max(g[target], value) if g[target] is not None else value
                    if column == "DisplayedTime" and value > 0:
                        g["displayed_rows"] += 1
                        result["displayed_rows"] += 1
    result["groups"] = [{"pid": p, "swapchain": c, **g, "frame_types": dict(g["frame_types"])}
                        for (p, c), g in groups.items()]
    if len({p for p, _ in groups}) > 1:
        result["issues"].append("multiple_processes_aggregated")
    if len(groups) > 1:
        result["issues"].append("multiple_pid_or_swapchain_groups")
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--session", help="Declare a common capture identity for separate logs")
    parser.add_argument("--pid", type=int)
    parser.add_argument("--qpc-frequency", type=int)
    parser.add_argument("--markers", type=Path)
    parser.add_argument("--presentmon", type=Path)
    parser.add_argument("--swapchain", help="PresentMon swapchain address, e.g. 0x1234")
    parser.add_argument("--completeness", choices=("excerpt", "full"), default="excerpt")
    args = parser.parse_args(argv)
    streams = []
    try:
        markers = read_markers(args.markers) if args.markers else None
        for path in args.logs:
            streams.append((str(path), path.open(encoding="utf-8-sig", errors="replace")))
        result = analyze_sources(streams, session=args.session, pid=args.pid,
                                 qpc_frequency=args.qpc_frequency, markers=markers,
                                 completeness=args.completeness)
        if args.presentmon:
            result["presentmon"] = display_summary(args.presentmon, pid=args.pid, swapchain=args.swapchain)
        print(json.dumps(result, indent=2, ensure_ascii=False, allow_nan=False))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    finally:
        for _, stream in streams:
            stream.close()


if __name__ == "__main__":
    main()
