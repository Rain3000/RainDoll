#pragma once

#include "RigDocument.h"

#include <glm/mat3x3.hpp>

#include <cmath>

namespace aerig::detail
{
inline glm::dmat3 MakeLocalMatrix(const Transform2D& transform)
{
    const double rotation = transform.rotationRadians;
    const double xAngle = rotation + transform.shearRadians.x;
    const double yAngle = rotation + transform.shearRadians.y;
    const double scaleX = transform.scale.x;
    const double scaleY = transform.scale.y;

    return glm::dmat3(
        glm::dvec3(std::cos(xAngle) * scaleX, std::sin(xAngle) * scaleX, 0.0),
        glm::dvec3(-std::sin(yAngle) * scaleY, std::cos(yAngle) * scaleY, 0.0),
        glm::dvec3(transform.translation.x, transform.translation.y, 1.0));
}

inline bool IsFinite(const Transform2D& transform)
{
    return std::isfinite(transform.translation.x) && std::isfinite(transform.translation.y) &&
           std::isfinite(transform.rotationRadians) &&
           std::isfinite(transform.scale.x) && std::isfinite(transform.scale.y) &&
           std::isfinite(transform.shearRadians.x) && std::isfinite(transform.shearRadians.y);
}

inline bool IsFinite(const glm::dmat3& matrix)
{
    for (glm::length_t column = 0; column < matrix.length(); ++column)
    {
        for (glm::length_t row = 0; row < matrix[column].length(); ++row)
        {
            if (!std::isfinite(matrix[column][row]))
            {
                return false;
            }
        }
    }
    return true;
}
} // namespace aerig::detail
