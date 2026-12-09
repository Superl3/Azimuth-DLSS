/* A resolve group correlates observations; each physical command-list
   recording has its own batch and completion fence. A reused COM pointer
   is not a recording identity. Readback never guesses queue/state. */
#include "preview_batch_policy.h"
#include "postfx_candidate_policy.h"
#define AZPV_GROUPS AZPV_CAPTURE_COUNT
#define AZPV_SHOTS 18
#include "fh2_aux_final_policy.h"
#define AZPV_LIVE 4
#define AZPV_TOTAL (AZPV_GROUPS+AZPV_LIVE)
#define AZPV_BATCHES (AZPV_TOTAL * 4)
#define AZPV_LIMIT (256ull*1024*1024)
#define AZPV_FILE_LIMIT (64ull*1024*1024)
typedef struct {
    ID3D12Resource *source,*buffer;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
    UINT rows,w,h,format;
    UINT64 row_bytes,total;
    const char *name;
} AzpvShot;
typedef struct {
    ID3D12GraphicsCommandList *list;
    ID3D12Fence *fence,*producer_dependency; /* owned until this batch retires */
    ID3D12CommandQueue *queue_ref; /* exact submitted queue; pins identity until group retirement */
    ID3D12CommandQueue *dependency_queue; /* borrowed from the core batch of this pinned group */
    UINT64 fence_value,dependency_value,dependency_recording;
    ID3D12QueryHeap *timing_heap;
    ID3D12Resource *timing_readback;
    UINT64 timing_frequency;
    unsigned timing_begun,timing_done;
    HANDLE ready_event;
    unsigned long long resolve;
    unsigned count,good;
    AzpvBatchLife life;
    unsigned long long recording;
    unsigned group;
    int close_state,dependency_kind;
    uintptr_t queue;
    uint64_t started;
    AzpvShot shots[AZPV_SHOTS];
 } AzpvBatch;
typedef struct {
    unsigned long long resolve;
    unsigned long sr_epoch;
    ID3D12Resource *scene,*sr_snapshot;
    uint64_t scene_id,postfx_id,composite_id,hdr_copy_id;
    ID3D12Resource *direct_output; /* owns UAV, may alias sr_snapshot */
    int direct_pending;
    AzpvBatch *core_batch;
    uintptr_t postfx,composite,hdr_copy,hdr_copy_list;
    unsigned long long hdr_copy_recording;
    int hdr_copy_full,hdr_copy_ambiguous;
    unsigned postfx_seen,requested_mask,closed,postfx_candidate_rows;
    unsigned loss_candidates,loss_rejects,loss_seen_before,loss_seen_after,loss_missing;
    unsigned long long loss_generation,loss_recording,loss_input_id,loss_target_id;
    uintptr_t loss_input,loss_target,loss_expected;
    int loss_decision,loss_draw,loss_producer,loss_batch,loss_bindings,loss_replay;
    unsigned loss_copy_flags,loss_copy_slots;
    uint64_t recovery_from,recovery_target_lifetime;
    AzbkSurface bokeh; /* cutscene bokeh delta, retired with the group */
    AzvisFrame visible;
} AzpvGroup;
static SRWLOCK azpv_lock=SRWLOCK_INIT;
static AzpvGroup azpv_groups[AZPV_TOTAL];
static AzbkSurface azbk_cache[AZPV_TOTAL];
static volatile LONG azbk_accept_rows,azbk_state_reject_rows,azbk_fail_rows;
typedef struct {
    ID3D12Resource *tex;
    ID3D12Fence *fence;
    ID3D12GraphicsCommandList *list_ref;
    UINT w,h;
    UINT64 last_fence;
    AzbkCopyLife life;
} AzbkCopySlot;
static AzbkCopySlot azbk_copy_slots[AZBK_COPIES];
static AzpvBatch azpv_batches[AZPV_BATCHES];
static unsigned azpv_count,azpv_batch_count;
static UINT64 azpv_bytes;
static volatile LONG azpv_queue_ready;
static int azpv_enabled,azpv_postfx,azpv_done;
static int azpv_gap_trace;
/* azpv_lock held. */
static void azbk_copy_reap_locked(void){
    for(unsigned i=0;i<AZBK_COPIES;++i){
        AzbkCopySlot *s=&azbk_copy_slots[i];
        if(s->life.state!=AZBK_COPY_SUBMITTED||!s->fence)continue;
        UINT64 done=s->fence->lpVtbl->GetCompletedValue(s->fence);
        azbk_copy_reap(&s->life,done);
    }
}
static ID3D12Resource *azbk_copy_acquire(unsigned *slot_out){
    if(!azpv_enabled||!slot_out||!g_device||!azrp_ready()||
       !InterlockedCompareExchange(&azpv_queue_ready,0,0))return NULL;
    UINT rw=azrp_profile.rw,rh=azrp_profile.rh;
    if(!rw||!rh)return NULL;
    AcquireSRWLockExclusive(&azpv_lock);
    azbk_copy_reap_locked();
    unsigned idx=AZBK_COPIES;
    for(unsigned pass=0;pass<2&&idx==AZBK_COPIES;++pass)for(unsigned i=0;i<AZBK_COPIES;++i){
        AzbkCopySlot *s=&azbk_copy_slots[i];
        if(s->life.state!=AZBK_COPY_FREE||s->life.current)continue;
        if(pass==0&&(!s->tex||s->w!=rw||s->h!=rh))continue;
        if(azbk_copy_try_reserve(&s->life)){idx=i;break;}
    }
    if(idx==AZBK_COPIES){ReleaseSRWLockExclusive(&azpv_lock);return NULL;}
    AzbkCopySlot *s=&azbk_copy_slots[idx];
    int need_tex=!s->tex||s->w!=rw||s->h!=rh;
    int need_fence=!s->fence||!azpv_next_fence_value(s->last_fence);
    ID3D12Resource *retire_tex=NULL;ID3D12Fence *retire_fence=NULL;
    if(need_tex&&s->tex){retire_tex=s->tex;s->tex=NULL;s->w=s->h=0;}
    if(need_fence&&s->fence){retire_fence=s->fence;s->fence=NULL;s->last_fence=0;}
    ReleaseSRWLockExclusive(&azpv_lock);
    if(retire_tex)ID3D12Resource_Release(retire_tex);
    if(retire_fence)ID3D12Fence_Release(retire_fence);
    ID3D12Resource *new_tex=NULL;ID3D12Fence *new_fence=NULL;
    int tex_ok=!need_tex,fence_ok=!need_fence;
    if(need_tex){
        D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC rd={0};rd.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;rd.Width=rw;rd.Height=rh;
        rd.DepthOrArraySize=1;rd.MipLevels=1;rd.Format=DXGI_FORMAT_R11G11B10_FLOAT;rd.SampleDesc.Count=1;
        tex_ok=SUCCEEDED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,NULL,&IID_ID3D12Resource,(void **)&new_tex))&&new_tex;
    }
    if(tex_ok&&need_fence)
        fence_ok=SUCCEEDED(ID3D12Device_CreateFence(g_device,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&new_fence))&&new_fence;
    if(!tex_ok||!fence_ok){
        if(new_tex)ID3D12Resource_Release(new_tex);
        if(new_fence)ID3D12Fence_Release(new_fence);
        AcquireSRWLockExclusive(&azpv_lock);
        azbk_copy_commit_record(&s->life,0,0,0,0);
        ReleaseSRWLockExclusive(&azpv_lock);
        return NULL;
    }
    AcquireSRWLockExclusive(&azpv_lock);
    if(new_tex){s->tex=new_tex;s->w=rw;s->h=rh;}
    if(new_fence){s->fence=new_fence;s->last_fence=0;}
    *slot_out=idx;
    ID3D12Resource *out=s->tex;
    ReleaseSRWLockExclusive(&azpv_lock);
    return out;
}
static void azbk_copy_commit(unsigned slot,ID3D12GraphicsCommandList *cl,uint64_t recording,int recorded){
    if(slot>=AZBK_COPIES)return;
    ID3D12GraphicsCommandList *drop=NULL;
    if(recorded&&cl&&recording){ID3D12GraphicsCommandList_AddRef(cl);drop=cl;}
    AcquireSRWLockExclusive(&azpv_lock);
    AzbkCopySlot *s=&azbk_copy_slots[slot];
    if(recorded&&cl&&recording&&s->fence){
        UINT64 fv=azpv_next_fence_value(s->last_fence);
        if(fv&&azbk_copy_commit_record(&s->life,(uintptr_t)cl,recording,fv,1)){
            s->last_fence=fv;s->list_ref=cl;drop=NULL;
        }else azbk_copy_commit_record(&s->life,0,0,0,0);
    }else azbk_copy_commit_record(&s->life,0,0,0,0);
    ReleaseSRWLockExclusive(&azpv_lock);
    if(drop)ID3D12GraphicsCommandList_Release(drop);
}
#define AZPV_MV_LISTS 8u
#define AZPV_RETIRED_MVS 16u
typedef struct {
    ID3D12Fence *fence;
    UINT64 last_fence;
    AzbkCopyLife life;
} AzpvMvList;
typedef struct {
    ID3D12Resource *tex;
    AzpvMvList lists[AZPV_MV_LISTS];
    unsigned count;
    uint64_t min_resolve;
    int quarantined;
} AzpvRetiredMv;
static AzpvMvList azpv_mv_active_lists[AZPV_MV_LISTS];
static AzpvRetiredMv azpv_retired_mvs[AZPV_RETIRED_MVS];
static int azpv_mv_overflow;
static void azpv_mv_reap_locked(uint64_t retire_before){
    for(unsigned i=0;i<AZPV_MV_LISTS;++i){
        AzpvMvList *m=&azpv_mv_active_lists[i];
        if(m->life.state!=AZBK_COPY_FREE&&m->life.state!=AZBK_COPY_QUARANTINED){
            UINT64 done=m->fence?m->fence->lpVtbl->GetCompletedValue(m->fence):0;
            azbk_copy_reap(&m->life,done);
        }
    }
    for(unsigned k=0;k<AZPV_RETIRED_MVS;++k){
        AzpvRetiredMv *r=&azpv_retired_mvs[k];
        if(!r->tex||r->quarantined)continue;
        int group_busy=0;
        for(unsigned g=0;g<AZPV_TOTAL;++g){
            if(azpv_groups[g].resolve&&azpv_groups[g].resolve<=r->min_resolve){group_busy=1;break;}
        }
        if(group_busy)continue;
        int ready=1;
        for(unsigned j=0;j<r->count;++j){
            AzpvMvList *m=&r->lists[j];
            if(m->life.state==AZBK_COPY_QUARANTINED){r->quarantined=1;ready=0;break;}
            if(m->life.state!=AZBK_COPY_FREE){
                UINT64 done=m->fence?m->fence->lpVtbl->GetCompletedValue(m->fence):0;
                if(!azbk_copy_reap(&m->life,done)){ready=0;break;}
            }
        }
        if(ready&&retire_before>=r->min_resolve){
            for(unsigned j=0;j<r->count;++j){
                if(r->lists[j].fence)ID3D12Fence_Release(r->lists[j].fence);
            }
            ID3D12Resource_Release(r->tex);
            memset(r,0,sizeof(*r));
        }
    }
}
static void azpv_mv_note_list(ID3D12GraphicsCommandList *cl){
    if(!dlss_owned_runtime_supported()||!cl)return;
    AcquireSRWLockExclusive(&azpv_lock);
    if(!azpv_enabled||!azpv_queue_ready||!g_device){
        azpv_mv_overflow=1;
        ReleaseSRWLockExclusive(&azpv_lock);
        return;
    }
    for(unsigned i=0;i<AZPV_MV_LISTS;++i){
        AzpvMvList *m=&azpv_mv_active_lists[i];
        if(m->life.current&&m->life.list==(uintptr_t)cl&&m->life.state==AZBK_COPY_RECORDED){
            ReleaseSRWLockExclusive(&azpv_lock);
            return;
        }
    }
    azpv_mv_reap_locked(0);
    unsigned idx=AZPV_MV_LISTS;
    for(unsigned i=0;i<AZPV_MV_LISTS;++i){
        if(azbk_copy_try_reserve(&azpv_mv_active_lists[i].life)){idx=i;break;}
    }
    if(idx==AZPV_MV_LISTS){
        azpv_mv_overflow=1;
        ReleaseSRWLockExclusive(&azpv_lock);
        return;
    }
    AzpvMvList *m=&azpv_mv_active_lists[idx];
    int need_fence=!m->fence||!azpv_next_fence_value(m->last_fence);
    ID3D12Fence *drop_fence=NULL;
    if(need_fence&&m->fence){drop_fence=m->fence;m->fence=NULL;m->last_fence=0;}
    ReleaseSRWLockExclusive(&azpv_lock);
    if(drop_fence)ID3D12Fence_Release(drop_fence);
    ID3D12Fence *new_fence=NULL;
    int fence_ok=!need_fence;
    if(need_fence){
        fence_ok=SUCCEEDED(ID3D12Device_CreateFence(g_device,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&new_fence))&&new_fence;
    }
    AcquireSRWLockExclusive(&azpv_lock);
    if(!fence_ok){
        azbk_copy_commit_record(&m->life,0,0,0,0);
        azpv_mv_overflow=1;
        ReleaseSRWLockExclusive(&azpv_lock);
        return;
    }
    if(new_fence){m->fence=new_fence;m->last_fence=0;}
    UINT64 fv=azpv_next_fence_value(m->last_fence);
    if(fv&&azbk_copy_commit_record(&m->life,(uintptr_t)cl,1,fv,1)){
        m->last_fence=fv;
    }else{
        azbk_copy_commit_record(&m->life,0,0,0,0);
        azpv_mv_overflow=1;
    }
    ReleaseSRWLockExclusive(&azpv_lock);
}
static int azpv_mv_retire_owned(ID3D12Resource *old_tex,uint64_t retire_before){
    if(!old_tex)return 0;
    AcquireSRWLockExclusive(&azpv_lock);
    azpv_mv_reap_locked(retire_before);
    unsigned slot=AZPV_RETIRED_MVS;
    for(unsigned k=0;k<AZPV_RETIRED_MVS;++k){
        if(!azpv_retired_mvs[k].tex){slot=k;break;}
    }
    if(slot==AZPV_RETIRED_MVS){
        ReleaseSRWLockExclusive(&azpv_lock);
        return 0;
    }
    AzpvRetiredMv *r=&azpv_retired_mvs[slot];
    memset(r,0,sizeof(*r));
    r->tex=old_tex;
    r->min_resolve=retire_before;
    r->quarantined=azpv_mv_overflow?1:0;
    azpv_mv_overflow=0;
    for(unsigned i=0;i<AZPV_MV_LISTS;++i){
        AzpvMvList *m=&azpv_mv_active_lists[i];
        if(m->life.state!=AZBK_COPY_FREE){
            if(m->life.state==AZBK_COPY_QUARANTINED||m->life.state==AZBK_COPY_RESERVED){
                r->quarantined=1;
            }else if(r->count<AZPV_MV_LISTS){
                r->lists[r->count++]=*m;
                memset(m,0,sizeof(*m));
            }else{
                r->quarantined=1;
            }
        }
    }
    ReleaseSRWLockExclusive(&azpv_lock);
    return 1;
}
/* Small CPU-only history for a Final without a matching SR group. Separate
   from the replay state so diagnostic samples cannot authorize a draw. */
typedef struct {
    uint64_t resolve;
    unsigned long epoch;
    uint64_t producer_recording,preview_recording;
    const char *producer,*preview;
    unsigned producer_count;
    int producer_ambiguous;
} AzpvGapStamp;
static SRWLOCK azpv_gap_lock=SRWLOCK_INIT;
static AzpvGapStamp azpv_gap_stamps[16];
static void preview_gap_note(uint64_t resolve,unsigned long epoch,uint64_t recording,const char *stage,int producer){
    if(!azpv_gap_trace)return;
    if(!producer&&strcmp(stage,"evaluated")&&strcmp(stage,"snapshot_recorded"))
        log_msg("SR PREVIEW_DECISION resolve=%llu recording=%llu epoch=%lu reason=%s qpc=%lld",
            (unsigned long long)resolve,(unsigned long long)recording,epoch,stage,azvis_qpc());
    AcquireSRWLockExclusive(&azpv_gap_lock);
    AzpvGapStamp *stamp=&azpv_gap_stamps[resolve%ARRAYSIZE(azpv_gap_stamps)];
    if(stamp->resolve!=resolve||stamp->epoch!=epoch)*stamp=(AzpvGapStamp){.resolve=resolve,.epoch=epoch};
    if(producer){
        if(stamp->producer_count&&stamp->producer_recording!=recording)stamp->producer_ambiguous=1;
        ++stamp->producer_count;stamp->producer=stage;stamp->producer_recording=recording;
    }else {stamp->preview=stage;stamp->preview_recording=recording;}
    ReleaseSRWLockExclusive(&azpv_gap_lock);
}
static void preview_gap_report(uint64_t resolve,unsigned long epoch,uint64_t recording){
    if(!azpv_gap_trace)return;
    AcquireSRWLockShared(&azpv_gap_lock);
    AzpvGapStamp stamp=azpv_gap_stamps[resolve%ARRAYSIZE(azpv_gap_stamps)];
    ReleaseSRWLockShared(&azpv_gap_lock);
    if(stamp.resolve!=resolve||stamp.epoch!=epoch)stamp=(AzpvGapStamp){0};
    log_msg("SR GAP_PRODUCER resolve=%llu epoch=%lu finalRecording=%llu producerRecording=%llu producer=%s producerSamples=%u ambiguous=%d previewRecording=%llu preview=%s qpc=%lld",
        (unsigned long long)resolve,epoch,(unsigned long long)recording,(unsigned long long)stamp.producer_recording,
        stamp.producer?stamp.producer:"unobserved",stamp.producer_count,stamp.producer_ambiguous,
        (unsigned long long)stamp.preview_recording,stamp.preview?stamp.preview:"unobserved",azvis_qpc());
}
static AzPreviewReady azpv_ready;
static AzAutoScene azpv_auto_scene,azpv_auto_sr;
static int azpv_auto_test,azpv_temporal_probe;
static unsigned azpv_capture_group_limit(void){return (azpv_temporal_probe||azvis_fg_probe)?2u:azrp_capture_groups(azrp_profile);}
static unsigned azpv_producer_wait_ms;
static int azpv_pool_enabled,azpv_fence_pool,azpv_snapshot_pool,azpv_hdr_heap_pool,azpv_direct_pool,azpv_direct_enabled,azpv_replace_final,azpv_replace_postfx,azpv_timing;
static ID3D12Fence *azpv_fence_cache[AZPV_BATCHES];
static UINT64 azpv_fence_last[AZPV_BATCHES];
static ID3D12Resource *azpv_direct_cache[AZPV_TOTAL];
static uint64_t azpv_direct_alloc,azpv_direct_reuse,azpv_direct_recorded,azpv_fence_reuse;
static AzvisReuse azpv_visible_cache[AZPV_TOTAL];
static UINT64 preview_completed(AzpvBatch *b){
    UINT64 value=b->fence->lpVtbl->GetCompletedValue(b->fence);
    return azpv_fence_complete(value,b->fence_value);
}
static int azpv_gpu_wait,azpv_queue_order;
static uint64_t azpv_order_admitted,azpv_order_rejected,azpv_order_untrusted;
static uint64_t azpv_final_candidates,azpv_final_routed,azpv_final_submitted,azpv_final_retired;
static volatile LONG64 azpv_order_same,azpv_order_complete,azpv_order_wait,azpv_order_removed;
/* Reuse only private immutable snapshots after all recording fences retire. */
static ID3D12Resource *azpv_snapshot_cache[AZPV_TOTAL];
static uint64_t azpv_owned_snapshot_alloc,azpv_owned_snapshot_reuse,azpv_owned_snapshot_stats_ms;
static int azpv_snapshot_reuse_enabled(void){return dlss_sr_play_mode()||(azvis_owned_session&&azpv_snapshot_pool);}
/* One shader-visible HDR heap per live group, owned for the lifetime of
   g_device. A live group cannot be allocated again until preview_reap_live
   has observed every recording reset and completed submission fence. */
static ID3D12DescriptorHeap *azpv_hdr_heaps[AZPV_LIVE];
static uint64_t azpv_play_attempts,azpv_play_recorded,azpv_play_completed,azpv_play_busy,azpv_play_native,azpv_play_reuse,azpv_play_stats_ms;
static struct {uint64_t resolve;uintptr_t postfx,composite;unsigned stages;} azpv_auto_chain;
static wchar_t azpv_dir[MAX_PATH];
static char azpv_dirname[80];

static void preview_init(void) {
    if(!dlss_sr_preview_mode())return;
    char b[8];DWORD n=GetEnvironmentVariableA("AZIMUTH_DEBUG_PREVIEW_POSTFX",b,sizeof(b));
    azpv_postfx=n==1&&b[0]=='1';
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_AUTO_TEST",b,sizeof(b));
    azpv_auto_test=n==1&&b[0]=='1';
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_NR_GUIDES",b,sizeof(b));
    azguide_enabled=!dlss_sr_play_mode()&&n==1&&b[0]=='1';
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_NR_TEMPORAL",b,sizeof(b));
    azpv_temporal_probe=azguide_enabled&&n==1&&b[0]=='1';
    if(azpv_temporal_probe)log_msg("NR TEMPORAL_PROBE groups=2 coreOnly=1 postfxReadback=0 requireAdjacentAnalysis=1");
    if(azguide_enabled)log_msg("NR GUIDE_PROBE config=stencil_and_selected_cb_rows maxPasses=%u sameRecordingRequired=1",AZGUIDE_MAX);
    postfx_replay_init();
    visible_init();
    azpv_gap_trace=azvis_owned_session&&azsl_d61_env(L"FH2_SR_GAP_TRACE");
    azpv_pool_enabled=azvis_owned_session&&azsl_d61_env(L"FH2_RESOURCE_POOL");
    /* Legacy launchers without explicit overrides retain their behavior. */
    wchar_t pool_setting[2];
    azpv_fence_pool=azvis_owned_session&&(GetEnvironmentVariableW(L"FH2_FENCE_REUSE",pool_setting,2)?azsl_d61_env(L"FH2_FENCE_REUSE"):azpv_pool_enabled);
    azpv_snapshot_pool=GetEnvironmentVariableW(L"FH2_SNAPSHOT_REUSE",pool_setting,2)?azsl_d61_env(L"FH2_SNAPSHOT_REUSE"):1;
    azpv_hdr_heap_pool=GetEnvironmentVariableW(L"FH2_HDR_HEAP_REUSE",pool_setting,2)?azsl_d61_env(L"FH2_HDR_HEAP_REUSE"):1;
    azpv_direct_pool=GetEnvironmentVariableW(L"FH2_DIRECT_OUTPUT_REUSE",pool_setting,2)?azsl_d61_env(L"FH2_DIRECT_OUTPUT_REUSE"):1;
    azpv_direct_enabled=azvis_owned_session&&azsl_d61_env(L"FH2_DIRECT_SR_OUTPUT");
    azpv_replace_final=azvis_owned_session&&azsl_d61_env(L"FH2_REPLACE_NATIVE_FINAL");
    azpv_replace_postfx=azvis_owned_session&&azsl_d61_env(L"FH2_REPLACE_NATIVE_POSTFX");
    if(azp_native_sr()&&azpv_replace_postfx){
        azpv_replace_postfx=0;
        log_msg("SR NATIVE_OPTION_BLOCK option=ReplaceNativePostFX reason=downstream_native_final_not_proven");
    }
    azpv_timing=azvis_owned_session&&azsl_d61_env(L"FH2_GPU_TIMING");
    UINT wait_ms=0;
    if(azt_env_uint("AZIMUTH_DEBUG_PRODUCER_WAIT_MS",&wait_ms)&&wait_ms<=12)azpv_producer_wait_ms=wait_ms;
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_PRODUCER_GPU_WAIT",b,sizeof(b));
    azpv_gpu_wait=n==1&&b[0]=='1';
    azpv_queue_order=azvis_owned_session&&azsl_d61_env(L"FH2_PRODUCER_QUEUE_ORDER");
    log_msg("PREVIEW PRODUCER_CONFIG waitMs=%u gpuWait=%d queueOrder=%d policy=submitted_retired_private_fence_only",azpv_producer_wait_ms,azpv_gpu_wait,azpv_queue_order);
    azpv_enabled=GetModuleHandleW(L"renderdoc.dll")==NULL;
    if(dlss_sr_play_mode()){
        azpv_done=1;
        if(!azpv_enabled||!azvis_enabled)dlss_sr_play_disable("replay_or_capture_runtime");
    }
    log_msg("PREVIEW CONFIG readback=%d postfx=%d groups=%u maxBytes=%llu",
        azpv_enabled,azpv_postfx,azpv_capture_group_limit(),(unsigned long long)AZPV_LIMIT);
}
int hooks_sr_accept_profile(unsigned rw,unsigned rh,unsigned ow,unsigned oh){
    if(!azrp_accept_profile(rw,rh,ow,oh))return 0;
    azvis_accept_profile();return 1;
}
static int preview_format(DXGI_FORMAT f) {
    return f==DXGI_FORMAT_R11G11B10_FLOAT||f==DXGI_FORMAT_R16G16_FLOAT||
           f==DXGI_FORMAT_D32_FLOAT||f==DXGI_FORMAT_R32_FLOAT||f==DXGI_FORMAT_R32_TYPELESS||
           f==DXGI_FORMAT_R10G10B10A2_TYPELESS||f==DXGI_FORMAT_R10G10B10A2_UNORM;
}
static int preview_add(AzpvBatch *g,ID3D12Resource *res,D3D12_RESOURCE_STATES state,const char *name) {
    if(!res||!real_CopyTextureRegion||g->count>=AZPV_SHOTS)return 0;
    D3D12_RESOURCE_DESC d;res->lpVtbl->GetDesc(res,&d);
    if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||!d.Width||d.Width>7680||
       !d.Height||d.Height>4320||d.DepthOrArraySize!=1||d.MipLevels!=1||
       d.SampleDesc.Count!=1||d.SampleDesc.Quality||!preview_format(d.Format))return 0;
    AzpvShot s;memset(&s,0,sizeof(s));s.w=(UINT)d.Width;s.h=d.Height;s.format=(UINT)d.Format;s.name=name;
    g_device->lpVtbl->GetCopyableFootprints(g_device,&d,0,1,0,&s.footprint,&s.rows,&s.row_bytes,&s.total);
    if(!s.total||s.total>AZPV_FILE_LIMIT||s.total>AZPV_LIMIT-azpv_bytes||
       s.rows!=s.h||s.row_bytes!=(UINT64)s.w*4||
       s.footprint.Footprint.RowPitch<s.row_bytes||
       s.footprint.Offset+(UINT64)(s.rows-1)*s.footprint.Footprint.RowPitch+s.row_bytes>s.total)return 0;
    D3D12_HEAP_PROPERTIES hp;memset(&hp,0,sizeof(hp));hp.Type=D3D12_HEAP_TYPE_READBACK;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC bd;memset(&bd,0,sizeof(bd));bd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width=s.total;bd.Height=1;bd.DepthOrArraySize=1;bd.MipLevels=1;bd.SampleDesc.Count=1;bd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&bd,
       D3D12_RESOURCE_STATE_COPY_DEST,NULL,&IID_ID3D12Resource,(void **)&s.buffer))||!s.buffer)return 0;
    ID3D12Resource_AddRef(res);s.source=res;
    D3D12_TEXTURE_COPY_LOCATION src,dst;memset(&src,0,sizeof(src));memset(&dst,0,sizeof(dst));
    src.pResource=res;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;src.SubresourceIndex=0;
    dst.pResource=s.buffer;dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=s.footprint;
    if(state!=D3D12_RESOURCE_STATE_COPY_SOURCE)hooks_transition(g->list,res,state,D3D12_RESOURCE_STATE_COPY_SOURCE);
    real_CopyTextureRegion(g->list,&dst,0,0,0,&src,NULL);
    if(state!=D3D12_RESOURCE_STATE_COPY_SOURCE)hooks_transition(g->list,res,D3D12_RESOURCE_STATE_COPY_SOURCE,state);
    g->shots[g->count++]=s;azpv_bytes+=s.total;
    log_msg("PREVIEW RECORD resolve=%llu stage=%s size=%ux%u format=%u bytes=%llu",g->resolve,name,s.w,s.h,s.format,(unsigned long long)s.total);
    return 1;
}
/* Called with azpv_lock held. Never attach new work to a submitted batch.
   A successful Reset invalidates the old recording even if the pointer
   is immediately reused. The recording ID is also logged independently. */
static AzpvBatch *preview_batch(unsigned group,ID3D12GraphicsCommandList *cl,unsigned long long recording) {
    for(unsigned i=0;i<azpv_batch_count;++i){
        AzpvBatch *b=&azpv_batches[i];
        if(b->group==group&&b->list==cl&&azpv_can_append(b->life,b->recording,recording))return b;
    }
    unsigned slot=0;
    for(;slot<azpv_batch_count;++slot)if(!azpv_batches[slot].life.state)break;
    if(slot>=AZPV_BATCHES)return NULL;
    if(!recording||cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT)return NULL;
    ID3D12Fence *fence=NULL;UINT64 value=1;
    if(azpv_fence_pool&&group>=AZPV_GROUPS&&azpv_fence_cache[slot]&&azpv_next_fence_value(azpv_fence_last[slot])){
        fence=azpv_fence_cache[slot];azpv_fence_cache[slot]=NULL;
        value=azpv_next_fence_value(azpv_fence_last[slot]);++azpv_fence_reuse;
    }else{
        if(FAILED(ID3D12Device_CreateFence(g_device,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&fence))||!fence)return NULL;
    }
    if(slot==azpv_batch_count)++azpv_batch_count;
    AzpvBatch *b=&azpv_batches[slot];
    b->fence=fence;b->fence_value=value;b->group=group;b->resolve=azpv_groups[group].resolve;b->recording=recording;
    b->started=GetTickCount64();b->life=(AzpvBatchLife){PV_RECORDED,1};
    ID3D12GraphicsCommandList_AddRef(cl);b->list=cl;
    log_msg("PREVIEW BATCH resolve=%llu batch=%u recording=%llu list=%p",b->resolve,slot+1,b->recording,(void *)cl);
    return b;
}
/* Three stage intervals (SR evaluation, private PostFX, HDR/SDR Final)
   sampled at most every 120 resolves per recording. EndQuery/ResolveQueryData
   travel through the normal list; timestamp hooks do not increment active
   query depth. No new waits or cross-queue timestamp subtraction. */
static int preview_timing_begin(AzpvBatch *b,unsigned stage){
    if(!azpv_timing||!real_EndQuery||!real_ResolveQueryData||!b||b->group<AZPV_GROUPS||b->resolve%120||stage>=3||
       b->life.state!=PV_RECORDED||!b->life.current||(b->timing_begun&(1u<<stage)))return 0;
    if(!b->timing_heap){
        D3D12_QUERY_HEAP_DESC q={D3D12_QUERY_HEAP_TYPE_TIMESTAMP,6,0};
        ID3D12QueryHeap *heap=NULL;
        if(FAILED(ID3D12Device_CreateQueryHeap(g_device,&q,&IID_ID3D12QueryHeap,(void **)&heap))||!heap)return 0;
        D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_READBACK;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC rd={0};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=6*sizeof(UINT64);
        rd.Height=1;rd.DepthOrArraySize=1;rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource *readback=NULL;
        if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_COPY_DEST,NULL,&IID_ID3D12Resource,(void **)&readback))||!readback){
            ID3D12QueryHeap_Release(heap);return 0;
        }
        b->timing_heap=heap;b->timing_readback=readback;
    }
    real_EndQuery(b->list,b->timing_heap,D3D12_QUERY_TYPE_TIMESTAMP,2*stage);
    b->timing_begun|=1u<<stage;return 1;
}
static void preview_timing_end(AzpvBatch *b,unsigned stage,int begun,int valid){
    if(!begun)return;
    real_EndQuery(b->list,b->timing_heap,D3D12_QUERY_TYPE_TIMESTAMP,2*stage+1);
    if(!valid)return;
    real_ResolveQueryData(b->list,b->timing_heap,D3D12_QUERY_TYPE_TIMESTAMP,2*stage,2,b->timing_readback,(UINT64)2*stage*sizeof(UINT64));
    b->timing_done|=1u<<stage;
}
static void preview_timing_retire(AzpvBatch *b){
    if(!b->timing_heap)return;
    if(b->life.state==PV_SUBMITTED&&b->timing_done&&b->timing_frequency){
        D3D12_RANGE read={0,6*sizeof(UINT64)},none={0,0};UINT64 *v=NULL;
        if(SUCCEEDED(ID3D12Resource_Map(b->timing_readback,0,&read,(void **)&v))&&v){
            static const char *names[]={"sr_eval","postfx_replay","final_merge"};
            for(unsigned i=0;i<3;++i)if((b->timing_done&(1u<<i))&&v[2*i+1]>=v[2*i])
                log_msg("SR GPU_STAGE resolve=%llu recording=%llu stage=%s us=%.3f frequency=%llu",
                    b->resolve,b->recording,names[i],(double)(v[2*i+1]-v[2*i])*1000000.0/(double)b->timing_frequency,(unsigned long long)b->timing_frequency);
            ID3D12Resource_Unmap(b->timing_readback,0,&none);
        }
    }
    ID3D12Resource_Release(b->timing_readback);ID3D12QueryHeap_Release(b->timing_heap);
}
/* Capture an immutable GPU-local SR result in its actual producer list.
   Unlike the reusable NGX UAV, this snapshot cannot be overwritten by a
   later resolve. Replay waits only by checking completion, never blocking
   the render thread or inventing a cross-queue dependency. */
static ID3D12Resource *preview_sr_snapshot(ID3D12GraphicsCommandList *cl,ID3D12Resource *out,unsigned group) {
    if(!azrp_sr_enabled||!real_CopyResource||!out)return NULL;
    D3D12_RESOURCE_DESC rd;out->lpVtbl->GetDesc(out,&rd);
    if(!azrp_match_output(azrp_profile,rd.Width,rd.Height)||rd.Format!=DXGI_FORMAT_R11G11B10_FLOAT||
       rd.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||rd.DepthOrArraySize!=1||rd.MipLevels!=1||rd.SampleDesc.Count!=1)return NULL;
    rd.Flags=D3D12_RESOURCE_FLAG_NONE;
    D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    ID3D12Resource *copy=NULL;
    if(azpv_snapshot_reuse_enabled()&&group>=AZPV_GROUPS&&group<AZPV_TOTAL&&azpv_snapshot_cache[group]){
        copy=azpv_snapshot_cache[group];azpv_snapshot_cache[group]=NULL;
        hooks_transition(cl,copy,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
        ++azpv_play_reuse;if(azvis_owned_session)++azpv_owned_snapshot_reuse;
    }else{
        if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_COPY_DEST,NULL,&IID_ID3D12Resource,(void **)&copy))||!copy)return NULL;
        if(azvis_owned_session)++azpv_owned_snapshot_alloc;
    }
    hooks_transition(cl,out,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
    real_CopyResource(cl,copy,out);
    hooks_transition(cl,out,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    hooks_transition(cl,copy,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return copy;
}
static int preview_sr_ready(const AzpvGroup *g,ID3D12GraphicsCommandList *cl,unsigned long long recording,int draw_ready,int *deferred) {
    *deferred=0;
    AzpvBatch *b=g->core_batch;
    if(!g->sr_snapshot||!b){
        log_msg("POSTFX SR_PRODUCER resolve=%llu reason=no_snapshot_or_batch ready=0",g->resolve);return 0;
    }
    UINT64 before=0,value=0;
    if(b->life.state==PV_SUBMITTED||b->life.state==PV_SAVED)before=preview_completed(b);
    value=before;
    int ready=azpv_source_ready(b->life,b->recording,recording,b->list==cl,value);
    DWORD wr=WAIT_FAILED;uint64_t start=GetTickCount64();int attempted=0;
    long long wait_us=-1; /* No OS wait, or high-resolution clock unavailable. */
    /* CPU-side bounded alpha wait on the private producer signal ALREADY
       submitted and on a successfully retired recording. No queue Wait,
       no guessed ordering, no source reuse. A timeout leaves native
       rendering untouched. The batch owns the event until completion. */
    if(!ready&&draw_ready&&azpv_source_queue_order(b->life,value,b->recording,recording,
           b->list==cl,b->queue_ref!=NULL,b->group>=AZPV_GROUPS,azpv_queue_order))*deferred=2;
    else if(!ready&&draw_ready&&azpv_source_defer(b->life,value,b->recording,recording,b->queue!=0,azpv_gpu_wait))*deferred=1;
    if(draw_ready&&azpv_queue_order){
        if(*deferred==2)++azpv_order_admitted;
        else if(!ready&&!*deferred)++azpv_order_rejected;
    }
    if(!ready&&!*deferred&&draw_ready&&azpv_producer_wait_ms&&b->queue&&azpv_source_waitable(b->life,value)){
        attempted=1;
        if(!b->ready_event){
            HANDLE event=CreateEventW(NULL,FALSE,FALSE,NULL);
            if(event){
                AzftEntry *call=azft_begin(AZFT_FENCE_EVENT,(void *)b->queue,b->list,b->fence,b->fence_value,b->recording,b->resolve,0);
                HRESULT hr=b->fence->lpVtbl->SetEventOnCompletion(b->fence,b->fence_value,event);
                azft_end(call,hr);
                if(SUCCEEDED(hr))b->ready_event=event;else CloseHandle(event);
            }
        }
        if(b->ready_event){
            LARGE_INTEGER freq,t0,t1;
            int clock_ok=QueryPerformanceFrequency(&freq)&&freq.QuadPart>0&&QueryPerformanceCounter(&t0);
            AzftEntry *call=azft_begin(AZFT_CPU_FENCE_WAIT,(void *)b->queue,b->list,b->fence,b->fence_value,b->recording,b->resolve,azpv_producer_wait_ms);
            wr=WaitForSingleObject(b->ready_event,azpv_producer_wait_ms);
            azft_end(call,(HRESULT)wr);
            if(clock_ok&&QueryPerformanceCounter(&t1)&&t1.QuadPart>=t0.QuadPart)
                wait_us=(long long)((double)(t1.QuadPart-t0.QuadPart)*1000000.0/(double)freq.QuadPart);
        }
        value=preview_completed(b);
        ready=azpv_source_ready(b->life,b->recording,recording,b->list==cl,value);
    }
    log_msg("POSTFX SR_PRODUCER resolve=%llu producerRecording=%llu consumerRecording=%llu sameList=%d state=%d current=%d queue=%p before=%llu completed=%llu waitAttempted=%d waitResult=%lu waitElapsedMs=%llu ready=%d waitElapsedUs=%lld gpuDeferred=%d",
        g->resolve,b->recording,recording,b->list==cl,b->life.state,b->life.current,(void *)b->queue,(unsigned long long)before,(unsigned long long)value,attempted,(unsigned long)wr,(unsigned long long)(GetTickCount64()-start),ready,wait_us,*deferred);
    return ready||*deferred;
}
/* Only live groups are recycled. Every recording must be discarded
   without submission or retired with its exact completed fence value.
   Failed/repeated/ambiguous submissions remain quarantined. */
static void preview_reap_live(unsigned long long retire_before){
    AzftEntry *reap=azft_begin(AZFT_REAP,NULL,NULL,NULL,0,0,retire_before,0);
    azbk_copy_reap_locked();
    for(unsigned g=AZPV_GROUPS;g<AZPV_TOTAL;++g){
        AzpvGroup *p=&azpv_groups[g];if(p->direct_pending||!azpv_group_retirable(p->resolve,retire_before,p->closed))continue;
        int ready=1,cache_ok=1;
        for(unsigned i=0;i<azpv_batch_count;++i){
            AzpvBatch *b=&azpv_batches[i];
            if(!b->life.state||b->group!=g)continue;
            UINT64 complete=b->life.state==PV_SUBMITTED?preview_completed(b):0;
            if(complete==UINT64_MAX){
                b->life.state=PV_FAILED;
                log_msg("PREVIEW FAILED resolve=%llu batch=%u reason=device_removed",b->resolve,i+1);
            }
            if(!azpv_can_retire(b->life,complete)){ready=0;break;}
            if(!azpv_can_cache(b->life,complete))cache_ok=0;
        }
        if(!ready)continue;
        AzftEntry *group_call=azft_begin(AZFT_RETIRE_GROUP,NULL,NULL,NULL,0,0,p->resolve,g);
        for(unsigned i=0;i<azpv_batch_count;++i){
            AzpvBatch *b=&azpv_batches[i];
            if(!b->life.state||b->group!=g)continue;
            AzftEntry *batch_call=azft_begin(AZFT_RETIRE_BATCH,(void *)b->queue,b->list,b->fence,b->fence_value,b->recording,b->resolve,i+1);
            preview_timing_retire(b);
            if(b->ready_event)CloseHandle(b->ready_event);
            if(b->producer_dependency)ID3D12Fence_Release(b->producer_dependency);
            if(b->queue_ref)ID3D12CommandQueue_Release(b->queue_ref);
            if(azpv_fence_pool&&b->life.state==PV_SUBMITTED&&!azpv_fence_cache[i]&&azpv_next_fence_value(b->fence_value)){
                azpv_fence_cache[i]=b->fence;azpv_fence_last[i]=b->fence_value;
            }else ID3D12Fence_Release(b->fence);
            ID3D12GraphicsCommandList_Release(b->list);memset(b,0,sizeof(*b));
            azft_end(batch_call,S_OK);
        }
        if(!cache_ok)log_msg("PREVIEW GROUP_DISCARDED resolve=%llu slot=%u cache=0",p->resolve,g);
        if(cache_ok&&p->visible.routed){
            ++azpv_final_retired;
            if(p->recovery_from)log_msg("SR RECOVERY_GPU_COMPLETE gapResolve=%llu resolve=%llu epoch=%lu target=%p targetLifetime=%llu allFences=1 displayVerified=0 qpc=%lld",
                (unsigned long long)p->recovery_from,p->resolve,p->sr_epoch,(void *)p->visible.target_id,(unsigned long long)p->recovery_target_lifetime,azvis_qpc());
            if(p->visible.ui.applied){
                unsigned ui_completed=(unsigned)InterlockedIncrement64(&aznur_retired);
                if(ui_completed<=24u||ui_completed%120u==0){
                    D3D12_RESOURCE_DESC black,white,composed;
                    p->visible.ui.black->lpVtbl->GetDesc(p->visible.ui.black,&black);
                    p->visible.ui.white->lpVtbl->GetDesc(p->visible.ui.white,&white);
                    p->visible.ui.composed->lpVtbl->GetDesc(p->visible.ui.composed,&composed);
                    log_msg("UI NATIVE_GPU_COMPLETE resolve=%llu draws=%u completed=%u qpc=%lld blackSize=%llux%u whiteSize=%llux%u composedSize=%llux%u target=%p recording=%llu allFences=1 displayVerified=0",
                        p->resolve,p->visible.ui.tail.draws,ui_completed,azvis_qpc(),black.Width,black.Height,white.Width,white.Height,composed.Width,composed.Height,(void *)p->visible.target_id,p->visible.recording);
                }
            }
            log_msg("VISIBLE FINAL_GPU_COMPLETE resolve=%llu target=%p liveSlot=%u qpc=%lld",p->resolve,(void *)p->visible.target_id,g,azvis_qpc());
        }
        if(dlss_sr_play_mode()){if(cache_ok&&p->visible.routed)++azpv_play_completed;else {++azpv_play_native;dlss_sr_play_miss();}}
        if(p->scene)ID3D12Resource_Release(p->scene);
        if(p->direct_output){
            if(p->sr_snapshot==p->direct_output){
                /* Successful direct output ended in PSR; never recycle a
                   failed/unpublished UAV or cache it as a normal snapshot. */
                if(cache_ok&&azpv_direct_pool&&!azpv_direct_cache[g])azpv_direct_cache[g]=p->direct_output;
                else ID3D12Resource_Release(p->direct_output);
                p->sr_snapshot=NULL;
            }else ID3D12Resource_Release(p->direct_output);
        }
        if(p->sr_snapshot){
            if(cache_ok&&azpv_snapshot_reuse_enabled()&&!azpv_snapshot_cache[g])azpv_snapshot_cache[g]=p->sr_snapshot;
            else ID3D12Resource_Release(p->sr_snapshot);
        }
        /* Bokeh surface ends in PSR; recycle only after all fences. */
        if(p->bokeh.image&&p->bokeh.rtv&&cache_ok&&!azbk_cache[g].image&&!azbk_cache[g].rtv){
            azbk_cache[g].image=p->bokeh.image;azbk_cache[g].rtv=p->bokeh.rtv;p->bokeh.image=NULL;p->bokeh.rtv=NULL;
        }
        if(p->bokeh.srv&&cache_ok&&!azbk_cache[g].srv){azbk_cache[g].srv=p->bokeh.srv;p->bokeh.srv=NULL;}
        if(p->bokeh.image)ID3D12Resource_Release(p->bokeh.image);
        if(p->bokeh.rtv)ID3D12DescriptorHeap_Release(p->bokeh.rtv);
        if(p->bokeh.srv)ID3D12DescriptorHeap_Release(p->bokeh.srv);
        if(cache_ok&&azpv_pool_enabled&&p->visible.routed)visible_cache_retired(&p->visible,&azpv_visible_cache[g]);
        visible_release(&p->visible);
        memset(p,0,sizeof(*p));
        azft_end(group_call,S_OK);
    }
    azpv_mv_reap_locked(retire_before);
    azft_end(reap,S_OK);
}
ID3D12Resource *hooks_preview_acquire_output(ID3D12GraphicsCommandList *cl,UINT w,UINT h){
    if(!azpv_direct_enabled||!azpv_enabled||!cl||!g_device||
       !azrp_match_output(azrp_profile,w,h)||GetModuleHandleW(L"renderdoc.dll")||
       cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT||
       !InterlockedCompareExchange(&azpv_queue_ready,0,0))return NULL;
    AcquireSRWLockExclusive(&azt_lock);
    const unsigned long long resolve=azt_frame+1;
    const unsigned long epoch=dlss_owned_sr_epoch();
    int live=azvis_window_locked()&&(!azvis_hdr||azvis_hdr_live)&&
        !(azdbg.active&&azdbg.id==1&&azdbg.observed<azpv_capture_group_limit());
    ListState *s=live?state_for(cl):NULL;
    if(s&&!s->trace_recording_id)s->trace_recording_id=++azt_generation;
    unsigned long long recording=s?s->trace_recording_id:0;
    ReleaseSRWLockExclusive(&azt_lock);
    if(!live||!recording)return NULL;
    AcquireSRWLockExclusive(&azpv_lock);
    preview_reap_live(resolve);
    ID3D12Resource *out=NULL;
    for(unsigned i=0;i<AZPV_TOTAL;++i)if(azpv_groups[i].resolve==resolve)goto done;
    unsigned group=AZPV_TOTAL;
    for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i)if(!azpv_groups[i].resolve){group=i;break;}
    if(group==AZPV_TOTAL)goto done;
    AzpvGroup *g=&azpv_groups[group];
    out=azpv_direct_pool?azpv_direct_cache[group]:NULL;
    int reused=out!=NULL;
    if(!out){
        D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC rd={0};rd.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;rd.Width=w;rd.Height=h;
        rd.DepthOrArraySize=1;rd.MipLevels=1;rd.Format=DXGI_FORMAT_R11G11B10_FLOAT;
        rd.SampleDesc.Count=1;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,NULL,&IID_ID3D12Resource,(void **)&out))||!out){out=NULL;goto done;}
    }
    g->resolve=resolve;g->sr_epoch=epoch;
    AzpvBatch *batch=preview_batch(group,cl,recording);
    if(!batch){memset(g,0,sizeof(*g));if(!reused)ID3D12Resource_Release(out);out=NULL;goto done;}
    if(reused){
        azpv_direct_cache[group]=NULL;
        hooks_transition(cl,out,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        ++azpv_direct_reuse;
    }else ++azpv_direct_alloc;
    g->core_batch=batch;g->direct_output=out;g->direct_pending=1;
    preview_timing_begin(batch,0);
done:ReleaseSRWLockExclusive(&azpv_lock);return out;
}
void hooks_preview_finish_output(ID3D12Resource *out){
    if(!out)return;
    AcquireSRWLockExclusive(&azpv_lock);
    for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i)if(azpv_groups[i].direct_output==out&&azpv_groups[i].direct_pending){
        AzpvBatch *b=azpv_groups[i].core_batch;
        /* In the producer recording, after evaluation. The direct output
           barrier/publication may be included; do not claim isolated NR. */
        if(b)preview_timing_end(b,0,(b->timing_begun&1u)!=0,azpv_groups[i].sr_snapshot==out);
        azpv_groups[i].direct_pending=0;break;
    }
    ReleaseSRWLockExclusive(&azpv_lock);
}
void hooks_preview_record(ID3D12GraphicsCommandList *cl,ID3D12Resource *color,ID3D12Resource *depth,
                          ID3D12Resource *motion,ID3D12Resource *out,D3D12_RESOURCE_STATES read_state,int reset,int jitter_used,float jx,float jy,int fresh_mv) {
    if(!azpv_enabled||GetModuleHandleW(L"renderdoc.dll")||!cl||!g_device||
       cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT||!InterlockedCompareExchange(&azpv_queue_ready,0,0)){
        if(azpv_gap_trace){
            AcquireSRWLockShared(&azt_lock);
            uint64_t resolve=azt_frame+1;
            ReleaseSRWLockShared(&azt_lock);
            preview_gap_note(resolve,dlss_owned_sr_epoch(),0,"preview_not_ready",0);
        }
        return;
    }
    AcquireSRWLockExclusive(&azt_lock);
    uint64_t now=GetTickCount64();
    azdebug_preview_note(&azpv_ready,azt_frame+1,now,fresh_mv&&!reset);
    if(azpv_auto_test&&!azdbg.id){
        if(fresh_mv&&!reset)azdebug_auto_scene_note(&azpv_auto_sr,azt_frame+1,now);
        else memset(&azpv_auto_sr,0,sizeof(azpv_auto_sr));
    }
    int wanted=!dlss_sr_play_mode()&&azdbg.active&&azdbg.id==1&&azdbg.observed<azpv_capture_group_limit();
    int live=azvis_window_locked()&&(!azvis_hdr||azvis_hdr_live||wanted);
    int fg_window=azdbg.id==1;
    unsigned long long resolve=azt_frame+1;
    unsigned long sr_epoch=dlss_owned_sr_epoch();
    uint64_t scene_id=0,depth_id=0,motion_id=0,out_id=0;
    int sample_lineage=live&&(resolve<=24u||reset||resolve%1024u==0);
    if((wanted||live)&&color){AztLifetime *life=azt_life_get(color);if(life)scene_id=life->identity;azt_life_drop(life);}
    if(sample_lineage){
        ID3D12Resource *resources[]={depth,motion,out};
        uint64_t *ids[]={&depth_id,&motion_id,&out_id};
        for(unsigned i=0;i<3;++i)if(resources[i]){
            AztLifetime *life=azt_life_get(resources[i]);if(life)*ids[i]=life->identity;azt_life_drop(life);
        }
    }
    ListState *s=state_for(cl);
    if(s&&!s->trace_recording_id)s->trace_recording_id=++azt_generation;
    unsigned long long recording=s?s->trace_recording_id:0;
    ReleaseSRWLockExclusive(&azt_lock);
    if(!wanted&&!live){
        if(azpv_gap_trace)log_msg("SR PREVIEW_WINDOW resolve=%llu recording=%llu enabled=%d geometryReady=%d chainChanged=%ld captureId=%d playMode=%d playAvailable=%d owned=%d srActive=%d hdr=%d hdrLive=%d wanted=%d qpc=%lld",
            resolve,recording,azvis_enabled,azsl_sr_geometry_ready(),(long)InterlockedCompareExchange(&azvis_chain_changed,0,0),
            azdbg.id,dlss_sr_play_mode(),dlss_sr_play_available(),azvis_owned_session,dlss_owned_sr_active(),
            azvis_hdr,azvis_hdr_live,wanted,azvis_qpc());
        preview_gap_note(resolve,sr_epoch,recording,"window_closed",0);
        return;
    }
    preview_gap_note(resolve,sr_epoch,recording,"evaluated",0);
    if(live&&fg_window&&azsl_live_available()&&azsl_fg_work_requested()&&azsl_core&&recording){
        AzftEntry *sdk=azft_begin(AZFT_SDK_CORE,motion,cl,NULL,0,recording,resolve,(uintptr_t)depth);
        if(azsl_core_j)azsl_core_j(cl,depth,motion,(unsigned)read_state,resolve,recording,(uint64_t)mv_seq,reset,fresh_mv,jitter_used,jx,jy);
        else azsl_core(cl,depth,motion,(unsigned)read_state,resolve,recording,(uint64_t)mv_seq,reset,fresh_mv,jitter_used);
        azft_end(sdk,S_OK);
    }
    AcquireSRWLockExclusive(&azpv_lock);
    preview_reap_live(resolve);
    unsigned group=AZPV_TOTAL;
    for(unsigned i=0;i<AZPV_TOTAL;++i)if(azpv_groups[i].resolve==resolve){
        AzpvGroup *existing=&azpv_groups[i];
        if(existing->direct_pending&&existing->direct_output==out&&live&&existing->sr_epoch==sr_epoch&&
           existing->core_batch&&existing->core_batch->list==cl&&azpv_can_append(existing->core_batch->life,existing->core_batch->recording,recording)){
            group=i;break;
        }
        preview_gap_note(resolve,sr_epoch,recording,"group_exists",0);
        goto done;
    }
    if(group!=AZPV_TOTAL){ /* pre-reserved direct output */ }
    else if(wanted&&azpv_count<azpv_capture_group_limit()&&!azpv_done)group=azpv_count++;
    else if(live)for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i)if(!azpv_groups[i].resolve){group=i;break;}
    if(dlss_sr_play_mode()&&live)++azpv_play_attempts;
    if(group==AZPV_TOTAL){preview_gap_note(resolve,sr_epoch,recording,"slot_busy",0);if(live){if(dlss_sr_play_mode()){++azpv_play_busy;dlss_sr_play_miss();}log_msg("VISIBLE SKIP resolve=%llu stage=producer reason=slot_busy",resolve);}goto done;}
    int capture=group<AZPV_GROUPS;
    AzpvGroup *g=&azpv_groups[group];g->resolve=resolve;g->sr_epoch=sr_epoch;g->visible.enabled=live;
    if(azpv_pool_enabled&&!capture)g->visible.reuse=&azpv_visible_cache[group];
    ID3D12Resource_AddRef(color);g->scene=color;g->scene_id=scene_id;g->requested_mask=15u;
    AzpvBatch *batch=preview_batch(group,cl,recording);
    if(!batch){preview_gap_note(resolve,sr_epoch,recording,"core_batch_failed",0);log_msg("PREVIEW FAILED resolve=%llu reason=core_batch",resolve);goto done;}
    log_msg("PREVIEW GROUP resolve=%llu reset=%d jitter=%d list=%p jitterX=%.7f jitterY=%.7f",resolve,reset,jitter_used,(void *)cl,(double)jx,(double)jy);
    if(sample_lineage)
        log_msg("SR INPUT_LINEAGE resolve=%llu recording=%llu epoch=%lu list=%p scene=%p sceneId=%llu depth=%p depthId=%llu motion=%p motionId=%llu srOutput=%p srOutputId=%llu freshMV=%d mvSeq=%llu nrLinkVerified=0 qpc=%lld",
            resolve,recording,sr_epoch,(void *)cl,(void *)color,(unsigned long long)scene_id,(void *)depth,(unsigned long long)depth_id,(void *)motion,(unsigned long long)motion_id,(void *)out,(unsigned long long)out_id,fresh_mv,(unsigned long long)mv_seq,azvis_qpc());
    if(capture&&azvis_fg_probe)log_msg("FG INPUT_CORE resolve=%llu reset=%d fresh=%d jitter=%d jitterX=%.7f jitterY=%.7f recording=%llu",resolve,reset,fresh_mv,jitter_used,(double)jx,(double)jy,recording);
    if(capture){
    if(!azvis_fg_probe&&!preview_add(batch,color,read_state,"color"))log_msg("PREVIEW SKIP resolve=%llu stage=color",resolve);
    if(!preview_add(batch,depth,read_state,"depth"))log_msg("PREVIEW SKIP resolve=%llu stage=depth",resolve);
    if(!preview_add(batch,motion,read_state,"mv"))log_msg("PREVIEW SKIP resolve=%llu stage=mv",resolve);
    if(!azvis_fg_probe&&!preview_add(batch,out,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,"sr"))log_msg("PREVIEW SKIP resolve=%llu stage=sr",resolve);
    if(azvis_fg_probe)g->requested_mask=6u;
    if(azguide_enabled){
        g->requested_mask|=32768u|65536u;
        AzGuideFrame *q=azguide_latest;
        D3D12_RESOURCE_DESC md;motion->lpVtbl->GetDesc(motion,&md);
        if(q&&fresh_mv&&q->resolve==resolve&&q->seq==(uint64_t)mv_seq&&q->recording==recording&&q->list==(uintptr_t)cl&&q->w==md.Width&&q->h==md.Height){
            int a=preview_add(batch,q->stencil,D3D12_RESOURCE_STATE_RENDER_TARGET,"stencil");
            int b=preview_add(batch,q->constants,D3D12_RESOURCE_STATE_RENDER_TARGET,"guidecb");
            log_msg("NR GUIDE_MATCH resolve=%llu recording=%llu mvSeq=%llu stencil=%d constants=%d sameRecording=1 receiverUnverified=1",resolve,recording,q->seq,a,b);
        }else log_msg("NR GUIDE_SKIP resolve=%llu reason=missing_or_different_recording",resolve);
    }
    }
    g->core_batch=batch;
    if(g->direct_pending&&g->direct_output==out){
        hooks_transition(cl,out,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        g->sr_snapshot=out;++azpv_direct_recorded;
        if(azpv_direct_recorded<=8||azpv_direct_recorded%120==0)log_msg("SR DIRECT_OUTPUT resolve=%llu recording=%llu avoidedCopy=1 output=%p",resolve,recording,(void *)out);
    }else g->sr_snapshot=preview_sr_snapshot(cl,out,group);
    preview_gap_note(resolve,sr_epoch,recording,g->sr_snapshot?"snapshot_recorded":"snapshot_failed",0);
    if(capture&&!batch->count)batch->life.state=PV_FAILED;
done: ReleaseSRWLockExclusive(&azpv_lock);
}
/* Identity-only observation of the native preoverlay copy used by HDR.
   The original copy has already been recorded; no GPU state changes.
   A full-region same-recording copy before composite is a candidate,
   not proof that no later write touched the destination. */
static void preview_hdr_copy(ID3D12GraphicsCommandList *cl,const D3D12_TEXTURE_COPY_LOCATION *dst,UINT x,UINT y,UINT z,const D3D12_TEXTURE_COPY_LOCATION *src,const D3D12_BOX *box){
    if(!azpv_enabled||!azrp_ready()||(!azrp_profile.wide&&!azvis_hdr)||!azrp_sr_enabled||!dst||!src||!dst->pResource||!src->pResource)return;
    AcquireSRWLockShared(&azt_lock);unsigned long long resolve=azt_frame;
    ListState *s=state_for(cl);unsigned long long recording=s?s->trace_recording_id:0;
    int active=(azdbg.active&&azdbg.id==1)||(azvis_hdr&&azvis_window_locked());
    ReleaseSRWLockShared(&azt_lock);
    if(!active||!recording)return;
    AcquireSRWLockExclusive(&azpv_lock);
    for(unsigned i=0;i<AZPV_TOTAL;++i){
        AzpvGroup *g=&azpv_groups[i];
        if(!g->resolve||g->resolve!=resolve||g->postfx!=(uintptr_t)src->pResource||g->postfx_seen!=1u)continue;
        if(azvis_owned_session&&(!dlss_owned_sr_active()||g->sr_epoch!=dlss_owned_sr_epoch()))continue;
        /* Only a matching native pre-overlay candidate needs COM identity
           lookup. Preserve the existing azpv -> azt lock order and avoid
           two private-data calls on every unrelated texture copy. */
        uint64_t src_id=0,dst_id=0;
        AcquireSRWLockExclusive(&azt_lock);
        if(resolve==azt_frame){
            AztLifetime *a=azt_life_get(src->pResource),*b=azt_life_get(dst->pResource);
            if(a)src_id=a->identity;if(b)dst_id=b->identity;
            azt_life_drop(a);azt_life_drop(b);
        }
        ReleaseSRWLockExclusive(&azt_lock);
        if(!src_id||!dst_id||src_id!=g->postfx_id)continue;
        if(g->hdr_copy){g->hdr_copy_ambiguous=1;g->hdr_copy_full=0;continue;}
        D3D12_RESOURCE_DESC a,b;src->pResource->lpVtbl->GetDesc(src->pResource,&a);dst->pResource->lpVtbl->GetDesc(dst->pResource,&b);
        int full=!x&&!y&&!z&&dst->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX&&src->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX&&
            !dst->SubresourceIndex&&!src->SubresourceIndex&&(!box||(!box->left&&!box->top&&!box->front&&box->right==a.Width&&box->bottom==a.Height&&box->back==1))&&
            a.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&b.Dimension==a.Dimension&&azrp_match_render(azrp_profile,a.Width,a.Height)&&
            a.Width==b.Width&&a.Height==b.Height&&a.DepthOrArraySize==1&&b.DepthOrArraySize==1&&a.MipLevels==1&&b.MipLevels==1&&
            a.SampleDesc.Count==1&&b.SampleDesc.Count==1&&(a.Format==23||a.Format==24)&&(b.Format==23||b.Format==24);
        g->hdr_copy=(uintptr_t)dst->pResource;g->hdr_copy_id=dst_id;g->hdr_copy_list=(uintptr_t)cl;g->hdr_copy_recording=recording;g->hdr_copy_full=full;
        log_msg("POSTFX HDR_COPY resolve=%llu list=%p recording=%llu src=%p dst=%p srcFmt=%u dstFmt=%u size=%llux%u full=%d box=%d beforeComposite=1 qpc=%lld",resolve,(void *)cl,recording,(void *)src->pResource,(void *)dst->pResource,(unsigned)a.Format,(unsigned)b.Format,(unsigned long long)a.Width,a.Height,full,box!=NULL,azvis_qpc());
    }
    ReleaseSRWLockExclusive(&azpv_lock);
}
/* Before the one-shot begins, observe only identities and dimensions.
   Do not allocate surfaces, record GPU work, or require replay safety
   gates just to start diagnostics. Full PS/VS identity is mandatory.
   The three observed native passes plus fresh SR are a scene readiness
   signal, not proof of gameplay or actual presentation. azt_lock held. */
static void preview_auto_observe_locked(ID3D12GraphicsCommandList *cl,ListState *s,int start_zero){
    (void)cl;
    uint64_t resolve=azt_frame;
    if(!azpv_auto_test||azdbg.id||!resolve||!azrp_profile.ow||
       azpv_ready.last_resolve!=resolve||azpv_ready.streak<3||s->num_rtv!=1||
       s->has_dsv||s->num_vp!=1||s->num_sc!=1||!start_zero)return;
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
    if(!p||!azfg_known_candidate(p)||!azt_pso_root_matches(p,s)||
       p->blend_enabled||p->depth_enabled)return;
    AztRoot *r=azt_bound_root(s,0);
    AztDesc *t=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    ViewEntry liveb;
    const ViewEntry *live=view_find(s->rtv[0].ptr,&liveb)?&liveb:NULL;
    if(!r||!t||!t->res||!live||live->resource!=t->res||
       t->format!=DXGI_FORMAT_R10G10B10A2_UNORM||
       s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||
       s->vp[0].Width!=(float)t->desc.Width||s->vp[0].Height!=(float)t->desc.Height)return;
    uintptr_t input=0;unsigned found=0;
    for(UINT i=0;i<r->count;++i)if(!r->ranges[i].reg&&!r->ranges[i].space&&r->ranges[i].count){
        AztDesc *x=azt_bound_srv(s,&r->ranges[i],0);
        if(x&&x->res){input=(uintptr_t)x->res;++found;}
    }
    if(found!=1||!input||input==(uintptr_t)t->res)return;
    if(azpv_auto_chain.resolve!=resolve){
        memset(&azpv_auto_chain,0,sizeof(azpv_auto_chain));azpv_auto_chain.resolve=resolve;
    }
    DWORD hash=p->hash[0];unsigned bit=hash==0x479be24a?1u:hash==0xa7840ad0?2u:4u;
    if(bit==1&&azpv_auto_chain.stages==0&&input==azdbg_scene_identity&&
       azrp_match_render(azrp_profile,t->desc.Width,t->desc.Height)){
        azpv_auto_chain.postfx=(uintptr_t)t->res;azpv_auto_chain.stages=1;
    }else if(bit==2&&azpv_auto_chain.stages==1&&input==azpv_auto_chain.postfx&&
       azrp_match_render(azrp_profile,t->desc.Width,t->desc.Height)){
        azpv_auto_chain.composite=(uintptr_t)t->res;azpv_auto_chain.stages=3;
    }else if(bit==4&&azpv_auto_chain.stages==3&&input==azpv_auto_chain.composite&&
       (!dlss_sr_play_mode()||hash==(azvis_hdr?0x577d52ef:0xa93721c4))&&
       azrp_match_output(azrp_profile,t->desc.Width,t->desc.Height)){
        azpv_auto_chain.stages=7;
        azdebug_auto_scene_note(&azpv_auto_scene,resolve,GetTickCount64());
        if(azpv_auto_scene.count==1)log_msg("PREVIEW AUTO_SCENE resolve=%llu finalPS=%08lx output=%ux%u freshSR=1 nativeChain=1 qpc=%lld", (unsigned long long)resolve,(unsigned long)hash,azrp_profile.ow,azrp_profile.oh,azvis_qpc());
    }
}
/* Opt-in snapshots of exact observed fullscreen passes only. Require
   matching live RTV metadata and a known RT state in this recording. */
/* A valid full-output Final may be replaced in-place only by the existing
   exact HDR route. For the separate PostFX experiment we additionally write
   the low-resolution native destination via a validated downsample PSO. */
static int preview_before_candidate(ListState *s){
    if((!azpv_replace_final&&!azpv_replace_postfx)||!azvis_hdr||!azvis_hdr_live||!azvis_hud_delta||azvis_marker||!s||
       !s->trace_recording_id||s->num_rtv!=1||s->has_dsv||s->num_vp!=1||s->num_sc!=1)return 0;
    AcquireSRWLockShared(&azt_lock);
    int kind=0;unsigned long long resolve=azt_frame;
    if(azvis_window_locked()&&!azt_incomplete){
        AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
        if(p&&azfg_known_candidate(p)){
            if(azpv_replace_final&&p->hash[0]==0x577d52ef&&s->vp[0].Width==(float)azrp_profile.ow&&s->vp[0].Height==(float)azrp_profile.oh)kind=1;
            if(azpv_replace_postfx&&p->hash[0]==0x479be24a&&s->vp[0].Width==(float)azrp_profile.rw&&s->vp[0].Height==(float)azrp_profile.rh)kind=2;
        }
    }
    ReleaseSRWLockShared(&azt_lock);
    if(!kind)return 0;
    int live=0;AcquireSRWLockShared(&azpv_lock);
    for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i){
        AzpvGroup *g=&azpv_groups[i];
        if(g->resolve==resolve&&g->sr_epoch==dlss_owned_sr_epoch()&&g->visible.enabled&&!g->closed&&!g->direct_pending){live=1;break;}
    }
    ReleaseSRWLockShared(&azpv_lock);return live?kind:0;
}
/* Observe the exact live RTV and the native PSO before copying the prefix.
   The private replay belongs to the already admitted postfx batch, not an
   independently submitted list. No new fence or early group reuse. */
static void preview_native_ui_draw(ID3D12GraphicsCommandList *cl,ListState *s,UINT count,UINT instances,int indexed,UINT first,INT base,UINT first_instance){
    if(!azvis_native_ui||!azpv_enabled||!s)return;
    const AznurPso *pso=aznur_variant(s->pso);
    if(!pso)return; /* not an exact observed UI shader pair */
    unsigned gate=NUR_NO_VARIANT,bad=UINT_MAX;
    AznurDrawEvidence evidence={0};AznurScissor clip={0};
    uint64_t identity=0,resolve=0;
    if(!pso->variant)goto rejected;
    gate=NUR_RECORDING;
    if(!s->direct_recording||!s->ui_pass_known||s->ui_pass_active||!s->trace_recording_id||
       s->trace_predicated||s->trace_queries||s->trace_query_unknown||s->trace_bindings_uncertain||!s->trace_bindings_known)goto rejected;
    gate=NUR_SHAPE;
    if(!count||!instances||s->num_rtv!=1||s->vp_jittered||s->num_vp!=1||s->num_sc!=1||
       azsl_fg_requested_for_blur()!=0||
       (s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST&&s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)||
       s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||s->vp[0].Width!=(float)azrp_profile.rw||s->vp[0].Height!=(float)azrp_profile.rh||
       !aznur_scale_scissor((AznurScissor){s->sc[0].left,s->sc[0].top,s->sc[0].right,s->sc[0].bottom},
                            azrp_profile.rw,azrp_profile.rh,azrp_profile.ow,azrp_profile.oh,&clip))goto rejected;
    gate=NUR_SERIAL;
    if(!s->ui_work_serial||s->ui_work_serial!=aznur_current_serial())goto rejected;
    ID3D12Resource *native=NULL;
    AcquireSRWLockShared(&azt_lock);
    resolve=azt_frame;
    AztPso pso_meta={0};int meta=azt_pso_read(s->pso,&pso_meta);
    int meta_valid=meta==AZT_PSO_LIVE&&!pso_meta.compute&&
        aznur_pair((const uint32_t *)pso_meta.hash,(const uint32_t *)pso_meta.vs_hash)==(int)pso->pair;
    AztDesc *t=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    ViewEntry viewb;
    const ViewEntry *view=view_find(s->rtv[0].ptr,&viewb)?&viewb:NULL;
    AztState *st=azt_state_for_desc(t);
    evidence.root_missing=aznur_root_missing(azvis_window_locked(),azt_incomplete,meta!=AZT_PSO_ABSENT,meta_valid,
        (uintptr_t)s->trace_graphics_rs,(uintptr_t)pso_meta.rs,(uintptr_t)pso->root);
    if(meta_valid&&!azt_pso_root_matches(&pso_meta,s))evidence.root_missing|=AZNUR_ROOT_OBSERVED_MISMATCH;
    if(meta_valid){evidence.pso_stamp=pso_meta.object_stamp;evidence.observed_root=(uintptr_t)pso_meta.rs;}
    if(t){evidence.target=(uintptr_t)t->res;evidence.target_id=t->life?t->life->identity:0;
        evidence.target_width=t->desc.Width;evidence.target_height=t->desc.Height;evidence.rt_format=(unsigned)t->format;}
    if(st){evidence.rt_state=(unsigned)st->state;evidence.rt_state_known=st->known;
        evidence.target_recording=st->recording;evidence.rt_same_recording=st->list==cl&&st->recording==s->trace_recording_id;}
    gate=NUR_ROOT;
    if(!evidence.root_missing){
        gate=NUR_TARGET;
        if(t&&t->res&&view&&view->resource==t->res&&azt_life_live(t->life)&&t->simple&&
           t->format==DXGI_FORMAT_R10G10B10A2_UNORM&&azvis_texture(t->res,azrp_profile.rw,azrp_profile.rh)&&
           st&&st->known&&st->state==D3D12_RESOURCE_STATE_RENDER_TARGET&&st->list==cl&&st->recording==s->trace_recording_id){
            gate=NUR_BINDING;
            if(aznur_bindings(s,pso,t,&bad)){native=t->res;ID3D12Resource_AddRef(native);identity=t->life->identity;}
        }
    }
    ReleaseSRWLockShared(&azt_lock);
    if(!native)goto rejected;
    gate=NUR_GROUP;
    AcquireSRWLockExclusive(&azpv_lock);
    for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i){
        AzpvGroup *g=&azpv_groups[i];AzvisFrame *v=&g->visible;AznurFrame *u=&v->ui;
        if(g->resolve!=resolve||g->closed||g->sr_epoch!=dlss_owned_sr_epoch()||!dlss_owned_sr_active())continue;
        gate=NUR_LINEAGE;
        if(!v->pre_ready||v->composite_ready||!v->lean_candidate||v->list!=cl||v->recording!=s->trace_recording_id||
           g->postfx!=(uintptr_t)native||g->postfx_id!=identity||
           !g->hdr_copy_full||g->hdr_copy_ambiguous||g->hdr_copy_list!=(uintptr_t)cl||
           g->hdr_copy_recording!=s->trace_recording_id)continue;
        int restart=!aznur_contiguous(&u->tail,s->trace_work_seq,s->ui_work_serial);
        if(s->ui_work_serial!=aznur_current_serial()){gate=NUR_SERIAL;u->tail.draws=0;break;}
        if(!aznur_budget(&u->tail,restart)){gate=NUR_BUDGET;u->tail.draws=0;break;}
        if(!aznur_allocate(v,cl)){gate=NUR_ALLOC;u->tail.draws=0;break;}
        aznur_record(u,cl,s,native,pso->variant,count,instances,indexed,first,base,first_instance,restart,&clip);
        aznur_note(&u->tail,s->trace_work_seq,s->ui_work_serial,restart);
        gate=NUR_RECORDED;
        if(s->ui_work_serial!=aznur_current_serial()){u->tail.draws=0;gate=NUR_SERIAL;}
        break;
    }
    ReleaseSRWLockExclusive(&azpv_lock);
    ID3D12Resource_Release(native);
rejected:
    aznur_gate(gate,s,pso,resolve,bad,&evidence);
}
static void preview_after_draw(ID3D12GraphicsCommandList *cl,ListState *s,int start_zero,int native_pending) {
    if(!azpv_enabled||!azrp_ready()||!azpv_postfx||!s){if(native_pending)real_DrawInstanced(cl,3,1,0,0);return;}
    ID3D12Resource *target=NULL,*input=NULL,*fg_observed_target=NULL;
    AzHdrContract hdr={0};
    uintptr_t identity=0;DWORD hash=0;unsigned long long resolve=0,generation=0,input_id=0,target_id=0;
    unsigned missing=0,found=0;int known=0,recording_match=0,state_value=-1,observe_fg_final=0,small_aux=0;
    uint64_t copy_root_id=0;uintptr_t copy_root=0;int target_in_lineage=0;
    int bokeh_ok=0;uintptr_t bokeh_source=0,bokeh_copy=0;uint64_t bokeh_source_id=0;
    unsigned copy_flags=0,copy_slots=0;
    UINT nr=s->num_rtv,nv=s->num_vp,ns=s->num_sc;
    /* Failure bits are diagnostic; no weaker resource-state inference. */
    AcquireSRWLockExclusive(&azt_lock);
    if(azpv_auto_test&&!azdbg.id){
        preview_auto_observe_locked(cl,s,start_zero);
        if(!azvis_window_locked()){
            ReleaseSRWLockExclusive(&azt_lock);
            if(native_pending)real_DrawInstanced(cl,3,1,0,0);
            return;
        }
    }
    if((azdbg.active&&azdbg.id==1&&azdbg.observed<=AZPV_GROUPS)||azvis_window_locked()){
        AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
        if(p&&azfg_known_candidate(p)){
            hash=p->hash[0];resolve=azt_frame;generation=azt_generation;
            observe_fg_final=azdbg.id==1&&hash==(azvis_hdr?0x577d52ef:0xa93721c4)&&
                azsl_d61_final_write&&azsl_observe_final&&azsl_live_available()&&azsl_fg_work_requested();
            AztRoot *r=azt_bound_root(s,0);
            AztDesc *t=nr==1?azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0):NULL;
            ViewEntry liveb;
            const ViewEntry *live=(nr==1&&view_find(s->rtv[0].ptr,&liveb))?&liveb:NULL;
            AztState *st=azt_state_for_desc(t);
            if(azt_incomplete)missing|=1u;
            if(!start_zero||nr!=1||s->has_dsv||nv!=1||ns!=1||s->trace_predicated||s->trace_queries||s->trace_query_unknown||
               s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST)missing|=2u;
            if(!r||!azt_pso_root_matches(p,s)||p->blend_enabled||p->depth_enabled||
               p->color_write_mask!=D3D12_COLOR_WRITE_ENABLE_ALL)missing|=4u;
            if(!t||!t->res||!live||live->resource!=t->res||!t->simple||
               t->format!=DXGI_FORMAT_R10G10B10A2_UNORM)missing|=8u;
            if(t&&t->res&&live&&live->resource==t->res&&t->format==DXGI_FORMAT_R10G10B10A2_UNORM){
                identity=(uintptr_t)t->res;target_id=t->life?t->life->identity:0;
                target_in_lineage=azc_member(&azc_scene,identity);
                // Independent observation only. Retain the validated live resource
                // until the post-draw marker, even when replay/input gates fail.
                if(observe_fg_final){
                    fg_observed_target=t->res;ID3D12Resource_AddRef(fg_observed_target);
                }
            }
            small_aux=azvis_owned_session&&!azt_incomplete&&hash==(azvis_hdr?0x577d52ef:0xa93721c4)&&
                identity&&t&&t->simple&&t->life&&azt_life_live(t->life)&&
                t->desc.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&t->desc.DepthOrArraySize==1&&
                t->desc.MipLevels==1&&t->desc.SampleDesc.Count==1&&!t->desc.SampleDesc.Quality&&
                azfh2_small_final(t->desc.Width,t->desc.Height,azrp_profile.rw,azrp_profile.rh,azrp_profile.ow,azrp_profile.oh);
            known=st&&st->known;
            if(st)state_value=(int)st->state;
            recording_match=st&&st->list==cl&&s->trace_recording_id&&st->recording==s->trace_recording_id;
            if(!known||state_value!=(int)D3D12_RESOURCE_STATE_RENDER_TARGET||!recording_match)missing|=16u;
            if(!t||nv!=1||ns!=1||s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||
               s->vp[0].Width!=(float)t->desc.Width||s->vp[0].Height!=(float)t->desc.Height||
               s->sc[0].left!=0||s->sc[0].top!=0||s->sc[0].right<(LONG)t->desc.Width||s->sc[0].bottom<(LONG)t->desc.Height)missing|=32u;
            if(r&&azt_pso_root_matches(p,s))for(UINT i=0;i<r->count;++i)
                if(r->ranges[i].reg==0&&r->ranges[i].space==0&&r->ranges[i].count){
                    AztDesc *a=azt_bound_srv(s,&r->ranges[i],0);
                    if(a&&a->res){input=a->res;input_id=a->life?a->life->identity:0;++found;
                        if(hash==0x479be24a&&azc_input_locked(cl,s,a,resolve)){
                            copy_root=azc_scene.root.address;copy_root_id=azc_scene.root.identity;
                        }
                    }
                }
            if(hash==0x479be24a&&azvis_owned_cutscene_sr&&input&&input_id&&azbk_same(&azbk,(uintptr_t)cl,s->trace_recording_id)&&
               azbk.resolve==resolve&&(uintptr_t)input==azbk.target&&input_id==azbk.target_id){
                /* Both native inputs of the delta must be readable now, in
                   this recording, with the exact lifetimes recorded. */
                const D3D12_RESOURCE_STATES writes=D3D12_RESOURCE_STATE_RENDER_TARGET|D3D12_RESOURCE_STATE_UNORDERED_ACCESS|
                    D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_RESOLVE_DEST|D3D12_RESOURCE_STATE_DEPTH_WRITE|D3D12_RESOURCE_STATE_STREAM_OUT;
                AztState *ts=azt_state(input,0);
                int t_ok=ts&&ts->known&&ts->list==cl&&ts->recording==s->trace_recording_id&&azt_life_live(ts->life)&&ts->life->identity==azbk.target_id&&
                    (ts->state&D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)&&!(ts->state&writes);
                int s_ok=azbk.copy!=0; /* source copied at the extraction draw */
                bokeh_ok=t_ok&&s_ok&&!azt_incomplete;
                if(bokeh_ok){bokeh_source=azbk.source;bokeh_source_id=azbk.source_id;bokeh_copy=azbk.copy;}
                else{LONG row=InterlockedIncrement(&azbk_state_reject_rows);
                    if(row<=16||row%600==0)log_msg("SR BOKEH_ALIAS_REJECT row=%ld resolve=%llu recording=%llu reason=state targetOk=%d sourceOk=%d targetState=0x%x sourceState=0x%x targetRec=%llu sourceRec=%llu sprites=%u",
                        (long)row,resolve,s->trace_recording_id,t_ok,s_ok,ts?(unsigned)ts->state:0u,0u,
                        ts?(unsigned long long)ts->recording:0ULL,0ULL,azbk.sprites);}
            }else if(hash==0x479be24a&&azvis_owned_cutscene_sr&&input&&azbk.list==(uintptr_t)cl&&(uintptr_t)input==azbk.target){
                static volatile LONG skip_rows;LONG row=InterlockedIncrement(&skip_rows);
                if(row<=16||row%600==0)log_msg("SR BOKEH_ALIAS_SKIP row=%ld resolve=%llu recording=%llu valid=%u reason=%s lineageResolve=%llu lineageRecording=%llu inputId=%llu targetId=%llu",
                    (long)row,resolve,s->trace_recording_id,azbk.valid,azbk.reason?azbk.reason:"none",(unsigned long long)azbk.resolve,
                    (unsigned long long)azbk.recording,input_id,(unsigned long long)azbk.target_id);
            }
            if(hash==0x479be24a&&azc_scene_enabled){
                copy_flags=(azc_scene.active?1u:0u)|(azc_scene.poisoned?2u:0u)|
                    (azt_pending.unmodified?4u:0u)|(azc_scene.list==(uintptr_t)cl&&azc_scene.recording==s->trace_recording_id?8u:0u)|
                    (azc_member(&azc_scene,(uintptr_t)input)?16u:0u)|(copy_root_id?32u:0u);
                for(unsigned j=0;j<AZC_SCENE_SLOTS;++j)if(azc_scene.aliases[j].valid)++copy_slots;
            }
            if(found!=1)missing|=64u;
            if(azp_native_sr()&&!missing&&!small_aux&&hash==(azvis_hdr?0x577d52ef:0xa93721c4)){
                azno_final(s,resolve,identity,target_id,hash,t->desc.Width,t->desc.Height,(UINT)t->format);
                int native_target=azn_note_direct(identity,target_id,resolve);
                static volatile LONG native_rows;
                if(InterlockedIncrement(&native_rows)<=32)
                    log_msg("SR NATIVE_FINAL_TARGET resolve=%llu target=%p lifetime=%llu size=%llux%u outputReady=%d matched=%d displayVerified=0",resolve,(void *)identity,target_id,(unsigned long long)t->desc.Width,t->desc.Height,azn_output_ready(),native_target);
                if(!native_target)missing|=128u;
            }
            if(!missing){target=t->res;ID3D12Resource_AddRef(target);}
            if(!small_aux&&hash==0x577d52ef&&(azrp_profile.wide||azvis_hdr)&&azrp_sr_enabled)hdr=azhdr_inspect(cl,s,resolve,identity);
        }
    }
    ReleaseSRWLockExclusive(&azt_lock);
    if(!hash){if(native_pending)real_DrawInstanced(cl,3,1,0,0);return;}
    if(small_aux){
        if(native_pending)real_DrawInstanced(cl,3,1,0,0);
        /* Proven small offscreen target cannot consume the full scene Final.
           Actual game draw/native write tracing already ran. */
        static volatile LONG small_rows;
        if(InterlockedIncrement(&small_rows)<=32)log_msg("SR AUX_FINAL_SKIP resolve=%llu target=%p identity=%llu recording=%llu missing=0x%x qpc=%lld",resolve,(void *)identity,target_id,s->trace_recording_id,missing,azvis_qpc());
        if(fg_observed_target)ID3D12Resource_Release(fg_observed_target);
        if(target)ID3D12Resource_Release(target);
        return;
    }
    int routed=0,matched_group=0,native_replaced=0;
    AcquireSRWLockExclusive(&azpv_lock);
    for(unsigned i=0;i<AZPV_TOTAL;++i){
        AzpvGroup *g=&azpv_groups[i];int fg_capture=i<AZPV_GROUPS&&azvis_fg_probe&&!azpv_done;int capture=i<AZPV_GROUPS&&!azpv_temporal_probe&&!azvis_fg_probe;
        if(!g->resolve||g->resolve!=resolve||(capture&&azpv_done)||(native_pending&&i<AZPV_GROUPS))continue;
        if(azvis_owned_session&&(!dlss_owned_sr_active()||g->sr_epoch!=dlss_owned_sr_epoch()))continue;
        ++matched_group;
        unsigned bit=hash==0x479be24a?1u:hash==0xa7840ad0?2u:4u;
        const char *name=bit==1?"preoverlay":bit==2?"composite":"final";
        uintptr_t expected=bit==1?(uintptr_t)g->scene:bit==2?g->postfx:g->composite;
        uint64_t expected_id=bit==1?g->scene_id:bit==2?g->postfx_id:g->composite_id;
        int copy_alias=bit==1&&copy_root==expected&&copy_root_id&&copy_root_id==expected_id&&!target_in_lineage&&
            g->core_batch&&g->core_batch->list==cl&&g->core_batch->recording==s->trace_recording_id;
        int bokeh_alias=bit==1&&bokeh_ok&&!copy_alias&&!target_in_lineage&&(uintptr_t)input!=expected&&
            bokeh_source==expected&&bokeh_source_id==expected_id;
        int chain=identity&&target_id&&expected&&expected_id&&found==1&&input_id&&
            (((uintptr_t)input==expected&&input_id==expected_id)||copy_alias||bokeh_alias);
        if(bokeh_alias){LONG row=InterlockedIncrement(&azbk_accept_rows);
            if(row<=8||row%300==0)log_msg("SR BOKEH_ALIAS_ACCEPT row=%ld resolve=%llu recording=%llu input=%p inputId=%llu scene=%p sceneId=%llu chain=%d qpc=%lld",
                (long)row,resolve,s->trace_recording_id,(void *)input,input_id,(void *)expected,(unsigned long long)expected_id,chain,azvis_qpc());}
        int final_mode=bit!=4||!g->visible.enabled||hash==(azvis_hdr?0x577d52ef:0xa93721c4);
        int disjoint=identity&&target_id&&!target_in_lineage&&identity!=(uintptr_t)g->scene&&identity!=g->postfx&&
            identity!=g->composite&&identity!=g->hdr_copy&&identity!=(uintptr_t)g->sr_snapshot;
        unsigned seen_before=g->postfx_seen;
        int decision=azpv_claim_postfx(&g->postfx_seen,bit,chain,final_mode,disjoint);
        int claimed=decision==1;
        if(azc_scene_enabled&&azvis_owned_cutscene_sr&&hash==0x479be24a&&g&&expected&&input&&
           (uintptr_t)input!=expected&&!copy_alias&&!bokeh_alias)
            azc_postfx_watch_input(input,input_id,resolve);
        if(claimed&&copy_alias){static unsigned copy_rows;if(copy_rows<32u){++copy_rows;log_msg("SR SCENE_COPY_ACCEPT resolve=%llu recording=%llu sceneId=%llu inputId=%llu recordedOnly=1",resolve,s->trace_recording_id,(unsigned long long)expected_id,input_id);}}
        if(bit==1){
            ++g->loss_candidates;
            if(!claimed)++g->loss_rejects;
            /* Preserve the accepted candidate or first rejection, not a later unrelated draw. */
            if(claimed||g->loss_candidates==1){
                g->loss_decision=decision;g->loss_seen_before=seen_before;g->loss_seen_after=g->postfx_seen;
                g->loss_missing=missing;g->loss_generation=generation;g->loss_recording=s->trace_recording_id;
                g->loss_input_id=input_id;g->loss_target_id=target_id;g->loss_input=(uintptr_t)input;
                g->loss_target=identity;g->loss_expected=expected;g->loss_copy_flags=copy_flags;g->loss_copy_slots=copy_slots;
            }
        }
        if(azsl_transition_trace&&g->postfx_candidate_rows<16u){
            ++g->postfx_candidate_rows;
            const char *reason=decision<0?(identity?"chain_write_hazard":"target_identity_unknown"):
                (seen_before&bit)?"already_claimed":!chain?"unrelated_input":!final_mode?"final_mode":"claimed";
            log_msg("PREVIEW POSTFX_CANDIDATE resolve=%llu stage=%s candidate=%u claimed=%d reason=%s invalidated=%d disjoint=%d seenBefore=%u seenAfter=%u expected=%p input=%p target=%p chain=%d missing=0x%02x list=%p recording=%llu ps=%08lx qpc=%lld",
                resolve,name,g->postfx_candidate_rows,claimed,reason,decision<0,disjoint,seen_before,g->postfx_seen,(void *)expected,(void *)input,(void *)identity,chain,missing,(void *)cl,s->trace_recording_id,(unsigned long)hash,azvis_qpc());
            if(g->postfx_candidate_rows==16u)
                log_msg("PREVIEW POSTFX_CANDIDATE_LIMIT resolve=%llu limit=16 functionalSelectionContinues=1 qpc=%lld",resolve,azvis_qpc());
        }
        if(!claimed)continue;
        if(capture)g->requested_mask|=bit<<4;
        /* Identity correlation must not depend on the upstream readback
           succeeding. This does not establish a resource lifetime or state. */
        if(chain&&!(missing&(1u|4u|8u|64u))){
            if(bit==1){g->postfx=identity;g->postfx_id=target_id;if(capture)visible_note_hud(identity,resolve);}
            if(bit==2){g->composite=identity;g->composite_id=target_id;}
        }
        log_msg("PREVIEW POSTFX_GATE resolve=%llu stage=%s missing=0x%02x chain=%d rtv=%u vp=%u sc=%u topology=%u state=%d known=%d recording=%d t0matches=%u startZero=%d qpc=%lld",
            resolve,name,missing,chain,nr,nv,ns,(unsigned)s->trace_topology,state_value,known,recording_match,found,start_zero,azvis_qpc());
        if(capture&&chain&&!missing&&target){
            AzpvBatch *batch=preview_batch(i,cl,s->trace_recording_id);
            if(!batch||!preview_add(batch,target,D3D12_RESOURCE_STATE_RENDER_TARGET,name))
                log_msg("PREVIEW SKIP resolve=%llu stage=%s reason=readback_batch_or_allocation",resolve,name);
        }else if(capture)log_msg("PREVIEW SKIP resolve=%llu stage=%s reason=%s",resolve,name,missing?"gate":"identity_chain");
        /* Native replay never touches the original RTV, so an unknown
           original target transition (bit 0x10) is not used as a barrier
           guess. All other original-draw/identity gates still apply. */
        if(bit==1&&azrp_enabled){
            if(capture&&!azguide_enabled)g->requested_mask|=128u;
            if(capture&&!azguide_enabled&&chain&&!(missing&~16u)&&s->trace_recording_id){
                AzpvBatch *batch=preview_batch(i,cl,s->trace_recording_id);
                ID3D12Resource *image=batch?postfx_replay_draw(cl,s,resolve,NULL,NULL,NULL):NULL;
                if(!image||!preview_add(batch,image,D3D12_RESOURCE_STATE_RENDER_TARGET,"replay"))
                    log_msg("POSTFX REPLAY SKIP resolve=%llu reason=record_or_readback",resolve);
            }else if(capture&&!azguide_enabled)log_msg("POSTFX REPLAY SKIP resolve=%llu reason=original_draw_gate missing=0x%02x chain=%d",resolve,missing,chain);
            if(azrp_sr_enabled){
                if(capture)g->requested_mask|=256u;
                int draw_ready=chain&&!(missing&~16u)&&s->trace_recording_id;
                int deferred=0;
                int producer_ready=preview_sr_ready(g,cl,s->trace_recording_id,draw_ready,&deferred);
                AzpvBatch *batch=draw_ready&&producer_ready?preview_batch(i,cl,s->trace_recording_id):NULL;
                AzrpBindings bindings;
                /* Independent preflight runs even when the producer or
                   draw gate prevents any replay work. */
                g->loss_draw=draw_ready;g->loss_producer=producer_ready;g->loss_batch=batch!=NULL;
                ID3D12Resource *t0_image=g->sr_snapshot;
                if(bokeh_alias){
                    /* Fail closed: without a recorded delta there is no SR t0. */
                    t0_image=NULL;
                    AzrpBindings delta;
                    if(draw_ready&&producer_ready&&batch&&
                       azrp_prepare_bindings(s,input,input_id,0,g->sr_snapshot,&delta,resolve,producer_ready,1,0,&azbk_cache[i].srv,0)){
                        t0_image=azbk_delta_draw(cl,s,resolve,&delta,input,(ID3D12Resource *)bokeh_copy,&g->bokeh,&azbk_cache[i]);
                        if(!t0_image)ID3D12DescriptorHeap_Release(delta.heap);
                    }
                    if(!t0_image&&draw_ready&&producer_ready&&batch){LONG row=InterlockedIncrement(&azbk_fail_rows);
                        if(row<=16||row%600==0)log_msg("SR BOKEH_DELTA_SKIP row=%ld resolve=%llu reason=bindings_or_draw",(long)row,resolve);}
                }
                g->loss_bindings=(bokeh_alias&&!t0_image)?0:
                    azrp_prepare_bindings(s,(copy_alias||bokeh_alias)?input:g->scene,(copy_alias||bokeh_alias)?input_id:g->scene_id,copy_alias?g->scene_id:0,t0_image,&bindings,resolve,producer_ready,draw_ready&&batch!=NULL,capture,g->visible.reuse?&g->visible.reuse->sr.srv:NULL,native_pending==2&&chain&&!missing&&target&&g->visible.enabled);
                if(g->loss_bindings){
                    int timed=preview_timing_begin(batch,1);
                    ID3D12Resource *image=postfx_replay_draw(cl,s,resolve,&bindings,g->visible.enabled?&g->visible.sr_surface:NULL,g->visible.reuse?&g->visible.reuse->sr:NULL);
                    g->loss_replay=image!=NULL;
                    if(!image){ID3D12DescriptorHeap_Release(bindings.heap);log_msg("POSTFX SR_REPLAY SKIP resolve=%llu reason=draw path=%u",resolve,bindings.path);}
                    else{
                        if(deferred){
                            batch->producer_dependency=g->core_batch->fence;
                            batch->dependency_value=g->core_batch->fence_value;
                            batch->dependency_kind=deferred;
                            batch->dependency_queue=deferred==2?g->core_batch->queue_ref:NULL;
                            batch->dependency_recording=g->core_batch->recording;
                            ID3D12Fence_AddRef(batch->producer_dependency);
                            log_msg("POSTFX SR_DEPENDENCY resolve=%llu producer=%llu consumer=%llu fence=%p value=%llu submittedProducer=1",resolve,g->core_batch->recording,batch->recording,(void *)batch->producer_dependency,(unsigned long long)batch->dependency_value);
                        }
                        if(native_pending==2&&chain&&!missing&&target&&g->visible.enabled&&
                           postfx_downsample_draw(cl,s,&bindings,image)){
                            native_replaced=1;
                            static volatile LONG n;LONG row=InterlockedIncrement(&n);
                            if(row<=8||row%120==0)log_msg("SR NATIVE_POSTFX_REPLACED resolve=%llu nativeDerivedFromSR=1 qpc=%lld",resolve,azvis_qpc());
                        }
                        if(capture&&!preview_add(batch,image,D3D12_RESOURCE_STATE_RENDER_TARGET,"srpostfx"))
                            log_msg("POSTFX SR_REPLAY SKIP resolve=%llu reason=readback path=%u",resolve,bindings.path);
                        if(g->visible.enabled){if(chain&&!missing&&target)visible_begin(&g->visible,cl,s,target,resolve,i>=AZPV_GROUPS);else log_msg("VISIBLE SKIP resolve=%llu stage=srpostfx reason=original_state",resolve);}
                    }
                    preview_timing_end(batch,1,timed,image!=NULL);
                }
            }
        }
        if(g->visible.enabled&&bit==2&&chain&&!missing&&target){
            visible_composite(&g->visible,cl,s,target,resolve);
            /* Independent of successful SR preparation, observe the
               native tail so an earlier gate cannot hide the next gap. */
            s->trace_watch_resolve=resolve;s->trace_watch_count=0;s->trace_watch_active=1;
            azvis_tail_begin(&s->trace_tail,s->trace_work_seq,(uintptr_t)target);
            memset(&s->trace_ui_hdr_tail,0,sizeof(s->trace_ui_hdr_tail));
            if(azvis_native_ui&&azvis_hdr&&g->visible.ui.sealed)
                aznht_begin(&s->trace_ui_hdr_tail,s->trace_work_seq,s->ui_work_serial,s->trace_recording_id,(uintptr_t)target,target_id);
            if(!azsl_owned_play_compact)
                log_msg("VISIBLE WORK_WATCH resolve=%llu list=%p recording=%llu work=%llu composite=%p privateComposite=%d",resolve,(void *)cl,s->trace_recording_id,s->trace_work_seq,(void *)target,g->visible.composite_ready);
        }
        int copy_match=g->hdr_copy_full&&!g->hdr_copy_ambiguous&&hdr.scene&&hdr.scene_id&&g->hdr_copy_id==hdr.scene_id&&g->hdr_copy==hdr.scene&&g->hdr_copy_list==(uintptr_t)cl&&g->hdr_copy_recording==s->trace_recording_id;
        if(capture&&hash==0x577d52ef&&(azrp_profile.wide||azvis_hdr)&&azrp_sr_enabled){
            g->requested_mask|=2048u;
            log_msg("POSTFX HDR_FINAL_GATE resolve=%llu t0Chain=%d t2CopyMatch=%d inputBindings=%d t2ReadState=%d outputColorSpace=unknown nativeDrawPreserved=1 routeDecision=separate",resolve,chain,copy_match,hdr.inputs_ok,hdr.scene_readable);
            if(chain&&!missing&&copy_match&&hdr.scene_ref){
                AzpvBatch *batch=preview_batch(i,cl,s->trace_recording_id);
                if(!batch||!preview_add(batch,hdr.scene_ref,hdr.scene_state,"hdrscene"))log_msg("POSTFX HDR_SKIP resolve=%llu reason=t2_readback_allocation",resolve);
            }else log_msg("POSTFX HDR_SKIP resolve=%llu reason=t2_state_or_copy_unproven",resolve);
        }
        if(bit==4)g->closed=1;
        if(g->visible.enabled&&bit==4){
            if(capture)g->requested_mask|=1536u;
            if(hash==0x577d52ef&&azvis_hdr&&chain&&!missing&&target&&azn_target_ok((uintptr_t)target,target_id)){
                AzpvBatch *batch=preview_batch(i,cl,s->trace_recording_id);
                ID3D12DescriptorHeap **live_heap=i<AZPV_GROUPS||!azpv_hdr_heap_pool?NULL:&azpv_hdr_heaps[i-AZPV_GROUPS];
                int timed=preview_timing_begin(batch,2);
                int result=batch?visible_hdr_finalize(&g->visible,cl,s,&hdr,target,target_id,resolve,copy_match,capture||fg_capture,live_heap):0;
                preview_timing_end(batch,2,timed,result==1);
                if(result==1)routed=1;
                if(result==1&&fg_capture){
                    g->requested_mask|=1024u|131072u;
                    int a=preview_add(batch,target,D3D12_RESOURCE_STATE_RENDER_TARGET,"visiblefinal");
                    int b=g->visible.fg_hudless&&preview_add(batch,g->visible.fg_hudless,D3D12_RESOURCE_STATE_RENDER_TARGET,"fghudless");
                    log_msg("FG INPUT_FINAL resolve=%llu final=%d hudless=%d hdr=1 actualPresent=0",resolve,a,b);
                }
                if(result&&capture){
                    g->requested_mask|=16384u;
                    if(!preview_add(batch,g->visible.hdr_scene,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,"hdrsrscene"))
                        log_msg("VISIBLE HDR_SKIP resolve=%llu reason=scene_readback",resolve);
                    if(result==2)g->requested_mask|=12288u;
                    if(!preview_add(batch,g->visible.merged,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,result==1?"visiblehud":"hudprobe"))
                        log_msg("VISIBLE HDR_SKIP resolve=%llu reason=composite_readback",resolve);
                    if(!preview_add(batch,result==1?target:g->visible.probe_final,D3D12_RESOURCE_STATE_RENDER_TARGET,result==1?"visiblefinal":"finalprobe"))
                        log_msg("VISIBLE HDR_SKIP resolve=%llu reason=final_readback",resolve);
                }
            }else if(hash==0x577d52ef)log_msg("VISIBLE SKIP resolve=%llu stage=final reason=hdr_mode_or_draw_gate missing=0x%x chain=%d",resolve,missing,chain);
            else if(hash==0xa93721c4&&!azvis_hdr&&chain&&!missing&&target&&azn_target_ok((uintptr_t)target,target_id)&&g->visible.pre_ready&&g->visible.composite_ready&&
               g->visible.list==cl&&g->visible.recording==s->trace_recording_id){
                AzpvBatch *batch=preview_batch(i,cl,s->trace_recording_id);
                int timed=preview_timing_begin(batch,2);
                int result=batch?visible_finalize(&g->visible,cl,s,input,target,resolve,capture||fg_capture):0;
                preview_timing_end(batch,2,timed,result==1);
                if(result==1){
                    routed=1;
                    if(fg_capture){
                        g->requested_mask|=1024u|131072u;
                        int a=preview_add(batch,target,D3D12_RESOURCE_STATE_RENDER_TARGET,"visiblefinal");
                        int b=g->visible.fg_hudless&&preview_add(batch,g->visible.fg_hudless,D3D12_RESOURCE_STATE_RENDER_TARGET,"fghudless");
                        log_msg("FG INPUT_FINAL resolve=%llu final=%d hudless=%d hdr=0 actualPresent=0",resolve,a,b);
                    }
                    if(capture){
                        if(!preview_add(batch,g->visible.merged,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,"visiblehud"))log_msg("VISIBLE SKIP resolve=%llu stage=visiblehud reason=readback",resolve);
                        if(!preview_add(batch,target,D3D12_RESOURCE_STATE_RENDER_TARGET,"visiblefinal"))log_msg("VISIBLE SKIP resolve=%llu stage=visiblefinal reason=readback",resolve);
                    }
                }else if(result==2&&capture){
                    g->requested_mask|=12288u;
                    if(!preview_add(batch,g->visible.merged,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,"hudprobe"))log_msg("VISIBLE SKIP resolve=%llu stage=hudprobe reason=readback",resolve);
                    if(!preview_add(batch,g->visible.probe_final,D3D12_RESOURCE_STATE_RENDER_TARGET,"finalprobe"))log_msg("VISIBLE SKIP resolve=%llu stage=finalprobe reason=readback",resolve);
                }
            }else log_msg("VISIBLE SKIP resolve=%llu stage=final reason=chain_gate missing=0x%x chain=%d",resolve,missing,chain);
        }
    }
    if(dlss_sr_play_mode()&&routed)++azpv_play_recorded;
    /* Final is an observation boundary even when candidate claim failed.
       Bypass sampled PREVIEW/POSTFX/VISIBLE rows only for bounded loss evidence. */
    if((dlss_sr_play_mode()||azvis_owned_session)&&dlss_owned_sr_active()&&hash==(azvis_hdr?0x577d52ef:0xa93721c4)){
        if(azvis_owned_session){++azpv_final_candidates;if(routed)++azpv_final_routed;}
        static unsigned loss_rows;static int in_gap;static uint64_t gap_resolve;static unsigned long gap_epoch;
        unsigned long epoch=dlss_owned_sr_epoch();
        if(gap_epoch!=epoch){gap_epoch=epoch;in_gap=0;gap_resolve=0;}
        if(!routed&&!in_gap)gap_resolve=resolve;
        if(!routed&&!in_gap&&loss_rows<32u){
            ++loss_rows;
            preview_gap_report(resolve,epoch,s->trace_recording_id);
            int logged=0;
            for(unsigned i=0;i<AZPV_TOTAL;++i){
                AzpvGroup *g=&azpv_groups[i];if(!g->resolve||g->resolve!=resolve||g->sr_epoch!=dlss_owned_sr_epoch())continue;
                AzpvBatch *b=g->core_batch;
                const char *reason=!g->loss_candidates?"no_recognized_preoverlay":g->loss_decision!=1?"candidate_claim":!g->loss_draw?"draw_gate":!g->loss_producer?"producer":!g->loss_batch?"batch":!g->loss_bindings?"bindings":!g->loss_replay?"replay":!g->visible.pre_ready?"visible_begin":!g->visible.composite_ready?"composite":"final";
                log_msg("SR LIVE_LOSS resolve=%llu reason=%s traceGeneration=%llu preGeneration=%llu finalRecording=%llu preRecording=%llu producerRecording=%llu producerState=%d producerCurrent=%d scene=%p snapshot=%p preInput=%p preInputId=%llu preTarget=%p preTargetId=%llu expected=%p finalTarget=%p finalTargetId=%llu list=%p candidates=%u rejected=%u decision=%d seenBefore=%u seenAfter=%u seenNow=%u preMissing=0x%x finalMissing=0x%x draw=%d producer=%d batch=%d bindings=%d replay=%d pre=%d composite=%d qpc=%lld",resolve,reason,generation,g->loss_generation,s->trace_recording_id,g->loss_recording,b?b->recording:0,b?b->life.state:0,b?b->life.current:0,(void *)g->scene,(void *)g->sr_snapshot,(void *)g->loss_input,g->loss_input_id,(void *)g->loss_target,g->loss_target_id,(void *)g->loss_expected,(void *)identity,target_id,(void *)cl,g->loss_candidates,g->loss_rejects,g->loss_decision,g->loss_seen_before,g->loss_seen_after,g->postfx_seen,g->loss_missing,missing,g->loss_draw,g->loss_producer,g->loss_batch,g->loss_bindings,g->loss_replay,g->visible.pre_ready,g->visible.composite_ready,azvis_qpc());
                if(azc_scene_enabled)log_msg("SR SCENE_COPY_GAP resolve=%llu flags=0x%x validSlots=%u expected=%p observed=%p observedId=%llu diagnosticOnly=1",
                    resolve,g->loss_copy_flags,g->loss_copy_slots,(void *)g->loss_expected,(void *)g->loss_input,g->loss_input_id);
                logged=1;
            }
            if(!logged)log_msg("SR LIVE_LOSS resolve=%llu reason=no_group traceGeneration=%llu recording=%llu target=%p targetId=%llu list=%p matchedGroups=%d finalMissing=0x%x qpc=%lld",resolve,generation,s->trace_recording_id,(void *)identity,target_id,(void *)cl,matched_group,missing,azvis_qpc());
        }
        if(routed&&in_gap){
            for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i){
                AzpvGroup *g=&azpv_groups[i];
                if(g->resolve==resolve&&g->sr_epoch==epoch&&g->visible.routed&&
                   g->visible.target_id==identity&&g->visible.recording==s->trace_recording_id){
                    g->recovery_from=gap_resolve;g->recovery_target_lifetime=target_id;
                }
            }
            if(loss_rows<32u){++loss_rows;log_msg("SR LIVE_RECOVERY resolve=%llu traceGeneration=%llu recording=%llu target=%p targetId=%llu qpc=%lld recordedOnly=1 gapResolve=%llu",resolve,generation,s->trace_recording_id,(void *)identity,target_id,azvis_qpc(),(unsigned long long)gap_resolve);}
        }
        in_gap=!routed;
    }
    ReleaseSRWLockExclusive(&azpv_lock);
    if(native_pending){
        int replaced=native_pending==1?routed:native_replaced;
        if(!replaced)real_DrawInstanced(cl,3,1,0,0);
        else if(native_pending==1){
            static volatile LONG n;LONG row=InterlockedIncrement(&n);
            if(row<=8||row%120==0)log_msg("SR NATIVE_FINAL_REPLACED resolve=%llu avoidedFullscreenDraw=1 qpc=%lld",resolve,azvis_qpc());
        }
    }
    if(hash==0xa93721c4||hash==0x577d52ef)
        visible_note_final(identity,(uintptr_t)input,cl,s->trace_recording_id,resolve,hash,routed,missing);
    // A marker also exists when no FG packet/HUDless texture was allocated.
    // Null target is an explicit observation gap, not an inferred identity.
    if(observe_fg_final){
        int trace=azsl_d61_active_trace();
        if(trace)log_msg("STREAMLINE D61_FINAL_CALL phase=enter resolve=%llu recording=%llu tid=%lu qpc=%lld",resolve,s->trace_recording_id,(unsigned long)GetCurrentThreadId(),azvis_qpc());
        AzftEntry *sdk=azft_begin(AZFT_SDK_FINAL_OBSERVE,fg_observed_target,cl,NULL,0,s->trace_recording_id,resolve,0);
        azsl_observe_final(cl,fg_observed_target,resolve,s->trace_recording_id,routed,missing);
        azft_end(sdk,S_OK);
        if(trace)log_msg("STREAMLINE D61_FINAL_CALL phase=return resolve=%llu recording=%llu tid=%lu qpc=%lld",resolve,s->trace_recording_id,(unsigned long)GetCurrentThreadId(),azvis_qpc());
    }
    if(fg_observed_target)ID3D12Resource_Release(fg_observed_target);
    if(target)ID3D12Resource_Release(target);
    if(hdr.scene_ref)ID3D12Resource_Release(hdr.scene_ref);
    if(hdr.image_ref)ID3D12Resource_Release(hdr.image_ref);
}
/* Close is tracked only for the experimental owned queue-order path.
   A successful Reset never transfers a Close observation to another recording. */
static void preview_close(ID3D12GraphicsCommandList *cl,uint64_t recording,HRESULT hr){
    if(!azpv_queue_order||!azpv_enabled||!recording)return;
    AcquireSRWLockExclusive(&azpv_lock);
    for(unsigned i=0;i<azpv_batch_count;++i){
        AzpvBatch *b=&azpv_batches[i];
        if(b->list==cl&&b->recording==recording&&b->life.current&&b->life.state==PV_RECORDED)
            b->close_state=SUCCEEDED(hr)?1:-1;
    }
    ReleaseSRWLockExclusive(&azpv_lock);
}
static void preview_reset(ID3D12GraphicsCommandList *cl) {
    if(!azpv_enabled)return;
    ID3D12GraphicsCommandList *bk_drop[AZBK_COPIES]={0};unsigned bk_ndrop=0;
    AcquireSRWLockExclusive(&azpv_lock);
    for(unsigned i=0;i<azpv_batch_count;++i){
        AzpvBatch *b=&azpv_batches[i];
        if(b->list!=cl||!b->life.current)continue;
        if(b->life.state==PV_RECORDED)log_msg("PREVIEW DISCARDED resolve=%llu batch=%u reason=reset_before_submit",b->resolve,i+1);
        azpv_on_reset(&b->life);
    }
    for(unsigned i=0;i<AZBK_COPIES;++i){
        AzbkCopySlot *s=&azbk_copy_slots[i];
        if(s->life.current&&s->life.list==(uintptr_t)cl){
            azbk_copy_on_reset(&s->life,(uintptr_t)cl);
            if(s->list_ref){bk_drop[bk_ndrop++]=s->list_ref;s->list_ref=NULL;}
        }
    }
    for(unsigned i=0;i<AZPV_MV_LISTS;++i){
        AzpvMvList *m=&azpv_mv_active_lists[i];
        if(m->life.current&&m->life.list==(uintptr_t)cl)azbk_copy_on_reset(&m->life,(uintptr_t)cl);
    }
    for(unsigned k=0;k<AZPV_RETIRED_MVS;++k){
        AzpvRetiredMv *r=&azpv_retired_mvs[k];
        if(!r->tex)continue;
        for(unsigned j=0;j<r->count;++j){
            AzpvMvList *m=&r->lists[j];
            if(m->life.current&&m->life.list==(uintptr_t)cl)azbk_copy_on_reset(&m->life,(uintptr_t)cl);
        }
    }
    ReleaseSRWLockExclusive(&azpv_lock);
    for(unsigned i=0;i<bk_ndrop;++i)ID3D12GraphicsCommandList_Release(bk_drop[i]);
}
/* A recorded deferred read cannot be undone after Close. Never forward an
   unsynchronized read on a live device. Queue Wait failure is exceptional:
   bound the CPU recovery, and fail-stop if the producer cannot be proven
   complete. ProducerQueueOrder is separately opt-in: prior submission
   + retained queue identity + a retired producer recording permit a
   zero-Wait fast path, but an unexpected actual queue still requires
   the real private-fence Wait. No claim of native rollback after Close. */
/* azpv_lock held. The group owns the source and all producer/consumer
   batches until every recording is discarded or fence-complete. A retired
   producer cannot be submitted again through the same Reset recording. */
static int preview_dependency_proven(const AzpvBatch *b){
    if(!b->producer_dependency)return 0;
    const AzpvGroup *g=&azpv_groups[b->group];
    const AzpvBatch *p=g->core_batch;
    return g->resolve==b->resolve&&g->sr_snapshot&&p&&p!=b&&p->group==b->group&&
        p->resolve==b->resolve&&!p->life.current&&
        p->recording&&p->recording==b->dependency_recording&&p->recording!=b->recording&&
        p->fence==b->producer_dependency&&p->fence_value==b->dependency_value&&
        p->queue&&
        (b->dependency_kind==2?
            (p->queue_ref&&p->queue_ref==b->dependency_queue&&p->close_state==1&&p->life.state==PV_SUBMITTED):
            (b->dependency_kind==1&&!b->dependency_queue&&
             (p->life.state==PV_SUBMITTED||p->life.state==PV_SAVED||p->life.state==PV_FAILED)));
}
static void preview_submit_dependency(ID3D12CommandQueue *q,AzpvBatch *b,int prior_submission){
    ID3D12Fence *f=b->producer_dependency;if(!f)return;
    UINT64 expected=b->dependency_value;
    UINT64 completed=f->lpVtbl->GetCompletedValue(f);
    HRESULT hr=S_OK;const char *mode="already_complete";long long start=azvis_qpc();
    int order=azpv_submit_order(completed,expected,(uintptr_t)b->dependency_queue,(uintptr_t)q,prior_submission);
    if(order==PV_ORDER_REMOVED){mode="device_removed";InterlockedIncrement64(&azpv_order_removed);}
    else if(order==PV_ORDER_SAME_QUEUE){
        /* The producer's separate Execute AND private Signal returned before
           this consumer was recorded. The exact queue is still retained.
           D3D12 orders separate Execute calls, unlike lists in one call. */
        mode="same_queue_order";InterlockedIncrement64(&azpv_order_same);
    }else if(order==PV_ORDER_COMPLETE)InterlockedIncrement64(&azpv_order_complete);
    else if(order==PV_ORDER_WAIT){
        InterlockedIncrement64(&azpv_order_wait);
        AzftEntry *wait=azft_begin(AZFT_QUEUE_WAIT,q,b->list,f,expected,b->recording,b->resolve,0);
        hr=q->lpVtbl->Wait(q,f,expected);azft_end(wait,hr);
        if(SUCCEEDED(hr))mode="queue_wait";
        else{
            mode="cpu_fallback";
            log_msg("POSTFX SR_DEPENDENCY_WAIT_FAILED resolve=%llu hr=%08lx",b->resolve,(unsigned long)hr);
            /* Do not use SetEventOnCompletion(NULL): it blocks indefinitely.
               Rare failure path only; no new waits on normal submissions. */
            AzftEntry *recovery=azft_begin(AZFT_CPU_RECOVERY,q,b->list,f,expected,b->recording,b->resolve,2000);
            uint64_t deadline=GetTickCount64()+2000u;
            HRESULT recovery_hr=S_OK;
            do{
                completed=f->lpVtbl->GetCompletedValue(f);
                HRESULT device_hr=g_device->lpVtbl->GetDeviceRemovedReason(g_device);
                int decision=azpv_dependency_recovery(completed,expected,SUCCEEDED(device_hr),GetTickCount64()>=deadline);
                if(decision==PV_DEP_REMOVED){
                    mode="device_removed";recovery_hr=FAILED(device_hr)?device_hr:DXGI_ERROR_DEVICE_REMOVED;break;
                }
                if(decision==PV_DEP_READY)break;
                if(decision==PV_DEP_FATAL){
                    log_msg("PREVIEW FATAL_DEPENDENCY resolve=%llu recording=%llu fence=%p expected=%llu completed=%llu reason=queue_wait_failed_no_safe_rollback",b->resolve,b->recording,(void *)f,(unsigned long long)expected,(unsigned long long)completed);
                    /* The native list already contains the read. A timeout
                       cannot authorize reuse or execution. Preserve a WER
                       dump rather than hang or submit invalid GPU work. */
                    AzftEntry *fatal=azft_begin(AZFT_DEPENDENCY_FATAL,q,b->list,f,expected,b->recording,b->resolve,completed);
                    azft_end(fatal,E_FAIL);
                    RaiseFailFastException(NULL,NULL,0);
                    TerminateProcess(GetCurrentProcess(),ERROR_INVALID_STATE);
                    abort();
                }
                Sleep(1);
            }while(1);
            azft_end(recovery,recovery_hr);
        }
    }
    else{
        log_msg("PREVIEW FATAL_DEPENDENCY resolve=%llu recording=%llu reason=invalid_dependency_identity",b->resolve,b->recording);
        RaiseFailFastException(NULL,NULL,0);
        TerminateProcess(GetCurrentProcess(),ERROR_INVALID_STATE);
        abort();
    }
    log_msg("POSTFX SR_DEPENDENCY_SUBMIT resolve=%llu recording=%llu queue=%p fence=%p mode=%s hr=%08lx completedBeforeOrFallback=%llu qpcStart=%lld qpcEnd=%lld",b->resolve,b->recording,(void *)q,(void *)f,mode,(unsigned long)hr,(unsigned long long)completed,start,azvis_qpc());
}
typedef void (STDMETHODCALLTYPE *AzpvExecute)(ID3D12CommandQueue *,UINT,ID3D12CommandList *const *);
static void preview_forward_execute(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists,AzpvExecute original){
    AzftEntry *call=azft_begin(AZFT_EXECUTE,q,lists&&n?lists[0]:NULL,NULL,n,0,0,0);
    aznur_note_work(NULL);
    uint64_t native_trace=azno_submit_begin(q,n,lists),ui_trace=azui_submit_begin(q,n,lists);
    uint64_t motion_trace=mt_submit_begin(q,n,lists);
    original(q,n,lists);azft_end(call,S_OK);
    mt_submit_end(motion_trace);
    azui_submit_end(ui_trace);azno_submit_end(native_trace);
}
static void preview_execute(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists,AzpvExecute original) {
    if(!azpv_enabled){preview_forward_execute(q,n,lists,original);return;}
    AzftEntry *lock=azft_begin(AZFT_PREVIEW_LOCK,q,NULL,NULL,0,0,0,1);
    AcquireSRWLockExclusive(&azpv_lock);
    azft_end(lock,S_OK);
    unsigned matches[AZPV_BATCHES]={0},reserved[AZPV_BATCHES]={0},timed[AZPV_BATCHES]={0},proven[AZPV_BATCHES]={0},strict[AZPV_BATCHES]={0},closed[AZPV_BATCHES]={0},any=0;
    HRESULT signals[AZPV_BATCHES]={0};
    UINT64 frequencies[AZPV_BATCHES]={0};
    ID3D12CommandQueue *queue_refs[AZPV_BATCHES]={0};
    unsigned bk_matches[AZBK_COPIES]={0},bk_reserved[AZBK_COPIES]={0};
    ID3D12Fence *bk_fences[AZBK_COPIES]={0};
    UINT64 bk_vals[AZBK_COPIES]={0};
    HRESULT bk_signals[AZBK_COPIES]={0};
    AzbkCopyLife *mv_lives[32]={0};
    ID3D12Fence *mv_fences[32]={0};
    UINT64 mv_vals[32]={0};
    HRESULT mv_signals[32]={0};
    unsigned mv_n=0;
    const unsigned limit=azpv_batch_count;
    for(unsigned i=0;i<limit;++i){
        AzpvBatch *b=&azpv_batches[i];if(!b->life.current)continue;
        for(UINT j=0;lists&&j<n;++j)if((void *)lists[j]==(void *)b->list)++matches[i];
        if(!matches[i])continue;
        any=1;
        const int was_failed=b->life.state==PV_FAILED;
        reserved[i]=azpv_begin_submit(&b->life,matches[i]);
        timed[i]=b->timing_done!=0;
        strict[i]=azpv_queue_order&&b->group>=AZPV_GROUPS;
        closed[i]=b->close_state==1;
        proven[i]=preview_dependency_proven(b);
        if(!reserved[i]&&!was_failed)log_msg("PREVIEW FAILED resolve=%llu batch=%u reason=repeated_submission",b->resolve,i+1);
    }
    for(unsigned i=0;i<AZBK_COPIES;++i){
        AzbkCopySlot *s=&azbk_copy_slots[i];if(!s->life.current)continue;
        for(UINT j=0;lists&&j<n;++j)if((void *)lists[j]==(void *)s->life.list)++bk_matches[i];
        if(!bk_matches[i])continue;
        any=1;
        bk_reserved[i]=azbk_copy_begin_submit(&s->life,s->life.list,bk_matches[i]);
        if(bk_reserved[i]){bk_fences[i]=s->fence;bk_vals[i]=s->life.fence_value;}
    }
    for(unsigned i=0;i<AZPV_MV_LISTS;++i){
        AzpvMvList *m=&azpv_mv_active_lists[i];if(!m->life.current)continue;
        unsigned cnt=0;for(UINT j=0;lists&&j<n;++j)if((void *)lists[j]==(void *)m->life.list)++cnt;
        if(!cnt)continue;
        any=1;
        if(mv_n<32&&azbk_copy_begin_submit(&m->life,m->life.list,cnt)){
            mv_lives[mv_n]=&m->life;mv_fences[mv_n]=m->fence;mv_vals[mv_n]=m->life.fence_value;++mv_n;
        }else if(mv_n>=32){m->life.state=AZBK_COPY_QUARANTINED;}
    }
    for(unsigned k=0;k<AZPV_RETIRED_MVS;++k){
        AzpvRetiredMv *r=&azpv_retired_mvs[k];if(!r->tex)continue;
        for(unsigned j=0;j<r->count;++j){
            AzpvMvList *m=&r->lists[j];if(!m->life.current)continue;
            unsigned cnt=0;for(UINT l=0;lists&&l<n;++l)if((void *)lists[l]==(void *)m->life.list)++cnt;
            if(!cnt)continue;
            any=1;
            if(mv_n<32&&azbk_copy_begin_submit(&m->life,m->life.list,cnt)){
                mv_lives[mv_n]=&m->life;mv_fences[mv_n]=m->fence;mv_vals[mv_n]=m->life.fence_value;++mv_n;
            }else if(mv_n>=32){m->life.state=AZBK_COPY_QUARANTINED;}
        }
    }
    /* A reserved (SUBMITTING) or failed batch cannot be reaped, even if
       Reset returns on another thread. Driver/SDK calls never own azpv_lock.
       Same-queue interleaving only makes the private signal later, not earlier. */
    ReleaseSRWLockExclusive(&azpv_lock);
    if(!any){preview_forward_execute(q,n,lists,original);return;}
    AzftEntry *batch_calls[AZPV_BATCHES]={0};
    for(unsigned i=0;i<limit;++i)if(matches[i]){
        AzpvBatch *b=&azpv_batches[i];
        batch_calls[i]=azft_begin(AZFT_EXEC_BATCH,q,b->list,b->fence,b->fence_value,b->recording,b->resolve,i+1);
        preview_submit_dependency(q,b,proven[i]);
    }
    preview_forward_execute(q,n,lists,original);
    for(unsigned i=0;i<limit;++i)if(reserved[i]){
        AzpvBatch *b=&azpv_batches[i];
        AzftEntry *signal=azft_begin(AZFT_QUEUE_SIGNAL,q,b->list,b->fence,b->fence_value,b->recording,b->resolve,i+1);
        signals[i]=q->lpVtbl->Signal(q,b->fence,b->fence_value);
        azft_end(signal,signals[i]);
        if(SUCCEEDED(signals[i])){
            if(timed[i]&&FAILED(ID3D12CommandQueue_GetTimestampFrequency(q,&frequencies[i])))frequencies[i]=0;
            if(strict[i]&&azpv_order_submission_trusted(closed[i],1,
                    g_device&&SUCCEEDED(g_device->lpVtbl->GetDeviceRemovedReason(g_device)))){
                ID3D12CommandQueue_AddRef(q);queue_refs[i]=q;
            }
        }
    }
    for(unsigned i=0;i<AZBK_COPIES;++i)if(bk_reserved[i]&&bk_fences[i])
        bk_signals[i]=q->lpVtbl->Signal(q,bk_fences[i],bk_vals[i]);
    for(unsigned i=0;i<mv_n;++i)if(mv_fences[i])
        mv_signals[i]=q->lpVtbl->Signal(q,mv_fences[i],mv_vals[i]);
    lock=azft_begin(AZFT_PREVIEW_LOCK,q,NULL,NULL,0,0,0,2);
    AcquireSRWLockExclusive(&azpv_lock);
    azft_end(lock,S_OK);
    for(unsigned i=0;i<limit;++i){
        AzpvBatch *b=&azpv_batches[i];if(!reserved[i])continue;
        /* Signal returning success is insufficient if Close was unobserved,
           failed, or the device was removed. Keep such batches quarantined. */
        if(strict[i]&&!queue_refs[i]){
            ++azpv_order_untrusted;
            log_msg("PREVIEW ORDER_UNTRUSTED resolve=%llu recording=%llu close=%d signal=%08lx",b->resolve,b->recording,closed[i],(unsigned long)signals[i]);
        }
        azpv_finish_submit(&b->life,SUCCEEDED(signals[i])&&(!strict[i]||queue_refs[i]!=NULL));
        if(b->life.state!=PV_SUBMITTED)log_msg("PREVIEW FAILED resolve=%llu batch=%u reason=signal_or_repeat",b->resolve,i+1);
        else{
            b->queue=(uintptr_t)q;
            b->queue_ref=queue_refs[i];queue_refs[i]=NULL;
            b->timing_frequency=frequencies[i];
            log_msg("PREVIEW SUBMITTED resolve=%llu queue=%p list=%p batch=%u recording=%llu",b->resolve,(void *)q,(void *)b->list,i+1,b->recording);
            AzvisFrame *v=&azpv_groups[b->group].visible;
            if(v->routed&&v->recording==b->recording&&v->list==b->list){
                if(b->group>=AZPV_GROUPS)++azpv_final_submitted;
                log_msg("VISIBLE FINAL_SUBMITTED resolve=%llu target=%p queue=%p list=%p recording=%llu fence=%p qpc=%lld",b->resolve,(void *)v->target_id,(void *)q,(void *)b->list,b->recording,(void *)b->fence,azvis_qpc());
            }
        }
    }
    for(unsigned i=0;i<AZBK_COPIES;++i)if(bk_reserved[i])
        azbk_copy_finish_submit(&azbk_copy_slots[i].life,bk_fences[i]&&SUCCEEDED(bk_signals[i]));
    for(unsigned i=0;i<mv_n;++i)
        azbk_copy_finish_submit(mv_lives[i],mv_fences[i]&&SUCCEEDED(mv_signals[i]));
    ReleaseSRWLockExclusive(&azpv_lock);
    for(unsigned i=0;i<limit;++i){
        if(queue_refs[i])ID3D12CommandQueue_Release(queue_refs[i]);
        if(matches[i])azft_end(batch_calls[i],reserved[i]?signals[i]:E_FAIL);
    }
}
static int preview_dir(void) {
    if(azpv_dirname[0])return 1;
    DWORD n=GetModuleFileNameW(NULL,azpv_dir,MAX_PATH);
    if(!n||n>=MAX_PATH)return 0;
    while(n&&azpv_dir[n-1]!=L'\\')--n;
    if(!n)return 0;
    char name[80];int m=snprintf(name,sizeof(name),"azimuth_preview_%lu_%llu",
       (unsigned long)GetCurrentProcessId(),(unsigned long long)GetTickCount64());
    if(m<=0||(size_t)m>=sizeof(name)||n+(DWORD)m+1>=MAX_PATH)return 0;
    if(!MultiByteToWideChar(CP_UTF8,0,name,-1,azpv_dir+n,(int)(MAX_PATH-n))||!CreateDirectoryW(azpv_dir,NULL))return 0;
    strcpy(azpv_dirname,name);return 1;
}
static int preview_save(AzpvBatch *g,AzpvShot *s) {
    if(!preview_dir())return 0;
    char name[100];int n=snprintf(name,sizeof(name),"f%llu-%s-%ux%u-fmt%u.raw",g->resolve,s->name,s->w,s->h,s->format);
    wchar_t file[MAX_PATH];int m=lstrlenW(azpv_dir);
    if(n<=0||(size_t)n>=sizeof(name)||m+1+n+1>=MAX_PATH)return 0;
    lstrcpyW(file,azpv_dir);file[m++]=L'\\';
    if(!MultiByteToWideChar(CP_UTF8,0,name,-1,file+m,MAX_PATH-m))return 0;
    void *data=NULL;D3D12_RANGE range={0,(SIZE_T)s->total},empty={0,0};
    if(FAILED(s->buffer->lpVtbl->Map(s->buffer,0,&range,&data))||!data)return 0;
    HANDLE out=CreateFileW(file,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    int ok=out!=INVALID_HANDLE_VALUE;
    if(ok){
        for(UINT y=0;y<s->rows;++y){
            DWORD written=0;const BYTE *row=(const BYTE *)data+s->footprint.Offset+(UINT64)y*s->footprint.Footprint.RowPitch;
            if(!WriteFile(out,row,(DWORD)s->row_bytes,&written,NULL)||written!=(DWORD)s->row_bytes){ok=0;break;}
        }
        CloseHandle(out);if(!ok)DeleteFileW(file);
    }
    s->buffer->lpVtbl->Unmap(s->buffer,0,&empty);
    if(ok)log_msg("PREVIEW FILE directory=%s file=%s bytes=%llu",azpv_dirname,name,(unsigned long long)(s->row_bytes*s->rows));
    return ok;
}
static void preview_poll(void) {
    if(!dlss_sr_preview_mode())return;
    AcquireSRWLockExclusive(&azt_lock);
    int ended=azdbg.id!=0&&!azdbg.active;
    if(dlss_sr_play_mode()&&azt_incomplete)dlss_sr_play_disable("metadata_capacity");
    unsigned long long retire_before=azt_frame;
    ReleaseSRWLockExclusive(&azt_lock);
    visible_poll_trial();
    AcquireSRWLockExclusive(&azpv_lock);
    preview_reap_live(retire_before);
    if(dlss_sr_play_mode()){
        uint64_t now=GetTickCount64();
        if(now-azpv_play_stats_ms>=5000u){
            azpv_play_stats_ms=now;unsigned used=0,failed=0;
            for(unsigned i=AZPV_GROUPS;i<AZPV_TOTAL;++i)used+=azpv_groups[i].resolve!=0;
            for(unsigned i=0;i<azpv_batch_count;++i)failed+=azpv_batches[i].life.state==PV_FAILED;
            log_msg("SR PLAY_STATS attempts=%llu recorded=%llu gpuComplete=%llu nativeRetired=%llu slotBusy=%llu snapshotReuse=%llu liveSlots=%u failedBatches=%u resolve=%llu available=%d",
                (unsigned long long)azpv_play_attempts,(unsigned long long)azpv_play_recorded,(unsigned long long)azpv_play_completed,(unsigned long long)azpv_play_native,(unsigned long long)azpv_play_busy,(unsigned long long)azpv_play_reuse,used,failed,retire_before,dlss_sr_play_available());
        }
        goto done;
    }
    if(azvis_owned_session){
        uint64_t now=GetTickCount64();
        if(now-azpv_owned_snapshot_stats_ms>=5000u){
            azpv_owned_snapshot_stats_ms=now;
            if(azpv_queue_order||azpv_gpu_wait)
                log_msg("SR PRODUCER_ORDER admitted=%llu rejected=%llu sameQueue=%lld alreadyComplete=%lld queueWait=%lld removed=%lld untrustedSubmit=%llu",
                    (unsigned long long)azpv_order_admitted,(unsigned long long)azpv_order_rejected,
                    (long long)InterlockedCompareExchange64(&azpv_order_same,0,0),(long long)InterlockedCompareExchange64(&azpv_order_complete,0,0),
                    (long long)InterlockedCompareExchange64(&azpv_order_wait,0,0),(long long)InterlockedCompareExchange64(&azpv_order_removed,0,0),
                    (unsigned long long)azpv_order_untrusted);
            aznur_stats(retire_before);
            log_msg("SR FINAL_COUNTS candidates=%llu routed=%llu nativeFallback=%llu submitted=%llu retiredAllFences=%llu displayVerified=0 resolve=%llu qpc=%lld",
                (unsigned long long)azpv_final_candidates,(unsigned long long)azpv_final_routed,
                (unsigned long long)(azpv_final_candidates-azpv_final_routed),
                (unsigned long long)azpv_final_submitted,(unsigned long long)azpv_final_retired,retire_before,azvis_qpc());
            log_msg("SR PERF_SNAPSHOT allocated=%llu reused=%llu resolve=%llu",
                (unsigned long long)azpv_owned_snapshot_alloc,(unsigned long long)azpv_owned_snapshot_reuse,retire_before);
            log_msg("SR PERF_POOL directAlloc=%llu directReuse=%llu directRecorded=%llu fenceReuse=%llu textureReuse=%llu rtvReuse=%llu postfxReuse=%llu postfxRtvReuse=%llu srvReuse=%llu",
                (unsigned long long)azpv_direct_alloc,(unsigned long long)azpv_direct_reuse,(unsigned long long)azpv_direct_recorded,(unsigned long long)azpv_fence_reuse,
                (unsigned long long)azvis_reuse_textures,(unsigned long long)azvis_reuse_heaps,(unsigned long long)azrp_surface_reuse,(unsigned long long)azrp_heap_reuse,(unsigned long long)azrp_srv_reuse);
        }
        goto done;
    }
    if(azpv_done)goto done;
    unsigned pending=0,files=0,good_groups=0,failed_groups=0;
    unsigned saved_mask[AZPV_GROUPS]={0};
    uint64_t now=GetTickCount64();
    static const char *names[]={"color","depth","mv","sr","preoverlay","composite","final","replay","srpostfx","visiblehud","visiblefinal","hdrscene","hudprobe","finalprobe","hdrsrscene","stencil","guidecb","fghudless"};
    for(unsigned i=0;i<azpv_batch_count;++i){
        AzpvBatch *b=&azpv_batches[i];
        if(!b->life.state||b->group>=AZPV_GROUPS)continue;
        if(b->life.state==PV_SUBMITTED){
            UINT64 value=b->fence->lpVtbl->GetCompletedValue(b->fence);
            if(value==UINT64_MAX){b->life.state=PV_FAILED;log_msg("PREVIEW FAILED resolve=%llu batch=%u reason=device_removed",b->resolve,i+1);}
            /* Wait for the successful reset too, so a repeated submission
               cannot race mapping or silently overwrite the captured data. */
            else if(azpv_can_map(b->life,azpv_fence_complete(value,b->fence_value))){
                if(b->ready_event){CloseHandle(b->ready_event);b->ready_event=NULL;}
                for(unsigned k=0;k<b->count;++k){
                    if(preview_save(b,&b->shots[k]))++b->good;
                    else b->shots[k].name=NULL;
                    /* Successful reset + completed fence: these readback
                       references need not pin a game buffer until exit. */
                    if(b->shots[k].source){ID3D12Resource_Release(b->shots[k].source);b->shots[k].source=NULL;}
                    if(b->shots[k].buffer){ID3D12Resource_Release(b->shots[k].buffer);b->shots[k].buffer=NULL;}
                }
                b->life.state=b->good?PV_SAVED:PV_FAILED;
                log_msg("PREVIEW SAVED resolve=%llu files=%u requested=%u fenceComplete=1 batch=%u recording=%llu",b->resolve,b->good,b->count,i+1,b->recording);
                AzvisFrame *v=&azpv_groups[b->group].visible;
                if(v->routed&&v->recording==b->recording&&v->list==b->list)log_msg("VISIBLE FINAL_GPU_COMPLETE resolve=%llu target=%p batch=%u",b->resolve,(void *)v->target_id,i+1);
            }
        }
        if((b->life.state==PV_RECORDED||b->life.state==PV_SUBMITTED)&&now-b->started>=20000){
            b->life.state=PV_FAILED;
            log_msg("PREVIEW FAILED resolve=%llu batch=%u reason=completion_or_reset_timeout",b->resolve,i+1);
        }
        if(b->life.state==PV_ABANDONED){
            for(unsigned k=0;k<b->count;++k){
                AzpvShot *shot=&b->shots[k];
                if(shot->source){ID3D12Resource_Release(shot->source);shot->source=NULL;}
                if(shot->buffer){ID3D12Resource_Release(shot->buffer);shot->buffer=NULL;}
                shot->name=NULL;
            }
        }
        if(b->life.state==PV_SAVED){
            files+=b->good;
            for(unsigned k=0;k<b->count;++k)if(b->shots[k].name)
                for(unsigned j=0;j<AZPV_SHOTS;++j)if(!strcmp(b->shots[k].name,names[j]))saved_mask[b->group]|=1u<<j;
        }else if(b->life.state!=PV_FAILED&&b->life.state!=PV_ABANDONED)++pending;
    }
    if(ended&&!pending){
        for(unsigned i=0;i<azpv_count;++i){
            AzpvGroup *g=&azpv_groups[i];
            unsigned expected=(azpv_postfx?127u:15u)|(azrp_enabled&&!azguide_enabled?128u:0u)|(azrp_sr_enabled?256u:0u)|(g->visible.enabled?(azvis_hdr&&!azvis_hdr_live?12288u:1536u):0u)|((azrp_profile.wide||azvis_hdr)&&azrp_sr_enabled?2048u:0u)|(g->visible.enabled&&azvis_hdr?16384u:0u)|(azguide_enabled?(32768u|65536u):0u);
            if(azpv_temporal_probe)expected=15u|32768u|65536u;
            if(azvis_fg_probe)expected=6u|1024u|131072u|(azguide_enabled?(32768u|65536u):0u);
            int core=azvis_fg_probe?(saved_mask[i]&expected)==expected:(saved_mask[i]&15u)==15u;
            if(core)++good_groups;else ++failed_groups;
            log_msg("PREVIEW GROUP_RESULT resolve=%llu expected=0x%02x attempted=0x%02x saved=0x%02x postfxSeen=0x%x coreComplete=%d",
                g->resolve,expected,g->requested_mask,saved_mask[i],g->postfx_seen,core);
        }
        if(!azpv_count)log_msg("PREVIEW NO_GROUPS: no successful selected probe, queue unavailable, or external capture runtime");
        azpv_done=1;log_msg("PREVIEW COMPLETE groups=%u saved=%u failed=%u recordedFiles=%u batches=%u",azpv_count,good_groups,failed_groups,files,azpv_batch_count);
    }
done: ReleaseSRWLockExclusive(&azpv_lock);
}
