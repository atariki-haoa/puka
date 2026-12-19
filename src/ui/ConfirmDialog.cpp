#include "ui/ConfirmDialog.hpp"

#include <cctype>
#include <utility>

#include <ftxui/component/event.hpp>
#include <ftxui/dom/elements.hpp>

namespace puka {
using namespace ftxui;

ConfirmDialog::ConfirmDialog(bool* show) : show_(show) {}

void ConfirmDialog::Ask(std::string title, std::string message, std::vector<Option> options) {
  title_ = std::move(title);
  message_ = std::move(message);
  options_ = std::move(options);
  *show_ = true;
}

Element ConfirmDialog::OnRender() {
  Elements keys;
  auto add_key = [&keys](const std::string& key, const std::string& label) {
    if (!keys.empty()) keys.push_back(text("   "));
    keys.push_back(text(key) | bold | color(Color::Cyan));
    keys.push_back(text(" " + label));
  };
  for (const auto& option : options_) add_key(std::string(1, option.key), option.label);
  add_key("Esc", options_.empty() ? "Close" : "Cancel");

  return vbox({
             hcenter(text(" " + title_ + " ") | bold),
             separator(),
             hcenter(text(" " + message_ + " ")),
             text(""),
             hcenter(hbox({text(" "), hbox(std::move(keys)), text(" ")})),
         }) |
         border;
}

bool ConfirmDialog::OnEvent(Event event) {
  if (event == Event::Escape) {
    *show_ = false;
    return true;
  }
  if (!event.is_character() || event.character().size() != 1) return true;

  char key = static_cast<char>(std::tolower(static_cast<unsigned char>(event.character()[0])));
  for (auto& option : options_) {
    if (option.key != key) continue;
    // Moved out first: the action may call Ask() again, replacing options_.
    auto action = std::move(option.action);
    *show_ = false;
    action();
    return true;
  }
  return true;  // swallow everything else while the question is open
}

}  // namespace puka
