"""Cross-session source wiring; real policy and D3D12 tests run separately."""
from pathlib import Path
import configparser
import unittest

ROOT=Path(__file__).resolve().parents[1]
def read(p):return (ROOT/p).read_text(encoding="utf-8")
def body(s, marker, end):
    return s.split(marker,1)[1].split(end,1)[0]

class Integration(unittest.TestCase):
    def test_safe_owned_defaults_and_wiring(self):
        ini=configparser.ConfigParser()
        ini.read(ROOT/"release/azimuth_owned_play.ini",encoding="utf-8")
        boot=read("src/owned_play_bootstrap.inl")
        self.assertEqual(ini["Play"]["ProducerGPUWait"],"0")
        self.assertIn('L"ProducerGPUWait",0,ini',boot)
        self.assertIn('L"ReplaceNativePostFX",0,ini',boot)
        self.assertIn('L"PerformanceProfile",0,ini',boot)
        self.assertIn('L"ReplaceNativeFinal",perf!=0,ini',boot)
        self.assertIn('L"ResourcePool",perf!=0,ini',boot)
        self.assertIn('L"FenceReuse",pool,ini',boot)
        options={
            "FreezeTrace":"FH2_FREEZE_TRACE","ProducerGPUWait":"AZIMUTH_DEBUG_PRODUCER_GPU_WAIT",
            "FenceReuse":"FH2_FENCE_REUSE","SnapshotReuse":"FH2_SNAPSHOT_REUSE",
            "HDRHeapReuse":"FH2_HDR_HEAP_REUSE","DirectOutputReuse":"FH2_DIRECT_OUTPUT_REUSE",
            "SceneCopyLineage":"FH2_SCENE_COPY_LINEAGE","MotionRecordingGate":"FH2_MOTION_RECORDING_GATE",
            "HUDDeltaFastPath":"FH2_HUD_DELTA_FAST_PATH","HUDPrecomputeFP16":"FH2_HUD_PRECOMPUTE_FP16",
            "PostFXAreaDownsample":"FH2_POSTFX_AREA_DOWNSAMPLE","ShaderDisasm":"AZIMUTH_DEBUG_SHADER_DISASM",
            "MotionBlurExactOff":"FH2_POSTFX_BLUR_EXACT_OFF"}
        source="\n".join(p.read_text(encoding="utf-8",errors="replace") for p in (ROOT/"src").glob("*") if p.is_file() and p.name!="owned_play_bootstrap.inl")
        for key,env in options.items():
            self.assertEqual(boot.count('L"'+key+'"'),1,key)
            self.assertIn('SetEnvironmentVariableW(L"'+env+'"',boot)
            self.assertIn(env,source)
        pv=read("src/preview_capture.inl")
        self.assertIn("azp_native_sr()&&azpv_replace_postfx",pv)
        self.assertIn("azpv_source_defer(b->life,value,b->recording,recording,b->queue!=0,azpv_gpu_wait)",pv)

    def test_native_boundary_trace_and_generation(self):
        s=read("src/present_trace.inl")
        for fn,kind,call in (("azdx_present(","AZFT_PRESENT","original(sc,sync,flags)"),
                             ("azdx_present1(","AZFT_PRESENT1","original(sc,sync,flags,params)")):
            b=body(s,"static HRESULT STDMETHODCALLTYPE "+fn,"unsigned long long id=azdx_begin")
            native=b.split("if(azp_native_sr()){",1)[1]
            self.assertLess(native.index("azft_begin("+kind+","),native.index(call))
            self.assertLess(native.index(call),native.index("azft_end(forward,hr)"))
            self.assertIn("azn_present_end(sc,generation,hr)",native)
            self.assertIn("azft_end(outer,hr)",native)
            self.assertNotIn("azsl_before(",native)
            self.assertNotIn("azsl_after(",native)
        for fn in ("azdx_resize(","azdx_resize1(","azdx_color(","azdx_fullscreen(","azdx_resize_target("):
            b=body(s,"static HRESULT STDMETHODCALLTYPE "+fn,"\n}")
            self.assertLess(b.index("azn_change_begin("),b.index("HRESULT hr=original"))
            self.assertLess(b.index("HRESULT hr=original"),b.index("azn_change_end("))
            self.assertIn("azft_end(",b)
        self.assertIn("fullscreen&&fullscreen3&&target&&target3",s)
        self.assertNotIn("azdx_native_fullscreen",s)

    def test_recording_reset_and_unknown_hazard(self):
        h=read("src/hooks.c")
        reset=body(h,"static HRESULT STDMETHODCALLTYPE hook_Reset(","static HRESULT STDMETHODCALLTYPE hook_Close(")
        self.assertLess(reset.index("HRESULT hr=real_Reset"),reset.index("if(SUCCEEDED(hr))"))
        success=body(reset,"if(SUCCEEDED(hr))","}else if(mt_enabled())")
        for token in ("sr_trace_reset(cl)","azlist_attach(cl)","s->direct_recording=","preview_reset(cl)"):
            self.assertIn(token,success)
        self.assertIn("azft_end(outer,hr)",reset)
        for fn in ("hook_DrawInstanced(","hook_DrawIndexedInstanced("):
            b=body(h,"static void STDMETHODCALLTYPE "+fn,"ID3D12PipelineState *variant = NULL;")
            self.assertIn("sr_trace_write(cl,NULL);",b)
            self.assertNotIn("if(azc_scene_enabled)sr_trace_write",b)
        self.assertEqual(h.count("azperf_compact_owned())) return;"),2)
        self.assertIn('#include "list_state_registry.inl"',h)

    def test_failed_mv_producer_never_reuses_unconsumed_generation(self):
        h=read("src/hooks.c")
        for fn,nextfn in (("record_mv_pass(","record_mv_pass_indexed("),
                          ("record_mv_pass_indexed(","azprod_note_mv(")):
            b=body(h,"static void "+fn,"static void "+nextfn)
            self.assertLess(b.index("mv_latest_recorded=0;"),b.index("ensure_mv(w, h)"))
            self.assertLess(b.index("ensure_mv(w, h)"),b.index("mv_latest_recorded=1;"))
            self.assertIn("mv_invalidate_owned();",b)
        self.assertEqual(h.count("else mv_invalidate_owned();"),2)
        b=body(h,"static void run_dlss(","static void STDMETHODCALLTYPE hook_DrawInstanced(")
        self.assertLess(b.index("AcquireSRWLockShared(&mv_lock)"),b.index("if(!mv_tex ||"))
        self.assertIn("dlss_owned_runtime_supported()&&!mv_latest_recorded",b)
        self.assertLess(b.index("if(!mv_tex ||"),b.index("int ok = dlss_run"))
        c=body(h,"static void count_frame(","static void sr_trace_geometry(")
        self.assertLess(c.index("if(dlss_owned_runtime_supported())return;"),c.index("AcquireSRWLockExclusive"))

    def test_ci_retains_independent_tests_and_reader(self):
        ci=read(".github/workflows/sr-build.yml")
        for name in ("test_freeze_trace.c","test_freeze_trace_reader.py",
                     "test_streamline_lifetime_warp.cpp","test_fh2_input_lineage_policy.c",
                     "test_native_sr_policy.c","test_native_sr.py","test_postfx_compiler.c",
                     "test_d_visual_quality.py","test_list_state_registry.c","test_e_integration.py",
                     "tools/read_freeze_trace.py"):
            self.assertIn(name,ci)

if __name__=="__main__":unittest.main()
