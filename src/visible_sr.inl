/* Opt-in FH2 SDR output trial. Native draws always run first. Only the
   exact final PS/VS pair may be replayed into its original live RTV.
   The scene is full-resolution except where native HUD composition is
   retained. No guessed alpha, no game heap writes, no Present takeover. */
#include "visible_merge_shader.h"
#include "native_ui_policy.h"
#include "native_ui_shader.h"
#define AZVIS_PSO_MAX 8
#include "preview_batch_policy.h"
#include "hdr_replay_policy.h"
static unsigned azvis_ms=10000u;
static int azvis_owned_session,azvis_lean_hdr,azvis_hud_precompute,azvis_hud_fast_path,azvis_native_ui;
static volatile LONG64 aznur_serial;
static int aznur_work_trace;
#define AZNUR_WORK_HISTORY 128u
typedef struct {uint64_t serial,recording,work;uintptr_t list,pso,dst,src;const char *method;} AznurWorkEvent;
static SRWLOCK aznur_work_lock=SRWLOCK_INIT;
static AznurWorkEvent aznur_work_history[AZNUR_WORK_HISTORY];
static void aznur_note_work_named(ListState *s,const char *method,ID3D12Resource *dst,ID3D12Resource *src){
    if(!azvis_native_ui)return;
    uint64_t serial=(uint64_t)InterlockedIncrement64(&aznur_serial);
    if(s)s->ui_work_serial=serial;
    if(!aznur_work_trace)return;
    AznurWorkEvent e={serial,s?s->trace_recording_id:0,s?s->trace_work_seq+1:0,
        s?(uintptr_t)s->list:0,s?(uintptr_t)s->pso:0,(uintptr_t)dst,(uintptr_t)src,method};
    AcquireSRWLockExclusive(&aznur_work_lock);
    AznurWorkEvent *slot=&aznur_work_history[serial%AZNUR_WORK_HISTORY];
    if(slot->serial<serial)*slot=e;
    ReleaseSRWLockExclusive(&aznur_work_lock);
}
/* Every observed native work event advances the opt-in serial; no extra
   tracking or atomics on the normal path. */
static void aznur_note_work(ListState *s){
    aznur_note_work_named(s,"unclassified",NULL,NULL);
}
static uint64_t aznur_current_serial(void){return (uint64_t)InterlockedCompareExchange64(&aznur_serial,0,0);}
typedef struct {
    AznurTail tail;
    uint64_t composite_serial;
    int sealed,prefix_ready,applied;
    ID3D12Resource *prefix,*black,*white,*composed;
    ID3D12DescriptorHeap *rtv;
} AznurFrame;
static void aznur_native_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *,ID3D12PipelineState *);

/* Startup-only: PSO RTV, pooled resource and SRV must use the same format.
   Never mutate this while recordings/resources can be live. */
static DXGI_FORMAT azvis_hud_overlay_format=DXGI_FORMAT_R32G32B32A32_FLOAT;
#define AZPV_CAPTURE_COUNT 2u
static int azvis_enabled,azvis_marker,azvis_hdr,azvis_hdr_live,azvis_hud_delta,azvis_fg_probe;
static volatile LONG azvis_chain_changed;
static SRWLOCK azvis_pso_lock=SRWLOCK_INIT;
static struct {ID3D12PipelineState *original,*merge,*scene,*direct,*hud_estimate,*hud_merge,*ui_combine;} azvis_psos[AZVIS_PSO_MAX];
static unsigned azvis_pso_count;
static AzrpDeferred *azvis_pending[AZVIS_PSO_MAX];
typedef struct {
    AzrpSurface sr;
    AznurFrame ui;
    ID3D12Resource *layers,*merged,*hdr_scene,*hud_overlay;
    ID3D12DescriptorHeap *rtv;
} AzvisReuse;
static uint64_t azvis_reuse_textures,azvis_reuse_heaps;
typedef struct {
    AzvisReuse *reuse;
    int enabled,pre_ready,composite_ready,routed,lean_candidate;
    ID3D12GraphicsCommandList *list;
    unsigned long long recording,composite_work;
    uintptr_t target_id;
    AznurFrame ui;
    AzrpSurface sr_surface;
    ID3D12Resource *layers,*merged,*probe_final,*hdr_scene,*fg_hudless,*hud_overlay;
    ID3D12DescriptorHeap *rtv,*heap;
} AzvisFrame;
static int azvis_owned_cutscene_sr;
static int azvis_sr_gate_locked(void){
    /* Managed play can route a proven SR scene before FG gameplay approval. */
    return azdbg.id==1||(azvis_owned_cutscene_sr&&azvis_owned_session&&azdbg.id==0&&!azdbg.active);
}
static int azvis_window_locked(void){
    return azvis_enabled&&azsl_sr_geometry_ready()&&!InterlockedCompareExchange(&azvis_chain_changed,0,0)&&azvis_sr_gate_locked()&&
        (dlss_sr_play_mode()?dlss_sr_play_available():
            (azvis_owned_session?dlss_owned_sr_active():GetTickCount64()-azdbg.started_ms<azvis_ms));
}
static void visible_init(void){
    azvis_owned_cutscene_sr=azsl_d61_env(L"FH2_OWNED_CUTSCENE_SR");
    if(azvis_owned_cutscene_sr)log_msg("SR CUTSCENE_GATE enabled=1 gameplayApprovalRequiredForFG=1 bokehDeltaGpuProven=%d",AZBK_DELTA_GPU_PROVEN);
    aznur_work_trace=azsl_d61_env(L"FH2_UI_TRACE");
    char b[8];DWORD n=GetEnvironmentVariableA("FH2_LEAN_HDR",b,sizeof(b));
    azvis_lean_hdr=n==1&&b[0]=='1';
    azvis_hud_precompute=azsl_d61_env(L"FH2_HUD_PRECOMPUTE");
    azvis_hud_fast_path=azvis_hud_precompute&&azsl_d61_env(L"FH2_HUD_DELTA_FAST_PATH");
    int compact_overlay=azvis_hud_precompute&&azsl_d61_env(L"FH2_HUD_PRECOMPUTE_FP16");
    if(compact_overlay&&g_device){
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support={0};support.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        const D3D12_FORMAT_SUPPORT1 required=D3D12_FORMAT_SUPPORT1_TEXTURE2D|D3D12_FORMAT_SUPPORT1_RENDER_TARGET|D3D12_FORMAT_SUPPORT1_SHADER_LOAD;
        if(SUCCEEDED(ID3D12Device_CheckFeatureSupport(g_device,D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support)))&&
           (support.Support1&required)==required)azvis_hud_overlay_format=support.Format;
    }
    if(azvis_hud_precompute)log_msg("SR HUD_PRECOMPUTE_CONFIG fastPath=%d fp16Requested=%d overlayFormat=%u",azvis_hud_fast_path,compact_overlay,(unsigned)azvis_hud_overlay_format);
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_VISIBLE_SR",b,sizeof(b));
    int requested=n==1&&b[0]=='1';
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_VISIBLE_HDR",b,sizeof(b));
    azvis_hdr=requested&&n==1&&b[0]=='1';
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_HDR_LIVE",b,sizeof(b));
    azvis_hdr_live=azvis_hdr&&n==1&&b[0]=='1';
    azvis_enabled=azrp_enabled&&azrp_sr_enabled&&requested;
    char hud[16]={0};DWORD hn=GetEnvironmentVariableA("AZIMUTH_SR_HUD",hud,sizeof(hud));
    azvis_hud_delta=hn==5&&!strcmp(hud,"delta");
    if(hn&&!(hn==6&&!strcmp(hud,"native"))&&!azvis_hud_delta){azvis_enabled=0;log_msg("VISIBLE HUD_INVALID nativeFallback=1");}
    if(azvis_hud_delta)log_msg("VISIBLE HUD_CONFIG mode=delta alpha=lower_bound_estimate nativeResolutionUI=0 experimental=1");
    UINT seconds=0;
    char play[2];DWORD pn=GetEnvironmentVariableA("FH2_OWNED_PLAY",play,sizeof(play));
    int owned_play=pn==1&&play[0]=='1';
    n=GetEnvironmentVariableA("FH2_OWNED_SESSION",b,sizeof(b));
    azvis_owned_session=azvis_enabled&&owned_play&&n==1&&b[0]=='1'&&!dlss_sr_play_mode();
    if(azt_env_uint("AZIMUTH_DEBUG_VISIBLE_SECONDS",&seconds))
        azvis_ms=owned_play?azvis_owned_play_duration_ms(seconds):azvis_duration_ms(seconds);
    if(requested)log_msg("VISIBLE CONFIG enabled=%d durationMs=%u mode=native_hud_region_retention sdr=%d hdr=%d hdrLive=%d presentVerified=0 swapchainRefs=0",azvis_enabled,azvis_ms,!azvis_hdr,azvis_hdr,azvis_hdr_live);
    if(azvis_owned_session)log_msg("VISIBLE OWNED_SESSION_CONFIG duration=process capture=0");
    azvis_native_ui=azvis_owned_session&&azvis_hdr_live&&azvis_hud_delta&&azvis_lean_hdr&&
        azsl_d61_env(L"FH2_NATIVE_UI_REPLAY");
    if(azvis_native_ui)log_msg("UI NATIVE_REPLAY_CONFIG outputResolution=1 suffixOnly=1 originalShaders=1 dualBackground=1 experimental=1");
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_FG_INPUT",b,sizeof(b));
    azvis_fg_probe=azvis_enabled&&!azp_native_sr()&&!dlss_sr_play_mode()&&n==1&&b[0]=='1';
    if(azvis_fg_probe)log_msg("FG INPUT_CONFIG groups=2 captureOnly=1 nativePresentUnchanged=1");
    n=GetEnvironmentVariableA("AZIMUTH_DEBUG_VISIBLE_MARKER",b,sizeof(b));
    azvis_marker=azvis_enabled&&n==1&&b[0]=='1';
    if(azvis_marker)log_msg("VISIBLE MARKER enabled=1 rect=32,32,80,80 pattern=white_border_magenta_cyan_black testOnly=1 stage=pre_native_final");
}
/* Caller owns the existing retired group boundary. These exact states are
   reached on successful routing only; unknown/partial groups release normally. */
static void visible_cache_retired(AzvisFrame *v,AzvisReuse *p){
    if(!v->routed||!p)return;
#define AZVIS_CACHE(dst,src) do{if(!(dst)&&(src)){(dst)=(src);(src)=NULL;}}while(0)
    AZVIS_CACHE(p->sr.image,v->sr_surface.image);
    AZVIS_CACHE(p->sr.rtv,v->sr_surface.rtv);
    AZVIS_CACHE(p->sr.srv,v->sr_surface.srv);
    AZVIS_CACHE(p->layers,v->layers);
    AZVIS_CACHE(p->merged,v->merged);
    AZVIS_CACHE(p->hdr_scene,v->hdr_scene);
    AZVIS_CACHE(p->hud_overlay,v->hud_overlay);
    AZVIS_CACHE(p->rtv,v->rtv);
    if(v->ui.prefix_ready&&v->ui.black&&v->ui.white&&v->ui.rtv&&!p->ui.prefix){
        p->ui=v->ui;memset(&v->ui,0,sizeof(v->ui));
    }
#undef AZVIS_CACHE
}
static void visible_release(AzvisFrame *v){
    if(v->ui.rtv)ID3D12DescriptorHeap_Release(v->ui.rtv);
    if(v->ui.prefix)ID3D12Resource_Release(v->ui.prefix);
    if(v->ui.black)ID3D12Resource_Release(v->ui.black);
    if(v->ui.white)ID3D12Resource_Release(v->ui.white);
    if(v->ui.composed)ID3D12Resource_Release(v->ui.composed);
    if(v->heap)ID3D12DescriptorHeap_Release(v->heap);
    if(v->rtv)ID3D12DescriptorHeap_Release(v->rtv);
    if(v->probe_final)ID3D12Resource_Release(v->probe_final);
    if(v->hdr_scene)ID3D12Resource_Release(v->hdr_scene);
    if(v->hud_overlay)ID3D12Resource_Release(v->hud_overlay);
    if(v->fg_hudless)ID3D12Resource_Release(v->fg_hudless);
    if(v->merged)ID3D12Resource_Release(v->merged);
    if(v->layers)ID3D12Resource_Release(v->layers);
    if(v->sr_surface.srv)ID3D12DescriptorHeap_Release(v->sr_surface.srv);
    if(v->sr_surface.rtv)ID3D12DescriptorHeap_Release(v->sr_surface.rtv);
    if(v->sr_surface.image)ID3D12Resource_Release(v->sr_surface.image);
    memset(v,0,sizeof(*v));
}
static int azvis_final_pair(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d){
    static const DWORD ps[]={0xa93721c4,0x5975a343,0x749f00dc,0xe74366c0};
    static const DWORD vs[]={0x79d0ca68,0x15da8827,0x24fc6096,0x35dd7508};
    static const DWORD hdr[]={0x577d52ef,0x933f3888,0x157f3b5e,0xe0935945};
    if(!d||!d->PS.pShaderBytecode||!d->VS.pShaderBytecode||d->PS.BytecodeLength<20||d->VS.BytecodeLength<20||
       memcmp((const BYTE *)d->VS.pShaderBytecode+4,vs,16))return 0;
    const BYTE *hash=(const BYTE *)d->PS.pShaderBytecode+4;
    return !memcmp(hash,ps,16)?1:!memcmp(hash,hdr,16)?2:0;
}
static void visible_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d,ID3D12PipelineState *pso){
    if(!azvis_enabled||!pso||!d)return;
    AztPso candidate;memset(&candidate,0,sizeof(candidate));
    if(azsd_hash(&d->PS,candidate.hash)&&azsd_hash(&d->VS,candidate.vs_hash)&&azsd_hud_candidate(&candidate)){
        const D3D12_RENDER_TARGET_BLEND_DESC *b=&d->BlendState.RenderTarget[0];
        const D3D12_DEPTH_STENCIL_DESC *ds=&d->DepthStencilState;
        log_msg("VISIBLE HUD_PSO pso=%p ps=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx blend=%d src=%d dst=%d op=%d srcAlpha=%d dstAlpha=%d opAlpha=%d writeMask=%u depth=%d depthWrite=%d depthFunc=%d stencil=%d stencilReadMask=%u stencilWriteMask=%u front=%d,%d,%d,%d back=%d,%d,%d,%d dsvFmt=%d samples=%u inputElements=%u",
            (void *)pso,(unsigned long)candidate.hash[0],(unsigned long)candidate.hash[1],(unsigned long)candidate.hash[2],(unsigned long)candidate.hash[3],
            (unsigned long)candidate.vs_hash[0],(unsigned long)candidate.vs_hash[1],(unsigned long)candidate.vs_hash[2],(unsigned long)candidate.vs_hash[3],
            b->BlendEnable,(int)b->SrcBlend,(int)b->DestBlend,(int)b->BlendOp,(int)b->SrcBlendAlpha,(int)b->DestBlendAlpha,(int)b->BlendOpAlpha,(unsigned)b->RenderTargetWriteMask,
            ds->DepthEnable,(int)ds->DepthWriteMask,(int)ds->DepthFunc,ds->StencilEnable,(unsigned)ds->StencilReadMask,(unsigned)ds->StencilWriteMask,
            (int)ds->FrontFace.StencilFailOp,(int)ds->FrontFace.StencilDepthFailOp,(int)ds->FrontFace.StencilPassOp,(int)ds->FrontFace.StencilFunc,
            (int)ds->BackFace.StencilFailOp,(int)ds->BackFace.StencilDepthFailOp,(int)ds->BackFace.StencilPassOp,(int)ds->BackFace.StencilFunc,
            (int)d->DSVFormat,d->SampleDesc.Count,d->InputLayout.NumElements);
    }
    if(azvis_native_ui)aznur_native_pso(d,pso);
    int pair=azvis_final_pair(d);
    if(pair!=(azvis_hdr?2:1))return;
    const D3D12_RENDER_TARGET_BLEND_DESC *b=&d->BlendState.RenderTarget[0];
    if(!d->pRootSignature||d->NumRenderTargets!=1||d->RTVFormats[0]!=DXGI_FORMAT_R10G10B10A2_UNORM||
       d->DSVFormat!=DXGI_FORMAT_UNKNOWN||d->DepthStencilState.DepthEnable||d->DepthStencilState.StencilEnable||
       b->BlendEnable||b->LogicOpEnable||b->RenderTargetWriteMask!=D3D12_COLOR_WRITE_ENABLE_ALL||
       d->BlendState.AlphaToCoverageEnable||d->SampleMask!=UINT_MAX||d->SampleDesc.Count!=1||d->SampleDesc.Quality||
       d->PrimitiveTopologyType!=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE||d->StreamOutput.NumEntries||
       d->GS.BytecodeLength||d->HS.BytecodeLength||d->DS.BytecodeLength||d->InputLayout.NumElements||
       d->RasterizerState.FillMode!=D3D12_FILL_MODE_SOLID){
        log_msg("VISIBLE PSO SKIP reason=unsupported_final_state");return;
    }
    AcquireSRWLockExclusive(&azvis_pso_lock);
    if(azrp_auto&&!azrp_ready()){
        if(!azrp_defer(azvis_pending,AZVIS_PSO_MAX,d,pso))log_msg("SR AUTO_PSO_SKIP role=final reason=copy_or_capacity");
        goto done;
    }
    for(unsigned i=0;i<azvis_pso_count;++i)if(azvis_psos[i].original==pso)goto done;
    if(azvis_pso_count>=AZVIS_PSO_MAX)goto done;
    ID3D12PipelineState *variants[5]={NULL,NULL,NULL,NULL,NULL};
    unsigned passes=pair==2?(azhdr_lean_candidate(azvis_lean_hdr,azvis_hdr,azvis_hud_delta,azvis_marker,azvis_hdr_live)?(azvis_hud_precompute?5u:3u):2u):1u;
    for(unsigned pass=0;pass<passes;++pass){
        char marked[sizeof(azvis_merge_hlsl)+448];
        int n=snprintf(marked,sizeof(marked),"#define AZVIS_MARKER %d\n#define AZVIS_SCENE %u\n#define AZVIS_DIRECT_INPUT %u\n#define AZVIS_HUD_PRECOMPUTE %u\n#define AZVIS_HUD_PRECOMPUTE_READ %u\n#define AZVIS_HUD_FAST_PATH %d\n#define AZVIS_HUD_DELTA %d\n#define AZVIS_RW %u\n#define AZVIS_RH %u\n#define AZVIS_OW %u\n#define AZVIS_OH %u\n%s",
            azvis_marker,pass==1,pass>=2,pass==3,pass==4,azvis_hud_fast_path,azvis_hud_delta,azrp_profile.rw,azrp_profile.rh,azrp_profile.ow,azrp_profile.oh,azvis_merge_hlsl);
        if(n<0||(size_t)n>=sizeof(marked))break;
        ID3DBlob *shader=compile(marked,"main","ps_5_0");
        if(!shader){log_msg("VISIBLE PSO SKIP reason=merge_compile pass=%u",pass);break;}
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc=*d;
        if(pass==3)desc.RTVFormats[0]=azvis_hud_overlay_format;
        desc.PS.pShaderBytecode=ID3D10Blob_GetBufferPointer(shader);desc.PS.BytecodeLength=ID3D10Blob_GetBufferSize(shader);
        desc.CachedPSO.pCachedBlob=NULL;desc.CachedPSO.CachedBlobSizeInBytes=0;
        HRESULT hr=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&variants[pass]);
        ID3D10Blob_Release(shader);
        if(FAILED(hr)||!variants[pass]){
            if(variants[pass]){ID3D12PipelineState_Release(variants[pass]);variants[pass]=NULL;}
            log_msg("VISIBLE PSO SKIP reason=merge_pso pass=%u hr=%08lx",pass,(unsigned long)hr);break;
        }
    }
    if(!variants[0]||(pair==2&&!variants[1])){
        if(variants[0])ID3D12PipelineState_Release(variants[0]);
        if(variants[1])ID3D12PipelineState_Release(variants[1]);
        goto done;
    }
    ID3D12PipelineState_AddRef(pso);unsigned i=azvis_pso_count++;
    azvis_psos[i].original=pso;azvis_psos[i].merge=variants[0];azvis_psos[i].scene=variants[1];azvis_psos[i].direct=variants[2];
    azvis_psos[i].hud_estimate=variants[3];azvis_psos[i].hud_merge=variants[4];
    if(azvis_native_ui&&pair==2&&variants[2]){
        ID3DBlob *code=compile(aznur_combine_hlsl,"main","ps_5_0");
        if(code){
            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc=*d;
            desc.PS.pShaderBytecode=ID3D10Blob_GetBufferPointer(code);
            desc.PS.BytecodeLength=ID3D10Blob_GetBufferSize(code);
            desc.CachedPSO.pCachedBlob=NULL;desc.CachedPSO.CachedBlobSizeInBytes=0;
            HRESULT hr=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&azvis_psos[i].ui_combine);
            if(FAILED(hr)&&azvis_psos[i].ui_combine){ID3D12PipelineState_Release(azvis_psos[i].ui_combine);azvis_psos[i].ui_combine=NULL;}
            ID3D10Blob_Release(code);
        }
        log_msg("UI NATIVE_FINAL_PSO ready=%d",azvis_psos[i].ui_combine!=NULL);
    }
    if(passes>=3)log_msg("SR LEAN_HDR_PSO original=%p ready=%d",(void *)pso,variants[2]!=NULL);
    if(passes==5)log_msg("SR HUD_PRECOMPUTE_PSO original=%p ready=%d",(void *)pso,variants[3]&&variants[4]);
    log_msg("VISIBLE PSO READY original=%p merge=%p native_final_lut=1 hdr=%d sceneMerge=%p",(void *)pso,(void *)variants[0],pair==2,(void *)variants[1]);
done: ReleaseSRWLockExclusive(&azvis_pso_lock);
}
static void azvis_accept_profile(void){
    AzrpDeferred *pending[AZVIS_PSO_MAX]={0};AcquireSRWLockExclusive(&azvis_pso_lock);
    memcpy(pending,azvis_pending,sizeof(pending));memset(azvis_pending,0,sizeof(azvis_pending));ReleaseSRWLockExclusive(&azvis_pso_lock);
    for(unsigned i=0;i<AZVIS_PSO_MAX;++i)if(pending[i]){
        visible_pso(&pending[i]->d,pending[i]->original);azrp_free_deferred(pending[i]);
    }
}
static int azvis_texture(ID3D12Resource *r,UINT w,UINT h){
    if(!r)return 0;
    D3D12_RESOURCE_DESC d;r->lpVtbl->GetDesc(r,&d);
    return d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&d.Width==w&&d.Height==h&&
        d.DepthOrArraySize==1&&d.MipLevels==1&&d.SampleDesc.Count==1&&!d.SampleDesc.Quality&&
        (d.Format==DXGI_FORMAT_R10G10B10A2_UNORM||d.Format==DXGI_FORMAT_R10G10B10A2_TYPELESS);
}
static ID3D12Resource *azvis_new_texture(UINT layers,D3D12_RESOURCE_FLAGS flags,D3D12_RESOURCE_STATES state){
    D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d={0};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=azrp_profile.ow;d.Height=azrp_profile.oh;
    d.DepthOrArraySize=(UINT16)layers;d.MipLevels=1;d.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
    d.SampleDesc.Count=1;d.Flags=flags;
    ID3D12Resource *r=NULL;
    if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&d,state,NULL,&IID_ID3D12Resource,(void **)&r)))return NULL;
    return r;
}
static ID3D12Resource *azvis_get_texture(ID3D12GraphicsCommandList *cl,ID3D12Resource **cache,UINT layers,D3D12_RESOURCE_FLAGS flags,D3D12_RESOURCE_STATES state){
    if(cache&&*cache){ID3D12Resource *p=*cache;*cache=NULL;hooks_transition(cl,p,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,state);++azvis_reuse_textures;return p;}
    return azvis_new_texture(layers,flags,state);
}
static ID3D12Resource *azvis_get_overlay(ID3D12GraphicsCommandList *cl,AzvisFrame *v){
    if(v->reuse&&v->reuse->hud_overlay){ID3D12Resource *p=v->reuse->hud_overlay;v->reuse->hud_overlay=NULL;hooks_transition(cl,p,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);++azvis_reuse_textures;return p;}
    D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d={0};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=azrp_profile.rw;d.Height=azrp_profile.rh;
    d.DepthOrArraySize=1;d.MipLevels=1;d.Format=azvis_hud_overlay_format;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ID3D12Resource *p=NULL;if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,NULL,&IID_ID3D12Resource,(void **)&p)))return NULL;return p;
}
static ID3D12DescriptorHeap *azvis_get_rtv(AzvisFrame *v,const D3D12_DESCRIPTOR_HEAP_DESC *hd){
    ID3D12DescriptorHeap *h=NULL;
    if(v->reuse&&v->reuse->rtv){
        D3D12_DESCRIPTOR_HEAP_DESC old;v->reuse->rtv->lpVtbl->GetDesc(v->reuse->rtv,&old);
        if(old.NumDescriptors>=hd->NumDescriptors){h=v->reuse->rtv;v->reuse->rtv=NULL;++azvis_reuse_heaps;return h;}
        ID3D12DescriptorHeap_Release(v->reuse->rtv);v->reuse->rtv=NULL;
    }
    if(!real_CreateDescriptorHeap||FAILED(real_CreateDescriptorHeap(g_device,hd,&IID_ID3D12DescriptorHeap,(void **)&h)))return NULL;
    return h;
}
static void azvis_copy_layer_state(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst,UINT layer,ID3D12Resource *src,D3D12_RESOURCE_STATES state){
    D3D12_TEXTURE_COPY_LOCATION a={0},b={0};
    a.pResource=dst;a.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;a.SubresourceIndex=layer;
    b.pResource=src;b.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;b.SubresourceIndex=0;
    hooks_transition(cl,src,state,D3D12_RESOURCE_STATE_COPY_SOURCE);
    real_CopyTextureRegion(cl,&a,0,0,0,&b,NULL);
    hooks_transition(cl,src,D3D12_RESOURCE_STATE_COPY_SOURCE,state);
}
static void azvis_copy_layer(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst,UINT layer,ID3D12Resource *src){
    azvis_copy_layer_state(cl,dst,layer,src,D3D12_RESOURCE_STATE_RENDER_TARGET);
}
static void visible_begin(AzvisFrame *v,ID3D12GraphicsCommandList *cl,ListState *s,ID3D12Resource *native,unsigned long long resolve,int live){
    if(!v->enabled||!real_CopyTextureRegion||!azvis_texture(native,azrp_profile.rw,azrp_profile.rh)||!azvis_texture(v->sr_surface.image,azrp_profile.ow,azrp_profile.oh)){
        log_msg("VISIBLE SKIP resolve=%llu stage=srpostfx reason=native_or_sr_surface",resolve);return;
    }
    v->lean_candidate=azhdr_lean_candidate(azvis_lean_hdr,azvis_hdr&&azvis_hdr_live,azvis_hud_delta,azvis_marker,live);
    if(!v->lean_candidate){
        v->layers=azvis_get_texture(cl,v->reuse?&v->reuse->layers:NULL,3,D3D12_RESOURCE_FLAG_NONE,D3D12_RESOURCE_STATE_COPY_DEST);
        if(!v->layers){log_msg("VISIBLE SKIP resolve=%llu stage=srpostfx reason=layer_allocation",resolve);return;}
        azvis_copy_layer(cl,v->layers,0,v->sr_surface.image);
        if(!azvis_hdr)azvis_copy_layer(cl,v->layers,1,native);
    }
    v->list=cl;v->recording=s->trace_recording_id;
    v->pre_ready=1;
    log_msg("VISIBLE SRPOSTFX_READY resolve=%llu list=%p recording=%llu scene=%p native=%p",resolve,(void *)cl,v->recording,(void *)v->sr_surface.image,(void *)native);
}
static void visible_composite(AzvisFrame *v,ID3D12GraphicsCommandList *cl,ListState *s,ID3D12Resource *native,unsigned long long resolve){
    if(!v->enabled||!v->pre_ready||v->list!=cl||v->recording!=s->trace_recording_id||!azvis_texture(native,azrp_profile.rw,azrp_profile.rh)){
        log_msg("VISIBLE SKIP resolve=%llu stage=composite reason=recording_or_native_surface expectedList=%p actualList=%p expectedRecording=%llu actualRecording=%llu pre=%d native=%p",resolve,(void *)v->list,(void *)cl,v->recording,s->trace_recording_id,v->pre_ready,(void *)native);return;
    }
    if(!azvis_hdr){
        azvis_copy_layer(cl,v->layers,2,native);
        hooks_transition(cl,v->layers,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    } /* HDR snapshots the current t0/t2 at the final draw instead. */
    v->composite_ready=1;v->composite_work=s->trace_work_seq;
    if(azvis_native_ui&&v->ui.prefix_ready&&
       aznur_contiguous(&v->ui.tail,s->trace_work_seq,s->ui_work_serial)&&
       s->ui_work_serial==aznur_current_serial()){
        v->ui.sealed=1;v->ui.composite_serial=s->ui_work_serial;
    }
    log_msg("VISIBLE HUD_INPUT_READY resolve=%llu list=%p recording=%llu native=%p",resolve,(void *)cl,v->recording,(void *)native);
}
/* Resolve only the original final shader's three declared bindings:
   PS t0 2D source, t1 1D curve, s0 linear clamp; no VS resources.
   Root private data also exists for layouts rejected by the 20-binding
   postfx policy. The original root signature and sampler stay native. */
typedef struct {UINT root,offset,mode;} AzvisReg;
static int azvis_reg(const AzrpRootEvidence *e,UINT type,UINT reg,AzvisReg *out){
    unsigned found=0;
    for(UINT i=0;i<e->rows;++i){
        const AzrpSchemaRow *x=&e->row[i];
        if(x->space||x->type!=type||!azrb_vis(x->visibility,AZRB_PS))continue;
        if(x->kind==AZRB_TABLE&&reg>=x->reg&&reg-x->reg<x->count){
            uint64_t offset=(uint64_t)x->offset+reg-x->reg;
            if(x->root>=e->parameters||offset>=UINT32_MAX)return 0;
            *out=(AzvisReg){x->root,(UINT)offset,AZRB_TABLE};++found;
        }else if(x->kind==AZRB_STATIC&&type==AZRB_SAMPLER&&x->reg==reg){
            *out=(AzvisReg){0,0,AZRB_STATIC};++found;
        }
    }
    return found==1;
}
static int azvis_table_span(const AzrpRootEvidence *e,UINT root,UINT *span){
    uint64_t n=0;
    for(UINT i=0;i<e->rows;++i){
        const AzrpSchemaRow *x=&e->row[i];
        if(x->kind!=AZRB_TABLE||x->root!=root)continue;
        if(x->type==AZRB_SAMPLER||!x->count||x->count==UINT_MAX||x->offset==UINT_MAX)return 0;
        uint64_t end=(uint64_t)x->offset+x->count;if(end>n)n=end;
    }
    if(!n||n>AZRB_HEAP_LIMIT)return 0;
    *span=(UINT)n;return 1;
}
static int azvis_final_bindings(ListState *s,ID3D12Resource *native,AzvisFrame *v,AzrpBindings *a,AzrpBindings *b,AzrpBindings *f,unsigned long long resolve){
    memset(a,0,sizeof(*a));memset(b,0,sizeof(*b));memset(f,0,sizeof(*f));
    unsigned passes=v->fg_hudless?3u:2u;
    AzrpRootEvidence e={0};
    if(!azrp_schema_bound(s,&e)||e.overflow||e.rows>AZRP_SCHEMA_ROWS||e.parameters>AZRB_TABLES||(e.flags&0xc00u)){
        log_msg("VISIBLE SKIP resolve=%llu stage=final reason=root_schema",resolve);return 0;
    }
    AzvisReg t0={0},t1={0},s0={0};UINT n0=0,n1=0;
    AcquireSRWLockShared(&azt_lock);
    int verbose=azdbg.active&&azdbg.observed<=AZPV_CAPTURE_COUNT;
    ReleaseSRWLockShared(&azt_lock);
    if(verbose){
        log_msg("VISIBLE FINAL_SCHEMA resolve=%llu root=%p parameters=%u rows=%u flags=0x%x",resolve,(void *)s->trace_graphics_rs,e.parameters,e.rows,e.flags);
        for(UINT i=0;i<e.rows;++i){const AzrpSchemaRow *x=&e.row[i];log_msg("VISIBLE FINAL_SCHEMA_ROW resolve=%llu index=%u vis=%u type=%u reg=%u space=%u count=%u offset=%u kind=%u",resolve,x->root,x->visibility,x->type,x->reg,x->space,x->count,x->offset,x->kind);}
    }
    int t0ok=azvis_reg(&e,AZRB_SRV,0,&t0)&&t0.mode==AZRB_TABLE;
    int t1ok=azvis_reg(&e,AZRB_SRV,1,&t1)&&t1.mode==AZRB_TABLE;
    int s0ok=azvis_reg(&e,AZRB_SAMPLER,0,&s0);
    int span0=t0ok&&azvis_table_span(&e,t0.root,&n0);
    int span1=t1ok&&(t0ok&&t0.root==t1.root?span0:azvis_table_span(&e,t1.root,&n1));
    int bounds=span0&&span1&&t0.offset<n0&&t1.offset<(t0.root==t1.root?n0:n1)&&
        !(t0.root==t1.root&&t0.offset==t1.offset)&&n0+n1<=AZRB_HEAP_LIMIT/passes;
    if(verbose||!t0ok||!t1ok||!s0ok||!bounds)
        log_msg("VISIBLE FINAL_LAYOUT resolve=%llu t0=%d t1=%d s0=%d span0=%d span1=%d bounds=%d root0=%u root1=%u samplerRoot=%u samplerMode=%u entries0=%u entries1=%u",resolve,t0ok,t1ok,s0ok,span0,span1,bounds,t0.root,t1.root,s0.root,s0.mode,n0,n1);
    if(!t0ok||!t1ok||!s0ok||!bounds){
        log_msg("VISIBLE SKIP resolve=%llu stage=final reason=final_required_layout",resolve);return 0;
    }
    int ok=0;const char *reason="restore";
    AcquireSRWLockExclusive(&azt_lock);
    AztRoot *gr=azt_bound_root(s,0),*cr=s->compute_rs?azt_bound_root(s,1):NULL;
    uint64_t gv=azrp_valid_tables(s,gr,s->trace_tables_mask,s->tables),cv=azrp_valid_tables(s,cr,s->trace_compute_mask,s->trace_compute_tables);
    int graphics=azrp_restore_ok(s,gr,s->trace_tables_mask,gv);
    int compute=s->compute_rs?azrp_restore_ok(s,cr,s->trace_compute_mask,cv):s->trace_bindings_known&&!s->trace_bindings_uncertain&&!s->trace_compute_mask;
    if(azt_incomplete||!graphics||!compute||!real_CreateDescriptorHeap||!real_SetComputeRootDescriptorTable||
       !real_CopyDescriptorsSimple||!real_CreateShaderResourceView||!azrp_shadow||!azrp_shadow_inc||s->num_heaps>2)goto done;
    if(!(gv&azrb_bit(t0.root))||!(gv&azrb_bit(t1.root))||(s0.mode==AZRB_TABLE&&!(gv&azrb_bit(s0.root)))){reason="unbound_final_tables";goto done;}
    AztHeap *original=NULL;int hi=-1;
    for(UINT i=0;i<s->num_heaps;++i){
        AztHeap *h=azt_bound_heap(s,i);
        if(h&&h->type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV){
            if(original){reason="multiple_heaps";goto done;}original=h;hi=(int)i;
        }
    }
    if(!original||original->inc!=azrp_shadow_inc){reason="resource_heap";goto done;}
    uintptr_t h0=0,h1=0;
    if(!azroute_descriptor_cpu(s->tables[t0.root].ptr,original->gpu,original->cpu,original->inc,original->count,t0.offset,&h0)||
       !azroute_descriptor_cpu(s->tables[t1.root].ptr,original->gpu,original->cpu,original->inc,original->count,t1.offset,&h1)){
        reason="final_descriptor_bounds";goto done;
    }
    AztDesc *scene=azt_slot(original,(SIZE_T)h0,0),*curve=azt_slot(original,(SIZE_T)h1,0);
    log_msg("VISIBLE FINAL_REQ resolve=%llu t0=%p expected=%p t0Fmt=%u t0Simple=%u curve=%p curveDim=%u curveWidth=%llu curveShadow=%d curveType=%u",resolve,scene?(void *)scene->res:NULL,(void *)native,scene?(unsigned)scene->format:0,scene?scene->simple:0,curve?(void *)curve->res:NULL,curve?(unsigned)curve->desc.Dimension:0,curve?(unsigned long long)curve->desc.Width:0,curve?curve->shadow_valid:0,curve?curve->shadow_type:0);
    if(!scene||scene->res!=native||!scene->simple||scene->format!=DXGI_FORMAT_R10G10B10A2_UNORM||
       !azrp_match_render(azrp_profile,scene->desc.Width,scene->desc.Height)){reason="final_t0_identity";goto done;}
    if(!curve||!curve->res||!curve->shadow_valid||!curve->shadow||curve->shadow_type!=AZRB_SRV||
       curve->desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE1D||!curve->desc.Width||curve->desc.DepthOrArraySize!=1){
        reason="native_curve_shadow";goto done;
    }
    UINT total=n0+n1,base1=t0.root==t1.root?0:n0;
    D3D12_DESCRIPTOR_HEAP_DESC hd={0};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=passes*total;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if(FAILED(real_CreateDescriptorHeap(g_device,&hd,&IID_ID3D12DescriptorHeap,(void **)&v->heap))||!v->heap){reason="final_heap_allocation";goto done;}
    D3D12_CPU_DESCRIPTOR_HANDLE cpu;D3D12_GPU_DESCRIPTOR_HANDLE gpu;
    v->heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(v->heap,&cpu);
    v->heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(v->heap,&gpu);
    for(unsigned pass=0;pass<passes;++pass){
        AzrpBindings *o=pass==2?f:pass?b:a;UINT base=pass*total;
        o->heap=v->heap;o->num_heaps=s->num_heaps;
        for(UINT i=0;i<s->num_heaps;++i)o->heaps[i]=(int)i==hi?v->heap:s->heaps[i];
        o->mask=azrb_bit(t0.root)|azrb_bit(t1.root);
        o->tables[t0.root].ptr=gpu.ptr+(UINT64)base*azrp_shadow_inc;
        o->tables[t1.root].ptr=gpu.ptr+(UINT64)(base+base1)*azrp_shadow_inc;
        if(s0.mode==AZRB_TABLE){o->mask|=azrb_bit(s0.root);o->tables[s0.root]=s->tables[s0.root];}
        D3D12_CPU_DESCRIPTOR_HANDLE dst0={cpu.ptr+(SIZE_T)(base+t0.offset)*azrp_shadow_inc};
        D3D12_CPU_DESCRIPTOR_HANDLE dst1={cpu.ptr+(SIZE_T)(base+base1+t1.offset)*azrp_shadow_inc};
        D3D12_SHADER_RESOURCE_VIEW_DESC view={0};view.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
        view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(pass){view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;}
        else{view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;view.Texture2DArray.MipLevels=1;view.Texture2DArray.ArraySize=3;}
        real_CreateShaderResourceView(g_device,pass==2?v->sr_surface.image:pass?v->merged:v->layers,&view,dst0);
        real_CopyDescriptorsSimple(g_device,1,dst1,azrp_shadow_handle(curve->shadow),D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    log_msg("VISIBLE FINAL_BINDINGS resolve=%llu root=%p t0Root=%u t0Offset=%u t1Root=%u t1Offset=%u curve=%p s0Mode=%u graphicsRestore=%d computeRestore=%d entries=%u",resolve,(void *)s->trace_graphics_rs,t0.root,t0.offset,t1.root,t1.offset,(void *)curve->res,s0.mode,graphics,compute,passes*total);
    ok=1;
done:
    ReleaseSRWLockExclusive(&azt_lock);
    if(!ok)log_msg("VISIBLE SKIP resolve=%llu stage=final reason=%s graphicsRestore=%d computeRestore=%d",resolve,reason,graphics,compute);
    return ok;
}
static void azvis_set_tables(ID3D12GraphicsCommandList *cl,const AzrpBindings *b){
    for(UINT i=0;i<AZRB_TABLES;++i)if(b->mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,b->tables[i]);
}
/* Private final-domain HUD-less image, without changing native Present. */
static void azvis_fg_draw(AzvisFrame *v,ID3D12GraphicsCommandList *cl,ListState *s,const AzrpBindings *f,D3D12_CPU_DESCRIPTOR_HANDLE rtv,unsigned long long resolve,int already_readable){
    if(!v->fg_hudless)return;
    if(!already_readable)hooks_transition(cl,v->sr_surface.image,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    azvis_set_tables(cl,f);real_SetPipelineState(cl,s->pso);
    real_OMSetRenderTargets(cl,1,&rtv,FALSE,NULL);real_DrawInstanced(cl,3,1,0,0);
    if(!already_readable)hooks_transition(cl,v->sr_surface.image,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    log_msg("FG HUDLESS_RECORDED resolve=%llu list=%p recording=%llu size=%ux%u hdr=%d nativeFinalShader=1 blurPermille=%u qpc=%lld",resolve,(void *)cl,v->recording,azrp_profile.ow,azrp_profile.oh,azvis_hdr,v->sr_surface.blur_permille,azt_life_qpc());
}
static int visible_finalize(AzvisFrame *v,ID3D12GraphicsCommandList *cl,ListState *s,ID3D12Resource *native,ID3D12Resource *target,unsigned long long resolve,int allow_probe){
    AcquireSRWLockShared(&azt_lock);
    int active=azvis_window_locked();
    int fg_window=azdbg.id==1;
    ReleaseSRWLockShared(&azt_lock);
    if(!active){log_msg("VISIBLE SKIP resolve=%llu stage=final reason=trial_ended_or_chain_changed",resolve);return 0;}
    if(!v->enabled||!v->pre_ready||!v->composite_ready||v->list!=cl||v->recording!=s->trace_recording_id||
       !azvis_texture(native,azrp_profile.rw,azrp_profile.rh)||!azvis_texture(target,azrp_profile.ow,azrp_profile.oh)||s->vp_jittered){
        log_msg("VISIBLE SKIP resolve=%llu stage=final reason=chain_recording_or_native_size pre=%d composite=%d expectedList=%p actualList=%p expectedRecording=%llu actualRecording=%llu",resolve,v->pre_ready,v->composite_ready,(void *)v->list,(void *)cl,v->recording,s->trace_recording_id);return 0;
    }
    int adjacent=azpv_adjacent_work(v->composite_work,s->trace_work_seq);
    int clear_tail=azvis_tail_proven(&s->trace_tail,v->composite_work,s->trace_work_seq,(uintptr_t)native,(uintptr_t)target);
    int probe=!adjacent&&!clear_tail;
    log_msg("VISIBLE TAIL_GATE resolve=%llu adjacent=%d clearTail=%d proofStage=%u composite=%p clearTarget=%p finalTarget=%p priorWork=%llu finalWork=%llu recording=%llu",resolve,adjacent,clear_tail,s->trace_tail.stage,(void *)s->trace_tail.composite,(void *)s->trace_tail.target,(void *)target,v->composite_work,s->trace_work_seq,s->trace_recording_id);
    if(probe){
        log_msg("VISIBLE SKIP resolve=%llu stage=final reason=chain_recording_or_nonadjacent_work pre=%d composite=%d priorWork=%llu finalWork=%llu expectedList=%p actualList=%p expectedRecording=%llu actualRecording=%llu",resolve,v->pre_ready,v->composite_ready,v->composite_work,s->trace_work_seq,(void *)v->list,(void *)cl,v->recording,s->trace_recording_id);
        if(!allow_probe)return 0;
        /* The private layers were populated earlier in this very recording.
           Intervening native work may change the actual native composite,
           so a diagnostic draw into a NEW private RTV is allowed, but
           never overwrite the game's final target for this case. */
        log_msg("VISIBLE PROBE_BEGIN resolve=%llu reason=nonadjacent_work nativePreserved=1 staleCompositePossible=1",resolve);
    }
    ID3D12PipelineState *merge=NULL;
    AcquireSRWLockShared(&azvis_pso_lock);
    for(unsigned i=0;i<azvis_pso_count;++i)if(azvis_psos[i].original==s->pso){merge=azvis_psos[i].merge;break;}
    ReleaseSRWLockShared(&azvis_pso_lock);
    if(!merge){log_msg("VISIBLE SKIP resolve=%llu stage=final reason=no_exact_sdr_pso",resolve);return 0;}
    v->merged=azvis_get_texture(cl,v->reuse?&v->reuse->merged:NULL,1,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET);
    if(probe){v->probe_final=azvis_new_texture(1,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET);if(!v->probe_final)return 0;}
    if(fg_window&&!probe&&((azvis_fg_probe&&allow_probe)||(azsl_live_available()&&azsl_fg_work_requested()&&azsl_wants_final&&azsl_wants_final(resolve))))
        v->fg_hudless=azvis_new_texture(1,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_DESCRIPTOR_HEAP_DESC hd={0};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=(probe?2u:1u)+(v->fg_hudless?1u:0u);
    if(!v->merged||!(v->rtv=azvis_get_rtv(v,&hd))){
        log_msg("VISIBLE SKIP resolve=%llu stage=final reason=merge_allocation",resolve);return 0;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv;v->rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(v->rtv,&rtv);
    real_CreateRenderTargetView(g_device,v->merged,NULL,rtv);
    D3D12_CPU_DESCRIPTOR_HANDLE probe_rtv=rtv;
    if(probe){probe_rtv.ptr+=ID3D12Device_GetDescriptorHandleIncrementSize(g_device,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);real_CreateRenderTargetView(g_device,v->probe_final,NULL,probe_rtv);}
    D3D12_CPU_DESCRIPTOR_HANDLE fg_rtv={rtv.ptr+(SIZE_T)(probe?2u:1u)*ID3D12Device_GetDescriptorHandleIncrementSize(g_device,D3D12_DESCRIPTOR_HEAP_TYPE_RTV)};
    if(v->fg_hudless)real_CreateRenderTargetView(g_device,v->fg_hudless,NULL,fg_rtv);
    AzrpBindings a,b,f;
    if(!azvis_final_bindings(s,native,v,&a,&b,&f,resolve))return 0;
    /* All gates and allocations passed BEFORE touching the native target.
       The existing 1080p viewport/scissor and native fullscreen VS are
       unchanged. Merge in the pre-SDR domain, then run the actual original
       final shader once on the new image using the original curve/sampler.
       The original final draw already ran, so skipped paths are native. */
    real_SetDescriptorHeaps(cl,a.num_heaps,a.heaps);azvis_set_tables(cl,&a);
    real_SetPipelineState(cl,merge);real_OMSetRenderTargets(cl,1,&rtv,FALSE,NULL);
    real_DrawInstanced(cl,3,1,0,0);
    hooks_transition(cl,v->merged,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    log_msg("VISIBLE %s resolve=%llu size=%ux%u policy=%s alphaRecovered=0",probe?"PROBE_HUD_RECORDED":"HUD_COMPOSITE_RECORDED",resolve,azrp_profile.ow,azrp_profile.oh,azvis_hud_delta?"delta_lower_bound":"native_region");
    azvis_set_tables(cl,&b);real_SetPipelineState(cl,s->pso);
    if(probe)real_OMSetRenderTargets(cl,1,&probe_rtv,FALSE,NULL);
    else real_OMSetRenderTargets(cl,s->num_rtv,s->rtv,s->rtv_single,NULL);
    real_DrawInstanced(cl,3,1,0,0);
    if(v->fg_hudless)azvis_fg_draw(v,cl,s,&f,fg_rtv,resolve,0);
    if(probe||v->fg_hudless)real_OMSetRenderTargets(cl,s->num_rtv,s->rtv,s->rtv_single,NULL);
    real_SetDescriptorHeaps(cl,s->num_heaps,s->heaps);
    for(UINT i=0;i<AZRB_TABLES;++i){
        if(s->trace_tables_mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,s->tables[i]);
        if(s->trace_compute_mask&azrb_bit(i))real_SetComputeRootDescriptorTable(cl,i,s->trace_compute_tables[i]);
    }
    LARGE_INTEGER qpc;QueryPerformanceCounter(&qpc);
    if(probe){log_msg("VISIBLE PROBE_FINAL_RECORDED resolve=%llu list=%p recording=%llu target=%p qpc=%lld nativePreserved=1 presentVerified=0",resolve,(void *)cl,v->recording,(void *)v->probe_final,(long long)qpc.QuadPart);return 2;}
    v->routed=1;v->target_id=(uintptr_t)target;
    if(v->fg_hudless&&azsl_live_available()&&azsl_final)azsl_final_record(cl,target,v->fg_hudless,resolve,v->recording,v->sr_surface.blur_permille);
    log_msg("VISIBLE FINAL_RECORDED resolve=%llu list=%p recording=%llu target=%p qpc=%lld nativeFinalShader=1 marker=%d presentVerified=0",resolve,(void *)cl,v->recording,(void *)target,(long long)qpc.QuadPart,azvis_marker);
    return 1;
}
