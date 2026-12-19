#include "editor/Utf8.hpp"

#include <algorithm>

namespace puka {

namespace {

constexpr size_t kMaxSequence = 4;

// Byte length of the sequence starting at `pos`, or 1 if it isn't a
// well-formed one. Precondition: pos < text.size().
size_t SequenceLength(std::string_view text, size_t pos) {
  auto lead = static_cast<unsigned char>(text[pos]);
  size_t length = 1;
  if ((lead & 0xE0) == 0xC0) length = 2;
  else if ((lead & 0xF0) == 0xE0) length = 3;
  else if ((lead & 0xF8) == 0xF0) length = 4;

  if (pos + length > text.size()) return 1;
  for (size_t i = 1; i < length; ++i) {
    if ((static_cast<unsigned char>(text[pos + i]) & 0xC0) != 0x80) return 1;
  }
  return length;
}

}  // namespace

size_t NextCodepoint(std::string_view text, size_t pos) {
  if (pos >= text.size()) return text.size();
  return pos + SequenceLength(text, pos);
}

size_t PrevCodepoint(std::string_view text, size_t pos) {
  if (pos == 0) return 0;
  for (size_t back = std::min(kMaxSequence, pos); back > 1; --back) {
    if (SequenceLength(text, pos - back) == back) return pos - back;
  }
  return pos - 1;
}

size_t CodepointCount(std::string_view text) {
  size_t count = 0;
  for (size_t pos = 0; pos < text.size(); pos = NextCodepoint(text, pos)) ++count;
  return count;
}

size_t ByteOfCodepoint(std::string_view text, size_t index) {
  size_t pos = 0;
  while (index-- > 0 && pos < text.size()) pos = NextCodepoint(text, pos);
  return pos;
}

}  // namespace puka
