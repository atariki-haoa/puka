#pragma once
#include <string>
#include <string_view>

namespace puka {

// FTXUI drops control characters when drawing text, tabs included, so any
// view showing file content has to turn them into spaces itself.
inline constexpr int kTabWidth = 4;

// Returns `text` with each tab replaced by the spaces needed to reach the next
// tab stop. `column` is the display column `text` starts at, and is advanced
// to the one it ends at, so a line can be expanded piece by piece.
std::string ExpandTabs(std::string_view text, int& column);

// Display column of the character at byte offset `byte_col` of `line`.
int DisplayColumn(std::string_view line, size_t byte_col);

}  // namespace puka
