#include <set>
#include <chrono>
#include <atomic>
#include <thread>
#include "../src/effects/EffectRegistry.h"
#include "../src/model/DefaultSong.h"
#include "../src/model/SendFader.h"
#include "TestFramework.h"
#include <cellui/SurfacePlane.h>
#include <cellui/ImageSlot.h>
#include <cellui/Utf8.h>

#include "DriverUIFixture.h"
#include "InteractiveUIFixture.h"
#include "../src/model/ArrangementOps.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/LeafTrack.h"
#include "../src/ui/CommandDescriptions.h"
#include "../src/ui/SpectrumSlotSink.h"
#include "../src/ui/WaveformSlotSink.h"
#include "../src/ui/HeatmapSlotSink.h"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <thread>

using namespace terminal_ui_test;
namespace Key = cellui::Key;

namespace {

// The transport row from the info line ("1.1.1"), after the modified flags, the buffer name and the transport glyph.
std::string transportRow(const UIFixture & f) {
  std::string info;
  for (const auto & line : f.lines()) {
    if (line.find("voices:") != std::string::npos) info = line;
  }
  std::istringstream in(info);
  std::string flags, name, glyph, position;
  in >> flags >> name >> glyph >> position;
  return position;
}

std::string firstTrackTitle(const UIFixture & f) {
  std::smatch m;
  for (const auto & line : f.lines()) {
    if (std::regex_search(line, m, std::regex("\xE2\x96\x8C\xE2\x97\x82 (T[0-9]+)"))) return m[1];
  }
  return "";
}

std::vector<int> rowsOf(const UIFixture & f) {
  std::vector<int> rows;
  std::regex row(R"(^ ([0-9a-f]{2}) \xE2\x94\x82)");
  std::smatch m;
  for (const auto & line : f.lines()) {
    if (std::regex_search(line, m, row)) rows.push_back(std::stoi(m[1], nullptr, 16));
  }
  return rows;
}

}  // namespace

// The wheel scrolls the widget under the mouse without moving focus, scrolls
// its view and never its cursor (or the transport); Shift scrolls tracks
// sideways; the next cursor move brings the view back.
namespace {
// The planes named `name`, wherever they are in the tree, with their screen
// position (a plane's own is relative to its parent's).
std::vector<cellui::PlaneInfo> planesNamed(const cellui::PlaneInfo & root, const std::string & name) {
  std::vector<cellui::PlaneInfo> found;
  std::function<void(const cellui::PlaneInfo &, int, int)> walk = [&](const cellui::PlaneInfo & node, int y, int x) {
    for (auto & child : node.children) {
      if (child.name == name) {
        found.push_back(child);
        found.back().y = y + child.y;
        found.back().x = x + child.x;
      }
      walk(child, y + child.y, x + child.x);
    }
  };
  walk(root, 0, 0);
  return found;
}
} // namespace

TEST(terminal_ui_wheel_scrolls_the_view_not_the_cursor_or_focus) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();  // the pattern editor
  for (int i = 0; i < 2; i++) f.wheel(20, 50);
  CHECK(!rowsOf(f).empty() && rowsOf(f)[0] == 6); // three rows a notch
  CHECK(transportRow(f) == "1.1.1");

  f.wheel(20, 50, true, true);
  CHECK(firstTrackTitle(f) != "T0");

  f.wheel(20, 50, true, true);
  auto shifted = firstTrackTitle(f);
  f.wheelSideways(20, 50, false);
  CHECK(firstTrackTitle(f) != shifted); // the sideways wheel scrolls tracks like Shift

  f.wheel(3, 20);  // over the arrangement grid
  f.press(Key::Down);  // still reaches the pattern editor
  CHECK(transportRow(f) == "1.1.2");
  auto rows = rowsOf(f);
  rows.resize(std::min<size_t>(4, rows.size()));
  CHECK(std::find(rows.begin(), rows.end(), 1) != rows.end());
}

TEST(terminal_ui_slow_notches_that_waited_are_no_quick_spin) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();  // the pattern editor
  // Turned 300 ms apart while the interface was busy.
  for (int i = 4; i > 0; i--) {
    cellui::Input notch(Key::Button5, 20, 50, false, false, false, false, cellui::Input::Kind::PRESS);
    notch.withTimestamp(std::chrono::steady_clock::now() - i * std::chrono::milliseconds(300));
    f.terminal.push(cellui::BackendEvent::makeInput(notch));
  }
  f.ui->step();
  CHECK(!rowsOf(f).empty() && rowsOf(f)[0] == 12);  // three rows each
}

TEST(terminal_ui_wheel_in_live_view_scrolls_the_outline_and_leaves_the_scene) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  std::string tree_before = f.line(3);
  for (int i = 0; i < 3; i++) f.wheel(6, 5);  // over the outline tree
  CHECK(f.line(3) != tree_before);

  f.otherWindow();  // the pattern editor
  for (int i = 0; i < 4; i++) f.wheel(30, 50);
  // A note typed into the pattern editor (armed) creates a clip in its scene.
  f.execute("toggle-edit-arm");
  f.type("z");
  CHECK(f.line(2).find("Clip") != std::string::npos);
}

namespace {

template <class F>
std::string patternLine(const F & f, const std::string & label) {
  for (const auto & line : f.lines()) {
    std::string prefix = " " + label + " ";
    if (line.compare(0, prefix.size(), prefix) == 0) return line;
  }
  return "";
}

}  // namespace

// The centralized keybinding dispatch: mark, kill, yank and quit in the
// pattern editor, toggle-playing, select-named-buffer, and Left/Right at a
// widget's edge staying in the widget.
TEST(terminal_ui_emacs_keybindings_reach_their_commands) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();  // a fresh session starts on the overview, not the pattern editor

  f.press(' ', cellui::kModCtrl);
  CHECK(f.text().find("Mark set") != std::string::npos);
  f.press(Key::Down);
  f.press(Key::Down);
  f.ctrl('w');
  CHECK(f.text().find("Region killed") != std::string::npos);
  f.ctrl('y');
  CHECK(f.text().find("Yanked") != std::string::npos);
  f.press(' ', cellui::kModCtrl);
  f.ctrl('g');
  CHECK(f.text().find("Mark deactivated") != std::string::npos);

  // Space starts the transport and says nothing itself: the engine's snapshot reports it (no engine runs here).
  f.press(' ');
  CHECK(f.controller->getPlaybackInfo().isPlaying());
  f.press(' ');
  CHECK(!f.controller->getPlaybackInfo().isPlaying());

  // Typing a name that isn't an open buffer creates a fresh blank one.
  f.ctrl('x');
  f.press('b');
  f.type("keybindings_test");
  f.press(Key::Enter);
  CHECK(f.text().find("keybindings_test") != std::string::npos);

  // Left at the first column stays in the pattern editor.
  std::string before = patternLine(f, "00");
  for (int i = 0; i < 3; i++) f.press(Key::Left);
  f.type("z");
  CHECK(patternLine(f, "00") == before); // disarmed, a note only plays
  f.execute("toggle-edit-arm");
  f.type("z");
  CHECK(patternLine(f, "00") != before);

  // Right past the arrangement grid's last track stays in the grid.
  f.otherWindow();
  f.press(Key::Down);
  std::string row01 = patternLine(f, "01");
  for (int i = 0; i < 10; i++) f.press(Key::Right);
  f.type("x"); // would enter a note if focus had moved to the pattern editor
  CHECK(patternLine(f, "01") == row01);
}

// Ctrl+Right through every track, the ones with only an effect column included, and on to the locator, which Enter edits.
TEST(terminal_ui_cursor_crosses_tracks_without_note_columns_to_the_locator) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();
  for (int i = 0; i < 20; i++) f.press(Key::Right, cellui::kModCtrl);
  f.press(Key::Enter);
  f.type("hello note");
  f.press(Key::Enter);
  CHECK(f.text().find("hello note") != std::string::npos);
}

// C-x C-c asks before discarding a dirty buffer, and then quits.
TEST(terminal_ui_quit_asks_about_a_dirty_buffer_then_ends_the_ui) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();
  f.ctrl('w');  // kills the note under the cursor: the buffer is dirty
  CHECK(!f.ui->shouldClose());
  f.ctrl('x');
  f.ctrl('c');
  if (f.text().find("discard and quit") != std::string::npos) {
    f.type("y");
    f.press(Key::Enter);
  }
  CHECK(f.ui->shouldClose());
}

namespace {

constexpr int kOutlineCols = 30;  // the outline panel, including its divider column

// Screen rows 2-13 whose cell at column x has a background other than the
// plain one (that of the last row, empty in these songs): the cursor, or a
// marked row.
std::vector<int> markedRows(const UIFixture & f, int x) {
  std::vector<int> rows;
  // The slots' own colour is the commonest one in the column.
  std::map<std::string, int> counts;
  for (int y = 2; y < 10; y++) counts[f.bg(y, x)]++;
  std::string plain;
  int most = 0;
  for (auto & [color, count] : counts) {
    if (count > most) most = count, plain = color;
  }
  for (int y = 2; y < 10; y++) { // the clip slots' rows
    if (f.bg(y, x) != plain) rows.push_back(y);
  }
  return rows;
}

// Rows whose first clip-grid cell shows the clip grid's cursor on an empty
// slot.
// A slot holding a clip has a colour of its own, which is not the cursor.
std::vector<int> gridCursorRows(const UIFixture & f) {
  std::vector<int> rows;
  for (int y : markedRows(f, kOutlineCols + 1)) {
    if (f.line(static_cast<size_t>(y)).find("Clip") == std::string::npos) rows.push_back(y);
  }
  return rows;
}

template <class F>
std::string lastLine(const F & f) {
  auto all = f.lines();
  return all.empty() ? "" : all.back();
}

}  // namespace

// Live View's layout: no scope row, the clip grid's cursor its own (never
// moving the pattern editor's track, nor following it, and never on the
// header row), each track's column marking the clip that track is at, and
// the outline panel's button bar and details dialog.
// With motion on, the cursor of a widget that loses focus fades out instead
// of vanishing at once.
TEST(terminal_ui_focus_change_fades_the_cursor) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  f.ui->setReducedMotion(false);
  f.ui->step();
  CHECK(!gridCursorRows(f).empty());
  f.otherWindow();                   // the pattern editor
  CHECK(!gridCursorRows(f).empty()); // still on its way out
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  f.ui->step();
  f.ui->step();
  CHECK(gridCursorRows(f).empty());
}

// A library rhythm's target-track picker: t opens it, Enter or a click on an
// item commits, Ctrl-G or a click outside leaves the choice alone.
TEST(terminal_ui_outline_rhythm_target_picker) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  f.otherWindow();
  f.otherWindow();
  for (int i = 0; i < 4 && f.focus() != "outline-view"; i++) f.otherWindow();
  CHECK(f.focus() == "outline-view");
  for (int i = 0; i < 400 && f.text().find("Target:") == std::string::npos; i++) f.press(Key::Down);
  CHECK(f.text().find("Target:") != std::string::npos);
  auto target_line = [&] {
    auto text = f.text();
    auto at = text.find("Target:");
    return text.substr(at, text.find('\n', at) - at);
  };
  auto before = target_line();
  f.inModalOnKey([&] {
    f.step();
    CHECK(f.text().find("New track") != std::string::npos);
    f.ctrl('g');
  });
  f.type("t");
  CHECK(target_line() == before);
  f.inModalOnKey([&] {
    f.step();
    f.press(Key::Down);
    f.press(Key::Enter);
  });
  f.type("t");
  CHECK(target_line() != before);
}

// A note key with Shift, as the window reports it (the shifted character and the key without Shift), sounds the
// library instrument like the plain key does.
TEST(terminal_ui_library_instrument_previews_a_shifted_number_key) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  f.controller->getSong().setScale(Scale::OTONAL); // the number row has notes
  for (int i = 0; i < 4 && f.focus() != "outline-view"; i++) f.otherWindow();
  CHECK(f.focus() == "outline-view");
  auto previews = [&] {
    int count = 0;
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (event && (event->getType() == PlaybackControlEvent::PREVIEW_NOTE || event->getType() == PlaybackControlEvent::PREVIEW_COLUMN_NOTE)) count++;
    }
    return count;
  };
  // Down to a Library > Instruments row: the first one a plain note key previews.
  bool on_library_row = false;
  for (int i = 0; i < 800 && !on_library_row; i++) {
    f.press(Key::Down);
    f.press(Key::Right); // opens a heading
    previews();
    f.press('q');
    on_library_row = previews() > 0;
  }
  CHECK(on_library_row);
  const cellui::Input shifted[] = {cellui::keyInput('@', cellui::kModShift).withBaseId('2')};
  f.driver.sendKeys(shifted);
  f.step();
  CHECK(previews() > 0);
}

// A drum kit previews on the percussion rack: 'z' is note 36 whatever the song's tuning.
TEST(terminal_ui_library_drum_kit_previews_the_percussion_rack) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  // No SoundFont here, so a kit path is registered by hand before the outline lists it.
  auto & provider = const_cast<InstrumentProvider &>(f.controller->getInstrumentProvider());
  provider.registerPath("kit.test", provider.resolvePath("pad.warm"));
  for (int i = 0; i < 4 && f.focus() != "outline-view"; i++) f.otherWindow();
  CHECK(f.focus() == "outline-view");
  int kit_note = -1;
  bool chord_on_kit = false;
  auto scan = [&] {
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (!event) continue;
      const bool kit = isKitPath(event->getBufferName());
      if (kit && event->getType() == PlaybackControlEvent::PREVIEW_NOTE) kit_note = event->getParameter1();
      if (kit && event->getType() == PlaybackControlEvent::PREVIEW_COLUMN_NOTE) chord_on_kit = true;
    }
  };
  for (int i = 0; i < 1500 && kit_note < 0; i++) {
    f.press(Key::Down);
    f.press(Key::Right);
    scan();
    f.press('z');
    scan();
  }
  CHECK(kit_note == 36);
  CHECK(!chord_on_kit);
}

// The palette takes the pointer: a click on a listed command runs it, a click
// outside closes it, and the wheel scrolls the list.
TEST(terminal_ui_command_palette_click_chooses_a_row_and_outside_cancels) {
  UIFixture f;
  f.meta('x');
  f.type("nextv");
  auto row_of = [&](const std::string & word) {
    auto all = f.lines();
    for (size_t y = 0; y < all.size(); y++)
      if (all[y].find(word) != std::string::npos) return static_cast<int>(y);
    return -1;
  };
  int y = row_of("next-view");
  CHECK(y >= 0);
  auto click = [&](int row, int col) {
    f.terminal.pushMouse(row, col, cellui::Key::Button1);
    f.ui->step();
    f.terminal.pushMouse(row, col, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
  };
  click(y, static_cast<int>(f.lines()[static_cast<size_t>(y)].find("next-view")) + 2);
  CHECK(f.terminal.info().focus == "pattern-editor"); // Live View -> Arrangement view, as Enter does

  UIFixture g;
  g.meta('x');
  CHECK(g.terminal.info().focus == "command-palette");
  g.terminal.pushMouse(1, 60, cellui::Key::Button1);
  g.ui->step();
  g.terminal.pushMouse(1, 60, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  g.ui->step();
  CHECK(g.terminal.info().focus != "command-palette");
}

TEST(terminal_ui_command_palette_wheel_scrolls_the_list_and_keeps_it_open) {
  UIFixture f;
  f.meta('x');
  auto before = f.text();
  for (int i = 0; i < 4; i++) f.wheel(f.terminal.rows() - 4, 20, true);
  CHECK(f.terminal.info().focus == "command-palette");
  CHECK(f.text() != before);
}

// The outline's details dialog is modal for the pointer too: the wheel and a press
// are swallowed, and a click's release closes it.
TEST(terminal_ui_outline_details_dialog_swallows_the_wheel_and_closes_on_a_click) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  for (int i = 0; i < 4 && f.terminal.info().focus != "outline-view"; i++) f.otherWindow();
  f.press(Key::Down);
  f.press(Key::Down);
  f.type("?");
  CHECK(f.text().find("Play note keys to preview") != std::string::npos);
  f.wheel(5, 5, true);
  CHECK(f.text().find("Play note keys to preview") != std::string::npos);
  f.terminal.pushMouse(10, 10, cellui::Key::Button1);
  f.ui->step();
  CHECK(f.text().find("Play note keys to preview") != std::string::npos);
  f.terminal.pushMouse(10, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(f.text().find("Play note keys to preview") == std::string::npos);
}

// ? comes with the Shift it is typed with, and with the key without it, where the display reports them, else alone.
TEST(terminal_ui_outline_info_opens_with_a_reported_shift) {
  for (bool reported : {true, false}) {
    UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
    f.controller->getSong().setScale(Scale::OTONAL);
    for (int i = 0; i < 4 && f.terminal.info().focus != "outline-view"; i++) f.otherWindow();
    f.press(Key::Down);
    f.press(Key::Down);
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) queue.pop();
    auto send = [&](cellui::Input::Kind kind) {
      cellui::Input input('?', 0, 0, false, reported, false, false, kind);
      if (reported) input.withBaseId('+');
      f.terminal.push(cellui::BackendEvent::makeInput(input));
      f.ui->step();
    };
    const auto open = [&] { return f.text().find("Play note keys to preview") != std::string::npos; };
    send(cellui::Input::Kind::PRESS);
    CHECK(open());
    send(cellui::Input::Kind::REPEAT);
    CHECK(open());
    send(cellui::Input::Kind::RELEASE);
    CHECK(open());
    send(cellui::Input::Kind::PRESS);
    send(cellui::Input::Kind::REPEAT);
    send(cellui::Input::Kind::RELEASE);
    CHECK(!open());
    while (queue.hasEvents()) CHECK(dynamic_cast<PlaybackControlEvent *>(queue.pop().get()) == nullptr);
  }
}

// A display that reports key releases (a window, a kitty-protocol terminal)
// holds a note while its key is down and steps a row per note. One that only
// reports presses cannot tell a chord from quick taps, so keys arriving
// together are a chord: one row, a note column each.
TEST(terminal_ui_note_entry_steps_a_row_per_note_with_key_releases_and_chords_without) {
  auto enter = [](bool with_releases) {
    DriverUI f("", UI::View::ARRANGEMENT);
    for (int i = 0; i < 4 && f.focus() != "pattern-editor"; i++) f.otherWindow();
    CHECK(f.focus() == "pattern-editor");
    f.execute("toggle-edit-arm");
    for (char key : std::string("zxz")) {
      if (with_releases) {
        for (auto kind : {cellui::Input::Kind::PRESS, cellui::Input::Kind::RELEASE}) {
          const cellui::Input input[] = {cellui::keyInput(key, 0, kind)};
          f.driver.sendKeys(input);
          f.step();
        }
      } else {
        f.type(std::string(1, key));
      }
    }
    return f.lines();
  };
  auto row = [](const std::vector<std::string> & lines, const char * number) {
    for (auto & line : lines)
      if (line.compare(0, 4, number) == 0) return line;
    return std::string();
  };
  auto with = enter(true), without = enter(false);
  // One note a row, in the first note column.
  CHECK(row(with, " 00 ").find("C-4") != std::string::npos && row(with, " 00 ").find("D") == std::string::npos);
  CHECK(row(with, " 01 ").find("D") != std::string::npos);
  CHECK(row(with, " 02 ").find("C-4") != std::string::npos);
  // The first two keys together are a chord on row 0; the third is the next row.
  CHECK(row(without, " 00 ").find("C-4") != std::string::npos && row(without, " 00 ").find("D") != std::string::npos);
  CHECK(row(without, " 01 ").find("C-4") != std::string::npos);
}

// The outline must populate both its tree and its row commands on the
// first frame, even when focus starts in another Live View widget.
TEST(terminal_ui_outline_is_populated_before_first_click) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  CHECK(f.focus() != "outline-view");
  std::string outline;
  for (size_t y = 1; y < 38; y++) outline += f.line(y).substr(0, kOutlineCols) + "\n";
  CHECK(outline.find("Outline") != std::string::npos);
  CHECK(outline.find("Tracks") != std::string::npos);
  CHECK(outline.find("T0") != std::string::npos);
  CHECK(outline.find("Navigate") != std::string::npos);
}

// A click on an outline row moves its cursor there (resolved on release).
TEST(terminal_ui_outline_click_moves_the_cursor_to_the_row) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  f.otherWindow();
  for (int i = 0; i < 4 && f.terminal.info().focus != "outline-view"; i++) f.otherWindow();
  CHECK(f.terminal.info().focus == "outline-view");
  f.press(Key::Down);
  auto before = f.text();
  f.terminal.pushMouse(7, 5, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(7, 5, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(f.text() != before);
}

// A heading in the outline closes with Left and opens with Right, hiding and
// showing the rows under it; Left on a row goes up to its heading.
TEST(terminal_ui_outline_headings_collapse_and_expand) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  for (int i = 0; i < 4 && f.focus() != "outline-view"; i++) f.otherWindow();
  CHECK(f.focus() == "outline-view");
  auto outline = [&] {
    std::string text;
    for (size_t y = 2; y < 12; y++) text += f.line(y).substr(0, kOutlineCols) + "\n";
    return text;
  };
  CHECK(outline().find("Tracks") != std::string::npos);
  CHECK(outline().find("T0") != std::string::npos);
  CHECK(outline().find("▾") != std::string::npos);

  f.press(Key::Left); // closes it
  CHECK(outline().find("T0") == std::string::npos);
  CHECK(outline().find("▸") != std::string::npos);
  f.press(Key::Right); // opens it again
  CHECK(outline().find("T0") != std::string::npos);
}

TEST(terminal_ui_live_view_layout_and_the_clip_grid_cursor) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  CHECK(f.line(1).compare(0, 8, " Outline") == 0 && f.line(1).find("T0") != std::string::npos);

  for (int i = 0; i < 5; i++) f.press(Key::Up);
  CHECK(gridCursorRows(f) == std::vector<int>{2});

  for (int i = 0; i < 3; i++) f.press(Key::Down);
  f.otherWindow();  // the pattern editor
  // A note typed into the pattern editor creates a clip where the track is -
  // its first clip - not at the clip grid's cursor (row 4).
  f.execute("toggle-edit-arm");
  f.type("z");
  CHECK(f.line(2).find("Clip") != std::string::npos);
  CHECK(f.line(5).find("Clip") == std::string::npos);

  f.press(Key::PageDown);
  f.press(Key::PageDown);
  CHECK(gridCursorRows(f).empty());  // an unfocused clip grid shows no cursor

  f.otherWindow();  // the outline panel
  f.press(Key::Down);
  f.press(Key::Down);  // a Song > Instruments row
  for (const char * button : { "[Delete] Delete", "[`] Stop", "[?] Info" }) CHECK(f.text().find(button) != std::string::npos);

  f.type("?");
  CHECK(f.text().find("Details") != std::string::npos && f.text().find("Play note keys to preview") != std::string::npos);
  f.ctrl('g');
  CHECK(f.text().find("Play note keys to preview") == std::string::npos);

  // Escape closes the dialog right away, yet still works as the Alt prefix:
  // the next key makes it M-x.
  f.type("?");
  f.press(Key::Escape);
  CHECK(f.text().find("Play note keys to preview") == std::string::npos);
  f.type("x");
  CHECK(f.terminal.info().focus == "command-palette");
  f.ctrl('g');

  // Back in the clip grid, its cursor is where it was left, whatever the
  // pattern editor did meanwhile.
  f.otherWindow();
  CHECK(gridCursorRows(f) == std::vector<int>{5});

  f.press(Key::Tab);
  CHECK(f.line(1).find("Outline") == std::string::npos);  // Arrangement view brings the scope row back
}

// On a display that shifts planes by part of a cell, a wheel notch moves the
// arrangement grid there (along the bars) over several frames: it is shown
// between bars, as a plane shifted by a fraction, until it settles on the whole bar.
TEST(terminal_ui_smooth_scroll_moves_the_arrangement_grid_between_bars) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  {
    // More bars than the grid is wide, so there is something to scroll to.
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "long arrangement");
    placeStopInstance(song, song.getPlayableTrackIds()[0], 16 * 300);
  }
  f.ui->step();
  auto shift = [&]() -> std::optional<double> {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->row == 1 && layer.scroll->shift_cols > 0) return layer.scroll->shift_cols;
    }
    return std::nullopt;
  };
  CHECK(!shift());  // at rest it is not shifted
  f.wheel(3, 20);
  double seen = 0;
  bool between = false;
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(16));
    if (auto s = shift()) {
      between = true;
      seen = *s;
    }
  }
  CHECK(between && seen > 0.0 && seen < 1.0);
  CHECK(!shift());  // settled on a whole bar
}

// The outline's tree scrolls by parts of a row under its heading, which stays
// where it is.
TEST(terminal_ui_smooth_scroll_moves_the_outline_tree_under_its_heading) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  f.ui->step();
  auto shift = [&]() -> std::optional<double> {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->shift_rows > 0) return layer.scroll->shift_rows;
    }
    return std::nullopt;
  };
  auto heading_row = [&]() {
    for (size_t y = 0; y < 6; y++) {
      if (f.line(y).find("Outline") == 1) return static_cast<int>(y);
    }
    return -1;
  };
  int heading = heading_row();
  CHECK(heading >= 0);
  CHECK(!shift());
  f.wheel(heading + 5, 5);
  bool between = false;
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(16));
    if (auto s = shift()) {
      between = true;
      CHECK(*s > 0.0 && *s < 1.0);
    }
    CHECK(heading_row() == heading);
  }
  CHECK(between);
  CHECK(!shift());
  // It moved: the tree's first rows are not the first any more.
  CHECK(f.line(static_cast<size_t>(heading + 1)).find("Song") == std::string::npos);
}

// The clip grid's rows scroll by parts of a row under its header on a smooth
// display, and a click once settled picks the row it is on.
TEST(terminal_ui_smooth_scroll_moves_the_clip_grid_rows_under_their_header) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  {
    // More clip rows than the grid is tall, so there is something to scroll to.
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "many clips");
    song.ensureClipAt(song.getPlayableTrackIds()[0], 80);
  }
  f.ui->step();
  auto shift = [&]() -> std::optional<double> {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->shift_rows > 0 && layer.scroll->col >= kOutlineCols) return layer.scroll->shift_rows;
    }
    return std::nullopt;
  };
  auto header = f.line(1);
  CHECK(!shift());
  // The clock is held from before the notch, so the ease is the passes' time alone: the one raised cell here is the
  // cursor's on the first row, seen only while the view is less than a row down.
  f.pass(std::chrono::milliseconds(0));
  f.wheel(10, kOutlineCols + 3);
  bool between = false, shadows_shift = false;
  int frames_between = 0;
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(16));
    if (auto s = shift()) {
      between = true;
      frames_between++;
      CHECK(*s > 0.0 && *s < 1.0);
      // The clips' shadows move with them.
      for (const auto & area : f.terminal.info().elevations) shadows_shift = shadows_shift || area.shift_row > 0.0;
    }
  }
  CHECK(between);
  if (!shadows_shift) {
    // Where it fails, say what the last frame had: the raised areas and whether any is shifted.
    const auto & areas = f.terminal.info().elevations;
    std::printf("raised areas: %zu, shifted: %zu, scrolled layers: %zu, frames between: %d\n", areas.size(), static_cast<size_t>(std::count_if(areas.begin(), areas.end(), [](const auto & a) { return a.shift_row > 0.0; })), f.terminal.info().backdrops.size(), frames_between);
  }
  CHECK(shadows_shift);
  CHECK(!shift());
  CHECK(f.line(1) == header); // the header stayed
}

// The clip grid's columns, header included, scroll sideways by parts of a cell
// on a smooth display, and settle on a whole column.
TEST(terminal_ui_smooth_scroll_moves_the_clip_grid_columns_sideways) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  auto shift = [&]() -> std::optional<double> {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->shift_cols > 0 && layer.scroll->col >= kOutlineCols) return layer.scroll->shift_cols;
    }
    return std::nullopt;
  };
  auto header = f.line(1);
  CHECK(!shift());
  f.wheelSideways(10, kOutlineCols + 3);
  bool between = false;
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(16));
    if (auto s = shift()) {
      between = true;
      CHECK(*s > 0.0 && *s < 1.0);
    }
  }
  CHECK(between);
  CHECK(!shift());
  CHECK(f.line(1) != header); // the columns, header with them, moved
}

TEST(clip_grid_scroll_obeys_motion_preference_and_quality_not_cadence) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  auto shifted = [&]() {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->shift_cols > 0 && layer.scroll->col >= kOutlineCols) return true;
    }
    return false;
  };
  auto setQuality = [&](cellui::QualityLevel quality) {
    f.ui->setQualityPin(quality);
    // The test drives rendering directly; Application synchronizes motion at present().
    f.ui->step();
    f.ui->step();
  };
  cellui::LinkStatus status;
  status.cadence = cellui::graphicalCadence(120, cellui::RefreshSource::MODE);
  f.terminal.setLinkStatus(status);
  f.ui->setCadencePin(4);
  setQuality(cellui::QualityLevel::FULL);
  CHECK(f.app->styles().reducedMotion()); // fixture's explicit preference
  auto header = f.line(1);
  f.wheelSideways(10, kOutlineCols + 3);
  CHECK(!shifted());
  CHECK(f.line(1) != header);

  f.ui->setReducedMotion(false);
  setQuality(cellui::QualityLevel::LOW);
  CHECK(f.app->styles().reducedMotion());
  CHECK(!f.app->styles().reduced_motion); // quality did not overwrite the user preference
  header = f.line(1);
  f.wheelSideways(10, kOutlineCols + 3, false);
  CHECK(!shifted());
  CHECK(f.line(1) != header);

  setQuality(cellui::QualityLevel::FULL);
  CHECK(!f.app->styles().reducedMotion());
  CHECK(f.terminal.linkStatus().cadence.physical_swap_interval == 4);
  f.wheelSideways(10, kOutlineCols + 3);
  bool animated = false;
  for (int i = 0; i < 20; i++) {
    f.pass(std::chrono::milliseconds(8));
    animated = animated || shifted();
  }
  CHECK(animated);
}

// A column scrolled partly out at the left still shows the dials that are in view.
TEST(terminal_ui_clip_grid_keeps_the_dials_of_a_column_cut_at_the_left) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  for (int i = 0; i < 20; i++) f.ui->step();
  auto sendsRow = [&]() {
    for (int y = 0; y < 30; y++) {
      if (f.line(static_cast<size_t>(y)).find("Sends", kOutlineCols) != std::string::npos) return y;
    }
    return -1;
  };
  int caption = sendsRow();
  CHECK(caption >= 0);
  CHECK(f.terminal.frame().at(caption + 1, kOutlineCols + 1).image > 0);
  f.wheelSideways(10, kOutlineCols + 3);
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(16));
  }
  // The first column is cut by a few cells, its A dial partly: still drawn.
  CHECK(f.terminal.frame().at(sendsRow() + 1, kOutlineCols).image > 0);
}

// The outline's cursor is a layer of its own: once it is on the last row in
// view and the keys go on, it stays where it is and only the content moves.
TEST(terminal_ui_smooth_scroll_keeps_the_outline_cursor_in_place_at_the_edge) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  int heading = -1;
  for (size_t y = 0; y < 6; y++) {
    if (f.line(y).find("Outline") == 1) heading = static_cast<int>(y);
  }
  CHECK(heading >= 0);
  // The cursor is a translucent band over the tree, so the row shows through.
  auto cursor_row = [&]() {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->band) {
        return static_cast<int>(std::lround(layer.scroll->row + layer.scroll->band->row));
      }
    }
    return -1;
  };
  auto settle = [&]() {
    for (int i = 0; i < 100; i++) {
      f.pass(std::chrono::milliseconds(16));
    }
  };
  for (int i = 0; i < 4 && f.terminal.info().focus != "outline-view"; i++) f.otherWindow();
  settle();
  for (int i = 0; i < 40; i++) f.press(cellui::Key::Down);
  settle();
  int edge = cursor_row();
  CHECK(edge > heading + 3);
  // More keys: the content moves under it, the cursor does not.
  bool moved = false;
  std::string before = f.line(static_cast<size_t>(edge));
  for (int i = 0; i < 3; i++) {
    f.press(cellui::Key::Down);
    for (int j = 0; j < 40; j++) {
      f.pass(std::chrono::milliseconds(8));
      CHECK(cursor_row() == edge);
    }
    if (f.line(static_cast<size_t>(edge)) != before) moved = true;
  }
  CHECK(moved);
}

// A click shows the pressed row; on release the cursor appears there instead
// of easing in from where it was.
TEST(terminal_ui_smooth_scroll_cursor_appears_on_the_clicked_row) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  auto band_row = [&]() {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->band) return layer.scroll->row + layer.scroll->band->row;
    }
    return -1.0;
  };
  for (int i = 0; i < 4 && f.terminal.info().focus != "outline-view"; i++) f.otherWindow();
  f.press(cellui::Key::Down);
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(8));
  }
  double before = band_row();
  CHECK(before >= 0);
  int y = static_cast<int>(before) + 6;
  f.terminal.pushMouse(y, 5, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(y, 5, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(std::abs(band_row() - y) < 0.01);
}

// A press in the clip grid shows the cell pressed without moving the cursor;
// the release picks it.
TEST(terminal_ui_clip_grid_click_shows_pressed_then_picks_on_release) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  int x = kOutlineCols + 3, y = 5;
  auto cursor_before = gridCursorRows(f);
  auto bg_before = f.bg(y, x);
  f.terminal.pushMouse(y, x, cellui::Key::Button1);
  f.ui->step();
  CHECK(f.bg(y, x) != bg_before);
  auto marked = cursor_before;
  marked.push_back(y); // the pressed cell is marked too, the cursor stays where it was
  CHECK(gridCursorRows(f) == marked);
  f.terminal.pushMouse(y, x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(f.bg(y, x) != bg_before);
  CHECK(gridCursorRows(f) == std::vector<int>{y});
}

// The text version of the dials (a display without pictures): the caption
// stands on the Sends group's first row, with the A dial's three rows from there
// and the B dial's one row lower, and the Main dial three rows below the group's
// last.
namespace {
struct DialRows {
  int caption = -1;
  int a_bottom() const { return caption + 1; } // the middle row, which shows the value
  int b_bottom() const { return caption + 2; }
  int main_bottom() const { return caption + 6; }
};

DialRows dialRows(UIFixture & f) {
  DialRows rows;
  for (int i = 0; i < 40 && rows.caption < 0; i++) {
    if (f.line(static_cast<size_t>(i)).find("Sends", kOutlineCols) != std::string::npos) rows.caption = i;
  }
  return rows;
}

void clickCell(UIFixture & f, int y, int x) {
  f.terminal.pushMouse(y, x, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(y, x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
}
} // namespace

// A press that starts on the arrangement grid stays with it while the pointer
// drags over the pattern editor; a fresh click there takes the focus.
TEST(terminal_ui_a_drag_stays_with_the_widget_the_press_started_on) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  f.terminal.pushMouse(3, 20, cellui::Key::Button1);
  f.ui->step();
  CHECK(f.terminal.info().focus == "arrangement-grid");
  f.terminal.pushMotion(20, 50);
  f.ui->step();
  CHECK(f.terminal.info().focus == "arrangement-grid");
  f.terminal.pushMouse(20, 50, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  clickCell(f, 20, 50);
  CHECK(f.terminal.info().focus == "pattern-editor");
}

namespace {
// The screen cell (row, column) of `glyph` in the octave stepper, which ends the row above the status line.
bool findOctaveGlyph(UIFixture & f, const char * glyph, int & row, int & col) {
  auto lines = f.lines();
  // The info bar is the row above the status line, which may be blank and so not listed.
  for (size_t below = 0; below < std::min<size_t>(3, lines.size()); below++) {
    const size_t y = lines.size() - 1 - below;
    auto at = lines[y].rfind(glyph);
    if (at == std::string::npos) continue;
    int cells = 0;
    for (size_t i = 0; i < at; ++i) cells += (static_cast<unsigned char>(lines[y][i]) & 0xC0) != 0x80;
    row = static_cast<int>(y);
    col = cells;
    return true;
  }
  return false;
}
} // namespace

// The octave arrows act on a click without taking the focus.
TEST(terminal_ui_octave_arrows_step_without_taking_the_focus) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  int row = 0, col = 0;
  CHECK(findOctaveGlyph(f, "▸", row, col));
  auto focus = f.terminal.info().focus;
  auto octave = f.controller->getGlobalOctave();
  clickCell(f, row, col);
  CHECK(f.controller->getGlobalOctave() == octave + 1);
  CHECK(f.terminal.info().focus == focus);
  CHECK(findOctaveGlyph(f, "◂", row, col));
  clickCell(f, row, col);
  CHECK(f.controller->getGlobalOctave() == octave);
  CHECK(f.terminal.info().focus == focus);
}

// The octave stepper has no label: its tooltip says what it is, once the pointer has rested on it.
TEST(terminal_ui_octave_stepper_is_named_by_a_tooltip_not_a_label) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  f.app->tooltips().setHoverDelay(std::chrono::milliseconds(0));
  int row = 0, col = 0;
  CHECK(findOctaveGlyph(f, "▸", row, col));
  CHECK(f.terminal.text().find("Octave") == std::string::npos);
  f.terminal.pushMotion(row, col);
  f.ui->step();
  f.ui->step();
  CHECK(f.terminal.text().find("Octave") != std::string::npos);
  // A key press hides it.
  f.press(cellui::Key::Down);
  f.ui->step();
  CHECK(f.terminal.text().find("Octave") == std::string::npos);
}

// A click on the octave field takes the focus and starts an edit; a click
// elsewhere ends it (what is typed after is not the stepper's) and moves the focus.
TEST(terminal_ui_octave_edit_is_cancelled_by_a_click_elsewhere) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  int row = 0, col = 0;
  CHECK(findOctaveGlyph(f, "▸", row, col));
  auto octave = f.controller->getGlobalOctave();
  clickCell(f, row, col - 2); // the digit between the arrows
  CHECK(f.terminal.info().focus == "other");
  clickCell(f, 20, 50);
  CHECK(f.terminal.info().focus == "pattern-editor");
  f.type(octave == 5 ? "3" : "5");
  CHECK(f.controller->getGlobalOctave() == octave);
}

namespace {
// The screen cell (row, column) where `word` starts on the first line with it at or below `from_row`.
bool findWord(UIFixture & f, const std::string & word, int from_row, int & row, int & col) {
  auto lines = f.lines();
  for (size_t y = static_cast<size_t>(from_row); y < lines.size(); ++y) {
    auto at = lines[y].find(word);
    if (at == std::string::npos) continue;
    int cells = 0;
    for (size_t i = 0; i < at; ++i) cells += (static_cast<unsigned char>(lines[y][i]) & 0xC0) != 0x80;
    row = static_cast<int>(y);
    col = cells;
    return true;
  }
  return false;
}
} // namespace

// A click on a menu opens it, a click on one of its items runs the command and
// closes it, and neither reaches the widget under the dropdown.
TEST(terminal_ui_menu_click_opens_a_section_and_runs_an_item) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  int row = 0, col = 0;
  CHECK(findWord(f, "Help", 0, row, col));
  CHECK(row == 0);
  auto focus = f.terminal.info().focus;
  clickCell(f, row, col);
  int item_row = 0, item_col = 0;
  CHECK(findWord(f, "About", 1, item_row, item_col));
  CHECK(f.terminal.info().focus == focus);
  bool shown = false;
  f.inModal([&] {
    f.ui->step();
    shown = f.terminal.info().focus == "info-dialog";
    f.press(cellui::Key::Escape);
  });
  clickCell(f, item_row, item_col);
  CHECK(shown);
  CHECK(f.terminal.info().focus == focus);
}

// The arrangement grid takes the arrow keys and Enter: Right moves along the
// bars, Enter hands the cell over to the pattern editor and moves the transport there.
TEST(terminal_ui_arrangement_grid_arrows_move_the_cursor_and_enter_commits_it) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  CHECK(f.focus() == "arrangement-grid");
  auto start = f.controller->getPlaybackInfo().getAbsolutePosition();
  f.press(cellui::Key::Right);
  f.press(cellui::Key::Right);
  CHECK(f.focus() == "arrangement-grid");
  CHECK(f.controller->getPlaybackInfo().getAbsolutePosition() == start);
  f.press(cellui::Key::Enter);
  CHECK(f.focus() == "pattern-editor");
  CHECK(f.controller->getPlaybackInfo().getAbsolutePosition() > start);
}

// A click on a dial opens its editor, on that dial.
TEST(terminal_ui_clip_grid_click_on_a_send_opens_its_editor) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  // The B dial of the first track.
  clickCell(f, rows.b_bottom(), column + 1 + 8 + 1);
  f.type("-6");
  CHECK(f.line(static_cast<size_t>(rows.b_bottom())).find("-6") != std::string::npos);
  f.ctrl('g');
  // The Main dial has its own row.
  clickCell(f, rows.main_bottom(), column + 5);
  f.type("-3");
  CHECK(f.line(static_cast<size_t>(rows.main_bottom())).find("-3") != std::string::npos);
  f.ctrl('g');
}

// Typing a dB value into a dial sets that send, and only that one.
TEST(terminal_ui_clip_grid_dial_edit_sets_the_send_it_is_on) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  auto sends = [&]() {
    auto & song = f.controller->getSong();
    return dynamic_cast<const LeafTrack &>(*song.getMasterTrack().getChildByInternalId(song.getPlayableTrackIds()[0])).getSends();
  };
  auto before = sends();
  clickCell(f, rows.a_bottom(), column + 2);
  f.type("-6");
  f.press(cellui::Key::Enter);
  CHECK_NEAR(sendLinearToDb(sends().a), -6.0f, 0.01f);
  CHECK(sends().b == before.b && sends().main == before.main);
  clickCell(f, rows.main_bottom(), column + 5);
  f.type("-12");
  f.press(cellui::Key::Enter);
  CHECK_NEAR(sendLinearToDb(sends().main), -12.0f, 0.01f);
  CHECK_NEAR(sendLinearToDb(sends().a), -6.0f, 0.01f);
}

// Azimuth, elevation and distance are each typed into their own field, by a click or from the keyboard.
TEST(terminal_ui_clip_grid_direction_fields_are_edited) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  f.terminal.resize(70, 120); // room for every row of the grid
  f.ui->step();
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  const int column = kOutlineCols + 1, row = rows.main_bottom() + 4;
  CHECK(f.line(static_cast<size_t>(row - 1)).find("Dist") != std::string::npos);
  auto position = [&]() {
    auto & song = f.controller->getSong();
    return dynamic_cast<const LeafTrack &>(*song.getMasterTrack().getChildByInternalId(song.getPlayableTrackIds()[0])).getPosition();
  };
  auto enter = [&](const char * text) {
    f.type(text);
    f.press(cellui::Key::Enter);
  };
  const auto before = position();
  clickCell(f, row, column + 6);
  enter("35");
  CHECK_NEAR(position().elevation, 35.0f, 1e-4f);
  CHECK(position().azimuth == before.azimuth && position().distance == before.distance);
  CHECK(f.line(static_cast<size_t>(row)).find("35") != std::string::npos);

  f.press(cellui::Key::Right);
  f.press(cellui::Key::Enter);
  enter("2.5");
  CHECK_NEAR(position().distance, 2.5f, 1e-4f);

  f.press(cellui::Key::Left);
  f.press(cellui::Key::Left);
  f.press(cellui::Key::Enter);
  enter("-200"); // the same direction as 160
  CHECK_NEAR(position().azimuth, 160.0f, 1e-4f);

  // What is no number, and a cancelled edit, change nothing.
  f.press(cellui::Key::Enter);
  enter("x");
  f.press(cellui::Key::Enter);
  f.type("12");
  f.ctrl('g');
  CHECK_NEAR(position().azimuth, 160.0f, 1e-4f);
  CHECK_NEAR(position().elevation, 35.0f, 1e-4f);

  f.controller->getSong().undo();
  CHECK_NEAR(position().azimuth, before.azimuth, 1e-4f);
}

namespace {
float sendDbOfFirstTrack(UIFixture & f, int send) {
  auto & song = f.controller->getSong();
  auto sends = dynamic_cast<const LeafTrack &>(*song.getMasterTrack().getChildByInternalId(song.getPlayableTrackIds()[0])).getSends();
  return sendLinearToDb(send == 0 ? sends.main : send == 1 ? sends.a
                                                           : sends.b);
}
} // namespace

// A click opens the editor on the current value (with a caret); typing replaces it.
TEST(terminal_ui_clip_grid_dial_editor_shows_the_value_and_typing_replaces_it) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  clickCell(f, rows.a_bottom(), column + 2);
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") != std::string::npos);
  f.type("-7");
  f.press(cellui::Key::Enter);
  CHECK_NEAR(sendDbOfFirstTrack(f, 1), -6.0f, 0.01f); // rounded to a send position
}

// Dragging a dial up raises it and down lowers it (to off below the lowest
// step), and ending the drag does not open the editor.
TEST(terminal_ui_clip_grid_dragging_a_dial_turns_it) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int x = kOutlineCols + 1 + 2, y = rows.a_bottom();
  float start = sendDbOfFirstTrack(f, 1);
  auto drag = [&](int to_y) {
    f.terminal.pushMouse(y, x, cellui::Key::Button1);
    f.ui->step();
    f.terminal.pushMotion(to_y, x);
    f.ui->step();
    f.terminal.pushMouse(to_y, x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
  };
  drag(y - 2);
  CHECK(sendDbOfFirstTrack(f, 1) > start);
  CHECK(f.line(static_cast<size_t>(y)).find("▏") == std::string::npos); // no editor
  drag(y + 3);
  CHECK(sendDbOfFirstTrack(f, 1) < -5.0f);
  for (int i = 0; i < 5; i++) drag(y + 3);
  CHECK(sendDbOfFirstTrack(f, 1) < -99.0f);
  CHECK(f.line(static_cast<size_t>(y)).find("▏") == std::string::npos);
}

// The dial under the pointer shows it, and leaving it takes the look away.
TEST(terminal_ui_clip_grid_dial_under_the_pointer_is_hovered) {
  cellui::DisplayInfo display;
  display.hover = true;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  for (int i = 0; i < 20; i++) f.ui->step();
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int x = kOutlineCols + 1 + 2, y = rows.a_bottom();
  // The key of the picture the first track's A dial shows.
  auto picture = [&]() -> uint64_t {
    for (auto & placement : f.terminal.images()) {
      if (placement.row == y - 1 && placement.col == kOutlineCols + 1) return placement.shared.id;
    }
    return 0;
  };
  auto idle = picture();
  CHECK(idle > 0);
  f.terminal.pushMouse(y, x, cellui::Key::Motion);
  f.ui->step();
  CHECK(picture() > 0 && picture() != idle);
  f.terminal.pushMouse(0, 0, cellui::Key::Motion);
  f.ui->step();
  CHECK(picture() == idle);
}

// The wheel over a dial turns it instead of scrolling the grid.
TEST(terminal_ui_clip_grid_wheel_over_a_dial_turns_it) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int x = kOutlineCols + 1 + 2, y = rows.a_bottom();
  float start = sendDbOfFirstTrack(f, 1);
  for (int i = 0; i < 3; i++) f.ui->step(); // frames with nothing to redraw
  auto before = f.line(static_cast<size_t>(rows.caption));
  f.wheel(y, x, false);
  // A notch is one send position (3 dB), landing on the table.
  float one = sendDbOfFirstTrack(f, 1);
  CHECK(one > start);
  CHECK(sendPositionToDb(sendDbToPosition(one)) == one || std::fabs(sendPositionToDb(sendDbToPosition(one)) - one) < 0.01f);
  f.wheel(y, x, true);
  f.wheel(y, x, true);
  CHECK_NEAR(sendDbOfFirstTrack(f, 1), one - 6.0f, 0.05f);
  CHECK(f.line(static_cast<size_t>(rows.caption)) == before); // the grid did not scroll
}

// Escape closes a dial's editor, even as a bare Escape in the terminal, and
// the value stays.
TEST(terminal_ui_clip_grid_escape_closes_the_dial_editor) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  auto start = sendDbOfFirstTrack(f, 1);
  clickCell(f, rows.a_bottom(), column + 2);
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") != std::string::npos);
  f.press(cellui::Key::Escape);
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") == std::string::npos);
  CHECK_NEAR(sendDbOfFirstTrack(f, 1), start, 0.001f);
  // And the keys go back to the grid.
  f.press(cellui::Key::Right);
}

// Moving the focus away closes the editor too.
TEST(terminal_ui_clip_grid_losing_focus_closes_the_dial_editor) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  clickCell(f, rows.a_bottom(), column + 2);
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") != std::string::npos);
  clickCell(f, rows.a_bottom() + 12, column + 10); // a click in the pattern editor takes the focus
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") == std::string::npos);
}

// Clicking another dial closes the open editor (and opens that dial's own).
TEST(terminal_ui_clip_grid_clicking_another_dial_closes_the_editor) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  clickCell(f, rows.a_bottom(), column + 2); // A
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") != std::string::npos);
  clickCell(f, rows.main_bottom(), column + 5); // Main
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("▏") == std::string::npos);
  CHECK(f.line(static_cast<size_t>(rows.main_bottom())).find("▏") != std::string::npos);
  // A click on the dial being edited keeps it open.
  clickCell(f, rows.main_bottom(), column + 5);
  CHECK(f.line(static_cast<size_t>(rows.main_bottom())).find("▏") != std::string::npos);
}

// A drag goes on turning the dial when the pointer leaves the clip grid.
TEST(terminal_ui_clip_grid_drag_continues_outside_the_grid) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int x = kOutlineCols + 1 + 2, y = rows.a_bottom();
  float start = sendDbOfFirstTrack(f, 1);
  f.terminal.pushMouse(y, x, cellui::Key::Button1);
  f.ui->step();
  // Down into the pattern editor below, and out to the right.
  f.terminal.pushMotion(y + 12, x + 30);
  f.ui->step();
  float lowered = sendDbOfFirstTrack(f, 1);
  CHECK(lowered < start);
  f.terminal.pushMouse(y + 12, x + 30, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK_NEAR(sendDbOfFirstTrack(f, 1), lowered, 0.001f);
}

// On the Sends row Left and Right walk through the two dials before moving
// on to the next column.
TEST(terminal_ui_clip_grid_left_right_walks_the_two_dials) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto rows = dialRows(f);
  CHECK(rows.caption > 0);
  int column = kOutlineCols + 1;
  clickCell(f, rows.a_bottom(), column + 2); // the A dial: opens its editor
  f.ctrl('g');
  f.press(cellui::Key::Right); // to B
  f.press(cellui::Key::Enter);
  f.type("-9");
  CHECK(f.line(static_cast<size_t>(rows.b_bottom())).find("-9") != std::string::npos);
  f.ctrl('g');
  f.press(cellui::Key::Left); // back to A
  f.press(cellui::Key::Enter);
  f.type("-9");
  CHECK(f.line(static_cast<size_t>(rows.a_bottom())).find("-9") != std::string::npos);
  f.ctrl('g');
}

// The command prompt opens with M-x on the terminal keymap and with
// Ctrl+Shift+P on the desktop one, and each keymap ignores the other's chord.
TEST(terminal_ui_command_prompt_shortcut_follows_the_keymap_profile) {
  auto opens = [](DriverUI & f, int key, unsigned mods) {
    f.press(key, mods);
    bool open = f.focus() == "command-palette";
    if (open) f.ctrl('g');
    return open;
  };
  DriverUI emacs;
  CHECK(opens(emacs, 'x', kModAlt));
  CHECK(!opens(emacs, 'p', kModCtrl | cellui::kModShift));

  cellui::DisplayInfo desktop_display;
  desktop_display.keymap_profile = cellui::KeymapProfile::DESKTOP;
  DriverUI desktop("", UI::View::LIVE, desktop_display);
  CHECK(opens(desktop, 'p', kModCtrl | cellui::kModShift));
  CHECK(!opens(desktop, 'x', kModAlt));
}

// The --keymap option overrides the keymap the display declares, both ways.
TEST(terminal_ui_keymap_override_replaces_the_display_keymap) {
  auto opens = [](DriverUI & f, int key, unsigned mods) {
    f.press(key, mods);
    bool open = f.focus() == "command-palette";
    if (open) f.ctrl('g');
    return open;
  };
  DriverUI gui_on_terminal("", UI::View::LIVE, {}, cellui::KeymapProfile::DESKTOP);
  CHECK(opens(gui_on_terminal, 'p', kModCtrl | cellui::kModShift));
  CHECK(!opens(gui_on_terminal, 'x', kModAlt));

  cellui::DisplayInfo desktop_display;
  desktop_display.keymap_profile = cellui::KeymapProfile::DESKTOP;
  DriverUI terminal_on_window("", UI::View::LIVE, desktop_display, cellui::KeymapProfile::TERMINAL);
  CHECK(opens(terminal_on_window, 'x', kModAlt));
  CHECK(!opens(terminal_on_window, 'p', kModCtrl | cellui::kModShift));
}

// Ctrl-X is the cut chord on the desktop keymap, not a prefix that swallows
// the next key.
TEST(terminal_ui_desktop_ctrl_x_is_not_a_prefix) {
  cellui::DisplayInfo desktop_display;
  desktop_display.keymap_profile = cellui::KeymapProfile::DESKTOP;
  DriverUI f("", UI::View::LIVE, desktop_display);
  f.press('x', kModCtrl);
  f.press('b'); // C-x b would open the buffer prompt on the terminal keymap
  CHECK(lastLine(f).find("buffer") == std::string::npos);

  DriverUI emacs;
  emacs.press('x', kModCtrl);
  emacs.press('b');
  CHECK(lastLine(emacs).find("uffer") != std::string::npos);
}

// The desktop keymap saves with Ctrl+S, which the Emacs one leaves unbound.
TEST(terminal_ui_desktop_ctrl_s_saves) {
  // A fresh buffer saves as song.xml in the working directory.
  auto dir = std::filesystem::temp_directory_path() / "synth_ctrl_s_test";
  std::filesystem::create_directories(dir);
  auto previous = std::filesystem::current_path();
  std::filesystem::current_path(dir);
  auto saves = [](DriverUI & f) {
    f.press('s', kModCtrl);
    return lastLine(f).find("Saved") != std::string::npos;
  };
  DriverUI emacs;
  CHECK(!saves(emacs));
  cellui::DisplayInfo desktop_display;
  desktop_display.keymap_profile = cellui::KeymapProfile::DESKTOP;
  DriverUI desktop("", UI::View::LIVE, desktop_display);
  CHECK(saves(desktop));
  std::filesystem::current_path(previous);
  std::filesystem::remove_all(dir);
}

// The palette lists the commands, narrows them as the query is typed, shows
// the bindings, and runs the chosen one.
TEST(terminal_ui_command_palette_filters_and_runs_a_command) {
  DriverUI f;
  f.meta('x');
  CHECK(f.focus() == "command-palette");
  const auto palette = f.driver.modal();
  auto listed = [&](const char * name) {
    for (const auto & part : f.driver.parts(palette))
      if (part.role == cellui::Role::ListItem && part.name == name) return true;
    return false;
  };
  CHECK(listed("about")); // the list starts alphabetically
  CHECK(f.text().find("about") != std::string::npos);
  // A fuzzy query: the letters in order, not adjacent.
  f.type("nextv");
  CHECK(f.text().find("next-view") != std::string::npos);
  CHECK(f.text().find("Go to the next view") != std::string::npos);
  CHECK(listed("next-view") && !listed("toggle-mute"));
  CHECK(f.text().find("toggle-mute") == std::string::npos);
  CHECK(f.text().find("TAB") != std::string::npos);
  f.press(cellui::Key::Enter);
  CHECK(f.focus() == "pattern-editor"); // Live View -> Arrangement view and the editor
}

// The Controller's own commands are in the palette too; a buffer's menu entry is not.
TEST(terminal_ui_command_palette_lists_and_runs_the_controllers_commands) {
  DriverUI f;
  CHECK(!f.controller->isMetronomeOn());
  f.meta('x');
  f.type("toggle-metronome");
  CHECK(f.text().find("Turn the metronome click on or off") != std::string::npos);
  f.press(cellui::Key::Enter);
  CHECK(f.focus() != "command-palette");
  CHECK(f.controller->isMetronomeOn());
  f.meta('x');
  f.type("switch-to-buffer");
  CHECK(f.text().find("switch-to-buffer:") == std::string::npos);
  f.press(cellui::Key::Escape);
  f.meta('x');
  f.type("add-filter");
  f.press(cellui::Key::Enter);
  CHECK(f.text().find("add-filter: not implemented yet") != std::string::npos);
}

TEST(terminal_ui_command_palette_shows_the_desktop_binding_on_a_desktop_display) {
  cellui::DisplayInfo desktop_display;
  desktop_display.keymap_profile = cellui::KeymapProfile::DESKTOP;
  DriverUI f("", UI::View::LIVE, desktop_display);
  f.press('p', kModCtrl | cellui::kModShift);
  f.type("undo");
  CHECK(f.text().find("Ctrl+Z") != std::string::npos);
  CHECK(f.text().find("Ctrl+Shift+Z") == std::string::npos); // undo-redo is below, not shown selected
  f.press(cellui::Key::Escape);
  CHECK(f.focus() != "command-palette");
}

// Every command the palette lists says what it does.
TEST(every_command_has_a_description) {
  DriverUI f;
  for (auto & name : f.controller->commandCompletions("")) {
    if (commandDescription(name).empty()) fprintf(stderr, "no description: %s\n", name.c_str());
    CHECK(!commandDescription(name).empty());
  }
}

// Tab in the palette completes the typed prefix like the Emacs minibuffer.
TEST(terminal_ui_command_palette_tab_completes_a_prefix) {
  DriverUI f;
  f.meta('x');
  f.type("next-v");
  f.press(cellui::Key::Tab);
  CHECK(f.text().find("M-x next-view") != std::string::npos);
  f.press(cellui::Key::Escape);
}

// The clip grid belongs to Live View: in Arrangement view its plane is hidden,
// not just under the pattern editor.
TEST(terminal_ui_switching_views_hides_the_clip_grid_in_arrangement_view) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto clip_grid_visible = [&]() {
    auto planes = planesNamed(f.terminal.info().planes, "clip-grid");
    return !planes.empty() && planes[0].visible;
  };
  CHECK(clip_grid_visible());
  for (int i = 0; i < 6; i++) { // live, arrangement, rack and round again
    f.press(cellui::Key::Tab);
    f.ui->step();
    CHECK(clip_grid_visible() == (i % 3 == 2));
  }
}

// The query row is on the display's own background, like the status line it
// covers, and the description above it is not drawn like a command.
TEST(terminal_ui_command_palette_query_row_keeps_the_display_background) {
  UIFixture f;
  f.meta('x');
  f.type("undo");
  auto & frame = f.terminal.frame();
  int last = frame.rows() - 1;
  for (int col : {0, 1, 10, frame.cols() - 1}) CHECK(!frame.at(last, col).bg);
  for (int col : {0, 1, 10, frame.cols() - 1}) CHECK(!frame.at(last - 1, col).bg);
  CHECK(frame.at(last - 1, 3).italic);
  CHECK(frame.at(last - 3, 10).bg);  // the list is a raised panel
  f.press(cellui::Key::Escape);
}

// The pattern editor's rows scroll by parts of a row under the headings when
// the view follows the cursor past its margin.
TEST(terminal_ui_smooth_scroll_moves_the_pattern_editor_rows_under_their_headings) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  auto shift = [&]() -> std::optional<double> {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->shift_rows > 0) return layer.scroll->shift_rows;
    }
    return std::nullopt;
  };
  for (int i = 0; i < 4 && f.terminal.info().focus != "pattern-editor"; i++) f.otherWindow();
  CHECK(f.terminal.info().focus == "pattern-editor");
  // The headings are on a plane of their own, which does not move.
  auto heading_line = [&]() {
    for (size_t y = 0; y < 30; y++) {
      if (f.line(y).find("Pizzicato") != std::string::npos) return static_cast<int>(y);
    }
    return -1;
  };
  int heading = heading_line();
  CHECK(heading >= 0);
  bool between = false;
  for (int i = 0; i < 100; i++) {
    f.press(cellui::Key::Down);
    f.pass(std::chrono::milliseconds(8));
    if (auto s = shift()) {
      between = true;
      CHECK(*s > 0.0 && *s < 1.0);
      // What shifts is the rows' plane: no heading text in it.
      for (const auto & layer : f.terminal.info().backdrops) {
        if (!layer.scroll) continue;
        const auto & content = *layer.scroll;
        if (content.shift_rows <= 0) continue;
        std::string text;
        for (int r = 0; r < content.cells.rows(); r++) {
          for (int c = 0; c < content.cells.cols(); c++) text += content.cells.at(r, c).text;
        }
        CHECK(text.find("Pizzicato") == std::string::npos);
        CHECK(text.find("T0") == std::string::npos);
      }
    }
    CHECK(heading_line() == heading);
  }
  CHECK(between);
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(8));
  }
  CHECK(!shift());  // settled on a whole row
}

// Live View's columns each scroll by themselves: every track's column is a
// plane of its own with its own offset, and the headings stay put.
TEST(terminal_ui_smooth_scroll_moves_live_view_pattern_columns_each_by_itself) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  for (int i = 0; i < 6 && f.terminal.info().focus != "pattern-editor"; i++) f.otherWindow();
  CHECK(f.terminal.info().focus == "pattern-editor");
  auto heading_line = [&]() {
    for (size_t y = 0; y < 30; y++) {
      if (f.line(y).find("Pizzicato") != std::string::npos) return static_cast<int>(y);
    }
    return -1;
  };
  int heading = heading_line();
  CHECK(heading >= 0);
  auto shifted = [&]() {
    size_t count = 0;
    for (const auto & layer : f.terminal.info().backdrops) {
      if (!layer.scroll || layer.scroll->shift_rows <= 0 || layer.scroll->cols <= 60) continue;
      CHECK(layer.scroll->shift_rows < 1.0);
      std::string text;
      for (int r = 0; r < layer.scroll->cells.rows(); r++) {
        for (int c = 0; c < layer.scroll->cells.cols(); c++) text += layer.scroll->cells.at(r, c).text;
      }
      CHECK(text.find("Pizzicato") == std::string::npos);
      count++;
    }
    return count;
  };
  size_t most = 0;
  for (int i = 0; i < 150; i++) {
    f.press(cellui::Key::Down);
    f.pass(std::chrono::milliseconds(8));
    most = std::max(most, shifted());
    CHECK(heading_line() == heading);
  }
  CHECK(most > 1); // a plane per column
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(8));
  }
  CHECK(shifted() == 0); // settled on whole rows
}

// Switching from Live View to Arrangement view, on a display that scrolls
// smoothly, still shows the pattern editor's rows.
TEST(terminal_ui_smooth_scroll_pattern_editor_rows_show_after_leaving_live_view) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  for (int i = 0; i < 5; i++) {
    f.step();
  }
  f.press(cellui::Key::Tab);
  for (int i = 0; i < 5; i++) {
    f.press(cellui::Key::Down);
    f.step();
  }
  bool rows = false;
  for (size_t y = 0; y < 40; y++) {
    if (f.line(y).find("----") != std::string::npos) rows = true;
  }
  CHECK(rows);
}

// Live View's column planes show through each other: every track's column of
// rows is on screen at once.
TEST(terminal_ui_smooth_scroll_live_view_columns_do_not_blank_each_other) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  for (int i = 0; i < 5; i++) {
    f.step();
  }
  // Tracks show rows once a clip is selected on them: step the cursor onto a few.
  f.otherWindow();
  for (int track = 0; track < 4; track++) {
    f.press(cellui::Key::Down);
    for (int i = 0; i < 12; i++) f.press(cellui::Key::Right);
    f.step();
  }
  size_t widest = 0;
  for (size_t y = 0; y < 40; y++) {
    auto line = f.line(y);
    size_t count = 0;
    for (auto at = line.find("----"); at != std::string::npos; at = line.find("----", at + 1)) count++;
    widest = std::max(widest, count);
  }
  CHECK(widest >= 2);
}

// Live View's column lines are bands that hold still while the rows scroll
// under them: past the margin the band stays on one row and the rows move.
TEST(terminal_ui_smooth_scroll_live_view_line_band_holds_still_while_the_rows_scroll) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setReducedMotion(false);
  for (int i = 0; i < 6 && f.terminal.info().focus != "pattern-editor"; i++) f.otherWindow();
  CHECK(f.terminal.info().focus == "pattern-editor");
  auto first_band_row = [&]() -> std::optional<double> {
    for (const auto & layer : f.terminal.info().backdrops) {
      if (layer.scroll && layer.scroll->cols > 60 && layer.scroll->band) return layer.scroll->band->row;
    }
    return std::nullopt;
  };
  for (int i = 0; i < 30; i++) {
    f.press(cellui::Key::Down);
    f.ui->step();
  }
  for (int i = 0; i < 100; i++) {
    f.pass(std::chrono::milliseconds(8));
  }
  auto settled = first_band_row();
  CHECK(settled.has_value());
  bool moved = false;
  for (int i = 0; i < 20; i++) {
    f.press(cellui::Key::Down);
    for (int k = 0; k < 6; k++) {
      f.pass(std::chrono::milliseconds(8));
      if (auto band = first_band_row()) CHECK(band == settled);
      for (const auto & layer : f.terminal.info().backdrops) {
        if (layer.scroll && layer.scroll->cols > 60 && layer.scroll->shift_rows > 0) moved = true;
      }
    }
  }
  CHECK(moved);
}

// The arrangement grid has time running to the right: a bar ruler and the
// locators over one row per track, each named at the left.
TEST(terminal_ui_arrangement_grid_shows_bars_to_the_right_of_the_track_names) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  CHECK(f.line(1).find("1   5   9") != std::string::npos); // the ruler
  CHECK(f.line(3).find("T0") != std::string::npos);        // the first track's name
  CHECK(f.line(1).find("Spectrum") != std::string::npos);  // the scopes have title bars
  CHECK(f.text().find("DirAC") != std::string::npos);
}

// A cursor shows only while the window has the focus, in the outline, the clip
// grid and the pattern editor alike; the columns' lines hold on to nothing but
// a playhead; an editor without the focus shows none.
TEST(terminal_ui_cursors_are_hidden_while_the_window_is_not_focused) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
  for (int i = 0; i < 5; i++) f.ui->step();
  auto bands = [&](bool wide) { // layers with a band: the columns' lines (wide) or any other
    size_t count = 0;
    for (const auto & layer : f.terminal.info().backdrops) {
      if (!layer.scroll || !layer.scroll->band) continue;
      if ((layer.scroll->cols > 60) == wide) count++;
    }
    return count;
  };
  auto cells = [&]() {
    std::vector<std::string> out;
    const auto & frame = f.terminal.frame();
    for (int r = 0; r < frame.rows(); r++) {
      for (int c = 0; c < frame.cols(); c++) {
        const auto & cell = frame.at(r, c);
        out.push_back(cell.bg ? std::to_string(cell.bg->getRed()) + "," + std::to_string(cell.bg->getGreen()) + "," + std::to_string(cell.bg->getBlue()) : std::string("-"));
      }
    }
    return out;
  };
  auto settle = [&]() {
    for (int i = 0; i < 12; i++) {
      f.pass(std::chrono::milliseconds(8));
    }
  };
  settle();
  auto focused_cells = cells();
  CHECK(bands(true) == 0); // the clip grid has the focus: the editor's columns show no cursor line
  f.terminal.pushWindowFocus(false);
  settle();
  CHECK(bands(true) == 0); // no track plays: only cursors were shown
  CHECK(cells() != focused_cells);
  f.terminal.pushWindowFocus(true);
  settle();
  CHECK(bands(true) == 0);
  CHECK(cells() == focused_cells);
}

// The arrangement grid's cursor cell is hidden too; its playing row stays.
TEST(terminal_ui_arrangement_grid_cursor_is_hidden_while_the_window_is_not_focused) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  for (int i = 0; i < 5; i++) f.ui->step();
  auto grid_cells = [&]() {
    std::vector<std::string> out;
    for (auto & plane : planesNamed(f.terminal.info().planes, "arrangement-grid")) {
      if (!plane.visible) continue;
      const auto & frame = f.terminal.frame();
      for (int r = plane.y; r < plane.y + plane.rows; r++) {
        for (int c = plane.x; c < plane.x + plane.cols; c++) {
          const auto & cell = frame.at(r, c);
          out.push_back(cell.bg ? std::to_string(cell.bg->getRed()) + "," + std::to_string(cell.bg->getGreen()) + "," + std::to_string(cell.bg->getBlue()) : std::string("-"));
        }
      }
    }
    return out;
  };
  auto settle = [&]() {
    for (int i = 0; i < 12; i++) {
      f.pass(std::chrono::milliseconds(8));
    }
  };
  settle();
  auto focused_cells = grid_cells();
  CHECK(!focused_cells.empty());
  f.terminal.pushWindowFocus(false);
  settle();
  CHECK(grid_cells() != focused_cells);
  f.terminal.pushWindowFocus(true);
  settle();
  CHECK(grid_cells() == focused_cells);
}

namespace {

// The bands over the planes of a smooth display: the cursor row's (and the
// playheads') strips are wide, the cursor cell's is narrower than the editor.
struct BandCount {
  size_t wide = 0, narrow = 0, bordered = 0;
};
BandCount countBands(UIFixture & f) {
  BandCount count;
  for (const auto & layer : f.terminal.info().backdrops) {
    if (!layer.scroll || !layer.scroll->band) continue;
    (layer.scroll->band->cols > 60 ? count.wide : count.narrow)++;
    if (layer.scroll->band->border_px > 0) count.bordered++;
  }
  return count;
}

std::set<std::string> backgrounds(UIFixture & f) {
  std::set<std::string> out;
  const auto & frame = f.terminal.frame();
  for (int r = 0; r < frame.rows(); r++) {
    for (int c = 0; c < frame.cols(); c++) {
      const auto & cell = frame.at(r, c);
      if (cell.bg) out.insert(std::to_string(cell.bg->getRed()) + "," + std::to_string(cell.bg->getGreen()) + "," + std::to_string(cell.bg->getBlue()));
    }
  }
  return out;
}

} // namespace

// On a smooth display the cursor is four bands over the rows, a line, the
// border of the note and the field under it inverted and given its hue, which hold still while
// the rows scroll; none shows while the window is not focused.
TEST(terminal_ui_smooth_pattern_editor_cursor_is_a_band_over_the_rows) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, display);
  f.otherWindow();
  for (int i = 0; i < 5; i++) f.ui->step();
  auto count = countBands(f);
  CHECK(count.wide == 1);
  CHECK(count.narrow == 3); // the border, and the field: an inverting band and the hue over it
  CHECK(count.bordered == 1);
  f.terminal.pushWindowFocus(false);
  for (int i = 0; i < 5; i++) f.ui->step();
  count = countBands(f);
  CHECK(count.wide == 0);
  CHECK(count.narrow == 0);
  CHECK(count.bordered == 0);
  f.terminal.pushWindowFocus(true);
  for (int i = 0; i < 5; i++) f.ui->step();
  count = countBands(f);
  CHECK(count.wide == 1);
  CHECK(count.narrow == 3); // the border, and the field: an inverting band and the hue over it
  CHECK(count.bordered == 1);
}

// The selection is drawn in the rows, so it scrolls with them; the cursor is
// not (there is no highlight in the rows without a mark).
TEST(terminal_ui_smooth_pattern_editor_selection_stays_in_the_rows) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, display);
  f.otherWindow();
  f.press(Key::Down);
  auto without = backgrounds(f);
  f.press(' ', cellui::kModCtrl);
  f.press(Key::Down);
  f.press(Key::Down);
  auto with = backgrounds(f);
  bool new_colour = false;
  for (const auto & colour : with) new_colour = new_colour || !without.count(colour);
  CHECK(new_colour);
}


// In Arrangement view an editor that is not the focus shows no cursor: the cursor row
// looks like the other bar-start row until the editor has the focus.
TEST(terminal_ui_arrangement_pattern_editor_shows_no_cursor_without_the_focus) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  for (int i = 0; i < 3; i++) f.ui->step();
  auto row_of = [&](const std::string & number) {
    auto lines = f.lines();
    for (size_t r = 0; r < lines.size(); r++) {
      if (lines[r].rfind(" " + number + " ", 0) == 0) return static_cast<int>(r);
    }
    return -1;
  };
  int first = row_of("00"), second = row_of("04");
  CHECK(first >= 0 && second > first);
  auto bg = [&](int row) { return f.terminal.frame().at(row, 10).bg; };
  CHECK(bg(first) == bg(second));
  f.otherWindow();
  CHECK(bg(first) != bg(second));
}

// The cursor cell inverts what is under it: its band blends by difference.
TEST(terminal_ui_smooth_pattern_editor_cursor_cell_band_inverts) {
  cellui::DisplayInfo display;
  display.smooth_scroll = true;
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, display);
  f.otherWindow();
  for (int i = 0; i < 3; i++) f.ui->step();
  size_t inverting = 0;
  for (const auto & layer : f.terminal.info().backdrops) {
    if (layer.scroll && layer.scroll->band && layer.scroll->band->blend == cellui::BlendMode::DIFFERENCE) inverting++;
  }
  CHECK(inverting == 1);
}

// A locator's name is placed by the plane, so a wide character takes two
// columns and the next locator's mark stays where its bar is.
TEST(terminal_ui_arrangement_grid_locator_names_may_be_wide) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "locators");
    song.setLocator(0, "歌歌");
    song.setLocator(4 * 8, "Chorus");
  }
  f.step();
  f.step();
  // Bars are one column each: the second locator's mark is as many columns on as bars away.
  auto row = f.line(2);
  auto first = row.find("›歌歌");
  CHECK(first != std::string::npos);
  CHECK(row.find("›Chorus") != std::string::npos);
  // The wide characters take two columns each, so the gap to the second mark is still its bar's distance.
  auto second = row.find("›Chorus");
  auto between = row.substr(first, second - first);
  CHECK(cellui::utf8::displayWidth(between) == f.controller->getSong().getArrangementBars().barIndex(4 * 8));
}

namespace {

// One analysis as the visualization thread gives it: a spectrum and a DirAC grid (empty: none).
struct ScopeReading {
  std::vector<float> fft;
  float bin_hz = 0.0f;
  bool has_grid = false;
  std::array<float, DiracAnalyzer::kGridSize> grid{};
  std::array<float, DiracAnalyzer::kNumBands> diffuse{};
};

// The readings go to the sinks, which draw on a slot of their own (cells where the display has no pictures).
template <class F>
void deliverScopes(F & f, const ScopeReading & ev) {
  if (auto spectrum = f.ui->spectrumSink(); spectrum && !ev.fft.empty()) spectrum->fft(ev.fft, ev.bin_hz);
  if (auto dirac = f.ui->diracSink(); dirac && ev.has_grid) dirac->grid(ev.grid, ev.diffuse);
}

}  // namespace

TEST(a_scope_result_with_a_spectrum_is_drawn) {
  DriverUI f("", UI::View::ARRANGEMENT);
  auto blank = f.text();
  ScopeReading ev;
  ev.fft.assign(512, -6.0f);
  ev.bin_hz = 50.0f;
  deliverScopes(f, ev);
  f.step();
  CHECK(f.text() != blank);
}

namespace {

// A scope result: a spectrum and a DirAC grid, both scaled by `level` (0: nothing), with a little jitter.
ScopeReading scopeResult(float level, int jitter) {
  ScopeReading ev;
  float db = level > 0.0f ? -6.0f + 20.0f * std::log10(level) : -100.0f;
  ev.fft.assign(512, db + 0.01f * static_cast<float>(jitter % 3));
  ev.bin_hz = 50.0f;
  ev.grid[10] = 100.0f * level * (1.0f + 0.01f * static_cast<float>(jitter % 3));
  ev.has_grid = true;
  return ev;
}

} // namespace

TEST(scopes_pause_independently_on_hover_at_low_quality_and_entirely_at_minimal_quality) {
  UIFixture f("", UI::View::ARRANGEMENT);
  f.ui->setQualityPin(cellui::QualityLevel::LOW);
  f.ui->step();
  CHECK(f.text().find("Spectrum - Paused") != std::string::npos);
  CHECK(f.text().find("DirAC - Paused") != std::string::npos);
  // Arrangement scope band on the 120-column test display.
  f.terminal.pushMotion(3, 43);
  f.ui->step();
  CHECK(f.text().find("Spectrum - Paused") == std::string::npos);
  CHECK(f.text().find("DirAC - Paused") != std::string::npos);
  auto empty = f.text();
  deliverScopes(f, scopeResult(1.0f, 0));
  f.ui->step();
  CHECK(f.text() != empty);
  f.terminal.pushMotion(3, 80);
  f.ui->step();
  CHECK(f.text().find("Spectrum - Paused") != std::string::npos);
  CHECK(f.text().find("DirAC - Paused") == std::string::npos);
  f.terminal.push(cellui::BackendEvent::makePointerLeave());
  f.ui->step();
  CHECK(f.text().find("Spectrum - Paused") != std::string::npos);
  CHECK(f.text().find("DirAC - Paused") != std::string::npos);
  f.terminal.pushMotion(3, 80);
  f.ui->step();
  CHECK(f.text().find("DirAC - Paused") == std::string::npos);
  f.ui->setQualityPin(cellui::QualityLevel::MINIMAL);
  f.ui->step();
  f.terminal.pushMotion(3, 43);
  f.ui->step();
  CHECK(f.text().find("Spectrum - Paused") != std::string::npos);
  CHECK(f.text().find("DirAC - Paused") != std::string::npos);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->step();
  CHECK(f.text().find("Paused") == std::string::npos);
  f.terminal.push(cellui::BackendEvent::makePointerLeave());
  f.ui->step();
  CHECK(f.text().find("Paused") == std::string::npos);
}

TEST(slow_graphical_cadence_does_not_pause_full_quality_scopes) {
  UIFixture f("", UI::View::ARRANGEMENT);
  cellui::LinkStatus status;
  status.cadence = cellui::graphicalCadence(30, cellui::RefreshSource::MODE);
  status.quality_level = cellui::QualityLevel::FULL;
  f.terminal.setLinkStatus(status);
  f.ui->setCadencePin(7);
  f.ui->step();
  CHECK(f.terminal.linkStatus().cadence.physical_swap_interval == 4);
  CHECK(f.text().find("Spectrum - Paused") == std::string::npos);
  CHECK(f.text().find("DirAC - Paused") == std::string::npos);
  f.ui->setQualityPin(cellui::QualityLevel::LOW);
  f.ui->step();
  CHECK(f.text().find("Spectrum - Paused") != std::string::npos);
  CHECK(f.text().find("DirAC - Paused") != std::string::npos);
  CHECK(f.terminal.linkStatus().cadence.requested_divisor == 7);
}

// Once the sound has died to nothing the scopes paint their empty state once and then ask for no frames,
// whatever the analysers' remnants wobble by; a sound returning draws again.
TEST(scopes_that_have_gone_silent_paint_once_and_then_ask_for_no_frames) {
  UIFixture f("", UI::View::ARRANGEMENT);
  for (int i = 0; i < 20; i++) {
    deliverScopes(f, scopeResult(1.0f, i));
    f.ui->step();
  }
  auto loud = f.text();
  // The decay ends far under the display floors: the empty state is painted.
  deliverScopes(f, scopeResult(1e-7f, 0));
  f.ui->step();
  CHECK(f.text() != loud);

  // From here on, what asks for a frame is counted.
  size_t asked = 0;
  f.terminal.setFrameHandler([&](int64_t) { asked++; });
  // Drain both stages: the picture-slot requester is consumed on a turn
  // after the backend's frame gate has already run.
  f.terminal.eventLoop().iterate(false);
  f.terminal.eventLoop().iterate(false);
  CHECK(!f.terminal.nextDeadline());
  asked = 0;
  for (int i = 0; i < 100; i++) {
    deliverScopes(f, scopeResult(1e-7f * static_cast<float>(1 + i % 5), i));
    f.terminal.eventLoop().iterate(false);
  }
  CHECK(asked == 0);

  // A sound returning asks again.
  deliverScopes(f, scopeResult(1.0f, 0));
  // The sinks publish from the calling thread here; the requester's wake and its answer are two turns.
  f.terminal.eventLoop().iterate(false);
  f.terminal.eventLoop().iterate(false);
  CHECK(asked == 1);
}

// Where the display has pictures the visualization thread draws the meter itself and publishes it: it shows with
// no result event delivered to the UI thread.
TEST(the_channel_meter_is_drawn_by_the_visualization_thread_and_shown_without_a_result_event) {
  cellui::DisplayInfo display;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  UIFixture f("", UI::View::ARRANGEMENT, display);
  auto sink = f.ui->meterSink();
  CHECK(sink && sink->takesMeter());
  auto pictures = [&] {
    size_t n = 0;
    for (auto & p : f.terminal.images()) if (!p.image->stretched()) n++;
    return n;
  };
  size_t before = pictures();
  std::thread viz([&] { for (int i = 0; i < 5; i++) sink->levels({0.5f, 0.25f, 0.5f, 0.25f}, "M4A"); });
  viz.join();
  f.terminal.eventLoop().iterate(false);  // the frame the publish asked for
  f.ui->step();
  CHECK(pictures() == before + 1);
}

// The visualization thread draws while the UI thread runs frames and the view changes (meant for ThreadSanitizer too).
TEST(the_channel_meter_is_drawn_on_another_thread_while_the_ui_runs_frames_and_changes_view) {
  cellui::DisplayInfo display;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  UIFixture f("", UI::View::ARRANGEMENT, display);
  auto sink = f.ui->meterSink();
  std::atomic<bool> stop{false};
  std::thread viz([&] {
    float level = 0.1f;
    while (!stop.load()) {
      level = level > 0.9f ? 0.1f : level + 0.05f;
      sink->levels({level, 0.5f * level, level, 0.25f}, "M4A");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  for (int i = 0; i < 40; i++) {
    f.terminal.eventLoop().iterate(false);
    f.ui->step();
    if (i % 10 == 9) f.press(Key::Tab);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  stop = true;
  viz.join();
  CHECK(static_cast<MeterSlotSink &>(*sink).drawn() > 0);
}

TEST(the_channel_meter_slot_shows_nothing_in_live_view_and_after_a_cleared_hold) {
  cellui::DisplayInfo display;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  UIFixture f("", UI::View::ARRANGEMENT, display);
  auto & sink = static_cast<MeterSlotSink &>(*f.ui->meterSink());
  // Identify the picture published by the meter slot, not static chart
  // or dial images that may be recreated when the layout changes.
  std::vector<uint64_t> before;
  for (const auto & p : f.terminal.images()) before.push_back(p.key);
  sink.levels({0.5f, 0.25f}, "MA");
  f.ui->step();
  std::vector<uint64_t> added;
  const int meter_col = f.terminal.cols() - static_cast<int>(ChannelLevels::kMaxChannels / 2);
  for (const auto & p : f.terminal.images()) {
    if (!p.image->stretched() && p.row == 2 && p.col == meter_col &&
        std::find(before.begin(), before.end(), p.key) == before.end())
      added.push_back(p.key);
  }
  CHECK(added.size() == 1);
  if (added.size() != 1) return;
  const auto meter_key = added.front();
  auto shows_meter = [&] {
    return std::any_of(f.terminal.images().begin(), f.terminal.images().end(),
                       [&](const auto & p) { return p.key == meter_key; });
  };
  CHECK(shows_meter());
  const auto drawn = sink.drawn();
  f.execute("live-view"); // The meter is not on screen.
  f.ui->step();
  CHECK(!shows_meter());
  sink.levels({0.5f, 0.25f}, "MA");  // a writer that was late: refused, not kept
  f.ui->step();
  CHECK(!shows_meter() && sink.drawn() == drawn);
  f.execute("arrangement-view"); // and back: nothing shows until the next publish
  f.ui->step();
  CHECK(!shows_meter());
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  sink.levels({0.5f, 0.25f}, "MA");
  f.ui->step();
  CHECK(shows_meter() && sink.drawn() == drawn + 1);
}

// A dialog's blurred backdrop over the meter pauses it: its picture stays, and the visualization thread draws no more
// until the dialog closes.
TEST(the_channel_meter_is_paused_under_a_dialogs_backdrop_and_resumes_after) {
  cellui::DisplayInfo display;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  UIFixture f("", UI::View::ARRANGEMENT, display);
  auto & sink = static_cast<MeterSlotSink &>(*f.ui->meterSink());
  sink.levels({0.5f, 0.25f}, "MA");
  f.ui->step();
  auto pictures = [&] {
    size_t n = 0;
    for (auto & p : f.terminal.images()) if (!p.image->stretched()) n++;
    return n;
  };
  const size_t shown = pictures();
  const uint64_t drawn = sink.drawn();
  f.inModal([&] {
    f.ui->step();  // the frame with the backdrop pauses the slot
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    sink.levels({0.9f, 0.9f}, "MA");
    CHECK(sink.drawn() == drawn);
    CHECK(pictures() >= shown);  // the picture is still there
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  f.ui->step();
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  sink.levels({0.9f, 0.9f}, "MA");
  CHECK(sink.drawn() == drawn + 1);
}

// A publish the slot refuses (paused between wanted() and publish()) is not a drawn reading: after the resume
// the meter shows the level it was given, with no further change in it.
TEST(the_channel_meter_redraws_after_a_refused_publish_once_the_slot_resumes) {
  cellui::StyleProvider styles;
  cellui::CellBuffer cells(10, 40);
  cellui::SurfacePlane root(cells, styles);
  root.setCellPixelSize(16, 8);
  cellui::ImageSlot slot(root, 0, 0, 2, 9);
  slot.setAllowed(true);
  root.refresh(); // the slot takes pictures from the frame after it was opened
  MeterSlotSink sink(slot.writer());
  sink.setLive(true);
  auto shown = [&] {
    root.refresh();
    CHECK(root.images().size() == 1);
    return root.images().empty() ? std::vector<uint32_t>{} : root.images()[0].image->pixels;
  };
  sink.levels({0.2f, 0.2f}, "MA");
  CHECK(sink.drawn() == 1);
  const auto before = shown();

  sink.setBeforePublishForTest([&] { slot.setPaused(true); });
  sink.levels({0.9f, 0.9f}, "MA");  // refused
  CHECK(sink.drawn() == 1);
  CHECK(shown() == before);
  sink.setBeforePublishForTest({});
  slot.setPaused(false);
  sink.levels({0.9f, 0.9f}, "MA");  // the same reading again
  CHECK(sink.drawn() == 2);
  CHECK(shown() != before);
}

// The app's provider is snapshotted as itself, so a writer may cast it to reach the tracker's colours; the copy
// does not follow later changes of the live one.
TEST(the_synth_style_provider_snapshots_as_itself_and_the_copy_never_changes) {
  StyleProvider live;
  auto snap = live.snapshot();
  auto * mine = dynamic_cast<const StyleProvider *>(snap.get());
  CHECK(mine != nullptr);
  const auto clip = mine ? mine->clip_playing_color : cellui::Color();
  live.applyTheme(Theme::light());
  CHECK(mine && mine->clip_playing_color == clip);
  CHECK(!(live.clip_playing_color == clip) || live.window_bg_color != mine->window_bg_color);
}

TEST(graphical_meter_direct_mode_retains_transient_until_the_next_picture) {
  cellui::StyleProvider styles;
  cellui::CellBuffer cells(5, 9);
  cellui::SurfacePlane root(cells, styles);
  root.setCellPixelSize(16, 8);
  cellui::ImageSlot slot(root, 0, 0, 5, 9);
  slot.setAllowed(true);
  root.refresh(); // the slot takes pictures from the frame after it was opened
  MeterSlotSink sink(slot.writer());
  sink.setLive(true);
  sink.setDirect(true);
  sink.levels({0.0f, 0.0f}, "MA"); // blank picture, awaiting composition
  CHECK(sink.drawn() == 1);
  sink.levels({1.0f, 0.0f}, "MA");
  sink.levels({0.0f, 0.0f}, "MA");
  CHECK(sink.drawn() == 1);
  root.refresh();
  CHECK(root.images().size() == 1);
  if (root.images().empty()) return;
  const auto blank = root.images()[0].image->pixels;
  sink.levels({0.0f, 0.0f}, "MA");
  root.refresh();
  CHECK(sink.drawn() == 2);
  CHECK(!root.images().empty() && root.images()[0].image->pixels != blank);
}

// A new theme is a new snapshot: the meter is drawn again in the new colours with no change in its level.
TEST(the_channel_meter_redraws_in_the_new_colours_after_a_theme_change) {
  cellui::StyleProvider styles;
  cellui::CellBuffer cells(10, 40);
  cellui::SurfacePlane root(cells, styles);
  root.setCellPixelSize(16, 8);
  cellui::ImageSlot slot(root, 0, 0, 2, 9);
  slot.setAllowed(true);
  root.refresh(); // the slot takes pictures from the frame after it was opened
  MeterSlotSink sink(slot.writer());
  sink.setLive(true);
  sink.levels({0.6f, 0.6f}, "MA");
  root.refresh();
  const uint32_t background = root.images()[0].image->pixels[0];  // a corner: the window's colour
  const int width = root.images()[0].image->width;
  uint64_t drawn = sink.drawn();
  styles.applyTheme(cellui::Theme::light());
  root.restyleSlots();
  root.refresh();
  sink.levels({0.6f, 0.6f}, "MA");
  CHECK(sink.drawn() > drawn);
  root.refresh();
  CHECK(root.images()[0].image->pixels[0] != background);
  drawn = sink.drawn();
  slot.setRect(0, 0, 2, 7);  // a new size, too
  root.refresh();
  sink.levels({0.6f, 0.6f}, "MA");
  CHECK(sink.drawn() > drawn);
  root.refresh();
  CHECK(root.images()[0].image->width < width);
}

// A display with no pictures keeps the meter in cells, which the sink draws and publishes on a cell slot.
TEST(the_channel_meter_stays_in_cells_where_the_display_has_no_pictures) {
  UIFixture f("", UI::View::ARRANGEMENT);
  auto sink = f.ui->meterSink();
  CHECK(sink && sink->takesMeter());
  f.ui->step();
  sink->levels({0.5f, 0.25f}, "MA");
  CHECK(static_cast<MeterSlotSink &>(*sink).drawn() > 0);
}

namespace {

cellui::DisplayInfo pictureDisplay() {
  cellui::DisplayInfo display;
  display.pictures = true;
  display.cell_px_height = 16;
  display.cell_px_width = 8;
  return display;
}

size_t placedPictures(UIFixture & f) {
  size_t n = 0;
  for (auto & p : f.terminal.images()) if (!p.image->stretched()) n++;
  return n;
}

// One frame composed: a picture a sink published is taken, and its writer is wanted again.
void consumeFrame(UIFixture & f) {
  f.terminal.eventLoop().iterate(false);
  f.ui->step();
}

// A spectrum of `count` bins at `db`, a ramp over the bins when `tilt` is non-zero.
std::vector<float> flatSpectrum(float db, float tilt = 0.0f, size_t count = 512) {
  std::vector<float> out(count, db);
  for (size_t i = 0; i < count; i++) out[i] += tilt * static_cast<float>(i) / static_cast<float>(count);
  return out;
}

} // namespace

// Where the display has pictures the visualization thread draws the spectrum itself and publishes it.
TEST(the_spectrum_is_drawn_by_the_visualization_thread_and_shown_without_a_result_event) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto sink = f.ui->spectrumSink();
  CHECK(sink && sink->takesSpectrum());
  auto & slot_sink = static_cast<SpectrumSlotSink &>(*sink);
  size_t before = placedPictures(f);
  std::thread viz([&] {
    sink->fft(flatSpectrum(-20.0f, -30.0f), 50.0f);
    sink->flush();
  });
  viz.join();
  f.terminal.eventLoop().iterate(false);
  f.ui->step();
  CHECK(placedPictures(f) == before + 1);
  CHECK(slot_sink.drawn() == 1);

  // The same analysis again, and one no value of which moved a pixel: nothing more is drawn.
  consumeFrame(f);
  sink->fft(flatSpectrum(-20.0f, -30.0f), 50.0f);
  sink->fft(flatSpectrum(-20.0f + 0.001f, -30.0f), 50.0f);
  CHECK(slot_sink.drawn() == 1);
  // A real change is drawn once the rate allows.
  consumeFrame(f);
  sink->fft(flatSpectrum(-40.0f, -30.0f), 50.0f);
  CHECK(slot_sink.drawn() == 2);
}

// Under the curve's range the empty curve is painted once, if something was shown before, and then left alone.
TEST(the_spectrum_slot_paints_silence_once_and_never_before_a_sound) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  sink.fft(flatSpectrum(-120.0f), 50.0f);
  CHECK(sink.drawn() == 0);
  consumeFrame(f);
  sink.fft(flatSpectrum(-10.0f), 50.0f);
  CHECK(sink.drawn() == 1);
  consumeFrame(f);
  sink.fft(flatSpectrum(-120.0f), 50.0f);
  CHECK(sink.drawn() == 2);
  for (int i = 0; i < 5; i++) {
    consumeFrame(f);
    sink.fft(flatSpectrum(-120.0f - static_cast<float>(i)), 50.0f);
  }
  CHECK(sink.drawn() == 2);
  consumeFrame(f);
  sink.fft(flatSpectrum(-10.0f), 50.0f);
  CHECK(sink.drawn() == 3);
}

// An analysis the rate holds back is drawn by the next block's flush, with no new analysis.
TEST(the_spectrum_slot_draws_a_held_back_analysis_on_the_next_flush) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  sink.fft(flatSpectrum(-10.0f), 50.0f);
  CHECK(sink.drawn() == 1);
  sink.fft(flatSpectrum(-50.0f), 50.0f);  // inside the gap
  CHECK(sink.drawn() == 1);
  CHECK(sink.pendingForTest());
  consumeFrame(f);
  sink.flush();
  CHECK(sink.drawn() == 2);
  CHECK(!sink.pendingForTest());
}

// A slot whose scopes are off screen takes nothing.
TEST(the_spectrum_slot_is_left_the_spectrum_and_follows_the_scopes_off_screen) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  sink.fft(flatSpectrum(-10.0f), 50.0f);
  f.ui->step();
  size_t shown = placedPictures(f);
  f.ui->step();
  CHECK(placedPictures(f) == shown);
  f.execute("toggle-scopes");  // off screen: the picture goes and a late writer is refused
  f.ui->step();
  size_t hidden = placedPictures(f);
  CHECK(hidden + 1 == shown);
  consumeFrame(f);
  const auto drawn = sink.drawn();
  sink.fft(flatSpectrum(-5.0f), 50.0f);
  CHECK(sink.drawn() == drawn);
  f.ui->step();
  CHECK(placedPictures(f) == hidden);
}

// Live View shows the spectrum in its left column: the slot moves there with it.
TEST(the_spectrum_slot_is_live_views_too) {
  UIFixture f("", UI::View::LIVE, pictureDisplay());
  auto & sink = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  f.ui->step();
  sink.fft(flatSpectrum(-10.0f), 50.0f);
  CHECK(sink.drawn() == 1);
  f.press(Key::Tab);  // Arrangement view: the scope row is where the chart now lies
  f.ui->step();
  consumeFrame(f);
  sink.fft(flatSpectrum(-30.0f), 50.0f);
  CHECK(sink.drawn() == 2);
}

// A dialog's backdrop pauses the spectrum; closing it redraws the latest analysis once.
TEST(the_spectrum_is_paused_under_a_dialogs_backdrop_and_redrawn_after) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  sink.fft(flatSpectrum(-10.0f), 50.0f);
  f.ui->step();
  const auto drawn = sink.drawn();
  f.inModal([&] {
    f.ui->step();
    consumeFrame(f);
    sink.fft(flatSpectrum(-60.0f), 50.0f);
    CHECK(sink.drawn() == drawn);
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  f.ui->step();
  consumeFrame(f);
  sink.flush();  // the resume is a new generation: what is shown is redrawn
  CHECK(sink.drawn() == drawn + 1);
}

TEST(the_spectrum_is_drawn_on_another_thread_while_the_ui_runs_frames_and_changes_view) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto sink = f.ui->spectrumSink();
  std::atomic<bool> stop{false};
  std::thread viz([&] {
    float level = -60.0f;
    while (!stop.load()) {
      level = level > -10.0f ? -60.0f : level + 5.0f;
      sink->fft(flatSpectrum(level, -20.0f), 50.0f);
      sink->flush();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  for (int i = 0; i < 40; i++) {
    f.terminal.eventLoop().iterate(false);
    f.ui->step();
    if (i % 10 == 9) f.press(Key::Tab);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  stop = true;
  viz.join();
  CHECK(static_cast<SpectrumSlotSink &>(*sink).drawn() > 0);
}

TEST(the_spectrum_stays_in_cells_where_the_display_has_no_pictures) {
  UIFixture f("", UI::View::ARRANGEMENT);
  auto sink = f.ui->spectrumSink();
  CHECK(sink && sink->takesSpectrum());
  f.ui->step();
  sink->fft(flatSpectrum(-10.0f), 50.0f);
  CHECK(static_cast<SpectrumSlotSink &>(*sink).drawn() > 0);
}

namespace {

// A block of a sine at `level`: long enough to fill the waveform's window at once.
std::vector<float> toneBlock(float level) {
  std::vector<float> block(4096);
  for (size_t i = 0; i < block.size(); i++) block[i] = level * std::sin(static_cast<float>(i) * 0.05f);
  return block;
}

}  // namespace

// A narrower or shorter screen has fewer scopes, never ones squeezing the grid or the outline away.
TEST(each_scope_shows_only_where_there_is_room_for_it) {
  auto shown = [](DriverUI & f, int rows, int cols) {
    f.resize(rows, cols);
    std::string names;
    for (const char * name : {"Level", "Spectrum", "DirAC", "Waveform"}) {
      if (f.text().find(std::string(" ") + name) != std::string::npos) names += name[0];
    }
    return names;
  };
  DriverUI arrangement(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  CHECK(shown(arrangement, 40, 200) == "LSDW");
  CHECK(shown(arrangement, 40, 130) == "LSD");
  CHECK(shown(arrangement, 40, 100) == "LS");
  CHECK(shown(arrangement, 40, 70) == "L");
  CHECK(shown(arrangement, 40, 45) == "");
  CHECK(shown(arrangement, 40, 200) == "LSDW");
  arrangement.execute("toggle-scopes");
  CHECK(shown(arrangement, 40, 200) == "");

  DriverUI live(fixture("center_note.xml"), UI::View::LIVE);
  CHECK(shown(live, 50, 120) == "SDW");
  CHECK(shown(live, 40, 120) == "SD");
  CHECK(shown(live, 30, 120) == "S");
  CHECK(shown(live, 28, 120) == "");
}

TEST(the_waveform_is_drawn_while_it_sounds_and_silence_once) {
  for (bool pictures : {true, false}) {
    UIFixture f("", UI::View::ARRANGEMENT, pictures ? pictureDisplay() : cellui::DisplayInfo{});
    auto & sink = static_cast<WaveformSlotSink &>(*f.ui->waveformSink());
    sink.samples(toneBlock(0.5f), 44100);
    CHECK(sink.drawn() == 0);  // no room for it yet
    f.terminal.resize(40, 200);
    f.ui->step();
    const std::vector<float> silence(4096, 0.0f);
    sink.samples(silence, 44100);
    CHECK(sink.drawn() == 0);  // never before a sound
    sink.samples(toneBlock(0.5f), 44100);
    CHECK(sink.drawn() == 1);
    consumeFrame(f);
    sink.samples(toneBlock(0.5f), 44100);  // the same picture
    CHECK(sink.drawn() == 1);
    sink.samples(toneBlock(0.9f), 44100);
    CHECK(sink.drawn() == 2);
    for (int i = 0; i < 5; i++) {
      consumeFrame(f);
      sink.samples(silence, 44100);
    }
    CHECK(sink.drawn() == 3);
    f.execute("toggle-scopes");
    consumeFrame(f);
    sink.samples(toneBlock(0.5f), 44100);
    CHECK(sink.drawn() == 3);
  }
}

namespace {

// A DirAC grid with one hot cell at `cell` of height `level`, and no diffuse energy.
std::array<float, DiracAnalyzer::kGridSize> hotCell(size_t cell, float level) {
  std::array<float, DiracAnalyzer::kGridSize> grid{};
  grid[cell] = level;
  return grid;
}

const std::array<float, DiracAnalyzer::kNumBands> kNoDiffuse{};

} // namespace

TEST(both_scopes_remain_live_without_hover_at_economy_and_reduced_quality) {
  for (auto display : {cellui::DisplayInfo{}, pictureDisplay()}) {
    for (auto quality : {cellui::QualityLevel::ECONOMY, cellui::QualityLevel::REDUCED}) {
      UIFixture f("", UI::View::ARRANGEMENT, display);
      f.ui->setQualityPin(quality);
      f.ui->step();
      CHECK(f.text().find("Spectrum - Paused") == std::string::npos);
      CHECK(f.text().find("DirAC - Paused") == std::string::npos);
      auto & spectrum = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
      auto & heatmap = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
      spectrum.fft(flatSpectrum(-10.0f), 50.0f);
      heatmap.grid(hotCell(100, 50.0f), kNoDiffuse);
      CHECK(spectrum.drawn() == 1 && heatmap.drawn() == 1);
    }
  }
}

TEST(scope_paint_limits_keep_pending_analysis_and_recovery_flushes_it) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & spectrum = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  auto & heatmap = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  spectrum.fft(flatSpectrum(-10.0f), 50.0f);
  heatmap.grid(hotCell(100, 50.0f), kNoDiffuse);
  consumeFrame(f);
  CHECK(spectrum.drawn() == 1 && heatmap.drawn() == 1);
  // Use a long interval so this check does not depend on test machine speed.
  spectrum.setUpdatePeriod(std::chrono::hours(1));
  heatmap.setUpdatePeriod(std::chrono::hours(1));
  spectrum.fft(flatSpectrum(-50.0f), 50.0f);
  heatmap.grid(hotCell(200, 50.0f), kNoDiffuse);
  spectrum.flush();
  heatmap.flush();
  CHECK(spectrum.drawn() == 1 && heatmap.drawn() == 1);
  CHECK(spectrum.pendingForTest() && heatmap.pendingForTest());
  spectrum.fft(flatSpectrum(-30.0f), 50.0f);
  heatmap.grid(hotCell(300, 50.0f), kNoDiffuse);
  spectrum.setUpdatePeriod(std::chrono::milliseconds(0));
  heatmap.setUpdatePeriod(std::chrono::milliseconds(0));
  spectrum.flush();
  heatmap.flush();
  CHECK(spectrum.drawn() == 2 && heatmap.drawn() == 2);
  CHECK(!spectrum.pendingForTest() && !heatmap.pendingForTest());
}

TEST(picture_scope_writers_obey_hover_and_the_meter_stays_graphical) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & spectrum = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  auto & heatmap = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  auto & meter = static_cast<MeterSlotSink &>(*f.ui->meterSink());
  f.ui->setQualityPin(cellui::QualityLevel::LOW);
  f.ui->step();
  spectrum.fft(flatSpectrum(-10.0f), 50.0f);
  heatmap.grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(spectrum.drawn() == 0 && heatmap.drawn() == 0);
  f.terminal.pushMotion(3, 43);
  f.ui->step();
  consumeFrame(f);
  spectrum.fft(flatSpectrum(-10.0f), 50.0f);
  heatmap.grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(spectrum.drawn() == 1 && heatmap.drawn() == 0);
  f.terminal.pushMotion(3, 80);
  f.ui->step();
  consumeFrame(f);
  spectrum.fft(flatSpectrum(-50.0f), 50.0f);
  heatmap.grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(spectrum.drawn() == 1 && heatmap.drawn() == 1);
  f.terminal.push(cellui::BackendEvent::makePointerLeave());
  f.ui->step();
  consumeFrame(f);
  spectrum.fft(flatSpectrum(-30.0f), 50.0f);
  heatmap.grid(hotCell(100, 100.0f), kNoDiffuse);
  CHECK(spectrum.drawn() == 1 && heatmap.drawn() == 1);
  // Every quality, including recovery, must retain the meter's picture slot.
  const int meter_col = f.terminal.cols() - static_cast<int>(ChannelLevels::kMaxChannels / 2);
  auto meterPicture = [&]() -> const cellui::ImagePlacement * {
    for (const auto & p : f.terminal.images())
      if (!p.image->stretched() && p.row == 2 && p.col == meter_col) return &p;
    return nullptr;
  };
  for (auto quality : {cellui::QualityLevel::FULL, cellui::QualityLevel::ECONOMY, cellui::QualityLevel::REDUCED,
                       cellui::QualityLevel::LOW, cellui::QualityLevel::MINIMAL, cellui::QualityLevel::FULL}) {
    f.ui->setQualityPin(quality);
    consumeFrame(f);
    const auto before = meter.drawn();
    meter.levels({1.0f, 0.5f}, "MA");
    consumeFrame(f);
    CHECK(meter.drawn() > before);
    CHECK(meterPicture() != nullptr);
    CHECK(f.terminal.frame().at(2, meter_col).image != 0);
  }

}

TEST(graphical_track_meters_keep_pictures_in_the_clip_grid_and_pattern_header) {
  UIFixture f(fixture("center_note.xml"), UI::View::LIVE, pictureDisplay());
  // Make both the ClipGrid's Main/Direction rows and the pattern heading visible.
  f.terminal.resize(70, 120);
  f.ui->step();
  f.ui->setQualityPin(cellui::QualityLevel::MINIMAL);
  f.ui->step();
  std::set<uint64_t> quiet;
  for (const auto & p : f.terminal.images()) quiet.insert(p.key);
  const int track = f.controller->getSong().getPlayableTrackIds().front();
  auto info = f.controller->getPlaybackInfo();
  info.setTrackInfo({{track, TrackInfo(true, false, 1.0f)}});
  f.controller->setPlaybackInfo(info);
  f.ui->step();
  auto metersArePictures = [&] {
    bool heading = false, clip = false;
    for (const auto & p : f.terminal.images()) {
      if (quiet.contains(p.key) || p.image->stretched() || p.image->width != 8) continue;
      heading |= p.image->height == 16;
      clip |= p.image->height == 6 * 16;
    }
    return heading && clip;
  };
  CHECK(metersArePictures());
  for (auto quality : {cellui::QualityLevel::LOW, cellui::QualityLevel::REDUCED, cellui::QualityLevel::FULL}) {
    f.ui->setQualityPin(quality);
    f.ui->step();
    CHECK(metersArePictures());
  }
}

TEST(the_heatmap_is_drawn_by_the_visualization_thread_and_shown_without_a_result_event) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto sink = f.ui->diracSink();
  CHECK(sink && sink->takesGrid());
  auto & slot_sink = static_cast<HeatmapSlotSink &>(*sink);
  size_t before = placedPictures(f);
  std::thread viz([&] { sink->grid(hotCell(100, 50.0f), kNoDiffuse); });
  viz.join();
  f.terminal.eventLoop().iterate(false);
  f.ui->step();
  CHECK(placedPictures(f) == before + 1);
  CHECK(slot_sink.drawn() == 1);
  CHECK(slot_sink.lastGridBytes() == static_cast<size_t>(DiracAnalyzer::kGridSize) * 4 * sizeof(float));

  // The same grid again: the reference only decays and no cell moved enough. A cell that moves is drawn.
  consumeFrame(f);
  sink->grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(slot_sink.drawn() == 1);
  consumeFrame(f);
  auto moved = hotCell(100, 50.0f);
  moved[400] = 40.0f;
  sink->grid(moved, kNoDiffuse);
  CHECK(slot_sink.drawn() == 2);
}

// Under the display floor the empty grid is painted once, if something was shown before, and then left alone.
TEST(the_heatmap_slot_paints_the_empty_grid_once_and_never_before_a_sound) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  sink.grid(hotCell(100, 0.0f), kNoDiffuse);
  CHECK(sink.drawn() == 0);
  consumeFrame(f);
  sink.grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(sink.drawn() == 1);
  consumeFrame(f);
  sink.grid(hotCell(100, 0.0f), kNoDiffuse);
  CHECK(sink.drawn() == 2);
  for (int i = 0; i < 4; i++) {
    consumeFrame(f);
    sink.grid(hotCell(100, 1e-6f), kNoDiffuse);
  }
  CHECK(sink.drawn() == 2);
}

TEST(the_heatmap_slot_draws_a_held_back_grid_on_the_next_flush) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  sink.grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(sink.drawn() == 1);
  sink.grid(hotCell(900, 50.0f), kNoDiffuse);  // inside the gap
  CHECK(sink.drawn() == 1);
  CHECK(sink.pendingForTest());
  consumeFrame(f);
  sink.flush();
  CHECK(sink.drawn() == 2);
  CHECK(!sink.pendingForTest());
}

TEST(the_heatmap_slot_is_left_the_heatmap_and_follows_the_scopes_off_screen) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  sink.grid(hotCell(100, 50.0f), kNoDiffuse);
  f.ui->step();
  size_t shown = placedPictures(f);
  f.ui->step();
  CHECK(placedPictures(f) == shown);
  f.execute("toggle-scopes");
  f.ui->step();
  size_t hidden = placedPictures(f);
  CHECK(hidden < shown);
  consumeFrame(f);
  const auto drawn = sink.drawn();
  sink.grid(hotCell(300, 50.0f), kNoDiffuse);
  CHECK(sink.drawn() == drawn);
}

TEST(the_heatmap_slot_is_live_views_too) {
  UIFixture f("", UI::View::LIVE, pictureDisplay());
  auto & sink = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  f.ui->step();
  sink.grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(sink.drawn() == 1);
  f.press(Key::Tab);
  f.ui->step();
  consumeFrame(f);
  sink.grid(hotCell(500, 50.0f), kNoDiffuse);
  CHECK(sink.drawn() == 2);
}

TEST(the_heatmap_is_paused_under_a_dialogs_backdrop_and_redrawn_after) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & sink = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  sink.grid(hotCell(100, 50.0f), kNoDiffuse);
  f.ui->step();
  const auto drawn = sink.drawn();
  f.inModal([&] {
    f.ui->step();
    consumeFrame(f);
    sink.grid(hotCell(900, 50.0f), kNoDiffuse);
    CHECK(sink.drawn() == drawn);
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  f.ui->step();
  consumeFrame(f);
  sink.flush();
  CHECK(sink.drawn() == drawn + 1);
}

TEST(the_heatmap_is_drawn_on_another_thread_while_the_ui_runs_frames_and_changes_view) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto sink = f.ui->diracSink();
  std::atomic<bool> stop{false};
  std::thread viz([&] {
    size_t cell = 0;
    while (!stop.load()) {
      cell = (cell + 37) % DiracAnalyzer::kGridSize;
      sink->grid(hotCell(cell, 50.0f), kNoDiffuse);
      sink->flush();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  for (int i = 0; i < 40; i++) {
    f.terminal.eventLoop().iterate(false);
    f.ui->step();
    if (i % 10 == 9) f.press(Key::Tab);
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
  }
  stop = true;
  viz.join();
  CHECK(static_cast<HeatmapSlotSink &>(*sink).drawn() > 0);
}

TEST(the_heatmap_stays_in_cells_where_the_display_has_no_pictures) {
  UIFixture f("", UI::View::ARRANGEMENT);
  auto sink = f.ui->diracSink();
  CHECK(sink && sink->takesGrid());
  f.ui->step();
  sink->grid(hotCell(100, 50.0f), kNoDiffuse);
  CHECK(static_cast<HeatmapSlotSink &>(*sink).drawn() > 0);
}

// --- Dragging a clip in the clip grid (the window only) ---

namespace {

// A window: the pointer drags and Escape is a bare key; with `escape_as_meta`, a terminal.
cellui::DisplayInfo dragDisplay(bool drag_drop = true, bool escape_as_meta = false) {
  cellui::DisplayInfo display;
  display.drag_drop = drag_drop;
  display.escape_as_meta = escape_as_meta;
  display.precise_mouse = true;
  return display;
}

// demo3's clip grid: pitched tracks in columns 0-3, a percussion track in 4;
// slot `row` of column `column` is at screen row 2 + row, 17 cells per column.
int slotY(int row) { return 2 + row; }
int slotX(int column) { return kOutlineCols + 1 + 17 * column + 3; }

template <class F>
void putNoteClip(F & f, int column, int index) {
  auto & song = f.controller->getSong();
  auto track_id = song.getPlayableTrackIds()[static_cast<size_t>(column)];
  Clip clip(track_id);
  clip.getLeafPattern().setNote(0, 0, Note(60, 100));
  placeClipCopy(song, track_id, index, clip);
  f.ui->step();
}

bool hasClip(UIFixture & f, int column, int index) {
  auto & song = f.controller->getSong();
  auto clips = song.getClips(song.getPlayableTrackIds()[static_cast<size_t>(column)]);
  return index < static_cast<int>(clips.size()) && !clips[static_cast<size_t>(index)].isEmpty();
}

// Press on a slot, move to another, release there.
void dragClip(UIFixture & f, int from_column, int from_row, int to_column, int to_row, unsigned release_mods = 0) {
  f.terminal.pushMouse(slotY(from_row), slotX(from_column), cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(slotY(to_row), slotX(to_column));
  f.ui->step();
  f.terminal.pushMouse(slotY(to_row), slotX(to_column), cellui::Key::Button1, release_mods, cellui::Input::Kind::RELEASE);
  f.ui->step();
}

} // namespace

TEST(terminal_ui_clip_length_resizes_the_selected_slot_without_losing_content) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay(), cellui::KeymapProfile::DESKTOP);
  auto execute = [&f](const char * command) {
    f.press('P', kModCtrl | cellui::kModShift);
    f.type(command);
    f.press(Key::Enter);
  };
  auto & song = f.controller->getSong();
  int track = song.getPlayableTrackIds().front();
  Clip clip(track);
  clip.setName("Resize me");
  clip.setLength(13);
  clip.setLooping(false);
  clip.getLeafPattern().setNote(0, 0, Note(60, 100));
  clip.getLeafPattern().setNote(12, 0, Note(63, 100));
  placeClipCopy(song, track, 0, clip);
  placeClipCopy(song, track, 1, clip);
  const int first = 128, second = 160;
  placeClipInstance(song, track, first, 0);
  placeClipInstance(song, track, second, 0);
  song.setSceneTimeSignature(0, {3, 4});
  f.step();

  CHECK(f.focus() == "clip-grid");
  f.press(Key::Down, kModCtrl);
  CHECK(song.getClips(track)[0].getLength() == 6);
  CHECK(song.getClips(track)[1].getLength() == 13);
  CHECK(song.getClips(track)[0].getLeafPattern().getNote(12, 0).hasContent());
  CHECK(resolveInstanceAt(song, track, first + 6).clip_index == Arrangement::kNoInstance);
  CHECK(resolveInstanceAt(song, track, second + 6).clip_index == Arrangement::kNoInstance);
  execute("undo");
  CHECK(song.getClips(track)[0].getLength() == 13);
  execute("undo-redo");
  CHECK(song.getClips(track)[0].getLength() == 6);
  f.press(Key::Up, kModCtrl);
  CHECK(song.getClips(track)[0].getLength() == 12);

  auto edit_length = [&](const char * value, int finish) {
    f.inModal([&] {
      f.step();
      CHECK(f.text().find("Length (rows)") != std::string::npos);
      CHECK(f.text().find("1 bar") != std::string::npos);
      f.press(Key::Home);
      f.ctrl('k');
      f.type(value);
      f.press(finish);
    });
    f.execute("set-clip-length");
  };
  edit_length("16", Key::Enter);
  CHECK(song.getClips(track)[0].getLength() == 16);
  CHECK(f.focus() == "clip-grid");
  CHECK(resolveInstanceAt(song, track, second + 12).clip_index == 0);

  edit_length("0", Key::Enter);
  CHECK(song.getClips(track)[0].getLength() == 16);
  edit_length("24", Key::Escape);
  CHECK(song.getClips(track)[0].getLength() == 16);
}

TEST(terminal_ui_clip_properties_can_edit_the_selected_clip_without_launching) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  putNoteClip(f, 0, 1);
  auto & song = f.controller->getSong();
  const int track = song.getPlayableTrackIds().front();
  auto clip = song.getClips(track)[1];
  auto original_name = std::string(clip.getName());
  auto original_loop = clip.isLooping();
  auto click = [&](int x) {
    f.terminal.pushMouse(slotY(1), x, Key::Button1);
    f.terminal.pushMouse(slotY(1), x, Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
  };
  click(slotX(0) + 2); // clip body
  CHECK(!f.controller->getClipPlayer().clipInUse(track, 1));
  f.inModal([&] {
    f.ui->step();
    CHECK(f.text().find("Scene 2") != std::string::npos);
    f.press(Key::Home);
    f.ctrl('k');
    f.type("Variation");
    f.press(Key::Tab);
    f.press(Key::Tab);
    f.press(' ');
    f.press(Key::Enter);
  });
  f.execute("clip-properties");
  CHECK(clip.getName() == "Variation");
  CHECK(clip.isLooping() != original_loop);
  f.execute("undo");
  CHECK(clip.getName() == original_name);
  CHECK(clip.isLooping() == original_loop);

  click(slotX(0) - 2); // launch glyph
  CHECK(f.controller->getClipPlayer().clipInUse(track, 1));
}

TEST(terminal_ui_clip_properties_runs_the_chosen_clip_action) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  auto & song = f.controller->getSong();
  auto clip = song.getClips(song.getPlayableTrackIds().front())[0];
  clip.setLength(8);
  auto pattern = clip.getLeafPattern();
  Note delayed(60, 100);
  delayed.setDelay(192);
  pattern.setNote(0, 0, delayed);
  f.inModal([&] {
    f.ui->step();
    CHECK(f.text().find("Clip Properties") != std::string::npos);
    f.press(Key::Escape);
  });
  f.terminal.pushMouse(slotY(0), slotX(0), Key::Button3);
  f.ui->step();

  f.inModal([&] {
    for (int i = 0; i < 4; ++i) f.press(Key::Tab);
    f.press('q');
    f.press(Key::Enter);
  });
  f.execute("clip-properties");
  CHECK(pattern.getNote(1, 0).isNoteOn());
  CHECK(pattern.getNote(1, 0).getDelay() == 0);
  f.execute("undo");
  CHECK(pattern.getNote(0, 0).getDelay() == 192);
}

TEST(terminal_ui_clip_length_history_clamps_before_the_next_note) {
  for (bool undo_shortens : {false, true}) {
    DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
    auto & song = f.controller->getSong();
    auto tracks = song.getPlayableTrackIds();
    int track = tracks.front();
    Clip clip(track);
    clip.setLength(16);
    clip.setLooping(false);
    clip.getLeafPattern().setNote(0, 0, Note(60, 100));
    placeClipCopy(song, tracks[1], 0, clip); // keep the scene longer than the clip being edited
    clip.setLength(undo_shortens ? 4 : 12);
    placeClipCopy(song, track, 0, clip);

    f.otherWindow(); // pattern editor
    f.execute("toggle-edit-arm");
    auto edited = song.getClips(track)[0];
    edited.setLength(undo_shortens ? 12 : 4);
    if (!undo_shortens) f.execute("undo");
    CHECK(edited.getLength() == 12);
    f.controller->focusUndoneClip(track, 0, 8);
    f.step();

    f.execute(undo_shortens ? "undo" : "undo-redo");
    CHECK(edited.getLength() == 4);
    f.press('`'); // enter a note-off independently of the song's scale
    CHECK(edited.getLength() == 4);
    CHECK(edited.getLeafPattern().getNote(3, 0).isOff());
  }
}

TEST(terminal_ui_clip_length_refuses_a_queued_clip) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  putNoteClip(f, 0, 0);
  auto & song = f.controller->getSong();
  int track = song.getPlayableTrackIds().front();
  auto length = song.getClips(track)[0].getLength();
  f.controller->getClipPlayer().triggerClip(track, 0);
  f.step();
  CHECK(f.controller->getClipPlayer().clipInUse(track, 0));
  f.execute("double-clip-length");
  CHECK(song.getClips(track)[0].getLength() == length);
}

TEST(terminal_ui_clip_length_extends_a_legacy_sample_clip_without_replacing_audio) {
  DriverUI f(fixture("sample_track_clip.xml"), UI::View::LIVE);
  auto & song = f.controller->getSong();
  int track = song.getPlayableTrackIds().front();
  auto clip = song.getClips(track)[0];
  auto samples = clip.getSampleContent().getBuffer();
  CHECK(clip.getLength() == 0);
  f.inModal([&] {
    f.step();
    CHECK(f.text().find("Source tempo") != std::string::npos);
    CHECK(f.text().find("1 row") != std::string::npos);
    for (int i = 0; i < 5; ++i) f.press(Key::Tab);
    f.press(Key::Home);
    f.ctrl('k');
    f.type("100");
    f.press(Key::Enter);
  });
  f.execute("clip-properties");
  CHECK(clip.sampleLayer(0).getOriginalTempo() == 100);
  f.execute("double-clip-length");
  CHECK(clip.getLength() == 2);
  CHECK(clip.getSampleContent().getBuffer() == samples);
  CHECK(!clip.isLooping());
}

TEST(terminal_ui_dragging_a_clip_moves_it_to_another_slot) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 1, 1));
  dragClip(f, 0, 0, 1, 1);
  CHECK(!hasClip(f, 0, 0) && hasClip(f, 1, 1));
  // One undo puts it back.
  f.controller->getSong().undo();
  f.ui->step();
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 1, 1));
}

// A terminal holds a bare Escape back in case an Alt key follows, but not from a drag.
TEST(terminal_ui_a_bare_escape_cancels_a_drag_where_escape_is_meta) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay(true, true));
  putNoteClip(f, 0, 0);
  f.terminal.pushMouse(slotY(0), slotX(0), cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(slotY(1), slotX(1));
  f.ui->step();
  f.press(Key::Escape);
  f.terminal.pushMouse(slotY(1), slotX(1), cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 1, 1));
}

TEST(terminal_ui_a_clip_drags_on_a_terminal) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay(true, true));
  putNoteClip(f, 0, 0);
  dragClip(f, 0, 0, 1, 1);
  CHECK(!hasClip(f, 0, 0) && hasClip(f, 1, 1));
}

TEST(terminal_ui_a_clip_dropped_on_its_own_slot_stays) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  dragClip(f, 0, 0, 0, 0);
  CHECK(hasClip(f, 0, 0));
  f.ui->step();
  dragClip(f, 0, 0, 0, 0, kModCtrl);
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 0, 1));
}

TEST(terminal_ui_dragging_a_clip_with_ctrl_copies_it) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  dragClip(f, 0, 0, 2, 3, kModCtrl);
  CHECK(hasClip(f, 0, 0) && hasClip(f, 2, 3));
}

TEST(terminal_ui_a_clip_does_not_drop_on_another_kind_of_track) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  dragClip(f, 0, 0, 4, 1); // column 4 is the percussion track
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 4, 1));
}

TEST(terminal_ui_escape_puts_a_dragged_clip_back) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  putNoteClip(f, 0, 0);
  f.terminal.pushMouse(slotY(0), slotX(0), cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(slotY(1), slotX(1));
  f.ui->step();
  f.press(Key::Escape);
  f.terminal.pushMouse(slotY(1), slotX(1), cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 1, 1));
}

TEST(terminal_ui_a_display_without_drag_and_drop_does_not_drag_clips) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay(false));
  putNoteClip(f, 0, 0);
  dragClip(f, 0, 0, 1, 1);
  CHECK(hasClip(f, 0, 0) && !hasClip(f, 1, 1));
}

// A comma arrow in a note name has a hue of its own - one for up, one for down -
// the same whether it stands alone or follows a sharp or flat; the rest of the
// name keeps the row's text colour.
TEST(terminal_ui_pattern_editor_colours_the_comma_arrows_of_a_note_name) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  auto & song = f.controller->getSong();
  song.setTuning(Tuning::EDO53);
  auto track_id = song.getPlayableTrackIds()[0];
  // C↑4 (alone), D𝄰 (sharp with a comma up) and D↓ (alone) by value.
  song.getArrangement().setNote(0, track_id, 0, Note(5 * 53 + 1, 100));
  song.getArrangement().setNote(1, track_id, 0, Note(5 * 53 + 13, 100));
  song.getArrangement().setNote(2, track_id, 0, Note(5 * 53 + 8, 100));
  f.ui->step();

  auto & frame = f.terminal.frame();
  int seen_up = 0, seen_down = 0;
  for (int r = 0; r < frame.rows(); r++)
    for (int c = 0; c < frame.cols(); c++) {
      auto cell = frame.at(r, c);
      if (!cell.fg) continue;
      bool is_up = cell.text == "↑" || cell.text == "\U0001D130";
      bool is_down = cell.text == "↓" || cell.text == "\U0001D131";
      if (is_up && cell.fg->getRed() > cell.fg->getBlue()) seen_up++;
      if (is_down && cell.fg->getBlue() > cell.fg->getRed()) seen_down++;
    }
  CHECK(seen_up >= 1);
  CHECK(seen_down >= 1);
}

// --- Dragging a placed clip in the arrangement grid (the window only) ---

namespace {

// Track rows start at screen row 3 and bars at column 10.
int arrangementX(int bar) { return 10 + bar; }

int trackRowOf(UIFixture & f, const std::string & label) {
  for (int y = 2; y < 10; y++) {
    if (f.line(static_cast<size_t>(y)).find("▌" + label) != std::string::npos) return y;
  }
  return -1;
}

// The rows of the clip placements on the column's track.
std::vector<int> placedRows(UIFixture & f, int column) {
  auto & song = f.controller->getSong();
  std::vector<int> rows;
  for (auto & [row, clip] : song.getArrangement().getInstancesForTrack(song.getPlayableTrackIds()[static_cast<size_t>(column)])) {
    if (clip != "OFF") rows.push_back(static_cast<int>(row));
  }
  return rows;
}

int barRow(UIFixture & f, int bar) { return f.controller->getSong().getArrangementBars().barStartRow(bar); }

// A clip with a note in slot 0 of the column's track, placed at the first bar.
void placeNoteClip(UIFixture & f, int column) {
  putNoteClip(f, column, 0);
  auto & song = f.controller->getSong();
  Song::Edit edit(song, "place");
  placeClipInstance(song, song.getPlayableTrackIds()[static_cast<size_t>(column)], 0, 0);
}

void dragBlock(UIFixture & f, int from_y, int from_bar, int to_y, int to_bar, unsigned release_mods = 0) {
  f.terminal.pushMouse(from_y, arrangementX(from_bar), cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(to_y, arrangementX(to_bar));
  f.ui->step();
  f.terminal.pushMouse(to_y, arrangementX(to_bar), cellui::Key::Button1, release_mods, cellui::Input::Kind::RELEASE);
  f.ui->step();
}

} // namespace

TEST(terminal_ui_dragging_a_placed_clip_moves_it_to_another_bar) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  placeNoteClip(f, 0);
  f.ui->step();
  int y = trackRowOf(f, "T0");
  CHECK(y > 0);
  CHECK(placedRows(f, 0) == std::vector<int>{0});
  dragBlock(f, y, 0, y, 3);
  CHECK(placedRows(f, 0) == std::vector<int>{barRow(f, 3)});
  f.controller->getSong().undo();
  f.ui->step();
  CHECK(placedRows(f, 0) == std::vector<int>{0});
}

// A looping clip runs on past its pass; what is lifted is one pass of it, so a
// grab in the tail counts from that pass, not from the start of the run.
TEST(terminal_ui_a_looping_block_is_dragged_by_one_pass) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  placeNoteClip(f, 0);
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "loop");
    song.getClips(song.getPlayableTrackIds()[0])[0].setLooping(true);
  }
  f.ui->step();
  int y = trackRowOf(f, "T0");
  dragBlock(f, y, 2, y, 6); // pressed in the tail of the run
  CHECK(placedRows(f, 0) == std::vector<int>{barRow(f, 6)});
}

TEST(terminal_ui_dragging_a_placed_clip_to_another_track_copies_the_clip_there) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  placeNoteClip(f, 0);
  f.ui->step();
  int from = trackRowOf(f, "T0"), to = trackRowOf(f, "T1");
  dragBlock(f, from, 0, to, 2);
  CHECK(placedRows(f, 0).empty());
  CHECK(placedRows(f, 1) == std::vector<int>{barRow(f, 2)});
  CHECK(hasClip(f, 0, 0) && hasClip(f, 1, 0)); // the clip stays, and the other track has its own
}

TEST(terminal_ui_dragging_a_placed_clip_with_ctrl_keeps_the_first_placement) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  placeNoteClip(f, 0);
  f.ui->step();
  int y = trackRowOf(f, "T0");
  dragBlock(f, y, 0, y, 4, kModCtrl);
  CHECK(placedRows(f, 0) == (std::vector<int>{0, barRow(f, 4)}));
}

TEST(terminal_ui_a_placed_clip_does_not_drop_on_another_kind_of_track) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  placeNoteClip(f, 3);
  for (int i = 0; i < 4; i++) f.press(Key::Down); // the cursor, and so the view, reaches the percussion track
  int from = trackRowOf(f, "T3"), to = trackRowOf(f, "T4");
  CHECK(from > 0 && to > 0);
  dragBlock(f, from, 0, to, 2);
  CHECK(placedRows(f, 3) == std::vector<int>{0} && placedRows(f, 4).empty());
}

TEST(terminal_ui_escape_puts_a_dragged_placement_back) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  placeNoteClip(f, 0);
  f.ui->step();
  int y = trackRowOf(f, "T0");
  f.terminal.pushMouse(y, arrangementX(0), cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(y, arrangementX(3));
  f.ui->step();
  f.press(Key::Escape);
  f.terminal.pushMouse(y, arrangementX(3), cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(placedRows(f, 0) == std::vector<int>{0});
}

TEST(terminal_ui_a_display_without_drag_and_drop_does_not_drag_placements) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay(false));
  placeNoteClip(f, 0);
  f.ui->step();
  int y = trackRowOf(f, "T0");
  dragBlock(f, y, 0, y, 3);
  CHECK(placedRows(f, 0) == std::vector<int>{0});
}

// Copying notes in a 31-EDO song and yanking them into a 53-EDO one moves
// each note to the nearest step by pitch, in the pattern editor and the clip
// grid alike.
TEST(terminal_ui_yank_into_a_song_in_another_tuning_converts_by_pitch) {
  DriverUI f("", UI::View::ARRANGEMENT);
  auto first_track = [&] { return f.controller->getSong().getPlayableTrackIds().at(0); };
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "test notes");
    song.setTuning(Tuning::EDO31);                                              // a new song is 53-EDO; the yank converts from 31
    song.getArrangement().setNote(0, first_track(), 0, Note(31 * 5 + 25, 100)); // A♯4, the otonal 7:4
  }
  f.step();
  f.otherWindow(); // the pattern editor, on the first track's row 0
  f.meta('w');
  CHECK(f.text().find("Copied") != std::string::npos || f.text().find("copied") != std::string::npos);

  f.ctrl('x');
  f.press('b');
  f.type("in_53_edo");
  f.press(Key::Enter);
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "53-EDO");
    song.setTuning(Tuning::EDO53);
  }
  f.step();
  f.ctrl('y');
  CHECK(f.text().find("converted to 53-EDO") != std::string::npos);
  auto notes = f.controller->getSong().getArrangement().getNotes(0, first_track());
  CHECK(!notes.empty() && notes[0].getValue() == 53 * 5 + 43); // 7:4 in 53-EDO
}

TEST(terminal_ui_clip_yank_into_a_song_in_another_tuning_converts_by_pitch) {
  DriverUI f; // Live View, on the clip grid's first slot
  auto first_track = [&] { return f.controller->getSong().getPlayableTrackIds().at(0); };
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "test clip");
    song.setTuning(Tuning::EDO31); // a new song is 53-EDO; the yank converts from 31
    Clip clip(first_track());
    clip.setLength(4);
    clip.getLeafPattern().setNote(0, 0, Note(31 * 5 + 10, 100)); // E4, 5:4
    song.ensureClipAt(first_track(), 0);
    placeClipCopy(song, first_track(), 0, std::move(clip));
  }
  f.step();
  f.meta('w');
  CHECK(f.text().find("Copied clip") != std::string::npos);

  f.ctrl('x');
  f.press('b');
  f.type("in_53_edo");
  f.press(Key::Enter);
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "53-EDO");
    song.setTuning(Tuning::EDO53);
  }
  f.step();
  f.ctrl('y');
  auto clips = f.controller->getSong().getClips(first_track());
  CHECK(clips.size() >= 1);
  if (clips.size() < 1) return;
  auto note = clips[0].toClip().getLeafPattern().getNote(0, 0);
  CHECK(note.getValue() == 53 * 5 + 17); // E, 5:4 in 53-EDO
}

// --- Dragging a track by its header or name (to another's place) ---

TEST(terminal_ui_dragging_a_track_header_in_the_clip_grid_reorders_the_tracks) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
  auto & song = f.controller->getSong();
  auto before = song.getPlayableTrackIds();
  // The header row is screen row 1; press on the first track's, release over the third's.
  f.terminal.pushMouse(1, slotX(0), cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(1, slotX(2));
  f.ui->step();
  f.terminal.pushMouse(1, slotX(2), cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  auto after = song.getPlayableTrackIds();
  CHECK(after.size() == before.size());
  CHECK(after[2] == before[0] && after[0] == before[1] && after[1] == before[2]);
  CHECK(song.getCurrentTrackId() == before[0]); // the moved track stays the current one
  song.undo();
  f.ui->step();
  CHECK(song.getPlayableTrackIds() == before);
}

// A click on a heading selects its track, a group's or one of the group's own, also when the pointer moves a little under it.
TEST(terminal_ui_a_click_on_a_clip_grid_header_selects_the_track_or_the_group) {
  auto plain = Controller::new_song_content;
  Controller::new_song_content = fillDefaultSong;
  UIFixture f("", UI::View::LIVE, dragDisplay());
  Controller::new_song_content = plain;
  auto & song = f.controller->getSong();
  const auto columns = song.getClipColumnIds(); // percussion, the group, its two tracks
  CHECK(columns.size() == 4 && song.isGroupTrack(columns[1]));
  for (int drift : {0, 2}) {
    for (size_t column : {1u, 3u, 1u, 2u, 0u, 1u}) {
      const int x = slotX(static_cast<int>(column));
      f.terminal.pushMouse(1, x, cellui::Key::Button1);
      f.ui->step();
      if (drift > 0) f.terminal.pushMotion(1, x + drift);
      f.ui->step();
      f.terminal.pushMouse(1, x + drift, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
      f.ui->step();
      f.ui->step();
      CHECK(song.getCurrentTrackId() == columns[column]);
      CHECK((dynamic_cast<const LeafTrack &>(*song.getMasterTrack().getChildByInternalId(columns[3])).getMinNoteColumns() == 1)); // the group's registers take no room before they have notes
      // The pattern editor has taken it over: its focus does not bring another selection back.
      f.otherWindow();
      f.ui->step();
      CHECK(song.getCurrentTrackId() == columns[column]);
      for (int i = 0; i < 4 && f.terminal.info().focus != "clip-grid"; i++) f.otherWindow();
    }
  }
  CHECK(song.getClipColumnIds() == columns);
}

TEST(terminal_ui_dragging_a_track_name_in_the_arrangement_grid_reorders_the_tracks) {
  UIFixture f(repoSong("demo3.xml"), UI::View::ARRANGEMENT, dragDisplay());
  auto & song = f.controller->getSong();
  auto before = song.getPlayableTrackIds();
  int from = trackRowOf(f, "T0"), to = trackRowOf(f, "T2");
  CHECK(from > 0 && to > from);
  f.terminal.pushMouse(from, 2, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(to, 2);
  f.ui->step();
  f.terminal.pushMouse(to, 2, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  auto after = song.getPlayableTrackIds();
  CHECK(after[2] == before[0] && after[0] == before[1] && after[1] == before[2]);
}

TEST(terminal_ui_escape_or_a_display_without_drag_leaves_the_track_order) {
  {
    UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay());
    auto before = f.controller->getSong().getPlayableTrackIds();
    f.terminal.pushMouse(1, slotX(0), cellui::Key::Button1);
    f.ui->step();
    f.terminal.pushMotion(1, slotX(2));
    f.ui->step();
    f.press(Key::Escape);
    f.terminal.pushMouse(1, slotX(2), cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    CHECK(f.controller->getSong().getPlayableTrackIds() == before);
  }
  UIFixture g(repoSong("demo3.xml"), UI::View::LIVE, dragDisplay(false));
  auto before = g.controller->getSong().getPlayableTrackIds();
  g.terminal.pushMouse(1, slotX(0), cellui::Key::Button1);
  g.ui->step();
  g.terminal.pushMotion(1, slotX(2));
  g.ui->step();
  g.terminal.pushMouse(1, slotX(2), cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  g.ui->step();
  CHECK(g.controller->getSong().getPlayableTrackIds() == before);
}

// play and pause say where the transport ends up, however often they are said.
TEST(play_and_pause_do_not_toggle) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  auto & controller = *f.controller;
  CHECK(!controller.getPlaybackInfo().isPlaying());
  CHECK(controller.sendCommand("pause"));
  CHECK(!controller.getPlaybackInfo().isPlaying());
  CHECK(controller.sendCommand("play"));
  CHECK(controller.getPlaybackInfo().isPlaying());
  CHECK(controller.sendCommand("play"));
  CHECK(controller.getPlaybackInfo().isPlaying());
  CHECK(controller.sendCommand("pause"));
  CHECK(!controller.getPlaybackInfo().isPlaying());
  CHECK(controller.sendCommand("pause"));
  CHECK(!controller.getPlaybackInfo().isPlaying());
}

// Every scene the clip grid offers has a command of its own, from 1, that launches it in any view.
TEST(each_scene_has_a_launch_command) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  auto & controller = *f.controller;
  auto names = controller.commandCompletions("launch-scene-");
  CHECK(names.size() >= 8);
  for (int scene = 1; scene <= 8; scene++) CHECK(names.count("launch-scene-" + std::to_string(scene)) == 1);
  CHECK(!controller.sendCommand("launch-scene-0"));
  CHECK(controller.sendCommand("launch-scene-3"));
  f.step();
  CHECK(f.text().find("Scene 3 queued") != std::string::npos);
  // They are described like any command (the palette shows it).
  CHECK(!commandDescription("launch-scene-3").empty());
}

// position? says the transport position the way the info line shows it: bar.beat.sixteenth, each from 1.
TEST(position_command_says_the_transport_position) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  CHECK(f.controller->sendCommand("position?"));
  f.step();
  CHECK(f.text().find("1.1.1") != std::string::npos);
  CHECK(!commandDescription("position?").empty());
}

// find-file is the one command in UI; the interactive UI only asks for the name, at a prompt, and a name with no
// file starts a new buffer by that name.
TEST(find_file_prompts_for_a_name_and_starts_a_new_file_for_a_missing_one) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  CHECK(f.controller->sendCommand("find-file"));
  f.step();
  CHECK(f.text().find("Find file:") != std::string::npos);
  // The prompt starts with the active buffer's directory, so a bare name is a sibling of the open song.
  std::string name = std::filesystem::path(repoSong("demo3.xml")).parent_path().string() + "/find_file_prompt_new.xml";
  CHECK(!std::filesystem::exists(name));
  f.type("find_file_prompt_new.xml");
  f.press(Key::Enter);
  CHECK(f.controller->getCurrentSongName() == name);
  CHECK(f.text().find("New file " + name) != std::string::npos);
}

// A writer draws at most one picture for each frame composed, whatever the rate it is fed at: three scopes fed flat
// out by their own threads, the UI composing frames at 15 Hz (meant for ThreadSanitizer too).
TEST(three_scope_writers_fed_flat_out_draw_about_once_per_frame_shown) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & meter = static_cast<MeterSlotSink &>(*f.ui->meterSink());
  auto & spectrum = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  auto & heatmap = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  f.ui->step();
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> readings{0};
  auto feeder = [&](auto feed) {
    return std::thread([&, feed] {
      for (int i = 0; !stop.load(); i++) {
        feed(i);
        readings.fetch_add(1);
      }
    });
  };
  std::thread a = feeder([&](int i) { meter.levels({0.1f + 0.01f * static_cast<float>(i % 80), 0.5f}, "M"); });
  std::thread b = feeder([&](int i) {
    spectrum.fft(flatSpectrum(-10.0f - static_cast<float>(i % 60), 20.0f), 50.0f);
    spectrum.flush();
  });
  std::thread c = feeder([&](int i) {
    heatmap.grid(hotCell(static_cast<size_t>(i * 7) % 400, 10.0f + static_cast<float>(i % 40)), kNoDiffuse);
    heatmap.flush();
  });
  const size_t frames_before = f.terminal.frameCount();
  const auto m0 = meter.drawn(), s0 = spectrum.drawn(), h0 = heatmap.drawn();
  constexpr int kFrames = 15;
  for (int i = 0; i < kFrames; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(66));
    consumeFrame(f);
  }
  stop = true;
  a.join();
  b.join();
  c.join();
  CHECK(f.terminal.frameCount() - frames_before <= static_cast<size_t>(kFrames));
  // One picture for a frame, and one more that was waiting when the count began or ended.
  for (auto drawn : {meter.drawn() - m0, spectrum.drawn() - s0, heatmap.drawn() - h0}) {
    CHECK(drawn <= static_cast<uint64_t>(kFrames) + 1);
    CHECK(drawn >= static_cast<uint64_t>(kFrames) / 2);
  }
  CHECK(readings.load() > 3 * static_cast<uint64_t>(kFrames));  // the feeds ran far faster than the frames
}

// A writer under a paused slot (a dialog's backdrop) draws nothing, and once after the resume.
TEST(a_scope_writer_under_a_paused_slot_draws_nothing_and_once_after_the_resume) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  auto & spectrum = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  spectrum.fft(flatSpectrum(-10.0f), 50.0f);
  consumeFrame(f);
  const auto drawn = spectrum.drawn();
  f.inModal([&] {
    consumeFrame(f);
    consumeFrame(f);  // the compositor pauses the slot under the backdrop
    for (int i = 0; i < 20; i++) spectrum.fft(flatSpectrum(-20.0f - static_cast<float>(i)), 50.0f);
    CHECK(spectrum.drawn() == drawn);
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  consumeFrame(f);
  spectrum.flush();
  spectrum.flush();
  CHECK(spectrum.drawn() == drawn + 1);  // once; the next waits for a frame
}

#ifndef _WIN32
// A chord sounded for a time must end on its deadline without waiting for
// the next autonomous presentation. A key then bypasses that same skip.
TEST(musical_control_and_input_do_not_wait_for_a_slow_graphical_cadence) {
  UIFixture f;
  f.modal_turns.disconnect();
  cellui::LinkStatus status;
  status.cadence = cellui::graphicalCadence(50, cellui::RefreshSource::MODE, 100);
  f.terminal.setLinkStatus(status);
  f.settleLink();

  using Clock = std::chrono::steady_clock;
  // Turns of the application's loop, in real time, until `done` or three seconds have gone.
  auto turnsUntil = [&](auto done) {
    const auto begin = Clock::now();
    while (!done() && Clock::now() - begin < std::chrono::seconds(3)) {
      f.app->step();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done();
  };
  auto & controller = *f.controller;
  const int track_id = controller.getSong().getCurrentTrackId();
  auto soundForAWhile = [&] {
    CHECK(controller.chordPlayer().soundChord(track_id, chords::Register::TENOR, {{48, 0}}));
    CHECK(controller.chordPlayer().active());
  };

  const size_t before = f.terminal.frameCount();
  soundForAWhile();
  // An autonomous producer is waiting for the two-second cadence.
  f.app->requestAutonomousFrame();
  CHECK(turnsUntil([&] { return !controller.chordPlayer().active(); }));
  CHECK(f.terminal.frameCount() == before);
  f.terminal.pushKey(Key::Right);
  CHECK(turnsUntil([&] { return f.terminal.frameCount() > before; }));

  // step() never waits; run() does, and must wake for the deadline with nothing else to wake it.
  soundForAWhile();
  const auto begin = Clock::now();
  auto probe = f.terminal.eventLoop().onFrame([&] {
    if (!controller.chordPlayer().active() || Clock::now() - begin >= std::chrono::seconds(3)) f.app->quit();
  });
  f.app->run();
  CHECK(!controller.chordPlayer().active());
  CHECK(Clock::now() - begin < std::chrono::seconds(3));
}

// The real loop (Application::run(), with the turn initialize() installs) on a 240 Hz display with divisor 16: three writers fed flat out get one frame each per presented frame, and the
// display is shown at most 15 a second. A publish asks for a frame through the frame requester, so this is what shows the
// frame hook and the pacer, not the writers, hold the cap.
TEST(the_real_loop_obeys_graphical_divisor_for_three_writers_fed_flat_out) {
  UIFixture f("", UI::View::ARRANGEMENT, pictureDisplay());
  f.modal_turns.disconnect();
  // Native cadence must limit worker requests even at full picture quality.
  cellui::LinkStatus status;
  status.cadence = cellui::graphicalCadence(240, cellui::RefreshSource::MODE, 16);
  f.terminal.setLinkStatus(status);
  f.terminal.setQualityPin(cellui::QualityLevel::FULL);
  f.settleLink();
  auto & meter = static_cast<MeterSlotSink &>(*f.ui->meterSink());
  auto & spectrum = static_cast<SpectrumSlotSink &>(*f.ui->spectrumSink());
  auto & heatmap = static_cast<HeatmapSlotSink &>(*f.ui->diracSink());
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> readings{0};
  auto feeder = [&](auto feed) {
    return std::thread([&, feed] {
      for (int i = 0; !stop.load(); i++) {
        feed(i);
        readings.fetch_add(1);
      }
    });
  };
  std::thread a = feeder([&](int i) { meter.levels({0.1f + 0.01f * static_cast<float>(i % 80), 0.5f}, "M"); });
  std::thread b = feeder([&](int i) {
    spectrum.fft(flatSpectrum(-10.0f - static_cast<float>(i % 60), 20.0f), 50.0f);
    spectrum.flush();
  });
  std::thread c = feeder([&](int i) {
    heatmap.grid(hotCell(static_cast<size_t>(i * 7) % 400, 10.0f + static_cast<float>(i % 40)), kNoDiffuse);
    heatmap.flush();
  });
  constexpr auto kRun = std::chrono::seconds(3);
  const auto begin = std::chrono::steady_clock::now();
  const size_t frames_before = f.terminal.frameCount();
  const auto m0 = meter.drawn(), s0 = spectrum.drawn(), h0 = heatmap.drawn();
  auto stopper = f.terminal.eventLoop().onFrame([&] {
    if (std::chrono::steady_clock::now() - begin >= kRun) f.app->quit();
  });
  f.app->run();
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
  stop = true;
  a.join();
  b.join();
  c.join();
  const size_t shown = f.terminal.frameCount() - frames_before;
  CHECK(static_cast<double>(shown) <= 15.0 * seconds + 1.0);
  CHECK(shown >= 15);  // the loop kept the pacer busy
  for (auto drawn : {meter.drawn() - m0, spectrum.drawn() - s0, heatmap.drawn() - h0}) {
    CHECK(drawn <= shown + 1);
    CHECK(drawn * 2 >= shown);
  }
  CHECK(readings.load() > 10 * shown);
}
#endif

// The Stop chip names Caps Lock where the display delivers it and the backtick where not, on every row that has one, whatever the keymap.
TEST(outline_stop_chip_follows_whether_the_display_delivers_caps_lock) {
  using cellui::KeymapProfile;
  for (auto [reports, profile] : { std::pair{ true, KeymapProfile::TERMINAL }, std::pair{ false, KeymapProfile::DESKTOP },
                                   std::pair{ true, KeymapProfile::DESKTOP }, std::pair{ false, KeymapProfile::TERMINAL } }) {
    cellui::DisplayInfo display;
    display.keymap_profile = profile;
    display.caps_lock_key = reports;
    UIFixture f(repoSong("demo3.xml"), UI::View::LIVE, display);
    auto chipsRight = [&] {
      return (f.text().find("[⇪] Stop") != std::string::npos) == reports && (f.text().find("[`] Stop") != std::string::npos) == !reports;
    };
    f.terminal.pushMouse(5, 6, cellui::Key::Button1);  // a click on a Song > Instruments row gives the outline the focus (the desktop keymap has no key for that)
    f.terminal.pushMouse(5, 6, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.app->settle();
    f.press(Key::Down);
    f.press(Key::Up);  // back on the clicked row
    CHECK(chipsRight());
    // A Library > Rhythms row, whose bar has Preview as well.
    for (int i = 0; i < 400 && f.text().find("Preview") == std::string::npos; i++) f.press(Key::Down);
    CHECK(f.text().find("Preview") != std::string::npos);
    CHECK(chipsRight());
  }
}

TEST(terminal_ui_outline_commands_are_listed_with_descriptions_and_bound) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  for (int i = 0; i < 4 && f.terminal.info().focus != "outline-view"; i++) f.otherWindow();
  CHECK(f.terminal.info().focus == "outline-view");
  auto names = f.controller->commandCompletions("outline-");
  for (auto name : {"outline-info", "outline-delete-row", "outline-context-menu", "outline-add-effect", "outline-effect-settings", "outline-move-up", "outline-move-down", "outline-promote", "outline-demote", "outline-preview-rhythm", "outline-choose-target-track", "outline-stop-preview"}) {
    CHECK(std::find(names.begin(), names.end(), name) != names.end());
    CHECK(!commandDescription(name).empty());
  }
  auto trees = f.controller->commandCompletions("tree-");
  CHECK(std::find(trees.begin(), trees.end(), "tree-next") != trees.end());
  for (auto & name : trees) CHECK(!commandDescription(name).empty());
  // M-x reaches them: the cursor moves.
  for (int i = 0; i < 3; i++) f.execute("tree-next");  // down to a pool instrument, whose bar offers Delete
  CHECK(f.text().find("Delete") != std::string::npos);
  // The button bar names the key from the keymap.
  for (int i = 0; i < 400 && f.text().find("Preview") == std::string::npos; i++) f.press(Key::Down);
  CHECK(f.text().find("Preview") != std::string::npos);
}

// --- Restructuring the song in the outline ---

namespace {

constexpr int kEqualizerChoice = 9; // its place in the list of effects

struct OutlineFixture : UIFixture {
  explicit OutlineFixture(cellui::DisplayInfo display = {}) : UIFixture(repoSong("demo3.xml"), UI::View::LIVE, std::move(display)) {
    for (int i = 0; i < 4 && terminal.info().focus != "outline-view"; i++) otherWindow();
    CHECK(terminal.info().focus == "outline-view");
  }
  Song & song() { return controller->getSong(); }
  // The screen row whose outline part names `word`, or -1.
  int rowOf(const std::string & word) {
    auto all = lines();
    for (size_t y = 2; y < all.size(); y++)
      if (all[y].substr(0, static_cast<size_t>(kOutlineCols)).find(word) != std::string::npos) return static_cast<int>(y);
    return -1;
  }
  // Clicks the row that names `word`.
  void click(const std::string & word) {
    auto y = rowOf(word);
    CHECK(y >= 0);
    terminal.pushMouse(y, 10, cellui::Key::Button1);
    ui->step();
    terminal.pushMouse(y, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    ui->step();
  }
  void drag(const std::string & from, const std::string & onto) {
    auto y = rowOf(from), to = rowOf(onto);
    CHECK(y >= 0 && to >= 0);
    terminal.pushMouse(y, 10, cellui::Key::Button1);
    ui->step();
    terminal.pushMotion(to, 10);
    ui->step();
    terminal.pushMouse(to, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    ui->step();
  }
  // Opens the menu of the row that names `word` and runs `body` in it.
  void menu(const std::string & word, std::function<void()> body) {
    menuAt(rowOf(word), std::move(body));
  }
  void menuAt(int y, std::function<void()> body) {
    CHECK(y >= 0);
    inModal([this, y, body = std::move(body)] {
      terminal.pushMouse(y, 10, cellui::Key::Button3, 0, cellui::Input::Kind::RELEASE); // the menu stays up
      ui->step();
      body();
    });
    terminal.pushMouse(y, 10, cellui::Key::Button3);
    ui->step();
    CHECK(!modal_body); // it opened
  }
  // Clicks an item of the open menu; what it opens runs `then`.
  void pick(const std::string & label, std::function<void()> then = nullptr) {
    auto all = lines();
    for (size_t y = 0; y < all.size(); y++) {
      auto at = all[y].find(label);
      if (at == std::string::npos) continue;
      if (then) inModal(std::move(then));
      auto x = cellui::utf8::displayWidth(all[y].substr(0, at));
      terminal.pushMouse(static_cast<int>(y), x, cellui::Key::Button1);
      ui->step();
      terminal.pushMouse(static_cast<int>(y), x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
      ui->step();
      return;
    }
    CHECK(!"no such item");
  }
  void choose(const std::string & word, const std::string & label) {
    menu(word, [this, label] { pick(label); });
  }
  // Puts the effect at `index` of the list around the row that names `word`.
  void addEffect(const std::string & word, int index) {
    menu(word, [this, index] {
      pick("Add Effect...", [this, index] {
        ui->step();
        for (int i = 0; i < index; i++) press(Key::Down);
        press(Key::Enter);
      });
    });
  }
  const Track & root(size_t index) { return *song().getMasterTrack().getChildren()[index]; }
};

} // namespace

TEST(outline_adds_an_effect_around_the_track_and_takes_it_away_again) {
  OutlineFixture f;
  auto tracks = f.song().getPlayableTrackIds();
  f.addEffect("T0", 2);
  CHECK(std::string(f.root(0).getElementName()) == "chorus");
  CHECK(f.root(0).getChildren()[0]->getInternalId() == tracks[0]);
  CHECK(f.rowOf("Chorus") >= 0);
  CHECK(f.rowOf("T0") == f.rowOf("Chorus") + 1);
  // The cursor is on the effect: Delete takes it, and only it, away.
  f.press(Key::Delete);
  CHECK(f.root(0).getInternalId() == tracks[0]);
  CHECK(f.song().getPlayableTrackIds() == tracks);
  CHECK(f.song().undo());
  CHECK(std::string(f.root(0).getElementName()) == "chorus");
}

TEST(outline_effect_list_cancelled_changes_nothing) {
  OutlineFixture f;
  auto version = f.song().getMajorVersion();
  f.menu("T0", [&] {
    f.pick("Add Effect...", [&] {
      f.ui->step();
      f.ctrl('g');
    });
  });
  CHECK(f.song().getMajorVersion() == version);
}

TEST(outline_moves_a_track_with_the_keys_and_the_cursor_goes_along) {
  OutlineFixture f;
  auto ids = f.song().getPlayableTrackIds();
  f.click("T0");
  f.press(Key::Down, kModAlt);
  f.press(Key::Down, kModAlt);
  CHECK(f.root(2).getInternalId() == ids[0]);
  f.press(Key::Up, kModAlt);
  CHECK(f.root(1).getInternalId() == ids[0]);
  CHECK(f.root(0).getInternalId() == ids[1]);
  f.press(Key::Up, kModAlt);
  f.press(Key::Up, kModAlt); // at the top already
  CHECK(f.song().getPlayableTrackIds() == ids);
}

TEST(outline_moves_a_track_into_the_effect_above_it_and_out_again) {
  OutlineFixture f;
  auto ids = f.song().getPlayableTrackIds();
  f.addEffect("T0", 0);
  auto effect = f.root(0).getInternalId();
  f.press(Key::Left); // closed: moving into it opens it
  f.choose("T1", "Move Into Low-pass filter");
  CHECK(f.root(0).getChildren().size() == 2);
  CHECK(f.root(0).getChildren()[1]->getInternalId() == ids[1]);
  CHECK(f.rowOf("T1") >= 0);
  f.choose("T1", "Move Out of Low-pass filter");
  CHECK(f.root(0).getInternalId() == effect);
  CHECK(f.root(0).getChildren().size() == 1);
  CHECK(f.root(1).getInternalId() == ids[1]);
}

TEST(outline_menu_offers_what_the_row_can_do) {
  OutlineFixture f;
  auto offers = [&](const std::string & label) { return f.text().find(label) != std::string::npos; };
  f.menu("T0", [&] {
    CHECK(offers("Delete Track"));
    CHECK(!offers("Move Into")); // nothing above it holds tracks
    CHECK(!offers("Move Out of"));
    f.press(Key::Escape);
  });
  f.addEffect("T0", 2);
  f.menu("Chorus", [&] {
    CHECK(offers("Remove Effect"));
    CHECK(!offers("Delete Track"));
    f.press(Key::Escape);
  });
  f.menu("T0", [&] {
    CHECK(offers("Move Out of Chorus"));
    f.press(Key::Escape);
  });
  f.menu("T1", [&] {
    CHECK(offers("Move Into Chorus"));
    f.press(Key::Escape);
  });
  f.menu("Pick", [&] {
    CHECK(offers("Delete Instrument"));
    CHECK(!offers("Add Effect..."));
    f.press(Key::Escape);
  });
  // The first row does not go further up: choosing it does nothing, and the menu stays.
  auto ids = f.song().getPlayableTrackIds();
  f.menu("Chorus", [&] {
    f.pick("Move Up");
    f.press(Key::Escape);
  });
  CHECK(f.song().getPlayableTrackIds() == ids);
}

TEST(outline_menu_opens_the_settings_of_that_equalizer) {
  OutlineFixture f;
  f.addEffect("T0", kEqualizerChoice);
  f.addEffect("T1", kEqualizerChoice);
  // T1's, while the current track is T0.
  f.song().setCurrentTrackId(f.song().getPlayableTrackIds()[0]);
  f.menuAt(f.rowOf("T1") - 1, [&] { f.pick("Settings..."); });
  f.ui->step();
  CHECK(f.ui->getView() == UI::View::RACK);
  CHECK(f.terminal.info().focus == "effects-rack");
  f.execute("toggle-effect");
  CHECK(!effectedit::isEnabled(f.song(), EffectPlace::track(f.root(1).getInternalId())));
  CHECK(effectedit::isEnabled(f.song(), EffectPlace::track(f.root(0).getInternalId())));
}

TEST(outline_menu_settings_only_on_effects_that_have_them) {
  OutlineFixture f;
  f.menu("T0", [&] {
    CHECK(f.text().find("Settings...") == std::string::npos);
    f.press(Key::Escape);
  });
  f.addEffect("T0", 2);
  f.menu("Chorus", [&] {
    f.pick("Settings..."); // dimmed: nothing happens and the menu stays
    CHECK(f.text().find("Remove Effect") != std::string::npos);
    f.press(Key::Escape);
  });
}

TEST(outline_menu_opens_from_the_keyboard_at_the_cursor) {
  OutlineFixture f;
  auto ids = f.song().getPlayableTrackIds();
  f.click("T1");
  f.inModal([&] {
    f.ui->step();
    f.pick("Move Up");
  });
  f.press(Key::F10, cellui::kModShift);
  CHECK(f.root(0).getInternalId() == ids[1]);
}

TEST(outline_moves_a_pool_instrument_and_the_tracks_keep_theirs) {
  DriverUI f(repoSong("demo3.xml"), UI::View::LIVE);
  for (int i = 0; i < 4 && f.focus() != "outline-view"; i++) f.otherWindow();
  CHECK(f.focus() == "outline-view");
  auto & song = f.controller->getSong();
  auto first = song.getInstrumentPool().getInstruments()[0]->getId();
  auto track = song.getPlayableTrackIds()[0];
  auto instrument_of = [&] {
    auto & t = dynamic_cast<const InstrumentTrack &>(*song.getMasterTrack().getChildByInternalId(track));
    return song.getInstrumentPool().getInstruments()[static_cast<size_t>(t.getInstrumentId())]->getId();
  };
  CHECK(instrument_of() == first);
  for (int i = 0; i < 3; i++) f.execute("tree-previous");
  f.press(Key::Home);
  f.press(Key::Down);
  f.press(Key::Down); // Song, Instruments, the first one
  f.press(Key::Down, kModAlt);
  CHECK(song.getInstrumentPool().getInstruments()[1]->getId() == first);
  CHECK(instrument_of() == first);
}

TEST(outline_drags_tracks_among_and_into_and_out_of_an_effect) {
  OutlineFixture f(dragDisplay());
  auto ids = f.song().getPlayableTrackIds();
  f.drag("T0", "T2");
  CHECK(f.root(2).getInternalId() == ids[0]);
  f.drag("T2", "T0");
  CHECK(f.song().getPlayableTrackIds() == ids);

  f.addEffect("T0", 2);
  f.drag("T1", "Chorus");
  CHECK(f.root(0).getChildren().size() == 2);
  CHECK(f.root(0).getChildren()[1]->getInternalId() == ids[1]);
  f.drag("T1", "Tracks");
  CHECK(f.root(0).getChildren().size() == 1);
  CHECK(f.song().getMasterTrack().getChildren().back()->getInternalId() == ids[1]);
  // Never into itself.
  auto version = f.song().getMajorVersion();
  f.drag("Chorus", "T0");
  f.drag("T0", "Rhythms");
  CHECK(f.song().getMajorVersion() == version);
}

TEST(a_nested_track_is_named_in_the_arrangement_grid) {
  DriverUI f(repoSong("demo3.xml"), UI::View::ARRANGEMENT);
  auto id = f.controller->getSong().getPlayableTrackIds()[0];
  f.controller->getSong().editTrack(id, [](Track & track) { track.setName("Lead"); });
  f.step();
  CHECK(f.text().find("T0 Lead") != std::string::npos);
  f.controller->getSong().wrapTrack(id, makeEffect(effectRegistry()[0]));
  f.step();
  CHECK(f.text().find("T0 Lead") != std::string::npos);
}

// Beside the clip grid on a large display, with the cursor on the degree of what the playing clip sounds.
TEST(live_view_shows_the_songs_degree_on_a_map_where_there_is_room) {
  DriverUI f;
  auto & song = f.controller->getSong();
  const int track = song.getPlayableTrackIds().front();
  auto setScale = [&](Scale scale) {
    song.setScale(scale);
    f.step();
  };
  {
    Song::Edit edit(song, "clip");
    song.setTuning(Tuning::EDO53);
    song.setScale(Scale::OTONAL);
    auto clip = song.ensureClipAt(track, 0);
    clip.setId(song.generateUniqueClipId());
    clip.setLength(16);
    clip.setLooping(true);
    clip.getLeafPattern().setNote(0, 0, Note("C", Tuning::EDO53, 128, 0, 2));
    clip.getLeafPattern().setNote(4, 0, Note("G", Tuning::EDO53, 128, 0, 2));
  }
  auto shown = [&] { return f.text().find("Degrees") != std::string::npos; };
  auto degree = [&] {
    const auto parts = f.driver.parts(f.driver.find(cellui::Role::Graph, "Degrees"));
    return parts.empty() ? std::string() : parts.front().name;
  };
  auto play = [&](int clock) {
    PlaybackInfo info;
    info.setIsPlaying(true);
    info.setTempo(120);
    LiveTrackInfo live;
    live.clip_index = 0;
    info.setLiveTracks({{track, live}});
    info.setLiveClock(clock);
    f.controller->setPlaybackInfo(info);
    f.step();
  };
  f.step();
  CHECK(!shown());
  f.resize(70, 220);
  CHECK(shown());
  CHECK(degree().empty()); // no clip is chosen and nothing plays
  play(1);
  CHECK(degree() == "C");
  play(5);
  CHECK(degree() == "G");
  play(16); // the clip's next pass
  CHECK(degree() == "C");
  setScale(Scale::MAJOR); // no chords, and so no degrees to find
  CHECK(!shown());
  setScale(Scale::OTONAL);
  CHECK(shown());
  f.execute("toggle-scopes");
  CHECK(!shown());
}
