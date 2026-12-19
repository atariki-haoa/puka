#pragma once
#include <cstddef>
#include <string_view>

namespace puka {

// Buffer columns are byte offsets, so anything that moves or deletes "one
// character" has to ask here how many bytes that is. A byte that isn't part
// of a well-formed UTF-8 sequence counts as one character by itself, which
// keeps Latin-1/binary files editable.

// Start of the character after the one at `pos` (or text.size()).
size_t NextCodepoint(std::string_view text, size_t pos);
// Start of the character that ends at `pos` (or 0).
size_t PrevCodepoint(std::string_view text, size_t pos);

size_t CodepointCount(std::string_view text);
// Byte offset of the `index`-th character, clamped to text.size().
size_t ByteOfCodepoint(std::string_view text, size_t index);

}  // namespace puka
