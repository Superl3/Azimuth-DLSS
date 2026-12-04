#include <assert.h>
#include <stdio.h>
#include "../src/fh2_input_lineage_policy.h"
int main(void){
    AzcLineage p;
    azc_begin(&p,0,1,2,3,4);assert(!p.active);
    azc_begin(&p,10,1,2,3,4);assert(p.active&&azc_source(&p,3,4));
    assert(!azc_alias(&p,10,1,2,3,4)); /* root is not an alternate */
    assert(!azc_copy(&p,10,1,2,3,5,6,7,1));
    assert(!azc_copy(&p,10,2,2,3,4,6,7,1));
    assert(!azc_copy(&p,10,1,3,3,4,6,7,1));
    assert(!azc_copy(&p,11,1,2,3,4,6,7,1));
    assert(!azc_copy(&p,10,1,2,3,4,6,7,0));
    assert(azc_copy(&p,10,1,2,3,4,6,7,1));
    assert(azc_alias(&p,10,1,2,6,7)&&!azc_alias(&p,10,1,2,6,8));
    azc_write(&p,9);assert(azc_alias(&p,10,1,2,6,7));
    azc_write(&p,6);assert(!azc_alias(&p,10,1,2,6,7));
    assert(!azc_copy(&p,10,1,2,6,7,9,10,1));
    assert(azc_copy(&p,10,1,2,3,4,6,8,1));
    assert(azc_copy(&p,10,1,2,6,8,9,10,1));
    azc_write(&p,3);assert(p.poisoned&&!azc_alias(&p,10,1,2,9,10));
    azc_begin(&p,11,1,2,3,4);
    for(unsigned i=0;i<AZC_SCENE_SLOTS;++i)assert(azc_copy(&p,11,1,2,3,4,100+i,200+i,1));
    assert(!azc_copy(&p,11,1,2,3,4,999,888,1)&&p.poisoned);
    azc_begin(&p,12,1,2,3,4);azc_write(&p,0);assert(p.poisoned);
    AzcMotionStamp m={1,2,10,42};
    assert(azc_motion_current(m,1,2,10,42));
    assert(!azc_motion_current(m,1,2,10,41));
    assert(!azc_motion_current(m,1,3,10,42));
    assert(!azc_motion_current(m,1,2,11,42));
    assert(!azc_motion_current(m,2,2,10,42));
    assert(!azc_motion_current((AzcMotionStamp){0},0,0,0,0));
    puts("PASS: bounded copy lineage and fresh same-recording MV stamp");return 0;
}
