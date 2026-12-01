// D13: bounded snapshot-only FH2 probe. Called under the existing metadata
// lock. No new queue submission, Wait, tag, token or output ownership.
constexpr unsigned d13_plane_count=5;
struct D13Plane {
    DXGI_FORMAT fmt=DXGI_FORMAT_UNKNOWN;
    unsigned width=0,height=0,tw=0,th=0,tiles=0;
    uint64_t stride=0,bytes=0;
};
D13Plane d13_plane(DXGI_FORMAT fmt,unsigned w,unsigned h,bool camera=false){
    D13Plane p{};p.fmt=fmt;p.width=w;p.height=h;
    p.tw=camera?64u:32u;p.th=camera?1u:32u;p.tiles=camera?1u:3u;
    p.stride=(uint64_t(256)*p.th+511)&~511ull;p.bytes=p.stride*p.tiles;return p;
}
const std::array<D13Plane,d13_plane_count> d13_planes={{
    d13_plane(DXGI_FORMAT_R10G10B10A2_UNORM,ow,oh),
    d13_plane(DXGI_FORMAT_R10G10B10A2_UNORM,ow,oh),
    d13_plane(DXGI_FORMAT_R32_FLOAT,rw,rh),
    d13_plane(DXGI_FORMAT_R16G16_FLOAT,rw,rh),
    d13_plane(DXGI_FORMAT_R32_FLOAT,64,1,true)
}};
const char *d13_names[]={"final","hudless","depth","mv","camera"};
struct D13Sample {
    uint64_t packet=0,gen=0,resolve=0,cookie=0,verify_record=0,verify_packet=0,verify_resolve=0;
    bool core_recorded=false,final_recorded=false,verify_submitted=false,verify_retired=false,reported=false,failed=false;
    Fence verify_fence;
    ComPtr<ID3D12Resource> final_color,source_first,source_later;
    std::array<ComPtr<ID3D12Resource>,d13_plane_count> first,second;
};
std::array<D13Sample,d13_max_samples> d13_samples{};
uint64_t d13_last_reserve=0;
D13Sample *d13_sample(const Packet &p){
    if(!p.d13_pinned)return nullptr;
    for(auto &s:d13_samples)if(s.packet==p.id)return &s;
    return nullptr;
}
void d13_fail(D13Sample &s,const char *why){
    if(!s.failed)log("FG D13_REJECT generation=%llu packet=%llu resolve=%llu reason=%s verifyRecording=%llu qpc=%lld",
        s.gen,s.packet,s.resolve,why,s.verify_record,qpc());
    s.failed=true;
}
bool d13_readback(ComPtr<ID3D12Resource> &out,uint64_t bytes){
    D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_READBACK;hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;d.Height=1;
    d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&out)));
}
bool d13_wants_sample(uint64_t resolve){
    return probe_owned_enabled&&uav_probe&&(!d13_last_reserve||
        (resolve>=d13_last_reserve&&resolve-d13_last_reserve>=4));
}
void d13_reserve(Packet &p){
    if(!p.d13_pinned||!p.probe_only)return;
    for(auto &s:d13_samples)if(!s.packet){
        s.packet=p.id;s.gen=p.gen;s.resolve=p.resolve;d13_last_reserve=p.resolve;
        // Dedicated packet outside the normal twelve-slot ring. Never
        // recycle it in this process, including failure or generation change.
        bool ok=true;
        for(unsigned i=0;i<d13_plane_count;++i){
            if(i!=4)ok=d13_readback(s.first[i],d13_planes[i].bytes)&&ok;
            ok=d13_readback(s.second[i],d13_planes[i].bytes)&&ok;
        }
        ok=d13_readback(s.source_first,d13_planes[0].bytes)&&ok;
        ok=d13_readback(s.source_later,d13_planes[0].bytes)&&ok;
        if(!ok)d13_fail(s,"readback_allocation");
        log("FG D13_RESERVE generation=%llu packet=%llu resolve=%llu maxSamples=%u pinUntilExit=1 readbacksReady=%d qpc=%lld",
            s.gen,s.packet,s.resolve,d13_max_samples,ok,qpc());
        return;
    }
}
bool d13_shape(ID3D12Resource *r,const D13Plane &p){
    if(!r)return false;auto d=r->GetDesc();
    return d.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D&&d.Width==p.width&&d.Height==p.height&&
        d.DepthOrArraySize==1&&d.MipLevels==1&&d.SampleDesc.Count==1&&d.Format==p.fmt;
}
bool d13_read(ID3D12GraphicsCommandList *cl,ID3D12Resource *src,ID3D12Resource *dst,const D13Plane &p,D3D12_RESOURCE_STATES state){
    if(!d13_shape(src,p)||!dst||src==dst)return false;
    transition(cl,src,state,D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from{},to{};from.pResource=src;from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource=dst;to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint={p.fmt,p.tw,p.th,1,256};
    for(unsigned i=0;i<p.tiles;++i){
        unsigned x=i==0?0:i==1?(p.width-p.tw)/2:p.width-p.tw;
        unsigned y=i==0?0:i==1?(p.height-p.th)/2:p.height-p.th;
        D3D12_BOX box{x,y,0,x+p.tw,y+p.th,1};
        to.PlacedFootprint.Offset=p.stride*i;
        cl->CopyTextureRegion(&to,0,0,0,&from,&box);
    }
    transition(cl,src,D3D12_RESOURCE_STATE_COPY_SOURCE,state);return true;
}
void d13_core(Packet &p,ID3D12GraphicsCommandList *cl){
    auto *s=d13_sample(p);if(!s||s->failed)return;
    if(!p.core_initialized||!d13_shape(p.depth.Get(),d13_planes[2])||!d13_shape(p.mv.Get(),d13_planes[3])){
        d13_fail(*s,"core_shape");return;
    }
    bool a=d13_read(cl,p.depth.Get(),s->first[2].Get(),d13_planes[2],D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    bool b=d13_read(cl,p.mv.Get(),s->first[3].Get(),d13_planes[3],D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    s->core_recorded=a&&b;if(!s->core_recorded)d13_fail(*s,"core_readback");
}
bool d13_stage_done(const Stage &s){return s.record&&s.submitted&&s.retired&&s.fence&&s.fence.done();}
bool d13_inputs_done(const Packet &p){
    return !p.bad&&!p.quarantined&&d13_stage_done(p.camera)&&d13_stage_done(p.core)&&d13_stage_done(p.final);
}
void d13_final(Packet &p,ID3D12GraphicsCommandList *cl,ID3D12Resource *target,uint64_t cookie){
    if(!probe_owned_enabled||!p.probe_only||!uav_probe||!cookie||is_bb(cookie))return;
    // Existing replay contract proves target RENDER_TARGET here, after the
    // native HDR replay and HUDless draw. Clone restores the original state.
    if(auto *s=d13_sample(p);s&&!s->failed){
        if(!s->core_recorded||!p.hud_initialized||!d13_shape(target,d13_planes[0])||
           !d13_shape(p.hud.Get(),d13_planes[1])||!p.camera_rb||!p.camera_tex){
            d13_fail(*s,"final_shape_or_core");
        }else if(!clone(cl,target,s->final_color,ow,oh,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_STATE_RENDER_TARGET,false)){
            d13_fail(*s,"final_copy_allocation");
        }else{
            bool a=d13_read(cl,s->final_color.Get(),s->first[0].Get(),d13_planes[0],D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            bool b=d13_read(cl,p.hud.Get(),s->first[1].Get(),d13_planes[1],D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            // Independent initial readback of the actual final target, not just our clone.
            bool source=d13_read(cl,target,s->source_first.Get(),d13_planes[0],D3D12_RESOURCE_STATE_RENDER_TARGET);
            s->final_recorded=a&&b&&source;s->cookie=cookie;
            if(!s->final_recorded)d13_fail(*s,"final_readback");
            log("FG D13_SNAPSHOT generation=%llu packet=%llu resolve=%llu cookie=%llu recording=%llu gameRecording=%llu target=%p ownedFinal=%p ownedHud=%p ownedDepth=%p ownedMV=%p cameraReadback=%p fullColorCopy=%d sampledTiles=3 tileSize=32 ui=NOT_PROVIDED qpc=%lld",
                s->gen,s->packet,s->resolve,cookie,p.final.record,p.final.game_record,target,s->final_color.Get(),p.hud.Get(),p.depth.Get(),p.mv.Get(),p.camera_rb.Get(),s->final_recorded,qpc());
        }
    }
    // For each older sample, wait only by polling already completed stages.
    // Record verification in a later *existing* final list writing the same
    // game source. No GPU wait or extra Execute; no stale Present association.
    for(auto &s:d13_samples){
        if(!s.packet||s.failed||s.reported||s.verify_record||!s.final_recorded||s.gen!=generation||
            s.cookie!=cookie||p.id==s.packet||p.resolve<=s.resolve)continue;
        auto *old=find_packet(s.packet);
        if(!old||!old->d13_pinned||old->bad||old->quarantined){d13_fail(s,"old_packet_invalid");continue;}
        if(!d13_inputs_done(*old))continue;
        auto camera=native<ID3D12Resource>(old->camera_tex.Get());
        std::array<ID3D12Resource*,d13_plane_count> resources={s.final_color.Get(),old->hud.Get(),old->depth.Get(),old->mv.Get(),camera.Get()};
        bool valid=d13_shape(target,d13_planes[0]);
        for(unsigned i=0;i<d13_plane_count;++i)valid=valid&&d13_shape(resources[i],d13_planes[i])&&s.second[i];
        if(!valid){d13_fail(s,"verification_shape");continue;}
        // Record identity before issuing GPU commands; keep the slot pinned
        // even if the later list is reset or submitted more than once.
        s.verify_record=p.final.record;s.verify_packet=p.id;s.verify_resolve=p.resolve;
        bool ok=d13_read(cl,target,s.source_later.Get(),d13_planes[0],D3D12_RESOURCE_STATE_RENDER_TARGET);
        for(unsigned i=0;i<d13_plane_count;++i)
            ok=d13_read(cl,resources[i],s.second[i].Get(),d13_planes[i],i==4?D3D12_RESOURCE_STATE_RENDER_TARGET:D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)&&ok;
        if(!ok)d13_fail(s,"verification_readback");
        log("FG D13_VERIFY_RECORD generation=%llu packet=%llu resolve=%llu cookie=%llu laterPacket=%llu laterResolve=%llu recording=%llu gameRecording=%llu allInitialStagesDone=1 recorded=%d qpc=%lld",
            s.gen,s.packet,s.resolve,s.cookie,s.verify_packet,s.verify_resolve,s.verify_record,p.final.game_record,ok,qpc());
    }
}
void d13_retire(uint64_t record_id){
    if(!probe_owned_enabled)return;
    for(auto &s:d13_samples)if(s.verify_record&&s.verify_record==record_id){
        s.verify_retired=true;
        if(!s.verify_submitted)d13_fail(s,"verify_reset_before_submit");
    }
}
void d13_repeat(uint64_t record_id){
    if(!probe_owned_enabled)return;
    for(auto &s:d13_samples)if(s.packet){
        auto *p=find_packet(s.packet);
        if(s.verify_record&&s.verify_record==record_id)d13_fail(s,"verify_repeated_recording");
        else if(p&&(p->camera.record==record_id||p->core.record==record_id||p->final.record==record_id))d13_fail(s,"sample_repeated_recording");
    }
}
void d13_submitted(uint64_t record_id,uint64_t submit,ID3D12CommandQueue *q,const Fence &f){
    if(!probe_owned_enabled)return;
    for(auto &s:d13_samples)if(s.verify_record&&s.verify_record==record_id&&!s.failed){
        auto *p=find_packet(s.verify_packet);
        if(s.verify_submitted||s.verify_retired||!p||p->bad||p->gen!=s.gen||p->final.record!=record_id||!p->final.submitted||!f){
            d13_fail(s,"verify_submit_invalid");continue;
        }
        s.verify_submitted=true;s.verify_fence=f;
        log("FG D13_VERIFY_SUBMIT generation=%llu packet=%llu resolve=%llu laterPacket=%llu recording=%llu submit=%llu queue=%p fence=%p value=%llu qpc=%lld",
            s.gen,s.packet,s.resolve,s.verify_packet,record_id,submit,q,f.f.Get(),f.value,qpc());
    }
}
struct D13Compare {bool ok=false,equal=false;uint64_t a=0,b=0,bytes=0;};
D13Compare d13_compare(ID3D12Resource *a,ID3D12Resource *b,const D13Plane &p,bool camera=false){
    D13Compare r{};if(!a||!b)return r;
    void *x=nullptr,*y=nullptr;
    D3D12_RANGE ra{0,camera?256u:static_cast<SIZE_T>(p.bytes)},rb{0,static_cast<SIZE_T>(p.bytes)},none{0,0};
    if(FAILED(a->Map(0,&ra,&x)))return r;
    if(FAILED(b->Map(0,&rb,&y))){a->Unmap(0,&none);return r;}
    r.ok=r.equal=true;r.a=r.b=14695981039346656037ull;
    for(unsigned i=0;i<p.tiles;++i)for(unsigned row=0;row<p.th;++row){
        uint64_t off=p.stride*i+uint64_t(row)*256;
        auto *u=static_cast<const unsigned char*>(x)+off,*v=static_cast<const unsigned char*>(y)+off;
        if(std::memcmp(u,v,p.tw*4))r.equal=false;
        for(unsigned j=0;j<p.tw*4;++j){r.a=(r.a^u[j])*1099511628211ull;r.b=(r.b^v[j])*1099511628211ull;}
        r.bytes+=p.tw*4;
    }
    b->Unmap(0,&none);a->Unmap(0,&none);return r;
}
void d13_poll(){
    if(!probe_owned_enabled)return;
    for(auto &s:d13_samples){
        if(!s.packet||s.reported||s.failed)continue;
        if(s.gen!=generation){d13_fail(s,"generation_changed");continue;}
        auto *p=find_packet(s.packet);
        if(!p||p->bad||p->quarantined){d13_fail(s,"sample_packet_invalid");continue;}
        if(!s.verify_submitted||!s.verify_retired||!s.verify_fence.done()||!d13_inputs_done(*p))continue;
        bool all=true;
        for(unsigned i=0;i<d13_plane_count;++i){
            auto r=d13_compare(i==4?p->camera_rb.Get():s.first[i].Get(),s.second[i].Get(),d13_planes[i],i==4);
            all=all&&r.ok&&r.equal;
            log("FG D13_PAYLOAD generation=%llu packet=%llu resolve=%llu laterResolve=%llu plane=%s mapOK=%d equal=%d bytes=%llu first=%016llx second=%016llx qpc=%lld",
                s.gen,s.packet,s.resolve,s.verify_resolve,d13_names[i],r.ok,r.equal,r.bytes,r.a,r.b,qpc());
        }
        auto original=d13_compare(s.source_first.Get(),s.first[0].Get(),d13_planes[0]);
        auto source=d13_compare(s.source_first.Get(),s.source_later.Get(),d13_planes[0]);
        log("FG D13_SOURCE_MATCH generation=%llu packet=%llu resolve=%llu mapOK=%d equal=%d bytes=%llu original=%016llx owned=%016llx qpc=%lld",
            s.gen,s.packet,s.resolve,original.ok,original.equal,original.bytes,original.a,original.b,qpc());
        all=all&&original.ok&&original.equal;
        s.reported=true;
        log("FG D13_COMPLETE generation=%llu packet=%llu resolve=%llu cookie=%llu laterResolve=%llu verificationRecording=%llu verifyFenceDone=1 initialStagesDone=1 payloadSamplesEqual=%d sourceMapOK=%d sourceChanged=%d sourceFirst=%016llx sourceLater=%016llx bytes=%llu sampledOnly=1 strictReady=0 mode=0 qpc=%lld",
            s.gen,s.packet,s.resolve,s.cookie,s.verify_resolve,s.verify_record,all,source.ok,source.ok&&!source.equal,source.a,source.b,source.bytes,qpc());
        if(!all||!source.ok)d13_fail(s,"payload_compare");
    }
}
