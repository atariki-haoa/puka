#pragma once
#include <functional>

#include "editor/DocumentManager.hpp"
#include "ui/ConfirmDialog.hpp"

namespace puka {

// Save, close tab and quit -- the three actions that can lose work, either the
// user's unsaved edits or a version of the file written by something else.
// Each one asks through the ConfirmDialog before doing so, and stops (leaving
// everything open) whenever a file can't be written.
class SaveFlow {
 public:
  // `on_saved` runs after every successful write, `quit` once it's safe to
  // leave. `documents` and `dialog` must outlive this object.
  SaveFlow(DocumentManager& documents, ConfirmDialog& dialog, std::function<void()> on_saved,
           std::function<void()> quit);

  void Save();
  void Close();
  void Quit();

 private:
  // Saves the active document, then runs `next` -- possibly much later, if the
  // user has to answer a question first, or never, if they cancel.
  void SaveThen(ExternalChanges policy, std::function<void()> next);
  void Reload();
  void SaveAllThenQuit();

  DocumentManager& documents_;
  ConfirmDialog& dialog_;
  std::function<void()> on_saved_;
  std::function<void()> quit_;
};

}  // namespace puka
