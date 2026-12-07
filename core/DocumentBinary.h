#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace aerig::detail
{
class DocumentWriter
{
public:
    bool U32(std::uint32_t value);
    bool I32(std::int32_t value);
    bool F32(float value);
    bool F64(double value);
    bool Bool(bool value);
    bool String(const std::string& value);
    bool ByteArray(const std::vector<std::uint8_t>& value);
    std::vector<std::byte> TakeBytes();

    template <class E>
    bool Enum(E value, E maximum)
    {
        const auto ordinal = static_cast<std::underlying_type_t<E>>(value);
        return std::in_range<std::uint32_t>(ordinal) && value <= maximum &&
               U32(static_cast<std::uint32_t>(ordinal));
    }

    template <class T, class F>
    bool List(const std::vector<T>& values, std::size_t, F&& visit)
    {
        if (!std::in_range<std::uint32_t>(values.size()) ||
            !U32(static_cast<std::uint32_t>(values.size())))
        {
            return false;
        }

        for (const T& value : values)
        {
            if (!visit(value))
            {
                return false;
            }
        }
        return true;
    }

private:
    std::vector<std::byte> bytes_;
};

class DocumentReader
{
public:
    explicit DocumentReader(std::span<const std::byte> bytes) : bytes_(bytes) {}

    bool U32(std::uint32_t& value);
    bool I32(std::int32_t& value);
    bool F32(float& value);
    bool F64(double& value);
    bool Bool(bool& value);
    bool String(std::string& value);
    bool ByteArray(std::vector<std::uint8_t>& value);
    std::size_t Remaining() const { return bytes_.size(); }

    template <class E>
    bool Enum(E& value, E maximum)
    {
        const auto limit = static_cast<std::underlying_type_t<E>>(maximum);
        std::uint32_t ordinal = 0;
        if (!std::in_range<std::uint32_t>(limit) || !U32(ordinal) ||
            ordinal > static_cast<std::uint32_t>(limit))
        {
            return false;
        }
        value = static_cast<E>(ordinal);
        return true;
    }

    template <class T, class F>
    bool List(std::vector<T>& values, std::size_t minimumSize, F&& visit)
    {
        std::uint32_t count = 0;
        if (minimumSize == 0 || !U32(count) || count > Remaining() / minimumSize ||
            count > values.max_size())
        {
            return false;
        }

        // Add records only after reading them. A count alone never allocates memory.
        std::vector<T> decoded;
        for (std::uint32_t index = 0; index < count; ++index)
        {
            T value{};
            if (!visit(value))
            {
                return false;
            }
            decoded.push_back(std::move(value));
        }
        values = std::move(decoded);
        return true;
    }

private:
    std::span<const std::byte> bytes_;
};
} // namespace aerig::detail
