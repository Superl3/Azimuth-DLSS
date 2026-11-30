#!/usr/bin/env python3
"""Conservative offline FH2 D6.1+ copy/version check; never an FG activation verdict."""
import argparse
import collections
import json
import re
from pathlib import Path


def fields(line):
    return dict(re.findall(r'(\w+)=([^\s]+)', line))


def integer(row, key, default=0):
    try:
        return int(row.get(key, default))
    except (TypeError, ValueError):
        return default


def index(rows, keys):
    out = collections.defaultdict(list)
    for r in rows:
        out[tuple(r.get(k) for k in keys)].append(r)
    return out


def one(mapping, *key):
    rows = mapping.get(tuple(key), [])
    return rows[0] if len(rows) == 1 else None


def analyze(lines, start=None, end=None):
    ev = collections.defaultdict(list)
    for line in lines:
        if line.startswith('FG '):
            name = line.split(' ', 2)[1]
            ev[name].append(fields(line))
    ex = index(ev['D5_EXECUTE'], ['generation', 'execute'])
    records = index(ev['TRANSFER_RECORD'], ['attempt'])
    life = index(ev['D6_LIST'], ['attempt'])
    operations = index(ev['TRANSFER_OP'], ['attempt'])
    markers = index(ev['D6_FINAL_EXECUTE'], ['attempt'])
    marker_records = index(ev['D6_FINAL_RECORD'], ['generation', 'nativeRecording', 'resolve'])
    stages = index(ev['STAGE_SUBMIT'], ['generation', 'packet', 'stage'])
    finals = index(ev['FINAL_RECORD'], ['generation', 'packet'])
    present_results = index(ev['PRESENT_RESULT'], ['call'])
    retired = index(ev['PROBE_RETIRE'], ['generation', 'packet'])
    fences = index(ev['D5_FENCE'], ['generation', 'execute'])
    done = index(ev['D5_FENCE_DONE'], ['generation', 'execute'])
    signals = index([r for r in ev['TRANSFER_SYNC'] if r.get('method') == 'Signal' and r.get('hr') == '00000000' and r.get('internal') == '0'], ['generation', 'fenceId', 'value'])
    waits = index([r for r in ev['TRANSFER_SYNC'] if r.get('method') == 'Wait' and r.get('hr') == '00000000' and r.get('internal') == '0'], ['generation', 'queueId'])
    presents = index(ev['D5_PRESENT'], ['generation', 'queueId', 'cookie'])
    # Index actual executions with any potentially modifying op, even when
    # a recognized final marker is absent (including native-only post-roll).
    writes = collections.defaultdict(list)
    copies = []
    coverage_gaps = 0
    for rr in ev['TRANSFER_RECORD']:
        gen, attempt, execute = rr.get('generation'), rr.get('attempt'), rr.get('execute')
        e = one(ex, gen, execute)
        if not e or e.get('queue') != rr.get('queue') or integer(e, 'qpcEnd') < integer(e, 'qpcBegin'):
            coverage_gaps += 1
            continue
        oo = operations.get((attempt,), [])
        mm = markers.get((attempt,), [])
        ids = {o.get('dstCookie') for o in oo if o.get('method') != 'Transition'} | {m.get('cookie') for m in mm}
        for cookie in ids - {None, '0'}:
            writes[(gen, cookie)].append((e, rr, oo, mm))
        for o in oo:
            if o.get('method') == 'CopyResource' and o.get('kind') == '5':
                copies.append((e, rr, oo, o))
    results = []
    for e, rr, oo, o in copies:
        gen, execute, queue, src, dst = e['generation'], e['execute'], e['queueId'], o.get('srcCookie'), o.get('dstCookie')
        at = integer(e, 'qpcBegin')
        if (start is not None and at < start) or (end is not None and at >= end):
            continue
        row = dict(generation=gen, execute=execute, copy_recording=rr.get('recording'), src=src, dst=dst, qpc=at)
        results.append(row)
        def reject(reason):
            row.update(status=reason)
        l = one(life, rr.get('attempt'))
        ordered = sorted(oo, key=lambda x: integer(x, 'ordinal'))
        if not (l and l.get('origin') == '1' and l.get('lifetimeMatch') == '1' and integer(l, 'liveLifetimeId') > 0 and l.get('openSeen') == l.get('closeSeen') == '1' and l.get('ops') == l.get('closedOps') == '2' and l.get('overflow') == '0' and len(ordered) == 2 and ordered[0].get('method') == 'Transition' and ordered[0].get('dstCookie') == dst and ordered[0].get('a') == '0' and ordered[0].get('b') == '1024' and ordered[0].get('c') == '4294967295' and ordered[1] is o and [integer(x, 'ordinal') for x in ordered] == [1, 2] and src not in (None,'0',dst) and dst not in (None,'0') and rr.get('plannedSubmit') == e.get('strictSubmit') and integer(e,'strictSubmit') > 0):
            reject('copy_contract_unknown'); continue
        f, d = one(fences, gen, execute), one(done, gen, execute)
        if not (f and d and f.get('signalOK') == '1' and f.get('fenceId') == d.get('fenceId') and f.get('target') == d.get('target') and f.get('submit') == d.get('submit') == e.get('strictSubmit') and f.get('queueId') == d.get('queueId') == queue and d.get('deviceRemoved') == '0' and integer(d,'completed') >= integer(d,'target') > 0 and integer(d,'qpc') >= integer(e,'qpcEnd')):
            reject('copy_completion_unknown'); continue
        # Only the last completed call interval for each exact fence identity
        # on this queue can be used. Wait-before-Signal on CPU is allowed.
        preceding = {}
        for w in waits.get((gen, queue), []):
            if integer(w,'qpcEnd') <= at and integer(w,'fenceId') > 0:
                k = w['fenceId']
                if k not in preceding or integer(w,'qpcEnd') > integer(preceding[k],'qpcEnd'):
                    preceding[k] = w
        candidates = []
        history = writes.get((gen, src), [])
        for w in preceding.values():
            s = one(signals, gen, w['fenceId'], w.get('value'))
            if not s or s.get('queueId') == queue or integer(s,'qpcEnd') > integer(d,'qpc'):
                continue
            prior = [x for x in history if x[0].get('queueId') == s.get('queueId') and integer(x[0],'qpcEnd') <= integer(s,'qpcBegin')]
            if prior:
                last = max(prior,key=lambda x:integer(x[0],'qpcEnd'))
                candidates.append((last,w,s))
        if len(candidates) != 1:
            reject('producer_edge_ambiguous_or_missing'); continue
        (pe, pr, po, pm), w, s = candidates[0]
        row.update(producer_execute=pe['execute'], producer_recording=pr.get('recording'), fence_id=s.get('fenceId'), fence_value=s.get('value'))
        # Do not mistake a later generic Clear/Draw or native-only write for
        # a previous Final packet. Treat other queues/overlaps as unresolved.
        mm = [m for m in pm if m.get('cookie') == src and m.get('recordGeneration') == gen and m.get('generation') == gen]
        if len(mm) != 1:
            reject('last_write_has_no_unique_final_marker'); continue
        m = mm[0]; row.update(resolve=m.get('resolve'), packet=m.get('packet'))
        mr = one(marker_records, gen, pr.get('recording'), m.get('resolve'))
        if not (mr and mr.get('packet') == m.get('packet') and mr.get('cookie') == src and mr.get('afterOp') == m.get('afterOp') and mr.get('gameRecording') == m.get('gameRecording') and m.get('routed') == mr.get('routed') == '1' and m.get('missing') == mr.get('missing') == '0' and m.get('repeatOrUnknown') == '0' and m.get('recording') == pr.get('recording') and m.get('execute') == pe['execute'] and integer(m,'afterOp') > 0):
            reject('final_marker_mismatch'); continue
        if any(x.get('dstCookie') == src and x.get('method') != 'Transition' and integer(x,'ordinal') > integer(m,'afterOp') for x in po):
            reject('write_after_final_marker'); continue
        other = [x for x in history if x[1].get('attempt') != pr.get('attempt') and not (x[0].get('queueId') == pe.get('queueId') and integer(x[0],'qpcEnd') <= integer(pe,'qpcBegin'))]
        if not other:
            reject('next_source_write_unknown'); continue
        if any(integer(x[0],'qpcBegin') <= integer(d,'qpc') for x in other):
            reject('source_overwrite_or_order_unknown'); continue
        if m.get('packet') in (None,'0'):
            reject('untagged_source_version'); continue
        ss = [one(stages, gen, m['packet'], k) for k in ('2','3','4')]
        if not all(x and x.get('resolve') == m.get('resolve') for x in ss) or ss[2].get('nativeRecording') != pr.get('recording') or ss[2].get('submit') != pe.get('strictSubmit') or ss[2].get('queue') != pe.get('queue'):
            reject('packet_stage_mismatch'); continue
        fr = one(finals, gen, m['packet'])
        stage_ops = [x for x in po if x.get('method') == 'NativeHDRFinal' and x.get('dstCookie') == src and x.get('packet') == m['packet'] and integer(x,'ordinal') == integer(m,'afterOp')]
        if not (fr and len(stage_ops)==1 and fr.get('resolve') == m.get('resolve') and fr.get('cookie') == src and fr.get('nativeRecording') == pr.get('recording') and fr.get('hudless') == '1' and fr.get('gameRecording') == ss[2].get('gameRecording') == m.get('gameRecording') and mr.get('packetMatches') == '1'):
            reject('final_packet_mismatch'); continue
        # Match the first subsequent Present of this cookie before another
        # observed write of that cookie; do not consume a prior copy twice.
        ps = [x for x in presents.get((gen,queue,dst),[]) if integer(x,'qpc') >= integer(e,'qpcEnd')]
        if not ps:
            reject('present_unknown'); continue
        p = min(ps,key=lambda x:integer(x,'qpc'))
        result = one(present_results, p.get('call'))
        if not result or result.get('hr') != '00000000' or integer(result,'qpc') < integer(p,'qpc'):
            reject('present_return_unknown'); continue
        if any(x[1].get('attempt') != rr.get('attempt') and not (x[0].get('queueId') == queue and integer(x[0],'qpcEnd') <= at) and integer(x[0],'qpcBegin') <= integer(p,'qpc') for x in writes.get((gen,dst),[])):
            reject('destination_write_or_order_unknown'); continue
        present_qpc=integer(p,'qpc')
        marker_qpc=integer(mr,'qpc')
        marker_before=0 < marker_qpc <= present_qpc
        rt=one(retired,gen,m['packet'])
        row.update(status='observed_candidate', present_call=p.get('call'), next_write_execute=min(other,key=lambda x:integer(x[0],'qpcBegin'))[0]['execute'],
                   final_marker_before_present=marker_before,
                   producer_calls_observed_before_present=bool(marker_before and 0 < integer(pe,'qpcEnd') <= present_qpc and 0 < integer(s,'qpcEnd') <= present_qpc),
                   producer_submit_before_present=integer(pe,'qpcEnd')<=present_qpc,
                   producer_signal_before_present=integer(s,'qpcEnd')<=present_qpc,
                   copy_completion_polled_before_present=integer(d,'qpc')<=present_qpc,
                   all_stages_done_at_retire=bool(rt and rt.get('bad')=='0' and all(rt.get(k)=='1' for k in ('cameraSubmitted','cameraDone','coreSubmitted','coreDone','finalSubmitted','finalDone'))))
    # A match is an offline candidate only. CPU signal, unhooked writes,
    # queue/API coverage, actual SDK readiness and scanout remain unproven.
    counts = collections.Counter(r['status'] for r in results)
    accepted = [r for r in results if r['status']=='observed_candidate']
    dup = collections.Counter((r['generation'], r['present_call']) for r in accepted)
    for r in accepted:
        if dup[(r['generation'],r['present_call'])]>1:
            r['status']='duplicate_present_candidate'
    counts = collections.Counter(r['status'] for r in results)
    accepted = [r for r in results if r['status']=='observed_candidate']
    readiness = {k:sum(bool(r[k]) for r in accepted) for k in ('final_marker_before_present','producer_calls_observed_before_present','producer_submit_before_present','producer_signal_before_present','copy_completion_polled_before_present','all_stages_done_at_retire')}
    return dict(counts=dict(counts), observed_candidate_timing=readiness, copies=len(results), unmatched_record_execution=coverage_gaps,
                limits=len(ev['D5_LIMIT'])+len(ev['D6_LIMIT']), strict_lineage=False,
                actual_fg_proven=False, cpu_signal_coverage=False,
                note='Observed candidates only; no proof of absent unhooked writes or runtime readiness.', rows=results)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('log',type=Path); p.add_argument('--start-qpc',type=int); p.add_argument('--end-qpc',type=int)
    a=p.parse_args()
    print(json.dumps(analyze(a.log.read_text(encoding='utf-8',errors='replace').splitlines(),a.start_qpc,a.end_qpc),indent=2))

if __name__=='__main__':
    main()
