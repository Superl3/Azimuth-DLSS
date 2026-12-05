#ifndef AZIMUTH_NATIVE_UI_POLICY_H
#define AZIMUTH_NATIVE_UI_POLICY_H
#include <stdint.h>
#include <string.h>
/* Exact pairs observed in the game's 720p PSO creation log; the locally
   inspected pixel shaders have no SV_Position input or writes other than
   the color target. The VS outputs clip-space position. Depth/stencil
   variants of the very same pair are NOT admitted. */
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
