#pragma once
#include <cstdint>
namespace azowned {
struct PreflightLease {
    bool occupied=false;
    std::uint64_t generation=0;
    bool returned=false,success=false,reported=false,managed_done=false;
    bool physical_submitted=false,physical_fence_present=false,physical_reported=false,physical_done=false;
};
// Only retire an older-generation, successfully returned and already
// observed copy. Never recycle a current-generation proof or an
// unobserved/in-flight command list. An absent physical submission is
// distinguishable from a submission with a missing/unfinished fence.
constexpr bool reclaim_preflight(const PreflightLease &s,std::uint64_t current) noexcept {
    return s.occupied&&s.generation&&s.generation<current&&s.returned&&s.success&&
        s.reported&&s.managed_done&&
        (!s.physical_submitted?(!s.physical_fence_present&&!s.physical_reported&&!s.physical_done):
            (s.physical_fence_present&&s.physical_reported&&s.physical_done));
}
}
