// Bounded mode-off output experiment. No additional queue waits or Present.
struct OwnedOutputCheck {
    uint64_t call=0,gen=0,packet=0,resolve=0,destination=0;
    uint64_t physical_call=0;
    long long managed_submit_qpc=0;
    ID3D12Resource *managed_resource=nullptr;
    HRESULT present_hr=E_PENDING;
    bool returned=false,reported=false,physical_reported=false,physical_verified=false,writer_matches=false,fg=false;
    Fence fence,physical_fence;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Resource> game_color,expected,actual;
    ComPtr<ID3D12CommandAllocator> physical_allocator;
    ComPtr<ID3D12GraphicsCommandList> physical_list;
    ComPtr<ID3D12Resource> physical_readback;
};
constexpr unsigned output_preflight_required=3,output_preflight_slots=8,owned_fg_copy_slots=8;
constexpr unsigned default_fg_burst_count=120,extended_fg_burst_count=1800;
std::array<OwnedOutputCheck,output_preflight_slots+owned_fg_copy_slots> output_checks{};
unsigned owned_fg_burst_count=default_fg_burst_count;
bool output_failed=false;
bool burst_requested=false,burst_cancelled=false,burst_reserve=false;
uint64_t burst_frames=0;
bool burst_budget(){return azplay::has_budget(owned_play_mode,burst_frames,owned_fg_burst_count);}
bool mfg_ready(){
    if(!azplay::valid_multiplier(owned_multiplier)||token_serial==UINT32_MAX)return false;
    const bool known=owned_caps_known&&owned_caps_generation==generation;
    if(fg800_opt_in.load()&&!azres_fg800_sdk_geometry(rw,rh,ow,oh,fg800_sdk_minimum,known,fg800_sdk_status_ok))return false;
    if(armed)return true;
    if(azplay::supported(owned_multiplier,owned_max_generated,known))return true;
    if(known){
        burst_cancelled=true;
        log("FG MFG_REJECT requestedMultiplier=%u sdkMaxGenerated=%u generation=%llu reason=sdk_capability qpc=%lld",
            owned_multiplier,owned_max_generated,generation,qpc());
    }
    return false;
}

bool owned_output_preflight(){
    if(output_failed)return false;
    unsigned verified=0;
    for(unsigned i=0;i<output_preflight_slots;++i){
        const auto &entry=output_checks[i];
        if(entry.physical_verified&&entry.writer_matches&&entry.gen==generation&&entry.present_hr==S_OK)
            ++verified;
    }
    return verified>=output_preflight_required;
}

struct PackedColorMatch {
    unsigned pixels=0,rgb_equal=0,alpha_equal=0;
    unsigned max_r=0,max_g=0,max_b=0;
    uint32_t first_expected=0,first_actual=0;
};

PackedColorMatch compare_packed_color(ID3D12Resource *source,ID3D12Resource *destination){
    PackedColorMatch result;
    const auto &plane=d13_planes[0];
    D3D12_RANGE read{0,static_cast<SIZE_T>(plane.bytes)},none{0,0};
    void *expected=nullptr,*actual=nullptr;
    if(FAILED(source->Map(0,&read,&expected)))return result;
    if(FAILED(destination->Map(0,&read,&actual))){
        source->Unmap(0,&none);return result;
    }
    for(unsigned tile=0;tile<plane.tiles;++tile)for(unsigned row=0;row<plane.th;++row){
        const auto pos=tile*plane.stride+row*256ull;
        auto *a=reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(expected)+pos);
        auto *b=reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(actual)+pos);
        for(unsigned i=0;i<plane.tw;++i){
            if(!result.pixels){result.first_expected=a[i];result.first_actual=b[i];}
            result.rgb_equal+=((a[i]^b[i])&0x3fffffff)==0;
            result.alpha_equal+=(a[i]>>30)==(b[i]>>30);
            result.max_r=(std::max)(result.max_r,unsigned(std::abs(int(a[i]&1023)-int(b[i]&1023))));
            result.max_g=(std::max)(result.max_g,unsigned(std::abs(int((a[i]>>10)&1023)-int((b[i]>>10)&1023))));
            result.max_b=(std::max)(result.max_b,unsigned(std::abs(int((a[i]>>20)&1023)-int((b[i]>>20)&1023))));
            ++result.pixels;
        }
    }
    destination->Unmap(0,&none);source->Unmap(0,&none);
    return result;
}

void poll_owned_output(){
    for(auto &check:output_checks){
        if(!check.call||!check.returned||check.reported||!check.fence.done())continue;
        if(check.fg){check.reported=true;continue;}
        auto comparison=d13_compare(check.expected.Get(),check.actual.Get(),d13_planes[0]);
        check.reported=true;
        output_failed|=check.present_hr!=S_OK||!comparison.ok||!comparison.equal;
        log("FG OWNED_OUTPUT_CHECK generation=%llu call=%llu packet=%llu resolve=%llu destination=%llu presentHr=%08lx completed=%llu bytes=%llu equal=%d mapOK=%d sourceHash=%016llx destinationHash=%016llx qpc=%lld",
            check.gen,check.call,check.packet,check.resolve,check.destination,(unsigned long)check.present_hr,
            check.fence.value,comparison.bytes,comparison.equal,comparison.ok,comparison.a,comparison.b,qpc());
    }
    for(auto &check:output_checks){
        if(!check.reported||!check.physical_call||check.physical_reported||!check.physical_fence.done())continue;
        auto comparison=d13_compare(check.expected.Get(),check.physical_readback.Get(),d13_planes[0]);
        auto channels=compare_packed_color(check.expected.Get(),check.physical_readback.Get());
        auto game=d13_compare(check.game_color.Get(),check.physical_readback.Get(),d13_planes[0]);
        auto original=compare_packed_color(check.game_color.Get(),check.physical_readback.Get());
        check.physical_reported=true;
        check.physical_verified=comparison.ok&&channels.pixels==3072&&channels.rgb_equal==channels.pixels;
        output_failed|=!check.physical_verified;
        log("FG OWNED_PHYSICAL_CHECK generation=%llu parent=%llu call=%llu packet=%llu resolve=%llu value=%llu bytes=%llu equal=%d mapOK=%d sourceHash=%016llx physicalHash=%016llx pixels=%u rgbEqual=%u alphaEqual=%u maxR=%u maxG=%u maxB=%u firstExpected=%08x firstActual=%08x gameHash=%016llx gameRgbEqual=%u gameAlphaEqual=%u gameMaxR=%u gameMaxG=%u gameMaxB=%u qpc=%lld",
            check.gen,check.call,check.physical_call,check.packet,check.resolve,check.physical_fence.value,
            comparison.bytes,comparison.equal,comparison.ok,comparison.a,comparison.b,channels.pixels,
            channels.rgb_equal,channels.alpha_equal,channels.max_r,channels.max_g,channels.max_b,
            channels.first_expected,channels.first_actual,game.a,original.rgb_equal,
            original.alpha_equal,original.max_r,original.max_g,original.max_b,qpc());
    }
}

void complete_owned_present(uint64_t call,HRESULT hr){
    for(auto &check:output_checks)if(check.call==call){
        check.present_hr=hr;check.returned=true;
        if(hr!=S_OK)output_failed=true;
        break;
    }
    poll_owned_output();
}

bool needs_owned_physical(uint64_t parent){
    return std::any_of(output_checks.begin(),output_checks.end(),[parent](const OwnedOutputCheck &entry){
        return entry.call==parent&&!entry.fg&&!entry.returned&&!entry.physical_call&&entry.gen==generation;
    });
}
void read_owned_physical(IDXGISwapChain1 *physical,ID3D12Resource *buffer,unsigned index,uint64_t parent,uint64_t call){
    auto match=std::find_if(output_checks.begin(),output_checks.end(),
                           [parent](const OwnedOutputCheck &entry){return entry.call==parent;});
    if(match==output_checks.end()||match->fg||match->returned||match->physical_call||match->gen!=generation)return;
    std::unique_lock<std::recursive_mutex> serial_submit(submit_lock,std::try_to_lock);
    if(!serial_submit){
        log("FG OWNED_PHYSICAL_BUSY parent=%llu call=%llu qpc=%lld",parent,call,qpc());
        return;
    }
    if(!buffer||physical!=physical_identity||physical_generation!=generation||
       index>=physical_buffers.size()||physical_buffers[index]!=buffer)return;
    auto &sample=*match;
    auto *read_queue=present_queue.Get();
    uint64_t writer_batch=0;
    if(read_on_physical_writer){
        if(physical_generation!=generation||index>=physical_buffers.size()||physical_buffers[index]!=buffer)return;
        const auto &writer=physical_writers[index];
        if(!writer.queue||writer.begin<sample.managed_submit_qpc){
            log("FG OWNED_PHYSICAL_NO_WRITER parent=%llu call=%llu index=%u qpc=%lld",parent,call,index,qpc());
            return;
        }
        read_queue=writer.queue.Get();writer_batch=writer.batch;
        sample.writer_matches=writer.source==sample.managed_resource;
        log("FG OWNED_PHYSICAL_WRITER parent=%llu call=%llu batch=%llu writerQueue=%p writerSource=%p managedResource=%p sameManaged=%d begin=%lld end=%lld qpc=%lld",
            parent,call,writer.batch,read_queue,writer.source,sample.managed_resource,
            sample.writer_matches,writer.begin,writer.end,qpc());
    }
    auto forward=original<decltype(&execute)>(read_queue,10);
    if(!forward||FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&sample.physical_allocator)))||
       FAILED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,sample.physical_allocator.Get(),nullptr,IID_PPV_ARGS(&sample.physical_list)))||
       !d13_readback(sample.physical_readback,d13_planes[0].bytes)||
       !d13_read(sample.physical_list.Get(),buffer,sample.physical_readback.Get(),d13_planes[0],D3D12_RESOURCE_STATE_PRESENT)||
       FAILED(sample.physical_list->Close())){
        output_failed=true;
        log("FG OWNED_OUTPUT_FAILURE call=%llu reason=physical_recording qpc=%lld",call,qpc());
        return;
    }
    sample.physical_call=call;
    ID3D12CommandList *lists[]={sample.physical_list.Get()};
    forward(read_queue,1,lists);
    sample.physical_fence=signal(read_queue);
    if(!sample.physical_fence)output_failed=true;
    log("FG OWNED_PHYSICAL_SUBMIT generation=%llu parent=%llu call=%llu packet=%llu resolve=%llu physical=%p index=%u buffer=%p queue=%p writerBatch=%llu fence=%p value=%llu qpc=%lld",
        sample.gen,parent,call,sample.packet,sample.resolve,physical,index,buffer,
        read_queue,writer_batch,sample.physical_fence.f.Get(),sample.physical_fence.value,qpc());
}

bool copy_owned_output(Packet &p,ID3D12Resource *backbuffer,unsigned index,
                       const azfg::Transfer &game_copy,uint64_t call,bool fg){
    auto reject=[&](const char *reason){
        if(fg)log("FG OWNED_COPY_REJECT call=%llu resolve=%llu reason=%s qpc=%lld",call,p.resolve,reason,qpc());
        return false;
    };
    if(fg800_opt_in.load()&&!runtime_capture_enabled())return reject("800_profile_not_ready");
    if(output_failed||(armed&&!fg)||enabled||p.owned_output||!game_copy.record||!game_copy.lifetime||
       !game_copy.execute||(!fg&&game_copy.src==p.owned_source)||
       game_copy.queue!=probe_queue_identity(present_queue.Get()))return reject("game_transfer");
    // The baseline comparison needs a different game source. After that
    // preflight, the FG copy reads the completed private snapshot, even if
    // FH2 has since reused the snapshot's original source texture.
    if(!fg&&owned_output_preflight())return false;
    const auto first=fg?output_checks.begin()+output_preflight_slots:output_checks.begin();
    const auto last=fg?output_checks.end():output_checks.begin()+output_preflight_slots;
    auto free=std::find_if(first,last,[fg](const OwnedOutputCheck &entry){
        return !entry.call||(fg&&entry.returned&&entry.fence.done());
    });
    if(!fg&&free==last){
        // Existing unused slots take priority. Only if the bounded preflight
        // pool is full may a fully retired prior-generation proof be reclaimed.
        // Same-generation attempts, output failure, and missing completion
        // evidence remain fail-closed. No change to FG slot reuse.
        free=std::find_if(first,last,[](const OwnedOutputCheck &entry){
            const azowned::PreflightLease lease{
                entry.call!=0,entry.gen,entry.returned,entry.present_hr==S_OK,
                entry.reported,entry.fence.done(),entry.physical_call!=0,
                bool(entry.physical_fence),entry.physical_reported,entry.physical_fence.done()};
            return azowned::reclaim_preflight(lease,generation);
        });
        if(free!=last){
            log("FG OWNED_PREFLIGHT_RECLAIM oldGeneration=%llu generation=%llu call=%llu packet=%llu resolve=%llu managedDone=1 physicalSubmitted=%d physicalDone=%d qpc=%lld",
                free->gen,generation,free->call,free->packet,free->resolve,
                free->physical_call!=0,free->physical_fence.done(),qpc());
            *free=OwnedOutputCheck{};
        }
    }
    if(free==last)return reject("output_slots");
    // Take only the submitting queue's lock. Another queue recording or
    // forwarding work must not prevent a copy from a GPU-complete snapshot.
    // Execute acquires this lock before metadata, so Present may only try it.
    std::unique_lock<std::recursive_mutex> serial_submit(queue_submit_lock(present_queue.Get()),std::try_to_lock);
    if(!serial_submit)return reject("queue_busy");
    // The live caller holds its query-local reference. No swapchain
    // access or temporary interface Release under the metadata lock.
    if(!backbuffer||!observed_uav_shape(backbuffer)||
       observed_cookie(backbuffer)!=game_copy.dst||backbuffer==p.owned_color.Get())return reject("destination_identity");
    auto &copy=*free;
    auto forward=original<decltype(&execute)>(present_queue.Get(),10);
    const bool reused=copy.call!=0;
    const bool commands_ready=reused?
        SUCCEEDED(copy.allocator->Reset())&&SUCCEEDED(copy.list->Reset(copy.allocator.Get(),nullptr)):
        SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&copy.allocator)))&&
        SUCCEEDED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,copy.allocator.Get(),nullptr,IID_PPV_ARGS(&copy.list)));
    if(!forward||!commands_ready||
       (!fg&&(!d13_readback(copy.expected,d13_planes[0].bytes)||!d13_readback(copy.actual,d13_planes[0].bytes)||
       !d13_readback(copy.game_color,d13_planes[0].bytes)))){
        output_failed=true;
        log("FG OWNED_OUTPUT_FAILURE call=%llu reason=allocation qpc=%lld",call,qpc());
        return false;
    }
    auto *list=copy.list.Get();
    // Use the state left by the verified game submission and restore it
    // before the SDK's Present. The optional 800p read leaves it in RTV.
    const auto backbuffer_state=game_copy.read_end?D3D12_RESOURCE_STATE_RENDER_TARGET:D3D12_RESOURCE_STATE_COPY_DEST;
    const auto color_state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if(!fg&&!d13_read(list,backbuffer,copy.game_color.Get(),d13_planes[0],backbuffer_state)){
        output_failed=true;
        log("FG OWNED_OUTPUT_FAILURE call=%llu reason=game_readback_recording qpc=%lld",call,qpc());
        return false;
    }
    transition(list,backbuffer,backbuffer_state,D3D12_RESOURCE_STATE_COPY_DEST);
    transition(list,p.owned_color.Get(),color_state,D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyResource(backbuffer,p.owned_color.Get());
    transition(list,p.owned_color.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,color_state);
    transition(list,backbuffer,D3D12_RESOURCE_STATE_COPY_DEST,backbuffer_state);
    if((!fg&&(!d13_read(list,p.owned_color.Get(),copy.expected.Get(),d13_planes[0],color_state)||
       !d13_read(list,backbuffer,copy.actual.Get(),d13_planes[0],backbuffer_state)))||
       FAILED(list->Close())){
        output_failed=true;
        log("FG OWNED_OUTPUT_FAILURE call=%llu reason=recording qpc=%lld",call,qpc());
        return false;
    }
    copy.call=call;copy.gen=p.gen;copy.packet=p.id;copy.resolve=p.resolve;copy.destination=game_copy.dst;copy.fg=fg;
    copy.returned=false;copy.reported=false;copy.present_hr=E_PENDING;
    ID3D12CommandList *submitted[]={list};
    forward(present_queue.Get(),1,submitted);
    copy.fence=signal(present_queue.Get());
    copy.managed_submit_qpc=qpc();copy.managed_resource=backbuffer;
    p.owned_output=copy.fence;
    if(!copy.fence){p.quarantined=true;output_failed=true;}
    log("FG OWNED_OUTPUT_SUBMIT generation=%llu call=%llu packet=%llu resolve=%llu destination=%llu index=%u gameExecute=%llu gameSubmit=%llu gameSource=%llu originalSource=%llu ownedColor=%p queue=%p fence=%p value=%llu fg=%d reused=%d qpc=%lld",
        p.gen,call,p.id,p.resolve,game_copy.dst,index,game_copy.execute,game_copy.submit,
        game_copy.src,p.owned_source,p.owned_color.Get(),present_queue.Get(),copy.fence.f.Get(),copy.fence.value,fg,reused,qpc());
    return bool(copy.fence);
}
