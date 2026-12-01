import unittest
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from analyze_fh2_copy_versions import analyze


def fixture(packet='8'):
    # CPU Copy Execute/Wait can precede the producer Submit/Signal.
    g='generation=3'
    return [
        f'FG D5_EXECUTE execute=1 {g} strictSubmit=1 queue=P queueId=1 qpcBegin=52 qpcEnd=53',
        f'FG TRANSFER_RECORD attempt=1 execute=1 recording=10 {g} queue=P plannedSubmit=1',
        'FG TRANSFER_OP attempt=1 ordinal=1 method=DrawInstanced dstCookie=4 kind=0',
        f'FG TRANSFER_OP attempt=1 ordinal=2 method=NativeHDRFinal dstCookie=4 kind=4 packet={packet}',
        f'FG D6_FINAL_RECORD {g} nativeRecording=10 gameRecording=20 resolve=7 cookie=4 packet={packet} afterOp=2 routed=1 missing=0 packetMatches=1 qpc=51',
        f'FG D6_FINAL_EXECUTE attempt=1 execute=1 recording=10 {g} recordGeneration=3 gameRecording=20 resolve=7 cookie=4 packet={packet} afterOp=2 routed=1 missing=0 repeatOrUnknown=0',
        f'FG FINAL_RECORD {g} nativeRecording=10 gameRecording=20 resolve=7 cookie=4 packet={packet} hudless=1',
        *[f'FG STAGE_SUBMIT {g} packet={packet} stage={k} resolve=7 nativeRecording=10 gameRecording=20 submit=1 queue=P' for k in (2,3,4)],
        f'FG D5_EXECUTE execute=2 {g} strictSubmit=2 queue=C queueId=2 qpcBegin=50 qpcEnd=51',
        f'FG TRANSFER_RECORD attempt=2 execute=2 recording=12 {g} queue=C plannedSubmit=2',
        'FG TRANSFER_OP attempt=2 ordinal=1 method=Transition dstCookie=1 kind=0 a=0 b=1024 c=4294967295',
        'FG TRANSFER_OP attempt=2 ordinal=2 method=CopyResource dstCookie=1 srcCookie=4 kind=5',
        'FG D6_LIST attempt=2 origin=1 lifetimeMatch=1 liveLifetimeId=9 openSeen=1 closeSeen=1 ops=2 closedOps=2 overflow=0',
        f'FG TRANSFER_SYNC method=Wait {g} queueId=2 fenceId=1 value=4 hr=00000000 internal=0 qpcBegin=48 qpcEnd=49',
        f'FG TRANSFER_SYNC method=Signal {g} queueId=1 fenceId=1 value=4 hr=00000000 internal=0 qpcBegin=54 qpcEnd=55',
        f'FG D5_FENCE {g} execute=2 submit=2 queueId=2 fenceId=9 target=1 signalOK=1 qpc=56',
        f'FG D5_FENCE_DONE {g} execute=2 submit=2 queueId=2 fenceId=9 target=1 completed=1 deviceRemoved=0 qpc=70',
        f'FG D5_PRESENT {g} call=31 queueId=2 cookie=1 qpc=60',
        'FG PRESENT_RESULT call=31 hr=00000000 qpc=61',
        f'FG D5_EXECUTE execute=3 {g} strictSubmit=3 queue=P queueId=1 qpcBegin=80 qpcEnd=81',
        f'FG TRANSFER_RECORD attempt=3 execute=3 recording=13 {g} queue=P plannedSubmit=3',
        'FG TRANSFER_OP attempt=3 ordinal=1 method=ClearRTV dstCookie=4 kind=0',
    ]


class Contract(unittest.TestCase):
    def check(self, lines, expected):
        r=analyze(lines)
        self.assertEqual(r['counts'],{expected:1})
        self.assertFalse(r['strict_lineage'])
        self.assertFalse(r['actual_fg_proven'])
        return r
    def test_wait_before_signal_and_later_completion(self):
        r=self.check(fixture(),'observed_candidate')
        self.assertEqual(r['observed_candidate_timing']['copy_completion_polled_before_present'],0)
    def test_marker_and_producer_cutoff(self):
        r=self.check(fixture(),'observed_candidate')
        self.assertEqual(r['observed_candidate_timing']['producer_calls_observed_before_present'],1)
        late=[l.replace('packetMatches=1 qpc=51','packetMatches=1 qpc=62') for l in fixture()]
        r=self.check(late,'observed_candidate')
        self.assertEqual(r['observed_candidate_timing']['final_marker_before_present'],0)
        self.assertEqual(r['observed_candidate_timing']['producer_calls_observed_before_present'],0)
        missing=[l.replace('packetMatches=1 qpc=51','packetMatches=1') for l in fixture()]
        r=self.check(missing,'observed_candidate')
        self.assertEqual(r['observed_candidate_timing']['final_marker_before_present'],0)
    def test_persistent_fence_values(self):
        rows=[l.replace('fenceId=9 target=1 completed=1','fenceId=9 target=9 completed=10').replace('fenceId=9 target=1 signalOK=1','fenceId=9 target=9 signalOK=1') for l in fixture()]
        self.check(rows,'observed_candidate')
        self.check([l.replace('target=9 completed=10','target=8 completed=10') for l in rows],'copy_completion_unknown')
    def test_untagged(self):
        self.check(fixture('0'),'untagged_source_version')
    def test_unmarked_last_write(self):
        self.check([l for l in fixture() if not l.startswith('FG D6_FINAL_EXECUTE')],'last_write_has_no_unique_final_marker')
    def test_write_after_marker(self):
        self.check(fixture()+['FG TRANSFER_OP attempt=1 ordinal=3 method=ClearRTV dstCookie=4 kind=0'],'write_after_final_marker')
    def test_next_write_before_completion(self):
        self.check([l.replace('qpcBegin=80 qpcEnd=81','qpcBegin=65 qpcEnd=66') for l in fixture()],'source_overwrite_or_order_unknown')
    def test_no_next_write(self):
        self.check(fixture()[:-3],'next_source_write_unknown')
    def test_missing_fence_completion(self):
        self.check([l for l in fixture() if not l.startswith('FG D5_FENCE_DONE')],'copy_completion_unknown')
    def test_repeated_copy_closed_contract_mismatch(self):
        self.check([l.replace('closedOps=2','closedOps=3') for l in fixture()],'copy_contract_unknown')
    def test_missing_present_return(self):
        self.check([l for l in fixture() if not l.startswith('FG PRESENT_RESULT')],'present_return_unknown')


if __name__=='__main__':
    unittest.main()
