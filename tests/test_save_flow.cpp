#include <filesystem>
#include <fstream>
#include <sstream>

#include <ftxui/component/event.hpp>

#include "app/SaveFlow.hpp"
#include "test_util.hpp"

using namespace puka;
using namespace puka::test;
namespace fs = std::filesystem;

namespace {

void WriteFile(const fs::path& path, const std::string& content) {
  std::ofstream(path, std::ios::binary) << content;
}

std::string ReadFile(const fs::path& path) {
  std::ostringstream ss;
  ss << std::ifstream(path, std::ios::binary).rdbuf();
  return ss.str();
}

// Two tabs open on real files, "a.txt" and "b.txt" (active), plus the flow
// under test. Questions are answered by sending the dialog key presses, the
// way the running app does.
struct Fixture {
  fs::path dir = fs::temp_directory_path() / "puka_test_save_flow";
  DocumentManager docs;
  bool asking = false;
  int saves = 0;
  bool quit = false;
  ConfirmDialog dialog{&asking};
  SaveFlow flow{docs, dialog, [this] { ++saves; }, [this] { quit = true; }};

  Fixture() {
    fs::remove_all(dir);
    fs::create_directories(dir);
    WriteFile(dir / "a.txt", "a");
    WriteFile(dir / "b.txt", "b");
    docs.OpenFile(dir / "a.txt");
    docs.OpenFile(dir / "b.txt");
  }
  ~Fixture() { fs::remove_all(dir); }

  void Edit(size_t tab) {
    docs.SetActiveIndex(tab);
    docs.Active()->InsertText("new ");
  }
  void Press(const char* key) { dialog.OnEvent(ftxui::Event::Character(key)); }
  void PressEsc() { dialog.OnEvent(ftxui::Event::Escape); }
};

void TestNothingIsAskedWithoutUnsavedChanges() {
  Fixture f;
  f.flow.Close();
  Check(!f.asking && f.docs.documents().size() == 1, "a clean tab closes right away");
  f.flow.Quit();
  Check(!f.asking && f.quit, "quitting with only clean tabs is immediate");
}

void TestClosingADirtyTab() {
  Fixture f;
  f.Edit(1);
  f.flow.Close();
  Check(f.asking && f.docs.documents().size() == 2, "closing a dirty tab asks first");
  f.PressEsc();
  Check(f.docs.documents().size() == 2 && f.docs.Active()->dirty(), "Esc keeps the tab as it was");

  f.flow.Close();
  f.Press("s");
  Check(f.docs.documents().size() == 1 && f.saves == 1, "save closes the tab");
  Check(ReadFile(f.dir / "b.txt") == "new b", "save wrote the changes before closing");

  f.Edit(0);
  f.flow.Close();
  f.Press("d");
  Check(f.docs.empty() && ReadFile(f.dir / "a.txt") == "a", "discard closes without writing");
}

void TestQuittingWithDirtyTabs() {
  Fixture f;
  f.Edit(0);
  f.Edit(1);
  f.flow.Quit();
  Check(f.asking && !f.quit, "quitting with dirty tabs asks first");
  f.PressEsc();
  Check(!f.quit, "Esc cancels quitting");

  f.flow.Quit();
  f.Press("s");
  Check(f.quit && f.saves == 2, "save all saves every dirty tab, then quits");
  Check(ReadFile(f.dir / "a.txt") == "new a" && ReadFile(f.dir / "b.txt") == "new b",
        "both files were written");
}

void TestDiscardingOnQuit() {
  Fixture f;
  f.Edit(0);
  f.flow.Quit();
  f.Press("d");
  Check(f.quit && ReadFile(f.dir / "a.txt") == "a", "discard all quits without writing");
}

void TestConflictWhileQuitting() {
  Fixture f;
  f.Edit(0);
  f.Edit(1);
  WriteFile(f.dir / "a.txt", "from elsewhere");
  f.flow.Quit();
  f.Press("s");
  Check(f.asking && !f.quit, "a conflict interrupts save all");
  Check(f.docs.active_index() == 0, "the conflicting tab is the one on screen");
  Check(ReadFile(f.dir / "a.txt") == "from elsewhere", "nothing is overwritten before answering");

  f.Press("o");
  Check(f.quit, "answering the conflict resumes saving the rest and quits");
  Check(ReadFile(f.dir / "a.txt") == "new a" && ReadFile(f.dir / "b.txt") == "new b",
        "both files were written after the conflict");
}

void TestReloadingOnConflict() {
  Fixture f;
  f.Edit(1);
  WriteFile(f.dir / "b.txt", "from elsewhere");
  f.flow.Close();
  f.Press("s");
  f.Press("r");
  Check(f.docs.documents().size() == 2, "reloading keeps the tab open to look at it");
  Check(f.docs.Active()->buffer().ToString() == "from elsewhere", "the disk version is shown");
}

void TestAFailedSaveClosesNothing() {
  Fixture f;
  f.Edit(1);
  fs::remove_all(f.dir);
  f.flow.Close();
  f.Press("s");
  Check(f.asking && f.saves == 0, "a failed save is reported");
  f.PressEsc();
  Check(f.docs.documents().size() == 2 && f.docs.Active()->dirty(), "the tab stays open and dirty");

  f.flow.Quit();
  f.Press("s");
  Check(!f.quit, "a failed save doesn't quit");
}

}  // namespace

int main() {
  TestNothingIsAskedWithoutUnsavedChanges();
  TestClosingADirtyTab();
  TestQuittingWithDirtyTabs();
  TestDiscardingOnQuit();
  TestConflictWhileQuitting();
  TestReloadingOnConflict();
  TestAFailedSaveClosesNothing();

  if (g_failures == 0) {
    std::cout << "test_save_flow: all tests passed\n";
    return 0;
  }
  std::cerr << "test_save_flow: " << g_failures << " failure(s)\n";
  return 1;
}
