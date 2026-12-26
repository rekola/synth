#pragma once

#include "TestFramework.h"

#include "../src/effects/EffectEdits.h"
#include "../src/Controller.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ui/InteractiveUI.h"

#include <cellui/TestBackend.h>

#include <cctype>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>

#ifndef TESTS_FIXTURES_DIR
#define TESTS_FIXTURES_DIR "."
#endif
#ifndef TESTS_SCRATCH_DIR
#define TESTS_SCRATCH_DIR "."
#endif

// Reaches what InteractiveUI keeps to itself: the real loop, and the wiring of a Launchpad.
struct UILoopAccess {
  static void start(InteractiveUI & ui, AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad) { ui.startUI(audio, midi, launchpad); }
  static void wire(InteractiveUI & ui, LaunchpadManager & launchpad) { ui.wireLaunchpad(launchpad); }
};

namespace terminal_ui_test {

using cellui::kModAlt;
using cellui::kModCtrl;

// Observe the application's context-change notification without imposing a
// graphical rendering-cost policy on the test terminal.
class UIHistoryBackend : public cellui::test::TestBackend {
 public:
  using TestBackend::TestBackend;
  void invalidateRenderingCostHistory() override { ++cost_history_invalidations; }
  size_t cost_history_invalidations = 0;
};

// A terminal UI over a song (a fresh one by default) on a test terminal: no
// tty, no audio device. Every key is followed by one turn of the UI's loop.
struct UIFixture {
  ChannelConfiguration config{44100, 1};
  std::shared_ptr<Controller> controller = std::make_shared<Controller>(config);
  std::unique_ptr<cellui::Application> app;
  UIHistoryBackend & terminal;
  std::unique_ptr<InteractiveUI> ui;
  std::function<void()> modal_body;
  cellui::Connection modal_turns;
  std::shared_ptr<cellui::ManualClock> manual_clock;

  // One turn of the loop `time` later by the UI's own clock, without waiting: frames ease by the clock they are given.
  void pass(std::chrono::milliseconds time) {
    if (!manual_clock) {
      manual_clock = std::make_shared<cellui::ManualClock>();
      manual_clock->set(app->now());  // continues the time the frames have been drawn at
      app->setClock(manual_clock);
    }
    manual_clock->advance(time);
    ui->step();
  }

  static std::unique_ptr<cellui::Application> makeApp(cellui::DisplayInfo display) {
    cellui::ApplicationOptions options;
    options.styles = std::make_unique<StyleProvider>();
    return cellui::Application::adopt(std::make_unique<UIHistoryBackend>(40, 120, std::move(display)), std::move(options));
  }

  explicit UIFixture(const std::string & song = "", UI::View view = UI::View::LIVE, cellui::DisplayInfo display = {},
                     std::optional<cellui::KeymapProfile> keymap = {})
      : app(makeApp(std::move(display))), terminal(static_cast<UIHistoryBackend &>(app->backend())) {
    if (song.empty()) controller->switchToBuffer(controller->freshBufferName());
    else CHECK(controller->openSong(song));
    ui = std::make_unique<InteractiveUI>(*app);
    ui->setTheme("dark");
    ui->setReducedMotion(true); // states change at once, so a test sees exact frames
    ui->setInitialView(view);
    if (keymap) ui->setKeymapProfile(*keymap);
    ui->initialize(controller);
    ui->step();  // the loop's first frame is a full one
    // A modal dialog runs a loop of its own inside the command that opens it;
    // its turns run modal_body once, and then end it if it is still up.
    terminal.eventLoop().setBefore([] { return 0; });
    modal_turns = terminal.eventLoop().onFrame([this] {
      if (modal_body) {
        auto body = std::move(modal_body);
        modal_body = nullptr;
        body();
      }
      terminal.eventLoop().quit();
    });
  }
  // What to do while the next modal dialog is up (inside whatever opens it,
  // execute() included): draw a frame with ui->step() before looking at it.
  void inModal(std::function<void()> body) { modal_body = std::move(body); }
  void press(int key, unsigned mods = 0) {
    terminal.pushKey(key, mods);
    ui->step();
  }
  // C-<c>, M-<c>; letters with Ctrl are sent upper case, as a terminal does.
  void ctrl(char c) { press(std::toupper(c), kModCtrl); }
  void meta(char c) { press(c, kModAlt); }
  void type(const std::string & text) {
    terminal.pushText(text);
    ui->step();
  }
  // M-x <command> RET
  void execute(const std::string & command) {
    meta('x');
    type(command);
    press(cellui::Key::Enter);
  }
  // C-x o: other-window.
  void otherWindow() {
    ctrl('x');
    press('o');
  }
  std::vector<std::string> lines() const {
    std::vector<std::string> out;
    std::istringstream in(terminal.text());
    for (std::string line; std::getline(in, line);) out.push_back(line);
    return out;
  }
  std::string text() const { return terminal.text(); }
  // Screen row y as text ("" past the end).
  std::string line(size_t y) const {
    auto all = lines();
    return y < all.size() ? all[y] : std::string();
  }
  // The wheel at (y, x), one notch.
  void wheel(int y, int x, bool down = true, bool shift = false) {
    terminal.pushMouse(y, x, down ? cellui::Key::Button5 : cellui::Key::Button4, shift ? cellui::kModShift : 0);
    ui->step();
  }
  // The sideways wheel at (y, x), one notch.
  void wheelSideways(int y, int x, bool right = true) {
    terminal.pushMouse(y, x, right ? cellui::Key::Button7 : cellui::Key::Button6, 0);
    ui->step();
  }
  // The background of the cell at (y, x) as "rrggbb", "" when it has none.
  std::string bg(int y, int x) const {
    const auto & cell = terminal.frame().at(y, x);
    if (!cell.bg) return "";
    char buf[8];
    snprintf(buf, sizeof buf, "%02x%02x%02x", cell.bg->getRed() & 255, cell.bg->getGreen() & 255, cell.bg->getBlue() & 255);
    return buf;
  }
};

inline std::string fixture(const char * name) { return std::string(TESTS_FIXTURES_DIR) + "/" + name; }
// A song from the repository's songs/ directory.
inline std::string repoSong(const char * name) { return std::string(TESTS_FIXTURES_DIR) + "/../../songs/" + name; }

// The pattern editor's visible row numbers, from the heading down.
inline std::vector<int> patternRows(const UIFixture & f) {
  std::vector<int> numbers;
  auto lines = f.lines();
  size_t heading = 0;
  while (heading < lines.size() && lines[heading].find("\xE2\x96\x8C\xE2\x97\x82 T0") == std::string::npos) heading++;
  for (size_t i = heading + 2; i < lines.size(); i++) {
    const std::string & line = lines[i];
    if (line.size() < 5 || line[0] != ' ' || !isxdigit(static_cast<unsigned char>(line[1])) ||
        !isxdigit(static_cast<unsigned char>(line[2])) || line.compare(3, 4, " \xE2\x94\x82") != 0) break;
    numbers.push_back(std::stoi(line.substr(1, 2), nullptr, 16));
  }
  return numbers;
}

}  // namespace terminal_ui_test
