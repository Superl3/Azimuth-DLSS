#ifndef FH2_MOTION_TRACE_POLICY_H
#define FH2_MOTION_TRACE_POLICY_H
#include <stdint.h>
#include <string.h>
/* Bounded first/last event retention. Counts include overwritten events. */
enum { AZMT_CAP=32, AZMT_HEAD=8, AZMT_LANES=5 };
typedef struct { unsigned seen, kept, lost; } AzmtIndex;
static inline unsigned azmt_push(AzmtIndex *p){
    unsigned n=p->seen++;
    if(n<AZMT_CAP){++p->kept;return n;}
    ++p->lost;return AZMT_HEAD+(n-AZMT_HEAD)%(AZMT_CAP-AZMT_HEAD);
}
static inline unsigned azmt_at(const AzmtIndex *p,unsigned i){
    if(i<AZMT_HEAD||!p->lost)return i;
    return AZMT_HEAD+(p->seen-AZMT_HEAD+i-AZMT_HEAD)%(AZMT_CAP-AZMT_HEAD);
}
typedef struct { uint64_t id,addr,w; unsigned h,fmt; } AzmtRes;
static inline int azmt_shape(AzmtRes a,AzmtRes b){
    return a.id&&b.id&&a.w&&a.h&&a.w==b.w&&a.h==b.h&&a.fmt==b.fmt;
}
static inline int azmt_identity(AzmtRes a,AzmtRes b){
    return azmt_shape(a,b)&&a.id==b.id&&a.addr==b.addr;
}
/* A binding/shape match is not proof of shader access or executed velocity. */
static inline unsigned azmt_match(AzmtRes rt,AzmtRes d,AzmtRes s,AzmtRes ref_rt,AzmtRes ref_d,AzmtRes ref_s){
    return (azmt_shape(rt,ref_rt)?1u:0u)|
        (azmt_shape(d,ref_d)&&azmt_shape(s,ref_s)?2u:0u)|
        (azmt_identity(d,ref_d)&&azmt_identity(s,ref_s)?4u:0u)|
        (azmt_identity(rt,ref_rt)?8u:0u);
}
#endif
