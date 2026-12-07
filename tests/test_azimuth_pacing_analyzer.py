import sys
import tempfile
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from analyze_azimuth_pacing import analyze

class PacingAnalysis(unittest.TestCase):
    def test_history_exclusion(self):
        old = ("10 tid=1 graphics watchdog: no Present for 15 s after frame 4; "
               "the GPU fence at 9 (published 9), 9 executed of 9 submitted; "
               "the queue thread ran 17 of 17 items, the completion thread 3 of 4 paced (OS Presents); "
               "thread 7 waits 15.7 s for the display to take frame 4 (DXGI's frame latency object)\n")
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"azimuth.log"
            p.write_text("1 tid=2 session prior began now\n"+old+
                         "11 tid=2 session ended: the game window was closed, after 4 frames\n"+
                         "12 tid=3 session current began later\n"+
                         "13 tid=3 session ended: the game window was closed, after 20 frames\n")
            result=analyze(p)
            self.assertEqual(result["selected"]["id"],"current")
            self.assertEqual(result["watchdog_count"],0)
            self.assertFalse(result["alt_tab_exercised_verified"])
            old_result=analyze(p,"prior")
            w=old_result["selected"]["watchdogs"][0]
            self.assertEqual(w["display_wait"]["tid"],7)
            self.assertEqual(w["display_wait"]["seconds"],15.7)
            self.assertTrue(w["reported_gpu_queue_complete"])
            self.assertFalse(w["cause_verified"])
            with self.assertRaises(ValueError):analyze(p,"missing")
    def test_partial_and_unscoped(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"azimuth.log"
            p.write_text("1 tid=1 graphics watchdog: unscoped\n2 tid=2 session open began now\n")
            result=analyze(p)
            self.assertEqual(result["unscoped_watchdogs"],1)
            self.assertIsNone(result["selected"]["end_line"])
            p.write_text("1 tid=1 graphics watchdog: unscoped\n")
            with self.assertRaises(ValueError):analyze(p)
    def test_proxy_scope_not_proven(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"azimuth.log";q=Path(d)/"proxy.log"
            p.write_text("1 tid=2 session test began now\n")
            q.write_text("DXGI PACING_REQUEST flags=64 appWaitableFlag=1\n"
                         "DXGI PACING_API method=GetFrameLatencyWaitableObject role=1 value=123\n")
            v=analyze(p,proxy_path=q)["proxy_observation"]
            self.assertEqual(v["counts"]["DXGI PACING_API"],1)
            self.assertFalse(v["wait_consumption_verified"])
            self.assertFalse(v["coverage_verified"])

if __name__=="__main__":unittest.main()
