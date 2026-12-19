#pragma once
#include <functional>
#include <string>
#include <vector>

#include <ftxui/component/component_base.hpp>

namespace puka {

// A small centered question answered with a single key. Meant to be shown via
// ftxui::Modal(main, this, show), same convention as DiffView: while `*show`
// is true it receives all input, and Escape always backs out without running
// any action. Keys are letters on purpose -- Enter does nothing, so a stray
// one can't confirm something destructive.
class ConfirmDialog : public ftxui::ComponentBase {
 public:
  struct Option {
    char key;  // lowercase; matched case-insensitively
    std::string label;
    std::function<void()> action;
  };

  explicit ConfirmDialog(bool* show);

  // Opens the dialog. With no options it's a plain notice to dismiss.
  void Ask(std::string title, std::string message, std::vector<Option> options);

  ftxui::Element OnRender() override;
  bool OnEvent(ftxui::Event event) override;
  // See ShortcutsPopup's identical override for why this is required for a
  // Modal-hosted component to ever receive OnEvent at all.
  bool Focusable() const override { return true; }

 private:
  bool* show_;
  std::string title_;
  std::string message_;
  std::vector<Option> options_;
};

}  // namespace puka
