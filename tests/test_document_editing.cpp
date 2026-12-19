#include <filesystem>
#include <fstream>

#include "editor/Document.hpp"
#include "test_util.hpp"

using namespace puka;
using namespace puka::test;

namespace {

Document OpenWith(const std::string& content) {
  auto path = std::filesystem::temp_directory_path() / "puka_test_document_editing.txt";
  std::ofstream(path, std::ios::binary) << content;
  auto doc = Document::Open(path);
  std::filesystem::remove(path);
  return std::move(*doc);
}

void TestBackspaceRemovesAWholeCharacter() {
  Document doc = OpenWith("año");
  doc.cursor() = {0, 3};  // right after the two-byte ñ
  doc.DeleteBackward();
  Check(doc.buffer().ToString() == "ao", "Backspace removes both bytes of ñ");
  Check(doc.cursor().col == 1, "cursor lands where ñ started");

  doc.Undo();
  Check(doc.buffer().ToString() == "año", "undo restores the whole character");
}

void TestDeleteForwardRemovesAWholeCharacter() {
  Document doc = OpenWith("€uro 😀!");
  doc.DeleteForward();
  Check(doc.buffer().ToString() == "uro 😀!", "Delete removes all three bytes of €");
  doc.cursor() = {0, 4};
  doc.DeleteForward();
  Check(doc.buffer().ToString() == "uro !", "Delete removes all four bytes of an emoji");
}

void TestHorizontalMovesStepByCharacter() {
  Document doc = OpenWith("aé😀b");
  size_t expected[] = {1, 3, 7, 8};
  for (size_t col : expected) {
    doc.MoveRight();
    Check(doc.cursor().col == col, "MoveRight stops at byte " + std::to_string(col));
  }
  size_t expected_back[] = {7, 3, 1, 0};
  for (size_t col : expected_back) {
    doc.MoveLeft();
    Check(doc.cursor().col == col, "MoveLeft stops at byte " + std::to_string(col));
  }
}

void TestVerticalMovesKeepTheCharacterColumn() {
  Document doc = OpenWith("abcdef\nñandú\nabcdef");
  doc.cursor() = {0, 1};
  doc.MoveDown();
  Check(doc.cursor().row == 1 && doc.cursor().col == 2, "MoveDown lands after ñ, not inside it");
  doc.MoveDown();
  Check(doc.cursor().row == 2 && doc.cursor().col == 1, "MoveDown keeps the visual column");
  doc.MoveUp();
  Check(doc.cursor().row == 1 && doc.cursor().col == 2, "MoveUp lands after ñ, not inside it");

  doc.cursor() = {0, 1};
  doc.MovePageDown(1);
  Check(doc.cursor().col == 2, "MovePageDown lands on a character boundary");
  doc.cursor() = {2, 1};
  doc.MovePageUp(1);
  Check(doc.cursor().col == 2, "MovePageUp lands on a character boundary");
}

// Files that aren't valid UTF-8 (Latin-1, binary) still have to be editable:
// a byte that doesn't belong to any well-formed sequence counts as one
// character on its own, and never drags a valid neighbor along with it.
void TestInvalidUtf8IsEditedByteByByte() {
  Document doc = OpenWith("a\x80");
  doc.MoveEnd();
  doc.DeleteBackward();
  Check(doc.buffer().ToString() == "a", "a stray continuation byte is deleted alone");

  Document latin1 = OpenWith("a\xF1o");
  latin1.MoveRight();
  latin1.MoveRight();
  Check(latin1.cursor().col == 2, "a lead byte without its continuation is one step");
}

void TestDeleteLineDropsTheSelection() {
  Document doc = OpenWith("a\nb\nc\nd");
  doc.cursor() = {3, 1};
  doc.MoveUp(true);
  doc.MoveUp(true);
  doc.MoveUp(true);
  for (int i = 0; i < 3; ++i) doc.DeleteLine();
  Check(!doc.HasSelection(), "DeleteLine drops the active selection");
  doc.InsertText("x");  // used to delete up to a row that no longer exists
  Check(doc.buffer().ToString() == "xd", "typing after DeleteLine only inserts");
}

}  // namespace

int main() {
  TestBackspaceRemovesAWholeCharacter();
  TestDeleteForwardRemovesAWholeCharacter();
  TestHorizontalMovesStepByCharacter();
  TestVerticalMovesKeepTheCharacterColumn();
  TestInvalidUtf8IsEditedByteByByte();
  TestDeleteLineDropsTheSelection();

  if (g_failures == 0) {
    std::cout << "test_document_editing: all tests passed\n";
    return 0;
  }
  std::cerr << "test_document_editing: " << g_failures << " failure(s)\n";
  return 1;
}
