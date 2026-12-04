#pragma once
#include <cstdint>
#include <array>
namespace azaux {
using Id=std::uint64_t;
struct Key{Id resolve=0,target=0;};
struct Boundary {
    Id generation=0;
    std::array<Key,16> valid{},pending{};
    unsigned good=0,bad=0;
    bool overflow=false;
    void clear(Id gen){generation=gen;good=bad=0;overflow=false;}
    void sync(Id gen){if(gen!=generation)clear(gen);}
    bool defer(Id gen,Id resolve,Id target){
        sync(gen);
        if(!gen||!resolve||!target)return false;
        for(unsigned i=0;i<bad;++i)if(pending[i].resolve==resolve&&pending[i].target==target)return true;
        if(bad>=pending.size()){overflow=true;return false;}
        pending[bad++]={resolve,target};return true;
    }
    void accept(Id gen,Id resolve,Id target){
        sync(gen);
        if(!gen||!resolve||!target){overflow=true;return;}
        for(unsigned i=0;i<good;++i)if(valid[i].resolve==resolve&&valid[i].target==target)return;
        if(good>=valid.size()){overflow=true;return;}
        valid[good++]={resolve,target};
    }
    struct Result {unsigned auxiliary=0,unresolved=0;bool overflow=false;};
    Result consume(Id gen){
        sync(gen);Result out{};out.overflow=overflow;
        for(unsigned i=0;i<bad;++i){
            unsigned distinct=0,same=0;
            for(unsigned j=0;j<good;++j)if(valid[j].resolve==pending[i].resolve){
                if(valid[j].target==pending[i].target)++same;else ++distinct;
            }
            // A unique accepted scene target must belong to the same Resolve
            // and Present interval. Same-target or ambiguous writes fail closed.
            if(!same&&distinct==1&&!overflow)++out.auxiliary;
            else ++out.unresolved;
        }
        clear(gen);return out;
    }
};
}
