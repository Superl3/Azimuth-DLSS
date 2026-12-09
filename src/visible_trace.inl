/* Value-only output lineage. Never retain swapchain/backbuffer COM
   interfaces, never poll or patch Present/Present1. Use the existing
   factory's short-lived FG creation snapshot; release behavior unchanged.
   Present/COMMON barriers and submissions are candidates, not Present.
   Actual presents/display require independent ETW/video evidence. */
#define AZVIS_EVENTS 128u
#define AZVIS_BARRIERS 128u
static SRWLOCK azvis_trace_lock=SRWLOCK_INIT;
static AzvisChainIdentity azvis_chains[AZVIS_CHAINS];
static AzvisBufferSamples azvis_size_mismatch_samples; /* Protected by azt_lock. */
static volatile LONG64 azvis_create_serial;
static int azvis_trace_closed;
static volatile LONG azvis_trace_active;
static int azvis_observing(void){return InterlockedCompareExchange(&azvis_trace_active,0,0)!=0;}
typedef struct {
    uintptr_t resource,list,queue;
    unsigned long long resolve,recording;
    long long qpc;
    int submitted,ambiguous,copy,routed;
} AzvisEvent;
static AzvisEvent azvis_events[AZVIS_EVENTS];
static unsigned azvis_event_next,azvis_event_count,azvis_edge_logs,azvis_hud_logs;
typedef struct {
    uintptr_t resource,list;
    unsigned long long resolve,recording;
    AzvisBufferMatch match;
    int routed,submitted;
} AzvisBarrier;
static AzvisBarrier azvis_barriers[AZVIS_BARRIERS];
static unsigned azvis_barrier_next,azvis_barrier_count;
static unsigned azvis_candidates,azvis_routed,azvis_submitted_routed;
static uintptr_t azvis_hud_target;
static unsigned long long azvis_hud_resolve;
static long long azvis_qpc(void){LARGE_INTEGER t;QueryPerformanceCounter(&t);return (long long)t.QuadPart;}
static PVOID volatile azc_postfx_watch;
static volatile LONG azc_postfx_watch_rows;
static void azc_postfx_watch_input(ID3D12Resource *input,uint64_t identity,uint64_t resolve){
    if(!input||!identity||InterlockedCompareExchangePointer(&azc_postfx_watch,NULL,NULL))return;
    if(!InterlockedCompareExchangePointer(&azc_postfx_watch,input,NULL))
        log_msg("SR CUTSCENE_INPUT_WATCH resolve=%llu input=%p inputId=%llu scope=observed_commands",
            (unsigned long long)resolve,(void *)input,(unsigned long long)identity);
}
/* Session-wide, bounded: every fullscreen draw with the cutscene writer PS,
   independent of the post-loss watch, so frames before the first input
   switch are covered. Records bound t0..t2 identities only (boundOnly). */
static volatile LONG azc_writer_origin_rows,azc_writer_origin_total;
static volatile LONG64 azc_writer_origin_last_resolve;
static void azc_writer_origin(ID3D12GraphicsCommandList *cl,const ListState *s,const char *method,UINT a,UINT b,UINT c,UINT d){
    if(strcmp(method,"DrawInstanced")||a!=3||b!=1||c||d||s->num_rtv!=1||!s->pso)return;
    static const DWORD writer[4]={0x8be9a6a4,0xd54e8504,0xaff9cd2a,0x08351917};
    AcquireSRWLockShared(&azt_lock);
    AztPso info;AztPso *p=azt_pso_get(s->pso,&info);
    if(!p||memcmp(p->hash,writer,16)){ReleaseSRWLockShared(&azt_lock);return;}
    LONG total=InterlockedIncrement(&azc_writer_origin_total);
    unsigned long long resolve=azt_frame;
    unsigned long long prev=(unsigned long long)InterlockedExchange64(&azc_writer_origin_last_resolve,(LONG64)resolve);
    /* A run is consecutive resolves with at least one writer draw. */
    int run_start=prev!=resolve&&prev+1!=resolve;
    ViewEntry viewb;
    const ViewEntry *view=view_find(s->rtv[0].ptr,&viewb)?&viewb:NULL;
    ID3D12Resource *rt=view?view->resource:NULL;
    AztState *rs=rt?azt_state(rt,0):NULL;
    unsigned long long rt_id=rs&&rs->life?rs->life->identity:0;
    /* First draws, then one row per run start (prevResolve = end of the
       previous run), capped. */
    LONG row=0;
    if(run_start||total<=4||!(total%256))row=InterlockedIncrement(&azc_writer_origin_rows);
    if(row&&row<=160){
        void *t[3]={0};unsigned long long tid[3]={0};
        AztRoot *root=azt_bound_root(s,0);
        if(root)for(UINT i=0;i<root->count;++i)for(UINT j=0;j<root->ranges[i].count;++j){
            UINT reg=root->ranges[i].reg+j;
            if(reg>2||root->ranges[i].space)continue;
            AztDesc *binding=azt_bound_srv((ListState *)s,&root->ranges[i],j);
            if(binding&&binding->res){t[reg]=binding->res;tid[reg]=binding->life?binding->life->identity:0;}
        }
        AztState *t0s=t[0]?azt_state((ID3D12Resource *)t[0],0):NULL;
        log_msg("SR CUTSCENE_WRITER_ORIGIN row=%ld total=%ld resolve=%llu prevResolve=%llu runStart=%d recording=%llu list=%p rt=%p rtId=%llu t0=%p t0Id=%llu t1=%p t1Id=%llu t2=%p t2Id=%llu t0Known=%d t0State=0x%x t0StateRecording=%llu sceneUnmodified=%d watch=%p bindingsKnown=%d uncertain=%d qpc=%lld boundOnly=1 recordedOnly=1",
            (long)row,(long)total,resolve,prev,run_start,s->trace_recording_id,(void *)cl,(void *)rt,rt_id,t[0],tid[0],t[1],tid[1],t[2],tid[2],
            t0s?t0s->known:0,t0s?(unsigned)t0s->state:0u,t0s?(unsigned long long)t0s->recording:0ULL,azt_pending.unmodified,
            InterlockedCompareExchangePointer(&azc_postfx_watch,NULL,NULL),s->trace_bindings_known,s->trace_bindings_uncertain,azvis_qpc());
    }
    ReleaseSRWLockShared(&azt_lock);
}
static void azc_postfx_watch_work(ID3D12GraphicsCommandList *cl,const ListState *s,const char *method,
    ID3D12Resource *dst,ID3D12Resource *src,UINT a,UINT b,UINT c,UINT d){
    if(!azc_scene_enabled||!s)return;
    azc_writer_origin(cl,s,method,a,b,c,d);
    void *watch=InterlockedCompareExchangePointer(&azc_postfx_watch,NULL,NULL);
    if(!watch||InterlockedCompareExchange(&azc_postfx_watch_rows,0,0)>=160)return;
    int bound_rtv=0;
    /* ExecuteIndirect draws (e.g. bokeh sprites) also write bound RTVs. */
    if((!strncmp(method,"Draw",4)||!strcmp(method,"ExecuteIndirect"))&&!(s->num_rtv>1&&s->rtv_single)){
        for(UINT i=0;i<s->num_rtv&&i<8;++i){
            ViewEntry viewb;
            const ViewEntry *view=view_find(s->rtv[i].ptr,&viewb)?&viewb:NULL;
            if(view&&view->resource==watch){bound_rtv=1;break;}
        }
    }
    if((void *)dst!=watch&&(void *)src!=watch&&!bound_rtv)return;
    static const DWORD extraction[4]={0x8be9a6a4,0xd54e8504,0xaff9cd2a,0x08351917};
    DWORD hash[4]={0};int known_extraction=0;
    if(bound_rtv){
        AcquireSRWLockShared(&azt_lock);
        AztPso info;AztPso *p=azt_pso_get(s->pso,&info);
        if(p)memcpy(hash,p->hash,16);
        ReleaseSRWLockShared(&azt_lock);
        known_extraction=!memcmp(hash,extraction,16);
    }
    /* Extraction draws repeat every frame; keep the budget for other writers. */
    static volatile LONG extraction_rows;
    if(known_extraction&&InterlockedIncrement(&extraction_rows)>4)return;
    LONG row=InterlockedIncrement(&azc_postfx_watch_rows);
    if(row>160)return;
    log_msg("SR CUTSCENE_INPUT_WORK row=%ld resolve=%llu recording=%llu list=%p method=%s watch=%p src=%p dst=%p rtvBound=%d numRtv=%u pso=%p ps=%08lx-%08lx-%08lx-%08lx extraction=%d args=%u,%u,%u,%u qpc=%lld recordedOnly=1",
        (long)row,azt_frame,s->trace_recording_id,(void *)cl,method,watch,(void *)src,(void *)dst,bound_rtv,s->num_rtv,(void *)s->pso,
        (unsigned long)hash[0],(unsigned long)hash[1],(unsigned long)hash[2],(unsigned long)hash[3],known_extraction,a,b,c,d,azvis_qpc());
    static volatile LONG other_writer_rows;
    if(bound_rtv&&!known_extraction&&InterlockedIncrement(&other_writer_rows)<=8){
        AcquireSRWLockShared(&azt_lock);
        AztRoot *root=azt_bound_root(s,0);
        unsigned scanned=0,logged=0;
        if(root)for(UINT i=0;i<root->count&&scanned<256&&logged<32;++i)
            for(UINT j=0;j<root->ranges[i].count&&scanned<256&&logged<32;++j){
                ++scanned;
                AztDesc *binding=azt_bound_srv((ListState *)s,&root->ranges[i],j);
                if(!binding||!binding->res)continue;
                ++logged;
                log_msg("SR CUTSCENE_WRITER_BIND row=%ld recording=%llu reg=%u space=%u resource=%p id=%llu format=%u size=%llux%u root=%u boundOnly=1",
                    (long)row,s->trace_recording_id,root->ranges[i].reg+j,root->ranges[i].space,(void *)binding->res,
                    (unsigned long long)(binding->life?binding->life->identity:0),(unsigned)binding->format,
                    (unsigned long long)binding->desc.Width,binding->desc.Height,root->ranges[i].root);
            }
        log_msg("SR CUTSCENE_WRITER_COVERAGE row=%ld scanned=%u logged=%u truncated=%d rootKnown=%d bindingsKnown=%d uncertain=%d shaderAccessProven=0",
            (long)row,scanned,logged,scanned==256||logged==32,root!=NULL,s->trace_bindings_known,s->trace_bindings_uncertain);
        ReleaseSRWLockShared(&azt_lock);
    }
}
static int visible_work_detail_enabled(void){return !azsl_owned_play_compact&&!dlss_sr_play_mode();}
/* The work counter is unchanged for the previously intercepted methods.
   Record the actual method and identities only in the short watched
   tail, never infer shader access from a bound descriptor. */
/* Cutscene bokeh lineage (fh2_bokeh_lineage_policy.h). Records only CPU
   facts on the native command stream; never changes native work. */
static const DWORD azbk_extract_ps[4]={0x8be9a6a4,0xd54e8504,0xaff9cd2a,0x08351917};
static const DWORD azbk_sprite_ps[4]={0x6aae0131,0x41ca9d0d,0xc7fb4145,0x912fb206};
static volatile LONG azbk_begin_rows,azbk_reject_rows;
/* Owned native-resolution copies of the extraction source. Slots are retired
   through preview_capture GPU fences before reuse; allocated/committed outside
   azt_lock (device hooks may take azt_lock). Kept in PIXEL_SHADER_RESOURCE. */
#define AZBK_COPIES 8
static int azbk_dispatch_uav(const ListState *s,uintptr_t target,const char **why);
static ID3D12Resource *azbk_copy_acquire(unsigned *slot_out);
static void azbk_copy_commit(unsigned slot,ID3D12GraphicsCommandList *cl,uint64_t recording,int recorded);
static volatile LONG azbk_dispatch_rows;
static void azbk_note_work(ID3D12GraphicsCommandList *cl,const ListState *s,const char *method,ID3D12Resource *dst,UINT a,UINT b,UINT c,UINT d){
    if(!azvis_owned_cutscene_sr||!s)return;
    int draw=!strncmp(method,"Draw",4)||!strcmp(method,"ExecuteIndirect");
    int extract_shape=!strcmp(method,"DrawInstanced")&&a==3&&b==1&&!c&&!d&&s->num_rtv==1&&s->pso&&
        cl->lpVtbl->GetType(cl)==D3D12_COMMAND_LIST_TYPE_DIRECT;
    /* Racy pre-check only; azbk is read and written under azt_lock. */
    if(!extract_shape&&!(azbk.valid&&azbk.list==(uintptr_t)cl))return;
    ID3D12Resource *rts[8]={0};UINT nrt=0;
    if(draw)for(UINT i=0;i<s->num_rtv&&i<8;++i){
        ViewEntry viewb;
        const ViewEntry *view=view_find(s->rtv[i].ptr,&viewb)?&viewb:NULL;
        rts[nrt++]=view?view->resource:NULL;
    }
    ID3D12Resource *copy=NULL;unsigned copy_slot=AZBK_COPIES;
    if(extract_shape){
        AcquireSRWLockShared(&azt_lock);
        AztPso info;AztPso *p=azt_pso_get(s->pso,&info);
        int is_extract=p&&!memcmp(p->hash,azbk_extract_ps,16);
        ReleaseSRWLockShared(&azt_lock);
        if(is_extract)copy=azbk_copy_acquire(&copy_slot);
    }
    AcquireSRWLockExclusive(&azt_lock);
    int copy_recorded=0;uint64_t copy_rec=0;
    AztPso info;AztPso *p=draw&&s->pso?azt_pso_get(s->pso,&info):NULL;
    if(extract_shape&&p&&!memcmp(p->hash,azbk_extract_ps,16)){
        ID3D12Resource *rt=rts[0],*src=NULL;uint64_t rt_id=0,src_id=0;unsigned uav=0;const char *why="ok";
        AztState *rs=rt?azt_state(rt,0):NULL;if(rs&&rs->life)rt_id=rs->life->identity;
        AztRoot *root=azt_bound_root(s,0);
        if(root&&s->trace_bindings_known&&!s->trace_bindings_uncertain)for(UINT i=0;i<root->count;++i){
            if(root->ranges[i].space||root->ranges[i].reg>0||!root->ranges[i].count)continue;
            AztDesc *t0=azt_bound_srv((ListState *)s,&root->ranges[i],0);
            if(t0&&t0->res&&t0->simple&&azt_life_live(t0->life)){src=t0->res;src_id=t0->life->identity;}
        }
        AztState *ss=src?azt_state(src,0):NULL;
        const D3D12_RESOURCE_STATES writes=D3D12_RESOURCE_STATE_RENDER_TARGET|D3D12_RESOURCE_STATE_UNORDERED_ACCESS|
            D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_RESOLVE_DEST|D3D12_RESOURCE_STATE_DEPTH_WRITE|D3D12_RESOURCE_STATE_STREAM_OUT;
        D3D12_RESOURCE_STATES src_state=ss?ss->state:D3D12_RESOURCE_STATE_COMMON;
        if(!rt||!src)why="bindings";
        else if(p->blend_enabled)why="extract_blend";
        else if(!copy)why="copy_alloc";
        else if(!ss||!ss->known||ss->list!=cl||ss->recording!=s->trace_recording_id||(src_state&writes)||
                !(src_state&(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_COPY_SOURCE)))why="source_state";
        else{
            D3D12_RESOURCE_DESC x,y;rt->lpVtbl->GetDesc(rt,&x);src->lpVtbl->GetDesc(src,&y);
            uav=(x.Flags&(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))!=0;
            if(x.Format!=DXGI_FORMAT_R11G11B10_FLOAT||y.Format!=DXGI_FORMAT_R11G11B10_FLOAT||x.Width!=y.Width||x.Height!=y.Height||
               y.Width!=azrp_profile.rw||y.Height!=azrp_profile.rh||y.DepthOrArraySize!=1||y.MipLevels!=1||y.SampleDesc.Count!=1)why="shape";
        }
        if(!strcmp(why,"ok")){
            /* The game reads src in this draw: it holds this frame's scene.
               Copy it now; restore its exact tracked state afterwards. */
            if(src_state!=D3D12_RESOURCE_STATE_COPY_SOURCE)hooks_transition(cl,src,src_state,D3D12_RESOURCE_STATE_COPY_SOURCE);
            hooks_transition(cl,copy,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
            real_CopyResource(cl,copy,src);
            hooks_transition(cl,copy,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            if(src_state!=D3D12_RESOURCE_STATE_COPY_SOURCE)hooks_transition(cl,src,D3D12_RESOURCE_STATE_COPY_SOURCE,src_state);
            copy_recorded=1;copy_rec=s->trace_recording_id;
            azbk_begin(&azbk,(uintptr_t)cl,s->trace_recording_id,azt_frame,(uintptr_t)rt,rt_id,(uintptr_t)src,src_id,(uintptr_t)copy,uav);
        }else azbk_begin(&azbk,0,0,0,0,0,0,0,0,0);
        LONG row=InterlockedIncrement(&azbk_begin_rows);
        if(row<=8||row%600==0||!azbk.valid)log_msg("SR BOKEH_LINEAGE_BEGIN row=%ld resolve=%llu recording=%llu target=%p targetId=%llu source=%p sourceId=%llu sourceState=0x%x copy=%p uavRisk=%u valid=%u reason=%s",
            (long)row,azt_frame,s->trace_recording_id,(void *)rt,(unsigned long long)rt_id,(void *)src,(unsigned long long)src_id,(unsigned)src_state,(void *)copy,uav,azbk.valid,why);
    }else if(azbk.valid&&azbk.list==(uintptr_t)cl){
        int rt_target=0;
        for(UINT i=0;i<nrt;++i)if((uintptr_t)rts[i]==azbk.target)rt_target=1;
        int kind=p&&!memcmp(p->hash,azbk_sprite_ps,16)&&!strcmp(method,"ExecuteIndirect")?AZBK_SPRITE:AZBK_OTHER;
        /* ExecuteIndirect's dst argument is its count buffer (read only). */
        uintptr_t write=draw?0:(uintptr_t)dst;
        int compute=!strcmp(method,"Dispatch");
        const char *dwhy="none";int dres=AZBK_UAV_ABSENT;
        if(compute&&azbk.uav_risk){
            /* The target can be a UAV: inspect the dispatch's bound UAV
               table slots. Only proven-absent or known target keeps lineage. */
            dres=azbk_dispatch_uav(s,azbk.target,&dwhy);
            LONG row=InterlockedIncrement(&azbk_dispatch_rows);
            if(row<=8||row%600==0)log_msg("SR BOKEH_DISPATCH_UAV row=%ld resolve=%llu recording=%llu result=%d reason=%s target=%p",
                (long)row,azt_frame,s->trace_recording_id,dres,dwhy,(void *)azbk.target);
        }
        if(!strcmp(method,"ExecuteBundle"))azbk_fail(&azbk,"bundle");
        else azbk_work(&azbk,(uintptr_t)cl,s->trace_recording_id,kind,rt_target,write,compute,dres);
        if(!azbk.valid){
            LONG row=InterlockedIncrement(&azbk_reject_rows);
            if(row<=16||row%600==0)log_msg("SR BOKEH_LINEAGE_INVALID row=%ld resolve=%llu recording=%llu method=%s reason=%s rtTarget=%d write=%p kind=%d",
                (long)row,azt_frame,s->trace_recording_id,method,azbk.reason,rt_target,(void *)write,kind);
        }
    }
    ReleaseSRWLockExclusive(&azt_lock);
    if(copy_slot<AZBK_COPIES)azbk_copy_commit(copy_slot,cl,copy_rec,copy_recorded);
}
static void visible_count_work(ID3D12GraphicsCommandList *cl,ListState *s,const char *method,ID3D12Resource *dst,ID3D12Resource *src,UINT a,UINT b,UINT c,UINT d){
    aznur_note_work_named(s,method,dst,src);
    azbk_note_work(cl,s,method,dst,a,b,c,d);
    azc_postfx_watch_work(cl,s,method,dst,src,a,b,c,d);
    if(!azvis_observing()||!s)return;
    ++s->trace_work_seq;
    if(azn_output_trace_requested)azno_work(s,method,dst);
    if(s->trace_watch_active){
        unsigned kind=AZTAIL_OTHER;uintptr_t target=0;
        if(!strcmp(method,"ClearRenderTargetView")&&d==1){kind=AZTAIL_CLEAR;target=(uintptr_t)dst;}
        else if(!strcmp(method,"DrawInstanced")&&a==3&&b==1&&!c&&!d&&s->num_rtv==1){
            ViewEntry rb;
            const ViewEntry *r=view_find(s->rtv[0].ptr,&rb)?&rb:NULL;
            if(r){kind=AZTAIL_FINAL;target=(uintptr_t)r->resource;}
        }
        azvis_tail_work(&s->trace_tail,s->trace_work_seq,kind,target);
        if(s->trace_ui_hdr_tail.active){
            unsigned ui_kind=kind;
            uintptr_t ui_target=target;
            /* Clear proof is supplied by its hook after exact descriptor/state
               inspection, not inferred from a currently bound OM RTV. */
            if(!strcmp(method,"ClearRenderTargetView")){ui_kind=AZTAIL_CLEAR;ui_target=(uintptr_t)dst;}
            aznht_work(&s->trace_ui_hdr_tail,s->trace_work_seq,s->ui_work_serial,ui_kind,ui_target);
        }
    }
    if(!visible_work_detail_enabled()||!s->trace_watch_active||s->trace_watch_count>=64)return;
    ++s->trace_watch_count;
    AcquireSRWLockShared(&azt_lock);
    ViewEntry rtb,dsb;
    const ViewEntry *rt=(s->num_rtv&&view_find(s->rtv[0].ptr,&rtb))?&rtb:NULL;
    const ViewEntry *ds=(s->has_dsv&&view_find(s->dsv.ptr,&dsb))?&dsb:NULL;
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
    log_msg("VISIBLE WORK resolve=%llu list=%p recording=%llu work=%llu method=%s dst=%p src=%p pso=%p ps=%08lx-%08lx-%08lx-%08lx root=%p rtv=%p dsv=%p argc=%u,%u,%u,%u qpc=%lld",
        s->trace_watch_resolve,(void *)cl,s->trace_recording_id,s->trace_work_seq,method,(void *)dst,(void *)src,(void *)s->pso,
        (unsigned long)(p?p->hash[0]:0),(unsigned long)(p?p->hash[1]:0),(unsigned long)(p?p->hash[2]:0),(unsigned long)(p?p->hash[3]:0),
        (void *)s->trace_graphics_rs,rt?(void *)rt->resource:NULL,ds?(void *)ds->resource:NULL,a,b,c,d,azvis_qpc());
    if(s->num_rtv>1)for(UINT i=1;i<s->num_rtv&&i<8;++i){
        ViewEntry rb;
        const ViewEntry *r=view_find(s->rtv[i].ptr,&rb)?&rb:NULL;
        log_msg("VISIBLE WORK_RTV resolve=%llu recording=%llu work=%llu slot=%u resource=%p",s->trace_watch_resolve,s->trace_recording_id,s->trace_work_seq,i,r?(void *)r->resource:NULL);
    }
    if(!strcmp(method,"DrawInstanced")||!strcmp(method,"DrawIndexedInstanced")||!strcmp(method,"Dispatch")){
        int compute=!strcmp(method,"Dispatch");
        AztRoot *r=azt_bound_root(s,compute);
        unsigned scanned=0,rows=0;
        /* For compute the generic graphics SRV resolver is inapplicable.
           Report unknown instead of fabricating access information. */
        if(!compute&&r)for(UINT i=0;i<r->count&&scanned<256&&rows<24;++i)for(UINT j=0;j<r->ranges[i].count&&scanned<256&&rows<24;++j){
            ++scanned;AztDesc *x=azt_bound_srv(s,&r->ranges[i],j);
            if(x&&x->res){++rows;log_msg("VISIBLE WORK_BIND resolve=%llu recording=%llu work=%llu t=%u space=%u root=%u resource=%p boundOnly=1",s->trace_watch_resolve,s->trace_recording_id,s->trace_work_seq,r->ranges[i].reg+j,r->ranges[i].space,r->ranges[i].root,(void *)x->res);}
        }
        log_msg("VISIBLE WORK_ACCESS resolve=%llu recording=%llu work=%llu rootKnown=%d scanned=%u rows=%u truncated=%d shaderAccessProven=0",s->trace_watch_resolve,s->trace_recording_id,s->trace_work_seq,r!=NULL,scanned,rows,scanned==256||rows==24);
    }
    ReleaseSRWLockShared(&azt_lock);
    if(s->trace_watch_count==64)log_msg("VISIBLE WORK_LIMIT resolve=%llu recording=%llu",s->trace_watch_resolve,s->trace_recording_id);
}
static void visible_work_barriers(ID3D12GraphicsCommandList *cl,ListState *s,UINT n,const D3D12_RESOURCE_BARRIER *b){
    if(azvis_native_ui&&b)for(UINT i=0;i<n;++i)
        if(b[i].Type!=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION||
           b[i].Flags!=D3D12_RESOURCE_BARRIER_FLAG_NONE||
           b[i].Transition.Subresource!=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES){
            aznur_note_work(NULL);break;
        }
    if(!s||!s->trace_watch_active||!b)return;
    for(UINT i=0;i<n;++i){
        const D3D12_RESOURCE_BARRIER *x=&b[i];
        int transition=x->Type==D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        int full=transition&&x->Flags==D3D12_RESOURCE_BARRIER_FLAG_NONE&&x->Transition.Subresource==D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        azvis_tail_barrier(&s->trace_tail,s->trace_work_seq,transition,full,transition?(uintptr_t)x->Transition.pResource:0,transition?(unsigned)x->Transition.StateBefore:0,transition?(unsigned)x->Transition.StateAfter:0);
        aznht_barrier(&s->trace_ui_hdr_tail,s->trace_work_seq,s->ui_work_serial,transition,full,
            transition?(uintptr_t)x->Transition.pResource:0,transition?(unsigned)x->Transition.StateBefore:0,
            transition?(unsigned)x->Transition.StateAfter:0);
    }
    if(!visible_work_detail_enabled()||s->trace_watch_count>=64)return;
    for(UINT i=0;i<n&&s->trace_watch_count<64;++i){
        const D3D12_RESOURCE_BARRIER *x=&b[i];++s->trace_watch_count;
        uintptr_t a=0,c=0;UINT before=0,after=0,sub=0;
        if(x->Type==D3D12_RESOURCE_BARRIER_TYPE_TRANSITION){a=(uintptr_t)x->Transition.pResource;before=x->Transition.StateBefore;after=x->Transition.StateAfter;sub=x->Transition.Subresource;}
        else if(x->Type==D3D12_RESOURCE_BARRIER_TYPE_UAV)a=(uintptr_t)x->UAV.pResource;
        else if(x->Type==D3D12_RESOURCE_BARRIER_TYPE_ALIASING){a=(uintptr_t)x->Aliasing.pResourceBefore;c=(uintptr_t)x->Aliasing.pResourceAfter;}
        log_msg("VISIBLE WORK_BARRIER resolve=%llu list=%p recording=%llu afterWork=%llu type=%u flags=%u resource=%p second=%p before=%u after=%u sub=%u qpc=%lld",s->trace_watch_resolve,(void *)cl,s->trace_recording_id,s->trace_work_seq,(unsigned)x->Type,(unsigned)x->Flags,(void *)a,(void *)c,before,after,sub,azvis_qpc());
    }
    if(s->trace_watch_count==64)log_msg("VISIBLE WORK_LIMIT resolve=%llu recording=%llu",s->trace_watch_resolve,s->trace_recording_id);
}
static void visible_work_submit(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists){
    if(!visible_work_detail_enabled()||!azvis_observing())return;
    for(UINT i=0;lists&&i<n;++i){
        ListState *s=state_for((ID3D12GraphicsCommandList *)lists[i]);
        if(s&&s->trace_watch_resolve)log_msg("VISIBLE WORK_SUBMIT resolve=%llu list=%p recording=%llu lastWork=%llu queue=%p index=%u count=%u qpc=%lld",s->trace_watch_resolve,(void *)lists[i],s->trace_recording_id,s->trace_work_seq,(void *)q,i,n,azvis_qpc());
    }
}
static uint64_t visible_create_begin(HWND hwnd,IUnknown *device,const DXGI_SWAP_CHAIN_DESC1 *d,const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fs){
    if(!azvis_enabled)return 0;
    uint64_t attempt=(uint64_t)InterlockedIncrement64(&azvis_create_serial);
    AcquireSRWLockShared(&azt_lock);
    int begun=azdbg.id==1;
    ReleaseSRWLockShared(&azt_lock);
    if(begun){InterlockedExchange(&azvis_chain_changed,1);dlss_sr_play_disable("swapchain_creation");log_msg("VISIBLE TRIAL_DISABLED reason=swapchain_creation_during_trial attempt=%llu",(unsigned long long)attempt);}
    LARGE_INTEGER freq;QueryPerformanceFrequency(&freq);
    log_msg("VISIBLE SWAPCHAIN_REQUEST attempt=%llu hwnd=%p deviceOrQueue=%p tid=%lu size=%ux%u fmt=%u buffers=%u effect=%u flags=%u fullscreenDesc=%d windowed=%d retainedRefs=0 qpc=%lld qpcFrequency=%lld",
        (unsigned long long)attempt,(void *)hwnd,(void *)device,(unsigned long)GetCurrentThreadId(),
        d?d->Width:0,d?d->Height:0,d?(unsigned)d->Format:0,d?d->BufferCount:0,d?(unsigned)d->SwapEffect:0,d?d->Flags:0,
        fs!=NULL,fs?fs->Windowed:1,azvis_qpc(),(long long)freq.QuadPart);
    return attempt;
}
static void visible_note_chain(uint64_t attempt,uintptr_t hwnd,uintptr_t chain,const AzfgChain *snapshot){
    if(!attempt||!chain)return;
    AzvisChainIdentity v={0};
    v.hwnd=hwnd;v.chain=chain;v.generation=attempt;
    if(snapshot&&snapshot->chain==chain){
        v.queue=snapshot->queue;v.w=snapshot->w;v.h=snapshot->h;
        v.count=snapshot->count<AZVIS_BUFFERS?snapshot->count:AZVIS_BUFFERS;
        memcpy(v.buffers,snapshot->buffers,v.count*sizeof(v.buffers[0]));
    }
    AcquireSRWLockExclusive(&azvis_trace_lock);
    int registered=azvis_register_chain(azvis_chains,&v);
    ReleaseSRWLockExclusive(&azvis_trace_lock);
    log_msg("VISIBLE CHAIN attempt=%llu hwnd=%p chain=%p queue=%p size=%ux%u buffers=%u registered=%d retainedForTrial=0 noBufferRefs=1 creationSnapshot=1",
        (unsigned long long)attempt,(void *)hwnd,(void *)chain,(void *)v.queue,v.w,v.h,v.count,registered);
    for(unsigned i=0;i<v.count;++i)if(v.buffers[i])
        log_msg("VISIBLE BUFFER attempt=%llu chain=%p index=%u resource=%p identityOnly=1",(unsigned long long)attempt,(void *)chain,i,(void *)v.buffers[i]);
}
static AzvisEvent *azvis_find_event(uintptr_t resource){
    if(!resource)return NULL;
    for(unsigned i=0;i<azvis_event_count;++i){
        unsigned j=(azvis_event_next+AZVIS_EVENTS-1-i)%AZVIS_EVENTS;
        AzvisEvent *e=&azvis_events[j];
        if(e->resource==resource)return e->ambiguous?NULL:e;
    }
    return NULL;
}
static void azvis_event(uintptr_t resource,ID3D12GraphicsCommandList *cl,unsigned long long recording,unsigned long long resolve,int copy,int routed){
    AzvisEvent *e=&azvis_events[azvis_event_next++%AZVIS_EVENTS];
    azvis_event_next%=AZVIS_EVENTS;
    if(azvis_event_count<AZVIS_EVENTS)++azvis_event_count;
    *e=(AzvisEvent){resource,(uintptr_t)cl,0,resolve,recording,azvis_qpc(),0,0,copy,routed};
}
static void visible_note_final(uintptr_t target,uintptr_t source,ID3D12GraphicsCommandList *cl,unsigned long long recording,unsigned long long resolve,DWORD hash,int routed,unsigned missing){
    if(dlss_sr_play_mode()||!azvis_observing())return;
    AcquireSRWLockExclusive(&azvis_trace_lock);
    if(!azvis_trace_closed){
        AzvisBufferMatch m;int match=azvis_match_buffer(azvis_chains,target,&m);
        log_msg("VISIBLE FINAL_CANDIDATE resolve=%llu ps=%08lx target=%p input=%p list=%p recording=%llu routed=%d missing=0x%x snapshotMatch=%d chain=%p chainAttempt=%llu index=%u qpc=%lld identityOnly=1",
            resolve,(unsigned long)hash,(void *)target,(void *)source,(void *)cl,recording,routed,missing,match,(void *)m.chain,(unsigned long long)m.generation,m.index,azvis_qpc());
        ++azvis_candidates;if(routed)++azvis_routed;
        if(target&&recording&&resolve)azvis_event(target,cl,recording,resolve,0,routed);
    }
    ReleaseSRWLockExclusive(&azvis_trace_lock);
}
static void visible_note_hud(uintptr_t target,unsigned long long resolve){
    if(dlss_sr_play_mode()||!azvis_observing()||!target)return;
    AcquireSRWLockExclusive(&azvis_trace_lock);
    azvis_hud_target=target;azvis_hud_resolve=resolve;
    ReleaseSRWLockExclusive(&azvis_trace_lock);
}
static void visible_trace_copy(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst,ID3D12Resource *src,int full){
    if(dlss_sr_play_mode()||!azvis_observing()||!dst||!src||dst==src)return;
    unsigned long long resolve=0;
    AcquireSRWLockShared(&azvis_trace_lock);
    if(!azvis_trace_closed&&azvis_edge_logs<256){
        AzvisEvent *from=azvis_find_event((uintptr_t)src);
        if(from)resolve=from->resolve;
    }
    ReleaseSRWLockShared(&azvis_trace_lock);
    if(!resolve)return;
    /* Do not call a COM method or the command-list state table while
       holding the lineage lock. DXGI can be wrapped by other modules. */
    ListState *s=state_for(cl);
    unsigned long long recording=s?s->trace_recording_id:0;
    D3D12_RESOURCE_DESC a,b;src->lpVtbl->GetDesc(src,&a);dst->lpVtbl->GetDesc(dst,&b);
    full=full&&a.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&b.Dimension==a.Dimension&&a.Width==b.Width&&a.Height==b.Height&&
        a.Format==b.Format&&a.DepthOrArraySize==1&&b.DepthOrArraySize==1&&a.MipLevels==1&&b.MipLevels==1&&a.SampleDesc.Count==1&&b.SampleDesc.Count==1;
    AcquireSRWLockExclusive(&azvis_trace_lock);
    AzvisEvent *from=azvis_find_event((uintptr_t)src);
    if(!azvis_trace_closed&&azvis_edge_logs<256&&from&&from->resolve==resolve){
        log_msg("VISIBLE EDGE resolve=%llu kind=copy list=%p recording=%llu src=%p dst=%p size=%llux%u full=%d qpc=%lld identityOnly=1",resolve,(void *)cl,recording,(void *)src,(void *)dst,(unsigned long long)b.Width,b.Height,full,azvis_qpc());
        ++azvis_edge_logs;
        if(full&&recording)azvis_event((uintptr_t)dst,cl,recording,resolve,1,from->routed);
    }
    ReleaseSRWLockExclusive(&azvis_trace_lock);
}
static void visible_trace_barriers(ID3D12GraphicsCommandList *cl,ListState *s,UINT n,const D3D12_RESOURCE_BARRIER *b){
    azno_barriers(s,n,b);
    if(dlss_sr_play_mode()||!azvis_observing()||!s||!s->trace_recording_id||!b)return;
    AcquireSRWLockShared(&azt_lock);
    int active=azdbg.id==1&&GetTickCount64()-azdbg.started_ms<azvis_ms+1000u;
    ReleaseSRWLockShared(&azt_lock);
    if(!active)return;
    AcquireSRWLockExclusive(&azvis_trace_lock);
    if(!azvis_trace_closed)for(UINT i=0;i<n;++i){
        const D3D12_RESOURCE_BARRIER *x=&b[i];
        if(x->Type!=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION||x->Flags!=D3D12_RESOURCE_BARRIER_FLAG_NONE||
           !x->Transition.pResource||x->Transition.StateAfter!=D3D12_RESOURCE_STATE_PRESENT||
           (x->Transition.Subresource!=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES&&x->Transition.Subresource!=0)||
           (x->Transition.StateBefore!=D3D12_RESOURCE_STATE_RENDER_TARGET&&x->Transition.StateBefore!=D3D12_RESOURCE_STATE_COPY_DEST&&
            x->Transition.StateBefore!=D3D12_RESOURCE_STATE_RESOLVE_DEST&&x->Transition.StateBefore!=D3D12_RESOURCE_STATE_UNORDERED_ACCESS))continue;
        uintptr_t id=(uintptr_t)x->Transition.pResource;
        AzvisBufferMatch m;int match=azvis_match_buffer(azvis_chains,id,&m);
        AzvisEvent *e=azvis_find_event(id);
        if(!match&&!e)continue;
        int same=e&&e->list==(uintptr_t)cl&&e->recording==s->trace_recording_id;
        unsigned long long resolve=e?e->resolve:0;
        AzvisBarrier *p=&azvis_barriers[azvis_barrier_next++%AZVIS_BARRIERS];
        azvis_barrier_next%=AZVIS_BARRIERS;
        if(azvis_barrier_count<AZVIS_BARRIERS)++azvis_barrier_count;
        *p=(AzvisBarrier){id,(uintptr_t)cl,resolve,s->trace_recording_id,m,e?e->routed:0,0};
        log_msg("VISIBLE PRESENT_BARRIER resolveCandidate=%llu resource=%p list=%p recording=%llu before=%u snapshotMatch=%d chain=%p chainAttempt=%llu index=%u sameRecording=%d routedCandidate=%d qpc=%lld stateAfter=PRESENT_OR_COMMON presentVerified=0",
            resolve,(void *)id,(void *)cl,s->trace_recording_id,(unsigned)x->Transition.StateBefore,match,(void *)m.chain,(unsigned long long)m.generation,m.index,same,p->routed,azvis_qpc());
    }
    ReleaseSRWLockExclusive(&azvis_trace_lock);
}
static void visible_trace_submit(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists){
    if(dlss_sr_play_mode()||!azvis_observing())return;
    AcquireSRWLockExclusive(&azvis_trace_lock);
    if(!azvis_trace_closed)for(unsigned k=0;k<azvis_event_count;++k){
        AzvisEvent *e=&azvis_events[k];
        for(UINT i=0;lists&&i<n;++i)if(e->list==(uintptr_t)lists[i]){
            ListState *s=state_for((ID3D12GraphicsCommandList *)lists[i]);
            if(!s||s->trace_recording_id!=e->recording)continue;
            if(e->submitted){e->ambiguous=1;continue;}
            e->submitted=1;e->queue=(uintptr_t)q;e->qpc=azvis_qpc();
            if(e->routed&&!e->copy)++azvis_submitted_routed;
            AzvisBufferMatch m;int match=azvis_match_buffer(azvis_chains,e->resource,&m);
            log_msg("VISIBLE TARGET_SUBMITTED resolve=%llu target=%p list=%p recording=%llu queue=%p copy=%d routed=%d snapshotMatch=%d chain=%p chainAttempt=%llu index=%u qpc=%lld",
                e->resolve,(void *)e->resource,(void *)e->list,e->recording,(void *)q,e->copy,e->routed,match,(void *)m.chain,(unsigned long long)m.generation,m.index,e->qpc);
        }
    }
    if(!azvis_trace_closed)for(unsigned k=0;k<azvis_barrier_count;++k){
        AzvisBarrier *p=&azvis_barriers[k];
        for(UINT i=0;lists&&i<n;++i)if(p->list==(uintptr_t)lists[i]){
            ListState *s=state_for((ID3D12GraphicsCommandList *)lists[i]);
            if(!s||s->trace_recording_id!=p->recording)continue;
            if(p->submitted){log_msg("VISIBLE PRESENT_BARRIER_REPEATED resource=%p recording=%llu",(void *)p->resource,p->recording);continue;}
            p->submitted=1;
            log_msg("VISIBLE PRESENT_BARRIER_SUBMITTED resolveCandidate=%llu resource=%p list=%p recording=%llu queue=%p chain=%p chainAttempt=%llu index=%u queueMatch=%d routedCandidate=%d qpc=%lld presentVerified=0",
                p->resolve,(void *)p->resource,(void *)p->list,p->recording,(void *)q,(void *)p->match.chain,(unsigned long long)p->match.generation,p->match.index,
                p->match.queue&&p->match.queue==(uintptr_t)q,p->routed,azvis_qpc());
        }
    }
    ReleaseSRWLockExclusive(&azvis_trace_lock);
}
static void visible_trace_draw(ID3D12GraphicsCommandList *cl,ListState *s,UINT count,UINT instances,int indexed,UINT first,INT base,UINT first_instance){
    azno_draw(cl,s,count,instances,indexed);
    if(dlss_sr_play_mode()||!azvis_observing()||!s||s->num_rtv!=1)return;
    if(!InterlockedCompareExchange(&azdbg_active_flag,0,0)){
        LONGLONG deadline=InterlockedCompareExchange64(&azdbg_lineage_deadline_ms,0,0);
        if(!deadline||(LONGLONG)GetTickCount64()>=deadline)return;
    }
    uintptr_t hud=0;unsigned long long hud_resolve=0;
    uintptr_t sources[AZVIS_EVENTS];unsigned long long resolves[AZVIS_EVENTS];unsigned source_count=0;
    AzvisChainIdentity chains[AZVIS_CHAINS];
    AcquireSRWLockShared(&azvis_trace_lock);
    memcpy(chains,azvis_chains,sizeof(chains));
    int have_final_candidate=!azvis_trace_closed&&azvis_event_count!=0;
    if(!azvis_trace_closed&&azvis_hud_logs<128){hud=azvis_hud_target;hud_resolve=azvis_hud_resolve;}
    if(!azvis_trace_closed&&azvis_edge_logs<256)for(unsigned i=0;i<azvis_event_count;++i)
        if(!azvis_events[i].ambiguous&&azvis_events[i].resource){sources[source_count]=azvis_events[i].resource;resolves[source_count++]=azvis_events[i].resolve;}
    ReleaseSRWLockShared(&azvis_trace_lock);
    if(!hud&&!have_final_candidate)return;
    unsigned hud_logged=0,edge_logged=0;
    AcquireSRWLockExclusive(&azt_lock);
    int hud_window=azdbg.active&&azdbg.observed<=AZPV_CAPTURE_COUNT;
    int lineage_window=azdbg.id==1&&GetTickCount64()-azdbg.started_ms<azvis_ms+1000u;
    if(!hud_window&&!lineage_window)goto done;
    AztDesc *t=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
    if(!t||!t->res||!p)goto done;
    if(hud_window&&hud==(uintptr_t)t->res&&hud_resolve==azt_frame&&p->blend_enabled){
        ViewEntry dsvb;
        const ViewEntry *dsv=(s->has_dsv&&view_find(s->dsv.ptr,&dsvb))?&dsvb:NULL;
        log_msg("VISIBLE HUD_DRAW resolve=%llu list=%p recording=%llu target=%p root=%p pso=%p ps=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx count=%u instances=%u indexed=%d first=%u base=%d firstInstance=%u depth=%d dsv=%p dsvFmt=%d dsvSize=%ux%u viewport=%.2f,%.2f,%.2f,%.2f scissor=%ld,%ld,%ld,%ld cbvMask=0x%016llx",
            azt_frame,(void *)cl,s->trace_recording_id,(void *)t->res,(void *)s->trace_graphics_rs,(void *)s->pso,
            (unsigned long)p->hash[0],(unsigned long)p->hash[1],(unsigned long)p->hash[2],(unsigned long)p->hash[3],
            (unsigned long)p->vs_hash[0],(unsigned long)p->vs_hash[1],(unsigned long)p->vs_hash[2],(unsigned long)p->vs_hash[3],
            count,instances,indexed,first,base,first_instance,p->depth_enabled,dsv?(void *)dsv->resource:NULL,dsv?(int)dsv->format:0,
            dsv?dsv->width:0,dsv?dsv->height:0,(double)s->vp[0].TopLeftX,(double)s->vp[0].TopLeftY,(double)s->vp[0].Width,(double)s->vp[0].Height,
            (long)s->sc[0].left,(long)s->sc[0].top,(long)s->sc[0].right,(long)s->sc[0].bottom,(unsigned long long)s->trace_graphics_cbv_mask);
        /* Bound-resource observations, not proof of shader use. Include
           the root and physical offsets so disassembly can resolve them. */
        AztRoot *root=azt_bound_root(s,0);
        unsigned rows=0;
        if(root)for(UINT i=0;i<root->count&&rows<48;++i)for(UINT j=0;j<root->ranges[i].count&&rows<48;++j){
            AztDesc *d=azt_bound_srv(s,&root->ranges[i],j);
            if(d&&d->res){
                log_msg("VISIBLE HUD_BIND resolve=%llu pso=%p rootIndex=%u offset=%u t=%u space=%u res=%p dim=%u size=%llux%u fmt=%u shadow=%d boundOnly=1",
                    azt_frame,(void *)s->pso,root->ranges[i].root,root->ranges[i].offset+j,root->ranges[i].reg+j,root->ranges[i].space,(void *)d->res,(unsigned)d->desc.Dimension,(unsigned long long)d->desc.Width,d->desc.Height,(unsigned)d->format,d->shadow_valid!=0);
                ++rows;
            }
        }
        if(rows==48)log_msg("VISIBLE HUD_BIND_LIMIT resolve=%llu pso=%p",azt_frame,(void *)s->pso);
        hud_logged=1;
    }
    /* The observed game chain was created at 1280x720, while the
       final RTV was 1920x1080. Never restrict diagnostic consumers
       to the final output size; a downscale or format conversion may
       be involved. A bound-only edge is NOT promoted to proven lineage. */
    if(lineage_window&&have_final_candidate&&t->desc.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D){
        AzvisBufferMatch bm;
        int address_match=azvis_match_buffer(chains,(uintptr_t)t->res,&bm);
        int bb=address_match&&azvis_snapshot_size_matches(&bm,t->desc.Width,t->desc.Height);
        if(address_match&&!bb&&bm.w&&bm.h&&azvis_sample_buffer(&azvis_size_mismatch_samples,&bm)){
            log_msg("VISIBLE BACKBUFFER_SIZE_MISMATCH resolveObserved=%llu list=%p recording=%llu target=%p chain=%p chainAttempt=%llu index=%u size=%llux%u snapshotSize=%ux%u snapshotAddressOnly=1 qpc=%lld",
                azt_frame,(void *)cl,s->trace_recording_id,(void *)t->res,(void *)bm.chain,(unsigned long long)bm.generation,bm.index,(unsigned long long)t->desc.Width,t->desc.Height,bm.w,bm.h,azvis_qpc());
        }
        if(bb&&s->trace_recording_id&&azvis_sample_buffer(&s->trace_backbuffer_draws,&bm)){
            log_msg("VISIBLE BACKBUFFER_DRAW resolveObserved=%llu list=%p recording=%llu target=%p chain=%p chainAttempt=%llu index=%u size=%llux%u pso=%p ps=%08lx-%08lx-%08lx-%08lx snapshotOnly=1 qpc=%lld",
                azt_frame,(void *)cl,s->trace_recording_id,(void *)t->res,(void *)bm.chain,(unsigned long long)bm.generation,bm.index,(unsigned long long)t->desc.Width,t->desc.Height,(void *)s->pso,(unsigned long)p->hash[0],(unsigned long)p->hash[1],(unsigned long)p->hash[2],(unsigned long)p->hash[3],azvis_qpc());
        }
        if(!source_count||(!bb&&(s->has_dsv||p->depth_enabled||instances!=1||(count!=3&&count!=6))))goto done;
        AztRoot *r=azt_bound_root(s,0);
        int matched=0;unsigned scanned=0;
        if(r)for(UINT i=0;i<r->count&&!matched&&scanned<256;++i)for(UINT k=0;k<r->ranges[i].count&&!matched&&scanned<256;++k){
            ++scanned;
            AztDesc *d=azt_bound_srv(s,&r->ranges[i],k);
            if(!d||!d->res)continue;
            for(unsigned j=0;j<source_count;++j)if(sources[j]==(uintptr_t)d->res){
                log_msg("VISIBLE EDGE resolve=%llu kind=draw list=%p recording=%llu src=%p dst=%p size=%llux%u snapshotMatch=%d chain=%p t=%u ps=%08lx-%08lx-%08lx-%08lx boundOnly=1 qpc=%lld snapshotAddressMatch=%d",
                    resolves[j],(void *)cl,s->trace_recording_id,(void *)d->res,(void *)t->res,(unsigned long long)t->desc.Width,t->desc.Height,bb,bb?(void *)bm.chain:NULL,r->ranges[i].reg+k,
                    (unsigned long)p->hash[0],(unsigned long)p->hash[1],(unsigned long)p->hash[2],(unsigned long)p->hash[3],azvis_qpc(),address_match);
                edge_logged=1;
                matched=1;break;
            }
        }
    }
done: ReleaseSRWLockExclusive(&azt_lock);
    if(hud_logged||edge_logged){AcquireSRWLockExclusive(&azvis_trace_lock);azvis_hud_logs+=hud_logged;azvis_edge_logs+=edge_logged;ReleaseSRWLockExclusive(&azvis_trace_lock);}
}
static void visible_poll_trial(void){
    if(azvis_owned_session||dlss_sr_play_mode()||!azvis_observing())return;
    AcquireSRWLockShared(&azt_lock);
    int expired=azdbg.id==1&&GetTickCount64()-azdbg.started_ms>=azvis_ms+1000u;
    unsigned long long observed=azt_frame;
    ReleaseSRWLockShared(&azt_lock);
    if(!expired)return;
    AcquireSRWLockExclusive(&azvis_trace_lock);
    if(!azvis_trace_closed){
        azvis_trace_closed=1;
        InterlockedExchange(&azvis_trace_active,0);
        log_msg("VISIBLE TRIAL_END resolve=%llu reason=%s candidates=%u routed=%u nativeCandidates=%u routedSubmitted=%u retainedSwapchainRefs=0 actualPresent=external_etw_or_video qpc=%lld",observed,InterlockedCompareExchange(&azvis_chain_changed,0,0)?"swapchain_changed":"duration_elapsed",azvis_candidates,azvis_routed,azvis_candidates-azvis_routed,azvis_submitted_routed,azvis_qpc());
    }
    ReleaseSRWLockExclusive(&azvis_trace_lock);
}
