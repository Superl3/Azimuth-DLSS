#pragma once
// Standalone D12.1 diagnostics only. Do not install hooks or change game state.
// DRED is opt-in and must be configured before the first D3D12 device.
void d121_enable_dred(){
    ComPtr<ID3D12DeviceRemovedExtendedDataSettings> settings;
    HRESULT hr=D3D12GetDebugInterface(IID_PPV_ARGS(&settings));
    std::printf("D121_DRED_SETUP requested=1 hr=%08lx available=%d\n",(unsigned long)hr,bool(settings));
    if(SUCCEEDED(hr)&&settings){
        settings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        settings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        std::printf("D121_DRED_CONFIG autoBreadcrumbs=1 pageFault=1\n");
    }
}
void d121_name(ID3D12Object *object,const std::wstring &name){
    if(object)object->SetName(name.c_str());
}
void d121_dred(ID3D12Device *device){
    if(!device)return;
    ComPtr<ID3D12DeviceRemovedExtendedData> dred;
    HRESULT hr=device->QueryInterface(IID_PPV_ARGS(&dred));
    std::printf("D121_DRED_QUERY hr=%08lx available=%d\n",(unsigned long)hr,bool(dred));
    if(FAILED(hr)||!dred)return;
    D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT crumbs{};
    hr=dred->GetAutoBreadcrumbsOutput(&crumbs);
    std::printf("D121_DRED_BREADCRUMBS hr=%08lx head=%p\n",(unsigned long)hr,crumbs.pHeadAutoBreadcrumbNode);
    if(SUCCEEDED(hr)){
        unsigned count=0;
        auto *n=crumbs.pHeadAutoBreadcrumbNode;
        for(;n&&count<64;n=n->pNext,++count){
            const UINT last=n->pLastBreadcrumbValue?*n->pLastBreadcrumbValue:UINT_MAX;
            std::printf("D121_DRED_NODE ordinal=%u list=%p queue=%p count=%u last=%u listName=%ls queueName=%ls\n",
                count,n->pCommandList,n->pCommandQueue,n->BreadcrumbCount,last,
                n->pCommandListDebugNameW?n->pCommandListDebugNameW:L"(unknown)",
                n->pCommandQueueDebugNameW?n->pCommandQueueDebugNameW:L"(unknown)");
            if(n->pCommandHistory&&last!=UINT_MAX&&last<=n->BreadcrumbCount){
                const UINT first=last>8?last-8:0;
                const UINT end=n->BreadcrumbCount-last<8?n->BreadcrumbCount:last+8;
                for(UINT i=first;i<end;++i)
                    std::printf("D121_DRED_OP node=%u index=%u op=%u\n",count,i,(unsigned)n->pCommandHistory[i]);
            }
        }
        std::printf("D121_DRED_BREADCRUMBS_END nodes=%u truncated=%d\n",count,n!=nullptr);
    }
    D3D12_DRED_PAGE_FAULT_OUTPUT page{};
    hr=dred->GetPageFaultAllocationOutput(&page);
    std::printf("D121_DRED_PAGEFAULT hr=%08lx va=%016llx\n",(unsigned long)hr,ull(page.PageFaultVA));
    if(SUCCEEDED(hr)){
        auto allocations=[](const D3D12_DRED_ALLOCATION_NODE *n,const char *kind){
            unsigned count=0;
            for(;n&&count<64;n=n->pNext,++count)
                std::printf("D121_DRED_ALLOCATION kind=%s ordinal=%u type=%u name=%ls\n",
                    kind,count,(unsigned)n->AllocationType,n->ObjectNameW?n->ObjectNameW:L"(unknown)");
            std::printf("D121_DRED_ALLOCATIONS_END kind=%s count=%u truncated=%d\n",kind,count,n!=nullptr);
        };
        allocations(page.pHeadExistingAllocationNode,"existing");
        allocations(page.pHeadRecentFreedAllocationNode,"recentFreed");
    }
}
