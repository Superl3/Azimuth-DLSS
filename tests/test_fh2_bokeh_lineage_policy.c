#include <assert.h>
#include <stdio.h>
#include "../src/fh2_bokeh_lineage_policy.h"
int main(void){
    AzbkLineage p;
    /* list=1 recording=2 resolve=10 target=86/id 860 source=85/id 850 copy=99 */
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);assert(p.valid);
    azbk_begin(&p,1,2,10,86,0,85,850,99,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,85,860,85,850,99,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,0,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,86,0);assert(!p.valid);

    azbk_begin(&p,1,2,10,86,860,85,850,99,0);
    azbk_work(&p,1,2,AZBK_SPRITE,1,0,0,AZBK_UAV_ABSENT);
    azbk_work(&p,1,2,AZBK_OTHER,0,0,0,AZBK_UAV_ABSENT);           /* unrelated draw */
    azbk_work(&p,7,2,AZBK_OTHER,1,86,1,AZBK_UAV_UNKNOWN);         /* other list ignored */
    azbk_work(&p,1,2,AZBK_OTHER,0,85,0,AZBK_UAV_ABSENT);          /* source reuse after copy is fine */
    azbk_barrier(&p,1,86,1,1,0);                  /* target -> RT allowed */
    azbk_barrier(&p,1,85,1,0,0);                  /* source write after copy fine */
    azbk_barrier(&p,1,0,0,0,1);                   /* NULL aliasing ignored */
    azbk_barrier(&p,1,85,0,0,1);                  /* source aliasing ignored */
    azbk_work(&p,1,2,AZBK_OTHER,0,0,1,AZBK_UAV_ABSENT);           /* dispatch, no UAV risk */
    assert(p.sprites==1&&azbk_accept(&p,1,2,10,86,860,85,850));
    assert(!azbk_accept(&p,1,2,11,86,860,85,850));
    assert(!azbk_accept(&p,1,3,10,86,860,85,850));
    assert(!azbk_accept(&p,1,2,10,86,861,85,850));
    assert(!azbk_accept(&p,1,2,10,86,860,85,851));
    assert(!azbk_accept(&p,2,2,10,86,860,85,850));

    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,2,AZBK_OTHER,1,0,0,AZBK_UAV_ABSENT);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,2,AZBK_OTHER,0,86,0,AZBK_UAV_ABSENT);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,2,AZBK_OTHER,0,99,0,AZBK_UAV_ABSENT);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,3,AZBK_SPRITE,1,0,0,AZBK_UAV_ABSENT);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,1);azbk_work(&p,1,2,AZBK_OTHER,0,0,1,AZBK_UAV_TARGET);azbk_barrier(&p,1,86,1,1,0);assert(p.valid&&p.shader_writes==2);  /* same-frame compute/UAV keeps lineage */
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_barrier(&p,1,86,1,0,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_barrier(&p,1,86,0,0,1);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_barrier(&p,1,99,0,0,0);assert(!p.valid);

    /* Compute UAV classification gates */
    azbk_begin(&p,1,2,10,86,860,85,850,99,1);
    azbk_work(&p,1,2,AZBK_OTHER,0,0,1,AZBK_UAV_UNKNOWN);
    assert(!p.valid&&!strcmp(p.reason,"compute_uav_unknown"));

    azbk_begin(&p,1,2,10,86,860,85,850,99,1);
    azbk_work(&p,1,2,AZBK_OTHER,0,0,1,AZBK_UAV_ABSENT);
    assert(p.valid&&p.shader_writes==0);

    azbk_begin(&p,1,2,10,86,860,85,850,99,1);
    azbk_work(&p,1,2,AZBK_OTHER,0,0,1,AZBK_UAV_TARGET);
    assert(p.valid&&p.shader_writes==1);

    azbk_begin(&p,1,2,10,86,860,85,850,99,0);
    azbk_work(&p,1,2,AZBK_OTHER,0,0,1,AZBK_UAV_UNKNOWN);
    assert(p.valid&&p.shader_writes==0);

    /* Extraction copy GPU-fence retirement lifecycle */
    AzbkCopyLife c={0};
    assert(azbk_copy_try_reserve(&c)&&c.state==AZBK_COPY_RESERVED);
    assert(!azbk_copy_try_reserve(&c));
    assert(!azbk_copy_commit_record(&c,1,2,1,0)&&c.state==AZBK_COPY_FREE&&!c.current);

    assert(azbk_copy_try_reserve(&c));
    assert(azbk_copy_commit_record(&c,1,2,5,1)&&c.state==AZBK_COPY_RECORDED&&c.current);
    azbk_copy_on_reset(&c,7);assert(c.state==AZBK_COPY_RECORDED&&c.current); /* unrelated list ignored */
    azbk_copy_on_reset(&c,1);assert(c.state==AZBK_COPY_FREE&&!c.current);   /* reset before submit frees immediately */

    assert(azbk_copy_try_reserve(&c)&&azbk_copy_commit_record(&c,1,3,6,1));
    assert(azbk_copy_begin_submit(&c,1,1)&&c.state==AZBK_COPY_SUBMITTING);
    azbk_copy_finish_submit(&c,1);assert(c.state==AZBK_COPY_SUBMITTED&&c.current);
    assert(!azbk_copy_reap(&c,10)&&c.state==AZBK_COPY_SUBMITTED); /* current list still open/unreset */
    azbk_copy_on_reset(&c,1);assert(c.state==AZBK_COPY_SUBMITTED&&!c.current);
    assert(!azbk_copy_reap(&c,5)&&c.state==AZBK_COPY_SUBMITTED);  /* fence not yet reached */
    assert(azbk_copy_reap(&c,6)&&c.state==AZBK_COPY_FREE&&!c.current);

    /* Repeated submit in one ExecuteCommandLists -> QUARANTINED */
    assert(azbk_copy_try_reserve(&c)&&azbk_copy_commit_record(&c,1,4,7,1));
    assert(!azbk_copy_begin_submit(&c,1,2)&&c.state==AZBK_COPY_QUARANTINED);
    assert(!azbk_copy_try_reserve(&c));
    memset(&c,0,sizeof(c));

    /* Repeated submit across two ExecuteCommandLists -> QUARANTINED */
    assert(azbk_copy_try_reserve(&c)&&azbk_copy_commit_record(&c,1,5,8,1));
    assert(azbk_copy_begin_submit(&c,1,1));azbk_copy_finish_submit(&c,1);
    assert(!azbk_copy_begin_submit(&c,1,1)&&c.state==AZBK_COPY_QUARANTINED);
    memset(&c,0,sizeof(c));

    /* Signal failure -> QUARANTINED */
    assert(azbk_copy_try_reserve(&c)&&azbk_copy_commit_record(&c,1,6,9,1));
    assert(azbk_copy_begin_submit(&c,1,1));
    azbk_copy_finish_submit(&c,0);assert(c.state==AZBK_COPY_QUARANTINED);
    memset(&c,0,sizeof(c));

    /* Device removal (UINT64_MAX) -> QUARANTINED */
    assert(azbk_copy_try_reserve(&c)&&azbk_copy_commit_record(&c,1,7,10,1));
    assert(azbk_copy_begin_submit(&c,1,1));azbk_copy_finish_submit(&c,1);
    azbk_copy_on_reset(&c,1);
    assert(!azbk_copy_reap(&c,UINT64_MAX)&&c.state==AZBK_COPY_QUARANTINED);

    puts("fh2 bokeh lineage policy ok");
    return 0;
}
