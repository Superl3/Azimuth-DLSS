/* User controls, polled by the existing input thread. No SDK, DXGI,
   queue or owned-packet operation is performed on that thread. */
#include "mod_control_policy.h"
enum { HK_DLAA,HK_DEBUG,HK_FG,HK_STATUS,HK_COUNT };
static AzHotkey azhk_keys[HK_COUNT];
static AzHotkeyEdge azhk_edges[HK_COUNT];
static volatile LONG azhk_pending;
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
    static const wchar_t *const names[]={L"ToggleDLAA",L"DebugCapture",L"ToggleFG",L"FGStatus"};
    static const wchar_t *const defaults[]={L"F11",L"F8",L"F10",L"F9"};
    wchar_t path[MAX_PATH];DWORD n=GetModuleFileNameW(NULL,path,ARRAYSIZE(path));
    int have_path=n&&n<ARRAYSIZE(path);
    if(have_path){
        while(n&&path[n-1]!=L'\\')--n;
        have_path=n&&n+ARRAYSIZE(L"azimuth_controls.ini")<=ARRAYSIZE(path);
        if(have_path)lstrcpyW(path+n,L"azimuth_controls.ini");
    }
    for(unsigned i=0;i<HK_COUNT;++i){
        wchar_t value[64];char ascii[64];DWORD len;
        if(have_path)len=GetPrivateProfileStringW(L"Hotkeys",names[i],defaults[i],value,ARRAYSIZE(value),path);
        else{lstrcpyW(value,defaults[i]);len=(DWORD)wcslen(value);}
        int valid=len>0&&len<ARRAYSIZE(value)-1;
        for(DWORD k=0;valid&&k<len;++k){if(value[k]>127)valid=0;else ascii[k]=(char)value[k];}
        if(valid){ascii[len]=0;valid=azhk_parse(ascii,&azhk_keys[i]);}
        if(!valid){azhk_keys[i]=(AzHotkey){0,0};log_msg("MOD HOTKEY_INVALID action=%u disabled=1",i);}
    }
    unsigned duplicate=0;
    for(unsigned i=0;i<HK_COUNT;++i)for(unsigned j=i+1;j<HK_COUNT;++j)
        if(azhk_same(azhk_keys[i],azhk_keys[j]))duplicate|=(1u<<i)|(1u<<j);
    for(unsigned i=0;i<HK_COUNT;++i){
        if(duplicate&(1u<<i)){azhk_keys[i]=(AzHotkey){0,0};log_msg("MOD HOTKEY_CONFLICT action=%u disabled=1",i);}
        log_msg("MOD HOTKEY action=%u vk=%u modifiers=%u enabled=%d",i,azhk_keys[i].key,azhk_keys[i].modifiers,azhk_keys[i].key!=0);
    }
}
static void azhk_poll(void){
    const int foreground=azhk_foreground();const unsigned mods=azhk_modifiers();
    int fired[HK_COUNT];
    for(unsigned i=0;i<HK_COUNT;++i)
        fired[i]=azhk_edge(&azhk_edges[i],azhk_keys[i],foreground,
            azhk_keys[i].key&&(GetAsyncKeyState((int)azhk_keys[i].key)&0x8000),mods);
    if(!foreground){InterlockedExchange(&azhk_pending,0);return;}
    if(!azpv_auto_test){
        if(fired[HK_DLAA]&&!dlss_sr_trace_only()&&!dlss_sr_preview_mode())dlss_toggle();
        if(fired[HK_DEBUG]&&dlss_sr_debug_mode())debug_trace_toggle();
    }
    // The direct owned profile is an AutoTest-derived renderer, so FG
    // controls have their own explicit opt-in, not a debug-mode exception.
    if(InterlockedCompareExchange(&azsl_user_controls_ready,0,0)){
        if(fired[HK_FG]){InterlockedXor(&azhk_pending,AZMOD_TOGGLE_FG);log_msg("MOD FG_TOGGLE queued=1");}
        if(fired[HK_STATUS])InterlockedOr(&azhk_pending,AZMOD_FG_STATUS);
    }
}
static DWORD WINAPI hotkey_thread_main(LPVOID unused){
    (void)unused;
    azhk_read_config();
    for(;;){
        if(dlss_sr_debug_mode())debug_trace_poll(); // preserve bounded capture maintenance
        azhk_poll();Sleep(10);
    }
}
static void ensure_hotkey_thread(void){
    if(InterlockedCompareExchange(&hotkey_thread_started,1,0)!=0)return;
    HANDLE thread=CreateThread(NULL,0,hotkey_thread_main,NULL,0,NULL);
    if(!thread){
        InterlockedExchange(&hotkey_thread_started,0);
        log_msg("MOD hotkey thread failed to start (error %lu)",GetLastError());return;
    }
    CloseHandle(thread);
}
// Called by the existing managed Present wrappers, never by the input
// thread. Do not consume a command on a TEST or special-flag Present.
static int azsl_before_managed(IDXGISwapChain1 *sc,UINT flags,uint64_t call){
    if(azsl_before_controls&&InterlockedCompareExchange(&azsl_user_controls_ready,0,0)){
        unsigned actions=0;
        if(!flags){
            actions=(unsigned)InterlockedExchange(&azhk_pending,0);
            if(actions&&!azhk_foreground())actions=0;
        }
        return azsl_before_controls(sc,flags,call,actions);
    }
    return azsl_before(sc,flags,call);
}
