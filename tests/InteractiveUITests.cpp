#include <cellui/TestBackend.h>
#include <cellui/Utf8.h>
#include "ui/Glyphs.h"
#include "TestFramework.h"
#include "../src/effects/Equalizer.h"
#include "../src/effects/EffectEdits.h"
#include "../src/util/FloatText.h"
#include "../src/ui/RackPanel.h"
#include <cellui/Semantics.h>
#include "../src/ui/PerformanceProfile.h"
#include "../src/ui/ScopeRefresh.h"
#include "../src/ui/LevelMeter.h"
#include "../src/ui/TrackStatus.h"

#include "DriverUIFixture.h"
#include "InteractiveUIFixture.h"

#include "../src/instruments/Oscillator.h"
#include "../src/model/Clip.h"
#include "../src/model/ChordMovement.h"
#include "../src/model/DefaultSong.h"
#include "../src/model/Group.h"
#include "../src/instruments/FM.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/playback/ClipPlayer.h"
#include "../src/ui/SongSettings.h"

#include <filesystem>
#include <functional>
#include <fstream>

using namespace terminal_ui_test;


TEST(terminal_ui_presents_a_frame_with_its_focus_and_planes) {
  UIFixture f;
  CHECK(f.terminal.frameCount() >= 1);
  CHECK(f.terminal.info().focus == "clip-grid");
  CHECK(!f.terminal.info().planes.children.empty());
  CHECK(f.terminal.frame().rows() == 40);
}

TEST(terminal_ui_tab_switches_view_and_moves_focus) {
  DriverUI f;
  CHECK(f.text().find("File  Edit  Track") != std::string::npos);
  CHECK(f.ui->getView() == UI::View::LIVE);
  f.press('\t');
  CHECK(f.ui->getView() == UI::View::ARRANGEMENT);
  CHECK(f.text().find(" master") != std::string::npos);
  CHECK(f.text().find("00 │") != std::string::npos);
  if (f.focus() != "pattern-editor") f.otherWindow();
  CHECK(f.focus() == "pattern-editor");
}

TEST(terminal_ui_follows_a_resize) {
  DriverUI f;
  f.resize(30, 90);
  CHECK(f.driver.app().rows() == 30);
  CHECK(f.driver.app().cols() == 90);
  CHECK(!f.text().empty());
}

// A scope's title is on the scope's own plane, so a resize leaves exactly one of each.
TEST(terminal_ui_scope_titles_survive_resizes) {
  auto count = [](const std::string & text, const char * word) {
    size_t n = 0;
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) n++;
    return n;
  };
  for (auto view : {UI::View::LIVE, UI::View::ARRANGEMENT}) {
    DriverUI f(fixture("center_note.xml"), view);
    for (auto [rows, cols] : {std::pair{46, 130}, std::pair{40, 125}, std::pair{50, 150}}) {
      f.resize(rows, cols);
      auto text = f.text();
      CHECK(count(text, "Spectrum") == 1);
      CHECK(count(text, "DirAC") == 1);
      if (view == UI::View::ARRANGEMENT) CHECK(count(text, "Level") == 1);
    }
  }
}

// The pattern editor moves its cursor down the screen without scrolling until
// it comes within the scroll margin of the bottom, then scrolls to keep it
// there.
TEST(terminal_ui_scrolls_only_within_the_margin_of_the_bottom) {
  constexpr int kMargin = 3;
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();  // the pattern editor
  auto rows = patternRows(f);
  size_t visible = rows.size();
  CHECK(visible > 2 * kMargin);
  CHECK(!rows.empty() && rows[0] == 0);

  size_t steps = 0;
  while (steps < 64 && patternRows(f)[0] == 0) {
    f.press(cellui::Key::Down);
    steps++;
  }
  CHECK(steps == visible - kMargin);
  int cursor_line = static_cast<int>(steps) - patternRows(f)[0];
  CHECK(cursor_line == static_cast<int>(visible) - 1 - kMargin);
}

// kill-region on an empty clip slot removes its stop button, a second press
// has nothing left, and toggle-stop-button brings it back.
TEST(terminal_ui_clip_grid_stop_button_is_removed_and_restored) {
  DriverUI f(fixture("terminal_ui_live.xml"), UI::View::LIVE);
  // The clip grid's first slot: columns after the 30-column outline panel.
  auto has_stop = [&] {
    const std::string slot = f.columns(2, 30, 48);
    return slot.find(glyph::kStop) != std::string::npos;
  };
  CHECK(has_stop());
  f.press(cellui::Key::Delete);
  CHECK(!has_stop());
  f.press(cellui::Key::Delete);
  CHECK(!has_stop());
  f.execute("toggle-stop-button");
  CHECK(has_stop());
}

// The row under a track's clips shows what input the track monitors, and stops
// when the monitor is turned off.
TEST(terminal_ui_clip_grid_status_shows_the_monitored_input) {
  auto count = [](const std::string & text, const char * symbol) {
    size_t n = 0;
    for (size_t at = text.find(symbol); at != std::string::npos; at = text.find(symbol, at + 1)) n++;
    return n;
  };
  DriverUI notes(fixture("terminal_ui_live.xml"), UI::View::LIVE);
  notes.press(cellui::Key::Down); // selects the track, which live notes then play
  CHECK(count(notes.text(), glyph::kKeyboard) == 1);
  CHECK(count(notes.text(), glyph::kMicrophone) == 0);
  notes.press('i');
  CHECK(count(notes.text(), glyph::kKeyboard) == 0);

  // Auto on an audio track waits for it to be armed; In always hears the input.
  DriverUI audio(fixture("sample_track_clip.xml"), UI::View::LIVE);
  CHECK(count(audio.text(), glyph::kMicrophone) == 0);
  audio.press('i');
  CHECK(count(audio.text(), glyph::kMicrophone) == 1);
  CHECK(count(audio.text(), glyph::kKeyboard) == 0);
}

// The stop button in the status row stops its own track, whichever is selected,
// and only when the release is on it too.
TEST(terminal_ui_clip_grid_status_stop_button_stops_its_track) {
  UIFixture f(repoSong("demo3.xml"), UI::View::LIVE);
  auto track_ids = f.controller->getSong().getPlayableTrackIds();
  CHECK(track_ids.size() > 1);
  f.press(cellui::Key::Down);
  auto selected = f.controller->getSong().getCurrentTrackId();
  CHECK(selected == track_ids[0]);
  // The status row is the one with the monitored track's keyboard; the second
  // column starts a column's width and its gutter after the first.
  int row = 0;
  while (row < 39 && f.line(static_cast<size_t>(row)).find(glyph::kKeyboard) == std::string::npos) row++;
  int col = 0;
  while (col < 119 && f.terminal.frame().at(row, col).text != glyph::kKeyboard) col++;
  const int stop = col + 17 - 2;
  auto mouse = [&](int x, cellui::Input::Kind kind) {
    f.terminal.pushMouse(row, x, cellui::Key::Button1, 0, kind);
    f.ui->step();
  };
  auto & player = f.controller->getClipPlayer();
  auto queued = [&](int track_id) {
    auto heads = player.playheads();
    auto it = heads.find(track_id);
    return it != heads.end() && it->second.queued_clip == -1;
  };
  mouse(stop, cellui::Input::Kind::PRESS);
  CHECK(!queued(track_ids[1]));
  mouse(stop + 5, cellui::Input::Kind::RELEASE);
  CHECK(!queued(track_ids[1]));

  mouse(stop, cellui::Input::Kind::PRESS);
  mouse(stop, cellui::Input::Kind::RELEASE);
  CHECK(queued(track_ids[1]));
  CHECK(!queued(track_ids[0]));
  CHECK(f.controller->getSong().getCurrentTrackId() == selected);
}

TEST(clip_progress_of_a_loop_counts_its_passes_and_of_a_one_shot_the_time_left) {
  ClipPlayer::Playhead head;
  head.clip_index = 0;
  head.row = 3; // the fourth, which counts as it plays
  head.elapsed = 35;
  head.length = 16;
  head.looping = true;
  auto loop = clipProgress(head, 4, 0.125f);
  CHECK(loop && loop->looping && loop->fraction == 0.25f && loop->before == "2" && loop->after == "4");
  head.row = 15; // the last
  CHECK(clipProgress(head, 4, 0.125f).value_or(ClipProgress{}).fraction == 1.0f);
  head.length = 6; // a beat and a half
  CHECK(clipProgress(head, 4, 0.125f).value_or(ClipProgress{}).after == "1.5");

  head.looping = false;
  head.length = 640;
  head.row = head.elapsed = 159;
  auto shot = clipProgress(head, 4, 0.125f);
  CHECK(shot && !shot->looping && shot->fraction == 0.25f && shot->before.empty() && shot->after == "1:01");

  head.row = head.elapsed = -1; // a one-shot that has ended
  CHECK(!clipProgress(head, 4, 0.125f));
  head.row = 3; // a fresh take: a row, but no pass
  CHECK(!clipProgress(head, 4, 0.125f));
}

// The row between the clip slots and the Sends says how far each track's clip is.
TEST(terminal_ui_clip_grid_track_status_follows_the_playing_clip) {
  DriverUI f(fixture("terminal_ui_live.xml"), UI::View::LIVE);
  auto & song = f.controller->getSong();
  const auto track_id = song.getPlayableTrackIds()[0];
  auto shows = [&](const std::string & what) { return f.text().find(what) != std::string::npos; };
  auto play = [&](int clock, bool looping, bool playing = true) {
    {
      Song::Edit edit(song, "loop");
      song.getClips(track_id)[7].setLooping(looping);
    }
    PlaybackInfo info;
    info.setIsPlaying(playing);
    if (playing) info.setTempo(120);
    LiveTrackInfo live;
    live.clip_index = 7;
    info.setLiveTracks({{track_id, live}});
    info.setLiveClock(clock);
    f.controller->setPlaybackInfo(info);
    f.step();
  };
  CHECK(!shows("◔") && !shows("◑"));
  play(9, true); // the second row of the second pass of eight rows
  CHECK(shows("1 ◔  2"));
  play(11, true);
  CHECK(shows("1 ◑  2"));
  play(15, true); // its last row
  CHECK(shows("1 ●  2"));
  play(4, false);
  CHECK(shows("██") && shows("0:01"));
  play(4, false, false); // paused, it holds still, its time by the song's tempo
  CHECK(shows("██") && shows("0:01"));
  play(9, false); // it has played through
  CHECK(!shows("██") && !shows("0:0"));
}

// Left/Right on the Sends row walk the cursor between the A and B dials, and
// the highlight follows.
TEST(terminal_ui_clip_grid_sends_highlight_follows_the_cursor) {
  // From the first column, each row in turn: a Right press changes the picture
  // (on the Sends row it moves between the dials, not the column).
  for (int down = 1; down < 24; down++) {
    UIFixture f(fixture("terminal_ui_live.xml"), UI::View::LIVE);
    auto snapshot = [&] {
      std::string out;
      const auto & frame = f.terminal.frame();
      for (int y = 0; y < frame.rows(); y++) {
        for (int x = 0; x < frame.cols(); x++) {
          const auto & cell = frame.at(y, x);
          out += cell.text + f.bg(y, x) + (cell.fg ? std::to_string(cell.fg->getRed() + 256 * cell.fg->getGreen() + 65536 * cell.fg->getBlue()) : "") + ';';
        }
      }
      return out;
    };
    for (int i = 0; i < down; i++) f.press(cellui::Key::Down);
    auto before = snapshot();
    f.press(cellui::Key::Right);
    CHECK(snapshot() != before);
  }
}

// set-song-scale lists scales that the tuning can represent without
// collisions. Choosing Otonal in a supported tuning says so on the status line,
// and saving writes it to the song file.
TEST(terminal_ui_set_song_scale_lists_scales_and_saves_the_choice) {
  namespace fs = std::filesystem;
  auto song = fs::path(TESTS_SCRATCH_DIR) / "terminal_ui_scale_scratch.xml";
  fs::copy_file(fixture("center_note.xml"), song, fs::copy_options::overwrite_existing);
  auto read = [&] {
    std::ifstream in(song);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
  };
  CHECK(read().find("scale=\"") == std::string::npos);

  DriverUI f(song.string(), UI::View::ARRANGEMENT);
  CHECK(f.controller->getSong().getTuning() == Tuning::EDO12);
  bool listed_12 = false;
  f.inModal([&] {
    f.step();
    listed_12 = true;
    const auto dialog = f.driver.modal();
    CHECK(f.driver.findPart(dialog, cellui::Role::ListItem, "Major").valid());
    CHECK(!f.driver.findPart(dialog, cellui::Role::ListItem, "Otonal").valid());
    CHECK(!f.driver.findPart(dialog, cellui::Role::ListItem, "Utonal").valid());
    f.press(cellui::Key::Escape);
  });
  f.execute("set-song-scale");
  CHECK(listed_12);
  CHECK(f.controller->getSong().getScale() == Scale::NONE);

  f.controller->getSong().setTuning(Tuning::EDO53);
  f.step();
  f.inModal([&] {
    f.step();
    const auto dialog = f.driver.modal();
    for (const char * name : {"None (chromatic)", "Major", "Minor", "Otonal", "Utonal"}) {
      CHECK(f.driver.findPart(dialog, cellui::Role::ListItem, name).valid());
    }
    // The list starts on the scale in use, None.
    CHECK(f.driver.read(f.driver.findPart(dialog, cellui::Role::ListItem, "None (chromatic)")).state.selected);
    for (int i = 0; i < 3; i++) f.press(cellui::Key::Down);
    f.press(cellui::Key::Enter);
  });
  f.execute("set-song-scale");
  CHECK(f.text().find("Scale Otonal") != std::string::npos);

  f.ctrl('x');
  f.ctrl('s');
  CHECK(read().find("scale=\"otonal\"") != std::string::npos);
  fs::remove(song);
}

// A modal dialog frosts everything behind it, and closing it gives the screen
// back as it was.
TEST(terminal_ui_modal_dialog_shows_the_screen_behind_it_through_a_backdrop) {
  UIFixture f;
  f.terminal.emulateBackdrops(true); // as a terminal shows one
  auto menu = f.terminal.text().find("File");
  CHECK(menu != std::string::npos);
  auto sharp = f.terminal.frame().at(0, 0);
  auto hasScrim = [&] {
    std::function<bool(const cellui::PlaneInfo &)> find = [&](const cellui::PlaneInfo & node) {
      for (auto & plane : node.children)
        if (plane.name == "scrim" || find(plane)) return true;
      return false;
    };
    return find(f.terminal.info().planes);
  };
  CHECK(!hasScrim());

  auto red = [](const cellui::CellBuffer::Cell & cell) { return cell.fg.value_or(cellui::Color()).getRed(); };
  auto green = [](const cellui::CellBuffer::Cell & cell) { return cell.fg.value_or(cellui::Color()).getGreen(); };
  f.inModal([&] {
    f.ui->step();
    CHECK(hasScrim());
    auto frosted = f.terminal.frame().at(0, 0);
    CHECK(frosted.fg.has_value() && sharp.fg.has_value());
    CHECK(red(frosted) != red(sharp) || green(frosted) != green(sharp));
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  CHECK(!hasScrim());
  auto back = f.terminal.frame().at(0, 0);
  CHECK(red(back) == red(sharp) && green(back) == green(sharp) && back.text == sharp.text);
}

// The app only sets what is behind a modal dialog aside; the backend applies
// the backdrop.
TEST(terminal_ui_modal_dialog_gives_the_backend_the_screen_behind_it_as_a_layer) {
  UIFixture f;
  CHECK(f.terminal.info().backdrops.empty());
  f.inModal([&] {
    f.ui->step();
    const auto & layers = f.terminal.info().backdrops;
    CHECK(layers.size() == 1);
    CHECK(layers[0].backdrop.active());
    CHECK(layers[0].cells.toPlainText().find("File") != std::string::npos);
    CHECK(layers[0].cells.toPlainText().find("About") == std::string::npos);
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  CHECK(f.terminal.info().backdrops.empty());
}

// Where the terminal shows images stretched over cells, the backdrop is
// pictures of the screen behind, in tiles, and the dialog stays text.
#ifndef _WIN32  // Fails on Windows CI (no pictures come out); cause not found yet.
TEST(terminal_ui_modal_backdrop_is_pictures_where_the_terminal_shows_them) {
  cellui::DisplayInfo display;
  display.pictures = true;
  display.cell_px_height = 20;
  display.cell_px_width = 10;
  UIFixture f("", UI::View::LIVE, display);
  f.terminal.emulateBackdrops(true);
  size_t before = f.terminal.images().size();
  f.inModal([&] {
    f.ui->step();
    size_t stretched = 0;
    for (auto & p : f.terminal.images()) stretched += p.image->stretched();
    CHECK(stretched > 0);
    CHECK(f.terminal.images().size() > before);
    CHECK(f.terminal.frame().at(0, 0).image > 0);
    CHECK(f.text().find("About") != std::string::npos);
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  for (auto & p : f.terminal.images()) CHECK(!p.image->stretched());
}
#endif

// The note cursor is a border where the display draws one (a kitty terminal), a tint where not.
TEST(terminal_ui_note_cursor_is_a_cell_border_where_the_display_draws_borders) {
  for (bool borders : {false, true}) {
    cellui::DisplayInfo display;
    display.pictures = true;
    display.cell_px_height = 20;
    display.cell_px_width = 10;
    display.cell_borders = borders;
    UIFixture f(fixture("center_note.xml"), UI::View::ARRANGEMENT, display);
    f.otherWindow(); // the pattern editor
    f.ui->step();
    CHECK(f.terminal.info().borders.empty() != borders);
  }
}

// A backend that reports releases (a window, a kitty-protocol terminal) sends
// the release of the Enter that ran the command after the dialog is open; it
// must not close it.
TEST(terminal_ui_info_dialog_ignores_key_releases) {
  DriverUI f;
  f.inModal([&] {
    const cellui::Input releases[] = {cellui::keyInput(cellui::Key::Enter, 0, cellui::Input::Kind::RELEASE),
                                      cellui::keyInput('q', 0, cellui::Input::Kind::RELEASE)};
    f.driver.sendKeys(releases);
    f.step();
    CHECK(f.focus() == "info-dialog");
    const cellui::Input enter[] = {cellui::keyInput(cellui::Key::Enter, 0, cellui::Input::Kind::PRESS)};
    f.driver.sendKeys(enter);
    f.step();
  });
  f.execute("about");
  CHECK(f.focus() != "info-dialog");
}

// The about dialog leaves the mouse to the terminal, to select its text with,
// and so a click doesn't close it; it takes the mouse back when closed.
TEST(terminal_ui_info_dialog_leaves_the_mouse_to_the_terminal) {
  UIFixture f;
  CHECK(!f.terminal.nativeSelection());
  f.inModal([&] {
    f.ui->step();
    CHECK(f.terminal.nativeSelection());
    f.terminal.pushMouse(20, 60, cellui::Key::Button1);
    f.ui->step();
    CHECK(f.terminal.info().focus == "info-dialog");
    f.press(cellui::Key::Escape);
  });
  f.execute("about");
  CHECK(!f.terminal.nativeSelection());
}

// A choice dialog's entries show over its raised box.
TEST(terminal_ui_choice_dialog_entries_show_over_the_raised_box) {
  DriverUI f;
  f.inModal([&] {
    f.step();
    const auto dialog = f.driver.find(cellui::Role::Dialog, "Pick one");
    CHECK(f.driver.findPart(dialog, cellui::Role::ListItem, "Alpha entry").valid());
    CHECK(f.driver.findPart(dialog, cellui::Role::ListItem, "Beta entry").valid());
    // Drawn over the box, not only there.
    CHECK(f.text().find("Pick one") != std::string::npos);
    CHECK(f.text().find("Alpha entry") != std::string::npos);
    CHECK(f.text().find("Beta entry") != std::string::npos);
  });
  f.ui->showChoiceDialog("Pick one", {"Alpha entry", "Beta entry"}, 0, [](int) {});
}

TEST(terminal_ui_ctrl_keypad_operators_change_the_track_instrument) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.controller->getSong().addInstrument(std::make_unique<Oscillator>(WaveformType::SINE));
  auto instrument_id = [&] {
    auto & song = f.controller->getSong();
    auto track = song.getMasterTrack().getChildren().front();
    return dynamic_cast<const InstrumentTrack &>(*track).getInstrumentId();
  };
  if (f.focus() != "pattern-editor") f.otherWindow();
  CHECK(f.focus() == "pattern-editor");
  int before = instrument_id();
  f.press(cellui::Key::KpMultiply, kModCtrl);
  CHECK(instrument_id() == before + 1);
  f.press(cellui::Key::KpDivide, kModCtrl);
  CHECK(instrument_id() == before);
}

TEST(terminal_ui_next_and_previous_instrument_commands_change_the_track_instrument) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.controller->getSong().addInstrument(std::make_unique<Oscillator>(WaveformType::SINE));
  auto instrument_id = [&] {
    auto track = f.controller->getSong().getMasterTrack().getChildren().front();
    return dynamic_cast<const InstrumentTrack &>(*track).getInstrumentId();
  };
  if (f.focus() != "pattern-editor") f.otherWindow();
  int before = instrument_id();
  f.execute("next-instrument");
  CHECK(instrument_id() == before + 1);
  f.execute("next-instrument");
  CHECK(instrument_id() == before + 1);
  f.execute("previous-instrument");
  CHECK(instrument_id() == before);
}

// A song file with no tracks still opens, draws in both views and takes keys.
TEST(terminal_ui_song_without_tracks_does_not_crash) {
  for (auto view : {UI::View::LIVE, UI::View::ARRANGEMENT}) {
    DriverUI f(fixture("terminal_ui_no_tracks.xml"), view);
    for (int key : {cellui::Key::Down, cellui::Key::Up, cellui::Key::Right, cellui::Key::Left, static_cast<int>('c'), cellui::Key::Enter}) f.press(key);
    f.press('\t');
    f.otherWindow();
    for (int key : {cellui::Key::Down, cellui::Key::Right, static_cast<int>('c'), cellui::Key::Delete}) f.press(key);
    CHECK(!f.text().empty());
  }
}

// delete-track keeps the last track.
TEST(terminal_ui_delete_track_keeps_the_last_track) {
  DriverUI f;
  f.execute("delete-track");
  f.execute("delete-track");
  CHECK(f.controller->getSong().getPlayableTrackIds().size() == 1);
}

// Switching away from Live View hides the clip grid and switching back shows
// it again.
TEST(terminal_ui_clip_grid_is_hidden_in_arrangement_view_and_back_in_live_view) {
  DriverUI f;
  auto sendsShown = [&]() { return f.text().find("Sends") != std::string::npos; };
  CHECK(sendsShown());
  f.press('\t');
  CHECK(!sendsShown());
  f.press('\t', cellui::kModShift);
  CHECK(sendsShown());
}

TEST(info_line_shows_quality_and_its_evidence_without_a_fictitious_terminal_refresh) {
  UIFixture f;
  // TestBackend defaults to a graphical display with unknown refresh.
  // Explicitly model a terminal whose transport has not been measured yet.
  cellui::LinkStatus unmeasured;
  unmeasured.cadence = cellui::transportCadence();
  f.terminal.setLinkStatus(unmeasured);
  f.ui->step();
  CHECK(f.terminal.text().find("Link: Full") != std::string::npos);
  CHECK(f.terminal.text().find("1/") == std::string::npos);
  cellui::LinkStatus slow;
  slow.cadence = cellui::transportCadence();
  slow.quality_level = cellui::QualityLevel::REDUCED;
  slow.description = "480 kB/s, RTT 38 ms";
  slow.quality_available = true;
  f.terminal.setLinkStatus(slow);
  f.ui->step();
  CHECK(f.terminal.text().find("Link: Reduced, 480 kB/s, RTT 38 ms") != std::string::npos);
  CHECK(f.terminal.text().find("1/") == std::string::npos);
  CHECK(f.terminal.text().find("(pinned)") == std::string::npos);
  cellui::LinkStatus full;
  full.cadence = cellui::transportCadence();
  full.description = "not limiting, RTT 3 ms";
  full.quality_available = true;
  f.terminal.setLinkStatus(full);
  f.ui->step();
  CHECK(f.terminal.text().find("Link: not limiting, RTT 3 ms") != std::string::npos);
  f.terminal.setLinkStatus(cellui::LinkStatus{});
  f.ui->step();
  CHECK(f.terminal.text().find("Link: n/a") != std::string::npos);
}

TEST(quality_and_graphical_cadence_can_be_pinned_independently) {
  UIFixture f;
  cellui::LinkStatus status;
  status.cadence = cellui::graphicalCadence(240, cellui::RefreshSource::MODE);
  f.terminal.setLinkStatus(status);
  f.ui->setQualityPin(cellui::QualityLevel::FULL);
  f.ui->setCadencePin(4);
  f.ui->step();
  CHECK(f.terminal.text().find("Link: Full (pinned), 1/4") != std::string::npos);
  CHECK(f.terminal.text().find("1/4") != std::string::npos);
  CHECK(f.terminal.linkStatus().quality_pinned);
  CHECK(f.terminal.linkStatus().cadence.physical_swap_interval == 4);
  f.ui->setQualityPin(cellui::QualityLevel::LOW);
  f.ui->step();
  CHECK(f.terminal.text().find("Link: Low (pinned)") != std::string::npos);
  CHECK(f.terminal.linkStatus().cadence.requested_divisor == 4);
  f.ui->setCadencePin(std::nullopt);
  CHECK(f.terminal.linkStatus().quality_level == cellui::QualityLevel::LOW);
  CHECK(!f.terminal.linkStatus().cadence.requested_divisor);
  f.ui->setQualityPin(std::nullopt);
  f.ui->step();
  CHECK(f.terminal.text().find("(pinned)") == std::string::npos);
}

TEST(a_change_of_quality_asks_for_a_frame) {
  UIFixture f;
  size_t frames = 0;
  f.terminal.setFrameHandler([&](int64_t) { frames++; });
  cellui::LinkStatus slow;
  slow.quality_level = cellui::QualityLevel::LOW;
  f.terminal.setLinkStatus(slow);
  f.terminal.eventLoop().iterate(false);
  CHECK(frames == 1);
}

TEST(profile_uses_quality_not_refresh_or_divisor_and_prioritizes_interaction_and_meters) {
  using cellui::QualityLevel;
  for (auto quality : {QualityLevel::FULL, QualityLevel::ECONOMY, QualityLevel::REDUCED, QualityLevel::LOW, QualityLevel::MINIMAL}) {
    for (double hz : {25., 30., 50., 59.997, 120., 240.}) {
      for (unsigned divisor : {1u, 2u, 3u, 4u, 7u}) {
        cellui::RenderingBudget budget{cellui::graphicalCadence(hz, cellui::RefreshSource::MODE, divisor),
                                      cellui::qualityBudgetFor(quality, true)};
        auto profile = profileFor(budget.quality);
        CHECK(profile.scopes == (quality <= QualityLevel::REDUCED ? ScopeMode::CONTINUOUS :
                                 quality == QualityLevel::LOW ? ScopeMode::HOVER : ScopeMode::PAUSED));
        CHECK(profile.scope_period == std::chrono::milliseconds(quality >= QualityLevel::REDUCED ? 40 : 0));
        CHECK(profile.direct_meters == (quality >= QualityLevel::REDUCED));
        CHECK(profile.page_scroll == (quality >= QualityLevel::LOW));
        CHECK(scopeRuns(profile.scopes, false) == (quality <= QualityLevel::REDUCED));
        CHECK(scopeRuns(profile.scopes, true) == (quality != QualityLevel::MINIMAL));
      }
    }
  }
}

TEST(scope_refresh_uses_elapsed_time_and_recovers_without_waiting) {
  using namespace std::chrono_literals;
  ScopeRefresh rate;
  const auto start = ScopeRefresh::Clock::time_point{};
  rate.setPeriod(40ms);
  CHECK(rate.due(start));
  rate.completed(start);
  CHECK(!rate.due(start + 39ms));
  CHECK(rate.due(start + 40ms));
  rate.completed(start + 40ms);
  rate.setPeriod(0ms);
  CHECK(rate.due(start + 41ms));
  rate.setPeriod(40ms);
  rate.reset();
  CHECK(rate.due(start + 41ms));
}

TEST(interval_meter_preserves_the_highest_reading_and_clipping_between_frames) {
  level_meter::IntervalMeter meter;
  meter.feed(0.01f);
  meter.feed(1.0f, true);
  meter.feed(0.0f);
  auto reading = meter.take();
  CHECK(reading.level == 0.0f && reading.peak == 1.0f && reading.clipped);
  reading = meter.take();
  CHECK(reading.level == 0.0f && reading.peak == 0.0f && !reading.clipped);
  CHECK(meter.atRest());
}

TEST(channel_meter_direct_readings_keep_transients_until_presented) {
  ChannelLevels levels;
  levels.setDirect(true);
  auto now = std::chrono::steady_clock::now();
  levels.feed({0.8f, 0.1f}, now);
  levels.feed({0.0f, 0.2f}, now);
  levels.present();
  auto readings = levels.readings(2);
  CHECK(readings[0].fraction == 0.0f);
  CHECK(readings[0].peak == level_meter::fraction(0.8f));
  CHECK(readings[1].fraction == level_meter::fraction(0.2f));
  CHECK(readings[1].peak == readings[1].fraction);
  levels.present();
  CHECK(levels.readings(1)[0].peak == 0.0f);
}

TEST(channel_meter_retains_a_pending_peak_across_a_measurement_mode_change) {
  ChannelLevels levels;
  levels.setDirect(true);
  auto now = std::chrono::steady_clock::now();
  levels.feed({1.0f}, now);
  levels.feed({0.0f}, now);
  levels.setDirect(false);
  levels.feed({0.0f}, now);
  levels.present();
  CHECK(levels.readings(1)[0].peak == 1.0f);
}

TEST(paused_scope_panel_stays_readable_when_resized) {
  cellui::StyleProvider styles;
  cellui::CellBuffer cells(10, 40);
  cellui::SurfacePlane root(cells, styles);
  ScopePanel panel(root, "Spectrum");
  panel.resize(6, 36).move(1, 0);
  panel.setPaused(true);
  root.refresh();
  CHECK(cells.toPlainText().find("Spectrum - Paused") != std::string::npos);
  panel.resize(6, 10);
  root.refresh();
  CHECK(cells.toPlainText().find("Paused") != std::string::npos);
  panel.resize(6, 36);
  panel.setPaused(false);
  root.refresh();
  CHECK(cells.toPlainText().find("Paused") == std::string::npos);
}

TEST(track_meter_intervals_preserve_a_clip_and_peak_across_snapshots_for_both_views) {
  TrackMeterIntervals intervals;
  PlaybackInfo info;
  info.setTrackInfo({{7, TrackInfo(true, true, 1.0f)}, {8, TrackInfo(true, false, 0.1f)}});
  intervals.feed(info);
  info.setTrackInfo({{7, TrackInfo(false, false, 0.0f)}, {8, TrackInfo(true, false, 0.2f)}});
  intervals.feed(info);
  intervals.present();
  CHECK(intervals.reading(7).clipped && intervals.reading(7).peak == 1.0f);
  CHECK(intervals.reading(7).level == 0.0f);
  CHECK(intervals.reading(8).level == level_meter::fraction(0.2f));
  intervals.present();
  CHECK(!intervals.reading(7).clipped && intervals.reading(7).peak == 0.0f);
}

TEST(low_quality_preserves_basic_hover_but_stops_optional_pointer_shapes) {
  UIFixture f;
  CHECK(f.terminal.hoverReported() && f.terminal.shapesFollowed());
  cellui::LinkStatus slow;
  slow.quality_level = cellui::QualityLevel::LOW;
  slow.quality_available = true;
  slow.cadence = cellui::transportCadence();
  f.terminal.setLinkStatus(slow);
  f.ui->step();
  CHECK(f.terminal.hoverReported() && !f.terminal.shapesFollowed());
  cellui::LinkStatus fast;
  fast.quality_available = true;
  fast.cadence = cellui::transportCadence();
  f.terminal.setLinkStatus(fast);
  f.ui->step();
  CHECK(f.terminal.hoverReported() && f.terminal.shapesFollowed());
}

TEST(level_meter_steps_are_whole_steps_of_what_can_be_drawn) {
  CHECK(level_meter::steps(0.0f, 48) == 0 && level_meter::steps(1.0f, 48) == 48);
  CHECK(level_meter::steps(0.5f, 48) == 24);
  // A ripple of a 256th of the meter is no step in 48 (or 96) levels, most of the time.
  CHECK(level_meter::steps(0.680f, 48) == level_meter::steps(0.682f, 48));
  CHECK(level_meter::steps(-1.0f, 48) == 0 && level_meter::steps(2.0f, 48) == 48);
}

TEST(level_meter_step_hold_keeps_a_step_through_a_ripple_and_follows_a_real_move) {
  level_meter::StepHold hold;
  CHECK(hold.update(0.5f, 48) == 24);
  // A ripple of a third of a step either way around the boundary changes nothing.
  for (int i = 0; i < 20; i++) CHECK(hold.update(i % 2 ? 0.5f + 0.3f / 48.0f : 0.5f - 0.3f / 48.0f, 48) == 24);
  // A whole step away it moves; silence and full scale are reached exactly.
  CHECK(hold.update(0.5f + 1.1f / 48.0f, 48) == 25);
  CHECK(hold.update(0.0f, 48) == 0 && hold.update(1.0f, 48) == 48);
}

TEST(info_line_shows_the_tempo_and_signature_after_the_position_and_follows_the_arrangement) {
  DriverUI f;
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "set up");
    song.setTempo(100);
    song.setTimeSignature({2, 4});
    song.setTempoChange(16, 80);
    song.setSignatureChange(16, {12, 8});
  }
  f.step();
  auto info_line = [&]() {
    for (const auto & line : f.lines())
      if (line.find("voices:") != std::string::npos) return line;
    return std::string();
  };
  auto line = info_line();
  CHECK(line.find("1.1.1 \xE2\x99\xA9"
                  "100 2/4") != std::string::npos);
  f.controller->setEditPosition(16);
  f.step();
  CHECK(info_line().find("\xE2\x99\xA9"
                         "80 12/8") != std::string::npos);
}

// The track-name reader on the clip grid's header shows what is typed (it
// once sat under the grid's own header plane).
TEST(terminal_ui_clip_grid_track_rename_shows_the_typed_name) {
  DriverUI f(fixture("terminal_ui_live.xml"), UI::View::LIVE);
  f.execute("rename-track");
  f.type("abc");
  f.press(cellui::Key::Enter);
  // Editing a name leaves no copy of the old one under the field.
  f.execute("rename-track");
  f.type("Qz");
  const std::string row = f.columns(1, 30, 70);
  CHECK(row.find("abcQz") != std::string::npos);
  CHECK(row.find("abc") == row.rfind("abc"));
  CHECK(row.find("...") == std::string::npos && row.find("\xE2\x80\xA6") == std::string::npos); // the number is not ellipsized
  f.press(cellui::Key::Escape);
}

// The pattern editor's heading shares the clip grid's track-name field: what is
// typed shows, and the old name is not left under it.
TEST(terminal_ui_pattern_editor_track_rename_shows_the_typed_name) {
  DriverUI f(fixture("terminal_ui_live.xml"), UI::View::LIVE);
  f.otherWindow();
  f.execute("rename-track");
  f.type("abc");
  f.press(cellui::Key::Enter);
  f.execute("rename-track");
  f.type("Qz");
  auto text = f.text();
  CHECK(text.find("abcQz") != std::string::npos);
  CHECK(text.find("T0 abc") == std::string::npos || text.find("T0 abcQz") != std::string::npos);
  f.press(cellui::Key::Escape);
}

// The settings page shows every song-wide setting; a choice field steps with the arrows and Enter applies what differs, in
// one edit, saying what changed.
TEST(terminal_ui_song_settings_shows_every_setting_and_applies_the_choices) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto & song = f.controller->getSong();
  CHECK(song.getScale() == Scale::NONE);
  f.inModal([&] {
    f.step();
    const auto dialog = f.driver.find(cellui::Role::Dialog, "Song settings");
    std::vector<std::string> fields;
    for (const auto & part : f.driver.parts(dialog)) fields.push_back(part.name);
    for (const char * label : {"Key", "Scale", "Tuning system", "Time signature", "Launch quantization", "Tempo"}) {
      CHECK(std::find(fields.begin(), fields.end(), label) != fields.end());
      CHECK(f.text().find(label) != std::string::npos);
    }
    f.press(cellui::Key::Tab); // the scale
    f.press(cellui::Key::Right);
    f.press(cellui::Key::Enter);
  });
  f.execute("song-settings");
  CHECK(song.getScale() == Scale::MAJOR);
  CHECK(f.text().find("Scale Major") != std::string::npos);
}

// The key is a wheel: a song with no key of its own is in C, and the arrows turn it to the names of the song's tuning.
TEST(terminal_ui_song_settings_key_wheel_turns_from_c) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto & song = f.controller->getSong();
  CHECK(Note::keyToString(song.getTuning(), song.getKey()) == "C");
  CHECK(Note::keyToString(Song().getTuning(), Song().getKey()) == "C");
  const auto names = songsettings::keyNames(song.getTuning());
  CHECK(names.size() > 2 && names[0] == "C");
  f.inModal([&] {
    f.step();
    CHECK(f.text().find(names[1]) != std::string::npos); // the neighbours show
    f.press(cellui::Key::Right);
    f.press(cellui::Key::Right);
    f.press(cellui::Key::Enter);
  });
  f.execute("song-settings");
  CHECK(Note::keyToString(song.getTuning(), song.getKey()) == names[2]);
}

// A drop-down opened near the dialog's lower edge is not cut off by it: the list reaches past the dialog's rim.
TEST(terminal_ui_song_settings_drop_down_may_cross_the_dialog_boundary) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto fields = songsettings::fieldsFor(f.controller->getSong());
  const auto & scales = fields[songsettings::SCALE].options;
  CHECK(scales.size() > 4);
  f.inModal([&] {
    f.step();
    auto row_of = [&](const std::string & text) {
      auto lines = f.lines();
      for (size_t y = 0; y < lines.size(); y++)
        if (lines[y].find(text) != std::string::npos) return static_cast<int>(y);
      return -1;
    };
    int tempo_row = row_of("Tempo");
    CHECK(tempo_row >= 0);
    f.press(cellui::Key::Tab); // the scale
    // The list is a loop of its own inside the key that opens it: look at it there.
    std::string listed;
    int last_row = -1;
    // It opens on the key below, so the script waits out the turn that delivers the key.
    f.driver.nextTurn([] {});
    f.inModal([&] {
      f.step();
      listed = f.text();
      last_row = row_of(scales.back());
    });
    f.press(' ');
    // Every entry is shown, the last of them below the dialog's last field.
    for (auto & name : scales) CHECK(listed.find(name) != std::string::npos);
    CHECK(last_row > tempo_row);
    f.press(cellui::Key::Escape);
  });
  f.execute("song-settings");
}

// A click in the dialog is the dialog's: the widget under it keeps the focus.
TEST(terminal_ui_song_settings_clicks_leave_the_focus_under_the_dialog) {
  UIFixture f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto before = f.terminal.info().focus;
  f.inModal([&] {
    f.ui->step();
    for (int y = 2; y < 38; y += 6)
      for (int x : {3, 60, 115}) {
        f.terminal.pushMouse(y, x, cellui::Key::Button1);
        f.terminal.pushMouse(y, x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
        f.ui->step();
      }
    f.press(cellui::Key::Escape);
  });
  f.execute("song-settings");
  CHECK(f.terminal.info().focus == before);
}

TEST(terminal_ui_song_settings_cancel_changes_nothing) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto & song = f.controller->getSong();
  f.inModal([&] {
    f.step();
    f.press(cellui::Key::Tab);
    f.press(cellui::Key::Right);
    f.press(cellui::Key::Escape);
  });
  f.execute("song-settings");
  CHECK(song.getScale() == Scale::NONE);
}

TEST(song_settings_check_and_apply_the_fields_together) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  auto & song = f.controller->getSong();
  auto values = [&] {
    std::vector<std::string> out;
    for (auto & field : songsettings::fieldsFor(song)) out.push_back(field.initial);
    return out;
  };
  CHECK(songsettings::check(values()).empty());
  CHECK(songsettings::apply(song, values()) == "Song settings unchanged");

  auto bad = values();
  bad[songsettings::TEMPO] = "10";
  CHECK(!songsettings::check(bad).empty());
  bad = values();
  bad[songsettings::TIME_SIGNATURE] = "0/4";
  CHECK(!songsettings::check(bad).empty());
  bad = values();
  bad[songsettings::LAUNCH_QUANTIZATION] = "-1";
  CHECK(!songsettings::check(bad).empty());
  bad = values();
  bad[songsettings::KEY] = "H";
  CHECK(!songsettings::check(bad).empty());
  bad = values();
  bad[songsettings::SCALE] = scaleLabel(Scale::SIKAH); // a Babylonian or Arabic mode out of tune in 12-EDO
  bad[songsettings::TUNING] = "12-EDO";
  if (!scaleSupportsTuning(Scale::SIKAH, Tuning::EDO12)) CHECK(!songsettings::check(bad).empty());
  CHECK(songsettings::apply(song, bad) == "" || scaleSupportsTuning(Scale::SIKAH, Tuning::EDO12));

  auto v = values();
  v[songsettings::KEY] = "d";
  v[songsettings::TIME_SIGNATURE] = "3/4";
  v[songsettings::LAUNCH_QUANTIZATION] = "8";
  v[songsettings::TEMPO] = "90";
  CHECK(songsettings::check(v).empty());
  songsettings::apply(song, v);
  CHECK(Note::keyToString(song.getTuning(), song.getKey()) == "D");
  CHECK(song.getTimeSignature().toString() == "3/4");
  CHECK(song.getLaunchQuantization() == 8);
  CHECK(song.getTempo() == 90);

  // The limiter is a property of the song: on by default, and the page's "0" turns it off.
  CHECK(song.getLimiter());
  CHECK(songsettings::fieldsFor(song)[songsettings::LIMITER].initial == "1");
  v[songsettings::LIMITER] = "0";
  CHECK(songsettings::apply(song, v).find("Limiter off") != std::string::npos);
  CHECK(!song.getLimiter());
  CHECK(songsettings::fieldsFor(song)[songsettings::LIMITER].initial == "0");

  // The key is spelled in the tuning the page asks for, which moves the song there first.
  v = values();
  v[songsettings::TUNING] = "31-EDO";
  v[songsettings::KEY] = "Bb";
  CHECK(songsettings::check(v).empty());
  songsettings::apply(song, v);
  CHECK(edoStepsFor(song.getTuning()) == 31);
  CHECK(Note::keyToString(song.getTuning(), song.getKey()) == "B♭");
}

// set-song-key sets the key from its argument, in the song's tuning.
TEST(terminal_ui_set_song_key_takes_a_note_name) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.execute("set-song-key");
  f.press('a', kModCtrl); // the prompt starts with the key in use
  f.press('k', kModCtrl);
  f.type("F#");
  f.press(cellui::Key::Enter);
  CHECK(Note::keyToString(f.controller->getSong().getTuning(), f.controller->getSong().getKey()) == "F♯");
}

// A right press opens a context menu where the pointer is; a choice runs once it has closed.
TEST(terminal_ui_right_click_in_the_pattern_editor_opens_its_menu_and_runs_the_choice) {
  UIFixture f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.otherWindow(); // the pattern editor
  f.ui->step();
  const auto before = f.line(10);
  CHECK(before.find("C-4") != std::string::npos);
  f.inModal([&] {
    f.ui->step();
    for (const char * label : {"Cut", "Copy", "Paste", "Transpose Up", "Transpose Down"}) CHECK(f.text().find(label) != std::string::npos);
    for (int i = 0; i < 3; i++) f.press(cellui::Key::Down); // past Cut, Copy, Paste: the separator is skipped
    f.press(cellui::Key::Down);
    f.press(cellui::Key::Enter);
  });
  f.terminal.pushMouse(10, 8, cellui::Key::Button3);
  f.ui->step();
  CHECK(f.line(10) != before);
}

TEST(terminal_ui_right_click_on_a_track_heading_offers_the_track_and_escape_changes_nothing) {
  UIFixture f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.otherWindow();
  f.ui->step();
  const auto before = f.line(10);
  f.inModal([&] {
    f.ui->step();
    for (const char * label : {"Monitor", "Mute", "Solo", "Arm for Recording"}) CHECK(f.text().find(label) != std::string::npos);
    CHECK(f.text().find("Transpose Up") == std::string::npos);
    f.press(cellui::Key::Escape);
  });
  f.terminal.pushMouse(8, 8, cellui::Key::Button3);
  f.ui->step();
  CHECK(f.line(10) == before);
}

TEST(terminal_ui_right_click_in_the_clip_grid_offers_the_track_on_its_header_and_the_slot_on_a_slot) {
  UIFixture f(fixture("center_note.xml"));
  f.ui->step();
  int opened = 0;
  f.inModal([&] {
    opened++;
    f.ui->step();
    for (const char * label : {"Monitor", "Mute", "Solo", "Rename Track...", "Stop Track Clips"}) CHECK(f.text().find(label) != std::string::npos);
    f.press(cellui::Key::Escape);
  });
  f.terminal.pushMouse(1, 33, cellui::Key::Button3);
  f.ui->step();
  CHECK(opened == 1);
  f.inModal([&] {
    opened++;
    f.ui->step();
    for (const char * label : {"Paste", "Toggle Stop Button"}) CHECK(f.text().find(label) != std::string::npos);
    CHECK(f.text().find("Rename Clip...") == std::string::npos); // an empty slot has no clip to rename
    f.press(cellui::Key::Escape);
  });
  f.terminal.pushMouse(3, 33, cellui::Key::Button3);
  f.ui->step();
  CHECK(opened == 2);
}

TEST(messages_buffer_shows_the_status_history_and_is_left_with_q) {
  DriverUI f;
  f.controller->log("First message");
  f.controller->log("Second message\nwith two lines");
  f.step();
  CHECK(f.controller->messageLog().entries().size() >= 2);
  auto song = f.controller->getCurrentSongName();

  CHECK(f.controller->sendCommand("view-echo-area-messages"));
  f.step();
  CHECK((f.controller->getActiveBufferKind() == Buffer::Kind::MESSAGES));
  CHECK(f.focus() == "messages");
  CHECK(f.text().find("First message") != std::string::npos);
  CHECK(f.text().find("with two lines") != std::string::npos);
  CHECK(f.text().find("*Messages*") != std::string::npos);
  // The song is still the active one, playing underneath.
  CHECK(f.controller->getCurrentSongName() == song);
  // A new message shows at the end.
  f.controller->log("Third message");
  f.step();
  CHECK(f.text().find("Third message") != std::string::npos);

  f.press('q');
  CHECK(!(f.controller->getActiveBufferKind() == Buffer::Kind::MESSAGES));
  CHECK(f.focus() != "messages");
  CHECK(f.text().find("First message") == std::string::npos);
  CHECK(f.controller->getCurrentSongName() == song);
}

// The buffer selects and copies by itself, so the mouse stays the application's (the menu works), and after it too.
TEST(messages_buffer_leaves_the_mouse_to_the_application) {
  UIFixture f;
  CHECK(f.controller->sendCommand("view-echo-area-messages"));
  f.ui->step();
  CHECK(!f.terminal.nativeSelection());
  f.press('q');
  CHECK(!f.terminal.nativeSelection());
}

// Finds the screen row and column where a message's text starts in the buffer (the row that starts with a time).
static bool messageAt(UIFixture & f, const std::string & text, int & row, int & col) {
  for (size_t y = 1; y < 40; y++) {
    auto at = f.line(y).find(text);
    if (at == std::string::npos || f.line(y).find(':') == std::string::npos || f.line(y).find(':') > at) continue;
    row = static_cast<int>(y);
    col = static_cast<int>(at);
    return true;
  }
  return false;
}

TEST(messages_buffer_selects_all_and_copies_it_to_the_clipboard) {
  UIFixture f;
  f.controller->log("alpha message");
  f.controller->log("beta message");
  CHECK(f.controller->sendCommand("view-echo-area-messages"));
  f.ui->step();
  // Nothing selected: a copy says so and puts nothing on the clipboard.
  f.meta('w');
  CHECK(f.terminal.clipboardText().empty());
  f.ctrl('x');
  f.press('h');
  f.meta('w');
  const std::string copied = f.terminal.clipboardText();
  CHECK(copied.find("alpha message\n") != std::string::npos);
  CHECK(copied.find("beta message") != std::string::npos);
  // The copy ends the selection.
  f.terminal.setClipboardText("");
  f.meta('w');
  CHECK(f.terminal.clipboardText().empty());
}

TEST(messages_buffer_selects_with_the_mouse_and_the_keyboard) {
  UIFixture f;
  f.controller->log("alpha message");
  f.controller->log("beta message");
  CHECK(f.controller->sendCommand("view-echo-area-messages"));
  f.ui->step();
  int row = 0, col = 0;
  CHECK(messageAt(f, "alpha message", row, col));
  // A drag over the first word.
  f.terminal.pushMouse(row, col, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(row, col + 5);
  f.ui->step();
  f.terminal.pushMouse(row, col + 5, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  f.meta('w');
  CHECK(f.terminal.clipboardText() == "alpha");
  // A click that goes nowhere selects nothing.
  f.terminal.setClipboardText("");
  f.terminal.pushMouse(row, col, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(row, col, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  f.meta('w');
  CHECK(f.terminal.clipboardText().empty());
  // Set the mark, move down a row, copy: from the first row shown to the same column below.
  f.controller->log("gamma");
  f.ui->step();
  f.ctrl(' ');
  f.press(cellui::Key::Down);
  f.press(cellui::Key::Down);
  f.meta('w');
  const std::string rows = f.terminal.clipboardText();
  CHECK(std::count(rows.begin(), rows.end(), '\n') == 2);
}

// The mouse is the application's here, so the menu bar answers a click.
TEST(messages_buffer_leaves_the_menu_working) {
  UIFixture f;
  CHECK(f.controller->sendCommand("view-echo-area-messages"));
  f.ui->step();
  const std::string before = f.text();
  auto file = f.line(0).find("File");
  CHECK(file != std::string::npos);
  f.terminal.pushMouse(0, static_cast<int>(file) + 1, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(0, static_cast<int>(file) + 1, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(f.text() != before);
}

TEST(messages_buffer_is_a_buffer_to_switch_among) {
  DriverUI f;
  auto names = f.controller->getBufferNames();
  CHECK(std::find(names.begin(), names.end(), "*Messages*") != names.end());
  // Only the song counts as a buffer that kill-buffer may not close.
  CHECK(!f.controller->killActiveBuffer());
  auto song = f.controller->getCurrentSongName();
  f.controller->cycleBuffer(true);
  CHECK((f.controller->getActiveBufferKind() == Buffer::Kind::MESSAGES));
  // The buffer in front is the messages, the current song is still the song.
  CHECK(f.controller->getActiveBufferName() == "*Messages*");
  CHECK(f.controller->getCurrentSongName() == song);
  CHECK(f.controller->getSongNames().size() == 1);
  f.controller->cycleBuffer(true);
  CHECK(!(f.controller->getActiveBufferKind() == Buffer::Kind::MESSAGES));
  f.controller->switchToBuffer("*Messages*");
  CHECK(f.controller->killActiveBuffer());
  CHECK(!(f.controller->getActiveBufferKind() == Buffer::Kind::MESSAGES));
}

TEST(messages_buffer_draws_a_note_name_with_its_comma_arrow_in_the_arrow_hue) {
  UIFixture f;
  f.controller->logNotes("B\xE2\x86\x91", " (up a comma)");
  f.ui->step();
  auto & entries = f.controller->messageLog().entries();
  CHECK(!entries.empty());
  CHECK(entries.back().text() == "B\xE2\x86\x91 (up a comma)");
  CHECK(f.controller->sendCommand("view-echo-area-messages"));
  f.ui->step();
  for (size_t y = 0; y < 40; y++) {
    auto at = f.line(y).find("B\xE2\x86\x91 (up a comma)");
    // The status line says it too, so take the buffer's row: the one that starts with a time.
    if (at == std::string::npos || f.line(y).find(':') == std::string::npos) continue;
    const int col = static_cast<int>(at);
    auto & letter = f.terminal.frame().at(static_cast<int>(y), col);
    auto & arrow = f.terminal.frame().at(static_cast<int>(y), col + 1);
    auto & rest = f.terminal.frame().at(static_cast<int>(y), col + 3);
    CHECK(letter.fg && arrow.fg && rest.fg);
    if (!letter.fg || !arrow.fg || !rest.fg) return;
    // The name is plain like the rest; only the arrow has a hue of its own.
    CHECK(letter.fg->getRed() == rest.fg->getRed() && letter.fg->getGreen() == rest.fg->getGreen() && letter.fg->getBlue() == rest.fg->getBlue());
    CHECK(arrow.fg->getRed() != letter.fg->getRed() || arrow.fg->getGreen() != letter.fg->getGreen() || arrow.fg->getBlue() != letter.fg->getBlue());
    return;
  }
  CHECK(false); // no row of the buffer showed the message
}

TEST(a_styled_message_reaches_the_status_line_in_its_colour_and_the_log_as_text) {
  UIFixture f;
  cellui::StyledLine line;
  line.add("Key ").add("C", cellui::TextRole::PLAIN, cellui::Color("#ff0000"));
  f.controller->log(line);
  f.ui->step();
  CHECK(f.controller->messageLog().entries().back().text() == "Key C");
  const int last = static_cast<int>(f.lines().size()) - 1;
  auto at = f.line(static_cast<size_t>(last)).find("Key C");
  CHECK(at != std::string::npos);
  auto & cell = f.terminal.frame().at(last, static_cast<int>(at) + 4);
  CHECK(cell.fg && cell.fg->getRed() > cell.fg->getGreen() + 100);
}

// Caps Lock is the note-off key of the pattern editor, so the display is told to leave its lock off after a press.
TEST(caps_lock_in_the_pattern_editor_has_the_display_release_the_lock) {
  UIFixture f("", UI::View::ARRANGEMENT);
  // Through the application's own loop turn, as run() reads keys (step() reads them itself).
  auto turn = [&](int key) {
    f.terminal.pushKey(key);
    f.app->step();
  };
  if (f.terminal.info().focus != "pattern-editor") f.otherWindow();
  CHECK(f.terminal.info().focus == "pattern-editor");
  turn('x');
  CHECK(f.terminal.capsLockReleases() == 0);
  turn(cellui::Key::CapsLock);
  CHECK(f.terminal.capsLockReleases() == 1);
  // Another widget leaves the lock to the display.
  f.otherWindow();
  CHECK(f.terminal.info().focus != "pattern-editor");
  turn(cellui::Key::CapsLock);
  CHECK(f.terminal.capsLockReleases() == 1);
}

// With a group track selected, both launch commands act on the scene the cursor is in.
TEST(terminal_ui_launch_from_a_group_uses_the_cursor_scene) {
  for (const char * command : {"launch-scene", "launch-clip"}) {
    DriverUI f;
    auto & song = f.controller->getSong();
    song.setScale(Scale::OTONAL);
    auto group = std::make_unique<Group>();
    std::vector<int> parts;
    for (int i = 0; i < 2; i++) parts.push_back(group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId());
    const int stack = song.addTrack(std::move(group)).getInternalId();
    for (auto id : parts) {
      for (int scene = 0; scene < 2; scene++) {
        Clip clip(id);
        clip.setLength(16);
        clip.getLeafPattern().setNote(0, 0, Note(5 * 53, 100, 0));
        song.addClip(std::move(clip));
      }
    }
    f.step();
    f.otherWindow(); // to the pattern editor, or the outline
    for (int i = 0; i < 3 && f.focus() != "pattern-editor"; i++) f.otherWindow();
    for (auto id : parts) f.controller->focusUndoneClip(id, 1, 0);
    for (int i = 0; i < 6 && song.getCurrentTrackId() != stack; i++) f.press(cellui::Key::Left, kModCtrl);
    CHECK(song.getCurrentTrackId() == stack);
    f.execute(command);
    for (auto id : parts) {
      CHECK(f.controller->getClipPlayer().clipHighlight(id, 0) == ClipHighlight::NONE);
      CHECK(f.controller->getClipPlayer().clipHighlight(id, 1) != ClipHighlight::NONE);
    }
  }
}

TEST(terminal_ui_quit_asks_before_leaving_unsaved_changes) {
  DriverUI clean;
  clean.driver.command("quit");
  CHECK(clean.ui->shouldClose());

  DriverUI dirty;
  {
    Song::Edit edit(dirty.controller->getSong(), "set time signature");
    dirty.controller->getSong().setTimeSignature(TimeSignature::parse("3/4").value_or(TimeSignature()));
  }
  CHECK(dirty.controller->hasAnyUnsavedChanges());
  dirty.driver.command("quit");
  CHECK(!dirty.ui->shouldClose());
}

namespace {

cellui::Widget * findControl(const cellui::Widget & root, const std::string & name, cellui::Role role) {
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

} // namespace

TEST(terminal_ui_equalizer_opens_in_the_rack_with_the_focus_on_it) {
  DriverEqualizer f;
  CHECK(f.ui->getView() == UI::View::RACK);
  CHECK(f.text().find("Equalizer") != std::string::npos);
  CHECK(f.control("Equalizer", cellui::Role::Button).valid());
  CHECK(f.control("Response", cellui::Role::Group).valid());
}

// The chord graph shows the scale's chords, moves among them and sounds them on the current track.
TEST(terminal_ui_chord_graph_shows_and_sounds_the_scales_chords) {
  DriverUI f;
  f.controller->getSong().setScale(Scale::OTONAL);
  std::chrono::steady_clock::time_point now{};
  f.controller->setClock([&now] { return now; });
  auto struck = [&] {
    std::vector<int> out;
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto note = dynamic_cast<const PlaybackControlEvent *>(event.get());
      if (note && note->getType() == PlaybackControlEvent::PLAY_NOTE) out.push_back(note->getParameter3());
    }
    return out;
  };
  bool shown = false;
  f.inModal([&] {
    shown = true;
    f.step();
    struck();
    CHECK(f.text().find("Chords of the Otonal scale") != std::string::npos);
    CHECK(f.text().find("C harmonic seventh") != std::string::npos);
    const auto dialog = f.driver.modal();
    CHECK(dialog.valid());
    // The chord under the cursor is the dialog's first part.
    auto cursor = [&] {
      const auto parts = f.driver.parts(dialog);
      return parts.empty() ? std::string() : parts.front().name;
    };
    // Its chords have found their places, named with the degrees that play them.
    for (int frame = 0; frame < 300; frame++) f.step();
    CHECK(f.text().find("C harmonic seventh (C)") != std::string::npos);
    // The denser layout can hide unselected labels to prevent overlaps.
    // Visit F using the graph's sequential navigation rather than assuming
    // its label has room in the initial viewport, and check its details.
    const auto & song = f.controller->getSong();
    const chords::ScaleChords scale(song.getScale(), song.getTuning(), song.getKey(), song.getBorrowedChords());
    const auto count = chords::chordsOffered(scale).size();
    f.press(cellui::Key::Home);
    bool found_f = false;
    for (std::size_t node = 0; node < count; ++node) {
      if (cursor().rfind("F harmonic seventh (", 0) == 0) {
        found_f = true;
        CHECK(f.text().find("F harmonic seventh:") != std::string::npos);
        break;
      }
      f.press(cellui::Key::PageDown);
    }
    CHECK(found_f);
    f.press(cellui::Key::Home);
    const auto first = cursor();
    f.press(cellui::Key::End); // looking at another chord sounds nothing
    CHECK(cursor() != first);
    CHECK(struck().empty());
    f.press(cellui::Key::Enter);
    now += std::chrono::seconds(1);
    f.controller->chordPlayer().tick();
    CHECK(struck().size() >= 3); // the whole chord, or triad
    // Following an edge sounds the chord at its other end, whichever way that lies.
    const auto heard = cursor();
    for (int key : {cellui::Key::Left, cellui::Key::Right, cellui::Key::Up, cellui::Key::Down}) {
      if (cursor() == heard) f.press(key, cellui::kModShift);
    }
    CHECK(cursor() != heard);
    now += std::chrono::seconds(1);
    f.controller->chordPlayer().tick();
    CHECK(struck().size() >= 3); // the whole chord, or triad
  });
  f.execute("chord-graph");
  CHECK(shown);
}

TEST(terminal_ui_chord_graph_of_a_scale_without_chords_says_so) {
  DriverUI f;
  f.controller->getSong().setScale(Scale::MAJOR);
  bool shown = false;
  f.inModal([&] { shown = true; });
  f.execute("chord-graph");
  CHECK(!shown);
  CHECK(f.text().find("The scale has no chords") != std::string::npos);
}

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

// A song with a group of two tracks, an effect around the group and one around its first track.
struct RackColumns : DriverRack {
  int group, first, second;
  EffectPlace around_group, around_first;
  RackColumns() : around_group(EffectPlace::track(0)), around_first(EffectPlace::track(0)) {
    auto made = std::make_unique<Group>();
    made->setName("Strings");
    first = made->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
    second = made->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
    auto & song = controller->getSong();
    group = song.addTrack(std::move(made)).getInternalId();
    around_group = effectedit::add(song, group, {"chorus", {}});
    around_first = effectedit::add(song, first, {"phaser", {}});
    song.setCurrentTrackId(first);
    step();
  }
  int count(const std::string & name) {
    int out = 0;
    for (auto & target : driver.findAll(cellui::Role::Button)) out += target.name == name;
    return out;
  }
  std::string focused() {
    for (auto & target : driver.findAll(cellui::Role::Button))
      if (driver.read(target).state.focused) return target.name;
    return {};
  }
};

TEST(rack_shows_an_effect_once_in_the_column_of_what_it_is_around) {
  RackColumns f;
  f.driver.resize(60, 400);
  f.step();
  CHECK(f.count("Chorus") == 1);
  CHECK(f.count("Phaser") == 1);
  // Both tracks lead to the group, which leads to the master as the other tracks do.
  CHECK(f.count("→ Strings") == 2);
  f.focusTitle("→ Strings");
  f.press(cellui::Key::Enter);
  CHECK(f.focused() == "Strings");
  CHECK(f.song().getCurrentTrackId() == f.first);
}

TEST(rack_column_with_the_focus_is_the_current_track) {
  RackColumns f;
  f.press(cellui::Key::Right, cellui::kModCtrl);
  CHECK(f.song().getCurrentTrackId() == f.second);
  f.press(cellui::Key::Left, cellui::kModCtrl);
  CHECK(f.song().getCurrentTrackId() == f.first);
  // The track chosen elsewhere takes the focus along.
  f.song().setCurrentTrackId(f.second);
  f.step();
  f.press(cellui::Key::Left, cellui::kModCtrl);
  CHECK(f.song().getCurrentTrackId() == f.first);
}

TEST(rack_left_and_right_reach_every_column) {
  RackColumns f;
  f.focusTitle("Master");
  for (int i = 0; i < 200 && f.focused() != "Sources"; i++) f.press(cellui::Key::Right);
  CHECK(f.focused() == "Sources");
  for (int i = 0; i < 400 && f.focused() != "Strings"; i++) {
    f.press(cellui::Key::Left);
    // What has the focus is always in view.
    const auto at = f.driver.app().input().focused();
    CHECK(at != nullptr);
    if (!at) break;
    const auto [row, col] = at->screenPosition();
    CHECK(row >= 0 && row < 40 && col >= 0 && col < 120);
  }
  CHECK(f.focused() == "Strings");
}

TEST(rack_folded_column_shows_its_titles_and_opens_at_one) {
  RackColumns f;
  f.focusTitle("Phaser");
  CHECK(f.control("Stages").valid());
  f.execute("fold-rack-column");
  CHECK(!f.control("Stages").valid());
  CHECK(f.control("Phaser", cellui::Role::Button).valid());
  f.focusTitle("Phaser");
  f.press(cellui::Key::Enter);
  CHECK(f.control("Stages").valid());
  CHECK(f.focused() == "Phaser");
}

TEST(rack_column_that_goes_gives_its_focus_to_another) {
  RackColumns f;
  f.focusTitle("Phaser");
  f.execute("delete-track");
  f.step();
  CHECK(f.song().getMasterTrack().getChildByInternalId(f.first) == nullptr);
  CHECK(!f.focused().empty());
  f.execute("undo");
  f.focusTitle("Phaser");
  f.execute("remove-effect");
  CHECK(f.count("Phaser") == 0);
  CHECK(!f.focused().empty());
}

// The wheel over a column, and its scrollbar, move that column alone.
TEST(rack_columns_scroll_each_by_itself) {
  RackFixture f;
  effectedit::replace(f.song(), EffectPlace::bus(0), {"reverb", {}});
  effectedit::replace(f.song(), EffectPlace::bus(1), {"delay", {}});
  f.terminal.resize(20, 140);
  f.goTo("Send Bus");
  auto rowOf = [&](const std::string & name) {
    auto title = f.control(name, cellui::Role::Button);
    return title ? title->screenPosition().first : -1000;
  };
  const auto [top, left] = f.control("Send Bus", cellui::Role::Button)->screenPosition();
  const int start = rowOf("B  Delay"), beside = rowOf("Add effect");
  f.terminal.pushMouse(top + 2, left, cellui::Key::Button5);
  f.ui->step();
  CHECK(rowOf("B  Delay") < start);
  CHECK(rowOf("Add effect") == beside);
  CHECK(rowOf("Send Bus") == top);
  const int bar = left + f.control("Send Bus", cellui::Role::Button)->getDim().second;
  f.terminal.pushMouse(top + 1, bar, cellui::Key::Button1);
  f.terminal.pushMotion(top + 1, bar);
  f.terminal.pushMouse(top + 1, bar, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(rowOf("B  Delay") == start);
}

TEST(rack_half_wide_units_share_a_slot_and_change_places) {
  RackFixture f;
  auto & song = f.song();
  const int id = song.getCurrentTrackId();
  effectedit::add(song, id, {"distortion", {}});
  effectedit::add(song, id, {"chorus", {}});
  effectedit::add(song, id, {"tremolo", {}});
  f.terminal.resize(50, 140);
  f.ui->step();
  auto at = [&](const std::string & name) { return f.control(name, cellui::Role::Button)->screenPosition(); };
  // The instrument is before the first of them; the next two are side by side.
  const auto left = at("Chorus"), right = at("Distortion");
  CHECK(left.first == right.first && left.second < right.second);
  f.terminal.pushMouse(left.first, left.second + 6, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMotion(right.first, right.second + 6);
  f.ui->step();
  f.terminal.pushMouse(right.first, right.second + 6, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(at("Distortion") == left);
  CHECK(at("Chorus") == right);
  // On a screen that holds one of them the focus brings the other in.
  f.terminal.resize(24, 60);
  f.goTo("Distortion");
  CHECK(at("Distortion").second >= 0 && at("Distortion").second < 6);
  f.press(cellui::Key::Down);
  f.ui->step();
  CHECK(at("Chorus").second >= 0 && at("Chorus").second < 10);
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

TEST(tab_goes_round_the_three_views) {
  DriverUI f;
  CHECK(f.ui->getView() == UI::View::LIVE);
  f.press(cellui::Key::Tab);
  CHECK(f.ui->getView() == UI::View::ARRANGEMENT);
  f.press(cellui::Key::Tab);
  CHECK(f.ui->getView() == UI::View::RACK);
  CHECK(f.focus() == "effects-rack");
  f.press(cellui::Key::Tab, cellui::kModShift);
  CHECK(f.ui->getView() == UI::View::ARRANGEMENT);
  f.press(cellui::Key::Tab);
  f.press(cellui::Key::Tab);
  CHECK(f.ui->getView() == UI::View::LIVE);
}

TEST(terminal_ui_edit_equalizer_says_when_the_track_has_none) {
  DriverUI f(fixture("center_note.xml"), UI::View::ARRANGEMENT);
  f.execute("edit-equalizer");
  CHECK(f.ui->getView() == UI::View::ARRANGEMENT);
  CHECK(f.text().find("no equalizer on the current track") != std::string::npos);
}

// A group has a Live View column of its own, before its tracks': its slots launch theirs together, and what needs one
// track's clips is refused.
TEST(terminal_ui_clip_grid_group_column_stands_for_its_tracks) {
  DriverUI f;
  auto & song = f.controller->getSong();
  song.setScale(Scale::OTONAL);
  auto group = std::make_unique<Group>();
  group->setName("Stack");
  std::vector<int> parts;
  for (int i = 0; i < 2; i++) parts.push_back(group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId());
  const int stack = song.addTrack(std::move(group)).getInternalId();
  for (auto id : parts) {
    Clip clip(id);
    clip.setLength(16);
    clip.getLeafPattern().setNote(0, 0, Note(5 * 53, 100, 0));
    song.addClip(std::move(clip));
  }
  const auto columns = song.getClipColumnIds();
  CHECK(columns.size() == 5);
  CHECK(columns[2] == stack && columns[3] == parts[0] && columns[4] == parts[1]);

  f.step();
  for (int i = 0; i < 4 && f.focus() != "clip-grid"; i++) f.otherWindow();
  for (int i = 0; i < 4; i++) f.press(cellui::Key::Left);
  for (int i = 0; i < 2; i++) f.press(cellui::Key::Right);
  CHECK(song.getCurrentTrackId() == stack);

  auto & player = f.controller->getClipPlayer();
  f.press(cellui::Key::Enter);
  for (auto id : parts) CHECK(player.clipHighlight(id, 0) != ClipHighlight::NONE);
  CHECK(song.getCurrentTrackId() == stack);

  f.execute("toggle-mute");
  for (auto id : parts) CHECK(dynamic_cast<const LeafTrack &>(*song.getMasterTrack().getChildByInternalId(id)).isMuted());

  f.execute("kill-region");
  for (auto id : parts) CHECK(!song.getClips(id)[0].isEmpty());
  CHECK(song.getClips(stack).size() == 0);

  f.execute("toggle-track-collapse");
  CHECK(song.getClipColumnIds().size() == 3 && song.getClipColumnIds()[2] == stack);
  CHECK(song.getPlayableTrackIds().size() == 4);
  f.execute("toggle-track-collapse");
  CHECK(song.getClipColumnIds() == columns);
}

// With no clips the editor's rows draw nothing, and the headings alone say where each track and group is.
TEST(terminal_ui_live_view_pattern_editor_selects_a_group_with_no_clips) {
  auto plain = Controller::new_song_content;
  Controller::new_song_content = fillDefaultSong;
  UIFixture f;
  Controller::new_song_content = plain;
  auto & song = f.controller->getSong();
  for (int i = 0; i < 3; i++) f.ui->step();
  int stack = -1;
  for (auto id : song.getClipColumnIds()) {
    if (song.isGroupTrack(id)) stack = id;
  }
  const auto parts = song.getPlayableTrackIdsUnder(stack);
  CHECK(parts.size() == 2);

  auto click = [&](const std::string & label) {
    for (int y = 0; y < f.terminal.rows(); y++) {
      auto line = f.line(static_cast<size_t>(y));
      auto at = line.find(label);
      if (at == std::string::npos) continue;
      const int x = cellui::utf8::displayWidth(line.substr(0, at));
      f.terminal.pushMouse(y, x, cellui::Key::Button1);
      f.terminal.pushMouse(y, x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
      f.ui->step();
      return true;
    }
    return false;
  };
  CHECK(click("T A S 1"));
  CHECK(parts.size() == 2 && song.getCurrentTrackId() == parts[1]);
  CHECK(click("group"));
  CHECK(song.getCurrentTrackId() == stack);

  f.controller->sendCommand("toggle-edit-arm");
  f.ui->step();
  f.press('z');
  f.press('q');
  for (auto id : parts) CHECK(song.getClips(id).size() == 1 && !song.getClips(id)[0].isEmpty());
}

TEST(terminal_ui_a_source_is_routed_from_the_rack_and_shows_under_its_track) {
  UIFixture f(fixture("fm_reference_sine.xml"), UI::View::LIVE);
  auto & song = f.controller->getSong();
  const int id = song.getMasterTrack().getChildren()[0]->getInternalId();
  song.setCurrentTrackId(id);
  song.addInstrument(std::make_unique<FM>());
  song.editTrack(id, [](Track & track) { dynamic_cast<InstrumentTrack &>(track).setInstrumentId(1); });
  f.ui->step();

  f.execute("show-sources");
  f.execute("add-effect");
  f.ui->step();
  CHECK(song.getSources().size() == 1);
  CHECK(f.text().find("LFO 1") != std::string::npos);
  CHECK(f.text().find("0 routings") != std::string::npos);

  CHECK(song.setRoutings(id, {{"lfo1", "fm.index", false, -2.0f, false}}));
  f.ui->step();
  CHECK(f.text().find("1 routing") != std::string::npos);

  f.execute("edit-routings");
  f.ui->step();
  CHECK(f.text().find("Modulation index") != std::string::npos);
  CHECK(f.text().find("this track") != std::string::npos);

  auto click = [&](const std::string & what) {
    const auto lines = f.lines();
    for (size_t y = 0; y < lines.size(); y++)
      if (const auto at = lines[y].find(what); at != std::string::npos) {
        const int x = cellui::utf8::displayWidth(lines[y].substr(0, at));
        f.terminal.pushMouse(static_cast<int>(y), x, cellui::Key::Button1);
        f.terminal.pushMouse(static_cast<int>(y), x, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
        f.ui->step();
        f.ui->step();
        return true;
      }
    return false;
  };
  CHECK(click("Both"));
  CHECK(song.getRoutings(id).size() == 1 && song.getRoutings(id)[0].two_sided);
  CHECK(click("▸ "));
  CHECK(song.getRoutings(id)[0].depth == -1.5f);
  CHECK(click("Remove"));
  CHECK(song.getRoutings(id).empty());

  // The first offer is the source there is, on this track.
  f.inModal([&] {
    f.ui->step();
    f.press(cellui::Key::Enter);
  });
  CHECK(click("Add routing"));
  CHECK(song.getRoutings(id).size() == 1 && song.getRoutings(id)[0].source == "lfo1");

  f.execute("live-view");
  f.ui->step();
  CHECK(f.text().find("LFO 1 ") != std::string::npos);
  // A source is edited in its panel, and removing it takes its routings.
  f.execute("show-sources");
  f.ui->step();
  CHECK(click("Square"));
  CHECK(std::get<dsp::LfoSettings>(song.getSources()[0].settings).shape == dsp::LfoSettings::Shape::SQUARE);
  CHECK(click("LFO 1"));
  f.execute("remove-effect");
  f.ui->step();
  CHECK(song.getSources().empty());
  CHECK(song.getRoutings(id).empty());
  CHECK(f.text().find("its 1 routing") != std::string::npos);
}
