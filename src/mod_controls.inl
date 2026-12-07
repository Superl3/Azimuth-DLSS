/* Unified foreground-only controls. The existing runtime mailbox and
   render-thread SR epoch remain the sole owners of transitions. */
#include "mod_control_policy.h"
enum { HK_SR,HK_DEBUG,HK_FG,HK_MULT,HK_BLUR,HK_STATUS,HK_COUNT };
static AzHotkey azhk_keys[HK_COUNT];
static AzHotkeyEdge azhk_edges[HK_COUNT];
static volatile LONG hotkey_thread_started;
static int azhk_foreground(void){
    HWND fg=GetForegroundWindow();DWORD pid=0;
    if(fg)GetWindowThreadProcessId(fg,&pid);
    return pid==GetCurrentProcessId();
}
static unsigned azhk_modifiers(void){
    unsigned m=0;
    if(GetAsyncKeyState(VK_CONTROL)&0x8000)m|=AZHK_CTRL;
    if(GetAsyncKeyState(VK_MENU)&0x8000)m|=AZHK_ALT;
    if(GetAsyncKeyState(VK_SHIFT)&0x8000)m|=AZHK_SHIFT;
    if((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN))&0x8000)m|=AZHK_WIN;
    return m;
}
static void azhk_read_config(void){
    static const wchar_t *const names[]={L"ToggleDLAA",L"DebugCapture",L"ToggleFG",L"CycleMultiplier",L"ToggleBlur",L"FGStatus"};
    static const wchar_t *const legacy[]={L"KeySR",NULL,L"KeyFG",L"KeyMultiplier",L"KeyBlur",NULL};
    static const UINT defaults[]={VK_F11,VK_F8,VK_F10,0,0,0};
    wchar_t path[MAX_PATH];DWORD n=GetModuleFileNameW(NULL,path,ARRAYSIZE(path));
    int have_path=n&&n<ARRAYSIZE(path);
    if(have_path){while(n&&path[n-1]!=L'\\')--n;have_path=n&&n+ARRAYSIZE(L"azimuth_owned_play.ini")<=ARRAYSIZE(path);}
    for(unsigned i=0;i<HK_COUNT;++i){
        UINT key=defaults[i];
        if(have_path&&legacy[i]){lstrcpyW(path+n,L"azimuth_owned_play.ini");key=GetPrivateProfileIntW(L"Hotkeys",legacy[i],(INT)key,path);}
        if(key&&(key<VK_F1||key>VK_F24))key=0;
        azhk_keys[i]=(AzHotkey){key,0};
        if(have_path){
            wchar_t value[64];char ascii[64];
            lstrcpyW(path+n,L"azimuth_controls.ini");
            DWORD len=GetPrivateProfileStringW(L"Hotkeys",names[i],L"@missing@",value,ARRAYSIZE(value),path);
            if(lstrcmpW(value,L"@missing@")){
                int valid=len>0&&len<ARRAYSIZE(value)-1;
                for(DWORD k=0;valid&&k<len;++k){if(value[k]>127)valid=0;else ascii[k]=(char)value[k];}
                if(valid){ascii[len]=0;valid=azhk_parse(ascii,&azhk_keys[i]);}
                if(!valid){azhk_keys[i]=(AzHotkey){0,0};log_msg("MOD HOTKEY_INVALID action=%u disabled=1",i);}
            }
        }
        if(i!=HK_DEBUG&&azhk_keys[i].key==VK_F8)azhk_keys[i]=(AzHotkey){0,0};
    }
    unsigned duplicates=0;
    for(unsigned i=0;i<HK_COUNT;++i)for(unsigned j=i+1;j<HK_COUNT;++j)
        if(azhk_same(azhk_keys[i],azhk_keys[j]))duplicates|=(1u<<i)|(1u<<j);
    for(unsigned i=0;i<HK_COUNT;++i){
        if(duplicates&(1u<<i)){azhk_keys[i]=(AzHotkey){0,0};log_msg("MOD HOTKEY_CONFLICT action=%u disabled=1",i);}
        log_msg("MOD HOTKEY action=%u vk=%u modifiers=%u enabled=%d",i,azhk_keys[i].key,azhk_keys[i].modifiers,azhk_keys[i].key!=0);
    }
}
static void azhk_poll(void){
    /* Opt-in diagnostic hotkey. No gameplay actions; skip conflicts with
       the configured controls. F6 is sampled using the same foreground rule. */
    static AzHotkeyEdge phase_edge[3];
    if(azui_requested){
        int fg=azhk_foreground(),down=(GetAsyncKeyState(VK_F6)&0x8000)!=0;
        unsigned mods=azhk_modifiers();
        for(unsigned i=0;i<3;++i){
            AzHotkey k={VK_F6,i==1?AZHK_SHIFT:i==2?AZHK_CTRL:0};
            int clash=0;for(unsigned j=0;j<HK_COUNT;++j)clash|=azhk_same(k,azhk_keys[j]);
            if(azhk_edge(&phase_edge[i],k,fg,down,mods)&&!clash)azui_mark(i+1);
        }
        azui_poll();
    }
    const int foreground=azhk_foreground();const unsigned mods=azhk_modifiers();
    int fired[HK_COUNT];
    for(unsigned i=0;i<HK_COUNT;++i)
        fired[i]=azhk_edge(&azhk_edges[i],azhk_keys[i],foreground,
            azhk_keys[i].key&&(GetAsyncKeyState((int)azhk_keys[i].key)&0x8000),mods);
    if(!foreground)return;
    if(!azpv_auto_test){
        if(fired[HK_SR]&&!dlss_sr_trace_only()&&!dlss_sr_preview_mode())dlss_toggle();
        if(fired[HK_DEBUG]&&dlss_sr_debug_mode())debug_trace_toggle();
    }
    if(!dlss_owned_runtime_supported()||!azvis_owned_session)return;
    const int native=azp_native_sr();
    const int managed=!native&&azsl_managed_chain&&azsl_request_runtime;
    if(!native&&!managed)return;
    const int ready=InterlockedCompareExchange(&azvis_trace_active,0,0)!=0;
    const unsigned ids[]={HK_SR,HK_FG,HK_MULT,HK_BLUR,HK_STATUS};
    for(unsigned j=0;j<ARRAYSIZE(ids);++j){
        unsigned i=ids[j];if(!fired[i])continue;
        if(azp_sr_only&&(!azp_fg800||InterlockedCompareExchange(&azp_fg800_blocked,0,0))&&(i==HK_FG||i==HK_MULT)){
            log_msg("HOTKEY IGNORED action=%u reason=unvalidated_resolution_sr_only restartRequired=1",j+1);
            continue;
        }
        if(native&&(i==HK_FG||i==HK_MULT)){
            log_msg("HOTKEY IGNORED action=%u reason=native_sr_requires_ManagedFG restartRequired=1",j+1);
            continue;
        }
        if(!ready){log_msg("HOTKEY IGNORED action=%u reason=initial_scene_not_ready",j+1);continue;}
        if(i==HK_BLUR){
            int mode=azrp_request_blur_toggle();
            log_msg("SR BLUR_HOTKEY action=%s key=%u qpc=%lld",mode==1?"configured":mode==2?"native":"ignored_no_configured_variant",azhk_keys[i].key,azvis_qpc());
        }else if(i==HK_STATUS){
            if(managed&&azsl_request_status)azsl_request_status();
            else log_msg("SR STATUS mode=NativeSR srEpochActive=%d srEpoch=%lu outputReady=%d directResolve=%llu fgAvailable=0",dlss_owned_sr_active(),dlss_owned_sr_epoch(),azn_output_ready(),(unsigned long long)InterlockedCompareExchange64(&azn_last_direct_resolve,0,0));
        }else{
            if(i==HK_SR)dlss_owned_request_sr();
            if(managed)azsl_request_runtime(j+1); /* atomic mailbox only */
            log_msg("HOTKEY REQUEST action=%u key=%u qpc=%lld",j+1,azhk_keys[i].key,azvis_qpc());
        }
    }
}
static DWORD WINAPI hotkey_thread_main(LPVOID unused){
    (void)unused;azhk_read_config();azui_init();
    for(;;){if(dlss_sr_debug_mode())debug_trace_poll();azhk_poll();Sleep(10);}
}
static void ensure_hotkey_thread(void){
    if(InterlockedCompareExchange(&hotkey_thread_started,1,0)!=0)return;
    HANDLE thread=CreateThread(NULL,0,hotkey_thread_main,NULL,0,NULL);
    if(!thread){InterlockedExchange(&hotkey_thread_started,0);log_msg("MOD hotkey thread failed to start (error %lu)",GetLastError());return;}
    CloseHandle(thread);
}
