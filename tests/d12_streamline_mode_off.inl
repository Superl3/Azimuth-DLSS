#pragma once
// D12 standalone only. Every DLSS-G option submission is eOff.
// No link-time dependency on the NVIDIA runtime.
#include <sl.h>
#include <sl_dlss_g.h>
#include <sl_reflex.h>
#include <sl_pcl.h>
#include <DirectXMath.h>
#include <cmath>
#include <filesystem>

enum class Backend { native, app, sdk };
const char *backend_name(Backend b){return b==Backend::app?"streamline-app":b==Backend::sdk?"streamline-sdk":"native";}
std::wstring env_path(const wchar_t *name){
    DWORD n=GetEnvironmentVariableW(name,nullptr,0);
    need(n>1&&n<32768,"D12 runtime/log directory env missing");
    std::wstring s(n,L'\0');
    DWORD got=GetEnvironmentVariableW(name,s.data(),n);
    need(got&&got<n,"D12 env read failed");
    s.resize(got);
    need(std::filesystem::path(s).is_absolute(),"D12 runtime/log directory must be absolute");
    return s;
}
struct D12Sdk {
    HMODULE module=nullptr;
    bool initialized=false,off_confirmed=false,legacy_off=true;
    DWORD owner=0;
    Id generation=1,frame=0;
    std::wstring runtime,logs;
    const wchar_t *plugin_paths[1]{};
    PFun_slShutdown *shutdown=nullptr;
    PFun_slIsFeatureSupported *supported=nullptr;
    PFun_slSetD3DDevice *set_device=nullptr;
    PFun_slGetFeatureFunction *get_fn=nullptr;
    PFun_slUpgradeInterface *upgrade=nullptr;
    PFun_slGetNativeInterface *get_native=nullptr;
    PFun_slGetNewFrameToken *new_token=nullptr;
    PFun_slSetConstants *set_constants=nullptr;
    PFun_slSetTagForFrame *set_tag=nullptr;
    PFun_slPCLSetMarker *marker=nullptr;
    PFun_slDLSSGSetOptions *set_options=nullptr;
    PFun_slDLSSGGetState *get_state=nullptr;
    PFun_slReflexSetOptions *reflex_options=nullptr;
    sl::DLSSGOptions options{};
    sl::FrameToken *active_token=nullptr;
    bool tags_maybe_live=false,present_started=false;
    template<class T> T *entry(const char *name){
        auto p=reinterpret_cast<T*>(GetProcAddress(module,name));
        if(!p){std::fprintf(stderr,"D12_MISSING_EXPORT name=%s\n",name);throw std::runtime_error(name);}
        return p;
    }
    bool record(const char *api,sl::Result r)const{
        std::printf("D12_API name=%s generation=%llu frame=%llu result=%u tid=%lu qpc=%llu\n",
            api,ull(generation),ull(frame),(unsigned)r,(unsigned long)GetCurrentThreadId(),ull(qpc()));
        return r==sl::Result::eOk;
    }
    void call(const char *api,sl::Result r)const{need(record(api,r),api);}
    void thread()const{need(owner==GetCurrentThreadId(),"D12 SDK owner thread changed");}
    template<class T> T *feature(sl::Feature id,const char *name){
        void *p=nullptr;call(name,get_fn(id,name,p));need(p!=nullptr,name);return reinterpret_cast<T*>(p);
    }
    void init(){
        owner=GetCurrentThreadId();runtime=env_path(L"D12_STREAMLINE_RUNTIME");logs=env_path(L"D12_STREAMLINE_LOGS");
        need(std::filesystem::is_directory(runtime)&&std::filesystem::is_directory(logs),"D12 runtime/log directory missing");
        auto path=std::filesystem::path(runtime)/L"sl.interposer.dll";
        module=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        need(module!=nullptr,"LoadLibraryExW sl.interposer.dll");
        auto init_fn=entry<PFun_slInit>("slInit");
        shutdown=entry<PFun_slShutdown>("slShutdown");
        supported=entry<PFun_slIsFeatureSupported>("slIsFeatureSupported");
        set_device=entry<PFun_slSetD3DDevice>("slSetD3DDevice");
        get_fn=entry<PFun_slGetFeatureFunction>("slGetFeatureFunction");
        upgrade=entry<PFun_slUpgradeInterface>("slUpgradeInterface");
        get_native=entry<PFun_slGetNativeInterface>("slGetNativeInterface");
        new_token=entry<PFun_slGetNewFrameToken>("slGetNewFrameToken");
        set_constants=entry<PFun_slSetConstants>("slSetConstants");
        set_tag=entry<PFun_slSetTagForFrame>("slSetTagForFrame");
        const sl::Feature features[]={sl::kFeatureDLSS_G,sl::kFeatureReflex,sl::kFeaturePCL};
        plugin_paths[0]=runtime.c_str();
        sl::Preferences prefs{};
        // No OTA / downloaded plugin flags: local pinned runtime only.
        prefs.flags=sl::PreferenceFlags::eUseManualHooking|sl::PreferenceFlags::eUseFrameBasedResourceTagging;
        prefs.featuresToLoad=features;prefs.numFeaturesToLoad=3;
        prefs.pathsToPlugins=plugin_paths;prefs.numPathsToPlugins=1;
        prefs.pathToLogsAndData=logs.c_str();prefs.engine=sl::EngineType::eCustom;
        prefs.engineVersion="1.0.0";prefs.projectId="24afd02c-9d57-443b-ad60-ea52556756a9";
        call("slInit",init_fn(prefs,sl::kSDKVersion));initialized=true;
        std::printf("D12_SDK_INIT headers=2.14.1 runtime=%ls logs=%ls tid=%lu ota=0\n",runtime.c_str(),logs.c_str(),(unsigned long)owner);
    }
    void bind(ID3D12Device *device,unsigned w,unsigned h){
        thread();LUID luid=device->GetAdapterLuid();sl::AdapterInfo ai{};
        ai.deviceLUID=reinterpret_cast<uint8_t*>(&luid);ai.deviceLUIDSizeInBytes=sizeof(luid);
        call("support_DLSSG",supported(sl::kFeatureDLSS_G,ai));
        call("support_Reflex",supported(sl::kFeatureReflex,ai));
        call("support_PCL",supported(sl::kFeaturePCL,ai));
        call("slSetD3DDevice",set_device(device));
        set_options=feature<PFun_slDLSSGSetOptions>(sl::kFeatureDLSS_G,"slDLSSGSetOptions");
        get_state=feature<PFun_slDLSSGGetState>(sl::kFeatureDLSS_G,"slDLSSGGetState");
        marker=feature<PFun_slPCLSetMarker>(sl::kFeaturePCL,"slPCLSetMarker");
        reflex_options=feature<PFun_slReflexSetOptions>(sl::kFeatureReflex,"slReflexSetOptions");
        options.numBackBuffers=2;
        options.queueParallelismMode=sl::DLSSGQueueParallelismMode::eBlockPresentingClientQueue;
        options.colorBufferFormat=options.hudLessBufferFormat=DXGI_FORMAT_R10G10B10A2_UNORM;
        options.depthBufferFormat=DXGI_FORMAT_R32_FLOAT;options.mvecBufferFormat=DXGI_FORMAT_R16G16_FLOAT;
        dimensions(w,h);off("init");
        sl::ReflexOptions reflex{};reflex.mode=sl::ReflexMode::eOff;
        call("slReflexSetOptions_OFF",reflex_options(reflex));
    }
    void dimensions(unsigned w,unsigned h){
        options.colorWidth=w;options.colorHeight=h;options.mvecDepthWidth=w/2;options.mvecDepthHeight=h/2;
    }
    bool request_off(const char *phase)noexcept{
        if(!set_options)return false;
        options.mode=sl::DLSSGMode::eOff;
        auto r=set_options(sl::ViewportHandle(0),options);
        off_confirmed=r==sl::Result::eOk;
        std::printf("D12_MODE phase=%s generation=%llu frame=%llu requested=OFF result=%u tid=%lu qpc=%llu\n",
            phase,ull(generation),ull(frame),(unsigned)r,(unsigned long)GetCurrentThreadId(),ull(qpc()));
        return off_confirmed;
    }
    void off(const char *phase){thread();need(request_off(phase),"DLSSG mode OFF rejected");}
    template<class T> void upgrade_ref(ComPtr<T> &p,const char *name){
        thread();auto *original=p.Detach();void *proxy=original;
        auto r=upgrade(&proxy);
        p.Attach(static_cast<T*>(proxy?proxy:original));
        call(name,r);need(proxy&&proxy!=original,"Streamline did not upgrade interface");
    }
    // Native swapchain is queried solely for identity/descriptor/index. Never
    // request its latency handle or call its Present / Resize methods.
    ComPtr<IDXGISwapChain3> native_chain(IDXGISwapChain3 *managed){
        thread();ComPtr<IUnknown> base;
        call("slGetNativeInterface",get_native(managed,reinterpret_cast<void**>(base.GetAddressOf())));
        need(base&&base.Get()!=static_cast<IUnknown*>(managed),"missing distinct native interface");
        ComPtr<IDXGISwapChain3> n;check(base.As(&n),"native IDXGISwapChain3");need(n.Get()!=managed,"native chain equals managed");return n;
    }
    static void matrix(sl::float4x4 &out,DirectX::FXMMATRIX m){
        DirectX::XMFLOAT4X4 x;DirectX::XMStoreFloat4x4(&x,m);
        for(unsigned i=0;i<4;++i)out.setRow(i,{x.m[i][0],x.m[i][1],x.m[i][2],x.m[i][3]});
    }
    float previous_x=0;
    Id previous_gen=0,previous_frame=0;
    void begin(Id gen,Id id,unsigned w,unsigned h,uint32_t camera_word,Id camera_hash,ID3D12Resource *depth,ID3D12Resource *mv,ID3D12Resource *hud,ID3D12Resource *backbuffer,unsigned index){
        using namespace DirectX;
        thread();generation=gen;frame=id;need(!active_token&&!tags_maybe_live&&id<UINT32_MAX,"previous token still active");
        if(legacy_off)off("frame");
        else{need(off_confirmed,"no successful OFF request");std::printf("D121_OFF_HELD phase=frame generation=%llu frame=%llu requested=OFF tid=%lu\n",ull(generation),ull(frame),(unsigned long)owner);}
        uint32_t frame_index=static_cast<uint32_t>(id);
        call("slGetNewFrameToken",new_token(active_token,&frame_index));
        need(active_token&&static_cast<uint32_t>(*active_token)==frame_index,"frame token mismatch");
        const bool reset=previous_gen!=gen||previous_frame+1!=id;
        // D11's camera payload is opaque deterministic data, NOT FH2 matrices.
        // Decode one GPU-verified word as a bounded synthetic camera position.
        // This preserves all D11 hashes while making the constants reproducible.
        float x=float(camera_word&1023u)/1024.0f;
        float aspect=float(w)/float(h);
        auto projection=XMMatrixPerspectiveFovLH(1.0f,aspect,0.1f,100.0f);
        auto inv=XMMatrixInverse(nullptr,projection);
        auto previous=reset?XMMatrixIdentity():inv*XMMatrixTranslation(x-previous_x,0,0)*projection;
        sl::Constants c{};
        matrix(c.cameraViewToClip,projection);matrix(c.clipToCameraView,inv);
        matrix(c.clipToLensClip,XMMatrixIdentity());matrix(c.clipToPrevClip,previous);
        matrix(c.prevClipToClip,XMMatrixInverse(nullptr,previous));
        c.cameraPos={x,0,0};c.cameraRight={1,0,0};c.cameraUp={0,1,0};c.cameraFwd={0,0,1};
        c.cameraNear=0.1f;c.cameraFar=100.0f;c.cameraFOV=1.0f;c.cameraAspectRatio=aspect;
        c.jitterOffset={0,0};c.cameraPinholeOffset={0,0};c.mvecScale={1,1};
        c.depthInverted=sl::Boolean::eFalse;c.cameraMotionIncluded=sl::Boolean::eTrue;c.motionVectors3D=sl::Boolean::eFalse;
        c.motionVectorsDilated=sl::Boolean::eFalse;c.motionVectorsJittered=sl::Boolean::eFalse;
        c.reset=reset?sl::Boolean::eTrue:sl::Boolean::eFalse;
        call("slSetConstants",set_constants(c,*active_token,sl::ViewportHandle(0)));
        // These are real COMMON-state committed inputs, already snapshot-complete.
        // Full-backbuffer color is intercepted by the managed Present itself.
        sl::Resource d(sl::ResourceType::eTex2d,depth,D3D12_RESOURCE_STATE_COMMON);
        sl::Resource m(sl::ResourceType::eTex2d,mv,D3D12_RESOURCE_STATE_COMMON);
        sl::Resource u(sl::ResourceType::eTex2d,hud,D3D12_RESOURCE_STATE_COMMON);
        sl::Extent render{0,0,w/2,h/2},full{0,0,w,h};
        const sl::ResourceTag tags[]={{&d,sl::kBufferTypeDepth,sl::eValidUntilPresent,&render},
            {&m,sl::kBufferTypeMotionVectors,sl::eValidUntilPresent,&render},
            {&u,sl::kBufferTypeHUDLessColor,sl::eValidUntilPresent,&full},
            {nullptr,sl::kBufferTypeBackbuffer,sl::eValidUntilPresent,&full}};
        tags_maybe_live=true;
        call("slSetTagForFrame",set_tag(*active_token,sl::ViewportHandle(0),tags,4,nullptr));
        std::printf("D12_TAG generation=%llu frame=%llu token=%u index=%u backbuffer=%p depth=%p mv=%p hudless=%p cameraHash=%016llx cameraWord=%08x reset=%d ui=NOT_PROVIDED state=COMMON semantic=SYNTHETIC qpc=%llu\n",
            ull(gen),ull(id),frame_index,index,backbuffer,depth,mv,hud,ull(camera_hash),camera_word,reset,ull(qpc()));
        call("PCL_PresentStart",marker(sl::PCLMarker::ePresentStart,*active_token));present_started=true;
        previous_x=x;previous_gen=gen;previous_frame=id;
    }
    bool clear_tags()noexcept{
        if(!tags_maybe_live)return true;
        if(!active_token||!set_tag)return false;
        const sl::ResourceTag clear[]={{nullptr,sl::kBufferTypeDepth,sl::eValidUntilPresent},
            {nullptr,sl::kBufferTypeMotionVectors,sl::eValidUntilPresent},
            {nullptr,sl::kBufferTypeHUDLessColor,sl::eValidUntilPresent},
            {nullptr,sl::kBufferTypeBackbuffer,sl::eValidUntilPresent}};
        auto r=set_tag(*active_token,sl::ViewportHandle(0),clear,4,nullptr);
        bool ok=record("slClearTagsForFrame",r);if(ok)tags_maybe_live=false;return ok;
    }
    void end(HRESULT hr,ComPtr<ID3D12Fence> &f,Id &value){
        thread();need(active_token&&present_started,"missing PresentStart");
        auto r=marker(sl::PCLMarker::ePresentEnd,*active_token);present_started=false;
        call("PCL_PresentEnd",r);
        sl::DLSSGState state{};r=get_state(sl::ViewportHandle(0),state,nullptr);
        std::printf("D12_STATE generation=%llu frame=%llu token=%u presentHr=%08lx result=%u status=%u framesSinceQuery=%u minDimension=%u sdkFence=%p sdkValue=%llu qpc=%llu\n",
            ull(generation),ull(frame),(uint32_t)*active_token,(unsigned long)hr,(unsigned)r,(unsigned)state.status,state.numFramesActuallyPresented,
            state.minWidthOrHeight,state.inputsProcessingCompletionFence,ull(state.lastPresentInputsProcessingCompletionFenceValue),ull(qpc()));
        call("slDLSSGGetState",r);
        need(state.numFramesActuallyPresented<=1,"unexpected SDK presented-frame count in OFF mode");
        // Status is evidence, not a mode getter. On small synthetic inputs SDK
        // may report unsupported dimensions. Preserve it without claiming FG.
        need(!state.lastPresentInputsProcessingCompletionFenceValue||state.inputsProcessingCompletionFence,"SDK fence value without object");
        if(state.inputsProcessingCompletionFence&&state.lastPresentInputsProcessingCompletionFenceValue){
            f=static_cast<ID3D12Fence*>(state.inputsProcessingCompletionFence);
            value=state.lastPresentInputsProcessingCompletionFenceValue;
        }
        need(clear_tags(),"SDK tag clear failed");
        active_token=nullptr;
        if(legacy_off)off("after_present");
        else{need(off_confirmed,"no successful OFF request");std::printf("D121_OFF_HELD phase=after_present generation=%llu frame=%llu requested=OFF tid=%lu\n",ull(generation),ull(frame),(unsigned long)owner);}
    }
    void failure_off()noexcept{
        if(initialized){
            request_off("error");
            if(present_started&&active_token&&marker){record("PCL_PresentEnd_error",marker(sl::PCLMarker::ePresentEnd,*active_token));present_started=false;}
            clear_tags();
        }
    }
    void close(){
        thread();need(!active_token&&!tags_maybe_live&&!present_started,"SDK close with active frame");
        off("shutdown");call("slShutdown",shutdown());initialized=false;
        FreeLibrary(module);module=nullptr;
    }
};
