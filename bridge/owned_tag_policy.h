#pragma once
#include <cmath>

namespace azowned {
// Finite matrix elements do not guarantee a finite determinant: arithmetic
// can overflow. NaN must not pass an ordinary tolerance comparison.
inline bool camera_view_determinant_valid(float value) noexcept {
    return std::isfinite(value)&&std::abs(value-1.0f)<=.001f;
}
inline bool camera_prior_determinant_valid(float value) noexcept {
    return std::isfinite(value)&&std::abs(value)>=.0001f;
}
// Preparation owns input validation; it must not create an SDK token or
// overwrite the game's output. A rejected input can begin a fresh history.
// Once an SDK operation fails, retain the existing session cancellation.
enum class TagAttempt { input_rejected, copy_rejected, sdk_rejected, tagged };
constexpr bool cancels_session(TagAttempt result) noexcept {
    return result==TagAttempt::sdk_rejected;
}
template<class Prepare,class Copy,class Tag>
TagAttempt attempt_tag(Prepare prepare,Copy copy,Tag tag){
    if(!prepare())return TagAttempt::input_rejected;
    if(!copy())return TagAttempt::copy_rejected;
    return tag()?TagAttempt::tagged:TagAttempt::sdk_rejected;
}
}
