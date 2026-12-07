/* Native-only, bounded DXGI output verification. Called from the existing
   forwarding hooks. No waits, GPU commands, new swapchain or descriptor edits.
   All GetBuffer/QI references are released in the same invocation.
   The resource tracker supplies unique lifetime IDs, not pointer guesses. */
typedef struct {
    AzNativeBuffer buffers[AZNP_BUFFERS];
    unsigned w,h,format,count,index;
    int shape;
} AzNativeSample;
static void azn_register_chain(IDXGISwapChain1 *sc,uintptr_t chain3,int hooks){
    AcquireSRWLockExclusive(&azn_lock);
    int ok=aznp_register(&azn_output,(uintptr_t)sc,chain3,azp_hdr?AZNP_HDR:AZNP_SDR,hooks);
    azn_publish_locked();ReleaseSRWLockExclusive(&azn_lock);
    log_msg("SR NATIVE_CHAIN chain=%p chain3=%p accepted=%d hooks=%d expectedColor=%u retainedRefs=0",(void *)sc,(void *)chain3,ok,hooks,azp_hdr?AZNP_HDR:AZNP_SDR);
}
static uint64_t azn_present_begin(IDXGISwapChain1 *sc,UINT flags){
    if(!InterlockedCompareExchange(&azn_probe_pending,0,0)||(flags&DXGI_PRESENT_TEST))return 0;
    AcquireSRWLockExclusive(&azn_lock);
    uint64_t generation=aznp_probe_begin(&azn_output,(uintptr_t)sc,0);
    azn_publish_locked();ReleaseSRWLockExclusive(&azn_lock);return generation;
}
static AzNativeSample azn_sample(IDXGISwapChain1 *sc){
    AzNativeSample v={0};v.index=UINT_MAX;
    IDXGISwapChain3 *s3=NULL;
    if(FAILED(IUnknown_QueryInterface((IUnknown *)sc,&IID_IDXGISwapChain3,(void **)&s3))||!s3)return v;
    DXGI_SWAP_CHAIN_DESC1 d={0};BOOL fullscreen=TRUE;
    if(SUCCEEDED(s3->lpVtbl->GetDesc1(s3,&d))){
        v.w=d.Width;v.h=d.Height;v.format=(unsigned)d.Format;v.count=d.BufferCount;
        v.index=s3->lpVtbl->GetCurrentBackBufferIndex(s3);
        v.shape=d.Width==3840&&d.Height==1600&&d.Format==DXGI_FORMAT_R10G10B10A2_UNORM&&
            d.BufferCount==AZNP_BUFFERS&&d.SwapEffect==DXGI_SWAP_EFFECT_FLIP_DISCARD&&v.index<AZNP_BUFFERS&&
            SUCCEEDED(s3->lpVtbl->GetFullscreenState(s3,&fullscreen,NULL))&&!fullscreen;
        for(UINT i=0;v.shape&&i<AZNP_BUFFERS;++i){
            ID3D12Resource *r=NULL;
            if(FAILED(s3->lpVtbl->GetBuffer(s3,i,&IID_ID3D12Resource,(void **)&r))||!r){v.shape=0;break;}
            D3D12_RESOURCE_DESC rd;r->lpVtbl->GetDesc(r,&rd);
            v.shape=rd.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&rd.Width==3840&&rd.Height==1600&&
                rd.Format==DXGI_FORMAT_R10G10B10A2_UNORM&&rd.DepthOrArraySize==1&&rd.MipLevels==1&&rd.SampleDesc.Count==1&&!rd.SampleDesc.Quality;
            if(v.shape){
                AcquireSRWLockExclusive(&azt_lock);
                AztLifetime *life=azt_life_get(r);
                if(life){v.buffers[i]=(AzNativeBuffer){(uintptr_t)r,life->identity};azt_life_drop(life);}
                else v.shape=0;
                ReleaseSRWLockExclusive(&azt_lock);
            }
            ID3D12Resource_Release(r);
        }
    }
    s3->lpVtbl->Release(s3);return v;
}
static void azn_present_end(IDXGISwapChain1 *sc,uint64_t generation,HRESULT hr){
    if(!generation)return;
    /* Query only after successful non-test Present. No refs span Present. */
    AzNativeSample v={0};if(hr==S_OK)v=azn_sample(sc);
    AcquireSRWLockExclusive(&azn_lock);
    int ok=aznp_accept(&azn_output,generation,hr==S_OK,v.shape,v.buffers);
    int valid=azn_output.color_valid;unsigned color=azn_output.color;
    azn_publish_locked();ReleaseSRWLockExclusive(&azn_lock);
    if(hr==S_OK)log_msg("SR NATIVE_OUTPUT generation=%llu accepted=%d size=%ux%u format=%u buffers=%u indexAfter=%u colorKnown=%d color=%u directFinalRequired=1 displayVerified=0 retainedRefs=0",(unsigned long long)generation,ok,v.w,v.h,v.format,v.count,v.index,valid,color);
    if(ok)for(unsigned i=0;i<AZNP_BUFFERS;++i)log_msg("SR NATIVE_BUFFER generation=%llu index=%u resource=%p lifetime=%llu",(unsigned long long)generation,i,(void *)v.buffers[i].address,(unsigned long long)v.buffers[i].lifetime);
}
static uint64_t azn_change_begin(void *sc,int resize,unsigned color){
    if(!azp_native_sr())return 0;
    AcquireSRWLockExclusive(&azn_lock);
    uint64_t generation=aznp_change_begin(&azn_output,(uintptr_t)sc,resize,color);
    int blocked=azn_output.blocked,matched=aznp_matches(&azn_output,(uintptr_t)sc);
    azn_publish_locked();ReleaseSRWLockExclusive(&azn_lock);
    if(matched&&(generation||blocked))log_msg("SR NATIVE_OUTPUT_CHANGE phase=begin resize=%d generation=%llu color=%u blocked=%d",resize,(unsigned long long)generation,color,blocked);
    return generation;
}
static void azn_change_end(uint64_t generation,int resize,unsigned color,HRESULT hr){
    if(!generation)return;
    AcquireSRWLockExclusive(&azn_lock);
    aznp_change_end(&azn_output,generation,resize,color,SUCCEEDED(hr));
    int blocked=azn_output.blocked;
    azn_publish_locked();ReleaseSRWLockExclusive(&azn_lock);
    log_msg("SR NATIVE_OUTPUT_CHANGE phase=end resize=%d generation=%llu color=%u hr=%08lx blocked=%d",resize,(unsigned long long)generation,color,(unsigned long)hr,blocked);
}
