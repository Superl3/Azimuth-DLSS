#ifndef AZIMUTH_NATIVE_SR_POLICY_H
#define AZIMUTH_NATIVE_SR_POLICY_H
#include <stdint.h>
#include <string.h>
#include <wchar.h>

/* Startup-only selection. Legacy diagnostics keep their explicit launcher. */
typedef enum { AZP_LEGACY=0, AZP_NATIVE_SR=1, AZP_MANAGED_FG=2, AZP_INVALID=3 } AzPresentationMode;
static inline AzPresentationMode azp_parse(const wchar_t *s){
    if(s&&!wcscmp(s,L"NativeSR"))return AZP_NATIVE_SR;
    if(s&&!wcscmp(s,L"ManagedFG"))return AZP_MANAGED_FG;
    return AZP_INVALID;
}
static inline int azp_managed_allowed(AzPresentationMode m){return m==AZP_LEGACY||m==AZP_MANAGED_FG;}
static inline int azp_fg_start(AzPresentationMode m,unsigned requested){return azp_managed_allowed(m)&&requested==1;}
/* Only the known FH2 game chain request is eligible. The request is not
   proof of its actual buffers. The native DXGI path never rewrites it. */
enum { AZNP_BUFFERS=3, AZNP_RGB10=24, AZNP_FLIP_DISCARD=4, AZNP_SDR=0, AZNP_HDR=12 };
static inline int aznp_candidate_for(unsigned w,unsigned h,unsigned count,unsigned fmt,unsigned effect,int windowed,unsigned rw,unsigned rh,unsigned ow,unsigned oh){
    int size_ok=(rw&&rh&&w==rw&&h==rh)||(ow&&oh&&w==ow&&h==oh);
    return size_ok&&count==AZNP_BUFFERS&&fmt==AZNP_RGB10&&effect==AZNP_FLIP_DISCARD&&windowed;
}
static inline int aznp_candidate(unsigned w,unsigned h,unsigned count,unsigned fmt,unsigned effect,int windowed){
    return aznp_candidate_for(w,h,count,fmt,effect,windowed,2592u,1080u,3840u,1600u);
}
typedef struct {uintptr_t address;uint64_t lifetime;} AzNativeBuffer;
typedef struct {
    uintptr_t chain,chain3;
    uint64_t generation;
    AzNativeBuffer buffers[AZNP_BUFFERS];
    unsigned expected_color,color;
    int color_valid,changing,sampling,sampled,ready,blocked;
} AzNativeOutput;
static inline int aznp_matches(const AzNativeOutput *s,uintptr_t chain){
    return chain&&(chain==s->chain||chain==s->chain3);
}
static inline void aznp_block(AzNativeOutput *s){
    s->blocked=1;s->ready=0;s->sampling=0;s->sampled=0;s->changing=0;
    memset(s->buffers,0,sizeof(s->buffers));++s->generation;
}
static inline int aznp_register(AzNativeOutput *s,uintptr_t chain,uintptr_t chain3,unsigned expected,int hooks){
    if(s->blocked||s->chain||!chain||!chain3||!hooks){aznp_block(s);return 0;}
    s->chain=chain;s->chain3=chain3;s->expected_color=expected;s->generation=1;return 1;
}
static inline uint64_t aznp_change_begin(AzNativeOutput *s,uintptr_t chain,int resize,unsigned color){
    if(!aznp_matches(s,chain)||s->blocked)return 0;
    /* Only a repeated confirmed color value leaves the generation intact. */
    if(!resize&&s->color_valid&&s->color==color&&!s->changing)return 0;
    if(s->ready||s->changing){aznp_block(s);return 0;}
    ++s->generation;s->changing=1;s->color_valid=0;s->sampling=0;s->sampled=0;
    memset(s->buffers,0,sizeof(s->buffers));return s->generation;
}
static inline void aznp_change_end(AzNativeOutput *s,uint64_t generation,int resize,unsigned color,int success){
    if(!generation||s->blocked||generation!=s->generation||!s->changing)return;
    s->changing=0;if(!success){aznp_block(s);return;}
    if(!resize){s->color=color;s->color_valid=1;}
    /* Initial resize requires fresh successful color-space evidence. */
}
static inline int aznp_probe_needed(const AzNativeOutput *s){
    return s->chain&&!s->blocked&&!s->changing&&!s->sampling&&!s->sampled&&!s->ready;
}
static inline uint64_t aznp_probe_begin(AzNativeOutput *s,uintptr_t chain,int test){
    if(test||!aznp_matches(s,chain)||!aznp_probe_needed(s))return 0;
    s->sampling=1;return s->generation;
}
static inline int aznp_accept(AzNativeOutput *s,uint64_t generation,int presented,int shape,const AzNativeBuffer *buffers){
    if(!generation||generation!=s->generation||s->blocked||s->changing||!s->sampling)return 0;
    s->sampling=0;
    if(!presented)return 0;
    s->sampled=1;
    if(!s->color_valid||s->color!=s->expected_color||!shape||!buffers)return 0;
    for(unsigned i=0;i<AZNP_BUFFERS;++i){
        if(!buffers[i].address||!buffers[i].lifetime)return 0;
        for(unsigned j=0;j<i;++j)
            if(buffers[i].address==buffers[j].address||buffers[i].lifetime==buffers[j].lifetime)return 0;
    }
    memcpy(s->buffers,buffers,sizeof(s->buffers));s->ready=1;return 1;
}
static inline int aznp_target(const AzNativeOutput *s,uintptr_t target,uint64_t lifetime){
    if(!s->ready||s->blocked||s->changing||!target||!lifetime)return 0;
    for(unsigned i=0;i<AZNP_BUFFERS;++i)
        if(s->buffers[i].address==target&&s->buffers[i].lifetime==lifetime)return 1;
    return 0;
}
/* Work admission only: a prior direct target does not authorize the next
   frame. The real Final must independently pass the live target check. */
static inline int aznp_recent_target(uint64_t prior,uint64_t observed){
    return observed&&observed<=prior&&prior-observed<=1;
}
#endif
