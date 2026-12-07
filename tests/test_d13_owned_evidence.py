import sys
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from analyze_d13_owned import analyze,PLANES
def fixture():
    lines=['FG D13_CONFIG requested=1 forceOff=1 maxSamples=3 regularSlots=12',
           'FG OWNER requested=0','FG PRESENT_RESULT mode=0']
    for p in (1,3):
        later=p+1;resolve=p+100;lr=resolve+1
        f=f'generation=3 packet={p} resolve={resolve}'
        l=f'generation=3 packet={later} resolve={lr}'
        r=1000+p;v=r+1
        lines += [f'FG D13_RESERVE {f} pinUntilExit=1 readbacksReady=1',
                  f'FG D13_SNAPSHOT {f} cookie=4 recording={r} gameRecording={r} target=01 ownedFinal=02 ownedHud=03 ownedDepth=04 ownedMV=05 cameraReadback=06 fullColorCopy=1 sampledTiles=3 tileSize=32 ui=NOT_PROVIDED',
                  f'FG D6_FINAL_RECORD {f} cookie=4 nativeRecording={r} routed=1 missing=0']
        for stage in (2,3,4):
            lines.append(f'FG STAGE_SUBMIT {f} stage={stage} nativeRecording={r} gameRecording={r} submit={r}')
        lines += [f'FG D13_VERIFY_RECORD {f} cookie=4 laterPacket={later} laterResolve={lr} recording={v} allInitialStagesDone=1 recorded=1',
                  f'FG D6_FINAL_RECORD {l} cookie=4 nativeRecording={v} routed=1 missing=0',
                  f'FG STAGE_SUBMIT {l} stage=4 nativeRecording={v} gameRecording={v} submit={v}',
                  f'FG D13_VERIFY_SUBMIT {f} laterPacket={later} recording={v} submit={v} value=7']
        for plane,bytes_ in PLANES.items():
            lines.append(f'FG D13_PAYLOAD {f} laterResolve={lr} plane={plane} mapOK=1 equal=1 bytes={bytes_} first=1234567890abcdef second=1234567890abcdef')
        lines.append(f'FG D13_SOURCE_MATCH {f} mapOK=1 equal=1 bytes=12288 original=1234567890abcdef owned=1234567890abcdef')
        lines.append(f'FG D13_COMPLETE {f} cookie=4 laterResolve={lr} verificationRecording={v} verifyFenceDone=1 initialStagesDone=1 payloadSamplesEqual=1 sourceMapOK=1 sourceChanged=1 sourceFirst=1234567890abcdef sourceLater=2234567890abcdef bytes=12288 sampledOnly=1 strictReady=0 mode=0')
    return lines
class Test(unittest.TestCase):
    def good(self,lines):return analyze(lines)['sampled_owned_payload']=='PASS'
    def test_exact(self):self.assertTrue(self.good(fixture()))
    def test_source_unchanged(self):self.assertFalse(self.good([x.replace('sourceChanged=1','sourceChanged=0') for x in fixture()]))
    def test_guide_changed(self):self.assertFalse(self.good([x.replace('plane=depth mapOK=1 equal=1','plane=depth mapOK=1 equal=0') for x in fixture()]))
    def test_unsafe_fg(self):self.assertFalse(self.good(fixture()+['FG PRESENT_TAG mode=1']))
    def test_repeated_later_record(self):self.assertFalse(self.good(fixture()+['FG D13_REJECT generation=3 packet=1 resolve=101 reason=verify_repeated_recording']))
    def test_missing_stage(self):self.assertFalse(self.good([x for x in fixture() if 'stage=3' not in x]))
    def test_stale_generation(self):self.assertFalse(self.good([x.replace('D13_VERIFY_SUBMIT generation=3','D13_VERIFY_SUBMIT generation=2') for x in fixture()]))
    def test_missing_marker(self):self.assertFalse(self.good([x for x in fixture() if 'FG D6_FINAL_RECORD' not in x]))
    def test_initial_source_mismatch(self):self.assertFalse(self.good([x.replace('D13_SOURCE_MATCH','D13_SOURCE_MATCH').replace('original=1234567890abcdef','original=2234567890abcdef') for x in fixture()]))
    def test_one_sample(self):self.assertFalse(self.good(fixture()[:next(i for i,x in enumerate(fixture()) if 'D13_RESERVE generation=3 packet=3' in x)]))
if __name__=='__main__':unittest.main()
