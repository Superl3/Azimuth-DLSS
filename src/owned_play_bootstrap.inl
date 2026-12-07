/* Opt-in launch through azimuth.exe, before graphics and SR initialization. */
static INIT_ONCE owned_bootstrap_once=INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK owned_bootstrap(PINIT_ONCE once,PVOID parameter,PVOID *context){
    (void)once;(void)parameter;(void)context;
    /* Explicit session/diagnostic launchers retain precedence. */
    wchar_t mode[2];
    if(GetEnvironmentVariableW(L"AZIMUTH_SR_MODE",mode,ARRAYSIZE(mode)))return TRUE;
    wchar_t exe[MAX_PATH];
    DWORD length=GetModuleFileNameW(NULL,exe,ARRAYSIZE(exe));
    if(!length||length>=ARRAYSIZE(exe))return TRUE;
    wchar_t *name=wcsrchr(exe,L'\\');
    if(!name||lstrcmpiW(name+1,L"azimuth.exe"))return TRUE;
    *name=0;
    if(wcslen(exe)+64>=MAX_PATH)return TRUE;

    wchar_t ini[MAX_PATH],sidecar[MAX_PATH],runtime[MAX_PATH],logs[MAX_PATH],interposer[MAX_PATH];
    swprintf(ini,ARRAYSIZE(ini),L"%ls\\azimuth_owned_play.ini",exe);
    if(GetPrivateProfileIntW(L"Play",L"Enabled",0,ini)!=1)return TRUE;
    UINT hdr=GetPrivateProfileIntW(L"Play",L"HDR",1,ini);
    UINT fg_start=GetPrivateProfileIntW(L"Play",L"FrameGeneration",1,ini);
    UINT fg800=GetPrivateProfileIntW(L"Play",L"Experiment800pFG",0,ini);
    UINT render_height=GetPrivateProfileIntW(L"Play",L"RenderHeight",1080,ini);
    UINT render_width=GetPrivateProfileIntW(L"Play",L"RenderWidth",0,ini);
    wchar_t launcher_title[16]={0};
    UINT use_azimuth_height=GetPrivateProfileIntW(L"Play",L"UseAzimuthRenderHeight",0,ini);
    if(use_azimuth_height==1){
        wchar_t title_ini[MAX_PATH];
        swprintf(title_ini,ARRAYSIZE(title_ini),L"%ls\\data\\azimuth.ini",exe);
        GetPrivateProfileStringW(L"launcher",L"game",L"",launcher_title,ARRAYSIZE(launcher_title),title_ini);
        wchar_t height_text[8];
        DWORD height_length=GetPrivateProfileStringW(L"title-1a96545b",L"resolution",L"",height_text,ARRAYSIZE(height_text),title_ini);
        render_height=azh_saved_height(height_text,height_length);
        render_width=0;
        log_msg("OWNED AZIMUTH_HEIGHT configured=%u",render_height);
    }
    UINT force_720=GetPrivateProfileIntW(L"Play",L"AllowUnsupported720",0,ini);
    UINT ui_trace=GetPrivateProfileIntW(L"Play",L"UITrace",0,ini);
    UINT nr_chain=GetPrivateProfileIntW(L"Play",L"NRChainTrace",0,ini);
    UINT sr_gap_trace=GetPrivateProfileIntW(L"Play",L"SRGapTrace",0,ini);
    UINT pacing_trace=GetPrivateProfileIntW(L"Play",L"DisplayPacingTrace",0,ini);
    UINT output_width=GetPrivateProfileIntW(L"Play",L"OutputWidth",3840,ini);
    UINT output_height=GetPrivateProfileIntW(L"Play",L"OutputHeight",1600,ini);
    wchar_t presentation[32];
    DWORD pn=GetPrivateProfileStringW(L"Play",L"PresentationMode",L"ManagedFG",presentation,ARRAYSIZE(presentation),ini);
    AzPresentationMode selected=pn&&pn<ARRAYSIZE(presentation)-1?azp_parse(presentation):AZP_INVALID;
    UINT multiplier=GetPrivateProfileIntW(L"Play",L"Multiplier",2,ini);
    UINT transition_trace=GetPrivateProfileIntW(L"Play",L"TransitionTrace",0,ini);
    UINT lock_trace=GetPrivateProfileIntW(L"Play",L"LockTrace",0,ini);
    UINT motion_trace=GetPrivateProfileIntW(L"Play",L"MotionGapTrace",0,ini);
    UINT motion_capture=GetPrivateProfileIntW(L"Play",L"MotionGapCapture",0,ini);
    UINT scene_copy=GetPrivateProfileIntW(L"Play",L"SceneCopyLineage",0,ini);
    UINT motion_recording=GetPrivateProfileIntW(L"Play",L"MotionRecordingGate",0,ini);
    UINT perf=GetPrivateProfileIntW(L"Quality",L"PerformanceProfile",0,ini);
    UINT lean_hdr=GetPrivateProfileIntW(L"Quality",L"LeanHDR",perf!=0,ini);
    UINT pool=GetPrivateProfileIntW(L"Quality",L"ResourcePool",perf!=0,ini);
    UINT direct_sr=GetPrivateProfileIntW(L"Quality",L"DirectSROutput",perf!=0,ini);
    UINT lean_fg=GetPrivateProfileIntW(L"Quality",L"LeanFG",perf!=0,ini);
    UINT hud=GetPrivateProfileIntW(L"Quality",L"HUDPrecompute",perf!=0,ini);
    UINT final=GetPrivateProfileIntW(L"Quality",L"ReplaceNativeFinal",perf!=0,ini);
    /* Native PostFX writes cannot be rolled back after downstream consumers. Explicit opt-in only. */
    UINT postfx=GetPrivateProfileIntW(L"Quality",L"ReplaceNativePostFX",0,ini);
    UINT gpu_timing=GetPrivateProfileIntW(L"Play",L"GPUTiming",0,ini);
    UINT freeze_trace=GetPrivateProfileIntW(L"Play",L"FreezeTrace",0,ini);
    /* Do not record a speculative consumer by default. Explicit diagnostic opt-in retains B recovery. */
    UINT producer_wait=GetPrivateProfileIntW(L"Play",L"ProducerGPUWait",0,ini);
    UINT producer_order=GetPrivateProfileIntW(L"Play",L"ProducerQueueOrder",0,ini);
    UINT native_output_trace=GetPrivateProfileIntW(L"Play",L"NativeOutputTrace",0,ini);
    UINT fence_reuse=GetPrivateProfileIntW(L"Quality",L"FenceReuse",pool,ini);
    UINT snapshot_reuse=GetPrivateProfileIntW(L"Quality",L"SnapshotReuse",1,ini);
    UINT hdr_heap_reuse=GetPrivateProfileIntW(L"Quality",L"HDRHeapReuse",1,ini);
    UINT direct_output_reuse=GetPrivateProfileIntW(L"Quality",L"DirectOutputReuse",1,ini);
    UINT hud_fast=GetPrivateProfileIntW(L"Quality",L"HUDDeltaFastPath",0,ini);
    UINT hud_fp16=GetPrivateProfileIntW(L"Quality",L"HUDPrecomputeFP16",0,ini);
    UINT native_ui=GetPrivateProfileIntW(L"Quality",L"NativeUIReplay",0,ini);
    UINT root_restore=GetPrivateProfileIntW(L"Quality",L"RootArgumentRestore",0,ini);
    UINT area_down=GetPrivateProfileIntW(L"Quality",L"PostFXAreaDownsample",0,ini);
    UINT shader_disasm=GetPrivateProfileIntW(L"Play",L"ShaderDisasm",0,ini);
    /* Diagnostic opt-in for the managed cutscene SR route; 0 leaves an
       externally set FH2_OWNED_CUTSCENE_SR untouched. FG gating is unchanged. */
    UINT cutscene_sr=GetPrivateProfileIntW(L"Play",L"CutsceneSR",0,ini);
    UINT blur_exact_off=GetPrivateProfileIntW(L"Quality",L"MotionBlurExactOff",0,ini);
    AzOwnedResolution resolution={0};
    int fh2_title=!lstrcmpiW(launcher_title,L"1a96545b");
    int valid_resolution=use_azimuth_height<=1&&(!use_azimuth_height||(fh2_title&&render_height!=0))&&
        azres_from_ini(render_width,render_height,(AzSRSize){output_width,output_height},force_720,&resolution);
    wchar_t quality_ini[32]={0};
    char quality_ascii[32]={0};
    DWORD quality_n=GetPrivateProfileStringW(L"Quality",L"SRQuality",L"default",quality_ini,ARRAYSIZE(quality_ini),ini);
    int quality_chars_ok=quality_n>0&&quality_n<ARRAYSIZE(quality_ini)-1;
    if(quality_chars_ok)for(DWORD i=0;i<quality_n;++i){
        if(quality_ini[i]>127||quality_ini[i]<32){quality_chars_ok=0;break;}
        quality_ascii[i]=(char)quality_ini[i];
    }
    const char *quality=valid_resolution&&quality_chars_ok?azres_quality_request(resolution,quality_ascii):NULL;
    if(!quality)log_msg("OWNED QUALITY_REJECT requested=%ls reason=invalid_or_incompatible_resolution_profile nativeFallback=1",quality_ini);
    if(!quality||fg800>1||pacing_trace>1||nr_chain>1||root_restore>1||native_ui>1||ui_trace>1||selected==AZP_INVALID||!valid_resolution||(azres_sr_only(resolution)&&(selected!=AZP_MANAGED_FG||fg_start||postfx))||hdr>1||fg_start>1||multiplier<2||multiplier>6||transition_trace>1||lock_trace>1||motion_trace>1||scene_copy>1||motion_recording>1||perf>2||lean_hdr>1||pool>1||direct_sr>1||lean_fg>1||hud>1||final>1||postfx>1||gpu_timing>1||freeze_trace>1||producer_wait>1||producer_order>1||native_output_trace>1||fence_reuse>1||snapshot_reuse>1||hdr_heap_reuse>1||direct_output_reuse>1||hud_fast>1||hud_fp16>1||area_down>1||shader_disasm>1||blur_exact_off>1){
        SetEnvironmentVariableW(L"AZIMUTH_SR_MODE",L"trace");
        SetEnvironmentVariableW(L"FH2_ALLOW_UNSUPPORTED_720",L"0");
        log_msg("OWNED BOOTSTRAP_SKIPPED reason=invalid_profile nativeFallback=1");return TRUE;
    }
    swprintf(sidecar,ARRAYSIZE(sidecar),L"%ls\\azimuth_streamline_live.dll",exe);
    swprintf(runtime,ARRAYSIZE(runtime),L"%ls\\azimuth-streamline",exe);
    swprintf(interposer,ARRAYSIZE(interposer),L"%ls\\sl.interposer.dll",runtime);
    swprintf(logs,ARRAYSIZE(logs),L"%ls\\azimuth-play-logs",exe);
    if(selected==AZP_MANAGED_FG&&
       (GetFileAttributesW(sidecar)==INVALID_FILE_ATTRIBUTES||
        GetFileAttributesW(interposer)==INVALID_FILE_ATTRIBUTES||
        (!CreateDirectoryW(logs,NULL)&&GetLastError()!=ERROR_ALREADY_EXISTS))){
        SetEnvironmentVariableW(L"AZIMUTH_SR_MODE",L"trace");
        SetEnvironmentVariableW(L"FH2_ALLOW_UNSUPPORTED_720",L"0");
        log_msg("OWNED BOOTSTRAP_SKIPPED reason=missing_sidecar_runtime_or_log_directory nativeFallback=1");return TRUE;
    }
    const int height_fix_required=azh_profile(use_azimuth_height,fh2_title,selected==AZP_MANAGED_FG,hdr,fg_start,postfx,resolution);
    /* Opt-in only after the exact executable/selector verification below.
       Startup FG remains OFF; only the runtime mailbox may request it. */
    const int fg800_candidate=fg800==1&&height_fix_required&&azres_fg800_candidate(resolution,quality);
    if(fg800&&!fg800_candidate)
        log_msg("FG 800_CONFIG_REJECT reason=requires_exact_saved_800p_performance_hdr_managed_start_off");
    if(height_fix_required){
        int installed=azimuth_install_height_fix();
        log_msg("OWNED AZIMUTH_HEIGHT_FIX installed=%d requested=800 nativeChoice=720",installed);
        if(!installed){
            SetEnvironmentVariableW(L"AZIMUTH_SR_MODE",L"trace");
            SetEnvironmentVariableW(L"FH2_ALLOW_UNSUPPORTED_720",L"0");
            log_msg("OWNED BOOTSTRAP_SKIPPED reason=height_fix_unavailable nativeFallback=1");
            return TRUE;
        }
    }
    azp_mode=selected;azp_hdr=hdr!=0;
    azp_resolution=resolution;azp_sr_only=azres_sr_only(resolution);
    azp_fg800=fg800_candidate;
    azp_uses_azimuth_height=use_azimuth_height==1;
    log_msg("OWNED RESOLUTION_CONFIG automatic=%d expectedRender=%ux%u output=%ux%u srOnly=%d allowUnsupported720=%d restartRequired=1 dynamicGeometry=%d experimentalFG800=%d",
        resolution.automatic,resolution.render.w,resolution.render.h,resolution.output.w,resolution.output.h,azp_sr_only&&!azp_fg800,resolution.allow_720,azp_sr_only,azp_fg800);
    azn_output_trace_requested=azp_native_sr()&&native_output_trace!=0;
    if(azp_native_sr()){
        azsl_owned_play_compact=1;
        azsl_transition_trace=transition_trace!=0;
        azsl_lean_fg=lean_fg!=0;
        if(fg_start)log_msg("OWNED FG_START_IGNORED mode=NativeSR restartRequired=1");
    }
    static const wchar_t *const enabled[]={
        L"FH2_OWNED_PLAY",L"FH2_OWNED_SESSION",L"FH2_OWNED_NATIVE_READY",L"FH2_STREAMLINE_NATIVE_SR",
        L"AZIMUTH_DEBUG_PREVIEW_POSTFX",
        L"AZIMUTH_DEBUG_POSTFX_REPLAY",L"AZIMUTH_DEBUG_SR_REPLAY",L"AZIMUTH_DEBUG_AUTO_TEST",
        L"AZIMUTH_DEBUG_QUEUE_TRACE",
        L"AZIMUTH_DEBUG_VISIBLE_SR",L"AZIMUTH_DEBUG_PRESENT_TRACE"
    };
    static const wchar_t *const managed_only[]={
        L"FH2_D61_FINAL_WRITE",L"FH2_D61_LIVE_LIST_READ",L"FH2_D8_LIGHT_OBSERVE",L"FH2_D8_TIMELINE",
        L"FH2_D9_FRAME_CONTRACT",L"FH2_DEFERRED_OUTPUT_OBSERVE",L"FH2_DEFERRED_OUTPUT_VERIFY",
        L"FH2_DEFERRED_PHYSICAL_VERIFY",L"FH2_DEFERRED_PHYSICAL_TRACE",L"FH2_DEFERRED_WRITER_READBACK",
        L"FH2_DEFERRED_FG_BURST",L"FH2_DEFERRED_FG_RESERVE"
    };
    static const wchar_t *const disabled[]={
        L"FH2_STREAMLINE_LIVE_FG",L"FH2_OWNED_PLAY_TRACE",L"FH2_D61_PRESENT_TRACE",L"FH2_D8_MANAGED_ONLY",
        L"FH2_D13_OWNED_SNAPSHOT",L"FH2_OWNED_MENU_GATE_DISABLE",L"AZIMUTH_DEBUG_PREVIEW_JITTER",
        L"AZIMUTH_DEBUG_SHADER_DISASM",L"AZIMUTH_DEBUG_RENDERDOC",L"AZIMUTH_DEBUG_VISIBLE_MARKER",
        L"AZIMUTH_DEBUG_PRODUCER_WAIT_MS"
    };
    wchar_t amount[2]={(wchar_t)(L'0'+multiplier),0};
    for(unsigned i=0;i<ARRAYSIZE(enabled);++i)SetEnvironmentVariableW(enabled[i],L"1");
    for(unsigned i=0;i<ARRAYSIZE(disabled);++i)SetEnvironmentVariableW(disabled[i],L"0");
    for(unsigned i=0;i<ARRAYSIZE(managed_only);++i)SetEnvironmentVariableW(managed_only[i],azp_native_sr()?L"0":L"1");
    if(azp_native_sr()){
        SetEnvironmentVariableW(L"AZIMUTH_DEBUG_FG_INPUT",L"0");
        SetEnvironmentVariableW(L"AZIMUTH_FG_TRACE",L"0");
        SetEnvironmentVariableW(L"AZIMUTH_DEBUG_PRESENT_TRACE",transition_trace?L"1":L"0");
    }
    SetEnvironmentVariableW(L"AZIMUTH_DEBUG_AUTO_READY_FILE",NULL);
    SetEnvironmentVariableW(L"FH2_STREAMLINE_ACTIVE_FILE",NULL);
    SetEnvironmentVariableW(L"FH2_STREAMLINE_CHAIN_PROBE",azp_native_sr()?NULL:sidecar);
    SetEnvironmentVariableW(L"FH2_STREAMLINE_RUNTIME",azp_native_sr()?NULL:runtime);
    SetEnvironmentVariableW(L"FH2_STREAMLINE_LOGS",azp_native_sr()?NULL:logs);
    SetEnvironmentVariableW(L"FH2_STREAMLINE_SDR",hdr?L"0":L"1");
    SetEnvironmentVariableW(L"FH2_OWNED_FG_MULTIPLIER",amount);
    SetEnvironmentVariableW(L"FH2_OWNED_FG_START",azp_fg_start(selected,fg_start)?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_TRANSITION_TRACE",transition_trace?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_LOCK_TRACE",lock_trace?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_MOTION_GAP_TRACE",motion_trace?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_MOTION_GAP_CAPTURE",motion_trace&&motion_capture==1?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_SCENE_COPY_LINEAGE",scene_copy?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_MOTION_RECORDING_GATE",motion_recording?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_LEAN_HDR",lean_hdr?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_RESOURCE_POOL",pool?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_DIRECT_SR_OUTPUT",direct_sr?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_LEAN_FG",lean_fg?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_HUD_PRECOMPUTE",hud?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_REPLACE_NATIVE_FINAL",final?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_REPLACE_NATIVE_POSTFX",postfx?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_GPU_TIMING",gpu_timing?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_FREEZE_TRACE",freeze_trace?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_DISPLAY_PACING_TRACE",pacing_trace?L"1":L"0");
    SetEnvironmentVariableW(L"AZIMUTH_DEBUG_PRODUCER_GPU_WAIT",producer_wait?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_PRODUCER_QUEUE_ORDER",producer_order?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_FENCE_REUSE",fence_reuse?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_SNAPSHOT_REUSE",snapshot_reuse?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_HDR_HEAP_REUSE",hdr_heap_reuse?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_DIRECT_OUTPUT_REUSE",direct_output_reuse?L"1":L"0");
    log_msg("SR LIFETIME_OPTIONS producerGPUWait=%u fenceReuse=%u snapshotReuse=%u hdrHeapReuse=%u directOutputReuse=%u freezeTrace=%u",producer_wait,fence_reuse,snapshot_reuse,hdr_heap_reuse,direct_output_reuse,freeze_trace);
    SetEnvironmentVariableW(L"FH2_HUD_DELTA_FAST_PATH",hud_fast?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_HUD_PRECOMPUTE_FP16",hud_fp16?L"1":L"0");
    int ui_allowed=native_ui==1&&selected==AZP_MANAGED_FG&&hdr&&!fg_start&&lean_hdr&&!postfx;
    SetEnvironmentVariableW(L"FH2_NATIVE_UI_REPLAY",ui_allowed?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_ROOT_ARGUMENT_RESTORE",root_restore&&selected==AZP_MANAGED_FG&&!fg_start&&hdr?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_NR_CHAIN_TRACE",nr_chain?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_SR_GAP_TRACE",sr_gap_trace==1?L"1":L"0");
    if(native_ui)log_msg("UI NATIVE_CONFIG requested=%u enabled=%d suffixOnly=1 legacyFallback=1",native_ui,ui_allowed);
    SetEnvironmentVariableW(L"FH2_POSTFX_AREA_DOWNSAMPLE",area_down?L"1":L"0");
    SetEnvironmentVariableW(L"AZIMUTH_DEBUG_SHADER_DISASM",shader_disasm?L"1":L"0");
    if(cutscene_sr==1)SetEnvironmentVariableW(L"FH2_OWNED_CUTSCENE_SR",L"1");
    log_msg("SR PERF_OPTIONS profile=%u pool=%u directSR=%u leanFG=%u hudPrecompute=%u replaceFinal=%u replacePostFX=%u",perf,pool,direct_sr,lean_fg,hud,final,postfx);
    InterlockedExchange(&azperf_compact_log,!transition_trace&&!motion_trace&&!lock_trace);
    log_msg("SR PERF_CONFIG leanHDR=%u compactLog=%d motionTrace=%u",lean_hdr,!transition_trace&&!motion_trace&&!lock_trace,motion_trace);
    wchar_t render_size[32];
    if(resolution.automatic)lstrcpyW(render_size,L"auto");
    else swprintf(render_size,ARRAYSIZE(render_size),L"%ux%u",resolution.render.w,resolution.render.h);
    SetEnvironmentVariableW(L"AZIMUTH_SR_RENDER",render_size);
    wchar_t output_size[32];swprintf(output_size,ARRAYSIZE(output_size),L"%ux%u",output_width,output_height);
    SetEnvironmentVariableW(L"AZIMUTH_SR_OUTPUT",output_size);
    SetEnvironmentVariableA("AZIMUTH_SR_QUALITY",quality);
    log_msg("OWNED SR_QUALITY_CONFIG requested=%s selected=%s geometryOnly=1 runtimeRangeRequired=1",quality_ascii,quality);
    /* Historical ABI: FH2_OWNED_SR_ONLY also selects strict dynamic
       geometry validation. Do not clear it to enable experimental FG. */
    SetEnvironmentVariableW(L"FH2_OWNED_SR_ONLY",azp_sr_only?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_OWNED_FG_800",azp_fg800?L"1":L"0");
    if(fg800)log_msg("FG 800_CONFIG requested=%u candidate=%d startupFG=%u dynamicGeometry=%d",fg800,azp_fg800,fg_start,azp_sr_only);
    SetEnvironmentVariableW(L"FH2_UI_TRACE",ui_trace?L"1":L"0");
    SetEnvironmentVariableW(L"FH2_ALLOW_UNSUPPORTED_720",force_720?L"1":L"0");
    /* Keep the validated profile and no-jitter contract. Expose the existing
       NGX preset hint and bounded dynamic-sampler LOD policy for controlled
       A/B trials; omitted values keep the established baseline. */
    wchar_t preset[32],lod[32];
    DWORD preset_n=GetPrivateProfileStringW(L"Quality",L"SRPreset",L"default",preset,ARRAYSIZE(preset),ini);
    DWORD lod_n=GetPrivateProfileStringW(L"Quality",L"SRLodBias",L"off",lod,ARRAYSIZE(lod),ini);
    if(preset_n==ARRAYSIZE(preset)-1)lstrcpyW(preset,L"default");
    if(lod_n==ARRAYSIZE(lod)-1)lstrcpyW(lod,L"off");
    SetEnvironmentVariableW(L"AZIMUTH_SR_PRESET",preset);
    SetEnvironmentVariableW(L"AZIMUTH_SR_LOD_BIAS",lod);
    wchar_t blur[32];DWORD blur_n=GetPrivateProfileStringW(L"Quality",L"MotionBlurScale",L"1",blur,ARRAYSIZE(blur),ini);
    if(blur_n==ARRAYSIZE(blur)-1)lstrcpyW(blur,L"1");
    SetEnvironmentVariableW(L"FH2_POSTFX_BLUR_SCALE",blur);
    SetEnvironmentVariableW(L"FH2_POSTFX_BLUR_EXACT_OFF",blur_exact_off?L"1":L"0");
    log_msg("OWNED BLUR_CONFIG requested=%ls startupOnly=1",blur);
    /* Opt-in (default 0): sub-pixel viewport jitter on the scene pass so SR can
       resolve sub-pixel detail. Motion vectors stay unjittered (mvJittered=0). */
    const UINT sr_jitter=GetPrivateProfileIntW(L"Quality",L"SRJitter",0,ini)==1;
    SetEnvironmentVariableW(L"FH2_OWNED_SR_JITTER",sr_jitter?L"1":L"0");
    log_msg("OWNED QUALITY_CONFIG preset=%ls lodBias=%ls jitter=%u startupOnly=1",preset,lod,sr_jitter);
    /* Diagnostic only (default 0): log blend draws in the scene pass for the reactive-mask study. */
    SetEnvironmentVariableW(L"AZIMUTH_REACTIVE_TRACE",GetPrivateProfileIntW(L"Quality",L"SRReactiveTrace",0,ini)==1?L"1":L"0");
    SetEnvironmentVariableW(L"AZIMUTH_SR_HUD",L"delta");
    SetEnvironmentVariableW(L"AZIMUTH_DEBUG_VISIBLE_HDR",hdr?L"1":L"0");
    SetEnvironmentVariableW(L"AZIMUTH_DEBUG_HDR_LIVE",hdr?L"1":L"0");
    SetEnvironmentVariableW(L"AZIMUTH_SR_MODE",L"preview");
    log_msg("OWNED PRESENTATION_MODE mode=%s fgRequested=%d streamlineAllowed=%d restartRequired=1",azp_native_sr()?"NativeSR":"ManagedFG",azp_fg_start(selected,fg_start),azp_managed_allowed(selected));
    log_msg("OWNED BOOTSTRAP_CONFIG source=ini hdr=%u multiplier=%u transitionTrace=%u lockTrace=%u render=%ls output=%ux%u",hdr,multiplier,transition_trace,lock_trace,render_size,output_width,output_height);
    return TRUE;
}
