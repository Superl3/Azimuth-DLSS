/* Azimuth 1.0.4, exact verified executable: process-local 800p startup
   correction. No disk write, no change to NGX admission or 720p exception.
   Install once at the early owned D3D12 bootstrap. Do not hot-patch an
   already observed running game or claim arbitrary-build compatibility. */
#include <bcrypt.h>
#include "azimuth_height_policy.h"
static const BYTE azh_disk_digest[32]={
    0x56,0xd2,0xc9,0xcb,0x6c,0xcf,0x3a,0xe1,0x83,0x6d,0xee,0x96,0x76,0xb6,0x42,0x85,
    0xf3,0xa2,0x47,0xef,0xa2,0xd1,0x2c,0xf0,0x2c,0x6c,0x74,0x26,0x96,0xb3,0xb0,0x92};
static const BYTE azh_window_digest[32]={
    0x59,0x56,0x9c,0x47,0x0b,0xb7,0xd3,0xb5,0x78,0xe0,0xa0,0x5d,0xcc,0x70,0x53,0xe5,
    0x15,0x34,0x5e,0x12,0xb0,0x9a,0xb5,0x60,0x49,0x72,0xa0,0x3b,0x7d,0x24,0xa8,0xa7};
enum {AZH_FILE_SIZE=8613376,AZH_IMAGE_SIZE=0x8a2000};
typedef struct {BCRYPT_ALG_HANDLE alg;BCRYPT_HASH_HANDLE hash;} AzhHash;
static int azh_hash_start(AzhHash *h){
    memset(h,0,sizeof(*h));
    return BCryptOpenAlgorithmProvider(&h->alg,BCRYPT_SHA256_ALGORITHM,NULL,0)>=0&&
        BCryptCreateHash(h->alg,&h->hash,NULL,0,NULL,0,0)>=0;
}
static void azh_hash_end(AzhHash *h){
    if(h->hash)BCryptDestroyHash(h->hash);
    if(h->alg)BCryptCloseAlgorithmProvider(h->alg,0);
}
static int azh_hash_memory(const void *data,ULONG size,const BYTE expected[32]){
    AzhHash h;BYTE digest[32];
    int ok=azh_hash_start(&h)&&BCryptHashData(h.hash,(PUCHAR)data,size,0)>=0&&
        BCryptFinishHash(h.hash,digest,sizeof(digest),0)>=0&&!memcmp(digest,expected,sizeof(digest));
    azh_hash_end(&h);return ok;
}
static int azh_hash_file(const wchar_t *path,uint64_t size,const BYTE expected[32]){
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(f==INVALID_HANDLE_VALUE)return 0;
    LARGE_INTEGER length;AzhHash h={0};BYTE digest[32];uint64_t total=0;
    BYTE *buf=NULL;int ok=0;
    if(!GetFileSizeEx(f,&length)||length.QuadPart<0||(uint64_t)length.QuadPart!=size||!azh_hash_start(&h))goto done;
    buf=HeapAlloc(GetProcessHeap(),0,65536);
    if(!buf)goto done;
    for(;;){
        DWORD n=0;if(!ReadFile(f,buf,65536,&n,NULL))goto done;
        if(!n)break;
        if(total>size||n>size-total||BCryptHashData(h.hash,buf,n,0)<0)goto done;
        total+=n;
    }
    ok=total==size&&BCryptFinishHash(h.hash,digest,sizeof(digest),0)>=0&&!memcmp(digest,expected,sizeof(digest));
done:
    if(buf)HeapFree(GetProcessHeap(),0,buf);
    azh_hash_end(&h);CloseHandle(f);return ok;
}
/* Validate spans before dereferencing mapped PE headers or code. Only
   committed readable MEM_IMAGE pages belonging to the main image qualify. */
static int azh_image_span(const BYTE *image,size_t offset,size_t size,int executable){
    uintptr_t base=(uintptr_t)image;
    if(!size||offset>UINTPTR_MAX-base||size>UINTPTR_MAX-base-offset)return 0;
    uintptr_t p=base+offset,end=p+size;
    while(p<end){
        MEMORY_BASIC_INFORMATION m;
        if(!VirtualQuery((void *)p,&m,sizeof(m))||m.AllocationBase!=(void *)image||
           m.State!=MEM_COMMIT||m.Type!=MEM_IMAGE||(m.Protect&PAGE_GUARD))return 0;
        DWORD prot=m.Protect&0xffu;
        int rx=prot==PAGE_EXECUTE_READ||prot==PAGE_EXECUTE_READWRITE||prot==PAGE_EXECUTE_WRITECOPY;
        if(!rx&&(executable||(prot!=PAGE_READONLY&&prot!=PAGE_READWRITE&&prot!=PAGE_WRITECOPY)))return 0;
        uintptr_t region=(uintptr_t)m.BaseAddress;
        if(m.RegionSize>UINTPTR_MAX-region||region+m.RegionSize<=p)return 0;
        p=region+m.RegionSize;
    }
    return 1;
}
static int azh_image_valid(BYTE *image){
    if(!image||!azh_image_span(image,0,sizeof(IMAGE_DOS_HEADER),0))return 0;
    const IMAGE_DOS_HEADER *dos=(const IMAGE_DOS_HEADER *)image;
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<(LONG)sizeof(*dos)||dos->e_lfanew>0x1000||
       !azh_image_span(image,(size_t)dos->e_lfanew,sizeof(IMAGE_NT_HEADERS64),0))return 0;
    const IMAGE_NT_HEADERS64 *pe=(const IMAGE_NT_HEADERS64 *)(image+dos->e_lfanew);
    return pe->Signature==IMAGE_NT_SIGNATURE&&pe->FileHeader.Machine==IMAGE_FILE_MACHINE_AMD64&&
        pe->FileHeader.TimeDateStamp==0x6ae393eb&&pe->FileHeader.SizeOfOptionalHeader>=sizeof(IMAGE_OPTIONAL_HEADER64)&&
        pe->OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC&&pe->OptionalHeader.SizeOfImage==AZH_IMAGE_SIZE&&
        azh_image_span(image,AZH_WINDOW_RVA,AZH_WINDOW_SIZE,1)&&
        azh_hash_memory(image+AZH_WINDOW_RVA,AZH_WINDOW_SIZE,azh_window_digest);
}
static const BYTE azh_unwind[]={1,4,1,0,4,0x42,0,0};
static RUNTIME_FUNCTION *azh_make_entry(BYTE *page){
    memcpy(page+AZH_UNWIND_RVA,azh_unwind,sizeof(azh_unwind));
    RUNTIME_FUNCTION *entry=(RUNTIME_FUNCTION *)(page+AZH_FUNCTION_RVA);
    entry->BeginAddress=AZH_THUNK_RVA;entry->EndAddress=AZH_THUNK_RVA+AZH_CODE_SIZE;entry->UnwindData=AZH_UNWIND_RVA;
    return entry;
}
static int azh_reject(const char *why){
    log_msg("OWNED AZIMUTH_HEIGHT_FIX_REJECT reason=%s startupOnly=1 nativeSelector=1",why);
    return 0;
}
static int azimuth_install_height_fix(void){
    BYTE *image=(BYTE *)GetModuleHandleW(NULL);
    wchar_t path[MAX_PATH];DWORD n=GetModuleFileNameW(NULL,path,ARRAYSIZE(path));
    if(!n||n>=ARRAYSIZE(path)||!azh_hash_file(path,AZH_FILE_SIZE,azh_disk_digest))return azh_reject("disk_sha256");
    if(!azh_image_valid(image))return azh_reject("mapped_pe_or_code_sha256");
    SYSTEM_INFO sys;GetSystemInfo(&sys);
    const uintptr_t step=sys.dwAllocationGranularity,base=(uintptr_t)image;
    BYTE *page=NULL;const char *failure="near_allocation";
    if(!step||sys.dwPageSize<AZH_THUNK_RVA+AZH_CODE_SIZE)return azh_reject("system_page_geometry");
    for(uintptr_t d=step;d<=0x04000000u&&base>d;d+=step){
        page=VirtualAlloc((void *)(base-d),sys.dwPageSize,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        if(page)break;
    }
    if(!page)return azh_reject(failure);
    BYTE *thunk=page+AZH_THUNK_RVA,*slot=image+AZH_SLOT_RVA;
    uint64_t expected,replacement;DWORD protect=0,ignored;
    RUNTIME_FUNCTION *entry=NULL;
    int registered=0;
    if(!azh_build_thunk(thunk,(uintptr_t)thunk,base+AZH_NORMALIZER_RVA)||
       !azh_build_slot(image+AZH_CALL_RVA,base,(uintptr_t)thunk,&expected,&replacement)){
        failure="rel32_or_aligned_slot";goto fail;
    }
    entry=azh_make_entry(page);
    if(!VirtualProtect(page,sys.dwPageSize,PAGE_EXECUTE_READ,&protect)||
       !FlushInstructionCache(GetCurrentProcess(),thunk,AZH_CODE_SIZE)){
        failure="thunk_protect_or_flush";goto fail;
    }
    if(!RtlAddFunctionTable(entry,1,(DWORD64)(uintptr_t)page)){failure="unwind_registration";goto fail;}
    registered=1;
    /* Revalidate the entire code window just before publishing. */
    if(!azh_image_valid(image)){failure="mapped_code_changed";goto fail;}
    if(!VirtualProtect(slot,sizeof(expected),PAGE_EXECUTE_READWRITE,&protect)){
        failure="callsite_protection";goto fail;
    }
    LONG64 prior=InterlockedCompareExchange64((volatile LONG64 *)slot,(LONG64)replacement,(LONG64)expected);
    if((uint64_t)prior!=expected){
        if(!VirtualProtect(slot,sizeof(expected),protect,&ignored))
            log_msg("OWNED AZIMUTH_HEIGHT_FIX_WARN reason=callsite_protection_restore_failed published=0");
        failure="callsite_changed";goto fail;
    }
    /* Once published, a thread could already be inside the thunk. Its
       code and unwind table must survive even if rollback is attempted. */
    if(!FlushInstructionCache(GetCurrentProcess(),slot,sizeof(expected))){
        LONG64 seen=InterlockedCompareExchange64((volatile LONG64 *)slot,(LONG64)expected,(LONG64)replacement);
        int rolled=(uint64_t)seen==replacement;
        int flushed=FlushInstructionCache(GetCurrentProcess(),slot,sizeof(expected))!=0;
        int restored=VirtualProtect(slot,sizeof(expected),protect,&ignored)!=0;
        log_msg("OWNED AZIMUTH_HEIGHT_FIX_WARN reason=publish_flush_failed rollbackCAS=%d rollbackFlush=%d protectionRestored=%d thunkRetained=1 stateUncertain=1",
            rolled,flushed,restored);
        return 0; /* caller disables the owned profile; do not free thunk */
    }
    if(!VirtualProtect(slot,sizeof(expected),protect,&ignored)){
        /* Attempt rollback while the slot is still writable. */
        LONG64 seen=InterlockedCompareExchange64((volatile LONG64 *)slot,(LONG64)expected,(LONG64)replacement);
        int rolled=(uint64_t)seen==replacement;
        int flushed=FlushInstructionCache(GetCurrentProcess(),slot,sizeof(expected))!=0;
        int restored=VirtualProtect(slot,sizeof(expected),protect,&ignored)!=0;
        log_msg("OWNED AZIMUTH_HEIGHT_FIX_WARN reason=publish_protection_restore_failed rollbackCAS=%d rollbackFlush=%d protectionRestored=%d thunkRetained=1 stateUncertain=1",
            rolled,flushed,restored);
        return 0;
    }
    log_msg("OWNED AZIMUTH_HEIGHT_FIX_PROOF diskSHA256=1 mappedCodeSHA256=1 callRva=0x%x normalizerRva=0x%x unwind=1 startupOnly=1",AZH_CALL_RVA,AZH_NORMALIZER_RVA);
    return 1;
fail:
    if(registered&&!RtlDeleteFunctionTable(entry)){
        log_msg("OWNED AZIMUTH_HEIGHT_FIX_WARN reason=unwind_unregister_failed thunkRetained=1 published=0");
    }else VirtualFree(page,0,MEM_RELEASE);
    return azh_reject(failure);
}
