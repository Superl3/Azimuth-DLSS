import unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
class Controls(unittest.TestCase):
    def test_input_thread_never_calls_sdk(self):
        hot=(ROOT/"src/mod_controls.inl").read_text()
        poll=hot.split("static void azhk_poll(",1)[1].split("static DWORD WINAPI",1)[0]
        self.assertIn("InterlockedXor(&azhk_pending,AZMOD_TOGGLE_FG)",poll)
        for forbidden in ("azsl_before_controls(", "set_options(", "->Present(", "->Wait("):
            self.assertNotIn(forbidden,poll)
        self.assertIn("if(!foreground){InterlockedExchange(&azhk_pending,0);return;}",poll)
    def test_pause_guard_precedes_output_and_tag(self):
        bridge=(ROOT/"bridge/streamline_live.cpp").read_text()
        before=bridge.split("static int before_present(",1)[1].split("AZEXPORT int __cdecl azslBeforePresent(",1)[0]
        self.assertLess(before.index("if(user_controls&&!user_fg_requested)"),before.index("copy_owned_output("))
        self.assertLess(before.index("if(user_controls&&!user_fg_requested)"),before.index("tag_owned_frame("))
        self.assertIn('menu_suspend(next?"user_fg_resume":"user_fg_pause",true)',before)
        self.assertIn("discard_deferred_pending();d9_window(false);",before)
        self.assertIn("return before_present(sc,flags,call,0);",bridge)
        self.assertNotIn("->Wait(",before)
    def test_old_ini_and_new_template(self):
        boot=(ROOT/"src/owned_play_bootstrap.inl").read_text()
        self.assertIn('L"FrameGeneration",L"1"',boot)
        self.assertIn('L"FH2_OWNED_USER_CONTROLS",L"1"',boot)
        template=(ROOT/"release/azimuth_owned_play.ini").read_text()
        self.assertIn("Enabled=0",template)
        self.assertIn("FrameGeneration=0",template)
        self.assertIn("Multiplier=2",template)
if __name__=="__main__":unittest.main()
