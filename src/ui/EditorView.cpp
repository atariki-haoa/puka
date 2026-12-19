#include "ui/EditorView.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <utility>

#include <ftxui/component/event.hpp>
#include <ftxui/component/mouse.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/terminal.hpp>

#include "editor/Utf8.hpp"
#include "syntax/Theme.hpp"
#include "ui/TabStops.hpp"

namespace puka {
using namespace ftxui;

namespace {

// VSCode Dark+'s own `editor.selectionBackground`, consistent with the rest
// of the palette in syntax/Theme.cpp (also sourced from Dark+).
const Color kSelectionBg = Color::RGB(0x26, 0x4F, 0x78);

struct Fragment {
  size_t start_col, end_col;
  std::string_view capture;
  // More than one can apply to the same fragment (e.g. the cursor sitting
  // inside an active selection) -- the render loop below applies selected,
  // then is_match, then is_cursor last, so the cursor cell always stays the
  // most visible of the three.
  bool selected = false;
  bool is_cursor = false;
  bool is_match = false;
};

// Splits `fragments` so that [start, end) has `mark` applied to it,
// preserving each fragment's existing capture/flags on both sides of the
// cut -- including when the range spans more than one capture-colored
// fragment, unlike a splice that only ever touches the one fragment
// containing `start`. No-ops (returns `fragments` unchanged) if the range is
// empty or doesn't intersect anything -- callers own the "nothing to splice
// into" phantom-cell case themselves (see RenderLine).
template <typename Mark>
std::vector<Fragment> SpliceRange(std::vector<Fragment> fragments, size_t start, size_t end, Mark mark) {
  if (end <= start) return fragments;
  std::vector<Fragment> out;
  for (const auto& f : fragments) {
    size_t s = std::max(f.start_col, start);
    size_t e = std::min(f.end_col, end);
    if (s >= e) {
      out.push_back(f);
      continue;
    }
    if (f.start_col < s) out.push_back({f.start_col, s, f.capture, f.selected, f.is_cursor, f.is_match});
    Fragment marked = f;
    marked.start_col = s;
    marked.end_col = e;
    mark(marked);
    out.push_back(marked);
    if (e < f.end_col) out.push_back({e, f.end_col, f.capture, f.selected, f.is_cursor, f.is_match});
  }
  return out;
}

// Builds one line's colored fragments (from the document's highlight spans,
// if any), then layers the active selection (if any part of it falls on this
// row), then the cursor's own single-column cell or a Ctrl+F match range --
// mutually exclusive per row, same as before: a match on the cursor's own
// row (always true right after a search jump, since that's what moves the
// cursor there) shows the match highlight instead of the inverted cursor.
// `line_start_byte` is the row's ByteOffset, passed in because computing it
// walks every line above.
Element RenderLine(const Document& doc, size_t row, size_t line_start_byte, bool is_current,
                    std::optional<std::pair<size_t, size_t>> match_range,
                    std::optional<std::pair<size_t, size_t>> selection_range_on_row) {
  std::string_view line_text = doc.buffer().Line(row);

  std::vector<Fragment> fragments;
  size_t pos = 0;
  for (const auto& span : doc.HighlightSpans(line_start_byte, line_start_byte + line_text.size())) {
    size_t s = std::min(span.start_byte - line_start_byte, line_text.size());
    size_t e = std::min(span.end_byte - line_start_byte, line_text.size());
    if (s > pos) fragments.push_back({pos, s, ""});
    if (e > s) fragments.push_back({s, e, span.capture_name});
    pos = std::max(pos, e);
  }
  if (pos < line_text.size()) fragments.push_back({pos, line_text.size(), ""});

  if (selection_range_on_row) {
    auto [sel_start, sel_end] = *selection_range_on_row;
    if (line_text.empty() && sel_end > sel_start) {
      // An empty line fully inside a multi-line selection has no fragment
      // for SpliceRange to cut into -- without this it would render as a
      // gap in the middle of an otherwise-highlighted selection.
      fragments = {{0, 1, "", true, false, false}};
    } else {
      fragments = SpliceRange(std::move(fragments), sel_start, std::min(sel_end, line_text.size()),
                               [](Fragment& f) { f.selected = true; });
    }
  }

  if (match_range) {
    size_t start = std::min(match_range->first, line_text.size());
    size_t end = std::min(match_range->second, line_text.size());
    if (start >= line_text.size()) {
      fragments.push_back({start, start + 1, "", false, false, true});
    } else {
      fragments = SpliceRange(std::move(fragments), start, end, [](Fragment& f) { f.is_match = true; });
    }
  } else if (is_current) {
    size_t cursor_col = std::min(doc.cursor().col, line_text.size());
    if (cursor_col >= line_text.size()) {
      // Cursor past end of line (or the line is empty) -- a phantom cell.
      fragments.push_back({cursor_col, cursor_col + 1, "", false, true, false});
    } else {
      fragments = SpliceRange(std::move(fragments), cursor_col, NextCodepoint(line_text, cursor_col),
                               [](Fragment& f) { f.is_cursor = true; });
    }
  }

  Elements parts;
  int column = 0;
  for (const auto& f : fragments) {
    std::string segment = (f.start_col >= line_text.size())
                               ? " "
                               : ExpandTabs(line_text.substr(f.start_col, f.end_col - f.start_col), column);
    Element el = text(segment);
    if (!f.capture.empty()) el = ApplyCaptureStyle(f.capture, el);
    if (f.selected) el = el | bgcolor(kSelectionBg);
    if (f.is_match) el = el | bgcolor(Color::Yellow) | color(Color::Black);
    if (f.is_cursor) el = el | inverted;
    parts.push_back(el);
  }
  return parts.empty() ? text("") : hbox(std::move(parts));
}

}  // namespace

EditorView::EditorView(DocumentManager& documents) : documents_(documents) {}

Element EditorView::OnRender() {
  if (documents_.empty()) {
    return vbox({filler(), hcenter(text("No file open") | dim), filler()});
  }

  const auto& docs = documents_.documents();
  tab_boxes_.assign(docs.size(), Box());
  Elements tabs;
  for (size_t i = 0; i < docs.size(); ++i) {
    std::string label = " " + docs[i].DisplayName() + (docs[i].dirty() ? " *" : "") + " ";
    Element tab = text(label);
    if (i == documents_.active_index()) tab = tab | inverted | bold;
    tab = tab | reflect(tab_boxes_[i]);
    tabs.push_back(tab);
  }
  Element tab_bar = hbox(std::move(tabs));
  bool focused = Focused();
  if (focused) tab_bar = tab_bar | color(Color::Cyan);

  const Document& doc = docs[documents_.active_index()];
  size_t total_lines = doc.buffer().LineCount();
  size_t digits = std::to_string(total_lines).size();
  int gutter_width = static_cast<int>(digits) + 1;

  // Only the rows that could end up on screen are built: `frame` below keeps
  // the cursor's row centered, so a full terminal height on each side of it is
  // always enough, and the result is identical to building the whole file.
  size_t margin = static_cast<size_t>(std::max(1, Terminal::Size().dimy));
  size_t cursor_row = doc.cursor().row;
  size_t first_row = cursor_row > margin ? cursor_row - margin : 0;
  size_t end_row = std::min(total_lines, cursor_row + margin + 1);
  size_t line_start_byte = doc.buffer().ByteOffset(first_row, 0);

  Elements lines;
  for (size_t row = first_row; row < end_row; ++row) {
    bool is_current = (row == doc.cursor().row);
    std::optional<std::pair<size_t, size_t>> match_range;
    if (find_active_ && find_has_match_ && row == find_match_row_) {
      match_range = {find_match_start_col_, find_match_end_col_};
    }

    std::optional<std::pair<size_t, size_t>> selection_range_on_row;
    if (doc.HasSelection()) {
      auto [sel_start, sel_end] = doc.SelectionRange();
      if (row >= sel_start.row && row <= sel_end.row) {
        size_t s = (row == sel_start.row) ? sel_start.col : 0;
        size_t e = (row == sel_end.row) ? sel_end.col : doc.buffer().Line(row).size();
        selection_range_on_row = {s, e};
      }
    }

    std::string number = std::to_string(row + 1);
    std::string gutter_text(digits - number.size(), ' ');
    gutter_text += number;
    gutter_text += ' ';
    Element gutter = text(gutter_text);
    if (!is_current) gutter = gutter | dim;

    // The cursor is rendered as an inverted (block-style) character spliced
    // into the colored fragments, rather than relying on the terminal's own
    // cursor, which FTXUI doesn't otherwise place for us here.
    Element code = RenderLine(doc, row, line_start_byte, is_current, match_range, selection_range_on_row);
    lines.push_back(hbox({gutter, code}));
    line_start_byte += doc.buffer().Line(row).size() + 1;
  }

  std::string_view cursor_line = doc.buffer().Line(cursor_row);
  Element content = vbox(std::move(lines)) |
                    focusPosition(gutter_width + DisplayColumn(cursor_line, doc.cursor().col),
                                  static_cast<int>(cursor_row - first_row)) |
                    frame | flex;

  std::string status =
      "Ln " + std::to_string(cursor_row + 1) + ", Col " +
      std::to_string(CodepointCount(cursor_line.substr(0, doc.cursor().col)) + 1);
  Element bottom_bar = find_active_ ? RenderFindBar() : hbox({filler(), text(status) | dim, text(" ")});

  // The colored divider right under the tab bar is the main "you just
  // switched panes" signal -- it flips the instant focus changes, no
  // animation timing/state needed for something this immediate.
  Element top_separator = separator() | color(focused ? Color::Cyan : Color::GrayDark);

  return vbox({tab_bar, top_separator, content, separator(), bottom_bar});
}

Element EditorView::RenderFindBar() {
  Element status;
  if (find_query_.empty()) {
    status = text("");
  } else if (find_has_match_) {
    status = text("Ln " + std::to_string(find_match_row_ + 1)) | dim;
  } else {
    status = text("no match") | color(Color::Red);
  }
  return hbox({text(" Find: ") | bold, text(find_query_) | underlined, text(" "), status, filler(),
               text("Enter/↓ next  ↑ prev  Esc close") | dim, text(" ")});
}

bool EditorView::OnEvent(Event event) {
  if (documents_.empty()) return false;

  if (event.is_mouse() && event.mouse().button == Mouse::Left &&
      event.mouse().motion == Mouse::Pressed) {
    for (size_t i = 0; i < tab_boxes_.size(); ++i) {
      if (!tab_boxes_[i].Contain(event.mouse().x, event.mouse().y)) continue;
      documents_.SetActiveIndex(i);
      TakeFocus();
      return true;
    }
  }

  Document* doc = documents_.Active();

  if (find_active_) {
    if (event == Event::Escape) {
      find_active_ = false;
      return true;
    }
    if (event == Event::Return || event == Event::ArrowDown) {
      FindNext();
      return true;
    }
    if (event == Event::ArrowUp) {
      FindPrev();
      return true;
    }
    if (event == Event::Backspace) {
      find_query_.resize(PrevCodepoint(find_query_, find_query_.size()));
      FindFromScratch();
      return true;
    }
    if (event.is_character()) {
      find_query_ += event.character();
      FindFromScratch();
      return true;
    }
    return true;  // swallow everything else while the find bar has focus
  }

  if (event == Event::ArrowLeft) { doc->MoveLeft(); return true; }
  if (event == Event::ArrowRight) { doc->MoveRight(); return true; }
  if (event == Event::ArrowUp) { doc->MoveUp(); return true; }
  if (event == Event::ArrowDown) { doc->MoveDown(); return true; }
  if (event == Event::Home) { doc->MoveHome(); return true; }
  if (event == Event::End) { doc->MoveEnd(); return true; }

  // Shift+<key> text selection. Like Alt+Right/Alt+Left in KeymapDefaults.cpp
  // (see that file's own comment), FTXUI has no named event for these, so
  // these are the raw xterm CSI sequences with modifier code 2 (Shift) --
  // reaches puka in most modern terminal emulators, but isn't guaranteed
  // universally the way the plain arrows above are.
  if (event == Event::Special("\x1B[1;2D")) { doc->MoveLeft(true); return true; }
  if (event == Event::Special("\x1B[1;2C")) { doc->MoveRight(true); return true; }
  if (event == Event::Special("\x1B[1;2A")) { doc->MoveUp(true); return true; }
  if (event == Event::Special("\x1B[1;2B")) { doc->MoveDown(true); return true; }
  if (event == Event::Special("\x1B[1;2H")) { doc->MoveHome(true); return true; }
  if (event == Event::Special("\x1B[1;2F")) { doc->MoveEnd(true); return true; }
  if (event == Event::PageUp || event == Event::PageDown) {
    size_t page = static_cast<size_t>(std::max(1, Terminal::Size().dimy - 4));
    if (event == Event::PageUp) doc->MovePageUp(page);
    else doc->MovePageDown(page);
    return true;
  }
  if (event == Event::Backspace) { doc->DeleteBackward(); return true; }
  if (event == Event::Delete) { doc->DeleteForward(); return true; }
  if (event == Event::Return) { doc->InsertNewline(); return true; }
  if (event.is_character()) {
    doc->InsertText(event.character());
    return true;
  }
  return false;
}

namespace {
// A jump leaves the cursor on the match, so this doubles as "where the current
// match is" -- unlike find_match_row_, it stays valid when the tab changes or
// its file is reloaded while the find bar is open.
size_t CursorByte(const Document& doc) {
  return doc.buffer().ByteOffset(doc.cursor().row, doc.cursor().col);
}
}  // namespace

void EditorView::ActivateFind() {
  if (documents_.empty()) return;
  Document* doc = documents_.Active();
  find_active_ = true;
  find_query_.clear();
  find_has_match_ = false;
  find_origin_byte_ = CursorByte(*doc);
  TakeFocus();
}

namespace {
std::string ToLowerCopy(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}
}  // namespace

// Plain case-insensitive substring search over the whole buffer content
// (byte-oriented, same as Buffer itself -- see its own doc comment), mapping
// the hit back to row/col via Buffer::RowCol. Good enough for the file sizes
// a terminal editor actually opens; not trying to be a streaming/regex
// search engine.
void EditorView::SearchAndJump(Document& doc, size_t from_byte, bool forward) {
  find_has_match_ = false;
  if (find_query_.empty()) return;

  std::string content = ToLowerCopy(doc.buffer().ToString());
  std::string query = ToLowerCopy(find_query_);
  if (content.empty()) return;

  size_t pos;
  if (forward) {
    pos = content.find(query, from_byte);
    if (pos == std::string::npos) pos = content.find(query, 0);
  } else {
    pos = (from_byte == 0) ? std::string::npos : content.rfind(query, from_byte - 1);
    if (pos == std::string::npos) pos = content.rfind(query, content.size());
  }
  if (pos == std::string::npos) return;

  find_has_match_ = true;
  auto [row, col] = doc.buffer().RowCol(pos);
  find_match_row_ = row;
  find_match_start_col_ = col;
  find_match_end_col_ = col + find_query_.size();
  doc.cursor().row = row;
  doc.cursor().col = col;
}

void EditorView::FindFromScratch() {
  if (documents_.empty()) return;
  SearchAndJump(*documents_.Active(), find_origin_byte_, /*forward=*/true);
}

void EditorView::FindNext() {
  if (documents_.empty()) return;
  Document& doc = *documents_.Active();
  size_t from = find_has_match_ ? CursorByte(doc) + find_query_.size() : find_origin_byte_;
  SearchAndJump(doc, from, /*forward=*/true);
}

void EditorView::FindPrev() {
  if (documents_.empty()) return;
  Document& doc = *documents_.Active();
  size_t from = find_has_match_ ? CursorByte(doc) : find_origin_byte_;
  SearchAndJump(doc, from, /*forward=*/false);
}

}  // namespace puka
