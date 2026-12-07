#pragma once

#include "RigDocument.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace aerig::ae
{
// 此版本号只描述 AE 工程中保存的 Sequence Data 字节布局。
inline constexpr std::uint32_t kSequenceDataVersion = 1;

// 第 0 阶段写入的 24 字节记录。内存文档中的容器由 core 管理。
struct RigSequenceDataV1
{
    std::uint32_t version = kSequenceDataVersion;
    std::uint32_t reserved0 = 0;
    ColorRgba color = kDefaultColor;
};

static_assert(std::is_standard_layout_v<RigSequenceDataV1>);
static_assert(std::is_trivially_copyable_v<RigSequenceDataV1>);
static_assert(sizeof(RigSequenceDataV1) == 24);
static_assert(offsetof(RigSequenceDataV1, version) == 0);
static_assert(offsetof(RigSequenceDataV1, reserved0) == 4);
static_assert(offsetof(RigSequenceDataV1, color) == 8);
static_assert(offsetof(ColorRgba, r) == 0 && offsetof(ColorRgba, g) == 4 &&
              offsetof(ColorRgba, b) == 8 && offsetof(ColorRgba, a) == 12);

} // namespace aerig::ae
