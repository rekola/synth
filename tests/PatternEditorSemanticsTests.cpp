#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ui/InteractiveUI.h"
#include "../src/ui/StyleProvider.h"

#include <cellui/testing/Driver.h>

#ifndef TESTS_FIXTURES_DIR
#define TESTS_FIXTURES_DIR "."
#endif

using namespace cellui;
using namespace cellui::testing;

namespace {
// The real interactive UI on the driver's application, over the repository's demo song, in Arrangement view.
struct Session {
  ChannelConfiguration config{44100, 1};
  std::shared_ptr<Controller> controller = std::make_shared<Controller>(config);
  Driver driver;
  std::unique_ptr<InteractiveUI> ui;
  static ApplicationOptions options() {
    ApplicationOptions o;
    o.styles = std::make_unique<::StyleProvider>();
    return o;
  }
  Session() : driver(Options{40, 120, {}}, options()) {
    CHECK(controller->openSong(std::string(TESTS_FIXTURES_DIR) + "/../../songs/demo3.xml"));
    ui = std::make_unique<InteractiveUI>(driver.app());
    ui->setTheme("dark");
    ui->setReducedMotion(true);
    ui->setInitialView(UI::View::ARRANGEMENT);
    ui->initialize(controller);
    ui->step();
  }
};
}  // namespace

TEST(driver_finds_the_pattern_editor_and_selects_a_track_by_its_header) {
  Session s;
  Target editor = s.driver.find(Role::Table, "Pattern editor");
  CHECK(editor.valid());
  auto parts = s.driver.parts(editor);
  std::vector<Target> headers;
  for (const auto & part : parts)
    if (part.role == Role::ColumnHeader) headers.push_back(s.driver.findPart(editor, Role::ColumnHeader, part.name));
  CHECK(parts.size() >= 3);
  // The cursor starts on the first track; selecting another moves it and only it.
  size_t last = 0;
  for (size_t i = 0; i < parts.size(); i++)
    if (parts[i].role == Role::ColumnHeader) last = i;
  CHECK(parts[0].state.selected);
  CHECK(s.driver.act(s.driver.findPart(editor, Role::ColumnHeader, parts[last].name), Action::Select) == ActionResult::Applied);
  s.ui->step();
  parts = s.driver.parts(editor);
  CHECK(parts[last].state.selected);
  CHECK(!parts[0].state.selected);
}

TEST(driver_moves_the_pattern_editor_cursor_row) {
  Session s;
  Target editor = s.driver.find(Role::Table, "Pattern editor");
  Target row = s.driver.findPart(editor, Role::SpinButton, "Row");
  CHECK(row.valid());
  auto range = std::get<RangeValue>(s.driver.read(row).value);
  CHECK(range.value == 0);
  CHECK(s.driver.act(row, Action::SetValue, int64_t{4}) == ActionResult::Applied);
  CHECK(std::get<RangeValue>(s.driver.read(row).value).value == 4);
  CHECK(s.driver.act(row, Action::SetValue, int64_t{-1}) == ActionResult::InvalidArgument);
}
