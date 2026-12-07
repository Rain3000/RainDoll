#pragma once

#include "RigDocument.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace aerig
{
inline constexpr std::uint32_t kDocumentFormatVersion = 25;

enum class DocumentReadError
{
    None,
    InvalidFormat,
    UnsupportedVersion,
};

struct DocumentReadResult
{
    std::optional<RigDocument> document;
    DocumentReadError error = DocumentReadError::InvalidFormat;
};

// Serializes the current model as an explicitly versioned little-endian stream.
// Returns nullopt for fields that cannot be represented in this format.
std::optional<std::vector<std::byte>> SerializeDocument(const RigDocument& document);

// Reads the complete stream, accepting the original 24-byte color records as
// a legacy format. Failed reads return an error without a partial document.
DocumentReadResult DeserializeDocument(std::span<const std::byte> bytes);
} // namespace aerig
