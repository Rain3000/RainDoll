#include "IkGeometry.h"

#include <algorithm>
#include <cmath>

namespace aerig::detail
{
namespace
{
double Magnitude(glm::dvec2 vector)
{
    return std::hypot(vector.x, vector.y);
}

glm::dvec2 Direction(glm::dvec2 vector, glm::dvec2 fallback)
{
    const double length = Magnitude(vector);
    return length > 0.0 ? vector / length : fallback;
}

glm::dvec2 Perpendicular(glm::dvec2 direction)
{
    return {-direction.y, direction.x};
}

// Cosine of the angle between the first link and the line to the target.
// Factoring the squared differences keeps nearly equal sides accurate.
double TriangleCosine(double link, double distance, double remainder)
{
    if (distance >= link)
    {
        return std::clamp(0.5 * (link / distance) +
            ((distance - remainder) / link) * (0.5 + 0.5 * (remainder / distance)), -1.0, 1.0);
    }
    return std::clamp(0.5 * (distance / link) +
        ((link - remainder) / distance) * (0.5 + 0.5 * (remainder / link)), -1.0, 1.0);
}

glm::dvec2 TriangleDirection(glm::dvec2 targetDirection, double cosine, double side)
{
    const double sine = std::sqrt((1.0 - cosine) * (1.0 + cosine));
    return targetDirection * cosine + Perpendicular(targetDirection) * (side * sine);
}

void SolveTwoLinks(std::vector<glm::dvec2>& joints, std::span<const double> lengths,
                   glm::dvec2 target, glm::dvec2 targetDirection, bool positiveBend)
{
    const glm::dvec2 root = joints.front();
    const double distance = Magnitude(target - root);
    glm::dvec2 elbowDirection = Direction(joints[1] - root, targetDirection);
    if (distance > 0.0)
    {
        const double cosine = TriangleCosine(lengths[0], distance, lengths[1]);
        const double side = positiveBend ? -1.0 : 1.0;
        elbowDirection = TriangleDirection(targetDirection, cosine, side);
    }
    joints[1] = root + elbowDirection * lengths[0];
    joints[2] = target;
}

void FabrikPass(std::vector<glm::dvec2>& joints, std::span<const double> lengths,
                std::span<const glm::dvec2> preferredDirections, glm::dvec2 root, glm::dvec2 target)
{
    joints.back() = target;
    for (std::size_t index = lengths.size(); index > 0; --index)
    {
        const std::size_t link = index - 1;
        const glm::dvec2 towardChild = Direction(joints[index] - joints[link], preferredDirections[link]);
        joints[link] = joints[index] - towardChild * lengths[link];
    }
    joints.front() = root;
    for (std::size_t link = 0; link < lengths.size(); ++link)
    {
        const glm::dvec2 towardChild = Direction(joints[link + 1] - joints[link], preferredDirections[link]);
        joints[link + 1] = joints[link] + towardChild * lengths[link];
    }
}

struct Reach
{
    double minimum = 0.0;
    double maximum = 0.0;
};

// Each remaining subchain can reach an annulus about its current joint. Choose
// the next joint as near its original link direction as that annulus permits.
// This construction also handles collinear seeds where FABRIK makes no progress.
void ConstructReachableChain(std::vector<glm::dvec2>& joints, std::span<const double> lengths,
                             std::span<const glm::dvec2> preferredDirections, glm::dvec2 target,
                             bool positiveBend)
{
    std::vector<Reach> suffix(lengths.size() + 1);
    double longest = 0.0;
    for (std::size_t index = lengths.size(); index > 0; --index)
    {
        const std::size_t link = index - 1;
        const double rest = suffix[index].maximum;
        longest = std::max(longest, lengths[link]);
        const double total = lengths[link] + rest;
        suffix[link] = {std::max(0.0, longest - (total - longest)), total};
    }

    for (std::size_t link = 0; link < lengths.size(); ++link)
    {
        const glm::dvec2 offset = target - joints[link];
        const double distance = Magnitude(offset);
        const glm::dvec2 preferred = preferredDirections[link];
        glm::dvec2 direction = preferred;
        if (distance > 0.0)
        {
            const Reach remaining = suffix[link + 1];
            const double radius = Magnitude(offset - preferred * lengths[link]);
            if (radius < remaining.minimum || radius > remaining.maximum)
            {
                const double clampedRadius = std::clamp(radius, remaining.minimum, remaining.maximum);
                const glm::dvec2 targetDirection = offset / distance;
                const double cosine = TriangleCosine(lengths[link], distance, clampedRadius);
                const double cross = targetDirection.x * preferred.y - targetDirection.y * preferred.x;
                const double bendSide = positiveBend ? -1.0 : 1.0;
                const double side = std::abs(cross) > 1e-12 ? std::copysign(1.0, cross) : bendSide;
                direction = TriangleDirection(targetDirection, cosine, side);
            }
        }
        joints[link + 1] = joints[link] + direction * lengths[link];
    }
}
} // namespace

std::vector<glm::dvec2> SolveIkGeometry(
    std::vector<glm::dvec2> joints, std::span<const double> lengths, glm::dvec2 target,
    bool positiveBend, double tolerance, std::size_t maxIterations)
{
    const glm::dvec2 root = joints.front();
    const glm::dvec2 firstDirection = Direction(joints[1] - root, {1.0, 0.0});
    const glm::dvec2 restDirection = Direction(joints.back() - root, firstDirection);
    const glm::dvec2 targetDirection = Direction(target - root, restDirection);
    const double targetDistance = Magnitude(target - root);

    const auto longest = std::max_element(lengths.begin(), lengths.end());
    const auto dominantLink = static_cast<std::size_t>(longest - lengths.begin());
    double otherLength = 0.0;
    for (std::size_t link = 0; link < lengths.size(); ++link)
    {
        if (link != dominantLink)
        {
            otherLength += lengths[link];
        }
    }
    const double maxReach = *longest + otherLength;
    const double minReach = std::max(0.0, *longest - otherLength);
    if (targetDistance >= maxReach || targetDistance < minReach)
    {
        const bool extended = targetDistance >= maxReach;
        for (std::size_t link = 0; link < lengths.size(); ++link)
        {
            const double sign = extended || link == dominantLink ? 1.0 : -1.0;
            joints[link + 1] = joints[link] + targetDirection * (sign * lengths[link]);
        }
        return joints;
    }
    if (lengths.size() == 2)
    {
        SolveTwoLinks(joints, lengths, target, targetDirection, positiveBend);
        return joints;
    }
    if (Magnitude(joints.back() - target) <= tolerance)
    {
        return joints;
    }

    std::vector<glm::dvec2> preferredDirections;
    preferredDirections.reserve(lengths.size());
    for (std::size_t link = 0; link < lengths.size(); ++link)
    {
        preferredDirections.push_back(Direction(joints[link + 1] - joints[link], targetDirection));
    }

    std::vector<glm::dvec2> solution = joints;
    ConstructReachableChain(solution, lengths, preferredDirections, target, positiveBend);
    double bestError = Magnitude(solution.back() - target);
    double previousError = Magnitude(joints.back() - target);
    for (std::size_t iteration = 0; iteration < maxIterations; ++iteration)
    {
        FabrikPass(joints, lengths, preferredDirections, root, target);
        const double error = Magnitude(joints.back() - target);
        if (error <= tolerance)
        {
            return joints;
        }
        if (error < bestError)
        {
            solution = joints;
            bestError = error;
        }
        if (error >= previousError)
        {
            break;
        }
        previousError = error;
    }
    return solution;
}
} // namespace aerig::detail
