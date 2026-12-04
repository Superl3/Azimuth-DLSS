#ifndef AZIMUTH_PREVIEW_BATCH_POLICY_H
#define AZIMUTH_PREVIEW_BATCH_POLICY_H
#include <stdint.h>
/* Keep the proven short default. Longer endurance runs are opt-in. */
static inline unsigned azvis_duration_ms(unsigned seconds){
    return seconds>=10u&&seconds<=120u?seconds*1000u:10000u;
}
static inline unsigned azvis_owned_play_duration_ms(unsigned seconds){
    return seconds>=10u&&seconds<=600u?seconds*1000u:10000u;
}
static inline uint64_t azpv_fence_complete(uint64_t completed,uint64_t expected){
    return completed==UINT64_MAX?UINT64_MAX:(expected&&completed>=expected?1u:0u);
}
enum {PV_RECORDED=1,PV_SUBMITTED,PV_SAVED,PV_FAILED};
typedef struct {int state,current;} AzpvBatchLife;
static inline int azpv_can_append(AzpvBatchLife b,uint64_t old_recording,uint64_t recording) {
    return b.state==PV_RECORDED&&b.current&&recording&&old_recording==recording;
}
static inline void azpv_on_reset(AzpvBatchLife *b) {
    b->current=0;
    if(b->state==PV_RECORDED)b->state=PV_FAILED;
}
static inline void azpv_on_submit(AzpvBatchLife *b,unsigned matches,int signaled) {
    if(!matches||!b->current)return;
    b->state=(matches==1&&b->state==PV_RECORDED&&signaled)?PV_SUBMITTED:PV_FAILED;
}
static inline int azpv_can_map(AzpvBatchLife b,uint64_t completed) {
    return b.state==PV_SUBMITTED&&!b.current&&completed>=1&&completed!=UINT64_MAX;
}
/* A private SR snapshot is immutable only after the producer recording
   is retired and its fence completes, or earlier in the same recording. */
static inline int azpv_source_ready(AzpvBatchLife b,uint64_t producer,uint64_t consumer,int same_list,uint64_t completed) {
    if(same_list&&azpv_can_append(b,producer,consumer))return 1;
    return (b.state==PV_SUBMITTED||b.state==PV_SAVED)&&!b.current&&completed>=1&&completed!=UINT64_MAX;
}
static inline int azpv_source_waitable(AzpvBatchLife b,uint64_t completed){
    return b.state==PV_SUBMITTED&&!b.current&&completed==0;
}
/* Deferred reads are permitted only with a successfully submitted,
   retired producer and a different, known consumer recording. The
   caller MUST enqueue the private fence wait before consumer execution. */
static inline int azpv_source_defer(AzpvBatchLife b,uint64_t completed,uint64_t producer,uint64_t consumer,int submitted_queue,int enabled){
    return enabled&&submitted_queue&&producer&&consumer&&producer!=consumer&&azpv_source_waitable(b,completed);
}
/* A completed core fence alone must not retire a group still waiting
   for its consumer recording. Old groups cannot acquire more work
   once the global resolve has advanced; closed groups have seen final. */
static inline int azpv_group_retirable(uint64_t resolve,uint64_t retire_before,int closed){
    return resolve&&(closed||resolve<retire_before);
}
static inline int azpv_adjacent_work(uint64_t before,uint64_t after){
    return before&&before!=UINT64_MAX&&after==before+1;
}
#endif
