#pragma once

#include "RigAnimation.h"

#include <optional>

namespace aerig::detail
{
bool ValidateAnimationChannel(const AnimationChannel& channel, double durationSeconds);

// Assumes validated keys and a finite sample time. Returns nullopt if easing
// takes the sampled value outside the range of a float.
std::optional<float> SampleAnimationChannel(
    const AnimationChannel& channel, double timeSeconds, float bindValue);
} // namespace aerig::detail
