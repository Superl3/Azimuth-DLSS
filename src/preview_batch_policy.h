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
enum {PV_RECORDED=1,PV_SUBMITTED,PV_SAVED,PV_FAILED,PV_ABANDONED,PV_SUBMITTING};
typedef struct {int state,current;} AzpvBatchLife;
static inline int azpv_can_append(AzpvBatchLife b,uint64_t old_recording,uint64_t recording) {
    return b.state==PV_RECORDED&&b.current&&recording&&old_recording==recording;
}
static inline void azpv_on_reset(AzpvBatchLife *b) {
    b->current=0;
    if(b->state==PV_RECORDED)b->state=PV_ABANDONED;
}
/* Reserve before crossing the driver/SDK boundary. SUBMITTING and FAILED
   pin all group resources; Reset can retire the list, not the submission.
   Never infer a successful submission from a failed/repeated Execute. */
static inline int azpv_begin_submit(AzpvBatchLife *b,unsigned matches) {
    if(!matches||!b->current)return 0;
    if(matches!=1||b->state!=PV_RECORDED){b->state=PV_FAILED;return 0;}
    b->state=PV_SUBMITTING;return 1;
}
static inline void azpv_finish_submit(AzpvBatchLife *b,int signaled) {
    if(b->state==PV_SUBMITTING)b->state=signaled?PV_SUBMITTED:PV_FAILED;
}
static inline void azpv_on_submit(AzpvBatchLife *b,unsigned matches,int signaled) {
    if(azpv_begin_submit(b,matches))azpv_finish_submit(b,signaled);
}
static inline uint64_t azpv_next_fence_value(uint64_t last) {
    return last<UINT64_MAX-1?last+1:0;
}
/* Queue Wait failed after the consumer was recorded. Timeout alone
   never authorizes execution. The only recoverable live-device outcome is
   exact producer completion; removal is not a successful fence. */
enum {PV_DEP_RETRY,PV_DEP_READY,PV_DEP_REMOVED,PV_DEP_FATAL};
static inline int azpv_dependency_recovery(uint64_t completed,uint64_t expected,int device_alive,int elapsed) {
    if(completed==UINT64_MAX||!device_alive)return PV_DEP_REMOVED;
    if(!expected)return PV_DEP_FATAL;
    if(completed>=expected)return PV_DEP_READY;
    return elapsed?PV_DEP_FATAL:PV_DEP_RETRY;
}
static inline int azpv_can_map(AzpvBatchLife b,uint64_t completed) {
    return b.state==PV_SUBMITTED&&!b.current&&completed>=1&&completed!=UINT64_MAX;
}
/* Discarded recordings have no GPU consumer, but their recorded resource
   transitions never executed. Release, do not cache their assumed states.
   Failed/ambiguous submissions and removal are never normal retirement. */
static inline int azpv_can_retire(AzpvBatchLife b,uint64_t completed) {
    return !b.current&&(b.state==PV_ABANDONED||azpv_can_map(b,completed));
}
static inline int azpv_can_cache(AzpvBatchLife b,uint64_t completed) {
    return azpv_can_map(b,completed);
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
/* The producer Execute and private Signal have both returned before the
   retired producer can be selected. Same-list reuse is an admission filter,
   not a queue proof. At consumer submission the actual queue must be checked.
   Keep the independent legacy GPU-wait override for other recordings. */
static inline int azpv_source_queue_order(AzpvBatchLife b,uint64_t completed,
        uint64_t producer,uint64_t consumer,int same_list,int owned_queue,int live_group,int enabled){
    return same_list&&owned_queue&&live_group&&
        azpv_source_defer(b,completed,producer,consumer,owned_queue,enabled);
}
/* ExecuteCommandLists has no HRESULT. Close success and a live device
   after Signal are necessary observations, not proof of all GPU validation. */
static inline int azpv_order_submission_trusted(int close_state,int signaled,int device_alive){
    return close_state==1&&signaled&&device_alive;
}
enum {PV_ORDER_INVALID,PV_ORDER_REMOVED,PV_ORDER_COMPLETE,PV_ORDER_SAME_QUEUE,PV_ORDER_WAIT};
static inline int azpv_submit_order(uint64_t completed,uint64_t expected,
        uintptr_t producer_queue,uintptr_t consumer_queue,int prior_submission){
    if(completed==UINT64_MAX)return PV_ORDER_REMOVED;
    if(!expected||!consumer_queue||!prior_submission)return PV_ORDER_INVALID;
    if(completed>=expected)return PV_ORDER_COMPLETE;
    if(producer_queue&&producer_queue==consumer_queue)return PV_ORDER_SAME_QUEUE;
    return PV_ORDER_WAIT;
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
