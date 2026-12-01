#include "streamline_menu_gate.h"
#include <cstdio>
using azmenu::Id;using azmenu::Gate;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1;}}while(false)
int main(){
    Gate g;g.configure(10000);g.suspend(3,100);
    // 30 ms producer cadence, candidates lag behind two frames.
    for(Id i=0;i<12;++i){
        Id now=10000+i*300;
        CHECK(g.native_final(3,1000+i,101+i,now,101+i,true));
        if(i>=2){
            bool can=g.candidate(3,998+i,99+i,now+1,false,101+i);
            CHECK(can==(i>=9));if(can)g.tagged();
        }
    }
    CHECK(g.active);
    // The first native-only Final invalidates even still-ready old snapshots.
    CHECK(!g.native_final(3,1012,0,13600,115,false));CHECK(!g.active);
    CHECK(!g.candidate(3,1011,112,13601,false,115));
    CHECK(g.cut>=115);
    // Menu brief runs: 3 consecutive routed finals are insufficient, even if
    // delayed by 179 ms. A second gap restarts the entire qualification.
    CHECK(g.native_final(3,1014,116,14000,116,true));
    CHECK(!g.candidate(3,1014,116,14001,false,116));
    CHECK(!g.native_final(3,1015,117,15790,117,true));
    CHECK(g.native_final(3,1016,118,16050,118,true));
    CHECK(!g.candidate(3,1016,118,16051,false,118));
    CHECK(!g.native_final(3,1017,0,16300,119,false));
    CHECK(!g.active);
    // Fresh recovery: exact sequence, enough time and completed inputs.
    for(Id i=0;i<12;++i){
        Id now=30000+i*300;
        CHECK(g.native_final(3,2000+i,120+i,now,120+i,true));
        if(i>=2){
            bool can=g.candidate(3,1998+i,118+i,now+1,false,120+i);
            CHECK(can==(i>=9));if(can)g.tagged();
        }
    }
    CHECK(g.active);
    // A reset or missing completed frame ends active qualification.
    CHECK(g.native_final(3,2012,132,33600,132,true));
    CHECK(!g.candidate(3,2010,130,33601,true,132));
    CHECK(!g.active&&g.cut==132);
    CHECK(!g.native_final(4,1,133,40000,133,true));
    CHECK(!g.candidate(3,2011,131,40001,false,133));
    g.suspend(4,140);
    CHECK(!g.native_final(4,2,140,41000,140,true));
    CHECK(g.native_final(4,3,141,41100,141,true));
    CHECK(!g.candidate(4,3,141,42101,false,141)); // expired producer run
    // Duplicate marker and decreasing QPC are conservative discontinuities.
    g.suspend(4,150);CHECK(g.native_final(4,10,151,50000,151,true));
    CHECK(!g.native_final(4,10,151,50001,151,true));
    CHECK(g.native_final(4,11,152,50300,152,true));
    CHECK(!g.native_final(4,12,153,50299,153,true));
    // A very fast short run must still meet the minimum time span.
    g.suspend(4,160);
    for(Id i=0;i<8;++i){
        CHECK(g.native_final(4,20+i,161+i,60000+i*10,161+i,true));
        CHECK(!g.candidate(4,20+i,161+i,60001+i*10,false,161+i));
    }
    CHECK(!g.active);
    std::puts("PASS FH2 menu continuity gate: qualified fresh runs, gaps, reset, stale cut, generation, duplicate, clock and minimum duration");
    return 0;
}
