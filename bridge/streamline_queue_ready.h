#pragma once
#include <cstdint>
#include <limits>

// No GPU or CPU wait is authorized by this policy. The caller must already
// have an exact submitted input and a proven native queue identity.
namespace azfg {
constexpr bool submitted_ready(bool has_fence, bool same_queue,
                               std::uint64_t completed, std::uint64_t required) noexcept {
    return has_fence && required != 0 &&
           completed != (std::numeric_limits<std::uint64_t>::max)() &&
           (same_queue || completed >= required);
}
constexpr bool submitted_pending(bool has_fence, std::uint64_t completed,
                                 std::uint64_t required) noexcept {
    return has_fence && completed < required;
}
static_assert(!submitted_ready(false,true,0,1));
static_assert(!submitted_ready(true,true,0,0));
static_assert(submitted_ready(true,true,0,1));
static_assert(!submitted_ready(true,false,0,1));
static_assert(submitted_ready(true,false,1,1));
static_assert(!submitted_ready(true,true,(std::numeric_limits<std::uint64_t>::max)(),1));
static_assert(!submitted_ready(true,false,(std::numeric_limits<std::uint64_t>::max)(),1));
}
