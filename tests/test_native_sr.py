import unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def read(p): return (ROOT/p).read_text(encoding="utf-8")
class NativeSR(unittest.TestCase):
    def test_startup_decoupling(self):
        boot=read("src/owned_play_bootstrap.inl")
        self.assertIn('L"PresentationMode",L"ManagedFG"',boot)
        self.assertIn('selected==AZP_MANAGED_FG&&',boot)
        self.assertIn('L"FH2_STREAMLINE_CHAIN_PROBE",azp_native_sr()?NULL:sidecar',boot)
        self.assertIn('managed_only[i],azp_native_sr()?L"0":L"1"',boot)
        self.assertIn('azp_fg_start(selected,fg_start)',boot)
        sl=read("src/streamline_live.inl")
        probe=sl.split("static int azsl_chain_probe(",1)[1]
        self.assertLess(probe.index("!azp_managed_allowed(azp_mode)"),probe.index("LoadLibraryExW"))
        self.assertIn("return azp_managed_allowed(azp_mode)&&azsl_managed_chain",sl)
        self.assertIn("return !azp_sr_only&&azp_managed_allowed(azp_mode)&&(!azsl_lean_fg",sl)
    def test_native_present_never_calls_sidecar(self):
        src=read("src/present_trace.inl")
        for name,call in (("azdx_present(", "original(sc,sync,flags)"),("azdx_present1(", "original(sc,sync,flags,params)")):
            body=src.split("static HRESULT STDMETHODCALLTYPE "+name,1)[1]
            native=body.split("if(azp_native_sr()){",1)[1].split("unsigned long long id=azdx_begin",1)[0]
            self.assertEqual(native.count(call),1)
            self.assertIn("azn_present_end(sc,generation,hr)",native)
            for forbidden in ("azsl_before(","azsl_after(","azsl_owned_physical("):
                self.assertNotIn(forbidden,native)
        s=read("src/native_sr_dxgi.inl")
        self.assertIn("rd.Width==3840&&rd.Height==1600",s)
        self.assertIn("ID3D12Resource_Release(r)",s)
        self.assertIn("azt_life_get(r)",s)
        self.assertIn("azt_life_drop(life)",s)
        self.assertIn("if(hr==S_OK)v=azn_sample(sc)",s)
    def test_controls_and_sr_final_gates(self):
        controls=read("src/mod_controls.inl")
        self.assertIn("native_sr_requires_ManagedFG",controls)
        self.assertIn("if(managed)azsl_request_runtime(j+1)",controls)
        self.assertIn("if(i==HK_SR)dlss_owned_request_sr()",controls)
        self.assertIn("azrp_request_blur_toggle()",controls)
        self.assertIn("!azp_native_sr()",read("src/visible_sr.inl").split("azvis_fg_probe=",1)[1].split(";",1)[0])
        self.assertIn("dlss_sr_play_mode()||azp_native_sr()",read("src/fg_trace.inl"))
        p=read("src/preview_capture.inl")
        self.assertIn("azn_note_direct(identity,target_id,resolve)",p)
        self.assertEqual(p.count("azn_target_ok((uintptr_t)target,target_id)"),2)
        self.assertIn("reason=downstream_native_final_not_proven",p)
        h=read("src/hooks.c")
        self.assertIn("azp_native_sr()&&dlss_owned_sr_active()&&!azn_work_requested()",h)
        self.assertIn("aznp_recent_target(prior",h)
        self.assertEqual(h.count("&&azn_work_requested()) record_mv_pass"),2)
if __name__=="__main__":unittest.main()
