#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <dxgi1_4.h>
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#define VT_SLOT(o,vt,f) ((void **)&((vt *)((o)->lpVtbl))->f)
static void log_msg(const char *fmt,...){(void)fmt;SetLastError(999);}
#include "../src/freeze_trace.inl"
static IDXGISwapChain1 *azsl_managed_chain,*azp_physical_chain;
static int azsl_d61_env(const wchar_t *name){wchar_t v[2];return GetEnvironmentVariableW(name,v,2)==1&&v[0]==L'1';}
static long long azvis_qpc(void){return azft_qpc();}
#include "../src/display_pacing_trace.inl"
static IDXGISwapChain2 native_obj,managed_obj;
static IDXGISwapChain2Vtbl native_vtable,managed_vtable;
static unsigned get_count,set_count,query_count;
static UINT last_latency;
static HANDLE STDMETHODCALLTYPE native_handle(IDXGISwapChain2 *sc){
    assert(sc==&native_obj&&GetLastError()==17);++get_count;SetLastError(31);
    return (HANDLE)(uintptr_t)0x76543210;
}
static HANDLE STDMETHODCALLTYPE managed_handle(IDXGISwapChain2 *sc){
    assert(sc==&managed_obj&&GetLastError()==17);
    return native_obj.lpVtbl->GetFrameLatencyWaitableObject(&native_obj);
}
static HRESULT STDMETHODCALLTYPE native_set(IDXGISwapChain2 *sc,UINT v){
    assert(sc==&native_obj&&GetLastError()==18);++set_count;last_latency=v;SetLastError(32);return S_FALSE;
}
static HRESULT STDMETHODCALLTYPE managed_set(IDXGISwapChain2 *sc,UINT v){
    assert(sc==&managed_obj&&GetLastError()==18);
    return native_obj.lpVtbl->SetMaximumFrameLatency(&native_obj,v);
}
static HRESULT STDMETHODCALLTYPE native_query(IDXGISwapChain2 *sc,UINT *v){
    assert(sc==&native_obj&&GetLastError()==19);++query_count;*v=last_latency;SetLastError(33);return S_OK;
}
static HRESULT STDMETHODCALLTYPE managed_query(IDXGISwapChain2 *sc,UINT *v){
    assert(sc==&managed_obj&&GetLastError()==19);
    return native_obj.lpVtbl->GetMaximumFrameLatency(&native_obj,v);
}
int main(void){
    native_vtable.GetFrameLatencyWaitableObject=native_handle;native_vtable.SetMaximumFrameLatency=native_set;native_vtable.GetMaximumFrameLatency=native_query;
    managed_vtable.GetFrameLatencyWaitableObject=managed_handle;managed_vtable.SetMaximumFrameLatency=managed_set;managed_vtable.GetMaximumFrameLatency=managed_query;
    native_obj.lpVtbl=&native_vtable;managed_obj.lpVtbl=&managed_vtable;
    azsl_managed_chain=(IDXGISwapChain1 *)&managed_obj;azp_physical_chain=(IDXGISwapChain1 *)&native_obj;
    assert(SetEnvironmentVariableW(L"FH2_DISPLAY_PACING_TRACE",L"0"));
    azlat_install((IDXGISwapChain1 *)&native_obj);assert(!azlat_count);
    assert(SetEnvironmentVariableW(L"FH2_FREEZE_TRACE",L"1"));
    assert(InitOnceExecuteOnce(&azft_once,azft_init_once,NULL,NULL));
    assert(azft_enabled());
    void *bridge=azft_bridge_begin(AZFT_SDK_CORE,NULL,NULL,NULL,0,0,0,0);assert(bridge);azft_bridge_end(bridge,S_OK);
    azlat_install_view(&native_obj);azlat_install_view(&managed_obj);azlat_install_view(&managed_obj);
    assert(azlat_count==6);
    SetLastError(17);HANDLE h=managed_obj.lpVtbl->GetFrameLatencyWaitableObject(&managed_obj);
    assert(h==(HANDLE)(uintptr_t)0x76543210&&GetLastError()==31&&get_count==1);
    SetLastError(18);HRESULT hr=managed_obj.lpVtbl->SetMaximumFrameLatency(&managed_obj,3);
    assert(hr==S_FALSE&&GetLastError()==32&&set_count==1&&last_latency==3);
    UINT value=0;SetLastError(19);hr=managed_obj.lpVtbl->GetMaximumFrameLatency(&managed_obj,&value);
    assert(hr==S_OK&&GetLastError()==33&&value==3&&query_count==1);
    unsigned kinds[3]={0};uint64_t outer=0,inner_parent=0;
    for(unsigned i=0;i<AZFT_HISTORY_CAP;++i){
        const AzftEntry *e=&azft_map->history[i];
        if(e->state!=AZFT_PUBLISHED||e->kind<AZFT_DXGI_GET_WAITABLE||e->kind>AZFT_DXGI_GET_LATENCY)continue;
        ++kinds[e->kind-AZFT_DXGI_GET_WAITABLE];
        if(e->kind==AZFT_DXGI_GET_WAITABLE){
            assert(e->value==(uintptr_t)h);
            if(e->resolve==1)outer=e->recording;
            if(e->resolve==2)inner_parent=e->context;
        }else assert(e->value==3);
    }
    assert(outer&&outer==inner_parent&&kinds[0]==2&&kinds[1]==2&&kinds[2]==2);
    assert(azlat_parent==0);
    puts("PASS: optional latency observer, nested exact forwarding, return/LastError preservation, ring parent/role/results");
    return 0;
}
