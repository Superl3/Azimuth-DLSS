/* Stable, bounded command-list state keyed by a live D3D12 object's private
   interface. Unlike the old 16-probe victim table, a live entry is never
   overwritten. The private COM tag owns no list reference. Its destructor
   publishes CPU identity retirement only; GPU retirement remains B's job.
   Only observed successful Create/Reset can attach an entry. A live native
   caller owns the list throughout each hook; the unique private key must
   not be changed by other code. Unverifiable wrappers fail closed. */
#ifndef AZLIST_CAPACITY
#define AZLIST_CAPACITY 4096u
#endif
#ifndef AZLIST_BUCKETS
#define AZLIST_BUCKETS 4096u
#endif
typedef struct {
    IUnknown iface;
    volatile LONG refs,retired;
    unsigned next;
    ListState state;
} AzListNode;
static AzListNode azlist_nodes[AZLIST_CAPACITY];
static unsigned azlist_buckets[AZLIST_BUCKETS],azlist_allocated,azlist_free;
static SRWLOCK azlist_lock=SRWLOCK_INIT;
static volatile LONG64 azlist_retire_serial;
static volatile LONG azlist_rejects;
static const GUID azlist_key={0x79042e87,0x0c13,0x49fd,{0xbe,0xab,0x64,0x60,0x4e,0x26,0x74,0xb6}};
static const GUID azlist_unknown={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static _Thread_local struct {
    ID3D12GraphicsCommandList *list;
    ListState *state;
    LONG64 serial;
} azlist_cache;
static ULONG STDMETHODCALLTYPE azlist_addref(IUnknown *u){
    return (ULONG)InterlockedIncrement(&((AzListNode *)u)->refs);
}
static ULONG STDMETHODCALLTYPE azlist_release(IUnknown *u){
    AzListNode *n=(AzListNode *)u;
    LONG refs=InterlockedDecrement(&n->refs);
    if(!refs){
        /* Invalidate TLS before making the slot eligible for reclamation. */
        InterlockedIncrement64(&azlist_retire_serial);
        InterlockedExchange(&n->retired,1);
    }
    return (ULONG)refs;
}
static HRESULT STDMETHODCALLTYPE azlist_query(IUnknown *u,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid||memcmp(iid,&azlist_unknown,sizeof(GUID)))return E_NOINTERFACE;
    *out=u;azlist_addref(u);return S_OK;
}
static IUnknownVtbl azlist_vtbl={azlist_query,azlist_addref,azlist_release};
static unsigned azlist_hash(ID3D12GraphicsCommandList *cl){
    uint64_t v=(uintptr_t)cl;
    v^=v>>33;v*=0xff51afd7ed558ccdull;v^=v>>33;
    return (unsigned)(v%AZLIST_BUCKETS);
}
static ListState *azlist_find_locked(ID3D12GraphicsCommandList *cl){
    for(unsigned i=azlist_buckets[azlist_hash(cl)];i;i=azlist_nodes[i-1].next){
        AzListNode *n=&azlist_nodes[i-1];
        if(n->state.list==cl&&!InterlockedCompareExchange(&n->retired,0,0)&&
           InterlockedCompareExchange(&n->refs,0,0)>0)return &n->state;
    }
    return NULL;
}
/* Called exclusively on attachment pressure; no GPU calls or callbacks. */
static void azlist_sweep_locked(void){
    for(unsigned h=0;h<AZLIST_BUCKETS;++h){
        unsigned *link=&azlist_buckets[h];
        while(*link){
            unsigned i=*link;AzListNode *n=&azlist_nodes[i-1];
            if(InterlockedCompareExchange(&n->retired,0,0)&&
               !InterlockedCompareExchange(&n->refs,0,0)){
                *link=n->next;n->next=azlist_free;azlist_free=i;
            }else link=&n->next;
        }
    }
}
static ListState *state_for(ID3D12GraphicsCommandList *cl){
    if(!cl)return NULL;
    LONG64 serial=InterlockedCompareExchange64(&azlist_retire_serial,0,0);
    if(azlist_cache.list==cl&&azlist_cache.state&&azlist_cache.serial==serial)
        return azlist_cache.state;
    AcquireSRWLockShared(&azlist_lock);
    ListState *s=azlist_find_locked(cl);
    ReleaseSRWLockShared(&azlist_lock);
    azlist_cache.list=cl;azlist_cache.state=s;azlist_cache.serial=serial;
    return s;
}
static ListState *azlist_attach(ID3D12GraphicsCommandList *cl){
    if(!cl)return NULL;
    const char *reason="private_data";
    AcquireSRWLockExclusive(&azlist_lock);
    ListState *s=azlist_find_locked(cl);
    if(s)goto done;
    /* Different interface aliases may share private data. Do not overwrite
       their live marker or pretend the alternate interface has its state. */
    IUnknown *old=NULL;UINT bytes=sizeof(old);
    HRESULT hr=cl->lpVtbl->GetPrivateData(cl,&azlist_key,&bytes,&old);
    if(SUCCEEDED(hr)){
        /* GetPrivateData can return raw bytes, not necessarily IUnknown.
           Only release a tag whose address is one of our own nodes. */
        uintptr_t ptr=(uintptr_t)old,base=(uintptr_t)azlist_nodes;
        if(bytes==sizeof(old)&&ptr>=base&&ptr-base<sizeof(azlist_nodes)&&
           (ptr-base)%sizeof(AzListNode)==0){
            AzListNode *n=(AzListNode *)old;
            if(n->iface.lpVtbl==&azlist_vtbl&&InterlockedCompareExchange(&n->refs,0,0)>0)
                azlist_release(&n->iface);
        }
        reason="already_tagged_alias";goto done;
    }
    if(hr!=DXGI_ERROR_NOT_FOUND)goto done;
#ifndef AZLIST_TEST_STUB
    static int pinned;
    if(!pinned){
        HMODULE module=NULL;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                              (LPCWSTR)&azlist_key,&module)){reason="module_pin";goto done;}
        pinned=1;
    }
#endif
    if(!azlist_free&&azlist_allocated==AZLIST_CAPACITY)azlist_sweep_locked();
    if(!azlist_free&&azlist_allocated==AZLIST_CAPACITY){reason="live_capacity";goto done;}
    unsigned i;
    if(azlist_free){i=azlist_free;azlist_free=azlist_nodes[i-1].next;}
    else i=++azlist_allocated;
    AzListNode *n=&azlist_nodes[i-1];memset(n,0,sizeof(*n));
    n->iface.lpVtbl=&azlist_vtbl;n->refs=1;n->state.list=cl;
    unsigned h=azlist_hash(cl);
    n->next=azlist_buckets[h];azlist_buckets[h]=i;
    hr=cl->lpVtbl->SetPrivateDataInterface(cl,&azlist_key,&n->iface);
    int retained=SUCCEEDED(hr)&&InterlockedCompareExchange(&n->refs,0,0)>1;
    azlist_release(&n->iface);
    if(retained&&!InterlockedCompareExchange(&n->retired,0,0))s=&n->state;
    else {
        /* A failed or non-retaining wrapper must not authorize any state. */
        InterlockedIncrement64(&azlist_retire_serial);
        InterlockedExchange(&n->retired,1);
        reason="private_data_attach";
    }
done:
    ReleaseSRWLockExclusive(&azlist_lock);
    if(!s){LONG rows=InterlockedIncrement(&azlist_rejects);if(rows<=16||rows%1024==0)
        log_msg("SR LIST_STATE_UNAVAILABLE list=%p reason=%s nativeOnly=1 rows=%ld",(void *)cl,reason,(long)rows);}
    return s;
}
