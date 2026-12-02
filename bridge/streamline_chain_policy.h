#pragma once
#include <cstdint>
namespace azchain {
// The caller owns exactly one metadata lock level. Reject a recursive
// callback rather than claiming it released an outer owner.
template<class Guard,class Query>
bool observe_unlocked(Guard &g,unsigned depth,Query &&query){
    if(depth!=1)return false;
    g.release();
    query();
    g.acquire();
    return true;
}
struct Stamp {
    std::uintptr_t identity=0;
    std::uint64_t generation=0,revision=0;
};
constexpr bool publishable(Stamp captured,Stamp current,bool transitioning) noexcept {
    return !transitioning&&captured.identity&&captured.identity==current.identity&&
        captured.generation==current.generation&&captured.revision==current.revision;
}
constexpr bool current_buffer(unsigned index,unsigned recheck,unsigned count,
                              std::uintptr_t observed,std::uintptr_t registered,
                              std::uint64_t observed_cookie,std::uint64_t registered_cookie) noexcept {
    return index==recheck&&index<count&&observed&&observed==registered&&
        registered_cookie&&observed_cookie==registered_cookie;
}
}
