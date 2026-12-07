#include "DocumentBinary.h"

#include <bit>
#include <cmath>
#include <limits>

namespace aerig::detail
{
namespace
{
static_assert(std::numeric_limits<float>::is_iec559);
static_assert(std::numeric_limits<double>::is_iec559);

template <class Unsigned>
bool WriteLittleEndian(std::vector<std::byte>& bytes, Unsigned value)
{
    if (sizeof(Unsigned) > bytes.max_size() - bytes.size())
    {
        return false;
    }

    for (std::size_t index = 0; index < sizeof(Unsigned); ++index)
    {
        bytes.push_back(static_cast<std::byte>(value & 0xffu));
        value >>= 8;
    }
    return true;
}

template <class Unsigned>
bool ReadLittleEndian(std::span<const std::byte>& bytes, Unsigned& value)
{
    if (bytes.size() < sizeof(Unsigned))
    {
        return false;
    }

    value = 0;
    for (std::size_t index = 0; index < sizeof(Unsigned); ++index)
    {
        value |= std::to_integer<Unsigned>(bytes[index]) << (index * 8);
    }
    bytes = bytes.subspan(sizeof(Unsigned));
    return true;
}

template <class Bits, class Float>
bool ReadFloat(std::span<const std::byte>& bytes, Float& value)
{
    Bits bits = 0;
    if (!ReadLittleEndian(bytes, bits))
    {
        return false;
    }

    const Float decoded = std::bit_cast<Float>(bits);
    if (!std::isfinite(decoded))
    {
        return false;
    }
    value = decoded;
    return true;
}
} // namespace

bool DocumentWriter::U32(std::uint32_t value)
{
    return WriteLittleEndian(bytes_, value);
}

bool DocumentWriter::I32(std::int32_t value)
{
    return U32(std::bit_cast<std::uint32_t>(value));
}

bool DocumentWriter::F32(float value)
{
    return std::isfinite(value) && U32(std::bit_cast<std::uint32_t>(value));
}

bool DocumentWriter::F64(double value)
{
    return std::isfinite(value) && WriteLittleEndian(bytes_, std::bit_cast<std::uint64_t>(value));
}

bool DocumentWriter::Bool(bool value)
{
    return U32(value ? 1u : 0u);
}

bool DocumentWriter::String(const std::string& value)
{
    constexpr auto lengthSize = sizeof(std::uint32_t);
    const std::size_t available = bytes_.max_size() - bytes_.size();
    if (!std::in_range<std::uint32_t>(value.size()) || available < lengthSize ||
        value.size() > available - lengthSize || !U32(static_cast<std::uint32_t>(value.size())))
    {
        return false;
    }

    const auto characters = std::as_bytes(std::span(value.data(), value.size()));
    bytes_.insert(bytes_.end(), characters.begin(), characters.end());
    return true;
}

bool DocumentWriter::ByteArray(const std::vector<std::uint8_t>& value)
{
    constexpr auto lengthSize = sizeof(std::uint32_t);
    const std::size_t available = bytes_.max_size() - bytes_.size();
    if (!std::in_range<std::uint32_t>(value.size()) || available < lengthSize ||
        value.size() > available - lengthSize || !U32(static_cast<std::uint32_t>(value.size())))
    {
        return false;
    }

    const auto raw = std::as_bytes(std::span(value.data(), value.size()));
    bytes_.insert(bytes_.end(), raw.begin(), raw.end());
    return true;
}

std::vector<std::byte> DocumentWriter::TakeBytes()
{
    return std::move(bytes_);
}

bool DocumentReader::U32(std::uint32_t& value)
{
    return ReadLittleEndian(bytes_, value);
}

bool DocumentReader::I32(std::int32_t& value)
{
    std::uint32_t raw = 0;
    if (!U32(raw))
    {
        return false;
    }
    value = std::bit_cast<std::int32_t>(raw);
    return true;
}

bool DocumentReader::F32(float& value)
{
    return ReadFloat<std::uint32_t>(bytes_, value);
}

bool DocumentReader::F64(double& value)
{
    return ReadFloat<std::uint64_t>(bytes_, value);
}

bool DocumentReader::Bool(bool& value)
{
    std::uint32_t raw = 0;
    if (!U32(raw) || raw > 1u)
    {
        return false;
    }
    value = (raw != 0u);
    return true;
}

bool DocumentReader::String(std::string& value)
{
    std::uint32_t length = 0;
    if (!U32(length) || length > Remaining() || length > value.max_size())
    {
        return false;
    }

    value.assign(reinterpret_cast<const char*>(bytes_.data()), length);
    bytes_ = bytes_.subspan(length);
    return true;
}

bool DocumentReader::ByteArray(std::vector<std::uint8_t>& value)
{
    std::uint32_t length = 0;
    if (!U32(length) || length > Remaining() || length > value.max_size())
    {
        return false;
    }

    const auto* raw = reinterpret_cast<const std::uint8_t*>(bytes_.data());
    value.assign(raw, raw + length);
    bytes_ = bytes_.subspan(length);
    return true;
}
} // namespace aerig::detail
