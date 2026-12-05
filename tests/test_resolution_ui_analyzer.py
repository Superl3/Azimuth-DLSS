import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("resolution_ui", Path(__file__).resolve().parents[1]/"tools"/"analyze_resolution_ui.py")
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

class EvidenceTest(unittest.TestCase):
    def test_marks_and_submit(self):
        log = """SR LIVE_LOSS resolve=1 reason=no_group qpc=5
SR USER_PHASE phase=driving resolveObserved=2 qpc=10 pid=1
UI TRACE_BEGIN window=1 phase=driving firstResolve=3 qpc=10
UI DRAW window=1 row=1 size=1728x720 blend=1 depth=0 ps=abc vs=def list=0x1 recording=7
UI SUBMIT window=1 call=9 list=0x1 recording=7
UI SUBMIT_RETURN call=9 qpc=16 gpuVerified=0
SR LIVE_LOSS resolve=4 reason=bindings qpc=20
SR USER_PHASE phase=menu resolveObserved=4 qpc=30 pid=1
VISIBLE FINAL_GPU_COMPLETE resolve=3 qpc=32
UI TRACE_END window=1 rows=1 dropped=0
SR FINAL_COUNTS candidates=9 routed=4 submitted=4 retiredAllFences=3
"""
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"log.txt"
            p.write_text(log)
            v=mod.analyze(p)
        self.assertEqual(v["status"],"MARKED_OBSERVATIONS")
        self.assertEqual(v["unclassified_events"]["SR LIVE_LOSS"],1)
        self.assertEqual(v["intervals"][0]["reasons"]["SR LIVE_LOSS:bindings"],1)
        self.assertEqual(v["intervals"][1]["events"]["VISIBLE FINAL_GPU_COMPLETE"],1)
        self.assertEqual(v["windows"][0]["recordings_with_return"],1)
        self.assertEqual(v["windows"][0]["draw_groups"][0]["size"],"1728x720")
    def test_no_inferred_driving(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"log.txt"
            p.write_text("SR LIVE_LOSS reason=no_group qpc=10")
            self.assertEqual(mod.analyze(p)["status"],"UNMARKED")

if __name__=="__main__":
    unittest.main()
