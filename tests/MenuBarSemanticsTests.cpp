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

TEST(driver_opens_a_menu_section_and_presses_an_item) {
  Session s;
  Target menu = s.driver.find(Role::Menu, "Menu bar");
  CHECK(menu.valid());
  Target view = s.driver.findPart(menu, Role::Menu, "View");
  CHECK(s.driver.act(view, Action::Expand) == ActionResult::Applied);
  CHECK(*s.driver.read(view).state.expanded);
  CHECK(s.driver.act(s.driver.findPart(view, Role::MenuItem, "Live View"), Action::Press) == ActionResult::Applied);
  s.ui->step();
  CHECK(!*s.driver.read(view).state.expanded);
  CHECK(s.ui->getView() == UI::View::LIVE);
}
