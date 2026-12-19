#include "app/SaveFlow.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace puka {

SaveFlow::SaveFlow(DocumentManager& documents, ConfirmDialog& dialog,
                   std::function<void()> on_saved, std::function<void()> quit)
    : documents_(documents),
      dialog_(dialog),
      on_saved_(std::move(on_saved)),
      quit_(std::move(quit)) {}

void SaveFlow::Save() {
  SaveThen(ExternalChanges::Keep, [] {});
}

void SaveFlow::Close() {
  Document* doc = documents_.Active();
  if (!doc) return;
  if (!doc->dirty()) {
    documents_.CloseActive();
    return;
  }
  dialog_.Ask("Unsaved changes", "Save changes to " + doc->DisplayName() + " before closing?",
              {{'s', "Save",
                [this] {
                  SaveThen(ExternalChanges::Keep, [this] { documents_.CloseActive(); });
                }},
               {'d', "Discard", [this] { documents_.CloseActive(); }}});
}

void SaveFlow::Quit() {
  const auto& docs = documents_.documents();
  auto unsaved = std::count_if(docs.begin(), docs.end(), [](const Document& d) { return d.dirty(); });
  if (unsaved == 0) {
    quit_();
    return;
  }
  std::string what = unsaved == 1 ? "1 file has" : std::to_string(unsaved) + " files have";
  dialog_.Ask("Unsaved changes", what + " unsaved changes. Save before quitting?",
              {{'s', "Save all", [this] { SaveAllThenQuit(); }}, {'d', "Discard all", quit_}});
}

void SaveFlow::SaveThen(ExternalChanges policy, std::function<void()> next) {
  Document* doc = documents_.Active();
  if (!doc) return;

  switch (doc->Save(policy)) {
    case SaveResult::Saved:
      on_saved_();
      next();
      return;
    case SaveResult::ChangedOnDisk:
      dialog_.Ask("File changed on disk",
                  doc->DisplayName() + " was modified outside puka. Keep which version?",
                  {{'o', "Overwrite with mine",
                    [this, next] { SaveThen(ExternalChanges::Overwrite, next); }},
                   // Doesn't go on to `next`: the point is to look at the other version.
                   {'r', "Reload from disk", [this] { Reload(); }}});
      return;
    case SaveResult::Failed:
      dialog_.Ask("Could not save",
                  doc->DisplayName() + " could not be written. Your changes are still open.", {});
      return;
  }
}

void SaveFlow::Reload() {
  Document* doc = documents_.Active();
  if (!doc || doc->Reload()) return;
  dialog_.Ask("Could not reload",
              doc->DisplayName() + " could not be read. Your changes are still open.", {});
}

void SaveFlow::SaveAllThenQuit() {
  const auto& docs = documents_.documents();
  auto it = std::find_if(docs.begin(), docs.end(), [](const Document& d) { return d.dirty(); });
  if (it == docs.end()) {
    quit_();
    return;
  }
  // Switching to the tab being saved means that if it raises a question, the
  // file in question is the one on screen.
  documents_.SetActiveIndex(static_cast<size_t>(it - docs.begin()));
  SaveThen(ExternalChanges::Keep, [this] { SaveAllThenQuit(); });
}

}  // namespace puka
