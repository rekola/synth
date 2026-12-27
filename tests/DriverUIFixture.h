#pragma once

#include "TestFramework.h"
#include "UITestCommon.h"

#include "../src/Controller.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ui/InteractiveUI.h"
#include "../src/ui/StyleProvider.h"

#include <cellui/Utf8.h>
#include <cellui/testing/Driver.h>

#include <cctype>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace terminal_ui_test {

// The app knows which of its widgets takes the keys; a test asks it by name.
class TestableUI : public InteractiveUI {
 public:
  using InteractiveUI::focusName;
  using InteractiveUI::InteractiveUI;
};

// The interactive UI on cellui's test driver, over a song (a fresh one by default). Every input is followed
// by one turn of the UI's loop. Time moves only when a test advances it.
struct DriverUI {
  ChannelConfiguration config{44100, 1};
  std::shared_ptr<Controller> controller = std::make_shared<Controller>(config);
  cellui::testing::Driver driver;
  std::unique_ptr<TestableUI> ui;

  static cellui::ApplicationOptions options() {
    cellui::ApplicationOptions o;
    o.styles = std::make_unique<::StyleProvider>();
    return o;
  }

  explicit DriverUI(const std::string & song = "", UI::View view = UI::View::LIVE, cellui::DisplayInfo display = {},
                    std::optional<cellui::KeymapProfile> keymap = {})
      : driver(cellui::testing::Options{40, 120, std::move(display)}, options()) {
    if (song.empty())
      controller->switchToBuffer(controller->freshBufferName());
    else
      CHECK(controller->openSong(song));
    ui = std::make_unique<TestableUI>(driver.app());
    ui->setTheme("dark");
    ui->setReducedMotion(true); // states change at once, so a test sees exact frames
    ui->setInitialView(view);
    if (keymap) ui->setKeymapProfile(*keymap);
    ui->initialize(controller);
    step();
  }

  void step() { ui->step(); }
  // What to do while the dialog the next command() opens is up; the dialog ends afterwards if it still is.
  void inModal(std::function<void()> body) {
    driver.nextTurn([this, body = std::move(body)] {
      CHECK(driver.modal().valid());
      body();
      driver.app().backend().eventLoop().quit();
    });
  }
  // The same for a dialog that the next single key or character opens: the script waits out the turn that delivers it.
  void inModalOnKey(std::function<void()> body) {
    driver.nextTurn([] {});
    inModal(std::move(body));
  }
  void press(int key, unsigned mods = 0) {
    driver.key(key, mods);
    step();
  }
  // C-<c>, M-<c>; letters with Ctrl are sent upper case, as a terminal does.
  void ctrl(char c) { press(std::toupper(c), cellui::kModCtrl); }
  void meta(char c) { press(c, cellui::kModAlt); }
  void type(const std::string & text) {
    driver.type(text);
    step();
  }
  // A command by name, as the keymap and M-x run it.
  void execute(const std::string & command) {
    CHECK(driver.command(command));
    step();
  }
  // C-x o: other-window.
  void otherWindow() {
    ctrl('x');
    press('o');
  }
  void resize(int rows, int cols) {
    driver.resize(rows, cols);
    step();
  }
  std::string focus() const { return ui->focusName(); }

  std::string text() const { return driver.frameText(); }
  std::vector<std::string> lines() const {
    std::vector<std::string> out;
    std::istringstream in(text());
    for (std::string line; std::getline(in, line);) out.push_back(line);
    return out;
  }
  // Screen row y as text ("" past the end).
  std::string line(size_t y) const {
    auto all = lines();
    return y < all.size() ? all[y] : std::string();
  }
  // What screen row y shows from column `from` up to `to`.
  std::string columns(size_t y, int from, int to) const {
    std::string out;
    int x = 0;
    for (const auto & cluster : cellui::utf8::clusters(line(y))) {
      if (x >= from && x < to) out += cluster;
      x += cellui::utf8::displayWidth(cluster);
    }
    return out;
  }
};

} // namespace terminal_ui_test
