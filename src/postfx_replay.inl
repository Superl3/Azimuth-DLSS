/* First native high-resolution postprocess replay: keep all original
   descriptor bindings and root/IA state; patch only render-domain position
   loads. This is a baseline, not yet SR t0 substitution or visible routing.
   Opt-in, fixed 1280x720 -> 1920x1080, at most two isolated RTVs. */
#include "postfx_dxbc.h"
#include "postfx_downsample_shader.h"
#include "fh2_blur_policy.h"
#include "fh2_blur_dxbc.h"
static unsigned azrp_blur_mode=AZBLUR_NATIVE;
static int azrp_blur_exact_off;
static volatile LONG azrp_blur_bypass;
/* Foreground hotkey publishes only a CPU flag; variants were created at PSO
   creation. No GPU, PSO construction or SDK work on the hotkey thread. */
static int azrp_request_blur_toggle(void){
    if(azrp_blur_mode==AZBLUR_NATIVE)return 0;
    LONG old=InterlockedCompareExchange(&azrp_blur_bypass,0,0);
    for(;;){LONG prev=InterlockedCompareExchange(&azrp_blur_bypass,!old,old);if(prev==old)return old?1:2;old=prev;}
}
#include "replay_profile.h"
static AzReplayProfile azrp_profile;
#include "replay_bindings.inl"
#include "replay_deferred_pso.inl"
#define AZRP_MAX 8
static int azrp_enabled,azrp_downsample,azrp_down_area;
static SRWLOCK azrp_lock=SRWLOCK_INIT;
/* Cutscene bokeh delta at output resolution, on the native 479be24a root
   signature and VS: t0 = SR snapshot (output res), t1 = native bokeh result
   (8be9a6a4 + 6aae0131 target), t2 = native extraction source (scene).
   s = bilinear(t2), d = bilinear(t1 - t2). Native DOF result = s + d. SR detail
   (sr - s) is kept only where the native DOF did not blur: w = 1 - smoothstep
   of the relative DOF change |d| / s. In focus d == 0 exactly, so w == 1 and the
   SR image passes through unchanged; in blurred areas the native DOF result is
   used and SR detail no longer leaks through the blur. Manual bilinear: no
   sampler use. */
static const char azbk_delta_shader[]=
"Texture2D<float4> sr:register(t0);\n"
"Texture2D<float4> dof:register(t1);\n"
"Texture2D<float4> src:register(t2);\n"
"int2 cq(int2 q){return clamp(q,int2(0,0),int2(AZ_RW-1,AZ_RH-1));}\n"
"float3 tapd(int2 q){q=cq(q);return dof.Load(int3(q,0)).rgb-src.Load(int3(q,0)).rgb;}\n"
"float3 taps(int2 q){q=cq(q);return src.Load(int3(q,0)).rgb;}\n"
"float4 main(float4 p:SV_Position):SV_Target{\n"
" float2 n=p.xy*float2(AZ_RW/AZ_OW,AZ_RH/AZ_OH)-0.5;\n"
" int2 i=int2(floor(n));float2 f=n-floor(n);\n"
" float3 d=lerp(lerp(tapd(i),tapd(i+int2(1,0)),f.x),lerp(tapd(i+int2(0,1)),tapd(i+int2(1,1)),f.x),f.y);\n"
" float3 s=lerp(lerp(taps(i),taps(i+int2(1,0)),f.x),lerp(taps(i+int2(0,1)),taps(i+int2(1,1)),f.x),f.y);\n"
" float3 g=sr.Load(int3(int2(p.xy),0)).rgb;\n"
" float rel=dot(abs(d),float3(1,1,1))/(dot(abs(s),float3(1,1,1))+0.06);\n"
" float w=1.0-smoothstep(0.015,0.08,rel);\n"
" float3 c=s+d+w*(g-s);\n"
" return float4(max(c,0.0),1.0);\n"
"}\n";
static struct {ID3D12PipelineState *original,*variant,*blur,*down,*bokeh;} azrp_psos[AZRP_MAX];
static unsigned azrp_attempts;
static int azrp_auto;
static volatile LONG azrp_profile_ready;
static AzrpDeferred *azrp_pending[AZRP_MAX];
static int azrp_ready(void){return InterlockedCompareExchange(&azrp_profile_ready,0,0)!=0;}
typedef struct {ID3D12Resource *image;ID3D12DescriptorHeap *rtv,*srv;unsigned blur_permille;} AzrpSurface;
static AzrpSurface azrp_surfaces[4];
static unsigned azrp_surface_count;

static void postfx_replay_init(void) {
    char b[8];DWORD n=GetEnvironmentVariableA("AZIMUTH_DEBUG_POSTFX_REPLAY",b,sizeof(b));
    int requested=n==1&&b[0]=='1';
    azrp_downsample=azsl_d61_env(L"FH2_REPLACE_NATIVE_POSTFX");
    azrp_down_area=azrp_downsample&&azsl_d61_env(L"FH2_POSTFX_AREA_DOWNSAMPLE");
    char output[32]={0};DWORD len=GetEnvironmentVariableA("AZIMUTH_SR_OUTPUT",output,sizeof(output));
    char render[32]={0};DWORD rn=GetEnvironmentVariableA("AZIMUTH_SR_RENDER",render,sizeof(render));
    azrp_auto=rn==4&&!strcmp(render,"auto");
    if(len&&len<sizeof(output))azrp_profile=azrp_auto?azrp_profile_request(render,output):
        rn?(rn<sizeof(render)?azrp_profile_explicit(render,output):(AzReplayProfile){0}):azrp_profile_for(output);
    if(azrp_profile.rw)InterlockedExchange(&azrp_profile_ready,1);
    azrp_enabled=dlss_sr_preview_mode()&&requested&&azrp_profile.ow&&!GetModuleHandleW(L"renderdoc.dll");
    if(requested&&!azrp_enabled)log_msg("POSTFX REPLAY SKIP reason=unsupported_profile_or_capture_runtime");
    if(azrp_enabled){
        char blur[32]={0};DWORD bn=GetEnvironmentVariableA("FH2_POSTFX_BLUR_SCALE",blur,sizeof(blur));
        azrp_blur_mode=bn>=sizeof(blur)?AZBLUR_INVALID:azblur_parse(blur);
        if(azrp_blur_mode==AZBLUR_INVALID){log_msg("SR BLUR_CONFIG invalid=1 fallback=1000");azrp_blur_mode=AZBLUR_NATIVE;}
        azrp_blur_exact_off=azrp_blur_mode==0&&azsl_d61_env(L"FH2_POSTFX_BLUR_EXACT_OFF");
        log_msg("SR BLUR_CONFIG mode=%u variant=%u nativePreserved=1 velocitySampleOnly=%d exactOff=%d",azrp_blur_mode,azblur_variant(azrp_blur_mode),!azrp_blur_exact_off,azrp_blur_exact_off);
        log_msg("POSTFX REPLAY CONFIG native t0 render=%ux%u output=%ux%u scale=%.7f,%.7f wide=%d offscreen=1",azrp_profile.rw,azrp_profile.rh,azrp_profile.ow,azrp_profile.oh,(double)azrp_profile.rw/azrp_profile.ow,(double)azrp_profile.rh/azrp_profile.oh,azrp_profile.wide);
        azrp_shadow_init();
    }
}
static void postfx_replay_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d,ID3D12PipelineState *pso) {
    if(!azrp_enabled||!d||!pso||!d->PS.pShaderBytecode||!d->VS.pShaderBytecode||
       d->PS.BytecodeLength<20||d->PS.BytecodeLength>1048576||d->VS.BytecodeLength<20)return;
    static const DWORD ps[]={0x479be24a,0x12d3a1cc,0x5ae78b8d,0xe91827a4};
    static const DWORD vs[]={0x2098e1f9,0x8e0d8b8e,0x7bdf6434,0x4ec0d391};
    if(memcmp((const BYTE *)d->PS.pShaderBytecode+4,ps,16)||memcmp((const BYTE *)d->VS.pShaderBytecode+4,vs,16))return;
    const D3D12_RENDER_TARGET_BLEND_DESC *blend=&d->BlendState.RenderTarget[0];
    if(!d->pRootSignature||d->NumRenderTargets!=1||d->RTVFormats[0]!=DXGI_FORMAT_R10G10B10A2_UNORM||
       d->DSVFormat!=DXGI_FORMAT_UNKNOWN||d->DepthStencilState.DepthEnable||d->DepthStencilState.StencilEnable||
       blend->BlendEnable||blend->LogicOpEnable||blend->RenderTargetWriteMask!=D3D12_COLOR_WRITE_ENABLE_ALL||
       d->BlendState.AlphaToCoverageEnable||d->SampleMask!=UINT_MAX||d->SampleDesc.Count!=1||d->SampleDesc.Quality||
       d->PrimitiveTopologyType!=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE||d->StreamOutput.NumEntries||
       d->GS.BytecodeLength||d->HS.BytecodeLength||d->DS.BytecodeLength){
        log_msg("POSTFX REPLAY PSO skipped: unsupported original state");return;
    }
    AcquireSRWLockExclusive(&azrp_lock);
    if(azrp_auto&&!azrp_ready()){
        if(!azrp_defer(azrp_pending,AZRP_MAX,d,pso))log_msg("SR AUTO_PSO_SKIP role=postfx reason=copy_or_capacity");
        goto done;
    }
    for(unsigned i=0;i<AZRP_MAX;++i)if(azrp_psos[i].original==pso)goto done;
    if(azrp_attempts>=AZRP_MAX)goto done;
    unsigned slot=azrp_attempts++;
    size_t cap=d->PS.BytecodeLength+80;
    void *patched=HeapAlloc(GetProcessHeap(),0,cap);
    if(!patched){log_msg("POSTFX REPLAY PSO allocation failed");goto done;}
    size_t size=azdx_patch_positions(d->PS.pShaderBytecode,d->PS.BytecodeLength,patched,cap,(float)azrp_profile.rw/(float)azrp_profile.ow,(float)azrp_profile.rh/(float)azrp_profile.oh,2);
    if(!size){log_msg("POSTFX REPLAY PSO rejected: container checksum/token match");HeapFree(GetProcessHeap(),0,patched);goto done;}
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc=*d;
    desc.PS.pShaderBytecode=patched;desc.PS.BytecodeLength=size;
    desc.CachedPSO.pCachedBlob=NULL;desc.CachedPSO.CachedBlobSizeInBytes=0;
    ID3D12PipelineState *variant=NULL;
    HRESULT hr=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&variant);
    HeapFree(GetProcessHeap(),0,patched);
    if(FAILED(hr)||!variant){log_msg("POSTFX REPLAY PSO create failed hr=%08lx",(unsigned long)hr);goto done;}
    ID3D12PipelineState_AddRef(pso);azrp_psos[slot].original=pso;azrp_psos[slot].variant=variant;
    log_msg("POSTFX REPLAY PSO ready original=%p variant=%p remappedPositionLoads=2",(void *)pso,(void *)variant);
    if(azrp_downsample){
        char source[sizeof(azrp_down_shader)+160];
        int n=snprintf(source,sizeof(source),"#define AZ_RW %u.0\n#define AZ_RH %u.0\n#define AZRP_AREA_DOWNSAMPLE %d\n%s",azrp_profile.rw,azrp_profile.rh,azrp_down_area,azrp_down_shader);
        ID3DBlob *sh=n>0&&(size_t)n<sizeof(source)?compile(source,"main","ps_5_0"):NULL;
        if(sh){
            desc.PS.pShaderBytecode=ID3D10Blob_GetBufferPointer(sh);desc.PS.BytecodeLength=ID3D10Blob_GetBufferSize(sh);
            HRESULT hr_down=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&azrp_psos[slot].down);
            if(FAILED(hr_down)&&azrp_psos[slot].down){ID3D12PipelineState_Release(azrp_psos[slot].down);azrp_psos[slot].down=NULL;}
            ID3D10Blob_Release(sh);
        }
        log_msg("SR POSTFX_DOWNSAMPLE_PSO original=%p ready=%d filter=%s nativeFallbackExact=0",(void *)pso,azrp_psos[slot].down!=NULL,azrp_down_area?"area":"bilinear");
    }
    if(AZBK_DELTA_GPU_PROVEN&&azsl_d61_env(L"FH2_OWNED_CUTSCENE_SR")){
        char source[sizeof(azbk_delta_shader)+200];
        int n=snprintf(source,sizeof(source),"#define AZ_RW %u\n#define AZ_RH %u\n#define AZ_OW %u.0\n#define AZ_OH %u.0\n%s",
            azrp_profile.rw,azrp_profile.rh,azrp_profile.ow,azrp_profile.oh,azbk_delta_shader);
        ID3DBlob *sh=n>0&&(size_t)n<sizeof(source)?compile(source,"main","ps_5_0"):NULL;
        HRESULT hr_bokeh=E_FAIL;
        if(sh){
            D3D12_GRAPHICS_PIPELINE_STATE_DESC bd=*d;
            bd.PS.pShaderBytecode=ID3D10Blob_GetBufferPointer(sh);bd.PS.BytecodeLength=ID3D10Blob_GetBufferSize(sh);
            bd.RTVFormats[0]=DXGI_FORMAT_R11G11B10_FLOAT;
            bd.CachedPSO.pCachedBlob=NULL;bd.CachedPSO.CachedBlobSizeInBytes=0;
            hr_bokeh=real_CreateGraphicsPipelineState(g_device,&bd,&IID_ID3D12PipelineState,(void **)&azrp_psos[slot].bokeh);
            if(FAILED(hr_bokeh)&&azrp_psos[slot].bokeh){ID3D12PipelineState_Release(azrp_psos[slot].bokeh);azrp_psos[slot].bokeh=NULL;}
            ID3D10Blob_Release(sh);
        }
        log_msg("SR BOKEH_DELTA_PSO original=%p ready=%d compiled=%d hr=%08lx",(void *)pso,azrp_psos[slot].bokeh!=NULL,sh!=NULL,(unsigned long)hr_bokeh);
    }
    unsigned strength=azblur_variant(azrp_blur_mode);
    if(strength<AZBLUR_NATIVE){
        /* Baseline always exists. The original exact hash has already been
           checked above; patch a private PS and preserve every native draw. */
        size_t bc=d->PS.BytecodeLength+320,pc=bc+80;
        void *attenuated=HeapAlloc(GetProcessHeap(),0,bc),*remapped=HeapAlloc(GetProcessHeap(),0,pc);
        unsigned reads=0;size_t bs=0;
        if(attenuated){
            if(azrp_blur_exact_off){
                bs=azblur_skip_branch(d->PS.pShaderBytecode,d->PS.BytecodeLength,attenuated,bc);
                reads=bs?1u:0u;
            }else bs=azblur_patch(d->PS.pShaderBytecode,d->PS.BytecodeLength,attenuated,bc,(float)strength/1000.0f,&reads);
        }
        size_t rs=bs&&remapped?azdx_patch_positions(attenuated,bs,remapped,pc,(float)azrp_profile.rw/(float)azrp_profile.ow,(float)azrp_profile.rh/(float)azrp_profile.oh,2):0;
        HRESULT bhr=E_FAIL;ID3D12PipelineState *bp=NULL;
        if(rs){desc.PS.pShaderBytecode=remapped;desc.PS.BytecodeLength=rs;bhr=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&bp);}
        if(SUCCEEDED(bhr)&&bp)azrp_psos[slot].blur=bp;
        else if(bp)ID3D12PipelineState_Release(bp);
        log_msg("SR BLUR_PSO original=%p requested=%u samples=%u bytecode=%d ready=%d hr=%08lx nativePreserved=1 exactOff=%d",(void *)pso,strength,reads,rs!=0,azrp_psos[slot].blur!=NULL,(unsigned long)bhr,azrp_blur_exact_off);
        if(attenuated)HeapFree(GetProcessHeap(),0,attenuated);
        if(remapped)HeapFree(GetProcessHeap(),0,remapped);
    }
done: ReleaseSRWLockExclusive(&azrp_lock);
}
static int azrp_accept_profile(unsigned rw,unsigned rh,unsigned ow,unsigned oh){
    AzReplayProfile p=azrp_profile_sizes((AzSRSize){rw,rh},(AzSRSize){ow,oh});
    if(!azrp_auto||!azrp_enabled||!p.ow||!azrp_match_output(azrp_profile,ow,oh))return 0;
    AzrpDeferred *pending[AZRP_MAX]={0};AcquireSRWLockExclusive(&azrp_lock);
    if(azrp_ready()){
        int same=azrp_match_render(azrp_profile,rw,rh);
        ReleaseSRWLockExclusive(&azrp_lock);return same;
    }
    azrp_profile=p;memcpy(pending,azrp_pending,sizeof(pending));memset(azrp_pending,0,sizeof(azrp_pending));
    InterlockedExchange(&azrp_profile_ready,1);ReleaseSRWLockExclusive(&azrp_lock);
    for(unsigned i=0;i<AZRP_MAX;++i)if(pending[i]){
        postfx_replay_pso(&pending[i]->d,pending[i]->original);azrp_free_deferred(pending[i]);
    }
    log_msg("SR AUTO_PROFILE_LATCH render=%ux%u output=%ux%u fixedUntilRestart=1",rw,rh,ow,oh);return 1;
}
static uint64_t azrp_surface_reuse,azrp_heap_reuse;
static ID3D12Resource *postfx_replay_draw(ID3D12GraphicsCommandList *cl,ListState *s,unsigned long long resolve,const AzrpBindings *bindings,AzrpSurface *owned,AzrpSurface *cached) {
    if(!azrp_enabled||!azrp_ready()||!s||!cl||s->num_rtv!=1||s->has_dsv||s->num_vp!=1||s->num_sc!=1||
       s->vp_jittered||s->vp[0].Width!=(float)azrp_profile.rw||s->vp[0].Height!=(float)azrp_profile.rh||
       s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||s->trace_predicated||s->trace_queries||
       s->trace_query_unknown||s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST||
       (!owned&&azrp_surface_count>=4)||(owned&&owned->image))return NULL;
    ID3D12PipelineState *variant=NULL,*blur_variant=NULL;
    AcquireSRWLockShared(&azrp_lock);
    for(unsigned i=0;i<AZRP_MAX;++i)if(azrp_psos[i].original==s->pso){variant=azrp_psos[i].variant;blur_variant=azrp_psos[i].blur;break;}
    ReleaseSRWLockShared(&azrp_lock);
    int fg_request=-1;
    if(bindings&&azrp_blur_mode==AZBLUR_AUTO)fg_request=azsl_fg_requested_for_blur();
    int fg_known=fg_request==0||fg_request==1;
    int bypass=InterlockedCompareExchange(&azrp_blur_bypass,0,0)!=0;
    unsigned desired=bindings&&!bypass?azblur_effective(azrp_blur_mode,fg_known,fg_request==1):AZBLUR_NATIVE;
    /* Never change FG color history with an older unversioned sidecar. */
    int history_supported=!azsl_managed_chain||azsl_final_with_blur!=NULL;
    unsigned applied=AZBLUR_NATIVE;
    if(desired<AZBLUR_NATIVE&&blur_variant&&bindings->blur_velocity_ok&&history_supported){variant=blur_variant;applied=desired;}
    if(!variant){log_msg("POSTFX REPLAY SKIP resolve=%llu reason=no_patched_pso",resolve);return NULL;}
    D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC rd={0};rd.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;rd.Width=azrp_profile.ow;rd.Height=azrp_profile.oh;
    rd.DepthOrArraySize=1;rd.MipLevels=1;rd.Format=DXGI_FORMAT_R10G10B10A2_UNORM;rd.SampleDesc.Count=1;
    rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ID3D12Resource *image=NULL;
    if(cached&&cached->image){image=cached->image;cached->image=NULL;++azrp_surface_reuse;}
    else if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_RENDER_TARGET,NULL,&IID_ID3D12Resource,(void **)&image))||!image)return NULL;
    D3D12_DESCRIPTOR_HEAP_DESC hd={0};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=1;
    ID3D12DescriptorHeap *heap=NULL;
    if(cached&&cached->rtv){heap=cached->rtv;cached->rtv=NULL;++azrp_heap_reuse;}
    else if(!real_CreateDescriptorHeap||FAILED(real_CreateDescriptorHeap(g_device,&hd,&IID_ID3D12DescriptorHeap,(void **)&heap))||!heap){ID3D12Resource_Release(image);return NULL;}
    D3D12_CPU_DESCRIPTOR_HANDLE rtv;heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap,&rtv);
    real_CreateRenderTargetView(g_device,image,NULL,rtv);
    AzrpSurface *surface=owned?owned:&azrp_surfaces[azrp_surface_count++];
    surface->image=image;surface->rtv=heap;surface->blur_permille=applied;
    if(bindings)surface->srv=bindings->heap;
    /* Same root signature, descriptor heaps, root constants, VB/IB, topology.
       Only the four states changed here are restored. All surfaces/PSOs
       remain alive until process exit. Never write the original target. */
    D3D12_VIEWPORT vp={0,0,(float)azrp_profile.ow,(float)azrp_profile.oh,s->vp[0].MinDepth,s->vp[0].MaxDepth};
    D3D12_RECT sc={0,0,(LONG)azrp_profile.ow,(LONG)azrp_profile.oh};
    if(bindings){
        real_SetDescriptorHeaps(cl,bindings->num_heaps,bindings->heaps);
        for(UINT i=0;i<AZRB_TABLES;++i)if(bindings->mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,bindings->tables[i]);
    }
    real_SetPipelineState(cl,variant);
    real_OMSetRenderTargets(cl,1,&rtv,FALSE,NULL);
    real_RSSetViewports(cl,1,&vp);real_RSSetScissorRects(cl,1,&sc);
    real_DrawInstanced(cl,3,1,0,0);
    real_SetPipelineState(cl,s->pso);
    real_OMSetRenderTargets(cl,s->num_rtv,s->rtv,s->rtv_single,NULL);
    real_RSSetViewports(cl,s->num_vp,s->vp);real_RSSetScissorRects(cl,s->num_sc,s->sc);
    if(bindings){
        real_SetDescriptorHeaps(cl,s->num_heaps,s->heaps);
        for(UINT i=0;i<AZRB_TABLES;++i){
            if(s->trace_tables_mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,s->tables[i]);
            if(s->trace_compute_mask&azrb_bit(i))real_SetComputeRootDescriptorTable(cl,i,s->trace_compute_tables[i]);
        }
    }
    log_msg("POSTFX REPLAY RECORDED resolve=%llu size=%ux%u native_t0=%d offscreen=1",resolve,azrp_profile.ow,azrp_profile.oh,bindings?0:1);
    if(bindings&&azrp_blur_mode!=AZBLUR_NATIVE){
        static volatile LONG previous=-1,rows;
        LONG key=(LONG)(desired*2048u+applied+(bindings->blur_velocity_ok?1024u:0u));
        LONG old=InterlockedExchange(&previous,key);
        LONG row=InterlockedIncrement(&rows);
        if(old!=key||row<=4||row%120==0)log_msg("SR BLUR_REPLAY resolve=%llu requested=%u applied=%u t3Format=%u t3Compatible=%u variant=%d fgRequestKnown=%d historySupported=%d bypass=%d nativePreserved=1 qpc=%lld exactOff=%d",resolve,desired,applied,bindings->blur_velocity_format,bindings->blur_velocity_ok,blur_variant!=NULL,fg_known,history_supported,bypass,azt_life_qpc(),azrp_blur_exact_off&&applied==0);
    }
    return image;
}

/* Cutscene bokeh delta: owned output-res R11G11B10 surface in PSR after
   the draw. bindings: a private heap from azrp_prepare_bindings whose PS t0
   is the SR snapshot; t1/t2 are overwritten here with the native bokeh
   target and its extraction source (both verified readable by the caller).
   Restores exactly the state postfx_replay_draw restores. */
typedef struct {ID3D12Resource *image;ID3D12DescriptorHeap *rtv,*srv;} AzbkSurface;
static ID3D12Resource *azbk_delta_draw(ID3D12GraphicsCommandList *cl,ListState *s,unsigned long long resolve,const AzrpBindings *b,
                                       ID3D12Resource *dof,ID3D12Resource *src,AzbkSurface *out,AzbkSurface *cache){
    if(!AZBK_DELTA_GPU_PROVEN||!azrp_enabled||!azrp_ready()||!s||!cl||!b||!dof||!src||!out||out->image||(b->ps_srv_mask&7u)!=7u||
       s->num_rtv!=1||s->has_dsv||s->num_vp!=1||s->num_sc!=1||s->vp_jittered||
       s->vp[0].Width!=(float)azrp_profile.rw||s->vp[0].Height!=(float)azrp_profile.rh||s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||
       s->trace_predicated||s->trace_queries||s->trace_query_unknown||s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST)return NULL;
    ID3D12PipelineState *pso=NULL;
    AcquireSRWLockShared(&azrp_lock);
    for(unsigned i=0;i<AZRP_MAX;++i)if(azrp_psos[i].original==s->pso){pso=azrp_psos[i].bokeh;break;}
    ReleaseSRWLockShared(&azrp_lock);
    if(!pso)return NULL;
    ID3D12Resource *image=NULL;ID3D12DescriptorHeap *rtv_heap=NULL;int reused=0;
    if(cache&&cache->image&&cache->rtv){image=cache->image;rtv_heap=cache->rtv;cache->image=NULL;cache->rtv=NULL;reused=1;}
    else{
        D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC rd={0};rd.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;rd.Width=azrp_profile.ow;rd.Height=azrp_profile.oh;
        rd.DepthOrArraySize=1;rd.MipLevels=1;rd.Format=DXGI_FORMAT_R11G11B10_FLOAT;rd.SampleDesc.Count=1;rd.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_RENDER_TARGET,NULL,&IID_ID3D12Resource,(void **)&image))||!image)return NULL;
        D3D12_DESCRIPTOR_HEAP_DESC hd={0};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=1;
        if(!real_CreateDescriptorHeap||FAILED(real_CreateDescriptorHeap(g_device,&hd,&IID_ID3D12DescriptorHeap,(void **)&rtv_heap))||!rtv_heap){ID3D12Resource_Release(image);return NULL;}
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv;rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtv_heap,&rtv);
    real_CreateRenderTargetView(g_device,image,NULL,rtv);
    D3D12_SHADER_RESOURCE_VIEW_DESC view={0};view.Format=DXGI_FORMAT_R11G11B10_FLOAT;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;view.Texture2D.MipLevels=1;
    real_CreateShaderResourceView(g_device,dof,&view,b->ps_srv_cpu[1]);
    real_CreateShaderResourceView(g_device,src,&view,b->ps_srv_cpu[2]);
    if(reused)hooks_transition(cl,image,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    out->image=image;out->rtv=rtv_heap;out->srv=b->heap;
    D3D12_VIEWPORT vp={0,0,(float)azrp_profile.ow,(float)azrp_profile.oh,s->vp[0].MinDepth,s->vp[0].MaxDepth};
    D3D12_RECT sc={0,0,(LONG)azrp_profile.ow,(LONG)azrp_profile.oh};
    real_SetDescriptorHeaps(cl,b->num_heaps,b->heaps);
    for(UINT i=0;i<AZRB_TABLES;++i)if(b->mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,b->tables[i]);
    real_SetPipelineState(cl,pso);
    real_OMSetRenderTargets(cl,1,&rtv,FALSE,NULL);
    real_RSSetViewports(cl,1,&vp);real_RSSetScissorRects(cl,1,&sc);
    real_DrawInstanced(cl,3,1,0,0);
    hooks_transition(cl,image,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    real_SetPipelineState(cl,s->pso);
    real_OMSetRenderTargets(cl,s->num_rtv,s->rtv,s->rtv_single,NULL);
    real_RSSetViewports(cl,s->num_vp,s->vp);real_RSSetScissorRects(cl,s->num_sc,s->sc);
    real_SetDescriptorHeaps(cl,s->num_heaps,s->heaps);
    for(UINT i=0;i<AZRB_TABLES;++i){
        if(s->trace_tables_mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,s->tables[i]);
        if(s->trace_compute_mask&azrb_bit(i))real_SetComputeRootDescriptorTable(cl,i,s->trace_compute_tables[i]);
    }
    static volatile LONG rows;LONG row=InterlockedIncrement(&rows);
    if(row<=8||row%300==0)log_msg("SR BOKEH_DELTA_RECORDED row=%ld resolve=%llu recording=%llu size=%ux%u reused=%d dof=%p source=%p",
        (long)row,resolve,s->trace_recording_id,azrp_profile.ow,azrp_profile.oh,reused,(void *)dof,(void *)src);
    return image;
}
static int postfx_downsample_draw(ID3D12GraphicsCommandList *cl,ListState *s,const AzrpBindings *b,ID3D12Resource *image){
    if(!azrp_downsample||!b||!b->down_ready||!image||!s||s->num_vp!=1||s->num_sc!=1||s->num_rtv!=1||s->has_dsv||
       s->vp[0].Width!=(float)azrp_profile.rw||s->vp[0].Height!=(float)azrp_profile.rh||
       s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||s->sc[0].left||s->sc[0].top||
       s->sc[0].right!=(LONG)azrp_profile.rw||s->sc[0].bottom!=(LONG)azrp_profile.rh)return 0;
    ID3D12PipelineState *p=NULL;AcquireSRWLockShared(&azrp_lock);
    for(unsigned i=0;i<AZRP_MAX;++i)if(azrp_psos[i].original==s->pso){p=azrp_psos[i].down;break;}
    ReleaseSRWLockShared(&azrp_lock);if(!p)return 0;
    D3D12_SHADER_RESOURCE_VIEW_DESC view={0};view.Format=DXGI_FORMAT_R10G10B10A2_UNORM;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;view.Texture2D.MipLevels=1;view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    real_CreateShaderResourceView(g_device,image,&view,b->down_cpu);
    hooks_transition(cl,image,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    real_SetDescriptorHeaps(cl,b->num_heaps,b->heaps);
    for(UINT i=0;i<AZRB_TABLES;++i)if(b->mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,b->tables[i]);
    real_SetGraphicsRootDescriptorTable(cl,b->down_root,b->down_table);
    real_SetPipelineState(cl,p);real_DrawInstanced(cl,3,1,0,0);
    real_SetPipelineState(cl,s->pso);real_SetDescriptorHeaps(cl,s->num_heaps,s->heaps);
    for(UINT i=0;i<AZRB_TABLES;++i){
        if(s->trace_tables_mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,s->tables[i]);
        if(s->trace_compute_mask&azrb_bit(i))real_SetComputeRootDescriptorTable(cl,i,s->trace_compute_tables[i]);
    }
    hooks_transition(cl,image,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    return 1;
}
