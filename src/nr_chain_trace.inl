/* Optional bounded CPU evidence. NR internals may bypass these hooks;
   absence of a recorded transfer is NOT proof of absence of NR. */
typedef struct {
    ID3D12GraphicsCommandList *wrapper,*native;
    unsigned call,seen,logged;
    unsigned long long resolve,recording;
} AznrTrace;
static _Thread_local AznrTrace aznr_trace;
static volatile LONG aznr_trace_calls;
static unsigned long long aznr_filetime(void){
    FILETIME ft;GetSystemTimeAsFileTime(&ft);
    return ((unsigned long long)ft.dwHighDateTime<<32)|ft.dwLowDateTime;
}
static unsigned long long aznr_tracked_identity(ID3D12Resource *resource){
    AztState *state=resource?azt_state(resource,0):NULL;
    return state&&state->life?state->life->identity:0;
}
void hooks_nr_trace_begin(ID3D12GraphicsCommandList *wrapper,ID3D12GraphicsCommandList *native,
    ID3D12Resource *color,ID3D12Resource *depth,ID3D12Resource *motion,ID3D12Resource *output,int fresh){
    if(!azvis_owned_session||aznr_trace.call||!azsl_d61_env(L"FH2_NR_CHAIN_TRACE")||
       InterlockedCompareExchange(&aznr_trace_calls,0,0)>=8192)return;
    LONG n=InterlockedIncrement(&aznr_trace_calls);if(n>8192)return;
    ListState *list=state_for(wrapper);
    AcquireSRWLockShared(&azt_lock);
    unsigned long long resolve=azt_frame+1,recording=list?list->trace_recording_id:0;
    unsigned long long color_id=aznr_tracked_identity(color),depth_id=aznr_tracked_identity(depth);
    unsigned long long mv_id=aznr_tracked_identity(motion),output_id=aznr_tracked_identity(output);
    ReleaseSRWLockShared(&azt_lock);
    aznr_trace=(AznrTrace){.wrapper=wrapper,.native=native,.call=(unsigned)n,.resolve=resolve,.recording=recording};
    log_msg("NR CHAIN_INPUT call=%u expectedResolve=%llu recording=%llu color=%p colorId=%llu depth=%p depthId=%llu mv=%p mvId=%llu output=%p outputId=%llu fresh=%d mvSeq=%lld qpc=%lld",
        aznr_trace.call,resolve,recording,(void *)color,color_id,(void *)depth,depth_id,(void *)motion,mv_id,
        (void *)output,output_id,fresh,(long long)InterlockedCompareExchange64(&mv_seq,0,0),azvis_qpc());
    log_msg("NR CHAIN_BEGIN call=%u wrapper=%p nativeList=%p tid=%lu utcFiletime=%llu qpc=%lld coverageUnverified=1",
        aznr_trace.call,(void *)wrapper,(void *)native,(unsigned long)GetCurrentThreadId(),aznr_filetime(),azvis_qpc());
}
static void aznr_trace_command(ID3D12GraphicsCommandList *cl,const char *kind,ID3D12Resource *dst,ID3D12Resource *src,
    UINT x,UINT y,UINT z,const D3D12_TEXTURE_COPY_LOCATION *dl,const D3D12_TEXTURE_COPY_LOCATION *sl,const D3D12_BOX *box){
    AznrTrace *t=&aznr_trace;
    if(!t->call||(cl!=t->wrapper&&cl!=t->native))return;
    ++t->seen;if(t->logged>=128)return;
    ++t->logged;
    log_msg("NR CHAIN_COMMAND call=%u seq=%u kind=%s list=%p src=%p dst=%p x=%u y=%u z=%u srcType=%d dstType=%d srcSub=%u dstSub=%u box=%d boxL=%u boxT=%u boxF=%u boxR=%u boxB=%u boxBack=%u qpc=%lld recordedOnly=1",
        t->call,t->seen,kind,(void *)cl,(void *)src,(void *)dst,x,y,z,sl?(int)sl->Type:-1,dl?(int)dl->Type:-1,
        sl&&sl->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX?sl->SubresourceIndex:UINT_MAX,
        dl&&dl->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX?dl->SubresourceIndex:UINT_MAX,
        box!=NULL,box?box->left:0,box?box->top:0,box?box->front:0,box?box->right:0,box?box->bottom:0,box?box->back:0,azvis_qpc());
}
void hooks_nr_trace_end(int ok){
    if(!aznr_trace.call)return;
    log_msg("NR CHAIN_END call=%u observedCommands=%u loggedCommands=%u truncated=%d srReturn=%d utcFiletime=%llu qpc=%lld nrLinkVerified=0 gpuVerified=0 coverageUnverified=1",
        aznr_trace.call,aznr_trace.seen,aznr_trace.logged,aznr_trace.seen!=aznr_trace.logged,ok,aznr_filetime(),azvis_qpc());
    memset(&aznr_trace,0,sizeof(aznr_trace));
}
