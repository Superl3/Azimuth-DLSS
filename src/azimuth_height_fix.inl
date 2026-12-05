/* Azimuth 1.0.4: keep 800 only when the title-start normalizer returns 720.
   The launcher continues to own geometry generation, including aspect. */
static int azimuth_install_height_fix(void) {
    static const BYTE call_signature[]={
        0x4d,0x8b,0xc1,0x48,0x8b,0xd6,0x48,0x8b,0xcf,0xe8,0x2d,0xfe,0xff,0xff,
        0x89,0x07,0x4d,0x8b,0xc6,0x48,0x8b,0xd6,0x48,0x8b,0xcf
    };
    static const BYTE normalizer_signature[]={
        0x48,0x89,0x5c,0x24,0x10,0x56,0x48,0x83,0xec,0x50,0x8b,0x19,0x33,0xf6,
        0x89,0x74,0x24,0x70,0x41,0x38,0x30,0x75,0x7c,0x4c,0x8b,0xc2,0x48,0x89,
        0x7c,0x24,0x60,0x48
    };
    BYTE *image=(BYTE *)GetModuleHandleW(NULL);
    if(!image)return 0;
    const IMAGE_DOS_HEADER *dos=(const IMAGE_DOS_HEADER *)image;
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<(LONG)sizeof(*dos)||dos->e_lfanew>0x1000)return 0;
    const IMAGE_NT_HEADERS64 *pe=(const IMAGE_NT_HEADERS64 *)(image+dos->e_lfanew);
    if(pe->Signature!=IMAGE_NT_SIGNATURE||pe->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64||
       pe->FileHeader.TimeDateStamp!=0x6ae393eb||pe->OptionalHeader.SizeOfImage!=0x8a2000||
       memcmp(image+0x10ab5,call_signature,sizeof(call_signature))||
       memcmp(image+0x108f0,normalizer_signature,sizeof(normalizer_signature)))return 0;

    SYSTEM_INFO sys;
    GetSystemInfo(&sys);
    const uintptr_t step=sys.dwAllocationGranularity;
    const uintptr_t base=(uintptr_t)image;
    BYTE *page=NULL;
    for(uintptr_t distance=step;distance<=0x04000000&&base>distance;distance+=step){
        page=VirtualAlloc((void *)(base-distance),sys.dwPageSize,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        if(page)break;
    }
    if(!page)return 0;
    BYTE *thunk=page+0xf0;
    /* Calls the original with unchanged arguments and Win64 shadow space.
       RDI is the startup caller's input pointer and is preserved by the callee. */
    BYTE code[]={
        0x48,0x83,0xec,0x28,               /* sub rsp, 40 */
        0xe8,0,0,0,0,                     /* call original */
        0x48,0x83,0xc4,0x28,               /* add rsp, 40 */
        0x3d,0xd0,0x02,0,0,               /* cmp eax, 720 */
        0x75,0x0d,                         /* jne return */
        0x81,0x3f,0x20,0x03,0,0,          /* cmp dword ptr [rdi], 800 */
        0x75,0x05,                         /* jne return */
        0xb8,0x20,0x03,0,0,               /* mov eax, 800 */
        0xc3
    };
    int32_t original=(int32_t)((intptr_t)(image+0x108f0)-(intptr_t)(thunk+9));
    int32_t redirect=(int32_t)((intptr_t)thunk-(intptr_t)(image+0x10ac3));
    memcpy(code+5,&original,sizeof(original));
    memcpy(thunk,code,sizeof(code));
    /* Windows x64 unwind metadata for the four-byte stack allocation. */
    const BYTE unwind[]={1,4,1,0,4,0x42,0,0};
    memcpy(page+0x30,unwind,sizeof(unwind));
    RUNTIME_FUNCTION *entry=(RUNTIME_FUNCTION *)(page+0x20);
    entry->BeginAddress=0xf0;
    entry->EndAddress=0xf0+sizeof(code);
    entry->UnwindData=0x30;
    DWORD protection;
    if((redirect&0xff)!=0x2d||
       !VirtualProtect(page,sys.dwPageSize,PAGE_EXECUTE_READ,&protection)||
       !FlushInstructionCache(GetCurrentProcess(),thunk,sizeof(code))||
       !RtlAddFunctionTable(entry,1,(DWORD64)(uintptr_t)page)){
        VirtualFree(page,0,MEM_RELEASE);
        return 0;
    }

    /* Keep the CALL opcode and the low displacement byte. The remaining
       displacement bytes fit in an aligned atomic write. */
    BYTE *slot=image+0x10ac0;
    LONG64 expected,replacement;
    BYTE patch[8];
    memcpy(patch,call_signature+11,sizeof(patch));
    memcpy(&expected,patch,sizeof(expected));
    memcpy(patch,(const BYTE *)&redirect+1,3);
    memcpy(&replacement,patch,sizeof(replacement));
    if(!VirtualProtect(slot,sizeof(expected),PAGE_EXECUTE_READWRITE,&protection)){
        RtlDeleteFunctionTable(entry);
        VirtualFree(page,0,MEM_RELEASE);
        return 0;
    }
    LONG64 prior=InterlockedCompareExchange64((volatile LONG64 *)slot,replacement,expected);
    DWORD unused;
    FlushInstructionCache(GetCurrentProcess(),slot,sizeof(expected));
    VirtualProtect(slot,sizeof(expected),protection,&unused);
    if(prior!=expected){
        RtlDeleteFunctionTable(entry);
        VirtualFree(page,0,MEM_RELEASE);
        return 0;
    }
    return 1;
}
