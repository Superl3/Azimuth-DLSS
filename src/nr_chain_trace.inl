/* Optional bounded CPU evidence. NR internals may bypass these hooks;
   absence of a recorded transfer is NOT proof of absence of NR. */
typedef struct {
    ID3D12GraphicsCommandList *wrapper,*native;
    unsigned call,seen,logged;
} AznrTrace;
static _Thread_local AznrTrace aznr_trace;
static volatile LONG aznr_trace_calls;
static unsigned long long aznr_filetime(void){
    FILETIME ft;GetSystemTimeAsFileTime(&ft);
    return ((unsigned long long)ft.dwHighDateTime<<32)|ft.dwLowDateTime;
}
void hooks_nr_trace_begin(ID3D12GraphicsCommandList *wrapper,ID3D12GraphicsCommandList *native){
    if(!azvis_owned_session||aznr_trace.call||!azsl_d61_env(L"FH2_NR_CHAIN_TRACE")||
       InterlockedCompareExchange(&aznr_trace_calls,0,0)>=16)return;
    LONG n=InterlockedIncrement(&aznr_trace_calls);if(n>16)return;
    aznr_trace=(AznrTrace){wrapper,native,(unsigned)n,0,0};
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
