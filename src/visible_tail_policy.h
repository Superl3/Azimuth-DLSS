#ifndef AZIMUTH_VISIBLE_TAIL_POLICY_H
#define AZIMUTH_VISIBLE_TAIL_POLICY_H
#include <stdint.h>
/* Proof of the exact observed SDR tail. No generic "ignore clear".
   Stage 1: original composite completed.
   Stage 2: composite RT -> PS resource.
   Stage 3: different final resource COPY_SOURCE -> RT.
   Stage 4: whole final RTV cleared.
   Stage 5: immediately following fullscreen final draw.
   Stage 6: invalid. Unknown work/barriers invalidate this alternative.
   Caller proves identities, live views, recording and final shader. */
typedef struct {uint64_t start;uintptr_t composite,target;unsigned stage;} AzvisTail;
enum {AZTAIL_OTHER,AZTAIL_CLEAR,AZTAIL_FINAL};
static inline void azvis_tail_begin(AzvisTail *t,uint64_t work,uintptr_t composite){
    *t=(AzvisTail){work,composite,0,work&&work<UINT64_MAX-1&&composite?1u:6u};
}
static inline void azvis_tail_barrier(AzvisTail *t,uint64_t work,int transition,int full,uintptr_t res,unsigned before,unsigned after){
    if(!t->stage||t->stage>=5)return;
    if(work!=t->start||!transition||!full||!res){t->stage=6;return;}
    if(t->stage==1&&res==t->composite&&before==4&&after==128)t->stage=2;
    else if(t->stage==2&&res!=t->composite&&before==2048&&after==4){t->target=res;t->stage=3;}
    else t->stage=6;
}
static inline void azvis_tail_work(AzvisTail *t,uint64_t work,unsigned kind,uintptr_t target){
    if(!t->stage||t->stage>=6)return;
    if(t->stage==3&&work==t->start+1&&kind==AZTAIL_CLEAR&&target==t->target)t->stage=4;
    else if(t->stage==4&&work==t->start+2&&kind==AZTAIL_FINAL&&target==t->target)t->stage=5;
    else t->stage=6;
}
static inline int azvis_tail_proven(const AzvisTail *t,uint64_t start,uint64_t end,uintptr_t composite,uintptr_t target){
    return t->stage==5&&t->start==start&&start<UINT64_MAX-1&&end==start+2&&t->composite==composite&&t->target==target&&composite&&target&&composite!=target;
}
/* HDR UI-only alternative. The output is a different, fully overwritten
   target. A whole-output clear is redundant for the subsequent exact full
   final draw. Unlike the historical SDR tail, its prior state and OM bind
   order are not guessed. No unknown work, partial/alias/UAV barriers, or
   transition of any third resource is allowed. Both resource generations
   must match the independently inspected final bindings/RTV. */
enum { AZNHT_EVENT_MAX=12 };
enum { AZNHT_BARRIER=1,AZNHT_WORK=2,AZNHT_CLEAR=3 };
typedef struct {
    uint64_t work,serial;
    uintptr_t resource;
    unsigned kind,a,b,c;
} AznurHdrEvent;
typedef struct {
    uint64_t start,serial,recording,composite_id,clear_id;
    uintptr_t composite,target,clear;
    unsigned active,invalid,source_read,target_rt,cleared,final,events,lost;
    AznurHdrEvent event[AZNHT_EVENT_MAX];
} AznurHdrTail;
static inline void aznht_event(AznurHdrTail *t,unsigned kind,uint64_t w,uint64_t serial,
                               uintptr_t resource,unsigned a,unsigned b,unsigned c){
    if(t->events<AZNHT_EVENT_MAX)t->event[t->events++]=(AznurHdrEvent){w,serial,resource,kind,a,b,c};
    else ++t->lost;
}
static inline void aznht_begin(AznurHdrTail *t,uint64_t w,uint64_t serial,uint64_t recording,
                               uintptr_t composite,uint64_t id){
    *t=(AznurHdrTail){0};
    t->start=w;t->serial=serial;t->recording=recording;t->composite=composite;t->composite_id=id;
    t->active=w&&w<UINT64_MAX-1&&serial&&serial<UINT64_MAX-1&&recording&&composite&&id;
}
static inline int aznht_read_state(unsigned state){return state==128u||state==192u;}
static inline void aznht_barrier(AznurHdrTail *t,uint64_t work,uint64_t serial,int transition,
                                 int full,uintptr_t resource,unsigned before,unsigned after){
    if(!t->active)return;
    aznht_event(t,AZNHT_BARRIER,work,serial,resource,before,after,(unsigned)(transition&&full));
    if(t->invalid)return;
    if(!transition||!full||!resource||t->final||
       (work!=t->start&&work!=t->start+1)){t->invalid=1;return;}
    if(resource==t->composite){
        if(t->source_read||before!=4u||!aznht_read_state(after))t->invalid=2;
        else t->source_read=1;
    }else{
        /* Only a single candidate output transition, before its clear. */
        if(t->target_rt||t->cleared||after!=4u||
           (before!=0u&&before!=2048u&&!aznht_read_state(before)))t->invalid=3;
        else{t->target=resource;t->target_rt=1;}
    }
}
static inline void aznht_work(AznurHdrTail *t,uint64_t work,uint64_t serial,unsigned kind,uintptr_t resource){
    if(!t->active)return;
    aznht_event(t,AZNHT_WORK,work,serial,resource,kind,0,0);
    if(t->invalid)return;
    if(kind==AZTAIL_CLEAR&&work==t->start+1&&serial==t->serial+1&&
       !t->cleared&&resource&&resource!=t->composite&&(!t->target||t->target==resource)){
        t->clear=resource;t->cleared=1;return;
    }
    if(kind==AZTAIL_FINAL&&work==t->start+2&&serial==t->serial+2&&
       t->cleared&&t->clear_id&&t->source_read&&resource==t->clear&&!t->final){
        t->final=1;return;
    }
    t->invalid=4;
}
static inline void aznht_clear(AznurHdrTail *t,uint64_t work,uint64_t serial,uintptr_t resource,uint64_t id,int verified){
    if(!t->active)return;
    aznht_event(t,AZNHT_CLEAR,work,serial,resource,(unsigned)verified,0,0);
    if(t->invalid)return;
    if(!verified||!id||!t->cleared||t->clear!=resource||work!=t->start+1||
       serial!=t->serial+1||t->clear_id)t->invalid=5;
    else t->clear_id=id;
}
static inline int aznht_proven(const AznurHdrTail *t,uint64_t work,uint64_t serial,uint64_t recording,
                               uintptr_t image,uint64_t image_id,uintptr_t target,uint64_t target_id,unsigned read_state){
    return t->active&&!t->invalid&&!t->lost&&t->final&&t->source_read&&t->cleared&&
        work==t->start+2&&serial==t->serial+2&&recording==t->recording&&
        image==t->composite&&image_id&&image_id==t->composite_id&&
        target==t->clear&&target_id&&target_id==t->clear_id&&aznht_read_state(read_state);
}
#endif
