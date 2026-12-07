#pragma once

#include <cstdint>

namespace aerig
{
// Nonzero IDs are unique within a document and independent of vector order.
using BoneId = std::uint32_t;
inline constexpr BoneId kNoBone = 0;
} // namespace aerig
