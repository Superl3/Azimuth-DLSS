/* Opt-in actual high-resolution UI suffix. Native depth writes remain;
   no depth-dependent color replay and no guessed root arguments. */
#define AZNUR_PSOS 64u
typedef struct {
    ID3D12PipelineState *original,*variant;
    ID3D12RootSignature *root;
    unsigned pair,n;
    int depth_independent;
    AznurReq req[AZNUR_MAX_REQ];
    AznurBinding binding[AZNUR_MAX_REQ];
    const char *reject;
} AznurPso;
static SRWLOCK aznur_pso_lock=SRWLOCK_INIT;
static AznurPso aznur_psos[AZNUR_PSOS];
static unsigned aznur_pso_count;
static volatile LONG aznur_registry_generation;
enum {NUR_NO_VARIANT,NUR_RECORDING,NUR_SHAPE,NUR_ROOT,NUR_BINDING,NUR_TARGET,NUR_GROUP,
      NUR_LINEAGE,NUR_BUDGET,NUR_ALLOC,NUR_SERIAL,NUR_RECORDED,NUR_GATE_COUNT};
static const char *const aznur_gate_name[NUR_GATE_COUNT]={
    "no_variant","recording_or_renderpass","viewport_or_state","root_schema","required_binding",
    "target_state_or_lifetime","no_live_group","postfx_copy_or_recording","suffix_budget","allocation","work_serial","recorded"};
static volatile LONG64 aznur_gate_counts[NUR_GATE_COUNT],aznur_root_counts[AZNUR_ROOT_BITS];
static const char *const aznur_root_name[AZNUR_ROOT_BITS]={
    "window_locked","metadata_incomplete","pso_metadata_absent","pso_identity_or_shader_invalid",
    "graphics_root_absent","observed_pso_root_mismatch","variant_root_mismatch"};
static volatile LONG64 aznur_applied,aznur_retired,aznur_not_sealed;
typedef struct {
    unsigned root_missing,rt_format,rt_state,rt_state_known,rt_same_recording;
    uint64_t pso_stamp,target_id,target_width,target_recording;
    unsigned target_height;
    uintptr_t target,observed_root;
} AznurDrawEvidence;
static void aznur_gate(unsigned gate,const ListState *s,const AznurPso *p,uint64_t resolve,unsigned req,const AznurDrawEvidence *e){
    LONG64 n=InterlockedIncrement64(&aznur_gate_counts[gate]);
    if(gate==NUR_ROOT)for(unsigned i=0;i<AZNUR_ROOT_BITS;++i)
        if(e->root_missing&(1u<<i))InterlockedIncrement64(&aznur_root_counts[i]);
    if(gate!=NUR_RECORDED&&(n<=4||(n%8192)==0)){
        log_msg("UI NATIVE_DRAW_GATE reason=%s count=%lld pair=%u pso=%p recording=%llu work=%llu resolve=%llu requirement=%u psoReject=%s rootMissing=0x%x psoStamp=%llu graphicsRoot=%p observedRoot=%p variantRoot=%p target=%p targetId=%llu targetSize=%llux%u targetFmt=%u targetState=%u targetStateKnown=%u targetRecording=%llu targetSameRecording=%u vp=%.2f,%.2f,%.2f,%.2f sc=%ld,%ld,%ld,%ld qpc=%lld",
            aznur_gate_name[gate],(long long)n,p->pair,(void *)p->original,
            s->trace_recording_id,s->trace_work_seq,resolve,req,p->reject?p->reject:"none",
            e->root_missing,(unsigned long long)e->pso_stamp,(void *)s->trace_graphics_rs,(void *)e->observed_root,(void *)p->root,
            (void *)e->target,(unsigned long long)e->target_id,(unsigned long long)e->target_width,e->target_height,e->rt_format,
            e->rt_state,e->rt_state_known,(unsigned long long)e->target_recording,e->rt_same_recording,
            (double)s->vp[0].TopLeftX,(double)s->vp[0].TopLeftY,(double)s->vp[0].Width,(double)s->vp[0].Height,
            (long)s->sc[0].left,(long)s->sc[0].top,(long)s->sc[0].right,(long)s->sc[0].bottom,azt_life_qpc());
    }
}
static void aznur_stats(uint64_t resolve){
    if(!azvis_native_ui)return;
    for(unsigned i=0;i<NUR_GATE_COUNT;++i)
        log_msg("UI NATIVE_GATE_COUNT gate=%s count=%lld resolve=%llu",aznur_gate_name[i],
            (long long)InterlockedCompareExchange64(&aznur_gate_counts[i],0,0),resolve);
    for(unsigned i=0;i<AZNUR_ROOT_BITS;++i)
        log_msg("UI NATIVE_ROOT_COUNT condition=%s count=%lld resolve=%llu overlap=1",aznur_root_name[i],
            (long long)InterlockedCompareExchange64(&aznur_root_counts[i],0,0),resolve);
    log_msg("UI NATIVE_COUNTS applied=%lld retired=%lld suffixUnsealed=%lld resolve=%llu displayVerified=0",
        (long long)InterlockedCompareExchange64(&aznur_applied,0,0),
        (long long)InterlockedCompareExchange64(&aznur_retired,0,0),
        (long long)InterlockedCompareExchange64(&aznur_not_sealed,0,0),resolve);
}
static void aznur_native_pso(const D3D12_GRAPHICS_PIPELINE_STATE_DESC *d,ID3D12PipelineState *original){
    DWORD ps[4],vs[4];
    if(!azsd_hash(&d->PS,ps)||!azsd_hash(&d->VS,vs))return;
    int pair=aznur_pair((const uint32_t *)ps,(const uint32_t *)vs);
    if(!pair)return;
    AcquireSRWLockExclusive(&aznur_pso_lock);
    for(unsigned i=0;i<aznur_pso_count;++i)if(aznur_psos[i].original==original)goto done;
    if(aznur_pso_count>=AZNUR_PSOS){log_msg("UI NATIVE_PSO_LIMIT capacity=%u",AZNUR_PSOS);goto done;}
    AznurPso *p=&aznur_psos[aznur_pso_count++];
    ID3D12PipelineState_AddRef(original);p->original=original;p->pair=(unsigned)pair;
    p->root=d->pRootSignature;
    const D3D12_RENDER_TARGET_BLEND_DESC *b=&d->BlendState.RenderTarget[0];
    const D3D12_DEPTH_STENCIL_DESC *ds=&d->DepthStencilState;
    p->depth_independent=aznur_depth_independent(ds->DepthEnable,ds->DepthFunc==D3D12_COMPARISON_FUNC_ALWAYS,ds->StencilEnable);
    if(!d->pRootSignature)p->reject="root_missing";
    else if(d->NumRenderTargets!=1)p->reject="rtv_count";
    else if(d->RTVFormats[0]!=DXGI_FORMAT_R10G10B10A2_UNORM)p->reject="rtv_format";
    else if(!p->depth_independent)p->reject="depth_or_stencil_dependent";
    else if(!b->BlendEnable||b->LogicOpEnable||b->SrcBlend!=D3D12_BLEND_ONE||b->DestBlend!=D3D12_BLEND_INV_SRC_ALPHA||
       b->BlendOp!=D3D12_BLEND_OP_ADD||b->RenderTargetWriteMask!=D3D12_COLOR_WRITE_ENABLE_ALL||
       d->BlendState.AlphaToCoverageEnable)p->reject="color_blend";
    else if(!aznur_single_sample(d->SampleDesc.Count,d->SampleDesc.Quality,d->SampleMask))p->reject="sample_mask_or_count";
    else if(d->PrimitiveTopologyType!=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE||d->RasterizerState.FillMode!=D3D12_FILL_MODE_SOLID||
       d->StreamOutput.NumEntries||d->GS.BytecodeLength||d->HS.BytecodeLength||d->DS.BytecodeLength)p->reject="raster_or_extra_stage";
    else{
        AzrpRootEvidence e={0};
        if(!azrp_schema_created(d->pRootSignature,&e))p->reject="root_metadata_unavailable";
        else{
            p->n=aznur_requirements(pair,p->req);
            for(unsigned i=0;i<p->n;++i)if(!aznur_resolve_binding(&p->req[i],e.row,e.rows,e.parameters,e.flags,e.overflow,&p->binding[i])){
                p->reject="exact_shader_register_unmapped";
                log_msg("UI NATIVE_PSO_SCHEMA_REJECT pair=%d requirement=%u stage=%u type=%u reg=%u",pair,i,p->req[i].stage,p->req[i].type,p->req[i].reg);break;
            }
        }
    }
    HRESULT hr=E_INVALIDARG;
    if(!p->reject){
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support={0};support.Format=DXGI_FORMAT_R16G16B16A16_UNORM;
        const D3D12_FORMAT_SUPPORT1 need=D3D12_FORMAT_SUPPORT1_TEXTURE2D|D3D12_FORMAT_SUPPORT1_RENDER_TARGET|
            D3D12_FORMAT_SUPPORT1_BLENDABLE|D3D12_FORMAT_SUPPORT1_SHADER_LOAD;
        hr=ID3D12Device_CheckFeatureSupport(g_device,D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support));
        if(FAILED(hr)||(support.Support1&need)!=need)p->reject="private_format_unsupported";
        else{
            D3D12_GRAPHICS_PIPELINE_STATE_DESC desc=*d;
            desc.RTVFormats[0]=support.Format;
            /* No color depends on depth for this exact variant. The original
               native draw is still issued with the original PSO and DSV. */
            desc.DSVFormat=DXGI_FORMAT_UNKNOWN;
            desc.DepthStencilState.DepthEnable=FALSE;
            desc.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
            desc.DepthStencilState.StencilEnable=FALSE;
            desc.BlendState.RenderTarget[0].SrcBlendAlpha=D3D12_BLEND_ONE;
            desc.BlendState.RenderTarget[0].DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;
            desc.BlendState.RenderTarget[0].BlendOpAlpha=D3D12_BLEND_OP_ADD;
            desc.CachedPSO.pCachedBlob=NULL;desc.CachedPSO.CachedBlobSizeInBytes=0;
            hr=real_CreateGraphicsPipelineState(g_device,&desc,&IID_ID3D12PipelineState,(void **)&p->variant);
            if(FAILED(hr)||!p->variant){
                if(p->variant)ID3D12PipelineState_Release(p->variant);
                p->variant=NULL;p->reject="create_failed";
            }
        }
    }
    /* Retain the exact root with the ready variant's bounded process-life
       registry. An unrelated recycled root address cannot inherit its schema. */
    if(p->variant)ID3D12RootSignature_AddRef(p->root);
    log_msg("UI NATIVE_PSO pair=%d pso=%p ready=%d reason=%s root=%p rtvCount=%u rtvFmt=%u depth=%d depthFunc=%d depthWrite=%d stencil=%d dsvFmt=%d sampleMask=0x%08x topology=%d fill=%d gs=%llu hs=%llu ds=%llu hr=%08lx",
        pair,(void *)original,p->variant!=NULL,p->reject?p->reject:"ok",(void *)d->pRootSignature,d->NumRenderTargets,(unsigned)d->RTVFormats[0],ds->DepthEnable,ds->DepthFunc,ds->DepthWriteMask,ds->StencilEnable,
        d->DSVFormat,d->SampleMask,d->PrimitiveTopologyType,d->RasterizerState.FillMode,
        (unsigned long long)d->GS.BytecodeLength,(unsigned long long)d->HS.BytecodeLength,(unsigned long long)d->DS.BytecodeLength,(unsigned long)hr);
    InterlockedIncrement(&aznur_registry_generation);
done: ReleaseSRWLockExclusive(&aznur_pso_lock);
}
static const AznurPso *aznur_variant(ID3D12PipelineState *original){
    static _Thread_local ID3D12PipelineState *last;
    static _Thread_local const AznurPso *cached;
    static _Thread_local LONG generation;
    LONG current=InterlockedCompareExchange(&aznur_registry_generation,0,0);
    if(last==original&&generation==current)return cached;
    const AznurPso *p=NULL;
    AcquireSRWLockShared(&aznur_pso_lock);
    for(unsigned i=0;i<aznur_pso_count;++i)if(aznur_psos[i].original==original){p=&aznur_psos[i];break;}
    generation=InterlockedCompareExchange(&aznur_registry_generation,0,0);
    last=original;cached=p;
    ReleaseSRWLockShared(&aznur_pso_lock);return p;
}
/* Same native binding objects, no heap/table/root/IA changes and no deferred
   read. Require exact typed slots and live SRV identities. CBV VA is the
   native observed argument; do not read/map it or extend its lifetime.
   Original native draw already uses these resources in this recording. */
static int aznur_bindings(ListState *s,const AznurPso *p,const AztDesc *target,unsigned *bad){
    *bad=UINT_MAX;
    ViewEntry dsvb;
    const ViewEntry *dsv=(s->has_dsv&&view_find(s->dsv.ptr,&dsvb))?&dsvb:NULL;
    if(s->has_dsv&&(!dsv||!dsv->resource))return 0;
    AztRoot *root=azt_bound_root(s,0);
    if(!root||p->root!=s->trace_graphics_rs||azt_incomplete)return 0;
    uint64_t valid=azrp_valid_tables(s,root,s->trace_tables_mask,s->tables);
    if(!azrp_restore_ok(s,root,s->trace_tables_mask,valid))return 0;
    for(unsigned i=0;i<p->n;++i){
        const AznurReq *q=&p->req[i];const AznurBinding *b=&p->binding[i];
        *bad=i;
        if(b->mode==AZRB_STATIC){if(q->type!=AZRB_SAMPLER)return 0;continue;}
        if(b->root>=AZRB_TABLES)return 0;
        uint64_t bit=azrb_bit(b->root);
        if(b->mode==AZRB_DIRECT){
            if(q->type!=AZRB_CBV||!(s->trace_graphics_cbv_mask&bit))return 0;
        }else if(b->mode==AZRB_CONSTANT){
            if(q->reg!=13||!(s->trace_graphics_constant_words[b->root]&1))return 0;
        }else if(b->mode==AZRB_TABLE){
            if(!(valid&bit))return 0;
            if(q->type==AZRB_SAMPLER){
                /* Check actual sampler slot bounds, not only table base. */
                unsigned hits=0;
                for(UINT h=0;h<s->num_heaps&&h<2;++h){
                    AztHeap *heap=azt_bound_heap(s,h);uintptr_t cpu;
                    if(heap&&heap->type==D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER&&
                       azroute_descriptor_cpu(s->tables[b->root].ptr,heap->gpu,heap->cpu,heap->inc,heap->count,b->offset,&cpu))++hits;
                }
                if(hits!=1)return 0;
            }else{
                AzvisReg reg={b->root,b->offset,AZRB_TABLE};AztDesc *d=azhdr_table_desc(s,&reg);
                if(!d||!d->shadow_valid||d->shadow_type!=q->type)return 0;
                if(q->type==AZRB_CBV){
                    if(!d->cbv_address||(d->cbv_address&255u)||d->cbv_bytes<q->min_bytes)return 0;
                }else if(q->type==AZRB_SRV){
                    if(!d->res||!azt_life_live(d->life)||!target||d->res==target->res||
                       (dsv&&d->res==dsv->resource)||d->desc.Dimension!=(D3D12_RESOURCE_DIMENSION)q->dimension||
                       (d->desc.Flags&D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))return 0;
                    /* A contradictory observed write state in this same
                       recording is a rejection. No new state transition
                       or inferred cross-recording state for native inputs. */
                    AztState *st=azt_state_for_desc(d);
                    D3D12_RESOURCE_STATES read=q->stage==AZRB_PS?D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE:D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                    if(st&&st->known&&st->list==s->list&&st->recording==s->trace_recording_id&&
                       st->state!=D3D12_RESOURCE_STATE_COMMON&&!(st->state&read))return 0;
                }else return 0;
            }
        }else return 0;
    }
    *bad=UINT_MAX;return 1;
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
                         int restart,const AznurScissor *clip){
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
    D3D12_RECT sc={clip->left,clip->top,clip->right,clip->bottom};
    real_RSSetViewports(cl,1,&vp);real_RSSetScissorRects(cl,1,&sc);real_SetPipelineState(cl,variant);
    for(unsigned i=0;i<2;++i){
        real_OMSetRenderTargets(cl,1,&rt[i],FALSE,NULL);
        if(indexed)real_DrawIndexedInstanced(cl,count,instances,first,base,first_instance);
        else real_DrawInstanced(cl,count,instances,first,first_instance);
    }
    real_SetPipelineState(cl,s->pso);
    real_OMSetRenderTargets(cl,s->num_rtv,s->rtv,s->rtv_single,s->has_dsv?&s->dsv:NULL);
    real_RSSetViewports(cl,s->num_vp,s->vp);real_RSSetScissorRects(cl,s->num_sc,s->sc);
}
static const char *aznur_final_reason(const AzvisFrame *v,const ListState *s,const AzHdrContract *h,ID3D12Resource *target,uint64_t target_id){
    if(!azvis_native_ui)return "disabled";
    if(!s->ui_pass_known||s->ui_pass_active)return "renderpass";
    if(!v->ui.tail.draws)return "no_recorded_draw";
    if(!v->ui.sealed)return "suffix_unsealed";
    if(!v->ui.prefix_ready||!v->ui.black||!v->ui.white||!v->ui.prefix)return "missing_private_input";
    if(azsl_fg_requested_for_blur()!=0)return "fg_requested";
    if(s->ui_work_serial!=aznur_current_serial())return "work_serial";
    int adjacent=aznur_adjacent(v->composite_work,s->trace_work_seq,1)&&
        aznur_adjacent(v->ui.composite_serial,s->ui_work_serial,1);
    int clear=azvis_tail_proven(&s->trace_tail,v->composite_work,s->trace_work_seq,h->image,(uintptr_t)target)&&
        aznur_adjacent(v->ui.composite_serial,s->ui_work_serial,2);
    int hdr_clear=s->trace_ui_hdr_tail.start==v->composite_work&&s->trace_ui_hdr_tail.serial==v->ui.composite_serial&&
        aznht_proven(&s->trace_ui_hdr_tail,s->trace_work_seq,s->ui_work_serial,s->trace_recording_id,
        h->image,h->image_id,(uintptr_t)target,target_id,(unsigned)h->image_state);
    return adjacent||clear||hdr_clear?NULL:"final_not_adjacent";
}
static int aznur_final_ready(const AzvisFrame *v,const ListState *s,const AzHdrContract *h,ID3D12Resource *target,uint64_t target_id){
    return aznur_final_reason(v,s,h,target,target_id)==NULL;
}
/* First few failing and newly admitted tails, independent of compact logging.
   Values are diagnostic only; never use a retained CPU address as admission. */
static void aznur_final_evidence(const AzvisFrame *v,const ListState *s,const AzHdrContract *h,
                                 ID3D12Resource *target,uint64_t target_id,uint64_t resolve,const char *reason){
    const AznurHdrTail *t=&s->trace_ui_hdr_tail;
    log_msg("UI NATIVE_TAIL resolve=%llu reason=%s recording=%llu compositeWork=%llu finalWork=%llu compositeSerial=%llu finalSerial=%llu currentSerial=%llu suffixWork=%llu suffixSerial=%llu suffixDraws=%u restarts=%u oldTailStage=%u hdrInvalid=%u hdrSourceRead=%u hdrClear=%u hdrFinal=%u hdrLost=%u image=%p imageId=%llu output=%p outputId=%llu clear=%p clearId=%llu imageState=%u",
        (unsigned long long)resolve,reason,s->trace_recording_id,v->composite_work,s->trace_work_seq,
        (unsigned long long)v->ui.composite_serial,(unsigned long long)s->ui_work_serial,(unsigned long long)aznur_current_serial(),
        (unsigned long long)v->ui.tail.work,(unsigned long long)v->ui.tail.serial,v->ui.tail.draws,v->ui.tail.restarts,
        s->trace_tail.stage,t->invalid,t->source_read,t->cleared,t->final,t->lost,
        (void *)h->image,(unsigned long long)h->image_id,(void *)target,(unsigned long long)target_id,
        (void *)t->clear,(unsigned long long)t->clear_id,(unsigned)h->image_state);
    for(unsigned i=0;i<t->events;++i){
        const AznurHdrEvent *e=&t->event[i];
        log_msg("UI NATIVE_TAIL_EVENT resolve=%llu index=%u kind=%u work=%llu serial=%llu resource=%p a=%u b=%u c=%u",
            (unsigned long long)resolve,i,e->kind,(unsigned long long)e->work,(unsigned long long)e->serial,(void *)e->resource,e->a,e->b,e->c);
    }
    if(!aznur_work_trace)return;
    AznurWorkEvent rows[AZNUR_WORK_HISTORY];memset(rows,0,sizeof(rows));
    AcquireSRWLockShared(&aznur_work_lock);
    memcpy(rows,aznur_work_history,sizeof(rows));
    ReleaseSRWLockShared(&aznur_work_lock);
    uint64_t first=v->ui.composite_serial,last=s->ui_work_serial;
    if(!first||last<first)return;
    if(last-first>=AZNUR_WORK_HISTORY){
        log_msg("UI NATIVE_WORK_HISTORY_TRUNCATED resolve=%llu delta=%llu capacity=%u",(unsigned long long)resolve,(unsigned long long)(last-first),AZNUR_WORK_HISTORY);
        first=last-(AZNUR_WORK_HISTORY-1u);
    }
    for(uint64_t serial=first;;++serial){
        const AznurWorkEvent *e=&rows[serial%AZNUR_WORK_HISTORY];
        if(e->serial==serial)log_msg("UI NATIVE_WORK_EVENT resolve=%llu serial=%llu list=%p recording=%llu work=%llu method=%s dst=%p src=%p pso=%p",
            (unsigned long long)resolve,(unsigned long long)serial,(void *)e->list,(unsigned long long)e->recording,
            (unsigned long long)e->work,e->method,(void *)e->dst,(void *)e->src,(void *)e->pso);
        else log_msg("UI NATIVE_WORK_MISSING resolve=%llu serial=%llu",(unsigned long long)resolve,(unsigned long long)serial);
        if(serial==last)break;
    }
}
