#include <filesystem>
#include <fstream>

#include <ftxui/component/event.hpp>
#include <ftxui/dom/node.hpp>
#include <ftxui/screen/screen.hpp>

#include "test_util.hpp"
#include "ui/EditorView.hpp"

using namespace puka;
using namespace puka::test;
using namespace ftxui;

namespace {

constexpr int kWidth = 40;
constexpr int kHeight = 14;
constexpr int kTextTop = 2;                  // below the tab bar and its separator
constexpr int kTextHeight = kHeight - 4;     // minus those, the bottom separator and bottom bar

// One open file rendered into an off-screen buffer, as the user would see it.
struct Fixture {
  std::filesystem::path path = std::filesystem::temp_directory_path() / "puka_test_editor_view.txt";
  DocumentManager docs;
  EditorView view{docs};
  Screen screen = Screen::Create(Dimension::Fixed(kWidth), Dimension::Fixed(kHeight));

  explicit Fixture(const std::string& content) {
    std::ofstream(path, std::ios::binary) << content;
    docs.OpenFile(path);
    Draw();
  }
  ~Fixture() { std::filesystem::remove(path); }

  void Draw() {
    screen.Clear();
    Render(screen, view.OnRender());
  }
  void PlaceCursor(size_t row, size_t col) {
    docs.Active()->cursor() = {row, col};
    Draw();
  }
  std::string Row(int y) {
    std::string out;
    for (int x = 0; x < kWidth; ++x) out += screen.at(x, y);
    return out.substr(0, out.find_last_not_of(' ') + 1);
  }
  std::string TextRow(int i) { return Row(kTextTop + i); }
  // The characters drawn inverted inside the text area, i.e. the cursor.
  std::string CursorCell() {
    std::string out;
    for (int y = kTextTop; y < kTextTop + kTextHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        if (screen.PixelAt(x, y).inverted) out += screen.at(x, y);
      }
    }
    return out;
  }
};

bool Contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

void TestTabsAreDrawnAsIndentation() {
  Fixture f("\tone\n\t\ttwo\nab\tc\nñ\td");
  Check(f.TextRow(0) == "1     one", "a leading tab indents by four");
  Check(f.TextRow(1) == "2         two", "tabs add up");
  Check(f.TextRow(2) == "3 ab  c", "a tab reaches the next tab stop, not a fixed width");
  Check(f.TextRow(3) == "4 ñ   d", "tab stops count characters, not bytes");
}

void TestCursorCoversAWholeCharacter() {
  Fixture f("añb");
  f.PlaceCursor(0, 1);
  Check(f.CursorCell() == "ñ", "the cursor on ñ highlights ñ");
  Check(f.TextRow(0) == "1 añb", "the line around the cursor is intact");
  Check(Contains(f.Row(kHeight - 1), "Col 2"), "column on ñ");
  f.PlaceCursor(0, 3);
  Check(Contains(f.Row(kHeight - 1), "Col 3"), "the column shown counts characters, not bytes");
}

void TestHorizontalScrollFollowsTheCursor() {
  std::string accents, tabs(20, '\t');
  for (int i = 0; i < 100; ++i) accents += "ñ";
  Fixture f(accents + "X" + accents + "\n" + tabs + "Y");
  f.PlaceCursor(0, accents.size());
  Check(f.CursorCell() == "X", "cursor stays in view after many accented characters");
  f.PlaceCursor(1, tabs.size());
  Check(f.CursorCell() == "Y", "cursor stays in view after many tabs");
}

void TestVerticalScrollInALongFile() {
  std::string content;
  for (int i = 1; i <= 5000; ++i) content += "line" + std::to_string(i) + "\n";
  Fixture f(content);
  Check(f.TextRow(0) == "   1 line1", "top of the file");

  f.PlaceCursor(2499, 0);
  Check(f.CursorCell() == "l", "cursor is in view in the middle of the file");
  Check(f.TextRow(0) == "2496 line2496", "the cursor's line is kept centered");
  Check(f.TextRow(kTextHeight - 1) == "2505 line2505", "the view is filled below the cursor");

  f.PlaceCursor(5000, 0);
  Check(f.TextRow(kTextHeight - 1) == "5001", "the last line sits at the bottom");
  Check(f.TextRow(0) == "4992 line4992", "the view is filled above the last line");
}

void TestFindBarBackspaceRemovesAWholeCharacter() {
  Fixture f("uno\nñu");
  f.view.ActivateFind();
  for (const char* key : {"ñ", "ñ"}) f.view.OnEvent(Event::Character(key));
  f.view.OnEvent(Event::Backspace);
  f.Draw();
  Check(Contains(f.Row(kHeight - 1), "Find: ñ Ln 2"), "Backspace leaves a query that still matches");
}

void TestFindSurvivesTheFileShrinking() {
  Fixture f("a\nb\nc\nd\nneedle");
  f.view.ActivateFind();
  f.view.OnEvent(Event::Character("n"));
  Check(f.docs.Active()->cursor().row == 4, "find jumps to the match");
  std::ofstream(f.path, std::ios::binary) << "no";
  f.docs.ReloadUnmodifiedFromDisk();
  f.view.OnEvent(Event::Return);
  f.Draw();
  Check(f.docs.Active()->cursor().row == 0, "next match is searched in the reloaded content");
}

}  // namespace

int main() {
  TestTabsAreDrawnAsIndentation();
  TestCursorCoversAWholeCharacter();
  TestHorizontalScrollFollowsTheCursor();
  TestVerticalScrollInALongFile();
  TestFindBarBackspaceRemovesAWholeCharacter();
  TestFindSurvivesTheFileShrinking();

  if (g_failures == 0) {
    std::cout << "test_editor_view: all tests passed\n";
    return 0;
  }
  std::cerr << "test_editor_view: " << g_failures << " failure(s)\n";
  return 1;
}
