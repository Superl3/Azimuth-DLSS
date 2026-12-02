import sys
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from verify_d11_owned_log import validate


def fixture(present=False, modes=('copy','producer')):
    rows=[f'D11_BEGIN version=1 framesPerMode=2 present={int(present)} hardware=0 qpcFrequency=10000000']
    for mode in modes:
        rows += [f'D11_ADAPTER mode={mode} hardware=0 name=WARP',f'D11_QUEUES producer=Q1 copy=Q2 output=Q3 produced=F1 snapshot=F2 snapshotOwner={mode} copied=F3 overwritten=F4 consumed=F5']
        for g in (1,2):
            rows.append(f'D11_RESOURCES generation={g} sources=2 logical=3 owned=4 physical={2 if present else 0} committed=1 ui=NOT_PROVIDED')
            if present:rows.append(f'D11_PRESENT_TEST generation={g} before=0 after=0 hr=00000000')
            for f in (2*g-1,2*g):
                t=f*100
                rows.append(f'D11_ACCEPT mode={mode} generation={g} frame={f} slot=0 source={(f-1)%2} logical={(f-1)%3} logicalCut={f*2} producerCut={f*2+1} logicalReturnQpc={t} producerSubmitQpc={t+1} producerSignalQpc={t+2} qpc={t+3}')
                if f%2==0:
                    rows.append(f'D11_DISCARD oldGeneration={g} newGeneration={g+1} frame={f} resize={int(g==1)} hash=1234567890123456')
                    continue
                if present:rows.append(f'D11_REAL_PRESENT generation={g} frame={f} method=Present before=0 after=1 hr=00000000 qpc={t+4}')
                rows.append(f'D11_OUTPUT_SUBMIT generation={g} frame={f} producer={f} snapshot={f} logical={f} overwrite={f} target={f} qpc={t+5}')
                rows.append(f'D11_RETIRED generation={g} frame={f} final=1234567890123456 hudless=1234567890123456 depth=1234567890123456 mv=1234567890123456 camera=1234567890123456 outputCompleted={f} hash=1234567890123456 qpc={t+6}')
        if present:rows.append('D11_PRESENT_TEST generation=3 before=0 after=0 hr=00000000')
        rows.append(f'D11_RESULT mode={mode} adapter=WARP logicalModel=PASS ownedGpu=PASS deferredGpu=PASS physicalPresent={"PASS" if present else "NOT_TESTED"} streamLine=NOT_TESTED fh2=NOT_TESTED actualFG=NOT_ACTIVATED frames=2 logicalReturns=4 discarded=2 staleRejected=2 realPresents={2 if present else 0} presentTests={3 if present else 0} peakSlots=1 mismatches=0 duplicate=0 prematureReuse=0 staleConsumed=0 gpuTimeout=0 deviceRemoved=0 pqSet=0 hash=1234567890123456')
    return rows


class Contract(unittest.TestCase):
    def test_headless(self):
        r=validate(fixture(),2,'WARP','both')
        self.assertEqual(r['actual_dxgi_present'],'NOT_TESTED')
    def test_real_present(self):
        r=validate(fixture(True),2,'WARP','both',True)
        self.assertEqual(r['actual_dxgi_present'],'PASS')
        self.assertEqual(r['physical_scanout'],'NOT_PROVEN')
    def test_missing_output(self):
        with self.assertRaises(ValueError):validate([x for x in fixture() if not x.startswith('D11_OUTPUT_SUBMIT')],2)
    def test_duplicate(self):
        rows=fixture();i=next(i for i,x in enumerate(rows) if x.startswith('D11_RETIRED'));rows.insert(i,rows[i])
        with self.assertRaises(ValueError):validate(rows,2)
    def test_unfinished_snapshot(self):
        with self.assertRaises(ValueError):validate([x.replace('snapshot=1 logical=1','snapshot=0 logical=1') for x in fixture()],2)
    def test_wrong_generation(self):
        with self.assertRaises(ValueError):validate([x.replace('D11_RETIRED generation=2','D11_RETIRED generation=1') for x in fixture()],2)
    def test_nonzero_hresult(self):
        with self.assertRaises(ValueError):validate([x.replace('after=1 hr=00000000','after=1 hr=887a000a') for x in fixture(True)],2)
    def test_different_hash(self):
        rows=fixture();i=next(i for i,x in enumerate(rows) if x.startswith('D11_RETIRED'));rows[i]=rows[i].replace('final=1234567890123456','final=0234567890123456')
        with self.assertRaises(ValueError):validate(rows,2)
    def test_no_gpu_execution_claim_from_empty_log(self):
        with self.assertRaises(ValueError):validate([],2)


if __name__=='__main__':unittest.main()
