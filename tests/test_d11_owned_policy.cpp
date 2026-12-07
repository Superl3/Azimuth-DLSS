#include "owned_gpu_policy.h"
#include <cstdio>
using namespace azowned;
#define CHECK(e) do{if(!(e)){std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#e);return 1;}}while(false)
int main(){
    Lease l;Sample ready{7,7,7,7,0};
    CHECK(!l.accept(0,7,10));CHECK(l.accept(1,7,10));CHECK(!l.accept(1,8,11));
    CHECK(!l.publish(10));CHECK(!l.consume(1,ready));CHECK(l.publish(11));
    CHECK(!l.consume(2,ready));CHECK(!l.consume(1,{7,6,7,7,0}));
    CHECK(!l.consume(1,{7,7,6,7,0}));CHECK(!l.consume(1,{7,7,7,6,0}));
    CHECK(!l.consume(1,{removed,7,7,7,0}));CHECK(l.consume(1,ready));
    CHECK(!l.consume(1,ready));CHECK(!l.discard(2,ready));CHECK(!l.retire(ready));
    CHECK(!l.retire({7,7,7,7,removed}));CHECK(l.retire({7,7,7,7,7}));
    CHECK(l.accept(1,8,12));CHECK(l.publish(13));CHECK(!l.discard(1,{8,8,8,8,8}));
    CHECK(!l.discard(2,{8,7,8,8,0}));CHECK(l.discard(2,{8,8,8,8,0}));
    CHECK(!accepted_present(0,1));CHECK(!accepted_present(1,0));CHECK(!accepted_present(-1,0));CHECK(accepted_present(0,0));
    for(Id i=9;i<1033;++i){
        Id g=i<521?2:3;CHECK(l.accept(g,i,i*2));CHECK(l.publish(i*2+1));
        CHECK(!l.consume(g,{i,i,i,i-1,0}));CHECK(l.consume(g,{i,i,i,i,0}));
        CHECK(!l.retire({i,i,i,i,i-1}));CHECK(l.retire({i,i,i,i,i}));
    }
    std::puts("PASS D11 host lease policy (1024 reuse cycles, failure and stale generation checks)");
    return 0;
}
