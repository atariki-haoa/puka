#include "editor/Document.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "editor/Utf8.hpp"
#include "syntax/LanguageRegistry.hpp"

namespace puka {

namespace {

std::optional<std::string> ReadFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// Writes `content` to `tmp_path`, carrying over the permissions of the
// `target` it's about to replace. They're applied before any content is
// written so a private file is never readable by others, not even briefly.
bool WriteReplacement(const std::filesystem::path& tmp_path, const std::filesystem::path& target,
                      const std::string& content) {
  std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
  if (!out) return false;

  std::error_code ec;
  auto target_status = std::filesystem::status(target, ec);
  if (std::filesystem::exists(target_status)) {
    std::filesystem::permissions(tmp_path, target_status.permissions(), ec);
    if (ec) return false;
  }

  out << content;
  // A full disk often only shows up when the last buffered bytes are flushed.
  out.close();
  return !out.fail();
}

}  // namespace

std::optional<Document> Document::Open(const std::filesystem::path& path) {
  // Stamped before reading: a write landing in between then shows up as an
  // external change later, instead of going unnoticed.
  auto stamp = StampOf(path);
  auto content = ReadFile(path);
  if (!content) return std::nullopt;

  Document doc(path, std::move(*content));
  doc.disk_stamp_ = stamp;
  if (const LanguageSpec* spec = LanguageRegistry::Instance().Detect(path)) {
    doc.highlighter_ = std::make_unique<Highlighter>(*spec);
    doc.highlighter_->ReparseFull(doc.buffer_.ToString());
  }
  return doc;
}

Document::Document(std::filesystem::path path, std::string content)
    : path_(std::move(path)), buffer_(std::move(content)) {}

std::string Document::DisplayName() const {
  return path_.empty() ? "untitled" : path_.filename().string();
}

std::optional<Document::DiskStamp> Document::StampOf(const std::filesystem::path& path) {
  std::error_code ec;
  auto modified = std::filesystem::last_write_time(path, ec);
  if (ec) return std::nullopt;
  auto size = std::filesystem::file_size(path, ec);
  if (ec) return std::nullopt;
  return DiskStamp{modified, size};
}

bool Document::ChangedOnDisk() const {
  auto current = StampOf(path_);
  return current.has_value() && current != disk_stamp_;
}

bool Document::Reload() {
  auto stamp = StampOf(path_);
  auto content = ReadFile(path_);
  if (!content) return false;

  disk_stamp_ = stamp;
  if (*content == buffer_.ToString()) {  // only touched, or changed to the same thing
    buffer_.MarkSaved();
    return true;
  }

  size_t character = CodepointCount(buffer_.Line(cursor_.row).substr(0, cursor_.col));
  buffer_ = Buffer(std::move(*content));
  selection_anchor_.reset();
  cursor_.row = std::min(cursor_.row, buffer_.LineCount() - 1);
  cursor_.col = ByteOfCodepoint(buffer_.Line(cursor_.row), character);
  if (highlighter_) highlighter_->ReparseFull(buffer_.ToString());
  return true;
}

SaveResult Document::Save(ExternalChanges policy) {
  if (path_.empty()) return SaveResult::Failed;
  if (policy == ExternalChanges::Keep && ChangedOnDisk()) return SaveResult::ChangedOnDisk;

  // Renaming over a symlink would replace the link itself, so write next to
  // (and rename over) the file it points at.
  std::error_code ec;
  std::filesystem::path target = std::filesystem::canonical(path_, ec);
  if (ec) target = path_;  // deleted since it was opened -- saving recreates it

  std::filesystem::path tmp_path = target;
  tmp_path += ".puka.tmp";
  if (!WriteReplacement(tmp_path, target, buffer_.ToString())) {
    std::filesystem::remove(tmp_path, ec);
    return SaveResult::Failed;
  }
  std::filesystem::rename(tmp_path, target, ec);
  if (ec) {
    std::filesystem::remove(tmp_path, ec);
    return SaveResult::Failed;
  }
  disk_stamp_ = StampOf(path_);
  buffer_.MarkSaved();
  return SaveResult::Saved;
}

std::vector<HighlightSpan> Document::HighlightSpans(size_t start_byte, size_t end_byte) const {
  if (!highlighter_) return {};
  return highlighter_->SpansForByteRange(start_byte, end_byte);
}

void Document::InsertText(std::string_view text) {
  if (HasSelection()) DeleteSelection();
  BufferEdit edit = buffer_.InsertText(cursor_.row, cursor_.col, text);
  cursor_.row = edit.new_end_row;
  cursor_.col = edit.new_end_col;
  if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
}

void Document::InsertChar(char c) { InsertText(std::string_view(&c, 1)); }

void Document::InsertNewline() { InsertText("\n"); }

void Document::DeleteBackward() {
  if (HasSelection()) {
    DeleteSelection();
    return;
  }
  if (cursor_.col > 0) {
    size_t prev_col = PrevCodepoint(buffer_.Line(cursor_.row), cursor_.col);
    auto [text, edit] = buffer_.DeleteRange(cursor_.row, prev_col, cursor_.row, cursor_.col);
    (void)text;
    cursor_.col = prev_col;
    if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
  } else if (cursor_.row > 0) {
    size_t prev_len = buffer_.Line(cursor_.row - 1).size();
    auto [text, edit] = buffer_.DeleteRange(cursor_.row - 1, prev_len, cursor_.row, 0);
    (void)text;
    cursor_.row -= 1;
    cursor_.col = prev_len;
    if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
  }
}

void Document::DeleteForward() {
  if (HasSelection()) {
    DeleteSelection();
    return;
  }
  std::string_view line = buffer_.Line(cursor_.row);
  if (cursor_.col < line.size()) {
    auto [text, edit] = buffer_.DeleteRange(cursor_.row, cursor_.col, cursor_.row,
                                            NextCodepoint(line, cursor_.col));
    (void)text;
    if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
  } else if (cursor_.row + 1 < buffer_.LineCount()) {
    auto [text, edit] = buffer_.DeleteRange(cursor_.row, cursor_.col, cursor_.row + 1, 0);
    (void)text;
    if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
  }
}

void Document::DeleteLine() {
  // Unlike the Move*/DeleteSelection paths, this doesn't go through
  // UpdateSelectionAnchor -- drop any active selection explicitly so its
  // anchor can't outlive this edit and end up pointing at a row that no
  // longer exists.
  selection_anchor_.reset();
  size_t row = cursor_.row;
  size_t line_count = buffer_.LineCount();

  size_t row0, col0, row1, col1;
  if (line_count == 1) {
    // The only line in the buffer -- nothing to join, just clear it.
    row0 = 0;
    col0 = 0;
    row1 = 0;
    col1 = buffer_.Line(0).size();
  } else if (row + 1 < line_count) {
    // Consume this line plus the newline after it, so the line below slides
    // up into its place.
    row0 = row;
    col0 = 0;
    row1 = row + 1;
    col1 = 0;
  } else {
    // Last line -- there's no newline after it to consume, so consume the
    // one before it instead.
    row0 = row - 1;
    col0 = buffer_.Line(row - 1).size();
    row1 = row;
    col1 = buffer_.Line(row).size();
  }

  auto [text, edit] = buffer_.DeleteRange(row0, col0, row1, col1);
  (void)text;
  cursor_.row = row0;
  cursor_.col = col0;
  if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
}

void Document::UpdateSelectionAnchor(bool extend_selection) {
  if (extend_selection) {
    if (!selection_anchor_) selection_anchor_ = cursor_;
  } else {
    selection_anchor_.reset();
  }
}

void Document::MoveToRow(size_t row) {
  size_t character = CodepointCount(buffer_.Line(cursor_.row).substr(0, cursor_.col));
  cursor_.row = row;
  cursor_.col = ByteOfCodepoint(buffer_.Line(row), character);
}

void Document::MoveLeft(bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  if (cursor_.col > 0) {
    cursor_.col = PrevCodepoint(buffer_.Line(cursor_.row), cursor_.col);
  } else if (cursor_.row > 0) {
    cursor_.row -= 1;
    cursor_.col = buffer_.Line(cursor_.row).size();
  }
}

void Document::MoveRight(bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  std::string_view line = buffer_.Line(cursor_.row);
  if (cursor_.col < line.size()) {
    cursor_.col = NextCodepoint(line, cursor_.col);
  } else if (cursor_.row + 1 < buffer_.LineCount()) {
    cursor_.row += 1;
    cursor_.col = 0;
  }
}

void Document::MoveUp(bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  if (cursor_.row == 0) return;
  MoveToRow(cursor_.row - 1);
}

void Document::MoveDown(bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  if (cursor_.row + 1 >= buffer_.LineCount()) return;
  MoveToRow(cursor_.row + 1);
}

void Document::MoveHome(bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  cursor_.col = 0;
}

void Document::MoveEnd(bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  cursor_.col = buffer_.Line(cursor_.row).size();
}

void Document::MovePageUp(size_t page_size, bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  MoveToRow((cursor_.row > page_size) ? cursor_.row - page_size : 0);
}

void Document::MovePageDown(size_t page_size, bool extend_selection) {
  UpdateSelectionAnchor(extend_selection);
  size_t last_row = buffer_.LineCount() - 1;
  MoveToRow(std::min(last_row, cursor_.row + page_size));
}

std::pair<Cursor, Cursor> Document::SelectionRange() const {
  Cursor anchor = selection_anchor_.value_or(cursor_);
  auto key = [](const Cursor& c) { return std::pair(c.row, c.col); };
  return key(anchor) <= key(cursor_) ? std::pair(anchor, cursor_) : std::pair(cursor_, anchor);
}

std::string Document::SelectedText() const {
  if (!HasSelection()) return "";
  auto [start, end] = SelectionRange();
  return buffer_.ToString().substr(buffer_.ByteOffset(start.row, start.col),
                                    buffer_.ByteOffset(end.row, end.col) -
                                        buffer_.ByteOffset(start.row, start.col));
}

std::string Document::SelectionOrLineText() const {
  if (HasSelection()) return SelectedText();
  return std::string(buffer_.Line(cursor_.row)) + "\n";
}

void Document::DeleteSelection() {
  auto [start, end] = SelectionRange();
  auto [text, edit] = buffer_.DeleteRange(start.row, start.col, end.row, end.col);
  (void)text;
  cursor_ = start;
  selection_anchor_.reset();
  if (highlighter_) highlighter_->Edit(edit, buffer_.ToString());
}

void Document::CutSelectionOrLine() {
  if (HasSelection()) {
    DeleteSelection();
  } else {
    DeleteLine();
  }
}

bool Document::Undo() {
  selection_anchor_.reset();  // buffer content shifts arbitrarily -- see DeleteLine's own comment
  BufferEdit edit{};
  bool ok = buffer_.Undo(&cursor_, &edit);
  if (ok && highlighter_) highlighter_->Edit(edit, buffer_.ToString());
  return ok;
}

bool Document::Redo() {
  selection_anchor_.reset();
  BufferEdit edit{};
  bool ok = buffer_.Redo(&cursor_, &edit);
  if (ok && highlighter_) highlighter_->Edit(edit, buffer_.ToString());
  return ok;
}

}  // namespace puka
