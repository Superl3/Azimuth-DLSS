// D12 standalone: D11 payload/scheduling model, native or SL mode-OFF output. No game DLL is loaded.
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
// Keep the baseline resource patterns and GPU graph intact.
#include "d12_streamline_mode_off.inl"
#include "d121_device_diagnostics.inl"
struct Slot {
    Lease lease;
    unsigned logical_index=0,source_index=0,physical_index=UINT_MAX;
    Payload owned,upload,overwrite_upload,read_owned,read_overwrite;
    ComPtr<ID3D12Resource> read_logical,read_physical,backbuffer;
    ComPtr<ID3D12Resource> camera_for_tag;
    ComPtr<ID3D12Fence> sdk_fence;Id sdk_value=0;
    Cmd logical,produce,overwrite,output;
};
struct Options {bool hardware=false,present=false,dred=false;unsigned frames=1024;std::string mode="both",resize_api="auto",present_api="alternate",off_policy="legacy";Backend backend=Backend::native;};
struct Window {
    HWND hwnd=nullptr;
    ~Window(){if(hwnd&&IsWindow(hwnd))DestroyWindow(hwnd);}
    void create(){
        HINSTANCE instance=GetModuleHandleW(nullptr);WNDCLASSW wc{};
        wc.lpfnWndProc=DefWindowProcW;wc.hInstance=instance;wc.lpszClassName=L"AzimuthD12OwnedPrototype";
        if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)throw std::runtime_error("RegisterClass");
        hwnd=CreateWindowExW(0,wc.lpszClassName,L"Azimuth D12 standalone - DLSS-G OFF",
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
    D12Sdk sdk;
    ComPtr<IDXGIFactory2> managed_factory;
    ComPtr<ID3D12Device> queue_device;
    DWORD owner=GetCurrentThreadId();
    Id wait_calls=0,wait_ready=0,latency_gets=0,latency_sets=0,latency_closes=0;
    unsigned sdk_fences_returned=0;
    bool is_sl()const{return opt.backend!=Backend::native;}
    bool app_waitable()const{return opt.backend!=Backend::sdk;}
    UINT flags()const{return app_waitable()?swap_flags:0u;}
    void owner_check()const{need(owner==GetCurrentThreadId(),"output owner thread changed");}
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
    bool pq_set=false,first_failure_logged=false;
    Id active_frame=0;
    const char *active_phase="init";
    bool resize1()const{return opt.resize_api=="auto"?mode==Mode::producer:opt.resize_api=="buffers1";}
    bool present1(Id id)const{return opt.present_api=="alternate"?id%2==0:opt.present_api=="present1";}
    void diagnose(const char *phase,Id id,HRESULT hr,bool hr_known=true)noexcept{
        if(first_failure_logged)return;first_failure_logged=true;
        HRESULT removed_reason=device?device->GetDeviceRemovedReason():E_POINTER;
        std::printf("D121_FIRST_FAILURE phase=%s generation=%llu frame=%llu lastAllocated=%llu lastOutput=%llu hrKnown=%d hr=%08lx deviceAvailable=%d deviceReason=%08lx dredRequested=%d qpc=%llu\n",
            phase,ull(generation),ull(id),ull(next_frame),ull(last_output),hr_known,(unsigned long)hr,bool(device),(unsigned long)removed_reason,opt.dred,ull(qpc()));
        auto value=[](ID3D12Fence *f)->Id{return f?f->GetCompletedValue():0;};
        std::printf("D121_FAILURE_FENCES producer=%llu snapshot=%llu logical=%llu overwrite=%llu output=%llu\n",
            ull(value(produced.Get())),ull(value(snapshot.Get())),ull(value(copied.Get())),ull(value(overwritten.Get())),ull(value(consumed.Get())));
        if(device&&(FAILED(removed_reason)||hr==DXGI_ERROR_DEVICE_REMOVED||hr==DXGI_ERROR_DEVICE_RESET||hr==DXGI_ERROR_DEVICE_HUNG))
            d121_dred(device.Get());
    }
    void checkpoint(const char *phase,Id id){
        active_phase=phase;active_frame=id;
        HRESULT reason=device->GetDeviceRemovedReason();
        std::printf("D121_DEVICE_CHECK phase=%s generation=%llu frame=%llu reason=%08lx qpc=%llu\n",phase,ull(generation),ull(id),(unsigned long)reason,ull(qpc()));
        if(FAILED(reason)){diagnose(phase,id,reason);check(reason,phase);}
    }
    void name_payloads(){
        if(!opt.dred)return;
        auto prefix=L"D121.g"+std::to_wstring(generation)+L".";
        for(unsigned i=0;i<source_count;++i)for(unsigned p=0;p<plane_count;++p)
            d121_name(sources[i][p].Get(),prefix+L"source"+std::to_wstring(i)+L".plane"+std::to_wstring(p));
        for(unsigned i=0;i<logical_count;++i)d121_name(logical[i].Get(),prefix+L"logical"+std::to_wstring(i));
        for(unsigned i=0;i<slot_count;++i){
            auto &s=slots[i];auto name=prefix+L"slot"+std::to_wstring(i)+L".";
            for(unsigned p=0;p<plane_count;++p)d121_name(s.owned[p].Get(),name+L"owned"+std::to_wstring(p));
            d121_name(s.logical.l.Get(),name+L"logicalList");d121_name(s.produce.l.Get(),name+L"producerList");
            d121_name(s.overwrite.l.Get(),name+L"overwriteList");d121_name(s.output.l.Get(),name+L"outputList");
        }
    }
    Rig(const Options &o,Mode m):opt(o),mode(m){}
    ~Rig(){if(latency)CloseHandle(latency);}
    void init(){
        owner_check();
        std::printf("D12_BEGIN backend=%s mode=%s hardware=%d present=%d tid=%lu requestedFlags=%u\n",backend_name(opt.backend),mode_name(mode),opt.hardware,opt.present,(unsigned long)owner,flags());
        std::printf("D121_CONFIG resizeApi=%s selectedResize=%s presentApi=%s offPolicy=%s dred=%d mode=%s\n",opt.resize_api.c_str(),resize1()?"ResizeBuffers1":"ResizeBuffers",opt.present_api.c_str(),opt.off_policy.c_str(),opt.dred,mode_name(mode));
        if(opt.dred)d121_enable_dred();
        if(is_sl()){sdk.legacy_off=opt.off_policy=="legacy";sdk.init();}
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
        if(is_sl()){sdk.bind(device.Get(),width,height);queue_device=device;sdk.upgrade_ref(queue_device,"slUpgradeDevice");}
        else queue_device=device;
        D3D12_COMMAND_QUEUE_DESC q{};q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        // WRL overloads operator& for out parameters; use the actual
        // C++ ComPtr addresses here rather than ComPtrRef temporaries.
        for(auto *p:{std::addressof(producer),std::addressof(copy),std::addressof(output)})
            check(queue_device->CreateCommandQueue(&q,IID_PPV_ARGS(p->ReleaseAndGetAddressOf())),"CreateCommandQueue");
        for(auto *f:{std::addressof(produced),std::addressof(snapshot),std::addressof(copied),std::addressof(overwritten),std::addressof(consumed)})
            check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(f->ReleaseAndGetAddressOf())),"CreateFence");
        if(opt.dred){d121_name(producer.Get(),L"D121.producer");d121_name(copy.Get(),L"D121.copy");d121_name(output.Get(),L"D121.output");}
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
            desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;desc.AlphaMode=DXGI_ALPHA_MODE_IGNORE;desc.Flags=flags();
            ComPtr<IDXGISwapChain1> s;
            if(is_sl()){
                check(factory.As(&managed_factory),"factory QI");
                sdk.upgrade_ref(managed_factory,"slUpgradeFactory");
                check(managed_factory->CreateSwapChainForHwnd(output.Get(),window.hwnd,&desc,nullptr,nullptr,&s),"managed CreateSwapChainForHwnd");
            }else check(factory->CreateSwapChainForHwnd(output.Get(),window.hwnd,&desc,nullptr,nullptr,&s),"CreateSwapChainForHwnd");
            check(s.As(&chain),"QI IDXGISwapChain3");
            check(factory->MakeWindowAssociation(window.hwnd,DXGI_MWA_NO_ALT_ENTER),"MakeWindowAssociation");
            if(is_sl())sdk.off("created");
            observe_chain("created");refresh_latency();test_present();color_space(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        }
        init_payloads();checkpoint("init_complete",0);
    }
    void observe_chain(const char *phase){
        owner_check();DXGI_SWAP_CHAIN_DESC1 m{};check(chain->GetDesc1(&m),"managed GetDesc1");
        need(m.Width==width&&m.Height==height&&m.Format==color_format&&m.BufferCount==2,"managed chain descriptor mismatch");
        ComPtr<IUnknown> mi;check(chain.As(&mi),"managed IUnknown");
        ComPtr<IDXGISwapChain3> n=is_sl()?sdk.native_chain(chain.Get()):chain;
        DXGI_SWAP_CHAIN_DESC1 d{};check(n->GetDesc1(&d),"native GetDesc1");
        ComPtr<IUnknown> ni;check(n.As(&ni),"native IUnknown");
        HWND mh=nullptr,nh=nullptr;check(chain->GetHwnd(&mh),"managed HWND");check(n->GetHwnd(&nh),"native HWND");
        need(mh==window.hwnd&&nh==mh,"chain HWND mismatch");
        std::printf("D12_CHAIN phase=%s generation=%llu managed=%p managedIUnknown=%p native=%p nativeIUnknown=%p hwnd=%p requestedFlags=%u managedFlags=%u nativeFlags=%u managedCount=%u nativeCount=%u managedIndex=%u nativeIndex=%u outputQueue=%p width=%u height=%u tid=%lu\n",
            phase,ull(generation),chain.Get(),mi.Get(),n.Get(),ni.Get(),mh,flags(),m.Flags,d.Flags,m.BufferCount,d.BufferCount,
            chain->GetCurrentBackBufferIndex(),n->GetCurrentBackBufferIndex(),output.Get(),m.Width,m.Height,(unsigned long)owner);
    }
    void close_latency(const char *phase){
        if(!latency)return;
        std::printf("D12_WAITABLE_CLOSE phase=%s generation=%llu handle=%p tid=%lu\n",phase,ull(generation),latency,(unsigned long)owner);
        need(CloseHandle(latency)!=FALSE,"CloseHandle latency");++latency_closes;latency=nullptr;
    }
    void refresh_latency(){
        owner_check();
        if(!app_waitable()){
            need(!latency,"SDK-owned handle acquired");
            std::printf("D12_WAITABLE generation=%llu owner=SDK requestedFlags=0 handle=UNQUERIED tid=%lu appGets=0 appSets=0\n",ull(generation),(unsigned long)owner);
            return;
        }
        check(chain->SetMaximumFrameLatency(2),"SetMaximumFrameLatency");++latency_sets;
        HANDLE h=chain->GetFrameLatencyWaitableObject();++latency_gets;need(h!=nullptr,"GetFrameLatencyWaitableObject");
        auto old=latency;
        if(latency&&latency!=h)close_latency("resize_replaced");
        latency=h;
        std::printf("D12_WAITABLE generation=%llu owner=APP requestedFlags=%u handle=%p priorHandle=%p tid=%lu appGets=%llu appSets=%llu\n",
            ull(generation),flags(),latency,old,(unsigned long)owner,ull(latency_gets),ull(latency_sets));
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
        owner_check();if(is_sl()){sdk.generation=generation;sdk.frame=0;sdk.off("test");}
        UINT i=chain->GetCurrentBackBufferIndex();HRESULT hr=chain->Present(0,DXGI_PRESENT_TEST);
        UINT j=chain->GetCurrentBackBufferIndex();
        std::printf("D11_PRESENT_TEST generation=%llu before=%u after=%u hr=%08lx\n",ull(generation),i,j,(unsigned long)hr);
        need(hr==S_OK&&i==j&&!accepted_present(hr,DXGI_PRESENT_TEST),"DXGI_TEST unavailable/advanced");
        ++test_presents;checkpoint("test_present",0);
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
            if(is_sl())s.camera_for_tag=staging(device.Get(),specs[4],false);
            s.logical.init(device.Get());s.produce.init(device.Get());s.overwrite.init(device.Get());s.output.init(device.Get());
        }
        name_payloads();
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
        if(mode==Mode::copy){copy_payload(l,s.owned,src);if(is_sl())read_plane(l,s.camera_for_tag.Get(),s.owned[4].Get(),specs[4]);}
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
        auto &s=slots[index];Id id=++next_frame;active_frame=id;active_phase="enqueue";
        need(s.lease.phase==Phase::free,"premature slot reuse");
        s.logical_index=static_cast<unsigned>((id-1)%logical_count);
        s.source_index=static_cast<unsigned>((id-1)%source_count);
        s.physical_index=UINT_MAX;need(!s.backbuffer&&!s.sdk_fence&&!s.sdk_value,"stale output ref");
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
        if(mode==Mode::producer){copy_payload(l,s.owned,src);if(is_sl())read_plane(l,s.camera_for_tag.Get(),s.owned[4].Get(),specs[4]);}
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
        active_frame=id;active_phase="output_prepare";
        need(id>last_output,"duplicate/out-of-order output");
        UINT physical=UINT_MAX;
        if(opt.present){
            physical=chain->GetCurrentBackBufferIndex();need(physical<2,"invalid physical index");
            if(physical_busy[physical]&&!completed(state.output,physical_busy[physical]))return false;
            owner_check();
            if(app_waitable()){
                need(latency!=nullptr,"app latency handle missing");
                DWORD wait=WaitForSingleObject(latency,0);++wait_calls;
                std::printf("D12_WAIT generation=%llu frame=%llu handle=%p tid=%lu result=%lu qpc=%llu\n",
                    ull(generation),ull(id),latency,(unsigned long)owner,(unsigned long)wait,ull(qpc()));
                if(wait==WAIT_TIMEOUT)return false;
                need(wait==WAIT_OBJECT_0,"frame latency poll failed");++wait_ready;
            }else need(!latency,"SDK-owned handle used by app");
            check(chain->GetBuffer(physical,IID_PPV_ARGS(&s.backbuffer)),"output GetBuffer");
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
        if(opt.present&&generation==2&&id==Id(opt.frames/2+2))checkpoint("first_post_resize_output_submit",id);
        if(opt.present){
            HRESULT hr;UINT native_before=physical,native_after=UINT_MAX;
            ComPtr<IDXGISwapChain3> n;
            if(is_sl()){
                n=sdk.native_chain(chain.Get());native_before=n->GetCurrentBackBufferIndex();
                Id camera_hash=verify(s.camera_for_tag.Get(),specs[4],generation,id,4,false,"camera_for_sdk");
                void *p=nullptr;D3D12_RANGE read{0,4},none{0,0};
                check(s.camera_for_tag->Map(0,&read,&p),"Map SDK camera");uint32_t word=0;std::memcpy(&word,p,4);s.camera_for_tag->Unmap(0,&none);
                sdk.begin(generation,id,width,height,word,camera_hash,s.owned[2].Get(),s.owned[3].Get(),s.owned[1].Get(),s.backbuffer.Get(),physical);
            }
            std::printf("D12_PRESENT_ENTER generation=%llu frame=%llu backend=%s managed=%p native=%p managedIndex=%u nativeIndex=%u destination=%p tid=%lu qpc=%llu\n",
                ull(generation),ull(id),backend_name(opt.backend),chain.Get(),is_sl()?n.Get():chain.Get(),physical,native_before,s.backbuffer.Get(),(unsigned long)owner,ull(qpc()));
            active_phase=present1(id)?"Present1":"Present";active_frame=id;
            if(present1(id)){DXGI_PRESENT_PARAMETERS pp{};hr=chain->Present1(0,0,&pp);}
            else hr=chain->Present(0,0);
            // Query removal before SDK GetState, cleanup or another GPU submission.
            if(hr!=S_OK)diagnose(active_phase,id,hr);
            UINT after=chain->GetCurrentBackBufferIndex();
            native_after=is_sl()?n->GetCurrentBackBufferIndex():after;
            std::printf("D12_PRESENT_RETURN generation=%llu frame=%llu managedBefore=%u managedAfter=%u nativeBefore=%u nativeAfter=%u hr=%08lx tid=%lu qpc=%llu\n",
                ull(generation),ull(id),physical,after,native_before,native_after,(unsigned long)hr,(unsigned long)owner,ull(qpc()));
            if(hr!=S_OK)throw std::runtime_error("managed Present failed");
            if(is_sl()){sdk.end(hr,s.sdk_fence,s.sdk_value);if(s.sdk_value)++sdk_fences_returned;}
            std::printf("D11_REAL_PRESENT generation=%llu frame=%llu method=%s before=%u after=%u hr=%08lx qpc=%llu\n",
                ull(generation),ull(id),present1(id)?"Present1":"Present",physical,after,(unsigned long)hr,ull(qpc()));
            need(accepted_present(hr,0)&&after<2&&after!=physical,"real Present did not succeed/rotate");
            ++presents;physical_busy[physical]=id;s.physical_index=physical;
        }
        // This proves our output copy/readback completed; never scanout or SDK consumption.
        active_phase="output_signal";signal(output.Get(),consumed.Get(),id);last_output=id;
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
        active_frame=id;active_phase="retire";
        if(s.sdk_value){need(bool(s.sdk_fence),"SDK fence missing");Id v=fence_value(s.sdk_fence.Get());if(!completed(v,s.sdk_value))return false;
            std::printf("D12_SDK_FENCE_DONE generation=%llu frame=%llu fence=%p target=%llu completed=%llu\n",ull(gen),ull(id),s.sdk_fence.Get(),ull(s.sdk_value),ull(v));}
        need(gen==generation&&id>last_retired,"stale/duplicate retire");
        Id h=verify_original_and_overwrite(s);std::array<Id,plane_count> hashes{};
        for(unsigned i=0;i<plane_count;++i){
            hashes[i]=verify(s.read_owned[i].Get(),specs[i],gen,id,i,false,"owned_after_overwrite");
            h^=hashes[i];h*=1099511628211ull;
        }
        if(opt.present)need(verify(s.read_physical.Get(),specs[0],gen,id,0,false,"physical_before_present")==hashes[0],"physical color hash mismatch");
        need(s.lease.retire(state),"premature output retirement");
        s.backbuffer.Reset();s.sdk_fence.Reset();s.sdk_value=0;pending.pop_front();last_retired=id;++verified;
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
        if(is_sl()){sdk.generation=generation;sdk.frame=0;sdk.off(resize?"pre_resize":"pre_shutdown_discard");}
        if(resize){
            width=96;height=48;
            if(opt.present){
                for(auto &t:slots)need(!t.backbuffer,"backbuffer retained before Resize");
                checkpoint("before_resize",id);
                HRESULT hr;const char *method=resize1()?"ResizeBuffers1":"ResizeBuffers";
                active_phase=method;
                if(!resize1())hr=chain->ResizeBuffers(2,width,height,color_format,flags());
                else{
                    UINT masks[2]={1,1};IUnknown *queues[2]={output.Get(),output.Get()};
                    ComPtr<IUnknown> native_queue;
                    if(is_sl())sdk.call("slGetNativeResizeQueue",sdk.get_native(output.Get(),reinterpret_cast<void**>(native_queue.GetAddressOf())));
                    std::printf("D121_RESIZE_QUEUE generation=%llu input0=%p input1=%p observedNative=%p mask0=%u mask1=%u\n",ull(generation),queues[0],queues[1],is_sl()?native_queue.Get():queues[0],masks[0],masks[1]);
                    hr=chain->ResizeBuffers1(2,width,height,color_format,flags(),masks,queues);
                }
                std::printf("D12_RESIZE generation=%llu method=%s hr=%08lx flags=%u width=%u height=%u\n",ull(generation),method,(unsigned long)hr,flags(),width,height);
                if(hr!=S_OK){diagnose(method,id,hr);throw std::runtime_error("ResizeBuffers failed");}
                checkpoint("resize_returned",id);
                DXGI_SWAP_CHAIN_DESC1 desc{};check(chain->GetDesc1(&desc),"post-resize GetDesc1");
                need(desc.Width==width&&desc.Height==height&&desc.BufferCount==2,"resize descriptor mismatch");
                if(is_sl()){sdk.dimensions(width,height);sdk.off("post_resize");}
                observe_chain("resized");refresh_latency();color_space(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);test_present();
            }
            init_payloads();checkpoint("post_resize_resources",id);
        }
    }
    void run(){
        init();batch(opt.frames/2);discard_boundary(true);
        batch(opt.frames-opt.frames/2);discard_boundary(false);
        if(opt.present)test_present();
        checkpoint("before_shutdown",0);
        need(verified==opt.frames&&logical_returns==opt.frames+2&&discards==2&&stale_rejects==2&&peak_slots<=slot_count,"final accounting");
        need(presents==(opt.present?verified:0u),"real Present count mismatch");
        need(!opt.present||(app_waitable()?wait_ready==presents:(wait_calls==0&&latency_gets==0&&latency_sets==0)),"waitable ownership/count mismatch");
        if(opt.present)close_latency("shutdown");
        // Release every proxy and all app refs to output buffers first, then
        // shut down SL while native device and independently owned resources live.
        if(is_sl()){
            sdk.generation=generation;sdk.frame=0;sdk.off("before_release");
            chain.Reset();managed_factory.Reset();producer.Reset();copy.Reset();output.Reset();queue_device.Reset();
            sdk.close();
        }
        std::printf("D12_RESULT backend=%s mode=%s frames=%u managedPresents=%u owner=%s waitCalls=%llu readyPolls=%llu appGets=%llu appSets=%llu appCloses=%llu sdkFences=%u sdkConsumption=%s requestedFG=OFF fh2=NOT_TESTED actualFG=NOT_ACTIVATED\n",
            backend_name(opt.backend),mode_name(mode),verified,presents,opt.present?(app_waitable()?"APP":"SDK"):"NONE",
            ull(wait_calls),ull(wait_ready),ull(latency_gets),ull(latency_sets),ull(latency_closes),sdk_fences_returned,sdk_fences_returned?"FENCE_OBSERVED":"NOT_OBSERVED");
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
            else if(a=="--backend"&&i+1<argc){std::string b=argv[++i];if(b=="native")opt.backend=Backend::native;else if(b=="streamline-app")opt.backend=Backend::app;else if(b=="streamline-sdk")opt.backend=Backend::sdk;else throw std::runtime_error("invalid backend");}
            else if(a=="--resize-api"&&i+1<argc)opt.resize_api=argv[++i];
            else if(a=="--present-api"&&i+1<argc)opt.present_api=argv[++i];
            else if(a=="--off-policy"&&i+1<argc)opt.off_policy=argv[++i];
            else if(a=="--dred")opt.dred=true;
            else throw std::runtime_error("usage: --warp|--hardware [--present] --frames 1024 --mode copy|producer|both --resize-api auto|buffers|buffers1 --present-api alternate|present|present1 --off-policy legacy|boundary [--dred]");
        }
        need(opt.mode=="copy"||opt.mode=="producer"||opt.mode=="both","invalid mode");
        need(opt.resize_api=="auto"||opt.resize_api=="buffers"||opt.resize_api=="buffers1","invalid resize API");
        need(opt.present_api=="alternate"||opt.present_api=="present"||opt.present_api=="present1","invalid Present API");
        need(opt.off_policy=="legacy"||opt.off_policy=="boundary","invalid OFF policy");
        need(opt.backend==Backend::native||(opt.hardware&&opt.present&&opt.mode!="both"),"SL requires --hardware --present and one snapshot mode per process");
        LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);
        std::printf("D11_BEGIN version=1 framesPerMode=%u present=%d hardware=%d qpcFrequency=%llu\n",opt.frames,opt.present,opt.hardware,ull(freq.QuadPart));
        auto run_one=[&](Mode mode){
            auto r=std::make_unique<Rig>(opt,mode);
            try{r->run();}
            catch(const std::exception &e){
                r->diagnose(r->active_phase,r->active_frame,E_FAIL,false);
                std::fprintf(stderr,"D12_FAILURE backend=%s mode=%s generation=%llu frame=%llu lastOutput=%llu what=%s\n",
                    backend_name(opt.backend),mode_name(mode),ull(r->generation),ull(r->next_frame),ull(r->last_output),e.what());
                if(r->is_sl())r->sdk.failure_off();
                // No continuation or reuse of pending GPU resources after error.
                // Process teardown, not successful SDK shutdown, is the error path.
                std::fflush(nullptr);ExitProcess(1);
            }
        };
        if(opt.mode!="producer")run_one(Mode::copy);
        if(opt.mode!="copy")run_one(Mode::producer);
        return 0;
    }catch(const std::exception &e){std::fprintf(stderr,"D11_FAIL %s\n",e.what());return 1;}
}
