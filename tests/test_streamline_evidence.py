import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from analyze_streamline_live import analyze

def frame(resolve, packet, token, reset, count, generation=3):
    f = f"resolve={resolve} packet={packet} generation={generation}"
    return [
        f"FG FINAL_RECORD {f} nativeRecording=7 cookie=100 hudless=1",
        *[f"FG STAGE_SUBMIT {f} stage={s} nativeRecording=7 submit=8 queue=0x1" for s in (2,3,4)],
        f"FG COPY resolve={resolve} generation={generation} srcCookie=100 dstCookie=200 nativeRecording=9 submit=10 queue=0x1 proven=1",
        f"FG PRESENT_TAG call={resolve} {f} token={token} reset={reset} mode=1 bufferCookie=200 transferRecording=9 submit=10 queue=0x1 result=0",
        f"FG PRESENT_RESULT call={resolve} resolve={resolve} token={token} reset={reset} mode=1 hr=00000000 sdkResult=0 sdkStatus=0 framesSinceQuery={count} consumptionValue=1",
    ]

class Evidence(unittest.TestCase):
    def test_reset_and_next(self):
        r=analyze(frame(1,1,1,1,1)+frame(2,2,2,0,2))
        self.assertEqual(r["valid_lineage_and_sdk"],2)
        self.assertEqual(r["sdk_multiple_frame_candidates"],1)
        self.assertFalse(r["actual_display_proof"])
    def test_wrong_copy(self):
        f=frame(1,1,1,1,1)
        f[4]=f[4].replace("proven=1","proven=0")
        self.assertEqual(analyze(f)["valid_lineage_and_sdk"],0)
    def test_wrong_queue(self):
        f=frame(1,1,1,1,1)
        f[4]=f[4].replace("queue=0x1","queue=0x2")
        self.assertEqual(analyze(f)["valid_lineage_and_sdk"],0)
    def test_reset_gap(self):
        r=analyze(frame(1,1,1,1,1)+frame(3,3,3,1,2))
        self.assertEqual(r["sdk_multiple_frame_candidates"],0)
    def test_sdk_count_not_proof(self):
        r=analyze(frame(1,1,1,1,2))
        self.assertEqual(r["sdk_multiple_frame_candidates"],0)
        self.assertFalse(r["actual_display_proof"])
class RegressionIsolationContract(unittest.TestCase):
    def test_no_cpu_fence_signal_hook(self):
        root=Path(__file__).resolve().parents[1]
        probe=(root/"bridge/streamline_transfer_probe.inl").read_text()
        checks=(root/"bridge/streamline_vtable_check.cpp").read_text()
        self.assertNotIn("probe_cpu_fence_hook",probe)
        self.assertNotIn("probe_cpu_signal(",probe)
        self.assertNotIn("SLOT(ID3D12Fence,Signal,10)",checks)
    def test_opt_in_and_observation_only(self):
        root=Path(__file__).resolve().parents[1]
        bridge=(root/"bridge/streamline_live.cpp").read_text()
        proxy=(root/"src/preview_capture.inl").read_text()
        probe=(root/"bridge/streamline_transfer_probe.inl").read_text()
        self.assertIn("probe_final_write_enabled=false,probe_live_list_read_enabled=false",bridge)
        self.assertIn('probe_final_write_enabled=env(L"FH2_D61_FINAL_WRITE")',bridge)
        self.assertIn('probe_live_list_read_enabled=env(L"FH2_D61_LIVE_LIST_READ")',bridge)
        self.assertIn("if(!probe_final_write_enabled||!initialized",bridge)
        self.assertEqual(proxy.count("azsl_d61_final_write&&azsl_observe_final"),1)
        self.assertEqual(proxy.count("if(observe_fg_final){"),2)
        self.assertIn("0x577d52ef:0xa93721c4",proxy)
        self.assertIn("if(probe_live_list_read_enabled){",probe)
        self.assertIn("if(!p||p->probe_only||p->bad",bridge)

class NonblockingContract(unittest.TestCase):
    def test_bridge_has_no_new_queue_wait(self):
        root=Path(__file__).resolve().parents[1]
        bridge=(root/"bridge/streamline_live.cpp").read_text()
        self.assertNotIn("->Wait(",bridge)
        self.assertNotIn("wait_submitted(",bridge)
        self.assertIn("azfg::submitted_ready(true,q==producer",bridge)
        self.assertIn("v.submit==sub||submitted_input_ready(q,v.fence,v.queue)",bridge)
        self.assertIn("submitted_input_ready(present_queue.Get(),p->core.fence,p->core.queue)",bridge)
        self.assertIn("submitted_input_ready(present_queue.Get(),p->final.fence,p->final.queue)",bridge)
        self.assertIn("if(!p->camera.fence.done())",bridge)
    def test_swapchain_observation_lock_boundary(self):
        root=Path(__file__).resolve().parents[1]
        bridge=(root/"bridge/streamline_live.cpp").read_text()
        output=(root/"bridge/streamline_owned_output.inl").read_text()
        refresh=bridge.split("bool refresh_chain(",1)[1].split("\n}",1)[0]
        self.assertIn("metadata_depth!=1",refresh)
        self.assertIn("azchain::observe_unlocked(g,metadata_depth",refresh)
        self.assertIn("chain_current(q.stamp)",refresh)
        self.assertIn("q.chain.Get()!=chain_interface",refresh)
        self.assertIn("q.physical_requested=(verify_physical_output||sr_only_dynamic.load())&&physical_generation!=generation",refresh)
        self.assertIn("sr_resolution_ready.store(matches&&chain_cached&&physical_generation==generation&&managed_color_ready())",refresh)
        self.assertIn("sr_resolution_ready.store(false)",bridge.split("void invalidate_chain_cache()",1)[1].split("}",1)[0])
        # SR-only still requires the same unlocked query/stamp boundary, not a new wait.
        self.assertIn("if((uav||sr_only_dynamic.load())&&q.physical_requested)query_physical_buffers",bridge)
        self.assertNotIn("->GetBuffer(",output)
        self.assertNotIn("->GetDesc1(",output)
        self.assertNotIn("->QueryInterface(",output)
        before=bridge.split("azslBeforePresent(",1)[1].split("azslAfterPresent(",1)[0]
        self.assertLess(before.index("ChainQuery chain_query"),before.index("TraceGuard g"))
        self.assertIn('off("chain_query_invalid")',before)
        self.assertNotIn("->GetBuffer(",before)
        self.assertNotIn("->GetDesc1(",before)
    def test_controls_do_not_arm_fg(self):
        root=Path(__file__).resolve().parents[1]
        bridge=(root/"bridge/streamline_live.cpp").read_text()
        probe=(root/"bridge/streamline_transfer_probe.inl").read_text()
        self.assertIn("initialized=!probe_managed_only&&ensure_hooks()",bridge)
        self.assertIn("if(probe_managed_only||sc!=managed",bridge)
        self.assertIn('if(probe_light_observe){off("light_probe_only");return 1;}',bridge)
        self.assertIn("uav_probe&&probe_timeline_enabled",bridge)
        self.assertIn("slot->identity!=q",bridge)
        self.assertIn("std::lock_guard<std::mutex> g(patch_lock)",bridge)
        self.assertIn("descriptorWork=0",probe)
        self.assertIn('burst_requested=read_on_physical_writer&&env(L"FH2_DEFERRED_FG_BURST")',bridge)
        self.assertIn("const bool burst=burst_requested&&!burst_cancelled&&continuity&&qualified&&",bridge)
        self.assertIn('if(observe_deferred_output){menu_suspend("managed_shape_changed",true);off("owned_fg_shape_changed");return 1;}',bridge)
        self.assertIn("if(!probe_final_write_enabled||!menu_gate.frequency)burst_cancelled=true",bridge)
        self.assertIn('if(!menu_permit()){',bridge)
        self.assertIn('off("owned_fg_transition_inhibit")',bridge)
        self.assertIn("options.numFramesToGenerate=azplay::generated(owned_multiplier)",bridge)
        self.assertIn("burst_budget()&&owned_output_preflight()&&mfg_ready()",bridge)
        self.assertIn("!owned_play_mode&&(probe_record_capped||probe_sync_capped||probe_execute_capped)",probe)
        self.assertIn("if(!detail)return live",probe)
        self.assertIn('menu_gate.invalidate_transition(generation,serial)',bridge)

class OwnedSnapshotContract(unittest.TestCase):
    def test_d13_opt_in_and_off_guards(self):
        root=Path(__file__).resolve().parents[1]
        bridge=(root/"bridge/streamline_live.cpp").read_text()
        probe=(root/"bridge/streamline_owned_probe.inl").read_text()
        self.assertIn('probe_owned_enabled=env(L"FH2_D13_OWNED_SNAPSHOT")',bridge)
        self.assertIn("if(probe_owned_enabled||observe_deferred_output)enabled=false",bridge)
        self.assertIn('observe_deferred_output=env(L"FH2_DEFERRED_OUTPUT_OBSERVE")&&!probe_owned_enabled&&!probe_managed_only',bridge)
        self.assertIn('if(probe_owned_enabled){off("d13_snapshot_only");return 1;}',bridge)
        self.assertIn("return (probe_owned_enabled||observe_deferred_output)?uav_probe:",bridge)
        self.assertIn("slots+d13_max_samples",bridge)
        self.assertIn("for(unsigned i=0;i<slots;++i)",bridge)
        self.assertIn("for(unsigned i=slots;i<deferred_begin;++i)",bridge)
        self.assertIn("deferred_begin+reserved_deferred_slots",bridge)
        self.assertIn("(!p.owned_output||p.owned_output.done())&&(!p.tagged||(p.consumption&&p.consumption.done()))",bridge)
        self.assertIn("d13_inputs_done(*old)",probe)
        self.assertIn("s.verify_fence.done()",probe)
        self.assertIn("s.verify_retired",probe)
        for forbidden in ("->Wait(","ExecuteCommandLists(","->Signal(","new_token(","set_tag(","set_options(","->Present("):
            self.assertNotIn(forbidden,probe)
if __name__=="__main__":
    unittest.main()
