/* Native-only, opt-in, one bounded output-tail observation window.
   No commands, waits, retained resource/queue/swapchain references or route
   changes. Events carry lifetime IDs, actual recordings, and output generation.
   Lock order: metadata -> observation; never acquire metadata from observation.
   A copy observation and a bound-only draw candidate are deliberately distinct. */
#include "native_output_trace_policy.h"
static SRWLOCK azno_lock=SRWLOCK_INIT;
static AznoLedger azno_ledger;
static volatile LONG azno_active,azno_started;
static uint64_t azno_deadline,azno_submit_serial;
static int azno_live(void){
    if(!azn_output_trace_requested||!InterlockedCompareExchange(&azno_active,0,0))return 0;
    if(GetTickCount64()<azno_deadline)return 1;
    if(InterlockedExchange(&azno_active,0)){
        AcquireSRWLockShared(&azno_lock);
        log_msg("SR NATIVE_TAIL_END reason=deadline events=%u dropped=%u presents=%u",
            azno_ledger.count,azno_ledger.dropped,azno_ledger.presents);
        ReleaseSRWLockShared(&azno_lock);
    }
    return 0;
}
static AzNativeOutput azno_output_snapshot(void){
    AcquireSRWLockShared(&azn_lock);AzNativeOutput v=azn_output;ReleaseSRWLockShared(&azn_lock);return v;
}
/* Requires azt_lock. No resource references leave this invocation. */
static AzNativeBuffer azno_resource(ID3D12Resource *res){
    AztLifetime *life=res?azt_life_get(res):NULL;
    AzNativeBuffer b={(uintptr_t)res,life?life->identity:0};
    azt_life_drop(life);return b;
}
/* Caller holds azno_lock. sourceRelated is a candidate, not verified shader use. */
static unsigned azno_emit(const AzNativeOutput *out,ListState *s,uint64_t resolve,
        unsigned kind,AzNativeBuffer src,AzNativeBuffer dst,int related,int full,
        UINT src_fmt,UINT dst_fmt,UINT64 w,UINT h,DWORD ps,unsigned reg,unsigned space){
    if(!s||!s->trace_recording_id)return 0;
    AznoEvent e={out->generation,resolve,s->trace_recording_id,s->trace_work_seq,
        (uintptr_t)s->list,src,dst,kind,(unsigned)(related!=0),azno_buffer(out,dst),0};
    unsigned id=azno_add(&azno_ledger,e);
    if(id)log_msg("SR NATIVE_TAIL_EVENT event=%u kind=%u gen=%llu resolve=%llu list=%p recording=%llu work=%llu src=%p srcId=%llu dst=%p dstId=%llu buffer=%u relatedCandidate=%d fullCopy=%d boundOnly=%d srcFmt=%u dstFmt=%u size=%llux%u ps=%08lx t=%u space=%u qpc=%lld gpuVerified=0",
        id,kind,(unsigned long long)e.generation,(unsigned long long)resolve,(void *)e.list,
        (unsigned long long)e.recording,(unsigned long long)e.work,(void *)src.address,
        (unsigned long long)src.lifetime,(void *)dst.address,(unsigned long long)dst.lifetime,
        e.buffer,related,full,kind==AZNO_DRAW,src_fmt,dst_fmt,(unsigned long long)w,h,
        (unsigned long)ps,reg,space,azt_life_qpc());
    return id;
}
/* Called at the exact known native Final observation, before the physical
   target gate rejects an intermediate. The observation is independent of SR. */
static void azno_final(ListState *s,uint64_t resolve,uintptr_t target,uint64_t lifetime,
        DWORD ps,UINT64 w,UINT h,UINT format){
    if(!azn_output_trace_requested||!s||!s->trace_recording_id||!target||!lifetime||!resolve)return;
    if(InterlockedCompareExchange(&azno_started,0,0)&&!azno_live())return;
    AzNativeOutput out=azno_output_snapshot();
    if(!out.ready||out.blocked||out.changing)return;
    AcquireSRWLockExclusive(&azno_lock);
    if(!azno_ledger.first){
        azno_ledger.generation=out.generation;azno_ledger.first=resolve;
        azno_deadline=GetTickCount64()+5000u;
        InterlockedExchange(&azno_started,1);InterlockedExchange(&azno_active,1);
        log_msg("SR NATIVE_TAIL_BEGIN gen=%llu firstResolve=%llu resolveWindow=%u maxEvents=%u maxPresents=%u",
            (unsigned long long)out.generation,(unsigned long long)resolve,AZNO_RESOLVES,AZNO_EVENTS,AZNO_PRESENTS);
    }
    if(InterlockedCompareExchange(&azno_active,0,0))
        azno_emit(&out,s,resolve,AZNO_FINAL,(AzNativeBuffer){0},(AzNativeBuffer){target,lifetime},1,0,0,format,w,h,ps,0,0);
    ReleaseSRWLockExclusive(&azno_lock);
}
static int azno_possible_address(const AzNativeOutput *out,uint64_t resolve,uintptr_t src,uintptr_t dst){
    for(unsigned i=0;i<AZNP_BUFFERS;++i)if(dst&&out->buffers[i].address==dst)return 1;
    return azno_candidate_address(&azno_ledger,out->generation,resolve,src)||
        azno_candidate_address(&azno_ledger,out->generation,resolve,dst);
}
/* Actual Copy/Resolve API parameters, after recording the native command.
   The first address filter is diagnostic only; exact lifetime is then checked.
   Full copies require matching complete single-subresource textures. */
static void azno_copy(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst,ID3D12Resource *src,
        unsigned kind,int whole,UINT x,UINT y,UINT z,UINT di,UINT si,const D3D12_BOX *box){
    if(!azno_live()||!src||!dst||src==dst)return;
    ListState *s=state_for(cl);
    if(!s||!s->trace_recording_id)return;
    AzNativeOutput out=azno_output_snapshot();
    AcquireSRWLockExclusive(&azt_lock);
    uint64_t resolve=azt_frame;
    AcquireSRWLockShared(&azno_lock);
    int possible=azno_scope(&azno_ledger,out.generation,resolve)&&azno_possible_address(&out,resolve,(uintptr_t)src,(uintptr_t)dst);
    ReleaseSRWLockShared(&azno_lock);
    if(!possible){ReleaseSRWLockExclusive(&azt_lock);return;}
    AzNativeBuffer a=azno_resource(src),b=azno_resource(dst);
    D3D12_RESOURCE_DESC sd,dd;src->lpVtbl->GetDesc(src,&sd);dst->lpVtbl->GetDesc(dst,&dd);
    int full=whole&&!x&&!y&&!z&&!di&&!si&&(!box||
        (!box->left&&!box->top&&!box->front&&box->right==sd.Width&&box->bottom==sd.Height&&box->back==1))&&
        sd.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&sd.Dimension==dd.Dimension&&sd.Width==dd.Width&&sd.Height==dd.Height&&
        sd.DepthOrArraySize==1&&dd.DepthOrArraySize==1&&sd.MipLevels==1&&dd.MipLevels==1&&sd.Format==dd.Format&&
        sd.SampleDesc.Count==1&&dd.SampleDesc.Count==1&&!sd.SampleDesc.Quality&&!dd.SampleDesc.Quality;
    AcquireSRWLockExclusive(&azno_lock);
    int related=azno_candidate(&azno_ledger,out.generation,resolve,a);
    unsigned bb=azno_buffer(&out,b);
    if(related||bb!=AZNO_NO_BUFFER||azno_candidate(&azno_ledger,out.generation,resolve,b)){
        unsigned id=azno_emit(&out,s,resolve,kind,a,b,related,full,(UINT)sd.Format,(UINT)dd.Format,dd.Width,dd.Height,0,0,0);
        if(id)log_msg("SR NATIVE_TAIL_COPY event=%u srcSize=%llux%u srcSub=%u dstSub=%u xyz=%u,%u,%u box=%d extent=%u,%u,%u,%u,%u,%u",
            id,(unsigned long long)sd.Width,sd.Height,si,di,x,y,z,box!=NULL,
            box?box->left:0,box?box->top:0,box?box->front:0,box?box->right:0,box?box->bottom:0,box?box->back:0);
    }
    ReleaseSRWLockExclusive(&azno_lock);
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Only candidate full-screen draws and actual physical RTV writes are
   examined; bound SRVs are explicitly not shader access. Keep a bounded
   list of physical draw inputs even if none matches the known Final. */
static void azno_draw(ID3D12GraphicsCommandList *cl,ListState *s,UINT count,UINT instances,int indexed){
    if(!azno_live()||!s||s->list!=cl||s->num_rtv!=1||!s->trace_recording_id)return;
    AzNativeOutput out=azno_output_snapshot();
    AcquireSRWLockExclusive(&azt_lock);
    uint64_t resolve=azt_frame;
    AztDesc *t=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    ViewEntry viewb;
    const ViewEntry *view=view_find(s->rtv[0].ptr,&viewb)?&viewb:NULL;
    if(!t||!t->res||!view||view->resource!=t->res||!azt_life_live(t->life))goto done;
    AzNativeBuffer dst={(uintptr_t)t->res,t->life->identity};
    unsigned bb=azno_buffer(&out,dst);
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
    AcquireSRWLockExclusive(&azno_lock);
    if(!azno_scope(&azno_ledger,out.generation,resolve))goto unlock;
    int prior_dst=azno_candidate(&azno_ledger,out.generation,resolve,dst);
    if(!prior_dst&&bb==AZNO_NO_BUFFER&&(s->has_dsv||instances!=1||(count!=3&&count!=6)))goto unlock;
    AztRoot *root=azt_bound_root(s,0);
    unsigned scanned=0,logged=0,matched=0;
    if(root)for(UINT i=0;i<root->count&&scanned<256&&logged<8;++i)
        for(UINT k=0;k<root->ranges[i].count&&scanned<256&&logged<8;++k){
            ++scanned;
            AztDesc *d=azt_bound_srv(s,&root->ranges[i],k);
            if(!d||!d->res||!azt_life_live(d->life))continue;
            AzNativeBuffer src={(uintptr_t)d->res,d->life->identity};
            int related=!azno_equal(src,dst)&&azno_candidate(&azno_ledger,out.generation,resolve,src);
            if(!related&&bb==AZNO_NO_BUFFER&&!prior_dst)continue;
            unsigned id=azno_emit(&out,s,resolve,AZNO_DRAW,src,dst,related,0,(UINT)d->format,(UINT)t->format,
                t->desc.Width,t->desc.Height,p?p->hash[0]:0,root->ranges[i].reg+k,root->ranges[i].space);
            if(id){++logged;matched+=(unsigned)related;}
        }
    if(!logged&&(bb!=AZNO_NO_BUFFER||prior_dst))
        logged=azno_emit(&out,s,resolve,AZNO_DRAW,(AzNativeBuffer){0},dst,0,0,0,(UINT)t->format,t->desc.Width,t->desc.Height,p?p->hash[0]:0,0,0)!=0;
    if(logged)log_msg("SR NATIVE_TAIL_DRAW gen=%llu resolve=%llu list=%p recording=%llu work=%llu buffer=%u count=%u instances=%u indexed=%d psoKnown=%d rootKnown=%d bindingsKnown=%d uncertain=%d blend=%d depth=%d scanned=%u inputRows=%u candidateRows=%u truncated=%d shaderAccessProven=0",
        (unsigned long long)out.generation,(unsigned long long)resolve,(void *)cl,s->trace_recording_id,s->trace_work_seq,
        bb,count,instances,indexed,p!=NULL,root!=NULL,s->trace_bindings_known,s->trace_bindings_uncertain,
        p?p->blend_enabled:-1,p?p->depth_enabled:-1,scanned,logged,matched,scanned==256||logged==8);
unlock:
    ReleaseSRWLockExclusive(&azno_lock);
done:
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Known destructive calls are observed, not assumed to cover the whole
   image. Unknown dispatch/bundle access remains an explicit bounded gap. */
static void azno_work(ListState *s,const char *method,ID3D12Resource *dst){
    if(!azno_live()||!s||!s->trace_recording_id)return;
    int unknown=!strcmp(method,"Dispatch")||!strcmp(method,"ExecuteIndirect")||!strcmp(method,"ExecuteBundle");
    int write=!strcmp(method,"ClearRenderTargetView")||!strcmp(method,"DiscardResource")||
        !strcmp(method,"ClearUnorderedAccessViewUint")||!strcmp(method,"ClearUnorderedAccessViewFloat")||!strcmp(method,"CopyTiles");
    if(!unknown&&!write)return;
    AzNativeOutput out=azno_output_snapshot();
    AcquireSRWLockExclusive(&azt_lock);
    uint64_t resolve=azt_frame;
    AcquireSRWLockExclusive(&azno_lock);
    if(azno_scope(&azno_ledger,out.generation,resolve)){
        if(unknown||!dst){
            static unsigned gaps;
            if(gaps<32){
                ++gaps;
                log_msg("SR NATIVE_TAIL_GAP gen=%llu resolve=%llu recording=%llu work=%llu method=%s accessUnknown=1",
                    (unsigned long long)out.generation,(unsigned long long)resolve,s->trace_recording_id,s->trace_work_seq,method);
            }
        }else if(azno_possible_address(&out,resolve,0,(uintptr_t)dst)){
            AztState *state=azt_state(dst,0);
            AzNativeBuffer b={(uintptr_t)dst,state&&azt_life_live(state->life)?state->life->identity:0};
            unsigned id=azno_emit(&out,s,resolve,AZNO_OTHER,(AzNativeBuffer){0},b,0,0,0,0,0,0,0,0,0);
            if(id)log_msg("SR NATIVE_TAIL_WRITE event=%u method=%s fullWriteUnknown=1",id,method);
            else if(!b.lifetime){
                static unsigned misses;
                if(misses++<16)log_msg("SR NATIVE_TAIL_GAP resolve=%llu recording=%llu method=%s lifetimeUnknown=1",
                    (unsigned long long)resolve,s->trace_recording_id,method);
            }
        }
    }
    ReleaseSRWLockExclusive(&azno_lock);
    ReleaseSRWLockExclusive(&azt_lock);
}
static void azno_barriers(ListState *s,UINT n,const D3D12_RESOURCE_BARRIER *barriers){
    if(!azno_live()||!s||!s->trace_recording_id||!barriers)return;
    AzNativeOutput out=azno_output_snapshot();
    AcquireSRWLockExclusive(&azt_lock);
    uint64_t resolve=azt_frame;
    AcquireSRWLockExclusive(&azno_lock);
    if(azno_scope(&azno_ledger,out.generation,resolve))for(UINT i=0;i<n;++i){
        const D3D12_RESOURCE_BARRIER *x=&barriers[i];
        if(x->Type!=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION||!x->Transition.pResource)continue;
        ID3D12Resource *res=x->Transition.pResource;
        if(!azno_possible_address(&out,resolve,0,(uintptr_t)res))continue;
        ReleaseSRWLockExclusive(&azno_lock);
        AzNativeBuffer b=azno_resource(res);
        AcquireSRWLockExclusive(&azno_lock);
        if(azno_buffer(&out,b)==AZNO_NO_BUFFER&&!azno_candidate(&azno_ledger,out.generation,resolve,b))continue;
        unsigned id=azno_emit(&out,s,resolve,AZNO_BARRIER,(AzNativeBuffer){0},b,0,0,0,0,0,0,0,0,0);
        if(id)log_msg("SR NATIVE_TAIL_BARRIER event=%u before=%u after=%u flags=%u sub=%u",
            id,(unsigned)x->Transition.StateBefore,(unsigned)x->Transition.StateAfter,(unsigned)x->Flags,x->Transition.Subresource);
    }
    ReleaseSRWLockExclusive(&azno_lock);
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Match exact recording at hook entry before the original Execute. Log
   observed submission order and its return separately, not GPU completion. */
static uint64_t azno_submit_begin(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists){
    if(!azno_live()||!lists||!n)return 0;
    uint64_t call=0;
    for(UINT i=0;i<n&&i<128;++i){
        ListState *s=state_for((ID3D12GraphicsCommandList *)lists[i]);
        if(!s||!s->trace_recording_id)continue;
        AcquireSRWLockExclusive(&azno_lock);
        for(unsigned j=0;j<azno_ledger.count;++j){
            AznoEvent *e=&azno_ledger.events[j];
            unsigned hits=azno_submit_match(e,(uintptr_t)lists[i],s->trace_recording_id);
            if(!hits||hits>2)continue; /* bound repeated-submit evidence */
            if(!call)call=++azno_submit_serial;
            log_msg("SR NATIVE_TAIL_SUBMIT event=%u call=%llu queue=%p list=%p recording=%llu index=%u count=%u hits=%u qpc=%lld phase=enter gpuVerified=0",
                j+1,(unsigned long long)call,(void *)q,(void *)lists[i],s->trace_recording_id,i,n,hits,azt_life_qpc());
        }
        ReleaseSRWLockExclusive(&azno_lock);
    }
    if(n>128)log_msg("SR NATIVE_TAIL_SUBMIT_LIMIT count=%u limit=128",n);
    return call;
}
static void azno_submit_end(uint64_t call){
    if(call)log_msg("SR NATIVE_TAIL_SUBMIT_RETURN call=%llu qpc=%lld gpuVerified=0",
        (unsigned long long)call,azt_life_qpc());
}
/* Called on the live pre-Present buffer, with its independent lifetime ID.
   The real Present HRESULT is emitted separately using the same call id. */
static void azno_present(uintptr_t chain,uint64_t call,AzNativeBuffer buffer,unsigned index,unsigned flags){
    if(!azno_live()||!call||(flags&DXGI_PRESENT_TEST))return;
    AzNativeOutput out=azno_output_snapshot();
    if(!aznp_matches(&out,chain))return;
    AcquireSRWLockExclusive(&azno_lock);
    unsigned matched=azno_buffer(&out,buffer);
    log_msg("SR NATIVE_TAIL_PRESENT call=%llu gen=%llu chain=%p index=%u buffer=%p lifetime=%llu qualified=%d qpc=%lld displayVerified=0",
        (unsigned long long)call,(unsigned long long)out.generation,(void *)chain,index,(void *)buffer.address,
        (unsigned long long)buffer.lifetime,out.generation==azno_ledger.generation&&matched!=AZNO_NO_BUFFER&&matched==index,azt_life_qpc());
    if(++azno_ledger.presents>=AZNO_PRESENTS||out.generation!=azno_ledger.generation){
        if(InterlockedExchange(&azno_active,0))
            log_msg("SR NATIVE_TAIL_END reason=%s events=%u dropped=%u presents=%u",
                out.generation!=azno_ledger.generation?"generation_changed":"present_limit",
                azno_ledger.count,azno_ledger.dropped,azno_ledger.presents);
    }
    ReleaseSRWLockExclusive(&azno_lock);
}
