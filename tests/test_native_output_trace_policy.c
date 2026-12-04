#include <assert.h>
#include <stdio.h>
#include "../src/native_output_trace_policy.h"
int main(void){
    AzNativeOutput out={0};out.ready=1;out.generation=4;
    out.buffers[0]=(AzNativeBuffer){100,116};out.buffers[1]=(AzNativeBuffer){200,118};out.buffers[2]=(AzNativeBuffer){300,119};
    AzNativeBuffer final={400,113},bb={100,116},alias={400,115};
    assert(azno_buffer(&out,final)==AZNO_NO_BUFFER);
    assert(azno_buffer(&out,bb)==0);
    assert(azno_buffer(&out,(AzNativeBuffer){100,999})==AZNO_NO_BUFFER);
    AznoLedger ledger={0};ledger.generation=4;ledger.first=459;
    AznoEvent e={4,459,5023,20,900,{0},final,AZNO_FINAL,1,AZNO_NO_BUFFER,0};
    assert(azno_add(&ledger,e)==1);
    assert(azno_candidate(&ledger,4,459,final));
    assert(!azno_candidate(&ledger,4,459,alias));
    assert(!azno_candidate(&ledger,5,459,final));
    assert(!azno_candidate(&ledger,4,460,final));
    AznoEvent c={4,459,5025,1,900,final,bb,AZNO_COPY,1,0,0};
    assert(azno_add(&ledger,c)==2);
    assert(!azno_submit_match(&ledger.events[0],900,5025));
    assert(azno_submit_match(&ledger.events[0],900,5023)==1);
    assert(azno_submit_match(&ledger.events[1],900,5025)==1);
    assert(azno_submit_match(&ledger.events[1],900,5025)==2);
    assert(!azno_submit_match(&ledger.events[1],901,5025));
    AznoEvent overwrite={4,459,5025,2,900,{0},bb,AZNO_OTHER,0,0,0};
    assert(azno_add(&ledger,overwrite));
    assert(!azno_candidate(&ledger,4,459,bb));
    c.kind=AZNO_DRAW;c.work=3;
    assert(azno_add(&ledger,c));
    c.related=0;c.src=alias;
    assert(azno_add(&ledger,c));
    assert(azno_candidate(&ledger,4,459,bb)); /* same draw, different binding */
    c.work=4;assert(azno_add(&ledger,c));
    assert(!azno_candidate(&ledger,4,459,bb));
    c.resolve+=AZNO_RESOLVES;assert(!azno_add(&ledger,c));c.resolve=459;
    c.dst.lifetime=0;assert(!azno_add(&ledger,c));c.dst=bb;
    c.recording=0;assert(!azno_add(&ledger,c));c.recording=5025;
    for(unsigned i=ledger.count;i<AZNO_EVENTS;++i)assert(azno_add(&ledger,c)==i+1);
    assert(!azno_add(&ledger,c)&&ledger.dropped==1);
    out.changing=1;assert(azno_buffer(&out,bb)==AZNO_NO_BUFFER);
    puts("PASS: bounded diagnostic output events, exact lifetime/generation/recording, repeat and overflow");
    return 0;
}
