#include <ftxui/dom/node.hpp>
#include <ftxui/screen/screen.hpp>

#include "test_util.hpp"
#include "ui/DiffView.hpp"

using namespace puka;
using namespace puka::test;

namespace {

void TestTabsAreDrawnAsIndentation() {
  bool show = true;
  DiffView view(&show);
  GitFileDiff diff;
  diff.available = true;
  diff.lines = {{GitDiffLineOrigin::Context, 1, 1, "\tbody"}};
  view.SetDiff("file.go", diff);

  auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(80), ftxui::Dimension::Fixed(24));
  ftxui::Render(screen, view.OnRender());
  std::string out = screen.ToString();
  Check(out.find("    body") != std::string::npos, "a leading tab indents by four");
}

}  // namespace

int main() {
  TestTabsAreDrawnAsIndentation();

  if (g_failures == 0) {
    std::cout << "test_diff_view: all tests passed\n";
    return 0;
  }
  std::cerr << "test_diff_view: " << g_failures << " failure(s)\n";
  return 1;
}
