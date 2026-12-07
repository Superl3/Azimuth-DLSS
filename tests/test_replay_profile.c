#include <assert.h>
#include <stdio.h>
#include "../src/replay_profile.h"
int main(void){
    AzReplayProfile s=azrp_profile_for("1920x1080"),w=azrp_profile_for("3840x1600");
    assert(azrp_match_render(s,1280,720)&&azrp_match_output(s,1920,1080)&&!s.wide);
    assert(azrp_match_render(w,2592,1080)&&azrp_match_output(w,3840,1600)&&w.wide);
    assert(w.rw*40==w.ow*27&&w.rh*40==w.oh*27);
    assert(!azrp_match_render(w,2560,1080)&&!azrp_match_output(w,1920,1080));
    assert(!azrp_profile_for("3840x2160").ow&&!azrp_profile_for(NULL).ow);
    assert(azrp_capture_groups(s)==2&&azrp_capture_groups(w)==1);
    uint64_t wide_bytes=4ull*(6ull*w.rw*w.rh+4ull*w.ow*w.oh);
    assert(wide_bytes<256ull*1024*1024);
    AzReplayProfile p=azrp_profile_explicit("1706x960","2560x1440");
    assert(p.ow==2560&&p.rw==1706&&p.wide);
    assert(azrp_profile_explicit("1920x1080","3840x2160").ow==3840);
    assert(!azrp_profile_explicit("1280x720","3840x1600").ow);
    assert(!azrp_profile_explicit("3840x2160","3840x2160").ow);
    assert(!azrp_profile_explicit("-1x720","1920x1080").ow);
    assert(!azrp_profile_explicit("1280x720junk","1920x1080").ow);
    assert(!azrp_profile_explicit("1280x720","9999999999999x2160").ow);
    AzReplayProfile automatic=azrp_profile_request("auto","3840x1600");
    assert(!automatic.rw&&automatic.ow==3840&&automatic.oh==1600);
    assert(azrp_profile_sizes((AzSRSize){1728,720},(AzSRSize){3840,1600}).rw==1728);
    assert(azrp_profile_sizes((AzSRSize){1920,800},(AzSRSize){3840,1600}).rw==1920);
    assert(azrp_profile_sizes((AzSRSize){1280,720},(AzSRSize){1920,1080}).rw==1280);
    assert(azrp_profile_request("auto","1920x1080").ow==1920);
    assert(!azrp_profile_sizes((AzSRSize){1728,720},(AzSRSize){3840,2160}).ow);
    assert(!azrp_profile_sizes((AzSRSize){319,200},(AzSRSize){1920,1080}).ow);
    assert(!azrp_profile_sizes((AzSRSize){640,360},(AzSRSize){3840,2160}).ow);
    assert(!azrp_profile_sizes((AzSRSize){2560,1440},(AzSRSize){4096,2304}).ow);
    puts("PASS: explicit SDR/wide replay profiles, exact 27/40 coordinate scale, bounded wide RAW group");
    return 0;
}
