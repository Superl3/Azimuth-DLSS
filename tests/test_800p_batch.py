import sys
import tempfile
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from analyze_800p_batch import analyze

class BatchEvidence(unittest.TestCase):
    def test_exact_pairs_and_no_display_claim(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            proxy=root/"proxy.log"; fg=root/"fg.log"
            proxy.write_text(
                "VISIBLE FINAL_SUBMITTED resolve=1\n"
                "VISIBLE FINAL_GPU_COMPLETE resolve=1\n"
                "VISIBLE FINAL_SUBMITTED resolve=2\n"
                "UI NATIVE_FINAL resolve=1 applied=1 replayedDraws=3\n"
                "UI NATIVE_GPU_COMPLETE resolve=1 draws=3 allFences=1 blackSize=3840x1600 whiteSize=3840x1600 composedSize=3840x1600\n"
                "UI NATIVE_GPU_COMPLETE resolve=2 draws=3 allFences=1 blackSize=1920x800 whiteSize=3840x1600 composedSize=3840x1600\n")
            def tag(c):
                return f"FG OWNED_FG_TAG generation=3 call={c} resolve={c} packet={c} token={c} mode=1 result=0 blurPermille=500\n"
            def result(c,mode=1,gen=3):
                return f"FG PRESENT_RESULT generation={gen} call={c} resolve={c} packet={c} token={c} mode={mode} hr=00000000 sdkResult=0 sdkStatus=0 framesSinceQuery=3 consumptionValue=5\n"
            fg.write_text(tag(1)+result(1)+tag(2)+result(2,mode=0)
                          +tag(3)+result(3,gen=4)+tag(4)+tag(4)+result(4))
            v=analyze(proxy,fg)
            self.assertEqual(v["sr_final_pairs"]["unique_pairs"],1)
            self.assertEqual(v["sr_final_pairs"]["unmatched_a"],1)
            self.assertEqual(v["ui_qualified_gpu_rows"],1)
            self.assertEqual(v["ui_sampled_pairs"]["unique_pairs"],1)
            self.assertEqual(v["fg_exact_successful_tag_result_pairs"],1)
            self.assertEqual(v["fg_pairs_reporting_multiple_frames_since_query"],1)
            self.assertEqual(v["fg_matched_tag_blur_permille"],{"500":1})
            self.assertEqual(v["fg_ambiguous_duplicate_keys"],1)
            self.assertFalse(v["actual_display_proof"])
            self.assertFalse(v["nr_to_sr_color_proof"])
    def test_empty_optional_logs(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"proxy.log"
            p.write_text("UI NATIVE_COUNTS applied=0 retired=0 displayVerified=0\n"
                         "UI NATIVE_ROOT_COUNT condition=metadata_incomplete count=8 overlap=1\n"
                         "UI NATIVE_ROOT_COUNT condition=metadata_incomplete count=16 overlap=1\n"
                         "UI NATIVE_ROOT_COUNT condition=window_locked count=12 overlap=1\n")
            v=analyze(p)
            self.assertEqual(v["fg_exact_successful_tag_result_pairs"],0)
            self.assertEqual(v["ui_qualified_gpu_rows"],0)
            self.assertEqual(v["proxy_last"]["UI NATIVE_COUNTS"]["applied"],"0")
            self.assertEqual(v["ui_root_cumulative_last_overlapping"],{"metadata_incomplete":16,"window_locked":12})

if __name__=="__main__":
    unittest.main()
