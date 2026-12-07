#pragma once
#include <cstdint>
namespace azruntime {
using Word=std::uint64_t;
enum Action:unsigned { toggle_sr=1,toggle_fg=2,cycle_mfg=3 };
constexpr Word initial=3;
constexpr unsigned cycle_mask=0x3fffffffu;
constexpr bool sr(Word x){return (x&1)!=0;}
constexpr bool fg(Word x){return (x&2)!=0;}
constexpr unsigned cycles(Word x){return unsigned(x>>2)&cycle_mask;}
constexpr unsigned revision(Word x){return unsigned(x>>32);}
constexpr Word request(Word old,unsigned action){
    if(action<toggle_sr||action>cycle_mfg)return old;
    const Word flags=(old&3)^(action==toggle_sr?1u:action==toggle_fg?2u:0u);
    const Word count=(cycles(old)+(action==cycle_mfg?1u:0u))&cycle_mask;
    return (Word(revision(old)+1u)<<32)|(count<<2)|flags;
}
// A one-shot startup request never turns SR on or toggles FG off.
constexpr Word auto_fg(Word old){return sr(old)&&!fg(old)?request(old,toggle_fg):old;}
constexpr bool blur_history_compatible(unsigned previous,unsigned current){return previous<=1000&&current<=1000&&previous==current;}
constexpr bool capture(Word requested,Word applied){
    return requested==applied&&sr(applied)&&fg(applied);
}
constexpr unsigned cycle_delta(Word before,Word after){
    return (cycles(after)-cycles(before))&cycle_mask;
}
// 2x is the proven minimum. 3x/4x require current-generation SDK caps.
// Unknown capabilities cannot authorize any multiplier change.
constexpr unsigned multiplier(unsigned current,unsigned max_generated,bool known,unsigned steps){
    if(!known||!steps)return current;
    const unsigned limit=max_generated>=3?4u:max_generated>=2?3u:2u;
    const unsigned count=limit-1u;
    if(current<2||current>limit)return 2u+(steps-1u)%count;
    return 2u+((current-2u)+steps%count)%count;
}
}
