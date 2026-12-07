#!/usr/bin/env python3
"""D13 sampled FH2 owned-resource evidence. Never a strict or FG verdict."""
import argparse
import collections
import json
import re
from pathlib import Path

def fields(line):
    return dict(re.findall(r'(\w+)=([^\s]+)',line))
def num(row,key):
    return int(row.get(key,'0'))
def hash_ok(x):
    return bool(re.fullmatch(r'[0-9a-fA-F]{16}',x or ''))
PLANES={'final':12288,'hudless':12288,'depth':12288,'mv':12288,'camera':256}
def analyze(lines):
    ev=collections.defaultdict(list)
    for pos,line in enumerate(lines):
        if line.startswith('FG '):
            parts=line.split(maxsplit=2)
            if len(parts)>=2:ev[parts[1]].append((pos,fields(line)))
    config=ev['D13_CONFIG']
    configured=len(config)==1 and num(config[0][1],'requested')==num(config[0][1],'forceOff')==1 and num(config[0][1],'maxSamples')==3 and num(config[0][1],'regularSlots')==12
    results=ev['PRESENT_RESULT']
    off=bool(results) and not ev['PRESENT_TAG'] and all(r.get('mode')=='0' for _,r in results)
    owner=ev['OWNER']
    off=off and bool(owner) and all(r.get('requested')=='0' for _,r in owner)
    by=collections.defaultdict(lambda:collections.defaultdict(list))
    for event in ('D13_RESERVE','D13_SNAPSHOT','D13_VERIFY_RECORD','D13_VERIFY_SUBMIT','D13_PAYLOAD','D13_SOURCE_MATCH','D13_COMPLETE','D13_REJECT','STAGE_SUBMIT','D6_FINAL_RECORD'):
        for pos,row in ev[event]:
            if num(row,'packet'):by[(num(row,'generation'),num(row,'packet'))][event].append((pos,row))
    reserves=[(g,p) for (g,p),e in by.items() if e['D13_RESERVE']]
    samples=[]
    for g,p in reserves:
        e=by[g,p];errors=[]
        def need(ok,msg):
            if not ok:errors.append(msg)
        def single(name):
            rows=e[name]
            need(len(rows)==1,name+'_count')
            return rows[0] if len(rows)==1 else (-1,{})
        ap,a=single('D13_RESERVE');sp,s=single('D13_SNAPSHOT')
        vp,v=single('D13_VERIFY_RECORD');xp,x=single('D13_VERIFY_SUBMIT')
        cp,c=single('D13_COMPLETE')
        resolve=num(a,'resolve')
        need(bool(resolve) and all(num(t,'resolve')==resolve for t in (s,v,x,c)), 'resolve_mismatch')
        need(ap<sp<vp<xp<cp,'record_submit_order')
        need(num(a,'pinUntilExit')==num(a,'readbacksReady')==1,'reserve_contract')
        need(num(s,'fullColorCopy')==1 and num(s,'sampledTiles')==3 and num(s,'tileSize')==32 and s.get('ui')=='NOT_PROVIDED','snapshot_contract')
        pointers=[s.get(k) for k in ('target','ownedFinal','ownedHud','ownedDepth','ownedMV','cameraReadback')]
        need(all(pointers) and len(set(pointers))==6 and all(t.strip('0xX') for t in pointers if t),'resource_alias_or_missing')
        cookie=num(s,'cookie');later=num(v,'laterPacket');later_resolve=num(v,'laterResolve')
        need(cookie>0 and num(v,'cookie')==num(c,'cookie')==cookie and later>0 and later!=p and later_resolve>resolve and num(c,'laterResolve')==later_resolve,'source_identity')
        need(num(v,'allInitialStagesDone')==num(v,'recorded')==1 and num(c,'initialStagesDone')==num(c,'verifyFenceDone')==1,'fence_guards')
        need(num(v,'recording')>0 and num(v,'recording')==num(x,'recording')==num(c,'verificationRecording') and num(x,'laterPacket')==later and num(x,'submit')>0 and num(x,'value')>0,'verify_submit_identity')
        stages=e['STAGE_SUBMIT']
        need(collections.Counter(num(r,'stage') for _,r in stages)=={2:1,3:1,4:1} and all(num(r,'resolve')==resolve and pos<vp for pos,r in stages),'initial_stage_submit')
        final=[r for _,r in stages if num(r,'stage')==4]
        need(len(final)==1 and num(final[0],'nativeRecording')==num(s,'recording') and num(final[0],'gameRecording')==num(s,'gameRecording'),'initial_final_record')
        orig=[r for _,r in e['D6_FINAL_RECORD'] if num(r,'cookie')==cookie and num(r,'resolve')==resolve and num(r,'nativeRecording')==num(s,'recording') and num(r,'routed')==1 and num(r,'missing')==0]
        need(len(orig)==1,'initial_marker')
        other=by[g,later]
        later_stages=[r for _,r in other['STAGE_SUBMIT'] if num(r,'stage')==4 and num(r,'resolve')==later_resolve and num(r,'nativeRecording')==num(x,'recording') and num(r,'submit')==num(x,'submit')]
        need(len(later_stages)==1,'later_stage_submit')
        later_markers=[r for _,r in other['D6_FINAL_RECORD'] if num(r,'cookie')==cookie and num(r,'resolve')==later_resolve and num(r,'nativeRecording')==num(v,'recording') and num(r,'routed')==1 and num(r,'missing')==0]
        need(len(later_markers)==1,'later_marker')
        payload={}
        for pos,r in e['D13_PAYLOAD']:
            plane=r.get('plane')
            need(plane in PLANES and plane not in payload and xp<pos<cp and num(r,'laterResolve')==later_resolve,'payload_identity')
            payload[plane]=r
            need(num(r,'mapOK')==num(r,'equal')==1 and num(r,'bytes')==PLANES.get(plane) and hash_ok(r.get('first')) and r.get('first')==r.get('second'),'payload_mismatch')
        need(set(payload)==set(PLANES),'payload_plane_count')
        mp,match=single('D13_SOURCE_MATCH')
        need(xp<mp<cp and num(match,'resolve')==resolve and num(match,'mapOK')==num(match,'equal')==1 and num(match,'bytes')==PLANES['final'] and hash_ok(match.get('original')) and match.get('original')==match.get('owned')==payload.get('final',{}).get('first'),'initial_source_copy_mismatch')
        need(num(c,'payloadSamplesEqual')==num(c,'sourceMapOK')==num(c,'sourceChanged')==num(c,'sampledOnly')==1 and num(c,'strictReady')==num(c,'mode')==0,'source_not_changed_or_compare_failed')
        need(num(c,'bytes')==PLANES['final'] and c.get('sourceFirst')==payload.get('final',{}).get('first') and hash_ok(c.get('sourceLater')) and c.get('sourceFirst')!=c.get('sourceLater'),'source_hash')
        need(not e['D13_REJECT'],'sample_rejected')
        samples.append({'generation':g,'packet':p,'resolve':resolve,'later_resolve':later_resolve,'source_cookie':cookie,
                        'payload':payload,'status':'PASS' if not errors else 'PARTIAL_OR_REJECTED','errors':errors})
    passed=sum(s['status']=='PASS' for s in samples)
    valid=configured and off and 1<=len(reserves)<=3 and len(config)==1 and passed>=2 and not ev['FATAL']
    return {'sampled_owned_payload':'PASS' if valid else 'PARTIAL_OR_NOT_TESTED','configuration':configured,'fg_off_observed':off,
            'reserved':len(reserves),'verified_samples':passed,'samples':samples,
            'scope':'Three 32x32 tiles per color/guide texture, all 256 camera bytes. Full final GPU clone recorded; only sampled bytes compared. Initial source/owned color samples matched; same-cookie later final changed sampled color. No proof of all source versions or full-image equality.',
            'strict_lineage':'NOT_READY','sdk_input_consumption':'NOT_TESTED','actual_fg':'NOT_ACTIVATED','physical_performance':'NOT_MEASURED'}
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('log',type=Path);a=p.parse_args()
    r=analyze(a.log.read_text(encoding='utf-8-sig',errors='replace').splitlines())
    print(json.dumps(r,indent=2));return 0 if r['sampled_owned_payload']=='PASS' else 1
if __name__=='__main__':raise SystemExit(main())
