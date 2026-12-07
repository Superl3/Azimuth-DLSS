/* Explicit FH2 Streamline managed-chain opt-in. The SDK stays in an
   independently compiled MSVC sidecar; the normal ReShade proxy is untouched.
   Borrowed chain identity only; no permanent swapchain/backbuffer refs. */
#include "native_sr_policy.h"
#include "owned_resolution_policy.h"
static AzPresentationMode azp_mode=AZP_LEGACY;
static int azp_hdr,azn_output_trace_requested,azp_sr_only;
static int azp_fg800; /* permission only; strict dynamic geometry stays on */
static volatile LONG azp_fg800_blocked;
static void (__cdecl *azsl_block_800)(void);

static AzOwnedResolution azp_resolution;
static int azp_uses_azimuth_height;
static volatile LONG64 azp_chain_input;
static int azp_native_sr(void){return azp_mode==AZP_NATIVE_SR;}
/* Native output proof is independent of SR request/epoch. Values only; no
   retained COM references. Never call COM or acquire azt_lock under azn_lock. */
static SRWLOCK azn_lock=SRWLOCK_INIT;
static AzNativeOutput azn_output;
static volatile LONG azn_ready,azn_probe_pending;
static volatile LONG64 azn_last_direct_resolve;
static int azn_output_ready(void){return !azp_native_sr()||InterlockedCompareExchange(&azn_ready,0,0)!=0;}
static void azn_publish_locked(void){
    if(!azn_output.ready||azn_output.blocked)InterlockedExchange64(&azn_last_direct_resolve,0);
    InterlockedExchange(&azn_ready,azn_output.ready&&!azn_output.blocked);
    InterlockedExchange(&azn_probe_pending,aznp_probe_needed(&azn_output));
}
static int azn_target_ok(uintptr_t target,uint64_t lifetime){
    if(!azp_native_sr())return 1;
    if(!azn_output_ready())return 0;
    AcquireSRWLockShared(&azn_lock);
    int ok=aznp_target(&azn_output,target,lifetime);
    ReleaseSRWLockShared(&azn_lock);return ok;
}
/* Called at the exact native Final observation, including when NGX was
   skipped. This is a work-admission hint only, never a routing proof. */
static int azn_note_direct(uintptr_t target,uint64_t lifetime,uint64_t resolve){
    if(!azn_output_ready())return 0;
    AcquireSRWLockExclusive(&azn_lock);
    int ok=aznp_target(&azn_output,target,lifetime);
    if(ok&&resolve>(uint64_t)InterlockedCompareExchange64(&azn_last_direct_resolve,0,0))
        InterlockedExchange64(&azn_last_direct_resolve,(LONG64)resolve);
    ReleaseSRWLockExclusive(&azn_lock);return ok;
}
typedef HRESULT (__cdecl *AzslCreate)(IDXGIFactory2 *,IUnknown *,HWND,const DXGI_SWAP_CHAIN_DESC1 *,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *,IDXGIOutput *,IDXGISwapChain1 **);
static _Thread_local int azsl_in_factory;
static volatile LONG azsl_selected,azsl_profile_ready;
static IDXGISwapChain1 *azsl_managed_chain;
void hooks_block_800_fg(void){
    if(azp_fg800){
        if(!InterlockedExchange(&azp_fg800_blocked,1))
            log_msg("FG 800_PROFILE_BLOCKED restartRequired=1");
        if(azsl_managed_chain&&azsl_block_800)azsl_block_800(); /* atomic mailbox, never SDK/COM */
    }
}
static IDXGISwapChain1 *azp_physical_chain; /* borrowed identity only */
static int azp_dynamic_chain(const void *chain){
    return azp_sr_only&&chain&&(chain==(const void *)azsl_managed_chain||chain==(const void *)azp_physical_chain);
}
static int azsl_d61_final_write,azsl_d61_trace,azsl_owned_play_compact,azsl_transition_trace;
static int (__cdecl *azsl_ready)(void);
static int (__cdecl *azsl_resolution_ready)(void);
static void (__cdecl *azsl_set_gameplay_ready)(void);
static void (__cdecl *azsl_request_runtime)(unsigned);
static void (__cdecl *azsl_request_status)(void);
static int (__cdecl *azsl_blur_fg_requested)(void); /* optional, lock-free */
static volatile LONG azsl_gameplay_ready;
static void (__cdecl *azsl_register_queue)(ID3D12CommandQueue *);
static int (__cdecl *azsl_native_chain)(IDXGISwapChain1 *,IDXGISwapChain1 **);
static void (__cdecl *azsl_change)(IDXGISwapChain1 *,int,unsigned,HRESULT);
static uint64_t (__cdecl *azsl_camera_begin)(ID3D12Device *,ID3D12GraphicsCommandList *,uint64_t,uint64_t,uint64_t,D3D12_CPU_DESCRIPTOR_HANDLE *);
static void (__cdecl *azsl_camera_end)(ID3D12GraphicsCommandList *,uint64_t);
static void (__cdecl *azsl_core)(ID3D12GraphicsCommandList *,ID3D12Resource *,ID3D12Resource *,unsigned,uint64_t,uint64_t,uint64_t,int,int,int);
static void (__cdecl *azsl_core_j)(ID3D12GraphicsCommandList *,ID3D12Resource *,ID3D12Resource *,unsigned,uint64_t,uint64_t,uint64_t,int,int,int,float,float); /* optional */
static int (__cdecl *azsl_wants_final)(uint64_t);
static void (__cdecl *azsl_final)(ID3D12GraphicsCommandList *,ID3D12Resource *,ID3D12Resource *,uint64_t,uint64_t);
static void (__cdecl *azsl_final_with_blur)(ID3D12GraphicsCommandList *,ID3D12Resource *,ID3D12Resource *,uint64_t,uint64_t,unsigned);
static void azsl_final_record(ID3D12GraphicsCommandList *cl,ID3D12Resource *target,ID3D12Resource *hudless,uint64_t resolve,uint64_t recording,unsigned blur){
    AzftEntry *call=azft_begin(AZFT_SDK_FINAL,target,cl,NULL,blur,recording,resolve,(uintptr_t)hudless);
    if(azsl_final_with_blur)azsl_final_with_blur(cl,target,hudless,resolve,recording,blur);
    else if(blur==1000&&azsl_final)azsl_final(cl,target,hudless,resolve,recording);
    azft_end(call,S_OK);
}
static void (__cdecl *azsl_observe_final)(ID3D12GraphicsCommandList *,ID3D12Resource *,uint64_t,uint64_t,int,unsigned);
static int (__cdecl *azsl_before)(IDXGISwapChain1 *,UINT,uint64_t);
static void (__cdecl *azsl_after)(HRESULT);
static void (__cdecl *azsl_owned_physical)(IDXGISwapChain1 *,UINT,uint64_t,uint64_t);
static int azsl_d61_env(const wchar_t *name){
    wchar_t value[2];return GetEnvironmentVariableW(name,value,2)==1&&value[0]==L'1';
}
static int azsl_d61_active_trace(void){
    if(!azsl_d61_trace)return 0;
    wchar_t path[1024];DWORD n=GetEnvironmentVariableW(L"FH2_STREAMLINE_ACTIVE_FILE",path,ARRAYSIZE(path));
    return n&&n<ARRAYSIZE(path)&&GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES;
}
static int azsl_requested(void){
    if(!azp_managed_allowed(azp_mode))return 0;
    wchar_t path[1024];DWORD n=GetEnvironmentVariableW(L"FH2_STREAMLINE_CHAIN_PROBE",path,ARRAYSIZE(path));
    return n&&n<ARRAYSIZE(path);
}
static int azsl_lean_fg;
static int azsl_fg_work_requested(void){
    if(azp_fg800)return azres_fg800_capture(1,InterlockedCompareExchange(&azp_fg800_blocked,0,0)!=0,
        azsl_resolution_ready&&azsl_resolution_ready(),azsl_blur_fg_requested&&azsl_blur_fg_requested()==1&&dlss_owned_sr_active());
    return !azp_sr_only&&azp_managed_allowed(azp_mode)&&(!azsl_lean_fg||!azsl_blur_fg_requested||azsl_blur_fg_requested()!=0);
}
static int azsl_live_available(void){return azp_managed_allowed(azp_mode)&&azsl_managed_chain&&InterlockedCompareExchange(&azsl_profile_ready,0,0);}
static int azsl_fg_requested_for_blur(void){
    if(azp_fg800)return !InterlockedCompareExchange(&azp_fg800_blocked,0,0)&&azsl_managed_chain&&azsl_blur_fg_requested?azsl_blur_fg_requested():0;
    return (azp_native_sr()||azp_sr_only)?0:azsl_managed_chain&&azsl_blur_fg_requested?azsl_blur_fg_requested():-1;
}
static void azsl_update_ready(void){InterlockedExchange(&azsl_profile_ready,azsl_ready&&azsl_ready());}
static int azsl_sr_geometry_ready(void){
    return !azp_sr_only||(azsl_resolution_ready&&azsl_resolution_ready());
}
int hooks_sr_managed_profile(unsigned w,unsigned h){
    if(!azp_sr_only)return 1;
    uint64_t packed=(uint64_t)InterlockedCompareExchange64(&azp_chain_input,0,0);
    AzSRSize request={(unsigned)(packed>>32),(unsigned)packed};
    return azsl_sr_geometry_ready()&&azres_frame_matches(azp_resolution,request,(AzSRSize){w,h});
}
static void azsl_note_gameplay_ready(void){
    InterlockedExchange(&azsl_gameplay_ready,1);
    if(azp_native_sr())log_msg("SR NATIVE_GAMEPLAY_READY");
    else if(azsl_set_gameplay_ready)azsl_set_gameplay_ready();
}
static int azsl_chain_probe(IDXGIFactory2 *factory,IUnknown *queue,HWND hwnd,const DXGI_SWAP_CHAIN_DESC1 *desc,
                           const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,IDXGIOutput *output,IDXGISwapChain1 **chain,HRESULT *result){
    if(!azp_managed_allowed(azp_mode))return 0;
    AzresChainGate gate=azres_chain_gate(desc&&queue&&hwnd&&chain,
        desc&&(azp_mode==AZP_MANAGED_FG?azres_chain_input(azp_resolution,(AzSRSize){desc->Width,desc->Height}):
            desc->Width==2592&&desc->Height==1080),
        desc?desc->BufferCount:0,desc&&desc->Format==DXGI_FORMAT_R10G10B10A2_UNORM,
        desc&&desc->SwapEffect==DXGI_SWAP_EFFECT_FLIP_DISCARD,desc?desc->SampleDesc.Count:0,
        desc?desc->SampleDesc.Quality:0,!fullscreen||fullscreen->Windowed);
    if(gate!=AZRES_CHAIN_OK){
        static volatile LONG rejects;
        if(InterlockedIncrement(&rejects)<=12){
            log_msg("SR CHAIN_REQUEST_REJECT reason=%s actual=%ux%u expected=%ux%u output=%ux%u buffers=%u format=%u flags=%u windowed=%d nativeFallback=1",
                azres_chain_reason(gate),desc?desc->Width:0,desc?desc->Height:0,azp_resolution.render.w,azp_resolution.render.h,
                azp_resolution.output.w,azp_resolution.output.h,desc?desc->BufferCount:0,desc?(unsigned)desc->Format:0,desc?desc->Flags:0,
                !fullscreen||fullscreen->Windowed);
            if(azp_uses_azimuth_height&&gate==AZRES_CHAIN_GEOMETRY){
                void *frames[20];
                USHORT count=CaptureStackBackTrace(0,ARRAYSIZE(frames),frames,NULL);
                log_msg("SR AZIMUTH_HEIGHT_STACK requested=%ux%u observed=%ux%u frames=%u",
                    azp_resolution.render.w,azp_resolution.render.h,desc->Width,desc->Height,(unsigned)count);
                for(USHORT i=0;i<count;++i){
                    MEMORY_BASIC_INFORMATION info;
                    if(!VirtualQuery(frames[i],&info,sizeof(info))||!info.AllocationBase)continue;
                    wchar_t path[MAX_PATH];
                    DWORD n=GetModuleFileNameW((HMODULE)info.AllocationBase,path,ARRAYSIZE(path));
                    const wchar_t *module=L"<unregistered>";
                    if(n>0&&n<ARRAYSIZE(path)){
                        const wchar_t *separator=wcsrchr(path,L'\\');
                        module=separator?separator+1:path;
                    }
                    log_msg("SR AZIMUTH_HEIGHT_CALLER stackIndex=%u module=%ls mapping=0x%lx returnRva=0x%llx",
                        (unsigned)i,module,(unsigned long)info.Type,
                        (unsigned long long)((uintptr_t)frames[i]-(uintptr_t)info.AllocationBase));
                }
            }
        }
        return 0;
    }
    wchar_t path[1024];DWORD n=GetEnvironmentVariableW(L"FH2_STREAMLINE_CHAIN_PROBE",path,ARRAYSIZE(path));
    if(!n||n>=ARRAYSIZE(path)||InterlockedCompareExchange(&azsl_selected,1,0)!=0)return 0;
    HMODULE m=LoadLibraryExW(path,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    AzslCreate create=m?(AzslCreate)(void *)GetProcAddress(m,"azslCreateManagedHdrChain"):NULL;
    if(!create){log_msg("STREAMLINE CHAIN_PREPARE sidecar_not_loaded win32=%lu",(unsigned long)GetLastError());return 0;}
#define AZSL_LOAD(name,exp) *(FARPROC *)&name=GetProcAddress(m,exp)
    AZSL_LOAD(azsl_resolution_ready,"azslResolutionReady");
    AZSL_LOAD(azsl_block_800,"azslBlock800pFG");
    AZSL_LOAD(azsl_ready,"azslReady");AZSL_LOAD(azsl_register_queue,"azslRegisterQueue");AZSL_LOAD(azsl_native_chain,"azslNativeChain");AZSL_LOAD(azsl_change,"azslChainChange");
    AZSL_LOAD(azsl_camera_begin,"azslCameraBegin");AZSL_LOAD(azsl_camera_end,"azslCameraEnd");
    AZSL_LOAD(azsl_core,"azslCore");AZSL_LOAD(azsl_core_j,"azslCoreJ");AZSL_LOAD(azsl_wants_final,"azslWantsFinal");AZSL_LOAD(azsl_final,"azslFinal");
    AZSL_LOAD(azsl_before,"azslBeforePresent");AZSL_LOAD(azsl_after,"azslAfterPresent");AZSL_LOAD(azsl_observe_final,"azslObserveFinal");
    AZSL_LOAD(azsl_owned_physical,"azslObserveOwnedPhysical");
    AZSL_LOAD(azsl_set_gameplay_ready,"azslSetGameplayReady");
    AZSL_LOAD(azsl_request_runtime,"azslRequestRuntime");
    AZSL_LOAD(azsl_request_status,"azslRequestStatus");
    AZSL_LOAD(azsl_blur_fg_requested,"azslBlurFGRequested");
    AZSL_LOAD(azsl_final_with_blur,"azslFinalWithBlur");
    if(azft_enabled()){
        void (__cdecl *set_trace)(AzftBegin,AzftEnd)=NULL;
        AZSL_LOAD(set_trace,"azslSetBoundaryTrace");
        if(set_trace)set_trace(azft_bridge_begin,azft_bridge_end);
        else log_msg("FREEZE NATIVE_TRACE_UNAVAILABLE reason=sidecar_export");
    }
    azsl_lean_fg=azsl_d61_env(L"FH2_LEAN_FG");
#undef AZSL_LOAD
    if(azsl_d61_env(L"FH2_OWNED_NATIVE_READY")&&!azsl_set_gameplay_ready){
        log_msg("STREAMLINE CHAIN_PREPARE missing_native_gameplay_export");return 0;
    }
    if((azp_fg800&&(!azsl_block_800||!azsl_blur_fg_requested||!azsl_request_runtime))||(azp_sr_only&&!azsl_resolution_ready)||!azsl_ready||!azsl_register_queue||!azsl_native_chain||!azsl_change||!azsl_camera_begin||!azsl_camera_end||
       !azsl_core||!azsl_wants_final||!azsl_final||!azsl_before||!azsl_after||!azsl_observe_final){log_msg("STREAMLINE CHAIN_PREPARE missing_exports");return 0;}
    azsl_d61_final_write=azsl_d61_env(L"FH2_D61_FINAL_WRITE");
    azsl_transition_trace=azsl_d61_env(L"FH2_TRANSITION_TRACE");
    azsl_owned_play_compact=azsl_d61_env(L"FH2_OWNED_PLAY")&&!azsl_d61_env(L"FH2_OWNED_PLAY_TRACE");
    azsl_d61_trace=azsl_d61_env(L"FH2_D61_PRESENT_TRACE")&&!azsl_owned_play_compact;
    log_msg("STREAMLINE D61_CONFIG finalWrite=%d trace=%d",azsl_d61_final_write,azsl_d61_trace);
    *chain=NULL;azsl_in_factory=1;
    *result=create(factory,queue,hwnd,desc,fullscreen,output,chain);
    azsl_in_factory=0;
    log_msg("STREAMLINE CHAIN_PREPARE chain=%p queue=%p hr=%08lx",(void *)*chain,(void *)queue,(unsigned long)*result);
    if(SUCCEEDED(*result)&&*chain){
        azsl_managed_chain=*chain;
        if(azp_fg800&&InterlockedCompareExchange(&azp_fg800_blocked,0,0))azsl_block_800();
        InterlockedExchange64(&azp_chain_input,(LONG64)(((uint64_t)desc->Width<<32)|desc->Height));
        azsl_update_ready();
        if(azsl_set_gameplay_ready&&InterlockedCompareExchange(&azsl_gameplay_ready,0,0))azsl_set_gameplay_ready();
        return 1;
    }
    if(*chain){IDXGISwapChain1_Release(*chain);*chain=NULL;}return 0;
}
