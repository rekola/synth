#include "TestFramework.h"

#include "InteractiveUIFixture.h"

using namespace terminal_ui_test;

namespace {

size_t trackCount(UIFixture & f) { return f.controller->getSong().getPlayableTrackIds().size(); }

// Opens a section by its mnemonic.
void openSection(UIFixture & f, char mnemonic) {
  f.meta(mnemonic);
}

// A click on the name in the header row or on an item row of the open section.
void click(UIFixture & f, int row, int col) {
  f.terminal.pushMouse(row, col, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(row, col, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
}

int columnOf(UIFixture & f, int row, const std::string & text) {
  auto at = f.line(static_cast<size_t>(row)).find(text);
  CHECK(at != std::string::npos);
  return at == std::string::npos ? 0 : static_cast<int>(at);
}

}  // namespace

// The first item of the Track menu (Add Instrument Track) is the command of that name: chosen by keyboard it runs once and the menu closes.
TEST(menu_item_chosen_by_keyboard_runs_its_command_once) {
  UIFixture f;
  auto tracks = trackCount(f);
  openSection(f, 't');
  CHECK(f.text().find("Add Instrument Track") != std::string::npos);
  f.press(cellui::Key::Down);  // no item is highlighted when a section opens
  f.press(cellui::Key::Enter);
  CHECK(trackCount(f) == tracks + 1);
  CHECK(f.text().find("Add Instrument Track") == std::string::npos);
  f.ui->step();
  CHECK(trackCount(f) == tracks + 1);
}

TEST(menu_bar_opens_and_closes_with_its_key_on_both_keymaps) {
  for (auto profile : {cellui::KeymapProfile::TERMINAL, cellui::KeymapProfile::DESKTOP}) {
    UIFixture f;
    f.ui->setKeymapProfile(profile);
    auto tracks = trackCount(f);
    f.press(cellui::Key::F10);
    CHECK(f.text().find("Save As") != std::string::npos);
    f.press(cellui::Key::F10);
    CHECK(f.text().find("Save As") == std::string::npos);
    f.press(cellui::Key::F10);
    f.press(cellui::Key::Right);
    f.press(cellui::Key::Right);  // File, Edit, Track
    f.press(cellui::Key::Down);
    f.press(cellui::Key::Enter);
    CHECK(trackCount(f) == tracks + 1);
    CHECK(f.text().find("Add Instrument Track") == std::string::npos);
  }
}

TEST(menu_item_chosen_by_mouse_runs_its_command_once) {
  UIFixture f;
  auto tracks = trackCount(f);
  click(f, 0, columnOf(f, 0, "Track") + 1);
  int item_row = 0;
  for (int y = 1; y < 12 && !item_row; y++) {
    if (f.line(static_cast<size_t>(y)).find("Add Sample Track") != std::string::npos) item_row = y;
  }
  CHECK(item_row > 0);
  click(f, item_row, columnOf(f, item_row, "Add Sample Track") + 1);
  CHECK(trackCount(f) == tracks + 1);
  CHECK(f.text().find("Add Sample Track") == std::string::npos);
}

// The menu, the palette and the key reach the one command.
TEST(menu_palette_and_shortcut_reach_the_same_action) {
  UIFixture by_menu, by_palette, by_key;
  auto base = trackCount(by_menu);
  openSection(by_menu, 't');
  by_menu.press(cellui::Key::Down);
  by_menu.press(cellui::Key::Down);  // Add Percussion Track
  by_menu.press(cellui::Key::Enter);
  by_palette.execute("add-percussion-track");
  by_key.ctrl('c');
  by_key.type("d");
  CHECK(trackCount(by_menu) == base + 1);
  CHECK(trackCount(by_palette) == base + 1);
  CHECK(trackCount(by_key) == base + 1);
}

// An item shows the binding the keymap has for the display's profile.
TEST(menu_shows_the_command_binding_of_the_active_profile) {
  {
    UIFixture f;
    openSection(f, 'f');
    CHECK(f.text().find("C-x C-s") != std::string::npos);
  }
  {
    UIFixture f("", UI::View::LIVE, {}, cellui::KeymapProfile::DESKTOP);
    openSection(f, 'f');
    CHECK(f.text().find("Ctrl+S") != std::string::npos);
    CHECK(f.text().find("C-x C-s") == std::string::npos);
  }
}

TEST(menu_escape_closes_without_running_anything) {
  UIFixture f;
  auto tracks = trackCount(f);
  openSection(f, 't');
  f.press(cellui::Key::Escape);
  CHECK(f.text().find("Add Instrument Track") == std::string::npos);
  CHECK(trackCount(f) == tracks);
}

// A buffer item switches to that buffer through the command of that name; the command rebuilds the menu itself and runs once.
TEST(menu_buffer_item_switches_buffers_and_the_rebuilt_menu_lists_them) {
  UIFixture f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto first = f.controller->getActiveBufferName();
  CHECK(f.controller->openSong(fixture("terminal_ui_live.xml")));
  f.ui->step();
  auto second = f.controller->getActiveBufferName();
  CHECK(first != second);
  openSection(f, 'b');
  // The messages buffer, then the songs in the order they were opened.
  f.press(cellui::Key::Down);
  f.press(cellui::Key::Down);
  f.press(cellui::Key::Enter);
  CHECK(f.controller->getActiveBufferName() == first);
  f.ui->step();
  CHECK(f.controller->getActiveBufferName() == first);
  // The menu was rebuilt: its mark has moved to the buffer now in front.
  openSection(f, 'b');
  bool marked = false;
  for (auto & line : f.lines()) {
    if (line.find("* center_note.xml") != std::string::npos) marked = true;
    CHECK(line.find("* terminal_ui_live.xml") == std::string::npos);
  }
  CHECK(marked);
  f.press(cellui::Key::Escape);
}

// A right-click menu's named item runs once, as the same command from the palette does.
TEST(context_menu_named_item_runs_its_command_once) {
  auto after = [](bool by_menu) {
    UIFixture f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
    f.otherWindow();
    f.ui->step();
    f.terminal.pushMouse(10, 8, cellui::Key::Button1);
    f.ui->step();
    f.terminal.pushMouse(10, 8, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    if (by_menu) {
      f.inModal([&] {
        f.ui->step();
        for (int i = 0; i < 3; i++) f.press(cellui::Key::Down);  // from Cut past Copy and Paste to Transpose Up
        f.press(cellui::Key::Enter);
      });
      f.terminal.pushMouse(10, 8, cellui::Key::Button3);
      f.ui->step();
    } else {
      f.execute("transpose-region-up");
    }
    return f.line(10);
  };
  CHECK(after(true) == after(false));
}


