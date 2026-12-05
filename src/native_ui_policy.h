#ifndef AZIMUTH_NATIVE_UI_POLICY_H
#define AZIMUTH_NATIVE_UI_POLICY_H
#include <stdint.h>
#include <string.h>
#include "replay_binding_policy.h"
/* Exact pairs observed in the game's 720p PSO creation log; the locally
   inspected pixel shaders have no SV_Position input or writes other than
   the color target. The VS outputs clip-space position. The private color
   pass is independent of depth only for disabled or ALWAYS depth tests.
   Stencil or any other depth comparison is deliberately excluded. */
static inline int aznur_pair(const uint32_t ps[4],const uint32_t vs[4]){
    static const uint32_t p[][4]={
        {0xe792b40f,0xe7f02048,0xe9d65bbf,0x7d0e9aa8},
        {0xdceb99b4,0x2fe179d4,0x1bf237a7,0x564d3e21},
        {0x6fe1ad18,0xd8997473,0x83fc3c0f,0x03d9db51}};
    static const uint32_t v[][4]={
        {0xdcca6aae,0x69d21c30,0xa1acdd95,0xcabeff6d},
        {0xc691132f,0xe8b69a3d,0x324bcde2,0x5706dbed},
        {0xc691132f,0xe8b69a3d,0x324bcde2,0x5706dbed}};
    for(unsigned i=0;i<3;++i)if(!memcmp(ps,p[i],16)&&!memcmp(vs,v[i],16))return (int)i+1;
    return 0;
}
enum {
    AZNUR_ROOT_WINDOW=1u<<0,AZNUR_ROOT_INCOMPLETE=1u<<1,
    AZNUR_ROOT_PSO_ABSENT=1u<<2,AZNUR_ROOT_PSO_INVALID=1u<<3,
    AZNUR_ROOT_GRAPHICS_ABSENT=1u<<4,AZNUR_ROOT_OBSERVED_MISMATCH=1u<<5,
    AZNUR_ROOT_VARIANT_MISMATCH=1u<<6,AZNUR_ROOT_BITS=7
};
static inline unsigned aznur_root_missing(int window,int incomplete,int meta_known,int meta_valid,
                                          uintptr_t graphics,uintptr_t observed,uintptr_t variant){
    unsigned m=0;
    if(!window)m|=AZNUR_ROOT_WINDOW;
    if(incomplete)m|=AZNUR_ROOT_INCOMPLETE;
    if(!meta_known)m|=AZNUR_ROOT_PSO_ABSENT;
    else if(!meta_valid)m|=AZNUR_ROOT_PSO_INVALID;
    if(!graphics)m|=AZNUR_ROOT_GRAPHICS_ABSENT;
    if(meta_valid&&observed!=graphics)m|=AZNUR_ROOT_OBSERVED_MISMATCH;
    if(variant!=graphics)m|=AZNUR_ROOT_VARIANT_MISMATCH;
    return m;
}
typedef struct {int32_t left,top,right,bottom;} AznurScissor;
static inline int aznur_scale_edge(int32_t edge,uint32_t from,uint32_t to,int32_t *out){
    if(edge<0||!from||!to||to>INT32_MAX||(uint32_t)edge>from)return 0;
    uint64_t value=(uint64_t)(uint32_t)edge*to;
    if(value%from)return 0;
    *out=(int32_t)(value/from);return 1;
}
/* Preserve the exact clip of known, clip-space UI shader pairs. A covering
   native scissor can extend outside its target. Clamp only to that target.
   Fractional output boundaries remain unsupported rather than rounding. */
static inline int aznur_scale_scissor(AznurScissor in,uint32_t rw,uint32_t rh,
                                      uint32_t ow,uint32_t oh,AznurScissor *out){
    if(!out||!rw||!rh||rw>INT32_MAX||rh>INT32_MAX||
       in.left<0||in.top<0||in.right<=in.left||in.bottom<=in.top)return 0;
    if(in.right>(int32_t)rw)in.right=(int32_t)rw;
    if(in.bottom>(int32_t)rh)in.bottom=(int32_t)rh;
    if(in.left>=in.right||in.top>=in.bottom)return 0;
    AznurScissor result;
    if(!aznur_scale_edge(in.left,rw,ow,&result.left)||
       !aznur_scale_edge(in.right,rw,ow,&result.right)||
       !aznur_scale_edge(in.top,rh,oh,&result.top)||
       !aznur_scale_edge(in.bottom,rh,oh,&result.bottom))return 0;
    *out=result;return 1;
}
/* The native draw (including any original depth writes) is never removed.
   Disable depth ONLY in the duplicate private color pass. For one sample,
   only sample-mask bit zero can affect coverage. */
static inline int aznur_depth_independent(int depth,int always,int stencil){
    return !stencil&&(!depth||always);
}
static inline int aznur_single_sample(unsigned count,unsigned quality,unsigned mask){
    return count==1&&!quality&&(mask&1u);
}
enum {AZNUR_MAX_REQ=7};
typedef struct {unsigned stage,type,reg,min_bytes,dimension;} AznurReq;
typedef struct {unsigned root,offset,mode,count;} AznurBinding;
/* Exact shader declarations/used words from local DXBC analysis:
   CB0 is dynamically indexed; CB13 only reads dword 0. VS pair 1 uses
   two typed buffers, PS pair 3 samples t0 with s0. No UAVs. */
static inline unsigned aznur_requirements(int pair,AznurReq out[AZNUR_MAX_REQ]){
    if(pair<1||pair>3)return 0;
    unsigned n=0;
    out[n++]=(AznurReq){AZRB_PS,AZRB_CBV,0,17u*16u,0};
    out[n++]=(AznurReq){AZRB_PS,AZRB_CBV,13,4,0};
    out[n++]=(AznurReq){AZRB_VS,AZRB_CBV,0,(pair==1?43u:30u)*16u,0};
    out[n++]=(AznurReq){AZRB_VS,AZRB_CBV,13,4,0};
    if(pair==1){
        out[n++]=(AznurReq){AZRB_VS,AZRB_SRV,0,0,1};
        out[n++]=(AznurReq){AZRB_VS,AZRB_SRV,1,0,1};
    }else if(pair==3){
        out[n++]=(AznurReq){AZRB_PS,AZRB_SRV,0,0,3};
        out[n++]=(AznurReq){AZRB_PS,AZRB_SAMPLER,0,0,0};
    }
    return n;
}
/* Resolve the exact accessed registers from the full object-owned schema,
   not the capped diagnostic SRV enumeration. Each binding must be unique;
   no direct indexing, ambiguous ranges, or invented constant values. */
static inline int aznur_resolve_binding(const AznurReq *q,const AzrbSchemaRow *rows,unsigned n,
                                       unsigned params,unsigned flags,int incomplete,AznurBinding *out){
    unsigned hits=0;
    if(incomplete||!rows||!n||n>128||params>AZRB_TABLES||(flags&0xc00u))return 0;
    for(unsigned i=0;i<n;++i){
        const AzrbSchemaRow *x=&rows[i];
        if(x->space||x->type!=q->type||!azrb_vis(x->visibility,q->stage))continue;
        if(x->kind==AZRB_TABLE){
            if(q->reg<x->reg||q->reg-x->reg>=x->count)continue;
            uint64_t offset=(uint64_t)x->offset+q->reg-x->reg;
            if(x->root>=params||offset>=UINT32_MAX)return 0;
            *out=(AznurBinding){x->root,(unsigned)offset,AZRB_TABLE,0};++hits;
        }else if(x->reg==q->reg){
            if(x->kind==AZRB_STATIC&&q->type==AZRB_SAMPLER){
                *out=(AznurBinding){0,0,AZRB_STATIC,0};++hits;
            }else if(x->root<params&&q->type==AZRB_CBV&&x->kind==AZRB_DIRECT){
                *out=(AznurBinding){x->root,0,AZRB_DIRECT,0};++hits;
            }else if(x->root<params&&q->type==AZRB_CBV&&q->reg==13&&x->kind==AZRB_CONSTANT&&x->count>=1&&x->count<=64){
                *out=(AznurBinding){x->root,0,AZRB_CONSTANT,x->count};++hits;
            }else return 0;
        }
    }
    return hits==1;
}
typedef struct {uint64_t work,serial;unsigned draws,total,restarts;} AznurTail;
static inline int aznur_adjacent(uint64_t before,uint64_t after,unsigned n){
    return before&&n&&before<=UINT64_MAX-n&&after==before+n;
}
static inline int aznur_contiguous(const AznurTail *t,uint64_t work,uint64_t serial){
    return t->draws&&aznur_adjacent(t->work,work,1)&&aznur_adjacent(t->serial,serial,1);
}
/* Bound cost even if unrelated work keeps breaking suffix continuity. */
static inline int aznur_budget(const AznurTail *t,int restart){
    return t->total<48u&&(!restart||t->restarts<3u);
}
static inline void aznur_note(AznurTail *t,uint64_t work,uint64_t serial,int restart){
    if(restart){++t->restarts;t->draws=0;}
    ++t->draws;++t->total;t->work=work;t->serial=serial;
}
/* Each normalized source-over write is f(x)=clamp(c+t*x).
   For nonnegative UNORM source colors and t in [0,1], a composition is
   min(upper,offset+transmission*x). Two real background renders give
   offset=f(0), upper=f(1); the alpha accumulator gives transmission.
   Quantization differs from the original RGB10 target. */
static inline double aznur_sat(double x){return x<0?0:x>1?1:x;}
static inline double aznur_combine(double base,double black,double white,double alpha){
    double v=black+(1-aznur_sat(alpha))*aznur_sat(base);
    return aznur_sat(v<white?v:white);
}
#endif
