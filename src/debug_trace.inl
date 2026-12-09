/* Bounded diagnostic capture. No Present hook, no new GPU commands, no
   readback of arbitrary process memory, no automatic upload. */
/* RenderDoc application header uses C bool; include before vendored header. */
#include <stdbool.h>
#include "../third_party/renderdoc/renderdoc_app.h"
#include "debug_shader_dump.inl"
#include "postfx_replay.inl"
#include "preview_batch_policy.h"
#include "fh2_lifecycle_policy.h"
#include "visible_sr.inl"
#include "native_output_trace.inl"
static volatile LONG64 azdbg_lineage_deadline_ms;
#include "visible_trace.inl"
#include "hdr_contract.inl"
#include "native_ui_replay.inl"
#include "hdr_replay.inl"
#include "ui_evidence.inl"
#include "preview_capture.inl"
#define AZDBG_GEOM_MAX 64
typedef struct AzdbgGeom {UINT cw,ch,dw,dh,vw,vh; int cf,df;} AzdbgGeom;
static AzdbgGeom azdbg_geom[AZDBG_GEOM_MAX];
static unsigned azdbg_geom_count;
static int azdbg_renderdoc;
static unsigned azdbg_limit=8,azdbg_ms=8000,azdbg_rdc_frames=2;
static unsigned azdbg_auto_resolve,azdbg_auto_warmup=2000;
static wchar_t azdbg_gate_path[MAX_PATH];
static int azdbg_gate_required,azdbg_gate_open;
static uint64_t azdbg_gate_poll_ms;
static wchar_t azdbg_native_log[MAX_PATH];
static FILETIME azdbg_process_start;
static Azfh2LogCursor azdbg_native_cursor;
static Azfh2Lifecycle azdbg_native_lifecycle;
static uint64_t azdbg_native_epoch;
static int azdbg_native_gate,azdbg_native_observe;
static RENDERDOC_API_1_4_1 *azdbg_rdc_api;
static uint32_t azdbg_rdc_seen;
static int azdbg_rdc_pending;
static uint64_t azdbg_rdc_started;

static HANDLE debug_native_log_open(void){
    if(!azdbg_native_log[0])return INVALID_HANDLE_VALUE;
    return CreateFileW(azdbg_native_log,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
}
static uint64_t debug_log_size(const BY_HANDLE_FILE_INFORMATION *file){
    return ((uint64_t)file->nFileSizeHigh<<32)|file->nFileSizeLow;
}
static uint64_t debug_log_id(const BY_HANDLE_FILE_INFORMATION *file){
    return ((uint64_t)file->nFileIndexHigh<<32)|file->nFileIndexLow;
}
static uint64_t debug_filetime(FILETIME time){
    return ((uint64_t)time.dwHighDateTime<<32)|time.dwLowDateTime;
}
static unsigned debug_native_partial_tail(HANDLE file,uint64_t size){
    if(!size)return 0;
    LARGE_INTEGER pos;pos.QuadPart=(LONGLONG)(size-1);
    char last=0;DWORD got=0;
    return !SetFilePointerEx(file,pos,NULL,FILE_BEGIN)||!ReadFile(file,&last,1,&got,NULL)||got!=1||last!='\n';
}
static void debug_native_baseline(HANDLE file,const BY_HANDLE_FILE_INFORMATION *info){
    uint64_t size=debug_log_size(info);
    azfh2_log_baseline(&azdbg_native_cursor,info->dwVolumeSerialNumber,debug_log_id(info),size);
    azfh2_lifecycle_reset(&azdbg_native_lifecycle,size,1,debug_native_partial_tail(file,size));
    ++azdbg_native_epoch;
}
static void debug_native_gate_init(void){
    FILETIME exit_time,kernel_time,user_time;
    if(!GetProcessTimes(GetCurrentProcess(),&azdbg_process_start,&exit_time,&kernel_time,&user_time))return;
    DWORD n=GetModuleFileNameW(NULL,azdbg_native_log,ARRAYSIZE(azdbg_native_log));
    static const wchar_t name[]=L"FH2_ExtraOptions.log";
    if(!n||n>=ARRAYSIZE(azdbg_native_log)){azdbg_native_log[0]=0;return;}
    while(n&&azdbg_native_log[n-1]!=L'\\')--n;
    if(!n||n+ARRAYSIZE(name)>ARRAYSIZE(azdbg_native_log)){azdbg_native_log[0]=0;return;}
    memcpy(azdbg_native_log+n,name,sizeof(name));
    HANDLE file=debug_native_log_open();
    if(file!=INVALID_HANDLE_VALUE){
        BY_HANDLE_FILE_INFORMATION info;
        if(GetFileInformationByHandle(file,&info))debug_native_baseline(file,&info);
        CloseHandle(file);
    }
}
typedef struct AzdbgLifecycleRead {LONGLONG begin,end;uint64_t poll_ms,backlog;} AzdbgLifecycleRead;
static void debug_native_lifecycle_event(void *context,Azfh2LifecycleEvent event,const char *line,uint64_t offset){
    if(!azsl_transition_trace)return;
    const AzdbgLifecycleRead *read=(const AzdbgLifecycleRead *)context;
    const char *phase="unknown";
    switch(event){
    case AZFH2_LIFE_FREE_ROAM_ENTER:phase="free_roam_loading_enter";break;
    case AZFH2_LIFE_RACE_ENTER:phase="race_loading_enter";break;
    case AZFH2_LIFE_FREE_ROAM_COMPLETE:phase="free_roam_loading_complete";break;
    case AZFH2_LIFE_RACE_COMPLETE:phase="race_loading_complete";break;
    case AZFH2_LIFE_UNPAIRED_COMPLETE:phase="loading_complete_unpaired";break;
    case AZFH2_LIFE_GARAGE_REQUEST:phase="garage_exit_request";break;
    case AZFH2_LIFE_GARAGE_ACCEPTED:phase="garage_location_accepted";break;
    case AZFH2_LIFE_DROPPED_LINE:phase="line_dropped";break;
    default:break;
    }
    /* The source log has no event clock. These are read-time observations,
       not the exact engine transition, cutscene or displayed-pixel time. */
    log_msg("PREVIEW NATIVE_LIFECYCLE phase=%s qpc=%lld observedQpc=%lld readBeginQpc=%lld readEndQpc=%lld pollIntervalMs=%llu backlogBytes=%llu epoch=%llu byteOffset=%llu observation=log_poll sourceEventQpc=unknown startupReady=%u sourceLine=%s",
        phase,read->end,read->end,read->begin,read->end,(unsigned long long)read->poll_ms,
        (unsigned long long)read->backlog,(unsigned long long)azdbg_native_epoch,
        (unsigned long long)offset,azdbg_native_lifecycle.ready,line);
}
static int debug_native_gate_ready(uint64_t poll_ms){
    AzdbgLifecycleRead read={0};read.begin=azvis_qpc();read.poll_ms=poll_ms;
    HANDLE file=debug_native_log_open();
    if(file==INVALID_HANDLE_VALUE)return (int)azdbg_native_lifecycle.ready;
    char text[8192];DWORD got=0;
    BY_HANDLE_FILE_INFORMATION current;
    if(GetFileInformationByHandle(file,&current)){
        if(CompareFileTime(&current.ftLastWriteTime,&azdbg_process_start)<0){
            /* Never interpret a log from an earlier process as startup ready. */
            debug_native_baseline(file,&current);
        }else{
            Azfh2LogChange change=azfh2_log_refresh(&azdbg_native_cursor,current.dwVolumeSerialNumber,
                debug_log_id(&current),debug_log_size(&current));
            if(change!=AZFH2_LOG_SAME){
                azfh2_lifecycle_reset(&azdbg_native_lifecycle,0,1,0);++azdbg_native_epoch;
                if(azsl_transition_trace)log_msg("PREVIEW NATIVE_LIFECYCLE_SOURCE change=%u epoch=%llu qpc=%lld observation=log_poll",(unsigned)change,(unsigned long long)azdbg_native_epoch,azvis_qpc());
            }
            const size_t wanted=azfh2_log_read_size(&azdbg_native_cursor,sizeof(text));
            if(wanted){
                LARGE_INTEGER pos;pos.QuadPart=(LONGLONG)azdbg_native_cursor.offset;
                if(!SetFilePointerEx(file,pos,NULL,FILE_BEGIN)||!ReadFile(file,text,(DWORD)wanted,&got,NULL))got=0;
                azdbg_native_cursor.offset+=got;
                read.backlog=azdbg_native_cursor.size-azdbg_native_cursor.offset;
            }
        }
    }
    CloseHandle(file);
    read.end=azvis_qpc();
    if(got)azfh2_lifecycle_feed(&azdbg_native_lifecycle,text,got,debug_native_lifecycle_event,&read);
    return (int)azdbg_native_lifecycle.ready;
}
static void debug_transition_clock(void){
    FILETIME created,exit_time,kernel,user,utc;LARGE_INTEGER frequency;
    if(!GetProcessTimes(GetCurrentProcess(),&created,&exit_time,&kernel,&user)||!QueryPerformanceFrequency(&frequency))return;
    LONGLONG begin=azvis_qpc();GetSystemTimeAsFileTime(&utc);LONGLONG end=azvis_qpc();
    log_msg("PREVIEW TRANSITION_CLOCK pid=%lu processStartFileTime=%llu session=%lu_%llu qpcFrequency=%lld qpc=%lld utcFileTime=%llu qpcBegin=%lld qpcEnd=%lld",
        GetCurrentProcessId(),(unsigned long long)debug_filetime(created),GetCurrentProcessId(),
        (unsigned long long)debug_filetime(created),frequency.QuadPart,end,
        (unsigned long long)debug_filetime(utc),begin,end);
}

static void debug_trace_init(void) {
    if(!dlss_sr_debug_mode())return;
    azsl_transition_trace=azsl_d61_env(L"FH2_TRANSITION_TRACE");
    if(azsl_transition_trace)debug_transition_clock();
    debug_shader_dump_init();
    preview_init();
    UINT n=dlss_debug_ini_uint(L"Resolves",8);
    if(n>=1 && n<=64)azdbg_limit=n;
    n=dlss_debug_ini_uint(L"TimeoutMs",8000);
    if(n>=1000 && n<=30000)azdbg_ms=n;
    n=dlss_debug_ini_uint(L"RenderDocFrames",2);
    if(n>=1 && n<=4)azdbg_rdc_frames=n;
    char b[8];DWORD len=GetEnvironmentVariableA("AZIMUTH_DEBUG_RENDERDOC",b,sizeof(b));
    azdbg_renderdoc=len?len==1&&b[0]=='1':dlss_debug_ini_uint(L"RenderDoc",0)==1;
    if(azt_env_uint("AZIMUTH_DEBUG_AUTO_RESOLVE",&n) && n<=1000000)azdbg_auto_resolve=n;
    if(azt_env_uint("AZIMUTH_DEBUG_AUTO_WARMUP_MS",&n)&&n>=500&&n<=15000)azdbg_auto_warmup=n;
    if(azpv_auto_test){
        DWORD gate=GetEnvironmentVariableW(L"AZIMUTH_DEBUG_AUTO_READY_FILE",azdbg_gate_path,MAX_PATH);
        azdbg_native_gate=azvis_owned_session&&azsl_d61_env(L"FH2_OWNED_NATIVE_READY")&&!gate;
        azdbg_native_observe=azvis_owned_session&&(azdbg_native_gate||azsl_transition_trace);
        azdbg_gate_required=gate!=0||azdbg_native_gate;azdbg_gate_open=!azdbg_gate_required;
        if(azdbg_native_observe)debug_native_gate_init();
        if(gate>=MAX_PATH){azdbg_gate_path[0]=0;log_msg("PREVIEW AUTO_GATE_INVALID reason=path_too_long");}
        log_msg("PREVIEW AUTO_CONFIG minimumResolve=%u warmupMs=%u gateRequired=%d keys=disabled profile=%ux%u",azdbg_auto_resolve,azdbg_auto_warmup,azdbg_gate_required,azrp_profile.ow,azrp_profile.oh);
    }
    log_msg("DEBUG CONFIG resolves=%u timeoutMs=%u renderdoc=%d gpuFrames=%u autoResolve=%u",
        azdbg_limit,azdbg_ms,azdbg_renderdoc,azdbg_rdc_frames,azdbg_auto_resolve);
}

static void debug_rdc_request(uint64_t now,int enabled,const char *reason,uint64_t resolve) {
    if(!enabled)return;
    /* Only attach to an already-instrumented process. Never load or inject
       a GPU capture runtime ourselves, and never override the active window. */
    HMODULE m=GetModuleHandleW(L"renderdoc.dll");
    if(!m){log_msg("DEBUG RENDERDOC unavailable: launch through RenderDoc or use PIX separately");return;}
    pRENDERDOC_GetAPI get_api=(pRENDERDOC_GetAPI)(void *)GetProcAddress(m,"RENDERDOC_GetAPI");
    void *api=NULL;
    if(!get_api || !get_api(eRENDERDOC_API_Version_1_4_1,&api) || !api){
        log_msg("DEBUG RENDERDOC unavailable: application API not supported");return;
    }
    azdbg_rdc_api=(RENDERDOC_API_1_4_1 *)api;
    if(azdbg_rdc_api->IsFrameCapturing() || azdbg_rdc_pending){
        log_msg("DEBUG RENDERDOC busy: metadata capture only");return;
    }
    azdbg_rdc_seen=azdbg_rdc_api->GetNumCaptures();
    azdbg_rdc_started=now;azdbg_rdc_pending=1;
    azdbg_rdc_api->TriggerMultiFrameCapture(azdbg_rdc_frames);
    log_msg("DEBUG RENDERDOC requested=%u source=%s resolve=%llu qpc=%lld actualPresentFrames unverified",
        azdbg_rdc_frames,reason,(unsigned long long)resolve,azvis_qpc());
}
static void debug_rdc_trigger(uint64_t now){debug_rdc_request(now,azdbg_renderdoc,"manual_or_auto",0);}
/* PIX's documented PIXGpuCaptureNextFrames wrapper resolves CaptureNextFrame
   in the already-loaded capturer. Never load/inject it here. An explicit
   existing output directory is required and only one frame is requested. */
static void debug_motion_gap_capture(uint64_t now,uint64_t resolve){
    if(GetModuleHandleW(L"renderdoc.dll")){
        debug_rdc_request(now,1,"motion_gap",resolve);return;
    }
    HMODULE pix=GetModuleHandleW(L"WinPixGpuCapturer.dll");
    if(!pix){log_msg("SR MV_CAPTURE_SKIPPED resolve=%llu reason=no_loaded_capture_api",(unsigned long long)resolve);return;}
    typedef HRESULT (WINAPI *PixNext)(PCWSTR,UINT32);
    PixNext next=(PixNext)(void *)GetProcAddress(pix,"CaptureNextFrame");
    wchar_t dir[MAX_PATH],absolute[MAX_PATH],path[MAX_PATH];
    DWORD n=GetEnvironmentVariableW(L"FH2_MOTION_PIX_CAPTURE_DIR",dir,MAX_PATH);
    if(!next||!n||n>=MAX_PATH){
        log_msg("SR MV_CAPTURE_SKIPPED resolve=%llu reason=pix_api_or_directory",(unsigned long long)resolve);return;
    }
    n=GetFullPathNameW(dir,MAX_PATH,absolute,NULL);
    DWORD attrs=n&&n<MAX_PATH?GetFileAttributesW(absolute):INVALID_FILE_ATTRIBUTES;
    if(!n||n>=MAX_PATH||attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY)||n>MAX_PATH-80){
        log_msg("SR MV_CAPTURE_SKIPPED resolve=%llu reason=pix_directory_invalid",(unsigned long long)resolve);return;
    }
    int written=swprintf(path,MAX_PATH,L"%ls\\fh2-mv-%lu-%llu-%llu.wpix",absolute,GetCurrentProcessId(),
        (unsigned long long)resolve,(unsigned long long)now);
    if(written<0||written>=MAX_PATH||GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES){
        log_msg("SR MV_CAPTURE_SKIPPED resolve=%llu reason=pix_path_conflict",(unsigned long long)resolve);return;
    }
    HRESULT hr=next(path,1);
    log_msg("SR MV_PIX_REQUEST resolve=%llu hr=%08lx qpc=%lld frames=1 fileVerified=0 displayVerified=0",
        (unsigned long long)resolve,(unsigned long)hr,azvis_qpc());
}
static int debug_trace_begin_locked(uint64_t now) {
    if(!azdebug_begin(&azdbg,azdbg_limit,now,azdbg_ms))return 0;
    InterlockedExchange(&azdbg_active_flag,1);
    if(azdbg.id==1)InterlockedExchange64(&azdbg_lineage_deadline_ms,(LONGLONG)(now+azvis_ms+1000u));
    if(azvis_enabled&&azdbg.id==1){InterlockedExchange(&azvis_trace_active,1);log_msg("VISIBLE TRIAL_BEGIN firstResolveAfter=%llu qpc=%lld retainedSwapchainRefs=0",azt_frame,azvis_qpc());}
    azt_budget=4000;azt_resolve_logs=64;azt_copy_logs=0;
    azdbg_geometry=64;azdbg_velocity=64;azdbg_aux=2048;azdbg_aux_warned=0;
    azdbg_geom_count=0;azfg_general_rows=azfg_priority_rows=0;azfg_limit_logged=azfg_priority_limit_logged=0;
    log_msg("DEBUG BEGIN id=%u firstResolveAfter=%llu limit=%u timeoutMs=%u",azdbg.id,azt_frame,azdbg_limit,azdbg_ms);
    log_msg("DEBUG DESCRIPTOR_STATS id=%u used=%u capacity=%u incomplete=%d",azdbg.id,azt_desc_used,(unsigned)AZT_DESCS,azt_incomplete);
    return 1;
}
/* Optional file signal for an external test runner that knows when
   it has navigated the game menu. No synthetic hotkey, no file writes,
   no process lifetime changes from the DLL. Poll outside trace locks. */
static void debug_auto_gate_poll(uint64_t now){
    if(!azpv_auto_test||now-azdbg_gate_poll_ms<250)return;
    if(azdbg_gate_open&&!(azdbg_native_observe&&azsl_transition_trace))return;
    if(!azdbg_gate_required&&!azdbg_native_observe)return;
    uint64_t poll_ms=azdbg_gate_poll_ms?now-azdbg_gate_poll_ms:0;
    azdbg_gate_poll_ms=now;
    if(azdbg_native_observe){
        int ready=debug_native_gate_ready(poll_ms);
        if(azdbg_native_gate&&!azdbg_gate_open&&ready){
            azdbg_gate_open=1;log_msg("PREVIEW NATIVE_GAMEPLAY_GATE_OPEN qpc=%lld",azvis_qpc());
        }
    }
    if(azdbg_gate_open||azdbg_native_gate||!azdbg_gate_required)return;
    if(!azdbg_gate_path[0])return;
    DWORD attr=GetFileAttributesW(azdbg_gate_path);
    if(attr!=INVALID_FILE_ATTRIBUTES&&!(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){
        azdbg_gate_open=1;log_msg("PREVIEW AUTO_GATE_OPEN qpc=%lld",azvis_qpc());
    }
}
static void debug_trace_poll(void) {
    if(!dlss_sr_debug_mode())return;
    const uint64_t now=(uint64_t)GetTickCount64();
    int started=0,notify_gameplay=0;
    debug_auto_gate_poll(now);
    AcquireSRWLockExclusive(&azt_lock);
    if(azdebug_expired(&azdbg,now))azdbg_finish_locked("timeout");
    if(dlss_sr_play_mode()){
        /* Require native chain readiness, never the diagnostics-only fallback. */
        if(azvis_enabled&&dlss_sr_play_available()&&azdebug_auto_scene_due(&azdbg,&azpv_auto_scene,&azpv_ready,azt_frame,now,0,azdbg_auto_warmup,1)){
            azdbg.id=1;azdbg.started_ms=now;azdbg.active=0;
            InterlockedExchange(&azdbg_active_flag,0);
            InterlockedExchange64(&azdbg_lineage_deadline_ms,(LONGLONG)(now+azvis_ms+1000u));
            InterlockedExchange(&azvis_trace_active,1);
            log_msg("SR PLAY_BEGIN resolve=%llu nativeChain=1 duration=unbounded capture=0",azt_frame);
        }
    }else if(azpv_auto_test){
        int trigger=azdebug_auto_trigger(&azdbg,&azpv_auto_scene,&azpv_auto_sr,&azpv_ready,azt_frame,now,azdbg_auto_resolve,azdbg_auto_warmup,azdbg_gate_required,azdbg_gate_open);
        if(trigger&&azvis_owned_session){
            azdbg.id=1;azdbg.started_ms=now;
            InterlockedExchange64(&azdbg_lineage_deadline_ms,(LONGLONG)(now+azvis_ms+1000u));
            notify_gameplay=azdbg_native_gate;
            InterlockedExchange(&azvis_trace_active,1);
            log_msg("VISIBLE OWNED_SESSION_BEGIN firstResolveAfter=%llu trigger=%s qpc=%lld",
                azt_frame,trigger==1?"scene_chain":"fresh_sr_fallback",azvis_qpc());
        }else if(trigger){
            started=debug_trace_begin_locked(now);
            if(started){
                log_msg("DEBUG AUTO_BEGIN id=%u requestedResolve=%u",azdbg.id,azdbg_auto_resolve);
                log_msg("PREVIEW AUTO_READY resolve=%llu chains=%u freshResolves=%u stableMs=%llu gateOpen=%d trigger=%s qpc=%lld",azt_frame,azpv_auto_scene.count,azpv_auto_sr.count,(unsigned long long)(now-(trigger==1?azpv_auto_scene.first_ms:azpv_auto_sr.first_ms)),azdbg_gate_open,trigger==1?"scene_chain":"fresh_sr_fallback",azvis_qpc());
            }
        }
    }else if(azdebug_auto_due(&azdbg,azdbg_auto_resolve,azt_frame)&&(!dlss_sr_preview_mode()||azdebug_preview_ready(&azpv_ready,azt_frame,now))){
        started=debug_trace_begin_locked(now);
        if(started)log_msg("DEBUG AUTO_BEGIN id=%u requestedResolve=%u",azdbg.id,azdbg_auto_resolve);
    }
    ReleaseSRWLockExclusive(&azt_lock);
    if(notify_gameplay)azsl_note_gameplay_ready();
    /* RenderDoc API is only called on the existing hotkey thread. */
    if(started)debug_rdc_trigger(now);
    uint64_t gap=mt_take_gap_capture();
    if(gap){
        if(!azvis_owned_session||azsl_fg_requested_for_blur()!=0)
            log_msg("SR MV_CAPTURE_SKIPPED resolve=%llu reason=fg_or_mode",(unsigned long long)gap);
        else debug_motion_gap_capture(now,gap);
    }
    preview_poll();
    if(azdbg_rdc_pending && azdbg_rdc_api){
        uint32_t count=azdbg_rdc_api->GetNumCaptures();
        if(count>azdbg_rdc_seen && !azdbg_rdc_api->IsFrameCapturing()){
            log_msg("DEBUG RENDERDOC completed newCaptures=%u (save captures from RenderDoc UI; not included in metadata ZIP)",count-azdbg_rdc_seen);
            azdbg_rdc_pending=0;
        }else if(now-azdbg_rdc_started>=30000){
            log_msg("DEBUG RENDERDOC no completed capture observed within 30s");azdbg_rdc_pending=0;
        }
    }
}
static void debug_trace_toggle(void) {
    if(!dlss_sr_debug_mode())return;
    const uint64_t now=(uint64_t)GetTickCount64();
    int started=0;
    AcquireSRWLockExclusive(&azt_lock);
    if(dlss_sr_preview_mode()){
        if(azdbg.id)log_msg("PREVIEW F8_IGNORED reason=one_shot_already_started id=%u active=%d resolve=%llu qpc=%lld",azdbg.id,azdbg.active,azt_frame,azvis_qpc());
        else if(!azdebug_preview_ready(&azpv_ready,azt_frame,now))
            log_msg("PREVIEW F8_IGNORED reason=scene_not_ready streak=%u lastSuccessfulResolve=%llu currentResolve=%llu qpc=%lld",azpv_ready.streak,(unsigned long long)azpv_ready.last_resolve,azt_frame,azvis_qpc());
        else started=debug_trace_begin_locked(now);
    }else if(azdbg.active)azdbg_finish_locked("manual");
    else started=debug_trace_begin_locked(now);
    ReleaseSRWLockExclusive(&azt_lock);
    if(started)debug_rdc_trigger(now);
}
static void debug_trace_draw(ID3D12GraphicsCommandList *cl,ListState *s,UINT count,int role) {
    if(!dlss_sr_debug_mode() || !s || !count || !InterlockedCompareExchange(&azdbg_active_flag,0,0))return;
    AcquireSRWLockExclusive(&azt_lock);
    if(!azdbg.active)goto done;
    /* A small, deduplicated set of actual depth-using draw dimensions.
       This is deliberately distinct from the HDR resolve viewport. */
    ViewEntry cb,db;
    const ViewEntry *c=(s->num_rtv&&view_find(s->rtv[0].ptr,&cb))?&cb:NULL;
    const ViewEntry *d=(s->has_dsv&&view_find(s->dsv.ptr,&db))?&db:NULL;
    if(role!=ROLE_NONE){
        AztPso pso_meta;AztPso *p=azt_pso_get(s->pso,&pso_meta);
        if(azdbg_aux_locked()){
            log_msg("DEBUG ROLE id=%u resolve=%llu role=%d list=%p pso=%p root=%p color=%p depth=%p",
                azdbg.id,azt_frame,role,(void *)cl,(void *)s->pso,(void *)s->trace_graphics_rs,
                (void *)(c?c->resource:NULL),(void *)(d?d->resource:NULL));
            if(p)log_msg("DEBUG ROLE_HASH id=%u role=%d ps=%08lx-%08lx-%08lx-%08lx vs=%08lx-%08lx-%08lx-%08lx",
                azdbg.id,role,(unsigned long)p->hash[0],(unsigned long)p->hash[1],(unsigned long)p->hash[2],(unsigned long)p->hash[3],
                (unsigned long)p->vs_hash[0],(unsigned long)p->vs_hash[1],(unsigned long)p->vs_hash[2],(unsigned long)p->vs_hash[3]);
            AztRoot *r=azt_bound_root(s,0);
            /* Partial layouts are useful for diagnostics, never for enabling rendering. */
            if(r && p && azt_pso_root_matches(p,s)){
                int complete=r->complete&&!azt_incomplete;
                unsigned emitted=0;
                for(UINT i=0;i<r->count && emitted<24;++i){
                    AztRange *x=&r->ranges[i];
                    for(UINT k=0;k<x->count && emitted<24;++k){
                        AztDesc *a=azt_bound_srv(s,x,k);
                        if(!a || !a->res || a->desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D)continue;
                        ++emitted;
                        log_msg("DEBUG ROLE_SRV id=%u role=%d t%u space%u resource=%p size=%ux%u fmt=%d boundOnly=1 layout=%d",
                            azdbg.id,role,x->reg+k,x->space,(void *)a->res,(UINT)a->desc.Width,a->desc.Height,(int)a->format,complete);
                    }
                }
            }
        }
    }
    if(d && s->num_vp==1 && s->vp[0].Width>0 && s->vp[0].Height>0 &&
       s->vp[0].Width<=16384 && s->vp[0].Height<=16384 && azdbg_geom_count<AZDBG_GEOM_MAX){
        AzdbgGeom x={c?c->width:0,c?c->height:0,d->width,d->height,(UINT)s->vp[0].Width,(UINT)s->vp[0].Height,c?(int)c->format:0,(int)d->format};
        int seen=0;
        for(unsigned i=0;i<azdbg_geom_count;++i){
            AzdbgGeom *v=&azdbg_geom[i];
            if(v->cw==x.cw&&v->ch==x.ch&&v->dw==x.dw&&v->dh==x.dh&&v->vw==x.vw&&v->vh==x.vh&&v->cf==x.cf&&v->df==x.df){seen=1;break;}
        }
        if(!seen){
            azdbg_geom[azdbg_geom_count++]=x;
            log_msg("DEBUG GEOMETRY_DRAW id=%u list=%p color=%ux%u depth=%ux%u viewport=%ux%u formats=%d/%d count=%u",
                azdbg.id,(void *)cl,x.cw,x.ch,x.dw,x.dh,x.vw,x.vh,x.cf,x.df,count);
        }
    }
done:
    ReleaseSRWLockExclusive(&azt_lock);
}
static void debug_trace_copy(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst,ID3D12Resource *src,const char *kind) {
    if(!dlss_sr_debug_mode()||!dst||!src||!InterlockedCompareExchange(&azdbg_active_flag,0,0))return;
    AcquireSRWLockExclusive(&azt_lock);
    if(azdbg.active){
        D3D12_RESOURCE_DESC a,b;
        dst->lpVtbl->GetDesc(dst,&a);src->lpVtbl->GetDesc(src,&b);
        if(a.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && b.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && azdbg_aux_locked())
            log_msg("DEBUG COPY id=%u resolve=%llu list=%p kind=%s src=%p size=%ux%u fmt=%d dst=%p size=%ux%u fmt=%d",
                azdbg.id,azt_frame,(void *)cl,kind,(void *)src,(UINT)b.Width,b.Height,(int)b.Format,(void *)dst,(UINT)a.Width,a.Height,(int)a.Format);
    }
    ReleaseSRWLockExclusive(&azt_lock);
}
static void debug_trace_dispatch(ID3D12GraphicsCommandList *cl,UINT x,UINT y,UINT z) {
    if(!dlss_sr_debug_mode()||!InterlockedCompareExchange(&azdbg_active_flag,0,0))return;
    ListState *s=state_for(cl);
    AcquireSRWLockExclusive(&azt_lock);
    if(azdbg_aux_locked()){
        AztPso pso_meta;AztPso *p=s&&s->list==cl&&s->direct_recording?azt_pso_get(s->pso,&pso_meta):NULL;
        log_msg("DEBUG DISPATCH id=%u resolve=%llu list=%p pso=%p root=%p groups=%u,%u,%u cs=%08lx-%08lx-%08lx-%08lx",
            azdbg.id,azt_frame,(void *)cl,(void *)(s?s->pso:NULL),(void *)(s?s->compute_rs:NULL),x,y,z,
            (unsigned long)(p&&p->compute?p->hash[0]:0),(unsigned long)(p&&p->compute?p->hash[1]:0),
            (unsigned long)(p&&p->compute?p->hash[2]:0),(unsigned long)(p&&p->compute?p->hash[3]:0));
    }
    ReleaseSRWLockExclusive(&azt_lock);
}
/* Observe actual queue submissions without adding Present hooks. Only patch
   vtables whose target is the original function already recorded, never
   replace a differing wrapper. Never insert/signal a new GPU fence. */
static void (STDMETHODCALLTYPE *dbg_real_execute)(ID3D12CommandQueue *,UINT,ID3D12CommandList *const *);
static HRESULT (STDMETHODCALLTYPE *dbg_real_signal)(ID3D12CommandQueue *,ID3D12Fence *,UINT64);
static HRESULT (STDMETHODCALLTYPE *dbg_real_wait)(ID3D12CommandQueue *,ID3D12Fence *,UINT64);
static void STDMETHODCALLTYPE dbg_execute(ID3D12CommandQueue *q,UINT n,ID3D12CommandList *const *lists) {
    AzftEntry *outer=azft_begin(AZFT_EXEC_HOOK,q,lists&&n?lists[0]:NULL,NULL,n,0,0,0);
    if(azsl_register_queue&&azsl_managed_chain){
        AzftEntry *sdk=azft_begin(AZFT_SDK_REGISTER_QUEUE,q,NULL,NULL,0,0,0,0);
        azsl_register_queue(q);azft_end(sdk,S_OK);
    }
    if(InterlockedCompareExchange(&azdbg_active_flag,0,0)){
        AcquireSRWLockExclusive(&azt_lock);
        if(azdbg_aux_locked()){
            log_msg("DEBUG SUBMIT id=%u resolve=%llu queue=%p count=%u",azdbg.id,azt_frame,(void *)q,n);
            for(UINT i=0;lists&&i<n&&i<32;++i)log_msg("DEBUG SUBMIT_LIST id=%u queue=%p index=%u list=%p",azdbg.id,(void *)q,i,(void *)lists[i]);
            if(n>32)log_msg("DEBUG TRUNCATED id=%u section=submit_list",azdbg.id);
        }
        ReleaseSRWLockExclusive(&azt_lock);
    }
    visible_work_submit(q,n,lists);
    preview_execute(q,n,lists,dbg_real_execute);
    visible_trace_submit(q,n,lists);
    azft_end(outer,S_OK);
}
static HRESULT STDMETHODCALLTYPE dbg_signal(ID3D12CommandQueue *q,ID3D12Fence *f,UINT64 value) {
    AzftEntry *call=azft_begin(AZFT_QUEUE_SIGNAL,q,NULL,f,value,0,0,0);
    HRESULT hr=dbg_real_signal(q,f,value);azft_end(call,hr);
    if(InterlockedCompareExchange(&azdbg_active_flag,0,0)){
        AcquireSRWLockExclusive(&azt_lock);
        if(azdbg_aux_locked())log_msg("DEBUG SIGNAL id=%u queue=%p fence=%p value=%llu hr=%08lx",azdbg.id,(void *)q,(void *)f,(unsigned long long)value,(unsigned long)hr);
        ReleaseSRWLockExclusive(&azt_lock);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE dbg_wait(ID3D12CommandQueue *q,ID3D12Fence *f,UINT64 value) {
    AzftEntry *call=azft_begin(AZFT_QUEUE_WAIT,q,NULL,f,value,0,0,0);
    HRESULT hr=dbg_real_wait(q,f,value);azft_end(call,hr);
    if(InterlockedCompareExchange(&azdbg_active_flag,0,0)){
        AcquireSRWLockExclusive(&azt_lock);
        if(azdbg_aux_locked())log_msg("DEBUG WAIT id=%u queue=%p fence=%p value=%llu hr=%08lx",azdbg.id,(void *)q,(void *)f,(unsigned long long)value,(unsigned long)hr);
        ReleaseSRWLockExclusive(&azt_lock);
    }
    return hr;
}
static void debug_trace_queue_hook(ID3D12CommandQueue *q,const D3D12_COMMAND_QUEUE_DESC *desc) {
    if((!dlss_sr_debug_mode()&&!azft_enabled()) || !q || !desc)return;
    char b[8]; DWORD n=GetEnvironmentVariableA("AZIMUTH_DEBUG_QUEUE_TRACE",b,sizeof(b));
    int trace=azft_enabled()||(n?(n==1&&b[0]=='1'):dlss_debug_ini_uint(L"QueueTrace",0)==1);
    int preview=dlss_sr_preview_mode()&&azpv_enabled&&desc->Type==D3D12_COMMAND_LIST_TYPE_DIRECT;
    if(GetModuleHandleW(L"renderdoc.dll") || (!trace&&!preview))return;
    /* Optional: off by default to avoid conflicts with capture/overlay wrappers. */
    AcquireSRWLockExclusive(&azt_lock);
#define DBG_QUEUE_HOOK(method,hook,orig) do { \
    void **slot=VT_SLOT(q,ID3D12CommandQueueVtbl,method); \
    if(!(orig) || *slot==(void *)(orig) || *slot==(void *)(hook))patch_slot(slot,(void *)(hook),(void **)&(orig)); \
    else log_msg("DEBUG QUEUE wrapper differs; skipped " #method); \
} while(0)
    DBG_QUEUE_HOOK(ExecuteCommandLists,dbg_execute,dbg_real_execute);
    if(trace){DBG_QUEUE_HOOK(Signal,dbg_signal,dbg_real_signal);DBG_QUEUE_HOOK(Wait,dbg_wait,dbg_real_wait);}
    if(preview && *VT_SLOT(q,ID3D12CommandQueueVtbl,ExecuteCommandLists)==(void *)dbg_execute)
        InterlockedExchange(&azpv_queue_ready,1);
#undef DBG_QUEUE_HOOK
    ReleaseSRWLockExclusive(&azt_lock);
}
static HRESULT (STDMETHODCALLTYPE *dbg_real_create_compute)(ID3D12Device *,const D3D12_COMPUTE_PIPELINE_STATE_DESC *,REFIID,void **);
static HRESULT STDMETHODCALLTYPE dbg_create_compute(ID3D12Device *dev,const D3D12_COMPUTE_PIPELINE_STATE_DESC *d,REFIID riid,void **out) {
    HRESULT hr=dbg_real_create_compute(dev,d,riid,out);
    if(SUCCEEDED(hr)&&out&&*out)dbg_note_compute(d,*out,1);
    return hr;
}
/* origin 1 CreateComputePipelineState, 2 ID3D12PipelineLibrary::LoadComputePipeline */
static volatile LONG dbg_compute_count[3];
static void dbg_note_compute(const D3D12_COMPUTE_PIPELINE_STATE_DESC *d,void *obj,unsigned origin){
    if(d&&obj&&origin<3){
        ID3D12PipelineState *pso=NULL;
        LONG n=InterlockedIncrement(&dbg_compute_count[origin]);
        if(n==1||n%1000==0)log_msg("SR COMPUTE_PSO_TRACKED origin=%u count=%ld",origin,(long)n);
        if(SUCCEEDED(IUnknown_QueryInterface((IUnknown *)obj,&IID_ID3D12PipelineState,(void **)&pso))){
            AztPso v;memset(&v,0,sizeof(v));v.pso=pso;v.rs=d->pRootSignature;v.compute=1;
            if(d->CS.pShaderBytecode&&d->CS.BytecodeLength>=20&&!memcmp(d->CS.pShaderBytecode,"DXBC",4))memcpy(v.hash,(const BYTE *)d->CS.pShaderBytecode+4,16);
            AcquireSRWLockExclusive(&azt_lock);azt_pso_store(&v);ReleaseSRWLockExclusive(&azt_lock);
            ID3D12PipelineState_Release(pso);
        }
    }
}
static void debug_trace_device_hook(ID3D12Device *dev) {
    if(dlss_sr_debug_mode())patch_slot(VT_SLOT(dev,ID3D12DeviceVtbl,CreateComputePipelineState),(void *)dbg_create_compute,(void **)&dbg_real_create_compute);
}
