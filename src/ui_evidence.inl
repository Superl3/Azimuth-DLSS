/* Opt-in observation only. No replay, GPU work, COM resource references,
   synthetic phase detection or inferred shader sampling.
   The CPU recording interval is not GPU execution order. */
#define AZUI_DRAWS 384u
#define AZUI_BINDINGS 12u
#define AZUI_WINDOWS 12u
#define AZUI_RESOLVES 3u
typedef struct {uintptr_t list;uint64_t recording;unsigned submits;} AzuiRecording;
static AzuiRecording azui_records[AZUI_DRAWS];
static unsigned azui_window,azui_rows,azui_count,azui_dropped;
static uint64_t azui_begin,azui_deadline,azui_call;
static SRWLOCK azui_lock=SRWLOCK_INIT;
static volatile LONG azui_active;
static int azui_requested;
static const char *azui_phase_name(unsigned phase){
    return phase==1?"driving":phase==2?"transition":phase==3?"menu":"unspecified";
}
static void azui_init(void){
    wchar_t v[2];azui_requested=GetEnvironmentVariableW(L"FH2_UI_TRACE",v,2)==1&&v[0]==L'1';
    if(azui_requested)log_msg("UI TRACE_CONFIG key=F6 modifiers=none_driving_shift_transition_ctrl_menu windows=%u draws=%u resolves=%u observerOnly=1",
        AZUI_WINDOWS,AZUI_DRAWS,AZUI_RESOLVES);
}
/* Call from foreground hotkey thread. Keep lock ordering metadata -> evidence. */
static void azui_mark(unsigned phase){
    if(!azui_requested)return;
    LARGE_INTEGER freq;QueryPerformanceFrequency(&freq);
    AcquireSRWLockShared(&azt_lock);
    AcquireSRWLockExclusive(&azui_lock);
    log_msg("SR USER_PHASE phase=%s resolveObserved=%llu qpc=%lld qpcFrequency=%lld pid=%lu source=user_input",
        azui_phase_name(phase),azt_frame,azt_life_qpc(),(long long)freq.QuadPart,(unsigned long)GetCurrentProcessId());
    if(azui_window<AZUI_WINDOWS&&!InterlockedCompareExchange(&azui_active,0,0)){
        ++azui_window;azui_count=azui_rows=azui_dropped=0;
        memset(azui_records,0,sizeof(azui_records));
        azui_begin=azt_frame+1;azui_deadline=GetTickCount64()+1500;
        InterlockedExchange(&azui_active,1);
        log_msg("UI TRACE_BEGIN window=%u phase=%s firstResolve=%llu qpc=%lld",
            azui_window,azui_phase_name(phase),(unsigned long long)azui_begin,azt_life_qpc());
    }else log_msg("UI TRACE_NOT_STARTED phase=%s reason=window_active_or_limit",azui_phase_name(phase));
    ReleaseSRWLockExclusive(&azui_lock);
    ReleaseSRWLockShared(&azt_lock);
}
static void azui_finish_locked(const char *reason){
    if(InterlockedExchange(&azui_active,0))
        log_msg("UI TRACE_END window=%u reason=%s rows=%u dropped=%u recordings=%u qpc=%lld",
            azui_window,reason,azui_rows,azui_dropped,azui_count,azt_life_qpc());
}
static void azui_poll(void){
    if(!InterlockedCompareExchange(&azui_active,0,0))return;
    AcquireSRWLockExclusive(&azui_lock);
    if(GetTickCount64()>=azui_deadline)azui_finish_locked("deadline");
    ReleaseSRWLockExclusive(&azui_lock);
}
static void azui_draw(ID3D12GraphicsCommandList *cl,ListState *s,UINT count,UINT instances,int indexed,UINT first,INT base,UINT first_instance){
    if(!InterlockedCompareExchange(&azui_active,0,0)||!s)return;
    AcquireSRWLockExclusive(&azt_lock);
    AcquireSRWLockExclusive(&azui_lock);
    if(!InterlockedCompareExchange(&azui_active,0,0))goto done;
    if(GetTickCount64()>=azui_deadline){azui_finish_locked("deadline");goto done;}
    if(azt_frame<azui_begin||azt_frame-azui_begin>=AZUI_RESOLVES)goto done;
    if(s->num_rtv!=1||!s->trace_recording_id||!s->direct_recording)goto done;
    AztDesc *t=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
    if(!t||!t->res||!azt_life_live(t->life)||!p)goto done;
    int candidate=azfg_known_candidate(p);
    /* Include all single-target RGB10 draws and blended draws at observed
       input/output extents. Other targets, MRT, compute/bundles and unhooked
       paths remain outside this observation; absence is not absence of UI. */
    int size=azrp_match_render(azrp_profile,t->desc.Width,t->desc.Height)||
        azrp_match_output(azrp_profile,t->desc.Width,t->desc.Height);
    if(!candidate&&t->format!=DXGI_FORMAT_R10G10B10A2_UNORM&&!(size&&p->blend_enabled))goto done;
    if(azui_rows>=AZUI_DRAWS){++azui_dropped;goto done;}
    unsigned row=++azui_rows;
    unsigned i=0;
    for(;i<azui_count;++i)if(azui_records[i].list==(uintptr_t)cl&&azui_records[i].recording==s->trace_recording_id)break;
    if(i==azui_count&&i<AZUI_DRAWS){
        azui_records[i]=(AzuiRecording){(uintptr_t)cl,s->trace_recording_id,0};++azui_count;
    }
    AztState *st=azt_state_for_desc(t);
    AztRoot *root=azt_bound_root(s,0);
    int layout=root&&root->complete&&!azt_incomplete&&azt_pso_root_matches(p,s);
    ViewEntry dsb;
    const ViewEntry *ds=(s->has_dsv&&view_find(s->dsv.ptr,&dsb))?&dsb:NULL;
    log_msg("UI DRAW window=%u row=%u resolve=%llu list=%p recording=%llu work=%llu target=%p id=%llu size=%llux%u format=%u state=%d sameRecording=%d blend=%d depth=%d dsv=%p dsvSize=%ux%u mask=%u layout=%d candidate=%d pso=%llu ps=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx",
        azui_window,row,azt_frame,(void *)cl,s->trace_recording_id,s->trace_work_seq,(void *)t->res,t->life->identity,
        (unsigned long long)t->desc.Width,t->desc.Height,(unsigned)t->format,st&&st->known?(int)st->state:-1,
        st&&st->list==cl&&st->recording==s->trace_recording_id,p->blend_enabled,p->depth_enabled,
        ds?(void *)ds->resource:NULL,ds?ds->width:0,ds?ds->height:0,p->color_write_mask,layout,candidate,(unsigned long long)p->object_stamp,
        (unsigned long)p->hash[0],(unsigned long)p->hash[1],(unsigned long)p->hash[2],(unsigned long)p->hash[3],
        (unsigned long)p->vs_hash[0],(unsigned long)p->vs_hash[1],(unsigned long)p->vs_hash[2],(unsigned long)p->vs_hash[3]);
    log_msg("UI DRAW_STATE window=%u row=%u count=%u instances=%u indexed=%d first=%u base=%d firstInstance=%u vpCount=%u scCount=%u vp=%.2f,%.2f,%.2f,%.2f sc=%ld,%ld,%ld,%ld cbvMask=0x%016llx predicated=%d qpc=%lld",
        azui_window,row,count,instances,indexed,first,base,first_instance,s->num_vp,s->num_sc,
        (double)s->vp[0].TopLeftX,(double)s->vp[0].TopLeftY,(double)s->vp[0].Width,(double)s->vp[0].Height,
        (long)s->sc[0].left,(long)s->sc[0].top,(long)s->sc[0].right,(long)s->sc[0].bottom,
        (unsigned long long)s->trace_graphics_cbv_mask,s->trace_predicated,azt_life_qpc());
    unsigned scanned=0,bound=0;
    if(root&&azt_pso_root_matches(p,s))for(UINT a=0;a<root->count&&scanned<128&&bound<AZUI_BINDINGS;++a)
        for(UINT b=0;b<root->ranges[a].count&&scanned<128&&bound<AZUI_BINDINGS;++b){
            ++scanned;AztDesc *d=azt_bound_srv(s,&root->ranges[a],b);
            if(!d||!d->res||!azt_life_live(d->life))continue;
            ++bound;
            log_msg("UI BIND window=%u row=%u t=%u space=%u root=%u resource=%p id=%llu size=%llux%u format=%u shadow=%u boundOnly=1",
                azui_window,row,root->ranges[a].reg+b,root->ranges[a].space,root->ranges[a].root,(void *)d->res,
                d->life->identity,(unsigned long long)d->desc.Width,d->desc.Height,(unsigned)d->format,d->shadow_valid);
        }
    if(scanned==128||bound==AZUI_BINDINGS)log_msg("UI BIND_LIMIT window=%u row=%u scanned=%u rows=%u",azui_window,row,scanned,bound);
done:
    ReleaseSRWLockExclusive(&azui_lock);
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Match exact recordings to actual forwarded Execute. Preserve repeat and
   missing submission observations; never treat return as GPU completion. */
static uint64_t azui_submit_begin(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists){
    if(!InterlockedCompareExchange(&azui_active,0,0)||!lists)return 0;
    uint64_t call=0;
    for(UINT i=0;i<n&&i<128;++i){
        ListState *s=state_for((ID3D12GraphicsCommandList *)lists[i]);
        if(!s||!s->trace_recording_id)continue;
        AcquireSRWLockExclusive(&azui_lock);
        if(InterlockedCompareExchange(&azui_active,0,0))for(unsigned j=0;j<azui_count;++j){
            AzuiRecording *a=&azui_records[j];
            if(a->list!=(uintptr_t)lists[i]||a->recording!=s->trace_recording_id||a->submits>=2)continue;
            if(!call)call=++azui_call;
            log_msg("UI SUBMIT window=%u call=%llu queue=%p list=%p recording=%llu index=%u count=%u hits=%u qpc=%lld",
                azui_window,(unsigned long long)call,(void *)q,(void *)lists[i],s->trace_recording_id,i,n,++a->submits,azt_life_qpc());
        }
        ReleaseSRWLockExclusive(&azui_lock);
    }
    return call;
}
static void azui_submit_end(uint64_t call){if(call)log_msg("UI SUBMIT_RETURN call=%llu qpc=%lld gpuVerified=0",(unsigned long long)call,azt_life_qpc());}
