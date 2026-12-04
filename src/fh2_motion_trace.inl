/* CPU observation only. Inter-resolve recording intervals, NOT GPU frame ownership.
   Keep all recognized MV observations, candidates and blind spots in separate bounded lanes.
   No new COM calls, GPU work, or mutation of render state. */
#include "fh2_motion_trace_policy.h"
typedef struct {
    unsigned kind,role,variant,origin,expected,meta,bindings,n,instances,nrt,nvp,nsc,has_dsv,match,list_origin;
    unsigned long long rec,epoch,next_epoch,resolve,bind_seq;
    long long qpc,bind_qpc;
    unsigned bind_kind,detail,tid;
    DWORD ps[4],vs[4];
    uintptr_t list,pso,other,old_list,old_pso;
    AzmtRes rt,ds,t0,t1;
    uintptr_t rt_handle,ds_handle;
    AzcIndirect indirect;unsigned indirect_known,bundle_type;
    uintptr_t count_buffer;uint64_t count_offset;
    float vp[4]; LONG sc[4];
} MtEvent;
typedef struct {
    AzmtIndex index[AZMT_LANES];
    MtEvent e[AZMT_LANES][AZMT_CAP];
    unsigned long long resolve,seq,consumed,direct,filtered,limited,epoch,recording;
    uintptr_t list;
    unsigned incomplete;
    long long qpc;
} MtFrame;
static SRWLOCK mt_lock=SRWLOCK_INIT;
static MtFrame mt_pending,mt_current,mt_previous;
static MtEvent mt_reference;
static volatile LONG64 mt_viewport,mt_rtshape,mt_direct_calls,mt_filtered_calls,mt_limited_calls;
static volatile LONG mt_details;
enum { MT_DETAIL_LIMIT=512 };

static int mt_last,mt_in_gap;
static unsigned mt_reports;
static AzmtRes mt_res(const AztDesc *d){
    if(!d||!d->res||!azt_life_live(d->life))return (AzmtRes){0};
    return (AzmtRes){d->life->identity,(uintptr_t)d->res,d->desc.Width,d->desc.Height,(unsigned)d->format};
}
static void mt_store(unsigned lane,const MtEvent *e){
    mt_pending.e[lane][azmt_push(&mt_pending.index[lane])]=*e;
}
static void mt_lifecycle(unsigned kind,ID3D12GraphicsCommandList *cl,const ListState *old,ID3D12PipelineState *pso,unsigned long long epoch){
    MtEvent e={0};e.kind=kind;e.list=(uintptr_t)cl;e.pso=(uintptr_t)pso;e.next_epoch=epoch;
    if(old){e.old_list=(uintptr_t)old->list;e.old_pso=(uintptr_t)old->pso;e.rec=old->trace_recording_id;e.epoch=old->mt_epoch;e.list_origin=old->mt_origin;e.bind_seq=old->mt_bind_seq;e.bind_kind=old->mt_bind_kind;e.bind_qpc=old->mt_bind_qpc;}
    e.qpc=azvis_qpc();e.tid=GetCurrentThreadId();
    AcquireSRWLockExclusive(&mt_lock);mt_store(kind==5||kind==9?3:4,&e);ReleaseSRWLockExclusive(&mt_lock);
}
static void mt_draw_ex(unsigned kind,ID3D12GraphicsCommandList *cl,ListState *s,int role,int variant,UINT n,UINT instances,const void *other,ID3D12Resource *count,UINT64 offset){
    if(!mt_enabled())return;
    const int direct=kind==1||kind==2;
    const int unknown=!s||s->list!=cl||!s->pso||!s->mt_origin;
    /* Retain exact MV, fullscreen primitive candidates, same learned viewport,
       missing state, and all indirect/bundle/dispatch counts. Other draws are
       explicitly counted as filtered; this is not an exhaustive shader trace. */
    const LONG64 vp=InterlockedCompareExchange64(&mt_viewport,0,0);
    int samevp=s&&s->num_rtv==1&&!s->has_dsv&&s->num_vp==1&&vp&&s->vp[0].Width==(float)(unsigned)(vp>>32)&&s->vp[0].Height==(float)(unsigned)vp;
    const LONG64 shape=InterlockedCompareExchange64(&mt_rtshape,0,0);
    const ViewEntry *rv=s&&s->num_rtv==1&&shape?view_find(s->rtv[0].ptr):NULL;
    int samert=rv&&rv->width==(unsigned)(shape>>32)&&rv->height==(unsigned)shape;
    if(direct)InterlockedIncrement64(&mt_direct_calls);
    int candidate=role==ROLE_MV||unknown||!direct||samevp||samert||
        (s&&s->num_rtv==1&&s->num_vp==1&&!s->has_dsv&&instances==1&&n<=6&&n>=3);
    if(!candidate){
        InterlockedIncrement64(&mt_filtered_calls);
        return;
    }
    MtEvent e={0};e.kind=kind;e.role=(unsigned)role;e.variant=(unsigned)variant;e.n=n;e.instances=instances;
    e.list=(uintptr_t)cl;e.other=(uintptr_t)other;e.qpc=azvis_qpc();e.tid=GetCurrentThreadId();
    if(kind==3){e.indirect_known=azc_indirect_info((ID3D12CommandSignature *)other,&e.indirect);e.count_buffer=(uintptr_t)count;e.count_offset=offset;}
    if(kind==4&&other)e.bundle_type=(unsigned)((ID3D12GraphicsCommandList *)other)->lpVtbl->GetType((ID3D12GraphicsCommandList *)other)+1u;
    /* Exact recognized MV and matching target geometry get priority. Other
       candidates remain counted even when detailed metadata is limited. */
    const int detail=role==ROLE_MV||samert||samevp||InterlockedIncrement(&mt_details)<=MT_DETAIL_LIMIT;
    e.detail=(unsigned)detail;
    if(!detail)InterlockedIncrement64(&mt_limited_calls);
    if(s&&s->list==cl){
        e.pso=(uintptr_t)s->pso;e.rec=s->trace_recording_id;e.epoch=s->mt_epoch;e.list_origin=s->mt_origin;e.bind_seq=s->mt_bind_seq;e.bind_kind=s->mt_bind_kind;e.bind_qpc=s->mt_bind_qpc;
        e.nrt=s->num_rtv;e.nvp=s->num_vp;e.nsc=s->num_sc;e.has_dsv=s->has_dsv;
        if(s->num_rtv)e.rt_handle=s->rtv[0].ptr;
        if(s->has_dsv)e.ds_handle=s->dsv.ptr;
        if(s->num_vp){e.vp[0]=s->vp[0].TopLeftX;e.vp[1]=s->vp[0].TopLeftY;e.vp[2]=s->vp[0].Width;e.vp[3]=s->vp[0].Height;}
        if(s->num_sc){e.sc[0]=s->sc[0].left;e.sc[1]=s->sc[0].top;e.sc[2]=s->sc[0].right;e.sc[3]=s->sc[0].bottom;}
        if(detail){
        AcquireSRWLockShared(&azt_lock);
        e.resolve=azt_frame+1;
        AztPso *p=azt_pso_slot(s->pso,0);
        if(p&&azc_pso_live(p,s->pso)){e.meta=1;e.origin=p->origin;memcpy(e.ps,p->hash,16);memcpy(e.vs,p->vs_hash,16);
            e.expected=e.ps[0]==0x8a12870f&&e.ps[1]==0x60f7c6e9&&e.ps[2]==0x21d28459&&e.ps[3]==0x07b63a84;}
        if(s->num_rtv==1)e.rt=mt_res(azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0));
        if(s->has_dsv){
            e.ds=mt_res(azt_slot(azt_heap_for_cpu(s->dsv.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_DSV),s->dsv.ptr,0));
            if(!e.ds.id){const ViewEntry *v=view_find(s->dsv.ptr);if(v)e.ds=(AzmtRes){0,(uintptr_t)v->resource,v->width,v->height,(unsigned)v->format};}
        }
        AztRoot *root=azt_root_slot(s->trace_graphics_rs,0);
        unsigned hits[2]={0};
        if(root&&p&&p->rs==s->trace_graphics_rs&&!s->trace_bindings_uncertain)
            for(unsigned i=0;i<root->count;++i){const AztRange *x=&root->ranges[i];if(x->space)continue;
                for(unsigned reg=0;reg<2;++reg)if(reg>=x->reg&&reg-x->reg<x->count){
                    AzmtRes a=mt_res(azt_bound_srv(s,x,reg-x->reg));if(a.id){++hits[reg];if(reg)e.t1=a;else e.t0=a;}
                }}
        if(hits[0]!=1)e.t0=(AzmtRes){0};if(hits[1]!=1)e.t1=(AzmtRes){0};
        e.bindings=e.t0.id&&e.t1.id&&!azt_incomplete;
        unsigned incomplete=azt_incomplete!=0;
        ReleaseSRWLockShared(&azt_lock);
        AcquireSRWLockExclusive(&mt_lock);
        mt_pending.incomplete|=incomplete;
        }else AcquireSRWLockExclusive(&mt_lock);
    }else AcquireSRWLockExclusive(&mt_lock);
    e.match=azmt_match(e.rt,e.t0,e.t1,mt_reference.rt,mt_reference.t0,mt_reference.t1);
    if(role==ROLE_MV){
        if(e.expected&&e.meta&&e.rt.id){
            mt_reference=e;
            if(e.rt.w<=16384&&e.rt.h<=16384)InterlockedExchange64(&mt_rtshape,((LONG64)e.rt.w<<32)|e.rt.h);
            if(e.vp[2]>0&&e.vp[2]<=16384&&e.vp[3]>0&&e.vp[3]<=16384)
                InterlockedExchange64(&mt_viewport,((LONG64)(unsigned)e.vp[2]<<32)|(unsigned)e.vp[3]);
        }
        mt_store(0,&e);
    }else if(!direct)mt_store(2,&e);
    else if(unknown||e.expected||(detail&&!e.meta))mt_store(3,&e);
    else if(e.match&3u)mt_store(1,&e);
    else mt_store(4,&e);
    ReleaseSRWLockExclusive(&mt_lock);
}
static void mt_draw(unsigned kind,ID3D12GraphicsCommandList *cl,ListState *s,int role,int variant,UINT n,UINT instances,const void *other){
    mt_draw_ex(kind,cl,s,role,variant,n,instances,other,NULL,0);
}
static void mt_indirect(ID3D12GraphicsCommandList *cl,ListState *s,ID3D12CommandSignature *sig,UINT max,ID3D12Resource *count,UINT64 offset){
    mt_draw_ex(3,cl,s,0,0,max,0,sig,count,offset);
}
static void mt_boundary(ID3D12GraphicsCommandList *cl,const ListState *s){
    if(!mt_enabled())return;
    unsigned long long resolve;
    AcquireSRWLockShared(&azt_lock);resolve=azt_frame+1;ReleaseSRWLockShared(&azt_lock);
    AcquireSRWLockExclusive(&mt_lock);
    mt_previous=mt_current;mt_current=mt_pending;
    mt_current.resolve=resolve;mt_current.list=(uintptr_t)cl;mt_current.epoch=s?s->mt_epoch:0;mt_current.recording=s?s->trace_recording_id:0;mt_current.seq=(unsigned long long)InterlockedCompareExchange64(&mv_seq,0,0);
    mt_current.consumed=(unsigned long long)dlss_mv_seq;mt_current.qpc=azvis_qpc();
    mt_current.direct=(unsigned long long)InterlockedExchange64(&mt_direct_calls,0);
    mt_current.filtered=(unsigned long long)InterlockedExchange64(&mt_filtered_calls,0);
    mt_current.limited=(unsigned long long)InterlockedExchange64(&mt_limited_calls,0);
    InterlockedExchange(&mt_details,0);
    memset(&mt_pending,0,sizeof(mt_pending));
    ReleaseSRWLockExclusive(&mt_lock);
}
static void mt_dump_event(const char *which,unsigned lane,const MtEvent *e){
    log_msg("SR MV_TRACE_EVENT window=%s lane=%u kind=%u tid=%u list=%p oldList=%p epoch=%llu nextEpoch=%llu listOrigin=%u recording=%llu bindKind=%u bindSeq=%llu bindQpc=%lld detail=%u ps=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx pso=%p oldPso=%p origin=%u meta=%u expectedMV=%u role=%u variant=%u n=%u instances=%u other=%p rtCount=%u dsv=%u vpCount=%u scCount=%u bindings=%u match=%u nextResolve=%llu qpc=%lld",
        which,lane,e->kind,e->tid,(void *)e->list,(void *)e->old_list,e->epoch,e->next_epoch,e->list_origin,e->rec,e->bind_kind,e->bind_seq,e->bind_qpc,e->detail,
        (unsigned long)e->ps[0],(unsigned long)e->ps[1],(unsigned long)e->ps[2],(unsigned long)e->ps[3],
        (unsigned long)e->vs[0],(unsigned long)e->vs[1],(unsigned long)e->vs[2],(unsigned long)e->vs[3],
        (void *)e->pso,(void *)e->old_pso,e->origin,e->meta,e->expected,e->role,e->variant,e->n,e->instances,(void *)e->other,
        e->nrt,e->has_dsv,e->nvp,e->nsc,e->bindings,e->match,e->resolve,e->qpc);
    if(e->kind==3)log_msg("SR MV_INDIRECT_SIGNATURE window=%s qpc=%lld list=%p signature=%p known=%u stride=%u args=%u draw=%u indexed=%u dispatch=%u other=%u max=%u countBuffer=%p countOffset=%llu executedCount=unknown diagnosticOnly=1",
        which,e->qpc,(void *)e->list,(void *)e->other,e->indirect_known,e->indirect.stride,e->indirect.count,e->indirect.draws,e->indirect.indexed,e->indirect.dispatch,e->indirect.other,e->n,(void *)e->count_buffer,(unsigned long long)e->count_offset);
    if(e->kind==4)log_msg("SR MV_BUNDLE window=%s qpc=%lld list=%p bundle=%p typePlusOne=%u body=unknown diagnosticOnly=1",which,e->qpc,(void *)e->list,(void *)e->other,e->bundle_type);
    log_msg("SR MV_TRACE_RESOURCES window=%s qpc=%lld list=%p epoch=%llu rt=%p rtId=%llu rtFmt=%u rtSize=%llux%u rtHandle=%p ds=%p dsId=%llu dsFmt=%u dsSize=%llux%u dsHandle=%p t0=%p t0Id=%llu t0Fmt=%u t0Size=%llux%u t1=%p t1Id=%llu t1Fmt=%u t1Size=%llux%u viewport=%.2f,%.2f,%.2f,%.2f scissor=%ld,%ld,%ld,%ld boundOnly=1",
        which,e->qpc,(void *)e->list,e->epoch,(void *)(uintptr_t)e->rt.addr,(unsigned long long)e->rt.id,e->rt.fmt,(unsigned long long)e->rt.w,e->rt.h,(void *)e->rt_handle,
        (void *)(uintptr_t)e->ds.addr,(unsigned long long)e->ds.id,e->ds.fmt,(unsigned long long)e->ds.w,e->ds.h,(void *)e->ds_handle,
        (void *)(uintptr_t)e->t0.addr,(unsigned long long)e->t0.id,e->t0.fmt,(unsigned long long)e->t0.w,e->t0.h,
        (void *)(uintptr_t)e->t1.addr,(unsigned long long)e->t1.id,e->t1.fmt,(unsigned long long)e->t1.w,e->t1.h,
        (double)e->vp[0],(double)e->vp[1],(double)e->vp[2],(double)e->vp[3],e->sc[0],e->sc[1],e->sc[2],e->sc[3]);
}
static void mt_dump(const char *which,const MtFrame *f){
    unsigned lost=0;for(unsigned i=0;i<AZMT_LANES;++i)lost+=f->index[i].lost;
    log_msg("SR MV_TRACE_WINDOW window=%s nextResolve=%llu list=%p epoch=%llu recording=%llu mvSeq=%llu consumed=%llu direct=%llu filtered=%llu metadataLimited=%llu lost=%u metadataIncomplete=%u qpc=%lld coverage=recording_interval_not_gpu_frame",
        which,f->resolve,(void *)f->list,f->epoch,f->recording,f->seq,f->consumed,f->direct,f->filtered,f->limited,lost,f->incomplete,f->qpc);
    for(unsigned lane=0;lane<AZMT_LANES;++lane){
        const AzmtIndex *p=&f->index[lane];
        log_msg("SR MV_TRACE_LANE window=%s lane=%u seen=%u kept=%u lost=%u",which,lane,p->seen,p->kept,p->lost);
        for(unsigned i=0;i<p->kept;++i)mt_dump_event(which,lane,&f->e[lane][azmt_at(p,i)]);
    }
}
static void mt_result(int result,ID3D12GraphicsCommandList *cl,const ListState *s){
    if(!mt_enabled())return;
    unsigned long long resolve;
    AcquireSRWLockShared(&azt_lock);resolve=azt_frame+1;ReleaseSRWLockShared(&azt_lock);
    AcquireSRWLockExclusive(&mt_lock);
    int edge=(result==2&&mt_last==1)||(result==1&&mt_in_gap);
    if(result==2&&mt_last==1)mt_in_gap=1;
    if(result==1||result==3)mt_in_gap=0;
    if(edge&&mt_reports<12){
        ++mt_reports;
        int mismatch=mt_current.list!=(uintptr_t)cl||mt_current.resolve!=resolve||!s||mt_current.epoch!=s->mt_epoch;
        log_msg("SR MV_TRACE_EDGE kind=%s nextResolve=%llu episode=%u referenceKnown=%d producerList=%p producerEpoch=%llu producerRecording=%llu boundaryMismatch=%d diagnosticOnly=1 qpc=%lld",
            result==2?"fresh_to_stale":"recovery",resolve,mt_reports,mt_reference.rt.id!=0,(void *)cl,s?s->mt_epoch:0,s?s->trace_recording_id:0,mismatch,azvis_qpc());
        if(mt_reference.rt.id)mt_dump_event("reference",0,&mt_reference);
        mt_dump("previous",&mt_previous);mt_dump("current",&mt_current);
    }
    mt_last=result;
    ReleaseSRWLockExclusive(&mt_lock);
}
