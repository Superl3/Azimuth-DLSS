#!/usr/bin/env python3
"""Validate D12 standalone host/SDK API evidence. Not a scanout or FG proof."""
import argparse
import collections
import json
from pathlib import Path
from verify_d11_owned_log import validate, fields, require

EXPECTED_HASH = '515c572dc0b63bc3'
REMOVED = (1 << 64) - 1


def n(r,k):
    return int(r[k])


def check_d12(lines, backend, mode, frames=1024, hardware=True, present=True,
              resize_api='auto', present_api='alternate', off_policy='legacy', dred=False):
    payload = validate(lines, frames, 'RTX4080' if hardware else 'WARP', mode, present)
    chunks = {}
    current = None
    for pos, line in enumerate(lines):
        if line.startswith(('D12_FAILURE', 'D12_MISSING_EXPORT', 'D121_FIRST_FAILURE')):
            raise ValueError(line)
        if line.startswith('D12_BEGIN '):
            row = fields(line)
            current = row['mode']
            require(current not in chunks, 'repeated D12 mode')
            chunks[current] = collections.defaultdict(list)
        if current and line.startswith(('D12_', 'D11_', 'D121_')):
            chunks[current][line.split()[0]].append((pos, fields(line)))
    require(set(chunks) == set(payload['modes']), 'missing D12 mode')
    out = {}
    for m, ev in chunks.items():
        def single(event):
            require(len(ev[event]) == 1, f'{m}: {event} count')
            return ev[event][0][1]
        def frame_map(event):
            rows = {}
            for pos,r in ev[event]:
                f=n(r,'frame')
                require(f not in rows, f'duplicate {event} frame {f}')
                rows[f]=(pos,r)
            return rows
        b, result = single('D12_BEGIN'), single('D12_RESULT')
        config=single('D121_CONFIG')
        selected_resize=('ResizeBuffers1' if m=='producer' else 'ResizeBuffers') if resize_api=='auto' else ('ResizeBuffers1' if resize_api=='buffers1' else 'ResizeBuffers')
        require(config['resizeApi']==resize_api and config['selectedResize']==selected_resize and config['presentApi']==present_api and config['offPolicy']==off_policy and n(config,'dred')==int(dred) and config['mode']==m,'unexpected experiment configuration')
        checks=ev['D121_DEVICE_CHECK']
        require(all(int(r['reason'],16)==0 for _,r in checks),'device removal reported')
        phases={r['phase'] for _,r in checks}
        require({'init_complete','post_resize_resources','before_shutdown'}<=phases,'device check evidence missing')
        require(not dred or len(ev['D121_DRED_SETUP'])==1,'missing DRED setup')
        require(dred or not ev['D121_DRED_SETUP'],'unexpected DRED setup')
        require(b['backend']==result['backend']==backend and result['mode']==m, 'wrong backend/mode')
        require(n(b,'hardware')==int(hardware) and n(b,'present')==int(present), 'wrong test configuration')
        require(result['requestedFG']=='OFF' and result['actualFG']=='NOT_ACTIVATED' and result['fh2']=='NOT_TESTED', 'unsafe claim')
        require(n(result,'frames')==frames and n(result,'managedPresents')==(frames if present else 0), 'wrong present count')
        if frames==1024:
            require(payload['modes'][m]['hash']==EXPECTED_HASH,'D11 baseline hash mismatch')
        accepted=frame_map('D11_ACCEPT')
        retired=frame_map('D11_RETIRED')
        enters=frame_map('D12_PRESENT_ENTER')
        returns=frame_map('D12_PRESENT_RETURN')
        real=frame_map('D11_REAL_PRESENT')
        expected=set(retired) if present else set()
        require(set(enters)==set(returns)==set(real)==expected,'missing/extra output')
        owner=b['tid']
        for f in expected:
            ep,e=enters[f];rp,r=returns[f];dp,d=real[f]
            require(accepted[f][0]<ep<rp<dp<retired[f][0], 'output order mismatch')
            require(e['tid']==r['tid']==owner and e['backend']==backend and n(e,'generation')==n(r,'generation')==n(d,'generation'), 'owner/generation mismatch')
            require(n(e,'managedIndex')==n(r,'managedBefore')==n(d,'before') and n(r,'managedAfter')==n(d,'after'), 'managed index mismatch')
            require(n(e,'nativeIndex')==n(r,'nativeBefore') and int(r['hr'],16)==0 and e['managed'] and e['native'], 'native observation or HRESULT mismatch')
            method=('Present' if f%2 else 'Present1') if present_api=='alternate' else ('Present1' if present_api=='present1' else 'Present')
            require(d['method']==method,'unexpected Present API')
            require((e['managed']!=e['native'])==(backend!='native'), 'wrong chain type')
        waitables=ev['D12_WAITABLE']; chains=ev['D12_CHAIN']; waits=ev['D12_WAIT']
        if present:
            require(len(chains)==len(waitables)==2 and len(ev['D12_RESIZE'])==1, 'creation/resize evidence missing')
            for (cp,c),(wp,w) in zip(chains,waitables):
                require(cp<wp and c['tid']==w['tid']==owner and n(c,'generation')==n(w,'generation'), 'chain/waitable generation mismatch')
                require(n(c,'requestedFlags')==(0 if backend=='streamline-sdk' else 64) and n(c,'managedCount')==2 and c['hwnd'], 'chain shape mismatch')
                require(n(c,'nativeCount')>0 and (c['managed']!=c['native'])==(backend!='native'), 'native chain identity mismatch')
            require({'before_resize','resize_returned','first_post_resize_output_submit','test_present'}<=phases,'resize boundary device checks missing')
            for _,r in ev['D12_RESIZE']:
                require(n(r,'generation')==2 and int(r['hr'],16)==0 and r['method']==selected_resize,'resize mismatch')
            require(len(ev['D121_RESIZE_QUEUE'])==(1 if selected_resize=='ResizeBuffers1' else 0),'resize queue evidence mismatch')
            for _,rq in ev['D121_RESIZE_QUEUE']:
                require(n(rq,'generation')==2 and rq['input0']==rq['input1'] and n(rq,'mask0')==n(rq,'mask1')==1 and rq['observedNative'],'resize queue identity/mask mismatch')
            if backend=='streamline-sdk':
                require(result['owner']=='SDK' and not waits and not ev['D12_WAITABLE_CLOSE'],'SDK handle touched')
                require(all(n(result,k)==0 for k in ('waitCalls','readyPolls','appGets','appSets','appCloses')),'SDK handle counters')
                require(all(w['owner']=='SDK' and w['handle']=='UNQUERIED' and n(w,'appGets')==n(w,'appSets')==0 for _,w in waitables),'SDK handle query')
            else:
                require(result['owner']=='APP' and n(result,'appGets')==n(result,'appSets')==2,'app waitable setup')
                require(all(w['owner']=='APP' and w['handle']!='UNQUERIED' for _,w in waitables),'app waitable missing')
                handles={n(w,'generation'):w['handle'] for _,w in waitables}
                ready={}
                for pos,w in waits:
                    f=n(w,'frame')
                    require(w['tid']==owner and f in expected and w['handle']==handles[n(w,'generation')] and n(w,'result') in (0,258),'invalid wait')
                    if n(w,'result')==0:
                        require(f not in ready and pos<enters[f][0],'duplicate/late ready poll')
                        ready[f]=pos
                require(set(ready)==expected and n(result,'readyPolls')==frames and n(result,'waitCalls')==len(waits),'waitable accounting')
                require(n(result,'appCloses')==len(ev['D12_WAITABLE_CLOSE']) and n(result,'appCloses')>=1,'handle release')
                require(ev['D12_WAITABLE_CLOSE'][-1][1]['phase']=='shutdown','missing final handle close')
        else:
            require(not chains and not waitables and not waits and not ev['D12_RESIZE'],'headless display activity')
        sdk=backend!='native'
        tag=frame_map('D12_TAG');state=frame_map('D12_STATE');done=frame_map('D12_SDK_FENCE_DONE')
        api=ev['D12_API'];off=ev['D12_MODE']
        if sdk:
            single('D12_SDK_INIT')
            require(set(tag)==set(state)==expected,'SDK frame mapping incomplete')
            require(all(n(r,'result')==0 and r['tid']==owner for _,r in api),'SDK API error')
            require(all(r['requested']=='OFF' and n(r,'result')==0 and r['tid']==owner for _,r in off),'non-OFF or failed mode request')
            phases={r['phase'] for _,r in off if n(r,'frame')==0}
            require({'init','created','test','pre_resize','post_resize','pre_shutdown_discard','before_release','shutdown'}<=phases,'missing OFF boundary')
            by=collections.defaultdict(list)
            for pos,r in api:
                by[(n(r,'frame'),r['name'])].append(pos)
            off_by=collections.defaultdict(list)
            for pos,r in off:
                off_by[(n(r,'frame'),r['phase'])].append(pos)
            held=collections.defaultdict(list)
            for pos,r in ev['D121_OFF_HELD']:
                require(r['requested']=='OFF' and r['tid']==owner,'invalid held-OFF evidence')
                held[(n(r,'frame'),r['phase'])].append(pos)
            if off_policy=='legacy':
                require(not held,'unexpected held-OFF events')
                frame_off=off_by
            else:
                require(not any(f for f,phase in off_by if phase in ('frame','after_present')),'unexpected per-frame OFF submission')
                require(set(held)=={(f,p) for f in expected for p in ('frame','after_present')},'missing/extra held-OFF events')
                frame_off=held
            for f in expected:
                tp,t=tag[f];sp,s=state[f];ep,e=enters[f];rp,r=returns[f];rrp,rr=retired[f]
                require(n(t,'token')==n(s,'token')==f and n(t,'generation')==n(s,'generation')==n(e,'generation') and n(t,'index')==n(e,'managedIndex'),'token generation mismatch')
                require(t['backbuffer']==e['destination'] and t['cameraHash'].lower()==rr['camera'].lower() and t['ui']=='NOT_PROVIDED','tag destination/camera mismatch')
                require(len({t['depth'],t['mv'],t['hudless'],t['backbuffer']})==4,'tagged resource alias')
                def one_call(name):
                    v=by[(f,name)]
                    require(len(v)==1,f'{name} count on frame {f}')
                    return v[0]
                require(one_call('slGetNewFrameToken')<one_call('slSetConstants')<one_call('slSetTagForFrame')<tp<one_call('PCL_PresentStart')<ep<rp<one_call('PCL_PresentEnd')<sp<one_call('slDLSSGGetState')<one_call('slClearTagsForFrame')<rrp,'SDK frame API ordering')
                require(len(frame_off[(f,'frame')])==len(frame_off[(f,'after_present')])==1 and frame_off[(f,'frame')][0]<tp and one_call('slClearTagsForFrame')<frame_off[(f,'after_present')][0]<rrp,'frame OFF ordering')
                require(n(s,'result')==0 and int(s['presentHr'],16)==0 and n(s,'framesSinceQuery')<=1,'SDK state/present mismatch')
                value=n(s,'sdkValue')
                if value:
                    require(f in done,'SDK fence not retired')
                    fp,d=done[f]
                    require(sp<fp<rrp and d['fence']==s['sdkFence'] and n(d,'target')==value and value<=n(d,'completed')<REMOVED,'SDK fence evidence mismatch')
                else:
                    require(f not in done,'fabricated SDK consumption')
            require(n(result,'sdkFences')==len(done),'SDK fence count mismatch')
            require(len([r for _,r in api if r['name']=='slShutdown' and n(r,'result')==0])==1,'SDK shutdown missing')
        else:
            require(not tag and not state and not done and not api and not off and not ev['D12_SDK_INIT'] and not ev['D121_OFF_HELD'],'native control used SDK')
        out[m]={'owned_payload':payload['modes'][m],'deferred_present':'PASS' if present else 'NOT_TESTED',
                'sdk_api_frame_contract':'PASS' if sdk else 'NOT_TESTED','off_requests':'PASS' if sdk else 'NOT_APPLICABLE',
                'waitable_host_contract':'PASS' if present else 'NOT_TESTED','sdk_fence_returned_frames':len(done),
                'sdk_input_consumption':'FENCE_OBSERVED' if done else 'NOT_OBSERVED',
                'sdk_status_counts':dict(collections.Counter(r['status'] for _,r in state.values())),
                'selected_resize':selected_resize,'present_api':present_api,'off_policy':off_policy,'dred_requested':dred,
                'device_checks':len(checks),
                'native_scanout':'NOT_PROVEN'}
    return {'backend':backend,'modes':out,'physical_performance':'NOT_MEASURED','fh2_snapshot':'NOT_TESTED','actual_fg':'NOT_ACTIVATED',
            'note':'Host/SDK calls only. Independently inspect pinned runtime provenance and SL logs; no mode getter or scanout proof.'}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('log',type=Path)
    p.add_argument('--backend',choices=['native','streamline-app','streamline-sdk'],required=True)
    p.add_argument('--mode',choices=['copy','producer','both'],required=True)
    p.add_argument('--frames',type=int,default=1024)
    p.add_argument('--warp',action='store_true')
    p.add_argument('--headless',action='store_true')
    p.add_argument('--resize-api',choices=['auto','buffers','buffers1'],default='auto')
    p.add_argument('--present-api',choices=['alternate','present','present1'],default='alternate')
    p.add_argument('--off-policy',choices=['legacy','boundary'],default='legacy')
    p.add_argument('--dred',action='store_true')
    a=p.parse_args()
    try:
        print(json.dumps(check_d12(a.log.read_text(encoding='utf-8-sig',errors='replace').splitlines(),a.backend,a.mode,a.frames,not a.warp,not a.headless,a.resize_api,a.present_api,a.off_policy,a.dred),indent=2))
    except (ValueError,KeyError,TypeError) as e:
        p.exit(1,f'D12 LOG VALIDATION FAIL: {e}\n')

if __name__=='__main__':
    main()
