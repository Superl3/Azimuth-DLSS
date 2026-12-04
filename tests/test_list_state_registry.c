#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <stdarg.h>
#include <wchar.h>
typedef struct {ID3D12GraphicsCommandList *list;uint64_t recording,pso;} ListState;
static void log_msg(const char *fmt,...){va_list a;va_start(a,fmt);vfprintf(stderr,fmt,a);va_end(a);fputc(10,stderr);}
#define AZLIST_TEST_STUB
#define AZLIST_CAPACITY 64u
#define AZLIST_BUCKETS 2u
#include "../src/list_state_registry.inl"
typedef struct {ID3D12GraphicsCommandList iface;IUnknown *tag;int reject;} Mock;
static HRESULT STDMETHODCALLTYPE get(ID3D12GraphicsCommandList *cl,REFGUID key,UINT *bytes,void *out){
    Mock *m=(Mock *)cl;assert(!memcmp(key,&azlist_key,sizeof(GUID)));
    if(!m->tag)return DXGI_ERROR_NOT_FOUND;
    assert(*bytes>=sizeof(m->tag));*bytes=sizeof(m->tag);
    *(IUnknown **)out=m->tag;m->tag->lpVtbl->AddRef(m->tag);return S_OK;
}
static HRESULT STDMETHODCALLTYPE put(ID3D12GraphicsCommandList *cl,REFGUID key,const IUnknown *u){
    Mock *m=(Mock *)cl;assert(!memcmp(key,&azlist_key,sizeof(GUID)));
    if(m->reject)return E_FAIL;
    assert(!m->tag);m->tag=(IUnknown *)u;m->tag->lpVtbl->AddRef(m->tag);return S_OK;
}
static ID3D12GraphicsCommandListVtbl vtbl={.GetPrivateData=get,.SetPrivateDataInterface=put};
static void retire(Mock *m){
    assert(m->tag);IUnknown *u=m->tag;m->tag=NULL;u->lpVtbl->Release(u);
}
static void test_warp(void){
    /* Never let the adjacent built game proxy instrument its own test. */
    wchar_t actual[MAX_PATH],expected[MAX_PATH];
    assert(GetModuleFileNameW(GetModuleHandleW(L"dxgi.dll"),actual,MAX_PATH)>0);
    UINT n=GetSystemDirectoryW(expected,MAX_PATH);
    assert(n>0&&n+10<MAX_PATH);
    wcscat(expected,L"\\dxgi.dll");
    assert(!_wcsicmp(actual,expected));
    IDXGIFactory4 *factory=NULL;IDXGIAdapter *adapter=NULL;ID3D12Device *dev=NULL;
    ID3D12CommandAllocator *alloc=NULL;
    assert(SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory4,(void **)&factory))&&factory);
    assert(SUCCEEDED(IDXGIFactory4_EnumWarpAdapter(factory,&IID_IDXGIAdapter,(void **)&adapter))&&adapter);
    assert(SUCCEEDED(D3D12CreateDevice((IUnknown *)adapter,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,(void **)&dev))&&dev);
    assert(SUCCEEDED(ID3D12Device_CreateCommandAllocator(dev,D3D12_COMMAND_LIST_TYPE_DIRECT,&IID_ID3D12CommandAllocator,(void **)&alloc))&&alloc);
    /* No native submission or GPU wait; test actual D3D12 COM private-data
       lifetime, including churn beyond the physical metadata capacity. */
    for(unsigned i=0;i<AZLIST_CAPACITY+8;++i){
        ID3D12GraphicsCommandList *cl=NULL;
        assert(SUCCEEDED(ID3D12Device_CreateCommandList(dev,0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc,NULL,&IID_ID3D12GraphicsCommandList,(void **)&cl))&&cl);
        ListState *s=azlist_attach(cl);assert(s&&!s->recording&&!s->pso);
        s->recording=i+1;assert(state_for(cl)==s&&azlist_attach(cl)==s);
        assert(SUCCEEDED(ID3D12GraphicsCommandList_Close(cl)));
        LONG64 prior=InterlockedCompareExchange64(&azlist_retire_serial,0,0);
        ID3D12GraphicsCommandList_Release(cl);
        assert(InterlockedCompareExchange64(&azlist_retire_serial,0,0)>prior);
        assert(SUCCEEDED(ID3D12CommandAllocator_Reset(alloc)));
    }
    ID3D12GraphicsCommandList *foreign=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateCommandList(dev,0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc,NULL,&IID_ID3D12GraphicsCommandList,(void **)&foreign)));
    uintptr_t raw=1;
    assert(SUCCEEDED(ID3D12GraphicsCommandList_SetPrivateData(foreign,&azlist_key,sizeof(raw),&raw)));
    assert(!azlist_attach(foreign)&&!state_for(foreign));
    assert(SUCCEEDED(ID3D12GraphicsCommandList_SetPrivateData(foreign,&azlist_key,0,NULL)));
    assert(SUCCEEDED(ID3D12GraphicsCommandList_Close(foreign)));
    ID3D12GraphicsCommandList_Release(foreign);
    assert(SUCCEEDED(ID3D12CommandAllocator_Reset(alloc)));
    ID3D12CommandAllocator_Release(alloc);ID3D12Device_Release(dev);
    IDXGIAdapter_Release(adapter);IDXGIFactory4_Release(factory);
    puts("real WARP command-list lifetime PASS");
}


int main(void){
    Mock m[AZLIST_CAPACITY+2]={0};
    for(unsigned i=0;i<AZLIST_CAPACITY+2;++i)m[i].iface.lpVtbl=&vtbl;
    assert(!state_for(&m[0].iface));
    for(unsigned i=0;i<AZLIST_CAPACITY;++i){
        ListState *s=azlist_attach(&m[i].iface);assert(s);s->recording=i+1;s->pso=0x123;
    }
    /* More than 16 colliding live entries: no victim eviction, no reset. */
    assert(!azlist_attach(&m[AZLIST_CAPACITY].iface));
    for(unsigned i=0;i<AZLIST_CAPACITY;++i){
        ListState *s=state_for(&m[i].iface);assert(s&&s->recording==i+1&&s->pso==0x123);
        assert(azlist_attach(&m[i].iface)==s);
    }
    /* Shared private-data identity cannot create a second recording alias. */
    m[AZLIST_CAPACITY].tag=m[1].tag;
    assert(!azlist_attach(&m[AZLIST_CAPACITY].iface));m[AZLIST_CAPACITY].tag=NULL;
    ListState *old=state_for(&m[0].iface);assert(old&&old->recording==1);
    retire(&m[0]);assert(!state_for(&m[0].iface));
    ListState *fresh=azlist_attach(&m[AZLIST_CAPACITY].iface);
    assert(fresh&&fresh->list==&m[AZLIST_CAPACITY].iface&&!fresh->recording&&!fresh->pso);
    assert(!state_for(&m[0].iface)); /* old TLS/address cannot authorize reuse */
    retire(&m[1]);m[1].reject=1;assert(!azlist_attach(&m[1].iface));assert(!state_for(&m[1].iface));
    m[1].reject=0;fresh=azlist_attach(&m[1].iface);assert(fresh&&!fresh->recording&&!fresh->pso);
    for(unsigned i=2;i<AZLIST_CAPACITY;++i)assert(state_for(&m[i].iface)->recording==i+1);
    for(unsigned i=1;i<=AZLIST_CAPACITY;++i)retire(&m[i]);
    puts("list-state lifetime registry PASS");test_warp();return 0;
}
