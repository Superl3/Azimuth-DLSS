#ifndef AZIMUTH_SR_RESOURCE_LIFETIME_H
#define AZIMUTH_SR_RESOURCE_LIFETIME_H
/* A private-data IUnknown owned by the resource, NOT a reference to the
   resource. Metadata references have a separate count from COM references.
   Last COM Release is the retirement notification. It can run on any
   thread, even while a tracker lock is held: no tracker lock, resource
   calls, logging or GPU work in the callback. The proxy is process-pinned.
   All attachment/lookup calls are serialized by azt_lock and receive a
   resource that is live at a native API boundary. Never call on a saved
   descriptor address. Metadata may outlive the resource, not vice versa. */
typedef struct {
    IUnknown iface;
    volatile LONG refs,com_refs,retired;
    unsigned long long identity;
    uintptr_t first_address;
    long long created_qpc,retired_qpc;
    int attached;
} AztLifetime;
static const GUID azt_life_key={0x26f27aac,0x8fa2,0x4e0f,{0xaa,0x09,0xc1,0x41,0x8e,0xf7,0xd5,0x32}};
static const GUID azt_life_unknown={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static unsigned long long azt_life_serial,azt_life_created;
static volatile LONG64 azt_life_retired;
static uintptr_t azt_life_last_address;
static unsigned long long azt_life_last_identity;
static long long azt_life_last_qpc;
static long long azt_life_qpc(void){
    LARGE_INTEGER t;
    return QueryPerformanceCounter(&t)?(long long)t.QuadPart:0;
}
static void azt_life_hold(AztLifetime *p){if(p)InterlockedIncrement(&p->refs);}
static void azt_life_drop(AztLifetime *p){if(p&&!InterlockedDecrement(&p->refs))free(p);}
static int azt_life_live(AztLifetime *p){return p&&!InterlockedCompareExchange(&p->retired,0,0);}
static ULONG STDMETHODCALLTYPE azt_life_addref(IUnknown *u){
    AztLifetime *p=(AztLifetime *)u;
    azt_life_hold(p);
    return (ULONG)InterlockedIncrement(&p->com_refs);
}
static ULONG STDMETHODCALLTYPE azt_life_release(IUnknown *u){
    AztLifetime *p=(AztLifetime *)u;
    LONG n=InterlockedDecrement(&p->com_refs);
    if(!n){
        p->retired_qpc=azt_life_qpc();
        if(p->attached)InterlockedIncrement64(&azt_life_retired);
        /* Publish timestamp before retirement; readers hold metadata refs. */
        InterlockedExchange(&p->retired,1);
    }
    azt_life_drop(p);
    return (ULONG)n;
}
static HRESULT STDMETHODCALLTYPE azt_life_query(IUnknown *u,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid||memcmp(iid,&azt_life_unknown,sizeof(GUID)))return E_NOINTERFACE;
    *out=u;azt_life_addref(u);return S_OK;
}
static IUnknownVtbl azt_life_vtbl={azt_life_query,azt_life_addref,azt_life_release};
/* One independent metadata reference on success. GetPrivateData for an
   interface returns an AddRef'd IUnknown; release that transient COM ref.
   An unrecognized value is NOT overwritten and never authorizes a route. */
static AztLifetime *azt_life_get(ID3D12Resource *res){
    if(!res)return NULL;
    IUnknown *u=NULL;UINT size=(UINT)sizeof(u);
    HRESULT hr=res->lpVtbl->GetPrivateData(res,&azt_life_key,&size,&u);
    if(SUCCEEDED(hr)){
        if(size!=sizeof(u)||!u)return NULL;
        if(u->lpVtbl!=&azt_life_vtbl){u->lpVtbl->Release(u);return NULL;}
        AztLifetime *p=(AztLifetime *)u;
        azt_life_hold(p);u->lpVtbl->Release(u);
        if(!azt_life_live(p)){azt_life_drop(p);return NULL;}
        return p;
    }
    if(hr!=DXGI_ERROR_NOT_FOUND)return NULL;
#ifndef AZT_TEST_STUB_H
    static int pinned;
    if(!pinned){
        HMODULE module=NULL;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            (LPCWSTR)&azt_life_key,&module))return NULL;
        pinned=1;
    }
#endif
    AztLifetime *p=(AztLifetime *)calloc(1,sizeof(*p));
    if(!p)return NULL;
    p->iface.lpVtbl=&azt_life_vtbl;p->refs=p->com_refs=1;
    p->identity=++azt_life_serial;p->first_address=(uintptr_t)res;p->created_qpc=azt_life_qpc();
    hr=res->lpVtbl->SetPrivateDataInterface(res,&azt_life_key,&p->iface);
    if(FAILED(hr)){azt_life_release(&p->iface);return NULL;}
    p->attached=1;
    ++azt_life_created;azt_life_last_address=p->first_address;
    azt_life_last_identity=p->identity;azt_life_last_qpc=p->created_qpc;
    azt_life_hold(p);azt_life_release(&p->iface);
    if(!azt_life_live(p)){azt_life_drop(p);return NULL;}
    return p;
}
#endif
