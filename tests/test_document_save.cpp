#include <filesystem>
#include <fstream>
#include <sstream>

#include "editor/Document.hpp"
#include "editor/DocumentManager.hpp"
#include "test_util.hpp"

using namespace puka;
using namespace puka::test;
namespace fs = std::filesystem;

namespace {

// A fresh, empty directory per test, so "nothing else was left behind" can be
// asserted by just counting its entries.
fs::path FreshDir() {
  fs::path dir = fs::temp_directory_path() / "puka_test_document_save";
  fs::remove_all(dir);
  fs::create_directories(dir);
  return dir;
}

void WriteFile(const fs::path& path, const std::string& content) {
  std::ofstream(path, std::ios::binary) << content;
}

std::string ReadFile(const fs::path& path) {
  std::ostringstream ss;
  ss << std::ifstream(path, std::ios::binary).rdbuf();
  return ss.str();
}

size_t EntryCount(const fs::path& dir) {
  return static_cast<size_t>(std::distance(fs::directory_iterator(dir), fs::directory_iterator()));
}

void TestSaveKeepsPermissions() {
  fs::path dir = FreshDir();
  fs::path path = dir / "run.sh";
  WriteFile(path, "echo hi\n");

  for (auto mode : {fs::perms(0755), fs::perms(0600)}) {
    fs::permissions(path, mode);
    auto doc = Document::Open(path);
    doc->InsertText("#");
    Check(doc->Save() == SaveResult::Saved, "save succeeds");
    Check(fs::status(path).permissions() == mode, "saving keeps the file's permissions");
  }
  Check(ReadFile(path) == "##echo hi\n", "both saves reached the disk");
  Check(EntryCount(dir) == 1, "no temp file is left behind");
}

void TestSaveWritesThroughSymlinks() {
  fs::path dir = FreshDir();
  fs::create_directories(dir / "real");
  WriteFile(dir / "real" / "target.txt", "old");
  fs::create_symlink("real/target.txt", dir / "link.txt");

  auto doc = Document::Open(dir / "link.txt");
  doc->InsertText("new ");
  Check(doc->Save() == SaveResult::Saved, "save through a symlink succeeds");
  Check(fs::is_symlink(fs::symlink_status(dir / "link.txt")), "the symlink is still a symlink");
  Check(ReadFile(dir / "real" / "target.txt") == "new old", "the symlink's target got the content");
  Check(!doc->dirty(), "document is clean after saving through a symlink");
}

void TestSaveRefusesToOverwriteExternalChanges() {
  fs::path path = FreshDir() / "notes.txt";
  WriteFile(path, "v1");
  auto doc = Document::Open(path);
  Check(!doc->ChangedOnDisk(), "a freshly opened file hasn't changed on disk");

  doc->InsertText("mine ");
  WriteFile(path, "written by someone else");
  Check(doc->ChangedOnDisk(), "an external write is detected");
  Check(doc->Save() == SaveResult::ChangedOnDisk, "a plain save reports the conflict");
  Check(ReadFile(path) == "written by someone else", "a plain save leaves the other version alone");
  Check(doc->dirty(), "document still has unsaved changes after a refused save");

  Check(doc->Save(ExternalChanges::Overwrite) == SaveResult::Saved, "an explicit overwrite saves");
  Check(ReadFile(path) == "mine v1", "an explicit overwrite writes this version");
  Check(!doc->ChangedOnDisk(), "its own write doesn't count as an external change");
  doc->InsertText("more ");
  Check(doc->Save() == SaveResult::Saved, "saving again afterwards needs no confirmation");
}

void TestSaveRecreatesADeletedFile() {
  fs::path path = FreshDir() / "gone.txt";
  WriteFile(path, "content");
  auto doc = Document::Open(path);
  fs::remove(path);
  Check(!doc->ChangedOnDisk(), "a deleted file is not a conflict");
  Check(doc->Save() == SaveResult::Saved && ReadFile(path) == "content", "saving recreates it");
}

void TestFailedSaveKeepsTheChanges() {
  fs::path dir = FreshDir() / "sub";
  fs::create_directories(dir);
  WriteFile(dir / "a.txt", "a");
  auto doc = Document::Open(dir / "a.txt");
  doc->InsertText("b");
  fs::remove_all(dir);
  Check(doc->Save() == SaveResult::Failed, "saving into a missing directory fails");
  Check(doc->dirty(), "a failed save leaves the document dirty");
}

void TestReloadPicksUpTheDiskVersion() {
  fs::path path = FreshDir() / "reload.txt";
  WriteFile(path, "one\ntwo\nthree");
  auto doc = Document::Open(path);
  doc->cursor() = {2, 4};
  doc->MoveLeft(true);
  WriteFile(path, "uno\nñu");
  Check(doc->Reload(), "reload succeeds");
  Check(doc->buffer().ToString() == "uno\nñu", "reload replaces the content");
  Check(!doc->dirty() && !doc->ChangedOnDisk(), "a reloaded document is in sync with the disk");
  Check(!doc->HasSelection(), "reload drops the selection");
  Check(doc->cursor().row == 1 && doc->cursor().col == 3, "cursor is clamped to the new content");
  Check(!doc->Undo(), "undo history doesn't survive into unrelated content");

  fs::remove(path);
  Check(!doc->Reload() && doc->buffer().ToString() == "uno\nñu", "a failed reload changes nothing");
}

void TestOnlyUnmodifiedTabsReloadThemselves() {
  fs::path dir = FreshDir();
  WriteFile(dir / "clean.txt", "old");
  WriteFile(dir / "dirty.txt", "old");
  DocumentManager docs;
  docs.OpenFile(dir / "clean.txt");
  docs.OpenFile(dir / "dirty.txt")->InsertText("mine ");
  WriteFile(dir / "clean.txt", "new version");
  WriteFile(dir / "dirty.txt", "new version");

  docs.ReloadUnmodifiedFromDisk();
  Check(docs.documents()[0].buffer().ToString() == "new version", "a clean tab follows the disk");
  Check(docs.documents()[1].buffer().ToString() == "mine old", "a dirty tab keeps its changes");
}

}  // namespace

int main() {
  TestSaveKeepsPermissions();
  TestSaveWritesThroughSymlinks();
  TestSaveRefusesToOverwriteExternalChanges();
  TestSaveRecreatesADeletedFile();
  TestFailedSaveKeepsTheChanges();
  TestReloadPicksUpTheDiskVersion();
  TestOnlyUnmodifiedTabsReloadThemselves();

  fs::remove_all(fs::temp_directory_path() / "puka_test_document_save");
  if (g_failures == 0) {
    std::cout << "test_document_save: all tests passed\n";
    return 0;
  }
  std::cerr << "test_document_save: " << g_failures << " failure(s)\n";
  return 1;
}
