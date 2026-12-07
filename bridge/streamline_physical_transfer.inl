// Pointer identities are scoped to a swapchain generation. Do not retain COM
// references to the physical buffers or alter their private data.
constexpr unsigned physical_buffer_capacity=DXGI_MAX_SWAP_CHAIN_BUFFERS;
std::array<ID3D12Resource *,physical_buffer_capacity> physical_buffers{};
uint64_t physical_generation=0,physical_executions=0;
struct PhysicalWriter {
    ComPtr<ID3D12CommandQueue> queue;
    ID3D12Resource *source=nullptr;
    uint64_t batch=0;
    long long begin=0,end=0;
};
std::array<PhysicalWriter,physical_buffer_capacity> physical_writers{};

IDXGISwapChain1 *physical_identity=nullptr; // borrowed value only
struct PhysicalQuery {
    ComPtr<IUnknown> native_chain;
    ComPtr<IDXGISwapChain1> exact;
    ComPtr<IDXGISwapChain3> chain;
    std::array<ComPtr<ID3D12Resource>,physical_buffer_capacity> buffers;
    decltype(physical_buffers) observed{};
    DXGI_SWAP_CHAIN_DESC1 desc{};
    bool valid=false;
    // Retired queue references are moved here, released after metadata unlock.
    decltype(physical_writers) retired_writers{};
};
void query_physical_buffers(IDXGISwapChain1 *managed_chain,PhysicalQuery &q,uint64_t call){
    lock_event("physical_native","enter",call);
    auto result=get_native(managed_chain,reinterpret_cast<void**>(q.native_chain.GetAddressOf()));
    lock_event("physical_native","return",call,static_cast<HRESULT>(result));
    if(result!=sl::Result::eOk||!q.native_chain||FAILED(q.native_chain.As(&q.exact))||
       FAILED(q.exact.As(&q.chain)))return;
    lock_event("physical_GetDesc1","enter",call);
    auto hr=q.chain->GetDesc1(&q.desc);
    lock_event("physical_GetDesc1","return",call,hr);
    if(FAILED(hr)||!q.desc.BufferCount||q.desc.BufferCount>q.observed.size()||
       q.desc.Width!=ow||q.desc.Height!=oh||q.desc.Format!=DXGI_FORMAT_R10G10B10A2_UNORM)return;
    for(unsigned i=0;i<q.desc.BufferCount;++i){
        lock_event("physical_GetBuffer","enter",call);
        hr=q.chain->GetBuffer(i,IID_PPV_ARGS(&q.buffers[i]));
        lock_event("physical_GetBuffer","return",call,hr);
        auto *b=q.buffers[i].Get();
        if(FAILED(hr)||!b||!rgb10_geometry(b->GetDesc())||
           std::find(q.observed.begin(),q.observed.begin()+i,b)!=q.observed.begin()+i)return;
        q.observed[i]=b;
    }
    q.valid=true;
}
void publish_physical_buffers(PhysicalQuery &q){
    if(!q.valid||physical_generation==generation)return;
    physical_buffers=q.observed;
    physical_writers.swap(q.retired_writers);
    physical_identity=q.exact.Get();
    physical_generation=generation;physical_executions=0;
    for(unsigned i=0;i<q.desc.BufferCount;++i)
        log("FG PHYSICAL_BUFFER generation=%llu chain=%p index=%u resource=%p qpc=%lld",
            generation,q.chain.Get(),i,q.observed[i],qpc());
}

void record_physical(ID3D12GraphicsCommandList *cl,ID3D12Resource *dst,ID3D12Resource *src,
                     const char *method,unsigned a=0,unsigned b=0,unsigned c=0){
    if(!trace_physical_transfer||physical_generation!=generation||!dst||
       std::find(physical_buffers.begin(),physical_buffers.end(),dst)==physical_buffers.end())return;
    auto &r=record(cl);
    if(r.physical_generation!=generation){
        r.physical_generation=generation;r.physical_count=0;r.physical_overflow=false;
    }
    if(r.physical_count==r.physical_ops.size()){r.physical_overflow=true;return;}
    auto &op=r.physical_ops[r.physical_count++];
    op={dst,src,method,a,b,c};
    if(src&&!owned_play_compact){
        constexpr GUID name_w={0x4cca5fd8,0x921f,0x42c8,{0x85,0x66,0x70,0xca,0xf2,0xa9,0xb7,0x41}};
        constexpr GUID name_a={0x429b8c22,0x9188,0x4b0c,{0x87,0x42,0xac,0xb0,0xbf,0x85,0xc2,0x00}};
        wchar_t wide[96]{};
        UINT length=sizeof(wide)-sizeof(wchar_t);
        if(SUCCEEDED(src->GetPrivateData(name_w,&length,wide))&&length<=sizeof(wide)-sizeof(wchar_t))
            WideCharToMultiByte(CP_UTF8,0,wide,-1,op.source_name.data(),static_cast<int>(op.source_name.size()),nullptr,nullptr);
        else {
            length=static_cast<UINT>(op.source_name.size()-1);
            if(FAILED(src->GetPrivateData(name_a,&length,op.source_name.data())))op.source_name={};
        }
        for(char &ch:op.source_name)if(ch==' '||ch=='\t'||ch=='\r'||ch=='\n')ch='_';
    }
}

void log_physical_execute(ID3D12CommandQueue *queue,UINT count,ID3D12CommandList *const *lists,
                          long long begin,long long end){
    if(!trace_physical_transfer||physical_generation!=generation||!lists)return;
    for(UINT i=0;i<count;++i){
        auto r=records.find(reinterpret_cast<ID3D12GraphicsCommandList*>(lists[i]));
        if(r==records.end()||r->second.physical_generation!=generation||!r->second.physical_count||!gameplay_gate())continue;
        constexpr uint64_t limit=4096;
        if(!azplay::observe(owned_play_mode,physical_executions,limit)){
            if(physical_executions++==limit)log("FG PHYSICAL_LIMIT generation=%llu qpc=%lld",generation,qpc());
            return;
        }
        auto &entry=r->second;
        const auto serial=++physical_executions;
        if(read_on_physical_writer)for(unsigned index=0;index<physical_buffers.size();++index){
            const auto &op=entry.physical_ops;
            if(!physical_buffers[index])continue;
            bool touched=false;
            for(unsigned k=0;k<entry.physical_count;++k)touched|=op[k].dst==physical_buffers[index];
            if(!touched)continue;
            auto &writer=physical_writers[index];writer={};
            if(entry.physical_overflow||entry.physical_count!=3||
               op[0].dst!=physical_buffers[index]||op[1].dst!=op[0].dst||op[2].dst!=op[0].dst||
               std::strcmp(op[0].method,"Transition")||std::strcmp(op[1].method,"CopyResource")||
               std::strcmp(op[2].method,"Transition")||!op[1].src||
               op[0].a!=D3D12_RESOURCE_STATE_PRESENT||op[0].b!=D3D12_RESOURCE_STATE_COPY_DEST||
               op[2].a!=D3D12_RESOURCE_STATE_COPY_DEST||op[2].b!=D3D12_RESOURCE_STATE_PRESENT||
               op[0].c!=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES||op[2].c!=op[0].c)continue;
            writer.queue=queue;writer.source=op[1].src;writer.batch=serial;writer.begin=begin;writer.end=end;
        }
        if(!owned_play_compact)for(unsigned ordinal=0;ordinal<entry.physical_count;++ordinal){
            auto &op=entry.physical_ops[ordinal];
            log("FG PHYSICAL_WRITE generation=%llu batch=%llu recording=%llu list=%p listIndex=%u queue=%p queueId=%llu tid=%lu ordinal=%u method=%s dst=%p src=%p srcName=%s a=%u b=%u c=%u overflow=%d qpcBegin=%lld qpcEnd=%lld",
                generation,serial,entry.id,lists[i],i,queue,probe_queue_identity(queue),(unsigned long)GetCurrentThreadId(),
                ordinal+1,op.method,op.dst,op.src,op.source_name[0]?op.source_name.data():"-",op.a,op.b,op.c,entry.physical_overflow,begin,end);
        }
    }
}
