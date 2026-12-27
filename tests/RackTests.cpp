#include "RackFixture.h"

#include "../src/model/Group.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/ui/RackPanel.h"

#include <algorithm>
#include <filesystem>
#include <functional>

using namespace terminal_ui_test;

TEST(rack_equalizer_curve_edits_a_band_and_undo_takes_it_back) {
  DriverEqualizer f;
  const auto curve = f.control("Response", cellui::Role::Group);
  CHECK(curve.valid());
  const auto before = f.band(3);
  CHECK(f.focusOn(curve));
  f.press(cellui::Key::Up);
  int changed = 0;
  for (int i = 0; i < Equalizer::kBands; i++) changed += f.band(i).gain_db != 0.0f;
  CHECK(changed == 1);
  f.execute("undo");
  CHECK(f.band(3) == before);
  for (int i = 0; i < Equalizer::kBands; i++) CHECK(f.band(i).gain_db == 0.0f);
}

TEST(rack_edits_a_bus_effect_and_undo_shows_in_the_panel) {
  DriverRack f;
  const auto place = EffectPlace::bus(0);
  CHECK(effectedit::element(f.song(), place) != "");
  effectedit::replace(f.song(), place, {"reverb", {}});
  f.focusTitle("Send Bus");
  const auto before = f.value(place, "damping");
  CHECK(f.set("Damping", 0.9));
  CHECK_NEAR(float_text::parse(f.value(place, "damping")), 0.9f, 1e-4f);
  CHECK_NEAR(f.shownValue("Damping"), 0.9, 1e-4);
  f.execute("undo");
  CHECK(f.value(place, "damping") == before);
  CHECK(f.shownValue("Damping") < 0.89);
}

TEST(rack_power_button_turns_an_effect_off_without_taking_it_away) {
  DriverEqualizer f;
  auto power = f.control("Equalizer on", cellui::Role::CheckBox);
  CHECK(power.valid());
  const auto place = EffectPlace::track(f.song().getMasterTrack().getChild(0).getInternalId());
  CHECK(effectedit::isEnabled(f.song(), place));
  CHECK(f.driver.act(power, cellui::Action::Toggle) == cellui::ActionResult::Applied);
  f.step();
  CHECK(!effectedit::isEnabled(f.song(), place));
  CHECK(effectedit::element(f.song(), place) == "equalizer");
  f.execute("undo");
  CHECK(effectedit::isEnabled(f.song(), place));
}

TEST(rack_kills_yanks_and_moves_effects) {
  DriverRack f;
  effectedit::replace(f.song(), EffectPlace::bus(0), {"reverb", {}});
  effectedit::replace(f.song(), EffectPlace::bus(1), {"delay", {}});
  f.focusTitle("Send Bus");
  f.focusTitle("A  Reverb");
  f.execute("kill-region");
  CHECK(effectedit::element(f.song(), EffectPlace::bus(0)).empty());
  CHECK(effectedit::element(f.song(), EffectPlace::bus(1)) == "delay");
  f.execute("undo");
  CHECK(effectedit::element(f.song(), EffectPlace::bus(0)) == "reverb");
}

// A control that goes while it is being dragged ends the drag's undo step with it, and the cut is a step of its own.
TEST(rack_effect_cut_during_a_drag_leaves_undo_working) {
  RackFixture f;
  const auto place = EffectPlace::bus(0);
  effectedit::replace(f.song(), place, {"reverb", {}});
  f.goTo("Send Bus");
  const auto before = f.value(place, "damping");
  auto knob = f.control("Damping");
  CHECK(knob != nullptr);
  if (!knob) return;
  const auto [top, left] = knob->screenPosition();
  const int row = top + knob->getDim().first / 2, col = left + knob->getDim().second / 2;
  f.terminal.pushMouse(row, col, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(row - 2, col);
  f.ui->step();
  const auto turned = f.value(place, "damping");
  CHECK(turned != before);
  f.ctrl('w');
  CHECK(effectedit::element(f.song(), place).empty());
  f.terminal.pushMouse(row - 2, col, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(!f.song().document().inGroup());
  f.execute("undo");
  CHECK(f.value(place, "damping") == turned);
  f.execute("undo");
  CHECK(f.value(place, "damping") == before);
}

TEST(rack_choose_effect_preset_offers_the_presets) {
  DriverRack f;
  const auto place = EffectPlace::bus(0);
  effectedit::replace(f.song(), place, {"reverb", {}});
  f.focusTitle("Send Bus");
  f.focusTitle("A  Reverb");
  f.inModal([&] {
    f.step();
    CHECK(f.driver.findPart(f.driver.modal(), cellui::Role::MenuItem, "Cathedral").valid());
    f.press(cellui::Key::Down);
    f.press(cellui::Key::Enter);
  });
  f.execute("choose-effect-preset");
  CHECK(f.value(place, "preset") == "room");
}

// The mark says that choosing the preset again would change something, and is on the preset that is chosen.
TEST(rack_marks_a_changed_preset) {
  DriverRack f;
  const auto place = EffectPlace::bus(1);
  effectedit::replace(f.song(), place, {"delay", {}});
  f.focusTitle("Send Bus");
  auto shown = [&] {
    f.step();
    for (auto & line : f.lines())
      if (auto at = line.find("B  Delay"); at != std::string::npos) return line.substr(at);
    return std::string();
  };
  CHECK(shown().find("Default") != std::string::npos);
  CHECK(shown().find('*') == std::string::npos);
  effectedit::setEnabled(f.song(), place, false);
  effectedit::setValues(f.song(), place, {{"chainSend", "0.7"}}, false);
  CHECK(shown().find('*') == std::string::npos);
  effectedit::setValues(f.song(), place, {{"feedback", "0.11"}}, false);
  CHECK(shown().find("Default *") != std::string::npos);
  effectedit::setValues(f.song(), place, {{"preset", "slapback"}, {"feedback", "0.12"}}, false);
  CHECK(shown().find("Slapback *") != std::string::npos);
  effectedit::choosePreset(f.song(), place, "slapback");
  CHECK(shown().find("Slapback") != std::string::npos);
  CHECK(shown().find('*') == std::string::npos);
}

// Dragging a unit by its title over another makes them trade places; Escape leaves them.
TEST(rack_units_are_dragged_by_the_title) {
  RackFixture f;
  effectedit::replace(f.song(), EffectPlace::bus(0), {"reverb", {}});
  effectedit::replace(f.song(), EffectPlace::bus(1), {"delay", {}});
  f.goTo("Send Bus");
  auto drag = [&](bool escape) {
    auto from = f.control("A  Reverb", cellui::Role::Button), to = f.control("B  Delay", cellui::Role::Button);
    CHECK(from && to);
    if (!from || !to) return;
    const auto [row, col] = from->screenPosition();
    const int target = to->screenPosition().first;
    f.terminal.pushMouse(row, col + 6, cellui::Key::Button1);
    f.ui->step();
    f.terminal.pushMotion(row < target ? row + 1 : row - 1, col + 6);
    f.terminal.pushMotion(target, col + 6);
    f.ui->step();
    if (escape) f.press(cellui::Key::Escape);
    f.terminal.pushMouse(target, col + 6, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
  };
  drag(true);
  CHECK(effectedit::element(f.song(), EffectPlace::bus(0)) == "reverb");
  drag(false);
  CHECK(effectedit::element(f.song(), EffectPlace::bus(0)) == "delay");
  CHECK(effectedit::element(f.song(), EffectPlace::bus(1)) == "reverb");
  f.execute("undo");
  CHECK(effectedit::element(f.song(), EffectPlace::bus(0)) == "reverb");
}

// Every panel has room for its controls in the rack units it is given.
TEST(rack_panels_fit_their_rack_units) {
  RackFixture f;
  for (const bool bus : {false, true})
    for (auto & [name, effect] : effectedit::available(bus)) {
      if (effectParameters(effect.element).empty()) continue;
      auto panel = RackPanel::make(cellui::ChildOf(*f.ui), effect.element, f.app->charts(), 44100.0f, true);
      CHECK(panel->fits());
    }
}

namespace {

// Violin (with a phaser) and cello in a group with a chorus around it; that and a flute in a compressor; a tape around
// everything, the tracks of the fresh song included.
struct RackTree : DriverRack {
  int group, violin, cello, flute, compressor;
  RackTree() {
    auto & song = controller->getSong();
    auto made = std::make_unique<Group>();
    made->setName("Strings");
    violin = made->addChild(named("Violin")).getInternalId();
    cello = made->addChild(named("Cello")).getInternalId();
    group = song.addTrack(std::move(made)).getInternalId();
    flute = song.addTrack(named("Flute")).getInternalId();
    const int chorus = effectedit::add(song, group, {"chorus", {}}).track_id;
    effectedit::add(song, violin, {"phaser", {}});
    compressor = effectedit::add(song, chorus, {"compressor", {}}).track_id;
    song.reparentTrack(flute, compressor, 1);
    effectedit::add(song, song.getMasterTrack().getInternalId(), {"tapeDegradation", {}});
    song.setCurrentTrackId(violin);
    step();
    execute("open-rack");
    resize(60, 700);
    focusTitle(title("Violin"));
  }
  std::pair<int, int> size;
  void resize(int rows, int cols) {
    size = {rows, cols};
    DriverRack::resize(rows, cols);
  }
  static std::unique_ptr<InstrumentTrack> named(const char * name) {
    auto track = std::make_unique<InstrumentTrack>(0);
    track->setName(name);
    return track;
  }
  std::vector<std::string> titles() {
    std::vector<std::string> out;
    for (auto & target : driver.findAll(cellui::Role::Button))
      if (driver.read(target).state.visible) out.push_back(target.name);
    return out;
  }
  int count(const std::string & name) {
    const auto all = titles();
    return static_cast<int>(std::count(all.begin(), all.end(), name));
  }
  // A track's heading has its number before its name.
  std::string title(const std::string & end) {
    for (auto & name : titles())
      if (name.ends_with(end)) return name;
    return {};
  }
  bool shows(const std::string & end) { return !title(end).empty(); }
  cellui::Widget * widget(const std::string & end) {
    const auto name = title(end);
    return name.empty() ? nullptr : findControl(*ui, name, cellui::Role::Button);
  }
  std::pair<int, int> at(const std::string & end) {
    auto found = widget(end);
    CHECK(found != nullptr);
    return found ? found->screenPosition() : std::pair(-1, -1);
  }
  // A unit is as wide as its title.
  int width(const std::string & end) {
    auto found = widget(end);
    return found ? found->getDim().second : 0;
  }
  std::string note(const std::string & end) {
    auto found = widget(end);
    if (!found) return {};
    const auto value = found->semantics().value;
    const auto text = std::get_if<std::string>(&value);
    return text ? *text : std::string();
  }
  std::string focused() {
    auto widget = driver.app().input().focused();
    return widget ? widget->semantics().name : std::string();
  }
  bool focusInView() {
    auto widget = driver.app().input().focused();
    if (!widget) return false;
    const auto [row, col] = widget->screenPosition();
    const auto & [rows, cols] = size;
    return row > 0 && row < rows && col >= 0 && col < cols;
  }
  // What is shown and how wide: what folding changes.
  std::vector<std::pair<std::string, int>> shape() {
    std::vector<std::pair<std::string, int>> out;
    for (auto name : {"Violin", "Phaser", "Cello", "Strings", "Chorus", "Flute", "Compressor", "Tape", "Master"}) out.push_back({name, shows(name) ? width(name) : 0});
    return out;
  }
  void select(int track) {
    song().setCurrentTrackId(track);
    step();
  }
  void mouse(int key, int row, int col, cellui::Input::Kind kind = cellui::Input::Kind::PRESS) {
    const cellui::Input input(key, row, col, false, false, false, false, kind);
    driver.sendKeys({&input, 1});
    step();
  }
  void hold(int row, int col) { mouse(cellui::Key::Button1, row, col); }
  void drag(int row, int col) { mouse(cellui::Key::Motion, row, col, cellui::Input::Kind::RELEASE); }
  void letGo(int row, int col) { mouse(cellui::Key::Button1, row, col, cellui::Input::Kind::RELEASE); }
  void wheel(int row, int col, bool down = true) { mouse(down ? cellui::Key::Button5 : cellui::Key::Button4, row, col); }
};

} // namespace

TEST(rack_shows_each_device_of_the_tree_once) {
  RackTree f;
  for (auto name : {"Phaser", "Chorus", "Compressor", "Tape", "Strings", "Compressor input", "Master"}) CHECK(f.count(name) == 1);
  // Branches begin on one row; what processes them is under the longest.
  CHECK(f.at("Violin").first == f.at("Cello").first && f.at("Violin").first == f.at("Flute").first);
  CHECK(f.at("Violin").second < f.at("Cello").second && f.at("Cello").second < f.at("Flute").second);
  CHECK(f.at("Phaser").first < f.at("Strings").first && f.at("Strings").first < f.at("Chorus").first);
  CHECK(f.at("Chorus").first < f.at("Compressor input").first && f.at("Compressor input").first < f.at("Compressor").first);
  CHECK(f.at("Compressor").first < f.at("Tape").first && f.at("Tape").first < f.at("Master").first);
}

// Two tracks with one definition each have a unit for it, which says so; it is no join.
TEST(rack_tells_a_shared_instrument_from_a_shared_effect) {
  RackTree f;
  auto instruments = 0;
  for (auto & target : f.driver.findAll(cellui::Role::Button)) {
    const auto value = f.driver.read(target).value;
    if (auto note = std::get_if<std::string>(&value)) instruments += note->find("shared with") == 0;
  }
  CHECK(instruments >= 3);
  CHECK(f.note("Compressor input") == "3 tracks");
}

TEST(rack_up_and_down_follow_the_signal) {
  RackTree f;
  std::vector<std::string> met;
  for (int i = 0; i < 40 && f.focused() != "Master"; i++) {
    f.press(cellui::Key::Down);
    met.push_back(f.focused());
    CHECK(f.focusInView());
  }
  auto place = [&](const char * name) { return std::find(met.begin(), met.end(), name) - met.begin(); };
  CHECK(place("Phaser") < place("Strings") && place("Strings") < place("Chorus") && place("Chorus") < place("Compressor input"));
  CHECK(place("Compressor") < place("Tape") && place("Tape") < place("Master") && f.focused() == "Master");
  CHECK(std::count(met.begin(), met.end(), "Compressor") == 1);
  // The way back is into the branch of the current track, here the second of two.
  f.select(f.cello);
  CHECK(f.focused() == "Master");
  for (int i = 0; i < 40 && f.focused() != f.title("Cello"); i++) f.press(cellui::Key::Up);
  CHECK(f.focused() == f.title("Cello"));
  CHECK(f.song().getCurrentTrackId() == f.cello);
}

TEST(rack_goes_from_branch_to_branch) {
  RackTree f;
  f.press(cellui::Key::Right, cellui::kModCtrl);
  CHECK(f.focused() == f.title("Cello") && f.song().getCurrentTrackId() == f.cello);
  // Past the last branch of a join it is the next one of the join after it.
  f.press(cellui::Key::Right, cellui::kModCtrl);
  CHECK(f.focused() == f.title("Flute") && f.song().getCurrentTrackId() == f.flute);
  // What is of several tracks leaves the current one as it is.
  f.focusTitle("Compressor");
  CHECK(f.song().getCurrentTrackId() == f.flute);
  f.focusTitle("Chorus");
  CHECK(f.song().getCurrentTrackId() == f.violin);
  for (int i = 0; i < 9 && f.focused() != "Sources"; i++) f.press(cellui::Key::Right, cellui::kModCtrl);
  CHECK(f.focused() == "Sources");
  f.press(cellui::Key::Left, cellui::kModCtrl);
  CHECK(f.focused() == "Send Bus");
}

TEST(rack_left_and_right_reach_every_unit) {
  RackTree f;
  f.resize(30, 90);
  f.focusTitle(f.title("Violin"));
  std::vector<std::string> met;
  auto go = [&](int key, const std::string & to) {
    for (int i = 0; i < 400 && f.focused() != to; i++) {
      f.press(key);
      met.push_back(f.focused());
      CHECK(f.focusInView());
    }
    CHECK(f.focused() == to);
  };
  go(cellui::Key::Right, "Add LFO");
  for (auto name : {"Phaser", "Strings", "Compressor", "Tape", "Master", "Send Bus"}) CHECK(std::count(met.begin(), met.end(), name) == 1);
  go(cellui::Key::Left, f.title("Violin"));
}

TEST(rack_first_opens_the_path_of_the_current_track) {
  RackTree f;
  // As the song is first seen.
  const auto file = std::string(TESTS_SCRATCH_DIR) + "/rack_first.xml";
  CHECK(f.controller->saveSongAs(file));
  DriverRack again(file);
  int open = 0, folded = 0;
  for (auto & target : again.driver.findAll(cellui::Role::Button)) {
    const auto & state = again.driver.read(target).state;
    if (state.expanded) ++(*state.expanded ? open : folded);
  }
  CHECK(open > 0 && folded > 0);
  std::filesystem::remove(file);
}

TEST(rack_selection_reveals_a_path_and_folds_nothing) {
  RackTree f;
  f.focusTitle("Phaser");
  f.execute("fold-in-rack");
  f.focusTitle("Compressor");
  f.execute("fold-rack-upstream");
  CHECK(!f.shows("Violin") && !f.shows("Flute"));
  const auto closed = f.width("Phaser");
  CHECK(closed == 0);
  // A track chosen in another view: its branch is shown, the flute's stays hidden, the phaser stays folded.
  f.select(f.cello);
  CHECK(f.shows("Cello") && f.shows("Phaser") && !f.shows("Flute"));
  CHECK(!f.control("Stages").valid());
  const auto before = f.shape();
  f.select(f.violin);
  CHECK(f.shape() == before);
}

// Going round the devices to compare them changes nothing about them.
TEST(rack_focus_moves_leave_the_folding_alone) {
  RackTree f;
  f.focusTitle("Chorus");
  f.execute("fold-in-rack");
  const auto before = f.shape();
  for (auto name : {"Phaser", "Flute", "Compressor", "Cello", "Master", "Violin"}) {
    f.focusTitle(f.title(name));
    CHECK(f.shape() == before);
  }
}

TEST(rack_folds_a_device_a_branch_and_a_join) {
  RackTree f;
  f.focusTitle("Phaser");
  const int open = f.width("Phaser");
  CHECK(f.control("Stages").valid());
  f.press(cellui::Key::Up, cellui::kModAlt);
  CHECK(!f.control("Stages").valid() && f.width("Phaser") < open);
  CHECK(f.focused() == "Phaser");
  f.press(cellui::Key::Enter); // on a folded one
  CHECK(f.control("Stages").valid() && f.width("Phaser") == open);
  // All of the track's devices, none of what they share with others.
  f.focusTitle(f.title("Violin"));
  f.press(cellui::Key::Enter);
  CHECK(!f.control("Stages").valid());
  CHECK(f.width("Chorus") == open);
  f.press(cellui::Key::Enter);
  CHECK(f.control("Stages").valid());
  // From inside a branch the focus goes to the bar that names it now.
  f.focusTitle("Phaser");
  f.execute("fold-rack-upstream");
  CHECK(!f.shows("Violin") && !f.shows("Cello") && f.shows("Flute") && f.shows("Chorus"));
  CHECK(f.focused() == "Strings");
  CHECK(f.note("Strings").find("Violin") != std::string::npos && f.note("Strings").find("Cello") != std::string::npos);
  f.press(cellui::Key::Down, cellui::kModAlt);
  CHECK(f.shows("Violin") && f.shows("Cello") && f.control("Stages").valid());
}

TEST(rack_join_bar_has_a_state_actions_and_a_menu) {
  RackTree f;
  f.focusTitle("Compressor input");
  auto bar = f.widget("Compressor input");
  CHECK(bar && bar->semantics().state.expanded == true);
  CHECK(bar && bar->perform({cellui::Action::Collapse}) == cellui::ActionResult::Applied);
  f.step();
  CHECK(bar && bar->semantics().state.expanded == false);
  CHECK(!f.shows("Strings") && !f.shows("Flute"));
  bool shown = false;
  f.inModalOnKey([&] {
    f.step();
    shown = true;
    CHECK(f.text().find("Show All Branches") != std::string::npos);
    CHECK(f.text().find("Go to Strings") != std::string::npos);
    for (int i = 0; i < 4; i++) f.press(cellui::Key::Down); // to the second branch
    f.press(cellui::Key::Enter);
  });
  f.press(cellui::Key::F10, cellui::kModShift);
  f.step();
  CHECK(shown);
  CHECK(f.shows("Flute") && !f.shows("Strings"));
  CHECK(f.focused() == f.title("Flute"));
}

TEST(rack_focuses_a_path_and_opens_and_folds_all) {
  RackTree f;
  f.execute("focus-rack-path");
  CHECK(f.shows("Violin") && f.shows("Phaser") && f.shows("Compressor") && f.shows("Tape"));
  CHECK(!f.shows("Cello") && !f.shows("Flute"));
  // One chain, whatever the size of the terminal.
  for (int cols : {40, 80, 200}) {
    f.resize(24, cols);
    CHECK(f.at("Phaser").second == f.at("Compressor").second);
  }
  f.execute("open-rack");
  CHECK(f.shows("Cello") && f.shows("Flute") && f.control("Stages").valid());
  f.execute("fold-rack");
  CHECK(f.shows("Cello") && f.shows("Phaser") && !f.control("Stages").valid() && !f.control("Ratio").valid());
}

TEST(rack_follow_mode_shows_the_current_path_and_gives_the_folding_back) {
  RackTree f;
  f.focusTitle("Phaser");
  f.execute("fold-in-rack");
  const auto before = f.shape();
  f.execute("toggle-rack-follow");
  CHECK(f.shows("Violin") && !f.shows("Cello") && !f.shows("Flute"));
  f.press(cellui::Key::Right, cellui::kModCtrl);
  CHECK(f.shows("Cello") && !f.shows("Violin") && f.focused() == f.title("Cello"));
  f.select(f.flute);
  CHECK(f.shows("Flute") && !f.shows("Strings") && f.shows("Compressor"));
  f.execute("toggle-rack-follow");
  CHECK(f.shape() == before);
}

TEST(rack_keeps_the_folding_over_a_resize_and_undo) {
  RackTree f;
  f.focusTitle("Compressor");
  f.execute("fold-in-rack");
  f.focusTitle("Strings");
  f.execute("fold-in-rack");
  const auto before = f.shape();
  for (auto [rows, cols] : {std::pair(12, 30), std::pair(50, 300), std::pair(24, 80)}) {
    f.resize(rows, cols);
    CHECK(f.shape() == before);
  }
  f.focusTitle("Compressor");
  f.execute("remove-effect");
  CHECK(f.count("Compressor") == 0 && f.count("Compressor input") == 0);
  CHECK(!f.focused().empty());
  f.execute("undo");
  CHECK(f.shape() == before);
  f.execute("undo-redo");
  CHECK(f.count("Compressor") == 0);
  f.execute("undo");
  CHECK(f.shape() == before);
}

TEST(rack_unit_that_goes_gives_its_focus_to_another) {
  RackTree f;
  f.focusTitle("Phaser");
  f.execute("delete-track");
  f.step();
  CHECK(f.song().getMasterTrack().getChildByInternalId(f.violin) == nullptr);
  CHECK(!f.focused().empty());
  f.execute("undo");
  f.focusTitle("Phaser");
  f.execute("remove-effect");
  CHECK(f.count("Phaser") == 0);
  CHECK(!f.focused().empty());
}

// On a terminal far narrower than the tree the shared device is under the branch that is looked at.
TEST(rack_shared_device_stays_in_view_as_the_tree_scrolls) {
  RackTree f;
  f.resize(80, 130);
  for (auto name : {"Violin", "Flute"}) {
    f.focusTitle(f.title(name));
    const auto [row, col] = f.at("Compressor");
    CHECK(col >= 0 && col + f.width("Compressor") <= 130);
    CHECK(f.count("Compressor") == 1);
  }
  // It goes no further than its subtree.
  f.focusTitle("Sources");
  CHECK(f.at("Compressor").second < 0);
}

// The control being turned stays under the pointer: neither the wheel nor a selection moves it.
TEST(rack_keeps_still_while_a_control_is_dragged) {
  RackTree f;
  f.resize(40, 120);
  f.focusTitle(f.title("Flute"));
  f.focusTitle("Compressor");
  const auto knob = f.control("Ratio");
  auto widget = findControl(*f.ui, "Ratio", cellui::Role::SpinButton);
  CHECK(knob.valid() && widget);
  if (!widget) return;
  const auto place = widget->screenPosition();
  const int row = place.first + 1, col = place.second + widget->getDim().second / 2;
  f.hold(row, col);
  f.drag(row - 2, col);
  f.wheel(0, col);
  f.select(f.violin);
  CHECK(widget->screenPosition() == place);
  f.letGo(row - 2, col);
}

TEST(rack_press_does_not_move_what_is_pressed) {
  RackTree f;
  f.resize(30, 80);
  f.focusTitle(f.title("Violin"));
  f.focusTitle("Phaser");
  // Partly out of view to the right.
  cellui::Widget * cut = nullptr;
  for (auto & target : f.driver.findAll(cellui::Role::SpinButton)) {
    auto widget = findControl(*f.ui, target.name, cellui::Role::SpinButton);
    if (!widget) continue;
    const auto [row, col] = widget->screenPosition();
    if (row > 0 && row < 25 && col > 0 && col < 78 && col + widget->getDim().second > 79) cut = widget;
  }
  CHECK(cut != nullptr);
  if (!cut) return;
  const auto before = cut->screenPosition();
  f.hold(before.first, before.second + 1);
  CHECK(cut->screenPosition() == before);
}

TEST(rack_adds_an_effect_where_the_focus_is) {
  RackTree f;
  auto & song = f.song();
  auto parentOf = [&](int id) {
    std::function<const Track *(const Track &)> look = [&](const Track & at) -> const Track * {
      for (auto & child : at.getChildren()) {
        if (child->getInternalId() == id) return &at;
        if (auto found = look(*child)) return found;
      }
      return nullptr;
    };
    return look(song.getMasterTrack());
  };
  auto add = [&](const std::string & at) {
    f.focusTitle(f.title(at));
    f.inModal([&] {
      f.step();
      f.press(cellui::Key::Home);
      f.press(cellui::Key::Enter);
    });
    f.execute("add-effect");
    f.step();
  };
  // Downstream of the instrument: before the phaser.
  add("Violin");
  CHECK(parentOf(f.violin)->getChildren().size() == 1);
  CHECK(effectedit::element(song, EffectPlace::track(parentOf(parentOf(f.violin)->getInternalId())->getInternalId())) == "phaser");
  CHECK(f.focusInView());
  f.execute("undo");
  // On the bar of the compressor: it processes what comes together there, the compressor what comes from it.
  add("Compressor input");
  auto & compressor = *song.getMasterTrack().getChildByInternalId(f.compressor);
  CHECK(compressor.getChildren().size() == 1 && compressor.getChildren()[0]->getChildren().size() == 2);
  f.execute("undo");
  CHECK(song.getMasterTrack().getChildByInternalId(f.compressor)->getChildren().size() == 2);
  // On a shared device: after it.
  add("Compressor");
  CHECK(parentOf(f.compressor)->getChildren().size() == 1);
  CHECK(song.getMasterTrack().getChildByInternalId(f.compressor)->getChildren().size() == 2);
}

// A device goes no further than its own chain: across a join it would process other tracks.
TEST(rack_moves_an_effect_only_between_joins) {
  RackTree f;
  const auto before = f.shape();
  for (auto name : {"Phaser", "Compressor"}) {
    f.focusTitle(name);
    f.execute(name == std::string("Phaser") ? "move-effect-down" : "move-effect-up");
    CHECK(f.shape() == before);
    CHECK(f.focused() == name);
  }
}

// The returns are added after the whole tree, effects around everything included.
TEST(rack_master_says_which_returns_join_it) {
  RackTree f;
  effectedit::replace(f.song(), EffectPlace::bus(0), {"reverb", {}});
  effectedit::replace(f.song(), EffectPlace::bus(1), {"", {}});
  f.step();
  CHECK(f.note("Master").find("A Reverb") != std::string::npos);
  CHECK(f.at("Tape").first < f.at("Master").first);
  f.focusTitle("Master");
  f.press(cellui::Key::Enter);
  CHECK(f.focused() == "Send Bus");
}

// One surface: what is beside scrolls with it.
TEST(rack_scrolls_as_one_surface) {
  RackTree f;
  f.resize(20, 260);
  f.focusTitle(f.title("Violin"));
  const auto violin = f.at("Violin"), cello = f.at("Cello");
  f.wheel(5, 1);
  const int by = violin.first - f.at("Violin").first;
  CHECK(by > 0 && cello.first - f.at("Cello").first == by);
  f.wheel(5, 1, false);
  CHECK(f.at("Violin") == violin);
  // The scrollbar is in the last column.
  f.hold(15, 259);
  f.letGo(15, 259);
  CHECK(f.at("Violin").first < violin.first);
}
