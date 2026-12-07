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
    azbk_work(&p,1,2,AZBK_SPRITE,1,0,0);
    azbk_work(&p,1,2,AZBK_OTHER,0,0,0);           /* unrelated draw */
    azbk_work(&p,7,2,AZBK_OTHER,1,86,1);          /* other list ignored */
    azbk_work(&p,1,2,AZBK_OTHER,0,85,0);          /* source reuse after copy is fine */
    azbk_barrier(&p,1,86,1,1,0);                  /* target -> RT allowed */
    azbk_barrier(&p,1,85,1,0,0);                  /* source write after copy fine */
    azbk_barrier(&p,1,0,0,0,1);                   /* NULL aliasing ignored */
    azbk_barrier(&p,1,85,0,0,1);                  /* source aliasing ignored */
    azbk_work(&p,1,2,AZBK_OTHER,0,0,1);           /* dispatch, no UAV risk */
    assert(p.sprites==1&&azbk_accept(&p,1,2,10,86,860,85,850));
    assert(!azbk_accept(&p,1,2,11,86,860,85,850));
    assert(!azbk_accept(&p,1,3,10,86,860,85,850));
    assert(!azbk_accept(&p,1,2,10,86,861,85,850));
    assert(!azbk_accept(&p,1,2,10,86,860,85,851));
    assert(!azbk_accept(&p,2,2,10,86,860,85,850));

    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,2,AZBK_OTHER,1,0,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,2,AZBK_OTHER,0,86,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,2,AZBK_OTHER,0,99,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_work(&p,1,3,AZBK_SPRITE,1,0,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,1);azbk_work(&p,1,2,AZBK_OTHER,0,0,1);azbk_barrier(&p,1,86,1,1,0);assert(p.valid&&p.shader_writes==2);  /* same-frame compute/UAV keeps lineage */
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_barrier(&p,1,86,1,0,0);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_barrier(&p,1,86,0,0,1);assert(!p.valid);
    azbk_begin(&p,1,2,10,86,860,85,850,99,0);azbk_barrier(&p,1,99,0,0,0);assert(!p.valid);
    puts("fh2 bokeh lineage policy ok");
    return 0;
}
