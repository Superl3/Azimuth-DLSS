/* Host test of the actual metadata/route implementation, not a Windows ABI test. */
#include <assert.h>
#include "trace_stub.h"
#include "../src/sr_route.inl"
static void cpu_handle(ID3D12DescriptorHeap *h,D3D12_CPU_DESCRIPTOR_HANDLE *v){v->ptr=h->cpu;}
static void gpu_handle(ID3D12DescriptorHeap *h,D3D12_GPU_DESCRIPTOR_HANDLE *v){v->ptr=h->gpu;}
static void res_desc(ID3D12Resource *r,D3D12_RESOURCE_DESC *v){*v=r->desc;}
static HRESULT res_get_private(ID3D12Resource *r,const GUID *key,UINT *size,void *out){
    (void)key;
    if(!r->private_interface)return DXGI_ERROR_NOT_FOUND;
    assert(*size==sizeof(r->private_interface));*size=(UINT)sizeof(r->private_interface);
    r->private_interface->lpVtbl->AddRef(r->private_interface);
    memcpy(out,&r->private_interface,*size);return S_OK;
}
static void res_destroy(ID3D12Resource *r){
    IUnknown *u=r->private_interface;r->private_interface=NULL;
    if(u)u->lpVtbl->Release(u);
}
static HRESULT res_set_private(ID3D12Resource *r,const GUID *key,const IUnknown *u){
    (void)key;res_destroy(r);r->private_interface=(IUnknown *)u;
    if(u)r->private_interface->lpVtbl->AddRef(r->private_interface);
    return S_OK;
}
#define META_STUB(prefix,Type) \
static HRESULT prefix##_get(Type *p,const GUID *key,UINT *size,void *out){ \
    assert(!memcmp(key,&azmeta_key,sizeof(*key))); \
    if(!p->private_interface)return DXGI_ERROR_NOT_FOUND; \
    if(!out){*size=(UINT)sizeof(p->private_interface);return S_OK;} \
    assert(*size==sizeof(p->private_interface)); \
    p->private_interface->lpVtbl->AddRef(p->private_interface); \
    memcpy(out,&p->private_interface,*size);return S_OK; \
} \
static void prefix##_destroy(Type *p){ \
    IUnknown *u=p->private_interface;p->private_interface=NULL; \
    if(u)u->lpVtbl->Release(u); \
} \
static HRESULT prefix##_set(Type *p,const GUID *key,const IUnknown *u){ \
    assert(!memcmp(key,&azmeta_key,sizeof(*key)));prefix##_destroy(p); \
    p->private_interface=(IUnknown *)u; \
    if(u)p->private_interface->lpVtbl->AddRef(p->private_interface);return S_OK; \
}
META_STUB(heap,ID3D12DescriptorHeap)
META_STUB(root,ID3D12RootSignature)
#undef META_STUB
static StubHeapVtbl hv={cpu_handle,gpu_handle,heap_get,heap_set};
static StubRootVtbl rsv={root_get,root_set};
static StubResVtbl rv={res_desc,res_get_private,res_set_private};
static HRESULT pso_get_private(ID3D12PipelineState *p,const GUID *key,UINT *size,void *out){
    assert(!memcmp(key,&azc_pso_key,sizeof(*key)));
    if(!p->bytes||*size<p->bytes)return DXGI_ERROR_NOT_FOUND;
    *size=p->bytes;memcpy(out,p->data,*size);return S_OK;
}
static HRESULT pso_set_private(ID3D12PipelineState *p,const GUID *key,UINT size,const void *in){
    assert(!memcmp(key,&azc_pso_key,sizeof(*key))&&size<=sizeof(p->data));
    if(p->fail_store)return DXGI_ERROR_NOT_FOUND;
    p->bytes=size;memcpy(p->data,in,size);return S_OK;
}
static StubPsoVtbl psv={pso_get_private,pso_set_private};
static ID3D12Resource tex(unsigned w,unsigned h){ID3D12Resource r;memset(&r,0,sizeof(r));r.lpVtbl=&rv;r.desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;r.desc.Width=w;r.desc.Height=h;r.desc.MipLevels=r.desc.DepthOrArraySize=r.desc.SampleDesc.Count=1;r.desc.Format=DXGI_FORMAT_R11G11B10_FLOAT;return r;}
int main(void){
    ID3D12Device dev={0};ID3D12GraphicsCommandList cl={0},other={0};ID3D12CommandQueue q={0},q2={0};
    ID3D12RootSignature rs={.lpVtbl=&rsv};ID3D12PipelineState pso={.lpVtbl=&psv};
    ID3D12DescriptorHeap host={&hv,0x1000,0,NULL},vis={&hv,0x2000,0x8000,NULL},rt={&hv,0x3000,0,NULL};
    D3D12_DESCRIPTOR_HEAP_DESC hd={D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,32,0};
    sr_trace_heap(&dev,&host,&hd);hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;sr_trace_heap(&dev,&vis,&hd);
    hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;hd.Flags=0;sr_trace_heap(&dev,&rt,&hd);
    ID3D12Resource scene=tex(2560,1067),output=tex(3840,1600),target=tex(3840,1600);
    D3D12_CPU_DESCRIPTOR_HANDLE source_cpu={0x1000},dest_cpu={0x2040},target_cpu={0x3000};
    sr_trace_srv(&scene,NULL,source_cpu);sr_trace_copy_descriptors(&dev,1,&dest_cpu,NULL,1,&source_cpu,NULL,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    AztDesc *d=azt_slot(azt_heap_for_ptr(&vis),dest_cpu.ptr,0);assert(d&&d->res==&scene&&d->simple);
    /* Optional UAV metadata follows descriptor ownership, but does not
       enter normal SRV lookup as a resource. */
    D3D12_CPU_DESCRIPTOR_HANDLE uav_src={0x1080},uav_dst={0x20a0};
    azt_write_desc(uav_src.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,NULL,DXGI_FORMAT_UNKNOWN,0);
    AztDesc *ud=azt_slot(azt_heap_for_ptr(&host),uav_src.ptr,0);assert(ud&&!ud->res);
    AztMotionUav *uv=calloc(1,sizeof(*uv));assert(uv);
    uv->refs=1;uv->life=azt_life_get(&scene);assert(uv->life);
    uv->resource=(uintptr_t)&scene;uv->width=960;uv->height=400;
    ud->motion_uav=uv;
    azt_copy_one(uav_dst.ptr,uav_src.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    AztDesc *du=azt_slot(azt_heap_for_ptr(&vis),uav_dst.ptr,0);
    assert(du&&du->motion_uav==uv&&uv->refs==2&&!du->res);
    azt_copy_one(uav_dst.ptr,uav_dst.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    assert(du->motion_uav==uv&&uv->refs==2);
    sr_trace_srv(&scene,NULL,uav_src);
    assert(!ud->motion_uav&&du->motion_uav==uv&&uv->refs==1);
    azt_write_desc(uav_dst.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,NULL,DXGI_FORMAT_UNKNOWN,0);
    assert(!du->motion_uav&&!du->res);
    sr_trace_rtv(&target,NULL,target_cpu);
    AztRoot *r=azt_root_slot(&rs,1);r->complete=1;UINT next=0;
    azt_add_range(r,0,1,2,0,0,0,&next); /* Two non-SRV descriptors preceding t7. */
    azt_add_range(r,0,D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,7,2,D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND,&next);
    assert(r->count==1&&r->ranges[0].offset==2&&r->ranges[0].reg==7&&r->ranges[0].space==2);
    /* Real PSO metadata ingestion, with host-owned private-data storage. */
    unsigned char ps[20]="DXBC",vs[20]="DXBC";
    DWORD ph[4]={0x1234,0x5678,0,0},vh[4]={0x9999,0,0,0};
    memcpy(ps+4,ph,16);memcpy(vs+4,vh,16);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd={0};pd.pRootSignature=&rs;
    pd.PS.pShaderBytecode=ps;pd.PS.BytecodeLength=sizeof(ps);pd.VS.pShaderBytecode=vs;pd.VS.BytecodeLength=sizeof(vs);
    pd.NumRenderTargets=1;pd.RTVFormats[0]=DXGI_FORMAT_R11G11B10_FLOAT;pd.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask=UINT_MAX;pd.SampleDesc.Count=1;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
    sr_trace_pso(&pd,&pso,1);
    AztPso meta;AztPso *p=azt_pso_get(&pso,&meta);assert(p&&p->pure_candidate&&p->object_stamp);
    unsigned original_bytes=pso.bytes;
    uint64_t original_stamp=p->object_stamp;
    /* 20k distinct live PSOs, plus address recycling: neither collision
       nor lifetime churn may globally disable unrelated valid routes. */
    ID3D12PipelineState *many_psos=calloc(20000,sizeof(*many_psos));assert(many_psos);
    for(unsigned i=0;i<20000;++i){many_psos[i].lpVtbl=&psv;sr_trace_pso(&pd,&many_psos[i],1);}
    for(unsigned i=0;i<20000;++i){AztPso x;assert(azt_pso_get(&many_psos[i],&x)&&x.pso==&many_psos[i]&&x.pure_candidate);}
    assert(!azt_incomplete&&azt_pso_get(&pso,&meta)&&meta.object_stamp==original_stamp);
    free(many_psos);
    /* New object at the same address must not inherit metadata. */
    ID3D12PipelineState recycled={.lpVtbl=&psv};
    sr_trace_pso(&pd,&recycled,1);AztPso old;
    assert(azt_pso_get(&recycled,&old));recycled.bytes=0;
    assert(!azt_pso_get(&recycled,&meta));
    sr_trace_pso(&pd,&recycled,2);assert(azt_pso_get(&recycled,&meta)&&meta.object_stamp!=old.object_stamp&&meta.origin==2);
    /* Wrong object identity / malformed bytes cannot route. */
    ID3D12PipelineState wrong=recycled;
    assert(azt_pso_read(&wrong,&meta)==AZT_PSO_INVALID);
    recycled.bytes=1;assert(azt_pso_read(&recycled,&meta)==AZT_PSO_INVALID);
    assert(azt_pso_get(&pso,&meta)&&meta.object_stamp==original_stamp);
    memcpy(azt_hash,p->hash,16);memcpy(azt_vs_hash,p->vs_hash,16);azt_confirmed=1;azt_reg=7;azt_space=2;
    D3D12_COMMAND_QUEUE_DESC qd={D3D12_COMMAND_LIST_TYPE_DIRECT};sr_trace_queue(&q,&qd);assert(sr_trace_route_ready());
    ListState s;memset(&s,0,sizeof(s));s.pso=&pso;s.trace_graphics_rs=&rs;s.trace_graphics_root_id=r->life->id;s.trace_tables_mask=1;s.num_heaps=1;s.heaps[0]=&vis;s.trace_heap_generation[0]=azt_heap_for_ptr(&vis)->generation;s.tables[0].ptr=0x8000;
    s.num_rtv=1;s.rtv[0]=target_cpu;s.num_vp=s.num_sc=1;s.vp[0].Width=3840;s.vp[0].Height=1600;s.sc[0].right=3840;s.sc[0].bottom=1600;s.trace_topology=D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    D3D12_RESOURCE_BARRIER b;memset(&b,0,sizeof(b));b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=&target;b.Transition.Subresource=0;b.Transition.StateAfter=D3D12_RESOURCE_STATE_RENDER_TARGET;
    sr_trace_barriers(&cl,&s,1,&b);assert(s.trace_recording_id);
    sr_trace_resolved(&cl,&scene,&output);
    assert(!sr_trace_draw(&other,&s,3,1,ROLE_NONE,1,0));assert(stub_copies==0);
    s.trace_predicated=1;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));s.trace_predicated=0;
    s.trace_queries=1;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));s.trace_queries=0;
    azt_hash[0]^=1;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));azt_hash[0]^=1;
    azt_vs_hash[0]^=1;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));azt_vs_hash[0]^=1;
    s.trace_tables_mask=0;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));s.trace_tables_mask=1;
    assert(!sr_trace_draw(&cl,&s,3,2,ROLE_NONE,1,0));assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,0,0));
    pso.bytes=0;
    assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0)&&stub_copies==0);
    pso.bytes=original_bytes;
    assert(sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));assert(stub_copies==1&&stub_transitions==4&&stub_src==&output&&stub_dst==&target&&stub_visible);
    assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));assert(stub_copies==1);
    /* Regression: compact owned preview and exhausted telemetry never skip
       the required RTV write hazard. Explicit policy input is the real
       implementation's argument, not a fake owned-runtime function. */
    {
        unsigned saved_budget=azt_budget;
        D3D12_CPU_DESCRIPTOR_HANDLE scene_cpu={0x3020};
        sr_trace_rtv(&scene,NULL,scene_cpu);
        stub_mode=AZSR_PROBE;azt_budget=8;
        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);
        assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(azt_pending.unmodified&&azt_budget==8&&stub_copies==1);
        s.rtv[0]=scene_cpu;
        assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(!azt_pending.unmodified&&azt_budget==8);
        s.rtv[0]=target_cpu;
        assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(!azt_pending.unmodified); /* Never re-arm within this resolve. */

        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);
        azt_budget=0;s.rtv[0]=scene_cpu;
        assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));
        assert(!azt_pending.unmodified&&azt_budget==0);

        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);
        s.rtv[0].ptr=0x7fff; /* Unknown descriptor must fail closed. */
        assert(!sr_trace_draw(&other,&s,3,1,ROLE_NONE,1,1));
        assert(!azt_pending.unmodified);

        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);
        s.num_rtv=2;s.rtv_single=1;s.rtv[0]=target_cpu;
        assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(!azt_pending.unmodified);
        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);
        s.rtv_single=0;s.rtv[1]=scene_cpu;
        assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(!azt_pending.unmodified);

        s.num_rtv=1;s.rtv[0]=target_cpu;
        sr_trace_begin_resolve();stub_mode=AZSR_ROUTE;
        sr_trace_resolved(&cl,&scene,&output);
        assert(sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(stub_copies==2&&azt_budget==0);
        azt_budget=saved_budget;
        puts("PASS: compact and exhausted-budget write hazards, unknown/multiple RTV, route gate preserved");
    }
    /* Exercise actual production scene tracker, state/lifetime gates and S's
       compact hazard path, not a parallel mock of azc_input_locked. */
    {
        ID3D12Resource a=tex(2560,1067),c=tex(2560,1067),bad=tex(2560,1066);
        D3D12_CPU_DESCRIPTOR_HANDLE ah={0x1020},ch={0x1040},ar={0x3040};
        sr_trace_srv(&a,NULL,ah);sr_trace_srv(&c,NULL,ch);sr_trace_rtv(&a,NULL,ar);
        D3D12_RESOURCE_BARRIER copy[2]={{0}};
        copy[0].Type=copy[1].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        copy[0].Transition.pResource=&scene;copy[0].Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_SOURCE;
        copy[1].Transition.pResource=&a;copy[1].Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;
        s.trace_bindings_known=1;azc_scene_enabled=1;stub_mode=AZSR_PROBE;
        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);azc_scene_begin(&cl,&s,&scene);
        sr_trace_barriers(&cl,&s,2,copy);
        sr_trace_write(&cl,&a);
        azc_scene_copy(&cl,&s,&a,&scene,1,2560,1066,1); /* partial box */
        assert(!azc_scene.aliases[0].valid);
        s.trace_predicated=1;azc_scene_copy(&cl,&s,&a,&scene,1,0,0,0);
        assert(!azc_scene.aliases[0].valid);s.trace_predicated=0;
        azc_scene_copy(&other,&s,&a,&scene,1,0,0,0);assert(!azc_scene.aliases[0].valid);
        copy[1].Flags=1;sr_trace_barriers(&cl,&s,1,&copy[1]);
        azc_scene_copy(&cl,&s,&a,&scene,1,0,0,0);assert(!azc_scene.aliases[0].valid);
        copy[1].Flags=0;sr_trace_barriers(&cl,&s,1,&copy[1]);
        azc_scene_copy(&cl,&s,&a,&scene,1,0,0,0);assert(azc_scene.aliases[0].valid);
        AztDesc *ad=azt_slot(azt_heap_for_ptr(&host),ah.ptr,0);
        assert(!azc_input_locked(&cl,&s,ad,azt_frame)); /* still COPY_DEST */
        copy[1].Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        sr_trace_barriers(&cl,&s,1,&copy[1]);assert(azc_input_locked(&cl,&s,ad,azt_frame));
        assert(!azc_input_locked(&other,&s,ad,azt_frame));
        assert(!azc_input_locked(&cl,&s,ad,azt_frame+1));
        ++s.trace_recording_id;assert(!azc_input_locked(&cl,&s,ad,azt_frame));--s.trace_recording_id;
        /* Disjoint draw, even with compact logging, preserves provenance. */
        s.rtv[0]=target_cpu;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(azc_input_locked(&cl,&s,ad,azt_frame));
        /* Real write hazard invalidates the copy even with no budget. */
        s.rtv[0]=ar;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,1));
        assert(!azc_input_locked(&cl,&s,ad,azt_frame));s.rtv[0]=target_cpu;
        copy[1].Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;sr_trace_barriers(&cl,&s,1,&copy[1]);
        azc_scene_copy(&cl,&s,&a,&scene,1,2560,1067,1);assert(azc_scene.aliases[0].valid);
        copy[0].Transition.pResource=&a;copy[1].Transition.pResource=&c;
        sr_trace_barriers(&cl,&s,2,copy);sr_trace_write(&cl,&c);
        azc_scene_copy(&cl,&s,&c,&a,1,0,0,0);
        copy[1].Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        sr_trace_barriers(&cl,&s,1,&copy[1]);AztDesc *cd=azt_slot(azt_heap_for_ptr(&host),ch.ptr,0);
        assert(azc_input_locked(&cl,&s,cd,azt_frame)); /* full copy-of-copy */
        copy[1].Transition.pResource=&bad;copy[1].Transition.StateAfter=D3D12_RESOURCE_STATE_COPY_DEST;
        sr_trace_barriers(&cl,&s,1,&copy[1]);azc_scene_copy(&cl,&s,&bad,&a,1,0,0,0);
        assert(!azc_scene.aliases[2].valid);
        res_destroy(&c);assert(!azc_input_locked(&cl,&s,cd,azt_frame));c=tex(2560,1067);
        sr_trace_srv(&c,NULL,ch);cd=azt_slot(azt_heap_for_ptr(&host),ch.ptr,0);
        copy[1].Transition.pResource=&c;copy[1].Transition.StateAfter=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        sr_trace_barriers(&cl,&s,1,&copy[1]);assert(!azc_input_locked(&cl,&s,cd,azt_frame));
        /* An unknown write from any list cannot manufacture a proof. */
        sr_trace_write(&other,NULL);assert(azc_scene.poisoned);
        azc_scene_copy(&cl,&s,&a,&scene,1,0,0,0);assert(azc_scene.poisoned);
        sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);azc_scene_begin(&cl,&s,&scene);
        assert(azc_scene.active&&!azc_scene.poisoned);sr_trace_reset(&cl);assert(!azc_scene.active);
        res_destroy(&a);res_destroy(&c);res_destroy(&bad);azc_scene_enabled=0;
        stub_mode=AZSR_ROUTE;s.rtv[0]=target_cpu;
        puts("PASS: production copy lineage, exact full-region size, predication, same recording, state, copy chain, lifetime reuse and compact write invalidation");
    }
    sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);sr_trace_write(&cl,&scene);assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));
    sr_trace_begin_resolve();sr_trace_resolved(&cl,&scene,&output);assert(!stub_visible);
    azt_write_desc(source_cpu.ptr,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,NULL,DXGI_FORMAT_UNKNOWN,0);
    sr_trace_copy_descriptors(&dev,1,&dest_cpu,NULL,1,&source_cpu,NULL,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));
    sr_trace_srv(&scene,NULL,source_cpu);sr_trace_copy_descriptors(&dev,1,&dest_cpu,NULL,1,&source_cpu,NULL,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    s.trace_recording_id++;assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));sr_trace_barriers(&cl,&s,1,&b);
    b.Flags=1;sr_trace_barriers(&cl,&s,1,&b);assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));b.Flags=0;sr_trace_barriers(&cl,&s,1,&b);
    sr_trace_reset(&cl);assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));
    sr_trace_resolved(&cl,&scene,&output);sr_trace_queue(&q2,&qd);assert(!sr_trace_route_ready());assert(!sr_trace_draw(&cl,&s,3,1,ROLE_NONE,1,0));
    /* The actual FH2 capture has five direct queues. Merely observing multiple
       queues must not mark unrelated descriptor tracking incomplete. Never arm route. */
    ID3D12CommandQueue more[3]={{0},{0},{0}};
    for(unsigned i=0;i<3;++i)sr_trace_queue(&more[i],&qd);
    assert(azt_direct_count==5&&!azt_incomplete&&!sr_trace_route_ready());
    sr_trace_queue(&more[0],&qd);assert(azt_direct_count==5);
    /* DSV identity and descriptor copies are observed only when enabled. */
    ID3D12DescriptorHeap dsheap={&hv,0x4000,0,NULL};D3D12_DESCRIPTOR_HEAP_DESC dsh={D3D12_DESCRIPTOR_HEAP_TYPE_DSV,32,0};
    ID3D12Resource depth=tex(2560,1067);D3D12_CPU_DESCRIPTOR_HANDLE d1={0x4000},d2={0x4020};
    sr_trace_heap(&dev,&dsheap,&dsh);assert(!azt_heap_for_ptr(&dsheap));
    azc_dsv_enabled=1;sr_trace_heap(&dev,&dsheap,&dsh);sr_trace_dsv(&depth,NULL,d1);
    sr_trace_copy_descriptors(&dev,1,&d2,NULL,1,&d1,NULL,D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    AztDesc *da=azt_slot(azt_heap_for_ptr(&dsheap),d1.ptr,0),*db=azt_slot(azt_heap_for_ptr(&dsheap),d2.ptr,0);
    assert(da&&db&&da->life==db->life&&azt_life_live(db->life));
    res_destroy(&depth);assert(!azt_slot(azt_heap_for_ptr(&dsheap),d2.ptr,0));azc_dsv_enabled=0;
    /* A duplicate observation of the same live heap retains its exact
       generation. A new object at the same address must not inherit it. */
    hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    uint64_t heap_id=azt_heap_for_ptr(&vis)->generation;
    sr_trace_heap(&dev,&vis,&hd);assert(azt_heap_for_ptr(&vis)->generation==heap_id);
    assert(azt_bound_heap(&s,0));
    heap_destroy(&vis);
    assert(!azt_bound_heap(&s,0)&&!azt_heap_for_cpu(dest_cpu.ptr,hd.Type));
    sr_trace_heap(&dev,&vis,&hd);
    assert(azt_heap_for_ptr(&vis)->generation!=heap_id&&!azt_bound_heap(&s,0));
    assert(!azt_slot(azt_heap_for_ptr(&vis),dest_cpu.ptr,0));
    s.trace_heap_generation[0]=azt_heap_for_ptr(&vis)->generation;
    assert(azt_bound_heap(&s,0));
    /* Live overlapping handle ranges are ambiguous, not last-writer wins. */
    ID3D12DescriptorHeap overlap={&hv,vis.cpu,vis.gpu,NULL};
    sr_trace_heap(&dev,&overlap,&hd);
    assert(!azt_heap_for_cpu(dest_cpu.ptr,hd.Type)&&!azt_bound_heap(&s,0));
    heap_destroy(&overlap);azt_reap_heaps();
    /* Possible writes during ambiguity cannot resurrect stale records. */
    assert(!azt_heap_for_cpu(dest_cpu.ptr,hd.Type)&&!azt_bound_heap(&s,0));
    heap_destroy(&vis);sr_trace_heap(&dev,&vis,&hd);
    s.trace_heap_generation[0]=azt_heap_for_ptr(&vis)->generation;
    assert(azt_bound_heap(&s,0));
    /* 4 x 160k descriptors: historical count exceeds old physical capacity,
       with no live eviction. Shadow slots are recycled with their rows. */
    ID3D12DescriptorHeap ch={&hv,0x10000000u,0,NULL};
    D3D12_DESCRIPTOR_HEAP_DESC big={D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,160000,0};
    unsigned before=azt_desc_used,high=0;
    for(unsigned pass=0;pass<4;++pass){
        sr_trace_heap(&dev,&ch,&big);AztHeap *churn=azt_heap_for_ptr(&ch);assert(churn);
        for(unsigned i=0;i<160000;++i){
            SIZE_T handle=ch.cpu+(SIZE_T)i*32u;
            AztDesc *slot=azt_slot(churn,handle,1);
            assert(slot&&slot->generation==churn->generation&&slot->shadow&&!slot->shadow_valid);
            slot->shadow_valid=1;
        }
        assert(!azt_incomplete&&azt_desc_used==before+160000u);
        for(unsigned i=0;i<160000;i+=97)assert(azt_slot(churn,ch.cpu+(SIZE_T)i*32u,0));
        assert(azt_slot(azt_heap_for_ptr(&host),source_cpu.ptr,0));
        if(!pass)high=azt_desc_allocated;else assert(azt_desc_allocated==high);
        heap_destroy(&ch);
        assert(!azt_slot(churn,ch.cpu,0));
        azt_reap_heaps();assert(azt_desc_used==before);
    }
    /* Thousands of sequential heap/root creations at exactly reused addresses
       must not poison live records or reuse a previous recording's binding. */
    ID3D12DescriptorHeap transient={&hv,0x20000000u,0,NULL};
    D3D12_DESCRIPTOR_HEAP_DESC one={D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,1,0};
    ID3D12RootSignature temp={.lpVtbl=&rsv};
    for(unsigned i=0;i<6000;++i){
        sr_trace_heap(&dev,&transient,&one);assert(azt_heap_for_ptr(&transient));
        assert(azt_slot(azt_heap_for_ptr(&transient),transient.cpu,1));
        heap_destroy(&transient);
        AztRoot *row=azt_root_slot(&temp,1);assert(row);uint64_t id=row->life->id;
        root_destroy(&temp);assert(!azt_root_slot(&temp,0));
        row=azt_root_slot(&temp,1);assert(row&&row->life->id!=id&&!row->complete);
        root_destroy(&temp);
    }
    azt_reap_heaps();azt_reap_roots();
    assert(!azt_incomplete&&azt_desc_used==before&&azt_root_used==1&&azt_root_reclaimed>=12000);
    assert(azt_bound_root(&s,0)==r);
    assert(azt_pso_get(&pso,&meta)&&azt_pso_root_matches(&meta,&s));
    uint64_t root_id=r->life->id;
    root_destroy(&rs);assert(!azt_bound_root(&s,0));
    r=azt_root_slot(&rs,1);assert(r&&r->life->id!=root_id&&!azt_bound_root(&s,0));
    s.trace_graphics_root_id=r->life->id;
    assert(azt_bound_root(&s,0)==r&&!azt_pso_root_matches(&meta,&s));
    puts("PASS: 640000 descriptor lifetimes, recycled shadow slots, 6000 heaps, 12000 roots, ambiguous ranges and stale recording rejection");
    /* Destroy a resource with live descriptor and state metadata; reusing
       its exact address must not revive old state or descriptors. */
    AztHeap *rh=azt_heap_for_ptr(&rt);
    AztDesc *old_desc=azt_slot(rh,target_cpu.ptr,0);assert(old_desc&&old_desc->life);
    unsigned long long old_id=old_desc->life->identity;
    assert(azt_state_for_desc(old_desc));
    res_destroy(&target);
    assert(!azt_slot(rh,target_cpu.ptr,0)&&!azt_state(&target,0));
    target=tex(3840,1600);
    AztState *fresh=azt_state(&target,1);
    assert(fresh&&!fresh->known&&fresh->life->identity!=old_id);
    assert(!azt_slot(rh,target_cpu.ptr,0));
    sr_trace_rtv(&target,NULL,target_cpu);
    assert(azt_state_for_desc(azt_slot(rh,target_cpu.ptr,0))==fresh);
    res_destroy(&target);
    for(unsigned i=0;i<20000u;++i){
        target=tex(3840,1600);
        fresh=azt_state(&target,1);assert(fresh&&!fresh->known);
        res_destroy(&target);assert(!azt_state(&target,0));
    }
    assert(!azt_incomplete&&azt_state_reclaimed>=20000u);
    /* Reproduce the previous 32-entry collision failure at low occupancy. */
    enum { collisions = 33 };
    const unsigned count=AZT_STATES*(collisions-1u)+1u;
    ID3D12Resource *many=(ID3D12Resource *)calloc(count,sizeof(*many));assert(many);
    unsigned hits[AZT_STATES]={0},bucket=AZT_STATES;
    for(unsigned i=0;i<count;++i){
        unsigned k=azt_hashptr((UINT64)(uintptr_t)&many[i],AZT_STATES-1);
        if(++hits[k]==collisions){bucket=k;break;}
    }
    assert(bucket<AZT_STATES);
    ID3D12Resource *same[collisions];unsigned n=0;
    for(unsigned i=0;i<count&&n<collisions;++i)
        if(azt_hashptr((UINT64)(uintptr_t)&many[i],AZT_STATES-1)==bucket){
            same[n]=&many[i];*same[n++]=tex(1,1);
        }
    assert(n==collisions);
    for(unsigned i=0;i<n;++i){AztState *a=azt_state(same[i],1);assert(a);a->known=1;}
    assert(!azt_incomplete);
    res_destroy(same[3]);assert(!azt_state(same[3],0));
    assert(azt_state(same[0],0)->known&&azt_state(same[n-1],0)->known);
    *same[3]=tex(1,1);assert(!azt_state(same[3],1)->known);

    /* Reclaim a retired entry in a different bucket when the pool fills.
       An actually full live pool still fails closed. */
    ID3D12Resource *pool=calloc(AZT_STATES+2u,sizeof(*pool));assert(pool);
    azt_state_reclaim_pool();
    unsigned populated=0;
    while(azt_state_used<AZT_STATES){
        pool[populated]=tex(1,1);assert(azt_state(&pool[populated++],1));
    }
    ID3D12Resource *retired=NULL;
    for(unsigned i=0;i<populated&&!retired;++i)
        if(azt_hashptr((UINT64)(uintptr_t)&pool[i],AZT_STATES-1)!=bucket)retired=&pool[i];
    assert(retired);
    res_destroy(retired);
    unsigned reclaimed=azt_state_reclaimed;
    res_destroy(same[3]);
    *same[3]=tex(1,1);assert(azt_state(same[3],1));
    /* First consume the same-bucket retirement, then force a cross-bucket sweep. */
    unsigned extra=populated;
    while(azt_hashptr((UINT64)(uintptr_t)&pool[extra],AZT_STATES-1)==azt_hashptr((UINT64)(uintptr_t)retired,AZT_STATES-1)){
        /* All unused pool addresses are available for selecting a different bucket. */
        assert(++extra<AZT_STATES+1u);
    }
    pool[extra]=tex(1,1);assert(azt_state(&pool[extra],1));
    assert(azt_state_reclaimed==reclaimed+2u&&!azt_incomplete);
    /* Publication failure remains fail closed, not an untracked live PSO. */
    ID3D12PipelineState rejected={.lpVtbl=&psv,.fail_store=1};
    sr_trace_pso(&pd,&rejected,1);
    assert(azt_incomplete&&!azt_pso_get(&rejected,&meta));
    /* Restore the pre-failure test fixture to independently test resource cap. */
    azt_incomplete=0;
    ID3D12Resource full=tex(1,1);
    assert(!azt_state(&full,1)&&azt_incomplete);
    assert(azt_state(same[n-1],0)->known);
    res_destroy(&full);res_destroy(&pool[extra]);
    for(unsigned i=0;i<populated;++i)res_destroy(&pool[i]);
    free(pool);
    for(unsigned i=0;i<n;++i)res_destroy(same[i]);
    free(many);res_destroy(&scene);res_destroy(&output);
    puts("PASS: metadata propagation, 20000 PSOs, publication failure, route gates, stale handles, 160000 descriptors, resource lifetime, exact address reuse, 20000 lifetimes, collision chains, cross-bucket reclaim and live capacity (host doubles)");return 0;
}
