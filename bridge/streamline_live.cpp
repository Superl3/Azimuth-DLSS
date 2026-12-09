// FH2 Streamline 2.14.1 live HDR alpha. No second Present injection.
// The native queue and list hooks below only prove full texture-copy
// lineage; unknown shader transfers/writes deliberately cannot arm FG.
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <sl.h>
#include <sl_dlss_g.h>
#include <sl_reflex.h>
#include <sl_pcl.h>
#include <array>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <memory>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdarg>
#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <share.h>
#include "streamline_queue_ready.h"
#include "streamline_frame_contract.h"
#include "streamline_menu_gate.h"
#include "streamline_aux_final.h"
#include "streamline_play_policy.h"
#include "streamline_runtime_policy.h"
#include "streamline_owned_preflight_policy.h"
#include "owned_tag_policy.h"
#include "streamline_chain_policy.h"
#include "../src/owned_resolution_policy.h"
#include "../src/freeze_trace_api.h"
using Microsoft::WRL::ComPtr;
#define AZEXPORT extern "C" __declspec(dllexport)
namespace {
// Optional proxy-owned recorder. No allocation, COM refs or trace locks.
// Installed before managed chain creation/native hooks, immutable thereafter.
AzftBegin freeze_begin=nullptr;
AzftEnd freeze_end=nullptr;
struct FreezeBoundary {
    void *entry=nullptr;
    FreezeBoundary(unsigned kind,const void *object=nullptr,const void *list=nullptr,
        const void *fence=nullptr,uint64_t value=0,uint64_t recording=0,uint64_t resolve=0,uint64_t context=0){
        if(freeze_begin)entry=freeze_begin(kind,object,list,fence,value,recording,resolve,context);
    }
    FreezeBoundary(const FreezeBoundary&)=delete;
    FreezeBoundary& operator=(const FreezeBoundary&)=delete;
    void finish(HRESULT hr=S_OK){if(entry){freeze_end(entry,static_cast<int32_t>(hr));entry=nullptr;}}
    ~FreezeBoundary(){finish();}
};
constexpr unsigned slots=12, d13_max_samples=3;
unsigned rw=2592,rh=1080,ow=3840,oh=1600;
// Historical sr_only_dynamic is strict geometry, not the experiment's
// FG permission. Both proxy and sidecar must admit the exact profile.
std::atomic<bool> sr_only_dynamic{false},sr_resolution_ready{false};
std::atomic<bool> fg800_opt_in{false},fg800_blocked{false},fg800_current_ready{false};
constexpr GUID unwrap_guid={0x7f2c9a11,0x3b4e,0x4d6a,{0x81,0x2f,0x5e,0x9c,0xd3,0x7a,0x1b,0x42}};
constexpr GUID cookie_guid={0x5505b313,0x928e,0x4d53,{0x85,0x42,0x01,0x47,0x6a,0xf2,0x73,0x50}};
template<class T> ComPtr<T> native(IUnknown *o){
    ComPtr<T> r;ComPtr<IUnknown> u;
    if(!o)return r;
    HRESULT hr=o->QueryInterface(unwrap_guid,reinterpret_cast<void**>(u.GetAddressOf()));
    if(hr==E_NOINTERFACE)o->QueryInterface(IID_PPV_ARGS(&r));
    else if(SUCCEEDED(hr)&&u)u.As(&r);
    return r;
}
template<class T> T *entry(HMODULE m,const char *n){return reinterpret_cast<T*>(GetProcAddress(m,n));}
template<class T> T *feature(PFun_slGetFeatureFunction *f,sl::Feature id,const char *n){
    void *v=nullptr;return f(id,n,v)==sl::Result::eOk?reinterpret_cast<T*>(v):nullptr;
}
// Track true recursion depth, not only the outer unique_lock object.
// A callback re-entered from an SDK/D3D call must not unlock one level
// and then perform a "lock-free" DXGI query while the outer level remains.
thread_local unsigned metadata_depth=0;
std::atomic<DWORD> metadata_owner{0};
struct MetadataMutex {
    std::recursive_mutex mutex;
    void lock(){
        mutex.lock();
        if(!metadata_depth++)metadata_owner.store(GetCurrentThreadId(),std::memory_order_relaxed);
    }
    void unlock(){
        if(!--metadata_depth)metadata_owner.store(0,std::memory_order_relaxed);
        mutex.unlock();
    }
} lock;
std::recursive_mutex submit_lock;
std::array<std::recursive_mutex,32> queue_submit_locks;
std::recursive_mutex &queue_submit_lock(ID3D12CommandQueue *queue){
    return queue_submit_locks[(reinterpret_cast<uintptr_t>(queue)>>6)%queue_submit_locks.size()];
}
// Only patch publication/original lookup. Never acquired across a native call.
std::mutex patch_lock;
FILE *logfile=nullptr;
FILE *locklog=nullptr;
bool owned_play_mode=false,owned_play_compact=false,transition_trace=false;
bool auto_fg_pending=false;
unsigned owned_multiplier=2,owned_max_generated=0;
uint64_t owned_caps_generation=0;
bool owned_caps_known=false;
unsigned fg800_sdk_minimum=0;
bool fg800_sdk_status_ok=false;
// Hotkey publication is lock-free; all applied state and SDK calls belong
// to the managed Present path under the existing metadata lock.
std::atomic<azruntime::Word> runtime_requested{azruntime::initial};
std::atomic<bool> status_requested{false};
azruntime::Word runtime_applied=azruntime::initial;
bool runtime_capture_enabled(){
    const bool runtime=!owned_play_mode||azruntime::capture(runtime_requested.load(),runtime_applied);
    if(fg800_opt_in.load())return azres_fg800_capture(1,fg800_blocked.load(),sr_resolution_ready.load()&&fg800_current_ready.load(),runtime);
    return runtime;
}
bool compact_detail(const char *fmt){
    struct Prefix {const char *s;size_t len;};
    #define AZPFX(x) {x,sizeof(x)-1}
    static constexpr Prefix prefixes[]={AZPFX("FG D5_EXECUTE "),AZPFX("FG D5_PRESENT "),AZPFX("FG D5_FENCE "),AZPFX("FG D5_FENCE_DONE "),AZPFX("FG D6_LIST "),AZPFX("FG D6_FINAL_EXECUTE "),AZPFX("FG D6_FINAL_RECORD "),AZPFX("FG TRANSFER_"),AZPFX("FG PROBE_COPY "),AZPFX("FG INVALIDATE "),AZPFX("FG STAGE_SUBMIT "),AZPFX("FG CAMERA_RECORD "),AZPFX("FG CORE_RECORD "),AZPFX("FG FINAL_RECORD "),AZPFX("FG DEFERRED_READY "),AZPFX("FG DEFERRED_REUSE "),AZPFX("FG DEFERRED_PENDING "),AZPFX("FG MENU_GATE_FINAL "),AZPFX("FG MENU_GATE_READY "),AZPFX("FG PRESENT_SKIP "),AZPFX("FG D9_PRESENT ")};
    #undef AZPFX
    for(const auto &p:prefixes)if(!std::strncmp(fmt,p.s,p.len))return true;
    return false;
}
long long qpc(){LARGE_INTEGER t{};QueryPerformanceCounter(&t);return t.QuadPart;}
void log(const char *fmt,...){
    if(!logfile||(owned_play_compact&&compact_detail(fmt)))return;
    va_list a;va_start(a,fmt);std::vfprintf(logfile,fmt,a);va_end(a);
    std::fputc('\n',logfile);
    static std::atomic<uint64_t> log_seq{0};
    if(!owned_play_compact||(log_seq.fetch_add(1,std::memory_order_relaxed)&63u)==0||
       std::strstr(fmt,"OFF")||std::strstr(fmt,"ERROR")||std::strstr(fmt,"FATAL")||
       std::strstr(fmt,"FAIL")||std::strstr(fmt,"BLOCK"))
        std::fflush(logfile);
}
// Separate diagnostic stream: never hold its FILE lock while acquiring metadata.
void lock_event(const char *site,const char *phase,uint64_t call=0,HRESULT hr=E_PENDING){
    if(!locklog)return;
    std::fprintf(locklog,"LOCK site=%s phase=%s tid=%lu ownerTid=%lu depth=%u call=%llu hr=%08lx qpc=%lld\n",
        site,phase,(unsigned long)GetCurrentThreadId(),(unsigned long)metadata_owner.load(std::memory_order_relaxed),metadata_depth,call,(unsigned long)hr,qpc());
    std::fflush(locklog);
}
struct TraceGuard {
    const char *site;uint64_t call;
    std::unique_lock<MetadataMutex> g;
    TraceGuard(const char *s,uint64_t c=0):site(s),call(c),g(lock,std::defer_lock){acquire();}
    void acquire(){lock_event(site,"acquire",call);g.lock();lock_event(site,"acquired",call);}
    void release(){lock_event(site,"release",call);g.unlock();lock_event(site,"released",call);}
    ~TraceGuard(){if(g.owns_lock())release();}
};
bool env(const wchar_t *n){wchar_t s[2];return GetEnvironmentVariableW(n,s,2)==1&&s[0]==L'1';}
void transition_clock(){
    if(!transition_trace)return;
    FILETIME created{},exited{},kernel{},user{},utc{};
    LARGE_INTEGER frequency{},begin{},end{};
    if(!GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user)||
       !QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0||!QueryPerformanceCounter(&begin))return;
    GetSystemTimeAsFileTime(&utc);
    if(!QueryPerformanceCounter(&end)||end.QuadPart<begin.QuadPart)return;
    const auto start=(uint64_t(created.dwHighDateTime)<<32)|created.dwLowDateTime;
    const auto wall=(uint64_t(utc.dwHighDateTime)<<32)|utc.dwLowDateTime;
    if(!start)return;
    const auto pid=GetCurrentProcessId();
    log("FG TRANSITION_CLOCK session=%lu_%llu pid=%lu processStartFileTime=%llu qpcFrequency=%lld qpc=%lld qpcBegin=%lld qpcEnd=%lld utcFileTime=%llu",
        (unsigned long)pid,start,(unsigned long)pid,start,frequency.QuadPart,end.QuadPart,begin.QuadPart,end.QuadPart,wall);
}
bool native_gameplay_gate=false,native_gameplay_ready=false;
bool gameplay_gate(){
    if(native_gameplay_gate)return native_gameplay_ready;
    wchar_t p[1024];DWORD n=GetEnvironmentVariableW(L"FH2_STREAMLINE_ACTIVE_FILE",p,1024);
    return n&&n<1024&&GetFileAttributesW(p)!=INVALID_FILE_ATTRIBUTES;
}
ComPtr<ID3D12Device> device;
ComPtr<ID3D12CommandQueue> present_queue;
IDXGISwapChain1 *managed=nullptr; // borrowed identity only, no permanent chain/buffer ref
PFun_slGetNativeInterface *get_native=nullptr;
PFun_slGetNewFrameToken *new_token=nullptr;
PFun_slSetConstants *set_constants=nullptr;
PFun_slSetTagForFrame *set_tag=nullptr;
PFun_slPCLSetMarker *marker=nullptr;
PFun_slDLSSGSetOptions *set_options=nullptr;
PFun_slDLSSGGetState *get_state=nullptr;
PFun_slReflexSetOptions *reflex_options=nullptr;
sl::DLSSGOptions options;
bool initialized=false, enabled=false, armed=false, hdr=false, shape=false, fatal=false;
bool owned_sdr_trial=false;
bool chain_resizing=false,chain_color_changing=false,chain_color_transition=false;
unsigned chain_color_space=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
bool managed_color_ready(){
    return !chain_resizing&&!chain_color_changing&&
        (owned_sdr_trial?chain_color_space==DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:hdr);
}
// Exact observed FH2 UAV chain: producer diagnostics only, never FG-ready.
bool uav_probe=false;
// D6.1 independent diagnostic opt-ins; never influence strict eligibility.
bool probe_final_write_enabled=false,probe_live_list_read_enabled=false;
bool probe_managed_only=false,probe_light_observe=false,probe_timeline_enabled=false;
bool probe_contract_enabled=false,probe_owned_enabled=false,observe_deferred_output=false;
bool verify_owned_output=false,verify_physical_output=false;
bool trace_physical_transfer=false,read_on_physical_writer=false;
bool producer_ready(){return (probe_owned_enabled||observe_deferred_output)?uav_probe:((shape&&!probe_light_observe)||uav_probe);}
uint64_t generation=1, serial=0, last_resolve=0, last_generation=0, last_tick=0;
unsigned last_blur_permille=1000;
// Revision includes begin/end boundaries, even when no generation changes.
uint64_t chain_revision=1;
bool chain_cached=false;
IDXGISwapChain3 *chain_interface=nullptr; // compare only; never dereference
std::array<ID3D12Resource*,3> chain_resources{}; // value identities only
azchain::Stamp chain_stamp(){return {reinterpret_cast<uintptr_t>(managed),generation,chain_revision};}
bool chain_current(azchain::Stamp stamp){
    return azchain::publishable(stamp,chain_stamp(),chain_resizing||chain_color_changing);
}
void invalidate_chain_cache(){
    sr_resolution_ready.store(false);fg800_current_ready.store(false);
    ++chain_revision;chain_cached=false;chain_interface=nullptr;chain_resources={};
    shape=false;uav_probe=false;
}
uint64_t cookie_serial=0, recording_serial=0, submission_serial=0;
uint32_t token_serial=0;
bool menu_gate_enabled=false;
azmenu::Gate menu_gate;
azaux::Boundary aux_final;
wchar_t menu_permit_path[1024]{};
bool menu_permit_configured=false,menu_permit_logged=false;
void menu_suspend(const char *reason,bool transition=false){
    if(!menu_gate_enabled)return;
    aux_final.clear(generation);
    if(transition)menu_gate.invalidate_transition(generation,serial);
    else menu_gate.suspend(generation,serial);
    log("FG MENU_GATE_SUSPEND reason=%s generation=%llu cutPacket=%llu transitionPending=%d spanRequiredMs=%u qpc=%lld",
        reason,generation,menu_gate.cut,menu_gate.transition_pending,menu_gate.required_span_ms(),qpc());
}
bool menu_permit(){
    if(!menu_gate_enabled||!menu_permit_configured)return true;
    // Single level observation at the existing managed Present boundary.
    // Missing/unreadable path or directory => inhibited. No wait loop,
    // no game file changes, no input-key heuristic and no native Present.
    const DWORD attrs=GetFileAttributesW(menu_permit_path);
    const DWORD error=attrs==INVALID_FILE_ATTRIBUTES?GetLastError():0;
    const bool allowed=attrs!=INVALID_FILE_ATTRIBUTES&&!(attrs&FILE_ATTRIBUTE_DIRECTORY);
    const bool changed=menu_gate.observe_permit(generation,serial,allowed);
    if(changed||!menu_permit_logged){
        menu_permit_logged=true;
        log("FG MENU_TRANSITION_PERMIT allowed=%d generation=%llu cutPacket=%llu transitionPending=%d spanRequiredMs=%u error=%lu qpc=%lld",
            allowed,generation,menu_gate.cut,menu_gate.transition_pending,menu_gate.required_span_ms(),(unsigned long)error,qpc());
    }
    return allowed;
}
unsigned menu_env_uint(const wchar_t *key,unsigned fallback,unsigned lo,unsigned hi){
    wchar_t buf[24]{};DWORD n=GetEnvironmentVariableW(key,buf,_countof(buf));
    if(!n||n>=_countof(buf))return fallback;
    wchar_t *end=nullptr;auto v=std::wcstoul(buf,&end,10);
    return end==buf+n&&v>=lo&&v<=hi?static_cast<unsigned>(v):fallback;
}
struct Fence {
    ComPtr<ID3D12Fence> f;uint64_t value=0;
    bool done()const{if(!f||!value)return false;auto v=f->GetCompletedValue();return v!=UINT64_MAX&&v>=value;}
    explicit operator bool()const{return f&&value;}
};
struct Stage {
    uint64_t record=0,game_record=0; bool retired=false,submitted=false;
    ID3D12CommandQueue *queue=nullptr;Fence fence;
    bool safe()const{return !record||(retired&&(!submitted||fence.done()));}
};
struct Packet {
    uint64_t id=0,resolve=0,seq=0,gen=0;
    bool reset=false,bad=false,presented=false,tagged=false,quarantined=false,probe_only=false;
    bool guide_initialized=false,core_initialized=false,hud_initialized=false,d13_pinned=false;
    float jitter_x=0,jitter_y=0; // SR viewport jitter (pixels) of the scene that produced this packet
    bool owned_color_initialized=false;
    uint64_t owned_source=0;
    unsigned blur_permille=1000;
    Stage camera,core,final;
    Fence consumption,owned_output;
    ComPtr<ID3D12Resource> camera_tex,camera_rb,depth,mv,hud,owned_color;
    // Proxy-private HUDless source must survive the native clone recording.
    // No swapchain/backbuffer reference is kept here.
    ComPtr<ID3D12Resource> final_source;
    ComPtr<ID3D12DescriptorHeap> camera_heap;
    sl::FrameToken *token=nullptr;
};
constexpr unsigned default_deferred_slots=4, reserved_deferred_slots=6;
unsigned deferred_slots=default_deferred_slots;
constexpr unsigned deferred_begin=slots+d13_max_samples;
std::array<Packet,deferred_begin+reserved_deferred_slots> ring{};
uint64_t deferred_generation=0,deferred_observed_resolve=0;
bool is_deferred_slot(const Packet &p){return &p>=&ring[deferred_begin]&&&p<=&ring.back();}
bool d13_wants_sample(uint64_t resolve);
void d13_reserve(Packet &p);
void d13_retire(uint64_t record_id);
void d13_repeat(uint64_t record_id);
void d13_submitted(uint64_t record_id,uint64_t submit,ID3D12CommandQueue *q,const Fence &f);
Packet *find_packet(uint64_t id){
    if(!id)return nullptr;for(auto &p:ring)if(p.id==id)return &p;return nullptr;
}
void off(const char *reason,bool keep_gate=false){
    // A true active history failure starts a new epoch. A producer-side
    // invalidation has already set the cutoff; do not move it again here.
    // keep_gate: the caller (user toggle) applies its own gate policy.
    if(!keep_gate&&armed&&menu_gate_enabled&&menu_gate.active)menu_suspend(reason);
    if(armed&&set_options){options.mode=sl::DLSSGMode::eOff;
        lock_event("sdk_off","enter");
        auto r=set_options(sl::ViewportHandle(0),options);
        lock_event("sdk_off","return",0,static_cast<HRESULT>(r));
        log("FG OFF reason=%s result=%u generation=%llu qpc=%lld",reason,(unsigned)r,generation,qpc());
        if(r!=sl::Result::eOk)fatal=true;
    }
    armed=false;last_resolve=last_generation=last_tick=0;last_blur_permille=1000;
}
bool packet_stages_safe(Packet &p){
    if(p.quarantined||!p.camera.safe()||!p.core.safe()||!p.final.safe())return false;
    // SDK consumes the packet-owned clone, never the private source. Drop
    // this extra ref after exact native stage retirement, even if the packet
    // must remain pinned for SDK consumption. Reuse existing fence checks.
    p.final_source.Reset();
    return true;
}
void reset_metadata(Packet &p){
    p.id=p.resolve=p.seq=p.gen=0;p.reset=p.bad=p.presented=p.tagged=p.quarantined=p.probe_only=false;
    p.owned_source=0;p.blur_permille=1000;p.jitter_x=p.jitter_y=0;
    p.owned_output={};p.final_source.Reset();
    p.camera={};p.core={};p.final={};p.consumption={};p.token=nullptr;
}
// Probe packets never acquire an SDK token. Keep all existing stage
// retirement/fence guards; correct only the 12-slot observation boundary.
constexpr bool probe_window_elapsed(uint64_t resolve,uint64_t previous){
    return resolve>=previous&&resolve-previous>=slots;
}
static_assert(!probe_window_elapsed(111,100)&&probe_window_elapsed(112,100)&&!probe_window_elapsed(99,100));
Packet *allocate(uint64_t resolve,uint64_t seq){
    if(d13_wants_sample(resolve))for(unsigned i=slots;i<deferred_begin;++i){
        auto &p=ring[i];if(p.id)continue;
        p.id=++serial;p.resolve=resolve;p.seq=seq;p.gen=generation;p.probe_only=true;p.d13_pinned=true;
        d13_reserve(p);return &p;
    }
    if(observe_deferred_output&&uav_probe)for(unsigned i=deferred_begin;i<deferred_begin+deferred_slots;++i){
        auto &p=ring[i];
        if(p.id&&packet_stages_safe(p)&&
           (!p.owned_output||p.owned_output.done())&&(!p.tagged||(p.consumption&&p.consumption.done()))&&
           (p.bad||p.gen!=generation||(p.gen==deferred_generation&&p.resolve<=deferred_observed_resolve))){
            log("FG DEFERRED_REUSE generation=%llu packet=%llu resolve=%llu slot=%u qpc=%lld",
                p.gen,p.id,p.resolve,i-deferred_begin,qpc());
            reset_metadata(p);
        }
        if(!p.id){
            p.id=++serial;p.resolve=resolve;p.seq=seq;p.gen=generation;p.probe_only=true;
            return &p;
        }
    }
    for(unsigned i=0;i<slots;++i){auto &p=ring[i];
        if(p.id&&packet_stages_safe(p)&&
          (!p.tagged||(!p.quarantined&&p.consumption.done()))&&
          (p.bad||p.presented||p.gen!=generation||(p.probe_only?probe_window_elapsed(resolve,p.resolve):resolve>p.resolve+slots))){
            if(p.probe_only)log("FG PROBE_RETIRE resolve=%llu packet=%llu generation=%llu cameraSubmitted=%d cameraDone=%d coreSubmitted=%d coreDone=%d finalSubmitted=%d finalDone=%d bad=%d qpc=%lld",p.resolve,p.id,p.gen,p.camera.submitted,p.camera.fence.done(),p.core.submitted,p.core.fence.done(),p.final.submitted,p.final.fence.done(),p.bad,qpc());
            reset_metadata(p);
        }
        if(!p.id){p.id=++serial;p.resolve=resolve;p.seq=seq;p.gen=generation;p.probe_only=uav_probe;return &p;}
    }
    log("FG SKIP reason=ring_busy resolve=%llu",(unsigned long long)resolve);return nullptr;
}
Packet *packet_for(uint64_t resolve,uint64_t seq){
    Packet *match=nullptr;
    for(auto &p:ring)if(p.id&&!p.bad&&!p.presented&&p.resolve==resolve&&p.seq==seq&&p.gen==generation){
        if(match)return nullptr;match=&p;
    }
    return match;
}
Packet *final_packet(uint64_t resolve){
    Packet *match=nullptr;
    for(auto &p:ring)if(p.id&&!p.bad&&!p.presented&&p.resolve==resolve&&p.gen==generation&&p.core.record){
        if(match)return nullptr;match=&p;
    }
    return match;
}
bool rgb10_geometry(const D3D12_RESOURCE_DESC &d){
    return d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&d.Width==ow&&d.Height==oh&&
      d.DepthOrArraySize==1&&d.MipLevels==1&&d.SampleDesc.Count==1&&d.Format==DXGI_FORMAT_R10G10B10A2_UNORM;
}
bool rgb10(ID3D12Resource *r){
    if(!r)return false;auto d=r->GetDesc();
    return rgb10_geometry(d)&&!(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}
bool observed_uav_shape(ID3D12Resource *r){
    if(!r)return false;auto d=r->GetDesc();
    return rgb10_geometry(d)&&d.Flags==(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}
// Optional bounded chain diagnostics; do not relax the lineage contract.
struct CookieDiagnostic {
    bool descriptor_ok=false,read_attempted=false,write_attempted=false;
    HRESULT read_hr=E_PENDING,write_hr=E_PENDING;
    UINT read_size=0;
};
uint64_t identity_cookie(ID3D12Resource *r,CookieDiagnostic *diag){
    uint64_t v=0;UINT n=sizeof(v);
    HRESULT hr=r->GetPrivateData(cookie_guid,&n,&v);
    if(diag){diag->read_attempted=true;diag->read_hr=hr;diag->read_size=n;}
    if(SUCCEEDED(hr)&&n==sizeof(v)&&v)return v;
    v=++cookie_serial;hr=r->SetPrivateData(cookie_guid,sizeof(v),&v);
    if(diag){diag->write_attempted=true;diag->write_hr=hr;}
    return SUCCEEDED(hr)?v:0;
}
uint64_t cookie(ID3D12Resource *r,CookieDiagnostic *diag=nullptr){
    bool ok=rgb10(r);if(diag)diag->descriptor_ok=ok;
    return ok?identity_cookie(r,diag):0;
}
// Register UAV identities only via chain_info, never as strict copy inputs.
std::array<uint64_t,3> probe_bb{};
uint64_t observed_cookie(ID3D12Resource *r){
    if(!uav_probe||!observed_uav_shape(r))return 0;
    uint64_t v=0;UINT n=sizeof(v);
    return SUCCEEDED(r->GetPrivateData(cookie_guid,&n,&v))&&n==sizeof(v)&&v&&
      std::find(probe_bb.begin(),probe_bb.end(),v)!=probe_bb.end()?v:0;
}
uint64_t write_cookie(ID3D12Resource *r){auto c=cookie(r);return c?c:observed_cookie(r);}
// Diagnostic-only native work metadata. No resource/heap COM references retained.
struct ProbeHeap { SIZE_T cpu=0; uint64_t gpu=0; UINT count=0,inc=0; };
struct ProbeView { uint64_t identity=0; unsigned kind=0,format=0; };
struct ProbeRange { unsigned root=0,kind=0,reg=0,space=0,offset=0,count=0; };
struct ProbeRoot { std::vector<ProbeRange> ranges; bool complete=false; };
struct ProbeBinding { SIZE_T cpu=0; uint64_t gpu=0; unsigned root=0,kind=0,reg=0,space=0; ProbeView at_record; };
struct ProbeWork {
    const char *method=nullptr; uint64_t dst=0; uintptr_t pso=0,root=0;
    unsigned a=0,b=0,c=0,ordinal=0; bool root_known=false,truncated=false;
    std::vector<ProbeBinding> bindings;
};
struct ProbeState {
    uintptr_t pso=0,graphics_root=0,compute_root=0;
    ProbeHeap heap; std::array<uint64_t,64> graphics{},compute{};
};
enum Kind { invalid,copy,cam,core,final,probe_full_copy,probe_other_copy };
struct Op {Kind kind;uint64_t dst=0,src=0,packet=0;const char *reason=nullptr;unsigned a=0,b=0,c=0,flags=0;};
struct ProbeFinalWrite {
    uint64_t resolve=0,game_record=0,cookie=0,packet=0,gen=0;
    unsigned ordinal=0,missing=0;bool routed=false;
};
struct PhysicalOp {
    ID3D12Resource *dst=nullptr,*src=nullptr;
    const char *method=nullptr;
    unsigned a=0,b=0,c=0;
    std::array<char,96> source_name{};
};
struct Record {uint64_t id=0;bool known=false,submitted=false,has_private_stage=false;std::vector<Op> ops;std::array<uint64_t,8> rt{};ProbeState probe;std::vector<ProbeWork> work;
    unsigned audit_draws=0,audit_indirect=0,audit_dispatch=0,audit_bundle=0,audit_copy=0;
    uint64_t audit_copy_src=0,audit_copy_dst=0;unsigned audit_copy_kind=0,audit_copy_src_type=0,audit_copy_dst_type=0;
    size_t audit_read_ordinal=0;
    bool audit_read_distinct=false;
    uint64_t probe_lifetime=0;bool probe_open_seen=false,probe_close_seen=false;size_t probe_closed_ops=0;
    unsigned probe_origin=0;size_t probe_closed_writes=0;
    std::vector<ProbeFinalWrite> final_writes;bool probe_final_overflow=false;
    std::array<PhysicalOp,12> physical_ops{};
    unsigned physical_count=0;
    uint64_t physical_generation=0;
    bool physical_overflow=false;
    std::shared_ptr<std::atomic<bool>> alive;
};
struct LifeSentinel final : IUnknown {
    std::atomic<ULONG> refs{1};
    std::shared_ptr<std::atomic<bool>> alive;
    std::atomic<uint64_t> *dead_counter;
    LifeSentinel(std::shared_ptr<std::atomic<bool>> a,std::atomic<uint64_t> *c):alive(std::move(a)),dead_counter(c){}
    ~LifeSentinel(){
        if(alive)alive->store(false,std::memory_order_release);
        if(dead_counter)dead_counter->fetch_add(1,std::memory_order_relaxed);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid,void **ppv) override {
        if(!ppv)return E_POINTER;
        if(riid==__uuidof(IUnknown)){*ppv=static_cast<IUnknown*>(this);AddRef();return S_OK;}
        *ppv=nullptr;return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return refs.fetch_add(1,std::memory_order_relaxed)+1;}
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n=refs.fetch_sub(1,std::memory_order_acq_rel)-1;
        if(n==0)delete this;
        return n;
    }
};
static std::shared_ptr<std::atomic<bool>> attach_life_sentinel(ID3D12Object *obj,const GUID &guid,std::atomic<uint64_t> *counter){
    if(!obj)return nullptr;
    auto flag=std::make_shared<std::atomic<bool>>(true);
    auto *s=new (std::nothrow) LifeSentinel(flag,counter);
    if(!s)return nullptr;
    HRESULT hr=obj->SetPrivateDataInterface(guid,s);
    s->Release();
    return SUCCEEDED(hr)?flag:nullptr;
}
constexpr GUID kRecordLifeGuid={0x7f1a4b20,0x91c3,0x4d8e,{0xa2,0x51,0x3c,0x8b,0x19,0x64,0xe0,0x11}};
std::atomic<uint64_t> dead_records_count{0};
uint64_t last_swept_records=0;
struct Provenance {uint64_t packet=0,record=0,submit=0,gen=0;ID3D12CommandQueue *queue=nullptr;Fence fence;};
std::unordered_map<ID3D12GraphicsCommandList*,Record> records;
std::unordered_map<uint64_t,Provenance> lineage;
std::unordered_map<SIZE_T,uint64_t> rtv_map;
std::array<uint64_t,3> bb{};
bool is_bb(uint64_t c){return c&&(std::find(bb.begin(),bb.end(),c)!=bb.end()||(uav_probe&&std::find(probe_bb.begin(),probe_bb.end(),c)!=probe_bb.end()));}
void sweep_dead_records(){
    uint64_t cur=dead_records_count.load(std::memory_order_relaxed);
    if(cur==last_swept_records)return;
    last_swept_records=cur;
    for(auto it=records.begin();it!=records.end();){
        if(it->second.alive&&!it->second.alive->load(std::memory_order_acquire))it=records.erase(it);
        else ++it;
    }
}
Record &record(ID3D12GraphicsCommandList *cl){
    auto &r=records[cl];
    if(r.alive&&!r.alive->load(std::memory_order_acquire)){r={};}
    if(!r.alive&&cl)r.alive=attach_life_sentinel(cl,kRecordLifeGuid,&dead_records_count);
    if(!r.id)r.id=++recording_serial;
    return r;
}
void add(ID3D12GraphicsCommandList *cl,Op op){
    if(!cl||cl->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT)return;
    auto &r=record(cl);
    if(r.ops.size()>=4096){
        // A stage may already have recorded private GPU work. If the op
        // cannot be tracked, a later Reset cannot prove it never executed.
        if(op.packet)if(auto *p=find_packet(op.packet)){p->bad=true;p->quarantined=true;}
        fatal=true;return;
    }
    r.ops.push_back(op);
}
void invalidate(ID3D12GraphicsCommandList *cl,uint64_t dst,const char *reason=nullptr,unsigned a=0,unsigned b=0,unsigned c=0,unsigned flags=0){if(dst)add(cl,{invalid,dst,0,0,reason,a,b,c,flags});}
void retire(ID3D12GraphicsCommandList *cl){
    sweep_dead_records();
    auto &r=record(cl);d13_retire(r.id);
    auto keep_alive=r.alive;
    for(auto &p:ring)for(auto *s:{&p.camera,&p.core,&p.final}){
        if(s->record!=r.id)continue;
        s->retired=true;
        if(!s->submitted){
            p.bad=true;
            // Quarantined stages lack a reliable submission proof. Keep
            // their resources even on Reset. A proven abandoned stage's
            // recorded transitions did not run; discard assumed states.
            if(p.quarantined)continue;
            if(s==&p.core){p.core_initialized=false;p.depth.Reset();p.mv.Reset();}
            if(s==&p.final){
                p.hud_initialized=false;p.hud.Reset();p.final_source.Reset();
                p.owned_color_initialized=false;p.owned_color.Reset();p.owned_source=0;
            }
        }
    }
    r={};r.alive=std::move(keep_alive);r.id=++recording_serial;r.known=true;
}
struct Patch{std::atomic<void **> slot{nullptr};std::atomic<void *> original{nullptr};};
std::array<Patch,128> patches{};
std::atomic<size_t> patch_count{0};
struct PatchCache{void **slot=nullptr;void *orig=nullptr;};
thread_local std::array<PatchCache,32> patch_tls_cache{};
void **vslot(void *o,unsigned n){return &(*reinterpret_cast<void***>(o))[n];}
void *find_original(void **s){
    const size_t key=(reinterpret_cast<uintptr_t>(s)>>3)&(patch_tls_cache.size()-1);
    auto &entry=patch_tls_cache[key];
    if(entry.slot==s&&entry.orig)return entry.orig;
    const size_t n=patch_count.load(std::memory_order_acquire);
    for(size_t i=0;i<n;++i){
        if(patches[i].slot.load(std::memory_order_acquire)==s){
            void *orig=patches[i].original.load(std::memory_order_relaxed);
            entry={s,orig};
            return orig;
        }
    }
    // An installed hook must always have its original.
    std::abort();
}
template<class F> F original(void *o,unsigned n){
    return reinterpret_cast<F>(find_original(vslot(o,n)));
}
bool patch(void *o,unsigned n,void *fn){
    std::lock_guard<std::mutex> g(patch_lock);
    auto *s=vslot(o,n);
    const size_t count=patch_count.load(std::memory_order_relaxed);
    for(size_t i=0;i<count;++i)if(patches[i].slot.load(std::memory_order_relaxed)==s)return *s==fn;
    if(!*s||*s==fn||count>=patches.size())return false;
    DWORD old=0,tmp=0;if(!VirtualProtect(s,sizeof(void*),PAGE_EXECUTE_READWRITE,&old))return false;
    patches[count].original.store(*s,std::memory_order_relaxed);
    patches[count].slot.store(s,std::memory_order_release);
    patch_count.store(count+1,std::memory_order_release);
    InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(s),fn);
    VirtualProtect(s,sizeof(void*),old,&tmp);return true;
}
template<class T> bool hook(void *o,unsigned n,T fn){return patch(o,n,reinterpret_cast<void*>(fn));}
#include "streamline_transfer_probe.inl"
#include "streamline_physical_transfer.inl"
void STDMETHODCALLTYPE copy_resource(ID3D12GraphicsCommandList *cl,ID3D12Resource *d,ID3D12Resource *s){
    auto fn=original<decltype(&copy_resource)>(cl,17);
    {std::lock_guard<MetadataMutex> g(lock);if(transition_trace||fg800_opt_in.load()){auto &audit=record(cl);++audit.audit_copy;audit.audit_copy_src=write_cookie(s);audit.audit_copy_dst=write_cookie(d);audit.audit_copy_kind=1;}uint64_t dst=cookie(d),src=cookie(s);
     record_physical(cl,d,s,"CopyResource");
     if(dst)add(cl,{src&&src!=dst?copy:invalid,dst,src,0,"CopyResource"});
     else if(auto probe=observed_cookie(d)){if(probe_final_write_enabled)probe_track_source(src);add(cl,{src?probe_full_copy:probe_other_copy,probe,src,0,"CopyResource"});}}
    fn(cl,d,s);
}
void STDMETHODCALLTYPE copy_region(ID3D12GraphicsCommandList *cl,const D3D12_TEXTURE_COPY_LOCATION *d,UINT x,UINT y,UINT z,const D3D12_TEXTURE_COPY_LOCATION *s,const D3D12_BOX *b){
    auto fn=original<decltype(&copy_region)>(cl,16);
    {std::lock_guard<MetadataMutex> g(lock);
     if(transition_trace||fg800_opt_in.load()){
         auto &audit=record(cl);
         ++audit.audit_copy;
         audit.audit_copy_src=s?write_cookie(s->pResource):0;
         audit.audit_copy_dst=d?write_cookie(d->pResource):0;
         audit.audit_copy_kind=2;
         audit.audit_copy_src_type=s?unsigned(s->Type):UINT_MAX;
         audit.audit_copy_dst_type=d?unsigned(d->Type):UINT_MAX;
         audit.audit_read_ordinal=audit.ops.size();
         audit.audit_read_distinct=s&&d&&s->pResource&&d->pResource&&s->pResource!=d->pResource&&
             is_bb(audit.audit_copy_src)&&!observed_uav_shape(d->pResource);
     }
     if(d&&s)record_physical(cl,d->pResource,s->pResource,"CopyTextureRegion",d->Type,s->Type,b!=nullptr);
     uint64_t dst=d?cookie(d->pResource):0,src=s?cookie(s->pResource):0;
     uint64_t probe=!dst&&d?observed_cookie(d->pResource):0;
     bool full=(dst||probe)&&s&&x==0&&y==0&&z==0&&
       d->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX&&s->Type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX&&
       d->SubresourceIndex==0&&s->SubresourceIndex==0&&(!b||(b->left==0&&b->top==0&&b->front==0&&b->right==ow&&b->bottom==oh&&b->back==1));
     if(dst)add(cl,{full&&src&&dst!=src?copy:invalid,dst,src,0,"CopyTextureRegion",x,y,z});
     else if(probe){if(probe_final_write_enabled)probe_track_source(src);add(cl,{full&&src?probe_full_copy:probe_other_copy,probe,src,0,"CopyTextureRegion",x,y,z});}}
    fn(cl,d,x,y,z,s,b);
}
HRESULT STDMETHODCALLTYPE reset_list(ID3D12GraphicsCommandList *cl,ID3D12CommandAllocator *a,ID3D12PipelineState *p){
    auto fn=original<decltype(&reset_list)>(cl,10);
    FreezeBoundary call(AZFT_NATIVE_RESET,a,cl);
    auto hr=fn(cl,a,p);call.finish(hr);
    if(SUCCEEDED(hr)){
        FreezeBoundary retirement(AZFT_NATIVE_RETIRE,a,cl);
        std::lock_guard<MetadataMutex> g(lock);retire(cl);probe_record_open(cl,2);record(cl).probe.pso=reinterpret_cast<uintptr_t>(p);
    }return hr;
}
void STDMETHODCALLTYPE clear_state(ID3D12GraphicsCommandList *cl,ID3D12PipelineState *p){
    auto fn=original<decltype(&clear_state)>(cl,11);
    {std::lock_guard<MetadataMutex> g(lock);auto &r=record(cl);r.rt={};r.probe={};r.probe.pso=reinterpret_cast<uintptr_t>(p);}fn(cl,p);
}
void STDMETHODCALLTYPE barriers(ID3D12GraphicsCommandList *cl,UINT n,const D3D12_RESOURCE_BARRIER *b){
    auto fn=original<decltype(&barriers)>(cl,26);
    {std::lock_guard<MetadataMutex> g(lock);
     for(UINT i=0;b&&i<n;++i){
        if(b[i].Type==D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
            record_physical(cl,b[i].Transition.pResource,nullptr,"Transition",
                b[i].Transition.StateBefore,b[i].Transition.StateAfter,b[i].Transition.Subresource);
        if(b[i].Type==D3D12_RESOURCE_BARRIER_TYPE_TRANSITION&&
           (b[i].Transition.StateAfter&(D3D12_RESOURCE_STATE_RENDER_TARGET|D3D12_RESOURCE_STATE_COPY_DEST|D3D12_RESOURCE_STATE_UNORDERED_ACCESS|D3D12_RESOURCE_STATE_RESOLVE_DEST)))
             invalidate(cl,write_cookie(b[i].Transition.pResource),"Transition",(unsigned)b[i].Transition.StateBefore,(unsigned)b[i].Transition.StateAfter,b[i].Transition.Subresource,(unsigned)b[i].Flags);
        else if(b[i].Type==D3D12_RESOURCE_BARRIER_TYPE_ALIASING){
             invalidate(cl,write_cookie(b[i].Aliasing.pResourceBefore),"AliasBefore");invalidate(cl,write_cookie(b[i].Aliasing.pResourceAfter),"AliasAfter");}
     }}
    fn(cl,n,b);
}
void STDMETHODCALLTYPE create_rtv(ID3D12Device *d,ID3D12Resource *r,const D3D12_RENDER_TARGET_VIEW_DESC *desc,D3D12_CPU_DESCRIPTOR_HANDLE h){
    auto fn=original<decltype(&create_rtv)>(d,20);fn(d,r,desc,h);
    std::lock_guard<MetadataMutex> g(lock);
    uint64_t c=write_cookie(r);
    if(c)rtv_map[h.ptr]=c;else rtv_map.erase(h.ptr);
}
void STDMETHODCALLTYPE copy_desc_simple(ID3D12Device *d,UINT n,D3D12_CPU_DESCRIPTOR_HANDLE dst,D3D12_CPU_DESCRIPTOR_HANDLE src,D3D12_DESCRIPTOR_HEAP_TYPE type){
    auto fn=original<decltype(&copy_desc_simple)>(d,24);fn(d,n,dst,src,type);
    if(type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV){if(!probe_light_observe){std::lock_guard<MetadataMutex> g(lock);probe_copy_views(d,1,&dst,&n,1,&src,&n);}return;}
    if(type!=D3D12_DESCRIPTOR_HEAP_TYPE_RTV)return;
    std::lock_guard<MetadataMutex> g(lock);UINT inc=d->GetDescriptorHandleIncrementSize(type);
    for(UINT i=0;i<n;++i){
        auto it=rtv_map.find(src.ptr+SIZE_T(i)*inc);
        SIZE_T dh=dst.ptr+SIZE_T(i)*inc;
        if(it!=rtv_map.end()&&it->second)rtv_map[dh]=it->second;
        else rtv_map.erase(dh);
    }
}
void STDMETHODCALLTYPE copy_desc(ID3D12Device *d,UINT nd,const D3D12_CPU_DESCRIPTOR_HANDLE *ds,const UINT *dn,UINT ns,const D3D12_CPU_DESCRIPTOR_HANDLE *ss,const UINT *sn,D3D12_DESCRIPTOR_HEAP_TYPE type){
    auto fn=original<decltype(&copy_desc)>(d,23);fn(d,nd,ds,dn,ns,ss,sn,type);
    if(type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV){if(!probe_light_observe){std::lock_guard<MetadataMutex> g(lock);probe_copy_views(d,nd,ds,dn,ns,ss,sn);}return;}
    if(type!=D3D12_DESCRIPTOR_HEAP_TYPE_RTV)return;
    std::lock_guard<MetadataMutex> g(lock);UINT inc=d->GetDescriptorHandleIncrementSize(type),a=0;
    std::vector<uint64_t> values;
    for(UINT i=0;i<ns;++i)for(UINT j=0;j<(sn?sn[i]:1);++j){
        auto it=rtv_map.find(ss[i].ptr+SIZE_T(j)*inc);
        values.push_back(it!=rtv_map.end()?it->second:0);
    }
    for(UINT i=0;i<nd;++i)for(UINT j=0;j<(dn?dn[i]:1);++j){
        SIZE_T dh=ds[i].ptr+SIZE_T(j)*inc;
        uint64_t v=a<values.size()?values[a]:0;++a;
        if(v)rtv_map[dh]=v;else rtv_map.erase(dh);
    }
}
void STDMETHODCALLTYPE set_rt(ID3D12GraphicsCommandList *cl,UINT n,const D3D12_CPU_DESCRIPTOR_HANDLE *rt,BOOL contiguous,const D3D12_CPU_DESCRIPTOR_HANDLE *ds){
    auto fn=original<decltype(&set_rt)>(cl,46);
    {std::lock_guard<MetadataMutex> g(lock);auto &r=record(cl);r.rt={};
     UINT inc=device?device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV):0;
     for(UINT i=0;rt&&i<n&&i<r.rt.size();++i){auto h=contiguous?rt[0].ptr+SIZE_T(i)*inc:rt[i].ptr;
        auto it=rtv_map.find(h);if(it!=rtv_map.end())r.rt[i]=it->second;}}
    fn(cl,n,rt,contiguous,ds);
}
void draw_writes(ID3D12GraphicsCommandList *cl,const char *method,unsigned a=0,unsigned b=0,unsigned c=0){auto &r=record(cl);if(transition_trace||fg800_opt_in.load()){if(method&&!std::strcmp(method,"ExecuteBundle"))++r.audit_bundle;else ++r.audit_draws;}for(auto id:r.rt){invalidate(cl,id,method,a,b,c);if(uav_probe&&!probe_light_observe&&is_bb(id))probe_work(r,method,id,false,a,b,c);}}
void STDMETHODCALLTYPE draw(ID3D12GraphicsCommandList *cl,UINT a,UINT b,UINT c,UINT d){
    auto fn=original<decltype(&draw)>(cl,12);
    {std::lock_guard<MetadataMutex> g(lock);draw_writes(cl,"DrawInstanced",a,b,c);}fn(cl,a,b,c,d);
}
void STDMETHODCALLTYPE draw_indexed(ID3D12GraphicsCommandList *cl,UINT a,UINT b,UINT c,INT d,UINT e){
    auto fn=original<decltype(&draw_indexed)>(cl,13);
    {std::lock_guard<MetadataMutex> g(lock);draw_writes(cl,"DrawIndexedInstanced",a,b,c);}fn(cl,a,b,c,d,e);
}
void STDMETHODCALLTYPE clear_rtv(ID3D12GraphicsCommandList *cl,D3D12_CPU_DESCRIPTOR_HANDLE h,const FLOAT col[4],UINT n,const D3D12_RECT *r){
    auto fn=original<decltype(&clear_rtv)>(cl,48);
    {std::lock_guard<MetadataMutex> g(lock);auto i=rtv_map.find(h.ptr);if(i!=rtv_map.end())invalidate(cl,i->second,"ClearRTV",n);}fn(cl,h,col,n,r);
}
void STDMETHODCALLTYPE resolve_sub(ID3D12GraphicsCommandList *cl,ID3D12Resource *d,UINT di,ID3D12Resource *s,UINT si,DXGI_FORMAT f){
    auto fn=original<decltype(&resolve_sub)>(cl,19);
    {std::lock_guard<MetadataMutex> g(lock);invalidate(cl,write_cookie(d),"ResolveSubresource",di,si,(unsigned)f);}fn(cl,d,di,s,si,f);
}
void STDMETHODCALLTYPE discard(ID3D12GraphicsCommandList *cl,ID3D12Resource *r,const D3D12_DISCARD_REGION *reg){
    auto fn=original<decltype(&discard)>(cl,51);
    {std::lock_guard<MetadataMutex> g(lock);invalidate(cl,write_cookie(r),"DiscardResource");}fn(cl,r,reg);
}
void STDMETHODCALLTYPE bundle(ID3D12GraphicsCommandList *cl,ID3D12GraphicsCommandList *b){
    auto fn=original<decltype(&bundle)>(cl,27);
    {std::lock_guard<MetadataMutex> g(lock);draw_writes(cl,"ExecuteBundle");}fn(cl,b);
}
void STDMETHODCALLTYPE clear_uav_u(ID3D12GraphicsCommandList *cl,D3D12_GPU_DESCRIPTOR_HANDLE g,D3D12_CPU_DESCRIPTOR_HANDLE c,ID3D12Resource *r,const UINT a[4],UINT n,const D3D12_RECT *rect){
    auto fn=original<decltype(&clear_uav_u)>(cl,49);
    {std::lock_guard<MetadataMutex> l(lock);invalidate(cl,write_cookie(r),"ClearUAVUint",n);}fn(cl,g,c,r,a,n,rect);
}
void STDMETHODCALLTYPE clear_uav_f(ID3D12GraphicsCommandList *cl,D3D12_GPU_DESCRIPTOR_HANDLE g,D3D12_CPU_DESCRIPTOR_HANDLE c,ID3D12Resource *r,const FLOAT a[4],UINT n,const D3D12_RECT *rect){
    auto fn=original<decltype(&clear_uav_f)>(cl,50);
    {std::lock_guard<MetadataMutex> l(lock);invalidate(cl,write_cookie(r),"ClearUAVFloat",n);}fn(cl,g,c,r,a,n,rect);
}
bool hook_list(ID3D12GraphicsCommandList *cl){
    bool base=hook(cl,10,reset_list)&&hook(cl,11,clear_state)&&hook(cl,12,draw)&&hook(cl,13,draw_indexed)&&
      hook(cl,16,copy_region)&&hook(cl,17,copy_resource)&&hook(cl,19,resolve_sub)&&hook(cl,26,barriers)&&
      hook(cl,27,bundle)&&hook(cl,46,set_rt)&&hook(cl,48,clear_rtv)&&hook(cl,49,clear_uav_u)&&hook(cl,50,clear_uav_f)&&hook(cl,51,discard);
    if(base)probe_list_hooks(cl);return base;
}
Stage *stage(Packet &p,Kind k){return k==cam?&p.camera:k==core?&p.core:k==final?&p.final:nullptr;}
bool begin_stage_submit(Packet &p,Stage *s,uint64_t rec,ID3D12CommandQueue *q,uint64_t current_generation){
    if(!s||!rec||s->record!=rec||s->submitted||!q){p.bad=true;p.quarantined=true;return false;}
    // Stale generation cannot be tagged, but its recorded work will run.
    if(p.gen!=current_generation)p.bad=true;
    s->queue=q;s->submitted=true;
    return true;
}
// Optional probe-only timeline. One private fence per verified native queue;
// no game queue reference is retained. The shared metadata lock serializes
// value allocation and Signal calls. Never share a timeline between queues.
struct ProbeTimeline {
    uint64_t queue_id=0,next=0;
    ID3D12CommandQueue *identity=nullptr; // compare only, never dereference
    ComPtr<ID3D12Fence> fence;
    bool poisoned=false;
};
std::array<ProbeTimeline,16> probe_timelines{};
Fence signal_point(ID3D12CommandQueue *q,ID3D12Fence *native_fence,uint64_t value){
    if(!q||!native_fence||!value)return {};
    Fence f;f.f=native_fence;f.value=value;
    bool prior=probe_internal_signal;probe_internal_signal=true;
    FreezeBoundary call(AZFT_NATIVE_SIGNAL_POINT,q,nullptr,f.f.Get(),f.value);
    auto hr=q->Signal(f.f.Get(),f.value);call.finish(hr);probe_internal_signal=prior;
    if(FAILED(hr))return {};return f;
}
Fence signal(ID3D12CommandQueue *q){
    if(!device||!q)return {};
    if(uav_probe&&probe_timeline_enabled){
        auto id=probe_queue_identity(q);
        ProbeTimeline *slot=nullptr,*empty=nullptr;
        if(id)for(auto &t:probe_timelines){
            if(t.queue_id==id){slot=&t;break;}
            if(!t.queue_id&&!empty)empty=&t;
        }
        if(id&&!slot&&empty){
            slot=empty;slot->queue_id=id;slot->identity=q;
            if(FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&slot->fence))))slot->poisoned=true;
            log("FG D8_TIMELINE queueId=%llu queue=%p fence=%p created=%d",id,q,slot->fence.Get(),!slot->poisoned);
        }
        if(slot){
            if(slot->poisoned||slot->identity!=q||!slot->fence||slot->next>=UINT64_MAX-1){
                slot->poisoned=true;return {};
            }
            auto f=signal_point(q,slot->fence.Get(),++slot->next);
            if(!f){slot->poisoned=true;log("FG D8_TIMELINE_FAILURE queueId=%llu value=%llu",id,slot->next);}
            return f;
        }
        // Unverified identity or capacity: use the original private-fence path.
        static bool reported=false;
        if(!reported){log("FG D8_TIMELINE_FALLBACK queueId=%llu",id);reported=true;}
    }
    ComPtr<ID3D12Fence> f;
    if(FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&f))))return {};
    return signal_point(q,f.Get(),1);
}
bool submitted_input_ready(ID3D12CommandQueue *q,const Fence &f,ID3D12CommandQueue *producer){
    if(!q||!producer||!f)return false;
    return azfg::submitted_ready(true,q==producer,f.f->GetCompletedValue(),f.value);
}
// Process actual native Execute order. Never insert a reverse cross-queue
// dependency: already submitted producer work may itself depend on Present.

void STDMETHODCALLTYPE execute(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *ls){
    FreezeBoundary outer(AZFT_NATIVE_EXEC_HOOK,q,ls&&n?ls[0]:nullptr,nullptr,n);
    auto fn=original<decltype(&execute)>(q,10);
    FreezeBoundary order_wait(AZFT_NATIVE_SUBMIT_LOCK,q);
    std::lock_guard<std::recursive_mutex> order(submit_lock);order_wait.finish();
    FreezeBoundary queue_wait(AZFT_NATIVE_QUEUE_LOCK,q);
    std::lock_guard<std::recursive_mutex> queue_order(queue_submit_lock(q));queue_wait.finish();
    FreezeBoundary meta_wait(AZFT_NATIVE_METADATA_LOCK,q);
    std::unique_lock<MetadataMutex> guard(lock);meta_wait.finish();
    if(q->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT){
        guard.unlock();FreezeBoundary call(AZFT_NATIVE_EXECUTE,q,ls&&n?ls[0]:nullptr,nullptr,n);
        fn(q,n,ls);return;
    }
    std::vector<Record*> used;
    std::vector<uint64_t> submitted_records;
    std::vector<std::pair<uint64_t,Op>> ops;
    // Preserve original recording facts separately from strict repeat rejection.
    bool observe=uav_probe&&gameplay_gate()&&runtime_capture_enabled();
    if(observe&&!azplay::observe(owned_play_mode,probe_execute_serial,probe_execute_limit)){
        if(!probe_execute_capped)log("FG D5_LIMIT kind=execute max=%u generation=%llu qpc=%lld",probe_execute_limit,generation,qpc());
        probe_execute_capped=true;observe=false;
    }
    uint64_t observe_execute=observe?++probe_execute_serial:0;
    uint64_t observed_submit=submission_serial+1;
    uint64_t observed_gen=generation;
    const auto observed_runtime=runtime_applied;
    uint64_t observed_qid=observe_execute?probe_queue_identity(q):0;
    bool contract=d9_window(observe);
    bool contract_copy=false;
    bool fence_observe=false;unsigned unknown_lists=0,empty_lists=0;
    auto forward=[&](uint64_t strict_sub){
        // Interval encloses the actual native call, not the preceding log work.
        auto qid=observed_qid;
        guard.unlock();
        FreezeBoundary call(AZFT_NATIVE_EXECUTE,q,ls&&n?ls[0]:nullptr,nullptr,n,0,0,strict_sub);
        auto begin=qpc();fn(q,n,ls);auto end=qpc();call.finish();
        FreezeBoundary metadata_wait(AZFT_NATIVE_METADATA_LOCK,q,nullptr,nullptr,0,0,0,strict_sub);
        guard.lock();metadata_wait.finish();
        log_physical_execute(q,n,ls,begin,end);
        if(observe_execute&&azplay::detail(owned_play_compact,observe_execute-1,probe_execute_limit)){
            log("FG D5_EXECUTE execute=%llu strictSubmit=%llu generation=%llu queue=%p queueId=%llu tid=%lu lists=%u qpcBegin=%lld qpcEnd=%lld unknownLists=%u emptyLists=%u",
                observe_execute,strict_sub,observed_gen,q,qid,(unsigned long)GetCurrentThreadId(),n,begin,end,unknown_lists,empty_lists);
            log("FG TRANSFER_EXECUTE execute=%llu queue=%p strictSubmit=%llu generation=%llu qpc=%lld",observe_execute,q,strict_sub,observed_gen,end);
        }
    };
    for(UINT i=0;ls&&i<n;++i){
        auto it=records.find(reinterpret_cast<ID3D12GraphicsCommandList*>(ls[i]));
        if(it==records.end()){
            ++unknown_lists;
            if(contract){
                if(transition_trace&&!d9_contract.capped())log("FG TRANSITION_COVERAGE generation=%llu reason=unknown_list execute=%llu queueId=%llu list=%p listIndex=%u qpc=%lld",
                    generation,observe_execute,observed_qid,ls[i],i,qpc());
                d9_contract.gap();
            }
            continue;
        }
        auto &r=it->second;
        if(r.ops.empty()){
            // CameraBegin can record a draw before CameraEnd publishes the
            // op; overflow/missing end must never look like abandonment.
            if(r.has_private_stage)for(auto &p:ring)if(p.id)
                for(auto *s:{&p.camera,&p.core,&p.final})if(s->record==r.id){
                    p.bad=true;p.quarantined=true;
                }
            if(r.work.empty()&&r.final_writes.empty())++empty_lists;
            // A compute descriptor candidate may not create any strict op.
            if(observe&&(!r.work.empty()||!r.final_writes.empty())){
                auto live=probe_log_record(q,ls[i],r,i,observed_submit,r.submitted||!r.known,false,observe_execute);
                if(contract)d9_record(r,live,q,observed_qid,observed_submit,observe_execute,r.submitted||!r.known,n);
            }
            continue;
        }
        bool repeat=r.submitted||!r.known||std::find(used.begin(),used.end(),&r)!=used.end();
        if(observe){
            auto live=probe_log_record(q,ls[i],r,i,observed_submit,repeat,true,observe_execute);
            if(contract)contract_copy=d9_record(r,live,q,observed_qid,observed_submit,observe_execute,repeat,n)||contract_copy;
            for(auto &o:r.ops)
                if(o.kind==final||o.kind==probe_full_copy||o.kind==probe_other_copy)fence_observe=true;
        }
        if(repeat){
            d13_repeat(r.id);
            // Last signal on a different queue cannot cover the first
            // execution. Pin all affected packet resources BEFORE releasing
            // metadata lock; allocation/Reset can run during forward().
            for(auto &o:r.ops){
                if(auto *p=find_packet(o.packet)){
                    p->bad=true;p->quarantined=true;
                }
                if(o.dst)lineage.erase(o.dst);
            }
        }
        // A stage may exist without a matching op (e.g. CameraEnd failed).
        // Quarantine that packet instead of releasing its recorded work on
        // a subsequent successful Reset.
        if(r.has_private_stage)for(auto &p:ring)if(p.id)for(auto k:{cam,core,final}){
            auto *s=stage(p,k);
            if(s->record!=r.id)continue;
            bool found=std::any_of(r.ops.begin(),r.ops.end(),[&](const Op &o){return o.kind==k&&o.packet==p.id;});
            if(!found){p.bad=true;p.quarantined=true;}
        }
        for(auto o:r.ops){if(repeat){if(o.dst)ops.push_back({r.id,{invalid,o.dst,0,0}});}
            else ops.push_back({r.id,o});}
        used.push_back(&r);
    }
    if(used.empty()){
        // Diagnostic-only compute/work candidates use a distinct attempt ID;
        // no strict lineage or fence is invented for an untracked submission.
        forward(0);return;
    }
    uint64_t sub=++submission_serial;
    // The same native submission may contain both the final draw and copy.
    // New provenance has no fence until this Execute has actually forwarded.
    for(auto &[rec,o]:ops){
        if(o.kind==probe_full_copy||o.kind==probe_other_copy){
            // Observation is not a provenance edge into a UAV resource.
            lineage.erase(o.dst);continue;
        }
        if(o.kind==invalid){bool had=lineage.erase(o.dst)!=0;if(is_bb(o.dst))log("FG INVALIDATE bbCookie=%llu recording=%llu submit=%llu queue=%p generation=%llu hadLineage=%d",o.dst,rec,sub,q,generation,had);continue;}
        if(o.kind==copy){
            auto it=lineage.find(o.src);
            Provenance v=it==lineage.end()?Provenance{}:it->second;
            lineage.erase(o.dst);
            auto *p=find_packet(v.packet);
            bool valid=p&&!p->bad&&!p->presented&&v.gen==generation&&
              (v.submit==sub||submitted_input_ready(q,v.fence,v.queue));
            if(valid){v.record=rec;v.submit=sub;v.queue=q;v.fence={};lineage[o.dst]=v;}
            if(valid||is_bb(o.dst))log("FG COPY resolve=%llu srcCookie=%llu dstCookie=%llu nativeRecording=%llu submit=%llu queue=%p generation=%llu proven=%d",
                valid?p->resolve:0,o.src,o.dst,rec,sub,q,generation,valid);
            continue;
        }
        auto *p=find_packet(o.packet);if(!p)continue;
        auto *s=stage(*p,o.kind);
        if(!begin_stage_submit(*p,s,rec,q,generation))continue;
        if(o.kind==final&&!p->bad&&o.dst)lineage[o.dst]={p->id,rec,sub,generation,q,{}};
        if(o.kind==core&&p->token)marker(sl::PCLMarker::eRenderSubmitStart,*p->token);
        log("FG STAGE_SUBMIT stage=%u resolve=%llu packet=%llu gameRecording=%llu nativeRecording=%llu submit=%llu queue=%p generation=%llu",unsigned(o.kind),p->resolve,p->id,s->game_record,rec,sub,q,generation);
    }
    // Publish exact recording IDs before unlocking. A successful Reset
    // can replace the Record contents while the driver call is outstanding;
    // never write "submitted" to a newer recording after returning.
    for(auto *r:used){
        if(!r->submitted){
            r->submitted=true;
            if(probe_owned_enabled)submitted_records.push_back(r->id);
        }
    }
    // Never hold the lineage lock while forwarding into another proxy.
    forward(sub);
    Fence f=signal(q);
    if(fence_observe&&observe_execute&&azplay::detail(owned_play_compact,observe_execute-1,probe_execute_limit))probe_track_fence(observe_execute,sub,observed_gen,q,f);
    for(auto &[rec,o]:ops)if(o.kind==probe_full_copy||o.kind==probe_other_copy)
        log("FG PROBE_COPY srcCookie=%llu dstCookie=%llu nativeRecording=%llu submit=%llu queue=%p generation=%llu fullCandidate=%d signalOK=%d fenceValue=%llu fenceDone=%d qpc=%lld",
            o.src,o.dst,rec,sub,q,generation,o.kind==probe_full_copy,bool(f),f.value,f.done(),qpc());
    for(auto &[rec,o]:ops)if(auto *p=find_packet(o.packet)){
        if(auto *s=stage(*p,o.kind)){
            if(s->record!=rec||s->queue!=q||!s->submitted){p->bad=true;p->quarantined=true;continue;}
            if(!s->fence)s->fence=f;
            if(!f){p->bad=true;p->quarantined=true;}
            if(o.kind==final&&p->token&&!p->quarantined)marker(sl::PCLMarker::eRenderSubmitEnd,*p->token);
        }
    }
    // Repeated submissions stay quarantined rather than replacing their
    // first fence with an incomparable value. Use captured recording IDs.
    if(probe_owned_enabled)for(auto id:submitted_records)d13_submitted(id,sub,q,f);
    for(auto it=lineage.begin();it!=lineage.end();){
        auto &v=it->second;auto *p=find_packet(v.packet);
        if(!p||p->bad||p->presented||v.gen!=generation||(v.submit==sub&&!f))it=lineage.erase(it);
        else{if(v.submit==sub)v.fence=f;++it;}
    }
    if(lineage.size()>512){lineage.clear();fatal=true;}
    if(contract&&d9_running&&generation==observed_gen&&runtime_applied==observed_runtime&&runtime_capture_enabled()){
        d9_contract.finish(sub,qpc(),bool(f));
        if(contract_copy&&f)d9_remember_copy(observe_execute,sub,observed_gen,f);
        static unsigned finish_logs=0;
        if(transition_trace&&contract_copy&&finish_logs++<128)
            log("FG LINK_FINISH execute=%llu submit=%llu fence=%d dst0=%d dst1=%d dst2=%d qpc=%lld",observe_execute,sub,bool(f),d9_contract.has_copy(probe_bb[0]),d9_contract.has_copy(probe_bb[1]),d9_contract.has_copy(probe_bb[2]),qpc());
    }
}
bool ensure_hooks(){
    if(!device||!present_queue)return false;
    ComPtr<ID3D12CommandAllocator> a;ComPtr<ID3D12GraphicsCommandList> cl;
    if(FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&a)))||
       FAILED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,a.Get(),nullptr,IID_PPV_ARGS(&cl)))||FAILED(cl->Close()))return false;
    bool base=hook(device.Get(),20,create_rtv)&&hook(device.Get(),23,copy_desc)&&hook(device.Get(),24,copy_desc_simple)&&hook_list(cl.Get())&&hook(present_queue.Get(),10,execute);
    if(base){probe_device_hooks(device.Get());probe_queue_hooks(present_queue.Get());}return base;
}
bool make_texture(ID3D12Device *d,ComPtr<ID3D12Resource> &r,unsigned w,unsigned h,DXGI_FORMAT fmt,D3D12_RESOURCE_STATES state,D3D12_RESOURCE_FLAGS flags=D3D12_RESOURCE_FLAG_NONE){
    if(r)return true;D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;desc.Width=w;desc.Height=h;
    desc.DepthOrArraySize=desc.MipLevels=1;desc.Format=fmt;desc.SampleDesc.Count=1;desc.Flags=flags;
    return SUCCEEDED(d->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&r)));
}
void transition(ID3D12GraphicsCommandList *cl,ID3D12Resource *r,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after){
    if(before==after)return;D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};cl->ResourceBarrier(1,&b);
}
bool clone(ID3D12GraphicsCommandList *cl,ID3D12Resource *src,ComPtr<ID3D12Resource> &dst,unsigned w,unsigned h,DXGI_FORMAT fmt,D3D12_RESOURCE_STATES state,bool initialized){
    if(!src)return false;auto d=src->GetDesc();
    if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||d.Width!=w||d.Height!=h||d.DepthOrArraySize!=1||d.MipLevels!=1||d.SampleDesc.Count!=1||
      !(d.Format==fmt||(fmt==DXGI_FORMAT_R32_FLOAT&&d.Format==DXGI_FORMAT_R32_TYPELESS)))return false;
    if(!make_texture(device.Get(),dst,w,h,fmt,D3D12_RESOURCE_STATE_COPY_DEST))return false;
    if(initialized)transition(cl,dst.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
    transition(cl,src,state,D3D12_RESOURCE_STATE_COPY_SOURCE);cl->CopyResource(dst.Get(),src);
    transition(cl,src,D3D12_RESOURCE_STATE_COPY_SOURCE,state);
    transition(cl,dst.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);return true;
}
#include "streamline_owned_probe.inl"
#include "streamline_owned_output.inl"
void discard_deferred_pending(){
    if(!observe_deferred_output||deferred_generation!=generation)return;
    for(unsigned i=deferred_begin;i<deferred_begin+deferred_slots;++i)
        if(ring[i].gen==generation)
            deferred_observed_resolve=(std::max)(deferred_observed_resolve,ring[i].resolve);
}
void apply_runtime_request(){
    if(!owned_play_mode)return;
    const auto requested=runtime_requested.load();
    if(status_requested.exchange(false))log("FG USER_STATUS srRequested=%d fgRequested=%d applied=%d armed=%d multiplier=%u capsKnown=%d generation=%llu cancelled=%d fatal=%d qpc=%lld",azruntime::sr(requested),azruntime::fg(requested),runtime_capture_enabled(),armed,owned_multiplier,owned_caps_known,generation,burst_cancelled,fatal,qpc());
    if(requested==runtime_applied)return;
    const unsigned steps=azruntime::cycle_delta(runtime_applied,requested);
    const bool known=owned_caps_known&&owned_caps_generation==generation;
    const unsigned old_multiplier=owned_multiplier;
    const unsigned next=azruntime::multiplier(old_multiplier,owned_max_generated,known,steps);
    // Do not change swapchain generation or bypass permanent SDK failures.
    // Off first, cut all existing packets, retain every fence/SDK reference.
    off("user_runtime_change",true);
    if(menu_gate_enabled){
        aux_final.clear(generation);
        const bool soft=menu_gate.user_toggle(generation,qpc(),serial);
        log("FG MENU_GATE_SUSPEND reason=user_runtime_change soft=%d generation=%llu cutPacket=%llu transitionPending=%d spanRequiredMs=%u qpc=%lld",
            soft,generation,menu_gate.cut,menu_gate.transition_pending,menu_gate.required_span_ms(),qpc());
    }
    for(auto &p:ring)if(p.id&&!p.tagged)p.bad=true;
    discard_deferred_pending();
    d9_window(false);
    lineage.clear();
    owned_multiplier=next;
    runtime_applied=requested;
    log("FG USER_APPLIED revision=%u srRequested=%d fgRequested=%d effective=%d oldMultiplier=%u multiplier=%u cycleSteps=%u capsKnown=%d maxGenerated=%u cutPacket=%llu cancelled=%d fatal=%d generation=%llu qpc=%lld",
        azruntime::revision(requested),azruntime::sr(requested),azruntime::fg(requested),runtime_capture_enabled(),old_multiplier,next,steps,known,owned_max_generated,menu_gate.cut,burst_cancelled,fatal,generation,qpc());
}
Packet *observe_owned_present(uint64_t call,unsigned index,uint64_t destination,uint64_t &pending_final){
    if(!observe_deferred_output||!destination)return nullptr;
    if(deferred_generation!=generation){
        deferred_generation=generation;deferred_observed_resolve=0;
    }
    if(menu_gate_enabled){
        // Cutoff only changes selection, never GPU/SDK fence retirement.
        // Reuse still follows all existing camera/core/final/output fences.
        for(unsigned i=deferred_begin;i<deferred_begin+deferred_slots;++i)
            if(ring[i].gen==generation&&ring[i].id&&ring[i].id<=menu_gate.cut)
                deferred_observed_resolve=(std::max)(deferred_observed_resolve,ring[i].resolve);
    }
    Packet *next=nullptr;
    Packet *oldest=nullptr;
    unsigned pending=0;
    for(unsigned i=deferred_begin;i<ring.size();++i){
        auto &p=ring[i];
        if(!p.id||p.gen!=generation||p.bad||p.quarantined||p.resolve<=deferred_observed_resolve)continue;
        if(!oldest||p.resolve<oldest->resolve)oldest=&p;
        ++pending;
        if(!p.owned_source||!p.owned_color||!d13_inputs_done(p))continue;
        if(!next||p.resolve<next->resolve)next=&p;
    }
    if(!next||next!=oldest){
        // A submitted fence that is behind its target is a transient miss.
        // Missing input, an incomplete recording, or device removal are not.
        if(armed&&oldest&&oldest->resolve==last_resolve+1&&oldest->gen==last_generation&&
           !oldest->reset&&oldest->owned_source&&oldest->owned_color&&
           d13_stage_done(oldest->camera)&&d13_stage_done(oldest->core)&&
           oldest->final.record&&oldest->final.submitted&&oldest->final.fence&&
           azfg::submitted_pending(true,oldest->final.fence.f->GetCompletedValue(),oldest->final.fence.value)){
            pending_final=oldest->resolve;
        }
        log("FG DEFERRED_PENDING generation=%llu call=%llu index=%u destination=%llu pending=%u oldestResolve=%llu cameraDone=%d coreDone=%d finalDone=%d qpc=%lld",
            generation,call,index,destination,pending,oldest?oldest->resolve:0,
            oldest&&oldest->camera.fence.done(),oldest&&oldest->core.fence.done(),
            oldest&&oldest->final.fence.done(),qpc());
        return nullptr;
    }
    // In the opt-in reserve trial, start with one more Resolve queued than
    // the normal two-stage producer lead. The oldest frame still needs all
    // its fences complete; the following packets must exist in sequence.
    if(burst_reserve&&!armed&&!burst_cancelled&&burst_budget()&&owned_output_preflight()){
        unsigned successors=0;
        for(unsigned i=deferred_begin;i<deferred_begin+deferred_slots;++i){
            const auto &p=ring[i];
            if(p.id&&p.gen==generation&&!p.bad&&!p.quarantined&&p.resolve==next->resolve+1)successors|=1;
            if(p.id&&p.gen==generation&&!p.bad&&!p.quarantined&&p.resolve==next->resolve+2)successors|=2;
        }
        if(successors!=3){
            log("FG OWNED_FG_RESERVE call=%llu resolve=%llu successors=%u pending=%u qpc=%lld",call,next->resolve,successors,pending,qpc());
            return nullptr;
        }
    }
    const uint64_t prior=deferred_observed_resolve;
    deferred_observed_resolve=next->resolve;
    log("FG DEFERRED_READY generation=%llu call=%llu index=%u destination=%llu packet=%llu resolve=%llu priorResolve=%llu slot=%zu source=%llu final=%p cameraFence=%llu coreFence=%llu finalFence=%llu qpc=%lld",
        generation,call,index,destination,next->id,next->resolve,prior,
        static_cast<size_t>(next-&ring[deferred_begin]),next->owned_source,next->owned_color.Get(),
        next->camera.fence.value,next->core.fence.value,next->final.fence.value,qpc());
    return next;
}
// DXGI queries have no metadata lock. All temporary COM objects live in the
// caller's query object, declared before TraceGuard, and are destroyed only
// after that guard releases. No references survive the original Present.
struct ChainQuery {
    azchain::Stamp stamp{};
    bool full=false,physical_requested=false,cached_uav=false;
    HRESULT qi=E_PENDING,desc_hr=E_PENDING,buffer_hr=E_PENDING;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    ComPtr<IDXGISwapChain3> chain;
    std::array<ComPtr<ID3D12Resource>,3> wrapped,buffers;
    std::array<D3D12_RESOURCE_DESC,3> wrapped_desc{},native_desc{};
    unsigned index=UINT_MAX,recheck=UINT_MAX;
    PhysicalQuery physical;
    bool geometry()const{
        return SUCCEEDED(qi)&&chain&&SUCCEEDED(desc_hr)&&desc.Width==ow&&desc.Height==oh&&
            desc.Format==DXGI_FORMAT_R10G10B10A2_UNORM&&desc.BufferCount==3&&
            (!sr_only_dynamic.load()||(desc.SampleDesc.Count==1&&!desc.SampleDesc.Quality&&desc.SwapEffect==DXGI_SWAP_EFFECT_FLIP_DISCARD));
    }
};
bool uav_desc(const D3D12_RESOURCE_DESC &d){
    return rgb10_geometry(d)&&d.Flags==(D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}
void query_chain(IDXGISwapChain1 *sc,ChainQuery &q,bool current,uint64_t call){
    lock_event("managed_QI","enter",call);
    q.qi=sc->QueryInterface(IID_PPV_ARGS(&q.chain));
    lock_event("managed_QI","return",call,q.qi);
    if(FAILED(q.qi)||!q.chain)return;
    if(q.full){
        lock_event("managed_GetDesc1","enter",call);
        q.desc_hr=q.chain->GetDesc1(&q.desc);
        lock_event("managed_GetDesc1","return",call,q.desc_hr);
        if(!q.geometry())return;
    }
    if(current){
        lock_event("managed_GetIndex","enter",call);
        q.index=q.chain->GetCurrentBackBufferIndex();
        lock_event("managed_GetIndex","return",call,S_OK);
        if(q.index>=3)return;
    }
    bool uav=q.full||q.cached_uav;
    for(unsigned i=0;i<3;++i){
        if(!q.full&&(!current||i!=q.index))continue;
        lock_event("managed_GetBuffer","enter",call);
        auto hr=q.chain->GetBuffer(i,IID_PPV_ARGS(&q.wrapped[i]));
        lock_event("managed_GetBuffer","return",call,hr);
        if(i==q.index)q.buffer_hr=hr;
        if(FAILED(hr)||!q.wrapped[i]){uav=false;continue;}
        q.wrapped_desc[i]=q.wrapped[i]->GetDesc();
        q.buffers[i]=native<ID3D12Resource>(q.wrapped[i].Get());
        if(q.buffers[i])q.native_desc[i]=q.buffers[i]->GetDesc();
        uav=uav&&uav_desc(q.wrapped_desc[i])&&uav_desc(q.native_desc[i]);
    }
    if((uav||sr_only_dynamic.load())&&q.physical_requested)query_physical_buffers(sc,q.physical,call);
    if(current){
        lock_event("managed_GetIndex_recheck","enter",call);
        q.recheck=q.chain->GetCurrentBackBufferIndex();
        lock_event("managed_GetIndex_recheck","return",call,S_OK);
    }
}
// Called under metadata lock; only native D3D12 resource private-data
// registration is performed here, not any swapchain or Streamline call.
bool publish_chain(ChainQuery &q){
    if(!chain_current(q.stamp))return false;
    if(q.full&&!chain_cached){
        shape=uav_probe=q.geometry();bb={};probe_bb={};probe_view_bb={};chain_resources={};
        if(q.geometry())for(unsigned i=0;i<3;++i){
            auto *b=q.wrapped[i].Get();auto *n=q.buffers[i].Get();
            CookieDiagnostic diag;
            bb[i]=cookie(b,&diag);
            if(!bb[i])shape=false;
            const bool observed=uav_desc(q.wrapped_desc[i])&&uav_desc(q.native_desc[i])&&n;
            CookieDiagnostic probe_diag;
            if(observed){
                probe_bb[i]=identity_cookie(n,&probe_diag);
                if(!probe_light_observe)probe_view_bb[i]=probe_view_identity(n);
                log("FG TRANSFER_BUFFER generation=%llu index=%u cookie=%llu viewIdentity=%llu",generation,i,probe_bb[i],probe_view_bb[i]);
                log("FG PROBE_BUFFER generation=%llu check=1 index=%u native=%p cookie=%llu cookieRead=%d cookieReadHr=%08lx cookieWrite=%d cookieWriteHr=%08lx",
                    generation,i,n,probe_bb[i],probe_diag.read_attempted,(unsigned long)probe_diag.read_hr,probe_diag.write_attempted,(unsigned long)probe_diag.write_hr);
            }else uav_probe=false;
            chain_resources[i]=n;
            const auto &rd=q.wrapped_desc[i];
            log("FG BUFFER_CHECK generation=%llu check=1 index=%u buffer=%p bufferHr=%08lx dimension=%u width=%llu height=%u array=%u mips=%u samples=%u format=%u flags=%u rgb10=%d cookieRead=%d cookieReadHr=%08lx cookieReadSize=%u cookieWrite=%d cookieWriteHr=%08lx cookie=%llu",
                generation,i,b,(unsigned long)(b?S_OK:E_FAIL),(unsigned)rd.Dimension,(unsigned long long)rd.Width,rd.Height,(unsigned)rd.DepthOrArraySize,(unsigned)rd.MipLevels,rd.SampleDesc.Count,(unsigned)rd.Format,(unsigned)rd.Flags,
                diag.descriptor_ok,diag.read_attempted,(unsigned long)diag.read_hr,diag.read_size,diag.write_attempted,(unsigned long)diag.write_hr,bb[i]);
        }
        if(!uav_probe||shape){uav_probe=false;probe_bb={};probe_view_bb={};}
        if(uav_probe&&(!probe_bb[0]||!probe_bb[1]||!probe_bb[2]||
            probe_bb[0]==probe_bb[1]||probe_bb[0]==probe_bb[2]||probe_bb[1]==probe_bb[2]))probe_bb={};
        // Require full native resource identity in addition to the old
        // shape/cookie checks. Physical discovery may retry independently;
        // its absence never allows FG preflight.
        bool distinct=true;
        for(unsigned i=0;i<3;++i)
            if(!chain_resources[i]||std::find(chain_resources.begin(),chain_resources.begin()+i,chain_resources[i])!=chain_resources.begin()+i)distinct=false;
        if(shape&&(bb[0]==bb[1]||bb[0]==bb[2]||bb[1]==bb[2]))shape=false;
        chain_cached=distinct&&(shape||(uav_probe&&probe_bb[0]&&probe_bb[1]&&probe_bb[2]));
        chain_interface=chain_cached?q.chain.Get():nullptr;
        if(!chain_cached){shape=false;uav_probe=false;bb={};probe_bb={};probe_view_bb={};chain_resources={};}
        log("FG CHAIN_CHECK generation=%llu check=1 chain=%p qiHr=%08lx descHr=%08lx width=%u height=%u format=%u buffers=%u descOK=%d shape=%d uavProbe=%d revision=%llu cached=%d qpc=%lld",
            generation,managed,(unsigned long)q.qi,(unsigned long)q.desc_hr,q.desc.Width,q.desc.Height,(unsigned)q.desc.Format,q.desc.BufferCount,q.geometry(),shape,uav_probe,chain_revision,chain_cached,qpc());
    }
    if(chain_cached&&(uav_probe||sr_only_dynamic.load())&&q.physical_requested)publish_physical_buffers(q.physical);
    return chain_cached;
}
bool refresh_chain(IDXGISwapChain1 *sc,TraceGuard &g,ChainQuery &q,bool current,uint64_t call=0){
    if(sc!=managed||chain_resizing||chain_color_changing||metadata_depth!=1){
        lock_event("chain_query","reject_nested_or_transition",call);return false;
    }
    q.stamp=chain_stamp();q.full=!chain_cached;q.cached_uav=uav_probe;
    q.physical_requested=(verify_physical_output||sr_only_dynamic.load())&&physical_generation!=generation;
    if(!azchain::observe_unlocked(g,metadata_depth,[&]{query_chain(sc,q,current,call);}))return false;
    if(!chain_current(q.stamp)){
        log("FG CHAIN_QUERY_REJECT call=%llu reason=stale_stamp capturedGeneration=%llu generation=%llu capturedRevision=%llu revision=%llu qpc=%lld",
            call,q.stamp.generation,generation,q.stamp.revision,chain_revision,qpc());
        return false;
    }
    if(!publish_chain(q)||q.chain.Get()!=chain_interface){if(sr_only_dynamic.load())sr_resolution_ready.store(false);return false;}
    if(!current){
        if(sr_only_dynamic.load())sr_resolution_ready.store(chain_cached&&physical_generation==generation&&managed_color_ready());
        return true;
    }
    if(q.index>=3||!q.buffers[q.index]||!q.wrapped[q.index]||FAILED(q.buffer_hr))return false;
    const auto i=q.index;
    auto *n=q.buffers[i].Get();
    uint64_t seen=0;UINT size=sizeof(seen);
    // Read existing cookie only. Never assign a fresh identity to bless a
    // changed buffer on the steady-state Present path.
    auto *cookie_resource=uav_probe?n:q.wrapped[i].Get();
    if(FAILED(cookie_resource->GetPrivateData(cookie_guid,&size,&seen))||size!=sizeof(seen))seen=0;
    const bool matches=azchain::current_buffer(i,q.recheck,3,reinterpret_cast<uintptr_t>(n),
        reinterpret_cast<uintptr_t>(chain_resources[i]),seen,uav_probe?probe_bb[i]:bb[i])&&
        (uav_probe?uav_desc(q.native_desc[i]):rgb10_geometry(q.wrapped_desc[i]));
    if(!matches){
        // A buffer change without a known resize/color boundary is not
        // silently re-registered in the old generation.
        log("FG CHAIN_QUERY_REJECT call=%llu reason=current_buffer generation=%llu revision=%llu index=%u recheck=%u expected=%p actual=%p cookie=%llu qpc=%lld",
            call,generation,chain_revision,i,q.recheck,chain_resources[i],n,seen,qpc());
    }
    if(sr_only_dynamic.load())sr_resolution_ready.store(matches&&chain_cached&&physical_generation==generation&&managed_color_ready());
    if(fg800_opt_in.load()){
        const bool ready=sr_resolution_ready.load();
        if(fg800_current_ready.exchange(ready)!=ready)
            log("FG 800_GEOMETRY ready=%d generation=%llu render=%ux%u output=%ux%u",ready,generation,rw,rh,ow,oh);
    }
    return matches;
}
#include "streamline_camera.inl"
struct Active {uint64_t packet=0,call=0,gen=0;uint32_t index=0;bool reset=false;};
thread_local Active active;
struct OwnedCameraObservation {
    sl::Constants constants;
    const char *reason="none";
    bool checked=false,valid=false;
};

void transition_input(const char *event,const char *reason,const Packet &p,
                      const azfg::Transfer &transfer,uint64_t call,bool reset,bool camera_valid,
                      const char *phase,bool menu_evaluated,long long observed=0){
    if(!transition_trace)return;
    log("FG %s call=%llu generation=%llu packet=%llu resolve=%llu reason=%s phase=%s menuEvaluated=%d menuQualified=%d cameraDone=%d coreDone=%d finalDone=%d transferValid=%d outputPreflight=%d outputCopied=0 generationCurrent=%d cutPacket=%llu reset=%d cameraValid=%d sdkReferenced=%d sdkSafe=%d consumptionFence=%p consumptionValue=%llu consumptionDone=%d qpc=%lld",
        event,call,p.gen,p.id,p.resolve,reason,phase,menu_evaluated,menu_evaluated,
        d13_stage_done(p.camera),d13_stage_done(p.core),d13_stage_done(p.final),
        transfer.dst!=0,owned_output_preflight(),p.gen==generation,menu_gate.cut,reset,camera_valid,p.tagged,!p.tagged,
        p.consumption.f.Get(),p.consumption.value,bool(p.consumption)&&p.consumption.done(),observed?observed:qpc());
}
bool prepare_owned_frame(Packet &p,const azfg::Transfer &transfer,uint64_t call,OwnedCameraObservation &observation){
    const bool reset=!armed;
    auto reject=[&](const char *reason){
        const auto observed=qpc();
        // No SDK reference or output copy has been made for this attempt.
        // Exclude all already-recorded inputs, then require the ordinary
        // fresh-run qualification. Existing fences still govern retirement.
        p.bad=true;menu_suspend(reason,true);
        log("FG OWNED_FG_REJECT call=%llu generation=%llu packet=%llu resolve=%llu reason=%s retryable=1 sdkAttempted=0 cutPacket=%llu qpc=%lld",
            call,p.gen,p.id,p.resolve,reason,menu_gate.cut,observed);
        transition_input("OWNED_INPUT_REJECT",reason,p,transfer,call,reset,observation.checked&&observation.valid,"tag_preparation",true,observed);
        off("owned_fg_input_rejected");
        return false;
    };
    if(fg800_opt_in.load()&&!runtime_capture_enabled())return reject("800_profile_not_ready");
    if(armed&&!azruntime::blur_history_compatible(last_blur_permille,p.blur_permille))return reject("blur_history");
    if(armed&&(last_generation!=p.gen||p.resolve!=last_resolve+1||p.reset))return reject("input_history");
    if(p.gen!=generation||p.tagged||p.presented)return reject("input_consumed_or_generation");
    // The Present path has just qualified this very packet. No old token
    // may cross a suspension, even if the slot still contains valid bytes.
    if(menu_gate_enabled&&(p.gen!=menu_gate.generation||p.id<=menu_gate.cut||
        menu_gate.ready.packet!=p.id||menu_gate.ready.resolve!=p.resolve))return reject("input_cutoff");
    if(!d13_inputs_done(p))return reject("input_completion");
    if(!observation.checked){
        observation.checked=true;
        observation.valid=camera_constants(p,observation.constants,reset,&observation.reason);
    }
    if(!observation.valid)return reject(observation.reason);
    // Qualification may have disabled an old history after the early
    // diagnostic read. Its reset bit is a current SDK decision.
    observation.constants.reset=reset?sl::Boolean::eTrue:sl::Boolean::eFalse;
    return true;
}
bool tag_owned_frame(Packet &p,const azfg::Transfer &transfer,unsigned index,uint64_t call,sl::Constants &camera){
    if(fg800_opt_in.load()&&!runtime_capture_enabled())return false;
    const bool reset=!armed;
    lock_event("sdk_new_token","enter",call);
    const auto token_result=new_token(p.token,&(++token_serial));
    lock_event("sdk_new_token","return",call,static_cast<HRESULT>(token_result));
    if(token_result!=sl::Result::eOk||!p.token){
        log("FG OWNED_FG_REJECT call=%llu generation=%llu packet=%llu resolve=%llu reason=sdk_token retryable=0 sdkAttempted=1 qpc=%lld",
            call,p.gen,p.id,p.resolve,qpc());
        return false;
    }
    const sl::ViewportHandle vp(0);
    sl::Extent render{0,0,rw,rh},full{0,0,ow,oh};
    const auto state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    sl::Resource depth(sl::ResourceType::eTex2d,p.depth.Get(),state);
    sl::Resource mv(sl::ResourceType::eTex2d,p.mv.Get(),state);
    sl::Resource hud(sl::ResourceType::eTex2d,p.hud.Get(),state);
    const sl::ResourceTag tags[]={{&depth,sl::kBufferTypeDepth,sl::eValidUntilPresent,&render},
        {&mv,sl::kBufferTypeMotionVectors,sl::eValidUntilPresent,&render},
        {&hud,sl::kBufferTypeHUDLessColor,sl::eValidUntilPresent,&full},
        {nullptr,sl::kBufferTypeBackbuffer,sl::eValidUntilPresent,&full}};
    lock_event("sdk_tag","enter",call);
    auto result=set_constants(camera,*p.token,vp);
    if(result==sl::Result::eOk){
        p.tagged=true;
        result=set_tag(*p.token,vp,tags,_countof(tags),nullptr);
    }
    if(result==sl::Result::eOk)result=marker(sl::PCLMarker::ePresentStart,*p.token);
    lock_event("sdk_tag","return",call,static_cast<HRESULT>(result));
    if(result==sl::Result::eOk&&!armed){
        options.numFramesToGenerate=azplay::generated(owned_multiplier);
        options.mode=sl::DLSSGMode::eOn;
        log("FG MFG_REQUEST multiplier=%u generated=%u sdkMaxGenerated=%u capabilityKnown=%d generation=%llu qpc=%lld",
            owned_multiplier,options.numFramesToGenerate,owned_max_generated,
            owned_caps_known&&owned_caps_generation==generation,generation,qpc());
        lock_event("sdk_on","enter",call);
        result=set_options(vp,options);
        lock_event("sdk_on","return",call,static_cast<HRESULT>(result));
        armed=result==sl::Result::eOk;
        if(!armed){
            options.mode=sl::DLSSGMode::eOff;
            if(set_options(vp,options)!=sl::Result::eOk)fatal=true;
        }
    }
    if(result==sl::Result::eOk){
        active.packet=p.id;active.index=index;active.reset=reset;
        p.presented=true;
        ++burst_frames;
        if(menu_gate_enabled)menu_gate.tagged();
        last_resolve=p.resolve;last_generation=generation;last_tick=GetTickCount64();last_blur_permille=p.blur_permille;
    }else if(p.tagged){
        // A failed SDK operation may still hold a resource reference.
        p.quarantined=true;
    }
    log("FG OWNED_FG_TAG call=%llu resolve=%llu packet=%llu token=%u generation=%llu index=%u destination=%llu reset=%d mode=%d result=%u qpc=%lld blurPermille=%u",
        call,p.resolve,p.id,(uint32_t)*p.token,generation,index,transfer.dst,reset,armed,(unsigned)result,qpc(),p.blur_permille);
    return result==sl::Result::eOk;
}
}
AZEXPORT void __cdecl azslSetBoundaryTrace(AzftBegin begin,AzftEnd end){
    if(begin&&end&&!freeze_begin){freeze_end=end;freeze_begin=begin;}
}
AZEXPORT HRESULT __cdecl azslCreateManagedHdrChain(IDXGIFactory2 *factory,IUnknown *queue_arg,HWND window,const DXGI_SWAP_CHAIN_DESC1 *desc,const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fs,IDXGIOutput *out,IDXGISwapChain1 **result){
    ChainQuery chain_query;
    TraceGuard guard("create_chain");
    if(!factory||!queue_arg||!desc||!result||managed)return E_INVALIDARG;
    if(env(L"FH2_OWNED_PLAY")){
        char render[32]{},output[32]{};
        DWORD rn=GetEnvironmentVariableA("AZIMUTH_SR_RENDER",render,sizeof(render));
        DWORD on=GetEnvironmentVariableA("AZIMUTH_SR_OUTPUT",output,sizeof(output));
        AzOwnedResolution p{};
        const bool allow_720=env(L"FH2_ALLOW_UNSUPPORTED_720");
        if(!rn||rn>=sizeof(render)||!on||on>=sizeof(output)||
           !azres_from_strings(render,output,allow_720,&p)||
           !azres_chain_input(p,AzSRSize{desc->Width,desc->Height}))return E_INVALIDARG;
        const bool dynamic=azres_sr_only(p);
        wchar_t start[2]{};
        if(dynamic&&(!env(L"FH2_OWNED_SR_ONLY")||
           GetEnvironmentVariableW(L"FH2_OWNED_FG_START",start,2)!=1||start[0]!=L'0'))return E_INVALIDARG;
        const bool fg800=env(L"FH2_OWNED_FG_800");
        if(fg800){
            char quality[32]{};
            DWORD n=GetEnvironmentVariableA("AZIMUTH_SR_QUALITY",quality,sizeof(quality));
            if(!dynamic||!n||n>=sizeof(quality)||!azres_fg800_candidate(p,quality)||env(L"FH2_STREAMLINE_SDR"))
                return E_INVALIDARG;
        }
        rw=desc->Width;rh=desc->Height;ow=p.output.w;oh=p.output.h;
        sr_only_dynamic.store(dynamic);fg800_opt_in.store(fg800);
    }else if(desc->Width!=rw||desc->Height!=rh)return E_INVALIDARG;
    if(desc->BufferCount!=3||desc->Format!=DXGI_FORMAT_R10G10B10A2_UNORM||
       desc->SwapEffect!=DXGI_SWAP_EFFECT_FLIP_DISCARD||desc->SampleDesc.Count!=1||
       desc->SampleDesc.Quality||(fs&&!fs->Windowed))return E_INVALIDARG;
    *result=nullptr;
    auto q=native<ID3D12CommandQueue>(queue_arg);
    if(!q||q->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT)return E_INVALIDARG;
    ComPtr<ID3D12Device> wrapped;if(FAILED(q->GetDevice(IID_PPV_ARGS(&wrapped))))return E_INVALIDARG;
    auto dev=native<ID3D12Device>(wrapped.Get());if(!dev)return E_INVALIDARG;
    static wchar_t runtime[1024],logs[1024],path[1100];static const wchar_t *paths[]={runtime};
    DWORD a=GetEnvironmentVariableW(L"FH2_STREAMLINE_RUNTIME",runtime,1024),b=GetEnvironmentVariableW(L"FH2_STREAMLINE_LOGS",logs,1024);
    if(!a||a>=1024||!b||b>=1024||swprintf_s(path,L"%s\\sl.interposer.dll",runtime)<0)return E_INVALIDARG;
    HMODULE m=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!m)return HRESULT_FROM_WIN32(GetLastError());
    owned_play_mode=env(L"FH2_OWNED_PLAY");
    if(owned_play_mode&&fg800_opt_in.load()){
        wchar_t ini[MAX_PATH]{};DWORD n=GetModuleFileNameW(nullptr,ini,MAX_PATH);
        if(n&&n<MAX_PATH){while(n&&ini[n-1]!=L'\\')--n;
            if(n&&n+sizeof(L"azimuth_owned_play.ini")/sizeof(wchar_t)<=MAX_PATH){
                wcscpy_s(ini+n,MAX_PATH-n,L"azimuth_owned_play.ini");
                auto_fg_pending=GetPrivateProfileIntW(L"Play",L"AutoFG",0,ini)==1;
            }
        }
    }
    wchar_t fg_start[2]{};
    if(owned_play_mode&&GetEnvironmentVariableW(L"FH2_OWNED_FG_START",fg_start,2)==1&&fg_start[0]==L'0'){
        runtime_applied=azruntime::initial&~azruntime::Word(2);runtime_requested.store(runtime_applied);
    }
    transition_trace=env(L"FH2_TRANSITION_TRACE");
    native_gameplay_gate=owned_play_mode&&env(L"FH2_OWNED_SESSION")&&env(L"FH2_OWNED_NATIVE_READY");
    owned_play_compact=owned_play_mode&&!env(L"FH2_OWNED_PLAY_TRACE");
    if(swprintf_s(path,L"%s\\fg-live.log",logs)>=0)logfile=_wfsopen(path,L"wt",_SH_DENYWR);
    if(env(L"FH2_LOCK_TRACE")&&swprintf_s(path,L"%s\\fg-lock.log",logs)>=0)locklog=_wfsopen(path,L"wt",_SH_DENYWR);
    transition_clock();
    auto init=entry<PFun_slInit>(m,"slInit");auto supported=entry<PFun_slIsFeatureSupported>(m,"slIsFeatureSupported");
    auto set_device=entry<PFun_slSetD3DDevice>(m,"slSetD3DDevice");auto get_fn=entry<PFun_slGetFeatureFunction>(m,"slGetFeatureFunction");
    auto upgrade=entry<PFun_slUpgradeInterface>(m,"slUpgradeInterface");get_native=entry<PFun_slGetNativeInterface>(m,"slGetNativeInterface");
    if(!init||!supported||!set_device||!get_fn||!upgrade||!get_native)return E_NOINTERFACE;
    const sl::Feature features[]={sl::kFeatureDLSS_G,sl::kFeatureReflex,sl::kFeaturePCL};
    sl::Preferences prefs;prefs.flags=sl::PreferenceFlags::eUseManualHooking|sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    prefs.featuresToLoad=features;prefs.numFeaturesToLoad=_countof(features);prefs.pathsToPlugins=paths;prefs.numPathsToPlugins=1;
    prefs.pathToLogsAndData=logs;prefs.engine=sl::EngineType::eCustom;prefs.engineVersion="1.0.0";prefs.projectId="24afd02c-9d57-443b-ad60-ea52556756a9";
    if(init(prefs,sl::kSDKVersion)!=sl::Result::eOk)return E_ABORT;
    LUID luid=dev->GetAdapterLuid();sl::AdapterInfo adapter;adapter.deviceLUID=reinterpret_cast<uint8_t*>(&luid);adapter.deviceLUIDSizeInBytes=sizeof(luid);
    for(auto f:features)if(supported(f,adapter)!=sl::Result::eOk)return DXGI_ERROR_UNSUPPORTED;
    if(set_device(dev.Get())!=sl::Result::eOk)return E_ABORT;
    set_options=feature<PFun_slDLSSGSetOptions>(get_fn,sl::kFeatureDLSS_G,"slDLSSGSetOptions");
    get_state=feature<PFun_slDLSSGGetState>(get_fn,sl::kFeatureDLSS_G,"slDLSSGGetState");
    marker=feature<PFun_slPCLSetMarker>(get_fn,sl::kFeaturePCL,"slPCLSetMarker");
    reflex_options=feature<PFun_slReflexSetOptions>(get_fn,sl::kFeatureReflex,"slReflexSetOptions");
    new_token=entry<PFun_slGetNewFrameToken>(m,"slGetNewFrameToken");set_constants=entry<PFun_slSetConstants>(m,"slSetConstants");set_tag=entry<PFun_slSetTagForFrame>(m,"slSetTagForFrame");
    if(!set_options||!get_state||!marker||!reflex_options||!new_token||!set_constants||!set_tag)return E_NOINTERFACE;
    options.mode=sl::DLSSGMode::eOff;options.numFramesToGenerate=1;options.numBackBuffers=3;
    options.mvecDepthWidth=rw;options.mvecDepthHeight=rh;options.colorWidth=ow;options.colorHeight=oh;
    options.colorBufferFormat=options.hudLessBufferFormat=DXGI_FORMAT_R10G10B10A2_UNORM;
    options.depthBufferFormat=DXGI_FORMAT_R32_FLOAT;options.mvecBufferFormat=DXGI_FORMAT_R16G16_FLOAT;
    options.queueParallelismMode=sl::DLSSGQueueParallelismMode::eBlockPresentingClientQueue;
    // PREPARE/ACTIVE split: keep DLSS-G resources allocated while mode==eOff so
    // a user/gate re-enable does not re-initialise them (about 190 ms hitch).
    // Opt-in only: FH2_FG_RETAIN_OFF=1 (measure retention and transition safety).
    {
        wchar_t keep[2]{};const DWORD n=GetEnvironmentVariableW(L"FH2_FG_RETAIN_OFF",keep,2);
        const bool retain=n==1&&keep[0]==L'1';
        if(retain)options.flags=options.flags|sl::DLSSGFlags::eRetainResourcesWhenOff;
        log("FG RETAIN_RESOURCES_WHEN_OFF enabled=%d",retain);
    }
    if(set_options(sl::ViewportHandle(0),options)!=sl::Result::eOk)return E_ABORT;
    sl::ReflexOptions reflex;reflex.mode=sl::ReflexMode::eLowLatency;
    if(reflex_options(reflex)!=sl::Result::eOk)return E_ABORT;
    void *fp=factory;if(upgrade(&fp)!=sl::Result::eOk||!fp||fp==factory)return E_NOINTERFACE;
    ComPtr<IDXGIFactory2> proxy_factory;proxy_factory.Attach(static_cast<IDXGIFactory2*>(fp));
    ComPtr<IDXGISwapChain1> sc;HRESULT hr=proxy_factory->CreateSwapChainForHwnd(q.Get(),window,desc,fs,out,&sc);
    if(FAILED(hr))return hr;
    ComPtr<IUnknown> base;
    if(get_native(sc.Get(),reinterpret_cast<void**>(base.GetAddressOf()))!=sl::Result::eOk||!base||base.Get()==sc.Get())return E_NOINTERFACE;
    device=dev;present_queue=q;managed=sc.Get();enabled=env(L"FH2_STREAMLINE_LIVE_FG");
    probe_final_write_enabled=env(L"FH2_D61_FINAL_WRITE");
    probe_live_list_read_enabled=env(L"FH2_D61_LIVE_LIST_READ");
    probe_managed_only=env(L"FH2_D8_MANAGED_ONLY");
    probe_light_observe=env(L"FH2_D8_LIGHT_OBSERVE");
    probe_timeline_enabled=env(L"FH2_D8_TIMELINE");
    probe_contract_enabled=env(L"FH2_D9_FRAME_CONTRACT")&&probe_final_write_enabled&&probe_live_list_read_enabled&&!probe_managed_only;
    probe_owned_enabled=env(L"FH2_D13_OWNED_SNAPSHOT");
    observe_deferred_output=env(L"FH2_DEFERRED_OUTPUT_OBSERVE")&&!probe_owned_enabled&&!probe_managed_only;
    owned_sdr_trial=observe_deferred_output&&env(L"FH2_STREAMLINE_SDR");
    verify_owned_output=observe_deferred_output&&probe_contract_enabled&&probe_timeline_enabled&&env(L"FH2_DEFERRED_OUTPUT_VERIFY");
    verify_physical_output=verify_owned_output&&env(L"FH2_DEFERRED_PHYSICAL_VERIFY");
    trace_physical_transfer=verify_physical_output&&env(L"FH2_DEFERRED_PHYSICAL_TRACE");
    read_on_physical_writer=trace_physical_transfer&&env(L"FH2_DEFERRED_WRITER_READBACK");
    burst_requested=read_on_physical_writer&&env(L"FH2_DEFERRED_FG_BURST");
    burst_reserve=burst_requested&&env(L"FH2_DEFERRED_FG_RESERVE");
    if(sr_only_dynamic.load()&&!fg800_opt_in.load()){
        enabled=false;burst_requested=false;burst_reserve=false;
        burst_cancelled=true;
    }
    SetLastError(ERROR_SUCCESS);
    const DWORD multiplier_n=GetEnvironmentVariableW(L"FH2_OWNED_FG_MULTIPLIER",nullptr,0);
    const DWORD multiplier_error=multiplier_n?ERROR_SUCCESS:GetLastError();
    if(multiplier_n)owned_multiplier=menu_env_uint(L"FH2_OWNED_FG_MULTIPLIER",0,2,6);
    else if(multiplier_error!=ERROR_ENVVAR_NOT_FOUND)owned_multiplier=0;
    if(!azplay::valid_multiplier(owned_multiplier))burst_cancelled=true;
    // Play does not arm any missing preflight or override the existing opt-in.
    if(owned_play_mode&&(!burst_requested||!burst_reserve||env(L"FH2_OWNED_MENU_GATE_DISABLE")))burst_cancelled=true;
    if(sr_only_dynamic.load())log("SR RESOLUTION_CHAIN render=%ux%u output=%ux%u fgAllowed=%d startupOnly=1 experimentalFG800=%d",
        rw,rh,ow,oh,fg800_opt_in.load(),fg800_opt_in.load());
    log("FG PLAY_CONFIG enabled=%d compact=%d requestedMultiplier=%u frameCap=%s cancelled=%d qpc=%lld",
        owned_play_mode,owned_play_compact,owned_multiplier,owned_play_mode?"NONE":"BURST",burst_cancelled,qpc());
    // Default ON only for the existing explicit experimental owned-FG burst.
    // Legacy comparison needs a separate deliberate opt-out, never arms FG.
    menu_gate_enabled=burst_requested&&!env(L"FH2_OWNED_MENU_GATE_DISABLE");
    if(fg800_opt_in.load()&&(enabled||!observe_deferred_output||!verify_owned_output||
       !verify_physical_output||!burst_requested||!burst_reserve||!menu_gate_enabled)){
        fg800_blocked.store(true);burst_cancelled=true;
        log("FG 800_CONFIG_REJECT reason=owned_output_contract_required srPreserved=1");
    }
    if(burst_requested&&!menu_gate_enabled&&GetEnvironmentVariableW(L"FH2_OWNED_GAMEPLAY_PERMIT_FILE",nullptr,0)){
        // A configured lifecycle owner must not be ignored by a legacy
        // comparison opt-out.
        burst_cancelled=true;
        log("FG MENU_TRANSITION_CONFIG permitConfigured=1 permitConfigError=1 reason=gate_disabled qpc=%lld",qpc());
    }
    if(menu_gate_enabled){
        LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);
        menu_gate.configure(freq.QuadPart>0?static_cast<uint64_t>(freq.QuadPart):0,
            menu_env_uint(L"FH2_OWNED_MENU_GATE_FRAMES",8,4,60),
            menu_env_uint(L"FH2_OWNED_MENU_GATE_SPAN_MS",200,100,2000),
            menu_env_uint(L"FH2_OWNED_MENU_GATE_GAP_MS",azmenu::default_gap_ms,30,250),
            menu_env_uint(L"FH2_OWNED_MENU_GATE_RECOVERY_MS",azmenu::default_recovery_span_ms,100,5000));
        menu_gate.suspend(generation,serial);
        if(!probe_final_write_enabled||!menu_gate.frequency)burst_cancelled=true;
        SetLastError(ERROR_SUCCESS);
        DWORD permit_n=GetEnvironmentVariableW(L"FH2_OWNED_GAMEPLAY_PERMIT_FILE",menu_permit_path,_countof(menu_permit_path));
        DWORD permit_error=permit_n?ERROR_SUCCESS:GetLastError();
        menu_permit_configured=permit_n!=0;
        if(permit_n>=_countof(menu_permit_path)||(!permit_n&&permit_error!=ERROR_ENVVAR_NOT_FOUND)){
            burst_cancelled=true;menu_permit_configured=false;
        }
        log("FG MENU_TRANSITION_CONFIG recoveryMs=%u permitConfigured=%d permitConfigError=%d qpc=%lld",
            menu_gate.recovery_span_ms,menu_permit_configured,permit_n>=_countof(menu_permit_path)||(!permit_n&&permit_error!=ERROR_ENVVAR_NOT_FOUND),qpc());
    }
    log("FG MENU_GATE_CONFIG enabled=%d frames=%u spanMs=%u gapMs=%u frequency=%llu generation=%llu observer=%d cancelled=%d recoveryMs=%u qpc=%lld",
        menu_gate_enabled,menu_gate.frames,menu_gate.span_ms,menu_gate.gap_ms,menu_gate.frequency,generation,probe_final_write_enabled,burst_cancelled,menu_gate.recovery_span_ms,qpc());
    owned_fg_burst_count=burst_reserve&&env(L"FH2_DEFERRED_FG_EXTENDED")?extended_fg_burst_count:default_fg_burst_count;
    deferred_slots=burst_reserve?reserved_deferred_slots:default_deferred_slots;
    if(probe_owned_enabled||observe_deferred_output)enabled=false;
    log("FG DEFERRED_CONFIG enabled=%d slots=%u forcedOff=%d",observe_deferred_output,deferred_slots,observe_deferred_output&&!burst_requested);
    log("FG OWNED_OUTPUT_CONFIG verify=%d physical=%d maxCopies=%u required=%u mode=0",verify_owned_output,verify_physical_output,output_preflight_slots,output_preflight_required);
    log("FG OWNED_FG_CONFIG requested=%d maximum=%u reserve=%d sdr=%d colorSpace=%u",burst_requested,owned_fg_burst_count,burst_reserve,owned_sdr_trial,chain_color_space);
    log("FG D13_CONFIG requested=%d forceOff=%d maxSamples=%u regularSlots=%u sampledTiles=3 tileSize=32 ui=NOT_PROVIDED",probe_owned_enabled,probe_owned_enabled,d13_max_samples,slots);
    log("FG D9_CONFIG requested=%d enabled=%d observedOnly=1 strictReady=0",env(L"FH2_D9_FRAME_CONTRACT"),probe_contract_enabled);
    log("FG D61_CONFIG finalWrite=%d liveListRead=%d cpuFenceHook=0",probe_final_write_enabled,probe_live_list_read_enabled);
    log("FG D8_CONFIG managedOnly=%d lightObserve=%d timeline=%d nonblocking=1",probe_managed_only,probe_light_observe,probe_timeline_enabled);
    initialized=!probe_managed_only&&ensure_hooks();if(!initialized)enabled=false;
    if(!probe_managed_only)refresh_chain(managed,guard,chain_query,false);
    log("FG OWNER managed=%p physical=%p queue=%p device=%p hooks=%d requested=%d generation=%llu",managed,base.Get(),present_queue.Get(),device.Get(),initialized,enabled,generation);
    *result=sc.Detach();
    // On success, release factory/native/creation references outside the
    // sidecar metadata lock as well as the query-local references.
    guard.release();return S_OK;
}
AZEXPORT void __cdecl azslRegisterQueue(ID3D12CommandQueue *wrapper){
    if(!wrapper)return;
    std::lock_guard<MetadataMutex> g(lock);
    if(!initialized||fatal)return;
    auto q=native<ID3D12CommandQueue>(wrapper);
    if(!q||q.Get()==wrapper||q->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT)return;
    if(!patch(q.Get(),10,reinterpret_cast<void*>(&execute))){fatal=true;log("FG FATAL native_queue_hook_failed queue=%p",q.Get());}
    else probe_queue_hooks(q.Get());
}
AZEXPORT void __cdecl azslRequestStatus(){status_requested.store(true);}
AZEXPORT void __cdecl azslRequestRuntime(unsigned action){
    if(sr_only_dynamic.load()&&(!fg800_opt_in.load()||fg800_blocked.load())&&
        (action==azruntime::toggle_fg||action==azruntime::cycle_mfg))return;
    // One foreground hotkey producer; CAS also preserves ordering if
    // another request is published concurrently. No SDK/DXGI or lock.
    auto old=runtime_requested.load();
    for(;;){
        const auto next=azruntime::request(old,action);
        if(next==old||runtime_requested.compare_exchange_weak(old,next))return;
    }
}
// Blur quality follows the user request, not transient SDK arm/suspend.
// Read-only mailbox; no metadata lock or SDK call on a recording thread.
AZEXPORT void __cdecl azslBlock800pFG(){if(fg800_opt_in.load())fg800_blocked.store(true);}
AZEXPORT int __cdecl azslBlurFGRequested(){return owned_play_mode?(!fg800_blocked.load()&&azruntime::fg(runtime_requested.load())?1:0):-1;}
AZEXPORT int __cdecl azslResolutionReady(){return sr_resolution_ready.load()?1:0;}
AZEXPORT int __cdecl azslReady(){std::lock_guard<MetadataMutex> g(lock);return initialized&&!fatal&&managed_color_ready()&&producer_ready();}
AZEXPORT void __cdecl azslSetGameplayReady(){
    std::lock_guard<MetadataMutex> g(lock);
    if(native_gameplay_gate&&!native_gameplay_ready){
        native_gameplay_ready=true;
        log("FG NATIVE_GAMEPLAY_READY generation=%llu qpc=%lld",generation,qpc());
    }
}
AZEXPORT int __cdecl azslNativeChain(IDXGISwapChain1 *sc,IDXGISwapChain1 **out){
    ComPtr<IUnknown> base;ComPtr<IDXGISwapChain1> exact;
    TraceGuard g("native_chain");
    if(!out)return 0;*out=nullptr;
    if(!get_native||sc!=managed||metadata_depth!=1)return 0;
    const auto stamp=chain_stamp();
    g.release();
    const auto result=get_native(sc,reinterpret_cast<void**>(base.GetAddressOf()));
    const bool ok=result==sl::Result::eOk&&base&&SUCCEEDED(base.As(&exact))&&exact;
    g.acquire();
    if(!ok||!chain_current(stamp))return 0;
    *out=exact.Detach();return 1;
}
AZEXPORT void __cdecl azslChainChange(IDXGISwapChain1 *sc,int action,unsigned color,HRESULT hr){
    ChainQuery chain_query;
    TraceGuard g("chain_change",static_cast<uint64_t>(action));if(sc!=managed)return;
    if(sr_only_dynamic.load())sr_resolution_ready.store(false);
    fg800_current_ready.store(false);
    if(action==0){
        chain_resizing=true;invalidate_chain_cache();off("resize");++generation;menu_suspend("resize_generation",true);lineage.clear();bb={};probe_bb={};probe_view_bb={};shape=false;uav_probe=false;
    }else if(action==1){
        chain_resizing=false;invalidate_chain_cache();
        if(SUCCEEDED(hr)&&!probe_managed_only)refresh_chain(sc,g,chain_query,false);
    }else if(action==3){
        // Even a same-value call invalidates an in-flight observation, but
        // does not discard a previously validated generation on success.
        ++chain_revision;chain_color_changing=true;
        chain_color_transition=color!=chain_color_space;
        if(chain_color_transition){
            invalidate_chain_cache();
            off("colorspace");menu_suspend("colorspace_begin",true);discard_deferred_pending();
        }
    }else if(action==2){
        ++chain_revision;chain_color_changing=false;
        const bool changed=chain_color_transition;
        chain_color_transition=false;
        // A failed actual color transition also invalidates prior proofs.
        if(FAILED(hr)&&changed){++generation;invalidate_chain_cache();lineage.clear();menu_suspend("colorspace_failed",true);}
        if(SUCCEEDED(hr)){
            if(color!=chain_color_space){off("colorspace");++generation;invalidate_chain_cache();menu_suspend("colorspace_generation",true);lineage.clear();}
            chain_color_space=color;hdr=color==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            if(!probe_managed_only)refresh_chain(sc,g,chain_query,false);
        }
    }
    log("FG CHAIN action=%d hr=%08lx generation=%llu pq=%d shape=%d colorSpace=%u requestedColorSpace=%u qpc=%lld",
        action,(unsigned long)hr,generation,hdr,shape,chain_color_space,color,qpc());
}
AZEXPORT uint64_t __cdecl azslCameraBegin(ID3D12Device *wrapper,ID3D12GraphicsCommandList *cl,uint64_t resolve,uint64_t recording,uint64_t seq,D3D12_CPU_DESCRIPTOR_HANDLE *rt){
    std::lock_guard<MetadataMutex> g(lock);
    if(!initialized||fatal||!runtime_capture_enabled()||!managed_color_ready()||!producer_ready()||!rt||!resolve||!recording||!wrapper||!gameplay_gate())return 0;
    auto n=native<ID3D12GraphicsCommandList>(cl);
    if(!n||n.Get()==cl||!hook_list(n.Get()))return 0;
    auto &r=record(n.Get());if(!r.known||r.submitted)return 0;
    Packet *p=allocate(resolve,seq);if(!p)return 0;
    if(!p->probe_only&&(new_token(p->token,&(++token_serial))!=sl::Result::eOk||!p->token)){p->bad=true;return 0;}
    if(!make_texture(wrapper,p->camera_tex,64,1,DXGI_FORMAT_R32_FLOAT,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)){p->bad=true;return 0;}
    if(!p->camera_heap){D3D12_DESCRIPTOR_HEAP_DESC d{};d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;d.NumDescriptors=1;
        if(FAILED(wrapper->CreateDescriptorHeap(&d,IID_PPV_ARGS(&p->camera_heap)))){p->bad=true;return 0;}
        wrapper->CreateRenderTargetView(p->camera_tex.Get(),nullptr,p->camera_heap->GetCPUDescriptorHandleForHeapStart());}
    if(!p->camera_rb){
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_READBACK;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=256;d.Height=1;d.DepthOrArraySize=d.MipLevels=1;
        d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&p->camera_rb)))){p->bad=true;return 0;}
    }
    r.has_private_stage=true;p->camera.record=r.id;p->camera.game_record=recording;*rt=p->camera_heap->GetCPUDescriptorHandleForHeapStart();return p->id;
}
AZEXPORT void __cdecl azslCameraEnd(ID3D12GraphicsCommandList *cl,uint64_t id){
    std::lock_guard<MetadataMutex> g(lock);auto *p=find_packet(id);auto n=native<ID3D12GraphicsCommandList>(cl);
    if(!p||!n||record(n.Get()).id!=p->camera.record)return;
    auto tex=native<ID3D12Resource>(p->camera_tex.Get());if(!tex){p->bad=true;return;}
    transition(n.Get(),tex.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION s{},d{};s.pResource=tex.Get();s.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    d.pResource=p->camera_rb.Get();d.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;d.PlacedFootprint.Footprint={DXGI_FORMAT_R32_FLOAT,64,1,1,256};
    n->CopyTextureRegion(&d,0,0,0,&s,nullptr);transition(n.Get(),tex.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
    add(n.Get(),{cam,0,0,id});
}
static void azsl_core_impl(ID3D12GraphicsCommandList *cl,ID3D12Resource *depth,ID3D12Resource *mv,unsigned state,uint64_t resolve,uint64_t recording,uint64_t seq,int reset,int fresh,int jitter,bool jitter_ok,float jx,float jy){
    std::lock_guard<MetadataMutex> g(lock);if(!runtime_capture_enabled())return;auto *p=packet_for(resolve,seq);
    if(!p||p->core.record)return;
    auto n=native<ID3D12GraphicsCommandList>(cl);if(!fresh||(jitter&&!jitter_ok)||!n||n.Get()==cl||!hook_list(n.Get())){p->bad=true;return;}
    auto &r=record(n.Get());if(!r.known||r.submitted){p->bad=true;return;}
    auto d=native<ID3D12Resource>(depth),m=native<ID3D12Resource>(mv);
    r.has_private_stage=true;p->core.record=r.id;p->core.game_record=recording;p->reset=reset!=0;
    p->jitter_x=jitter?jx:0.0f;p->jitter_y=jitter?jy:0.0f;
    // Record the stage even on partial allocation failure, so resources
    // stay alive until that recording is retired and its fence completes.
    bool a=clone(n.Get(),d.Get(),p->depth,rw,rh,DXGI_FORMAT_R32_FLOAT,(D3D12_RESOURCE_STATES)state,p->core_initialized);
    bool b=clone(n.Get(),m.Get(),p->mv,rw,rh,DXGI_FORMAT_R16G16_FLOAT,(D3D12_RESOURCE_STATES)state,p->core_initialized);
    p->core_initialized=a&&b;if(!a||!b){p->bad=true;p->quarantined=true;}
    if(probe_owned_enabled)d13_core(*p,n.Get());
    add(n.Get(),{core,0,0,p->id});
}
// Legacy ABI: a jittered scene is rejected (no-jitter contract).
AZEXPORT void __cdecl azslCore(ID3D12GraphicsCommandList *cl,ID3D12Resource *depth,ID3D12Resource *mv,unsigned state,uint64_t resolve,uint64_t recording,uint64_t seq,int reset,int fresh,int jitter){
    azsl_core_impl(cl,depth,mv,state,resolve,recording,seq,reset,fresh,jitter,false,0.0f,0.0f);
}
// Jitter-aware ABI: the packet carries the viewport jitter into sl::Constants::jitterOffset.
AZEXPORT void __cdecl azslCoreJ(ID3D12GraphicsCommandList *cl,ID3D12Resource *depth,ID3D12Resource *mv,unsigned state,uint64_t resolve,uint64_t recording,uint64_t seq,int reset,int fresh,int jitter,float jx,float jy){
    azsl_core_impl(cl,depth,mv,state,resolve,recording,seq,reset,fresh,jitter,true,jx,jy);
}
AZEXPORT int __cdecl azslWantsFinal(uint64_t resolve){
    std::lock_guard<MetadataMutex> g(lock);return initialized&&!fatal&&runtime_capture_enabled()&&managed_color_ready()&&producer_ready()&&final_packet(resolve)!=nullptr;
}
static void azsl_final_impl(ID3D12GraphicsCommandList *cl,ID3D12Resource *target,ID3D12Resource *hudless,uint64_t resolve,uint64_t recording,unsigned blur){
    std::lock_guard<MetadataMutex> g(lock);if(!runtime_capture_enabled())return;auto *p=final_packet(resolve);
    if(!p||p->final.record)return;
    if(blur>1000){p->bad=true;return;}
    p->blur_permille=blur;
    auto n=native<ID3D12GraphicsCommandList>(cl);
    auto t=native<ID3D12Resource>(target),h=native<ID3D12Resource>(hudless);
    if(!n||n.Get()==cl||!hook_list(n.Get())||!t||!h){p->bad=true;return;}
    auto &r=record(n.Get());uint64_t id=cookie(t.Get()),probe=p->probe_only?observed_cookie(t.Get()):0;
    if(!r.known||r.submitted||(!id&&!probe)){p->bad=true;return;}
    r.has_private_stage=true;p->final.record=r.id;p->final.game_record=recording;
    p->final_source=h;
    bool ok=clone(n.Get(),h.Get(),p->hud,ow,oh,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_STATE_RENDER_TARGET,p->hud_initialized);
    p->hud_initialized=ok;if(!ok){p->bad=true;p->quarantined=true;}
    if(probe_owned_enabled&&!p->bad)d13_final(*p,n.Get(),t.Get(),id);
    if(observe_deferred_output&&is_deferred_slot(*p)&&!p->bad){
        const bool copied=id&&!is_bb(id)&&rgb10_geometry(t->GetDesc())&&
            clone(n.Get(),t.Get(),p->owned_color,ow,oh,DXGI_FORMAT_R10G10B10A2_UNORM,
                  D3D12_RESOURCE_STATE_RENDER_TARGET,p->owned_color_initialized);
        if(copied){p->owned_color_initialized=true;p->owned_source=id;}
        else {p->bad=true;if(p->owned_color)p->quarantined=true;}
        log("FG DEFERRED_SNAPSHOT generation=%llu packet=%llu resolve=%llu source=%llu recording=%llu slot=%zu copied=%d qpc=%lld",
            generation,p->id,p->resolve,id,r.id,static_cast<size_t>(p-&ring[deferred_begin]),copied,qpc());
    }
    add(n.Get(),{final,id,0,p->id,owned_sdr_trial?"NativeSDRFinal":"NativeHDRFinal"});
    if(p->probe_only){probe_note_final(id,probe_light_observe?0:probe_view_identity(t.Get()),p->resolve,p->id);}
    log("FG FINAL_RECORD resolve=%llu packet=%llu target=%p cookie=%llu gameRecording=%llu nativeRecording=%llu generation=%llu hudless=%d probeOnly=%d observedCookie=%llu blurPermille=%u",resolve,p->id,t.Get(),id,recording,r.id,generation,ok,p->probe_only,probe,p->blur_permille);
}
/* Preserve the legacy ABI. A matching proxy carries the applied blur with
   this exact Final packet; never infer it from a later hotkey or a global. */
AZEXPORT void __cdecl azslFinal(ID3D12GraphicsCommandList *cl,ID3D12Resource *target,ID3D12Resource *hudless,uint64_t resolve,uint64_t recording){azsl_final_impl(cl,target,hudless,resolve,recording,1000);}
AZEXPORT void __cdecl azslFinalWithBlur(ID3D12GraphicsCommandList *cl,ID3D12Resource *target,ID3D12Resource *hudless,uint64_t resolve,uint64_t recording,unsigned blur){azsl_final_impl(cl,target,hudless,resolve,recording,blur);}
AZEXPORT void __cdecl azslObserveFinal(ID3D12GraphicsCommandList *cl,ID3D12Resource *target,uint64_t resolve,uint64_t game_record,int routed,unsigned missing){
    std::lock_guard<MetadataMutex> g(lock);
    if(!probe_final_write_enabled||!initialized||fatal||!runtime_capture_enabled()||!managed_color_ready()||!uav_probe||!gameplay_gate())return;
    auto n=native<ID3D12GraphicsCommandList>(cl);
    auto t=native<ID3D12Resource>(target);
    auto id=t?cookie(t.Get()):0;
    if(!id&&t)id=observed_cookie(t.Get());
    if(!n||n.Get()==cl||n->GetType()!=D3D12_COMMAND_LIST_TYPE_DIRECT){
        menu_suspend("native_final_list",true);
        log("FG D6_FINAL_GAP resolve=%llu gameRecording=%llu cookie=%llu reason=native_list routed=%d missing=%u generation=%llu qpc=%lld",resolve,game_record,id,routed,missing,generation,qpc());return;
    }
    auto &r=record(n.Get());uint64_t packet=0;unsigned matches=0;
    if(observe_deferred_output&&id&&r.known&&game_record&&(!owned_play_mode||routed)){
        for(unsigned i=deferred_begin;i<deferred_begin+deferred_slots;++i){
            auto &pending=ring[i];
            if(!pending.id||pending.bad||pending.gen!=generation||pending.resolve>=resolve||pending.final.record)continue;
            // A newer native Final has already been reached. This older
            // packet cannot fill the gap without a matching owned Final.
            pending.bad=true;
            log("FG DEFERRED_DROP generation=%llu packet=%llu resolve=%llu newerFinal=%llu reason=final_not_produced qpc=%lld",
                generation,pending.id,pending.resolve,resolve,qpc());
        }
    }
    // Only the Stage 4 op in this exact recording is a packet candidate.
    if(id)for(auto &o:r.ops)if(o.kind==final&&o.dst==id){
        auto *p=find_packet(o.packet);
        if(p&&p->gen==generation&&p->resolve==resolve&&p->final.record==r.id&&p->final.game_record==game_record){packet=p->id;++matches;}
    }
    if(matches!=1)packet=0;
    if(menu_gate_enabled){
        auto *p=find_packet(packet);
        const bool valid=routed&&missing==0&&id&&r.known&&!r.submitted&&game_record&&
            r.final_writes.size()<64&&p&&is_deferred_slot(*p)&&!p->bad&&!p->quarantined&&
            p->owned_source==id&&p->owned_color&&p->owned_color_initialized&&p->hud_initialized&&
            p->core_initialized&&p->camera.record&&p->core.record;
        // Known unrouted non-backbuffer Final candidates may be auxiliary.
        // Keep all actual write markers below; D9 must still verify the
        // real source transfer. Unknown identities fail immediately.
        const bool deferred_aux=owned_play_mode&&!routed&&id&&!is_bb(id)&&r.known&&!r.submitted&&
            game_record&&r.final_writes.size()<64&&aux_final.defer(generation,resolve,id);
        const bool accepted=!deferred_aux&&menu_gate.native_final(generation,resolve,packet,qpc(),serial,valid);
        if(owned_play_mode&&valid&&accepted)aux_final.accept(generation,resolve,id);
        if(deferred_aux)log("FG AUX_FINAL_DEFER generation=%llu resolve=%llu cookie=%llu nativeRecording=%llu gameRecording=%llu missing=%u qpc=%lld",generation,resolve,id,r.id,game_record,missing,qpc());
        if(transition_trace)log("FG TRANSITION_FINAL generation=%llu resolve=%llu packet=%llu nativeRecording=%llu gameRecording=%llu routed=%d missing=%u packetMatches=%u known=%d submitted=%d finalCapacity=%d sourceMatch=%d colorReady=%d hudReady=%d coreReady=%d cameraRecord=%llu coreRecord=%llu valid=%d accepted=%d cutPacket=%llu nativeRun=%u readyRun=%u qpc=%lld",
            generation,resolve,packet,r.id,game_record,routed,missing,matches,r.known,r.submitted,r.final_writes.size()<64,
            p&&p->owned_source==id,p&&p->owned_color&&p->owned_color_initialized,p&&p->hud_initialized,p&&p->core_initialized,
            p?p->camera.record:0,p?p->core.record:0,valid,accepted,menu_gate.cut,menu_gate.final.count,menu_gate.ready.count,qpc());
        // A menu Final without a destination closes the prior D9 observation
        // epoch. Collect fresh lineage from the first accepted Final so
        // native and completed-input qualification can run concurrently.
        // The menu gate still controls all output copies and SDK tags.
        if(owned_play_mode&&!armed&&d9_running&&d9_generation==generation&&d9_unknown_final_gap&&accepted){
            d9_begin_epoch();
            log("FG OWNED_D9_REARM generation=%llu resolve=%llu packet=%llu cutPacket=%llu qpc=%lld",
                generation,resolve,packet,menu_gate.cut,qpc());
        }
        log("FG MENU_GATE_FINAL generation=%llu resolve=%llu packet=%llu valid=%d accepted=%d routed=%d missing=%u nativeRun=%u readyRun=%u active=%d cutPacket=%llu transitionPending=%d externalBlocked=%d spanRequiredMs=%u qpc=%lld",
            generation,resolve,packet,valid,accepted,routed,missing,menu_gate.final.count,menu_gate.ready.count,menu_gate.active,menu_gate.cut,menu_gate.transition_pending,menu_gate.external_blocked,menu_gate.required_span_ms(),qpc());
    }
    if(r.final_writes.size()>=64){
        if(!r.probe_final_overflow)log("FG D6_LIMIT kind=final_markers max=64 recording=%llu generation=%llu qpc=%lld",r.id,generation,qpc());
        r.probe_final_overflow=true;return;
    }
    probe_track_source(id);
    r.final_writes.push_back({resolve,game_record,id,packet,generation,(unsigned)r.ops.size(),missing,routed!=0});
    log("FG D6_FINAL_RECORD resolve=%llu gameRecording=%llu nativeRecording=%llu cookie=%llu packet=%llu packetMatches=%u afterOp=%zu routed=%d missing=%u generation=%llu known=%d qpc=%lld",
        resolve,game_record,r.id,id,packet,matches,r.ops.size(),routed,missing,generation,r.known,qpc());
}
AZEXPORT int __cdecl azslBeforePresent(IDXGISwapChain1 *sc,UINT flags,uint64_t call){
    ChainQuery chain_query; // destroyed after g; never retain swapchain/buffer refs across Present
    TraceGuard g("before_present",call);
    if(probe_managed_only||sc!=managed||flags&DXGI_PRESENT_TEST||active.call)return 0;
    if(sr_only_dynamic.load()&&!fg800_opt_in.load()){
        // Keep FG OFF; perform actual current-buffer checks without SDK
        // tags, owned copies, mode changes, or an extra Present.
        const bool was_ready=sr_resolution_ready.load();
        if(!initialized||fatal||!managed_color_ready()||
           !refresh_chain(sc,g,chain_query,true,call))sr_resolution_ready.store(false);
        if(was_ready!=sr_resolution_ready.load())
            log("SR RESOLUTION_READY ready=%d generation=%llu output=%ux%u physicalQualified=%d",
                sr_resolution_ready.load(),generation,ow,oh,physical_generation==generation);
        return 0;
    }
    if(metadata_depth!=1){lock_event("before_present","reject_nested",call);return 0;}
    if(verify_owned_output)poll_owned_output();
    active={};active.call=call?call:UINT64_MAX;active.gen=generation;
    apply_runtime_request();
    if(!initialized||fatal||!managed_color_ready()){
        menu_suspend("chain_not_ready");off("chain_or_hooks_or_gameplay_gate");return 1;
    }
    if(!menu_permit()){
        if(armed)off("owned_fg_transition_inhibit");
        // Refresh observed geometry even while inhibited so later native
        // Final observation can continue across a genuine generation change.
        if(uav_probe)probe_poll_fences();
        d9_window(false);
        discard_deferred_pending();
        return 1; // forward the original managed Present with FG OFF
    }
    // The native producer callback only records invalidation. SDK mode
    // changes remain at the existing managed Present / DXGI boundaries.
    if(!refresh_chain(sc,g,chain_query,true,call)){
        if(sr_only_dynamic.load())sr_resolution_ready.store(false);
        fg800_current_ready.store(false);
        menu_suspend("chain_query_invalid",true);off("chain_query_invalid");
        d9_window(false);discard_deferred_pending();return 1;
    }
    if(!initialized||fatal||!managed_color_ready()||active.gen!=generation||metadata_depth!=1){
        menu_suspend("chain_query_transition",true);off("chain_query_transition");
        d9_window(false);discard_deferred_pending();return 1;
    }
    if(auto_fg_pending&&fg800_opt_in.load()&&!fg800_blocked.load()&&
       sr_resolution_ready.load()&&fg800_current_ready.load()&&gameplay_gate()){
        auto old=runtime_requested.load();
        while(true){
            const auto next=azruntime::auto_fg(old);
            if(next==old||runtime_requested.compare_exchange_weak(old,next))break;
        }
        if(azruntime::fg(runtime_requested.load())){
            auto_fg_pending=false;
            log("FG AUTO_REQUEST generation=%llu requested=%d qpc=%lld",generation,1,qpc());
        }
    }
    // A hotkey can arrive during the unlocked chain query. Apply only
    // at this same managed boundary, before any owned output or SDK tag.
    apply_runtime_request();
    if(!runtime_capture_enabled()){
        if(armed)off(fg800_opt_in.load()&&fg800_blocked.load()?"800_profile_disabled":"user_runtime_paused");
        if(uav_probe)probe_poll_fences();
        d9_window(false);discard_deferred_pending();return 1;
    }
    // Before any owned output or SDK tag, resolve auxiliary observations.
    // No accepted same-Resolve Final, same target or ambiguity => stop.
    if(owned_play_mode&&menu_gate_enabled){
        const auto aux=aux_final.consume(generation);
        if(aux.auxiliary||aux.unresolved||aux.overflow)
            log("FG AUX_FINAL_BOUNDARY generation=%llu call=%llu disjoint=%u unresolved=%u overflow=%d qpc=%lld",generation,call,aux.auxiliary,aux.unresolved,aux.overflow,qpc());
        if(aux.unresolved||aux.overflow)menu_suspend("native_final_unresolved",true);
    }
    // A producer may have invalidated the history while DXGI was queried.
    if(menu_gate_enabled&&armed&&!menu_gate.active)off("owned_fg_native_final_gap");
    if(menu_gate_enabled&&armed&&!menu_gate.recent(generation,qpc())){
        menu_suspend("native_final_stale");off("owned_fg_native_final_stale");
    }
    if(!shape){
        if(uav_probe&&gameplay_gate()){
            probe_poll_fences();d13_poll();
            {
                unsigned i=chain_query.index;
                if(i<probe_bb.size()){
                    log("FG PRESENT_SKIP call=%llu generation=%llu index=%u cookie=%llu reason=uav_probe_only qpc=%lld",call,generation,i,probe_bb[i],qpc());
                    auto qid=probe_queue_identity(present_queue.Get());
                    log("FG D5_PRESENT call=%llu generation=%llu index=%u cookie=%llu queueId=%llu tid=%lu qpc=%lld",call,generation,i,probe_bb[i],qid,(unsigned long)GetCurrentThreadId(),qpc());
                    azfg::Transfer transfer;
                    if(d9_window(true))transfer=d9_present(call,i,probe_bb[i],qid);
                    if(owned_play_mode&&armed&&burst_budget()&&menu_gate_enabled&&
                       !transfer.dst&&menu_gate.miss_input(generation,qpc(),serial)){
                        log("FG MENU_GATE_TRANSFER_RECOVERY call=%llu generation=%llu cutPacket=%llu qpc=%lld",
                            call,generation,menu_gate.cut,qpc());
                        off("owned_fg_history_gap");
                    }
                    uint64_t pending_final=0;
                    auto *owned=observe_owned_present(call,i,probe_bb[i],pending_final);
                    OwnedCameraObservation camera_observation;
                    if(transition_trace&&owned){
                        // Observe the first completed input before menu,
                        // output preflight or MFG qualification. This read
                        // cannot authorize any work; preparation below
                        // reuses it so trace mode does not map twice.
                        camera_observation.checked=true;
                        camera_observation.valid=camera_constants(*owned,camera_observation.constants,!armed,&camera_observation.reason);
                        transition_input(camera_observation.valid?"OWNED_INPUT_READY":"OWNED_INPUT_CANDIDATE",
                            camera_observation.reason,*owned,transfer,call,!armed,camera_observation.valid,"candidate",false);
                    }
                    if(transition_trace)log("FG TRANSITION_CANDIDATE call=%llu generation=%llu packet=%llu resolve=%llu selected=%d transferValid=%d pendingFinalResolve=%llu cutPacket=%llu cancelled=%d mode=%d qpc=%lld",
                        call,generation,owned?owned->id:0,owned?owned->resolve:0,owned!=nullptr,transfer.dst!=0,pending_final,menu_gate.cut,burst_cancelled,armed,qpc());
                    if(owned_play_mode&&armed&&burst_budget()&&menu_gate_enabled&&transfer.dst&&
                       pending_final&&menu_gate.miss_input(generation,qpc(),serial)){
                        log("FG MENU_GATE_INPUT_RECOVERY call=%llu generation=%llu pendingFinalResolve=%llu cutPacket=%llu qpc=%lld",
                            call,generation,pending_final,menu_gate.cut,qpc());
                        off("owned_fg_history_gap");
                    }
                    if(verify_owned_output&&owned&&!flags&&call&&transfer.dst){
                        const bool blur_continuity=!armed||azruntime::blur_history_compatible(last_blur_permille,owned->blur_permille);
                        if(!blur_continuity)log("FG BLUR_HISTORY_CUT resolve=%llu packet=%llu previous=%u current=%u qpc=%lld",owned->resolve,owned->id,last_blur_permille,owned->blur_permille,qpc());
                        const bool continuity=!armed||(last_generation==owned->gen&&owned->resolve==last_resolve+1&&!owned->reset&&blur_continuity);
                        bool qualified=true;
                        if(menu_gate_enabled){
                            // No CPU or GPU wait: candidate already passed
                            // d13_inputs_done in observe_owned_present.
                            if(!continuity){menu_suspend("owned_history_gap");off("owned_fg_history_gap");}
                            qualified=continuity&&menu_gate.candidate(owned->gen,owned->resolve,owned->id,qpc(),owned->reset,serial);
                            if(transition_trace&&!qualified)log("FG TRANSITION_BLOCK call=%llu generation=%llu packet=%llu resolve=%llu reason=menu_qualification continuity=%d cutPacket=%llu nativeRun=%u readyRun=%u transitionPending=%d qpc=%lld",
                                call,generation,owned->id,owned->resolve,continuity,menu_gate.cut,menu_gate.final.count,menu_gate.ready.count,menu_gate.transition_pending,qpc());
                            if(!qualified&&armed)off("owned_fg_menu_requalify");
                            log("FG MENU_GATE_READY call=%llu generation=%llu packet=%llu resolve=%llu qualified=%d nativeRun=%u readyRun=%u active=%d cutPacket=%llu transitionPending=%d spanRequiredMs=%u nativeSpanTicks=%llu readySpanTicks=%llu transferRecovery=%d qpc=%lld",
                                call,generation,owned->id,owned->resolve,qualified,menu_gate.final.count,menu_gate.ready.count,menu_gate.active,menu_gate.cut,menu_gate.transition_pending,menu_gate.required_span_ms(),
                                menu_gate.final.last-menu_gate.final.first,menu_gate.ready.last-menu_gate.ready.first,menu_gate.transfer_recovery,qpc());
                        }
                        const bool burst=burst_requested&&!burst_cancelled&&continuity&&qualified&&
                            burst_budget()&&owned_output_preflight()&&mfg_ready();
                        // Qualification uses completed candidates without
                        // substituting their color into the game's output.
                        // Even OFF preflight copies wait for qualification.
                        if(burst){
                            const auto attempt=azowned::attempt_tag(
                                [&]{return prepare_owned_frame(*owned,transfer,call,camera_observation);},
                                [&]{return copy_owned_output(*owned,chain_query.buffers[i].Get(),i,transfer,call,true);},
                                [&]{return tag_owned_frame(*owned,transfer,i,call,camera_observation.constants);});
                            if(attempt==azowned::TagAttempt::tagged)return 1;
                            // Bad input can recover through a fresh history;
                            // a failed SDK call still ends this experiment.
                            if(azowned::cancels_session(attempt))burst_cancelled=true;
                            const bool copied=attempt==azowned::TagAttempt::sdk_rejected;
                            log("FG OWNED_FG_SKIP call=%llu resolve=%llu copied=%d cancelled=%d frames=%llu attempt=%u qpc=%lld",
                                call,owned->resolve,copied,burst_cancelled,burst_frames,unsigned(attempt),qpc());
                        }else if(qualified)copy_owned_output(*owned,chain_query.buffers[i].Get(),i,transfer,call,false);
                    }
                }
            }
        }else {
            menu_suspend("gameplay_gate_closed",true);
            if(armed)off("owned_fg_gameplay_gate");
            d9_window(false);
            // Retire pre-menu snapshots via their existing fences.
            discard_deferred_pending();
        }
        if(armed)off(!burst_budget()?"owned_fg_burst_limit":"owned_fg_history_gap");
        return 1;
    }
    if(observe_deferred_output){menu_suspend("managed_shape_changed",true);off("owned_fg_shape_changed");return 1;}
    if(probe_owned_enabled){off("d13_snapshot_only");return 1;}
    if(probe_light_observe){off("light_probe_only");return 1;}
    if(!gameplay_gate()){off("chain_or_hooks_or_gameplay_gate");return 1;}
    unsigned index=chain_query.index;active.index=index;
    if(index>=bb.size()){off("index");return 1;}
    auto it=lineage.find(bb[index]);auto v=it==lineage.end()?Provenance{}:it->second;
    lineage.erase(bb[index]); // consume once, never re-use old contents
    auto *p=find_packet(v.packet);
    if(!p||p->probe_only||p->bad||p->presented||p->gen!=generation||v.gen!=generation||v.queue!=present_queue.Get()||!v.fence){
        off("unproven_present_lineage");
        log("FG PRESENT_SKIP call=%llu generation=%llu index=%u cookie=%llu reason=lineage packet=%llu packetBad=%d packetPresented=%d transferRecording=%llu submit=%llu actualQueue=%p expectedQueue=%p transferFence=%d",call,generation,index,bb[index],v.packet,p?p->bad:0,p?p->presented:0,v.record,v.submit,v.queue,present_queue.Get(),bool(v.fence));return 1;
    }
    if(!p->camera.submitted||!p->core.submitted||!p->final.submitted||!p->camera.retired||!p->core.retired||!p->final.retired){
        off("producer_record_not_retired");
        log("FG PRESENT_SKIP call=%llu resolve=%llu packet=%llu reason=producer_lifetime cameraSubmitted=%d coreSubmitted=%d finalSubmitted=%d cameraRetired=%d coreRetired=%d finalRetired=%d",call,p->resolve,p->id,p->camera.submitted,p->core.submitted,p->final.submitted,p->camera.retired,p->core.retired,p->final.retired);return 1;
    }
    // Only the 256-byte camera is CPU mapped, and only after its fence is
    // already complete. No CPU fence wait or color comparison on Present.
    auto now=GetTickCount64();bool blur_change=armed&&!azruntime::blur_history_compatible(last_blur_permille,p->blur_permille);
    if(blur_change)log("FG BLUR_HISTORY_CUT resolve=%llu packet=%llu previous=%u current=%u qpc=%lld",p->resolve,p->id,last_blur_permille,p->blur_permille,qpc());
    bool reset=!last_resolve||p->reset||last_generation!=generation||last_resolve+1!=p->resolve||now-last_tick>250||blur_change;
    sl::Constants camera;
    if(!p->camera.fence.done()){
        p->bad=true;off("camera_pending");log("FG PRESENT_SKIP call=%llu resolve=%llu packet=%llu reason=camera_fence_pending",call,p->resolve,p->id);return 1;
    }
    if(!submitted_input_ready(present_queue.Get(),v.fence,v.queue)||
       !submitted_input_ready(present_queue.Get(),p->core.fence,p->core.queue)||
       !submitted_input_ready(present_queue.Get(),p->final.fence,p->final.queue)){
        p->bad=true;off("input_not_ready");log("FG PRESENT_SKIP call=%llu resolve=%llu packet=%llu reason=nonblocking_input_not_ready",call,p->resolve,p->id);return 1;
    }
    if(!p->token||!camera_constants(*p,camera,reset)){
        p->bad=true;off("guides_or_camera");log("FG PRESENT_SKIP call=%llu resolve=%llu packet=%llu reason=guides_or_camera",call,p->resolve,p->id);return 1;
    }
    if(reset&&armed)off("discontinuity");
    const sl::ViewportHandle vp(0);sl::Extent render{0,0,rw,rh},full{0,0,ow,oh};
    sl::Resource depth(sl::ResourceType::eTex2d,p->depth.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
      mv(sl::ResourceType::eTex2d,p->mv.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
      hud(sl::ResourceType::eTex2d,p->hud.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    const sl::ResourceTag tags[]={{&depth,sl::kBufferTypeDepth,sl::eValidUntilPresent,&render},{&mv,sl::kBufferTypeMotionVectors,sl::eValidUntilPresent,&render},
      {&hud,sl::kBufferTypeHUDLessColor,sl::eValidUntilPresent,&full},{nullptr,sl::kBufferTypeBackbuffer,sl::eValidUntilPresent,&full}};
    auto status=set_constants(camera,*p->token,vp);
    if(status==sl::Result::eOk){p->tagged=true;status=set_tag(*p->token,vp,tags,_countof(tags),nullptr);}
    if(status==sl::Result::eOk)status=marker(sl::PCLMarker::ePresentStart,*p->token);
    if(status==sl::Result::eOk&&enabled&&!armed){options.mode=sl::DLSSGMode::eOn;status=set_options(vp,options);armed=status==sl::Result::eOk;}
    if(status!=sl::Result::eOk){p->bad=true;off("sdk_tag_or_enable");}
    p->presented=true;active.packet=p->id;active.reset=reset;
    if(status==sl::Result::eOk){last_resolve=p->resolve;last_generation=generation;last_tick=now;last_blur_permille=p->blur_permille;}
    log("FG PRESENT_TAG call=%llu resolve=%llu packet=%llu token=%u generation=%llu index=%u bufferCookie=%llu transferRecording=%llu submit=%llu queue=%p reset=%d mode=%d result=%u qpc=%lld blurPermille=%u",call,p->resolve,p->id,(uint32_t)*p->token,generation,index,bb[index],v.record,v.submit,v.queue,reset,armed,(unsigned)status,qpc(),p->blur_permille);
    return 1;
}
AZEXPORT void __cdecl azslAfterPresent(HRESULT hr){
    const auto after_enter=transition_trace?qpc():0;
    TraceGuard g("after_present",active.call);
    if(!active.call)return;auto a=active;active={};auto *p=find_packet(a.packet);
    if(p&&p->token){lock_event("sdk_present_end","enter",a.call);
        const auto marker_result=marker(sl::PCLMarker::ePresentEnd,*p->token);
        lock_event("sdk_present_end","return",a.call,static_cast<HRESULT>(marker_result));}
    sl::DLSSGState state{};
    const auto query_begin=transition_trace?qpc():0;
    lock_event("sdk_get_state","enter",a.call);
    auto r=get_state?get_state(sl::ViewportHandle(0),state,nullptr):static_cast<sl::Result>(-1);
    lock_event("sdk_get_state","return",a.call,static_cast<HRESULT>(r));
    const auto query_end=transition_trace?qpc():0;
    if(fg800_opt_in.load()){
        const unsigned minimum=r==sl::Result::eOk?state.minWidthOrHeight:0;
        const bool ok=r==sl::Result::eOk&&state.status==sl::DLSSGStatus::eOk;
        const bool eligible=azres_fg800_sdk_geometry(rw,rh,ow,oh,minimum,r==sl::Result::eOk,ok);
        static bool logged=false;static uint64_t logged_generation=0;
        if(!logged||logged_generation!=generation||fg800_sdk_minimum!=minimum||fg800_sdk_status_ok!=ok){
            log("FG 800_CAPS generation=%llu sdkResult=%u sdkStatus=%u minDimension=%u geometryEligible=%d maxGenerated=%u",
                generation,(unsigned)r,(unsigned)state.status,minimum,eligible,r==sl::Result::eOk?state.numFramesToGenerateMax:0);
            logged=true;logged_generation=generation;
        }
        fg800_sdk_minimum=minimum;fg800_sdk_status_ok=ok;
    }
    if(r==sl::Result::eOk){
        if(!owned_caps_known||owned_caps_generation!=generation||owned_max_generated!=state.numFramesToGenerateMax)
            log("FG MFG_CAPS generation=%llu sdkMaxGenerated=%u requestedMultiplier=%u qpc=%lld",generation,state.numFramesToGenerateMax,owned_multiplier,qpc());
        owned_caps_known=true;owned_caps_generation=generation;owned_max_generated=state.numFramesToGenerateMax;
    }else owned_caps_known=false;
    if(verify_owned_output)complete_owned_present(a.call,hr);
    if(p&&p->tagged){
        if(r==sl::Result::eOk&&state.inputsProcessingCompletionFence&&state.lastPresentInputsProcessingCompletionFenceValue){
            auto *f=static_cast<ID3D12Fence*>(state.inputsProcessingCompletionFence);
            p->consumption.f=f;p->consumption.value=state.lastPresentInputsProcessingCompletionFenceValue;
        }else if(r==sl::Result::eOk&&SUCCEEDED(hr)){
            // D3D12 default eBlockPresentingClientQueue: queue signal is
            // ordered after SL's input-processing wait. Never use this
            // fallback in eBlockNoClientQueues mode.
            p->consumption=signal(present_queue.Get());
        }
        if(!p->consumption)p->quarantined=true;
    }
    log("FG PRESENT_RESULT call=%llu resolve=%llu token=%u reset=%d mode=%d hr=%08lx sdkResult=%u sdkStatus=%u framesSinceQuery=%u consumptionFence=%p consumptionValue=%llu sdkFence=%d requestedMultiplier=%u sdkMaxGenerated=%u generation=%llu packet=%llu afterEnterQpc=%lld sdkQueryBeginQpc=%lld sdkQueryEndQpc=%lld qpc=%lld",
       a.call,p?p->resolve:0,p&&p->token?(uint32_t)*p->token:0,a.reset,armed,(unsigned long)hr,(unsigned)r,(unsigned)state.status,state.numFramesActuallyPresented,
       p?p->consumption.f.Get():nullptr,p?p->consumption.value:0,state.inputsProcessingCompletionFence!=nullptr,owned_multiplier,r==sl::Result::eOk?state.numFramesToGenerateMax:0,
       a.gen,a.packet,after_enter,query_begin,query_end,qpc());
    if(owned_play_mode){
        static uint64_t reported=0,queries=0,tagged_queries=0,next_stats=0;
        if(hr==S_OK&&r==sl::Result::eOk){++queries;reported+=state.numFramesActuallyPresented;if(p&&p->tagged)++tagged_queries;}
        auto now=GetTickCount64();
        if(now>=next_stats){
            next_stats=now+1000;
            log("FG PLAY_STATS generation=%llu taggedInputs=%llu taggedQueries=%llu queries=%llu sdkReportedPresents=%llu requestedMultiplier=%u sdkMaxGenerated=%u mode=%d cancelled=%d records=%zu execute=%llu qpc=%lld",
                generation,burst_frames,tagged_queries,queries,reported,owned_multiplier,owned_max_generated,armed,burst_cancelled,records.size(),probe_execute_serial,qpc());
        }
    }
    if(hr!=S_OK||r!=sl::Result::eOk||state.status!=sl::DLSSGStatus::eOk){
        if(burst_requested&&p&&p->tagged)burst_cancelled=true;
        off("present_or_sdk_status");
    }
}
AZEXPORT void __cdecl azslObserveOwnedPhysical(IDXGISwapChain1 *sc,UINT flags,uint64_t parent,uint64_t call){
    if(!verify_physical_output||!parent||!call||flags)return;
    ComPtr<IDXGISwapChain3> chain;ComPtr<ID3D12Resource> buffer;
    TraceGuard g("physical_present",call);
    if(metadata_depth!=1||sc==managed||sc!=physical_identity||parent!=active.call||active.gen!=generation||
       physical_generation!=generation||!needs_owned_physical(parent))return;
    const auto stamp=chain_stamp();
    g.release();
    lock_event("physical_current_QI","enter",call);
    auto hr=sc->QueryInterface(IID_PPV_ARGS(&chain));
    lock_event("physical_current_QI","return",call,hr);
    unsigned index=UINT_MAX,recheck=UINT_MAX;
    bool ok=false;
    if(SUCCEEDED(hr)&&chain){
        lock_event("physical_current_GetIndex","enter",call);
        index=chain->GetCurrentBackBufferIndex();
        lock_event("physical_current_GetIndex","return",call,S_OK);
        lock_event("physical_current_GetBuffer","enter",call);
        hr=chain->GetBuffer(index,IID_PPV_ARGS(&buffer));
        lock_event("physical_current_GetBuffer","return",call,hr);
        ok=SUCCEEDED(hr)&&buffer&&rgb10_geometry(buffer->GetDesc());
        recheck=chain->GetCurrentBackBufferIndex();
    }
    g.acquire();
    if(!ok||index!=recheck||!chain_current(stamp)||sc!=physical_identity||
       parent!=active.call||active.gen!=generation)return;
    read_owned_physical(sc,buffer.Get(),index,parent,call);
}
