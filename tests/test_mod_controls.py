import unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
class Controls(unittest.TestCase):
    def test_unified_input_thread_never_calls_sdk(self):
        hot=(ROOT/"src/mod_controls.inl").read_text()
        poll=hot.split("static void azhk_poll(",1)[1].split("static DWORD WINAPI",1)[0]
        self.assertIn("azsl_request_runtime(j+1)",poll)
        self.assertIn("dlss_owned_request_sr()",poll)
        self.assertIn("azrp_request_blur_toggle()",poll)
        self.assertIn("azsl_request_status()",poll)
        self.assertIn("if(!foreground)return",poll)
        for forbidden in ("set_options(", "->Present(", "->Wait("):
            self.assertNotIn(forbidden,poll)
        hooks=(ROOT/"src/hooks.c").read_text()
        self.assertIn('#include "mod_controls.inl"',hooks)
        self.assertNotIn("static void poll_owned_hotkeys(",hooks)
    def test_bridge_preserves_runtime_and_blur_history(self):
        bridge=(ROOT/"bridge/streamline_live.cpp").read_text()
        self.assertIn("runtime_requested.compare_exchange_weak",bridge)
        self.assertIn("runtime_applied=requested",bridge)
        self.assertIn('off("user_runtime_change",true)',bridge)
        self.assertIn("menu_gate.user_toggle(generation,qpc(),serial)",bridge)
        self.assertIn("blur_history_compatible",bridge)
        self.assertIn("azslFinalWithBlur",bridge)
        self.assertIn("status_requested.exchange(false)",bridge)
    def test_cutscene_bokeh_opt_in_and_defaults(self):
        trace=(ROOT/"src/visible_trace.inl").read_text()
        preview=(ROOT/"src/preview_capture.inl").read_text()
        replay=(ROOT/"src/postfx_replay.inl").read_text()
        boot=(ROOT/"src/owned_play_bootstrap.inl").read_text()
        bridge=(ROOT/"bridge/streamline_live.cpp").read_text()
        self.assertIn('GetPrivateProfileIntW(L"Play",L"CutsceneSR",0,ini)',boot)
        self.assertIn("if(!azvis_owned_cutscene_sr||!s)return;",trace)
        self.assertIn("bokeh_alias=bit==1&&bokeh_ok",preview)
        self.assertIn("t0_image=azbk_delta_draw(",preview)
        self.assertIn('if(azsl_d61_env(L"FH2_OWNED_CUTSCENE_SR"))',replay)
        self.assertNotIn("AZBK_DELTA_GPU_PROVEN",trace+preview+replay)
        self.assertIn("const bool retain=n==1&&keep[0]==L'1';",bridge)
    def test_old_ini_and_new_template(self):
        boot=(ROOT/"src/owned_play_bootstrap.inl").read_text()
        self.assertIn('L"FrameGeneration",1,ini',boot)
        self.assertIn('L"FH2_OWNED_FG_START"',boot)
        template=(ROOT/"release/azimuth_owned_play.ini").read_text()
        for s in ("Enabled=0","FrameGeneration=0","Multiplier=2","MotionGapTrace=0","MotionBlurScale=1","KeyBlur=0","CutsceneSR=0","AutoFG=0","SRJitter=0","SRReactiveTrace=0"):
            self.assertIn(s,template)
        controls=(ROOT/"release/azimuth_controls.ini").read_text()
        self.assertIn("ToggleBlur=None",controls)
        self.assertIn("FGStatus=None",controls)
if __name__=="__main__":unittest.main()
