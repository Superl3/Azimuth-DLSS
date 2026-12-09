/* CPU observation only. Inter-resolve recording intervals, NOT GPU frame ownership.
   Keep all recognized MV observations, candidates and blind spots in separate bounded lanes.
   No GPU work or mutation of render state. */
#include "fh2_motion_trace_policy.h"
typedef struct {
    unsigned kind,role,variant,origin,expected,meta,bindings,n,instances,nrt,nvp,nsc,has_dsv,match,list_origin;
    unsigned long long rec,epoch,next_epoch,resolve,bind_seq;
    long long qpc,bind_qpc;
    unsigned bind_kind,detail,tid;
    DWORD ps[4],vs[4],cs[4];
    uintptr_t list,pso,other,old_list,old_pso;
    AzmtRes rt,ds,t0,t1;
    uintptr_t rt_handle,ds_handle;
    AzcIndirect indirect;unsigned indirect_known,bundle_type;
    uintptr_t count_buffer,arg_buffer;uint64_t count_offset,arg_offset,pso_stamp;
    unsigned motion_candidates,rt_slot,dispatch_z,compute,uav_candidates,uav_reg,uav_space,uav_mip,uav_plane,uav_dimension,uav_unknown;
    AzmtRes uav;
    uint64_t uav_generation,bundle_epoch,bundle_recording,arg_id,count_id;
    uintptr_t uav_handle;
    float vp[4]; LONG sc[4];
} MtEvent;
typedef struct {
    AzmtIndex index[AZMT_LANES];
    MtEvent e[AZMT_LANES][AZMT_CAP];
    unsigned long long resolve,seq,consumed,direct,filtered,limited,epoch,recording;
    uintptr_t list;
    unsigned incomplete,deep,deep_scanned,deep_skipped,deep_unknown;
    long long qpc;
} MtFrame;
static SRWLOCK mt_lock=SRWLOCK_INIT;
static MtFrame mt_pending,mt_current,mt_previous;
static MtEvent mt_reference;
static volatile LONG64 mt_viewport,mt_rtshape,mt_direct_calls,mt_filtered_calls,mt_limited_calls;
static volatile LONG mt_details;
enum { MT_DETAIL_LIMIT=512 };

static int mt_last,mt_in_gap;
static unsigned mt_reports,mt_samples,mt_episode_samples;
static volatile LONG mt_capture_once;
static volatile LONG64 mt_capture_mailbox;
static uint64_t mt_take_gap_capture(void){
    return (uint64_t)InterlockedExchange64(&mt_capture_mailbox,0);
}
static int mt_gap_capture_enabled(void){
    static volatile LONG cached;
    LONG c=InterlockedCompareExchange(&cached,0,0);
    if(!c){
        wchar_t v[2];c=GetEnvironmentVariableW(L"FH2_MOTION_GAP_CAPTURE",v,2)==1&&v[0]==L'1'?1:2;
        InterlockedCompareExchange(&cached,c,0);
    }
    return c==1;
}
static uint64_t mt_gap_start;
static volatile LONG mt_deep_capture,mt_submit_budget,mt_scan_budget,mt_scan_skipped,mt_scan_unknown,mt_uav_budget;
static volatile LONG64 mt_submit_serial;
static int mt_take_budget(volatile LONG *budget){
    LONG b=InterlockedCompareExchange(budget,0,0);
    while(b>0){
        LONG prior=InterlockedCompareExchange(budget,b-1,b);
        if(prior==b)return 1;
        b=prior;
    }
    return 0;
}
static int mt_motion_format(DXGI_FORMAT f){
    return f==DXGI_FORMAT_R16G16_FLOAT||f==DXGI_FORMAT_R32G32_FLOAT||
        f==DXGI_FORMAT_R16G16_SNORM||f==DXGI_FORMAT_R16G16_UNORM||
        f==DXGI_FORMAT_R8G8_SNORM||f==DXGI_FORMAT_R8G8_UNORM;
}
static AzmtRes mt_res(const AztDesc *d){
    if(!d||!d->res||!azt_life_live(d->life))return (AzmtRes){0};
    return (AzmtRes){d->life->identity,(uintptr_t)d->res,d->desc.Width,d->desc.Height,(unsigned)d->format};
}
/* Inspect actual tracked RTV descriptors in the bounded gap sample only.
   Contiguous RTV arrays are resolved with the observed heap increment.
   Missing heap/descriptor coverage is not silently counted as absence. */
static unsigned mt_motion_targets(const ListState *s,LONG64 shape,AzmtRes *first,uintptr_t *handle,unsigned *slot){
    if(!s||!shape){InterlockedIncrement(&mt_scan_unknown);return 0;}
    if(!s->num_rtv)return 0;
    unsigned found=0;
    AcquireSRWLockShared(&azt_lock);
    AztHeap *base=s->rtv_single?azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV):NULL;
    for(unsigned i=0;i<s->num_rtv&&i<8;++i){
        SIZE_T h;
        if(s->rtv_single){
            if(i&&(!base||!base->inc||s->rtv[0].ptr>SIZE_MAX-(SIZE_T)i*base->inc||
                   (s->rtv[0].ptr-base->cpu)/base->inc+i>=base->count)){
                InterlockedIncrement(&mt_scan_unknown);break;
            }
            h=s->rtv[0].ptr+(i?(SIZE_T)i*base->inc:0);
        }else h=s->rtv[i].ptr;
        AzmtRes v=mt_res(azt_slot(azt_heap_for_cpu(h,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),h,0));
        if(!v.id){InterlockedIncrement(&mt_scan_unknown);continue;}
        if(!mt_motion_format((DXGI_FORMAT)v.fmt)||
           !azmt_motion_extent(v.w,v.h,(unsigned)(shape>>32),(unsigned)shape))continue;
        if(!found){*first=v;*handle=h;*slot=i;}
        ++found;
    }
    ReleaseSRWLockShared(&azt_lock);
    return found;
}
/* Bound table inspection is CPU evidence only. It does not assert that
   a shader accesses a descriptor, or that recorded work executed. */
static AztDesc *mt_table_slot(const ListState *s,int compute,const AzrbSchemaRow *row,unsigned k,uintptr_t *cpu_out,uint64_t *generation){
    if(row->root>=AZRB_TABLES||row->offset>UINT_MAX-k)return NULL;
    uint64_t mask=compute?s->trace_compute_mask:s->trace_tables_mask;
    if(!(mask&azrb_bit(row->root)))return NULL;
    const D3D12_GPU_DESCRIPTOR_HANDLE *tables=compute?s->trace_compute_tables:s->tables;
    AztDesc *result=NULL;unsigned hits=0;
    for(unsigned i=0;i<s->num_heaps&&i<2;++i){
        AztHeap *h=azt_bound_heap(s,i);uintptr_t cpu;
        if(!h||h->type!=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV||
           !azroute_descriptor_cpu(tables[row->root].ptr,h->gpu,h->cpu,h->inc,h->count,row->offset+k,&cpu))continue;
        ++hits;result=azt_slot(h,cpu,0);*cpu_out=cpu;*generation=h->generation;
    }
    return hits==1?result:NULL;
}
/* Cutscene bokeh: does the current dispatch bind the target as a UAV?
   Caller holds azt_lock. 0 = no bound table UAV can be the target (root
   UAVs are buffers by API), 1 = target bound, 2 = unknown (fail closed). */
static int azbk_dispatch_uav(const ListState *s,uintptr_t target,const char **why){
    *why="ok";
    if(!s||s->trace_bindings_uncertain||!s->trace_bindings_known||!s->pso){*why="bindings";return 2;}
    AztPso info;AztPso *p=azt_pso_get(s->pso,&info);
    if(!p){*why="pso_untracked";return 2;}
    if(!p->compute){*why="pso_not_compute";return 2;}
    AztRoot *root=azt_bound_root(s,1);
    AzrpRootEvidence schema={0};
    if(!root||!p->root_id||p->root_id!=root->life->id||p->rs!=root->rs||
       !azrp_schema_copy(root,&schema)||schema.overflow||schema.flags&0xc00u){*why="root";return 2;}
    unsigned seen=0;
    for(unsigned i=0;i<schema.rows;++i){
        const AzrbSchemaRow *row=&schema.row[i];
        if(row->type!=AZRB_UAV||row->kind!=AZRB_TABLE)continue;
        if(row->count==UINT_MAX||row->count>64){*why="range_size";return 2;}
        for(unsigned k=0;k<row->count;++k){
            if(++seen>256){*why="slot_budget";return 2;}
            uintptr_t cpu=0;uint64_t generation=0;
            AztDesc *d=mt_table_slot(s,1,row,k,&cpu,&generation);
            if(!d){*why="slot_unresolved";return 2;}
            if(d->uav_kind==1)continue;
            if(d->uav_kind!=2||!d->motion_uav){*why="slot_unclassified";return 2;}
            if(!azt_life_live(d->motion_uav->life)){*why="slot_stale";return 2;}
            if(d->motion_uav->resource==target){*why="target_bound";return 1;}
        }
    }
    return 0;
}
static void mt_uav_candidates(const ListState *s,const AztPso *p,LONG64 shape,MtEvent *e){
    if(!s||!p||!shape||!s->mt_origin||s->trace_bindings_uncertain||!s->trace_bindings_known){++e->uav_unknown;return;}
    int compute=p->compute!=0;
    AztRoot *root=azt_bound_root(s,compute);
    AzrpRootEvidence schema={0};
    if(!root||!p->root_id||p->root_id!=root->life->id||p->rs!=root->rs||
       !azrp_schema_copy(root,&schema)||schema.overflow||schema.flags&0xc00u){
        ++e->uav_unknown;return;
    }
    unsigned hits[2]={0};
    unsigned local=0;
    for(unsigned i=0;i<schema.rows;++i){
        const AzrbSchemaRow *row=&schema.row[i];
        int uav=row->type==AZRB_UAV;
        int input=compute&&row->type==AZRB_SRV&&row->space==0&&row->reg<2;
        if(!uav&&!input)continue;
        if(row->kind!=AZRB_TABLE){if(uav)++e->uav_unknown;continue;}
        unsigned count=row->count;
        if(input&&count>2-row->reg)count=2-row->reg;
        for(unsigned k=0;k<count;++k){
            if(local++>=128||!mt_take_budget(&mt_uav_budget)){++e->uav_unknown;return;}
            uintptr_t cpu=0;uint64_t generation=0;
            AztDesc *d=mt_table_slot(s,compute,row,k,&cpu,&generation);
            if(!d){++e->uav_unknown;continue;}
            if(input){
                AzmtRes v=mt_res(d);unsigned reg=row->reg+k;
                if(v.id&&d->shadow_valid&&d->shadow_type==AZRB_SRV){
                    ++hits[reg];if(reg)e->t1=v;else e->t0=v;
                }
                continue;
            }
            AztMotionUav *u=d->motion_uav;
            if(!u||!azt_life_live(u->life)){++e->uav_unknown;continue;}
            /* Include any format at learned half/full extent. Packed/4-channel
               motion must not disappear because of the original 2-channel filter. */
            if(!azmt_motion_extent(u->width,u->height,(unsigned)(shape>>32),(unsigned)shape))continue;
            if(!e->uav_candidates++){
                e->uav=(AzmtRes){u->life->identity,u->resource,u->width,u->height,u->format};
                e->uav_handle=cpu;e->uav_generation=generation;e->uav_reg=row->reg+k;e->uav_space=row->space;
                e->uav_mip=u->mip;e->uav_plane=u->plane;e->uav_dimension=u->dimension;
            }
        }
    }
    if(compute){if(hits[0]!=1)e->t0=(AzmtRes){0};if(hits[1]!=1)e->t1=(AzmtRes){0};}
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
static void mt_draw_ex(unsigned kind,ID3D12GraphicsCommandList *cl,ListState *s,int role,int variant,UINT n,UINT instances,const void *other,ID3D12Resource *arg,UINT64 ao,ID3D12Resource *count,UINT64 offset,UINT dispatch_z){
    if(!mt_enabled())return;
    const int direct=kind==1||kind==2;
    const int unknown=!s||s->list!=cl||!s->pso||!s->mt_origin;
    /* Retain exact MV, fullscreen primitive candidates, same learned viewport,
       missing state, and all indirect/bundle/dispatch counts. Other draws are
       explicitly counted as filtered; this is not an exhaustive shader trace. */
    const LONG64 vp=InterlockedCompareExchange64(&mt_viewport,0,0);
    int samevp=s&&s->num_rtv==1&&!s->has_dsv&&s->num_vp==1&&vp&&s->vp[0].Width==(float)(unsigned)(vp>>32)&&s->vp[0].Height==(float)(unsigned)vp;
    const LONG64 shape=InterlockedCompareExchange64(&mt_rtshape,0,0);
    ViewEntry rvb;
    const ViewEntry *rv=(s&&s->num_rtv==1&&shape&&view_find(s->rtv[0].ptr,&rvb))?&rvb:NULL;
    int samert=rv&&rv->width==(unsigned)(shape>>32)&&rv->height==(unsigned)shape;
    AzmtRes motion_rt={0};uintptr_t motion_handle=0;unsigned motion_slot=0;
    unsigned motion_count=0;int deep=0;
    if(InterlockedCompareExchange(&mt_deep_capture,0,0)){
        if(mt_take_budget(&mt_scan_budget)){
            deep=1;motion_count=mt_motion_targets(s&&s->list==cl?s:NULL,shape,&motion_rt,&motion_handle,&motion_slot);
        }
        else InterlockedIncrement(&mt_scan_skipped);
    }
    if(direct)InterlockedIncrement64(&mt_direct_calls);
    int candidate=deep||motion_count||role==ROLE_MV||unknown||!direct||samevp||samert||
        (s&&s->num_rtv==1&&s->num_vp==1&&!s->has_dsv&&instances==1&&n<=6&&n>=3);
    if(!candidate){
        InterlockedIncrement64(&mt_filtered_calls);
        return;
    }
    MtEvent e={0};e.kind=kind;e.role=(unsigned)role;e.variant=(unsigned)variant;e.n=n;e.instances=instances;
    e.dispatch_z=dispatch_z;e.list=(uintptr_t)cl;e.other=(uintptr_t)other;e.qpc=azvis_qpc();e.tid=GetCurrentThreadId();
    if(kind==3){e.indirect_known=azc_indirect_info((ID3D12CommandSignature *)other,&e.indirect);e.count_buffer=(uintptr_t)count;e.count_offset=offset;e.arg_buffer=(uintptr_t)arg;e.arg_offset=ao;}
    if(kind==4&&other){
        e.bundle_type=(unsigned)((ID3D12GraphicsCommandList *)other)->lpVtbl->GetType((ID3D12GraphicsCommandList *)other)+1u;
        ListState *body=state_for((ID3D12GraphicsCommandList *)other);
        if(body){e.bundle_epoch=body->mt_epoch;e.bundle_recording=body->trace_recording_id;}
    }
    /* Exact recognized MV and matching target geometry get priority. Other
       candidates remain counted even when detailed metadata is limited. */
    const int detail=deep||role==ROLE_MV||motion_count||samert||samevp||InterlockedIncrement(&mt_details)<=MT_DETAIL_LIMIT;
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
        AztPso pso_meta;AztPso *p=(s->direct_recording||((kind==10||kind==3||kind==11||kind==12)&&s->mt_origin))?azt_pso_get(s->pso,&pso_meta):NULL;
        if(p){e.meta=1;e.pso_stamp=p->object_stamp;e.origin=p->origin;e.compute=p->compute!=0;if(e.compute)memcpy(e.cs,p->hash,16);else{memcpy(e.ps,p->hash,16);memcpy(e.vs,p->vs_hash,16);}
            e.expected=e.ps[0]==0x8a12870f&&e.ps[1]==0x60f7c6e9&&e.ps[2]==0x21d28459&&e.ps[3]==0x07b63a84;}
        if(s->num_rtv==1)e.rt=mt_res(azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0));
        if(motion_count){e.motion_candidates=motion_count;e.rt_slot=motion_slot;e.rt=motion_rt;e.rt_handle=motion_handle;}
        if(s->has_dsv){
            e.ds=mt_res(azt_slot(azt_heap_for_cpu(s->dsv.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_DSV),s->dsv.ptr,0));
            if(!e.ds.id){ViewEntry vb;const ViewEntry *v=view_find(s->dsv.ptr,&vb)?&vb:NULL;if(v)e.ds=(AzmtRes){0,(uintptr_t)v->resource,v->width,v->height,(unsigned)v->format};}
        }
        AztRoot *root=azt_bound_root(s,0);
        unsigned hits[2]={0};
        if(root&&p&&azt_pso_root_matches(p,s)&&!s->trace_bindings_uncertain)
            for(unsigned i=0;i<root->count;++i){const AztRange *x=&root->ranges[i];if(x->space)continue;
                for(unsigned reg=0;reg<2;++reg)if(reg>=x->reg&&reg-x->reg<x->count){
                    AzmtRes a=mt_res(azt_bound_srv(s,x,reg-x->reg));if(a.id){++hits[reg];if(reg)e.t1=a;else e.t0=a;}
                }}
        if(hits[0]!=1)e.t0=(AzmtRes){0};if(hits[1]!=1)e.t1=(AzmtRes){0};
        if(deep&&(kind==1||kind==2||kind==3||kind==10))mt_uav_candidates(s,p,shape,&e);
        if(kind==3){
            AztState *as=azt_state(arg,0),*cs=azt_state(count,0);
            if(as&&azt_life_live(as->life))e.arg_id=as->life->identity;
            if(cs&&azt_life_live(cs->life))e.count_id=cs->life->identity;
        }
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
    }else if(e.uav_candidates)mt_store(6,&e);
    else if(motion_count)mt_store(5,&e);
    else if(!direct)mt_store(2,&e);
    else if(unknown||e.expected||(detail&&!e.meta))mt_store(3,&e);
    else if(e.match&3u)mt_store(1,&e);
    else if(!deep||samevp||samert||unknown)mt_store(4,&e);
    else InterlockedIncrement64(&mt_filtered_calls);
    if(e.uav_unknown)InterlockedIncrement(&mt_scan_unknown);
    ReleaseSRWLockExclusive(&mt_lock);
}
static void mt_draw(unsigned kind,ID3D12GraphicsCommandList *cl,ListState *s,int role,int variant,UINT n,UINT instances,const void *other){
    mt_draw_ex(kind,cl,s,role,variant,n,instances,other,NULL,0,NULL,0,0);
}
static void mt_indirect(ID3D12GraphicsCommandList *cl,ListState *s,ID3D12CommandSignature *sig,UINT max,ID3D12Resource *arg,UINT64 ao,ID3D12Resource *count,UINT64 offset){
    mt_draw_ex(3,cl,s,0,0,max,0,sig,arg,ao,count,offset,0);
}
static void mt_dispatch(ID3D12GraphicsCommandList *cl,ListState *s,UINT x,UINT y,UINT z){
    mt_draw_ex(10,cl,s,0,0,x,y,NULL,NULL,0,NULL,0,z);
}
/* Submission observation, not a GPU completion fence. Limit the number
   of calls and lists even if a scene never reaches another resolve. */
static uint64_t mt_submit_begin(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists){
    if(!mt_enabled())return 0;
    if(!mt_take_budget(&mt_submit_budget))return 0;
    uint64_t call=(uint64_t)InterlockedIncrement64(&mt_submit_serial);
    unsigned kept=lists?(n<AZMT_SUBMIT_LISTS?n:AZMT_SUBMIT_LISTS):0;
    log_msg("SR MV_SUBMIT_BEGIN call=%llu queue=%p count=%u retained=%u truncated=%u qpc=%lld diagnosticOnly=1",
        (unsigned long long)call,(void *)q,n,kept,n-kept,azvis_qpc());
    for(unsigned i=0;i<kept;++i){
        ListState *s=state_for((ID3D12GraphicsCommandList *)lists[i]);
        log_msg("SR MV_SUBMIT_LIST call=%llu index=%u list=%p recording=%llu epoch=%llu qpc=%lld",
            (unsigned long long)call,i,(void *)lists[i],s?s->trace_recording_id:0,s?s->mt_epoch:0,azvis_qpc());
    }
    return call;
}
static void mt_submit_end(uint64_t call){
    if(call)log_msg("SR MV_SUBMIT_RETURN call=%llu qpc=%lld gpuComplete=0",(unsigned long long)call,azvis_qpc());
}
static void mt_boundary(ID3D12GraphicsCommandList *cl,const ListState *s){
    if(!mt_enabled())return;
    unsigned long long resolve;
    AcquireSRWLockShared(&azt_lock);resolve=azt_frame+1;ReleaseSRWLockShared(&azt_lock);
    AcquireSRWLockExclusive(&mt_lock);
    mt_previous=mt_current;mt_current=mt_pending;
    mt_current.deep=(unsigned)InterlockedExchange(&mt_deep_capture,0);
    LONG remaining=InterlockedExchange(&mt_scan_budget,0);
    mt_current.deep_scanned=mt_current.deep?(unsigned)(AZMT_DEEP_DRAWS-remaining):0;
    mt_current.deep_skipped=(unsigned)InterlockedExchange(&mt_scan_skipped,0);
    mt_current.deep_unknown=(unsigned)InterlockedExchange(&mt_scan_unknown,0);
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
    log_msg("SR MV_TRACE_EVENT window=%s lane=%u kind=%u tid=%u list=%p oldList=%p epoch=%llu nextEpoch=%llu listOrigin=%u recording=%llu bindKind=%u bindSeq=%llu bindQpc=%lld detail=%u ps=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx pso=%p oldPso=%p origin=%u meta=%u psoStamp=%llu expectedMV=%u role=%u variant=%u n=%u instances=%u other=%p rtCount=%u dsv=%u vpCount=%u scCount=%u bindings=%u match=%u nextResolve=%llu qpc=%lld",
        which,lane,e->kind,e->tid,(void *)e->list,(void *)e->old_list,e->epoch,e->next_epoch,e->list_origin,e->rec,e->bind_kind,e->bind_seq,e->bind_qpc,e->detail,
        (unsigned long)e->ps[0],(unsigned long)e->ps[1],(unsigned long)e->ps[2],(unsigned long)e->ps[3],
        (unsigned long)e->vs[0],(unsigned long)e->vs[1],(unsigned long)e->vs[2],(unsigned long)e->vs[3],
        (void *)e->pso,(void *)e->old_pso,e->origin,e->meta,(unsigned long long)e->pso_stamp,e->expected,e->role,e->variant,e->n,e->instances,(void *)e->other,
        e->nrt,e->has_dsv,e->nvp,e->nsc,e->bindings,e->match,e->resolve,e->qpc);
    if(e->kind==3)log_msg("SR MV_INDIRECT_SIGNATURE window=%s qpc=%lld list=%p signature=%p known=%u stride=%u args=%u draw=%u indexed=%u dispatch=%u other=%u max=%u countBuffer=%p countOffset=%llu argBuffer=%p argOffset=%llu argId=%llu countId=%llu executedCount=unknown diagnosticOnly=1",
        which,e->qpc,(void *)e->list,(void *)e->other,e->indirect_known,e->indirect.stride,e->indirect.count,e->indirect.draws,e->indirect.indexed,e->indirect.dispatch,e->indirect.other,e->n,(void *)e->count_buffer,(unsigned long long)e->count_offset,(void *)e->arg_buffer,(unsigned long long)e->arg_offset,(unsigned long long)e->arg_id,(unsigned long long)e->count_id);
    if(e->kind==4)log_msg("SR MV_BUNDLE window=%s qpc=%lld list=%p bundle=%p typePlusOne=%u bodyEpoch=%llu bodyRecording=%llu bodyExecuted=unknown diagnosticOnly=1",which,e->qpc,(void *)e->list,(void *)e->other,e->bundle_type,(unsigned long long)e->bundle_epoch,(unsigned long long)e->bundle_recording);
    if(e->compute||e->kind==10)log_msg("SR MV_COMPUTE window=%s qpc=%lld list=%p recording=%llu epoch=%llu cs=%08lx-%08lx-%08lx-%08lx groups=%u,%u,%u meta=%u diagnosticOnly=1",
        which,e->qpc,(void *)e->list,e->rec,e->epoch,(unsigned long)e->cs[0],(unsigned long)e->cs[1],(unsigned long)e->cs[2],(unsigned long)e->cs[3],
        e->n,e->instances,e->dispatch_z,e->meta);
    if(e->uav_candidates||e->uav_unknown)log_msg("SR MV_UAV_CANDIDATE window=%s qpc=%lld list=%p recording=%llu epoch=%llu candidates=%u unresolved=%u resource=%p id=%llu size=%llux%u fmt=%u reg=%u space=%u handle=%p heapGeneration=%llu mip=%u plane=%u dimension=%u boundOnly=1",
        which,e->qpc,(void *)e->list,e->rec,e->epoch,e->uav_candidates,e->uav_unknown,
        (void *)(uintptr_t)e->uav.addr,(unsigned long long)e->uav.id,(unsigned long long)e->uav.w,e->uav.h,e->uav.fmt,
        e->uav_reg,e->uav_space,(void *)e->uav_handle,(unsigned long long)e->uav_generation,e->uav_mip,e->uav_plane,e->uav_dimension);
    log_msg("SR MV_TRACE_RESOURCES window=%s qpc=%lld list=%p epoch=%llu rt=%p rtId=%llu rtFmt=%u rtSize=%llux%u rtHandle=%p rtSlot=%u motionCandidates=%u ds=%p dsId=%llu dsFmt=%u dsSize=%llux%u dsHandle=%p t0=%p t0Id=%llu t0Fmt=%u t0Size=%llux%u t1=%p t1Id=%llu t1Fmt=%u t1Size=%llux%u viewport=%.2f,%.2f,%.2f,%.2f scissor=%ld,%ld,%ld,%ld boundOnly=1",
        which,e->qpc,(void *)e->list,e->epoch,(void *)(uintptr_t)e->rt.addr,(unsigned long long)e->rt.id,e->rt.fmt,(unsigned long long)e->rt.w,e->rt.h,(void *)e->rt_handle,e->rt_slot,e->motion_candidates,
        (void *)(uintptr_t)e->ds.addr,(unsigned long long)e->ds.id,e->ds.fmt,(unsigned long long)e->ds.w,e->ds.h,(void *)e->ds_handle,
        (void *)(uintptr_t)e->t0.addr,(unsigned long long)e->t0.id,e->t0.fmt,(unsigned long long)e->t0.w,e->t0.h,
        (void *)(uintptr_t)e->t1.addr,(unsigned long long)e->t1.id,e->t1.fmt,(unsigned long long)e->t1.w,e->t1.h,
        (double)e->vp[0],(double)e->vp[1],(double)e->vp[2],(double)e->vp[3],e->sc[0],e->sc[1],e->sc[2],e->sc[3]);
}
static void mt_dump(const char *which,const MtFrame *f){
    unsigned lost=0;for(unsigned i=0;i<AZMT_LANES;++i)lost+=f->index[i].lost;
    log_msg("SR MV_TRACE_WINDOW window=%s nextResolve=%llu list=%p epoch=%llu recording=%llu mvSeq=%llu consumed=%llu direct=%llu filtered=%llu metadataLimited=%llu lost=%u metadataIncomplete=%u deep=%u deepScanned=%u deepBudgetSkipped=%u deepUnresolved=%u qpc=%lld coverage=recording_interval_not_gpu_frame",
        which,f->resolve,(void *)f->list,f->epoch,f->recording,f->seq,f->consumed,f->direct,f->filtered,f->limited,lost,f->incomplete,f->deep,f->deep_scanned,f->deep_skipped,f->deep_unknown,f->qpc);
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
    if(result==2&&mt_last==1){
        mt_in_gap=1;mt_gap_start=resolve;mt_episode_samples=0;
        if(azmt_capture_allowed(mt_gap_capture_enabled(),azvis_owned_session,1,azsl_fg_requested_for_blur())&&
           !InterlockedCompareExchange(&mt_capture_once,1,0)){
            InterlockedExchange64(&mt_capture_mailbox,(LONG64)resolve);
            log_msg("SR MV_CAPTURE_QUEUED resolve=%llu qpc=%lld diagnosticOnly=1",resolve,azvis_qpc());
        }
    }
    if(result==1||result==3)mt_in_gap=0;
    if(edge&&mt_reports<12){
        ++mt_reports;
        int mismatch=mt_current.list!=(uintptr_t)cl||mt_current.resolve!=resolve||!s||mt_current.epoch!=s->mt_epoch;
        log_msg("SR MV_TRACE_EDGE kind=%s nextResolve=%llu episode=%u referenceKnown=%d producerList=%p producerEpoch=%llu producerRecording=%llu boundaryMismatch=%d diagnosticOnly=1 qpc=%lld",
            result==2?"fresh_to_stale":"recovery",resolve,mt_reports,mt_reference.rt.id!=0,(void *)cl,s?s->mt_epoch:0,s?s->trace_recording_id:0,mismatch,azvis_qpc());
        if(mt_reference.rt.id)mt_dump_event("reference",0,&mt_reference);
        mt_dump("previous",&mt_previous);mt_dump("current",&mt_current);
    }
    if(mt_current.deep){
        log_msg("SR MV_TRACE_SAMPLE resolve=%llu sample=%u result=%d diagnosticOnly=1",resolve,mt_samples,result);
        mt_dump("gap_sample",&mt_current);
        mt_current.deep=0;
    }
    if(result==2&&mt_in_gap&&azmt_gap_sample_due(mt_episode_samples,mt_samples,mt_gap_start,resolve)){
        ++mt_samples;++mt_episode_samples;
        InterlockedExchange(&mt_uav_budget,AZMT_UAV_SCAN_SLOTS);
        InterlockedExchange(&mt_scan_budget,AZMT_DEEP_DRAWS);
        InterlockedExchange(&mt_submit_budget,AZMT_SUBMIT_CALLS);
        InterlockedExchange(&mt_deep_capture,1);
    }
    mt_last=result;
    ReleaseSRWLockExclusive(&mt_lock);
}
