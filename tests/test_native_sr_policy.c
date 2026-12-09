#include <assert.h>
#include "../src/native_sr_policy.h"
static uint64_t color(AzNativeOutput *s,unsigned c,int success){
    uint64_t g=aznp_change_begin(s,2,0,c);
    assert(g);aznp_change_end(s,g,0,c,success);return g;
}
int main(void){
    assert(azp_parse(L"NativeSR")==AZP_NATIVE_SR);
    assert(azp_parse(L"ManagedFG")==AZP_MANAGED_FG);
    assert(azp_parse(L"bad")==AZP_INVALID&&azp_parse(NULL)==AZP_INVALID);
    assert(azp_managed_allowed(AZP_LEGACY)&&azp_managed_allowed(AZP_MANAGED_FG));
    assert(!azp_managed_allowed(AZP_NATIVE_SR)&&!azp_managed_allowed(AZP_INVALID));
    assert(!azp_fg_start(AZP_NATIVE_SR,1)&&azp_fg_start(AZP_MANAGED_FG,1)&&!azp_fg_start(AZP_MANAGED_FG,0));
    assert(aznp_candidate(2592,1080,3,24,4,1)&&aznp_candidate(3840,1600,3,24,4,1));
    assert(!aznp_candidate(3840,1600,2,24,4,1)&&!aznp_candidate(3840,1600,3,24,4,0));
    assert(aznp_candidate_for(1280,720,3,24,4,1,1280,720,1920,1080)&&aznp_candidate_for(1920,1080,3,24,4,1,1280,720,1920,1080));
    assert(!aznp_candidate_for(2560,1440,3,24,4,1,1280,720,1920,1080));
    AzNativeOutput s={0};AzNativeBuffer b[]={{10,100},{20,200},{30,300}};
    assert(aznp_register(&s,1,2,AZNP_HDR,1));
    assert(!aznp_target(&s,10,100)&&aznp_probe_needed(&s));
    assert(!aznp_probe_begin(&s,3,0)&&!aznp_probe_begin(&s,1,1)); // foreign and TEST Present
    uint64_t g=aznp_probe_begin(&s,1,0);
    assert(!aznp_accept(&s,g,1,1,b)); // unknown colorspace
    assert(!aznp_probe_needed(&s));
    color(&s,AZNP_SDR,1);g=aznp_probe_begin(&s,1,0);
    assert(!aznp_accept(&s,g,1,1,b)); // wrong HDR colorspace
    color(&s,AZNP_HDR,1);g=aznp_probe_begin(&s,1,0);
    assert(!aznp_accept(&s,g,1,0,b)); // actual low-res buffers
    assert(!s.ready&&!aznp_probe_needed(&s));
    g=aznp_change_begin(&s,1,1,0);aznp_change_end(&s,g,1,0,1);
    assert(!s.color_valid);
    g=aznp_probe_begin(&s,1,0);assert(g&&!aznp_accept(&s,g,1,1,b));
    color(&s,AZNP_HDR,1);
    g=aznp_probe_begin(&s,1,0);
    assert(!aznp_accept(&s,g,0,1,b)&&aznp_probe_needed(&s)); // failed/occluded Present
    g=aznp_probe_begin(&s,2,0);assert(g&&aznp_accept(&s,g,1,1,b));
    assert(aznp_target(&s,10,100)&&aznp_target(&s,20,200)&&aznp_target(&s,30,300));
    assert(!aznp_target(&s,40,100)&&!aznp_target(&s,10,200)&&!aznp_target(&s,10,0));
    assert(!aznp_change_begin(&s,2,0,AZNP_HDR)&&s.ready); // same color is harmless
    assert(!aznp_change_begin(&s,1,1,0)&&s.blocked&&!aznp_target(&s,10,100));
    assert(!aznp_accept(&s,g,1,1,b)); // retired generation
    AzNativeOutput t={0};assert(aznp_register(&t,1,2,AZNP_SDR,1));
    color(&t,AZNP_SDR,1);g=aznp_probe_begin(&t,1,0);
    uint64_t newer=aznp_change_begin(&t,2,1,0);
    assert(!aznp_accept(&t,g,1,1,b));
    aznp_change_end(&t,newer,1,0,1);assert(!t.color_valid);
    assert(!aznp_register(&t,3,4,AZNP_SDR,1)&&t.blocked);
    AzNativeOutput u={0};assert(!aznp_register(&u,1,2,AZNP_HDR,0)&&u.blocked);
    AzNativeOutput v={0};assert(aznp_register(&v,1,2,AZNP_HDR,1));color(&v,AZNP_HDR,0);assert(v.blocked);
    AzNativeOutput x={0};assert(aznp_register(&x,1,2,AZNP_HDR,1));
    color(&x,AZNP_HDR,1);g=aznp_probe_begin(&x,1,0);
    AzNativeBuffer bad[]={{10,100},{10,200},{30,300}};
    assert(!aznp_accept(&x,g,1,1,bad)&&!x.ready);
    AzNativeOutput y={0};assert(aznp_register(&y,1,2,AZNP_SDR,1));
    color(&y,AZNP_SDR,1);g=aznp_probe_begin(&y,1,0);
    bad[1]=(AzNativeBuffer){20,100};
    assert(!aznp_accept(&y,g,1,1,bad)&&!y.ready);
    AzNativeOutput z={0};assert(aznp_register(&z,1,2,AZNP_SDR,1));
    color(&z,AZNP_SDR,1);g=aznp_probe_begin(&z,1,0);
    assert(aznp_accept(&z,g,1,1,b)); // actual SDR route
    assert(!aznp_change_begin(&z,2,0,AZNP_HDR)&&z.blocked);
    assert(!aznp_recent_target(12,0)&&!aznp_recent_target(12,13)&&!aznp_recent_target(12,10));
    assert(aznp_recent_target(12,12)&&aznp_recent_target(12,11));
    return 0;
}
