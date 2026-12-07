#pragma once
#include <cstdint>
namespace azplay {
// Streamline 2.14.1 counts interpolated frames, not the multiplier.
constexpr bool valid_multiplier(unsigned x){return x>=2&&x<=6;}
constexpr unsigned generated(unsigned x){return valid_multiplier(x)?x-1:0;}
// Preserve the proven 2x path. An explicit MFG request needs the SDK's
// advertised capability (including any independently installed runtime).
constexpr bool supported(unsigned x,unsigned max_generated,bool known){
    return valid_multiplier(x)&&(x==2||(known&&generated(x)<=max_generated));
}
constexpr bool has_budget(bool play,std::uint64_t count,std::uint64_t cap){
    return count!=UINT64_MAX&&(play||count<cap);
}
// Detailed diagnostic quotas are not functional coverage in Play Alpha.
// Internal bounded FrameContract capacities still fail closed.
constexpr bool observe(bool play,std::uint64_t count,std::uint64_t limit){return play||count<limit;}
constexpr bool detail(bool compact,std::uint64_t count,std::uint64_t limit){return !compact&&count<limit;}
}
