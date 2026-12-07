#pragma once
#include <cstdint>
namespace azmenu {
using Id=std::uint64_t;
// Measured A250/B250/C250, SDR250 and NR250 control configuration.
constexpr unsigned default_gap_ms=250;
// Experimental: the observed garage bridge lasted about 994 ms.
// A longer post-transition qualification is not a semantic loading detector.
constexpr unsigned default_recovery_span_ms=200; // 1250 remains an explicit experiment
struct Run {
    Id first=0,last=0,first_resolve=0,resolve=0,packet=0;
    unsigned count=0;
    bool follows(Id r,Id p,Id t,Id gap)const{
        return !count||(r>resolve&&r-resolve==1&&p>packet&&t>=last&&t-last<=gap);
    }
    void add(Id r,Id p,Id t){
        if(!count){first=t;first_resolve=r;}
        last=t;resolve=r;packet=p;if(count<1000000)++count;
    }
    bool qualified(unsigned frames,Id span)const{return count>=frames&&last>=first&&last-first>=span;}
};
struct Gate {
    Id generation=0,cut=0,frequency=0;
    unsigned frames=8,span_ms=200,gap_ms=default_gap_ms,recovery_span_ms=default_recovery_span_ms;
    Run final,ready;
    bool active=false,ever_tagged=false,transition_pending=false,external_blocked=false;
    bool transfer_recovery=false;
    unsigned required_span_ms()const{return transition_pending&&recovery_span_ms>span_ms?recovery_span_ms:span_ms;}
    Id ticks(unsigned ms)const{return frequency/1000*ms+(frequency%1000)*ms/1000;}
    void configure(Id f,unsigned n=8,unsigned span=200,unsigned gap=default_gap_ms,unsigned recovery=default_recovery_span_ms){
        frequency=f;frames=n;span_ms=span;gap_ms=gap;recovery_span_ms=recovery;
    }
    void suspend(Id gen,Id serial){
        generation=gen;if(serial>cut)cut=serial;final={};ready={};active=false;transfer_recovery=false;
    }
    bool miss_input(Id gen,Id t,Id serial){
        if(!active||transition_pending||recovery_span_ms>span_ms||!recent(gen,t)||
           !final.qualified(frames,ticks(span_ms)))return false;
        // Keep the continuous native Final run. Only fresh packets past the
        // cutoff can supply a new SDK history.
        if(serial>cut)cut=serial;
        ready={};active=false;transfer_recovery=true;
        return true;
    }
    // A user FG on/off press is not a menu transition. If native Final has
    // already been continuous and qualified, keep that run and only cut every
    // existing packet so fresh packets must rebuild the SDK history (same
    // semantics as miss_input). Anything else keeps the full requalification.
    bool user_toggle(Id gen,Id t,Id serial){
        if(!external_blocked&&!transition_pending&&frequency&&gen==generation&&recent(gen,t)&&
           final.qualified(frames,ticks(span_ms))){
            if(serial>cut)cut=serial;
            ready={};active=false;transfer_recovery=true;
            return true;
        }
        invalidate_transition(gen,serial);
        return false;
    }
    void invalidate_transition(Id gen,Id serial){
        // Startup and an ordinary GPU-ready miss keep the short policy.
        // Once a real FG history existed, explicit transition invalidation
        // stays latched through subsequent generic gaps until a fresh tag.
        if(ever_tagged)transition_pending=true;
        suspend(gen,serial);
    }
    bool observe_permit(Id gen,Id serial,bool allowed){
        const bool changed=external_blocked!=!allowed;
        if(!allowed||external_blocked)invalidate_transition(gen,serial);
        external_blocked=!allowed;
        return changed;
    }
    bool native_final(Id gen,Id r,Id p,Id t,Id serial,bool valid){
        if(gen!=generation||external_blocked||!frequency||!valid||!r||!p||!t){
            invalidate_transition(gen,serial);return false;
        }
        const bool excluded=p<=cut;
        if(excluded&&!transfer_recovery)return false;
        if(!final.follows(r,p,t,ticks(gap_ms))){suspend(gen,serial);return false;}
        // In-flight packets can still prove that native Final continued.
        // The cutoff continues to exclude them from candidate selection.
        final.add(r,p,t);return !excluded;
    }
    bool recent(Id gen,Id t)const{
        return !external_blocked&&frequency&&gen==generation&&final.count&&t>=final.last&&t-final.last<=ticks(gap_ms);
    }
    bool candidate(Id gen,Id r,Id p,Id t,bool reset,Id serial){
        if(gen!=generation||external_blocked)return false;
        if(!recent(gen,t)){suspend(gen,serial);return false;}
        if(p<=cut||!r||!p||r<final.first_resolve||r>final.resolve){
            if(active)suspend(gen,serial);
            return false;
        }
        if(!ready.follows(r,p,t,ticks(gap_ms))||(reset&&ready.count)){
            // A reset/gap during qualification invalidates the old run too.
            // No candidate at or before the cut can be emitted afterward.
            suspend(gen,serial);return false;
        }
        ready.add(r,p,t);
        const Id span=ticks(required_span_ms());
        return active||(final.qualified(frames,span)&&
            (transfer_recovery?ready.count>=2:ready.qualified(frames,span)));
    }
    void tagged(){active=true;ever_tagged=true;transition_pending=false;transfer_recovery=false;}
};
}
