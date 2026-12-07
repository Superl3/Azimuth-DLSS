#include "streamline_menu_gate.h"
#include "streamline_aux_final.h"
#include "streamline_play_policy.h"
#include "streamline_owned_preflight_policy.h"
#include "owned_tag_policy.h"
#include <cstdio>
#include <initializer_list>
#include <limits>
using azmenu::Id;using azmenu::Gate;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1;}}while(false)
int main(){
    {
        azaux::Boundary b;
        CHECK(b.defer(3,100,11));b.accept(3,100,12);
        auto r=b.consume(3);CHECK(r.auxiliary==1&&!r.unresolved&&!r.overflow);
        b.accept(3,101,12);CHECK(b.defer(3,101,11));
        r=b.consume(3);CHECK(r.auxiliary==1&&!r.unresolved);
        CHECK(b.defer(3,102,12));b.accept(3,102,12);
        r=b.consume(3);CHECK(r.unresolved==1&&!r.auxiliary);
        CHECK(b.defer(3,103,11));b.accept(3,104,12);
        r=b.consume(3);CHECK(r.unresolved==1);
        CHECK(b.defer(3,105,11));b.accept(3,105,12);b.accept(3,105,13);
        r=b.consume(3);CHECK(r.unresolved==1);
        CHECK(b.defer(3,106,11));r=b.consume(3);CHECK(r.unresolved==1);
        CHECK(b.defer(3,107,11));b.accept(3,107,12);
        r=b.consume(4);CHECK(!r.auxiliary&&!r.unresolved);
        CHECK(!b.defer(4,0,11)&&!b.defer(4,1,0));
        for(unsigned i=0;i<16;++i)CHECK(b.defer(4,200+i,11));
        CHECK(!b.defer(4,999,11));r=b.consume(4);CHECK(r.overflow&&r.unresolved==16);
    }
    // Keep the original 100 ms policy regression as an explicit control.
    Gate g;g.configure(10000,8,200,100,200);g.suspend(3,100);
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
    // Reproduce the valid, consecutive Final timing after reactivation.
    // D12-2026 menu test, 10 MHz QPC: B 1,839,189 ticks, C 1,791,637;
    // B250 1,812,879, C250 1,756,023. These are native Final gaps,
    // not an assertion that the SDK caused the delay.
    CHECK(azmenu::default_gap_ms==250);
    for(Id gap : {Id(1839189),Id(1791637),Id(1812879),Id(1756023),Id(2121000),Id(2500000)}){
        for(unsigned limit : {100u,250u}){
            Gate r;r.configure(10000000,8,200,limit,200);r.suspend(7,100);
            for(Id i=0;i<8;++i){
                Id now=10000000+i*300000;
                CHECK(r.native_final(7,1000+i,101+i,now,101+i,true));
                bool can=r.candidate(7,1000+i,101+i,now+1,false,101+i);
                CHECK(can==(i==7));if(can)r.tagged();
            }
            CHECK(r.active);
            Id now=12100000+gap;
            CHECK(r.native_final(7,1008,109,now,109,true)==(limit==250));
            CHECK(r.active==(limit==250));
            CHECK(r.candidate(7,1008,109,now+1,false,109)==(limit==250));
            if(limit==250){
                // An explicit invalid Final must still suspend immediately,
                // even at only 1 tick after a valid one. No stale candidate.
                CHECK(!r.native_final(7,1009,0,now+2,110,false));
                CHECK(!r.active&&r.cut==110);
                CHECK(!r.candidate(7,1008,109,now+3,false,110));
            }
        }
    }
    // The new default is bounded, not a blanket grace period.
    Gate def;def.configure(10000000);CHECK(def.gap_ms==250);
    def.suspend(9,10);
    CHECK(def.native_final(9,1,11,10000000,11,true));
    CHECK(def.native_final(9,2,12,12500000,12,true)); // inclusive
    CHECK(!def.native_final(9,3,13,15000001,13,true)); // one tick too late
    CHECK(def.cut==13&&!def.active);
    CHECK(def.native_final(9,4,14,15300000,14,true));
    CHECK(!def.native_final(9,6,15,15300001,15,true)); // sequence gap even at 1 tick
    CHECK(def.cut==15);
    // Old menu bursts with fewer than 8 inputs cannot qualify under 250 ms.
    for(Id i=0;i<3;++i){
        Id now=20000000+i*1790000;
        CHECK(def.native_final(9,10+i,16+i,now,16+i,true));
        CHECK(!def.candidate(9,10+i,16+i,now+1,false,16+i));
    }
    CHECK(!def.active);
    CHECK(!def.native_final(9,13,0,24000000,19,false));
    CHECK(def.cut==19&&!def.active);
    // Generation-local RGB/writer preflight remains at three matches.
    // Recycling only affects bounded storage of old, fully retired checks.
    using azowned::PreflightLease;using azowned::reclaim_preflight;
    PreflightLease lease{true,3,true,true,true,true,true,true,true,true};
    CHECK(reclaim_preflight(lease,4));
    CHECK(!reclaim_preflight(lease,3));
    CHECK(!reclaim_preflight(lease,2));
    auto bad=lease;bad.returned=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.success=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.reported=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.managed_done=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.physical_fence_present=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.physical_reported=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.physical_done=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.physical_submitted=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.occupied=false;CHECK(!reclaim_preflight(bad,4));
    bad=lease;bad.generation=0;CHECK(!reclaim_preflight(bad,4));
    PreflightLease no_physical{true,3,true,true,true,true,false,false,false,false};
    CHECK(reclaim_preflight(no_physical,4));
    CHECK(!reclaim_preflight(no_physical,3));
    // Explicit transition gets a separate sticky qualification window.
    // Preserve short startup and routine completed-input failure recovery.
    Gate transition;transition.configure(10000000,8,200,250,1250);
    CHECK(transition.required_span_ms()==200);
    transition.suspend(3,100);
    for(Id i=0;i<8;++i){
        Id now=10000000+i*300000;
        CHECK(transition.native_final(3,100+i,101+i,now,101+i,true));
        bool can=transition.candidate(3,100+i,101+i,now+1,false,101+i);
        CHECK(can==(i==7));if(can)transition.tagged();
    }
    CHECK(transition.ever_tagged&&transition.active&&!transition.transition_pending);
    transition.suspend(3,110);CHECK(transition.required_span_ms()==200);
    CHECK(!transition.native_final(3,200,0,20000000,111,false));
    CHECK(transition.transition_pending&&transition.required_span_ms()==1250);
    // Conservative full 994ms transient, including the six historical
    // tags and the following short second qualification run.
    for(Id i=0;i<35;++i){
        Id now=30000000+i*292173;
        CHECK(transition.native_final(3,1865+i,112+i,now,112+i,true));
        CHECK(!transition.candidate(3,1865+i,112+i,now+1,false,112+i));
    }
    CHECK(!transition.active&&transition.transition_pending);
    CHECK(!transition.native_final(3,1900,0,40000000,147,false));
    // A further safety gap must not shorten the pending transition window.
    transition.suspend(3,150);CHECK(transition.required_span_ms()==1250);
    for(Id i=0;i<43;++i){
        Id now=50000000+i*300000;
        CHECK(transition.native_final(3,2173+i,151+i,now,151+i,true));
        bool can=transition.candidate(3,2173+i,151+i,now+1,false,151+i);
        CHECK(can==(i==42));if(can)transition.tagged();
    }
    CHECK(transition.active&&!transition.transition_pending&&transition.required_span_ms()==200);
    // Explicit lifecycle permit blocks even an arbitrarily long valid run.
    CHECK(transition.observe_permit(3,200,false));
    CHECK(transition.external_blocked&&!transition.active);
    for(Id i=0;i<100;++i){
        Id now=70000000+i*300000;
        CHECK(!transition.native_final(3,3000+i,201+i,now,201+i,true));
        CHECK(!transition.candidate(3,3000+i,201+i,now+1,false,201+i));
    }
    CHECK(transition.observe_permit(3,305,true));
    CHECK(!transition.external_blocked&&transition.cut==305&&transition.transition_pending);
    CHECK(!transition.native_final(3,3100,305,110000000,305,true));
    CHECK(!transition.candidate(3,3100,305,110000001,false,305));
    for(Id i=0;i<43;++i){
        Id now=120000000+i*300000;
        CHECK(transition.native_final(3,3200+i,306+i,now,306+i,true));
        bool can=transition.candidate(3,3200+i,306+i,now+1,false,306+i);
        CHECK(can==(i==42));if(can)transition.tagged();
    }
    CHECK(transition.active);
    transition.invalidate_transition(4,350);
    CHECK(transition.transition_pending&&!transition.active&&transition.generation==4);
    CHECK(!transition.candidate(3,3242,348,140000000,false,350));
    // An explicitly configured smaller recovery span cannot weaken base span.
    Gate low;low.configure(10000000,8,500,250,100);low.tagged();low.invalidate_transition(1,0);
    CHECK(low.required_span_ms()==500);
    CHECK(azmenu::default_recovery_span_ms==200);
    // A transfer miss can retain qualification only while native Final stays
    // continuous. The new history needs two fresh completed candidates.
    Gate transfer;transfer.configure(1000);transfer.suspend(3,100);
    for(Id i=0;i<8;++i){
        CHECK(transfer.native_final(3,200+i,101+i,1000+i*30,101+i,true));
        CHECK(transfer.candidate(3,200+i,101+i,1001+i*30,false,101+i)==(i==7));
    }
    transfer.tagged();
    CHECK(transfer.miss_input(3,1215,109));
    CHECK(!transfer.miss_input(3,1216,109));
    CHECK(!transfer.candidate(3,207,108,1217,false,109));
    CHECK(!transfer.native_final(3,208,109,1240,109,true));
    CHECK(!transfer.candidate(3,208,109,1241,true,109));
    CHECK(transfer.native_final(3,209,110,1270,110,true));
    CHECK(!transfer.candidate(3,209,110,1271,true,110));
    CHECK(transfer.native_final(3,210,111,1300,111,true));
    CHECK(transfer.candidate(3,210,111,1301,false,111));
    transfer.tagged();
    CHECK(transfer.miss_input(3,1302,111));
    CHECK(!transfer.native_final(3,211,0,1310,111,false));
    CHECK(!transfer.transfer_recovery&&transfer.transition_pending);
    CHECK(transfer.native_final(3,212,112,1330,112,true));
    CHECK(!transfer.candidate(3,212,112,1331,true,112));
    CHECK(transfer.native_final(3,213,113,1360,113,true));
    CHECK(!transfer.candidate(3,213,113,1361,false,113));
    for(unsigned multiplier=2;multiplier<=6;++multiplier){
        CHECK(azplay::generated(multiplier)==multiplier-1);
        CHECK(azplay::supported(multiplier,5,true));
        CHECK(azplay::supported(multiplier,1,true)==(multiplier==2));
        CHECK(azplay::supported(multiplier,5,false)==(multiplier==2));
    }
    CHECK(!azplay::valid_multiplier(1)&&!azplay::valid_multiplier(7));
    CHECK(!azplay::supported(0,5,true));
    CHECK(!azplay::has_budget(false,1800,1800)&&azplay::has_budget(true,1800,1800));
    CHECK(azplay::has_budget(true,1000000,1800)&&!azplay::has_budget(true,UINT64_MAX,1800));
    for(auto limit:{16384ull,100000ull,4096ull}){
        CHECK(!azplay::observe(false,limit,limit)&&azplay::observe(true,limit,limit));
        CHECK(!azplay::detail(true,0,limit)&&!azplay::detail(false,limit,limit));
    }
    {
        CHECK(azowned::camera_view_determinant_valid(1.0f));
        CHECK(azowned::camera_view_determinant_valid(1.0005f));
        CHECK(!azowned::camera_view_determinant_valid(1.002f));
        CHECK(azowned::camera_prior_determinant_valid(.0001f));
        CHECK(azowned::camera_prior_determinant_valid(-.0001f));
        CHECK(!azowned::camera_prior_determinant_valid(0.0f));
        CHECK(!azowned::camera_prior_determinant_valid(.00009f));
        for(float invalid:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()}){
            CHECK(!azowned::camera_view_determinant_valid(invalid));
            CHECK(!azowned::camera_prior_determinant_valid(invalid));
        }
        // Exercise the same prepare -> copy -> SDK ordering used by the
        // Present path. A camera rejected before SDK contact must neither
        // overwrite the native output nor cancel future valid histories.
        Gate camera;camera.configure(1000);camera.suspend(3,100);
        for(Id i=0;i<8;++i){
            CHECK(camera.native_final(3,200+i,101+i,1000+i*30,101+i,true));
            CHECK(camera.candidate(3,200+i,101+i,1001+i*30,false,101+i)==(i==7));
        }
        camera.tagged();
        CHECK(camera.native_final(3,208,109,1240,110,true));
        CHECK(camera.candidate(3,208,109,1241,false,110));
        unsigned preparations=0,copies=0,sdk_calls=0;
        auto rejected=azowned::attempt_tag(
            [&]{++preparations;camera.invalidate_transition(3,110);return false;},
            [&]{++copies;return true;},[&]{++sdk_calls;return true;});
        CHECK(rejected==azowned::TagAttempt::input_rejected);
        CHECK(!azowned::cancels_session(rejected)&&preparations==1&&!copies&&!sdk_calls);
        CHECK(!camera.active&&camera.cut==110&&!camera.transfer_recovery);
        CHECK(!camera.candidate(3,208,109,1242,false,110));
        CHECK(!camera.native_final(3,209,110,1270,110,true));
        CHECK(!camera.candidate(3,209,110,1271,false,110));
        // All pre-rejection packets remain excluded, and an unrelated
        // generation cannot satisfy the same-generation recovery.
        CHECK(!camera.candidate(4,210,111,1300,false,111));
        for(Id i=0;i<8;++i){
            CHECK(camera.native_final(3,210+i,111+i,1300+i*30,111+i,true));
            bool qualified=camera.candidate(3,210+i,111+i,1301+i*30,false,111+i);
            CHECK(qualified==(i==7));
            if(!qualified)continue;
            unsigned order=0;
            auto resumed=azowned::attempt_tag(
                [&]{order=order*10+1;return !camera.active&&camera.ready.packet>camera.cut;},
                [&]{order=order*10+2;++copies;return true;},
                [&]{order=order*10+3;++sdk_calls;camera.tagged();return true;});
            CHECK(resumed==azowned::TagAttempt::tagged&&order==123);
            CHECK(!azowned::cancels_session(resumed)&&camera.active);
        }
        CHECK(copies==1&&sdk_calls==1);
        auto copy_miss=azowned::attempt_tag([]{return true;},[]{return false;},[&]{++sdk_calls;return true;});
        CHECK(copy_miss==azowned::TagAttempt::copy_rejected&&!azowned::cancels_session(copy_miss)&&sdk_calls==1);
        auto sdk_failure=azowned::attempt_tag([]{return true;},[]{return true;},[&]{++sdk_calls;return false;});
        CHECK(sdk_failure==azowned::TagAttempt::sdk_rejected&&azowned::cancels_session(sdk_failure)&&sdk_calls==2);
    }
    {
        // User FG toggle: a qualified native Final run is kept; only fresh
        // packets after the cut rebuild history (2 ready candidates).
        Gate u;u.configure(10000,8,200,250,200);u.suspend(3,10);
        Id now=10000;Id r=100,p=11;
        for(unsigned i=0;i<12;++i,++r,++p,now+=300)CHECK(u.native_final(3,r,p,now,p,true));
        CHECK(u.final.qualified(8,u.ticks(200)));
        CHECK(u.user_toggle(3,now,p));
        CHECK(u.cut>=p&&!u.active&&u.transfer_recovery&&u.final.count==12);
        CHECK(!u.native_final(3,r,p,now,p,true));++r;++p;now+=300;   // p==cut: excluded, run continues
        CHECK(u.native_final(3,r,p,now,p,true));
        CHECK(!u.candidate(3,r-1,p-1,now,false,p));      // still excluded by the cut
        ++r;++p;now+=300;CHECK(u.native_final(3,r,p,now,p,true));
        CHECK(!u.candidate(3,r,p,now+1,false,p));          // first fresh candidate
        ++r;++p;now+=300;CHECK(u.native_final(3,r,p,now,p,true));
        CHECK(u.candidate(3,r,p,now+1,false,p));           // second: qualified
        u.tagged();
        // Not qualified yet / pending transition / external block: full requalification.
        Gate v;v.configure(10000,8,200,250,200);v.suspend(3,10);
        CHECK(v.native_final(3,100,11,10000,11,true));
        CHECK(!v.user_toggle(3,10001,11)&&v.final.count==0);
        Gate w;w.configure(10000,8,200,250,200);w.suspend(3,10);
        for(unsigned i=0;i<12;++i)CHECK(w.native_final(3,100+i,11+i,10000+i*300,11+i,true));
        w.ever_tagged=true;w.transition_pending=true;
        CHECK(!w.user_toggle(3,10000+11*300+1,22)&&w.final.count==0);
    }
    std::puts("PASS user FG toggle keeps qualified native run, cuts old packets, falls back to full gate");
    std::puts("PASS owned camera recovery: reject before copy/SDK, fresh cutoff qualification, SDK failure stays cancelled");
    std::puts("PASS FH2 Play Alpha: multiplier/capability, continuous budget and diagnostic quota isolation");
    std::puts("PASS FH2 loading gate: post-transition span, long external inhibit, fresh cut and generation");
    std::puts("PASS owned preflight: no same-generation or unfinished lease reclamation");
    std::puts("PASS FH2 menu 250ms default: measured gap controls, explicit invalidation and bounded continuity");
    std::puts("PASS FH2 menu continuity gate: qualified fresh runs, gaps, reset, stale cut, generation, duplicate, clock and minimum duration");
    return 0;
}
