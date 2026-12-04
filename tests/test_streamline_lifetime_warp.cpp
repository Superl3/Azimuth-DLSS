// Exercise the actual sidecar implementation, not a copied model.
// No Streamline DLL/NGX/game is loaded. WARP supplies D3D12 COM objects.
#include "../bridge/streamline_live.cpp"
#include <cassert>
int main(){
    ComPtr<IDXGIFactory4> factory;ComPtr<IDXGIAdapter> adapter;
    assert(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    assert(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
    assert(SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device))));
    D3D12_COMMAND_QUEUE_DESC qd{};qd.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue,other;
    assert(SUCCEEDED(device->CreateCommandQueue(&qd,IID_PPV_ARGS(&queue))));
    assert(SUCCEEDED(device->CreateCommandQueue(&qd,IID_PPV_ARGS(&other))));
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    assert(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator))));
    assert(SUCCEEDED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&list))));
    ComPtr<ID3D12Fence> f;
    assert(SUCCEEDED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&f))));
    // Old generation work is invalid for tagging, not nonexistent GPU work.
    Packet stale{};stale.id=1;stale.gen=2;stale.core.record=10;
    assert(begin_stage_submit(stale,&stale.core,10,queue.Get(),3));
    assert(stale.bad&&!stale.quarantined&&stale.core.submitted);
    stale.core.retired=true;
    assert(!stale.core.safe()); // Execute in progress or Signal not yet published
    stale.core.fence={f,0};assert(!stale.core.safe());
    stale.core.fence={f,2};
    assert(SUCCEEDED(f->Signal(1)));assert(!stale.core.safe());
    assert(SUCCEEDED(f->Signal(2)));assert(stale.core.safe());
    // A repeat on another queue cannot overwrite the first fence or queue.
    assert(!begin_stage_submit(stale,&stale.core,10,other.Get(),3));
    assert(stale.quarantined&&stale.core.queue==queue.Get()&&stale.core.fence.value==2);
    // A proven abandoned recording drops all its assumed output states,
    // including the deferred owned-color clone and proxy-private source.
    auto &p=ring[0];p.id=2;p.final.record=record(list.Get()).id;
    p.hud_initialized=p.owned_color_initialized=true;p.owned_source=44;
    assert(make_texture(device.Get(),p.hud,16,16,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_STATE_COPY_DEST));
    assert(make_texture(device.Get(),p.owned_color,16,16,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_STATE_COPY_DEST));
    p.final_source=p.hud;
    assert(SUCCEEDED(list->Close()));assert(SUCCEEDED(list->Reset(allocator.Get(),nullptr)));
    retire(list.Get());
    assert(p.bad&&p.final.safe()&&!p.hud&&!p.owned_color&&!p.final_source&&!p.hud_initialized&&!p.owned_color_initialized&&!p.owned_source);
    // Source lifetime ends at the completed native clone, not SDK consumption.
    Packet source{};source.id=7;source.final.record=24;source.final.submitted=source.final.retired=true;
    source.final.fence={f,3};source.tagged=true;
    assert(make_texture(device.Get(),source.final_source,16,16,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_STATE_COPY_DEST));
    assert(!packet_stages_safe(source)&&source.final_source);
    assert(SUCCEEDED(f->Signal(3)));assert(packet_stages_safe(source)&&!source.final_source&&source.tagged);
    // An ambiguous submission cannot be made safe by successful Reset.
    auto &ambiguous=ring[1];ambiguous.id=3;ambiguous.bad=ambiguous.quarantined=true;
    ambiguous.final.record=record(list.Get()).id;
    assert(make_texture(device.Get(),ambiguous.hud,16,16,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_STATE_COPY_DEST));
    ambiguous.final_source=ambiguous.hud;
    assert(SUCCEEDED(list->Close()));assert(SUCCEEDED(list->Reset(allocator.Get(),nullptr)));
    retire(list.Get());assert(ambiguous.hud&&ambiguous.final_source&&ambiguous.quarantined);
    // Pending/removed completion is never promoted. No GPU wait is introduced.
    Stage pending{};pending.record=22;pending.submitted=pending.retired=true;
    pending.fence={f,4};assert(!pending.safe());
    assert(SUCCEEDED(list->Close()));
    puts("PASS: actual Streamline Stage/Packet WARP lifetime, stale generation, repeat, abandonment, quarantine");
}
