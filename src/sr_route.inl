/* Included once by hooks.c, after ListState and view_find. No Present hook.
   This is a bounded, CPU-side descriptor/PSO trace and a deliberately narrow
   pure-HDR-upscale replacement. It does not change any game descriptor. */
#include "sr_route_policy.h"
#include "debug_capture_policy.h"
#include "replay_binding_policy.h"
#include <stdint.h>
#include <stdlib.h>
#include "sr_resource_lifetime.h"
#include "sr_metadata_lifetime.h"
#include "fh2_input_lineage_policy.h"
#include "fh2_bokeh_lineage_policy.h"
/* Cutscene bokeh DOF lineage, guarded by azt_lock. */
static AzbkLineage azbk;
static AzcLineage azc_scene;
static int azc_scene_enabled,azc_dsv_enabled;

#define AZT_HEAPS 512
#define AZT_DESCS 524288
#define AZT_ROOTS 4096 /* simultaneous metadata, not historical creations */
#define AZT_RANGES 64
#define AZT_SCAN_LIMIT 128
#define AZT_STATES 8192
#define AZT_PROBE 32

static SRWLOCK azt_lock = SRWLOCK_INIT;
static int azt_incomplete, azt_warned, azt_confirmed, azt_disabled;
static unsigned azt_misses;
#define AZT_DIRECT_QUEUES 32
static ID3D12CommandQueue *azt_direct_queues[AZT_DIRECT_QUEUES];
static unsigned azt_direct_count;
static UINT azt_reg, azt_space;
static DWORD azt_hash[4], azt_vs_hash[4];
static unsigned azt_budget = 160, azt_copy_logs = 8, azt_resolve_logs = 12;
static unsigned long long azt_generation, azt_frame;
/* All debug window fields and budgets are guarded by azt_lock. */
static AzDebugWindow azdbg;
static unsigned azdbg_geometry, azdbg_velocity, azdbg_aux;
static int azdbg_aux_warned;
/* Last recognized resolve identity is debug evidence only; never dereference or use for route. */
static uintptr_t azdbg_scene_identity, azdbg_scene_list;

typedef struct {
    ID3D12DescriptorHeap *heap;
    UINT type, count, inc;
    SIZE_T cpu;
    UINT64 gpu;
    unsigned long long generation;
    AzmetaLife *life;
    unsigned desc_head,ambiguous;
} AztHeap;
/* Optional, diagnostic-only UAV metadata. Keep it separate from res/life:
   legacy SRV admission must never mistake a UAV for a readable SRV. */
typedef struct {
    unsigned refs,mip,plane,dimension;
    AztLifetime *life;
    uintptr_t resource;
    uint64_t width;
    unsigned height,format;
} AztMotionUav;
static void azt_motion_uav_hold(AztMotionUav *u){if(u)++u->refs;}
static void azt_motion_uav_drop(AztMotionUav *u){
    if(u&&!--u->refs){azt_life_drop(u->life);free(u);}
}
typedef struct {
    SIZE_T handle;
    unsigned long long generation;
    ID3D12Resource *res;
    AztLifetime *life; /* independent metadata ref, not a resource ref */
    D3D12_RESOURCE_DESC desc;
    DXGI_FORMAT format;
    unsigned simple;
    unsigned shadow,shadow_valid,shadow_type;
    uint64_t cbv_address;
    UINT cbv_bytes;
    unsigned next_bucket,next_heap;
    AztMotionUav *motion_uav;
    /* UAV descriptor class: 0 unknown, 1 cannot alias a 2D texture target
       (null/buffer/3D/MSAA), 2 2D texture with motion_uav identity. */
    unsigned uav_kind;
} AztDesc;
typedef struct { UINT root, offset, count, reg, space; } AztRange;
typedef struct AztRoot {
    ID3D12RootSignature *rs;
    AzmetaLife *life;
    struct AztRoot *next;
    void *schema;
    UINT schema_bytes,count;
    int complete,table_layout_known;
    uint64_t tables_all,sampler_tables;
    AztRange ranges[AZT_RANGES];
} AztRoot;
typedef struct {
    ID3D12PipelineState *pso;
    ID3D12RootSignature *rs;
    DWORD hash[4], vs_hash[4];
    unsigned origin; /* 1 CreateGraphicsPipelineState, 2 LoadGraphicsPipeline */
    uint64_t object_stamp,root_id;
    int pure_candidate;
    /* Observational FG metadata, not an indication that a draw renders HUD. */
    int blend_enabled, depth_enabled, compute;
    UINT color_write_mask;
} AztPso;
typedef struct AztState {
    ID3D12Resource *res;
    AztLifetime *life;
    ID3D12GraphicsCommandList *list;
    unsigned long long recording;
    int known;
    D3D12_RESOURCE_STATES state;
    struct AztState *next;
} AztState;
static AztHeap azt_heaps[AZT_HEAPS];
static unsigned azt_heap_live_slots[AZT_HEAPS],azt_heap_live_count;
static unsigned azt_heap_type_slots[4][AZT_HEAPS],azt_heap_type_count[4];
static AztDesc azt_descs[AZT_DESCS];
static unsigned azt_desc_buckets[AZT_DESCS],azt_desc_allocated,azt_desc_free,azt_desc_reclaimed;
static LONG64 azt_heap_sweep_serial=-1;
static unsigned azt_heap_reclaimed;
/* Optional CPU descriptor mirror; no effect on the existing route policy. */
static unsigned (*azt_shadow_copy)(unsigned dst,unsigned src);
static unsigned azt_desc_used;
static int azt_desc_warned;
static AztRoot *azt_roots[AZT_ROOTS];
static unsigned azt_root_used,azt_root_reclaimed;
static LONG64 azt_root_sweep_serial=-1;
static AztState azt_states[AZT_STATES];
static AztState *azt_state_buckets[AZT_STATES], *azt_state_free;
static unsigned azt_state_allocated;
static LONG64 azt_state_last_sweep_retired = -1;
static unsigned azt_state_reclaimed,azt_state_peak,azt_state_used,azt_state_max_probe,azt_state_identity_errors;
static uintptr_t azt_state_last_retired_address;
static unsigned long long azt_state_last_retired_identity;
static long long azt_state_last_retired_qpc;
static struct {
    ID3D12GraphicsCommandList *list;
    ID3D12Resource *scene, *output;
    unsigned long long frame;
    int unmodified, copied;
} azt_pending;
static volatile LONG azdbg_active_flag, azt_pending_scene_flag, azt_hazard_live_flag;
static void azt_update_draw_watch_locked(void) {
    int has_scene = azt_pending.scene != NULL;
    int hazard_live = has_scene && (azt_pending.unmodified || (azc_scene.active && !azc_scene.poisoned));
    InterlockedExchange(&azt_pending_scene_flag, has_scene ? 1 : 0);
    InterlockedExchange(&azt_hazard_live_flag, hazard_live ? 1 : 0);
}

static int sr_trace_enabled(void) { return dlss_sr_mode() != AZSR_DLAA; }
static unsigned azt_hashptr(UINT64 p, unsigned mask) {
    return (unsigned)((p ^ (p >> 17) ^ (p >> 37)) * 0x9e3779b97f4a7c15ull >> 32) & mask;
}
static void azt_overflow_at(const char *where) {
    azt_incomplete = 1;
    if (!azt_warned) {azt_warned=1;log_msg("SR TRACE incomplete: table capacity or descriptor layout exceeded at %s; routing disabled",where);}
}
#define azt_overflow() azt_overflow_at(__func__)
static int azt_env_uint(const char *name, UINT *out) {
    char b[32], tail;
    DWORD n = GetEnvironmentVariableA(name,b,sizeof(b));
    return n && n < sizeof(b) && sscanf(b,"%u%c",out,&tail)==1;
}
static int azt_env_hash(const char *name,DWORD out[4]) {
    char b[80],tail;unsigned h[4];DWORD n=GetEnvironmentVariableA(name,b,sizeof(b));
    if(n!=35)return 0;
    for(unsigned i=0;i<35;++i){char c=b[i];if(i==8||i==17||i==26){if(c!='-')return 0;}
        else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return 0;}
    if(sscanf(b,"%8x-%8x-%8x-%8x%c",&h[0],&h[1],&h[2],&h[3],&tail)!=4 || !(h[0]|h[1]|h[2]|h[3]))return 0;
    for(unsigned i=0;i<4;++i)out[i]=(DWORD)h[i];
    return 1;
}
static void azdbg_finish_locked(const char *reason) {
    if(!azdbg.active)return;
    log_msg("DEBUG END id=%u reason=%s resolves=%u lastResolve=%llu",azdbg.id,reason,azdbg.observed,azt_frame);
    azdebug_end(&azdbg);
    InterlockedExchange(&azdbg_active_flag,0);
    azt_budget=azt_resolve_logs=azt_copy_logs=0;
}
static int azdbg_sample(int velocity) {
    if(!InterlockedCompareExchange(&azdbg_active_flag,0,0))return 0;
    int ok=0;
    AcquireSRWLockExclusive(&azt_lock);
    unsigned *left=velocity?&azdbg_velocity:&azdbg_geometry;
    if(azdbg.active && *left){--*left;ok=1;}
    ReleaseSRWLockExclusive(&azt_lock);
    return ok;
}
/* Caller holds azt_lock. Separate budget from SR and FG so a busy
   copy/dispatch stream cannot consume their capture quotas. */
static int azdbg_aux_locked(void) {
    if(!azdbg.active)return 0;
    if(azdbg_aux){--azdbg_aux;return 1;}
    if(!azdbg_aux_warned++){log_msg("DEBUG TRUNCATED id=%u section=aux",azdbg.id);}
    return 0;
}
static void sr_trace_init(void) {
    if (dlss_sr_debug_mode()) {
        azt_budget=azt_resolve_logs=azt_copy_logs=0;
        log_msg("DEBUG READY: F8 starts/stops bounded SR+FG trace; no render replacement");
    } else if (dlss_sr_trace_only()) {
        UINT requested;
        if (azt_env_uint("AZIMUTH_SR_TRACE_BUDGET", &requested) &&
            requested >= 160 && requested <= 20000) azt_budget = requested;
        azt_resolve_logs = 64;
        log_msg("SR TRACE budget=%u (consumer records; bounded)", azt_budget);
    }
    if (dlss_sr_mode() != AZSR_ROUTE) return;
    char yes[8];DWORD y=GetEnvironmentVariableA("AZIMUTH_SR_ROUTE_CONFIRMED",yes,sizeof(yes));
    if (!azt_env_hash("AZIMUTH_SR_ROUTE_HASH",azt_hash) || !azt_env_hash("AZIMUTH_SR_ROUTE_VS_HASH",azt_vs_hash) ||
        y != 1 || yes[0] != '1' || !azt_env_uint("AZIMUTH_SR_ROUTE_REGISTER",&azt_reg) ||
        !azt_env_uint("AZIMUTH_SR_ROUTE_SPACE",&azt_space)) {
        log_msg("SR ROUTE not armed: set confirmed=1, exact four-word PS and VS hashes, register and space after GPU capture");
        return;
    }
    azt_confirmed=1;
    log_msg("SR ROUTE armed: hash=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx t%u space%u (same-list pure HDR scale only)",
            (unsigned long)azt_hash[0],(unsigned long)azt_hash[1],(unsigned long)azt_hash[2],(unsigned long)azt_hash[3],
            (unsigned long)azt_vs_hash[0],(unsigned long)azt_vs_hash[1],(unsigned long)azt_vs_hash[2],(unsigned long)azt_vs_hash[3],azt_reg,azt_space);
}
static void sr_trace_queue(ID3D12CommandQueue *q,const D3D12_COMMAND_QUEUE_DESC *desc) {
    if (!q || !desc) return;
    if(dlss_sr_debug_mode()) log_msg("DEBUG QUEUE_CREATE queue=%p type=%d",(void *)q,(int)desc->Type);
    if(desc->Type!=D3D12_COMMAND_LIST_TYPE_DIRECT)return;
    AcquireSRWLockExclusive(&azt_lock);
    int seen=0;
    for(unsigned i=0;i<azt_direct_count && i<AZT_DIRECT_QUEUES;++i) if(azt_direct_queues[i]==q)seen=1;
    if(!seen){if(azt_direct_count<AZT_DIRECT_QUEUES)azt_direct_queues[azt_direct_count++]=q;else azt_overflow();}
    if(!seen)log_msg("SR TRACE observed direct queues=%u",azt_direct_count);
    ReleaseSRWLockExclusive(&azt_lock);
}
static int sr_trace_route_ready(void) {
    AcquireSRWLockExclusive(&azt_lock);
    int ready=azt_confirmed&&!azt_incomplete&&!azt_disabled&&azt_direct_count==1;
    ReleaseSRWLockExclusive(&azt_lock);
    return ready;
}
static void azt_note_miss(void) {
    if(++azt_misses>=16 && !azt_disabled){azt_disabled=1;log_msg("SR ROUTE disabled after 16 unresolved outputs; restart after inspecting trace");}
}
/* Descriptor keys are exact (heap generation, CPU handle). Intrusive
   bucket and per-heap lists avoid the old probe-limit failure and permit
   retirement without breaking another generation's lookup chain. All
   pointers returned by these helpers are valid only under azt_lock. */
static unsigned azt_desc_bucket(unsigned long long generation,SIZE_T cpu){
    UINT64 key=(UINT64)cpu ^ (generation*0x9e3779b97f4a7c15ull);
    key^=key>>33;key*=0xff51afd7ed558ccdull;
    key^=key>>33;key*=0xc4ceb9fe1a85ec53ull;key^=key>>33;
    return (unsigned)key&(AZT_DESCS-1);
}
static void azt_desc_release_heap(AztHeap *h){
    while(h->desc_head){
        unsigned i=h->desc_head;AztDesc *d=&azt_descs[i-1];
        h->desc_head=d->next_heap;
        unsigned *link=&azt_desc_buckets[azt_desc_bucket(d->generation,d->handle)];
        while(*link&&*link!=i)link=&azt_descs[*link-1].next_bucket;
        if(*link!=i){azt_overflow_at("descriptor_unlink");return;}
        *link=d->next_bucket;
        azt_life_drop(d->life);azt_motion_uav_drop(d->motion_uav);
        memset(d,0,sizeof(*d));d->next_bucket=azt_desc_free;azt_desc_free=i;
        --azt_desc_used;++azt_desc_reclaimed;
    }
}
static void azt_rebuild_heap_index_locked(void){
    azt_heap_live_count=0;
    memset(azt_heap_type_count,0,sizeof(azt_heap_type_count));
    for(unsigned i=0;i<AZT_HEAPS;++i){
        const AztHeap *h=&azt_heaps[i];
        if(!h->heap)continue;
        azt_heap_live_slots[azt_heap_live_count++]=i;
        if(h->type<4u)azt_heap_type_slots[h->type][azt_heap_type_count[h->type]++]=i;
    }
}
static void azt_reap_heaps(void){
    LONG64 serial=InterlockedCompareExchange64(&azmeta_retired,0,0);
    if(serial==azt_heap_sweep_serial)return;
    azt_heap_sweep_serial=serial;
    int reclaimed=0;
    for(unsigned i=0;i<AZT_HEAPS;++i){
        AztHeap *h=&azt_heaps[i];
        if(h->heap&&!azmeta_live(h->life)){
            azt_desc_release_heap(h);azmeta_drop(h->life);memset(h,0,sizeof(*h));++azt_heap_reclaimed;
            reclaimed=1;
        }
    }
    if(reclaimed)azt_rebuild_heap_index_locked();
}
static AztHeap *azt_heap_live_row(ID3D12DescriptorHeap *p) {
    if(!p)return NULL;
    for(unsigned idx=0;idx<azt_heap_live_count;++idx){
        AztHeap *h=&azt_heaps[azt_heap_live_slots[idx]];
        if(h->heap==p&&azmeta_live(h->life))return h;
    }
    return NULL;
}
static AztHeap *azt_heap_for_ptr(ID3D12DescriptorHeap *p){
    AztHeap *h=azt_heap_live_row(p);return h&&!h->ambiguous?h:NULL;
}
static AztHeap *azt_bound_heap(const ListState *s,unsigned i){
    if(!s||i>=s->num_heaps||i>=2||!s->trace_heap_generation[i])return NULL;
    AztHeap *h=azt_heap_for_ptr(s->heaps[i]);
    return h&&h->generation==s->trace_heap_generation[i]?h:NULL;
}
static AztHeap *azt_heap_for_cpu(SIZE_T h, UINT type) {
    if(type>=4u)return NULL;
    AztHeap *best=NULL;
    unsigned count=azt_heap_type_count[type];
    for(unsigned idx=0;idx<count;++idx){
        AztHeap *x=&azt_heaps[azt_heap_type_slots[type][idx]];
        if(!x->heap||x->type!=type||!x->inc||h<x->cpu)continue;
        SIZE_T delta=h-x->cpu;
        if(delta%x->inc||delta/x->inc>=x->count||!azmeta_live(x->life))continue;
        if(x->ambiguous)return NULL;
        /* Ambiguous live coverage is not resolved by creation order. */
        if(best)return NULL;
        best=x;
    }
    return best;
}
static AztDesc *azt_slot(AztHeap *h,SIZE_T cpu,int insert){
    if(!h||h->ambiguous||!azmeta_live(h->life)||!h->inc||cpu<h->cpu||
       (cpu-h->cpu)%h->inc||(cpu-h->cpu)/h->inc>=h->count)return NULL;
    unsigned bucket=azt_desc_bucket(h->generation,cpu);
    for(unsigned i=azt_desc_buckets[bucket];i;i=azt_descs[i-1].next_bucket){
        AztDesc *d=&azt_descs[i-1];
        if(d->handle!=cpu||d->generation!=h->generation)continue;
        if(!insert&&d->res&&!azt_life_live(d->life))return NULL;
        return d;
    }
    if(!insert)return NULL;
    unsigned i;
    if(azt_desc_free){i=azt_desc_free;azt_desc_free=azt_descs[i-1].next_bucket;}
    else if(azt_desc_allocated<AZT_DESCS)i=++azt_desc_allocated;
    else{
        if(!azt_desc_warned++)log_msg("SR TRACE descriptor live capacity used=%u/%u reclaimed=%u",azt_desc_used,(unsigned)AZT_DESCS,azt_desc_reclaimed);
        azt_overflow();return NULL;
    }
    AztDesc *d=&azt_descs[i-1];memset(d,0,sizeof(*d));
    d->handle=cpu;d->generation=h->generation;
    /* CPU-only mirror slot is tied to the metadata node. It is never used
       directly by GPU work; all replay tables are copied under azt_lock. */
    d->shadow=i;
    d->next_bucket=azt_desc_buckets[bucket];azt_desc_buckets[bucket]=i;
    d->next_heap=h->desc_head;h->desc_head=i;++azt_desc_used;
    return d;
}
static void sr_trace_heap(ID3D12Device *dev, ID3D12DescriptorHeap *heap, const D3D12_DESCRIPTOR_HEAP_DESC *desc) {
    if (!sr_trace_enabled() || !heap || !desc || (desc->Type!=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && desc->Type!=D3D12_DESCRIPTOR_HEAP_TYPE_RTV &&
        !(desc->Type==D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER&&(desc->Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE))&&
        !(azc_dsv_enabled&&desc->Type==D3D12_DESCRIPTOR_HEAP_TYPE_DSV))) return;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu={0};
    heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap,&cpu);
    if(desc->Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(heap,&gpu);
    UINT inc=ID3D12Device_GetDescriptorHandleIncrementSize(dev,desc->Type);
    AcquireSRWLockExclusive(&azt_lock);
    azt_reap_heaps();
    AztHeap *h=azt_heap_live_row(heap);
    if(h){
        if(h->type!=(UINT)desc->Type||h->count!=desc->NumDescriptors||h->inc!=inc||h->cpu!=cpu.ptr||h->gpu!=gpu.ptr)
            azt_overflow_at("heap_identity_changed");
        goto done;
    }
    if(!inc||!desc->NumDescriptors||!cpu.ptr||
       (UINT64)(desc->NumDescriptors-1)>(SIZE_MAX-cpu.ptr)/inc||
       (gpu.ptr&&(UINT64)(desc->NumDescriptors-1)>(UINT64_MAX-gpu.ptr)/inc)){
        azt_overflow_at("heap_extent");goto done;
    }
    AzmetaLife *life=azmeta_heap_attach(heap);
    if(!life){azt_overflow_at("heap_identity");goto done;}
    for(unsigned i=0;i<AZT_HEAPS;++i)if(!azt_heaps[i].heap){h=&azt_heaps[i];break;}
    if(h){
        *h=(AztHeap){.heap=heap,.type=(UINT)desc->Type,.count=desc->NumDescriptors,.inc=inc,.cpu=cpu.ptr,.gpu=gpu.ptr,.generation=++azt_generation,.life=life};
        UINT64 last=(UINT64)(h->count-1)*h->inc;
        unsigned count=h->type<4u?azt_heap_type_count[h->type]:0u;
        for(unsigned idx=0;idx<count;++idx){
            AztHeap *x=&azt_heaps[azt_heap_type_slots[h->type][idx]];
            if(x==h||!x->heap||x->type!=h->type||!azmeta_live(x->life))continue;
            UINT64 xl=(UINT64)(x->count-1)*x->inc;
            int cpu_overlap=h->cpu<=x->cpu+xl&&x->cpu<=h->cpu+last;
            int gpu_overlap=h->gpu&&x->gpu&&h->gpu<=x->gpu+xl&&x->gpu<=h->gpu+last;
            if(cpu_overlap||gpu_overlap){
                h->ambiguous=x->ambiguous=1;
                static unsigned reports;
                if(reports++<8)log_msg("SR TRACE HEAP_AMBIGUOUS generation=%llu other=%llu cpu=%d gpu=%d nativeOnly=1",h->generation,x->generation,cpu_overlap,gpu_overlap);
            }
        }
        azt_rebuild_heap_index_locked();
    }else{azmeta_drop(life);azt_overflow();}
done:
    ReleaseSRWLockExclusive(&azt_lock);
}
static void azt_write_desc(SIZE_T handle,UINT type,ID3D12Resource *res,DXGI_FORMAT format,int simple) {
    D3D12_RESOURCE_DESC rd;
    memset(&rd,0,sizeof(rd));
    if (res) res->lpVtbl->GetDesc(res,&rd);
    if (format==DXGI_FORMAT_UNKNOWN) format=rd.Format;
    if (rd.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || rd.DepthOrArraySize!=1 || rd.SampleDesc.Count!=1) simple=0;
    AcquireSRWLockExclusive(&azt_lock);
    azt_reap_heaps();
    AztDesc *d=azt_slot(azt_heap_for_cpu(handle,type),handle,1);
    if (d) {
        AztLifetime *life=res?azt_life_get(res):NULL;
        if(res&&!life&&azt_state_identity_errors++<8u)log_msg("SR STATE IDENTITY_UNKNOWN operation=descriptor resource=%p handle=%p resolve=%llu qpc=%lld",(void *)res,(void *)handle,azt_frame,azt_life_qpc());
        azt_life_drop(d->life);d->life=life;
        azt_motion_uav_drop(d->motion_uav);d->motion_uav=NULL;d->uav_kind=0;
        d->res=res;d->desc=rd;d->format=format;d->simple=(unsigned)(simple!=0);d->shadow_valid=0;
        d->cbv_address=0;d->cbv_bytes=0;
    }
    ReleaseSRWLockExclusive(&azt_lock);
}
static void sr_trace_rtv(ID3D12Resource *res,const D3D12_RENDER_TARGET_VIEW_DESC *desc,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!sr_trace_enabled()) return;
    int simple=!desc || (desc->ViewDimension==D3D12_RTV_DIMENSION_TEXTURE2D && desc->Texture2D.MipSlice==0 && desc->Texture2D.PlaneSlice==0);
    azt_write_desc(h.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV,res,desc?desc->Format:DXGI_FORMAT_UNKNOWN,simple);
}
static void sr_trace_dsv(ID3D12Resource *res,const D3D12_DEPTH_STENCIL_VIEW_DESC *desc,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if(!sr_trace_enabled()||!azc_dsv_enabled)return;
    int simple=!desc||(desc->ViewDimension==D3D12_DSV_DIMENSION_TEXTURE2D&&!desc->Texture2D.MipSlice);
    azt_write_desc(h.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_DSV,res,desc?desc->Format:DXGI_FORMAT_UNKNOWN,simple);
}
static void sr_trace_srv(ID3D12Resource *res,const D3D12_SHADER_RESOURCE_VIEW_DESC *desc,D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!sr_trace_enabled()) return;
    int simple=!desc || (desc->ViewDimension==D3D12_SRV_DIMENSION_TEXTURE2D && desc->Texture2D.MostDetailedMip==0 &&
        desc->Texture2D.PlaneSlice==0 && desc->Texture2D.ResourceMinLODClamp==0.0f && desc->Shader4ComponentMapping==D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
    azt_write_desc(h.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,res,desc?desc->Format:DXGI_FORMAT_UNKNOWN,simple);
}
static void azt_copy_one(SIZE_T dst,SIZE_T src,UINT type) {
    AztDesc *s=azt_slot(azt_heap_for_cpu(src,type),src,0);
    AztDesc *d=azt_slot(azt_heap_for_cpu(dst,type),dst,1);
    if (!d) return;
    /* Retain before dropping, including a legal metadata self-copy. */
    AztLifetime *life=s?s->life:NULL;azt_life_hold(life);azt_life_drop(d->life);d->life=life;
    AztMotionUav *u=s?s->motion_uav:NULL;azt_motion_uav_hold(u);azt_motion_uav_drop(d->motion_uav);d->motion_uav=u;
    d->uav_kind=s?s->uav_kind:0;
    if (s) {d->res=s->res;d->desc=s->desc;d->format=s->format;d->simple=s->simple;d->cbv_address=s->cbv_address;d->cbv_bytes=s->cbv_bytes;}
    else {d->res=NULL;d->simple=0;d->format=DXGI_FORMAT_UNKNOWN;d->cbv_address=0;d->cbv_bytes=0;memset(&d->desc,0,sizeof(d->desc));}
    if(azt_shadow_copy&&type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV){
        if(s&&s->shadow_valid){d->shadow=azt_shadow_copy(d->shadow,s->shadow);d->shadow_valid=d->shadow!=0;d->shadow_type=s->shadow_type;}
        else d->shadow_valid=0;
    }
}
static void sr_trace_copy_descriptors(ID3D12Device *dev,UINT nd,const D3D12_CPU_DESCRIPTOR_HANDLE *dst,const UINT *ds,
    UINT ns,const D3D12_CPU_DESCRIPTOR_HANDLE *src,const UINT *ss,D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (!sr_trace_enabled() || (type!=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && type!=D3D12_DESCRIPTOR_HEAP_TYPE_RTV&&!(azc_dsv_enabled&&type==D3D12_DESCRIPTOR_HEAP_TYPE_DSV))) return;
    UINT inc=ID3D12Device_GetDescriptorHandleIncrementSize(dev,type);
    if (!inc || !dst || !src) return;
    AcquireSRWLockExclusive(&azt_lock);
    azt_reap_heaps();
    UINT di=0,si=0,dj=0,sj=0,total=0;
    while (di<nd && si<ns) {
        UINT dc=ds?ds[di]:1,sc=ss?ss[si]:1;
        if (dj>=dc) {++di;dj=0;continue;}
        if (sj>=sc) {++si;sj=0;continue;}
        if (++total>AZT_DESCS) {azt_overflow();break;}
        azt_copy_one(dst[di].ptr+(SIZE_T)dj*inc,src[si].ptr+(SIZE_T)sj*inc,(UINT)type);
        ++dj;++sj;
    }
    ReleaseSRWLockExclusive(&azt_lock);
}

static void azt_reap_roots(void){
    LONG64 serial=InterlockedCompareExchange64(&azmeta_retired,0,0);
    if(serial==azt_root_sweep_serial)return;
    azt_root_sweep_serial=serial;
    for(unsigned i=0;i<AZT_ROOTS;++i){
        AztRoot **link=&azt_roots[i];
        while(*link){
            AztRoot *p=*link;
            if(azmeta_live(p->life))link=&p->next;
            else{*link=p->next;azmeta_drop(p->life);free(p->schema);free(p);--azt_root_used;++azt_root_reclaimed;}
        }
    }
}
static AztRoot *azt_root_slot(ID3D12RootSignature *rs,int insert){
    if(!rs)return NULL;
    if(insert)azt_reap_roots();
    unsigned i=azt_hashptr((UINT64)(uintptr_t)rs,AZT_ROOTS-1);
    for(AztRoot *p=azt_roots[i];p;p=p->next)if(p->rs==rs&&azmeta_live(p->life))return p;
    if(!insert)return NULL;
    if(azt_root_used>=AZT_ROOTS){azt_overflow();return NULL;}
    AzmetaLife *life=azmeta_root_attach(rs);
    AztRoot *p=life?(AztRoot *)calloc(1,sizeof(*p)):NULL;
    if(!p){azmeta_drop(life);azt_overflow_at("root_identity_or_allocation");return NULL;}
    p->rs=rs;p->life=life;p->next=azt_roots[i];azt_roots[i]=p;++azt_root_used;
    return p;
}
static AztRoot *azt_bound_root(const ListState *s,int compute){
    if(!s)return NULL;
    uint64_t id=compute?s->trace_compute_root_id:s->trace_graphics_root_id;
    if(!id)return NULL;
    AztRoot *r=azt_root_slot(compute?s->compute_rs:s->trace_graphics_rs,0);
    return r&&r->life->id==id?r:NULL;
}
static void azt_add_range(AztRoot *r,UINT root,UINT type,UINT n,UINT reg,UINT space,UINT start,UINT *next) {
    UINT offset=start==D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND?*next:start;
    if (offset==UINT_MAX || n==UINT_MAX || n>UINT_MAX-offset) {r->complete=0;*next=UINT_MAX;return;}
    *next=offset+n;
    if (type!=D3D12_DESCRIPTOR_RANGE_TYPE_SRV || !n) return;
    if (r->count>=AZT_RANGES || reg>UINT_MAX-n) {r->complete=0;return;}
    if(n>AZT_SCAN_LIMIT)r->complete=0;
    r->ranges[r->count++]=(AztRange){root,offset,n>AZT_SCAN_LIMIT?AZT_SCAN_LIMIT:n,reg,space};
}
static void sr_trace_root(ID3D12RootSignature *rs,const void *blob,SIZE_T bytes) {
    if (!sr_trace_enabled() || !rs || !blob || !bytes) return;
    typedef HRESULT(WINAPI *Deserializer)(LPCVOID,SIZE_T,REFIID,void **);
    HMODULE dll=GetModuleHandleW(L"d3d12.dll");
    Deserializer fn=dll?(Deserializer)(void *)GetProcAddress(dll,"D3D12CreateVersionedRootSignatureDeserializer"):NULL;
    ID3D12VersionedRootSignatureDeserializer *obj=NULL;
    if(!fn || FAILED(fn(blob,bytes,&IID_ID3D12VersionedRootSignatureDeserializer,(void **)&obj)) || !obj) return;
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *d=obj->lpVtbl->GetUnconvertedRootSignatureDesc(obj);
    if (!d) {obj->lpVtbl->Release(obj);return;}
    AztRoot v;memset(&v,0,sizeof(v));v.rs=rs;v.complete=1;
    if(d->Version==D3D_ROOT_SIGNATURE_VERSION_1_0) {
        const D3D12_ROOT_SIGNATURE_DESC *rd=&d->Desc_1_0;
        if(rd->NumParameters>32 || ((UINT)rd->Flags & 0x400u)) v.complete=0;
        v.table_layout_known=rd->NumParameters<=AZRB_TABLES&&!((UINT)rd->Flags&0xc00u);
        for(UINT i=0;i<rd->NumParameters && i<AZRB_TABLES;++i) {
            const D3D12_ROOT_PARAMETER *p=&rd->pParameters[i];
            if(p->ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
                v.tables_all|=azrb_bit(i);
                if(!p->DescriptorTable.NumDescriptorRanges)v.table_layout_known=0;
                else{
                    int sampler=p->DescriptorTable.pDescriptorRanges[0].RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                    if(sampler)v.sampler_tables|=azrb_bit(i);
                    for(UINT j=1;j<p->DescriptorTable.NumDescriptorRanges;++j)
                        if((p->DescriptorTable.pDescriptorRanges[j].RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER)!=sampler)v.table_layout_known=0;
                }
            }
            if(p->ParameterType!=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || (p->ShaderVisibility!=D3D12_SHADER_VISIBILITY_PIXEL && p->ShaderVisibility!=D3D12_SHADER_VISIBILITY_ALL)) continue;
            UINT next=0;
            for(UINT j=0;j<p->DescriptorTable.NumDescriptorRanges;++j) {
                const D3D12_DESCRIPTOR_RANGE *x=&p->DescriptorTable.pDescriptorRanges[j];
                azt_add_range(&v,i,x->RangeType,x->NumDescriptors,x->BaseShaderRegister,x->RegisterSpace,x->OffsetInDescriptorsFromTableStart,&next);
            }
        }
    } else if(d->Version==D3D_ROOT_SIGNATURE_VERSION_1_1) {
        const D3D12_ROOT_SIGNATURE_DESC1 *rd=&d->Desc_1_1;
        if(rd->NumParameters>32 || ((UINT)rd->Flags & 0x400u)) v.complete=0;
        v.table_layout_known=rd->NumParameters<=AZRB_TABLES&&!((UINT)rd->Flags&0xc00u);
        for(UINT i=0;i<rd->NumParameters && i<AZRB_TABLES;++i) {
            const D3D12_ROOT_PARAMETER1 *p=&rd->pParameters[i];
            if(p->ParameterType==D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
                v.tables_all|=azrb_bit(i);
                if(!p->DescriptorTable.NumDescriptorRanges)v.table_layout_known=0;
                else{
                    int sampler=p->DescriptorTable.pDescriptorRanges[0].RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
                    if(sampler)v.sampler_tables|=azrb_bit(i);
                    for(UINT j=1;j<p->DescriptorTable.NumDescriptorRanges;++j)
                        if((p->DescriptorTable.pDescriptorRanges[j].RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER)!=sampler)v.table_layout_known=0;
                }
            }
            if(p->ParameterType!=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE || (p->ShaderVisibility!=D3D12_SHADER_VISIBILITY_PIXEL && p->ShaderVisibility!=D3D12_SHADER_VISIBILITY_ALL)) continue;
            UINT next=0;
            for(UINT j=0;j<p->DescriptorTable.NumDescriptorRanges;++j) {
                const D3D12_DESCRIPTOR_RANGE1 *x=&p->DescriptorTable.pDescriptorRanges[j];
                azt_add_range(&v,i,x->RangeType,x->NumDescriptors,x->BaseShaderRegister,x->RegisterSpace,x->OffsetInDescriptorsFromTableStart,&next);
            }
        }
    } else v.complete=0;
    obj->lpVtbl->Release(obj);
    AcquireSRWLockExclusive(&azt_lock);
    AztRoot *r=azt_root_slot(rs,1);if(r){v.life=r->life;v.next=r->next;v.schema=r->schema;v.schema_bytes=r->schema_bytes;*r=v;}
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Object-owned PSO metadata, like the root evidence stored as private data.
   The old address table retained every dead PSO and could poison all SR on
   a 32-probe collision, even below its nominal 8192 entries. The current
   bound object's immutable record is the authority, not a cached address.
   No extra reference to a game PSO or root is retained by this metadata.
   Callers read only their current observed PSO while recording commands. */
static const GUID azc_pso_key={0x4247071d,0x5e8f,0x4cd6,{0x93,0x12,0x31,0x5a,0x26,0xb2,0x43,0xe1}};
static uint64_t azc_pso_serial;
enum { AZT_PSO_ABSENT, AZT_PSO_INVALID, AZT_PSO_LIVE };
static int azt_pso_read(ID3D12PipelineState *actual,AztPso *out){
    if(!actual)return AZT_PSO_ABSENT;
    AztPso v={0};UINT bytes=(UINT)sizeof(v);
    HRESULT hr=actual->lpVtbl->GetPrivateData(actual,&azc_pso_key,&bytes,&v);
    if(hr==DXGI_ERROR_NOT_FOUND)return AZT_PSO_ABSENT;
    if(FAILED(hr))return AZT_PSO_INVALID;
    if(bytes!=sizeof(v)||v.pso!=actual||!v.object_stamp)return AZT_PSO_INVALID;
    *out=v;return AZT_PSO_LIVE;
}
static AztPso *azt_pso_get(ID3D12PipelineState *actual,AztPso *out){
    return azt_pso_read(actual,out)==AZT_PSO_LIVE?out:NULL;
}
/* Require the same observed root lifetime, not merely the same address. */
static int azt_pso_root_matches(const AztPso *p,const ListState *s){
    return p&&s&&p->rs==s->trace_graphics_rs&&p->root_id&&p->root_id==s->trace_graphics_root_id&&azt_bound_root(s,0)!=NULL;
}
/* Called under exclusive tracker lock. A real failure to publish metadata
   remains a coverage failure; no global capacity/eviction failure exists. */
static void azt_pso_store(AztPso *v){
    AztRoot *r=azt_root_slot(v->rs,0);
    v->root_id=r?r->life->id:0;
    v->object_stamp=++azc_pso_serial;
    if(!v->object_stamp||FAILED(v->pso->lpVtbl->SetPrivateData(v->pso,&azc_pso_key,(UINT)sizeof(*v),v))){
        azt_overflow_at("pso_private_data");
    }
}
static void sr_trace_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d,ID3D12PipelineState *pso,unsigned origin) {
    if(!sr_trace_enabled() || !d || !pso)return;
    AztPso v;memset(&v,0,sizeof(v));v.pso=pso;v.rs=d->pRootSignature;v.origin=origin;
    if(d->PS.BytecodeLength>=20 && d->PS.pShaderBytecode && !memcmp(d->PS.pShaderBytecode,"DXBC",4)) memcpy(v.hash,(const BYTE *)d->PS.pShaderBytecode+4,16);
    if(d->VS.BytecodeLength>=20 && d->VS.pShaderBytecode && !memcmp(d->VS.pShaderBytecode,"DXBC",4)) memcpy(v.vs_hash,(const BYTE *)d->VS.pShaderBytecode+4,16);
    const D3D12_RENDER_TARGET_BLEND_DESC *b=&d->BlendState.RenderTarget[0];
    v.blend_enabled=b->BlendEnable;
    v.depth_enabled=d->DepthStencilState.DepthEnable;
    v.color_write_mask=b->RenderTargetWriteMask;
    v.pure_candidate=d->NumRenderTargets==1 && d->RTVFormats[0]==DXGI_FORMAT_R11G11B10_FLOAT && d->DSVFormat==DXGI_FORMAT_UNKNOWN &&
        !d->DepthStencilState.DepthEnable && !d->DepthStencilState.StencilEnable && !b->BlendEnable && !b->LogicOpEnable &&
        b->RenderTargetWriteMask==D3D12_COLOR_WRITE_ENABLE_ALL && !d->BlendState.AlphaToCoverageEnable && d->SampleMask==UINT_MAX &&
        d->SampleDesc.Count==1 && d->SampleDesc.Quality==0 && d->PrimitiveTopologyType==D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE &&
        d->RasterizerState.FillMode==D3D12_FILL_MODE_SOLID && !d->StreamOutput.NumEntries &&
        !d->GS.BytecodeLength && !d->HS.BytecodeLength && !d->DS.BytecodeLength;
    AcquireSRWLockExclusive(&azt_lock);
    azt_pso_store(&v);ReleaseSRWLockExclusive(&azt_lock);
}
/* All unlinking and reuse is under the exclusive tracker lock. The pool
   stays bounded, but a busy bucket can use any free slot. */
static void azt_state_retire(AztState **link) {
    AztState *entry = *link;
    AztLifetime *life = entry->life;
    if(life->retired_qpc >= azt_state_last_retired_qpc) {
        azt_state_last_retired_qpc = life->retired_qpc;
        azt_state_last_retired_address = (uintptr_t)entry->res;
        azt_state_last_retired_identity = life->identity;
    }
    *link = entry->next;
    memset(entry, 0, sizeof(*entry));
    entry->next = azt_state_free;
    azt_state_free = entry;
    --azt_state_used;
    ++azt_state_reclaimed;
    azt_life_drop(life);
}

static void azt_state_reclaim_pool(void) {
    LONG64 retired = InterlockedCompareExchange64(&azt_life_retired, 0, 0);
    if(retired == azt_state_last_sweep_retired) return;
    azt_state_last_sweep_retired = retired;
    for(unsigned i = 0; i < AZT_STATES; ++i) {
        AztState **link = &azt_state_buckets[i];
        while(*link) {
            if(azt_life_live((*link)->life)) link = &(*link)->next;
            else azt_state_retire(link);
        }
    }
}

static void azt_state_failure(ID3D12Resource *res, AztLifetime *life, unsigned probes, const char *reason,
                              ID3D12GraphicsCommandList *cl, unsigned long long recording) {
    static unsigned reports;
    if(reports < 8u) {
        ++reports;
        log_msg("SR STATE INSERT_FAIL reason=%s resolve=%llu recording=%llu list=%p resource=%p identity=%llu probes=%u used=%u capacity=%u peak=%u maxProbe=%u reclaimed=%u observedCreated=%llu observedRetired=%llu lastRetired=%p lastRetiredId=%llu lastRetiredQpc=%lld qpc=%lld",
            reason, azt_frame, recording, (void *)cl, (void *)res, life ? life->identity : 0,
            probes, azt_state_used, AZT_STATES, azt_state_peak, azt_state_max_probe, azt_state_reclaimed,
            azt_life_created, (unsigned long long)InterlockedCompareExchange64(&azt_life_retired, 0, 0),
            (void *)azt_state_last_retired_address, azt_state_last_retired_identity, azt_state_last_retired_qpc, azt_life_qpc());
    }
    azt_overflow_at("azt_state");
}

static AztState *azt_state_impl(ID3D12Resource *res, int insert, ID3D12GraphicsCommandList *cl, unsigned long long recording) {
    if(!res) return NULL;
    /* Readers have a saved address, which may no longer name a COM object. */
    AztLifetime *life = insert ? azt_life_get(res) : NULL;
    if(insert && !life) {
        azt_state_failure(res, NULL, 0, "identity_unknown", cl, recording);
        return NULL;
    }

    unsigned bucket = azt_hashptr((UINT64)(uintptr_t)res, AZT_STATES - 1);
    AztState **link = &azt_state_buckets[bucket];
    unsigned probes = 0;
    while(*link) {
        AztState *entry = *link;
        ++probes;
        int live = azt_life_live(entry->life);
        if(!live && insert) {
            azt_state_retire(link);
            continue;
        }
        if(live && entry->res == res) {
            if(!insert) return entry;
            if(probes > azt_state_max_probe) azt_state_max_probe = probes;
            int same_lifetime = entry->life == life;
            if(!same_lifetime) azt_state_failure(res, life, probes, "live_identity_conflict", cl, recording);
            azt_life_drop(life);
            return same_lifetime ? entry : NULL;
        }
        link = &entry->next;
    }
    if(!insert) return NULL;
    if(probes > azt_state_max_probe) azt_state_max_probe = probes;

    if(!azt_state_free && azt_state_allocated == AZT_STATES) azt_state_reclaim_pool();
    AztState *entry;
    if(azt_state_free) {
        entry = azt_state_free;
        azt_state_free = entry->next;
    } else if(azt_state_allocated < AZT_STATES) {
        entry = &azt_states[azt_state_allocated++];
    } else {
        azt_state_failure(res, life, probes, "capacity", cl, recording);
        azt_life_drop(life);
        return NULL;
    }
    entry->res = res;
    entry->life = life;
    entry->next = azt_state_buckets[bucket];
    azt_state_buckets[bucket] = entry;
    if(++azt_state_used > azt_state_peak) azt_state_peak = azt_state_used;
    return entry;
}
static AztState *azt_state(ID3D12Resource *res,int insert){
    return azt_state_impl(res,insert,NULL,0);
}
static AztState *azt_state_for_desc(const AztDesc *d){
    if(!d||!d->res||!azt_life_live(d->life))return NULL;
    AztState *p=azt_state(d->res,0);
    return p&&p->life==d->life?p:NULL;
}
/* Called only at a successful native API boundary with a live object. */
static void azc_scene_begin(ID3D12GraphicsCommandList *cl,ListState *s,ID3D12Resource *scene){
    if(!azc_scene_enabled||!s||!s->trace_recording_id||!scene)return;
    AcquireSRWLockExclusive(&azt_lock);
    if(azt_pending.scene==scene&&azt_pending.list==cl&&!azt_incomplete){
        AztLifetime *life=azt_life_get(scene);
        azc_begin(&azc_scene,azt_frame,(uintptr_t)cl,s->trace_recording_id,(uintptr_t)scene,life?life->identity:0);
        azt_life_drop(life);
        azt_update_draw_watch_locked();
    }
    ReleaseSRWLockExclusive(&azt_lock);
}
static int azc_texture(const D3D12_RESOURCE_DESC *d){
    /* No UAV/simultaneous access or multisampled/array/mipped content:
       unknown shader writes or resolve transformations are not copies. */
    return d->Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&d->Format==DXGI_FORMAT_R11G11B10_FLOAT&&
        d->Width&&d->Height&&d->DepthOrArraySize==1&&d->MipLevels==1&&d->SampleDesc.Count==1&&!d->SampleDesc.Quality&&
        !(d->Flags&(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS));
}
static void azc_scene_copy(ID3D12GraphicsCommandList *cl,ListState *s,ID3D12Resource *dst,ID3D12Resource *src,
                           int full,UINT64 box_w,UINT box_h,UINT box_d){
    if(!azc_scene_enabled||!s||!src||!dst||src==dst||!s->trace_bindings_known||s->trace_bindings_uncertain||s->trace_predicated)return;
    AcquireSRWLockExclusive(&azt_lock);
    if(azt_incomplete||!azt_pending.unmodified||!azc_record(&azc_scene,azt_frame,(uintptr_t)cl,s->trace_recording_id)||
       !azc_member(&azc_scene,(uintptr_t)src))goto done;
    AztState *a=azt_state(src,0),*b=azt_state(dst,0);
    if(!a||!b||!a->known||!b->known||a->list!=cl||b->list!=cl||
       a->recording!=s->trace_recording_id||b->recording!=s->trace_recording_id||
       a->state!=D3D12_RESOURCE_STATE_COPY_SOURCE||b->state!=D3D12_RESOURCE_STATE_COPY_DEST||
       !azt_life_live(a->life)||!azt_life_live(b->life))goto done;
    D3D12_RESOURCE_DESC x,y;src->lpVtbl->GetDesc(src,&x);dst->lpVtbl->GetDesc(dst,&y);
    int complete=full&&azc_texture(&x)&&azc_texture(&y)&&x.Width==y.Width&&x.Height==y.Height&&x.Layout==y.Layout&&
        (!box_w||(box_w==x.Width&&box_h==x.Height&&box_d==1));
    if(azc_copy(&azc_scene,azt_frame,(uintptr_t)cl,s->trace_recording_id,(uintptr_t)src,a->life->identity,
                (uintptr_t)dst,b->life->identity,complete)){
        static unsigned rows;
        if(rows<32u){++rows;log_msg("SR SCENE_COPY_PROOF resolve=%llu recording=%llu src=%p srcId=%llu dst=%p dstId=%llu complete=1 sameRecording=1 recordedOnly=1",
            azt_frame,s->trace_recording_id,(void *)src,a->life->identity,(void *)dst,b->life->identity);}
    }
    azt_update_draw_watch_locked();
done:
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Called under azt_lock both at candidate selection and replay preflight. */
static int azc_input_locked(ID3D12GraphicsCommandList *cl,const ListState *s,const AztDesc *d,uint64_t resolve){
    if(!azc_scene_enabled||!s||!s->trace_bindings_known||s->trace_bindings_uncertain||s->trace_predicated||!d||!d->res||!d->simple||!azt_life_live(d->life)||azt_incomplete||
       !azt_pending.unmodified||!azc_texture(&d->desc)||d->format!=DXGI_FORMAT_R11G11B10_FLOAT||
       !azc_alias(&azc_scene,resolve,(uintptr_t)cl,s->trace_recording_id,(uintptr_t)d->res,d->life->identity))return 0;
    AztState *a=azt_state_for_desc(d);
    return a&&a->known&&a->list==cl&&a->recording==s->trace_recording_id&&
        (a->state==D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE||
         a->state==(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
}
static void sr_trace_barriers(ID3D12GraphicsCommandList *cl,ListState *s,UINT n,const D3D12_RESOURCE_BARRIER *b) {
    if(!sr_trace_enabled() || !b || !s)return;
    AcquireSRWLockExclusive(&azt_lock);
    if(!s->trace_recording_id) s->trace_recording_id=++azt_generation;
    for(UINT i=0;i<n;++i){
        if(b[i].Type==D3D12_RESOURCE_BARRIER_TYPE_ALIASING){
            {unsigned was=azbk.valid;
            azbk_barrier(&azbk,(uintptr_t)cl,(uintptr_t)b[i].Aliasing.pResourceBefore,1,0,1);
            azbk_barrier(&azbk,(uintptr_t)cl,(uintptr_t)b[i].Aliasing.pResourceAfter,1,0,1);
            if(was&&!azbk.valid)log_msg("SR BOKEH_LINEAGE_INVALID resolve=%llu recording=%llu reason=%s before=%p after=%p",azt_frame,s->trace_recording_id,azbk.reason,(void *)b[i].Aliasing.pResourceBefore,(void *)b[i].Aliasing.pResourceAfter);}
            if(azc_scene.active){azc_write(&azc_scene,(uintptr_t)b[i].Aliasing.pResourceBefore);azc_write(&azc_scene,(uintptr_t)b[i].Aliasing.pResourceAfter);}
            if(azt_pending.scene && (!b[i].Aliasing.pResourceAfter || b[i].Aliasing.pResourceAfter==azt_pending.scene || b[i].Aliasing.pResourceBefore==azt_pending.scene))azt_pending.unmodified=0;
            if(b[i].Aliasing.pResourceAfter){AztState *a=azt_state(b[i].Aliasing.pResourceAfter,0);if(a)a->known=0;}
            else for(unsigned j=0;j<AZT_STATES;++j)azt_states[j].known=0;
            continue;
        }
        if(b[i].Type!=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || !b[i].Transition.pResource)continue;
        ID3D12Resource *res=b[i].Transition.pResource;
        {
            const D3D12_RESOURCE_STATES writes=D3D12_RESOURCE_STATE_RENDER_TARGET|D3D12_RESOURCE_STATE_UNORDERED_ACCESS|
                D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_RESOLVE_DEST|D3D12_RESOURCE_STATE_DEPTH_WRITE|D3D12_RESOURCE_STATE_STREAM_OUT;
            D3D12_RESOURCE_STATES w=b[i].Transition.StateAfter&writes;
            unsigned was=azbk.valid;
            azbk_barrier(&azbk,(uintptr_t)cl,(uintptr_t)res,w!=0,
                (w&~(D3D12_RESOURCE_STATE_RENDER_TARGET|D3D12_RESOURCE_STATE_UNORDERED_ACCESS))==0,0);
            if(was&&!azbk.valid)log_msg("SR BOKEH_LINEAGE_INVALID resolve=%llu recording=%llu reason=%s resource=%p stateAfter=0x%x",azt_frame,s->trace_recording_id,azbk.reason,(void *)res,(unsigned)b[i].Transition.StateAfter);
        }
        AztState *a=azt_state_impl(res,1,cl,s->trace_recording_id);
        if(a){a->known=b[i].Flags==D3D12_RESOURCE_BARRIER_FLAG_NONE && (b[i].Transition.Subresource==D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES || b[i].Transition.Subresource==0);a->state=b[i].Transition.StateAfter;a->list=cl;a->recording=s->trace_recording_id;}
        if(b[i].Transition.StateAfter & (D3D12_RESOURCE_STATE_RENDER_TARGET|D3D12_RESOURCE_STATE_UNORDERED_ACCESS|D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_RESOLVE_DEST)){
            if(res==azt_pending.scene)azt_pending.unmodified=0;
            if(azc_scene.active)azc_write(&azc_scene,(uintptr_t)res);
        }
    }
    azt_update_draw_watch_locked();
    ReleaseSRWLockExclusive(&azt_lock);
}
static void sr_trace_write(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst) {
    if(!sr_trace_enabled() || !InterlockedCompareExchange(&azt_hazard_live_flag,0,0))return;
    AcquireSRWLockExclusive(&azt_lock);
    if(azt_pending.scene && ((dst && dst==azt_pending.scene) || (!dst && cl==azt_pending.list)))azt_pending.unmodified=0;
    if(azc_scene.active)azc_write(&azc_scene,(uintptr_t)dst);
    azt_update_draw_watch_locked();
    ReleaseSRWLockExclusive(&azt_lock);
}
static void sr_trace_reset(ID3D12GraphicsCommandList *cl) {
    if(!sr_trace_enabled())return;
    AcquireSRWLockExclusive(&azt_lock);
    int missed=azt_pending.list==cl && azt_pending.output && !azt_pending.copied && dlss_sr_mode()==AZSR_ROUTE;
    if(missed)azt_note_miss();
    if(azt_pending.list==cl){memset(&azt_pending,0,sizeof(azt_pending));}
    if(azc_scene.list==(uintptr_t)cl)memset(&azc_scene,0,sizeof(azc_scene));
    azt_update_draw_watch_locked();
    ReleaseSRWLockExclusive(&azt_lock);
    if(missed)dlss_sr_route_result(0);
}
static void sr_trace_begin_resolve(void) {
    if(!sr_trace_enabled())return;
    int missed=0;
    AcquireSRWLockExclusive(&azt_lock);
    missed=azt_pending.output && !azt_pending.copied && dlss_sr_mode()==AZSR_ROUTE;
    if(missed)azt_note_miss();
    if(missed && azt_budget){--azt_budget;log_msg("SR ROUTE MISS frame=%llu: no verified consumer; original draw retained",azt_pending.frame);}
    memset(&azt_pending,0,sizeof(azt_pending));
    if(azc_scene.active)memset(&azc_scene,0,sizeof(azc_scene));
    azt_update_draw_watch_locked();
    ReleaseSRWLockExclusive(&azt_lock);
    if(missed)dlss_sr_route_result(0);
}
static void sr_trace_resolved(ID3D12GraphicsCommandList *cl,ID3D12Resource *scene,ID3D12Resource *output) {
    if(!sr_trace_enabled() || !scene)return;
    AcquireSRWLockExclusive(&azt_lock);
    azt_pending.list=cl;azt_pending.scene=scene;azt_pending.output=output;
    azt_pending.frame=++azt_frame;azt_pending.unmodified=1;azt_pending.copied=0;
    if(dlss_sr_debug_mode()) {
        azdbg_scene_identity=(uintptr_t)scene; azdbg_scene_list=(uintptr_t)cl;
        if(azdbg.active && !azdebug_resolve(&azdbg)) azdbg_finish_locked("resolve_limit");
        if(azdbg.active)log_msg("DEBUG RESOLVE_RESOURCE id=%u resolve=%llu scene=%p list=%p identityOnly=1",azdbg.id,azt_frame,(void *)scene,(void *)cl);
    }
    if(azt_resolve_logs){--azt_resolve_logs;D3D12_RESOURCE_DESC sd;scene->lpVtbl->GetDesc(scene,&sd);
        log_msg("SR TRACE RESOLVE frame=%llu list=%p scene=%ux%u format=%d evaluated=%d",azt_pending.frame,(void *)cl,(UINT)sd.Width,sd.Height,(int)sd.Format,output!=NULL);}
    azt_update_draw_watch_locked();
    ReleaseSRWLockExclusive(&azt_lock);
}
static int azt_full_texture(const D3D12_RESOURCE_DESC *d) {
    return d->Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && d->DepthOrArraySize==1 && d->MipLevels==1 &&
        d->SampleDesc.Count==1 && !d->SampleDesc.Quality && d->Format==DXGI_FORMAT_R11G11B10_FLOAT;
}
static AztDesc *azt_bound_srv(ListState *s,const AztRange *r,UINT k) {
    if(r->root>=AZRB_TABLES||!(s->trace_tables_mask&azrb_bit(r->root)))return NULL;
    for(UINT i=0;i<s->num_heaps;++i){
        AztHeap *h=azt_bound_heap(s,i);uintptr_t cpu;
        if(!h || h->type!=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV || !azroute_descriptor_cpu(s->tables[r->root].ptr,h->gpu,h->cpu,h->inc,h->count,r->offset+k,&cpu))continue;
        return azt_slot(h,(SIZE_T)cpu,0);
    }
    return NULL;
}
/* Returns 1 only if this exact original draw is replaced with a same-size copy.
   A recorded bound SRV is evidence of binding, not evidence the shader samples it. */
static int sr_trace_draw(ID3D12GraphicsCommandList *cl,ListState *s,UINT count,UINT instances,int role,int start_zero,int compact_owned) {
    if(!sr_trace_enabled() || !s)return 0;
    if(!InterlockedCompareExchange(&azt_pending_scene_flag,0,0))return 0;
    if(!InterlockedCompareExchange(&azt_hazard_live_flag,0,0) &&
       ((dlss_sr_debug_mode() && !InterlockedCompareExchange(&azdbg_active_flag,0,0)) ||
        (dlss_sr_mode()!=AZSR_ROUTE && compact_owned)))return 0;
    AcquireSRWLockExclusive(&azt_lock);
    if(!azt_pending.scene){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    const AzSRMode mode=dlss_sr_mode();
    AztDesc *target=NULL;
    if(s->num_rtv==1)target=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    /* Required scene write observation precedes optional consumer discovery.
       A compact log, exhausted log budget or non-consumer role cannot hide a
       scene write. The dirty bit is monotonic until the next resolve. */
    if(azt_pending.unmodified){
        if(s->num_rtv==1){
            if(!target || !target->res || target->res==azt_pending.scene)azt_pending.unmodified=0;
        }else if(s->num_rtv>1 && s->rtv_single)azt_pending.unmodified=0;
        else for(UINT i=0;i<s->num_rtv;++i){
            SIZE_T h=s->rtv[i].ptr;AztDesc *t=azt_slot(azt_heap_for_cpu(h,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),h,0);
            if(!t || !t->res || t->res==azt_pending.scene){azt_pending.unmodified=0;break;}
        }
    }
    if(azc_scene.active&&!azc_scene.poisoned){
        if(s->num_rtv>8||s->num_rtv==0||(s->num_rtv>1&&s->rtv_single))azc_write(&azc_scene,0);
        else for(UINT i=0;i<s->num_rtv;++i){
            SIZE_T h=s->rtv[i].ptr;
            AztDesc *t=s->num_rtv==1?target:azt_slot(azt_heap_for_cpu(h,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),h,0);
            azc_write(&azc_scene,t?(uintptr_t)t->res:0);
        }
    }
    azt_update_draw_watch_locked();
    /* Compact owned preview skips only the expensive generic SRV scan.
       Confirmed AZSR_ROUTE retains its original functional gate even with
       compact telemetry or zero remaining log records. */
    if((dlss_sr_debug_mode() && !azdbg.active) ||
       (mode!=AZSR_ROUTE && (compact_owned || !azt_budget))){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    if(role!=ROLE_NONE || !s->trace_graphics_rs || !s->pso){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);AztRoot *r=azt_bound_root(s,0);
    if(!p || !r){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    int matched=0;UINT reg=0,space=0,root=0;AztDesc *source=NULL;
    for(UINT i=0;i<r->count;++i){const AztRange *x=&r->ranges[i];for(UINT k=0;k<x->count;++k){AztDesc *d=azt_bound_srv(s,x,k);if(!d || d->res!=azt_pending.scene)continue;
        if(!matched || (x->reg+k==azt_reg && x->space==azt_space)){reg=x->reg+k;space=x->space;root=x->root;source=d;}
        ++matched;
    }}
    if(!matched){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    AzSRSize size={target?(UINT)target->desc.Width:0,target?target->desc.Height:0};
    AzSRSize vp={0,0};int full=0;
    if(s->num_vp==1 && s->num_sc==1 && s->vp[0].Width>0 && s->vp[0].Height>0 && s->vp[0].Width<=16384 && s->vp[0].Height<=16384){
        vp=(AzSRSize){(UINT)s->vp[0].Width,(UINT)s->vp[0].Height};
        full=s->vp[0].TopLeftX==0 && s->vp[0].TopLeftY==0 && s->vp[0].Width==(float)vp.w && s->vp[0].Height==(float)vp.h &&
            s->sc[0].left==0 && s->sc[0].top==0 && s->sc[0].right==(LONG)vp.w && s->sc[0].bottom==(LONG)vp.h;
    }
    AztState *ts=azt_state_for_desc(target);
    int known_rt=ts&&ts->known&&ts->state==D3D12_RESOURCE_STATE_RENDER_TARGET&&ts->list==cl&&s->trace_recording_id&&ts->recording==s->trace_recording_id;
    if(azt_budget){--azt_budget;log_msg("SR CONSUMER frame=%llu list=%p same=%d hash=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx t%u space%u root=%u matches=%d target=%ux%u fmt=%d vp=%ux%u pureCandidate=%d stateRT=%d unchanged=%d layout=%d draw=%u/%u",
        azt_pending.frame,(void *)cl,cl==azt_pending.list,(unsigned long)p->hash[0],(unsigned long)p->hash[1],(unsigned long)p->hash[2],(unsigned long)p->hash[3],(unsigned long)p->vs_hash[0],(unsigned long)p->vs_hash[1],(unsigned long)p->vs_hash[2],(unsigned long)p->vs_hash[3],reg,space,root,matched,size.w,size.h,target?(int)target->format:0,vp.w,vp.h,p->pure_candidate,known_rt,azt_pending.unmodified,r->complete&&!azt_incomplete,count,instances);}
    if(dlss_sr_mode()!=AZSR_ROUTE || !azt_pending.output || azt_pending.copied || azt_disabled || azt_direct_count!=1 || !real_CopyResource){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    D3D12_RESOURCE_DESC out;azt_pending.output->lpVtbl->GetDesc(azt_pending.output,&out);
    AzSRSize os={(UINT)out.Width,out.Height};
    AzRouteGate gate={os,size,vp,azt_confirmed,1,cl==azt_pending.list,
        matched==1 && reg==azt_reg && space==azt_space && source && source->simple && source->format==DXGI_FORMAT_R11G11B10_FLOAT && azt_full_texture(&source->desc),
        !memcmp(p->hash,azt_hash,16)&&!memcmp(p->vs_hash,azt_vs_hash,16),r->complete && !azt_incomplete && azt_pso_root_matches(p,s),
        s->num_rtv==1&&!s->has_dsv,full,p->pure_candidate,target&&target->res&&target->simple&&target->res!=azt_pending.scene&&target->res!=azt_pending.output&&target->format==DXGI_FORMAT_R11G11B10_FLOAT&&azt_full_texture(&target->desc)&&azt_full_texture(&out)&&target->desc.Layout==out.Layout,
        known_rt,instances==1&&start_zero&&(count==3||count==6)&&s->trace_topology==D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST&&!s->trace_predicated&&!s->trace_queries&&!s->trace_query_unknown,azt_pending.unmodified,dlss_enabled()};
    if(!azroute_allow(gate)){ReleaseSRWLockExclusive(&azt_lock);return 0;}
    /* Only a verified pure scale draw can be replaced this way. The original
       command list, bindings and PSO are untouched; transitions are restored. */
    ID3D12Resource *dst=target->res,*src=azt_pending.output;
    hooks_transition(cl,dst,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_DEST);
    hooks_transition(cl,src,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE);
    real_CopyResource(cl,dst,src);
    hooks_transition(cl,src,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    hooks_transition(cl,dst,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_RENDER_TARGET);
    azt_pending.copied=1;azt_misses=0;
    dlss_sr_route_result(1);
    if(azt_copy_logs){--azt_copy_logs;log_msg("SR ROUTE COPIED frame=%llu %ux%u (verify final output and postprocessing)",azt_pending.frame,os.w,os.h);}
    ReleaseSRWLockExclusive(&azt_lock);
    return 1;
}
