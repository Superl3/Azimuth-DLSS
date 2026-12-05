/* Optional, passive observation on a LIVE swapchain call. Independent
   from the value-only Visible lineage observer. No swapchain, queue,
   or backbuffer references survive a hook invocation. No present takeover,
   no sync-interval change, no FG. Vtable originals are keyed by slot. */
#define AZDX_SLOTS 64u
static SRWLOCK azdx_lock=SRWLOCK_INIT;
static struct {void **slot;void *original;} azdx_slots[AZDX_SLOTS];
static unsigned azdx_count;
static volatile LONG64 azdx_call_serial;
static _Thread_local unsigned long long azdx_parent_call;
static void *azdx_original(void **slot){
    void *original=NULL;
    AcquireSRWLockShared(&azdx_lock);
    for(unsigned i=0;i<azdx_count;++i)if(azdx_slots[i].slot==slot){original=azdx_slots[i].original;break;}
    ReleaseSRWLockShared(&azdx_lock);
    return original;
}
static int azdx_patch(void **slot,void *hook){
    int result=0;DWORD protection=0,ignored=0;
    AcquireSRWLockExclusive(&azdx_lock);
    for(unsigned i=0;i<azdx_count;++i)if(azdx_slots[i].slot==slot){
        result=*slot==hook;goto done;
    }
    if(azdx_count>=AZDX_SLOTS||!*slot||*slot==hook)goto done;
    if(!VirtualProtect(slot,sizeof(void *),PAGE_EXECUTE_READWRITE,&protection))goto done;
    azdx_slots[azdx_count].slot=slot;azdx_slots[azdx_count++].original=*slot;
    InterlockedExchangePointer((PVOID volatile *)slot,hook);
    VirtualProtect(slot,sizeof(void *),protection,&ignored);
    result=1;
done:
    ReleaseSRWLockExclusive(&azdx_lock);
    return result;
}
typedef struct {
    uintptr_t resource,hwnd;
    uint64_t lifetime;
    unsigned index,w,h,format,desc_w,desc_h,desc_format,buffer_count;
    int buffer_ok;
} AzdxObservation;
/* Called only while the app owns a live interface and before calling
   the real Present. Release GetBuffer and QI refs BEFORE original Present,
   including on failure. Never use a creation snapshot as a live pointer. */
static AzdxObservation azdx_observe(IDXGISwapChain1 *sc){
    AzdxObservation v={0};v.index=UINT_MAX;
    IDXGISwapChain3 *s3=NULL;
    if(FAILED(IUnknown_QueryInterface((IUnknown *)sc,&IID_IDXGISwapChain3,(void **)&s3))||!s3)return v;
    DXGI_SWAP_CHAIN_DESC1 d={0};HWND hwnd=NULL;
    if(SUCCEEDED(s3->lpVtbl->GetDesc1(s3,&d))){
        v.desc_w=d.Width;v.desc_h=d.Height;v.desc_format=(unsigned)d.Format;v.buffer_count=d.BufferCount;
    }
    if(SUCCEEDED(s3->lpVtbl->GetHwnd(s3,&hwnd)))v.hwnd=(uintptr_t)hwnd;
    v.index=s3->lpVtbl->GetCurrentBackBufferIndex(s3);
    ID3D12Resource *r=NULL;
    if(v.index<v.buffer_count&&SUCCEEDED(s3->lpVtbl->GetBuffer(s3,v.index,&IID_ID3D12Resource,(void **)&r))&&r){
        D3D12_RESOURCE_DESC rd;r->lpVtbl->GetDesc(r,&rd);
        v.resource=(uintptr_t)r;v.w=(unsigned)rd.Width;v.h=rd.Height;v.format=(unsigned)rd.Format;v.buffer_ok=1;
        if(azno_live()){
            AcquireSRWLockExclusive(&azt_lock);
            v.lifetime=azno_resource(r).lifetime;
            ReleaseSRWLockExclusive(&azt_lock);
        }
        ID3D12Resource_Release(r);
    }
    s3->lpVtbl->Release(s3);
    return v;
}
static unsigned long long azdx_begin(IDXGISwapChain1 *sc,const char *method,UINT sync,UINT flags){
    if(!azvis_observing()&&!azsl_managed_chain)return 0;
    unsigned long long id=(unsigned long long)InterlockedIncrement64(&azdx_call_serial);
    // Keep call/parent identities and callbacks; omit redundant tracing QI/GetBuffer in compact mode.
    if(azsl_owned_play_compact&&azsl_managed_chain)return id;
    AzdxObservation v=azdx_observe(sc);
    azno_present((uintptr_t)sc,id,(AzNativeBuffer){v.resource,v.lifetime},v.index,flags);
    log_msg("DXGI PRESENT_BEGIN call=%llu method=%s chain=%p hwnd=%p tid=%lu sync=%u flags=%u test=%d index=%u buffer=%p bufferOK=%d size=%ux%u fmt=%u descSize=%ux%u descFmt=%u buffers=%u qpc=%lld noRetainedRefs=1 parentCall=%llu",
        id,method,(void *)sc,(void *)v.hwnd,(unsigned long)GetCurrentThreadId(),sync,flags,(flags&DXGI_PRESENT_TEST)!=0,v.index,(void *)v.resource,v.buffer_ok,v.w,v.h,v.format,v.desc_w,v.desc_h,v.desc_format,v.buffer_count,azvis_qpc(),azdx_parent_call);
    return id;
}
static void azdx_end(unsigned long long id,HRESULT hr){
    if(id&&(!azsl_owned_play_compact||hr!=S_OK||(azp_native_sr()&&(azsl_transition_trace||azn_output_trace_requested))))log_msg("DXGI PRESENT_END call=%llu hr=%08lx tid=%lu qpc=%lld",id,(unsigned long)hr,(unsigned long)GetCurrentThreadId(),azvis_qpc());
}
static void azdx_d61_phase(unsigned long long id,const char *phase,HRESULT hr){
    log_msg("DXGI D61_PRESENT_PHASE call=%llu phase=%s hr=%08lx tid=%lu qpc=%lld",id,phase,(unsigned long)hr,(unsigned long)GetCurrentThreadId(),azvis_qpc());
}
#include "native_sr_dxgi.inl"
static HRESULT STDMETHODCALLTYPE azdx_present(IDXGISwapChain1 *sc,UINT sync,UINT flags){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain1 *,UINT,UINT);
    AzftEntry *outer=azft_begin(AZFT_PRESENT_HOOK,sc,NULL,NULL,flags,0,0,azdx_parent_call);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain1Vtbl,Present));
    if(!original){azft_end(outer,E_UNEXPECTED);return E_UNEXPECTED;}
    if(azp_native_sr()){
        uint64_t generation=azn_present_begin(sc,flags);
        unsigned long long id=(azsl_transition_trace||azno_live())?azdx_begin(sc,"Present",sync,flags):0;
        AzftEntry *forward=azft_begin(AZFT_PRESENT,sc,NULL,NULL,flags,0,0,id);
        HRESULT hr=original(sc,sync,flags);azft_end(forward,hr);
        azn_present_end(sc,generation,hr);
        azdx_end(id,hr);azft_end(outer,hr);return hr;
    }
    unsigned long long id=azdx_begin(sc,"Present",sync,flags);
    unsigned long long parent=azdx_parent_call;if(id)azdx_parent_call=id;
    int diagnostic=id&&sc==azsl_managed_chain&&azsl_d61_active_trace();
    if(diagnostic)azdx_d61_phase(id,"before_enter",E_PENDING);
    int tagged=0;
    if(azsl_before&&sc==azsl_managed_chain){
        AzftEntry *sdk=azft_begin(AZFT_SDK_BEFORE,sc,NULL,NULL,flags,0,0,id);
        tagged=azsl_before(sc,flags,id);azft_end(sdk,tagged?S_OK:S_FALSE);
    }
    if(azsl_owned_physical&&parent&&sc!=azsl_managed_chain)azsl_owned_physical(sc,flags,parent,id);
    if(diagnostic)azdx_d61_phase(id,"forward_enter",E_PENDING);
    int transition=id&&azsl_transition_trace&&sc==azsl_managed_chain;
    long long forward_begin=transition?azvis_qpc():0;
    AzftEntry *forward=azft_begin(AZFT_PRESENT,sc,NULL,NULL,flags,0,0,id);
    HRESULT hr=original(sc,sync,flags);azft_end(forward,hr);
    long long forward_end=transition?azvis_qpc():0;
    if(diagnostic)azdx_d61_phase(id,"forward_return",hr);
    if(tagged&&azsl_after){
        if(diagnostic)azdx_d61_phase(id,"after_enter",hr);
        AzftEntry *sdk=azft_begin(AZFT_SDK_AFTER,sc,NULL,NULL,(uint32_t)hr,0,0,id);
        azsl_after(hr);azft_end(sdk,S_OK);
        if(diagnostic)azdx_d61_phase(id,"after_return",hr);
    }
    /* Captured around the forwarded call only. Emit after SDK processing
       so logging cannot move the timestamp or delay its PresentEnd marker. */
    if(transition)log_msg("DXGI PRESENT_FORWARD call=%llu parentCall=%llu chain=%p method=Present pid=%lu flags=%u hr=%08lx qpcBegin=%lld qpcEnd=%lld",
        id,parent,(void *)sc,(unsigned long)GetCurrentProcessId(),flags,(unsigned long)hr,forward_begin,forward_end);
    azdx_end(id,hr);azdx_parent_call=parent;azft_end(outer,hr);return hr;
}
static HRESULT STDMETHODCALLTYPE azdx_present1(IDXGISwapChain1 *sc,UINT sync,UINT flags,const DXGI_PRESENT_PARAMETERS *params){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain1 *,UINT,UINT,const DXGI_PRESENT_PARAMETERS *);
    AzftEntry *outer=azft_begin(AZFT_PRESENT1_HOOK,sc,NULL,NULL,flags,0,0,azdx_parent_call);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain1Vtbl,Present1));
    if(!original){azft_end(outer,E_UNEXPECTED);return E_UNEXPECTED;}
    if(azp_native_sr()){
        uint64_t generation=azn_present_begin(sc,flags);
        unsigned long long id=(azsl_transition_trace||azno_live())?azdx_begin(sc,"Present1",sync,flags):0;
        AzftEntry *forward=azft_begin(AZFT_PRESENT1,sc,NULL,NULL,flags,0,0,id);
        HRESULT hr=original(sc,sync,flags,params);azft_end(forward,hr);
        azn_present_end(sc,generation,hr);
        azdx_end(id,hr);azft_end(outer,hr);return hr;
    }
    unsigned long long id=azdx_begin(sc,"Present1",sync,flags);
    unsigned long long parent=azdx_parent_call;if(id)azdx_parent_call=id;
    int diagnostic=id&&sc==azsl_managed_chain&&azsl_d61_active_trace();
    if(diagnostic)azdx_d61_phase(id,"before_enter",E_PENDING);
    int tagged=0;
    if(azsl_before&&sc==azsl_managed_chain){
        AzftEntry *sdk=azft_begin(AZFT_SDK_BEFORE,sc,NULL,NULL,flags,0,0,id);
        tagged=azsl_before(sc,flags,id);azft_end(sdk,tagged?S_OK:S_FALSE);
    }
    if(azsl_owned_physical&&parent&&sc!=azsl_managed_chain)azsl_owned_physical(sc,flags,parent,id);
    if(diagnostic)azdx_d61_phase(id,"forward_enter",E_PENDING);
    int transition=id&&azsl_transition_trace&&sc==azsl_managed_chain;
    long long forward_begin=transition?azvis_qpc():0;
    AzftEntry *forward=azft_begin(AZFT_PRESENT1,sc,NULL,NULL,flags,0,0,id);
    HRESULT hr=original(sc,sync,flags,params);azft_end(forward,hr);
    long long forward_end=transition?azvis_qpc():0;
    if(diagnostic)azdx_d61_phase(id,"forward_return",hr);
    if(tagged&&azsl_after){
        if(diagnostic)azdx_d61_phase(id,"after_enter",hr);
        AzftEntry *sdk=azft_begin(AZFT_SDK_AFTER,sc,NULL,NULL,(uint32_t)hr,0,0,id);
        azsl_after(hr);azft_end(sdk,S_OK);
        if(diagnostic)azdx_d61_phase(id,"after_return",hr);
    }
    if(transition)log_msg("DXGI PRESENT_FORWARD call=%llu parentCall=%llu chain=%p method=Present1 pid=%lu flags=%u hr=%08lx qpcBegin=%lld qpcEnd=%lld",
        id,parent,(void *)sc,(unsigned long)GetCurrentProcessId(),flags,(unsigned long)hr,forward_begin,forward_end);
    azdx_end(id,hr);azdx_parent_call=parent;azft_end(outer,hr);return hr;
}
static void azdx_change_trace(IDXGISwapChain1 *sc,unsigned op,unsigned value,HRESULT hr){
    AzftEntry *sdk=azft_begin(AZFT_SDK_CHANGE,sc,NULL,NULL,value,0,0,op);
    azsl_change(sc,op,value,hr);azft_end(sdk,S_OK);
}
static void azdx_resize_guard(const char *method,void *sc,UINT count,UINT w,UINT h,DXGI_FORMAT fmt){
    if(azp_dynamic_chain(sc)&&azvis_observing()){
        InterlockedExchange(&azvis_chain_changed,1);dlss_sr_play_disable("managed_resize_after_gameplay");
    }
    if(azsl_managed_chain){if(sc==(void *)azsl_managed_chain&&azsl_change){InterlockedExchange(&azsl_profile_ready,0);azdx_change_trace(azsl_managed_chain,0,0,S_OK);}}
    else if(!azp_native_sr()&&azvis_observing()){InterlockedExchange(&azvis_chain_changed,1);dlss_sr_play_disable("swapchain_resize");}
    log_msg("DXGI RESIZE_BEGIN method=%s chain=%p size=%ux%u buffers=%u fmt=%u trialDisabled=%d qpc=%lld",
        method,sc,w,h,count,(unsigned)fmt,azvis_observing(),azvis_qpc());
}
static HRESULT STDMETHODCALLTYPE azdx_resize(IDXGISwapChain1 *sc,UINT count,UINT w,UINT h,DXGI_FORMAT fmt,UINT flags){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain1 *,UINT,UINT,UINT,DXGI_FORMAT,UINT);
    AzftEntry *outer=azft_begin(AZFT_RESIZE_HOOK,sc,NULL,NULL,((uint64_t)w<<32)|h,0,0,0);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain1Vtbl,ResizeBuffers));
    if(!original){azft_end(outer,E_UNEXPECTED);return E_UNEXPECTED;}
    uint64_t generation=azn_change_begin(sc,1,0);
    azdx_resize_guard("ResizeBuffers",(void *)sc,count,w,h,fmt);
    AzftEntry *forward=azft_begin(AZFT_RESIZE,sc,NULL,NULL,((uint64_t)w<<32)|h,0,0,0);
    HRESULT hr=original(sc,count,w,h,fmt,flags);azft_end(forward,hr);
    azn_change_end(generation,1,0,hr);
    if(sc==azsl_managed_chain&&azsl_change){azdx_change_trace(sc,1,0,hr);azsl_update_ready();}
    log_msg("DXGI RESIZE_END method=ResizeBuffers chain=%p hr=%08lx qpc=%lld",(void *)sc,(unsigned long)hr,azvis_qpc());
    azft_end(outer,hr);return hr;
}
static HRESULT STDMETHODCALLTYPE azdx_resize1(IDXGISwapChain3 *sc,UINT count,UINT w,UINT h,DXGI_FORMAT fmt,UINT flags,const UINT *masks,IUnknown *const *queues){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain3 *,UINT,UINT,UINT,DXGI_FORMAT,UINT,const UINT *,IUnknown *const *);
    AzftEntry *outer=azft_begin(AZFT_RESIZE1_HOOK,sc,NULL,NULL,((uint64_t)w<<32)|h,0,0,0);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain3Vtbl,ResizeBuffers1));
    if(!original){azft_end(outer,E_UNEXPECTED);return E_UNEXPECTED;}
    uint64_t generation=azn_change_begin(sc,1,0);
    azdx_resize_guard("ResizeBuffers1",(void *)sc,count,w,h,fmt);
    AzftEntry *forward=azft_begin(AZFT_RESIZE1,sc,NULL,NULL,((uint64_t)w<<32)|h,0,0,0);
    HRESULT hr=original(sc,count,w,h,fmt,flags,masks,queues);azft_end(forward,hr);
    azn_change_end(generation,1,0,hr);
    if((void *)sc==(void *)azsl_managed_chain&&azsl_change){azdx_change_trace(azsl_managed_chain,1,0,hr);azsl_update_ready();}
    log_msg("DXGI RESIZE_END method=ResizeBuffers1 chain=%p hr=%08lx qpc=%lld",(void *)sc,(unsigned long)hr,azvis_qpc());
    azft_end(outer,hr);return hr;
}
static HRESULT STDMETHODCALLTYPE azdx_color(IDXGISwapChain3 *sc,DXGI_COLOR_SPACE_TYPE color){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain3 *,DXGI_COLOR_SPACE_TYPE);
    AzftEntry *outer=azft_begin(AZFT_COLOR_HOOK,sc,NULL,NULL,color,0,0,0);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain3Vtbl,SetColorSpace1));
    if(!original){azft_end(outer,E_UNEXPECTED);return E_UNEXPECTED;}
    int managed=(void *)sc==(void *)azsl_managed_chain&&azsl_change;
    static volatile LONG managed_color=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    static volatile LONG physical_color=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    if(azp_sr_only&&azp_physical_chain&&(void *)sc==(void *)azp_physical_chain&&azvis_observing()&&
       (unsigned)InterlockedCompareExchange(&physical_color,0,0)!=(unsigned)color){
        InterlockedExchange(&azvis_chain_changed,1);dlss_sr_play_disable("physical_colorspace_after_gameplay");
    }
    if(managed){
        if(azp_sr_only&&azvis_observing()&&(unsigned)InterlockedCompareExchange(&managed_color,0,0)!=(unsigned)color){
            InterlockedExchange(&azvis_chain_changed,1);dlss_sr_play_disable("managed_colorspace_after_gameplay");
        }
        azdx_change_trace(azsl_managed_chain,3,(unsigned)color,E_PENDING);
        azsl_update_ready();
    }
    uint64_t generation=azn_change_begin(sc,0,(unsigned)color);
    AzftEntry *forward=azft_begin(AZFT_COLOR,sc,NULL,NULL,color,0,0,0);
    HRESULT hr=original(sc,color);azft_end(forward,hr);
    azn_change_end(generation,0,(unsigned)color,hr);
    if(SUCCEEDED(hr)&&azp_physical_chain&&(void *)sc==(void *)azp_physical_chain)InterlockedExchange(&physical_color,(LONG)color);
    if(managed){if(SUCCEEDED(hr))InterlockedExchange(&managed_color,(LONG)color);azdx_change_trace(azsl_managed_chain,2,(unsigned)color,hr);azsl_update_ready();}
    else if(!azp_native_sr()&&!azsl_managed_chain&&SUCCEEDED(hr)&&azvis_observing()){InterlockedExchange(&azvis_chain_changed,1);dlss_sr_play_disable("colorspace_change");}
    log_msg("DXGI COLORSPACE chain=%p value=%u hr=%08lx trialDisabled=%d qpc=%lld",(void *)sc,(unsigned)color,(unsigned long)hr,SUCCEEDED(hr)&&azvis_observing(),azvis_qpc());
    azft_end(outer,hr);return hr;
}
/* Observe only. Do not manufacture SDK mode-change notifications for
   fullscreen or target changes; existing swapchain lifecycle owns those. */
static HRESULT STDMETHODCALLTYPE azdx_fullscreen(IDXGISwapChain1 *sc,BOOL fullscreen,IDXGIOutput *target){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain1 *,BOOL,IDXGIOutput *);
    AzftEntry *call=azft_begin(AZFT_FULLSCREEN,sc,NULL,NULL,(uint32_t)fullscreen,0,0,(uintptr_t)target);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain1Vtbl,SetFullscreenState));
    uint64_t generation=azn_change_begin(sc,1,0);
    if(azp_dynamic_chain(sc)&&azvis_observing())dlss_sr_play_disable("dynamic_fullscreen_change");
    HRESULT hr=original?original(sc,fullscreen,target):E_UNEXPECTED;
    azft_end(call,hr);azn_change_end(generation,1,0,hr);return hr;
}
static HRESULT STDMETHODCALLTYPE azdx_resize_target(IDXGISwapChain1 *sc,const DXGI_MODE_DESC *mode){
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain1 *,const DXGI_MODE_DESC *);
    AzftEntry *call=azft_begin(AZFT_RESIZE_TARGET,sc,NULL,NULL,mode?((uint64_t)mode->Width<<32)|mode->Height:0,0,0,0);
    Fn original=(Fn)azdx_original(VT_SLOT(sc,IDXGISwapChain1Vtbl,ResizeTarget));
    uint64_t generation=azn_change_begin(sc,1,0);
    if(azp_dynamic_chain(sc)&&azvis_observing())dlss_sr_play_disable("dynamic_target_change");
    HRESULT hr=original?original(sc,mode):E_UNEXPECTED;
    azft_end(call,hr);azn_change_end(generation,1,0,hr);return hr;
}
#include "display_pacing_trace.inl"
static void azdx_install(IDXGISwapChain1 *sc,int native_candidate){
    char value[8];DWORD n=GetEnvironmentVariableA("AZIMUTH_DEBUG_PRESENT_TRACE",value,sizeof(value));
    int play=dlss_sr_play_mode();
    if(!sc)return;
    if(!native_candidate&&!play&&!azsl_requested()&&!azft_enabled()&&(n!=1||value[0]!='1')){
        azlat_install(sc);return;
    }
    int p=play?0:azdx_patch(VT_SLOT(sc,IDXGISwapChain1Vtbl,Present),(void *)azdx_present);
    int p1=play?0:azdx_patch(VT_SLOT(sc,IDXGISwapChain1Vtbl,Present1),(void *)azdx_present1);
    int r=azdx_patch(VT_SLOT(sc,IDXGISwapChain1Vtbl,ResizeBuffers),(void *)azdx_resize);
    int p3=0,p13=0,r3=0,r1=0,color=0,fullscreen=0,fullscreen3=0,target=0,target3=0;
    /* One hook per vtable slot: an earlier diagnostic chain can share the
       eventual native candidate vtable. Native change tracking is a no-op outside its mode. */
    if(native_candidate||azft_enabled()||azp_dynamic_chain(sc)){
        fullscreen=azdx_patch(VT_SLOT(sc,IDXGISwapChain1Vtbl,SetFullscreenState),(void *)azdx_fullscreen);
        target=azdx_patch(VT_SLOT(sc,IDXGISwapChain1Vtbl,ResizeTarget),(void *)azdx_resize_target);
    }
    uintptr_t id3=0;
    IDXGISwapChain3 *s3=NULL;
    if(SUCCEEDED(IUnknown_QueryInterface((IUnknown *)sc,&IID_IDXGISwapChain3,(void **)&s3))&&s3){
        id3=(uintptr_t)s3;
        if(native_candidate||azft_enabled()||azp_dynamic_chain(sc)){
            fullscreen3=azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,SetFullscreenState),(void *)azdx_fullscreen);
            target3=azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,ResizeTarget),(void *)azdx_resize_target);
        }
        p3=play?0:azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,Present),(void *)azdx_present);
        p13=play?0:azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,Present1),(void *)azdx_present1);
        r3=azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,ResizeBuffers),(void *)azdx_resize);
        r1=azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,ResizeBuffers1),(void *)azdx_resize1);
        color=azdx_patch(VT_SLOT(s3,IDXGISwapChain3Vtbl,SetColorSpace1),(void *)azdx_color);
        s3->lpVtbl->Release(s3);
    }
    if(native_candidate)azn_register_chain(sc,id3,p&&p1&&p3&&p13&&r&&r3&&r1&&color&&fullscreen&&fullscreen3&&target&&target3);
    if(play&&(!r||!r3||!r1||!color))dlss_sr_play_disable("resize_colorspace_hook_unavailable");
    if(azp_dynamic_chain(sc)&&(!p||!p1||!p3||!p13||!r||!r3||!r1||!color||
       !fullscreen||!fullscreen3||!target||!target3||id3!=(uintptr_t)sc))
        dlss_sr_play_disable("dynamic_chain_hook_identity_unavailable");
    log_msg("DXGI TRACE_INSTALL chain=%p chain3=%p present=%d present1=%d resize=%d present3=%d present13=%d resize3=%d resize1=%d color=%d noRetainedRefs=1 qpc=%lld",
        (void *)sc,(void *)id3,p,p1,r,p3,p13,r3,r1,color,azvis_qpc());
    azlat_install(sc);
}
