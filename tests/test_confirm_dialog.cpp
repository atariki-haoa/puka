#include <ftxui/component/event.hpp>

#include "test_util.hpp"
#include "ui/ConfirmDialog.hpp"

using namespace puka;
using namespace puka::test;
using ftxui::Event;

namespace {

void TestOnlyTheMatchingKeyRunsItsAction() {
  bool show = false;
  int saved = 0, discarded = 0;
  ConfirmDialog dialog(&show);
  auto ask = [&] {
    dialog.Ask("Title", "Message",
               {{'s', "Save", [&] { ++saved; }}, {'d', "Discard", [&] { ++discarded; }}});
  };

  ask();
  Check(show, "Ask opens the dialog");
  for (auto event : {Event::Return, Event::Character("x"), Event::Character("ñ"), Event::CtrlQ}) {
    Check(dialog.OnEvent(event), "unrelated keys are swallowed, not passed to the editor below");
  }
  Check(show && saved == 0 && discarded == 0, "unrelated keys (Enter included) answer nothing");

  dialog.OnEvent(Event::Character("S"));
  Check(!show && saved == 1 && discarded == 0, "a key matches regardless of case and closes");

  ask();
  dialog.OnEvent(Event::Escape);
  Check(!show && saved == 1 && discarded == 0, "Esc closes without running anything");
}

void TestAnActionCanAskAFollowUpQuestion() {
  bool show = false;
  bool answered = false;
  ConfirmDialog dialog(&show);
  dialog.Ask("First", "", {{'a', "Next", [&] {
                              dialog.Ask("Second", "", {{'b', "Done", [&] { answered = true; }}});
                            }}});
  dialog.OnEvent(Event::Character("a"));
  Check(show, "the follow-up question stays open");
  dialog.OnEvent(Event::Character("b"));
  Check(!show && answered, "the follow-up question can be answered");
}

}  // namespace

int main() {
  TestOnlyTheMatchingKeyRunsItsAction();
  TestAnActionCanAskAFollowUpQuestion();

  if (g_failures == 0) {
    std::cout << "test_confirm_dialog: all tests passed\n";
    return 0;
  }
  std::cerr << "test_confirm_dialog: " << g_failures << " failure(s)\n";
  return 1;
}
