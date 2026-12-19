#include "ui/ShortcutsPopup.hpp"

#include <algorithm>
#include <cctype>

#include <ftxui/component/component.hpp>
#include <ftxui/component/component_options.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/terminal.hpp>

namespace puka {
using namespace ftxui;

namespace {
std::string ToLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                  [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}
}  // namespace

ShortcutsPopup::ShortcutsPopup(std::vector<ShortcutEntry> shortcuts, bool* show)
    : shortcuts_(std::move(shortcuts)), show_(show) {
  InputOption opt;
  opt.content = &filter_;
  opt.placeholder = "Filter shortcuts";
  opt.multiline = false;  // MUST be false: default true means Enter inserts a literal
                           // '\n' instead of falling through to the close-on-Return check.
  opt.on_change = [this] { selected_ = 0; };
  filter_input_ = Input(opt);
  Add(filter_input_);
}

std::vector<int> ShortcutsPopup::FilteredIndices() const {
  std::vector<int> indices;
  std::string needle = ToLower(filter_);
  for (size_t i = 0; i < shortcuts_.size(); ++i) {
    const auto& s = shortcuts_[i];
    if (needle.empty() || ToLower(s.label).find(needle) != std::string::npos ||
        ToLower(s.description).find(needle) != std::string::npos) {
      indices.push_back(static_cast<int>(i));
    }
  }
  return indices;
}

Element ShortcutsPopup::OnRender() {
  size_t label_width = 0;
  for (const auto& s : shortcuts_) label_width = std::max(label_width, s.label.size());

  std::vector<int> visible = FilteredIndices();

  Elements rows;
  for (size_t row = 0; row < visible.size(); ++row) {
    const auto& s = shortcuts_[static_cast<size_t>(visible[row])];
    std::string padded_label = s.label + std::string(label_width - s.label.size(), ' ');
    Element line = hbox({text(padded_label) | bold | color(Color::Cyan), text("  "),
                          text(s.description)});
    // This is the position indicator the arrow keys move -- without it the
    // list scrolls (via focusPosition below) but nothing shows *which* row
    // is current, so navigating felt directionless.
    if (region_ == Region::List && static_cast<int>(row) == selected_) line = line | inverted;
    rows.push_back(line);
  }
  if (rows.empty()) rows.push_back(text("No matching shortcuts") | dim);

  // The list keeps growing as shortcuts get added, so it's kept inside a
  // height-bounded, scrollable frame (Up/Down move `selected_`, which
  // `focusPosition` uses to scroll it into view) rather than letting a tall
  // list overflow past a short terminal with no way to see the rest.
  int max_visible = std::max(5, Terminal::Size().dimy - 10);
  Element list =
      vbox(std::move(rows)) | focusPosition(0, selected_) | frame | size(HEIGHT, LESS_THAN, max_visible);

  Element filter_row = hbox({text("Filter: "), filter_input_->Render()});
  if (region_ == Region::Search) filter_row = filter_row | color(Color::Cyan);

  return vbox({
             hcenter(text("Keyboard Shortcuts") | bold),
             separator(),
             filter_row,
             separator(),
             list,
             separator(),
             hcenter(text("Esc / Enter / F1 to close, Up/Down to navigate, type to filter") | dim),
         }) |
         border;
}

bool ShortcutsPopup::OnEvent(Event event) {
  // This component only ever receives events while it's the active modal
  // (see the class comment), so any key is fine to close on -- but keeping
  // it to the three "this means close" keys avoids a stray keystroke (e.g.
  // while scrolling in another view muscle-memory) silently dismissing it.
  // Checked ahead of the filter input so Enter always closes, even mid-type.
  if (event == Event::Escape || event == Event::Return || event == Event::F1) {
    *show_ = false;
    return true;
  }

  int visible_count = static_cast<int>(FilteredIndices().size());

  if (region_ == Region::Search) {
    if (event == Event::ArrowDown && visible_count > 0) {
      region_ = Region::List;
      selected_ = 0;
      return true;
    }
    return filter_input_->OnEvent(event);
  }

  // region_ == Region::List
  if (event == Event::ArrowUp) {
    if (selected_ == 0) {
      region_ = Region::Search;
    } else {
      --selected_;
    }
    return true;
  }
  if (event == Event::ArrowDown) {
    selected_ = std::min(selected_ + 1, std::max(0, visible_count - 1));
    return true;
  }
  return true;
}

}  // namespace puka
