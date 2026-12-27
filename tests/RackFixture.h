#pragma once

#include "DriverUIFixture.h"
#include "InteractiveUIFixture.h"

#include "../src/effects/Equalizer.h"

#include <string>

namespace terminal_ui_test {

inline cellui::Widget * findControl(const cellui::Widget & root, const std::string & name, cellui::Role role) {
  for (auto child : root.children()) {
    if (child->shown() && child->semantics().role == role && child->semantics().name == name) return child;
    if (auto found = findControl(*child, name, role)) return found;
  }
  return nullptr;
}

// The rack, by the names of what is in it.
struct RackFixture : UIFixture {
  explicit RackFixture(const std::string & song = "", cellui::DisplayInfo display = {}) : UIFixture(song, UI::View::RACK, std::move(display)) {}
  Song & song() const { return controller->getSong(); }
  cellui::Widget * control(const std::string & name, cellui::Role role = cellui::Role::SpinButton) const { return findControl(*ui, name, role); }
  bool set(const std::string & name, double value, cellui::Role role = cellui::Role::SpinButton) {
    auto found = control(name, role);
    if (!found) return false;
    const auto result = found->perform({cellui::Action::SetValue, value});
    ui->step();
    return result == cellui::ActionResult::Applied;
  }
  // The heading of a column.
  void goTo(const std::string & column) {
    auto head = control(column, cellui::Role::Button);
    CHECK(head != nullptr);
    if (head) app->input().setFocus(head);
    ui->step();
  }
  std::string value(const EffectPlace & place, const std::string & name) const {
    auto values = effectedit::values(song(), place);
    auto it = values.find(name);
    return it == values.end() ? "" : it->second;
  }
};

// The equalizer of the fixture's song, round its one track.
struct EqualizerFixture : RackFixture {
  explicit EqualizerFixture(cellui::DisplayInfo display = {}) : RackFixture(fixture("equalizer_flat.xml"), std::move(display)) { execute("edit-equalizer"); }
  Equalizer::Band band(int i) const { return dynamic_cast<const Equalizer &>(song().getMasterTrack().getChild(0)).getBand(i); }
  cellui::Widget * curve() const { return control("Response", cellui::Role::Group); }
};

// The same on the driver, its controls found by role and name.
struct DriverRack : DriverUI {
  explicit DriverRack(const std::string & song = "") : DriverUI(song, UI::View::RACK) {}
  Song & song() const { return controller->getSong(); }
  // Two units may each have a knob of one name: the first in rack order, which is bus A's.
  cellui::testing::Target control(const std::string & name, cellui::Role role = cellui::Role::SpinButton) {
    for (auto & target : driver.findAll(role))
      if (target.name == name && driver.read(target).state.visible) return target;
    return {};
  }
  bool set(const std::string & name, double value, cellui::Role role = cellui::Role::SpinButton) {
    const auto result = driver.act(control(name, role), cellui::Action::SetValue, value);
    step();
    return result == cellui::ActionResult::Applied;
  }
  double shownValue(const std::string & name) { return std::get<cellui::RangeValue>(driver.read(control(name)).value).value; }
  bool focusOn(const cellui::testing::Target & target) {
    const auto result = driver.act(target, cellui::Action::Focus);
    step();
    return result == cellui::ActionResult::Applied;
  }
  // A unit's title answers Press, Expand and Collapse but not Focus, so its focus is set on the widget.
  void focusTitle(const std::string & name) {
    auto * title = findControl(*ui, name, cellui::Role::Button);
    CHECK(title != nullptr);
    if (title) driver.app().input().setFocus(title);
    step();
  }
  std::string value(const EffectPlace & place, const std::string & name) const {
    auto values = effectedit::values(song(), place);
    auto it = values.find(name);
    return it == values.end() ? "" : it->second;
  }
};

struct DriverEqualizer : DriverRack {
  DriverEqualizer() : DriverRack(fixture("equalizer_flat.xml")) { execute("edit-equalizer"); }
  Equalizer::Band band(int i) const { return dynamic_cast<const Equalizer &>(song().getMasterTrack().getChild(0)).getBand(i); }
};

} // namespace terminal_ui_test
