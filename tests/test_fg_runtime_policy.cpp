#include <cassert>
#include <cstdio>
#include "../bridge/streamline_runtime_policy.h"
#include "../bridge/streamline_menu_gate.h"
int main(){
    static_assert(azruntime::blur_history_compatible(1000,1000));
    static_assert(azruntime::blur_history_compatible(0,0));
    static_assert(!azruntime::blur_history_compatible(500,1000));
    static_assert(!azruntime::blur_history_compatible(1001,1001));
    using namespace azruntime;
    assert(auto_fg(initial)==initial);
    assert(auto_fg(0)==0);
    assert(sr(auto_fg(1))&&fg(auto_fg(1))&&revision(auto_fg(1))==1);
    Word applied=initial,requested=initial;
    assert(capture(requested,applied));
    requested=request(requested,toggle_sr);
    assert(!capture(requested,applied)&&!sr(requested)&&fg(requested));
    applied=requested;assert(!capture(requested,applied));
    requested=request(requested,toggle_sr);
    assert(!capture(requested,applied));applied=requested;
    assert(capture(requested,applied));
    // OFF->ON between Presents must still invalidate the old epoch.
    requested=request(request(requested,toggle_fg),toggle_fg);
    assert(fg(requested)&&!capture(requested,applied));
    assert(revision(requested)==revision(applied)+2);
    applied=requested;
    requested=request(requested,toggle_fg);applied=requested;
    assert(sr(applied)&&!fg(applied)&&!capture(requested,applied));
    requested=request(requested,toggle_sr);applied=requested;
    requested=request(requested,toggle_sr);applied=requested;
    assert(sr(applied)&&!fg(applied));
    requested=request(request(requested,cycle_mfg),cycle_mfg);
    assert(cycle_delta(applied,requested)==2);
    assert(multiplier(3,3,true,1)==4&&multiplier(4,3,true,1)==2);
    assert(multiplier(3,2,true,1)==2&&multiplier(2,2,true,1)==3);
    assert(multiplier(2,1,true,1)==2&&multiplier(3,0,false,1)==3);
    assert(multiplier(6,5,true,1)==2&&multiplier(3,3,true,2)==2);
    assert(multiplier(3,3,true,0)==3);
    assert(cycle_delta((Word(cycle_mask)<<2),request(Word(cycle_mask)<<2,cycle_mfg))==1);
    assert(request(initial,0)==initial);
    // Existing gate excludes all packet IDs at/before the transition cut.
    azmenu::Gate gate;gate.configure(1000,4,100,250,200);
    gate.suspend(1,20);gate.invalidate_transition(1,40);
    assert(gate.cut==40&&!gate.active);
    assert(!gate.native_final(1,21,40,100,40,true));
    assert(gate.native_final(1,22,41,110,41,true));
    std::puts("PASS: runtime request epochs, independent switches, bounded SDK multiplier cycle and packet cutoff");
}
