#ifndef FH2_INPUT_LINEAGE_POLICY_H
#define FH2_INPUT_LINEAGE_POLICY_H
#include <stdint.h>
#include <string.h>

/* CPU-recorded proof for a single resolve and one direct recording.
   Addresses are never dereferenced here; nonzero lifetime IDs come from
   actual live resources. No cross-list copy is promoted to valid input.
   Unknown writes permanently poison this resolve; capacity is fail-closed. */
enum { AZC_SCENE_SLOTS=4 };
typedef struct { uintptr_t address; uint64_t identity; unsigned valid; } AzcScene;
typedef struct {
    uint64_t resolve,recording;
    uintptr_t list;
    AzcScene root, aliases[AZC_SCENE_SLOTS];
    unsigned active,poisoned;
} AzcLineage;
static inline void azc_begin(AzcLineage *p,uint64_t resolve,uintptr_t list,uint64_t recording,uintptr_t address,uint64_t id){
    memset(p,0,sizeof(*p));
    if(!resolve||!list||!recording||!address||!id)return;
    p->resolve=resolve;p->recording=recording;p->list=list;p->root=(AzcScene){address,id,1};p->active=1;
}
static inline int azc_member(const AzcLineage *p,uintptr_t address){
    if(!p->active||!address)return 0;
    if(address==p->root.address)return 1;
    for(unsigned i=0;i<AZC_SCENE_SLOTS;++i)if(p->aliases[i].address==address)return 1;
    return 0;
}
static inline void azc_write(AzcLineage *p,uintptr_t address){
    if(!p->active)return;
    /* Losing the original scene is deliberately terminal, even if an
       earlier copy may still contain the old version. */
    if(!address||address==p->root.address){p->poisoned=1;return;}
    for(unsigned i=0;i<AZC_SCENE_SLOTS;++i)if(p->aliases[i].address==address)p->aliases[i].valid=0;
}
static inline int azc_record(const AzcLineage *p,uint64_t resolve,uintptr_t list,uint64_t recording){
    return p->active&&!p->poisoned&&p->resolve==resolve&&p->list==list&&p->recording==recording&&recording;
}
static inline int azc_source(const AzcLineage *p,uintptr_t address,uint64_t id){
    if(!p->active||p->poisoned||!address||!id)return 0;
    if(p->root.address==address)return p->root.identity==id;
    for(unsigned i=0;i<AZC_SCENE_SLOTS;++i)
        if(p->aliases[i].address==address)return p->aliases[i].valid&&p->aliases[i].identity==id;
    return 0;
}
/* The caller invalidated dst at the native write boundary. This function
   grants a version only after a verified complete copy with exact states. */
static inline int azc_copy(AzcLineage *p,uint64_t resolve,uintptr_t list,uint64_t recording,
                           uintptr_t src,uint64_t sid,uintptr_t dst,uint64_t did,int complete){
    if(!azc_record(p,resolve,list,recording)||!complete||!dst||!did||src==dst||dst==p->root.address||
       !azc_source(p,src,sid))return 0;
    AzcScene *slot=0;
    for(unsigned i=0;i<AZC_SCENE_SLOTS;++i){
        AzcScene *a=&p->aliases[i];
        if(a->address==dst){slot=a;break;}
        if(!slot&&!a->address)slot=a;
    }
    if(!slot){p->poisoned=1;return 0;}
    *slot=(AzcScene){dst,did,1};return 1;
}
static inline int azc_alias(const AzcLineage *p,uint64_t resolve,uintptr_t list,uint64_t recording,
                            uintptr_t address,uint64_t id){
    return address!=p->root.address&&azc_record(p,resolve,list,recording)&&azc_source(p,address,id);
}
typedef struct {uintptr_t list;uint64_t recording,resolve,sequence;} AzcMotionStamp;
static inline int azc_motion_current(AzcMotionStamp p,uintptr_t list,uint64_t recording,uint64_t resolve,uint64_t seq){
    return list&&recording&&resolve&&seq&&p.list==list&&p.recording==recording&&p.resolve==resolve&&p.sequence==seq;
}
#endif
