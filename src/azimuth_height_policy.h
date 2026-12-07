#ifndef AZIMUTH_HEIGHT_POLICY_H
#define AZIMUTH_HEIGHT_POLICY_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <limits.h>
#include "owned_resolution_policy.h"
/* The only verified call site. All addresses are image-relative. */
enum {AZH_NORMALIZER_RVA=0x108f0,AZH_CALL_RVA=0x10abe,AZH_RETURN_RVA=0x10ac3,
      AZH_SLOT_RVA=0x10ac0,AZH_WINDOW_RVA=0x108f0,AZH_WINDOW_SIZE=0x220,
      AZH_THUNK_RVA=0xf0,AZH_FUNCTION_RVA=0x20,AZH_UNWIND_RVA=0x30,
      AZH_CALL_END=17,AZH_EPILOGUE=39,AZH_CODE_SIZE=44};
static inline unsigned azh_saved_height(const wchar_t *text,unsigned n){
    unsigned v=0;if(!text||!n||n>4)return 0;
    for(unsigned i=0;i<n;++i){
        if(text[i]<L'0'||text[i]>L'9')return 0;
        v=v*10u+(unsigned)(text[i]-L'0');
    }
    return v;
}
static inline int azh_profile(int saved,int fh2,int managed,int hdr,int fg,int postfx,AzOwnedResolution p){
    return saved==1&&fh2&&managed&&hdr==1&&!fg&&!postfx&&azres_request_valid(p)&&!p.automatic&&!p.allow_720&&
        p.render.w==1920&&p.render.h==800&&p.output.w==3840&&p.output.h==1600;
}
static inline int azh_rel32(uintptr_t from,uintptr_t to,int32_t *out){
    if(!out)return 0;
    if(to>=from){uintptr_t d=to-from;if(d>INT32_MAX)return 0;*out=(int32_t)d;}
    else{uintptr_t d=from-to;if(d>(uint64_t)INT32_MAX+1u)return 0;*out=d==(uint64_t)INT32_MAX+1u?INT32_MIN:-(int32_t)d;}
    return 1;
}
/* Preserve the request BEFORE the original call. RCX points to the input,
   which the original immediately reads. The 3-argument normalizer has no
   stack arguments. [rsp+20h] is outside its 32-byte home area.
   Keep RSP allocated until the one canonical add-rsp/ret epilogue. */
static inline int azh_build_thunk(uint8_t out[AZH_CODE_SIZE],uintptr_t address,uintptr_t original){
    static const uint8_t code[]={
        0x48,0x83,0xec,0x28,             /* sub rsp,40 */
        0x44,0x8b,0x11,                 /* mov r10d,[rcx] */
        0x44,0x89,0x54,0x24,0x20,       /* mov [rsp+32],r10d */
        0xe8,0,0,0,0,                   /* call original */
        0x3d,0xd0,0x02,0,0,             /* cmp eax,720 */
        0x75,0x0f,                     /* jne epilogue */
        0x81,0x7c,0x24,0x20,0x20,0x03,0,0, /* cmp [rsp+32],800 */
        0x75,0x05,                     /* jne epilogue */
        0xb8,0x20,0x03,0,0,             /* mov eax,800 */
        0x48,0x83,0xc4,0x28,0xc3        /* add rsp,40; ret */
    };
    _Static_assert(sizeof(code)==AZH_CODE_SIZE,"thunk length");
    int32_t rel;if(!out||address>UINTPTR_MAX-AZH_CALL_END||!azh_rel32(address+AZH_CALL_END,original,&rel))return 0;
    memcpy(out,code,sizeof(code));memcpy(out+AZH_CALL_END-4,&rel,4);return 1;
}
/* Original CALL starts two bytes before the aligned slot. Keep opcode
   and low displacement byte unchanged. The remaining three bytes and
   the following five identical instruction bytes are one atomic CAS. */
static inline int azh_build_slot(const uint8_t call[10],uintptr_t base,uintptr_t thunk,uint64_t *old,uint64_t *next){
    int32_t original,redirect;
    if(!call||!old||!next||call[0]!=0xe8||base>UINTPTR_MAX-AZH_RETURN_RVA||
       !azh_rel32(base+AZH_RETURN_RVA,base+AZH_NORMALIZER_RVA,&original)||
       !azh_rel32(base+AZH_RETURN_RVA,thunk,&redirect))return 0;
    int32_t actual;memcpy(&actual,call+1,4);
    if(actual!=original||(uint8_t)redirect!=(uint8_t)original||((base+AZH_SLOT_RVA)&7u))return 0;
    uint8_t bytes[8];memcpy(bytes,call+2,8);memcpy(old,bytes,8);
    memcpy(bytes,(const uint8_t *)&redirect+1,3);memcpy(next,bytes,8);
    return *old!=*next;
}
#endif
