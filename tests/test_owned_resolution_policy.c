#include <assert.h>
#include <stdio.h>
#include "../src/owned_resolution_policy.h"
int main(void){
    AzOwnedResolution p={0};
    AzSRSize wide={3840,1600},full={3840,2160},fhd={1920,1080},qhd={2560,1440};
    assert(azres_from_ini(0,1080,wide,0,&p)&&azres_fg_allowed(p)&&p.render.w==2592);
    assert(azres_from_ini(0,720,wide,1,&p)&&azres_sr_only(p)&&p.render.w==1728);
    assert(azres_720_override(p.render,p.output,AZSR_PERFORMANCE,1));
    assert(!azres_720_override(p.render,p.output,AZSR_PERFORMANCE,0));
    assert(!azres_720_override(p.render,p.output,AZSR_ULTRA_PERFORMANCE,1));
    assert(!azres_720_override((AzSRSize){1280,720},fhd,AZSR_PERFORMANCE,1));
    assert(!azres_720_override((AzSRSize){1920,800},wide,AZSR_PERFORMANCE,1));
    assert(!azres_from_ini(0,800,wide,1,&p));
    assert(!azres_from_ini(0,720,fhd,1,&p));
    assert(azres_from_ini(0,0,wide,1,&p)&&p.automatic&&!azres_fg_allowed(p));
    assert(azres_chain_input(p,(AzSRSize){1728,720}));
    assert(azres_chain_input(p,(AzSRSize){1920,800}));
    assert(azres_frame_matches(p,(AzSRSize){1920,800},(AzSRSize){1920,800}));
    assert(!azres_frame_matches(p,(AzSRSize){1920,800},(AzSRSize){1728,720}));
    assert(!azres_frame_matches(p,(AzSRSize){1728,720},(AzSRSize){0,0}));
    assert(!azres_from_ini(1234,0,wide,0,&p));
    assert(azres_from_ini(0,900,fhd,0,&p)&&p.render.w==1600&&!azres_fg_allowed(p));
    assert(azres_from_ini(1920,1080,qhd,0,&p)&&!azres_fg_allowed(p));
    assert(azres_from_ini(0,1440,full,0,&p)&&p.render.w==2560);
    assert(azres_from_ini(0,0,full,0,&p)&&azres_chain_input(p,(AzSRSize){2560,1440}));
    assert(!azres_chain_input(p,full));
    assert(!azres_chain_input(p,(AzSRSize){1920,800}));
    assert(!azres_from_ini(0,720,(AzSRSize){7680,4320},0,&p));
    assert(!azres_from_ini(0,200,full,0,&p));
    assert(!azres_from_strings("auto","3840x1600 ",0,&p));
    assert(!azres_from_strings("auto","99999999999999999x1600",0,&p));
    assert(!azres_from_strings("auto","-3840x1600",0,&p));
    assert(azres_from_strings("1728x720","3840x1600",1,&p)&&azres_sr_only(p));
    assert(!azres_chain_input(p,(AzSRSize){2592,1080}));
    puts("PASS: shared bounded resolution, exact exception, actual input match, SR-only/FG admission");
    return 0;
}
