// Synthetic D3D12: a producer may be gated by the present queue.
// Exercise the exact readiness policy compiled into the live bridge.
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include "../bridge/streamline_queue_ready.h"
#include "../bridge/streamline_menu_gate.h"
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D12/DXGI call failed"); }
static void expect(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Event { HANDLE h=CreateEventW(nullptr,FALSE,FALSE,nullptr); ~Event(){if(h)CloseHandle(h);} };
static void completed(ID3D12Fence *f, UINT64 value, HANDLE event){
    check(f->SetEventOnCompletion(value,event));
    expect(WaitForSingleObject(event,5000)==WAIT_OBJECT_0,"Synthetic fence timeout");
    expect(f->GetCompletedValue()!=UINT64_MAX&&f->GetCompletedValue()>=value,"Fence failed");
}
int main(int argc,char **argv) try {
    const bool hardware=argc==2&&!std::strcmp(argv[1],"--hardware");
    expect(argc==1||hardware,"Usage: test_fg_queue_ready_warp.exe [--hardware]");
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> device;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    DXGI_ADAPTER_DESC1 adapter_desc{};
    if(hardware){
        for(UINT i=0;;++i){
            ComPtr<IDXGIAdapter1> candidate;
            auto hr=factory->EnumAdapters1(i,&candidate);
            if(hr==DXGI_ERROR_NOT_FOUND)break;
            check(hr);
            check(candidate->GetDesc1(&adapter_desc));
            if(adapter_desc.VendorId==0x10de&&!(adapter_desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)&&
               std::wcsstr(adapter_desc.Description,L"RTX 4080")){
                adapter=candidate;break;
            }
        }
        expect(bool(adapter),"RTX 4080 unavailable");
    }else check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
    check(adapter->GetDesc1(&adapter_desc));
    std::printf("Adapter: %ls\n",adapter_desc.Description);
    check(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)));
    D3D12_COMMAND_QUEUE_DESC desc{};
    ComPtr<ID3D12CommandQueue> producer,present;
    check(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&producer)));
    check(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&present)));
    ComPtr<ID3D12Fence> gate,ready;
    check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&gate)));
    check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&ready)));
    Event event; expect(event.h!=nullptr,"CreateEvent failed");
    for(UINT64 n=1;n<=16;++n){
        check(producer->Wait(gate.Get(),n));
        check(producer->Signal(ready.Get(),n));
        auto before=ready->GetCompletedValue();
        // Evaluate before releasing gate; never enqueue a reverse wait.
        bool cross=azfg::submitted_ready(true,false,before,n);
        bool same=azfg::submitted_ready(true,true,before,n);
        // This Signal is ordinary synthetic queue work, not a game fence.
        check(present->Signal(gate.Get(),n));
        completed(ready.Get(),n,event.h);
        expect(!cross,"Accepted a future cross-queue producer");
        expect(same,"Rejected already submitted same-queue order");
        expect(azfg::submitted_ready(true,false,ready->GetCompletedValue(),n),"Rejected completed producer");
        expect(azfg::submitted_ready(true,false,ready->GetCompletedValue(),1),"Timeline did not cover older values");
    }
    expect(!azfg::submitted_ready(true,true,UINT64_MAX,1),"Device removed accepted");
    expect(!azfg::submitted_ready(false,true,0,1),"Absent fence accepted");
    puts("PASS nonblocking readiness, cyclic dependency avoidance, independent monotonic queue fences");

    azmenu::Gate menu;
    menu.configure(1000);
    menu.suspend(3,100);
    for(UINT64 i=0;i<8;++i){
        expect(menu.native_final(3,200+i,101+i,1000+i*30,101+i,true),"Native warmup");
        expect(menu.candidate(3,200+i,101+i,1001+i*30,false,101+i)==(i==7),"Warmup qualification");
    }
    menu.tagged();
    expect(menu.native_final(3,208,109,1240,109,true),"Late Final recording");
    check(producer->Wait(gate.Get(),17));
    check(producer->Signal(ready.Get(),17));
    expect(azfg::submitted_pending(true,ready->GetCompletedValue(),17),"Submitted Final was not pending");
    expect(menu.miss_input(3,1241,109)&&!menu.active,"Pending Final did not suspend history");
    check(present->Signal(gate.Get(),17));
    completed(ready.Get(),17,event.h);
    expect(!azfg::submitted_pending(true,ready->GetCompletedValue(),17),"Completed Final still pending");
    expect(!menu.candidate(3,208,109,1242,false,109),"Cutoff accepted delayed Final");

    expect(menu.native_final(3,209,110,1270,110,true),"First fresh Final recording");
    check(producer->Signal(ready.Get(),18));
    completed(ready.Get(),18,event.h);
    expect(!menu.candidate(3,209,110,1271,false,110),"One fresh Final restarted FG");
    expect(menu.native_final(3,210,111,1300,111,true),"Second fresh Final recording");
    check(producer->Wait(gate.Get(),18));
    check(producer->Signal(ready.Get(),19));
    expect(azfg::submitted_pending(true,ready->GetCompletedValue(),19),"Second Final completed before release");
    check(present->Signal(gate.Get(),18));
    completed(ready.Get(),19,event.h);
    expect(menu.candidate(3,210,111,1301,false,111),"Two fresh completed Finals did not qualify");
    expect(!azfg::submitted_pending(false,0,1),"Missing fence treated as pending");
    expect(!azfg::submitted_pending(true,UINT64_MAX,1),"Device removal treated as pending");
    puts("PASS submitted pending Final, cutoff exclusion and two fresh completed inputs");
    return 0;
} catch(const std::exception &e) { puts(e.what()); return 1; }
