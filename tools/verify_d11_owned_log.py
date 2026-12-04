#!/usr/bin/env python3
"""Validate D11 standalone execution evidence, not FH2/Streamline eligibility."""
import argparse
import collections
import json
import re
from pathlib import Path

REMOVED = (1 << 64) - 1


def require(condition, message):
    if not condition:
        raise ValueError(message)


def fields(line):
    return dict(re.findall(r'(\w+)=([^\s]+)', line))


def num(row, key):
    return int(row[key])


def by_frame(rows, event):
    out = {}
    for pos, row in rows:
        frame = num(row, 'frame')
        require(frame not in out, f'{event}: duplicate frame {frame}')
        out[frame] = (pos, row)
    return out


def validate(lines, min_frames=1000, expect_adapter=None, expect_mode=None, require_present=False):
    runs = {}
    begin = None
    mode = None
    for pos, line in enumerate(lines):
        if not line.startswith('D11_'):
            continue
        event = line.split()[0]
        row = fields(line)
        require(event not in {'D11_FAIL', 'D11_TIMEOUT', 'D11_HASH_MISMATCH', 'D11_HRESULT'}, line)
        if event == 'D11_BEGIN':
            require(begin is None, 'multiple run headers')
            begin = row
        elif event == 'D11_ADAPTER':
            mode = row['mode']
            require(mode in {'copy', 'producer'} and mode not in runs, 'invalid or repeated mode')
            runs[mode] = collections.defaultdict(list)
        if mode is not None:
            runs[mode][event].append((pos, row))
    require(begin is not None and runs, 'missing D11 run header or adapter')
    frames = num(begin, 'framesPerMode')
    present = num(begin, 'present') == 1
    require(frames >= min_frames and num(begin, 'qpcFrequency') > 0, 'insufficient frames or QPC')
    require(not require_present or present, 'real Present was not requested')
    if expect_mode:
        require(set(runs) == ({'copy', 'producer'} if expect_mode == 'both' else {expect_mode}), 'unexpected modes')
    reports = {}
    for mode, ev in runs.items():
        def single(name):
            require(len(ev[name]) == 1, f'{mode}: missing/repeated {name}')
            return ev[name][0][1]
        adapter = single('D11_ADAPTER')
        q = single('D11_QUEUES')
        require(len({q[k] for k in ('producer','copy','output')}) == 3, 'queue alias')
        require(len({q[k] for k in ('produced','snapshot','copied','overwritten','consumed')}) == 5, 'fence alias')
        require(q['snapshotOwner'] == mode, 'wrong snapshot queue')
        result = single('D11_RESULT')
        require(result['adapter'] == ('RTX4080' if num(adapter,'hardware') else 'WARP'), 'adapter result mismatch')
        require(not expect_adapter or result['adapter'] == expect_adapter, 'unexpected adapter')
        require(num(adapter,'hardware') == num(begin,'hardware'), 'adapter mode mismatch')
        require(all(result[k] == 'PASS' for k in ('ownedGpu','logicalModel','deferredGpu')), 'GPU or model not passed')
        require(result['physicalPresent'] == ('PASS' if present else 'NOT_TESTED'), 'wrong physical verdict')
        require(result['streamLine'] == result['fh2'] == 'NOT_TESTED' and result['actualFG'] == 'NOT_ACTIVATED', 'overclaimed integration')
        a = by_frame(ev['D11_ACCEPT'], 'ACCEPT')
        o = by_frame(ev['D11_OUTPUT_SUBMIT'], 'OUTPUT_SUBMIT')
        r = by_frame(ev['D11_RETIRED'], 'RETIRED')
        d = by_frame(ev['D11_DISCARD'], 'DISCARD')
        p = by_frame(ev['D11_REAL_PRESENT'], 'REAL_PRESENT')
        expected = set(range(1, frames+3))
        discarded = {frames//2+1, frames+2}
        require(set(a)==expected and set(d)==discarded and set(o)==set(r)==expected-discarded, 'missing/extra frame')
        require(list(a)==sorted(a) and list(o)==sorted(o) and list(r)==sorted(r), 'out-of-order frame')
        require(set(p)==(set(o) if present else set()), 'missing or invented real Present')
        require(list(p)==sorted(p), 'out-of-order real Present')
        require(len(ev['D11_RESOURCES'])==2, 'generation resources not reallocated')
        for _, res in ev['D11_RESOURCES']:
            require(num(res,'sources')==2 and num(res,'logical')==3 and num(res,'owned')==4 and num(res,'physical')==(2 if present else 0) and num(res,'committed')==1 and res['ui']=='NOT_PROVIDED', 'resource shape mismatch')
        occupied = {}
        events = [(pos,'accept',frame,row) for frame,(pos,row) in a.items()]+[(pos,'retire',frame,row) for frame,(pos,row) in r.items()]+[(pos,'discard',frame,row) for frame,(pos,row) in d.items()]
        frame_to_slot = {}
        peak = 0
        for _, kind, f, row in sorted(events):
            if kind=='accept':
                slot=num(row,'slot')
                require(0<=slot<4 and slot not in occupied, 'premature slot reuse')
                occupied[slot]=f
                frame_to_slot[f]=slot
                peak=max(peak,len(occupied))
            else:
                slot=frame_to_slot[f]
                require(occupied.pop(slot,None)==f, 'bad retirement ownership')
        require(not occupied and peak==num(result,'peakSlots'), 'slot accounting mismatch')
        for f, (ap, ar) in a.items():
            gen=1 if f<=frames//2+1 else 2
            require(num(ar,'generation')==gen and num(ar,'logical')==(f-1)%3 and num(ar,'source')==(f-1)%2, 'wrong generation/index')
            require(num(ar,'logicalCut')<num(ar,'producerCut'), 'producer before logical return')
            require(0<num(ar,'logicalReturnQpc')<=num(ar,'producerSubmitQpc')<=num(ar,'producerSignalQpc')<=num(ar,'qpc'), 'bad CPU order')
            if f in discarded:
                dp, dr=d[f]
                require(ap<dp and num(dr,'oldGeneration')==gen and num(dr,'newGeneration')==gen+1 and num(dr,'resize')==(1 if gen==1 else 0), 'bad stale discard')
                continue
            op, ore=o[f];rp, rr=r[f]
            require(ap<op<rp and num(ore,'generation')==num(rr,'generation')==gen, 'bad output generation/order')
            for k in ('producer','snapshot','logical','overwrite'):
                require(f<=num(ore,k)<REMOVED, f'{k} fence not complete')
            require(num(ore,'target')==f and f<=num(rr,'outputCompleted')<REMOVED, 'output retirement not complete')
            require(num(ar,'qpc')<=num(ore,'qpc')<=num(rr,'qpc'), 'bad output QPC order')
            for k in ('final','hudless','depth','mv','camera','hash'):
                require(re.fullmatch(r'[0-9a-fA-F]{16}',rr[k]), f'missing {k} hash')
            if present:
                pp, pr=p[f]
                require(ap<pp<op and num(pr,'generation')==gen and int(pr['hr'],16)==0 and {num(pr,'before'),num(pr,'after')}=={0,1}, 'invalid real Present')
        tests=ev['D11_PRESENT_TEST']
        require(len(tests)==(3 if present else 0), 'wrong TEST Present count')
        for _, t in tests:
            require(int(t['hr'],16)==0 and num(t,'before')==num(t,'after'), 'DXGI_TEST advanced index')
        require(num(result,'frames')==frames and num(result,'logicalReturns')==frames+2 and num(result,'discarded')==num(result,'staleRejected')==2 and num(result,'realPresents')==(frames if present else 0) and num(result,'presentTests')==len(tests), 'result count mismatch')
        for k in ('mismatches','duplicate','prematureReuse','staleConsumed','gpuTimeout','deviceRemoved'):
            require(num(result,k)==0,f'nonzero {k}')
        reports[mode]={'frames':frames,'logical_returns':frames+2,'discarded':2,'peak_slots':peak,'real_presents':len(p),'pq_set':num(result,'pqSet'),'hash':result['hash'],'payload_hashes':{f:[r[f][1][k] for k in ('final','hudless','depth','mv','camera','hash')] for f in r}}
    if set(reports)=={'copy','producer'}:
        require(reports['copy']['payload_hashes']==reports['producer']['payload_hashes'] and reports['copy']['hash']==reports['producer']['hash'], 'snapshot modes differ')
    for report in reports.values():
        del report['payload_hashes']
    return {'standalone_owned_gpu':'PASS','logical_present_model':'PASS','deferred_gpu_output':'PASS','actual_dxgi_present':'PASS' if present else 'NOT_TESTED','physical_scanout':'NOT_PROVEN','streamline_mode_off':'NOT_TESTED','fh2_snapshot':'NOT_TESTED','actual_fg':'NOT_ACTIVATED','modes':reports}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('log',type=Path);p.add_argument('--min-frames',type=int,default=1000)
    p.add_argument('--expect-adapter',choices=['WARP','RTX4080']);p.add_argument('--expect-mode',choices=['both','copy','producer'])
    p.add_argument('--require-present',action='store_true')
    a=p.parse_args()
    try:
        result=validate(a.log.read_text(encoding='utf-8-sig',errors='replace').splitlines(),a.min_frames,a.expect_adapter,a.expect_mode,a.require_present)
    except (ValueError,KeyError,TypeError) as exc:
        p.exit(1,f'D11 LOG VALIDATION FAIL: {exc}\n')
    print(json.dumps(result,indent=2))


if __name__=='__main__':
    main()
