#include <filesystem>

#include <ftxui/component/event.hpp>

#include "test_util.hpp"
#include "ui/FileTreeView.hpp"

using namespace puka;
using namespace puka::test;
using ftxui::Event;
namespace fs = std::filesystem;

namespace {

void TestNewFilePromptBackspaceRemovesAWholeCharacter() {
  fs::path dir = fs::temp_directory_path() / "puka_test_file_tree_view";
  fs::remove_all(dir);
  fs::create_directories(dir);

  FileTreeView view(dir, [](const fs::path&) {}, nullptr, nullptr);
  view.OnEvent(Event::Character("n"));
  for (const char* key : {"a", "ñ"}) view.OnEvent(Event::Character(key));
  view.OnEvent(Event::Backspace);
  view.OnEvent(Event::Character("o"));
  view.OnEvent(Event::Return);
  Check(fs::exists(dir / "ao"), "the created file's name has no leftover bytes from ñ");

  fs::remove_all(dir);
}

}  // namespace

int main() {
  TestNewFilePromptBackspaceRemovesAWholeCharacter();

  if (g_failures == 0) {
    std::cout << "test_file_tree_view: all tests passed\n";
    return 0;
  }
  std::cerr << "test_file_tree_view: " << g_failures << " failure(s)\n";
  return 1;
}
