#ifndef FH2_MOTION_TRACE_POLICY_H
#define FH2_MOTION_TRACE_POLICY_H
#include <stdint.h>
#include <string.h>
/* Bounded first/last event retention. Counts include overwritten events. */
enum { AZMT_CAP=32, AZMT_HEAD=8, AZMT_LANES=6 };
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
/* Diagnostic candidate only: native learned velocity extent or its exact
   double. Do not use this test to authorize an input or a replay. */
static inline int azmt_motion_extent(uint64_t w,unsigned h,uint64_t rw,unsigned rh){
    return w&&h&&rw&&rh&&((w==rw&&h==rh)||(w%2u==0&&h%2u==0&&w/2u==rw&&h/2u==rh));
}
enum { AZMT_GAP_SAMPLES=6, AZMT_GAP_INTERVAL=120, AZMT_SUBMIT_CALLS=32, AZMT_SUBMIT_LISTS=32, AZMT_DEEP_DRAWS=12000 };
static inline int azmt_sample_due(unsigned used,uint64_t start,uint64_t now){
    return used<AZMT_GAP_SAMPLES&&now>=start&&(now-start)%AZMT_GAP_INTERVAL==0;
}
/* A capture request is observational, only the first fresh-to-stale edge
   in an explicit diagnostic session. Never request with FG active. */
static inline int azmt_capture_allowed(int enabled,int owned,int fresh_to_stale,int fg){
    return enabled&&owned&&fresh_to_stale&&!fg;
}
/* A binding/shape match is not proof of shader access or executed velocity. */
static inline unsigned azmt_match(AzmtRes rt,AzmtRes d,AzmtRes s,AzmtRes ref_rt,AzmtRes ref_d,AzmtRes ref_s){
    return (azmt_shape(rt,ref_rt)?1u:0u)|
        (azmt_shape(d,ref_d)&&azmt_shape(s,ref_s)?2u:0u)|
        (azmt_identity(d,ref_d)&&azmt_identity(s,ref_s)?4u:0u)|
        (azmt_identity(rt,ref_rt)?8u:0u);
}
#endif
