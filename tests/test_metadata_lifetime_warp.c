/* Actual D3D12 COM ABI and destruction, not a game or GPU submission test. */
#define COBJMACROS
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "../src/sr_metadata_lifetime.h"

int main(void){
    wchar_t actual[MAX_PATH],expected[MAX_PATH];
    assert(GetModuleFileNameW(GetModuleHandleW(L"dxgi.dll"),actual,MAX_PATH)>0);
    UINT n=GetSystemDirectoryW(expected,MAX_PATH);
    assert(n&&n+10<MAX_PATH);wcscat(expected,L"\\dxgi.dll");
    assert(!_wcsicmp(actual,expected));
    IDXGIFactory4 *factory=NULL;IDXGIAdapter *adapter=NULL;ID3D12Device *dev=NULL;
    assert(SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory4,(void **)&factory)));
    assert(SUCCEEDED(IDXGIFactory4_EnumWarpAdapter(factory,&IID_IDXGIAdapter,(void **)&adapter)));
    assert(SUCCEEDED(D3D12CreateDevice((IUnknown *)adapter,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,(void **)&dev)));
    D3D12_ROOT_SIGNATURE_DESC rd={0};ID3DBlob *blob=NULL,*err=NULL;
    assert(SUCCEEDED(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&err))&&blob);
    if(err)ID3D10Blob_Release(err);
    D3D12_DESCRIPTOR_HEAP_DESC hd={0};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.NumDescriptors=8;
    uint64_t previous=0;
    for(unsigned i=0;i<600;++i){
        ID3D12DescriptorHeap *heap=NULL;ID3D12RootSignature *root=NULL;
        assert(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(dev,&hd,&IID_ID3D12DescriptorHeap,(void **)&heap)));
        assert(SUCCEEDED(ID3D12Device_CreateRootSignature(dev,0,ID3D10Blob_GetBufferPointer(blob),ID3D10Blob_GetBufferSize(blob),&IID_ID3D12RootSignature,(void **)&root)));
        AzmetaLife *h=azmeta_heap_attach(heap),*r=azmeta_root_attach(root);
        assert(h&&r&&h->id>previous&&r->id>h->id&&azmeta_live(h)&&azmeta_live(r));
        previous=r->id;
        /* A repeated private-key attachment cannot replace a live token. */
        assert(!azmeta_heap_attach(heap)&&!azmeta_root_attach(root));
        assert(azmeta_live(h)&&azmeta_live(r));
        ID3D12DescriptorHeap_Release(heap);ID3D12RootSignature_Release(root);
        assert(!azmeta_live(h)&&!azmeta_live(r));azmeta_drop(h);azmeta_drop(r);
    }
    /* Private data can be raw bytes, not IUnknown. Reject without
       dereferencing them or changing the object's private record. */
    ID3D12DescriptorHeap *foreign=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(dev,&hd,&IID_ID3D12DescriptorHeap,(void **)&foreign)));
    uintptr_t raw=1,got=0;UINT bytes=sizeof(got);
    assert(SUCCEEDED(ID3D12DescriptorHeap_SetPrivateData(foreign,&azmeta_key,sizeof(raw),&raw)));
    assert(!azmeta_heap_attach(foreign));
    assert(SUCCEEDED(ID3D12DescriptorHeap_GetPrivateData(foreign,&azmeta_key,&bytes,&got))&&bytes==sizeof(got)&&got==raw);
    ID3D12DescriptorHeap_Release(foreign);
    assert(InterlockedCompareExchange64(&azmeta_retired,0,0)==1200);
    ID3D10Blob_Release(blob);ID3D12Device_Release(dev);IDXGIAdapter_Release(adapter);IDXGIFactory4_Release(factory);
    puts("PASS: real D3D12 WARP heap/root lifetime, 1200 retirements, duplicate and raw private-data rejection");
    return 0;
}
