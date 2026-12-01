// Standalone D11 synthetic D3D12 owned-frame prototype. No game DLL is loaded.
// The logical Present is a model, NOT IDXGISwapChain::Present. --present
// uses a real standalone two-buffer DXGI swapchain on a test HWND.
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <deque>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include "owned_gpu_policy.h"
using Microsoft::WRL::ComPtr;
using namespace azowned;
using Clock=std::chrono::steady_clock;
constexpr unsigned plane_count=5,slot_count=4,logical_count=3,source_count=2;
constexpr DXGI_FORMAT color_format=DXGI_FORMAT_R10G10B10A2_UNORM;
constexpr UINT swap_flags=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
enum class Mode{copy,producer};
const char *mode_name(Mode m){return m==Mode::copy?"copy":"producer";}
static_assert(DXGI_PRESENT_TEST==1);
void need(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
void check(HRESULT hr,const char *where){
    if(FAILED(hr)){
        std::fprintf(stderr,"D11_HRESULT where=%s hr=0x%08lx\n",where,(unsigned long)hr);
        throw std::runtime_error(where);
    }
}
Id qpc(){LARGE_INTEGER q{};QueryPerformanceCounter(&q);return static_cast<Id>(q.QuadPart);}
unsigned long long ull(Id x){return static_cast<unsigned long long>(x);}
Id fence_value(ID3D12Fence *f){
    need(f!=nullptr,"missing private fence");
    Id v=f->GetCompletedValue();
    if(v==removed)throw std::runtime_error("DEVICE_REMOVED_FENCE");
    return v;
}
struct Plane {
    D3D12_RESOURCE_DESC desc{};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows=0;UINT64 row_bytes=0,total=0;
    bool buffer=false;
};
D3D12_RESOURCE_DESC buffer_desc(UINT64 size){
    D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width=size;d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;
    d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;return d;
}
Plane plane(ID3D12Device *dev,unsigned width,unsigned height,unsigned i){
    Plane p;
    if(i==4){p.buffer=true;p.desc=buffer_desc(256);p.rows=1;p.row_bytes=p.total=256;return p;}
    p.desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    p.desc.Width=i<2?width:width/2;p.desc.Height=i<2?height:height/2;
    p.desc.DepthOrArraySize=1;p.desc.MipLevels=1;p.desc.SampleDesc.Count=1;
    p.desc.Format=i<2?color_format:(i==2?DXGI_FORMAT_R32_FLOAT:DXGI_FORMAT_R16G16_FLOAT);
    p.desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
    dev->GetCopyableFootprints(&p.desc,0,1,0,&p.fp,&p.rows,&p.row_bytes,&p.total);
    need(p.total&&p.total!=UINT64_MAX&&p.row_bytes==p.desc.Width*4,"invalid texture footprint");
    return p;
}
ComPtr<ID3D12Resource> resource(ID3D12Device *dev,D3D12_RESOURCE_DESC d,D3D12_HEAP_TYPE type,D3D12_RESOURCE_STATES state){
    D3D12_HEAP_PROPERTIES heap{};heap.Type=type;heap.CreationNodeMask=heap.VisibleNodeMask=1;
    ComPtr<ID3D12Resource> r;
    check(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,state,nullptr,IID_PPV_ARGS(&r)),"CreateCommittedResource");
    return r;
}
ComPtr<ID3D12Resource> staging(ID3D12Device *dev,const Plane &p,bool upload){
    return resource(dev,buffer_desc(p.total),upload?D3D12_HEAP_TYPE_UPLOAD:D3D12_HEAP_TYPE_READBACK,
        upload?D3D12_RESOURCE_STATE_GENERIC_READ:D3D12_RESOURCE_STATE_COPY_DEST);
}
void barrier(ID3D12GraphicsCommandList *l,ID3D12Resource *r,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES b){
    if(a==b)return;
    D3D12_RESOURCE_BARRIER x{};x.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    x.Transition.pResource=r;x.Transition.StateBefore=a;x.Transition.StateAfter=b;
    x.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;l->ResourceBarrier(1,&x);
}
D3D12_TEXTURE_COPY_LOCATION texture_location(ID3D12Resource *r){
    D3D12_TEXTURE_COPY_LOCATION x{};x.pResource=r;x.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;x.SubresourceIndex=0;return x;
}
D3D12_TEXTURE_COPY_LOCATION placed_location(ID3D12Resource *r,const Plane &p){
    D3D12_TEXTURE_COPY_LOCATION x{};x.pResource=r;x.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;x.PlacedFootprint=p.fp;return x;
}
// Shared sources and owned snapshots are committed, non-aliased resources.
// Every queue hands a resource off in COMMON; real swapchain PRESENT == COMMON.
void write_plane(ID3D12GraphicsCommandList *l,ID3D12Resource *dst,ID3D12Resource *src,const Plane &p){
    barrier(l,dst,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
    if(p.buffer)l->CopyBufferRegion(dst,0,src,0,p.row_bytes);
    else{auto d=texture_location(dst),s=placed_location(src,p);l->CopyTextureRegion(&d,0,0,0,&s,nullptr);}
    barrier(l,dst,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
}
void copy_plane(ID3D12GraphicsCommandList *l,ID3D12Resource *dst,ID3D12Resource *src){
    need(dst&&src&&dst!=src,"copy alias");
    auto a=dst->GetDesc(),b=src->GetDesc();
    need(a.Dimension==b.Dimension&&a.Width==b.Width&&a.Height==b.Height&&
        a.DepthOrArraySize==b.DepthOrArraySize&&a.MipLevels==b.MipLevels&&
        a.Format==b.Format&&a.SampleDesc.Count==b.SampleDesc.Count&&
        a.SampleDesc.Quality==b.SampleDesc.Quality&&a.Layout==b.Layout,"copy geometry/format mismatch");
    barrier(l,src,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
    barrier(l,dst,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
    l->CopyResource(dst,src);
    barrier(l,dst,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
    barrier(l,src,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
}
void read_plane(ID3D12GraphicsCommandList *l,ID3D12Resource *dst,ID3D12Resource *src,const Plane &p){
    barrier(l,src,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
    if(p.buffer)l->CopyBufferRegion(dst,0,src,0,p.row_bytes);
    else{auto d=placed_location(dst,p),s=texture_location(src);l->CopyTextureRegion(&d,0,0,0,&s,nullptr);}
    barrier(l,src,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
}
// Distinct per-frame, per-generation and per-plane patterns. The camera
// bytes exercise storage only, not the semantic validity of a camera matrix.
uint32_t pattern(Id gen,Id frame,unsigned plane_index,UINT64 word,bool overwrite){
    uint32_t x=static_cast<uint32_t>(frame)*0x9e3779b9u+static_cast<uint32_t>(gen)*0x85ebca6bu+
        (plane_index+1)*0x27d4eb2du+static_cast<uint32_t>(word)*0x165667b1u+(overwrite?0x5a5a5a5au:0u);
    x^=x>>16;x*=0x7feb352du;x^=x>>15;
    if(plane_index==2)return 0x3f000000u|(x&0x007fffffu);
    if(plane_index==3)return 0x38003800u|(x&0x03ff03ffu);
    return x;
}
void fill(ID3D12Resource *r,const Plane &p,Id gen,Id frame,unsigned i,bool overwrite){
    void *ptr=nullptr;D3D12_RANGE none{0,0};check(r->Map(0,&none,&ptr),"Map upload");
    auto *b=static_cast<unsigned char*>(ptr);
    std::memset(b,0,static_cast<size_t>(p.total));
    for(UINT y=0;y<p.rows;++y)for(UINT64 x=0;x<p.row_bytes/4;++x){
        uint32_t v=pattern(gen,frame,i,y*(p.row_bytes/4)+x,overwrite);
        auto offset=p.buffer?x*4:p.fp.Offset+static_cast<UINT64>(y)*p.fp.Footprint.RowPitch+x*4;
        std::memcpy(b+offset,&v,4);
    }
    D3D12_RANGE written{0,static_cast<SIZE_T>(p.total)};r->Unmap(0,&written);
}
Id hash_word(Id h,uint32_t v){for(unsigned j=0;j<4;++j){h^=(v>>(8*j))&255u;h*=1099511628211ull;}return h;}
Id verify(ID3D12Resource *r,const Plane &p,Id gen,Id frame,unsigned i,bool overwrite,const char *kind){
    void *ptr=nullptr;D3D12_RANGE range{0,static_cast<SIZE_T>(p.total)};check(r->Map(0,&range,&ptr),"Map readback");
    auto *b=static_cast<const unsigned char*>(ptr);Id hash=14695981039346656037ull,expected_hash=hash;bool good=true;
    for(UINT y=0;y<p.rows;++y)for(UINT64 x=0;x<p.row_bytes/4;++x){
        auto offset=p.buffer?x*4:p.fp.Offset+static_cast<UINT64>(y)*p.fp.Footprint.RowPitch+x*4;
        uint32_t v;std::memcpy(&v,b+offset,4);
        uint32_t e=pattern(gen,frame,i,y*(p.row_bytes/4)+x,overwrite);
        if(v!=e&&good){
            std::fprintf(stderr,"D11_HASH_MISMATCH kind=%s generation=%llu frame=%llu plane=%u word=%llu actual=%08x expected=%08x\n",
                kind,ull(gen),ull(frame),i,ull(y*(p.row_bytes/4)+x),v,e);
            good=false;
        }
        hash=hash_word(hash,v);expected_hash=hash_word(expected_hash,e);
    }
    D3D12_RANGE none{0,0};r->Unmap(0,&none);
    need(good&&hash==expected_hash,"GPU payload mismatch");return hash;
}
struct Cmd {
    ComPtr<ID3D12CommandAllocator> a;
    ComPtr<ID3D12GraphicsCommandList> l;
    void init(ID3D12Device *d){
        check(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&a)),"CreateCommandAllocator");
        check(d->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,a.Get(),nullptr,IID_PPV_ARGS(&l)),"CreateCommandList");
        check(l->Close(),"initial Close");
    }
    ID3D12GraphicsCommandList *begin(){check(a->Reset(),"Allocator Reset");check(l->Reset(a.Get(),nullptr),"List Reset");return l.Get();}
    void submit(ID3D12CommandQueue *q){check(l->Close(),"Close");ID3D12CommandList *lists[]{l.Get()};q->ExecuteCommandLists(1,lists);}
};
using Payload=std::array<ComPtr<ID3D12Resource>,plane_count>;
struct Slot {
    Lease lease;
    unsigned logical_index=0,source_index=0,physical_index=UINT_MAX;
    Payload owned,upload,overwrite_upload,read_owned,read_overwrite;
    ComPtr<ID3D12Resource> read_logical,read_physical,backbuffer;
    Cmd logical,produce,overwrite,output;
};
struct Options {bool hardware=false,present=false;unsigned frames=1024;std::string mode="both";};
struct Window {
    HWND hwnd=nullptr;
    ~Window(){if(hwnd&&IsWindow(hwnd))DestroyWindow(hwnd);}
    void create(){
        HINSTANCE instance=GetModuleHandleW(nullptr);WNDCLASSW wc{};
        wc.lpfnWndProc=DefWindowProcW;wc.hInstance=instance;wc.lpszClassName=L"AzimuthD11OwnedPrototype";
        if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)throw std::runtime_error("RegisterClass");
        hwnd=CreateWindowExW(0,wc.lpszClassName,L"Azimuth D11 standalone - no FG",
            WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,480,300,nullptr,nullptr,instance,nullptr);
        need(hwnd!=nullptr,"CreateWindow");ShowWindow(hwnd,SW_SHOW);UpdateWindow(hwnd);
    }
    void pump(){
        if(!hwnd)return;MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
        need(IsWindow(hwnd)!=FALSE,"test window closed");
    }
};
struct Rig {
    Options opt;Mode mode;
    Window window;
    ComPtr<IDXGIFactory4> factory;ComPtr<IDXGIAdapter1> adapter;ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> producer,copy,output;
    ComPtr<ID3D12Fence> produced,snapshot,copied,overwritten,consumed;
    ComPtr<IDXGISwapChain3> chain;HANDLE latency=nullptr;
    std::array<Plane,plane_count> specs{};
    std::array<Payload,source_count> sources{};
    std::array<ComPtr<ID3D12Resource>,logical_count> logical{};
    std::array<Slot,slot_count> slots{};
    std::array<Id,logical_count> logical_busy{};
    std::array<Id,2> physical_busy{};
    std::deque<unsigned> pending;
    unsigned width=64,height=32;
    Id generation=1,next_frame=0,serial=0,last_output=0,last_retired=0,last_producer_signal=0;
    unsigned logical_returns=0,verified=0,presents=0,discards=0,stale_rejects=0,test_presents=0,peak_slots=0;
    Id backpressure=0,combined_hash=14695981039346656037ull;
    bool pq_set=false;
    Rig(const Options &o,Mode m):opt(o),mode(m){}
    ~Rig(){if(latency)CloseHandle(latency);}
    void init(){
        check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"CreateDXGIFactory1");
        if(opt.hardware){
            for(UINT i=0;;++i){
                ComPtr<IDXGIAdapter1> a;HRESULT hr=factory->EnumAdapters1(i,&a);
                if(hr==DXGI_ERROR_NOT_FOUND)break;check(hr,"EnumAdapters1");
                DXGI_ADAPTER_DESC1 d{};check(a->GetDesc1(&d),"GetDesc1");
                if(!(d.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)&&d.VendorId==0x10de&&std::wstring(d.Description).find(L"RTX 4080")!=std::wstring::npos){adapter=a;break;}
            }
            need(adapter.Get()!=nullptr,"RTX 4080 hardware adapter not found");
        }else check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)),"EnumWarpAdapter");
        DXGI_ADAPTER_DESC1 ad{};check(adapter->GetDesc1(&ad),"GetDesc1 adapter");
        std::printf("D11_ADAPTER mode=%s hardware=%d name=%ls vendor=%04x device=%04x luid=%08lx:%08lx\n",
            mode_name(mode),opt.hardware,ad.Description,ad.VendorId,ad.DeviceId,(unsigned long)ad.AdapterLuid.HighPart,(unsigned long)ad.AdapterLuid.LowPart);
        check(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"D3D12CreateDevice");
        D3D12_COMMAND_QUEUE_DESC q{};q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        // WRL overloads operator& for out parameters; use the actual
        // C++ ComPtr addresses here rather than ComPtrRef temporaries.
        for(auto *p:{std::addressof(producer),std::addressof(copy),std::addressof(output)})
            check(device->CreateCommandQueue(&q,IID_PPV_ARGS(p->ReleaseAndGetAddressOf())),"CreateCommandQueue");
        for(auto *f:{std::addressof(produced),std::addressof(snapshot),std::addressof(copied),std::addressof(overwritten),std::addressof(consumed)})
            check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(f->ReleaseAndGetAddressOf())),"CreateFence");
        need(producer.Get()!=copy.Get()&&producer.Get()!=output.Get()&&copy.Get()!=output.Get(),"queue alias");
        need(producer->GetDesc().Type==D3D12_COMMAND_LIST_TYPE_DIRECT&&copy->GetDesc().Type==D3D12_COMMAND_LIST_TYPE_DIRECT&&output->GetDesc().Type==D3D12_COMMAND_LIST_TYPE_DIRECT,"queue type mismatch");
        std::printf("D11_QUEUES producer=%p copy=%p output=%p produced=%p snapshot=%p snapshotOwner=%s copied=%p overwritten=%p consumed=%p\n",
            producer.Get(),copy.Get(),output.Get(),produced.Get(),snapshot.Get(),mode_name(mode),copied.Get(),overwritten.Get(),consumed.Get());
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};support.Format=color_format;
        check(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support)),"RGB10 format support");
        std::printf("D11_RGB10_SUPPORT support1=%08x support2=%08x\n",(unsigned)support.Support1,(unsigned)support.Support2);
        if(opt.present){
            window.create();DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width=width;desc.Height=height;desc.Format=color_format;desc.SampleDesc.Count=1;
            desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;desc.Scaling=DXGI_SCALING_STRETCH;
            desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;desc.AlphaMode=DXGI_ALPHA_MODE_IGNORE;desc.Flags=swap_flags;
            ComPtr<IDXGISwapChain1> s;
            check(factory->CreateSwapChainForHwnd(output.Get(),window.hwnd,&desc,nullptr,nullptr,&s),"CreateSwapChainForHwnd");
            check(s.As(&chain),"QI IDXGISwapChain3");
            check(factory->MakeWindowAssociation(window.hwnd,DXGI_MWA_NO_ALT_ENTER),"MakeWindowAssociation");
            refresh_latency();test_present();color_space(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        }
        init_payloads();
    }
    void refresh_latency(){
        // Own waitable only on this standalone non-Streamline swapchain.
        check(chain->SetMaximumFrameLatency(2),"SetMaximumFrameLatency");
        HANDLE h=chain->GetFrameLatencyWaitableObject();need(h!=nullptr,"GetFrameLatencyWaitableObject");
        if(latency&&latency!=h)CloseHandle(latency);latency=h;
    }
    void color_space(DXGI_COLOR_SPACE_TYPE color){
        UINT support=0;HRESULT hr=chain->CheckColorSpaceSupport(color,&support);
        bool set=false;
        if(SUCCEEDED(hr)&&(support&DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)){
            hr=chain->SetColorSpace1(color);check(hr,"SetColorSpace1");set=true;
        }
        if(color==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)pq_set=set;
        std::printf("D11_COLORSPACE generation=%llu value=%u support=%u set=%d hr=%08lx\n",
            ull(generation),(unsigned)color,support,set,(unsigned long)hr);
    }
    void test_present(){
        UINT i=chain->GetCurrentBackBufferIndex();HRESULT hr=chain->Present(0,DXGI_PRESENT_TEST);
        UINT j=chain->GetCurrentBackBufferIndex();
        std::printf("D11_PRESENT_TEST generation=%llu before=%u after=%u hr=%08lx\n",ull(generation),i,j,(unsigned long)hr);
        need(hr==S_OK&&i==j&&!accepted_present(hr,DXGI_PRESENT_TEST),"DXGI_TEST unavailable/advanced");
        ++test_presents;
    }
    void init_payloads(){
        need(pending.empty(),"resource init with pending outputs");
        for(auto &s:slots)need(s.lease.phase==Phase::free,"resource init with owned slot in flight");
        slots={};sources={};logical={};logical_busy={};physical_busy={};
        for(unsigned i=0;i<plane_count;++i){
            specs[i]=plane(device.Get(),width,height,i);auto &p=specs[i];
            std::printf("D11_PLANE generation=%llu plane=%u dimension=%u format=%u width=%llu height=%u rows=%u rowBytes=%llu stagingBytes=%llu\n",
                ull(generation),i,(unsigned)p.desc.Dimension,(unsigned)p.desc.Format,ull(p.desc.Width),p.desc.Height,p.rows,ull(p.row_bytes),ull(p.total));
        }
        for(auto &src:sources)for(unsigned i=0;i<plane_count;++i)
            src[i]=resource(device.Get(),specs[i].desc,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON);
        auto ld=specs[0].desc;
        ld.Flags=static_cast<D3D12_RESOURCE_FLAGS>(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        for(auto &r:logical)r=resource(device.Get(),ld,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON);
        for(auto &s:slots){
            for(unsigned i=0;i<plane_count;++i){
                s.owned[i]=resource(device.Get(),specs[i].desc,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON);
                s.upload[i]=staging(device.Get(),specs[i],true);s.overwrite_upload[i]=staging(device.Get(),specs[i],true);
                s.read_owned[i]=staging(device.Get(),specs[i],false);s.read_overwrite[i]=staging(device.Get(),specs[i],false);
            }
            s.read_logical=staging(device.Get(),specs[0],false);
            if(opt.present)s.read_physical=staging(device.Get(),specs[0],false);
            s.logical.init(device.Get());s.produce.init(device.Get());s.overwrite.init(device.Get());s.output.init(device.Get());
        }
        std::printf("D11_RESOURCES generation=%llu size=%ux%u sources=%u logical=%u owned=%u physical=%u committed=1 ui=NOT_PROVIDED\n",
            ull(generation),width,height,source_count,logical_count,slot_count,opt.present?2u:0u);
    }
    Sample sample(){return {fence_value(produced.Get()),fence_value(snapshot.Get()),fence_value(copied.Get()),fence_value(overwritten.Get()),fence_value(consumed.Get())};}
    void signal(ID3D12CommandQueue *q,ID3D12Fence *f,Id id){check(q->Signal(f,id),"private queue Signal");}
    void copy_payload(ID3D12GraphicsCommandList *l,Payload &dst,Payload &src){
        for(unsigned i=0;i<plane_count;++i)copy_plane(l,dst[i].Get(),src[i].Get());
    }
    // This models the game's CPU return, not a successful physical Present.
    // The waited value has not been submitted by the producer at this point.
    Id logical_present(Slot &s,Payload &src,Id id){
        need(last_producer_signal<id&&fence_value(produced.Get())<id,"producer was already published");
        check(copy->Wait(produced.Get(),id),"synthetic copy waits future producer");
        auto *l=s.logical.begin();
        copy_plane(l,logical[s.logical_index].Get(),src[0].Get());
        read_plane(l,s.read_logical.Get(),logical[s.logical_index].Get(),specs[0]);
        if(mode==Mode::copy)copy_payload(l,s.owned,src);
        s.logical.submit(copy.Get());
        if(mode==Mode::copy)signal(copy.Get(),snapshot.Get(),id);
        signal(copy.Get(),copied.Get(),id);
        logical_busy[s.logical_index]=id;
        need(fence_value(produced.Get())<id,"future producer unexpectedly completed");
        ++logical_returns;return ++serial;
    }
    int free_slot(){
        unsigned li=static_cast<unsigned>(next_frame%logical_count);
        if(logical_busy[li]&&!completed(fence_value(copied.Get()),logical_busy[li]))return -1;
        for(unsigned i=0;i<slot_count;++i)if(slots[i].lease.phase==Phase::free)return static_cast<int>(i);
        return -1;
    }
    void enqueue(unsigned index){
        auto &s=slots[index];Id id=++next_frame;
        need(s.lease.phase==Phase::free,"premature slot reuse");
        s.logical_index=static_cast<unsigned>((id-1)%logical_count);
        s.source_index=static_cast<unsigned>((id-1)%source_count);
        s.physical_index=UINT_MAX;need(!s.backbuffer,"stale physical ref");
        auto &src=sources[s.source_index];
        for(unsigned i=0;i<plane_count;++i){
            fill(s.upload[i].Get(),specs[i],generation,id,i,false);
            fill(s.overwrite_upload[i].Get(),specs[i],generation,id,i,true);
        }
        Id logical_cut=logical_present(s,src,id),logical_qpc=qpc();
        need(s.lease.accept(generation,id,logical_cut),"logical accept");
        Id producer_qpc=qpc();
        auto *l=s.produce.begin();
        for(unsigned i=0;i<plane_count;++i)write_plane(l,src[i].Get(),s.upload[i].Get(),specs[i]);
        if(mode==Mode::producer)copy_payload(l,s.owned,src);
        s.produce.submit(producer.Get());
        if(mode==Mode::producer)signal(producer.Get(),snapshot.Get(),id);
        signal(producer.Get(),produced.Get(),id);last_producer_signal=id;Id producer_signal_qpc=qpc();
        need(s.lease.publish(++serial),"producer before logical return");
        // The only reverse dependency in this synthetic graph is submitted
        // AFTER the producer's Signal. It cannot block that Signal. It keeps
        // the shared source live through the logical copy and copy snapshot.
        check(producer->Wait(copied.Get(),id),"synthetic source reuse wait");
        l=s.overwrite.begin();
        for(unsigned i=0;i<plane_count;++i){
            write_plane(l,src[i].Get(),s.overwrite_upload[i].Get(),specs[i]);
            read_plane(l,s.read_overwrite[i].Get(),src[i].Get(),specs[i]);
        }
        s.overwrite.submit(producer.Get());signal(producer.Get(),overwritten.Get(),id);
        unsigned used=0;for(auto &t:slots)if(t.lease.phase!=Phase::free)++used;
        if(used>peak_slots)peak_slots=used;
        std::printf("D11_ACCEPT mode=%s generation=%llu frame=%llu slot=%u source=%u logical=%u logicalCut=%llu producerCut=%llu logicalReturnQpc=%llu producerSubmitQpc=%llu producerSignalQpc=%llu qpc=%llu\n",
            mode_name(mode),ull(generation),ull(id),index,s.source_index,s.logical_index,ull(s.lease.logical_cut),ull(s.lease.producer_cut),
            ull(logical_qpc),ull(producer_qpc),ull(producer_signal_qpc),ull(qpc()));
    }
    bool try_output(Slot &s){
        auto state=sample();
        if(!s.lease.ready(generation,state))return false;
        Id id=s.lease.frame;
        need(id>last_output,"duplicate/out-of-order output");
        UINT physical=UINT_MAX;
        if(opt.present){
            physical=chain->GetCurrentBackBufferIndex();need(physical<2,"invalid physical index");
            if(physical_busy[physical]&&!completed(state.output,physical_busy[physical]))return false;
            DWORD wait=WaitForSingleObject(latency,0);
            if(wait==WAIT_TIMEOUT)return false;
            need(wait==WAIT_OBJECT_0,"frame latency poll failed");
            check(chain->GetBuffer(physical,IID_PPV_ARGS(&s.backbuffer)),"physical GetBuffer");
        }
        need(s.lease.consume(generation,state),"input lease not ready");
        need(completed(state.overwrite,id),"source not overwritten before output");
        auto *l=s.output.begin();
        for(unsigned i=0;i<plane_count;++i)read_plane(l,s.read_owned[i].Get(),s.owned[i].Get(),specs[i]);
        if(opt.present){
            copy_plane(l,s.backbuffer.Get(),s.owned[0].Get());
            read_plane(l,s.read_physical.Get(),s.backbuffer.Get(),specs[0]);
        }
        s.output.submit(output.Get());
        if(opt.present){
            HRESULT hr;
            if(id%2){hr=chain->Present(0,0);}
            else{DXGI_PRESENT_PARAMETERS pp{};hr=chain->Present1(0,0,&pp);}
            UINT after=chain->GetCurrentBackBufferIndex();
            std::printf("D11_REAL_PRESENT generation=%llu frame=%llu method=%s before=%u after=%u hr=%08lx qpc=%llu\n",
                ull(generation),ull(id),id%2?"Present":"Present1",physical,after,(unsigned long)hr,ull(qpc()));
            need(accepted_present(hr,0)&&after<2&&after!=physical,"real Present did not succeed/rotate");
            ++presents;physical_busy[physical]=id;s.physical_index=physical;
        }
        // This proves our output copy/readback completed; never scanout or SDK consumption.
        signal(output.Get(),consumed.Get(),id);last_output=id;
        std::printf("D11_OUTPUT_SUBMIT generation=%llu frame=%llu producer=%llu snapshot=%llu logical=%llu overwrite=%llu target=%llu qpc=%llu\n",
            ull(generation),ull(id),ull(state.producer),ull(state.snapshot),ull(state.logical),ull(state.overwrite),ull(id),ull(qpc()));
        return true;
    }
    Id verify_original_and_overwrite(Slot &s){
        Id gen=s.lease.generation,id=s.lease.frame;
        Id h=verify(s.read_logical.Get(),specs[0],gen,id,0,false,"logical");
        for(unsigned i=0;i<plane_count;++i){
            Id x=verify(s.read_overwrite[i].Get(),specs[i],gen,id,i,true,"overwritten_source");
            h^=x;h*=1099511628211ull;
        }
        return h;
    }
    bool retire_one(){
        if(pending.empty())return false;
        auto &s=slots[pending.front()];auto state=sample();
        Id id=s.lease.frame,gen=s.lease.generation;
        if(s.lease.phase!=Phase::consuming||!completed(state.output,id))return false;
        need(gen==generation&&id>last_retired,"stale/duplicate retire");
        Id h=verify_original_and_overwrite(s);std::array<Id,plane_count> hashes{};
        for(unsigned i=0;i<plane_count;++i){
            hashes[i]=verify(s.read_owned[i].Get(),specs[i],gen,id,i,false,"owned_after_overwrite");
            h^=hashes[i];h*=1099511628211ull;
        }
        if(opt.present)need(verify(s.read_physical.Get(),specs[0],gen,id,0,false,"physical_before_present")==hashes[0],"physical color hash mismatch");
        need(s.lease.retire(state),"premature output retirement");
        s.backbuffer.Reset();pending.pop_front();last_retired=id;++verified;
        combined_hash^=h;combined_hash*=1099511628211ull;
        std::printf("D11_RETIRED generation=%llu frame=%llu final=%016llx hudless=%016llx depth=%016llx mv=%016llx camera=%016llx outputCompleted=%llu hash=%016llx qpc=%llu\n",
            ull(gen),ull(id),ull(hashes[0]),ull(hashes[1]),ull(hashes[2]),ull(hashes[3]),ull(hashes[4]),
            ull(state.output),ull(h),ull(qpc()));
        return true;
    }
    void idle(Clock::time_point last){
        if(Clock::now()-last>std::chrono::seconds(30)){
            std::fprintf(stderr,"D11_TIMEOUT deviceHr=%08lx generation=%llu lastProducer=%llu lastOutput=%llu pending=%zu\n",
                (unsigned long)device->GetDeviceRemovedReason(),ull(generation),ull(last_producer_signal),ull(last_output),pending.size());
            throw std::runtime_error("GPU/Present progress timeout");
        }
        Sleep(1); // scheduler idle only; all accepted producers already submitted
    }
    void batch(unsigned count){
        unsigned accepted=0,start=verified;auto last=Clock::now();
        while(verified-start<count){
            window.pump();bool progress=false;
            while(retire_one())progress=true;
            while(accepted<count){
                int i=free_slot();if(i<0){++backpressure;break;}
                enqueue(static_cast<unsigned>(i));pending.push_back(static_cast<unsigned>(i));++accepted;progress=true;
            }
            for(auto i:pending)if(slots[i].lease.phase==Phase::submitted){
                if(!try_output(slots[i]))break;progress=true;
            }
            if(progress)last=Clock::now();else idle(last);
        }
        need(accepted==count&&pending.empty(),"batch accounting");
    }
    void discard_boundary(bool resize){
        need(pending.empty(),"drain outputs before generation change");
        int index=free_slot();need(index>=0,"no free slot at generation boundary");
        enqueue(static_cast<unsigned>(index));
        auto &s=slots[static_cast<unsigned>(index)];Id id=s.lease.frame,old=s.lease.generation;
        unsigned before=presents;Id prior_output=last_output;
        ++generation;auto begin=Clock::now();auto state=sample();
        // Do not submit any old generation output. All producer work has
        // already been queued; poll retirement rather than blocking on submit.
        while(!s.lease.inputs_complete(state)){window.pump();idle(begin);state=sample();}
        need(!s.lease.consume(generation,state),"stale generation consumed");++stale_rejects;
        Id hash=verify_original_and_overwrite(s);
        need(s.lease.discard(generation,state),"unsafe discard");
        need(before==presents&&prior_output==last_output,"discard caused real output");
        ++discards;
        std::printf("D11_DISCARD oldGeneration=%llu newGeneration=%llu frame=%llu resize=%d hash=%016llx\n",
            ull(old),ull(generation),ull(id),resize,ull(hash));
        if(resize){
            width=96;height=48;
            if(opt.present){
                for(auto &t:slots)need(!t.backbuffer,"backbuffer retained before Resize");
                HRESULT hr;
                if(mode==Mode::copy)hr=chain->ResizeBuffers(2,width,height,color_format,swap_flags);
                else{UINT masks[2]={1,1};IUnknown *queues[2]={output.Get(),output.Get()};
                    hr=chain->ResizeBuffers1(2,width,height,color_format,swap_flags,masks,queues);}
                check(hr,"ResizeBuffers/ResizeBuffers1");
                DXGI_SWAP_CHAIN_DESC1 desc{};check(chain->GetDesc1(&desc),"post-resize GetDesc1");
                need(desc.Width==width&&desc.Height==height&&desc.BufferCount==2,"resize descriptor mismatch");
                refresh_latency();color_space(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);test_present();
            }
            init_payloads();
        }
    }
    void run(){
        init();batch(opt.frames/2);discard_boundary(true);
        batch(opt.frames-opt.frames/2);discard_boundary(false);
        if(opt.present)test_present();
        check(device->GetDeviceRemovedReason(),"GetDeviceRemovedReason");
        need(verified==opt.frames&&logical_returns==opt.frames+2&&discards==2&&stale_rejects==2&&peak_slots<=slot_count,"final accounting");
        need(presents==(opt.present?verified:0u),"real Present count mismatch");
        std::printf("D11_RESULT mode=%s adapter=%s logicalModel=PASS ownedGpu=PASS deferredGpu=PASS physicalPresent=%s streamLine=NOT_TESTED fh2=NOT_TESTED actualFG=NOT_ACTIVATED frames=%u logicalReturns=%u discarded=%u staleRejected=%u realPresents=%u presentTests=%u peakSlots=%u backpressure=%llu mismatches=0 duplicate=0 prematureReuse=0 staleConsumed=0 gpuTimeout=0 deviceRemoved=0 pqSet=%d hash=%016llx\n",
            mode_name(mode),opt.hardware?"RTX4080":"WARP",opt.present?"PASS":"NOT_TESTED",verified,logical_returns,discards,stale_rejects,presents,test_presents,peak_slots,
            ull(backpressure),pq_set,ull(combined_hash));
    }
};
int main(int argc,char **argv){
    std::setvbuf(stdout,nullptr,_IONBF,0);Options opt;
    try{
        for(int i=1;i<argc;++i){
            std::string a=argv[i];
            if(a=="--warp")opt.hardware=false;
            else if(a=="--hardware")opt.hardware=true;
            else if(a=="--present")opt.present=true;
            else if(a=="--frames"&&i+1<argc){
                std::string n=argv[++i];size_t end=0;auto count=std::stoul(n,&end);
                need(end==n.size()&&count>=2&&count<=10000,"invalid frame count");opt.frames=static_cast<unsigned>(count);
            }else if(a=="--mode"&&i+1<argc)opt.mode=argv[++i];
            else throw std::runtime_error("usage: --warp|--hardware [--present] --frames 1024 --mode copy|producer|both");
        }
        need(opt.mode=="copy"||opt.mode=="producer"||opt.mode=="both","invalid mode");
        LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);
        std::printf("D11_BEGIN version=1 framesPerMode=%u present=%d hardware=%d qpcFrequency=%llu\n",opt.frames,opt.present,opt.hardware,ull(freq.QuadPart));
        if(opt.mode!="producer"){auto r=std::make_unique<Rig>(opt,Mode::copy);r->run();}
        if(opt.mode!="copy"){auto r=std::make_unique<Rig>(opt,Mode::producer);r->run();}
        return 0;
    }catch(const std::exception &e){std::fprintf(stderr,"D11_FAIL %s\n",e.what());return 1;}
}
