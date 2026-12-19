#include "ui/TabStops.hpp"

#include <ftxui/screen/string.hpp>

namespace puka {

std::string ExpandTabs(std::string_view text, int& column) {
  std::string out;
  while (true) {
    size_t tab = text.find('\t');
    std::string_view chunk = text.substr(0, tab);
    out += chunk;
    column += ftxui::string_width(chunk);
    if (tab == std::string_view::npos) return out;

    int spaces = kTabWidth - column % kTabWidth;
    out.append(static_cast<size_t>(spaces), ' ');
    column += spaces;
    text.remove_prefix(tab + 1);
  }
}

int DisplayColumn(std::string_view line, size_t byte_col) {
  int column = 0;
  ExpandTabs(line.substr(0, byte_col), column);
  return column;
}

}  // namespace puka
