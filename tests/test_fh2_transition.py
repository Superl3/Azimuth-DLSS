import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from analyze_fh2_transition import analyze_sources, display_summary, read_markers


def tag(call=7, generation=3, packet=26, resolve=2816, token=8, qpc=200, reset=1):
    return (f"FG OWNED_FG_TAG call={call} generation={generation} packet={packet} "
            f"resolve={resolve} token={token} reset={reset} mode=1 result=0 qpc={qpc}")


def ready(packet=26, generation=3, resolve=2816, qpc=180, **replace):
    fields = dict(call=7, generation=generation, packet=packet, resolve=resolve,
                  cameraDone=1, coreDone=1, finalDone=1, transferValid=1,
                  outputPreflight=1, outputCopied=0, generationCurrent=1, sdkSafe=1,
                  phase="candidate", menuEvaluated=0, menuQualified=0,
                  cutPacket=24, reset=1, cameraValid=1,
                  sdkReferenced=0, consumptionFence=0, consumptionValue=0,
                  consumptionDone=0, qpc=qpc)
    fields.update(replace)
    return "FG OWNED_INPUT_READY " + " ".join(f"{k}={v}" for k, v in fields.items())


def sample():
    return [
        "FG TRANSITION_CLOCK qpcFrequency=1000 qpc=90",
        "9501: FG MENU_GATE_INPUT_RECOVERY call=6 generation=3 cutPacket=24 qpc=100",
        "9502: FG OFF reason=owned_fg_history_gap generation=3 qpc=101",
        "VISIBLE FINAL_SUBMITTED resolve=2816 qpc=150",
        ready(), tag(),
        "DXGI PRESENT_FORWARD call=7 parentCall=0 qpcBegin=210 qpcEnd=400 hr=00000000",
        "FG PRESENT_RESULT call=7 resolve=2816 token=8 generation=3 hr=00000000 sdkResult=0 sdkStatus=0 framesSinceQuery=3 qpc=450",
    ]


def analyze(lines, **options):
    return analyze_sources([("synthetic.log", iter(lines))], **options)


class TransitionEvidence(unittest.TestCase):
    def test_blur_metadata_correlation_and_history(self):
        lines = [
            "SR BLUR_REPLAY resolve=2816 requested=500 applied=500 qpc=100",
            "FG HUDLESS_RECORDED resolve=2816 blurPermille=500 qpc=150",
            tag() + " blurPermille=500",
            "FG PRESENT_RESULT call=7 resolve=2816 token=8 generation=3 hr=00000000 sdkResult=0 sdkStatus=0 framesSinceQuery=3 qpc=250",
            "FG HUDLESS_RECORDED resolve=2817 blurPermille=0 qpc=300",
            tag(call=8,packet=27,resolve=2817,token=9,qpc=350,reset=0)+" blurPermille=0",
            "FG BLUR_HISTORY_CUT resolve=2818 previous=0 current=1000 qpc=400",
            tag(call=9,packet=28,resolve=2818,token=10,qpc=450,reset=1)+" blurPermille=1000",
        ]
        r=analyze(lines)["blur_quality"]
        self.assertEqual(r["sampled_replay_requested_applied"],[{"requested":500,"applied":500,"rows":1}])
        self.assertEqual(r["by_applied_permille"]["500"]["hudless_match"],1)
        self.assertEqual(r["by_applied_permille"]["500"]["sdk_reported_counts"],{3:1})
        self.assertEqual(r["observed_adjacent_strength_changes_without_reset"],1)
        self.assertEqual(r["history_cut_count"],1)
        self.assertFalse(r["display_parity_proven"])
    def test_motion_gap_incomplete_coverage(self):
        lines=["SR MV_TRACE_EDGE kind=fresh_to_stale nextResolve=194 boundaryMismatch=0 qpc=100",
               "SR MV_TRACE_WINDOW window=previous nextResolve=193 filtered=10 lost=0 metadataLimited=0 metadataIncomplete=0 qpc=90",
               "SR MV_TRACE_WINDOW window=current nextResolve=194 filtered=0 lost=1 metadataLimited=0 metadataIncomplete=0 qpc=100",
               "SR MV_TRACE_LANE window=current lane=2 seen=33 kept=32 lost=1"]
        r=analyze(lines)["motion_gap"]
        self.assertTrue(r["edges"][0]["coverage_incomplete_or_unknown"])
        self.assertFalse(r["engine_pass_absence_proven"])
    def test_blur_legacy_and_ambiguous_records_are_not_assumed_native(self):
        r=analyze(sample())["blur_quality"]
        self.assertEqual(r["successful_tags_without_blur_metadata"],1)
        rows=["FG HUDLESS_RECORDED resolve=2816 blurPermille=500 qpc=100",
              "FG HUDLESS_RECORDED resolve=2816 blurPermille=500 qpc=110",tag()+" blurPermille=500"]
        self.assertEqual(analyze(rows)["blur_quality"]["by_applied_permille"]["500"]["hudless_unknown"],1)

    def test_distinct_timings_and_source_prefix(self):
        report = analyze(sample())
        t = report["tags"][0]
        self.assertEqual(t["complete_input_to_tag"]["milliseconds"], 20)
        self.assertEqual(t["final_submission_to_tag"]["milliseconds"], 50)
        self.assertEqual(t["tag_to_forwarded_present_return"]["milliseconds"], 200)
        self.assertEqual(t["tag_to_after_present_sdk_observation"]["milliseconds"], 250)
        interval = report["blocked_intervals"][0]
        self.assertEqual(interval["first_observed_blocker"]["line"], 2)
        self.assertEqual(interval["blocker_count"], 2)
        self.assertEqual(interval["first_complete_input_to_tag"]["milliseconds"], 20)
        self.assertEqual(interval["blocker_to_forwarded_present_return"]["milliseconds"], 300)
        self.assertEqual(interval["blocker_to_after_present_sdk_observation"]["milliseconds"], 350)
        self.assertFalse(report["actual_display_proof"])
        self.assertFalse(report["cutscene_pass"])

    def test_missing_clock_keeps_ticks_only(self):
        t = analyze(sample()[1:])["tags"][0]
        self.assertEqual(t["complete_input_to_tag"]["ticks"], 20)
        self.assertIsNone(t["complete_input_to_tag"]["milliseconds"])
        self.assertEqual(t["complete_input_to_tag"]["clock_status"], "missing")

    def test_conflicting_clock_never_overridden_silently(self):
        r = analyze(sample(), qpc_frequency=10000000)
        self.assertEqual(r["clocks"][0]["status"], "conflict")
        self.assertIsNone(r["tags"][0]["complete_input_to_tag"]["milliseconds"])

    def test_submission_and_final_candidate_do_not_prove_ready(self):
        lines = [x for x in sample() if "INPUT_READY" not in x]
        lines.insert(4, "FG DEFERRED_READY generation=3 packet=26 resolve=2816 cameraFence=1 coreFence=2 finalFence=3 qpc=175")
        lines.insert(4, "VISIBLE FINAL_CANDIDATE resolve=2816 routed=1 qpc=160")
        r = analyze(lines)
        self.assertIsNone(r["tags"][0]["complete_input"])
        self.assertIsNone(r["blocked_intervals"][0]["first_complete_input"])
        self.assertIsNotNone(r["tags"][0]["final_submission_only"])

    def test_incomplete_gpu_or_sdk_fence_never_ready(self):
        for change in ({"finalDone": 0}, {"cameraValid": 0}, {"generationCurrent": 0}, {"sdkSafe": 0},
                       {"sdkReferenced": 1, "consumptionDone": 0}, {"packet": 24}):
            with self.subTest(change=change):
                lines = [ready(**change), tag()]
                self.assertIsNone(analyze(lines)["tags"][0]["complete_input"])
        self.assertIsNotNone(analyze([ready(sdkReferenced=1, consumptionDone=1), tag()])["tags"][0]["complete_input"])

    def test_input_validity_and_current_output_submission_are_separate(self):
        r = analyze([ready(transferValid=0, outputPreflight=0), tag()])["tags"][0]
        self.assertIsNotNone(r["complete_input"])
        self.assertIsNone(r["current_output_copy_submission"])
        self.assertFalse(r["current_output_gpu_completion_proven"])
        output = "FG OWNED_OUTPUT_SUBMIT call=7 generation=3 packet=26 resolve=2816 value=5 fg=1 qpc=190"
        r = analyze([ready(), output, tag()])["tags"][0]
        self.assertIsNotNone(r["current_output_copy_submission"])
        self.assertEqual(r["current_output_copy_to_tag"]["ticks"], 10)
        self.assertFalse(r["current_output_gpu_completion_proven"])
        self.assertIsNone(analyze([ready(), output.replace("packet=26", "packet=25"), tag()])["tags"][0]["current_output_copy_submission"])

    def test_ready_before_same_candidate_menu_block_is_preserved(self):
        lines = [ready(), "FG TRANSITION_BLOCK call=7 generation=3 packet=26 resolve=2816 reason=menu_qualification cutPacket=24 qpc=181",
                 tag()]
        r = analyze(lines)["blocked_intervals"][0]
        self.assertEqual(r["first_complete_input_to_tag"]["ticks"], 20)
        self.assertTrue(r["first_input_precedes_blocker"])
        self.assertEqual(r["first_complete_input_scope"], "candidate")

    def test_wrong_generation_and_cutoff_are_not_resume(self):
        lines = [sample()[1], tag(call=7, generation=4, qpc=140),
                 tag(call=8, packet=24, qpc=150), tag(call=9, packet=25, qpc=160, reset=0),
                 tag(call=10, packet=27, qpc=170)]
        r = analyze(lines)["blocked_intervals"][0]
        self.assertEqual(r["resume_tag"]["fields"]["call"], "10")
        self.assertEqual(len(r["rejected_tags"]), 3)
        self.assertIn("generation_mismatch", r["rejected_tags"][0]["reasons"])
        self.assertIn("packet_not_after_cutoff", r["rejected_tags"][1]["reasons"])
        self.assertIn("resume_without_reset", r["rejected_tags"][2]["reasons"])

    def test_suspend_keeps_first_reason_and_cutoff(self):
        lines = ["FG MENU_GATE_SUSPEND reason=native_final_stale generation=3 cutPacket=100 qpc=100",
                 "FG OFF reason=owned_fg_native_final_stale generation=3 qpc=101",
                 tag(packet=99)]
        r = analyze(lines)["blocked_intervals"][0]
        self.assertEqual(r["first_blocker_reason"], "native_final_stale")
        self.assertEqual(r["cut_packet"], 100)
        self.assertIsNone(r["resume_tag"])
        self.assertIn("packet_not_after_cutoff", r["rejected_tags"][0]["reasons"])

    def test_external_permit_and_output_failure_are_distinct_blockers(self):
        r = analyze(["FG MENU_TRANSITION_PERMIT allowed=1 generation=3 cutPacket=20 qpc=100", tag()])
        self.assertEqual(r["blocked_intervals"], [])
        r = analyze(["FG MENU_TRANSITION_PERMIT allowed=0 generation=3 cutPacket=30 qpc=100", tag()])
        self.assertEqual(r["blocked_intervals"][0]["cut_packet"], 30)
        self.assertIsNone(r["blocked_intervals"][0]["resume_tag"])
        for line, reason in [("FG OWNED_OUTPUT_FAILURE call=7 reason=allocation qpc=100", "allocation"),
                             ("FG MFG_REJECT generation=3 reason=sdk_capability qpc=100", "sdk_capability")]:
            self.assertEqual(analyze([line])["blocked_intervals"][0]["first_blocker_reason"], reason)

    def test_duplicate_tag_does_not_silently_overwrite(self):
        r = analyze(sample() + [tag()])
        self.assertEqual(len(r["tags"]), 2)
        self.assertTrue(all(not t["identity_unambiguous"] for t in r["tags"]))
        self.assertIsNone(r["blocked_intervals"][0]["resume_tag"])

    def test_duplicate_result_is_ambiguous(self):
        r = analyze(sample() + [sample()[-1]])["tags"][0]
        self.assertIsNone(r["after_present_sdk_observation"])
        self.assertIn("after_present_ambiguous", r["correlation_issues"])

    def test_result_wrong_token_or_generation_does_not_join(self):
        for replacement in ("token=9", "generation=4"):
            lines = sample()
            key = replacement.split("=")[0]
            old = "token=8" if key == "token" else "generation=3"
            lines[-1] = lines[-1].replace(old, replacement)
            self.assertIsNone(analyze(lines)["tags"][0]["after_present_sdk_observation"])

    def test_explicit_result_packet_mismatch_does_not_join(self):
        lines = sample()
        lines[-1] += " packet=99"
        t = analyze(lines)["tags"][0]
        self.assertIsNone(t["after_present_sdk_observation"])
        self.assertIn("after_present_packet_mismatch", t["correlation_issues"])

    def test_duplicate_input_or_wrong_call_is_not_ready_match(self):
        for extra in (ready(), ready(call=88)):
            lines = sample()
            if "call=88" in extra:
                lines[4] = extra
            else:
                lines.append(extra)
            self.assertIsNone(analyze(lines)["tags"][0]["complete_input"])

    def test_old_sdk_record_is_not_native_return(self):
        lines = [x for x in sample() if "PRESENT_FORWARD" not in x]
        t = analyze(lines)["tags"][0]
        self.assertIsNone(t["forwarded_present_return"])
        self.assertEqual(t["sdk_frames_since_query"], 3)
        self.assertEqual(t["displayed_frame_attribution"], "unverified")
        lines.append("DXGI D61_PRESENT_PHASE call=7 phase=forward_return hr=00000000 qpc=400")
        self.assertEqual(analyze(lines)["tags"][0]["tag_to_forwarded_present_return"]["ticks"], 200)

    def test_child_present_cannot_join_parent_tag(self):
        lines = [x.replace("call=7 parentCall=0", "call=8 parentCall=7") for x in sample()]
        self.assertIsNone(analyze(lines)["tags"][0]["forwarded_present_return"])

    def test_new_return_preferred_over_d61_instrumentation(self):
        lines = sample() + ["DXGI D61_PRESENT_PHASE call=7 phase=forward_return qpc=401"]
        t = analyze(lines)["tags"][0]
        self.assertEqual(t["forwarded_present_return"]["event"], "DXGI PRESENT_FORWARD")
        self.assertEqual(t["tag_to_forwarded_present_return"]["ticks"], 200)

    def test_sessions_prevent_cross_run_match_and_id_reuse(self):
        src = [("one.log", ["FG TRANSITION_CLOCK session=one pid=9 qpcFrequency=1000", tag()]),
               ("two.log", ["FG TRANSITION_CLOCK session=two pid=9 qpcFrequency=1000", sample()[-1]])]
        self.assertIsNone(analyze_sources(src)["tags"][0]["after_present_sdk_observation"])
        src = [("fg.log", [tag(), sample()[-1]]), ("sr.log", [sample()[3]])]
        self.assertIsNone(analyze_sources(src)["tags"][0]["final_submission_only"])
        self.assertIsNotNone(analyze_sources(src, session="declared-capture")["tags"][0]["final_submission_only"])

    def test_untimed_lifecycle_and_gate_are_not_assigned_a_qpc(self):
        r = analyze(["88: LOCAL DESIGNS: native race loading gate entered.",
                     "PREVIEW POSTFX_GATE resolve=4 stage=final chain=0 missing=0x00",
                     "VISIBLE FINAL_CANDIDATE resolve=4 routed=0 qpc=100"])
        self.assertIsNone(r["lifecycle_observations"][0]["qpc"])
        self.assertEqual(len(r["untimed_blockers"]), 1)
        self.assertEqual(len(r["blocked_intervals"]), 0)
        self.assertEqual(r["candidate_observations"][0]["qpc"], 100)

    def test_structured_lifecycle_source_text_does_not_trigger_legacy_fallback(self):
        line = ("PREVIEW NATIVE_LIFECYCLE phase=race_loading_enter qpc=123 "
                "readBegin=120 readEnd=123 observation=log_poll "
                "sourceLine=LOCAL DESIGNS: native race loading gate entered.")
        row = analyze([line])["lifecycle_observations"][0]
        self.assertEqual(row["event"], "PREVIEW NATIVE_LIFECYCLE")
        self.assertEqual(row["qpc"], 123)
        self.assertEqual(row["fields"]["observation"], "log_poll")
        self.assertEqual(row["fields"]["phase"], "race_loading_enter")

    def test_camera_candidate_observation_is_distinct_from_actual_rejection(self):
        lines = ["FG OWNED_INPUT_CANDIDATE phase=candidate cameraValid=0 reason=camera_invalid qpc=100",
                 "FG OWNED_INPUT_REJECT call=7 generation=3 packet=26 resolve=2816 phase=tag_preparation reason=camera_invalid qpc=120"]
        r = analyze(lines)
        self.assertEqual(len(r["input_observations"]), 1)
        self.assertEqual(r["blocked_intervals"][0]["first_observed_blocker"]["event"], "FG OWNED_INPUT_REJECT")
        self.assertEqual(r["blocked_intervals"][0]["first_observed_blocker"]["qpc"], 120)

    def test_unrelated_draw_candidate_is_not_frame_failure(self):
        r = analyze(["PREVIEW POSTFX_CANDIDATE resolve=4 reason=unrelated_input claimed=0 qpc=100", tag()])
        self.assertEqual(len(r["blocked_intervals"]), 0)
        self.assertEqual(len(r["candidate_observations"]), 1)

    def test_jsonl_markers_join_canonical_session_and_preserve_uncertainty(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "markers.jsonl"
            path.write_text('\n'.join(json.dumps(r) for r in [
                {"event": "clock", "session": "9_123", "pid": 9, "qpcFrequency": 1000, "qpc": 80},
                {"event": "phase", "session": "9_123", "pid": 9, "label": "cutscene", "qpc": 90,
                 "observation": "external_observer", "observationUncertaintyMs": None},
                {"event": "phase", "session": "9_123", "pid": 9, "label": "driving", "qpc": 500}]))
            markers = read_markers(path)
            r = analyze(sample()[1:], markers=markers)
            self.assertEqual(r["tags"][0]["complete_input_to_tag"]["milliseconds"], 20)
            self.assertEqual(r["marker_periods"][0]["explicit_complete_input_observations"], 1)
            self.assertIsNone(r["marker_periods"][0]["marker"]["fields"]["observationUncertaintyMs"])
            self.assertFalse(r["cutscene_pass"])

    def test_marker_identity_and_frequency_mismatch_rejected(self):
        for field, value in (("processStartFileTime", 456), ("qpcFrequency", 2000), ("pid", 10)):
            marker = {"session": "9_123", "pid": 9, "processStartFileTime": 123,
                      "qpcFrequency": 1000, "qpc": 90, "label": "cutscene"}
            marker[field] = value
            doc = {"session": "9_123", "pid": 9, "clock_records": [
                   {"session": "9_123", "pid": 9, "processStartFileTime": 123, "qpcFrequency": 1000}],
                   "markers": [marker]}
            with self.subTest(field=field), self.assertRaises(ValueError):
                analyze(sample(), markers=doc)
        with self.assertRaises(ValueError):
            analyze(sample(), pid=8, markers={"session": "9_123", "pid": 9, "markers": []})

    def test_pid_selection_filters_multisession_marker_records(self):
        markers = {"clock_records": [
            {"session": "9_123", "pid": 9, "processStartFileTime": 123, "qpcFrequency": 1000},
            {"session": "8_456", "pid": 8, "processStartFileTime": 456, "qpcFrequency": 1000}],
            "markers": [
            {"session": "9_123", "pid": 9, "qpc": 100, "label": "cutscene"},
            {"session": "8_456", "pid": 8, "qpc": 200, "label": "driving"}]}
        r = analyze([], pid=9, markers=markers)
        self.assertEqual(len(r["marker_periods"]), 1)
        self.assertEqual(r["marker_periods"][0]["marker"]["pid"], "9")

    def test_sdk_query_duration_is_separate_from_forwarded_present(self):
        lines = sample()
        lines[-1] += " sdkQueryBeginQpc=410 sdkQueryEndQpc=440"
        r = analyze(lines)["tags"][0]
        self.assertEqual(r["sdk_query_duration"]["ticks"], 30)
        self.assertEqual(r["forwarded_present_duration"]["ticks"], 190)

    def test_marker_periods_are_observations_not_pass(self):
        markers = {"session": "race", "pid": 9, "qpc_frequency": 1000,
                   "markers": [{"label": "race_cutscene", "qpc": 90}, {"label": "driving", "qpc": 500}]}
        r = analyze(sample(), markers=markers, completeness="full")
        self.assertEqual(r["completeness_declared_by_caller"], "full")
        self.assertFalse(r["coverage_independently_verified"])
        p = r["marker_periods"][0]
        self.assertTrue(p["cutscene_label_explicit"])
        self.assertEqual(p["explicit_complete_input_observations"], 1)
        self.assertFalse(p["cutscene_pass"])
        with self.assertRaises(ValueError):
            analyze([], markers={"markers": [{"label": "cutscene"}]})
        with self.assertRaises(ValueError):
            analyze([], markers={"markers": [{"label": "a", "qpc": 1}, {"label": "b", "qpc": 1}]})

    def test_presentmon_filters_and_no_display_attribution(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frames.csv"
            path.write_text("ProcessID,SwapChainAddress,CPUStartQPC,FrameType,FrameTime,DisplayedTime\n"
                            "9,0xABC,100,Application,200.1,204.8\n"
                            "8,0xABC,101,Application,9,9\n"
                            "9,0xDEF,102,Application,10,10\n"
                            "9,0xABC,103,Application,NaN,NA\n")
            r = display_summary(path, pid=9, swapchain="0xabc")
            self.assertEqual(r["rows_selected"], 2)
            self.assertEqual(r["displayed_rows"], 1)
            self.assertEqual(r["groups"][0]["max_displayed_time_ms"], 204.8)
            self.assertFalse(r["actual_display_proof"])
            path.write_text("CPUStartQPC,DisplayedTime\n100,9\n")
            r = display_summary(path, pid=9)
            self.assertEqual(r["rows_selected"], 0)
            self.assertIn("requested_pid_filter_column_missing", r["issues"])

    def test_cli_streamed_sources_and_json(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fg.log"
            path.write_text("\n".join(sample()))
            tool = Path(__file__).resolve().parents[1] / "tools" / "analyze_fh2_transition.py"
            result = subprocess.run([sys.executable, str(tool), str(path), "--session", "synthetic"],
                                    capture_output=True, text=True, check=True)
            r = json.loads(result.stdout)
            self.assertEqual(r["sources"][0]["lines"], len(sample()))
            self.assertEqual(len(r["tags"]), 1)


if __name__ == "__main__":
    unittest.main()
