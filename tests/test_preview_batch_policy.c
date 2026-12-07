#include <assert.h>
#include <stdio.h>
#include "../src/preview_batch_policy.h"
#include "../src/visible_tail_policy.h"
#include "../src/hdr_replay_policy.h"
#include "../src/postfx_candidate_policy.h"
int main(void) {
    assert(azpv_fence_complete(1,2)==0);
    assert(azpv_fence_complete(99,100)==0);
    assert(azpv_fence_complete(100,100)==1);
    assert(azpv_fence_complete(UINT64_MAX,100)==UINT64_MAX);
    assert(azpv_fence_complete(100,0)==0);

    assert(azhdr_lean_candidate(1,1,1,0,1));
    assert(!azhdr_lean_candidate(0,1,1,0,1));
    assert(!azhdr_lean_candidate(1,0,1,0,1));
    assert(!azhdr_lean_candidate(1,1,0,0,1));
    assert(!azhdr_lean_candidate(1,1,1,1,1));
    assert(!azhdr_lean_candidate(1,1,1,0,0));
    assert(azhdr_lean_use(1,1,0,1));
    assert(!azhdr_lean_use(1,2,0,1));
    assert(!azhdr_lean_use(1,1,1,1));
    assert(!azhdr_lean_use(1,1,0,0));

    /* A different scene's fullscreen pass must not poison this resolve.
       The selected chain still gets exactly one attempt per stage. */
    unsigned seen=0;
    assert(!azpv_claim_postfx(&seen,1,0,1,1)&&seen==0);
    assert(!azpv_claim_postfx(&seen,2,0,1,1)&&seen==0);
    assert(!azpv_claim_postfx(&seen,4,0,1,1)&&seen==0);
    assert(azpv_claim_postfx(&seen,1,1,1,1)&&seen==1);
    assert(!azpv_claim_postfx(&seen,1,1,1,1)&&seen==1);
    assert(azpv_claim_postfx(&seen,2,1,1,1)&&seen==3);
    assert(!azpv_claim_postfx(&seen,4,1,0,1)&&seen==3);
    assert(azpv_claim_postfx(&seen,4,1,1,1)&&seen==7);
    assert(!azpv_claim_postfx(&seen,4,1,1,1)&&seen==7);
    assert(!azpv_claim_postfx(&seen,8,1,1,1)&&seen==7);
    /* A related draw that fails a later safety gate is not retried with
       stale replay state. Claim is deliberately independent of that gate. */
    seen=0;assert(azpv_claim_postfx(&seen,1,1,1,1));
    assert(!azpv_claim_postfx(&seen,1,1,1,1));
    /* An unrelated draw overwriting the expected composite input (or an
       untracked target) invalidates the group, never reusing old SR bytes. */
    seen=1;assert(azpv_claim_postfx(&seen,2,0,1,0)==-1&&seen==7);
    assert(!azpv_claim_postfx(&seen,2,1,1,1));
    assert(!azpv_claim_postfx(&seen,4,1,1,1));
    seen=3;assert(azpv_claim_postfx(&seen,4,1,0,0)==-1&&seen==7);
    unsigned roots[]={1,1,2,2}, offsets[]={0,1,0,1};
    assert(azhdr_distinct_slots(roots,offsets,3));
    assert(azhdr_distinct_slots(roots,offsets,4));
    offsets[3]=0;assert(!azhdr_distinct_slots(roots,offsets,4));
    assert(!azhdr_distinct_slots(roots,offsets,2));
    assert(azhdr_route_mode(0,1,1,1,1,1)==2);
    assert(azhdr_route_mode(0,0,1,1,1,1)==0);
    assert(azhdr_route_mode(1,0,1,1,1,1)==1);
    assert(!azhdr_route_mode(1,1,0,1,1,1));
    assert(!azhdr_route_mode(1,1,1,0,1,1));
    assert(!azhdr_route_mode(1,1,1,1,0,1));
    assert(!azhdr_route_mode(1,1,1,1,1,0));
    assert(azvis_duration_ms(0)==10000u);
    assert(azvis_duration_ms(9)==10000u);
    assert(azvis_duration_ms(10)==10000u);
    assert(azvis_duration_ms(60)==60000u);
    assert(azvis_duration_ms(120)==120000u);
    assert(azvis_duration_ms(121)==10000u);
    assert(azvis_duration_ms(UINT32_MAX)==10000u);
    AzpvBatchLife core={PV_RECORDED,1},post={PV_RECORDED,1};
    assert(azpv_can_append(core,1,1));
    assert(!azpv_can_append(core,1,2));
    assert(!azpv_can_append(core,0,0));
    azpv_on_submit(&core,1,1);
    assert(core.state==PV_SUBMITTED&&!azpv_can_append(core,1,1));
    assert(!azpv_can_map(core,1));
    azpv_on_reset(&core);
    assert(azpv_can_map(core,1)&&!azpv_can_map(core,0)&&!azpv_can_map(core,UINT64_MAX));
    assert(azpv_can_append(post,2,2));
    azpv_on_submit(&post,1,1);azpv_on_reset(&post);
    assert(azpv_can_map(post,1));
    AzpvBatchLife repeat={PV_RECORDED,1};
    azpv_on_submit(&repeat,1,1);azpv_on_submit(&repeat,1,1);azpv_on_reset(&repeat);
    assert(repeat.state==PV_FAILED&&!azpv_can_map(repeat,1));
    AzpvBatchLife abandoned={PV_RECORDED,1};azpv_on_reset(&abandoned);
    assert(abandoned.state==PV_ABANDONED);
    assert(azpv_can_retire(abandoned,0)&&!azpv_can_cache(abandoned,0));
    assert(!azpv_source_ready(abandoned,5,6,1,1));
    assert(!azpv_can_retire((AzpvBatchLife){PV_FAILED,0},1));
    assert(!azpv_can_retire((AzpvBatchLife){PV_SUBMITTING,0},1));
    assert(!azpv_can_retire((AzpvBatchLife){PV_SUBMITTED,0},UINT64_MAX));
    assert(azpv_next_fence_value(0)==1&&azpv_next_fence_value(99)==100);
    assert(!azpv_next_fence_value(UINT64_MAX-1)&&!azpv_next_fence_value(UINT64_MAX));
    assert(azpv_dependency_recovery(1,2,1,0)==PV_DEP_RETRY);
    assert(azpv_dependency_recovery(1,2,1,1)==PV_DEP_FATAL);
    assert(azpv_dependency_recovery(2,2,1,1)==PV_DEP_READY);
    assert(azpv_dependency_recovery(UINT64_MAX,2,1,1)==PV_DEP_REMOVED);
    assert(azpv_dependency_recovery(2,2,0,0)==PV_DEP_REMOVED);
    assert(azpv_dependency_recovery(100,0,1,0)==PV_DEP_FATAL);
    /* Reset may finish while Execute/Signal is outside the metadata lock.
       It cannot retire a SUBMITTING slot or falsely mark it abandoned. */
    AzpvBatchLife pending={PV_RECORDED,1};
    assert(azpv_begin_submit(&pending,1));
    azpv_on_reset(&pending);
    assert(pending.state==PV_SUBMITTING&&!pending.current&&!azpv_can_retire(pending,1));
    azpv_finish_submit(&pending,1);
    assert(azpv_can_cache(pending,1));
    AzpvBatchLife overlapping={PV_RECORDED,1};
    assert(azpv_begin_submit(&overlapping,1));
    assert(!azpv_begin_submit(&overlapping,1));
    azpv_finish_submit(&overlapping,1);azpv_on_reset(&overlapping);
    assert(overlapping.state==PV_FAILED&&!azpv_can_retire(overlapping,1));
    AzpvBatchLife failed_signal={PV_RECORDED,1};
    assert(azpv_begin_submit(&failed_signal,1));azpv_on_reset(&failed_signal);
    azpv_finish_submit(&failed_signal,0);
    assert(failed_signal.state==PV_FAILED&&!azpv_can_retire(failed_signal,1));
    AzpvBatchLife signal={PV_RECORDED,1};azpv_on_submit(&signal,1,0);
    assert(signal.state==PV_FAILED);
    AzpvBatchLife multiple={PV_RECORDED,1};azpv_on_submit(&multiple,2,1);
    assert(multiple.state==PV_FAILED);
    assert(azpv_source_ready((AzpvBatchLife){PV_RECORDED,1},5,5,1,0));
    assert(!azpv_source_ready((AzpvBatchLife){PV_SUBMITTED,1},5,6,1,1));
    assert(!azpv_source_ready((AzpvBatchLife){PV_SUBMITTED,0},5,6,1,0));
    assert(azpv_source_ready((AzpvBatchLife){PV_SUBMITTED,0},5,6,1,1));
    assert(!azpv_source_ready((AzpvBatchLife){PV_FAILED,0},5,6,1,1));
    assert(!azpv_group_retirable(671,671,0));
    assert(azpv_group_retirable(671,672,0));
    assert(azpv_group_retirable(671,671,1));
    assert(!azpv_group_retirable(0,672,1));
    assert(azpv_adjacent_work(88,89));
    assert(!azpv_adjacent_work(88,90));
    assert(!azpv_adjacent_work(UINT64_MAX,0));
    assert(azpv_source_waitable((AzpvBatchLife){PV_SUBMITTED,0},0));
    assert(!azpv_source_waitable((AzpvBatchLife){PV_SUBMITTED,1},0));
    assert(!azpv_source_waitable((AzpvBatchLife){PV_FAILED,0},0));
    assert(!azpv_source_waitable((AzpvBatchLife){PV_SUBMITTED,0},UINT64_MAX));
    assert(!azpv_source_waitable((AzpvBatchLife){PV_SUBMITTED,0},1));
    assert(azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},0,5,6,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,1},0,5,6,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_FAILED,0},0,5,6,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},UINT64_MAX,5,6,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},1,5,6,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},0,5,5,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},0,0,6,1,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},0,5,6,0,1));
    assert(!azpv_source_defer((AzpvBatchLife){PV_SUBMITTED,0},0,5,6,1,0));
    /* T1-R: retired submitted producer recording 5023, consumer 5025;
       retain both queue and group. This is admission, not completion. */
    AzpvBatchLife old={PV_SUBMITTED,0};
    assert(azpv_source_queue_order(old,0,5023,5025,1,1,1,1));
    assert(!azpv_source_queue_order(old,0,5023,5023,1,1,1,1));
    assert(!azpv_source_queue_order(old,0,5023,5025,0,1,1,1));
    assert(!azpv_source_queue_order(old,0,5023,5025,1,0,1,1));
    assert(!azpv_source_queue_order(old,0,5023,5025,1,1,0,1));
    assert(!azpv_source_queue_order(old,0,5023,5025,1,1,1,0));
    assert(!azpv_source_queue_order((AzpvBatchLife){PV_SUBMITTED,1},0,5023,5025,1,1,1,1));
    assert(!azpv_source_queue_order((AzpvBatchLife){PV_SUBMITTING,0},0,5023,5025,1,1,1,1));
    assert(!azpv_source_queue_order((AzpvBatchLife){PV_FAILED,0},0,5023,5025,1,1,1,1));
    assert(!azpv_source_queue_order(old,UINT64_MAX,5023,5025,1,1,1,1));
    assert(azpv_order_submission_trusted(1,1,1));
    assert(!azpv_order_submission_trusted(0,1,1));
    assert(!azpv_order_submission_trusted(-1,1,1));
    assert(!azpv_order_submission_trusted(1,0,1));
    assert(!azpv_order_submission_trusted(1,1,0));
    assert(azpv_submit_order(0,17,100,100,1)==PV_ORDER_SAME_QUEUE);
    assert(azpv_submit_order(0,17,100,200,1)==PV_ORDER_WAIT);
    assert(azpv_submit_order(0,17,0,200,1)==PV_ORDER_WAIT);
    assert(azpv_submit_order(17,17,100,200,1)==PV_ORDER_COMPLETE);
    assert(azpv_submit_order(16,17,100,200,1)==PV_ORDER_WAIT);
    assert(azpv_submit_order(UINT64_MAX,17,100,100,1)==PV_ORDER_REMOVED);
    assert(azpv_submit_order(0,17,100,100,0)==PV_ORDER_INVALID);
    assert(azpv_submit_order(0,0,100,100,1)==PV_ORDER_INVALID);
    assert(!azpv_can_retire(old,0)); /* consumer can only share a pinned group */
    assert(!azpv_can_retire((AzpvBatchLife){PV_RECORDED,1},1));
    AzvisTail tail={0};
    AznurHdrTail ui;
    aznht_begin(&ui,100,1000,11,20,200);
    /* HDR output transitions may precede the composite read transition. */
    aznht_barrier(&ui,100,1000,1,1,30,0,4);
    aznht_work(&ui,101,1001,AZTAIL_CLEAR,30);
    aznht_clear(&ui,101,1001,30,300,1);
    aznht_barrier(&ui,101,1001,1,1,20,4,192);
    aznht_work(&ui,102,1002,AZTAIL_FINAL,30);
    assert(aznht_proven(&ui,102,1002,11,20,200,30,300,192));
    assert(!aznht_proven(&ui,102,1003,11,20,200,30,300,192));
    assert(!aznht_proven(&ui,102,1002,12,20,200,30,300,192));
    assert(!aznht_proven(&ui,102,1002,11,20,201,30,300,192));
    assert(!aznht_proven(&ui,102,1002,11,20,200,30,301,192));
    assert(!aznht_proven(&ui,102,1002,11,20,200,30,300,4));
    /* Already-RT output is supported only with independently verified clear. */
    aznht_begin(&ui,100,1000,11,20,200);
    aznht_barrier(&ui,100,1000,1,1,20,4,128);
    aznht_work(&ui,101,1001,AZTAIL_CLEAR,30);
    aznht_clear(&ui,101,1001,30,300,1);
    aznht_work(&ui,102,1002,AZTAIL_FINAL,30);
    assert(aznht_proven(&ui,102,1002,11,20,200,30,300,128));
    for(unsigned bad=0;bad<6;++bad){
        aznht_begin(&ui,100,1000,11,20,200);
        aznht_barrier(&ui,100,1000,1,bad!=0,20,4,128);
        if(bad==1)aznht_barrier(&ui,100,1000,0,0,0,0,0);
        if(bad==2)aznht_barrier(&ui,100,1000,1,1,99,0,4);
        aznht_work(&ui,101,1001,bad==3?AZTAIL_OTHER:AZTAIL_CLEAR,30);
        aznht_clear(&ui,101,1001,30,300,bad!=4);
        aznht_work(&ui,102,bad==5?1003:1002,AZTAIL_FINAL,30);
        assert(!aznht_proven(&ui,102,1002,11,20,200,30,300,128));
    }
    azvis_tail_begin(&tail,210,1);
    azvis_tail_barrier(&tail,210,1,1,1,4,128);
    azvis_tail_barrier(&tail,210,1,1,2,2048,4);
    azvis_tail_work(&tail,211,AZTAIL_CLEAR,2);
    azvis_tail_work(&tail,212,AZTAIL_FINAL,2);
    assert(azvis_tail_proven(&tail,210,212,1,2));
    assert(!azvis_tail_proven(&tail,210,212,1,3));
    assert(!azvis_tail_proven(&tail,210,213,1,2));
    azvis_tail_begin(&tail,210,1);
    azvis_tail_barrier(&tail,210,1,1,1,4,128);
    azvis_tail_barrier(&tail,210,1,1,2,2048,4);
    azvis_tail_work(&tail,211,AZTAIL_CLEAR,1);
    azvis_tail_work(&tail,212,AZTAIL_FINAL,2);
    assert(!azvis_tail_proven(&tail,210,212,1,2));
    azvis_tail_begin(&tail,210,1);
    azvis_tail_barrier(&tail,210,1,1,1,4,128);
    azvis_tail_barrier(&tail,210,0,0,0,0,0);
    azvis_tail_barrier(&tail,210,1,1,2,2048,4);
    azvis_tail_work(&tail,211,AZTAIL_CLEAR,2);
    azvis_tail_work(&tail,212,AZTAIL_FINAL,2);
    assert(!azvis_tail_proven(&tail,210,212,1,2));
    azvis_tail_begin(&tail,210,1);
    azvis_tail_barrier(&tail,210,1,0,1,4,128);
    azvis_tail_barrier(&tail,210,1,1,2,2048,4);
    azvis_tail_work(&tail,211,AZTAIL_CLEAR,2);
    azvis_tail_work(&tail,212,AZTAIL_FINAL,2);
    assert(!azvis_tail_proven(&tail,210,212,1,2));
    puts("PASS: independent recording batches, reset, submit, repeated submit, immutable SR source and fence policy");
    return 0;
}
