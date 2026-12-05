/* Opt-in actual high-resolution UI suffix. No replay of depth/stencil
   variants, no guessed roots or descriptors. Existing game draw still runs.
   Private targets are owned by the exact preview recording/group. */
#define AZNUR_PSOS 24u
static SRWLOCK aznur_pso_lock=SRWLOCK_INIT;
static struct {ID3D12PipelineState *original,*variant;int pair;} aznur_psos[AZNUR_PSOS];
static unsigned aznur_pso_count;
static void aznur_native_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d,ID3D12PipelineState *original){
    DWORD ps[4],vs[4];
    if(!azsd_hash(&d->PS,ps)||!azsd_hash(&d->VS,vs))return;
    int pair=aznur_pair((const uint32_t *)ps,(const uint32_t *)vs);
    if(!pair)return;
    const D3D12_RENDER_TARGET_BLEND_DESC *b=&d->BlendState.RenderTarget[0];
    if(!d->pRootSignature||d->NumRenderTargets!=1||d->RTVFormats[0]!=DXGI_FORMAT_R10G10B10A2_UNORM||
       d->DSVFormat!=DXGI_FORMAT_UNKNOWN||d->DepthStencilState.DepthEnable||d->DepthStencilState.StencilEnable||
       !b->BlendEnable||b->LogicOpEnable||b->SrcBlend!=D3D12_BLEND_ONE||b->DestBlend!=D3D12_BLEND_INV_SRC_ALPHA||
       b->BlendOp!=D3D12_BLEND_OP_ADD||b->RenderTargetWriteMask!=D3D12_COLOR_WRITE_ENABLE_ALL||
       d->BlendState.AlphaToCoverageEnable||d->SampleMask!=UINT_MAX||d->SampleDesc.Count!=1||d->SampleDesc.Quality||
       d->PrimitiveTopologyType!=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE||d->RasterizerState.FillMode!=D3D12_FILL_MODE_SOLID||
       d->StreamOutput.NumEntries||d->GS.BytecodeLength||d->HS.BytecodeLength||d->DS.BytecodeLength)return;
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support={0};support.Format=DXGI_FORMAT_R16G16B16A16_UNORM;
    const D3D12_FORMAT_SUPPORT1 need=D3D12_FORMAT_SUPPORT1_TEXTURE2D|D3D12_FORMAT_SUPPORT1_RENDER_TARGET|
        D3D12_FORMAT_SUPPORT1_BLENDABLE|D3D12_FORMAT_SUPPORT1_SHADER_LOAD;
    if(FAILED(ID3D12Device_CheckFeatureSupport(g_device,D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support)))||
       (support.Support1&need)!=need)return;
    AcquireSRWLockExclusive(&aznur_pso_lock);
    for(unsigned i=0;i<aznur_pso_count;++i)if(aznur_psos[i].original==original)goto done;
    if(aznur_pso_count>=AZNUR_PSOS)goto done;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc=*d;
    desc.RTVFormats[0]=support.Format;
    /* Preserve native RGB blend. Alpha records source-over opacity,
       rather than the native RGB10A2 alpha channel's unrelated semantics. */
    desc.BlendState.RenderTarget[0].SrcBlendAlpha=D3D12_BLEND_ONE;
    desc.BlendState.RenderTarget[0].DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;
    desc.BlendState.RenderTarget[0].BlendOpAlpha=D3D12_BLEND_OP_ADD;
    desc.CachedPSO.pCachedBlob=NULL;desc.CachedPSO.CachedBlobSizeInBytes=0;
    ID3D12PipelineState *variant=NULL;
    HRESULT hr=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&variant);
    if(SUCCEEDED(hr)&&variant){
        ID3D12PipelineState_AddRef(original);unsigned i=aznur_pso_count++;
        aznur_psos[i].original=original;aznur_psos[i].variant=variant;aznur_psos[i].pair=pair;
        log_msg("UI NATIVE_PSO pair=%d ready=1 originalColorBlend=1 depth=0 stencil=0",pair);
    }else{
        if(variant)ID3D12PipelineState_Release(variant);
        log_msg("UI NATIVE_PSO pair=%d ready=0 hr=%08lx",pair,(unsigned long)hr);
    }
done: ReleaseSRWLockExclusive(&aznur_pso_lock);
}
static ID3D12PipelineState *aznur_variant(ID3D12PipelineState *original,int *pair){
    ID3D12PipelineState *variant=NULL;
    AcquireSRWLockShared(&aznur_pso_lock);
    for(unsigned i=0;i<aznur_pso_count;++i)if(aznur_psos[i].original==original){
        variant=aznur_psos[i].variant;*pair=aznur_psos[i].pair;break;
    }
    ReleaseSRWLockShared(&aznur_pso_lock);return variant;
}
static ID3D12Resource *aznur_texture(UINT w,UINT h,DXGI_FORMAT fmt,D3D12_RESOURCE_FLAGS flags,D3D12_RESOURCE_STATES state){
    D3D12_HEAP_PROPERTIES heap={0};heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d={0};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;
    d.DepthOrArraySize=1;d.MipLevels=1;d.Format=fmt;d.SampleDesc.Count=1;d.Flags=flags;
    ID3D12Resource *res=NULL;
    if(FAILED(ID3D12Device_CreateCommittedResource(g_device,&heap,D3D12_HEAP_FLAG_NONE,&d,state,NULL,&IID_ID3D12Resource,(void **)&res)))return NULL;
    return res;
}
static int aznur_allocate(AzvisFrame *v,ID3D12GraphicsCommandList *cl){
    AznurFrame *u=&v->ui;
    if(!u->prefix&&v->reuse&&v->reuse->ui.prefix){
        *u=v->reuse->ui;memset(&v->reuse->ui,0,sizeof(v->reuse->ui));
        if(u->applied){
            hooks_transition(cl,u->black,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            hooks_transition(cl,u->white,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            hooks_transition(cl,u->composed,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        memset(&u->tail,0,sizeof(u->tail));u->sealed=0;u->applied=0;u->composite_serial=0;
    }
    if(!real_CreateDescriptorHeap||!real_ClearRenderTargetView||!real_CopyTextureRegion)return 0;
    if(!u->prefix)u->prefix=aznur_texture(azrp_profile.rw,azrp_profile.rh,DXGI_FORMAT_R10G10B10A2_UNORM,D3D12_RESOURCE_FLAG_NONE,D3D12_RESOURCE_STATE_COPY_DEST);
    if(!u->black)u->black=aznur_texture(azrp_profile.ow,azrp_profile.oh,DXGI_FORMAT_R16G16B16A16_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET);
    if(!u->white)u->white=aznur_texture(azrp_profile.ow,azrp_profile.oh,DXGI_FORMAT_R16G16B16A16_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET);
    if(!u->prefix||!u->black||!u->white)return 0;
    if(!u->rtv){
        D3D12_DESCRIPTOR_HEAP_DESC h={0};h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;h.NumDescriptors=2;
        if(FAILED(real_CreateDescriptorHeap(g_device,&h,&IID_ID3D12DescriptorHeap,(void **)&u->rtv))||!u->rtv)return 0;
        D3D12_CPU_DESCRIPTOR_HANDLE a,b;
        u->rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(u->rtv,&a);
        b.ptr=a.ptr+ID3D12Device_GetDescriptorHandleIncrementSize(g_device,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        real_CreateRenderTargetView(g_device,u->black,NULL,a);real_CreateRenderTargetView(g_device,u->white,NULL,b);
    }
    return 1;
}
/* Same current native recording, no descriptor/root/IA state changes.
   Duplicate the original draw to both output-sized backgrounds. Every
   original draw still executes normally in the caller. */
static void aznur_record(AznurFrame *u,ID3D12GraphicsCommandList *cl,ListState *s,ID3D12Resource *native,
                         ID3D12PipelineState *variant,UINT count,UINT instances,int indexed,UINT first,INT base,UINT first_instance,
                         int restart){
    D3D12_CPU_DESCRIPTOR_HANDLE rt[2];u->rtv->lpVtbl->GetCPUDescriptorHandleForHeapStart(u->rtv,&rt[0]);
    rt[1].ptr=rt[0].ptr+ID3D12Device_GetDescriptorHandleIncrementSize(g_device,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if(restart){
        if(u->prefix_ready)hooks_transition(cl,u->prefix,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
        azvis_copy_layer_state(cl,u->prefix,0,native,D3D12_RESOURCE_STATE_RENDER_TARGET);
        hooks_transition(cl,u->prefix,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        u->prefix_ready=1;
        const FLOAT black[4]={0,0,0,0},white[4]={1,1,1,0};
        real_ClearRenderTargetView(cl,rt[0],black,0,NULL);real_ClearRenderTargetView(cl,rt[1],white,0,NULL);
    }
    D3D12_VIEWPORT vp=s->vp[0];vp.Width=(float)azrp_profile.ow;vp.Height=(float)azrp_profile.oh;
    D3D12_RECT sc={0,0,(LONG)azrp_profile.ow,(LONG)azrp_profile.oh};
    real_RSSetViewports(cl,1,&vp);real_RSSetScissorRects(cl,1,&sc);real_SetPipelineState(cl,variant);
    for(unsigned i=0;i<2;++i){
        real_OMSetRenderTargets(cl,1,&rt[i],FALSE,NULL);
        if(indexed)real_DrawIndexedInstanced(cl,count,instances,first,base,first_instance);
        else real_DrawInstanced(cl,count,instances,first,first_instance);
    }
    real_SetPipelineState(cl,s->pso);
    real_OMSetRenderTargets(cl,s->num_rtv,s->rtv,s->rtv_single,NULL);
    real_RSSetViewports(cl,s->num_vp,s->vp);real_RSSetScissorRects(cl,s->num_sc,s->sc);
}
static int aznur_final_ready(const AzvisFrame *v,const ListState *s,const AzHdrContract *h,ID3D12Resource *target){
    if(!azvis_native_ui||!s->ui_pass_known||s->ui_pass_active||!v->ui.sealed||!v->ui.tail.draws||!v->ui.prefix_ready||!v->ui.black||!v->ui.white||
       !v->ui.prefix||azsl_fg_requested_for_blur()!=0||s->ui_work_serial!=aznur_current_serial())return 0;
    int adjacent=aznur_adjacent(v->composite_work,s->trace_work_seq,1)&&
        aznur_adjacent(v->ui.composite_serial,s->ui_work_serial,1);
    int clear=azvis_tail_proven(&s->trace_tail,v->composite_work,s->trace_work_seq,h->image,(uintptr_t)target)&&
        aznur_adjacent(v->ui.composite_serial,s->ui_work_serial,2);
    return adjacent||clear;
}
