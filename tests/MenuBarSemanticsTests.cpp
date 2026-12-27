#include "DriverUIFixture.h"

using namespace cellui;
using cellui::testing::Target;
using terminal_ui_test::DriverUI;

TEST(driver_opens_a_menu_section_and_presses_an_item) {
  DriverUI f("", UI::View::ARRANGEMENT);
  Target menu = f.driver.find(Role::Menu, "Menu bar");
  CHECK(menu.valid());
  Target view = f.driver.findPart(menu, Role::Menu, "View");
  CHECK(f.driver.act(view, Action::Expand) == ActionResult::Applied);
  CHECK(*f.driver.read(view).state.expanded);
  CHECK(f.driver.act(f.driver.findPart(view, Role::MenuItem, "Live View"), Action::Press) == ActionResult::Applied);
  f.step();
  CHECK(!*f.driver.read(view).state.expanded);
  CHECK(f.ui->getView() == UI::View::LIVE);
}
