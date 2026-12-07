/* Real D3D12 WARP test, isolated from the adjacent product proxy.
   GPU fences gate execution so the producer is provably incomplete at
   consumer recording and submission. Reuse the same command-list COM
   identity with a different allocator and recording. Check actual bytes. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>
#include "../src/preview_batch_policy.h"

static void fence_wait(ID3D12Fence *f,UINT64 value){
    HANDLE event=CreateEventW(NULL,FALSE,FALSE,NULL);assert(event);
    assert(SUCCEEDED(ID3D12Fence_SetEventOnCompletion(f,value,event)));
    assert(WaitForSingleObject(event,10000)==WAIT_OBJECT_0);
    UINT64 got=ID3D12Fence_GetCompletedValue(f);
    assert(got!=UINT64_MAX&&got>=value);CloseHandle(event);
}
static ID3D12Fence *make_fence(ID3D12Device *dev){
    ID3D12Fence *f=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateFence(dev,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&f))&&f);
    return f;
}
static ID3D12Resource *buffer(ID3D12Device *dev,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state){
    D3D12_HEAP_PROPERTIES heap={0};heap.Type=type;heap.CreationNodeMask=heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d={0};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=256;
    d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *res=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateCommittedResource(dev,&heap,D3D12_HEAP_FLAG_NONE,&d,state,NULL,
        &IID_ID3D12Resource,(void **)&res))&&res);
    return res;
}
static ID3D12CommandQueue *queue(ID3D12Device *dev){
    D3D12_COMMAND_QUEUE_DESC d={0};d.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue *q=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateCommandQueue(dev,&d,&IID_ID3D12CommandQueue,(void **)&q))&&q);
    return q;
}
static ID3D12CommandAllocator *allocator(ID3D12Device *dev){
    ID3D12CommandAllocator *a=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateCommandAllocator(dev,D3D12_COMMAND_LIST_TYPE_DIRECT,
        &IID_ID3D12CommandAllocator,(void **)&a))&&a);return a;
}
static void run_case(ID3D12Device *dev,ID3D12CommandQueue *producer,ID3D12CommandQueue *consumer,
        ID3D12Fence *producer_fence,UINT64 value,int expected_order){
    ID3D12Fence *gate=make_fence(dev),*consumer_gate=make_fence(dev),*done=make_fence(dev);
    ID3D12Resource *upload=buffer(dev,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    ID3D12Resource *private_output=buffer(dev,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *readback=buffer(dev,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
    uint32_t *mapped=NULL;D3D12_RANGE none={0,0},all={0,256};
    assert(SUCCEEDED(ID3D12Resource_Map(upload,0,&none,(void **)&mapped))&&mapped);
    for(unsigned i=0;i<64;++i)mapped[i]=(uint32_t)(0x12345678u+value*257u+i);
    ID3D12Resource_Unmap(upload,0,&all);
    ID3D12CommandAllocator *pa=allocator(dev),*ca=allocator(dev);
    ID3D12GraphicsCommandList *cl=NULL;
    assert(SUCCEEDED(ID3D12Device_CreateCommandList(dev,0,D3D12_COMMAND_LIST_TYPE_DIRECT,pa,NULL,
        &IID_ID3D12GraphicsCommandList,(void **)&cl))&&cl);
    AzpvBatchLife p={PV_RECORDED,1},c={PV_RECORDED,1};
    ID3D12GraphicsCommandList_CopyBufferRegion(cl,private_output,0,upload,0,256);
    D3D12_RESOURCE_BARRIER b={0};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource=private_output;b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore=D3D12_RESOURCE_STATE_COPY_DEST;b.Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(cl,1,&b);
    assert(SUCCEEDED(ID3D12GraphicsCommandList_Close(cl)));
    assert(SUCCEEDED(ID3D12CommandQueue_Wait(producer,gate,1)));
    ID3D12CommandList *lists[]={(ID3D12CommandList *)cl};
    assert(azpv_begin_submit(&p,1));
    ID3D12CommandQueue_ExecuteCommandLists(producer,1,lists);
    HRESULT hr=ID3D12CommandQueue_Signal(producer,producer_fence,value);
    azpv_finish_submit(&p,SUCCEEDED(hr));assert(SUCCEEDED(hr)&&p.state==PV_SUBMITTED);
    assert(ID3D12Fence_GetCompletedValue(producer_fence)==value-1);
    /* The producer recording is retired, NOT execution-complete. A second
       allocator is required; the original allocator and resources stay alive. */
    assert(SUCCEEDED(ID3D12GraphicsCommandList_Reset(cl,ca,NULL)));
    azpv_on_reset(&p);assert(!p.current);
    assert(!azpv_source_ready(p,5023,5025,1,azpv_fence_complete(
        ID3D12Fence_GetCompletedValue(producer_fence),value)));
    ID3D12CommandQueue_AddRef(producer); /* pin exact submitted identity */
    assert(azpv_source_queue_order(p,0,5023,5025,1,1,1,1));
    ID3D12GraphicsCommandList_CopyBufferRegion(cl,readback,0,private_output,0,256);
    assert(SUCCEEDED(ID3D12GraphicsCommandList_Close(cl)));
    int order=azpv_submit_order(ID3D12Fence_GetCompletedValue(producer_fence),value,
        (uintptr_t)producer,(uintptr_t)consumer,p.state==PV_SUBMITTED&&!p.current);
    assert(order==expected_order);
    if(order==PV_ORDER_WAIT)assert(SUCCEEDED(ID3D12CommandQueue_Wait(consumer,producer_fence,value)));
    assert(SUCCEEDED(ID3D12CommandQueue_Wait(consumer,consumer_gate,1)));
    assert(azpv_begin_submit(&c,1));
    ID3D12CommandQueue_ExecuteCommandLists(consumer,1,lists);
    hr=ID3D12CommandQueue_Signal(consumer,done,1);
    azpv_finish_submit(&c,SUCCEEDED(hr));assert(SUCCEEDED(hr)&&c.state==PV_SUBMITTED);
    assert(ID3D12Fence_GetCompletedValue(producer_fence)==value-1);
    assert(ID3D12Fence_GetCompletedValue(done)==0);
    /* Complete producer first, prove this is insufficient to reclaim group.
       Consumer still waits for its own gate and exact completion fence. */
    assert(SUCCEEDED(ID3D12Fence_Signal(gate,1)));fence_wait(producer_fence,value);
    assert(azpv_can_retire(p,1)&&!azpv_can_retire(c,0));
    assert(ID3D12Fence_GetCompletedValue(done)==0);
    assert(SUCCEEDED(ID3D12Fence_Signal(consumer_gate,1)));fence_wait(done,1);
    assert(SUCCEEDED(ID3D12Device_GetDeviceRemovedReason(dev)));
    assert(SUCCEEDED(ID3D12GraphicsCommandList_Reset(cl,ca,NULL)));azpv_on_reset(&c);
    assert(azpv_can_retire(c,azpv_fence_complete(ID3D12Fence_GetCompletedValue(done),1)));
    assert(SUCCEEDED(ID3D12GraphicsCommandList_Close(cl)));
    assert(SUCCEEDED(ID3D12Resource_Map(readback,0,&all,(void **)&mapped))&&mapped);
    for(unsigned i=0;i<64;++i)assert(mapped[i]==(uint32_t)(0x12345678u+value*257u+i));
    ID3D12Resource_Unmap(readback,0,&none);
    ID3D12GraphicsCommandList_Release(cl);ID3D12CommandAllocator_Release(pa);ID3D12CommandAllocator_Release(ca);
    ID3D12Resource_Release(readback);ID3D12Resource_Release(private_output);ID3D12Resource_Release(upload);
    ID3D12Fence_Release(gate);ID3D12Fence_Release(consumer_gate);ID3D12Fence_Release(done);
    ID3D12CommandQueue_Release(producer);
    printf("PASS WARP %s value=%llu bytes=256 exact recording reset, no early reclaim\n",
        order==PV_ORDER_SAME_QUEUE?"same queue / no dependency Wait":"cross queue / explicit dependency Wait",
        (unsigned long long)value);
}
int main(void){
    IDXGIFactory4 *factory=NULL;IDXGIAdapter *adapter=NULL;ID3D12Device *dev=NULL;
    assert(SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory4,(void **)&factory))&&factory);
    wchar_t actual[MAX_PATH],expected[MAX_PATH];
    assert(GetModuleFileNameW(GetModuleHandleW(L"dxgi.dll"),actual,MAX_PATH)>0);
    UINT n=GetSystemDirectoryW(expected,MAX_PATH);assert(n>0&&n+10<MAX_PATH);
    wcscat(expected,L"\\dxgi.dll");assert(!_wcsicmp(actual,expected));
    assert(SUCCEEDED(IDXGIFactory4_EnumWarpAdapter(factory,&IID_IDXGIAdapter,(void **)&adapter))&&adapter);
    assert(SUCCEEDED(D3D12CreateDevice((IUnknown *)adapter,D3D_FEATURE_LEVEL_11_0,
        &IID_ID3D12Device,(void **)&dev))&&dev);
    ID3D12CommandQueue *a=queue(dev),*b=queue(dev);ID3D12Fence *f=make_fence(dev);
    run_case(dev,a,a,f,1,PV_ORDER_SAME_QUEUE);
    run_case(dev,a,b,f,2,PV_ORDER_WAIT);
    ID3D12Fence_Release(f);ID3D12CommandQueue_Release(a);ID3D12CommandQueue_Release(b);
    ID3D12Device_Release(dev);IDXGIAdapter_Release(adapter);IDXGIFactory4_Release(factory);
    return 0;
}
