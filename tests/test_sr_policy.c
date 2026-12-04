#include <assert.h>
#include <stdio.h>
#include "../src/sr_experiment.h"
#include "../src/lod_policy.h"
#include "../src/fh2_aux_final_policy.h"
#include "../src/fh2_motion_trace_policy.h"
int main(void) {
    AzmtIndex index={0};unsigned retained[AZMT_CAP]={0};
    for(unsigned i=0;i<100;++i)retained[azmt_push(&index)]=i;
    assert(index.seen==100&&index.kept==32&&index.lost==68);
    for(unsigned i=0;i<AZMT_HEAD;++i)assert(retained[azmt_at(&index,i)]==i);
    for(unsigned i=AZMT_HEAD;i<AZMT_CAP;++i)assert(retained[azmt_at(&index,i)]==100-(AZMT_CAP-i));
    AzmtRes rt={1,10,1296,540,34},d={2,20,2592,1080,46},st={2,20,2592,1080,47};
    assert(azmt_match(rt,d,st,rt,d,st)==15);
    AzmtRes alt=d;alt.id=3;assert(azmt_match(rt,alt,st,rt,d,st)==11);
    alt.fmt=1;assert(azmt_match(rt,alt,st,rt,d,st)==9);
    assert(!azmt_shape((AzmtRes){0},rt));
    assert(azfh2_small_final(512,256,2592,1080,3840,1600));
    assert(azfh2_small_final(1280,720,2592,1080,3840,1600));
    assert(!azfh2_small_final(2592,1080,2592,1080,3840,1600));
    assert(!azfh2_small_final(3840,1600,2592,1080,3840,1600));
    assert(!azfh2_small_final(0,256,2592,1080,3840,1600));
    assert(!azfh2_small_final(UINT64_MAX,256,2592,1080,3840,1600));
    assert(!azfh2_small_final(512,256,1280,720,1920,1080));
    assert(azsr_preset("default")==0&&azsr_preset("J")==10&&azsr_preset("k")==11&&azsr_preset("L")==12&&azsr_preset("M")==13);
    assert(azsr_preset("B")==-1&&azsr_preset("Kjunk")==-1);
    AzSRSize r = {2560, 1067}, o = {3840, 1600};
    AzSRFrame f = {r,r,r,r,o,1,1,1};
    assert(azsr_decide(AZSR_PROBE,f) == AZSR_EVALUATE_ONLY);
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    f.color = o; f.depth = o;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_COPY_PADDED);
    assert(azsr_decide(AZSR_PROBE,f) == AZSR_REJECT);
    f.depth = r;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_COPY_PADDED);
    f.copy_compatible = 0;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    f.copy_compatible = 1; f.top_left = 0;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    f.top_left = 1; f.fh2 = 0;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    f.fh2 = 1; f.resolve = o;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    f.resolve = r; f.output = r;
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    f.output = (AzSRSize){3840,2160};
    assert(azsr_decide(AZSR_PADDED,f) == AZSR_REJECT);
    assert(azsr_phase_count(r,o) == 36);
    assert(azsr_phase_count(o,o) == 16);
    assert(azsr_phase_count((AzSRSize){1280,533},o) == 128);
    assert(azsr_phase_count((AzSRSize){0,0},o) == 16);
    AzSROptimal optimal = {2560,1067,2700,1125,2400,1000,0};
    assert(azsr_in_range(r,optimal));
    assert(!azsr_in_range(o,optimal));
    assert(!azsr_in_range((AzSRSize){0,0},optimal));
    AzSRSize fh2={2592,1080};
    assert(azsr_scissor_ok(AZSR_PROBE,fh2,0,0,32767,32767));
    assert(azsr_scissor_ok(AZSR_PROBE,fh2,0,0,2592,1080));
    assert(!azsr_scissor_ok(AZSR_PROBE,fh2,0,0,2591,1080));
    assert(!azsr_scissor_ok(AZSR_PROBE,fh2,0,1,32767,32767));
    assert(!azsr_scissor_ok(AZSR_ROUTE,fh2,0,0,32767,32767));
    assert(!azsr_scissor_ok(AZSR_PADDED,fh2,0,0,32767,32767));
    assert(azsr_scissor_ok(AZSR_ROUTE,fh2,0,0,2592,1080));
    f=(AzSRFrame){fh2,fh2,fh2,fh2,o,1,1,1};
    assert(azsr_decide(AZSR_PROBE,f)==AZSR_EVALUATE_ONLY);
    AzSRStable stable={0};
    assert(!azsr_stable(&stable,r,1)&&!azsr_stable(&stable,r,1)&&azsr_stable(&stable,r,1));
    assert(!azsr_stable(&stable,r,0)&&!azsr_stable(&stable,r,1));
    AzSROptimal perf={1920,800,3840,1600,1920,800,0};
    assert(azsr_quality_distance((AzSRSize){1728,720},perf)<0);
    assert(azsr_quality_distance((AzSRSize){1920,800},perf)==0);
    AzSRGuideOptions guides={0,0,1,1,1,1};
    assert(azsr_guides_valid(guides));guides.mv_scale_x=-1;
    assert(azsr_guides_valid(guides));guides.mv_scale_y=0;
    assert(!azsr_guides_valid(guides));guides.mv_scale_y=1;guides.pre_exposure=-1;
    assert(!azsr_guides_valid(guides));
    float lod=0,adjusted=0;
    assert(azlod_auto(1920,3840,&lod)&&lod> -2.001f&&lod< -1.999f);
    assert(azlod_auto(2592,3840,&lod)&&lod> -1.568f&&lod< -1.566f);
    assert(!azlod_auto(3840,3840,&lod)&&!azlod_auto(1000,3840,&lod));
    assert(azlod_auto(1280,3840,&lod)&&lod== -2.5f);
    assert(azlod_apply(1,0,0,16,-1.5f,&adjusted)&&adjusted== -1.5f);
    assert(azlod_apply(1,-3,0,16,-2,&adjusted)&&adjusted== -4);
    assert(!azlod_apply(0,0,0,16,-1,&adjusted));
    assert(!azlod_apply(1,0,0,1,-1,&adjusted));
    assert(!azlod_apply(1,0,0,16,0.5f,&adjusted));
    puts("PASS: SR policy including observed FH2 covering scissor and probe dimensions");
    return 0;
}
