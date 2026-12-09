// D4 observation only: independent resource IDs for descriptor matching.
// No new lineage edge, queue wait, tag or FG activation is authorized here.
constexpr GUID probe_view_guid={0xe2b2cdd0,0xad89,0x4c13,{0x85,0x7f,0x91,0x6d,0x4e,0x32,0x9c,0xf1}};
constexpr GUID probe_fence_guid={0x27cab516,0x1114,0x4678,{0x90,0x6a,0x54,0x2a,0x60,0x93,0xbd,0xa4}};
uint64_t probe_view_serial=0,probe_fence_serial=0,probe_attempt=0,probe_execute_serial=0;
constexpr GUID probe_queue_guid={0xb5f41e12,0xef84,0x4b9c,{0xad,0x08,0x81,0xe7,0x42,0x6c,0x7f,0x0a}};
constexpr GUID probe_list_guid={0xece003bf,0x71b1,0x48f6,{0x9d,0xcb,0x23,0x14,0xc6,0xd9,0xb1,0x22}};
uint64_t probe_queue_serial=0,probe_list_serial=0;
constexpr unsigned probe_record_limit=16384,probe_sync_limit=100000,probe_execute_limit=100000;
bool probe_record_capped=false,probe_sync_capped=false,probe_execute_capped=false;
std::array<uint64_t,3> probe_view_bb{};
std::unordered_map<SIZE_T,ProbeView> probe_views;
std::unordered_map<uintptr_t,ProbeRoot> probe_roots;
std::vector<uint64_t> probe_final_cookies;
unsigned probe_submit_logs=0,probe_sync_logs=0;
bool probe_view_overflow=false;
std::atomic<bool> fg800_read_hooks_failed{false};
thread_local bool probe_internal_signal=false;
uint64_t probe_private_id(ID3D12Object *o,const GUID &key,uint64_t &serial){
    if(!o)return 0;uint64_t id=0;UINT size=sizeof(id);
    if(SUCCEEDED(o->GetPrivateData(key,&size,&id))&&size==sizeof(id)&&id)return id;
    id=++serial;return SUCCEEDED(o->SetPrivateData(key,sizeof(id),&id))?id:0;
}
uint64_t probe_queue_identity(ID3D12CommandQueue *q){return probe_private_id(q,probe_queue_guid,probe_queue_serial);}
void probe_record_open(ID3D12GraphicsCommandList *cl,unsigned origin){
    auto &r=record(cl);
    r.probe_lifetime=probe_private_id(cl,probe_list_guid,probe_list_serial);
    // Do not repair or bless existing strict metadata on an object address reuse.
    r.probe_open_seen=r.probe_lifetime&&r.ops.empty()&&r.final_writes.empty()&&!r.submitted;
    r.probe_close_seen=false;r.probe_closed_ops=0;r.probe_closed_writes=0;r.probe_origin=origin;
}
HRESULT STDMETHODCALLTYPE probe_close(ID3D12GraphicsCommandList *cl){
    auto fn=original<decltype(&probe_close)>(cl,9);
    FreezeBoundary call(AZFT_NATIVE_CLOSE,nullptr,cl);
    auto hr=fn(cl);call.finish(hr);
    if(SUCCEEDED(hr)){
        std::lock_guard<MetadataMutex> g(lock);auto &r=record(cl);
        auto id=probe_private_id(cl,probe_list_guid,probe_list_serial);
        if(!r.probe_lifetime||r.probe_lifetime!=id)r.probe_open_seen=false;
        r.probe_lifetime=id;r.probe_close_seen=id!=0;r.probe_closed_ops=r.ops.size();r.probe_closed_writes=r.final_writes.size();
    }return hr;
}
HRESULT STDMETHODCALLTYPE probe_create_list(ID3D12Device *d,UINT node,D3D12_COMMAND_LIST_TYPE type,ID3D12CommandAllocator *alloc,ID3D12PipelineState *p,REFIID iid,void **out){
    auto fn=original<decltype(&probe_create_list)>(d,12);auto hr=fn(d,node,type,alloc,p,iid,out);
    if(SUCCEEDED(hr)&&type==D3D12_COMMAND_LIST_TYPE_DIRECT&&out&&*out){
        ComPtr<ID3D12GraphicsCommandList> cl;
        if(SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&cl)))&&cl){
            std::lock_guard<MetadataMutex> g(lock);probe_record_open(cl.Get(),1);
        }
    }return hr;
}
struct ProbePendingFence{uint64_t execute=0,submit=0,gen=0,queue=0,id=0;Fence fence;};
std::vector<ProbePendingFence> probe_pending_fences;
bool probe_fence_capped=false;
void probe_poll_fences(){
    for(auto it=probe_pending_fences.begin();it!=probe_pending_fences.end();){
        auto completed=it->fence.f->GetCompletedValue();
        if(completed==UINT64_MAX||completed>=it->fence.value){
            log("FG D5_FENCE_DONE execute=%llu submit=%llu generation=%llu queueId=%llu fenceId=%llu target=%llu completed=%llu deviceRemoved=%d qpc=%lld",
                it->execute,it->submit,it->gen,it->queue,it->id,it->fence.value,completed,completed==UINT64_MAX,qpc());
            it=probe_pending_fences.erase(it);
        }else ++it;
    }
}
void probe_track_fence(uint64_t exec,uint64_t sub,uint64_t gen,ID3D12CommandQueue *q,const Fence &f){
    if(!exec)return;
    probe_poll_fences();auto qid=probe_queue_identity(q);
    auto fid=f.f?probe_private_id(f.f.Get(),probe_fence_guid,probe_fence_serial):0;
    log("FG D5_FENCE execute=%llu submit=%llu generation=%llu queueId=%llu fenceId=%llu target=%llu signalOK=%d qpc=%lld",
        exec,sub,gen,qid,fid,f.value,bool(f),qpc());
    if(!f||!fid||!qid)return;
    // Only our existing private submission fence is retained, never a game buffer/queue.
    if(probe_pending_fences.size()>=256){
        if(!probe_fence_capped)log("FG D5_LIMIT kind=pending_fence max=256 generation=%llu qpc=%lld",generation,qpc());
        probe_fence_capped=true;return;
    }
    probe_pending_fences.push_back({exec,sub,gen,qid,fid,f});
    probe_poll_fences();
}
uint64_t probe_view_identity(ID3D12Resource *r){
    return r&&rgb10_geometry(r->GetDesc())?probe_private_id(r,probe_view_guid,probe_view_serial):0;
}
ProbeView probe_get_view(SIZE_T cpu){
    auto it=probe_views.find(cpu);return it==probe_views.end()?ProbeView{}:it->second;
}
void probe_set_view(SIZE_T cpu,ProbeView v){
    if(!cpu)return;
    if(!v.identity){probe_views.erase(cpu);return;}
    if(probe_views.size()>=32768&&!probe_views.count(cpu)){probe_view_overflow=true;return;}
    probe_views[cpu]=v;
}
void probe_track_source(uint64_t cookie){
    if(!cookie||std::find(probe_final_cookies.begin(),probe_final_cookies.end(),cookie)!=probe_final_cookies.end())return;
    if(probe_final_cookies.size()<64)probe_final_cookies.push_back(cookie);
    else {static bool reported=false;if(!reported)log("FG D6_LIMIT kind=source_registry max=64 generation=%llu qpc=%lld",generation,qpc());reported=true;}
}
void probe_note_final(uint64_t cookie,uint64_t view,uint64_t resolve,uint64_t packet){
    probe_track_source(cookie);
    log("FG TRANSFER_FINAL resolve=%llu packet=%llu generation=%llu cookie=%llu viewIdentity=%llu qpc=%lld",resolve,packet,generation,cookie,view,qpc());
}
bool probe_is_final(uint64_t c){return c&&std::find(probe_final_cookies.begin(),probe_final_cookies.end(),c)!=probe_final_cookies.end();}
bool probe_is_view_bb(uint64_t c){return c&&std::find(probe_view_bb.begin(),probe_view_bb.end(),c)!=probe_view_bb.end();}
void probe_copy_views(ID3D12Device *d,UINT nd,const D3D12_CPU_DESCRIPTOR_HANDLE *ds,const UINT *dn,UINT ns,const D3D12_CPU_DESCRIPTOR_HANDLE *ss,const UINT *sn){
    // Snapshot source descriptors before updating the destination map.
    if(!ds||!ss)return;UINT inc=d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    uint64_t dest_count=0,source_count=0;
    for(UINT i=0;i<nd;++i)dest_count+=dn?dn[i]:1;
    for(UINT i=0;i<ns;++i)source_count+=sn?sn[i]:1;
    if(dest_count>65536||source_count>65536){probe_views.clear();probe_view_overflow=true;return;}
    std::vector<ProbeView> values;values.reserve((size_t)source_count);
    for(UINT i=0;i<ns;++i)for(UINT j=0;j<(sn?sn[i]:1);++j)values.push_back(probe_get_view(ss[i].ptr+SIZE_T(j)*inc));
    size_t k=0;for(UINT i=0;i<nd;++i)for(UINT j=0;j<(dn?dn[i]:1);++j,++k)
        probe_set_view(ds[i].ptr+SIZE_T(j)*inc,k<values.size()?values[k]:ProbeView{});
}
void STDMETHODCALLTYPE probe_srv(ID3D12Device *d,ID3D12Resource *r,const D3D12_SHADER_RESOURCE_VIEW_DESC *v,D3D12_CPU_DESCRIPTOR_HANDLE h){
    auto fn=original<decltype(&probe_srv)>(d,18);fn(d,r,v,h);
    std::lock_guard<MetadataMutex> g(lock);
    auto id=probe_view_identity(r);
    probe_set_view(h.ptr,{id,1,v?(unsigned)v->Format:(id?(unsigned)r->GetDesc().Format:0)});
}
void STDMETHODCALLTYPE probe_uav(ID3D12Device *d,ID3D12Resource *r,ID3D12Resource *counter,const D3D12_UNORDERED_ACCESS_VIEW_DESC *v,D3D12_CPU_DESCRIPTOR_HANDLE h){
    auto fn=original<decltype(&probe_uav)>(d,19);fn(d,r,counter,v,h);
    std::lock_guard<MetadataMutex> g(lock);
    auto id=probe_view_identity(r);
    probe_set_view(h.ptr,{id,2,v?(unsigned)v->Format:(id?(unsigned)r->GetDesc().Format:0)});
}
void STDMETHODCALLTYPE probe_cbv(ID3D12Device *d,const D3D12_CONSTANT_BUFFER_VIEW_DESC *v,D3D12_CPU_DESCRIPTOR_HANDLE h){
    auto fn=original<decltype(&probe_cbv)>(d,17);fn(d,v,h);
    std::lock_guard<MetadataMutex> g(lock);probe_views.erase(h.ptr);
}
HRESULT STDMETHODCALLTYPE probe_heap(ID3D12Device *d,const D3D12_DESCRIPTOR_HEAP_DESC *desc,REFIID iid,void **out){
    auto fn=original<decltype(&probe_heap)>(d,14);auto hr=fn(d,desc,iid,out);
    if(SUCCEEDED(hr)&&desc&&desc->Type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV&&out&&*out){
        ComPtr<ID3D12DescriptorHeap> h;if(SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&h)))&&h){
            auto start=h->GetCPUDescriptorHandleForHeapStart().ptr;auto inc=d->GetDescriptorHandleIncrementSize(desc->Type);
            std::lock_guard<MetadataMutex> g(lock);
            // Drop tracked slots in a newly allocated/reused heap address range.
            uint64_t bytes=uint64_t(desc->NumDescriptors)*inc;
            for(auto it=probe_views.begin();it!=probe_views.end();){
                if(it->first>=start&&uint64_t(it->first-start)<bytes)it=probe_views.erase(it);else ++it;
            }
        }
    }return hr;
}
template<class Desc> void probe_parse_root(ProbeRoot &r,const Desc &d){
    r.complete=true;
    if(d.NumParameters>64)r.complete=false;
    for(UINT i=0;i<d.NumParameters&&i<64;++i){
        auto &p=d.pParameters[i];if(p.ParameterType!=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE)continue;
        uint64_t offset=0;
        for(UINT j=0;j<p.DescriptorTable.NumDescriptorRanges;++j){
            auto &v=p.DescriptorTable.pDescriptorRanges[j];
            if(v.OffsetInDescriptorsFromTableStart!=D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND)offset=v.OffsetInDescriptorsFromTableStart;
            if(v.RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SRV||v.RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_UAV){
                if(r.ranges.size()>=128||offset>UINT_MAX){r.complete=false;break;}
                r.ranges.push_back({i,v.RangeType==D3D12_DESCRIPTOR_RANGE_TYPE_SRV?1u:2u,v.BaseShaderRegister,v.RegisterSpace,(unsigned)offset,v.NumDescriptors});
            }
            if(v.NumDescriptors==UINT_MAX){r.complete=false;break;}offset+=v.NumDescriptors;
        }
    }
}
constexpr GUID kProbeRootLifeGuid={0x8a3d5c11,0x42e7,0x4b9f,{0x91,0x24,0x6e,0x0c,0x55,0x7a,0xd3,0x22}};
std::atomic<uint64_t> dead_probe_roots_count{0};
uint64_t last_swept_probe_roots=0;
std::unordered_map<uintptr_t,std::shared_ptr<std::atomic<bool>>> probe_root_alive;
void sweep_dead_probe_roots(){
    uint64_t cur=dead_probe_roots_count.load(std::memory_order_relaxed);
    if(cur==last_swept_probe_roots)return;
    last_swept_probe_roots=cur;
    for(auto it=probe_root_alive.begin();it!=probe_root_alive.end();){
        if(it->second&&!it->second->load(std::memory_order_acquire)){
            probe_roots.erase(it->first);
            it=probe_root_alive.erase(it);
        }else ++it;
    }
}
HRESULT STDMETHODCALLTYPE probe_root(ID3D12Device *d,UINT node,const void *blob,SIZE_T size,REFIID iid,void **out){
    auto fn=original<decltype(&probe_root)>(d,16);auto hr=fn(d,node,blob,size,iid,out);
    if(SUCCEEDED(hr)&&out&&*out&&blob&&size){
        ComPtr<ID3D12RootSignature> root;ComPtr<ID3D12VersionedRootSignatureDeserializer> parser;
        if(SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&root)))&&root){
            ProbeRoot info;
            if(SUCCEEDED(D3D12CreateVersionedRootSignatureDeserializer(blob,size,IID_PPV_ARGS(&parser)))&&parser){
                auto v=parser->GetUnconvertedRootSignatureDesc();
                if(v&&v->Version==D3D_ROOT_SIGNATURE_VERSION_1_0)probe_parse_root(info,v->Desc_1_0);
                else if(v&&v->Version==D3D_ROOT_SIGNATURE_VERSION_1_1)probe_parse_root(info,v->Desc_1_1);
            }
            auto alive=attach_life_sentinel(root.Get(),kProbeRootLifeGuid,&dead_probe_roots_count);
            std::lock_guard<MetadataMutex> g(lock);
            sweep_dead_probe_roots();
            uintptr_t key=reinterpret_cast<uintptr_t>(root.Get());
            if(probe_roots.size()<4096||probe_roots.count(key)){
                probe_roots[key]=std::move(info);
                if(alive)probe_root_alive[key]=std::move(alive);
            }
        }
    }return hr;
}
void STDMETHODCALLTYPE probe_pso(ID3D12GraphicsCommandList *cl,ID3D12PipelineState *p){
    auto fn=original<decltype(&probe_pso)>(cl,25);
    {std::lock_guard<MetadataMutex> g(lock);record(cl).probe.pso=reinterpret_cast<uintptr_t>(p);}fn(cl,p);
}
void STDMETHODCALLTYPE probe_heaps(ID3D12GraphicsCommandList *cl,UINT n,ID3D12DescriptorHeap *const *hs){
    auto fn=original<decltype(&probe_heaps)>(cl,28);
    ProbeHeap heap;
    for(UINT i=0;hs&&i<n;++i)if(hs[i]){
        auto d=hs[i]->GetDesc();
        if(d.Type==D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV&&(d.Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)&&device){
            heap={hs[i]->GetCPUDescriptorHandleForHeapStart().ptr,hs[i]->GetGPUDescriptorHandleForHeapStart().ptr,d.NumDescriptors,device->GetDescriptorHandleIncrementSize(d.Type)};
        }
    }
    {std::lock_guard<MetadataMutex> g(lock);auto &p=record(cl).probe;
     if(p.heap.cpu!=heap.cpu||p.heap.gpu!=heap.gpu||p.heap.count!=heap.count||p.heap.inc!=heap.inc){p.graphics={};p.compute={};}p.heap=heap;}
    fn(cl,n,hs);
}
void STDMETHODCALLTYPE probe_groot(ID3D12GraphicsCommandList *cl,ID3D12RootSignature *root){
    auto fn=original<decltype(&probe_groot)>(cl,30);
    {std::lock_guard<MetadataMutex> g(lock);auto &p=record(cl).probe;auto id=reinterpret_cast<uintptr_t>(root);if(p.graphics_root!=id)p.graphics={};p.graphics_root=id;}fn(cl,root);
}
void STDMETHODCALLTYPE probe_croot(ID3D12GraphicsCommandList *cl,ID3D12RootSignature *root){
    auto fn=original<decltype(&probe_croot)>(cl,29);
    {std::lock_guard<MetadataMutex> g(lock);auto &p=record(cl).probe;auto id=reinterpret_cast<uintptr_t>(root);if(p.compute_root!=id)p.compute={};p.compute_root=id;}fn(cl,root);
}
void STDMETHODCALLTYPE probe_gtable(ID3D12GraphicsCommandList *cl,UINT i,D3D12_GPU_DESCRIPTOR_HANDLE h){
    auto fn=original<decltype(&probe_gtable)>(cl,32);
    {std::lock_guard<MetadataMutex> g(lock);auto &p=record(cl).probe;if(i<p.graphics.size())p.graphics[i]=h.ptr;}fn(cl,i,h);
}
void STDMETHODCALLTYPE probe_ctable(ID3D12GraphicsCommandList *cl,UINT i,D3D12_GPU_DESCRIPTOR_HANDLE h){
    auto fn=original<decltype(&probe_ctable)>(cl,31);
    {std::lock_guard<MetadataMutex> g(lock);auto &p=record(cl).probe;if(i<p.compute.size())p.compute[i]=h.ptr;}fn(cl,i,h);
}
void probe_work(Record &r,const char *method,uint64_t dst,bool compute,unsigned a,unsigned b,unsigned c){
    if(!uav_probe||r.work.size()>=64)return;
    const auto &p=r.probe;const auto &h=p.heap;
    const auto &tables=compute?p.compute:p.graphics;
    ProbeWork w;w.method=method;w.dst=dst;w.pso=p.pso;w.root=compute?p.compute_root:p.graphics_root;w.a=a;w.b=b;w.c=c;w.ordinal=(unsigned)r.ops.size();
    auto root=probe_roots.find(w.root);w.root_known=root!=probe_roots.end()&&root->second.complete;
    unsigned scanned=0;
    auto scan=[&](unsigned slot,unsigned kind,unsigned reg,unsigned space,unsigned offset,unsigned count){
        if(slot>=tables.size()||!tables[slot]||!h.inc||!h.gpu||tables[slot]<h.gpu)return;
        auto delta=tables[slot]-h.gpu;if(delta%h.inc)return;
        uint64_t index=delta/h.inc+offset;
        if(index>=h.count)return;
        unsigned limit=(unsigned)std::min<uint64_t>(std::min<uint64_t>(count,64),h.count-index);
        if(limit<count)w.truncated=true;
        for(unsigned j=0;j<limit;++j){
            if(scanned>=256){w.truncated=true;break;}++scanned;
            SIZE_T cpu=h.cpu+SIZE_T(index+j)*h.inc;uint64_t gpu=h.gpu+(index+j)*h.inc;
            auto v=probe_get_view(cpu);
            // Keep untracked slots too: reused lists can see descriptor updates.
            if(w.bindings.size()<256)w.bindings.push_back({cpu,gpu,slot,kind,reg+j,space,v});
        }
    };
    if(root!=probe_roots.end()){
        for(auto &v:root->second.ranges)scan(v.root,v.kind,v.reg,v.space,v.offset,v.count);
        if(!root->second.complete)w.truncated=true;
    }else{
        // No guessed register layout: report table base only.
        for(unsigned i=0;i<tables.size();++i)if(tables[i])scan(i,0,0,0,0,1);
        w.truncated=true;
    }
    if(compute){
        bool candidate=false;
        for(auto &v:w.bindings)if(v.at_record.kind==2&&probe_is_view_bb(v.at_record.identity)){candidate=true;break;}
        if(!candidate)return;
    }
    r.work.push_back(std::move(w));
}
void STDMETHODCALLTYPE probe_dispatch(ID3D12GraphicsCommandList *cl,UINT a,UINT b,UINT c){
    auto fn=original<decltype(&probe_dispatch)>(cl,14);
    {std::lock_guard<MetadataMutex> g(lock);if(transition_trace||fg800_opt_in.load())++record(cl).audit_dispatch;if(uav_probe&&!probe_light_observe)probe_work(record(cl),"Dispatch",0,true,a,b,c);}fn(cl,a,b,c);
}
void STDMETHODCALLTYPE probe_indirect(ID3D12GraphicsCommandList *cl,ID3D12CommandSignature *sig,UINT count,ID3D12Resource *args,UINT64 argOffset,ID3D12Resource *counts,UINT64 countOffset){
    auto fn=original<decltype(&probe_indirect)>(cl,59);
    {std::lock_guard<MetadataMutex> g(lock);if(transition_trace||fg800_opt_in.load())++record(cl).audit_indirect;}
    fn(cl,sig,count,args,argOffset,counts,countOffset);
}
uint64_t probe_log_record(ID3D12CommandQueue *q,ID3D12CommandList *cl,const Record &r,UINT list_index,uint64_t planned_submit,bool repeat,bool strict_record,uint64_t exec){
    const bool detail=azplay::detail(owned_play_compact,probe_submit_logs,probe_record_limit);
    if(!azplay::observe(owned_play_mode,probe_submit_logs,probe_record_limit)){
        if(!probe_record_capped)log("FG D5_LIMIT kind=record max=%u generation=%llu qpc=%lld",probe_record_limit,generation,qpc());
        probe_record_capped=true;return 0;
    }
    bool relevant=!r.work.empty()||!r.final_writes.empty();
    for(auto &o:r.ops)if(is_bb(o.dst)||probe_is_final(o.dst)||probe_is_final(o.src)){relevant=true;break;}
    if(!relevant)return 0;
    if(detail)++probe_submit_logs;uint64_t attempt=detail?++probe_attempt:0,live=0;
    if(probe_live_list_read_enabled){
        // Read only: a stale object's address cannot be blessed at submission.
        UINT sz=sizeof(live);
        if(!cl||FAILED(cl->GetPrivateData(probe_list_guid,&sz,&live))||sz!=sizeof(live))live=0;
        if(detail)log("FG D6_LIST attempt=%llu execute=%llu recording=%llu generation=%llu liveLifetimeId=%llu recordedLifetimeId=%llu lifetimeMatch=%d origin=%u openSeen=%d closeSeen=%d ops=%zu closedOps=%zu finalWrites=%zu closedFinalWrites=%zu overflow=%d qpc=%lld",
            attempt,exec,r.id,generation,live,r.probe_lifetime,live&&live==r.probe_lifetime,r.probe_origin,r.probe_open_seen,r.probe_close_seen,r.ops.size(),r.probe_closed_ops,r.final_writes.size(),r.probe_closed_writes,r.probe_final_overflow,qpc());
    }
    if(!detail)return live;
    for(auto &m:r.final_writes)
        log("FG D6_FINAL_EXECUTE attempt=%llu execute=%llu recording=%llu generation=%llu recordGeneration=%llu resolve=%llu gameRecording=%llu cookie=%llu packet=%llu afterOp=%u routed=%d missing=%u repeatOrUnknown=%d qpc=%lld",
            attempt,exec,r.id,generation,m.gen,m.resolve,m.game_record,m.cookie,m.packet,m.ordinal,m.routed,m.missing,repeat,qpc());
    log("FG TRANSFER_RECORD attempt=%llu execute=%llu recording=%llu plannedSubmit=%llu queue=%p listIndex=%u generation=%llu known=%d repeatedOrUnknown=%d strictRecord=%d ops=%zu work=%zu descriptorOverflow=%d lifetimeId=%llu openSeen=%d closeSeen=%d closedOps=%zu qpc=%lld",
        attempt,exec,r.id,strict_record?planned_submit:0,q,list_index,generation,r.known,repeat,strict_record,r.ops.size(),r.work.size(),probe_view_overflow,r.probe_lifetime,r.probe_open_seen,r.probe_close_seen,r.probe_closed_ops,qpc());
    unsigned ordinal=0;
    for(auto &o:r.ops){
        ++ordinal;
        if(!is_bb(o.dst)&&!probe_is_final(o.dst)&&!probe_is_final(o.src))continue;
        log("FG TRANSFER_OP attempt=%llu recording=%llu ordinal=%u kind=%u method=%s dstCookie=%llu srcCookie=%llu packet=%llu a=%u b=%u c=%u qpc=%lld",
            attempt,r.id,ordinal,(unsigned)o.kind,o.reason?o.reason:"unknown",o.dst,o.src,o.packet,o.a,o.b,o.c,qpc());
    }
    for(auto &w:r.work){
        log("FG TRANSFER_WORK attempt=%llu recording=%llu ordinal=%u method=%s dstCookie=%llu pso=%p root=%p rootKnown=%d truncated=%d slots=%zu argc=%u,%u,%u shaderAccessProven=0 qpc=%lld",
            attempt,r.id,w.ordinal,w.method,w.dst,reinterpret_cast<void*>(w.pso),reinterpret_cast<void*>(w.root),w.root_known,w.truncated,w.bindings.size(),w.a,w.b,w.c,qpc());
        for(auto &b:w.bindings){
            auto current=probe_get_view(b.cpu);
            if(!b.at_record.identity&&!current.identity)continue;
            log("FG TRANSFER_BIND attempt=%llu recording=%llu ordinal=%u rootParam=%u rangeKind=%u reg=%u space=%u cpu=%p gpu=%llu recordIdentity=%llu submitIdentity=%llu recordView=%u submitView=%u submitFormat=%u boundOnly=1",
                attempt,r.id,w.ordinal,b.root,b.kind,b.reg,b.space,reinterpret_cast<void*>(b.cpu),b.gpu,b.at_record.identity,current.identity,b.at_record.kind,current.kind,current.format);
        }
    }
    return live;
}
// D9 shadow: consumes existing observed facts only. Never feeds strict lineage,
// SDK inputs, token allocation, queue dependencies or the FG enable decision.
bool submitted_input_ready(ID3D12CommandQueue *q,const Fence &f,ID3D12CommandQueue *producer);
azfg::FrameContract d9_contract;
bool d9_running=false;
bool d9_unknown_final_gap=false;
uint64_t d9_generation=0;
struct D9CopyFence {uint64_t execute=0,submit=0,gen=0;Fence fence;};
std::array<D9CopyFence,8> d9_copy_fences{};
unsigned d9_copy_cursor=0;
void d9_begin_epoch(){
    static unsigned epoch_logs=0;
    if(transition_trace&&epoch_logs++<32)log("FG LINK_EPOCH generation=%llu oldGeneration=%llu wasRunning=%d qpc=%lld",generation,d9_generation,d9_running,qpc());
    d9_contract.reset();d9_contract.generation(generation);
    d9_copy_fences={};d9_copy_cursor=0;d9_generation=generation;d9_running=true;
    d9_unknown_final_gap=false;
}
bool d9_window(bool observe){
    if(!probe_contract_enabled)return false;
    if(!runtime_capture_enabled())observe=false;
    if(!observe){
        if(d9_running){if(transition_trace)log("FG LINK_RESET generation=%llu runtime=%d qpc=%lld",generation,runtime_capture_enabled(),qpc());d9_contract.reset();d9_copy_fences={};d9_running=false;d9_unknown_final_gap=false;}
        return false;
    }
    if(!d9_running||d9_generation!=generation)d9_begin_epoch();
    if(!owned_play_mode&&(probe_record_capped||probe_sync_capped||probe_execute_capped))d9_contract.gap();
    return true;
}
void d9_remember_copy(uint64_t exec,uint64_t sub,uint64_t gen,const Fence &f){
    d9_copy_fences[d9_copy_cursor++%d9_copy_fences.size()]={exec,sub,gen,f};
}
bool d9_record(const Record &r,uint64_t live,ID3D12CommandQueue *q,uint64_t qid,uint64_t sub,uint64_t exec,bool repeat,UINT list_count){
    if(!qid){d9_contract.gap();return false;}
    const bool lifetime=live&&live==r.probe_lifetime&&r.probe_open_seen&&r.probe_close_seen&&
        r.probe_closed_ops==r.ops.size()&&r.probe_closed_writes==r.final_writes.size()&&!r.probe_final_overflow;
    // FH2's 800p path reads the managed buffer into a separate texture and
    // restores RTV state. Preserve only this observed single-list sequence.
    if(fg800_opt_in.load()&&!fg800_read_hooks_failed.load()&&q==present_queue.Get()&&list_count==1&&
       lifetime&&!repeat&&r.known&&r.probe_origin==2&&r.ops.size()==2&&r.work.empty()&&r.final_writes.empty()&&
       !r.audit_draws&&!r.audit_dispatch&&!r.audit_indirect&&!r.audit_bundle&&r.audit_copy==1&&
       r.audit_copy_kind==2&&r.audit_read_distinct&&r.audit_read_ordinal==1&&!r.audit_copy_dst&&
       r.audit_copy_src_type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX&&r.audit_copy_dst_type==D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX){
        const auto matches_transition=[&](const Op &op,D3D12_RESOURCE_STATES before){
            return op.kind==invalid&&op.reason&&!std::strcmp(op.reason,"Transition")&&
                op.dst==r.audit_copy_src&&op.a==unsigned(before)&&op.b==D3D12_RESOURCE_STATE_RENDER_TARGET&&
                op.c==D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES&&op.flags==D3D12_RESOURCE_BARRIER_FLAG_NONE;
        };
        if(is_bb(r.audit_copy_src)&&matches_transition(r.ops[0],D3D12_RESOURCE_STATE_COMMON)&&
           matches_transition(r.ops[1],D3D12_RESOURCE_STATE_COPY_SOURCE)&&
           d9_contract.read_to_render_target(r.audit_copy_src,qid,sub)){
            static unsigned kept_reads=0;
            if(transition_trace&&kept_reads++<32)
                log("FG LINK_READ generation=%llu execute=%llu submit=%llu dst=%llu qpc=%lld",generation,exec,sub,r.audit_copy_src,qpc());
            return false; // No new copy edge or fence lookup entry.
        }
    }
    // Invalidate before native Execute, including unknown/untagged writes.
    for(auto &o:r.ops){
        if(is_bb(o.dst)){
            static unsigned invalidation_logs=0;
            if(transition_trace&&d9_contract.has_copy(o.dst)&&invalidation_logs++<32){
                log("FG LINK_INVALIDATE generation=%llu execute=%llu record=%llu dst=%llu method=%s kind=%u before=%u after=%u subresource=%u ops=%zu work=%zu lifetime=%llu origin=%u open=%d close=%d draws=%u dispatches=%u indirect=%u bundles=%u copies=%u copyKind=%u copySrc=%llu copyDst=%llu srcType=%u dstType=%u qpc=%lld",generation,exec,r.id,o.dst,o.reason?o.reason:"unknown",unsigned(o.kind),o.a,o.b,o.c,r.ops.size(),r.work.size(),live,r.probe_origin,r.probe_open_seen,r.probe_close_seen,r.audit_draws,r.audit_dispatch,r.audit_indirect,r.audit_bundle,r.audit_copy,r.audit_copy_kind,r.audit_copy_src,r.audit_copy_dst,r.audit_copy_src_type,r.audit_copy_dst_type,qpc());
                for(size_t ordinal=0;ordinal<r.ops.size()&&ordinal<64;++ordinal){const auto &v=r.ops[ordinal];
                    log("FG LINK_WRITE_OP generation=%llu execute=%llu record=%llu ordinal=%zu dst=%llu kind=%u method=%s a=%u b=%u c=%u qpc=%lld",generation,exec,r.id,ordinal,v.dst,unsigned(v.kind),v.reason?v.reason:"unknown",v.a,v.b,v.c,qpc());
                }
            }
            d9_contract.invalidate_destination(o.dst);
        }
        if(probe_is_final(o.dst)&&!is_bb(o.dst))d9_contract.write(o.dst,{});
    }
    for(auto &m:r.final_writes){
        if(!m.cookie){
            if(!d9_contract.capped())d9_unknown_final_gap=true;
            d9_contract.gap();continue;
        }
        if(is_bb(m.cookie)){d9_contract.invalidate_destination(m.cookie);continue;}
        d9_contract.write(m.cookie,{});
        if(!lifetime||repeat||!m.packet||m.gen!=generation||!m.routed||m.missing||!m.ordinal||m.ordinal>r.ops.size())continue;
        unsigned count=0;for(auto &x:r.final_writes)if(x.cookie==m.cookie)++count;
        auto &op=r.ops[m.ordinal-1];
        bool last=true;for(size_t i=m.ordinal;i<r.ops.size();++i)if(r.ops[i].dst==m.cookie)last=false;
        auto *packet=find_packet(m.packet);
        if(count!=1||!last||op.kind!=final||op.dst!=m.cookie||op.packet!=m.packet||
           !packet||packet->bad||!packet->probe_only||packet->gen!=generation||
           packet->resolve!=m.resolve||packet->final.record!=r.id||packet->final.game_record!=m.game_record)continue;
        azfg::Version v{};v.packet=m.packet;v.resolve=m.resolve;v.record=r.id;v.game_record=m.game_record;
        v.queue=qid;v.submit=sub;v.execute=exec;d9_contract.write(m.cookie,v);
    }
    if(q!=present_queue.Get())return false;
    // Only the independently observed reusable COMMON->COPY_DEST +
    // full CopyResource list, not a general relaxed repeat policy.
    bool exact=false;
    if(lifetime&&r.probe_origin==1&&r.ops.size()==2&&r.work.empty()&&r.final_writes.empty()&&list_count==1){
        auto &b=r.ops[0];auto &o=r.ops[1];
        exact=b.kind==invalid&&b.reason&&!std::strcmp(b.reason,"Transition")&&b.dst==o.dst&&
            b.a==D3D12_RESOURCE_STATE_COMMON&&b.b==D3D12_RESOURCE_STATE_COPY_DEST&&b.c==D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES&&
            o.kind==probe_full_copy&&o.reason&&!std::strcmp(o.reason,"CopyResource")&&is_bb(o.dst)&&probe_is_final(o.src)&&o.src!=o.dst;
    }
    for(auto &o:r.ops)if(is_bb(o.dst)&&(o.kind==probe_full_copy||o.kind==probe_other_copy||o.kind==copy)){
        azfg::Transfer c{};c.src=o.src;c.dst=o.dst;c.queue=qid;
        if(exact){c.record=r.id;c.lifetime=live;c.submit=sub;c.execute=exec;}
        // Explain why a destination copy was accepted or rejected without
        // changing the ownership contract or its fence requirements.
        static unsigned copy_diagnostics=0;
        const bool diagnostic=transition_trace&&copy_diagnostics<128;
        if(diagnostic){
            ++copy_diagnostics;
            log("FG COPY_DIAGNOSTIC generation=%llu execute=%llu submit=%llu listCount=%u record=%llu origin=%u live=%llu recorded=%llu open=%d close=%d ops=%zu closedOps=%zu work=%zu writes=%zu closedWrites=%zu overflow=%d repeated=%d method=%s kind=%u src=%llu dst=%llu sourceKnown=%d lifetime=%d exact=%d qpc=%lld",
                generation,exec,sub,list_count,r.id,r.probe_origin,live,r.probe_lifetime,r.probe_open_seen,r.probe_close_seen,r.ops.size(),r.probe_closed_ops,r.work.size(),r.final_writes.size(),r.probe_closed_writes,r.probe_final_overflow,repeat,o.reason?o.reason:"unknown",unsigned(o.kind),o.src,o.dst,probe_is_final(o.src),lifetime,exact,qpc());
        }
        d9_contract.copy(c,qpc());
        if(diagnostic)log("FG COPY_TRACKED dst=%llu submit=%llu tracked=%d capped=%d qpc=%lld",c.dst,c.submit,d9_contract.has_copy(c.dst),d9_contract.capped(),qpc());
    }
    return exact;
}
azfg::Transfer d9_present(uint64_t call,unsigned index,uint64_t dst,uint64_t qid){
    const auto cut=qpc();
    auto d=d9_contract.take(dst,qid,cut);
    Fence f;
    for(auto &x:d9_copy_fences)if(x.gen==generation&&x.execute==d.copy.execute&&x.submit==d.copy.submit){f=x.fence;x={};break;}
    auto *p=d.candidate?find_packet(d.source.packet):nullptr;
    bool packetOK=p&&p->probe_only&&!p->bad&&!p->quarantined&&p->gen==generation&&
        p->resolve==d.source.resolve&&p->final.record==d.source.record&&p->final.game_record==d.source.game_record;
    bool copyDone=f&&f.done();
    bool cameraDone=packetOK&&p->camera.submitted&&p->camera.fence.done();
    bool coreDone=packetOK&&p->core.submitted&&p->core.fence.done();
    bool finalDone=packetOK&&p->final.submitted&&p->final.fence.done();
    bool retired=packetOK&&p->camera.retired&&p->core.retired&&p->final.retired;
    bool resources=packetOK&&p->camera_rb&&p->depth&&p->mv&&p->hud;
    bool candidate=d.candidate&&packetOK&&bool(f);
    // Compact play logs normally suppress D9_PRESENT. Keep a bounded,
    // observation-only explanation when transition diagnostics are enabled.
    static unsigned transfer_diagnostics=0;
    if(transition_trace&&owned_play_compact&&transfer_diagnostics<128){
        ++transfer_diagnostics;
        log("FG LINK_DIAGNOSTIC call=%llu generation=%llu dst=%llu copyDst=%llu copyQueue=%llu presentQueue=%llu copyEnd=%llu cut=%llu copyFence=%d contractCapped=%d candidate=%d reason=%s qpc=%lld",
            call,generation,dst,d.copy.dst,d.copy.queue,qid,d.copy.end,(uint64_t)cut,bool(f),d9_contract.capped(),d.candidate,d.reason,cut);
    }
    bool policyReady=candidate&&cameraDone&&p->core.submitted&&p->final.submitted&&retired&&resources&&
        submitted_input_ready(present_queue.Get(),p->core.fence,p->core.queue)&&
        submitted_input_ready(present_queue.Get(),p->final.fence,p->final.queue);
    const char *reason=d.reason;
    if(d.candidate&&!packetOK)reason="packet_missing_or_invalid";
    else if(d.candidate&&!f)reason="copy_fence_missing";
    log("FG D9_PRESENT call=%llu generation=%llu index=%u dst=%llu src=%llu version=%llu packet=%llu resolve=%llu producerRecord=%llu producerSubmit=%llu producerExecute=%llu copyRecord=%llu copyLifetime=%llu copySubmit=%llu copyExecute=%llu producerQueue=%llu presentQueue=%llu gameFence=%llu gameValue=%llu waitEnd=%llu signalEnd=%llu producerPublished=%llu copyPublished=%llu edgeCandidate=%d candidate=%d reason=%s cameraDone=%d coreDone=%d finalDone=%d copyDone=%d retired=%d resources=%d d8PolicyReady=%d strictReady=0 mode=0 qpc=%lld",
        call,generation,index,dst,d.copy.src,d.source.version,d.source.packet,d.source.resolve,d.source.record,d.source.submit,d.source.execute,
        d.copy.record,d.copy.lifetime,d.copy.submit,d.copy.execute,d.source.queue,qid,d.wait.fence,d.wait.value,d.wait.end,d.signal.end,d.source.end,d.copy.end,
        d.candidate,candidate,reason,cameraDone,coreDone,finalDone,copyDone,retired,resources,policyReady,cut);
    // Destination ordering is independent of readiness of the game's source.
    return !d9_contract.capped()&&f&&d.copy.dst==dst&&d.copy.queue==qid&&d.copy.end&&d.copy.end<=uint64_t(cut)&&
        (!d.copy.read_submit||(d.copy.read_end&&d.copy.read_end<=uint64_t(cut)))
        ?d.copy:azfg::Transfer{};
}
// D6.1 deliberately does not hook ID3D12Fence::Signal. CPU fence
// workers must not enter the sidecar shared lock/PrivateData path.
HRESULT STDMETHODCALLTYPE probe_signal(ID3D12CommandQueue *q,ID3D12Fence *f,UINT64 value){
    auto fn=original<decltype(&probe_signal)>(q,14);
    FreezeBoundary call(AZFT_NATIVE_SIGNAL,q,nullptr,f,value);
    auto begin=qpc();auto hr=fn(q,f,value);auto end=qpc();call.finish(hr);
    TraceGuard g("probe_signal");
    if(uav_probe&&gameplay_gate()){
        if(owned_play_mode&&!azplay::detail(owned_play_compact,probe_sync_logs,probe_sync_limit)){
            if(!probe_internal_signal&&hr==S_OK&&d9_window(true)){
                auto id=probe_private_id(f,probe_fence_guid,probe_fence_serial);auto qid=probe_queue_identity(q);
                d9_contract.signal({qid,id,value,(uint64_t)begin,(uint64_t)end});
            }
        }else if(probe_sync_logs<probe_sync_limit){
            ++probe_sync_logs;auto id=probe_private_id(f,probe_fence_guid,probe_fence_serial);auto qid=probe_queue_identity(q);
            if(!probe_internal_signal&&hr==S_OK&&d9_window(true))d9_contract.signal({qid,id,value,(uint64_t)begin,(uint64_t)end});
            log("FG TRANSFER_SYNC method=Signal queue=%p fence=%p fenceId=%llu value=%llu hr=%08lx generation=%llu qpcBegin=%lld qpcEnd=%lld queueId=%llu tid=%lu internal=%d",q,f,id,value,(unsigned long)hr,generation,begin,end,qid,(unsigned long)GetCurrentThreadId(),probe_internal_signal);
        }else if(!probe_sync_capped){probe_sync_capped=true;log("FG D5_LIMIT kind=sync max=%u generation=%llu qpc=%lld",probe_sync_limit,generation,qpc());}
    }return hr;
}
HRESULT STDMETHODCALLTYPE probe_wait(ID3D12CommandQueue *q,ID3D12Fence *f,UINT64 value){
    auto fn=original<decltype(&probe_wait)>(q,15);
    FreezeBoundary call(AZFT_NATIVE_WAIT,q,nullptr,f,value);
    auto begin=qpc();auto hr=fn(q,f,value);auto end=qpc();call.finish(hr);
    TraceGuard g("probe_wait");
    if(uav_probe&&gameplay_gate()){
        if(owned_play_mode&&!azplay::detail(owned_play_compact,probe_sync_logs,probe_sync_limit)){
            if(q==present_queue.Get()&&hr==S_OK&&d9_window(true)){
                auto id=probe_private_id(f,probe_fence_guid,probe_fence_serial);auto qid=probe_queue_identity(q);
                d9_contract.wait({qid,id,value,(uint64_t)begin,(uint64_t)end});
            }
        }else if(probe_sync_logs<probe_sync_limit){
            ++probe_sync_logs;auto id=probe_private_id(f,probe_fence_guid,probe_fence_serial);auto qid=probe_queue_identity(q);
            if(q==present_queue.Get()&&hr==S_OK&&d9_window(true))d9_contract.wait({qid,id,value,(uint64_t)begin,(uint64_t)end});
            log("FG TRANSFER_SYNC method=Wait queue=%p fence=%p fenceId=%llu value=%llu hr=%08lx generation=%llu qpcBegin=%lld qpcEnd=%lld queueId=%llu tid=%lu internal=0",q,f,id,value,(unsigned long)hr,generation,begin,end,qid,(unsigned long)GetCurrentThreadId());
        }else if(!probe_sync_capped){probe_sync_capped=true;log("FG D5_LIMIT kind=sync max=%u generation=%llu qpc=%lld",probe_sync_limit,generation,qpc());}
    }return hr;
}
void probe_list_hooks(ID3D12GraphicsCommandList *cl){
    // Failures affect diagnostic coverage only. Strict hooks remain intact.
    bool ok=hook(cl,9,probe_close);
    if(fg800_opt_in.load()||transition_trace){
        ok=hook(cl,14,probe_dispatch)&&ok;ok=hook(cl,59,probe_indirect)&&ok;
        if(!ok)fg800_read_hooks_failed.store(true);
    }
    if(probe_light_observe){
        static unsigned reports=0;if(reports++<8)log("FG TRANSFER_COVERAGE list=%p close=%d light=1 descriptorWork=0",cl,ok);
        return;
    }
    ok=hook(cl,14,probe_dispatch)&&ok;ok=hook(cl,25,probe_pso)&&ok;ok=hook(cl,28,probe_heaps)&&ok;
    ok=hook(cl,29,probe_croot)&&ok;ok=hook(cl,30,probe_groot)&&ok;ok=hook(cl,31,probe_ctable)&&ok;ok=hook(cl,32,probe_gtable)&&ok;
    static unsigned reports=0;if(!ok&&reports++<8)log("FG TRANSFER_COVERAGE list=%p optionalHooks=0",cl);
}
void probe_device_hooks(ID3D12Device *d){
    bool createList=hook(d,12,probe_create_list);
    if(probe_light_observe){
        log("FG TRANSFER_COVERAGE device=%p heap=0 root=0 cbv=0 srv=0 uav=0 lateHook=1 createList=%d light=1 descriptorWork=0",d,createList);
        return;
    }
    bool heap=hook(d,14,probe_heap),root=hook(d,16,probe_root),cbv=hook(d,17,probe_cbv),srv=hook(d,18,probe_srv),uav=hook(d,19,probe_uav);
    log("FG TRANSFER_COVERAGE device=%p heap=%d root=%d cbv=%d srv=%d uav=%d lateHook=1 createList=%d",d,heap,root,cbv,srv,uav,createList);
}
void probe_queue_hooks(ID3D12CommandQueue *q){
    bool signal=hook(q,14,probe_signal),wait=hook(q,15,probe_wait);
    static unsigned reports=0;if(reports++<12)log("FG TRANSFER_COVERAGE queue=%p signal=%d wait=%d",q,signal,wait);
}
