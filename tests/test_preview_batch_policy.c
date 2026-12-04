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
    assert(abandoned.state==PV_FAILED);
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
    AzvisTail tail={0};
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
