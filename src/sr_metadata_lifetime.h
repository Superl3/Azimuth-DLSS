#ifndef AZIMUTH_SR_METADATA_LIFETIME_H
#define AZIMUTH_SR_METADATA_LIFETIME_H
/* CPU identity for descriptor heaps and root signatures. No owning object
   reference. The final private-interface release only publishes retirement.
   All lookup/allocation/reclamation is under azt_lock, never in the callback.
   Resource lifetime counters and GPU retirement are independent. */
typedef struct {
    IUnknown iface;
    volatile LONG refs,com_refs,retired;
    uint64_t id;
} AzmetaLife;
static const GUID azmeta_key={0xe36f5470,0x6da0,0x4e97,{0x89,0x32,0x9a,0x77,0x7e,0x51,0x35,0x10}};
static const GUID azmeta_unknown={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static uint64_t azmeta_serial;
static volatile LONG64 azmeta_retired;
static void azmeta_hold(AzmetaLife *p){if(p)InterlockedIncrement(&p->refs);}
static void azmeta_drop(AzmetaLife *p){if(p&&!InterlockedDecrement(&p->refs))free(p);}
static int azmeta_live(const AzmetaLife *p){return p&&!InterlockedCompareExchange((volatile LONG *)&p->retired,0,0);}
static ULONG STDMETHODCALLTYPE azmeta_addref(IUnknown *u){
    AzmetaLife *p=(AzmetaLife *)u;
    azmeta_hold(p);return (ULONG)InterlockedIncrement(&p->com_refs);
}
static ULONG STDMETHODCALLTYPE azmeta_release(IUnknown *u){
    AzmetaLife *p=(AzmetaLife *)u;
    LONG n=InterlockedDecrement(&p->com_refs);
    if(!n){InterlockedExchange(&p->retired,1);InterlockedIncrement64(&azmeta_retired);}
    azmeta_drop(p);return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE azmeta_query(IUnknown *u,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid||memcmp(iid,&azmeta_unknown,sizeof(GUID)))return E_NOINTERFACE;
    *out=u;azmeta_addref(u);return S_OK;
}
static IUnknownVtbl azmeta_vtbl={azmeta_query,azmeta_addref,azmeta_release};
static AzmetaLife *azmeta_create(void){
#ifndef AZT_TEST_STUB_H
    static int pinned;
    if(!pinned){
        HMODULE module=NULL;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                              (LPCWSTR)&azmeta_key,&module))return NULL;
        pinned=1;
    }
#endif
    if(azmeta_serial==UINT64_MAX)return NULL;
    AzmetaLife *p=(AzmetaLife *)calloc(1,sizeof(*p));
    if(!p)return NULL;
    p->iface.lpVtbl=&azmeta_vtbl;p->refs=p->com_refs=1;p->id=++azmeta_serial;
    return p;
}
/* Only called with a known-live object at a native Create/Load boundary.
   The private key is ours exclusively. Never dereference a recorded pointer
   to recover lifetime. Return a separate metadata reference. */
#define AZMETA_ATTACH(name,Type) \
static AzmetaLife *name(Type *obj){ \
    if(!obj)return NULL; \
    UINT size=0; \
    HRESULT hr=obj->lpVtbl->GetPrivateData(obj,&azmeta_key,&size,NULL); \
    if(hr!=DXGI_ERROR_NOT_FOUND)return NULL; \
    AzmetaLife *p=azmeta_create();if(!p)return NULL; \
    hr=obj->lpVtbl->SetPrivateDataInterface(obj,&azmeta_key,&p->iface); \
    if(FAILED(hr)){azmeta_release(&p->iface);return NULL;} \
    azmeta_hold(p);azmeta_release(&p->iface); \
    if(!azmeta_live(p)){azmeta_drop(p);return NULL;}return p; \
}
AZMETA_ATTACH(azmeta_heap_attach,ID3D12DescriptorHeap)
AZMETA_ATTACH(azmeta_root_attach,ID3D12RootSignature)
#undef AZMETA_ATTACH
#endif
