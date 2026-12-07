#pragma once

#include <glm/vec2.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace aerig::detail
{
// The caller supplies finite positions and at least two positive link lengths.
// The first joint stays fixed. The result preserves all link lengths and
// reaches the closest point on the chain's workspace if the target is outside.
std::vector<glm::dvec2> SolveIkGeometry(
    std::vector<glm::dvec2> joints, std::span<const double> lengths, glm::dvec2 target,
    bool positiveBend, double tolerance, std::size_t maxIterations);
} // namespace aerig::detail
