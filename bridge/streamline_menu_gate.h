#pragma once
#include <cstdint>
namespace azmenu {
using Id=std::uint64_t;
// Measured A250/B250/C250, SDR250 and NR250 control configuration.
constexpr unsigned default_gap_ms=250;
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
    unsigned frames=8,span_ms=200,gap_ms=default_gap_ms;
    Run final,ready;
    bool active=false;
    Id ticks(unsigned ms)const{return frequency/1000*ms+(frequency%1000)*ms/1000;}
    void configure(Id f,unsigned n=8,unsigned span=200,unsigned gap=default_gap_ms){
        frequency=f;frames=n;span_ms=span;gap_ms=gap;
    }
    void suspend(Id gen,Id serial){
        generation=gen;if(serial>cut)cut=serial;final={};ready={};active=false;
    }
    bool native_final(Id gen,Id r,Id p,Id t,Id serial,bool valid){
        if(gen!=generation){suspend(gen,serial);return false;}
        if(!frequency||!valid||!r||!p||!t){suspend(gen,serial);return false;}
        if(p<=cut)return false; // already excluded, never use it to requalify
        if(!final.follows(r,p,t,ticks(gap_ms))){suspend(gen,serial);return false;}
        final.add(r,p,t);return true;
    }
    bool recent(Id gen,Id t)const{
        return frequency&&gen==generation&&final.count&&t>=final.last&&t-final.last<=ticks(gap_ms);
    }
    bool candidate(Id gen,Id r,Id p,Id t,bool reset,Id serial){
        if(gen!=generation)return false;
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
        return active||(final.qualified(frames,ticks(span_ms))&&ready.qualified(frames,ticks(span_ms)));
    }
    void tagged(){active=true;}
};
}
