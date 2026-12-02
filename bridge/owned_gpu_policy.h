#pragma once
#include <cstdint>
#include <limits>

// D11 standalone prototype only. Values are private per-queue fence points.
namespace azowned {
using Id=std::uint64_t;
constexpr Id removed=(std::numeric_limits<Id>::max)();
constexpr bool completed(Id observed,Id target){return target&&observed!=removed&&observed>=target;}
struct Sample{Id producer=0,snapshot=0,logical=0,overwrite=0,output=0;};
enum class Phase{free,logical_returned,submitted,consuming};
struct Lease {
    Phase phase=Phase::free;
    Id generation=0,frame=0,logical_cut=0,producer_cut=0;
    bool accept(Id gen,Id id,Id cut){
        if(phase!=Phase::free||!gen||!id||!cut||id==removed)return false;
        generation=gen;frame=id;logical_cut=cut;phase=Phase::logical_returned;return true;
    }
    bool publish(Id cut){
        if(phase!=Phase::logical_returned||cut<=logical_cut)return false;
        producer_cut=cut;phase=Phase::submitted;return true;
    }
    bool inputs_complete(const Sample &s)const{
        return completed(s.producer,frame)&&completed(s.snapshot,frame)&&
            completed(s.logical,frame)&&completed(s.overwrite,frame);
    }
    bool ready(Id gen,const Sample &s)const{
        return phase==Phase::submitted&&generation==gen&&inputs_complete(s);
    }
    bool consume(Id gen,const Sample &s){
        if(!ready(gen,s))return false;
        phase=Phase::consuming;return true;
    }
    bool retire(const Sample &s){
        if(phase!=Phase::consuming||!inputs_complete(s)||!completed(s.output,frame))return false;
        *this={};return true;
    }
    bool discard(Id new_generation,const Sample &s){
        if(phase!=Phase::submitted||generation==new_generation||!inputs_complete(s))return false;
        *this={};return true;
    }
};
// S_OK is the only counted real Present. TEST and positive DXGI status
// values never count as a displayed or consumed frame.
constexpr bool accepted_present(std::int32_t hr,std::uint32_t flags){return hr==0&&(flags&1u)==0;}
}
