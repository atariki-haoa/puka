#include "app/Application.hpp"

#include <algorithm>
#include <chrono>
#include <string>
#include <system_error>

#include <ftxui/component/component.hpp>
#include <ftxui/screen/terminal.hpp>

#include "clipboard/Clipboard.hpp"
#include "keys/KeymapDefaults.hpp"
#include "search/SearchService.hpp"
#include "ui/EditorView.hpp"
#include "ui/FileTreeView.hpp"
#include "ui/SearchView.hpp"

namespace puka {
using namespace ftxui;

namespace {

// Translates the CommandRegistry's chord table into the popup's display
// list, merging fallback chords for the same command onto one row (e.g.
// Ctrl+W and Alt+W both close the active tab) so the popup doesn't show the
// same action twice.
std::vector<ShortcutEntry> BuildShortcutEntries(const std::vector<Binding>& bindings) {
  std::vector<ShortcutEntry> entries;
  std::unordered_map<std::string, size_t> index_by_command;
  for (const auto& binding : bindings) {
    auto [it, inserted] = index_by_command.emplace(binding.command, entries.size());
    if (inserted) {
      entries.push_back({binding.label, binding.description});
    } else {
      entries[it->second].label += " / " + binding.label;
    }
  }
  return entries;
}

std::string ShortcutsHint(const std::vector<Binding>& bindings) {
  for (const auto& binding : bindings) {
    if (binding.command == "workbench.action.toggleShortcutsHelp") {
      return binding.label + " " + binding.description;
    }
  }
  return "";
}

// Shortcuts handled directly inside a view's own OnEvent() (F5/t/Enter/
// Shift+Enter in Source Control, Escape in the diff view, Enter/arrows/Esc
// in the editor's find bar once Ctrl+F opens it, n/Enter/Esc for Explorer's
// new-file prompt, d/y/n/Esc for Explorer's delete-confirmation prompt)
// rather than through CommandRegistry's global chord table,
// so BuildShortcutEntries() above never sees them. CLAUDE.md's keybinding
// rule requires every new shortcut -- global or local -- to show up in this
// popup, so this list is the manually-maintained half of that contract.
// Local-only poll: GetRepoStatus never touches the network (ahead/behind is
// computed against whatever the upstream tracking ref was left at by the
// user's last manual fetch/pull/push), so this interval is about UI
// liveness, not request budget -- a few seconds is imperceptible against a
// git status scan that the codebase already treats as cheap enough to run
// on every keypress-triggered refresh. The Explorer's external-change check
// (a few stat() calls on already-expanded directories) is cheap enough to
// share the same cadence.
constexpr std::chrono::seconds kPollInterval{2};

std::vector<ShortcutEntry> ContextualShortcutEntries() {
  return {
      {"Click", "Switch sidebar view (Explorer/Search/Source Control icons)"},
      {"Click", "Switch to that editor tab"},
      {"Click", "Open a file / expand or collapse a folder (Explorer)"},
      {"F5", "Refresh git status (Source Control, focused)"},
      {"t", "Toggle Source Control List/Tree view"},
      {"Enter", "Open file diff vs. HEAD (Source Control)"},
      {"Shift+Enter / o", "Open file directly, no diff (Source Control)"},
      {"Esc", "Close the file diff view"},
      {"Enter / ↓", "Find: jump to next match (Editor, find bar open)"},
      {"↑", "Find: jump to previous match (Editor, find bar open)"},
      {"Esc", "Close the find bar (Editor)"},
      {"Shift+arrows / Shift+Home / Shift+End", "Extend text selection (Editor)"},
      {"n", "Create a new file (Explorer, focused)"},
      {"N", "Create a new folder (Explorer, focused)"},
      {"Enter", "Confirm new file/folder name (Explorer, prompt open)"},
      {"Esc", "Cancel new file/folder creation (Explorer)"},
      {"d / D", "Delete the selected file or folder (Explorer, focused)"},
      {"y / Y", "Confirm deletion (Explorer, prompt open)"},
      {"n / N / Esc", "Cancel deletion (Explorer, prompt open)"},
      {"s", "Save, then close or quit (unsaved changes dialog)"},
      {"d", "Discard changes, then close or quit (unsaved changes dialog)"},
      {"o", "Overwrite the file with your version (changed on disk dialog)"},
      {"r", "Reload the file, dropping your changes (changed on disk dialog)"},
      {"Esc", "Cancel (unsaved changes and changed on disk dialogs)"},
  };
}

}  // namespace

Application::Application(std::filesystem::path workspace_root)
    : workspace_root_(std::move(workspace_root)),
      screen_(ScreenInteractive::Fullscreen()),
      commands_(DefaultKeymap()) {}

int Application::Run() {
  auto editor_view = Make<EditorView>(documents_);
  editor_ = editor_view;
  editor_view_ = editor_view;

  auto explorer = Make<FileTreeView>(
      workspace_root_,
      [this, editor_view](const std::filesystem::path& path) {
        if (documents_.OpenFile(path)) editor_view->TakeFocus();
      },
      &git_status_by_path_, &git_status_.ignored_paths);
  file_tree_view_ = explorer;

  auto search_view = Make<SearchView>(workspace_root_, [this, editor_view](const SearchHit& hit) {
    if (auto* doc = documents_.OpenFile(hit.file)) {
      size_t row = std::min(hit.line > 0 ? hit.line - 1 : 0, doc->buffer().LineCount() - 1);
      size_t col = std::min(hit.column > 0 ? hit.column - 1 : 0, doc->buffer().Line(row).size());
      doc->cursor().row = row;
      doc->cursor().col = col;
      editor_view->TakeFocus();
    }
  });

  diff_view_ = Make<DiffView>(&show_diff_);

  auto source_control = Make<SourceControlView>(
      workspace_root_,
      [this, editor_view](const std::filesystem::path& path, ScmOpenMode mode) {
        if (mode == ScmOpenMode::Diff) {
          OpenDiff(path);
        } else if (documents_.OpenFile(path)) {
          editor_view->TakeFocus();
        }
      },
      [this] { RefreshGitStatus(); });
  source_control_ = source_control;

  sidebar_ = Make<Sidebar>(explorer, search_view, source_control, [this](SidebarView view) {
    if (view == SidebarView::SourceControl) RefreshGitStatus();
  });

  int sidebar_width = std::max(20, Terminal::Size().dimx / 5);
  layout_ = Make<Layout>(sidebar_, editor_, &sidebar_width, ShortcutsHint(commands_.Bindings()));
  RefreshGitStatus();  // populate before first paint, not just on first Alt+G

  auto shortcut_entries = BuildShortcutEntries(commands_.Bindings());
  auto contextual_entries = ContextualShortcutEntries();
  shortcut_entries.insert(shortcut_entries.end(), contextual_entries.begin(),
                           contextual_entries.end());
  auto shortcuts_popup = Make<ShortcutsPopup>(std::move(shortcut_entries), &show_shortcuts_);

  confirm_dialog_ = Make<ConfirmDialog>(&show_confirm_);
  // Exit() unwinds screen_.Loop() cleanly (restoring the terminal the same
  // way reaching the end of Run() would) rather than the signal-based kill
  // Ctrl+C falls back on.
  save_flow_ = std::make_unique<SaveFlow>(
      documents_, *confirm_dialog_, [this] { RefreshGitStatus(); }, [this] { screen_.Exit(); });

  RegisterCommands();

  auto with_diff = Modal(layout_, diff_view_, &show_diff_);
  auto with_confirm = Modal(with_diff, confirm_dialog_, &show_confirm_);
  Component root = CatchEvent(Modal(with_confirm, shortcuts_popup, &show_shortcuts_), [this](Event event) {
    // While the popup, the diff view, a confirmation dialog, the editor's
    // find bar, or the Explorer's new-file/delete prompt is open, let it
    // handle input directly (each closes itself on Esc, the popup also on
    // Enter/F1) instead of letting global commands -- Esc/"toggle pane focus"
    // in particular -- fire underneath it.
    if (show_shortcuts_ || show_diff_ || show_confirm_) return false;
    if (editor_view_->FindActive() || file_tree_view_->CreatingFile() ||
        file_tree_view_->DeletingFile()) {
      return false;
    }
    auto command = commands_.CommandForChord(event);
    return command.has_value() && commands_.Dispatch(*command);
  });

  // FTXUI's default Ctrl-Z/Ctrl-C handlers otherwise win even when a
  // component "catches" the event -- verified empirically that force=false
  // is what lets our own Undo/Copy bindings receive them instead.
  screen_.ForceHandleCtrlZ(false);
  screen_.ForceHandleCtrlC(false);

  StartPollThread();
  screen_.Loop(root);
  StopPollThread();
  return 0;
}

void Application::RegisterCommands() {
  commands_.Register("workbench.action.toggleSidebarVisibility", [this] {
    layout_->SetSidebarVisible(!layout_->SidebarVisible());
    if (!layout_->SidebarVisible()) editor_->TakeFocus();
  });
  commands_.Register("workbench.action.togglePaneFocus", [this] {
    if (sidebar_->Focused()) editor_->TakeFocus();
    else sidebar_->TakeFocus();
  });
  commands_.Register("workbench.view.explorer", [this] {
    sidebar_->SetActiveView(SidebarView::Explorer);
    sidebar_->TakeFocus();
  });
  commands_.Register("workbench.view.search", [this] {
    sidebar_->SetActiveView(SidebarView::Search);
    sidebar_->TakeFocus();
  });
  commands_.Register("workbench.view.scm", [this] {
    RefreshGitStatus();
    sidebar_->SetActiveView(SidebarView::SourceControl);
    sidebar_->TakeFocus();
  });
  commands_.Register("workbench.action.nextSidebarView", [this] {
    sidebar_->CycleView(1);
    if (sidebar_->ActiveView() == SidebarView::SourceControl) RefreshGitStatus();
    sidebar_->TakeFocus();
  });
  commands_.Register("workbench.action.previousSidebarView", [this] {
    sidebar_->CycleView(-1);
    if (sidebar_->ActiveView() == SidebarView::SourceControl) RefreshGitStatus();
    sidebar_->TakeFocus();
  });
  commands_.Register("workbench.action.files.save", [this] { save_flow_->Save(); });
  commands_.Register("editor.action.find", [this] { editor_view_->ActivateFind(); });
  commands_.Register("editor.action.deleteLine", [this] {
    if (auto* doc = documents_.Active()) doc->DeleteLine();
  });
  commands_.Register("editor.action.clipboardCopyAction", [this] {
    if (auto* doc = documents_.Active()) Clipboard::Write(doc->SelectionOrLineText());
  });
  commands_.Register("editor.action.clipboardCutAction", [this] {
    if (auto* doc = documents_.Active()) {
      Clipboard::Write(doc->SelectionOrLineText());
      doc->CutSelectionOrLine();
    }
  });
  commands_.Register("workbench.action.closeActiveEditor", [this] { save_flow_->Close(); });
  commands_.Register("workbench.action.nextEditor", [this] { documents_.NextTab(); });
  commands_.Register("workbench.action.previousEditor", [this] { documents_.PrevTab(); });
  for (int i = 0; i < 9; ++i) {
    commands_.Register("workbench.action.openEditorAtIndex" + std::to_string(i + 1),
                        [this, i] { documents_.SetActiveIndex(static_cast<size_t>(i)); });
  }
  commands_.Register("undo", [this] {
    if (auto* doc = documents_.Active()) doc->Undo();
  });
  commands_.Register("redo", [this] {
    if (auto* doc = documents_.Active()) doc->Redo();
  });
  commands_.Register("workbench.action.toggleShortcutsHelp",
                      [this] { show_shortcuts_ = !show_shortcuts_; });
  commands_.Register("workbench.action.quit", [this] { save_flow_->Quit(); });
}

void Application::StartPollThread() {
  // The thread itself never calls into libgit2 or touches the filesystem --
  // it only sleeps and wakes the main loop via the thread-safe screen_.Post(),
  // which runs the actual RefreshGitStatus() (and the GetRepoStatus() call
  // inside it), FileTreeView::CheckExternalChanges() and
  // DocumentManager::ReloadUnmodifiedFromDisk() back on the main/loop thread,
  // the same thread every other git refresh, Explorer mutation and document
  // edit already runs on. That sidesteps any question of whether GitService's
  // synchronous, reopen-every-call design -- or FileTree's node-rebuilding
  // RefreshChildren() -- is safe to invoke concurrently with itself/the UI.
  poll_thread_ = std::thread([this] {
    std::unique_lock<std::mutex> lock(poll_mutex_);
    while (!poll_cv_.wait_for(lock, kPollInterval, [this] { return poll_stop_.load(); })) {
      // Post(Closure) alone runs the refreshes but does NOT mark FTXUI's
      // frame dirty -- App::Internal::HandleTask only clears frame_valid_ on
      // its Event branch, not its Closure branch, so Draw() would silently
      // no-op without this. PostEvent(Event::Custom) is FTXUI's own idiom for
      // "redraw, no event semantics attached" (see its use in app.cpp after a
      // selection change).
      screen_.Post([this] {
        RefreshGitStatus();
        file_tree_view_->CheckExternalChanges();
        documents_.ReloadUnmodifiedFromDisk();
        screen_.PostEvent(Event::Custom);
      });
    }
  });
}

void Application::StopPollThread() {
  {
    std::lock_guard<std::mutex> lock(poll_mutex_);
    poll_stop_ = true;
  }
  poll_cv_.notify_all();
  if (poll_thread_.joinable()) poll_thread_.join();
}

void Application::RefreshGitStatus() {
  git_status_ = GetRepoStatus(workspace_root_);
  git_status_by_path_.clear();
  for (const auto& f : git_status_.files) git_status_by_path_[f.path] = f;
  source_control_->SetStatus(git_status_);
  layout_->SetGitStatus(git_status_);
}

void Application::OpenDiff(const std::filesystem::path& path) {
  std::error_code ec;
  auto rel = std::filesystem::relative(path, workspace_root_, ec);
  std::string title = ec ? path.string() : rel.string();
  diff_view_->SetDiff(title, GetFileDiff(workspace_root_, path));
  show_diff_ = true;
}

}  // namespace puka
