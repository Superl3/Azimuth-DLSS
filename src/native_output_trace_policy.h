#ifndef AZIMUTH_NATIVE_OUTPUT_TRACE_POLICY_H
#define AZIMUTH_NATIVE_OUTPUT_TRACE_POLICY_H
#include <stdint.h>
#include <limits.h>
#include "native_sr_policy.h"

/* Diagnostic only: even a complete ledger is not functional routing proof.
   An SRV binding is not proof of shader access. A returned Execute is not
   GPU completion. Never use these observations to authorize a Final write. */
enum { AZNO_FINAL=1,AZNO_COPY,AZNO_DRAW,AZNO_BARRIER,AZNO_OTHER,AZNO_RESOLVE };
enum { AZNO_EVENTS=384,AZNO_RESOLVES=16,AZNO_PRESENTS=32 };
#define AZNO_NO_BUFFER UINT_MAX
typedef struct {
    uint64_t generation,resolve,recording,work;
    uintptr_t list;
    AzNativeBuffer src,dst;
    unsigned kind,related,buffer,submits;
} AznoEvent;
typedef struct {
    uint64_t generation,first;
    unsigned count,dropped,presents;
    AznoEvent events[AZNO_EVENTS];
} AznoLedger;
static inline int azno_equal(AzNativeBuffer a,AzNativeBuffer b){
    return a.address&&a.lifetime&&a.address==b.address&&a.lifetime==b.lifetime;
}
static inline unsigned azno_buffer(const AzNativeOutput *s,AzNativeBuffer b){
    if(!s->ready||s->blocked||s->changing)return AZNO_NO_BUFFER;
    for(unsigned i=0;i<AZNP_BUFFERS;++i)if(azno_equal(s->buffers[i],b))return i;
    return AZNO_NO_BUFFER;
}
static inline int azno_scope(const AznoLedger *l,uint64_t generation,uint64_t resolve){
    return l->first&&generation==l->generation&&resolve>=l->first&&resolve-l->first<AZNO_RESOLVES;
}
static inline int azno_candidate(const AznoLedger *l,uint64_t generation,uint64_t resolve,AzNativeBuffer b){
    if(!azno_scope(l,generation,resolve))return 0;
    /* Latest observed write only; multiple bindings on the same draw
       are one observation. Barriers do not write. Recording order across
       lists remains a hypothesis until submission evidence is correlated. */
    const AznoEvent *last=NULL;
    for(unsigned i=l->count;i;--i){
        const AznoEvent *e=&l->events[i-1];
        if(e->generation!=generation||e->resolve!=resolve||e->kind==AZNO_BARRIER||!azno_equal(e->dst,b))continue;
        if(last&&(last->recording!=e->recording||last->list!=e->list||last->work!=e->work||last->kind!=e->kind))break;
        if(e->related)return 1;
        last=e;
    }
    return 0;
}
static inline int azno_candidate_address(const AznoLedger *l,uint64_t generation,uint64_t resolve,uintptr_t addr){
    if(!addr||!azno_scope(l,generation,resolve))return 0;
    for(unsigned i=l->count;i;--i){
        const AznoEvent *e=&l->events[i-1];
        if(e->generation==generation&&e->resolve==resolve&&e->related&&e->dst.address==addr)return 1;
    }
    return 0;
}
static inline unsigned azno_add(AznoLedger *l,AznoEvent e){
    if(!azno_scope(l,e.generation,e.resolve)||!e.recording||!e.list||
       !e.dst.address||!e.dst.lifetime)return 0;
    if(l->count>=AZNO_EVENTS){++l->dropped;return 0;}
    l->events[l->count++]=e;return l->count;
}
static inline unsigned azno_submit_match(AznoEvent *e,uintptr_t list,uint64_t recording){
    if(!list||!recording||e->list!=list||e->recording!=recording)return 0;
    if(e->submits!=UINT_MAX)++e->submits;
    return e->submits;
}
#endif
