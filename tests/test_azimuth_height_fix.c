#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <stdarg.h>
static void log_msg(const char *fmt,...){(void)fmt;}
#include "../src/azimuth_height_fix.inl"

static void policy(void){
    AzOwnedResolution p={0};AzSRSize out={3840,1600};
    assert(azh_saved_height(L"800",3)==800);
    assert(azh_saved_height(L"720",3)==720);
    assert(azh_saved_height(L"1080",4)==1080);
    assert(!azh_saved_height(L"8x0",3)&&!azh_saved_height(L"-800",4)&&!azh_saved_height(L"80000",5)&&!azh_saved_height(L"",0));
    assert(azres_from_ini(0,800,out,0,&p)&&azh_profile(1,1,1,1,0,0,p));
    assert(!azh_profile(0,1,1,1,0,0,p)&&!azh_profile(1,0,1,1,0,0,p)&&!azh_profile(1,1,0,1,0,0,p));
    assert(!azh_profile(1,1,1,0,0,0,p)&&!azh_profile(1,1,1,1,1,0,p)&&!azh_profile(1,1,1,1,0,1,p));
    assert(azres_from_ini(0,720,out,1,&p)&&!azh_profile(1,1,1,1,0,0,p));
    assert(azres_from_ini(0,1080,out,0,&p)&&!azh_profile(1,1,1,1,0,0,p));
    assert(azres_from_ini(0,0,out,0,&p)&&!azh_profile(1,1,1,1,0,0,p));
    int32_t disp;assert(azh_rel32(0x1000,0x1000,&disp)&&!disp);
    assert(azh_rel32(0x1000,0x80000fff,&disp)&&disp==INT32_MAX);
    assert(!azh_rel32(0x1000,0x80001000,&disp));
    assert(azh_rel32(0x80001000,0x1000,&disp)&&disp==INT32_MIN);
    assert(!azh_rel32(0x80001001,0x1000,&disp));
    /* Synthetic caller with the observed relative call; remaining bytes
       are arbitrary fixture instructions, not proprietary game bytes. */
    uintptr_t base=UINT64_C(0x140000000),thunk=base-0x10000+AZH_THUNK_RVA;
    uint8_t call[10]={0xe8,0,0,0,0,0x90,0x90,0x90,0x90,0x90};
    assert(azh_rel32(base+AZH_RETURN_RVA,base+AZH_NORMALIZER_RVA,&disp));
    memcpy(call+1,&disp,4);
    uint64_t old,next;
    assert(azh_build_slot(call,base,thunk,&old,&next));
    assert(!memcmp((const uint8_t *)&old+3,(const uint8_t *)&next+3,5));
    assert(!azh_build_slot(call,base,thunk+1,&old,&next));
    call[1]^=1;assert(!azh_build_slot(call,base,thunk,&old,&next));
    assert(!azh_build_slot(call,base,base+AZH_NORMALIZER_RVA,&old,&next));
    puts("PASS: exact 800 profile; 720/1080 unchanged; bounded rel32 and aligned CALL publication");
}
static void hash_fixture(void){
    static const BYTE abc[32]={0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
    assert(azh_hash_memory("abc",3,abc)&&!azh_hash_memory("abd",3,abc));
    wchar_t dir[MAX_PATH],path[MAX_PATH];assert(GetTempPathW(ARRAYSIZE(dir),dir)&&GetTempFileNameW(dir,L"azh",0,path));
    HANDLE f=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);assert(f!=INVALID_HANDLE_VALUE);
    DWORD n;assert(WriteFile(f,"abc",3,&n,NULL)&&n==3);CloseHandle(f);
    assert(azh_hash_file(path,3,abc)&&!azh_hash_file(path,4,abc));
    f=CreateFileW(path,GENERIC_WRITE,0,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    assert(f!=INVALID_HANDLE_VALUE&&WriteFile(f,"abd",3,&n,NULL)&&n==3);CloseHandle(f);
    assert(!azh_hash_file(path,3,abc));assert(DeleteFileW(path));
    /* Never attempt to patch the test executable: wrong identity rejects. */
    assert(!azimuth_install_height_fix());
    puts("PASS: actual CNG SHA-256 file/memory digest, mutation/size mismatch, unknown executable rejection");
}
static void unwind_at(BYTE *page,RUNTIME_FUNCTION *entry,unsigned at){
    /* Simulate RSP after the prologue. Unwind must restore exactly the
       saved caller address, even at the conditional branch/epilogue. */
    DWORD64 stack[16]={0};stack[5]=0x123456789abcULL;
    CONTEXT ctx={0};ctx.ContextFlags=CONTEXT_FULL;
    ctx.Rsp=(DWORD64)(uintptr_t)stack;ctx.Rip=(DWORD64)(uintptr_t)(page+AZH_THUNK_RVA+at);
    PVOID data=NULL;DWORD64 estab=0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER,(DWORD64)(uintptr_t)page,ctx.Rip,entry,&ctx,&data,&estab,NULL);
    assert(ctx.Rip==stack[5]&&ctx.Rsp==(DWORD64)(uintptr_t)(stack+6));
}
static void machine_fixture(void){
    SYSTEM_INFO sys;GetSystemInfo(&sys);
    BYTE *page=VirtualAlloc(NULL,sys.dwPageSize,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);assert(page);
    BYTE *code=page+AZH_THUNK_RVA,*orig=page+0x200;
    /* Native x64 fixture: records original input to *R8, clobbers input
       after reading it, writes all four home slots, returns EDX. */
    static const BYTE fn[]={0x8b,0x01,0x41,0x89,0x00,
        0xc7,0x01,0x39,0x30,0,0,
        0x48,0x89,0x4c,0x24,0x08,0x48,0x89,0x54,0x24,0x10,
        0x4c,0x89,0x44,0x24,0x18,0x4c,0x89,0x4c,0x24,0x20,
        0x8b,0xc2,0xc3};
    memcpy(orig,fn,sizeof(fn));
    assert(azh_build_thunk(code,(uintptr_t)code,(uintptr_t)orig));
    RUNTIME_FUNCTION *entry=azh_make_entry(page);
    DWORD old;assert(VirtualProtect(page,sys.dwPageSize,PAGE_EXECUTE_READ,&old)&&FlushInstructionCache(GetCurrentProcess(),page,sys.dwPageSize));
    assert(RtlAddFunctionTable(entry,1,(DWORD64)(uintptr_t)page));
    typedef unsigned (*Fn)(unsigned *,unsigned,unsigned *);
    Fn call=(Fn)(void *)code;
    const unsigned req[]={720,800,1080},results[]={480,720,800,1080};
    for(unsigned i=0;i<3;++i)for(unsigned j=0;j<4;++j){
        unsigned x=req[i],seen=0;
        unsigned actual=call(&x,results[j],&seen);
        assert(actual==(req[i]==800&&results[j]==720?800:results[j]));
        assert(seen==req[i]&&x==12345);
    }
    DWORD64 image_base=0;
    assert(RtlLookupFunctionEntry((DWORD64)(uintptr_t)(code+AZH_CALL_END),&image_base,NULL)==entry);
    assert(image_base==(DWORD64)(uintptr_t)page);
    const unsigned points[]={4,7,12,AZH_CALL_END,22,24,32,34,AZH_EPILOGUE};
    for(unsigned i=0;i<sizeof(points)/sizeof(points[0]);++i)unwind_at(page,entry,points[i]);
    assert(RtlDeleteFunctionTable(entry));assert(VirtualFree(page,0,MEM_RELEASE));
    puts("PASS: executed production x64 thunk (12 inputs), preserved original call, pre-call snapshot, nine actual RtlVirtualUnwind PCs");
}
int wmain(int argc,wchar_t **argv){
    policy();hash_fixture();machine_fixture();
    if(argc==2){
        /* Read-only mapping, not running or injecting into the game. */
        assert(azh_hash_file(argv[1],AZH_FILE_SIZE,azh_disk_digest));
        HANDLE f=CreateFileW(argv[1],GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
        assert(f!=INVALID_HANDLE_VALUE);
        HANDLE map=CreateFileMappingW(f,NULL,PAGE_READONLY|SEC_IMAGE,0,0,NULL);assert(map);
        BYTE *image=MapViewOfFile(map,FILE_MAP_READ,0,0,0);assert(image);
        assert(azh_image_valid(image));
        assert(UnmapViewOfFile(image));CloseHandle(map);CloseHandle(f);
        puts("PASS: installed Azimuth file digest and read-only mapped PE/code-window verification");
    }
    return 0;
}
