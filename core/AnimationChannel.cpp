#include "AnimationChannel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace aerig::detail
{
namespace
{
bool ValidateCurve(const AnimationCurve& curve)
{
    switch (curve.interpolation)
    {
        case AnimationInterpolation::Hold:
        case AnimationInterpolation::Linear:
            return true;
        case AnimationInterpolation::CubicBezier:
            return curve.x1 >= 0.0f && curve.x1 <= 1.0f &&
                   curve.x2 >= 0.0f && curve.x2 <= 1.0f &&
                   std::isfinite(curve.y1) && std::isfinite(curve.y2);
    }
    return false;
}

double CubicCoordinate(double parameter, double firstControl, double secondControl)
{
    const double complement = 1.0 - parameter;
    return parameter * (3.0 * complement * (firstControl * complement +
                                            secondControl * parameter) + parameter * parameter);
}

double BezierFactor(double offset, double duration, double x1, double y1, double x2, double y2)
{
    if (x1 == 0.0 && x2 == 0.0)
    {
        // Here x(p) = p^3. Splitting the division keeps tiny time ratios
        // representable after taking the cube root.
        const double parameter = std::cbrt(offset) / std::cbrt(duration);
        return CubicCoordinate(parameter, y1, y2);
    }

    const double progress = offset / duration;
    if (progress <= 0.0)
    {
        return 0.0;
    }

    double lower = 0.0;
    double upper = 1.0;
    if (progress <= 0.125)
    {
        // x(p) >= p^3. On the resulting p <= 0.5 interval, the two
        // control terms give tighter bounds even at very small sample times.
        upper = std::cbrt(progress);
        if (x1 > 0.0)
        {
            upper = std::min(upper, progress / (0.75 * x1));
        }
        if (x2 > 0.0)
        {
            upper = std::min(upper, std::sqrt(progress / (1.5 * x2)));
        }
    }

    // Time is the x coordinate, so find its Bézier parameter before evaluating y.
    for (int iteration = 0; iteration < std::numeric_limits<double>::digits; ++iteration)
    {
        const double parameter = std::midpoint(lower, upper);
        const double x = CubicCoordinate(parameter, x1, x2);
        if (x == progress)
        {
            return CubicCoordinate(parameter, y1, y2);
        }
        if (x < progress)
        {
            lower = parameter;
        }
        else
        {
            upper = parameter;
        }
    }
    return CubicCoordinate(std::midpoint(lower, upper), y1, y2);
}
} // namespace

bool ValidateAnimationChannel(const AnimationChannel& channel, double durationSeconds)
{
    if (!std::isfinite(durationSeconds) || durationSeconds < 0.0)
    {
        return false;
    }

    double previousTime = -1.0;
    for (const AnimationKeyframe& key : channel)
    {
        if (!std::isfinite(key.timeSeconds) || key.timeSeconds < 0.0 || key.timeSeconds > durationSeconds ||
            key.timeSeconds <= previousTime || !std::isfinite(key.value) || !ValidateCurve(key.outgoing))
        {
            return false;
        }
        previousTime = key.timeSeconds;
    }
    return true;
}

std::optional<float> SampleAnimationChannel(
    const AnimationChannel& channel, double timeSeconds, float bindValue)
{
    if (channel.empty())
    {
        return bindValue;
    }
    if (timeSeconds <= channel.front().timeSeconds)
    {
        return channel.front().value;
    }
    if (timeSeconds >= channel.back().timeSeconds)
    {
        return channel.back().value;
    }

    const auto right = std::upper_bound(channel.begin(), channel.end(), timeSeconds,
        [](double time, const AnimationKeyframe& key) { return time < key.timeSeconds; });
    const AnimationKeyframe& left = *(right - 1);
    const AnimationCurve& curve = left.outgoing;
    if (timeSeconds == left.timeSeconds || curve.interpolation == AnimationInterpolation::Hold)
    {
        return left.value;
    }

    const double offset = timeSeconds - left.timeSeconds;
    const double remaining = right->timeSeconds - timeSeconds;
    const double duration = right->timeSeconds - left.timeSeconds;
    double firstValue = left.value;
    double lastValue = right->value;
    double factor = offset / duration;
    if (curve.interpolation == AnimationInterpolation::CubicBezier)
    {
        if (offset <= remaining)
        {
            factor = BezierFactor(offset, duration, curve.x1, curve.y1, curve.x2, curve.y2);
        }
        else
        {
            // Reverse the curve near its end to retain precision for short
            // distances from the last key, including on overshooting curves.
            factor = BezierFactor(remaining, duration, 1.0 - curve.x2, 1.0 - curve.y2,
                                  1.0 - curve.x1, 1.0 - curve.y1);
            std::swap(firstValue, lastValue);
        }
    }

    const double value = std::lerp(firstValue, lastValue, factor);
    constexpr double maxValue = std::numeric_limits<float>::max();
    if (std::abs(value) <= maxValue)
    {
        return static_cast<float>(value);
    }
    return std::nullopt;
}
} // namespace aerig::detail
