/* Optional observational DXGI latency API boundary tracing.
   No WaitFor*, CloseHandle, DuplicateHandle, SetEvent, or latency changes.
   The original caller/SDK retains all ownership. The returned HANDLE is
   a numeric observation, not an independently valid handle or wait proof. */
#define AZLAT_SLOTS 32u
static SRWLOCK azlat_lock=SRWLOCK_INIT;
static struct {void **slot;void *original;} azlat_slots[AZLAT_SLOTS];
static unsigned azlat_count;
static volatile LONG64 azlat_serial;
static _Thread_local uint64_t azlat_parent;
static int azlat_requested(void){return azsl_d61_env(L"FH2_DISPLAY_PACING_TRACE");}
static void *azlat_original(void **slot){
    void *fn=NULL;AcquireSRWLockShared(&azlat_lock);
    for(unsigned i=0;i<azlat_count;++i)if(azlat_slots[i].slot==slot){fn=azlat_slots[i].original;break;}
    ReleaseSRWLockShared(&azlat_lock);return fn;
}
static int azlat_patch(void **slot,void *hook){
    int ok=0;DWORD protection,ignored;
    AcquireSRWLockExclusive(&azlat_lock);
    for(unsigned i=0;i<azlat_count;++i)if(azlat_slots[i].slot==slot){ok=*slot==hook;goto done;}
    if(azlat_count>=AZLAT_SLOTS||!*slot||*slot==hook)goto done;
    if(!VirtualProtect(slot,sizeof(void *),PAGE_EXECUTE_READWRITE,&protection))goto done;
    azlat_slots[azlat_count].slot=slot;azlat_slots[azlat_count++].original=*slot;
    InterlockedExchangePointer((PVOID volatile *)slot,hook);
    VirtualProtect(slot,sizeof(void *),protection,&ignored);
    ok=1;
done: ReleaseSRWLockExclusive(&azlat_lock);return ok;
}
/* Role is pointer identity only, not a canonical IUnknown identity proof.
   Other interface aliases can remain unknown. */
static unsigned azlat_role(const void *sc){
    if(sc==(const void *)azsl_managed_chain)return 1;
    if(sc==(const void *)azp_physical_chain)return 2;
    return 0;
}
static void azlat_event(const char *method,const void *sc,uint64_t call,uint64_t parent,uint64_t value,HRESULT hr,long long begin){
    /* Retain the initial and sparse later calls; ring remains bounded. */
    if(call<=128||call%1024==0||FAILED(hr))
        log_msg("DXGI PACING_API method=%s call=%llu parent=%llu chain=%p role=%u tid=%lu value=%llu hr=%08lx qpcBegin=%lld qpcEnd=%lld observationOnly=1",
            method,(unsigned long long)call,(unsigned long long)parent,sc,azlat_role(sc),
            (unsigned long)GetCurrentThreadId(),(unsigned long long)value,(unsigned long)hr,begin,azvis_qpc());
}
static HANDLE STDMETHODCALLTYPE azlat_get_waitable(IDXGISwapChain2 *sc){
    DWORD incoming_error=GetLastError();
    typedef HANDLE (STDMETHODCALLTYPE *Fn)(IDXGISwapChain2 *);
    Fn original=(Fn)azlat_original(VT_SLOT(sc,IDXGISwapChain2Vtbl,GetFrameLatencyWaitableObject));
    if(!original)return NULL; /* installed slot always has an original */
    uint64_t parent=azlat_parent,call=(uint64_t)InterlockedIncrement64(&azlat_serial);
    azlat_parent=call;long long begin=azvis_qpc();
    AzftEntry *trace=azft_begin(AZFT_DXGI_GET_WAITABLE,sc,NULL,NULL,0,call,azlat_role(sc),parent);
    SetLastError(incoming_error);
    HANDLE h=original(sc);DWORD returned_error=GetLastError();
    azft_end_value(trace,h?S_OK:S_FALSE,(uintptr_t)h);
    azlat_parent=parent;azlat_event("GetFrameLatencyWaitableObject",sc,call,parent,(uintptr_t)h,h?S_OK:S_FALSE,begin);
    SetLastError(returned_error);return h;
}
static HRESULT STDMETHODCALLTYPE azlat_set_latency(IDXGISwapChain2 *sc,UINT value){
    DWORD incoming_error=GetLastError();
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain2 *,UINT);
    Fn original=(Fn)azlat_original(VT_SLOT(sc,IDXGISwapChain2Vtbl,SetMaximumFrameLatency));
    if(!original)return E_UNEXPECTED;
    uint64_t parent=azlat_parent,call=(uint64_t)InterlockedIncrement64(&azlat_serial);
    azlat_parent=call;long long begin=azvis_qpc();
    AzftEntry *trace=azft_begin(AZFT_DXGI_SET_LATENCY,sc,NULL,NULL,value,call,azlat_role(sc),parent);
    SetLastError(incoming_error);
    HRESULT hr=original(sc,value);DWORD returned_error=GetLastError();
    azft_end(trace,hr);azlat_parent=parent;azlat_event("SetMaximumFrameLatency",sc,call,parent,value,hr,begin);
    SetLastError(returned_error);return hr;
}
static HRESULT STDMETHODCALLTYPE azlat_get_latency(IDXGISwapChain2 *sc,UINT *value){
    DWORD incoming_error=GetLastError();
    typedef HRESULT (STDMETHODCALLTYPE *Fn)(IDXGISwapChain2 *,UINT *);
    Fn original=(Fn)azlat_original(VT_SLOT(sc,IDXGISwapChain2Vtbl,GetMaximumFrameLatency));
    if(!original)return E_UNEXPECTED;
    uint64_t parent=azlat_parent,call=(uint64_t)InterlockedIncrement64(&azlat_serial);
    azlat_parent=call;long long begin=azvis_qpc();
    AzftEntry *trace=azft_begin(AZFT_DXGI_GET_LATENCY,sc,NULL,NULL,UINT_MAX,call,azlat_role(sc),parent);
    SetLastError(incoming_error);
    HRESULT hr=original(sc,value);DWORD returned_error=GetLastError();
    UINT observed=SUCCEEDED(hr)&&value?*value:UINT_MAX;
    azft_end_value(trace,hr,observed);azlat_parent=parent;azlat_event("GetMaximumFrameLatency",sc,call,parent,observed,hr,begin);
    SetLastError(returned_error);return hr;
}
static void azlat_install_view(IDXGISwapChain2 *sc){
    int h=azlat_patch(VT_SLOT(sc,IDXGISwapChain2Vtbl,GetFrameLatencyWaitableObject),(void *)azlat_get_waitable);
    int s=azlat_patch(VT_SLOT(sc,IDXGISwapChain2Vtbl,SetMaximumFrameLatency),(void *)azlat_set_latency);
    int g=azlat_patch(VT_SLOT(sc,IDXGISwapChain2Vtbl,GetMaximumFrameLatency),(void *)azlat_get_latency);
    log_msg("DXGI PACING_HOOKS chain=%p role=%u getWaitable=%d setLatency=%d getLatency=%d noRetainedRefs=1",
        (void *)sc,azlat_role(sc),h,s,g);
}
static void azlat_install(IDXGISwapChain1 *chain){
    if(!azlat_requested()||!chain)return;
    IDXGISwapChain2 *s2=NULL;
    IDXGISwapChain3 *s3=NULL;
    if(SUCCEEDED(IUnknown_QueryInterface((IUnknown *)chain,&IID_IDXGISwapChain2,(void **)&s2))&&s2){
        azlat_install_view(s2);
    }else log_msg("DXGI PACING_HOOKS chain=%p swapchain2Unavailable=1",(void *)chain);
    if(SUCCEEDED(IUnknown_QueryInterface((IUnknown *)chain,&IID_IDXGISwapChain3,(void **)&s3))&&s3){
        if((void *)s3!=(void *)s2)azlat_install_view((IDXGISwapChain2 *)s3);
        s3->lpVtbl->Release(s3);
    }
    if(s2)s2->lpVtbl->Release(s2);
    /* Desc query is only on the live creation call; no waitable handle query. */
    DXGI_SWAP_CHAIN_DESC1 d={0};
    HRESULT hr=chain->lpVtbl->GetDesc1(chain,&d);
    log_msg("DXGI PACING_CHAIN chain=%p role=%u descHr=%08lx flags=%u waitableFlag=%d buffers=%u size=%ux%u",
        (void *)chain,azlat_role(chain),(unsigned long)hr,d.Flags,(d.Flags&DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)!=0,d.BufferCount,d.Width,d.Height);
}
