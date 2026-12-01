// Synthetic D3D12/WARP only: a producer may be gated by the present queue.
// Exercise the exact readiness policy compiled into the live bridge.
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstdio>
#include <stdexcept>
#include "../bridge/streamline_queue_ready.h"
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("D3D12/DXGI call failed"); }
static void expect(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Event { HANDLE h=CreateEventW(nullptr,FALSE,FALSE,nullptr); ~Event(){if(h)CloseHandle(h);} };
static void completed(ID3D12Fence *f, UINT64 value, HANDLE event){
    check(f->SetEventOnCompletion(value,event));
    expect(WaitForSingleObject(event,5000)==WAIT_OBJECT_0,"Synthetic fence timeout");
    expect(f->GetCompletedValue()!=UINT64_MAX&&f->GetCompletedValue()>=value,"Fence failed");
}
int main() try {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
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
    puts("PASS WARP nonblocking readiness, cyclic dependency avoidance, independent monotonic queue fences");
    return 0;
} catch(const std::exception &e) { puts(e.what()); return 1; }
