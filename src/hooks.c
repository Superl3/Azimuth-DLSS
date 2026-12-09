/* Azimuth-DLAA: one D3D12/DLAA core with per-game render profiles.
   Loaded as dxgi.dll next to azimuth.exe. Hooks D3D12CreateDevice through the exe's
   import table, then device / command-list / factory / swap-chain vtables. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <stdint.h>

#include "game_profile.h"
#include "common.h"
#include "replay_binding_policy.h"
#include "root_argument_policy.h"
#include "visible_lineage_policy.h"
#include "visible_tail_policy.h"
#include "lod_policy.h"

HMODULE proxy_system_dxgi(void);

/* ---------------------------------------------------------------- logging */

static CRITICAL_SECTION log_lock;
static HANDLE log_file = INVALID_HANDLE_VALUE;
static volatile LONG azperf_compact_log;
/* Production policy belongs at the call boundary, not in the independently
   tested metadata implementation. A compact owned draw still tracks writes. */
static int azperf_compact_owned(void){
    return InterlockedCompareExchange(&azperf_compact_log,0,0)!=0&&dlss_owned_runtime_supported();
}
static int azperf_log_detail(const char *fmt){
    #define AZPFX(s) {s,sizeof(s)-1}
    static const struct {const char *s;size_t len;} prefixes[]={
        AZPFX("POSTFX HDR_REQ "),AZPFX("POSTFX HDR_CONTRACT "),AZPFX("PREVIEW POSTFX_GATE "),
        AZPFX("PREVIEW BATCH "),AZPFX("PREVIEW SUBMITTED "),AZPFX("VISIBLE FINAL_CANDIDATE "),
        AZPFX("VISIBLE TARGET_SUBMITTED "),AZPFX("POSTFX REPLAY RECORDED "),
        AZPFX("POSTFX SR_PRODUCER "),AZPFX("POSTFX SR_DEPENDENCY "),AZPFX("POSTFX SR_DEPENDENCY_SUBMIT "),
        AZPFX("VISIBLE HDR_BINDINGS "),AZPFX("PREVIEW GROUP ")
    };
    #undef AZPFX
    static volatile LONG64 rows[ARRAYSIZE(prefixes)];
    if(!InterlockedCompareExchange(&azperf_compact_log,0,0))return 1;
    for(unsigned i=0;i<ARRAYSIZE(prefixes);++i){
        if(!strncmp(fmt,prefixes[i].s,prefixes[i].len)){
            LONG64 n=InterlockedIncrement64(&rows[i]);
            return n<=32||(n%512)==0;
        }
    }
    return 1;
}

void log_msg(const char *fmt, ...) {
    if(!azperf_log_detail(fmt))return;
    /* The play path keeps summary telemetry without gigabytes of per-draw logs.
       Retain an initial sample and periodic samples, never suppress SR PLAY_*.
       Bounded debug/AutoTest logs are unchanged. */
    static volatile LONG64 play_rows;
    if(dlss_sr_play_mode()&&strstr(fmt,"resolve=")&&
       (!strncmp(fmt,"VISIBLE ",8)||!strncmp(fmt,"POSTFX ",7)||!strncmp(fmt,"PREVIEW ",8))){
        LONG64 n=InterlockedIncrement64(&play_rows);
        if(n>256&&(n%4096)!=0)return;
    }
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    if (n > (int)sizeof(buf) - 3) {
        n = sizeof(buf) - 3;
    }
    buf[n++] = '\r';
    buf[n++] = '\n';
    EnterCriticalSection(&log_lock);
    if (log_file != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(log_file, buf, (DWORD)n, &written, NULL);
    }
    LeaveCriticalSection(&log_lock);
}

#include "freeze_trace.inl"
#include "streamline_live.inl"
#include "azimuth_height_fix.inl"
#include "owned_play_bootstrap.inl"

/* ---------------------------------------------------------------- patching */

static SRWLOCK patch_lock = SRWLOCK_INIT;

static void patch_slot(void **slot, void *hook, void **original) {
    if (!slot || !hook) {
        return;
    }
    if (InterlockedCompareExchangePointer(slot, NULL, NULL) == hook) {
        return;
    }
    AcquireSRWLockExclusive(&patch_lock);
    void *cur = *slot;
    if (cur != hook) {
        DWORD old = 0;
        if (VirtualProtect(slot, sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) {
            if (original) {
                InterlockedCompareExchangePointer(original, cur, NULL);
            }
            InterlockedExchangePointer(slot, hook);
            VirtualProtect(slot, sizeof(void *), old, &old);
        }
    }
    ReleaseSRWLockExclusive(&patch_lock);
}

#define VT_SLOT(obj, Vtbl, Method) ((void **)&((Vtbl *)(*(void **)(obj)))->Method)

/* ---------------------------------------------------------------- globals */

typedef HRESULT(WINAPI *PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *,
                                     ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **,
                                     ID3DBlob **);

static SRWLOCK pso_lock = SRWLOCK_INIT;
static ID3D12Device *g_device;
static volatile LONG g_device_hooked;

/* Opt-in sampler creation only. A dynamic anisotropic wrap sampler is
   a candidate for tiled world textures, not proof of its shader/material.
   A shared descriptor can still affect other passes. Never change static
   samplers, comparison/clamp samplers or descriptors from third-party DLLs. */
static void (STDMETHODCALLTYPE *azlod_real_create)(ID3D12Device *,const D3D12_SAMPLER_DESC *,D3D12_CPU_DESCRIPTOR_HANDLE);
static volatile LONG64 azlod_seen,azlod_main,azlod_changed;
static void STDMETHODCALLTYPE azlod_create(ID3D12Device *dev,const D3D12_SAMPLER_DESC *desc,D3D12_CPU_DESCRIPTOR_HANDLE dst){
    float offset=0.0f,adjusted=0.0f;
    if(dev!=g_device||!desc||!dlss_sr_lod_bias(&offset)){
        azlod_real_create(dev,desc,dst);return;
    }
    InterlockedIncrement64(&azlod_seen);
    HMODULE caller=NULL;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
       (LPCWSTR)__builtin_return_address(0),&caller)||caller!=GetModuleHandleW(NULL)){
        azlod_real_create(dev,desc,dst);return;
    }
    InterlockedIncrement64(&azlod_main);
    int eligible=desc->Filter==D3D12_FILTER_ANISOTROPIC&&desc->MaxAnisotropy>=4&&
        desc->AddressU==D3D12_TEXTURE_ADDRESS_MODE_WRAP&&desc->AddressV==D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    if(!azlod_apply(eligible,desc->MipLODBias,desc->MinLOD,desc->MaxLOD,offset,&adjusted)){
        azlod_real_create(dev,desc,dst);return;
    }
    D3D12_SAMPLER_DESC copy=*desc;copy.MipLODBias=adjusted;
    LONG64 count=InterlockedIncrement64(&azlod_changed);
    if(count<=24||(count%256)==0)log_msg("LOD SAMPLER changed=%lld old=%.6f new=%.6f aniso=%u caller=main_exe candidateOnly=1",
        (long long)count,(double)desc->MipLODBias,(double)copy.MipLODBias,desc->MaxAnisotropy);
    azlod_real_create(dev,&copy,dst);
}
static void azlod_hook(ID3D12Device *dev){
    float offset;
    if(!dlss_sr_lod_bias(&offset))return;
    void **slot=VT_SLOT(dev,ID3D12DeviceVtbl,CreateSampler);
    DWORD protect=0,ignored=0;
    if(!*slot||*slot==(void *)azlod_create||!VirtualProtect(slot,sizeof(void *),PAGE_EXECUTE_READWRITE,&protect)){
        log_msg("LOD HOOK unavailable");return;
    }
    azlod_real_create=(void (STDMETHODCALLTYPE *)(ID3D12Device *,const D3D12_SAMPLER_DESC *,D3D12_CPU_DESCRIPTOR_HANDLE))*slot;
    InterlockedExchangePointer((PVOID volatile *)slot,(void *)azlod_create);
    VirtualProtect(slot,sizeof(void *),protect,&ignored);
    log_msg("LOD HOOK installed dynamicCreateSampler=1");
}
void hooks_lod_profile_report(unsigned rw,unsigned rh,unsigned ow,unsigned oh){
    float offset;
    if(!dlss_sr_lod_bias(&offset))return;
    float recommended=0.0f;
    int hasRecommendation=azlod_auto(rw,ow,&recommended);
    log_msg("LOD PROFILE render=%ux%u output=%ux%u offset=%.6f recommendedBounded=%.6f recommendationValid=%d hookInstalled=%d observed=%lld mainCaller=%lld changed=%lld",
        rw,rh,ow,oh,(double)offset,(double)recommended,hasRecommendation,azlod_real_create!=NULL,
        (long long)InterlockedCompareExchange64(&azlod_seen,0,0),(long long)InterlockedCompareExchange64(&azlod_main,0,0),(long long)InterlockedCompareExchange64(&azlod_changed,0,0));
}
/* Game PSOs we recognise, with our full-resolution variant for the motion-vector pass. */
#define MAX_VARIANTS 128
static struct {
    ID3D12PipelineState *original, *variant;
    int role;
} variants[MAX_VARIANTS];
#define AZGUIDE_MAX 4
typedef struct {ID3D12PipelineState *original,*stencil,*constants;} AzGuidePSO;
typedef struct {
    ID3D12Resource *stencil,*constants;
    ID3D12DescriptorHeap *rtv;
    uintptr_t list;
    uint64_t resolve,recording,seq;
    UINT w,h;
} AzGuideFrame;
static AzGuidePSO azguide_psos[MAX_VARIANTS];
static AzGuideFrame azguide_frames[AZGUIDE_MAX];
static unsigned azguide_count;
static int azguide_enabled;
static AzGuideFrame *azguide_latest;
static volatile LONG64 mv_seq; /* motion-vector passes recorded */
static LONG64 dlss_mv_seq;
/* Protected by mv_lock. A recognized producer that cannot be replayed
   invalidates any preceding unconsumed MV generation. */
static int mv_latest_recorded;


/* Scene resources, found at the resolve draw. States are tracked from the game's barriers. */
static ID3D12Resource *scene_color, *scene_depth;
static volatile LONG scene_color_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
static volatile LONG scene_depth_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

/* RTV/DSV descriptor -> resource, from the device's view-creation calls. */
typedef struct {
    SIZE_T handle;
    ID3D12Resource *resource;
    DXGI_FORMAT format;   /* view format, or resource format when the view had no desc */
    UINT width, height;
} ViewEntry;
#define MAX_VIEWS 16384
static ViewEntry views[MAX_VIEWS];

/* Motion-vector target. */
static ID3D12Resource *mv_tex;
static UINT mv_w, mv_h;
static ID3D12DescriptorHeap *rtv_heap;   /* 0: MV, 1..4: back buffers */
static UINT rtv_inc;
static volatile LONG64 present_count;
static ID3D12Resource *retired[16];
static LONG64 retired_at[16];
static SRWLOCK mv_lock = SRWLOCK_INIT;


/* ---------------------------------------------------------------- originals */

static HRESULT(WINAPI *real_D3D12CreateDevice)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
static HRESULT(STDMETHODCALLTYPE *real_CreateGraphicsPipelineState)(ID3D12Device *, const D3D12_GRAPHICS_PIPELINE_STATE_DESC *, REFIID, void **);
static HRESULT(STDMETHODCALLTYPE *real_CreateCommandList)(ID3D12Device *, UINT, D3D12_COMMAND_LIST_TYPE, ID3D12CommandAllocator *, ID3D12PipelineState *, REFIID, void **);
static HRESULT(STDMETHODCALLTYPE *real_Reset)(ID3D12GraphicsCommandList *, ID3D12CommandAllocator *, ID3D12PipelineState *);
static HRESULT(STDMETHODCALLTYPE *real_Close)(ID3D12GraphicsCommandList *);
static void(STDMETHODCALLTYPE *real_SetPipelineState)(ID3D12GraphicsCommandList *, ID3D12PipelineState *);
static void(STDMETHODCALLTYPE *real_OMSetRenderTargets)(ID3D12GraphicsCommandList *, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE *, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE *);
static void(STDMETHODCALLTYPE *real_RSSetViewports)(ID3D12GraphicsCommandList *, UINT, const D3D12_VIEWPORT *);
static void(STDMETHODCALLTYPE *real_RSSetScissorRects)(ID3D12GraphicsCommandList *, UINT, const D3D12_RECT *);
static void(STDMETHODCALLTYPE *real_DrawInstanced)(ID3D12GraphicsCommandList *, UINT, UINT, UINT, UINT);
static void(STDMETHODCALLTYPE *real_DrawIndexedInstanced)(ID3D12GraphicsCommandList *, UINT, UINT, UINT, INT, UINT);
static void(STDMETHODCALLTYPE *real_ResourceBarrier)(ID3D12GraphicsCommandList *, UINT, const D3D12_RESOURCE_BARRIER *);
static void(STDMETHODCALLTYPE *real_SetDescriptorHeaps)(ID3D12GraphicsCommandList *, UINT, ID3D12DescriptorHeap *const *);
static void(STDMETHODCALLTYPE *real_SetComputeRootSignature)(ID3D12GraphicsCommandList *, ID3D12RootSignature *);
static void(STDMETHODCALLTYPE *real_SetGraphicsRootSignature)(ID3D12GraphicsCommandList *, ID3D12RootSignature *);
static void(STDMETHODCALLTYPE *real_SetGraphicsRootDescriptorTable)(ID3D12GraphicsCommandList *, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
static void(STDMETHODCALLTYPE *real_SetComputeRootDescriptorTable)(ID3D12GraphicsCommandList *,UINT,D3D12_GPU_DESCRIPTOR_HANDLE);
static void(STDMETHODCALLTYPE *real_SetGraphicsRootConstantBufferView)(ID3D12GraphicsCommandList *,UINT,D3D12_GPU_VIRTUAL_ADDRESS);
static void(STDMETHODCALLTYPE *real_SetGraphicsRoot32BitConstant)(ID3D12GraphicsCommandList *,UINT,UINT,UINT);
static void(STDMETHODCALLTYPE *real_SetGraphicsRoot32BitConstants)(ID3D12GraphicsCommandList *,UINT,UINT,const void *,UINT);
static void(STDMETHODCALLTYPE *real_ClearState)(ID3D12GraphicsCommandList *,ID3D12PipelineState *);
static HRESULT(STDMETHODCALLTYPE *real_CreateDescriptorHeap)(ID3D12Device *,const D3D12_DESCRIPTOR_HEAP_DESC *,REFIID,void **);
static void(STDMETHODCALLTYPE *real_CreateShaderResourceView)(ID3D12Device *,ID3D12Resource *,const D3D12_SHADER_RESOURCE_VIEW_DESC *,D3D12_CPU_DESCRIPTOR_HANDLE);
static void(STDMETHODCALLTYPE *real_CreateUnorderedAccessView)(ID3D12Device *,ID3D12Resource *,ID3D12Resource *,const D3D12_UNORDERED_ACCESS_VIEW_DESC *,D3D12_CPU_DESCRIPTOR_HANDLE);
static void(STDMETHODCALLTYPE *real_CreateConstantBufferView)(ID3D12Device *,const D3D12_CONSTANT_BUFFER_VIEW_DESC *,D3D12_CPU_DESCRIPTOR_HANDLE);
static void(STDMETHODCALLTYPE *real_CopyDescriptorsSimple)(ID3D12Device *,UINT,D3D12_CPU_DESCRIPTOR_HANDLE,D3D12_CPU_DESCRIPTOR_HANDLE,D3D12_DESCRIPTOR_HEAP_TYPE);
static void(STDMETHODCALLTYPE *real_CreateRenderTargetView)(ID3D12Device *, ID3D12Resource *, const D3D12_RENDER_TARGET_VIEW_DESC *, D3D12_CPU_DESCRIPTOR_HANDLE);
static void(STDMETHODCALLTYPE *real_CreateDepthStencilView)(ID3D12Device *, ID3D12Resource *, const D3D12_DEPTH_STENCIL_VIEW_DESC *, D3D12_CPU_DESCRIPTOR_HANDLE);
static HRESULT(WINAPI *real_CreateDXGIFactory)(REFIID, void **);
static HRESULT(WINAPI *real_CreateDXGIFactory1)(REFIID, void **);
static HRESULT(WINAPI *real_CreateDXGIFactory2)(UINT, REFIID, void **);
static HRESULT(STDMETHODCALLTYPE *real_CreateSwapChainForHwnd)(IDXGIFactory2 *, IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *, IDXGISwapChain1 **);

static int sr_trace_enabled(void);
static void sr_trace_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *,ID3D12PipelineState *,unsigned);
static void(STDMETHODCALLTYPE *real_CopyResource)(ID3D12GraphicsCommandList *,ID3D12Resource *,ID3D12Resource *);
static void(STDMETHODCALLTYPE *real_CopyTextureRegion)(ID3D12GraphicsCommandList *,const D3D12_TEXTURE_COPY_LOCATION *,UINT,UINT,UINT,const D3D12_TEXTURE_COPY_LOCATION *,const D3D12_BOX *);

/* ---------------------------------------------------------------- shaders */

static ID3DBlob *compile(const char *src, const char *entry, const char *target) {
    static PFN_Compile fn;
    if (!fn) {
        HMODULE m = LoadLibraryExW(L"d3dcompiler_47.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        fn = m ? (PFN_Compile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
        if (!fn) {
            log_msg("d3dcompiler_47 unavailable");
            return NULL;
        }
    }
    ID3DBlob *code = NULL, *errors = NULL;
    const D3D_SHADER_MACRO padded[] = {{"AZIMUTH_SR_PADDED", "1"}, {NULL, NULL}};
    HRESULT hr = fn(src, strlen(src), entry, dlss_sr_mode() == AZSR_PADDED ? padded : NULL, NULL, entry, target,
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr)) {
        log_msg("compile %s/%s failed 0x%08lx: %s", entry, target, hr,
             errors ? (const char *)ID3D10Blob_GetBufferPointer(errors) : "?");
    }
    if (errors) {
        ID3D10Blob_Release(errors);
    }
    return SUCCEEDED(hr) ? code : NULL;
}

static const GameProfile *profile_for_shader(const D3D12_SHADER_BYTECODE *ps, int *role) {
    const GameProfile *profile = game_profile_match(ps, role);
    static LONG profile_logged;
    if (profile && !InterlockedExchange(&profile_logged, 1)) {
        log_msg("game profile detected: %s (tested with Azimuth %s)", profile->name, profile->tested_azimuth);
    }
    return profile;
}

/* ---------------------------------------------------------------- PSO hook */

static int pso_known(ID3D12PipelineState *pso);
static void debug_shader_dump_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc,int role);
static void postfx_replay_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc,ID3D12PipelineState *pso);
static void visible_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc,ID3D12PipelineState *pso);

static void remember_pso(ID3D12PipelineState *pso, ID3D12PipelineState *variant, int role) {
    AcquireSRWLockExclusive(&pso_lock);
    int i = 0,full=0;
    for (; i < MAX_VARIANTS && variants[i].original && variants[i].original!=pso; ++i) {}
    if(i<MAX_VARIANTS){
        if(!variants[i].original){
            /* Exact role PSOs only: keep a bounded strong identity, so an
               unrelated PSO at a recycled address cannot inherit a role. */
            ID3D12PipelineState_AddRef(pso);
            variants[i].original=pso;variants[i].role=role;
        }
        if(!variants[i].variant&&variant){variants[i].variant=variant;variant=NULL;}
    }else full=1;
    ReleaseSRWLockExclusive(&pso_lock);
    if(variant)ID3D12PipelineState_Release(variant);
    if(full){static volatile LONG rows;if(InterlockedIncrement(&rows)<=8)log_msg("SR ROLE_PSO_CAPACITY capacity=%u nativeOnly=1",(unsigned)MAX_VARIANTS);}

}

/* The two diagnostic variants are private and never change NGX motion.
   Only exact FH2 native velocity PS and matching original PSO state. */
static void azguide_build(const GameProfile *profile,const D3D12_GRAPHICS_PIPELINE_STATE_DESC *mv,ID3D12PipelineState *original){
    if((!azguide_enabled&&!azsl_requested())||strcmp(profile->id,"fh2"))return;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d=*mv;
    d.RTVFormats[0]=DXGI_FORMAT_R32_FLOAT;
    ID3D12PipelineState *out[2]={0};
    for(unsigned k=0;k<2;++k){
        const char *prefix=k?"#define AZIMUTH_GUIDE_CONSTANTS 1\n":"#define AZIMUTH_GUIDE_STENCIL 1\n";
        size_t n=strlen(prefix)+strlen(profile->mv_ps_hlsl)+1;
        char *source=HeapAlloc(GetProcessHeap(),0,n);
        if(!source)break;
        strcpy(source,prefix);strcat(source,profile->mv_ps_hlsl);
        ID3DBlob *b=compile(source,"main","ps_5_0");HeapFree(GetProcessHeap(),0,source);
        if(!b)break;
        d.PS.pShaderBytecode=ID3D10Blob_GetBufferPointer(b);d.PS.BytecodeLength=ID3D10Blob_GetBufferSize(b);
        HRESULT hr=real_CreateGraphicsPipelineState(g_device,&d,&IID_ID3D12PipelineState,(void **)&out[k]);
        ID3D10Blob_Release(b);if(FAILED(hr)||!out[k]){if(out[k])ID3D12PipelineState_Release(out[k]);out[k]=NULL;break;}
    }
    if(out[0]&&out[1]){
        AcquireSRWLockExclusive(&pso_lock);
        for(unsigned i=0;i<MAX_VARIANTS;++i)if(!azguide_psos[i].original){
            ID3D12PipelineState_AddRef(original);
            azguide_psos[i]=(AzGuidePSO){original,out[0],out[1]};out[0]=out[1]=NULL;
            log_msg("NR GUIDE_PSO_READY original=%p fmt=41 private=1",(void *)original);break;
        }
        ReleaseSRWLockExclusive(&pso_lock);
    }
    if(out[0])ID3D12PipelineState_Release(out[0]);if(out[1])ID3D12PipelineState_Release(out[1]);
}
/* Reactive-mask groundwork (trace only, opt-in AZIMUTH_REACTIVE_TRACE=1):
   remember blend/depth state per graphics PSO so scene-pass draws that blend
   into the scene colour (particles, glass, decals) can be identified. */
typedef struct{ID3D12PipelineState *pso;unsigned ps_hash;UINT src,dst,srca,dsta,op,opa;unsigned char blend,depth_enable,depth_write,mask;DXGI_FORMAT rt0;}AzBlendPSO;
#define AZB_MAX 16384u
static AzBlendPSO azb_tab[AZB_MAX];
static SRWLOCK azb_lock=SRWLOCK_INIT;
static volatile LONG azb_trace_state=-1;
static int azb_trace_on(void){
    LONG v=azb_trace_state;
    if(v<0){
        char b[4];v=GetEnvironmentVariableA("AZIMUTH_REACTIVE_TRACE",b,sizeof(b))==1&&b[0]=='1';
        InterlockedExchange(&azb_trace_state,v);
        if(v)log_msg("REACTIVE TRACE enabled (blend draws into the scene pass; no behaviour change)");
    }
    return (int)v;
}
static unsigned azb_slot(const void *p){size_t x=(size_t)p;x^=x>>17;x*=0x9E3779B1u;return (unsigned)(x>>3)&(AZB_MAX-1);}
static void azb_note_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc,ID3D12PipelineState *pso){
    if(!azb_trace_on()||!desc||!pso||!desc->PS.pShaderBytecode||!desc->NumRenderTargets)return;
    unsigned h=2166136261u;const unsigned char *b=(const unsigned char *)desc->PS.pShaderBytecode;
    for(SIZE_T i=0;i<desc->PS.BytecodeLength;++i)h=(h^b[i])*16777619u;
    AzBlendPSO e={0};const D3D12_RENDER_TARGET_BLEND_DESC *r=&desc->BlendState.RenderTarget[0];
    e.pso=pso;e.ps_hash=h;e.blend=r->BlendEnable!=0;e.src=r->SrcBlend;e.dst=r->DestBlend;e.srca=r->SrcBlendAlpha;e.dsta=r->DestBlendAlpha;
    e.op=r->BlendOp;e.opa=r->BlendOpAlpha;e.mask=r->RenderTargetWriteMask;
    e.depth_enable=desc->DepthStencilState.DepthEnable!=0;e.depth_write=desc->DepthStencilState.DepthWriteMask!=D3D12_DEPTH_WRITE_MASK_ZERO;e.rt0=desc->RTVFormats[0];
    AcquireSRWLockExclusive(&azb_lock);
    unsigned i=azb_slot(pso);
    for(unsigned n=0;n<64&&azb_tab[i].pso&&azb_tab[i].pso!=pso;++n)i=(i+1)&(AZB_MAX-1);
    azb_tab[i]=e;
    ReleaseSRWLockExclusive(&azb_lock);
}
/* Records the selected game's exact passes and builds its full-resolution MV variant. */
static void consider_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc, ID3D12PipelineState *pso,unsigned origin) {
    if (!desc || !pso || !g_device) {
        return;
    }

    sr_trace_pso(desc,pso,origin);
    azb_note_pso(desc,pso);
    postfx_replay_pso(desc,pso);
    visible_pso(desc,pso);
    int role = ROLE_NONE;
    const GameProfile *profile = profile_for_shader(&desc->PS, &role);
    if(dlss_sr_debug_mode())debug_shader_dump_pso(desc,profile?role:ROLE_NONE);
    if (!profile || role == ROLE_NONE || pso_known(pso)) {
        return;
    }

    if (role == ROLE_RESOLVE) {
        remember_pso(pso, NULL, role);
        static LONG logged_resolve;
        if (!InterlockedExchange(&logged_resolve, 1)) {
            log_msg("%s scene resolve pass found", profile->name);
        }
        return;
    }

    if(dlss_sr_trace_only()) {
        remember_pso(pso,NULL,ROLE_MV);
        log_msg("%s native velocity pass found (trace-only; no replacement PSO)",profile->name);
        return;
    }
    ID3DBlob *ps = compile(profile->mv_ps_hlsl, "main", "ps_5_0");
    if (!ps) {
        log_msg("%s motion-vector replacement shader compilation failed", profile->name);
        remember_pso(pso,NULL,ROLE_MV);
        return;
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = *desc;
    d.PS.pShaderBytecode = ID3D10Blob_GetBufferPointer(ps);
    d.PS.BytecodeLength = ID3D10Blob_GetBufferSize(ps);
    d.NumRenderTargets = 1;
    for (int i = 0; i < 8; ++i) {
        d.RTVFormats[i] = DXGI_FORMAT_UNKNOWN;
    }
    d.RTVFormats[0] = DXGI_FORMAT_R16G16_FLOAT;
    d.DSVFormat = DXGI_FORMAT_UNKNOWN;
    d.DepthStencilState.DepthEnable = FALSE;
    d.DepthStencilState.StencilEnable = FALSE;
    memset(&d.BlendState, 0, sizeof(d.BlendState));
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleDesc.Count = 1;
    d.SampleDesc.Quality = 0;
    d.SampleMask = UINT_MAX;
    d.CachedPSO.pCachedBlob = NULL;
    d.CachedPSO.CachedBlobSizeInBytes = 0;

    ID3D12PipelineState *variant = NULL;
    HRESULT vhr = real_CreateGraphicsPipelineState(g_device, &d, &IID_ID3D12PipelineState, (void **)&variant);
    ID3D10Blob_Release(ps);
    if (FAILED(vhr) || !variant) {
        log_msg("%s motion-vector variant PSO failed 0x%08lx", profile->name, vhr);
        remember_pso(pso,NULL,ROLE_MV);
        return;
    }

    azguide_build(profile,&d,pso);
    remember_pso(pso, variant, ROLE_MV);
    static LONG logged_mv;
    if (!InterlockedExchange(&logged_mv, 1)) {
        log_msg("%s motion-vector pass found; full-resolution replay variant ready", profile->name);
    }
}

static HRESULT STDMETHODCALLTYPE hook_CreateGraphicsPipelineState(
    ID3D12Device *dev, const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc, REFIID riid, void **out) {
    HRESULT hr = real_CreateGraphicsPipelineState(dev, desc, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        consider_pso(desc, (ID3D12PipelineState *)*out,1);
    }
    return hr;
}

static HRESULT(STDMETHODCALLTYPE *real_LoadGraphicsPipeline)(ID3D12PipelineLibrary *, LPCWSTR, const D3D12_GRAPHICS_PIPELINE_STATE_DESC *, REFIID, void **);
static HRESULT(STDMETHODCALLTYPE *real_LoadComputePipeline)(ID3D12PipelineLibrary *, LPCWSTR, const D3D12_COMPUTE_PIPELINE_STATE_DESC *, REFIID, void **);
static void dbg_note_compute(const D3D12_COMPUTE_PIPELINE_STATE_DESC *d,void *obj,unsigned origin);
static HRESULT STDMETHODCALLTYPE hook_LoadComputePipeline(ID3D12PipelineLibrary *lib, LPCWSTR name,
                                                          const D3D12_COMPUTE_PIPELINE_STATE_DESC *desc,
                                                          REFIID riid, void **out) {
    HRESULT hr = real_LoadComputePipeline(lib, name, desc, riid, out);
    if (SUCCEEDED(hr) && out && *out) dbg_note_compute(desc, *out, 2);
    return hr;
}
static HRESULT(STDMETHODCALLTYPE *real_CreatePipelineLibrary)(ID3D12Device1 *, const void *, SIZE_T, REFIID, void **);

static HRESULT STDMETHODCALLTYPE hook_LoadGraphicsPipeline(ID3D12PipelineLibrary *lib, LPCWSTR name,
                                                           const D3D12_GRAPHICS_PIPELINE_STATE_DESC *desc,
                                                           REFIID riid, void **out) {
    HRESULT hr = real_LoadGraphicsPipeline(lib, name, desc, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        consider_pso(desc, (ID3D12PipelineState *)*out,2);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE hook_CreatePipelineLibrary(ID3D12Device1 *dev, const void *blob, SIZE_T size,
                                                            REFIID riid, void **out) {
    HRESULT hr = real_CreatePipelineLibrary(dev, blob, size, riid, out);
    if (SUCCEEDED(hr) && out && *out) {
        patch_slot(VT_SLOT(*out, ID3D12PipelineLibraryVtbl, LoadGraphicsPipeline), (void *)hook_LoadGraphicsPipeline,
                   (void **)&real_LoadGraphicsPipeline);
        if (dlss_sr_debug_mode())
            patch_slot(VT_SLOT(*out, ID3D12PipelineLibraryVtbl, LoadComputePipeline), (void *)hook_LoadComputePipeline,
                       (void **)&real_LoadComputePipeline);
        static LONG logged;
        if (!InterlockedExchange(&logged, 1)) {
            log_msg("pipeline library hooked");
        }
    }
    return hr;
}

static int pso_lookup(ID3D12PipelineState *pso, ID3D12PipelineState **variant) {
    int role = ROLE_NONE;
    if (!pso) {
        return role;
    }
    AcquireSRWLockShared(&pso_lock);
    for (int i = 0; i < MAX_VARIANTS && variants[i].original; ++i) {
        if (variants[i].original == pso) {
            role = variants[i].role;
            if (variant) {
                *variant = variants[i].variant;
            }
            break;
        }
    }
    ReleaseSRWLockShared(&pso_lock);
    return role;
}

static int pso_known(ID3D12PipelineState *pso) {
    return pso_lookup(pso, NULL) != ROLE_NONE;
}

/* ---------------------------------------------------------------- command-list state */

typedef struct {
    ID3D12GraphicsCommandList *list;
    ID3D12PipelineState *pso;
    UINT num_rtv;
    BOOL rtv_single;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[8];
    BOOL has_dsv;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv;
    BOOL dsv_scene;      /* the scene depth buffer is bound: viewports get the DLSS jitter */
    BOOL vp_jittered;
    UINT num_vp, num_sc;
    D3D12_VIEWPORT vp[16]; /* as the game set them (unjittered) */
    D3D12_RECT sc[16];
    UINT num_heaps;
    ID3D12DescriptorHeap *heaps[2];
    uint64_t trace_heap_generation[2],trace_graphics_root_id,trace_compute_root_id;
    ID3D12RootSignature *compute_rs;
    UINT tables_mask;
    D3D12_GPU_DESCRIPTOR_HANDLE tables[AZRB_TABLES];
    /* Separate tracking so the legacy DLAA restore path is not changed. */
    ID3D12RootSignature *trace_graphics_rs;
    uint64_t trace_tables_mask,trace_compute_mask,trace_graphics_cbv_mask;
    int trace_bindings_uncertain,trace_bindings_known;
    int direct_recording; /* set only by observed successful Create/Reset */
    D3D12_GPU_DESCRIPTOR_HANDLE trace_compute_tables[AZRB_TABLES];
    D3D12_GPU_VIRTUAL_ADDRESS trace_graphics_cbv[AZRB_TABLES];
    uint64_t trace_graphics_constant_words[AZRB_TABLES];
    AzraValues trace_root_values;
    unsigned long long trace_recording_id,trace_work_seq,trace_watch_resolve;
    uint64_t ui_work_serial; /* experimental native UI only; value identity */
    int ui_pass_known,ui_pass_active;
    unsigned long long mt_epoch,mt_bind_seq; long long mt_bind_qpc; unsigned mt_origin,mt_bind_kind;
    unsigned trace_watch_count;
    int trace_watch_active;
    AzvisTail trace_tail;
    AznurHdrTail trace_ui_hdr_tail;
    AzvisBufferSamples trace_backbuffer_draws;
    D3D_PRIMITIVE_TOPOLOGY trace_topology;
    UINT trace_queries;
    int trace_predicated, trace_query_unknown;
} ListState;

static volatile LONG64 mt_epoch_serial;
static int mt_enabled(void){
    static volatile LONG cached;
    LONG c=InterlockedCompareExchange(&cached,0,0);
    if(!c){wchar_t v[2];c=GetEnvironmentVariableW(L"FH2_MOTION_GAP_TRACE",v,2)==1&&v[0]==L'1'?1:2;
        InterlockedCompareExchange(&cached,c,0);}
    return c==1;
}
static void mt_lifecycle(unsigned kind,ID3D12GraphicsCommandList *cl,const ListState *old,ID3D12PipelineState *pso,unsigned long long epoch);
static void mt_draw(unsigned kind,ID3D12GraphicsCommandList *cl,ListState *s,int role,int variant,UINT n,UINT instances,const void *other);
static void mt_indirect(ID3D12GraphicsCommandList *cl,ListState *s,ID3D12CommandSignature *sig,UINT max,ID3D12Resource *arg,UINT64 ao,ID3D12Resource *count,UINT64 offset);
static void mt_dispatch(ID3D12GraphicsCommandList *cl,ListState *s,UINT x,UINT y,UINT z);
static uint64_t mt_submit_begin(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists);
static void mt_submit_end(uint64_t call);
static void mt_boundary(ID3D12GraphicsCommandList *cl,const ListState *s);
static void mt_result(int result,ID3D12GraphicsCommandList *cl,const ListState *s);
static uint64_t mt_take_gap_capture(void);


#include "list_state_registry.inl"

/* ---------------------------------------------------------------- view map */

static SRWLOCK view_lock = SRWLOCK_INIT;

static UINT view_hash(SIZE_T handle) {
    return (UINT)(((UINT64)handle * 0x9E3779B97F4A7C15ull) >> 50) & (MAX_VIEWS - 1);
}

static void view_record(D3D12_CPU_DESCRIPTOR_HANDLE h, ID3D12Resource *res, DXGI_FORMAT view_format) {
    UINT w = 0, ht = 0;
    DXGI_FORMAT f = view_format;
    if (res) {
        D3D12_RESOURCE_DESC d;
        res->lpVtbl->GetDesc(res, &d);
        w = (UINT)d.Width;
        ht = d.Height;
        if (f == DXGI_FORMAT_UNKNOWN) {
            f = d.Format;
        }
    }
    AcquireSRWLockExclusive(&view_lock);
    UINT i = view_hash(h.ptr);
    ViewEntry *e = NULL;
    for (UINT k = 0; k < 32; ++k) {
        ViewEntry *c = &views[(i + k) & (MAX_VIEWS - 1)];
        if (c->handle == h.ptr || !c->handle) {
            e = c;
            break;
        }
    }
    if (!e) {
        e = &views[i]; /* evict */
    }
    e->format = f;
    e->width = w;
    e->height = ht;
    e->resource = res;
    e->handle = h.ptr;
    ReleaseSRWLockExclusive(&view_lock);
}

static int view_find(SIZE_T handle, ViewEntry *out) {
    if (!handle || !out) {
        return 0;
    }
    AcquireSRWLockShared(&view_lock);
    UINT i = view_hash(handle);
    for (UINT k = 0; k < 32; ++k) {
        const ViewEntry *c = &views[(i + k) & (MAX_VIEWS - 1)];
        if (c->handle == handle) {
            if (!c->resource) {
                ReleaseSRWLockShared(&view_lock);
                return 0;
            }
            *out = *c;
            ReleaseSRWLockShared(&view_lock);
            return 1;
        }
        if (!c->handle) {
            break;
        }
    }
    ReleaseSRWLockShared(&view_lock);
    return 0;
}

static void view_put_locked(SIZE_T handle, const ViewEntry *src) {
    UINT i = view_hash(handle);
    ViewEntry *e = NULL;
    for (UINT k = 0; k < 32; ++k) {
        ViewEntry *c = &views[(i + k) & (MAX_VIEWS - 1)];
        if (c->handle == handle || !c->handle) {
            e = c;
            break;
        }
    }
    if (!e) {
        if (!src) {
            return;
        }
        e = &views[i]; /* evict */
    }
    if (src) {
        e->format = src->format;
        e->width = src->width;
        e->height = src->height;
        e->resource = src->resource;
        e->handle = handle;
    } else if (e->handle == handle) {
        /* Keep handle non-zero to preserve linear-probe chains for colliding keys. */
        e->resource = NULL;
        e->width = 0;
        e->height = 0;
        e->format = DXGI_FORMAT_UNKNOWN;
    }
}

static void view_copy(ID3D12Device *dev, UINT nd, const D3D12_CPU_DESCRIPTOR_HANDLE *dst, const UINT *ds,
                      UINT ns, const D3D12_CPU_DESCRIPTOR_HANDLE *src, const UINT *ss,
                      D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (!dev || !dst || !src || (type != D3D12_DESCRIPTOR_HEAP_TYPE_RTV && type != D3D12_DESCRIPTOR_HEAP_TYPE_DSV)) {
        return;
    }
    UINT inc = ID3D12Device_GetDescriptorHandleIncrementSize(dev, type);
    if (!inc) {
        return;
    }
    UINT total = 0;
    for (UINT r = 0; r < nd; ++r) {
        UINT cnt = ds ? ds[r] : 1;
        if (cnt > MAX_VIEWS - total) {
            total = MAX_VIEWS;
            break;
        }
        total += cnt;
    }
    if (!total) {
        return;
    }
    ViewEntry stack_vals[64];
    unsigned char stack_present[64];
    ViewEntry *vals = stack_vals;
    unsigned char *present = stack_present;
    if (total > 64) {
        vals = (ViewEntry *)malloc(total * sizeof(*vals));
        present = (unsigned char *)malloc(total * sizeof(*present));
        if (!vals || !present) {
            free(vals);
            free(present);
            return;
        }
    }
    AcquireSRWLockExclusive(&view_lock);
    UINT idx = 0;
    for (UINT r = 0; r < ns && idx < total; ++r) {
        UINT cnt = ss ? ss[r] : 1;
        for (UINT j = 0; j < cnt && idx < total; ++j, ++idx) {
            SIZE_T sh = src[r].ptr + (SIZE_T)j * inc;
            present[idx] = 0;
            UINT h = view_hash(sh);
            for (UINT k = 0; k < 32; ++k) {
                const ViewEntry *c = &views[(h + k) & (MAX_VIEWS - 1)];
                if (c->handle == sh) {
                    if (c->resource) {
                        vals[idx] = *c;
                        present[idx] = 1;
                    }
                    break;
                }
                if (!c->handle) {
                    break;
                }
            }
        }
    }
    while (idx < total) {
        present[idx++] = 0;
    }
    idx = 0;
    for (UINT r = 0; r < nd && idx < total; ++r) {
        UINT cnt = ds ? ds[r] : 1;
        for (UINT j = 0; j < cnt && idx < total; ++j, ++idx) {
            SIZE_T dh = dst[r].ptr + (SIZE_T)j * inc;
            view_put_locked(dh, present[idx] ? &vals[idx] : NULL);
        }
    }
    ReleaseSRWLockExclusive(&view_lock);
    if (vals != stack_vals) {
        free(vals);
        free(present);
    }
}

#include "sr_route.inl"
#include "fg_trace.inl"
static void(STDMETHODCALLTYPE *real_ResolveQueryData)(ID3D12GraphicsCommandList *,ID3D12QueryHeap *,D3D12_QUERY_TYPE,UINT,UINT,ID3D12Resource *,UINT64);
static void(STDMETHODCALLTYPE *real_EndQuery)(ID3D12GraphicsCommandList *,ID3D12QueryHeap *,D3D12_QUERY_TYPE,UINT);
static void(STDMETHODCALLTYPE *real_ClearRenderTargetView)(ID3D12GraphicsCommandList *,D3D12_CPU_DESCRIPTOR_HANDLE,const FLOAT *,UINT,const D3D12_RECT *);
#include "debug_trace.inl"
#include "nr_chain_trace.inl"
#include "sr_route_hooks.inl"
#include "fh2_motion_trace.inl"

static void STDMETHODCALLTYPE hook_CreateRenderTargetView(ID3D12Device *dev, ID3D12Resource *res,
                                                          const D3D12_RENDER_TARGET_VIEW_DESC *desc,
                                                          D3D12_CPU_DESCRIPTOR_HANDLE h) {
    real_CreateRenderTargetView(dev, res, desc, h);
    view_record(h, res, desc ? desc->Format : DXGI_FORMAT_UNKNOWN);
    sr_trace_rtv(res,desc,h);
}

static void STDMETHODCALLTYPE hook_CreateDepthStencilView(ID3D12Device *dev, ID3D12Resource *res,
                                                          const D3D12_DEPTH_STENCIL_VIEW_DESC *desc,
                                                          D3D12_CPU_DESCRIPTOR_HANDLE h) {
    real_CreateDepthStencilView(dev, res, desc, h);
    view_record(h, res, desc ? desc->Format : DXGI_FORMAT_UNKNOWN);
    sr_trace_dsv(res,desc,h);
}

/* The scene depth buffer: depth+stencil at the scene colour's size (found at the resolve). */
static BOOL is_scene_dsv(D3D12_CPU_DESCRIPTOR_HANDLE h) {
    const GameProfile *profile = game_profile_active();
    ViewEntry eb;
    const ViewEntry *e = view_find(h.ptr, &eb) ? &eb : NULL;
    if (!profile || !e || !scene_color) {
        return FALSE;
    }
    if (!game_profile_is_jitter_depth(profile, e->format)) {
        return FALSE;
    }
    D3D12_RESOURCE_DESC d;
    scene_color->lpVtbl->GetDesc(scene_color, &d);
    return e->width == d.Width && e->height == d.Height;
}

/* ---------------------------------------------------------------- list hooks */

static void apply_viewports(ID3D12GraphicsCommandList *cl, ListState *s) {
    float jx, jy;
    if (s->dsv_scene && s->num_vp &&
        dlss_sr_jitter_size((UINT)s->vp[0].Width, (UINT)s->vp[0].Height) && dlss_jitter(&jx, &jy)) {
        D3D12_VIEWPORT vp[16];
        memcpy(vp, s->vp, s->num_vp * sizeof(*vp));
        for (UINT i = 0; i < s->num_vp; ++i) {
            vp[i].TopLeftX += jx;
            vp[i].TopLeftY += jy;
        }
        real_RSSetViewports(cl, s->num_vp, vp);
        s->vp_jittered = TRUE;
    } else {
        if (s->num_vp) {
            real_RSSetViewports(cl, s->num_vp, s->vp);
        }
        s->vp_jittered = FALSE;
    }
}

static void(STDMETHODCALLTYPE *real_ui_BeginRenderPass)(ID3D12GraphicsCommandList4 *,UINT,const D3D12_RENDER_PASS_RENDER_TARGET_DESC *,const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC *,D3D12_RENDER_PASS_FLAGS);
static void(STDMETHODCALLTYPE *real_ui_EndRenderPass)(ID3D12GraphicsCommandList4 *);
static SRWLOCK ui_pass_hook_lock=SRWLOCK_INIT;
static void STDMETHODCALLTYPE hook_ui_BeginRenderPass(ID3D12GraphicsCommandList4 *cl,UINT n,const D3D12_RENDER_PASS_RENDER_TARGET_DESC *rt,const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC *ds,D3D12_RENDER_PASS_FLAGS flags){
    ListState *s=state_for((ID3D12GraphicsCommandList *)cl);
    if(s)s->ui_pass_active=1;
    aznur_note_work(NULL);
    real_ui_BeginRenderPass(cl,n,rt,ds,flags);
}
static void STDMETHODCALLTYPE hook_ui_EndRenderPass(ID3D12GraphicsCommandList4 *cl){
    real_ui_EndRenderPass(cl);
    ListState *s=state_for((ID3D12GraphicsCommandList *)cl);
    if(s)s->ui_pass_active=0;
    aznur_note_work(NULL);
}
static int ui_pass_coverage(ID3D12GraphicsCommandList *cl){
    if(!azvis_native_ui)return 0;
    ID3D12GraphicsCommandList4 *v=NULL;
    HRESULT hr=IUnknown_QueryInterface((IUnknown *)cl,&IID_ID3D12GraphicsCommandList4,(void **)&v);
    if(hr==E_NOINTERFACE)return 1;
    if(FAILED(hr)||!v)return 0;
    int ok=0;
    if((void *)v==(void *)cl){
        AcquireSRWLockExclusive(&ui_pass_hook_lock);
        void **begin=VT_SLOT(v,ID3D12GraphicsCommandList4Vtbl,BeginRenderPass),**end=VT_SLOT(v,ID3D12GraphicsCommandList4Vtbl,EndRenderPass);
        if((!real_ui_BeginRenderPass||*begin==(void *)real_ui_BeginRenderPass||*begin==(void *)hook_ui_BeginRenderPass)&&
           (!real_ui_EndRenderPass||*end==(void *)real_ui_EndRenderPass||*end==(void *)hook_ui_EndRenderPass)){
            patch_slot(begin,(void *)hook_ui_BeginRenderPass,(void **)&real_ui_BeginRenderPass);
            patch_slot(end,(void *)hook_ui_EndRenderPass,(void **)&real_ui_EndRenderPass);
            ok=*begin==(void *)hook_ui_BeginRenderPass&&*end==(void *)hook_ui_EndRenderPass&&real_ui_BeginRenderPass&&real_ui_EndRenderPass;
        }
        ReleaseSRWLockExclusive(&ui_pass_hook_lock);
    }
    v->lpVtbl->Release(v);return ok;
}
static HRESULT STDMETHODCALLTYPE hook_Reset(ID3D12GraphicsCommandList *cl, ID3D12CommandAllocator *a,
                                            ID3D12PipelineState *pso) {
    AzftEntry *outer=azft_begin(AZFT_RESET_HOOK,a,cl,NULL,0,0,0,0);
    ListState *s = state_for(cl);
    unsigned long long epoch=mt_enabled()?(unsigned long long)InterlockedIncrement64(&mt_epoch_serial):0;
    if(mt_enabled())mt_lifecycle(6,cl,s,pso,epoch);
    AzftEntry *call=azft_begin(AZFT_RESET,a,cl,NULL,0,s?s->trace_recording_id:0,0,0);
    HRESULT hr=real_Reset(cl,a,pso);
    azft_end(call,hr);
    /* Failed Reset does not establish a new recording. */
    if(SUCCEEDED(hr)){
        sr_trace_reset(cl);
        if(!s)s=azlist_attach(cl);
        if(s){
            memset((char *)s + sizeof(s->list),0,sizeof(*s)-sizeof(s->list));
            s->pso=pso;s->direct_recording=cl->lpVtbl->GetType(cl)==D3D12_COMMAND_LIST_TYPE_DIRECT;s->trace_bindings_known=1;s->mt_epoch=epoch;s->mt_origin=2;
            if(s->direct_recording)s->ui_pass_known=ui_pass_coverage(cl);
            if(epoch){s->mt_bind_kind=2;s->mt_bind_seq=1;s->mt_bind_qpc=azvis_qpc();}
        }
        preview_reset(cl);
    }else if(mt_enabled())mt_lifecycle(9,cl,s,pso,epoch);
    azft_end(outer,hr);return hr;
}
static HRESULT STDMETHODCALLTYPE hook_Close(ID3D12GraphicsCommandList *cl){
    AzftEntry *call=azft_begin(AZFT_CLOSE,NULL,cl,NULL,0,0,0,0);
    ListState *s=azpv_queue_order?state_for(cl):NULL;
    uint64_t recording=s?s->trace_recording_id:0;
    HRESULT hr=real_Close(cl);
    azft_end(call,hr);
    if(recording)preview_close(cl,recording,hr);
    return hr;
}

static void STDMETHODCALLTYPE hook_SetPipelineState(ID3D12GraphicsCommandList *cl, ID3D12PipelineState *pso) {
    ListState *s = state_for(cl);
    if (s) {
        s->pso = pso;
        if(mt_enabled()){s->mt_bind_kind=3;++s->mt_bind_seq;s->mt_bind_qpc=azvis_qpc();}
    }
    real_SetPipelineState(cl, pso);
}

static void STDMETHODCALLTYPE hook_OMSetRenderTargets(ID3D12GraphicsCommandList *cl, UINT n,
                                                      const D3D12_CPU_DESCRIPTOR_HANDLE *rt, BOOL single,
                                                      const D3D12_CPU_DESCRIPTOR_HANDLE *ds) {
    real_OMSetRenderTargets(cl, n, rt, single, ds);
    ListState *s = state_for(cl);
    if (s) {
        s->num_rtv = n > 8 ? 8 : n;
        s->rtv_single = single;
        if (rt && n) {
            memcpy(s->rtv, rt, (single ? 1 : s->num_rtv) * sizeof(*rt));
        }
        s->has_dsv = ds != NULL;
        if (ds) {
            s->dsv = *ds;
        }
        BOOL scene = ds && is_scene_dsv(*ds);
        if (scene != s->dsv_scene) {
            s->dsv_scene = scene;
            if (s->num_vp && (scene || s->vp_jittered)) {
                apply_viewports(cl, s);
            }
        }
    }
}

static void STDMETHODCALLTYPE hook_RSSetViewports(ID3D12GraphicsCommandList *cl, UINT n, const D3D12_VIEWPORT *vp) {
    ListState *s = state_for(cl);
    if (!s || !n || !vp) {
        real_RSSetViewports(cl, n, vp);
        return;
    }
    s->num_vp = n > 16 ? 16 : n;
    memcpy(s->vp, vp, s->num_vp * sizeof(*vp));
    if (s->dsv_scene) {
        apply_viewports(cl, s);
    } else {
        real_RSSetViewports(cl, n, vp);
        s->vp_jittered = FALSE;
    }
}

static void STDMETHODCALLTYPE hook_RSSetScissorRects(ID3D12GraphicsCommandList *cl, UINT n, const D3D12_RECT *r) {
    ListState *s = state_for(cl);
    if (s) {
        s->num_sc = n > 16 ? 16 : n;
        if (r && s->num_sc) {
            memcpy(s->sc, r, s->num_sc * sizeof(*r));
        }
    }
    real_RSSetScissorRects(cl, n, r);
}

static void STDMETHODCALLTYPE hook_SetDescriptorHeaps(ID3D12GraphicsCommandList *cl, UINT n, ID3D12DescriptorHeap *const *h) {
    ListState *s = state_for(cl);
    if (s) {
        UINT tracked_n = n > 2 ? 2 : n;
        if(n>2||(n&&!h))s->trace_bindings_uncertain=1;
        uint64_t generation[2]={0};
        if(sr_trace_enabled()&&h){
            AcquireSRWLockShared(&azt_lock);
            for(UINT i=0;i<tracked_n;++i){AztHeap *meta=azt_heap_for_ptr(h[i]);if(meta)generation[i]=meta->generation;}
            ReleaseSRWLockShared(&azt_lock);
        }
        if(tracked_n!=s->num_heaps||(tracked_n&&(!h||memcmp(s->heaps,h,tracked_n*sizeof(*h))))||
           memcmp(generation,s->trace_heap_generation,sizeof(generation))){
            s->trace_tables_mask=0;s->trace_compute_mask=0;
        }
        s->num_heaps=tracked_n;
        memset(s->heaps,0,sizeof(s->heaps));
        if(tracked_n&&h)memcpy(s->heaps,h,tracked_n*sizeof(*h));
        memcpy(s->trace_heap_generation,generation,sizeof(generation));
    }
    real_SetDescriptorHeaps(cl, n, h);
}

static void STDMETHODCALLTYPE hook_SetComputeRootSignature(ID3D12GraphicsCommandList *cl, ID3D12RootSignature *rs) {
    ListState *s = state_for(cl);
    if (s) {
        uint64_t identity=0;
        if(sr_trace_enabled()&&rs){
            AcquireSRWLockShared(&azt_lock);AztRoot *meta=azt_root_slot(rs,0);
            if(meta)identity=meta->life->id;ReleaseSRWLockShared(&azt_lock);
        }
        if(s->compute_rs!=rs||s->trace_compute_root_id!=identity)s->trace_compute_mask=0;
        s->compute_rs=rs;s->trace_compute_root_id=identity;
    }
    real_SetComputeRootSignature(cl, rs);
}

static void STDMETHODCALLTYPE hook_SetComputeRootDescriptorTable(ID3D12GraphicsCommandList *cl,UINT index,D3D12_GPU_DESCRIPTOR_HANDLE base){
    ListState *s=state_for(cl);
    if(s&&index<AZRB_TABLES&&base.ptr){s->trace_compute_tables[index]=base;s->trace_compute_mask|=azrb_bit(index);}
    else if(s)s->trace_bindings_uncertain=1;
    real_SetComputeRootDescriptorTable(cl,index,base);
}
static int azra_enabled(void){
    static volatile LONG cached;
    LONG c=InterlockedCompareExchange(&cached,0,0);
    if(!c){c=azvis_owned_session&&azsl_d61_env(L"FH2_ROOT_ARGUMENT_RESTORE")?1:2;InterlockedCompareExchange(&cached,c,0);}
    return c==1;
}
static void STDMETHODCALLTYPE hook_SetGraphicsRootSignature(ID3D12GraphicsCommandList *cl, ID3D12RootSignature *rs) {
    ListState *s = state_for(cl);
    if (s) {
        uint64_t identity=0;
        if(sr_trace_enabled()&&rs){
            AcquireSRWLockShared(&azt_lock);AztRoot *meta=azt_root_slot(rs,0);
            if(meta)identity=meta->life->id;ReleaseSRWLockShared(&azt_lock);
        }
        if(!azrp_sr_enabled||s->trace_graphics_rs!=rs||s->trace_graphics_root_id!=identity){
            s->tables_mask=0;s->trace_tables_mask=0;s->trace_graphics_cbv_mask=0;
            memset(s->trace_graphics_constant_words,0,sizeof(s->trace_graphics_constant_words));
            memset(&s->trace_root_values,0,sizeof(s->trace_root_values));
        }
        s->trace_graphics_rs=rs;s->trace_graphics_root_id=identity;
    }
    real_SetGraphicsRootSignature(cl, rs);
}

static void STDMETHODCALLTYPE hook_SetGraphicsRootDescriptorTable(ID3D12GraphicsCommandList *cl, UINT index,
                                                                  D3D12_GPU_DESCRIPTOR_HANDLE base) {
    ListState *s = state_for(cl);
    if(s&&(index>=AZRB_TABLES||!base.ptr))s->trace_bindings_uncertain=1;
    if(s&&index<AZRB_TABLES){
        s->tables[index]=base;
        if(index<32)s->tables_mask|=1u<<index;
        if(base.ptr)s->trace_tables_mask|=azrb_bit(index);
        else s->trace_tables_mask&=~azrb_bit(index);
    }
    real_SetGraphicsRootDescriptorTable(cl, index, base);
}
/* Native direct arguments do not depend on a descriptor heap. Track their
   presence instead of inventing a CPU descriptor for a root CBV. */
static void STDMETHODCALLTYPE hook_SetGraphicsRootConstantBufferView(ID3D12GraphicsCommandList *cl,UINT index,D3D12_GPU_VIRTUAL_ADDRESS va){
    ListState *s=state_for(cl);
    if(s&&index<AZRB_TABLES){
        s->trace_graphics_cbv[index]=va;
        if(va&&!(va&255u))s->trace_graphics_cbv_mask|=azrb_bit(index);
        else s->trace_graphics_cbv_mask&=~azrb_bit(index);
    }else if(s)s->trace_bindings_uncertain=1;
    real_SetGraphicsRootConstantBufferView(cl,index,va);
}
static void STDMETHODCALLTYPE hook_SetGraphicsRoot32BitConstant(ID3D12GraphicsCommandList *cl,UINT index,UINT value,UINT offset){
    ListState *s=state_for(cl);uint64_t words=azrb_words(offset,1);
    if(s&&index<AZRB_TABLES&&words){s->trace_graphics_constant_words[index]|=words;
        if(azra_enabled())azra_put(&s->trace_root_values,index,offset,1,&value);
    }
    else if(s)s->trace_bindings_uncertain=1;
    real_SetGraphicsRoot32BitConstant(cl,index,value,offset);
}
static void STDMETHODCALLTYPE hook_SetGraphicsRoot32BitConstants(ID3D12GraphicsCommandList *cl,UINT index,UINT count,const void *data,UINT offset){
    ListState *s=state_for(cl);uint64_t words=azrb_words(offset,count);
    if(s&&index<AZRB_TABLES&&words&&data){s->trace_graphics_constant_words[index]|=words;
        if(azra_enabled())azra_put(&s->trace_root_values,index,offset,count,data);
    }
    else if(s&&count)s->trace_bindings_uncertain=1;
    real_SetGraphicsRoot32BitConstants(cl,index,count,data,offset);
}
static void STDMETHODCALLTYPE hook_ClearState(ID3D12GraphicsCommandList *cl,ID3D12PipelineState *pso){
    aznur_note_work(NULL);
    real_ClearState(cl,pso);
    ListState *s=state_for(cl);
    if(s){
        /* ClearState does not close or reset the physical recording.
           Retain its ID but require a new Reset for replay certainty. */
        unsigned long long recording=s->trace_recording_id;int direct_recording=s->direct_recording;
        unsigned long long mt_epoch=s->mt_epoch; unsigned mt_origin=s->mt_origin;
        if(mt_enabled())mt_lifecycle(7,cl,s,pso,mt_epoch);
        AzvisBufferSamples backbuffer_draws=s->trace_backbuffer_draws;
        memset((char *)s+sizeof(s->list),0,sizeof(*s)-sizeof(s->list));
        s->trace_recording_id=recording;s->direct_recording=direct_recording;s->pso=pso;s->mt_epoch=mt_epoch;s->mt_origin=mt_origin;
        if(mt_epoch){s->mt_bind_kind=4;s->mt_bind_seq=1;s->mt_bind_qpc=azvis_qpc();}
        s->trace_backbuffer_draws=backbuffer_draws;
        s->trace_bindings_uncertain=1;s->trace_query_unknown=1;
    }
}

static void STDMETHODCALLTYPE hook_ResourceBarrier(ID3D12GraphicsCommandList *cl, UINT n, const D3D12_RESOURCE_BARRIER *b) {
    if (sr_trace_enabled()) sr_trace_barriers(cl,state_for(cl),n,b);
    ID3D12Resource *color = scene_color, *depth = scene_depth;
    if (color || depth) {
        for (UINT i = 0; i < n; ++i) {
            if (b[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) {
                continue;
            }
            if (b[i].Transition.pResource == color) {
                InterlockedExchange(&scene_color_state, (LONG)b[i].Transition.StateAfter);
            } else if (b[i].Transition.pResource == depth) {
                InterlockedExchange(&scene_depth_state, (LONG)b[i].Transition.StateAfter);
            }
        }
    }
    real_ResourceBarrier(cl, n, b);
    if(azvis_observing()){ListState *s=state_for(cl);visible_work_barriers(cl,s,n,b);visible_trace_barriers(cl,s,n,b);}
}

void hooks_transition(ID3D12GraphicsCommandList *cl, ID3D12Resource *r, D3D12_RESOURCE_STATES from,
                      D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b;
    memset(&b, 0, sizeof(b));
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    real_ResourceBarrier(cl, 1, &b);
}

/* Opt-in complete snapshot of the native graphics root at the NGX boundary.
   This is a restore of observed values, not admission of unknown b13. */
static int azra_validate(const ListState *s){
    if(!s->trace_graphics_rs||!s->trace_recording_id||!s->direct_recording||
       !s->trace_bindings_known||s->trace_bindings_uncertain||s->trace_predicated||
       s->trace_queries||s->trace_query_unknown||!real_SetGraphicsRootSignature||
       !real_SetGraphicsRootConstantBufferView||!real_SetGraphicsRoot32BitConstant)return 0;
    AzrpRootEvidence e={0};
    if(!azrp_schema_bound(s,&e)||!azra_schema_ok(e.row,e.rows,e.parameters,e.flags,e.overflow,
          s->trace_graphics_cbv_mask,s->trace_graphics_constant_words,&s->trace_root_values))return 0;
    int ok=0;
    AcquireSRWLockShared(&azt_lock);
    AztRoot *gr=azt_bound_root(s,0);
    uint64_t valid=azrp_valid_tables(s,gr,s->trace_tables_mask,s->tables);
    ok=!azt_incomplete&&azrp_restore_ok(s,gr,s->trace_tables_mask,valid);
    ReleaseSRWLockShared(&azt_lock);
    return ok;
}
static void azra_apply(ID3D12GraphicsCommandList *cl,const ListState *s){
    for(unsigned i=0;i<AZRB_TABLES;++i)if(s->trace_graphics_cbv_mask&azrb_bit(i))
        real_SetGraphicsRootConstantBufferView(cl,i,s->trace_graphics_cbv[i]);
    for(unsigned i=0;i<s->trace_root_values.used;++i){
        const AzraWord *w=&s->trace_root_values.words[i];
        real_SetGraphicsRoot32BitConstant(cl,w->root,w->value,w->word);
    }
}
/* After DLSS has recorded its compute work into the game's list, put back what it changed. */
static void restore_after_dlss(ID3D12GraphicsCommandList *cl, ListState *s) {
    if (s->num_heaps) {
        real_SetDescriptorHeaps(cl, s->num_heaps, s->heaps);
    }
    if (s->compute_rs) {
        real_SetComputeRootSignature(cl, s->compute_rs);
        if(azrp_sr_enabled&&real_SetComputeRootDescriptorTable)for(UINT i=0;i<AZRB_TABLES;++i)
            if(s->trace_compute_mask&azrb_bit(i))real_SetComputeRootDescriptorTable(cl,i,s->trace_compute_tables[i]);
    }
    for (UINT i = 0; i < 32; ++i) {
        if (s->tables_mask & (1u << i)) {
            real_SetGraphicsRootDescriptorTable(cl, i, s->tables[i]);
        }
    }
    if(azrp_sr_enabled&&s->trace_graphics_rs)for(UINT i=32;i<AZRB_TABLES;++i)
        if(s->trace_tables_mask&azrb_bit(i))real_SetGraphicsRootDescriptorTable(cl,i,s->tables[i]);
    real_SetPipelineState(cl, s->pso);
}

/* ---------------------------------------------------------------- MV target */

#define transition hooks_transition

static D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle(ID3D12DescriptorHeap *heap, UINT index, UINT inc) {
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &h);
    h.ptr += (SIZE_T)index * inc;
    return h;
}

static int ensure_heaps(void) {
    if (rtv_heap) {
        return 1;
    }
    D3D12_DESCRIPTOR_HEAP_DESC hd;
    memset(&hd, 0, sizeof(hd));
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = 1;
    if (FAILED(ID3D12Device_CreateDescriptorHeap(g_device, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtv_heap))) {
        return 0;
    }
    rtv_inc = ID3D12Device_GetDescriptorHandleIncrementSize(g_device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return 1;
}

/* Called under mv_lock (exclusive). */
static int ensure_mv(UINT w, UINT h) {
    if (mv_tex && mv_w == w && mv_h == h) {
        return 1;
    }
    if (!g_device || !ensure_heaps()) {
        return 0;
    }
    if (mv_tex) {
        if (dlss_owned_runtime_supported()) {
            AcquireSRWLockShared(&azt_lock);
            uint64_t retire_before = azt_frame;
            ReleaseSRWLockShared(&azt_lock);
            if (azpv_mv_retire_owned(mv_tex, retire_before)) {
                mv_tex = NULL;
            }
        }
        if (mv_tex) {
            for (int i = 0; i < 16; ++i) {
                if (!retired[i]) {
                    retired[i] = mv_tex;
                    retired_at[i] = present_count;
                    mv_tex = NULL;
                    break;
                }
            }
        }
        if (mv_tex) {
            static volatile LONG cap_rows;
            LONG row=InterlockedIncrement(&cap_rows);
            if(row<=16||row%1024==0)log_msg("SR MV_RETENTION_FULL nativeOnly=1 capacity=16");
            return 0; /* no proven GPU retirement; retain old resources */
        }
    }
    D3D12_HEAP_PROPERTIES hp;
    memset(&hp, 0, sizeof(hp));
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R16G16_FLOAT;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_CLEAR_VALUE cv;
    memset(&cv, 0, sizeof(cv));
    cv.Format = rd.Format;
    if (FAILED(ID3D12Device_CreateCommittedResource(g_device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv,
                                                    &IID_ID3D12Resource, (void **)&mv_tex))) {
        log_msg("motion-vector texture %ux%u creation failed", w, h);
        mv_tex = NULL;
        return 0;
    }
    ID3D12Resource_SetName(mv_tex, L"AzimuthDLAA MotionVectors");
    ID3D12Device_CreateRenderTargetView(g_device, mv_tex, NULL, cpu_handle(rtv_heap, 0, rtv_inc));
    mv_w = w;
    mv_h = h;
    log_msg("motion-vector texture %ux%u R16G16_FLOAT", w, h);
    return 1;
}


/* Called under mv_lock, immediately after the normal MV replay. Each probe
   has unique private textures and RTVs retained until process exit. No
   shared handle, new root signature, source barrier or stale data guess. */
static ID3D12Resource *azguide_texture(UINT w,UINT h){
    D3D12_HEAP_PROPERTIES hp={0};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d={0};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;
    d.DepthOrArraySize=1;d.MipLevels=1;d.Format=DXGI_FORMAT_R32_FLOAT;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ID3D12Resource *r=NULL;
    if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,NULL,&IID_ID3D12Resource,(void **)&r)))return NULL;
    return r;
}
static void azguide_record(ID3D12GraphicsCommandList *cl,ListState *s,UINT w,UINT h,UINT vc,UINT ic,UINT sv,UINT si){
    azguide_latest=NULL;
    if(!azguide_enabled||azguide_count>=AZGUIDE_MAX||vc!=3||ic!=1||sv||si||!s||
       !real_CreateDescriptorHeap||!real_CreateRenderTargetView||s->trace_predicated||s->trace_queries||
       s->trace_query_unknown||s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST||
       cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT||w>3840||h>2160)return;
    AcquireSRWLockExclusive(&azt_lock);
    int active=azdbg.active&&azdbg.id==1&&azdbg.observed<azpv_capture_group_limit()&&!azt_incomplete;
    uint64_t resolve=azt_frame+1;
    if(active&&!s->trace_recording_id)s->trace_recording_id=++azt_generation;
    uint64_t recording=s->trace_recording_id;
    ReleaseSRWLockExclusive(&azt_lock);
    if(!active||!recording)return;
    AzGuidePSO p={0};
    AcquireSRWLockShared(&pso_lock);
    for(unsigned i=0;i<MAX_VARIANTS;++i)if(azguide_psos[i].original==s->pso){p=azguide_psos[i];break;}
    ReleaseSRWLockShared(&pso_lock);
    if(!p.stencil||!p.constants)return;
    AzGuideFrame *g=&azguide_frames[azguide_count++];
    g->stencil=azguide_texture(w,h);g->constants=azguide_texture(64,1);
    D3D12_DESCRIPTOR_HEAP_DESC hd={0};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.NumDescriptors=2;
    if(!g->stencil||!g->constants||FAILED(real_CreateDescriptorHeap(g_device,&hd,&IID_ID3D12DescriptorHeap,(void **)&g->rtv))||!g->rtv){
        log_msg("NR GUIDE_SKIP resolve=%llu reason=allocation",resolve);return;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rt=cpu_handle(g->rtv,0,rtv_inc);
    for(unsigned k=0;k<2;++k){
        UINT x=k?64:w,y=k?1:h;
        D3D12_VIEWPORT vp={0,0,(float)x,(float)y,0,1};D3D12_RECT sc={0,0,(LONG)x,(LONG)y};
        real_CreateRenderTargetView(g_device,k?g->constants:g->stencil,NULL,rt);
        real_SetPipelineState(cl,k?p.constants:p.stencil);real_OMSetRenderTargets(cl,1,&rt,FALSE,NULL);
        real_RSSetViewports(cl,1,&vp);real_RSSetScissorRects(cl,1,&sc);real_DrawInstanced(cl,3,1,0,0);
        rt.ptr+=rtv_inc;
    }
    g->list=(uintptr_t)cl;g->recording=recording;g->resolve=resolve;g->seq=(uint64_t)mv_seq+1;
    g->w=w;g->h=h;azguide_latest=g;
    log_msg("NR GUIDE_RECORDED resolve=%llu recording=%llu list=%p mvSeq=%llu size=%ux%u stencil=%p constants=%p cameraAndExposureCandidate=1",
        resolve,recording,(void *)cl,g->seq,w,h,(void *)g->stencil,(void *)g->constants);
}
/* Render only the validated 64x1 camera shader into a sidecar ring slot. */
static void azsl_record_camera(ID3D12GraphicsCommandList *cl,ListState *s,UINT w,UINT h,UINT vc,UINT ic,UINT sv,UINT si){
    /* Original camera shader and draw contract are unchanged. In the
       800p experiment require the exact live managed render profile. */
    if(!azsl_live_available()||!azsl_fg_work_requested()||!azsl_camera_begin||!azsl_camera_end||
       (azp_fg800?!hooks_sr_managed_profile(w,h):(w!=2592||h!=1080))||vc!=3||ic!=1||sv||si||
       !s||s->trace_predicated||s->trace_queries||s->trace_query_unknown||
       s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST||cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT)return;
    AcquireSRWLockExclusive(&azt_lock);
    int active=azdbg.id==1&&azvis_window_locked()&&!azt_incomplete;
    uint64_t resolve=azt_frame+1;
    if(active&&!s->trace_recording_id)s->trace_recording_id=++azt_generation;
    uint64_t recording=s->trace_recording_id;
    ReleaseSRWLockExclusive(&azt_lock);
    if(!active||!recording)return;
    ID3D12PipelineState *p=NULL;
    AcquireSRWLockShared(&pso_lock);
    for(unsigned i=0;i<MAX_VARIANTS;++i)if(azguide_psos[i].original==s->pso){p=azguide_psos[i].constants;break;}
    ReleaseSRWLockShared(&pso_lock);
    if(!p)return;
    D3D12_CPU_DESCRIPTOR_HANDLE rt={0};
    uint64_t id=azsl_camera_begin(g_device,cl,resolve,recording,(uint64_t)mv_seq+1,&rt);
    if(!id)return;
    D3D12_VIEWPORT vp={0,0,64,1,0,1};D3D12_RECT sc={0,0,64,1};
    real_SetPipelineState(cl,p);real_OMSetRenderTargets(cl,1,&rt,FALSE,NULL);
    real_RSSetViewports(cl,1,&vp);real_RSSetScissorRects(cl,1,&sc);real_DrawInstanced(cl,3,1,0,0);
    azsl_camera_end(cl,id);
    log_msg("FG CAMERA_RECORD resolve=%llu packet=%llu recording=%llu mvSeq=%llu",resolve,id,recording,(uint64_t)mv_seq+1);
}
static int azc_motion_gate;
static AzcMotionStamp azc_motion;
static int azc_motion_native_verified(ListState *s){
    if(!s||!s->trace_graphics_rs||!s->pso||s->num_rtv!=1||s->num_vp!=1||s->has_dsv||
       s->vp[0].Width<=0||s->vp[0].Height<=0||s->vp[0].Width>16384||s->vp[0].Height>16384)return 0;
    AcquireSRWLockShared(&azt_lock);
    int ok=0;
    AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);AztRoot *r=azt_bound_root(s,0);
    AztDesc *rt=azt_slot(azt_heap_for_cpu(s->rtv[0].ptr,D3D12_DESCRIPTOR_HEAP_TYPE_RTV),s->rtv[0].ptr,0);
    static const DWORD mvps[4]={0x8a12870f,0x60f7c6e9,0x21d28459,0x07b63a84};
    if(azt_incomplete||!p||memcmp(p->hash,mvps,16)||
       !(p->vs_hash[0]|p->vs_hash[1]|p->vs_hash[2]|p->vs_hash[3])||!azt_pso_root_matches(p,s)||
       !r||!r->complete||!rt||!rt->simple||rt->format!=DXGI_FORMAT_R16G16_FLOAT||
       !azt_life_live(rt->life)||rt->desc.Width!=(UINT)s->vp[0].Width||rt->desc.Height!=(UINT)s->vp[0].Height||
       s->vp[0].Width!=(float)rt->desc.Width||s->vp[0].Height!=(float)rt->desc.Height)goto done;
    AztDesc *inputs[2]={NULL,NULL};unsigned hits[2]={0,0};
    for(UINT i=0;i<r->count;++i){
        const AztRange *x=&r->ranges[i];if(x->space)continue;
        for(UINT reg=0;reg<2;++reg)if(reg>=x->reg&&reg-x->reg<x->count){
            ++hits[reg];inputs[reg]=azt_bound_srv(s,x,reg-x->reg);
        }
    }
    for(UINT j=0;j<2;++j){
        AztDesc *d=inputs[j];
        if(hits[j]!=1||!d||!d->res||!azt_life_live(d->life)||d->res==rt->res||
           d->desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||d->desc.DepthOrArraySize!=1||
           d->desc.SampleDesc.Count!=1||d->desc.Width!=2*rt->desc.Width||d->desc.Height!=2*rt->desc.Height)goto done;
    }
    /* Only view formats compatible with the known shader's float depth
       and unsigned stencil loads. Observations are not a new shader role. */
    ok=(inputs[0]->format==DXGI_FORMAT_R32_FLOAT||inputs[0]->format==DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS)&&
       (inputs[1]->format==DXGI_FORMAT_X32_TYPELESS_G8X24_UINT||inputs[1]->format==DXGI_FORMAT_R8_UINT);
done:
    ReleaseSRWLockShared(&azt_lock);
    return ok;
}
static void azc_motion_note(ID3D12GraphicsCommandList *cl,ListState *s,LONG64 sequence){
    if(!azc_motion_gate)return;
    AcquireSRWLockExclusive(&azt_lock);
    if(!s->trace_recording_id)s->trace_recording_id=++azt_generation;
    azc_motion=(AzcMotionStamp){(uintptr_t)cl,s->trace_recording_id,azt_frame+1,(uint64_t)sequence};
    ReleaseSRWLockExclusive(&azt_lock);
}
static int azc_motion_ready(ID3D12GraphicsCommandList *cl,ListState *s,LONG64 seq){
    if(!azc_motion_gate)return 1;
    AcquireSRWLockShared(&azt_lock);
    int ok=azc_motion_current(azc_motion,(uintptr_t)cl,s->trace_recording_id,azt_frame+1,(uint64_t)seq);
    ReleaseSRWLockShared(&azt_lock);
    return ok;
}
static void mv_invalidate_owned(void){
    if(!dlss_owned_runtime_supported())return;
    AcquireSRWLockExclusive(&mv_lock);
    mv_latest_recorded=0;
    ReleaseSRWLockExclusive(&mv_lock);
}
static void record_mv_pass(ID3D12GraphicsCommandList *cl, ListState *s, ID3D12PipelineState *variant,
                           UINT vc, UINT ic, UINT sv, UINT si) {
    const GameProfile *profile = game_profile_active();
    if (!profile) {
        mv_invalidate_owned();
        return;
    }
    if(azc_motion_gate&&(ic!=1||sv||si||(vc!=3&&vc!=6)||!s->trace_bindings_known||s->trace_predicated||s->trace_queries||s->trace_query_unknown||
       s->trace_bindings_uncertain||s->num_rtv!=1||s->num_vp!=1||s->has_dsv||
       s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||s->vp[0].Width<=0||s->vp[0].Height<=0||
       s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST||!azc_motion_native_verified(s))){
        static volatile LONG rows;if(InterlockedIncrement(&rows)<=16)
            log_msg("SR MV_GATE_REJECT reason=native_binding_or_draw_contract recording=%llu list=%p pso=%p nativeDrawRetained=1",
                s->trace_recording_id,(void *)cl,(void *)s->pso);
        mv_invalidate_owned();
        return;
    }
    UINT w = (UINT)(s->vp[0].Width * profile->mv_resolution_scale + 0.5f);
    UINT h = (UINT)(s->vp[0].Height * profile->mv_resolution_scale + 0.5f);
    AcquireSRWLockExclusive(&mv_lock);
    mv_latest_recorded=0;
    if (ensure_mv(w, h)) {
        azpv_mv_note_list(cl);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = cpu_handle(rtv_heap, 0, rtv_inc);
        D3D12_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
        D3D12_RECT sc = {0, 0, (LONG)w, (LONG)h};
        transition(cl, mv_tex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        real_SetPipelineState(cl, variant);
        real_OMSetRenderTargets(cl, 1, &rtv, FALSE, NULL);
        real_RSSetViewports(cl, 1, &vp);
        real_RSSetScissorRects(cl, 1, &sc);
        real_DrawInstanced(cl, vc, ic, sv, si);
        transition(cl, mv_tex, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if(azguide_enabled)azguide_record(cl,s,w,h,vc,ic,sv,si);
        if(azsl_live_available())azsl_record_camera(cl,s,w,h,vc,ic,sv,si);
        /* Restore the game's state exactly as it set it. */
        real_SetPipelineState(cl, s->pso);
        real_OMSetRenderTargets(cl, s->num_rtv, s->num_rtv ? s->rtv : NULL, s->rtv_single,
                                s->has_dsv ? &s->dsv : NULL);
        apply_viewports(cl, s);
        if (s->num_sc) {
            real_RSSetScissorRects(cl, s->num_sc, s->sc);
        }
        mv_latest_recorded=1;
        LONG64 produced=InterlockedIncrement64(&mv_seq);
        azc_motion_note(cl,s,produced);
        static int once;
        if (!once) {
            once = 1;
            log_msg("first full-resolution motion-vector pass recorded (%ux%u)", w, h);
        }
    }
    ReleaseSRWLockExclusive(&mv_lock);
}

static void record_mv_pass_indexed(ID3D12GraphicsCommandList *cl, ListState *s, ID3D12PipelineState *variant,
                                   UINT index_count, UINT instance_count, UINT start_index,
                                   INT base_vertex, UINT start_instance) {
    const GameProfile *profile = game_profile_active();
    if (!profile) {
        mv_invalidate_owned();
        return;
    }
    if(azc_motion_gate&&(instance_count!=1||start_instance||start_index||base_vertex||(index_count!=3&&index_count!=6)||!s->trace_bindings_known||s->trace_predicated||s->trace_queries||s->trace_query_unknown||
       s->trace_bindings_uncertain||s->num_rtv!=1||s->num_vp!=1||s->has_dsv||
       s->vp[0].TopLeftX!=0||s->vp[0].TopLeftY!=0||s->vp[0].Width<=0||s->vp[0].Height<=0||
       s->trace_topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST||!azc_motion_native_verified(s))){
        static volatile LONG rows;if(InterlockedIncrement(&rows)<=16)
            log_msg("SR MV_GATE_REJECT reason=native_binding_or_draw_contract recording=%llu list=%p pso=%p nativeDrawRetained=1",
                s->trace_recording_id,(void *)cl,(void *)s->pso);
        mv_invalidate_owned();
        return;
    }
    UINT w = (UINT)(s->vp[0].Width * profile->mv_resolution_scale + 0.5f);
    UINT h = (UINT)(s->vp[0].Height * profile->mv_resolution_scale + 0.5f);
    AcquireSRWLockExclusive(&mv_lock);
    mv_latest_recorded=0;
    if (ensure_mv(w, h)) {
        azpv_mv_note_list(cl);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = cpu_handle(rtv_heap, 0, rtv_inc);
        D3D12_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
        D3D12_RECT sc = {0, 0, (LONG)w, (LONG)h};
        transition(cl, mv_tex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        real_SetPipelineState(cl, variant);
        real_OMSetRenderTargets(cl, 1, &rtv, FALSE, NULL);
        real_RSSetViewports(cl, 1, &vp);
        real_RSSetScissorRects(cl, 1, &sc);
        real_DrawIndexedInstanced(cl, index_count, instance_count, start_index, base_vertex, start_instance);
        if(azguide_enabled)azguide_latest=NULL; /* no invented indexed-pass coverage */
        transition(cl, mv_tex, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        real_SetPipelineState(cl, s->pso);
        real_OMSetRenderTargets(cl, s->num_rtv, s->num_rtv ? s->rtv : NULL, s->rtv_single,
                                s->has_dsv ? &s->dsv : NULL);
        apply_viewports(cl, s);
        if (s->num_sc) {
            real_RSSetScissorRects(cl, s->num_sc, s->sc);
        }
        mv_latest_recorded=1;
        LONG64 produced=InterlockedIncrement64(&mv_seq);
        azc_motion_note(cl,s,produced);
        static int once;
        if (!once) {
            once = 1;
            log_msg("motion-vector replay using indexed draw");
        }
    }
    ReleaseSRWLockExclusive(&mv_lock);
}

/* Observe the producer before PREVIEW has a group. A final candidate with
   missing=0 does not establish that native velocity or NGX ran.
   These counters are diagnostic only and never authorize a replay. */
static volatile LONG64 azprod_mv_draws,azprod_mv_attempts;
static void azprod_note_mv(ListState *s,ID3D12PipelineState *variant){
    if(!azvis_owned_session)return;
    InterlockedIncrement64(&azprod_mv_draws);
    if(s&&s->num_vp&&variant&&!dlss_sr_trace_only())InterlockedIncrement64(&azprod_mv_attempts);
}
enum AzprodReason {
    AZPROD_OK=0, AZPROD_SCENE_BINDINGS, AZPROD_SCENE_VIEW_MAP, AZPROD_SCENE_FORMAT,
    AZPROD_USER_TRANSITION, AZPROD_USER_OFF, AZPROD_INPUT_MISSING,
    AZPROD_NO_FRESH_MV, AZPROD_EVALUATE_FAILED, AZPROD_MV_RECORDING
};
static void azprod_edge(ListState *s,ID3D12GraphicsCommandList *cl,enum AzprodReason why,LONG64 seq,LONG64 consumed){
    if(!azvis_owned_session)return;
    static const char *const reasons[]={"ok","scene_bindings","scene_view_map","scene_format",
        "user_transition","user_off","input_missing","no_fresh_mv","evaluate_rejected_or_failed","mv_recording_unproven"};
    static volatile LONG prior=-1,reports;
    LONG old=InterlockedExchange(&prior,(LONG)why);
    mt_result(why==AZPROD_OK?1:(why==AZPROD_NO_FRESH_MV||why==AZPROD_MV_RECORDING)?2:(why==AZPROD_USER_OFF||why==AZPROD_USER_TRANSITION)?3:0,cl,s);
    int report=old!=(LONG)why&&InterlockedIncrement(&reports)<=128;
    if(!report&&!azpv_gap_trace)return;
    AcquireSRWLockShared(&azt_lock);
    unsigned long long next=azt_frame+1,gen=azt_generation;
    ReleaseSRWLockShared(&azt_lock);
    unsigned long epoch=dlss_owned_sr_epoch();
    preview_gap_note(next,epoch,s?s->trace_recording_id:0,reasons[why],1);
    if(!report)return;
    log_msg("SR PRODUCER_EDGE nextResolve=%llu reason=%s prior=%ld recording=%llu traceGeneration=%llu list=%p pso=%p mvSeq=%lld consumedMvSeq=%lld nativeMvDraws=%lld replayAttempts=%lld color=%p depth=%p mv=%p rtvCount=%u dsv=%d vpCount=%u srEpoch=%lu qpc=%lld",
        next,reasons[why],(long)old,s?s->trace_recording_id:0,gen,(void *)cl,s?(void *)s->pso:NULL,
        (long long)seq,(long long)consumed,
        (long long)InterlockedCompareExchange64(&azprod_mv_draws,0,0),
        (long long)InterlockedCompareExchange64(&azprod_mv_attempts,0,0),
        (void *)scene_color,(void *)scene_depth,(void *)mv_tex,
        s?s->num_rtv:0,s?s->has_dsv:0,s?s->num_vp:0,epoch,azvis_qpc());
}
static BOOL note_scene_resources(ListState *s,ID3D12GraphicsCommandList *cl) {
    const GameProfile *profile = game_profile_active();
    if (!profile || !s->num_rtv || !s->has_dsv) {
        azprod_edge(s,cl,AZPROD_SCENE_BINDINGS,mv_seq,dlss_mv_seq);
        return FALSE;
    }
    ViewEntry cb, db;
    const ViewEntry *c = view_find(s->rtv[0].ptr, &cb) ? &cb : NULL;
    const ViewEntry *d = view_find(s->dsv.ptr, &db) ? &db : NULL;
    if (!c || !d || !c->resource || !d->resource) {
        azprod_edge(s,cl,AZPROD_SCENE_VIEW_MAP,mv_seq,dlss_mv_seq);
        static int warned;
        if (!warned++) {
            log_msg("scene resolve: render-target/depth views not in the view map");
        }
        return FALSE;
    }
    if ((profile->resolve_rtv_format != DXGI_FORMAT_UNKNOWN && c->format != profile->resolve_rtv_format) ||
        (profile->resolve_dsv_format != DXGI_FORMAT_UNKNOWN && d->format != profile->resolve_dsv_format)) {
        azprod_edge(s,cl,AZPROD_SCENE_FORMAT,mv_seq,dlss_mv_seq);
        static LONG format_warned;
        if (!InterlockedExchange(&format_warned, 1)) {
            log_msg("%s resolve format mismatch: color=%d expected=%d depth=%d expected=%d; DLAA capture skipped",
                    profile->name, (int)c->format, (int)profile->resolve_rtv_format,
                    (int)d->format, (int)profile->resolve_dsv_format);
        }
        return FALSE;
    }
    if (c->resource != scene_color || d->resource != scene_depth) {
        scene_color = c->resource;
        scene_depth = d->resource;
        if (profile->capture_sets_write_states) {
            InterlockedExchange(&scene_color_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            InterlockedExchange(&scene_depth_state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        }
        static UINT logged_w, logged_h;
        if (logged_w != c->width || logged_h != c->height) {
            logged_w = c->width;
            logged_h = c->height;
            log_msg("%s scene resources captured at %ux%u", profile->name, c->width, c->height);
        }
    }
    return TRUE;
}

/* Once per scene frame, from run_dlss: old motion-vector textures are released 8 frames after they
   were replaced, when the GPU is done with them. This used to be counted in a Present hook, but
   the Steam overlay hooks Present too, and with both of them on the swap chain's vtable the game
   crashed as it started, launched from Steam (the overlay's Present calling itself until the stack
   overflowed). Nothing else here needs Present. */
static void count_frame(void) {
    /* Do not drive DLSS temporal state from Present. Azimuth may own multiple
       swap chains and their Presents are not a reliable scene-frame boundary.
       run_dlss() now updates jitter_live directly from the DLAA evaluation result. */

    InterlockedIncrement64(&present_count);
    /* Owned mode never retires by elapsed frames. Do not lock and scan
       sixteen quarantined entries on every resolve. */
    if(dlss_owned_runtime_supported())return;
    AcquireSRWLockExclusive(&mv_lock);
    for (int i = 0; i < 16; ++i) {
        /* Resolve/Present counts are not GPU completion. Keep old MV
           generations quarantined for owned FH2 until exact producer
           retirement is available; ensure_mv's 16 slots bound retention.
           Legacy DLAA behavior is unchanged here. */
        if (retired[i] && present_count - retired_at[i] > 8) {
            ID3D12Resource_Release(retired[i]);
            retired[i] = NULL;
        }
    }
    ReleaseSRWLockExclusive(&mv_lock);
}

/* Capture allocation and viewport separately: the resolve viewport is not
   necessarily the main geometry viewport. No GPU readback or new GPU work. */
static void sr_trace_geometry(ListState *s) {
    static volatile LONG budget;
    if (!sr_trace_enabled() || !s || !scene_color || !scene_depth ||
        (dlss_sr_debug_mode() ? !azdbg_sample(0) : InterlockedIncrement(&budget) > 64)) return;
    D3D12_RESOURCE_DESC c, d;
    scene_color->lpVtbl->GetDesc(scene_color, &c);
    scene_depth->lpVtbl->GetDesc(scene_depth, &d);
    log_msg("SR GEOMETRY color=%ux%u depth=%ux%u cfmt=%d dfmt=%d samples=%u/%u vpCount=%u viewport=%.2f,%.2f,%.2f,%.2f scCount=%u scissor=%ld,%ld,%ld,%ld",
        (UINT)c.Width, c.Height, (UINT)d.Width, d.Height, (int)c.Format, (int)d.Format,
        c.SampleDesc.Count, d.SampleDesc.Count, s->num_vp,
        s->num_vp ? s->vp[0].TopLeftX : 0.0, s->num_vp ? s->vp[0].TopLeftY : 0.0,
        s->num_vp ? s->vp[0].Width : 0.0, s->num_vp ? s->vp[0].Height : 0.0,
        s->num_sc, (long)(s->num_sc ? s->sc[0].left : 0),
        (long)(s->num_sc ? s->sc[0].top : 0), (long)(s->num_sc ? s->sc[0].right : 0),
        (long)(s->num_sc ? s->sc[0].bottom : 0));
}
static void sr_trace_native_velocity(ListState *s) {
    static volatile LONG budget;
    if (!sr_trace_enabled() || !s || !s->num_vp ||
        (dlss_sr_debug_mode() ? !azdbg_sample(1) : InterlockedIncrement(&budget) > 64)) return;
    ViewEntry rtb;
    const ViewEntry *rt = (s->num_rtv && view_find(s->rtv[0].ptr, &rtb)) ? &rtb : NULL;
    log_msg("SR NATIVE VELOCITY target=%ux%u format=%d viewport=%.2f,%.2f,%.2f,%.2f",
        rt ? rt->width : 0, rt ? rt->height : 0, rt ? (int)rt->format : 0,
        s->vp[0].TopLeftX, s->vp[0].TopLeftY, s->vp[0].Width, s->vp[0].Height);
}

/* Only NativeSR skips speculative producer work once gameplay is known.
   A fresh exact native Final can re-admit work even when SR was skipped.
   The actual new Final, not this previous-frame hint, authorizes routing. */
static int azn_work_requested(void){
    if(!azp_native_sr())return 1;
    if(!dlss_owned_sr_active())return 0;
    if(!azvis_observing())return 1; /* preserve fresh NGX readiness warmup */
    if(!azn_output_ready()||InterlockedCompareExchange(&azvis_chain_changed,0,0))return 0;
    AcquireSRWLockShared(&azt_lock);
    uint64_t prior=azt_frame;
    ReleaseSRWLockShared(&azt_lock);
    return aznp_recent_target(prior,(uint64_t)InterlockedCompareExchange64(&azn_last_direct_resolve,0,0));
}
static void run_dlss(ID3D12GraphicsCommandList *cl, ListState *s) {
    sr_trace_geometry(s);
    LONG64 seq = InterlockedCompareExchange64(&mv_seq,0,0);
    static LONG stale_resolves;
    static LONG fallback_active;
    int fallback = 0;

    count_frame();
    if(dlss_owned_apply_sr()){
        azprod_edge(s,cl,AZPROD_USER_TRANSITION,seq,dlss_mv_seq);
        dlss_mv_seq=seq;dlss_end_frame(0);
        sr_trace_resolved(cl,scene_color,NULL);
        return;
    }
    /* Keep the existing pre-gameplay warmup. Once gameplay is armed, an
       unsupported physical output must not continually evaluate NGX. */
    if(azp_native_sr()&&dlss_owned_sr_active()&&!azn_work_requested()){
        dlss_mv_seq=seq;dlss_end_frame(0);sr_trace_resolved(cl,scene_color,NULL);
        return;
    }
    /* While paused, consume only the MV sequence number, never its data.
       The resumed epoch must have a genuinely new velocity pass. */
    if(dlss_owned_runtime_supported()&&!dlss_owned_sr_active())dlss_mv_seq=seq;
    if (!dlss_enabled() || !scene_color || !scene_depth || dlss_sr_trace_only() ||
        (dlss_sr_mode()==AZSR_ROUTE && !sr_trace_route_ready())) {
        azprod_edge(s,cl,!dlss_owned_sr_active()?AZPROD_USER_OFF:AZPROD_INPUT_MISSING,seq,dlss_mv_seq);
        if (dlss_sr_mode()==AZSR_ROUTE) dlss_sr_route_result(0);
        sr_trace_resolved(cl,scene_color,NULL);
        return;
    }

    if (seq == dlss_mv_seq) {
        if(azvis_owned_session){
            /* SR rejects fresh_mv=0 before NGX evaluation anyway. Do not
               clear or transition the shared MV texture merely to call a
               known-rejected SR path. Preserve native output and force a
               new history when genuine motion production returns. DLAA's
               existing zero-MV pause/photo fallback remains unchanged. */
            azprod_edge(s,cl,AZPROD_NO_FRESH_MV,seq,dlss_mv_seq);
            dlss_end_frame(0);
            sr_trace_resolved(cl,scene_color,NULL);
            return;
        }
        LONG n = InterlockedIncrement(&stale_resolves);
        /* Some game states keep running the scene resolve while the velocity pass stops.
           Never feed stale vectors back into DLSS. After two consecutive resolves with
           no fresh MV pass, switch to a history-reset fallback: zero vectors, no
           temporal jitter, and a reset on every frame. */
        if (n < 2) {
            if (dlss_sr_mode() >= AZSR_PROBE) dlss_end_frame(0);
            sr_trace_resolved(cl,scene_color,NULL);
            return;
        }
        fallback = 1;
        if (!InterlockedExchange(&fallback_active, 1)) {
            log_msg("DLSS pause/photo fallback active: no fresh MV pass; using zero motion vectors with history reset");
        }
    } else {
        InterlockedExchange(&stale_resolves, 0);
        if (InterlockedExchange(&fallback_active, 0)) {
            log_msg("DLSS fresh motion vectors resumed; leaving pause/photo fallback");
        }
        dlss_mv_seq = seq;
    }


    /* DLSS records through the same (hooked) list methods, so keep the game's view of the list
       and of the scene resources' states, and put both back afterwards. */
    if(sr_trace_enabled()&&!s->trace_recording_id){
        AcquireSRWLockExclusive(&azt_lock);
        if(!s->trace_recording_id)s->trace_recording_id=++azt_generation;
        ReleaseSRWLockExclusive(&azt_lock);
    }
    ListState saved = *s;
    int root_attempt=azra_enabled()&&azvis_owned_session&&!azsl_fg_work_requested();
    int root_restore=root_attempt&&azra_validate(&saved);
    LONG color_state = InterlockedCompareExchange(&scene_color_state, 0, 0);
    LONG depth_state = InterlockedCompareExchange(&scene_depth_state, 0, 0);
    AcquireSRWLockShared(&mv_lock);
    /* The previously sampled sequence and actual shared texture must
       describe the same producer. Do not race a different recording. */
    LONG64 locked_seq=InterlockedCompareExchange64(&mv_seq,0,0);
    if(!mv_tex || (dlss_owned_runtime_supported()&&!mv_latest_recorded) ||
       (!fallback&&dlss_sr_mode()>=AZSR_PROBE&&(locked_seq!=seq||!azc_motion_ready(cl,s,seq)))){
        dlss_mv_seq=locked_seq;
        ReleaseSRWLockShared(&mv_lock);
        azprod_edge(s,cl,AZPROD_MV_RECORDING,locked_seq,seq);
        dlss_end_frame(0);sr_trace_resolved(cl,scene_color,NULL);return;
    }
    azpv_mv_note_list(cl);

    if (fallback) {
        /* R16G16_FLOAT zero motion is valid for a disconnected/static frame.  Clear the
           texture instead of reusing the last gameplay vectors. */
        const FLOAT zero[4] = {0, 0, 0, 0};
        D3D12_CPU_DESCRIPTOR_HANDLE mv_rtv = cpu_handle(rtv_heap, 0, rtv_inc);
        transition(cl, mv_tex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        ID3D12GraphicsCommandList_ClearRenderTargetView(cl, mv_rtv, zero, 0, NULL);
        transition(cl, mv_tex, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        /* dlss_end_frame(0) below forces reset and keeps jitter disabled. */
    }

    const GameProfile *profile = game_profile_active();
    AzSRSize resolve = {0,0};
    int top_left = 0;
    if (s->num_vp == 1 && s->vp[0].Width > 0 && s->vp[0].Height > 0 &&
        s->vp[0].Width <= 16384 && s->vp[0].Height <= 16384) {
        resolve = (AzSRSize){(UINT)s->vp[0].Width,(UINT)s->vp[0].Height};
        top_left = s->vp[0].TopLeftX == 0 && s->vp[0].TopLeftY == 0 &&
            s->vp[0].Width == (float)resolve.w && s->vp[0].Height == (float)resolve.h &&
            s->num_sc == 1 && azsr_scissor_ok(dlss_sr_mode(),resolve,s->sc[0].left,s->sc[0].top,s->sc[0].right,s->sc[0].bottom);
    }
    AzftEntry *resolve_call=azft_begin(AZFT_RESOLVE,NULL,cl,NULL,0,s?s->trace_recording_id:0,0,0);
    int ok = dlss_run(cl, scene_color, (D3D12_RESOURCE_STATES)color_state, scene_depth,
                     (D3D12_RESOURCE_STATES)depth_state, mv_tex, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                     resolve,top_left,profile && !strcmp(profile->id,"fh2"),!fallback);
    azft_end(resolve_call,ok?S_OK:S_FALSE);
    ReleaseSRWLockShared(&mv_lock);
    InterlockedExchange(&scene_color_state, color_state);
    InterlockedExchange(&scene_depth_state, depth_state);
    root_restore=root_restore&&s->trace_recording_id==saved.trace_recording_id&&s->trace_graphics_rs==saved.trace_graphics_rs&&s->trace_graphics_root_id==saved.trace_graphics_root_id&&
        s->compute_rs==saved.compute_rs&&s->trace_compute_root_id==saved.trace_compute_root_id&&!s->trace_bindings_uncertain&&azra_validate(&saved);
    if(s->trace_graphics_rs!=saved.trace_graphics_rs||s->trace_graphics_root_id!=saved.trace_graphics_root_id){
        saved.trace_graphics_rs=NULL;saved.trace_graphics_root_id=0; saved.trace_tables_mask=0;
        saved.trace_bindings_uncertain=1;
    } else if(!azrp_sr_enabled) saved.trace_tables_mask &= saved.tables_mask;
    if(azrp_sr_enabled){
        /* NGX may change direct root arguments. This legacy restoration
           is not proof of their values; require subsequent native binds
           before accepting the SR replay. If a root signature changed,
           an entire recording is uncertain until reset. */
        if(!root_restore){
            saved.trace_graphics_cbv_mask=0;
            memset(saved.trace_graphics_constant_words,0,sizeof(saved.trace_graphics_constant_words));
            memset(&saved.trace_root_values,0,sizeof(saved.trace_root_values));
        }
        if(s->compute_rs!=saved.compute_rs||s->trace_compute_root_id!=saved.trace_compute_root_id||s->trace_bindings_uncertain)saved.trace_bindings_uncertain=1;
    }
    *s = saved;
    if(root_restore){
        real_SetGraphicsRootSignature(cl,s->trace_graphics_rs);
        s->tables_mask=(UINT)s->trace_tables_mask;
    }
    restore_after_dlss(cl, s);
    if(root_restore)azra_apply(cl,s);
    if(root_attempt){
        static volatile LONG64 restored,rejected;
        LONG64 n=root_restore?InterlockedIncrement64(&restored):InterlockedIncrement64(&rejected);
        if(n<=8||n%1024==0)log_msg("SR ROOT_RESTORE applied=%d recording=%llu root=%p actualWords=%u restored=%lld rejected=%lld displayVerified=0",
            root_restore,s->trace_recording_id,(void *)s->trace_graphics_rs,s->trace_root_values.used,
            (long long)InterlockedCompareExchange64(&restored,0,0),(long long)InterlockedCompareExchange64(&rejected,0,0));
    }

    /* In normal gameplay, a successful DLAA evaluation enables next-frame jitter.
       Fallback frames deliberately remain disconnected from history: dlss_end_frame(0)
       keeps reset asserted and suppresses camera jitter until fresh MVs return. */
    azprod_edge(s,cl,ok?AZPROD_OK:AZPROD_EVALUATE_FAILED,seq,dlss_mv_seq);
    dlss_end_frame((!fallback && ok) ? 1 : 0);
    sr_trace_resolved(cl,scene_color,(!fallback && ok && dlss_sr_mode()==AZSR_ROUTE)?dlss_sr_route_output():NULL);
    if(!fallback&&ok)azc_scene_begin(cl,s,scene_color);
}

/* Resolve dispatch is exact-hash-specific inside the active game profile. */

static volatile LONG azb_draws,azb_blend_draws,azb_logged;
static volatile LONG azb_seen[64];
static void azb_draw(const ListState *s,UINT count,UINT instances){
    if(!azb_trace_on()||!s||!s->dsv_scene||!s->pso||!s->num_rtv)return;
    AzBlendPSO e={0};
    AcquireSRWLockShared(&azb_lock);
    unsigned i=azb_slot(s->pso);
    for(unsigned n=0;n<64&&azb_tab[i].pso&&azb_tab[i].pso!=s->pso;++n)i=(i+1)&(AZB_MAX-1);
    if(azb_tab[i].pso==s->pso)e=azb_tab[i];
    ReleaseSRWLockShared(&azb_lock);
    InterlockedIncrement(&azb_draws);
    if(!e.pso||!e.blend)return;
    InterlockedIncrement(&azb_blend_draws);
    LONG slot=-1;
    for(LONG k=0;k<64;++k){
        if(azb_seen[k]==(LONG)e.ps_hash){slot=k;break;}
        if(!azb_seen[k]&&InterlockedCompareExchange(&azb_seen[k],(LONG)e.ps_hash,0)==0){slot=-2;break;}
    }
    if(slot==-2&&InterlockedIncrement(&azb_logged)<=64){
        ViewEntry vb;
        const ViewEntry *v=view_find(s->rtv[0].ptr,&vb)?&vb:NULL;
        log_msg("REACTIVE PSO ps=%08x blend src=%u dst=%u srcA=%u dstA=%u op=%u opA=%u mask=0x%x depthTest=%u depthWrite=%u rt0=%u view=%ux%u/%u vp=%.0fx%.0f verts=%u inst=%u",
            e.ps_hash,e.src,e.dst,e.srca,e.dsta,e.op,e.opa,(unsigned)e.mask,(unsigned)e.depth_enable,(unsigned)e.depth_write,(unsigned)e.rt0,
            v?(unsigned)v->width:0,v?(unsigned)v->height:0,v?(unsigned)v->format:0,
            s->num_vp?(double)s->vp[0].Width:0.0,s->num_vp?(double)s->vp[0].Height:0.0,count,instances);
    }
}
static void azb_frame(void){
    if(!azb_trace_on())return;
    static volatile LONG frames;
    LONG f=InterlockedIncrement(&frames);
    if(f%180==0)log_msg("REACTIVE FRAME frame=%ld sceneDraws=%ld blendDraws=%ld distinctBlendPSO=%ld",f,(long)InterlockedExchange(&azb_draws,0),(long)InterlockedExchange(&azb_blend_draws,0),(long)(azb_logged>64?64:azb_logged));
}

static void STDMETHODCALLTYPE hook_DrawInstanced(ID3D12GraphicsCommandList *cl, UINT vc, UINT ic, UINT sv, UINT si) {
    ListState *s = state_for(cl);
    if(!s||s->list!=cl||!s->direct_recording){
        aznur_note_work(NULL);
        mt_draw(11,cl,s,ROLE_NONE,0,vc,ic,NULL);
        /* S hazard tracking is required even when C copy-lineage is disabled. */
        sr_trace_write(cl,NULL);
        real_DrawInstanced(cl,vc,ic,sv,si);return;
    }
    ID3D12PipelineState *variant = NULL;
    int role = pso_lookup(s->pso, &variant);
    if(role!=ROLE_NONE&&cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT){
        aznur_note_work(NULL);mt_draw(11,cl,s,ROLE_NONE,0,vc,ic,NULL);real_DrawInstanced(cl,vc,ic,sv,si);return;
    }
    if(role!=ROLE_RESOLVE)mt_draw(1,cl,s,role,variant!=NULL,vc,ic,NULL);
    visible_count_work(cl,s,"DrawInstanced",NULL,NULL,vc,ic,sv,si);
    azui_draw(cl,s,vc,ic,0,sv,0,si);
    debug_trace_draw(cl,s,vc,role);
    azb_draw(s,vc,ic);
    if (role == ROLE_RESOLVE && s) {
        azb_frame();
        mt_boundary(cl,s);
        sr_trace_begin_resolve();
        BOOL scene_ok = note_scene_resources(s,cl);
        real_DrawInstanced(cl, vc, ic, sv, si);
        if (scene_ok) {
            run_dlss(cl, s);
        }
        return;
    } else if (role == ROLE_MV && s) {
        azprod_note_mv(s,variant);
        if(s->num_vp)sr_trace_native_velocity(s);
        if (s->num_vp && variant && !dlss_sr_trace_only()&&(!azsl_lean_fg||!dlss_owned_runtime_supported()||dlss_owned_sr_active())&&azn_work_requested()) record_mv_pass(cl, s, variant, vc, ic, sv, si);
        else mv_invalidate_owned();
    }
    fg_trace_draw(cl,s,vc,ic,role,0);
    if (sr_trace_draw(cl,s,vc,ic,role,sv==0 && si==0,azperf_compact_owned())) return;
    int pending=role==ROLE_NONE&&vc==3&&ic==1&&!sv&&!si?preview_before_candidate(s):0;
    if(pending){
        visible_trace_draw(cl,s,vc,ic,0,sv,0,si);
        preview_after_draw(cl,s,1,pending);return;
    }
    if(role==ROLE_NONE)preview_native_ui_draw(cl,s,vc,ic,0,sv,0,si);
    real_DrawInstanced(cl, vc, ic, sv, si);
    if(role==ROLE_NONE){
        visible_trace_draw(cl,s,vc,ic,0,sv,0,si);
        if(vc==3&&ic==1)preview_after_draw(cl,s,sv==0&&si==0,0);
    }
}

static void STDMETHODCALLTYPE hook_DrawIndexedInstanced(ID3D12GraphicsCommandList *cl, UINT index_count,
                                                        UINT instance_count, UINT start_index,
                                                        INT base_vertex, UINT start_instance) {
    ListState *s = state_for(cl);
    if(!s||s->list!=cl||!s->direct_recording){
        aznur_note_work(NULL);
        mt_draw(12,cl,s,ROLE_NONE,0,index_count,instance_count,NULL);
        /* S hazard tracking is required even when C copy-lineage is disabled. */
        sr_trace_write(cl,NULL);
        real_DrawIndexedInstanced(cl,index_count,instance_count,start_index,base_vertex,start_instance);return;
    }
    ID3D12PipelineState *variant = NULL;
    int role = pso_lookup(s->pso, &variant);
    if(role!=ROLE_NONE&&cl->lpVtbl->GetType(cl)!=D3D12_COMMAND_LIST_TYPE_DIRECT){
        aznur_note_work(NULL);mt_draw(12,cl,s,ROLE_NONE,0,index_count,instance_count,NULL);real_DrawIndexedInstanced(cl,index_count,instance_count,start_index,base_vertex,start_instance);return;
    }
    if(role!=ROLE_RESOLVE)mt_draw(2,cl,s,role,variant!=NULL,index_count,instance_count,NULL);
    visible_count_work(cl,s,"DrawIndexedInstanced",NULL,NULL,index_count,instance_count,start_index,(UINT)base_vertex);
    azui_draw(cl,s,index_count,instance_count,1,start_index,base_vertex,start_instance);
    debug_trace_draw(cl,s,index_count,role);
    azb_draw(s,index_count,instance_count);
    if (role == ROLE_RESOLVE && s) {
        azb_frame();
        mt_boundary(cl,s);
        sr_trace_begin_resolve();
        const GameProfile *profile = game_profile_active();
        BOOL scene_ok = note_scene_resources(s,cl);
        if (profile && profile->dispatch_indexed_resolve) {
            real_DrawIndexedInstanced(cl, index_count, instance_count, start_index, base_vertex, start_instance);
            if (scene_ok) {
                run_dlss(cl, s);
            }
            return;
        }
    } else if (role == ROLE_MV && s) {
        azprod_note_mv(s,variant);
        if(s->num_vp)sr_trace_native_velocity(s);
        if (s->num_vp && variant && !dlss_sr_trace_only()&&(!azsl_lean_fg||!dlss_owned_runtime_supported()||dlss_owned_sr_active())&&azn_work_requested()) record_mv_pass_indexed(cl, s, variant, index_count, instance_count, start_index, base_vertex, start_instance);
        else mv_invalidate_owned();
    }
    fg_trace_draw(cl,s,index_count,instance_count,role,1);
    if (sr_trace_draw(cl,s,index_count,instance_count,role,start_index==0 && base_vertex==0 && start_instance==0,azperf_compact_owned())) return;
    if(role==ROLE_NONE)preview_native_ui_draw(cl,s,index_count,instance_count,1,start_index,base_vertex,start_instance);
    real_DrawIndexedInstanced(cl, index_count, instance_count, start_index, base_vertex, start_instance);
    if(role==ROLE_NONE)visible_trace_draw(cl,s,index_count,instance_count,1,start_index,base_vertex,start_instance);
}

/* ---------------------------------------------------------------- device hooks */

static void hook_command_list(ID3D12GraphicsCommandList *cl) {
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, Reset), (void *)hook_Reset, (void **)&real_Reset);
    if(azft_enabled()||azpv_queue_order){
        void **slot=VT_SLOT(cl,ID3D12GraphicsCommandListVtbl,Close);
        if(!real_Close||*slot==(void *)real_Close||*slot==(void *)hook_Close)
            patch_slot(slot,(void *)hook_Close,(void **)&real_Close);
    }
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, SetPipelineState), (void *)hook_SetPipelineState, (void **)&real_SetPipelineState);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, OMSetRenderTargets), (void *)hook_OMSetRenderTargets, (void **)&real_OMSetRenderTargets);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, RSSetViewports), (void *)hook_RSSetViewports, (void **)&real_RSSetViewports);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, RSSetScissorRects), (void *)hook_RSSetScissorRects, (void **)&real_RSSetScissorRects);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, DrawInstanced), (void *)hook_DrawInstanced, (void **)&real_DrawInstanced);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, DrawIndexedInstanced), (void *)hook_DrawIndexedInstanced, (void **)&real_DrawIndexedInstanced);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, ResourceBarrier), (void *)hook_ResourceBarrier, (void **)&real_ResourceBarrier);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, SetDescriptorHeaps), (void *)hook_SetDescriptorHeaps, (void **)&real_SetDescriptorHeaps);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, SetComputeRootSignature), (void *)hook_SetComputeRootSignature, (void **)&real_SetComputeRootSignature);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, SetGraphicsRootSignature), (void *)hook_SetGraphicsRootSignature, (void **)&real_SetGraphicsRootSignature);
    patch_slot(VT_SLOT(cl, ID3D12GraphicsCommandListVtbl, SetGraphicsRootDescriptorTable), (void *)hook_SetGraphicsRootDescriptorTable, (void **)&real_SetGraphicsRootDescriptorTable);
    if(azrp_sr_enabled){
        patch_slot(VT_SLOT(cl,ID3D12GraphicsCommandListVtbl,SetComputeRootDescriptorTable),(void *)hook_SetComputeRootDescriptorTable,(void **)&real_SetComputeRootDescriptorTable);
        patch_slot(VT_SLOT(cl,ID3D12GraphicsCommandListVtbl,SetGraphicsRootConstantBufferView),(void *)hook_SetGraphicsRootConstantBufferView,(void **)&real_SetGraphicsRootConstantBufferView);
        patch_slot(VT_SLOT(cl,ID3D12GraphicsCommandListVtbl,SetGraphicsRoot32BitConstant),(void *)hook_SetGraphicsRoot32BitConstant,(void **)&real_SetGraphicsRoot32BitConstant);
        patch_slot(VT_SLOT(cl,ID3D12GraphicsCommandListVtbl,SetGraphicsRoot32BitConstants),(void *)hook_SetGraphicsRoot32BitConstants,(void **)&real_SetGraphicsRoot32BitConstants);
        patch_slot(VT_SLOT(cl,ID3D12GraphicsCommandListVtbl,ClearState),(void *)hook_ClearState,(void **)&real_ClearState);
    }
    sr_trace_hook_list(cl);
}

static HRESULT STDMETHODCALLTYPE hook_CreateCommandList(ID3D12Device *dev, UINT mask, D3D12_COMMAND_LIST_TYPE type,
                                                        ID3D12CommandAllocator *alloc, ID3D12PipelineState *pso,
                                                        REFIID riid, void **out) {
    HRESULT hr = real_CreateCommandList(dev, mask, type, alloc, pso, riid, out);
    if (SUCCEEDED(hr) && out && *out && (type == D3D12_COMMAND_LIST_TYPE_DIRECT||type==D3D12_COMMAND_LIST_TYPE_BUNDLE)) {
        ID3D12GraphicsCommandList *cl = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)*out, &IID_ID3D12GraphicsCommandList, (void **)&cl))) {
            /* Do not install a distinct bundle vtable using direct-list
               original function pointers. Clear inherited-cache state even
               when bundles share the already hooked direct-list vtable. */
            if(type==D3D12_COMMAND_LIST_TYPE_DIRECT)hook_command_list(cl);
            sr_trace_reset(cl);
            ListState *s = azlist_attach(cl);
            if (s) {
                memset((char *)s + sizeof(s->list),0,sizeof(*s)-sizeof(s->list));
                s->pso = pso;s->trace_bindings_known=1;s->direct_recording=type==D3D12_COMMAND_LIST_TYPE_DIRECT;
                if(s->direct_recording)s->ui_pass_known=ui_pass_coverage(cl);
                if(mt_enabled()){s->mt_epoch=(unsigned long long)InterlockedIncrement64(&mt_epoch_serial);s->mt_origin=1;s->mt_bind_kind=1;s->mt_bind_seq=1;s->mt_bind_qpc=azvis_qpc();mt_lifecycle(8,cl,s,pso,s->mt_epoch);}
            }
            ID3D12GraphicsCommandList_Release(cl);
        }
    }
    return hr;
}

static HRESULT WINAPI hook_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL fl, REFIID riid, void **out) {
    InitOnceExecuteOnce(&owned_bootstrap_once,owned_bootstrap,NULL,NULL);
    InitOnceExecuteOnce(&azft_once,azft_init_once,NULL,NULL);
    HRESULT hr = real_D3D12CreateDevice(adapter, fl, riid, out);
    if (SUCCEEDED(hr) && out && *out && InterlockedCompareExchange(&g_device_hooked, 1, 0) == 0) {
        ID3D12Device *dev = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)*out, &IID_ID3D12Device, (void **)&dev))) {
            g_device = dev; /* keep the reference for the process lifetime */
            patch_slot(VT_SLOT(dev, ID3D12DeviceVtbl, CreateGraphicsPipelineState), (void *)hook_CreateGraphicsPipelineState, (void **)&real_CreateGraphicsPipelineState);
            patch_slot(VT_SLOT(dev, ID3D12DeviceVtbl, CreateCommandList), (void *)hook_CreateCommandList, (void **)&real_CreateCommandList);
            patch_slot(VT_SLOT(dev, ID3D12DeviceVtbl, CreateRenderTargetView), (void *)hook_CreateRenderTargetView, (void **)&real_CreateRenderTargetView);
            patch_slot(VT_SLOT(dev, ID3D12DeviceVtbl, CreateDepthStencilView), (void *)hook_CreateDepthStencilView, (void **)&real_CreateDepthStencilView);
            ID3D12Device1 *dev1 = NULL;
            if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)dev, &IID_ID3D12Device1, (void **)&dev1))) {
                patch_slot(VT_SLOT(dev1, ID3D12Device1Vtbl, CreatePipelineLibrary), (void *)hook_CreatePipelineLibrary, (void **)&real_CreatePipelineLibrary);
                ID3D12Device1_Release(dev1);
            }
            dlss_init(dev);
            azlod_hook(dev);
            fg_trace_init();
            debug_trace_init();
            wchar_t copt[2];
            azc_scene_enabled=GetEnvironmentVariableW(L"FH2_SCENE_COPY_LINEAGE",copt,2)==1&&copt[0]==L'1';
            azc_motion_gate=GetEnvironmentVariableW(L"FH2_MOTION_RECORDING_GATE",copt,2)==1&&copt[0]==L'1';
            azc_dsv_enabled=azc_motion_gate||mt_enabled();
            if(azc_scene_enabled||azc_motion_gate)log_msg("SR INPUT_CONTRACT sceneCopy=%d motionRecording=%d experimental=1",azc_scene_enabled,azc_motion_gate);
            sr_trace_hook_device(dev);
            debug_trace_device_hook(dev);
            log_msg("D3D12 device hooked");
        } else {
            InterlockedExchange(&g_device_hooked, 0);
        }
    }
    return hr;
}

/* ---------------------------------------------------------------- hotkey */

/* The normal owned launcher deliberately uses preview + AutoTest.
   Only that explicit non-jittered live session gets these controls;
   legacy F11 and bounded diagnostic F8 keep their original behavior. */
#include "mod_controls.inl"

/* ---------------------------------------------------------------- swap chain */
#include "present_trace.inl"

static HRESULT STDMETHODCALLTYPE hook_CreateSwapChainForHwnd(IDXGIFactory2 *f, IUnknown *device, HWND hwnd,
                                                             const DXGI_SWAP_CHAIN_DESC1 *desc,
                                                             const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fs,
                                                             IDXGIOutput *out, IDXGISwapChain1 **sc) {
    if(azsl_in_factory)return real_CreateSwapChainForHwnd(f,device,hwnd,desc,fs,out,sc);
    uint64_t attempt=visible_create_begin(hwnd,device,desc,fs);
    if(desc&&azlat_requested())log_msg("DXGI PACING_REQUEST attempt=%llu hwnd=%p flags=%u appWaitableFlag=%d buffers=%u size=%ux%u windowed=%d qpc=%lld",
        (unsigned long long)attempt,(void *)hwnd,desc->Flags,(desc->Flags&DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)!=0,
        desc->BufferCount,desc->Width,desc->Height,!fs||fs->Windowed,azvis_qpc());
    HRESULT hr;
    AzftEntry *create_call=azft_begin(AZFT_SWAPCHAIN_CREATE,device,NULL,NULL,0,0,0,attempt);
    if(!azsl_chain_probe(f,device,hwnd,desc,fs,out,sc,&hr))hr=real_CreateSwapChainForHwnd(f,device,hwnd,desc,fs,out,sc);
    azft_end(create_call,hr);
    if(attempt)log_msg("VISIBLE SWAPCHAIN_RESULT attempt=%llu hwnd=%p hr=%08lx chain=%p qpc=%lld",
        (unsigned long long)attempt,(void *)hwnd,(unsigned long)hr,SUCCEEDED(hr)&&sc?(void *)*sc:NULL,azvis_qpc());
    if (SUCCEEDED(hr) && sc && *sc) {
        ensure_hotkey_thread();
        log_msg("swap chain %ux%u format %d hooked", desc->Width, desc->Height, (int)desc->Format);
        dlss_sr_note_swapchain(desc->Width, desc->Height);
        AzfgChain snapshot;
        fg_trace_swapchain(*sc,device,&snapshot);
        if(attempt)visible_note_chain(attempt,(uintptr_t)hwnd,(uintptr_t)*sc,&snapshot);
        int native_candidate=azp_native_sr()&&desc&&aznp_candidate_for(desc->Width,desc->Height,desc->BufferCount,(unsigned)desc->Format,(unsigned)desc->SwapEffect,!fs||fs->Windowed,
            azrp_profile.rw?azrp_profile.rw:2592u,azrp_profile.rh?azrp_profile.rh:1080u,
            azrp_profile.ow?azrp_profile.ow:3840u,azrp_profile.oh?azrp_profile.oh:1600u);
        azdx_install(*sc,native_candidate);
        if(*sc==azsl_managed_chain&&azsl_native_chain){IDXGISwapChain1 *physical=NULL;
            if(azsl_native_chain(*sc,&physical)&&physical){
                if(azp_sr_only||azlat_requested())azp_physical_chain=physical;
                azdx_install(physical,0);IDXGISwapChain1_Release(physical);
            }else if(azp_sr_only)dlss_sr_play_disable("physical_chain_hooks_unavailable");}
    }
    return hr;
}

static void hook_factory(void *factory) {
    IDXGIFactory2 *f2 = NULL;
    if (factory && SUCCEEDED(IUnknown_QueryInterface((IUnknown *)factory, &IID_IDXGIFactory2, (void **)&f2))) {
        patch_slot(VT_SLOT(f2, IDXGIFactory2Vtbl, CreateSwapChainForHwnd), (void *)hook_CreateSwapChainForHwnd, (void **)&real_CreateSwapChainForHwnd);
        IDXGIFactory2_Release(f2);
    }
}

#define RESOLVE(var, name)                                                                   \
    if (!var) {                                                                              \
        HMODULE m = proxy_system_dxgi();                                                     \
        *(FARPROC *)&var = m ? GetProcAddress(m, name) : NULL;                               \
    }

HRESULT WINAPI CreateDXGIFactory(REFIID riid, void **out) {
    RESOLVE(real_CreateDXGIFactory, "CreateDXGIFactory");
    HRESULT hr = real_CreateDXGIFactory ? real_CreateDXGIFactory(riid, out) : E_FAIL;
    if (SUCCEEDED(hr)) {
        hook_factory(*out);
    }
    return hr;
}

HRESULT WINAPI CreateDXGIFactory1(REFIID riid, void **out) {
    RESOLVE(real_CreateDXGIFactory1, "CreateDXGIFactory1");
    HRESULT hr = real_CreateDXGIFactory1 ? real_CreateDXGIFactory1(riid, out) : E_FAIL;
    if (SUCCEEDED(hr)) {
        hook_factory(*out);
    }
    return hr;
}

HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID riid, void **out) {
    RESOLVE(real_CreateDXGIFactory2, "CreateDXGIFactory2");
    HRESULT hr = real_CreateDXGIFactory2 ? real_CreateDXGIFactory2(flags, riid, out) : E_FAIL;
    if (SUCCEEDED(hr)) {
        hook_factory(*out);
    }
    return hr;
}

/* ---------------------------------------------------------------- import patch */

static int patch_exe_import(void) {
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) {
        return 0;
    }
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; ++d) {
        if (lstrcmpiA((const char *)(base + d->Name), "d3d12.dll")) {
            continue;
        }
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            int match;
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {
                match = IMAGE_ORDINAL(names->u1.Ordinal) == 101;
            } else {
                IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
                match = !strcmp((const char *)ibn->Name, "D3D12CreateDevice");
            }
            if (match) {
                patch_slot((void **)&iat->u1.Function, (void *)hook_D3D12CreateDevice, (void **)&real_D3D12CreateDevice);
                return 1;
            }
        }
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&log_lock);
        wchar_t path[MAX_PATH];
        static const wchar_t log_name[] = L"azimuth_dlaa.log";
        DWORD n = GetModuleFileNameW(inst, path, MAX_PATH);
        if (n && n < MAX_PATH) {
            while (n && path[n - 1] != L'\\') {
                --n;
            }
            if (n + (DWORD)(sizeof(log_name) / sizeof(log_name[0])) <= MAX_PATH) {
                memcpy(path + n, log_name, sizeof(log_name));
                log_file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            }
        }
        log_msg("Azimuth-DLAA unified build. Supported profiles: FH2, FH3. F11: DLAA on/off");
        log_msg(patch_exe_import() ? "D3D12CreateDevice import patched" : "D3D12CreateDevice import NOT found");
    }
    return TRUE;
}
