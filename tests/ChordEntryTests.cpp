#include "../src/model/PitchGlideDuration.h"
#include "../src/launchpad/PressureFloor.h"
#include "TestFramework.h"
#include "Sf2Fixture.h"

#include "DriverUIFixture.h"
#include "InteractiveUIFixture.h"

#include <set>

#include "../src/model/ArrangementOps.h"
#include "../src/model/DegreeGraph.h"
#include "../src/model/ChordStack.h"
#include "../src/effects/Amplifier.h"
#include "../src/model/DefaultSong.h"
#include "../src/model/Group.h"
#include "../src/model/PatternBlockOps.h"
#include "../src/model/PercussionTrack.h"
#include "../src/launchpad/LaunchpadChannelPressureEvent.h"
#include "../src/launchpad/LaunchpadLayout.h"
#include "../src/launchpad/LaunchpadManager.h"
#include "../src/launchpad/LaunchpadPadEvent.h"
#include "../src/playback/MidiEvent.h"
#include "../src/playback/MidiNoteInput.h"
#include "../src/playback/PlaybackControlEvent.h"
#include "../src/model/Clip.h"
#include "../src/model/Hammer.h"
#include "../src/model/LeafTrack.h"
#include "../src/model/SampleTrack.h"

#include "../src/playback/KeyboardNotes.h"
#include "../src/ui/NoteText.h"
#include "../src/playback/NoteRoute.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/ambisonic/Mixer.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/GenericInstrument.h"
#include "../src/state/SongState.h"

#include <cellui/Graph.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <thread>

using namespace terminal_ui_test;

namespace {

const int kC = 5 * 53; // C-4 in 53-EDO

std::size_t ratioIndex(Ratio ratio) {
  const auto at = std::find_if(gamut::kExtendedDiamond.begin(), gamut::kExtendedDiamond.end(), [&](const GamutNote & note) { return note.ratio == ratio; });
  CHECK(at != gamut::kExtendedDiamond.end());
  return static_cast<std::size_t>(at - gamut::kExtendedDiamond.begin());
}
// Steps of 53-EDO above C; the otonal keys are z C, x D♯, c E, v F, n G, m A, comma A♯↑.
enum Step { C = 0,
            Ds = 12,
            E = 17,
            F = 22,
            Fsu = 26,
            G = 31,
            A = 39,
            Asu = 43 };

// The key that plays a note of the scale by name, so the tests do not depend on the layout.
int keyFor(const char * name, Scale scale = Scale::OTONAL) {
  for (int id = 32; id < 127; id++)
    if (keyToMidiNote(cellui::Input(id, 0, 0, false, false, false, false, cellui::Input::Kind::PRESS), Tuning::EDO53, scale) == name) return id;
  return 0;
}

// What the chord fixtures need of the UI under them. The tests run on the driver; the ones that read cells or
// push a pointer run on the test terminal.
struct DriverHost : DriverUI {
  using DriverUI::DriverUI;
  cellui::Application & application() { return driver.app(); }
  std::string focused() const { return focus(); }
  // A key event as the display delivers it; the UI's turn follows.
  void send(const cellui::Input & input) { driver.sendKeys({&input, 1}); }
  void elapse(std::chrono::milliseconds time) {
    driver.advance(time);
    step();
  }
};
struct TerminalHost : UIFixture {
  TerminalHost(const std::string & song, UI::View view, cellui::DisplayInfo display, std::optional<cellui::KeymapProfile> keymap)
      : UIFixture(song, view, std::move(display), keymap) {
    pass(std::chrono::milliseconds(0)); // time moves only when a test says so
  }
  cellui::Application & application() { return *app; }
  std::string focused() const { return terminal.info().focus; }
  void send(const cellui::Input & input) { terminal.push(cellui::BackendEvent::makeInput(input)); }
  void elapse(std::chrono::milliseconds time) { pass(time); }
};

// The pattern editor of a fresh song in the arrangement, on its first track.
template <class Host>
struct ChordFixtureOn : Host {
  using Host::application;
  using Host::controller;
  using Host::execute;
  using Host::focused;
  using Host::send;
  using Host::text;
  using Host::ui;

  explicit ChordFixtureOn(Scale scale = Scale::OTONAL, std::optional<cellui::KeymapProfile> keymap = {}, bool armed = true, cellui::DisplayInfo display = {})
      : Host("", UI::View::ARRANGEMENT, std::move(display), keymap) {
    // By name: the key for it is the terminal keymap's.
    for (int i = 0; i < 4 && focused() != "pattern-editor"; i++) {
      controller->sendCommand("other-window");
      ui->step();
    }
    CHECK(focused() == "pattern-editor");
    controller->getSong().setScale(scale);
    ui->step();
    track_id = controller->getSong().getCurrentTrackId();
    // These are chord-assignment and gesture tests, not piano articulation
    // tests. Use a known bend-capable oscillator regardless of the host font.
    auto & song = controller->getSong();
    song.addInstrument(std::make_unique<Oscillator>(WaveformType::SINE));
    song.editTrack(track_id, [](Track & track) { static_cast<InstrumentTrack &>(track).setInstrumentId(1); });
    song.removeInstrument(0);
    ui->step();
    if (armed) arm(); // notes are only written armed
  }
  int track_id = -1;
  // The key reader's clock stamps the keys and runs the editor's timers. It moves only when a test says so, so
  // nothing waits in real time.
  void advance(std::chrono::milliseconds time) { this->elapse(time); }
  // As cellui::keyInput(), stamped with the fixture's time as the display stamps a key when it reads it.
  cellui::Input stamped(int key, unsigned mods, cellui::Input::Kind kind) {
    bool shift = mods & cellui::kModShift;
    bool ctrl = mods & cellui::kModCtrl;
    int id = key;
    if (id >= 'A' && id <= 'Z') {
      id += 'a' - 'A';
      if (!ctrl) shift = true;
    }
    return cellui::Input(id, -1, -1, mods & cellui::kModAlt, shift, ctrl, mods & (cellui::kModMeta | cellui::kModSuper), kind, key, now());
  }
  auto now() { return application().now(); }
  void pushStamped(int key, unsigned mods, cellui::Input::Kind kind) { send(stamped(key, mods, kind)); }
  void arm() {
    controller->sendCommand("toggle-edit-arm");
    ui->step();
  }
  bool blank(int r) {
    for (int v : row(r)) {
      if (v != -1) return false;
    }
    return true;
  }
  // Long enough for a pending Escape to stand alone.
  void settleEscape() { advance(std::chrono::milliseconds(1000)); }

  // A chord key written with Shift (its Alto) is what most tests are about; plain ones say `plain()` or pass false.
  bool chord_keys_shifted = true;
  static bool isChordKey(char key) { return std::strchr("qwertyuiop1234567890", key) != nullptr && key != 0; }
  // The shifted character of a digit key on a US layout, which a terminal reports with the key's base key.
  static int shiftedDigit(int key) {
    static const char kShifted[] = ")!@#$%^&*(";
    return kShifted[key - '0'];
  }
  void down(char key) {
    if (chord_keys_shifted && isChordKey(key)) {
      if (key >= '0' && key <= '9') {
        pushShifted(shiftedDigit(key), key, cellui::Input::Kind::PRESS);
      } else {
        downShift(key);
      }
      return;
    }
    pushStamped(key, 0, cellui::Input::Kind::PRESS);
    ui->step();
  }
  void up(char key) {
    if (chord_keys_shifted && isChordKey(key)) {
      if (key >= '0' && key <= '9') {
        pushShifted(shiftedDigit(key), key, cellui::Input::Kind::RELEASE);
      } else {
        upShift(key);
      }
      return;
    }
    pushStamped(key, 0, cellui::Input::Kind::RELEASE);
    ui->step();
  }
  // A key with no Shift, whatever the fixture's habit.
  void downPlain(char key) {
    pushStamped(key, 0, cellui::Input::Kind::PRESS);
    ui->step();
  }
  void upPlain(char key) {
    pushStamped(key, 0, cellui::Input::Kind::RELEASE);
    ui->step();
  }
  // A letter key with Shift held: a terminal reports the upper-case letter.
  void downShift(char key) { down(static_cast<char>(std::toupper(key))); }
  void upShift(char key) { up(static_cast<char>(std::toupper(key))); }
  // A digit or punctuation key with Shift held: what the layout makes of it, and the key without Shift where the display says.
  void pushShifted(int shifted, int base, cellui::Input::Kind kind) {
    auto input = stamped(shifted, cellui::kModShift, kind);
    if (base > 0) input.withBaseId(base);
    send(input);
    ui->step();
  }
  // Longer than the interval that groups keys into one entry.
  void wait() { advance(std::chrono::milliseconds(130)); }
  // Eight columns of chords: the track goes into a group of its own, whose stack is those columns.
  void group() {
    execute("group-track");
  }
  // The notes of a row of the first track, as steps above C-4 (-1 for an empty column).
  std::vector<int> row(int r) {
    auto target = resolveEditTarget(controller->getSong(), track_id, r);
    std::vector<int> out;
    for (auto & note : target.pattern->getNotes(target.effective_row)) out.push_back(note.isDefined() ? note.getValue() - kC : -1);
    return out;
  }
  // What the chord key wrote of a row: the columns after those of the bass key (the Bass, and from six columns its Tenor).
  std::vector<int> chordRow(int r) {
    auto out = row(r);
    const auto lower = static_cast<std::size_t>(chords::cursorColumns(chords::kAltoWidth).lower);
    out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(std::min(lower, out.size())));
    return out;
  }
  // The triad the chord key wrote at a width of seven: its three columns, the closing note after them left out.
  std::vector<int> triad(int r) {
    auto out = chordRow(r);
    if (out.size() > 3) out.resize(3);
    return out;
  }
  // The Alto the chord key wrote at a width of eight or more: its four columns, the closing note or the Soprano after them left out.
  std::vector<int> alto(int r) {
    auto out = chordRow(r);
    if (out.size() > 4) out.resize(4);
    return out;
  }
  std::vector<int> delays(int r) {
    auto target = resolveEditTarget(controller->getSong(), track_id, r);
    std::vector<int> out;
    for (auto & note : target.pattern->getNotes(target.effective_row)) out.push_back(note.getDelay());
    return out;
  }
  std::vector<Note> leafNotes(int r) {
    auto target = resolveEditTarget(controller->getSong(), track_id, r);
    auto view = target.pattern->getNotes(target.effective_row);
    return {view.begin(), view.end()};
  }
  int columns() {
    auto track = dynamic_cast<const LeafTrack *>(controller->getSong().getMasterTrack().getChildByInternalId(track_id));
    return track ? track->getMinNoteColumns() : 0;
  }
  bool shows(const char * shown) const { return text().find(shown) != std::string::npos; }
};
using ChordFixture = ChordFixtureOn<DriverHost>;

using V = std::vector<int>;

// A downward chord of one played note hangs from it: each note is an octave below where a chord hung from the octave above had it.
V lowered(V steps) {
  for (auto & step : steps) step -= 53;
  return steps;
}

// The effect cell a ratio's correction is written as.
std::string fxOf(Ratio ratio, int edo = 53) {
  Note note(kC, 100);
  note.setTuningCorrection(ratio.correctionCents(edo));
  return std::string(note.getFx());
}

// A row without its empty columns at the end.
V trimmed(V row) {
  while (!row.empty() && row.back() == -1) row.pop_back();
  return row;
}

} // namespace

TEST(chord_cursor_leaves_the_columns_in_use_when_it_leaves_the_track) {
  ChordFixture f;
  f.group();
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  f.group();
  f.controller->ensureNoteColumns(f.track_id, 8);
  f.press(cellui::Key::Right, kModCtrl);
  CHECK(f.columns() == 8);
}

TEST(chord_entry_completes_one_key_to_a_chord_as_wide_as_the_cursor) {
  ChordFixture f;
  f.group();
  f.down('q');
  // At the key press: nothing waits for more keys.
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  f.wait();
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  CHECK(f.shows("C harmonic seventh"));
  f.up('q');
  // The cursor has stepped on and kept its width.
  f.down('r');
  f.wait();
  f.up('r');
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  CHECK(f.alto(1) == (V{F, A, 53 + C, 53 + Ds}));
  // One undo removes one chord.
  f.execute("undo");
  CHECK(f.row(1).empty());
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  f.execute("undo");
  CHECK(f.row(0).empty());
}

// The bottom row plays the root of its q-row degree alone, at any cursor width: the Bass; Shift adds the Tenor and its closing note.
TEST(chord_entry_bottom_row_plays_the_root_only) {
  ChordFixture f;
  f.group();
  f.down('z');
  f.wait();
  f.up('z');
  CHECK(trimmed(f.row(0)) == (V{C - 2 * 53})); // the bass two octaves below the chord keys, nothing else
  f.downShift('v');
  f.wait();
  f.upShift('v');
  CHECK(trimmed(f.row(1)) == (V{-1, F - 53, C, F})); // Shift: its Tenor and the Tenor's closing note in the first Alto column, no Bass
}

// A root held under a chord key is the chord's lowest note: one entry, the root not played again.
TEST(chord_entry_root_held_joins_the_chord_on_its_row) {
  ChordFixture f;
  f.group();
  f.down('z');
  f.down('r');
  f.wait();
  f.up('r');
  f.up('z');
  CHECK(f.row(0).size() >= 4);
  CHECK(f.row(0)[0] == C - 2 * 53);
  CHECK(f.row(1).empty());
  // A chord over a different root of its notes is not turned over it: the root first, the chord as it is, a note at the root's pitch once.
  f.down('n');
  f.down('q');
  f.wait();
  f.up('q');
  f.up('n');
  CHECK(f.row(1) == (V{G - 2 * 53, -1, -1, C, E, G, Asu, 53 + C})); // the bass has its own column, the Tenor's are empty: the chord is whole
}

TEST(chord_entry_leaves_an_active_selection_alone) {
  ChordFixture f;
  f.group();
  f.execute("set-mark");
  f.press(cellui::Key::Down);
  f.down('q');
  f.up('q');
  CHECK(f.triad(1) == (V{C, E, G}));
  // The mark is still there to exchange with.
  f.execute("exchange-point-and-mark");
  CHECK(!f.shows("No mark"));
  f.down('r');
  f.up('r');
  CHECK(f.triad(0) == (V{F, A, 53 + C}));
}

// Without key releases the keys arriving together are the entry; it is
// completed when the interval closes, and the cursor steps on then.
TEST(chord_entry_without_key_releases_completes_at_once) {
  ChordFixture f;
  f.group();
  f.type("Q"); // with Shift: the Alto
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  f.type("W");
  CHECK(f.row(1)[3] == Ds);
  f.execute("undo");
  CHECK(f.row(1).empty());
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
}

TEST(saving_removes_the_empty_note_columns_from_the_file_only) {
  ChordFixture f;
  f.controller->ensureNoteColumns(f.track_id, 8);
  auto path = std::string(TESTS_SCRATCH_DIR) + "/chord_columns_scratch.xml";
  f.controller->saveSongAs(path);
  CHECK(f.columns() == 8); // the cursor is still in the track

  UIFixture loaded(path, UI::View::ARRANGEMENT);
  auto & song = loaded.controller->getSong();
  auto track = dynamic_cast<const LeafTrack *>(song.getMasterTrack().getChildByInternalId(song.getRootTrackIds()[0]));
  CHECK(track && track->getMinNoteColumns() == 1);
}

TEST(chord_palette_completes_notes_played_with_a_cursor_of_one_column) {
  ChordFixture f;
  f.down('q');
  f.down('w');
  f.up('q');
  f.up('w');
  CHECK(f.row(0) == (V{C, Ds}));
  // Four notes the first time; the notes played are the given ones, and
  // with no chord there yet the first is written.
  f.meta('/');
  CHECK(f.shows("Chord: 4 notes"));
  CHECK(f.row(0) == (V{C, Ds, F, A}));
  CHECK(f.shows("C D♯ F A") && f.shows("C D♯ E A♯↑"));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, Ds, E, Asu}));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, Ds, F, G})); // F 7sus2 read from C, a note of the newer kinds
  f.press(cellui::Key::Down);
  // The subharmonic seventh is found from the highest played note, D♯, and hangs from it.
  CHECK(f.row(0) == (V{Ds, C, Asu - 53, Fsu - 53}));
  // Cancelling puts back what was there.
  f.ctrl('g');
  CHECK(f.row(0) == (V{C, Ds}));
  CHECK(!f.shows("Chord: 4 notes"));
}

TEST(chord_palette_size_changes_without_the_cursor) {
  ChordFixture f;
  f.down('q');
  f.up('q');
  f.meta('/');
  CHECK(f.row(0) == (V{C, E, G, Asu}));
  f.press(cellui::Key::Left, kModCtrl | cellui::kModShift);
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{C, E, G}));
  f.execute("narrow-cursor");
  CHECK(f.row(0) == (V{C, G})); // the fifth, what a chord of two notes is
  f.execute("narrow-cursor"); // no smaller than two
  CHECK(f.shows("Chord: 2 notes"));
  f.press(cellui::Key::Right, kModCtrl | cellui::kModShift);
  CHECK(f.row(0) == (V{C, E, G}));
  f.press(cellui::Key::Enter);
  // The cursor is still one column wide, and the size is remembered.
  f.down('r');
  f.up('r');
  CHECK(f.row(1) == (V{F}));
  f.meta('/');
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(1) == (V{F, A, 53 + C}));
}

TEST(chord_palette_writes_a_short_chord_and_empties_the_rest) {
  ChordFixture f;
  f.group();
  f.down('u');
  f.up('u');
  CHECK(f.alto(0) == (V{A, 56, 53 + E, 82})); // the A harmonic seventh, A C♯ E F𝄪
  f.meta('/');
  for (int i = 0; i < 20 && f.triad(0) != (V{A, 53 + C, 53 + E}); i++) f.press(cellui::Key::Down);
  CHECK(f.triad(0) == (V{A, 53 + C, 53 + E})); // the minor triad rises from its lowest note
  f.press(cellui::Key::Enter);
  CHECK(f.triad(0) == (V{A, 53 + C, 53 + E}));
  CHECK(f.row(0).size() < 7 || f.row(0)[6] == -1);
}

TEST(chord_palette_says_why_it_does_not_open) {
  {
    ChordFixture f(Scale::MAJOR);
    f.down('z');
    f.up('z');
    f.execute("chord-palette");
    CHECK(f.shows("The song's scale has no chords"));
    CHECK(f.row(0) == (V{C}));
  }
  {
    // Without a note the palette still opens, with no chords; accepting writes nothing.
    ChordFixture f;
    f.group();
    f.execute("chord-palette");
    CHECK(f.shows("No note to build a chord on"));
    f.press(cellui::Key::Enter);
    CHECK(!f.shows("No note to build a chord on"));
    for (auto v : f.row(0)) CHECK(v == -1);
  }
  {
    // A note the diamond lacks: no key gives it, so it is written by hand.
    ChordFixture f(Scale::DIAMOND);
    f.group();
    auto & song = f.controller->getSong();
    song.setKey(9);
    {
      Song::Edit edit(song, "note");
      auto target = resolveEditTarget(song, f.track_id, 0);
      target.pattern->setNote(target.effective_row, 3, Note(kC + 10, 0x40, 0));
    }
    f.controller->ensureNoteColumns(f.track_id, 1);
    f.ui->step();
    f.execute("chord-palette");
    CHECK(f.shows("is not a note of the song's scale"));
    CHECK(f.row(0)[3] == C + 10);
  }
  {
    // Chords are entered on a group track only.
    ChordFixture f;
    f.execute("chord-palette");
    CHECK(f.shows("Chords are entered on a group track"));
  }
}

namespace {

// The same fixture, for the cursor's height: the edit step.
struct HeightFixture : ChordFixture {
  int cursorRow() const { return controller->getPlaybackInfo().getAbsolutePosition(); }
  // Notes in the first `columns` note columns of rows 0 to `rows` - 1.
  void fill(int rows, int columns) {
    auto & song = controller->getSong();
    {
      Song::Edit edit(song, "fill");
      for (int r = 0; r < rows; r++) {
        auto target = resolveEditTarget(song, track_id, r);
        for (int c = 0; c < columns; c++) target.pattern->setNote(target.effective_row, c, Note(kC + c, 0x40, 0));
      }
    }
    controller->ensureNoteColumns(track_id, columns);
    ui->step();
  }
};

} // namespace

TEST(cursor_height_is_the_edit_step_from_one_row_to_a_bar) {
  HeightFixture f;
  f.execute("edit-step-decrease");
  CHECK(f.shows("one row high"));
  f.execute("set-edit-step-4");
  CHECK(f.shows("Edit step: 4"));
  f.execute("edit-step-increase");
  CHECK(f.shows("Edit step: 5"));
  // A bar of 4/4 is 16 rows.
  for (int i = 0; i < 11; i++) f.execute("edit-step-increase");
  CHECK(f.shows("Edit step: 16"));
  f.execute("edit-step-increase");
  CHECK(f.shows("one bar, 16 rows"));
  // A shorter bar reduces it.
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "signature");
    song.setTimeSignature(TimeSignature{3, 4});
  }
  f.ui->step();
  f.execute("edit-step-increase");
  CHECK(f.shows("one bar, 12 rows"));
  f.execute("edit-step-decrease");
  CHECK(f.shows("Edit step: 11"));
}

TEST(cursor_moves_down_by_its_height_after_an_entry_that_writes_its_first_row) {
  HeightFixture f;
  f.execute("set-edit-step-4");
  f.down('q');
  f.up('q');
  CHECK(f.row(0) == (V{C}));
  CHECK(f.cursorRow() == 4);
  f.down('e');
  f.up('e');
  for (int r : {1, 2, 3, 5}) CHECK(f.row(r).empty());
  CHECK(f.row(4) == (V{E}));
  CHECK(f.cursorRow() == 8);
}

TEST(pattern_editing_shortcuts_shift_only_when_requested) {
  for (auto profile : {cellui::KeymapProfile::TERMINAL, cellui::KeymapProfile::DESKTOP}) {
    ChordFixture f(Scale::OTONAL, profile);
    auto & song = f.controller->getSong();
    {
      Song::Edit edit(song, "test notes");
      auto pattern = song.getArrangement().patternFor(f.track_id);
      for (int r = 0; r < 3; r++) {
        pattern.setNote(r, 0, Note(kC + 10 + r));
        pattern.setNote(r, 1, Note(kC + 20 + r));
      }
      pattern.setCommand(1, Command("-G04"));
    }
    f.controller->ensureNoteColumns(f.track_id, 2);
    f.ui->step();
    bool desktop = profile == cellui::KeymapProfile::DESKTOP;
    // The column insertion shifts only column zero, not the command or column one.
    f.press(cellui::Key::Insert, desktop ? kModCtrl | cellui::kModShift : kModCtrl);
    CHECK(f.row(0) == (V{-1, 20}));
    CHECK(f.row(1) == (V{10, 21}));
    CHECK(song.getArrangement().getCommand(1, f.track_id).isDefined());
    f.press(cellui::Key::Delete, desktop ? kModCtrl | cellui::kModShift : kModCtrl);
    CHECK(f.row(0) == (V{10, 20}));
    CHECK(f.row(1) == (V{11, 21}));
    f.press(cellui::Key::Insert);
    CHECK(f.row(0).empty());
    CHECK(f.row(1) == (V{10, 20}));
    CHECK(song.getArrangement().getCommand(2, f.track_id).isDefined());
    f.press(cellui::Key::Delete, desktop ? kModCtrl : kModAlt);
    CHECK(f.row(0) == (V{10, 20}));
    CHECK(f.row(1) == (V{11, 21}));
    if (desktop) f.press(cellui::Key::Delete, kModAlt);
    else f.ctrl('k');
    CHECK(f.row(0).empty());
    CHECK(f.row(1) == (V{11, 21}));
  }
}

TEST(the_fx_column_accepts_the_coarse_correction_symbols_when_typed) {
  for (auto [text, cents] : {std::pair{std::string(">1F"), 31.0}, std::pair{std::string("<10"), -16.0}}) {
    HeightFixture f;
    f.fill(2, 1);
    for (int i = 0; i < 3; i++) f.press(cellui::Key::Right); // note, velocity, delay, then fx
    f.type(text);
    auto target = resolveEditTarget(f.controller->getSong(), f.track_id, 0);
    auto note = target.pattern->getNotes(target.effective_row)[0];
    CHECK(std::string(note.getFx()) == text);
    CHECK(note.hasCoarseTuningCorrection());
    CHECK(note.getTuningCorrectionCents() == cents);
    CHECK(f.shows(text.c_str()));
  }
}

TEST(chord_entry_at_eight_columns_writes_the_alto_and_its_closing_note) {
  {
    ChordFixture f;
    f.group();
    f.down('r');
    f.wait();
    f.up('r');
    // F: the harmonic seventh in the Alto and its closing note after it.
    CHECK(trimmed(f.chordRow(0)) == (V{22, 39, 53, 65, 75}));
    f.meta('/');
    CHECK(f.shows("Chord: 5 notes")); // the palette's chord is as long as the cursor has columns
  }
  {
    ChordFixture f;
    f.group();
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(trimmed(f.chordRow(0)) == (V{0, 17, 31, 43, 53}));
  }
  {
    // The seventh and the fifth of B♭ are supporting notes.
    ChordFixture f;
    f.group();
    f.down('7');
    f.wait();
    f.up('7');
    CHECK(trimmed(f.chordRow(0)) == (V{45, 62, 76, 88, 98}));
    CHECK(!f.shows("with octave"));
  }
  {
    // The chord of the diamond's D♯ ends at the Tenor: its key writes its note alone, and says why.
    ChordFixture f(Scale::DIAMOND);
    f.group();
    f.down('w');
    f.wait();
    f.up('w');
    CHECK(trimmed(f.chordRow(0)) == (V{12}));
    CHECK(f.shows("D♯ has no Alto: its chord ends at the Tenor"));
  }
  {
    // At four columns no five-note chord is offered.
    ChordFixture f;
    f.group();
    f.down('r');
    f.wait();
    f.up('r');
    CHECK(f.alto(0) == (V{F, A, 53 + C, 53 + Ds}));
    CHECK(!f.shows("ninth"));
  }
}

TEST(chord_palette_is_five_notes_at_most) {
  ChordFixture f;
  f.down('r');
  f.up('r');
  f.meta('/');
  CHECK(f.shows("Chord: 4 notes"));
  f.execute("widen-cursor");
  CHECK(f.shows("Chord: 5 notes"));
  CHECK(f.row(0) == (V{F, A, 53 + C, 53 + Ds, 53 + F}));
  f.execute("widen-cursor");
  CHECK(f.shows("Chord: 6 notes"));
  f.execute("widen-cursor"); // no larger than six
  CHECK(f.shows("2 to 6 notes"));
  CHECK(f.shows("Chord: 6 notes"));
}

// The keys give ratios of the gamut above the tonic, so chord entry in a key other
// than C gives the chords of C moved to that key (the keyboard's tonic is the song's).
TEST(chord_entry_in_another_key_gives_the_chords_of_c_moved) {
  ChordFixture f;
  f.controller->getSong().setKey(A);
  f.group();
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.alto(0) == (V{A, A + E, A + G, A + Asu}));
  CHECK(f.shows("A harmonic seventh"));
  f.down('r'); // 4/3
  f.wait();
  f.up('r');
  CHECK(f.alto(1) == (V{A + F, A + F + E, A + F + G, A + F + Asu}));
}

// Q is the tonic and the keys rise from it: the octave is counted from the tonic.
TEST(chord_entry_in_another_key_follows_the_octave_from_the_tonic) {
  ChordFixture f;
  f.controller->getSong().setKey(A);
  f.controller->setGlobalOctave(5);
  f.group();
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.alto(0) == (V{53 + A, 53 + A + E, 53 + A + G, 53 + A + Asu}));
}

TEST(chord_entry_in_a_diamond_song_uses_the_diamond_keys) {
  ChordFixture f(Scale::DIAMOND);
  f.group();
  f.down('7'); // A♭
  f.wait();
  f.up('7');
  // The harmonic seventh A♭ names comes first, A♭ C E♭ F♯↑ (it takes notes from both scales); the keys
  // are the diamond's, so every note is one of the 13.
  CHECK(f.alto(0) == (V{36, 53, 53 + 14, 53 + 26}));
  // A key of no diamond note writes nothing.
  ChordFixture g(Scale::DIAMOND);
  g.down('4');
  g.up('4');
  CHECK(g.row(0) == (V{-1, -1}) || g.row(0).empty());
}

// A subharmonic chord is built downward from the played note: nothing is written above it.
TEST(a_subharmonic_chord_is_entered_by_its_top_note) {
  {
    ChordFixture f(Scale::UTONAL);
    f.group();
    f.down('q'); // C
    f.wait();
    f.up('q');
    CHECK(f.alto(0) == lowered(V{53, 36, 22, 10})); // C4 A♭3 F3 E𝄫3, falling from the key's own note
    CHECK(f.shows("C subharmonic seventh"));
  }
  {
    ChordFixture f(Scale::UTONAL);
    f.group();
    f.down('y'); // G
    f.wait();
    f.up('y');
    CHECK(f.alto(0) == lowered(V{84, 67, 53, 41})); // G4 E♭4 C4 B𝄫3
  }
  {
    // The triad, at six columns: the key's own note and the two below it, no note above the key's.
    ChordFixture f(Scale::UTONAL);
    f.group();
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.triad(0) == lowered(V{53, 36, 22}));
  }
  {
    // An upward chord is as before.
    ChordFixture f(Scale::OTONAL);
    f.group();
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.alto(0) == (V{C, E, G, Asu}));
  }
}

// The palette lists the same candidates and writes a subharmonic chord the same way.
TEST(the_palette_writes_a_subharmonic_chord_from_the_played_note) {
  ChordFixture f(Scale::UTONAL);
  f.group();
  f.down('q');
  f.up('q');
  CHECK(f.alto(0) == lowered(V{53, 36, 22, 10}));
  f.meta('/');
  CHECK(f.alto(0) == lowered(V{53, 36, 22, 10}));
  f.press(cellui::Key::Down);
  CHECK(!f.shows("C harmonic seventh")); // the other direction, of the other side but for the fifth
  for (int i = 0; i < 10 && f.alto(0) != lowered(V{53, 41, 31, 14}); i++) f.press(cellui::Key::Down);
  CHECK(f.shows("G subharmonic seventh from C"));
  CHECK(f.alto(0) == lowered(V{53, 41, 31, 14})); // C4 B𝄫3 G3 E♭3
  for (int i = 0; i < 20 && f.alto(0) != (V{0, 10, 27, 41}); i++) f.press(cellui::Key::Up);
  CHECK(f.alto(0) == (V{0, 10, 27, 41})); // E𝄫 harmonic seventh read upward from C
}

namespace {
// The notes started since the queue was last read, as their note values.
std::vector<int> startedNotes(ChordFixture & f) {
  std::vector<int> out;
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) {
    auto event = queue.pop();
    if (event && event->getType() == PlaybackControlEvent::PLAY_NOTE) out.push_back(event->getParameter3());
  }
  return out;
}
} // namespace

// A line of single notes in utonal follows the melody by the first notes of its chords, which hang from the keys' notes.
TEST(a_line_of_single_notes_in_utonal_gives_chords_whose_top_notes_are_the_notes) {
  ChordFixture f(Scale::UTONAL);
  f.group();
  for (char key : std::string("qiy")) { // C, B𝄫, G
    f.down(key);
    f.wait();
    f.up(key);
  }
  auto top = [&](int row) { return f.row(row)[3] % 53; };
  CHECK(f.row(0).size() == 8 && f.row(1).size() == 8 && f.row(2).size() == 8);
  CHECK(top(0) == 0);  // C
  CHECK(top(1) == 41); // B𝄫
  CHECK(top(2) == 31); // G
}

// The chord the key's note is heard as, with a four-column cursor: the keys of otonal and diamond.
TEST(a_key_writes_the_chord_its_note_names) {
  {
    ChordFixture f(Scale::OTONAL);
    f.group();
    f.down('i'); // A♯↑
    f.wait();
    f.up('i');
    CHECK(f.alto(0) == (V{43, 60, 74, 86}));
  }
  {
    ChordFixture f(Scale::OTONAL);
    f.group();
    f.down(keyFor("B"));
    f.wait();
    f.up(keyFor("B"));
    CHECK(f.alto(0) == lowered(V{101, 84, 70, 58}));
  }
  {
    // Otonal E: its harmonic seventh, E G♯ B C𝄪.
    ChordFixture f(Scale::OTONAL);
    f.group();
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.alto(0) == (V{17, 34, 48, 60}));
  }
  {
    // Diamond E (the diamond layout puts 5/4 on e): its subharmonic seventh G♭↓ A C E.
    ChordFixture f(Scale::DIAMOND);
    f.group();
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.alto(0) == lowered(V{70, 53, 39, 27}));
  }
  {
    ChordFixture f(Scale::DIAMOND);
    f.group();
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.triad(0) == lowered(V{70, 53, 39}));
  }
}

namespace {
struct Sound {
  bool play;
  int column;
  int value; // as steps above C-4; unused for a stop
  int track = -1;
};

// The sound of pressing the keys together and holding them until the completion has come.
std::vector<Sound> soundOf(ChordFixture & f, std::string keys) {
  startedNotes(f); // empty the queue
  std::vector<Sound> out;
  auto drain = [&] {
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (!event) continue;
      if (event->getType() == PlaybackControlEvent::PLAY_NOTE) out.push_back({true, event->getParameter2(), event->getParameter3() - kC, event->getParameter1()});
      if (event->getType() == PlaybackControlEvent::STOP_NOTE) out.push_back({false, event->getParameter2(), 0, event->getParameter1()});
    }
  };
  for (char key : keys) f.down(key);
  drain();
  // Until the arpeggio has sounded out; the bound is only for one that never does.
  for (int i = 0; i < 2000; i++) {
    f.advance(std::chrono::milliseconds(6));
    drain();
    if (!f.ui->musicalTimersActive()) break;
  }
  return out;
}

// The pitches still sounding after the events.
std::vector<int> soundingAfter(const std::vector<Sound> & events) {
  std::map<int, int> by_column;
  for (auto & e : events) {
    if (e.play)
      by_column[e.column] = e.value;
    else
      by_column.erase(e.column);
  }
  std::vector<int> out;
  for (auto & [column, value] : by_column) out.push_back(value);
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<int> playedValues(const std::vector<Sound> & events) {
  std::vector<int> out;
  for (auto & e : events) {
    if (e.play) out.push_back(e.value);
  }
  return out;
}

std::vector<int> sorted(std::vector<int> v) {
  std::sort(v.begin(), v.end());
  return v;
}
} // namespace

// The key sounds its own pitch at once; when the completion is ready, what sounds is made to be what is
// written, by exact pitch: a sounding note that is not written stops, a written one that is not sounding
// follows from the lowest to the highest, one already sounding carries on.
TEST(chord_entry_sounds_the_written_notes) {
  for (auto scale : {Scale::UTONAL, Scale::OTONAL}) {
    // The body is decided at the key press: it sounds as it is written, from the lowest, and nothing is cut.
    {
      ChordFixture f(scale);
      f.group();
      auto events = soundOf(f, "r");
      CHECK(std::none_of(events.begin(), events.end(), [](const Sound & e) { return !e.play; }));
      auto written = f.row(0);
      written.erase(std::remove(written.begin(), written.end(), -1), written.end());
      CHECK(sorted(playedValues(events)) == sorted(written));
      CHECK(soundingAfter(events) == sorted(written));
    }
  }
  {
    // On a track outside a group the note is written and sounded as played.
    ChordFixture f(Scale::UTONAL);
    auto events = soundOf(f, "r");
    CHECK(f.row(0) == (V{F}));
    CHECK(playedValues(events) == (V{F}));
    CHECK(soundingAfter(events) == (V{F}));
  }
  // After any entry the notes sounding are the notes written.
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (char key : std::string("qwertyuiop")) {
      ChordFixture f(scale);
      f.group();
      auto events = soundOf(f, std::string(1, key));
      auto row = f.row(0);
      row.erase(std::remove(row.begin(), row.end(), -1), row.end());
      CHECK(soundingAfter(events) == sorted(row));
    }
  }
}

// The paging keys move the selection a page of lines and stop at the ends; the wheel over the palette browses it
// without choosing (and does not scroll the pattern behind), and a line is chosen by the release over the line it
// was pressed on.
namespace {
// The screen row of the palette's list line `k`, found from its title line.
template <class Fixture>
int chordPaletteLine(Fixture & f, int k) {
  auto lines = f.lines();
  for (std::size_t i = 0; i < lines.size(); i++)
    if (lines[i].find("Chord: 3 notes") != std::string::npos) return static_cast<int>(i) - 8 + k;  // eight lines for the three notes
  return -1;
}
}  // namespace

TEST(chord_palette_pages_with_the_paging_keys_and_stops_at_the_ends) {
  ChordFixture f;
  f.down('q');
  f.up('q');
  f.meta('/');
  f.press(cellui::Key::Left, kModCtrl | cellui::kModShift);
  CHECK(f.shows("Chord: 3 notes"));
  const auto first = f.row(0);
  CHECK(first == V({C, E, G}));
  // Don't pin the harmony library's candidate count or the viewport size.
  f.press(cellui::Key::PageDown);
  CHECK(f.row(0) != first);
  for (int i = 0; i < 32; ++i) f.press(cellui::Key::PageDown);
  const auto last = f.row(0);
  CHECK(last != first);
  f.press(cellui::Key::PageDown);
  CHECK(f.row(0) == last);
  for (int i = 0; i < 32; ++i) f.press(cellui::Key::PageUp);
  CHECK(f.row(0) == first);
  f.press(cellui::Key::PageUp);
  CHECK(f.row(0) == first);
}

TEST(chord_palette_wheel_browses_without_choosing_and_a_line_is_chosen_on_release) {
  ChordFixtureOn<TerminalHost> f;
  f.down('q');
  f.up('q');
  f.meta('/');
  f.press(cellui::Key::Left, kModCtrl | cellui::kModShift);
  const auto first_chord = f.row(0);
  const int first = chordPaletteLine(f, 0);
  CHECK(first > 0);
  if (first <= 0) return;
  f.wheel(first + 2, 10);
  f.wheel(first + 2, 10, false);
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == first_chord);
  f.terminal.pushMouse(first + 3, 10, cellui::Key::Button1, 0, cellui::Input::Kind::PRESS);
  f.ui->step();
  f.terminal.pushMouse(first + 8, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == first_chord);
  f.terminal.pushMouse(first + 1, 10, cellui::Key::Button1, 0, cellui::Input::Kind::PRESS);
  f.ui->step();
  CHECK(f.row(0) == first_chord);
  f.terminal.pushMouse(first + 1, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(!f.shows("Chord: 3 notes"));
  CHECK(f.row(0) != first_chord);
}

// A key writes its own chord with a supporting note that has no key; the other side's chord on the same note is not offered.
TEST(a_chord_is_written_with_the_notes_of_its_own_side) {
  ChordFixture f;
  f.group();
  f.down(keyFor("B♭"));
  f.wait();
  f.up(keyFor("B♭"));
  CHECK(trimmed(f.alto(0)).size() >= 4);
  f.meta('/');
  CHECK(f.shows("B♭ harmonic seventh"));
  CHECK(!f.shows("borrowed") && !f.shows("B♭ subharmonic") && !f.shows("(utonal)"));
  f.press(cellui::Key::Enter);
}

namespace {
// A note at C-4 plus `step`, written straight into a row of the first track.
void putNote(ChordFixture & f, int row, int column, int step) {
  auto & song = f.controller->getSong();
  Song::Edit edit(song, "note");
  auto target = resolveEditTarget(song, f.track_id, row);
  target.pattern->setNote(target.effective_row, column, Note(kC + step, 0x40, 0));
  f.controller->ensureNoteColumns(f.track_id, column + 1);
}
} // namespace

// A cursor of several rows copies them all, unless there is a selection.
TEST(a_cursor_of_several_rows_copies_all_its_rows) {
  ChordFixture f;
  f.execute("set-edit-step-3");
  putNote(f, 0, 0, 0);
  putNote(f, 1, 0, 17);
  putNote(f, 2, 0, 31);
  putNote(f, 3, 0, 43); // below the cursor: not copied
  f.ui->step();
  f.execute("kill-ring-save");
  for (int i = 0; i < 6; i++) f.press(cellui::Key::Down);
  f.execute("yank");
  CHECK(f.row(6) == (V{C}));
  CHECK(f.row(7) == (V{E}));
  CHECK(f.row(8) == (V{G}));
  CHECK(f.row(9).empty() || f.row(9) == (V{-1}));
}

// With a selection, the selection is copied, whatever the cursor's height.
TEST(a_selection_is_copied_as_it_is_whatever_the_cursors_height) {
  ChordFixture f;
  f.execute("set-edit-step-3");
  putNote(f, 0, 0, 0);
  putNote(f, 1, 0, 17);
  putNote(f, 2, 0, 31);
  f.ui->step();
  f.execute("set-mark");
  f.press(cellui::Key::Down);
  f.execute("kill-ring-save");
  for (int i = 0; i < 5; i++) f.press(cellui::Key::Down); // from row 1 to row 6
  f.execute("yank");
  CHECK(!f.row(7).empty() && f.row(7)[0] != -1);
  CHECK(f.row(8).empty() || f.row(8)[0] == -1);
}

namespace {
// A row without its empty columns at the right.
std::vector<int> trimmedRow(ChordFixture & f, int row) {
  auto v = f.row(row);
  while (!v.empty() && v.back() == -1) v.pop_back();
  return v;
}
} // namespace

// A chord entered with a cursor of several rows is an arpeggio inside the cursor: each note in its own column, as
// with one row, and note i in row i (the last row takes the notes beyond it). Every other cell the cursor holds is emptied.
TEST(a_chord_with_a_cursor_of_several_rows_is_an_arpeggio_inside_the_cursor) {
  ChordFixture f;
  f.group(); // eight columns wide: the bass column, the Tenor's two, four of the chord and the closing note
  f.execute("set-edit-step-3");
  putNote(f, 1, 4, 5); // in the chord's columns, to be cleared
  putNote(f, 2, 0, 9);
  f.down('q'); // otonal C: C E G A♯↑
  f.wait();
  f.up('q');
  CHECK(trimmedRow(f, 0) == (V{-1, -1, -1, C}));
  CHECK(trimmedRow(f, 1) == (V{-1, -1, -1, -1, E}));
  CHECK(trimmedRow(f, 2) == (V{-1, -1, -1, -1, -1, G, Asu, 53 + C})); // the last notes share the last row; the old bass is cleared
  // With more rows than notes, the rows after the chord are empty.
  ChordFixture g;
  g.group();
  g.execute("set-edit-step-6");
  putNote(g, 5, 4, 5);
  g.down('q');
  g.wait();
  g.up('q');
  CHECK(trimmedRow(g, 0) == (V{-1, -1, -1, C}));
  CHECK(trimmedRow(g, 1) == (V{-1, -1, -1, -1, E}));
  CHECK(trimmedRow(g, 2) == (V{-1, -1, -1, -1, -1, G}));
  CHECK(trimmedRow(g, 3) == (V{-1, -1, -1, -1, -1, -1, Asu}));
  CHECK(trimmedRow(g, 4) == (V{-1, -1, -1, -1, -1, -1, -1, 53 + C}));
  CHECK(trimmedRow(g, 5).empty());
}

// Edit arm: notes are written only while armed; Escape on the terminal keymap toggles it at once, says so once
// it stands alone, and a character key following it within the deadline takes the toggle back.
TEST(notes_are_written_only_while_armed) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.down('q');
  f.up('q');
  CHECK(f.blank(0));
  f.arm();
  f.down('q');
  f.up('q');
  CHECK(f.row(0) == (V{C}));
}

TEST(escape_arms_at_once_and_says_so_when_it_stands_alone) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.press(cellui::Key::Escape);
  CHECK(!f.shows("Edit armed")); // the "ESC-" wait would cover it
  f.settleEscape();
  CHECK(f.shows("Edit armed"));
  f.press(cellui::Key::Escape);
  f.settleEscape();
  CHECK(f.shows("Edit disarmed"));
}

TEST(escape_then_an_arrow_keeps_the_arming) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.press(cellui::Key::Escape);
  f.press(cellui::Key::Down);
  CHECK(f.shows("Edit armed"));
  f.down('q');
  f.up('q');
  CHECK(f.row(1) == (V{C}));
}

TEST(escape_then_a_letter_is_meta_and_takes_the_arming_back) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.press(cellui::Key::Escape);
  f.press('x');
  CHECK(f.application().commandPaletteOpen());
  f.press(cellui::Key::Escape); // closes the palette
  CHECK(!f.application().commandPaletteOpen());
  f.down('q');
  f.up('q');
  CHECK(f.blank(0));
}

// Disarmed too, a held root is the bass of the chord played over it, which is not turned over it; a note at the root's pitch is not played again.
TEST(unarmed_chord_over_a_held_root_is_not_turned_over_it) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.group();
  auto events = soundOf(f, "nq");
  CHECK(soundingAfter(events) == (V{G - 2 * 53, C, E, G, Asu, 53 + C})); // the bass, the whole chord and the closing note
  auto played = playedValues(events);
  CHECK(std::count(played.begin(), played.end(), G) == 1);
}

TEST(chord_entry_downward_chord_over_a_root_writes_the_bass_first) {
  ChordFixture f(Scale::UTONAL);
  f.group();
  f.down('v');
  f.down('q');
  f.wait();
  f.up('q');
  f.up('v');
  // The C subharmonic seventh with the root F: the bass is the first column, the chord whole.
  auto row = f.row(0);
  CHECK(row[0] == F - 2 * 53);
  CHECK(row[3] == 0);
}

// With a root held the chord is decided at once: the key's own pitch never sounds by itself, so nothing is cut
// and no note is replaced, armed or not.
TEST(chord_over_a_held_root_sounds_without_a_correction) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::UTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();
    auto events = soundOf(f, "vq");
    CHECK(std::none_of(events.begin(), events.end(), [](const Sound & e) { return !e.play; }));
    auto played = playedValues(events);
    CHECK(std::count(played.begin(), played.end(), F - 2 * 53) == 1);
    auto sounding = soundingAfter(events);
    // The bass, the chord and its closing note.
    CHECK(sounding == (V{F - 2 * 53, 10 - 53, F - 53, 36 - 53, 0, 53}));
  }
}

// The root and the chord key of the same note: the root stays where it sounds, nothing is replaced an octave up.
TEST(chord_over_its_own_root_keeps_the_root) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL})
    for (bool armed : {false, true}) {
      ChordFixture f(scale, cellui::KeymapProfile::TERMINAL, armed);
      f.group();
      auto events = soundOf(f, "zq");
      CHECK(std::none_of(events.begin(), events.end(), [](const Sound & e) { return !e.play; }));
      auto sounding = soundingAfter(events);
      // The bass, the Alto and its closing note: the Soprano is the shifted key's.
      CHECK(sounding.size() == 6);
      CHECK(std::count(sounding.begin(), sounding.end(), C - 2 * 53) == 1);
      auto played = playedValues(events);
      CHECK(std::count(played.begin(), played.end(), C - 2 * 53) == 1);
    }
}

// A root that is no note of the chord is its bass: the chord of the key, over the root.
TEST(chord_over_a_root_outside_it_is_a_slash_chord) {
  ChordFixture f(Scale::UTONAL);
  f.group();
  f.down('m'); // A♭
  f.down('y'); // G
  f.wait();
  f.up('y');
  f.up('m');
  auto row = f.row(0);
  CHECK(row[0] == 36 - 2 * 53); // A♭ is the bass, the lowest note
  // The bass names the chord and does not change it.
  CHECK(f.shows("G subharmonic seventh / A♭"));
}

// Disarmed, a wide cursor still completes the keys to a chord, which only sounds.
TEST(chords_are_worked_out_and_named_but_not_written_while_disarmed) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.group();
  f.down('q');
  f.wait();
  CHECK(f.shows("C harmonic seventh"));
  f.up('q');
  CHECK(f.blank(0));
  CHECK(f.row(1).empty() || f.blank(1)); // nothing written, the cursor did not step
  f.arm();
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
}

// A chord key pressed while another is held no longer replaces the body: it is a hammer-on, and the new chord is written on the
// next row, the first row keeping the first key's chord.
TEST(chord_entry_a_new_body_key_while_one_is_held_is_a_hammer_on) {
  ChordFixture f;
  f.group();
  f.down('q');
  f.down('r');
  f.wait();
  f.up('q');
  f.up('r');
  CHECK(f.row(0)[3] == C);
  CHECK(f.row(0).size() == 8);
  CHECK(f.row(1)[3] == F);
  CHECK(f.row(2).empty());
}

// The body's notes are staggered by a few ticks, written as delays so that playback sounds as the keys did.
TEST(chord_entry_writes_the_arpeggio_as_note_delays) {
  ChordFixture f;
  f.group();
  f.down('q');
  f.wait();
  f.up('q');
  auto delays = f.delays(0);
  CHECK(delays.size() == 8);
  CHECK(std::is_sorted(delays.begin() + 1, delays.end())); // the bass column has none
  CHECK(delays[7] > delays[3]);
}

// Roots sound and are written as played; a body pressed after them is voiced over the first one, and
// letting go of a root leaves the body sounding.
TEST(chord_entry_roots_are_added_to_the_body_and_never_change_it) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();
    startedNotes(f);
    f.down('z'); // the root C
    f.down('q'); // the body, C chord
    f.wait();
    auto played = startedNotes(f);
    // The body of the chord, without the root again.
    CHECK(std::count(played.begin(), played.end(), kC + C) == 1);
    f.down('x'); // another root: a hammer-on, the sounding root glides and nothing is struck
    auto more = startedNotes(f);
    CHECK(more.empty());
    f.up('z');
    f.up('x');
    // Letting go of roots stops no body note: only the roots' own.
    int stops = 0;
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (event && event->getType() == PlaybackControlEvent::STOP_NOTE) stops++;
    }
    // The one voice the two roots share: the second only bent the first.
    CHECK(stops == 1);
    f.up('q');
  }
}

// The root pressed last while another is held is a hammer-on: it is the bass, and its note is not struck again.
TEST(chord_entry_the_newest_root_held_is_the_bass) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();
    auto events = soundOf(f, "xzq"); // roots D♯ then C (which bends the D♯ to it), then the C chord
    auto played = playedValues(events);
    // Only the first root is struck, and the body is the C chord over C.
    CHECK(std::count(played.begin(), played.end(), C - 2 * 53) == 0);
    CHECK(std::count(played.begin(), played.end(), Ds - 2 * 53) == 1);
    CHECK(std::count(played.begin(), played.end(), E) == 1);
    CHECK(f.shows("C harmonic seventh"));
    CHECK(!f.shows("/ D♯"));
  }
}

// The bass row sounds two octaves below the keyboard's, and moves with it.
TEST(bass_keys_sound_two_octaves_below_the_chord_keys) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  CHECK(kBassOctaveOffset == -2);
  CHECK(playedValues(soundOf(f, "z")) == (V{C - 2 * 53}));
  f.up('z');
  CHECK(playedValues(soundOf(f, "q")) == (V{C}));
  f.up('q');
  // The keyboard's octave moves both.
  f.controller->octaveUp();
  CHECK(playedValues(soundOf(f, "z")) == (V{C - 53}));
  f.up('z');
}

// On one track the bass takes the cursor's first column and the Tenor's two stay free: the chord is whole after them.
TEST(a_bass_has_a_column_of_its_own) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();                      // a width of seven
    auto events = soundOf(f, "cq"); // the root E two octaves down, then the C harmonic seventh
    CHECK(soundingAfter(events) == (V{E - 2 * 53, C, E, G, Asu, 53 + C})); // the bass, the whole chord and the closing note
  }
}

// The chord is never inverted or re-voiced for the bass.
TEST(a_bass_never_inverts_the_chord) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.group();                                    // a width of eight
  auto played = playedValues(soundOf(f, "vq")); // F bass, C harmonic seventh
  auto body = played;
  body.erase(std::remove(body.begin(), body.end(), F - 2 * 53), body.end());
  CHECK(sorted(body) == (V{0, E, G, Asu, 53 + C})); // the whole chord and the closing note
}

// The bass decides nothing of the chord: one that shares no interval of the gamut with it is only in the name.
TEST(a_bass_far_from_the_chord_key_leaves_its_chord_whole) {
  for (bool armed : {false, true}) {
    ChordFixture alone(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    alone.group();
    const auto chord = sorted(playedValues(soundOf(alone, "t"))); // F♯↑
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();
    auto body = sorted(playedValues(soundOf(f, "ht"))); // over the root G𝄪
    CHECK(body.size() == chord.size() + 1);
    if (!body.empty()) body.erase(body.begin()); // the bass is the lowest
    CHECK(body == chord);
    CHECK(f.shows("F♯↑ harmonic seventh / G𝄪"));
  }
  ChordFixture g(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  g.group();
  soundOf(g, "vq"); // F, then the chord key C
  CHECK(g.shows("C harmonic seventh / F"));
}

// The palette reads the first column as the bass and the others as the chord: it names the chord over the bass and
// picking another leaves the bass where it is.
TEST(the_palette_reads_the_first_column_as_the_bass) {
  for (bool accept : {false, true}) {
    ChordFixture f(Scale::OTONAL);
    f.group();
    f.down('v'); // the root F two octaves down
    f.down('q'); // the C harmonic seventh over it
    f.wait();
    f.up('q');
    f.up('v');
    auto written = f.row(0);
    CHECK(written == (V{F - 2 * 53, -1, -1, C, E, G, Asu, 53 + C}));
    // Not the entry just made any more.
    f.down('t'); // a note on the next row, and back
    f.up('t');
    f.press(cellui::Key::Up);
    f.press(cellui::Key::Up);
    CHECK(f.row(0) == written);
    f.execute("chord-palette");
    f.ui->step();
    CHECK(f.shows("C harmonic seventh / F"));
    CHECK(f.row(0) == written);
    f.press(cellui::Key::Down);
    auto other = f.row(0);
    CHECK(other[0] == F - 2 * 53);
    CHECK(other != written);
    if (accept) f.press(cellui::Key::Enter);
    else f.ctrl('g');
    f.ui->step();
    CHECK(f.row(0)[0] == F - 2 * 53);
    CHECK((f.row(0) == written) == !accept);
  }
  // With no bass the chord has its plain name.
  ChordFixture g(Scale::OTONAL);
  g.group();
  g.down('q');
  g.wait();
  g.up('q');
  g.press(cellui::Key::Up);
  g.execute("chord-palette");
  g.ui->step();
  CHECK(g.row(0) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
  CHECK(g.shows("C harmonic seventh"));
  CHECK(!g.shows("C harmonic seventh /"));
}

// Chord columns that hold no chord of the library are not recognised: the palette says so and changes nothing.
TEST(the_palette_does_not_rewrite_chord_columns_it_does_not_recognise) {
  for (bool accept : {false, true}) {
    ChordFixture f(Scale::OTONAL);
    f.group();
    f.down('q'); // C E G A♯↑
    f.wait();
    f.up('q');
    f.down('t'); // a note on the next row, and back
    f.up('t');
    // Two notes of the chord only, then the cursor back on that row.
    auto target = resolveEditTarget(f.controller->getSong(), f.track_id, 0);
    target.pattern->setNote(target.effective_row, 5, Note());
    target.pattern->setNote(target.effective_row, 6, Note());
    f.press(cellui::Key::Up);
    f.press(cellui::Key::Up);
    auto written = f.row(0);
    f.execute("chord-palette");
    f.ui->step();
    CHECK(f.shows("does not recognise"));
    CHECK(f.row(0) == written);
    if (accept) f.press(cellui::Key::Enter);
    else f.ctrl('g');
    f.ui->step();
    CHECK(f.row(0) == written);
  }
}

namespace {
// Whether a cell of the first track holds nothing at all: no note and no OFF.
bool emptyCell(ChordFixture & f, int r, int column) {
  auto target = resolveEditTarget(f.controller->getSong(), f.track_id, r);
  return !target.pattern->getNote(target.effective_row, column).isDefined();
}
// The number of cells of a row from `column` on that hold anything.
int cellsFrom(ChordFixture & f, int r, int column) {
  auto row = f.row(r);
  int n = 0;
  for (int i = column; i < static_cast<int>(row.size()); i++) n += row[static_cast<size_t>(i)] != -1 ? 1 : 0;
  return n;
}
const int kBassOffset = 2 * 53; // the root keys sound two octaves below the chord keys
} // namespace

// A key's chord goes in the Alto's columns in its own order.
TEST(the_levels_are_written_in_their_columns) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group(); // a width of nine
    // The D♯ harmonic seventh, D♯ F𝄪 A♯↑ D𝄫, and the closing note.
    if (armed) {
      f.down('w');
      f.wait();
      f.up('w');
      CHECK(trimmed(f.chordRow(0)) == (V{Ds, 29, Asu, 55, 65}));
      // The B♭ harmonic seventh.
      f.down('7');
      f.wait();
      f.up('7');
      CHECK(trimmed(f.chordRow(1)) == (V{45, 62, 76, 88, 98}));
    }
    // What is written sounds.
    auto events = soundOf(f, "w");
    CHECK(soundingAfter(events) == (V{Ds, 29, Asu, 55, 65}));
  }
}

// A bass key alone sounds and writes the Bass; with Shift its Tenor and the Tenor's closing note sound and are written, and no Bass.
TEST(a_bass_and_its_mid_sound_and_are_written_together) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group(); // a width of eight
    auto plain = soundOf(f, "z");
    CHECK(soundingAfter(plain) == (V{C - kBassOffset}));
    f.up('z');
    auto events = soundOf(f, "Z");
    CHECK(soundingAfter(events) == (V{C - 53, G - 53, C}));
    if (armed) CHECK(trimmed(f.row(1)) == (V{-1, C - 53, G - 53, C}));
    // Released, they end together: the bass's key ends its Tenor.
    f.upShift('z');
  }
}

// In C utonal the Tenor has the fifth below its anchor, and a downward chord hangs from the tonic of each level.
TEST(utonal_levels_have_the_fourth_and_hang_from_their_tonics) {
  ChordFixture f(Scale::UTONAL);
  f.group(); // a width of nine
  f.downShift('z');
  f.wait();
  f.upShift('z');
  CHECK(trimmed(f.row(0)) == (V{-1, C - 53, F - kBassOffset, C}));
  f.downShift('z');
  f.down('q');
  f.wait();
  f.up('q');
  f.upShift('z');
  CHECK(trimmed(f.row(1)) == (V{-1, C - 53, F - kBassOffset, 0, 36 - 53, 22 - 53, 10 - 53, 53}));
}

// A chord key joining a held bass never changes what the bass key wrote: the Tenor is the bass key's own.
TEST(a_chord_key_joining_a_held_bass_never_rewrites_the_mid) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group(); // a width of eight
    // B held with Shift: its own Tenor, the fifth below its anchor (B's chord being downward), and the closing note.
    const int B = 48;
    auto events = soundOf(f, "K");
    CHECK(soundingAfter(events) == (V{B - 53 - 31, B - 53, B}));
    if (armed) CHECK(trimmed(f.row(0)) == (V{-1, B - 53, B - 53 - 31, B}));
    // The C chord key joins it: the Tenor stays, and the chord is C's own.
    events = soundOf(f, "q");
    if (armed) {
      auto row = f.row(0);
      CHECK((V(row.begin(), row.begin() + 3)) == (V{-1, B - 53, B - 53 - 31}));
    }
    CHECK(soundingAfter(events).size() == 5); // the Alto and the closing note
  }
  // A bass key with Shift under a held chord: its Tenor is its own, whatever the chord.
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, true);
  f.group();
  f.down('q'); // C harmonic seventh
  f.wait();
  f.downShift('v'); // F with Shift: a third of its root
  f.wait();
  f.upShift('v');
  f.up('q');
  auto row = f.row(0);
  CHECK(row[0] == -1); // Shift: the Tenor of F, no Bass
  CHECK(row[1] == F - 53);
  CHECK(row[2] == C);
  CHECK(trimmed(V(row.begin() + 3, row.end())) == V{F}); // F is not the anchor of C's Alto: it is replaced
}

// The bass is always two octaves below the chord keys; the root octave commands are gone.
TEST(there_is_no_root_octave_offset) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.meta('x');
  f.type("root-octave");
  CHECK(f.application().commandPaletteOpen());
  CHECK(!f.shows("root-octave-up") && !f.shows("root-octave-down") && !f.shows("root keys"));
  f.press(cellui::Key::Escape);
  CHECK(!f.application().commandPaletteOpen());
}

// A track holds sixteen note columns.
TEST(a_track_holds_sixteen_note_columns) {
  ChordFixture f;
  CHECK(LeafTrack::kMaxNoteColumns == 16);
  f.controller->ensureNoteColumns(f.track_id, 16);
  CHECK(f.columns() == 16);
  f.controller->ensureNoteColumns(f.track_id, 17);
  CHECK(f.columns() == 16);
}

// A utonal chord is completed to the chord columns too.
TEST(a_utonal_chord_fills_the_chord_columns_after_the_bass_column) {
  ChordFixture f(Scale::UTONAL);
  f.group();
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.alto(0) == lowered(V{53, 36, 22, 10}));
  f.down('z');
  f.down('q');
  f.wait();
  f.up('q');
  f.up('z');
  CHECK(f.row(1)[0] == C - kBassOffset);
  CHECK(cellsFrom(f, 1, 8) == 0);
}

// What decides whether a bass and a chord share a row is whether the bass is still held, never how long ago it was pressed.
TEST(a_held_bass_and_a_chord_share_a_row_whatever_the_pause_and_a_released_one_does_not) {
  for (int pauses : {0, 1, 3}) {
    ChordFixture f;
    f.group();
    f.down('z');
    for (int i = 0; i < pauses; i++) f.wait();
    f.down('q');
    f.wait();
    f.up('q');
    f.up('z');
    CHECK(f.row(0) == (V{C - kBassOffset, -1, -1, C, E, G, Asu, 53 + C}));
    CHECK(f.row(1).empty());
  }
  // Released first: the bass is a row of its own and the chord goes on the next, whose bass column stays empty.
  ChordFixture f;
  f.group();
  f.down('z');
  f.wait();
  f.up('z');
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.row(0) == (V{C - kBassOffset}));
  CHECK(f.alto(1) == (V{C, E, G, Asu}));
  CHECK(emptyCell(f, 1, 0)); // no note and no OFF: the bass goes on sounding
  // A chord key released before the bass is the same row, and a second chord key hammers on the first: its chord is on the next
  // row, the bass column left alone.
  f.down('v');
  f.down('q');
  f.wait();
  f.down('r');
  f.wait();
  f.up('r');
  f.up('q');
  f.up('v');
  CHECK(f.row(2)[0] == F - kBassOffset);
  CHECK(f.row(2)[3] == C);
  CHECK(f.row(3)[3] == F);
  CHECK(emptyCell(f, 3, 0));
}

namespace {
int landing(const V & from, const V & to); // below, with the rest of the hammer's helpers
}

// Several bass keys held are hammers: the first is written as it is, each next on a row below, and releasing the newest goes back.
TEST(several_bass_keys_held_are_hammered_one_row_each) {
  ChordFixture f;
  f.group();
  f.down('x'); // D♯
  f.down('z'); // C
  f.down('n'); // G
  f.wait();
  f.up('n');
  f.wait();
  f.up('x');
  f.up('z');
  const int to_c = landing({Ds - kBassOffset}, {C - kBassOffset}), to_g = landing({C - kBassOffset}, {G - kBassOffset});
  CHECK(f.row(0) == (V{Ds - kBassOffset}));
  CHECK(f.row(1) == (V{C - kBassOffset}));
  CHECK(f.row(1 + to_c) == (V{G - kBassOffset}));
  CHECK(f.row(1 + to_c + to_g) == (V{C - kBassOffset})); // the newest let go: back to the one before it
  CHECK(f.row(1 + to_c + 2 * to_g).empty());
}

// At a width of one there is no bass column: any key writes its note in that column.
TEST(a_cursor_of_one_column_has_no_bass_column) {
  ChordFixture f;
  f.down('z');
  f.wait();
  f.up('z');
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.row(0) == (V{C - kBassOffset}));
  CHECK(f.row(1) == (V{C}));
}

// The bass column is not a root column of the keys' own: deleting and OFF act on the whole cursor.
TEST(clear_cursor_acts_on_the_bass_column_too) {
  ChordFixture f;
  f.group();
  f.down('z');
  f.down('q');
  f.wait();
  f.up('q');
  f.up('z');
  CHECK(f.row(0)[0] == C - kBassOffset);
  f.press(cellui::Key::Up);
  f.execute("clear-cursor");
  CHECK(f.row(0).empty());
}

// Without releases (a terminal that reports none) the bass is a row of its own.
TEST(a_bass_written_without_key_releases_goes_in_the_bass_column) {
  ChordFixture f;
  f.group();
  f.type("z");
  CHECK(f.row(0) == (V{C - kBassOffset}));
  f.type("Q"); // with Shift: the Alto
  CHECK(f.alto(1) == (V{C, E, G, Asu}));
}

namespace {
int glideAt(ChordFixture & f, int r); // below, with the rest of the hammer's helpers
// Moves the transport to a row, as the engine's snapshot does while it plays.
void transportAt(ChordFixture & f, int row) {
  PlaybackInfo info = f.controller->getPlaybackInfo();
  info.setIsPlaying(true);
  info.setAbsolutePos(row);
  f.controller->setPlaybackInfo(info);
  f.ui->step();
}
} // namespace

// While recording the transport gives the timing: a key is written on the row the transport is at when it is pressed, so a bass
// held from an earlier row and a chord pressed later are on different rows, the bass column of the chord's row left empty.
TEST(while_recording_a_held_bass_and_a_later_chord_are_on_the_rows_the_transport_was_at) {
  ChordFixture f;
  f.group();
  f.press(' '); // the transport runs
  transportAt(f, 0);
  f.down('z'); // the bass C, held
  transportAt(f, 4);
  f.down('q'); // the chord C four rows later
  f.wait();
  transportAt(f, 8);
  f.up('q');
  f.up('z');
  CHECK(f.row(0) == (V{C - kBassOffset}));
  CHECK(f.alto(4) == (V{C, E, G, Asu}));
  CHECK(emptyCell(f, 4, 0));
  CHECK(f.row(1).empty() && f.row(2).empty() && f.row(3).empty());
}

// Chords typed one after another land on consecutive rows, however far the view scrolls with them.
TEST(chords_typed_in_a_row_land_on_consecutive_rows_while_the_view_scrolls) {
  HeightFixture f;
  f.group();
  for (int i = 0; i < 60; i++) {
    CHECK(f.cursorRow() == i);
    f.down('q');
    f.up('q');
    CHECK(f.cursorRow() == i + 1);
    CHECK(!f.row(i).empty());
  }
}

// A second chord key pressed once the transport has moved on is a hammer-on on the row the transport is at; the first key's row keeps
// its chord.
TEST(while_recording_a_second_chord_key_is_written_on_the_row_the_transport_reached) {
  ChordFixture f;
  f.group();
  f.press(' ');
  transportAt(f, 2);
  f.down('q');
  transportAt(f, 3);
  f.down('r');
  f.up('q');
  f.up('r');
  CHECK(f.row(2).size() >= 4);
  CHECK(f.row(2)[3] == C);
  CHECK(f.row(3).size() >= 4);
  CHECK(f.row(3)[3] == F);
  CHECK(glideAt(f, 3) >= 0);
}

// An octave from 10 up is written as one hexadecimal digit and read back.
TEST(octaves_above_nine_are_written_and_read_in_hex) {
  for (auto tuning : {Tuning::EDO12, Tuning::EDO31, Tuning::EDO53}) {
    for (int octave : {0, 4, 9, 10, 11, 15}) {
      Note note(std::string("C-") + Note::octaveDigit(octave), tuning);
      auto text = note.toString(tuning);
      CHECK(text == std::string("C-") + Note::octaveDigit(octave));
      CHECK(Note(text, tuning).getValue() == note.getValue());
      CHECK(note.getValue() == (octave + 1) * Note::periodOf(tuning));
    }
  }
  CHECK(Note::octaveDigit(10) == "A");
  CHECK(Note::octaveDigit(15) == "F");
  CHECK(Note(std::string("A-A"), Tuning::EDO12).getValue() == Note(std::string("A-10"), Tuning::EDO12).getValue());
  CHECK(Note(std::string("A"), Tuning::EDO12).getValue() == Note(std::string("A-4"), Tuning::EDO12).getValue()); // a bare letter is no octave
}

TEST(a_value_below_octave_zero_is_known) {
  CHECK(Note::belowOctaveZero(Tuning::EDO53, 52));
  CHECK(!Note::belowOctaveZero(Tuning::EDO53, 53));
  CHECK(Note::belowOctaveZero(Tuning::EDO12, 11));
}

namespace {
// What the keys write on the row of the first track at a width of nine: the keys held together, then released.
V entered(ChordFixture & f, std::initializer_list<char> keys, int r = 0) {
  for (char key : keys) f.down(key);
  f.wait();
  for (auto key = std::rbegin(keys); key != std::rend(keys); ++key) f.up(*key);
  return trimmed(f.row(r));
}
} // namespace

// The number row goes on into the next octave: 9 and 0 are 1 and 2 an octave up, and l and ö their root keys, in every register.
TEST(the_number_row_ends_an_octave_above_its_start) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    ChordFixture f(scale);
    f.group();
    auto above = [](V row) {
      for (int & step : row) step += step == -1 ? 0 : 53;
      return row;
    };
    int at = 0;
    for (bool shifted : {true, false}) {
      f.chord_keys_shifted = shifted;
      const V first = entered(f, {'1'}, at), second = entered(f, {'2'}, at + 1);
      CHECK(first.size() > 3 && second.size() > 3);
      CHECK(entered(f, {'9'}, at + 2) == above(first));
      CHECK(entered(f, {'0'}, at + 3) == above(second));
      at += 4;
    }
    const V first = entered(f, {'a'}, at); // on its row before the next is entered
    CHECK(entered(f, {'l'}, at + 1) == above(first));
    const V second = entered(f, {'s'}, at + 2);
    f.pushStamped(0xF6, 0, cellui::Input::Kind::PRESS);
    f.wait();
    f.pushStamped(0xF6, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    CHECK(trimmed(f.row(at + 3)) == above(second));
  }
}

// The acceptance rows: C otonal, the keyboard's octave, eight columns. Shift moves each key up a register.
TEST(shift_moves_each_key_up_a_register) {
  ChordFixture f;
  f.group();
  // A bass key writes the Bass; with Shift its Tenor and the Tenor's closing note, and no Bass.
  CHECK(entered(f, {'z'}) == (V{C - kBassOffset}));
  CHECK(entered(f, {'Z'}, 1) == (V{-1, C - 53, G - 53, C}));
  CHECK(f.shows("C harmonic fifth"));
  // A chord key writes the Tenor on its own note; with Shift the Alto and its closing note.
  f.chord_keys_shifted = false;
  CHECK(entered(f, {'q'}, 2) == (V{-1, C - 53, G - 53, C}));
  f.chord_keys_shifted = true;
  CHECK(entered(f, {'q'}, 3) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
  CHECK(f.shows("C harmonic seventh"));
  // Without Shift the two keys write the Bass and the Tenor; with it the Tenor and the Alto.
  f.chord_keys_shifted = false;
  CHECK(entered(f, {'z', 'q'}, 4) == (V{C - kBassOffset, C - 53, G - 53, C}));
  f.chord_keys_shifted = true;
  CHECK(entered(f, {'Z', 'q'}, 5) == (V{-1, C - 53, G - 53, C, E, G, Asu, 53 + C}));
  CHECK(f.shows("C harmonic seventh"));
  CHECK(entered(f, {'V', 'q'}, 6) == (V{-1, F - 53, C, C, E, G, Asu, 53 + C}));
  CHECK(f.shows("C harmonic seventh / F"));
  // A key of the number row, whose chord has supporting notes.
  CHECK(entered(f, {'7'}, 7) == (V{-1, -1, -1, 45, 62, 76, 88, 98}));
  CHECK(f.shows("B♭ harmonic seventh"));
}

namespace {
void shiftKey(ChordFixture & f, bool down) {
  f.pushStamped(cellui::Key::LeftShift, down ? cellui::kModShift : 0u, down ? cellui::Input::Kind::PRESS : cellui::Input::Kind::RELEASE);
  f.ui->step();
}
// The columns that sound, from what has been queued since the last call.
struct SoundingColumns {
  std::multiset<int> columns;
  int struck = 0;
  void update(ChordFixture & f) {
    struck = 0;
    f.wait();
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto * e = dynamic_cast<PlaybackControlEvent *>(event.get());
      if (!e) continue;
      if (e->getType() == PlaybackControlEvent::PLAY_NOTE) columns.insert(e->getParameter2()), struck++;
      if (e->getType() == PlaybackControlEvent::STOP_NOTE) {
        if (auto at = columns.find(e->getParameter2()); at != columns.end()) columns.erase(at);
      }
    }
  }
};
} // namespace

// Shift pressed after the key: the held note is played again a register up, written on the row of its entry.
TEST(shift_after_a_held_chord_key_moves_it_to_its_alto) {
  ChordFixture f;
  f.group();
  SoundingColumns sounding;
  f.downPlain('q');
  sounding.update(f);
  CHECK(sounding.columns.size() == 3);
  shiftKey(f, true);
  sounding.update(f);
  CHECK(sounding.struck == 5 && sounding.columns.size() == 5);
  // The Tenor stays on its row, and the Alto goes on the next.
  CHECK(trimmed(f.row(0)) == (V{-1, C - 53, G - 53, C}));
  CHECK(trimmed(f.row(1)) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
  CHECK(f.shows("C harmonic seventh"));
  // The register follows Shift for as long as the key is held.
  shiftKey(f, false);
  sounding.update(f);
  CHECK(sounding.struck == 3 && sounding.columns.size() == 3);
  CHECK(trimmed(f.row(2)) == (V{-1, C - 53, G - 53, C}));
  shiftKey(f, true);
  sounding.update(f);
  CHECK(sounding.struck == 5 && sounding.columns.size() == 5);
  // Let go together, whichever is first, they write nothing more.
  shiftKey(f, false);
  f.up('q');
  sounding.update(f);
  CHECK(sounding.struck == 0 && sounding.columns.empty());
  CHECK(trimmed(f.row(1)) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}) && trimmed(f.row(3)) == trimmed(f.row(1)));
  CHECK(f.row(4).empty());
  // The next entry goes on the next row.
  f.down('q');
  f.up('q');
  CHECK(f.alto(4) == (V{C, E, G, Asu}));
}

TEST(shift_after_a_held_bass_key_adds_its_tenor) {
  ChordFixture f;
  f.group();
  SoundingColumns sounding;
  f.downPlain('z');
  shiftKey(f, true);
  sounding.update(f);
  CHECK(sounding.columns.size() == 4);
  CHECK(trimmed(f.row(0)) == (V{C - kBassOffset, C - 53, G - 53, C}));
  // Shift was for the chord key: the bass is alone under its Alto, as where Shift comes with the key.
  f.down('q');
  sounding.update(f);
  CHECK(sounding.columns.size() == 6);
  CHECK(trimmed(f.row(0)) == (V{C - kBassOffset, -1, -1, C, E, G, Asu, 53 + C}));
  f.up('q');
  f.upPlain('z');
  sounding.update(f);
  CHECK(sounding.columns.empty());
  // Alone, the bass key ends its Tenor with it.
  f.downPlain('z');
  shiftKey(f, true);
  f.upPlain('z');
  sounding.update(f);
  CHECK(sounding.columns.empty());
}

TEST(letting_shift_go_takes_the_tenor_from_a_held_bass_key) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();
    SoundingColumns sounding;
    f.downPlain('z');
    for (int i = 0; i < 2; i++) {
      shiftKey(f, true);
      sounding.update(f);
      CHECK(sounding.columns.size() == 4);
      shiftKey(f, false);
      sounding.update(f);
      CHECK(sounding.struck == 0 && sounding.columns.size() == 1);
      if (armed) CHECK(trimmed(f.row(0)) == (V{C - kBassOffset, C - 53, G - 53, C}) && f.row(1).empty());
    }
    f.upPlain('z');
    sounding.update(f);
    CHECK(sounding.columns.empty());
  }
}

TEST(letting_shift_go_leaves_a_key_pressed_with_it) {
  for (bool armed : {false, true}) {
    for (char key : {'q', 'z'}) {
      ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
      f.group();
      SoundingColumns sounding;
      shiftKey(f, true);
      f.downShift(key);
      sounding.update(f);
      const auto before = sounding.columns;
      shiftKey(f, false);
      sounding.update(f);
      CHECK(!before.empty() && sounding.struck == 0 && sounding.columns == before);
      f.upPlain(key);
      sounding.update(f);
      CHECK(sounding.columns.empty());
    }
  }
}

TEST(letting_shift_go_with_the_transport_running_writes_on_the_row_reached) {
  ChordFixture f;
  f.group();
  f.press(' ');
  transportAt(f, 0);
  f.downPlain('q');
  transportAt(f, 4);
  shiftKey(f, true);
  transportAt(f, 8);
  shiftKey(f, false);
  f.wait();
  transportAt(f, 12);
  f.up('q');
  CHECK(f.alto(4) == (V{C, E, G, Asu}));
  CHECK(f.row(8)[1] == C - 53 && f.row(8)[2] == G - 53 && f.row(8)[3] == C);
  for (int column : {4, 5, 6, 7}) CHECK(f.leafNotes(8)[static_cast<size_t>(column)].isOff());
  CHECK(f.leafNotes(12)[1].isOff() && f.leafNotes(12)[2].isOff() && f.leafNotes(12)[3].isOff());
  transportAt(f, 16);
  f.downPlain('z');
  transportAt(f, 20);
  shiftKey(f, true);
  transportAt(f, 24);
  shiftKey(f, false);
  // The Bass goes on where its Tenor ends.
  CHECK(!f.leafNotes(24)[0].isOff() && f.leafNotes(24)[1].isOff() && f.leafNotes(24)[2].isOff() && f.leafNotes(24)[3].isOff());
  transportAt(f, 28);
  f.upPlain('z');
  CHECK(f.leafNotes(28)[0].isOff());
}

TEST(a_key_hammered_on_as_shift_goes_joins_the_tenor) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.group();
    SoundingColumns sounding;
    f.downPlain('q');
    f.wait();
    shiftKey(f, true);
    f.wait();
    shiftKey(f, false);
    f.downPlain('r');
    sounding.update(f);
    CHECK(sounding.columns.size() == 3);
    f.upPlain('r');
    f.upPlain('q');
    sounding.update(f);
    CHECK(sounding.columns.empty());
  }
}

TEST(shift_after_a_held_key_with_the_transport_running_writes_on_the_row_reached) {
  ChordFixture f;
  f.group();
  f.press(' ');
  transportAt(f, 0);
  f.downPlain('q');
  transportAt(f, 4);
  shiftKey(f, true);
  transportAt(f, 8);
  f.up('q');
  CHECK(trimmed(f.row(0)) == (V{-1, C - 53, G - 53, C}));
  CHECK(f.alto(4) == (V{C, E, G, Asu}));
  // The Tenor ends where the Alto starts, and the Alto where its key is let go.
  CHECK(f.leafNotes(4)[1].isOff() && f.leafNotes(4)[2].isOff());
  CHECK(f.leafNotes(8)[3].isOff());
}

// On the very row the key wrote, the raised notes take the place of the ones before them.
TEST(shift_after_a_held_key_on_its_own_row_replaces_what_the_key_wrote) {
  ChordFixture f;
  f.group();
  f.press(' ');
  transportAt(f, 0);
  f.downPlain('q');
  shiftKey(f, true);
  f.up('q');
  CHECK(trimmed(f.row(0)) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
  transportAt(f, 4);
  f.downPlain('z');
  shiftKey(f, true);
  f.down('q');
  f.up('q');
  f.upPlain('z');
  CHECK(trimmed(f.row(4)) == (V{C - kBassOffset, -1, -1, C, E, G, Asu, 53 + C}));
}

TEST(shift_after_hammered_keys_moves_the_newest_and_leaves_nothing_sounding) {
  for (bool armed : {false, true}) {
    for (auto [first, second] : {std::pair{'q', 'r'}, std::pair{'z', 'v'}}) {
      ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
      f.group();
      SoundingColumns sounding;
      f.downPlain(first);
      f.downPlain(second);
      shiftKey(f, true);
      sounding.update(f);
      CHECK(sounding.columns.size() == (first == 'q' ? 5u : 4u));
      shiftKey(f, false);
      sounding.update(f);
      CHECK(sounding.columns.size() == (first == 'q' ? 3u : 1u));
      shiftKey(f, true);
      f.upPlain(second);
      f.upPlain(first);
      sounding.update(f);
      CHECK(sounding.columns.empty());
      // A bass key hammered on from a raised one takes its Tenor away.
      f.downPlain('z');
      shiftKey(f, true);
      f.downPlain('v');
      sounding.update(f);
      CHECK(sounding.columns.size() == 1);
      f.upPlain('v');
      f.upPlain('z');
      sounding.update(f);
      CHECK(sounding.columns.empty());
    }
  }
}

TEST(disarmed_shift_after_a_held_key_plays_the_register_above) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.group();
  SoundingColumns sounding;
  f.downPlain('q');
  shiftKey(f, true);
  sounding.update(f);
  CHECK(sounding.columns.size() == 5);
  shiftKey(f, false);
  sounding.update(f);
  CHECK(sounding.columns.size() == 3);
  f.up('q');
  f.downPlain('z');
  shiftKey(f, true);
  sounding.update(f);
  CHECK(sounding.columns.size() == 4);
  f.down('q');
  sounding.update(f);
  CHECK(sounding.columns.size() == 6);
  f.up('q');
  f.upPlain('z');
  sounding.update(f);
  CHECK(sounding.columns.empty() && f.blank(0));
}

// The Tenor's closing note is in the first Alto column, and not over an Alto that is there.
TEST(a_closing_note_goes_in_the_first_alto_column_over_what_was_there) {
  {
    ChordFixture f;
    f.group();
    // Shift with the bass F alone: its Tenor and the closing note in the first Alto column.
    CHECK(entered(f, {'V'}) == (V{-1, F - 53, C, F}));
  }
  {
    // A row whose Alto holds a chord loses it to a Tenor, with its closing note.
    ChordFixture f;
    f.group();
    CHECK(entered(f, {'q'}) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
    f.press(cellui::Key::Up);
    f.downShift('z');
    f.wait();
    f.upShift('z');
    CHECK(trimmed(f.row(0)) == (V{-1, C - 53, G - 53, C}));
  }
}

// The sizes: Shift on a bass key at each width, and the closing notes of both kinds of chord.
TEST(shift_with_a_bass_key_writes_the_tenor_and_its_closing_note_at_every_width) {
  for (int steps : {1, 2, 3, 4}) {
    ChordFixture f;
    f.group();
    CHECK(entered(f, {'Z'}) == (V{-1, C - 53, G - 53, C}));
  }
  ChordFixture f;
  CHECK(entered(f, {'Z'}) == (V{C - kBassOffset})); // one column: Shift changes nothing
}

// A second chord entered on a row that has one replaces its closing note too, not leaves the old one.
TEST(a_second_chord_on_the_same_row_replaces_the_closing_note) {
  {
    ChordFixture f;
    f.group();
    CHECK(entered(f, {'q'}) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
    f.press(cellui::Key::Up);
    CHECK(entered(f, {'w'}, 0) == (V{-1, -1, -1, Ds, 29, Asu, 55, 65}));
  }
  {
    ChordFixture f;
    f.group();
    CHECK(entered(f, {'Z'}) == (V{-1, C - 53, G - 53, C}));
    f.press(cellui::Key::Up);
    CHECK(entered(f, {'V'}, 0) == (V{-1, F - 53, C, F}));
  }
}

// A Bass clears nothing, a Tenor the Alto, an Alto the Tenor.
TEST(notes_that_do_not_fit_a_new_bass_or_chord_are_cleared) {
  {
    // A Bass keeps the Tenor and the Alto.
    ChordFixture f;
    f.group();
    f.chord_keys_shifted = true;
    CHECK(entered(f, {'Z', 'q'}) == (V{-1, C - 53, G - 53, C, E, G, Asu, 53 + C}));
    f.press(cellui::Key::Up);
    CHECK(entered(f, {'z'}, 0) == (V{C - kBassOffset, C - 53, G - 53, C, E, G, Asu, 53 + C}));
  }
  {
    // A Tenor keeps the Bass.
    ChordFixture f;
    f.group();
    CHECK(entered(f, {'z', 'q'}, 0) == (V{C - kBassOffset, -1, -1, C, E, G, Asu, 53 + C}));
    f.press(cellui::Key::Up);
    f.chord_keys_shifted = false;
    CHECK(entered(f, {'w'}, 0) == (V{C - kBassOffset, Ds - 53, Asu - 53, Ds}));
  }
  {
    // The whole Alto goes with the Tenor, also the columns the cursor does not reach.
    ChordFixture f;
    f.group();
    putNote(f, 0, 5, 9);
    CHECK(entered(f, {'Z'}) == (V{-1, C - 53, G - 53, C}));
  }
}

TEST(shift_works_on_any_layout_where_the_display_says_which_key_it_is) {
  // The shifted character is the layout's; the key without Shift is what makes it a note key.
  {
    ChordFixture f;
    f.group();
    f.pushShifted('"', '2', cellui::Input::Kind::PRESS); // D's key
    f.wait();
    f.pushShifted('"', '2', cellui::Input::Kind::RELEASE);
    CHECK(trimmed(f.row(0)) == (V{-1, -1, -1, 9, -8, -22, -34, 62}));
  }
  {
    // A terminal that reports no unshifted key: Shift with a digit is no note.
    ChordFixture f;
    f.group();
    f.pushShifted('%', 0, cellui::Input::Kind::PRESS);
    f.wait();
    f.pushShifted('%', 0, cellui::Input::Kind::RELEASE);
    CHECK(f.row(0).empty());
  }
}

TEST(shift_at_one_column_writes_the_plain_note) {
  ChordFixture f;
  f.downShift('q');
  f.upShift('q');
  CHECK(f.row(0) == (V{C}));
}

// A stack's notes start one after the other, lowest first, a few milliseconds apart.
TEST(a_bass_key_and_its_tenor_start_one_after_the_other) {
  chords::seedHumanizer(7);
  ChordFixture f;
  f.group();
  f.downShift('z');
  f.wait();
  f.upShift('z');
  auto delays = f.delays(0);
  CHECK(delays.size() >= 3);
  CHECK(delays[0] < delays[1] && delays[1] < delays[2]);
}

// A bass key and a chord key pressed almost together give one status line, the chord's name over the bass, not one name and then the other.
TEST(a_bass_and_a_chord_key_pressed_together_say_one_status) {
  auto said = [](std::initializer_list<char> keys, bool wait_between) {
    ChordFixture f;
    f.group();
    std::vector<std::string> messages;
    auto connection = f.controller->status_message.connect([&](const cellui::StyledLine & line) { messages.push_back(line.plain()); });
    for (char key : keys) {
      f.down(key);
      if (wait_between) f.wait();
    }
    f.wait();
    for (char key : keys) f.up(key);
    f.wait();
    return messages;
  };
  using M = std::vector<std::string>;
  // The bass first, the chord a moment later; and the other way about.
  CHECK(said({'v', 'q'}, false) == (M{"C harmonic seventh / F"}));
  CHECK(said({'q', 'v'}, false) == (M{"C harmonic seventh / F"}));
  // One key alone says its name once.
  CHECK(said({'q'}, false) == (M{"C harmonic seventh"}));
  CHECK(said({'v'}, false) == (M{"F"}));
  // Keys that are not together are two messages: the bass, then the chord over it.
  CHECK(said({'v', 'q'}, true) == (M{"F", "C harmonic seventh / F"}));
}

// ---- Hammering on and off ----

namespace {
// A track row's duration code. Automatic entry no longer writes a
// legacy rate command or continuation rows.
int glideAt(ChordFixture & f, int r) {
  auto target = resolveEditTarget(f.controller->getSong(), f.track_id, r);
  for (auto & command : target.pattern->getCommandsAt(target.effective_row))
    CHECK(!command.isPitchGlide());
  return pitch_glide::rowCode(target.pattern, target.effective_row);
}
bool offAt(ChordFixture & f, int r, int column) {
  auto target = resolveEditTarget(f.controller->getSong(), f.track_id, r);
  return target.pattern->getNote(target.effective_row, column).isOff();
}
// What the player was asked for since it was last read: the notes struck and the notes glided.
struct Heard {
  std::vector<int> struck, glided, stopped;
  int rate = -1;
};
Heard heard(ChordFixture & f) {
  Heard out;
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) {
    auto event = queue.pop();
    if (!event) continue;
    if (event->getType() == PlaybackControlEvent::PLAY_NOTE) out.struck.push_back(event->getParameter3() - kC);
    if (event->getType() == PlaybackControlEvent::GLIDE_NOTE) {
      out.glided.push_back(event->getParameter3() - kC);
      out.rate = event->getParameter4();
    }
    if (event->getType() == PlaybackControlEvent::STOP_NOTE) out.stopped.push_back(event->getParameter2());
  }
  return out;
}
// Each gesture writes exactly one row (even for an octave).
int rateOf(const V &, const V &) { return pitch_glide::defaultCode(); }
int landing(const V &, const V &) { return 1; }
const V kChordC = {C, E, G, Asu, 53 + C};
const V kChordF = {F, A, 53 + C, 53 + Ds, 53 + F};
} // namespace

// Instrument-owned profiles are resolved for the actual pool slot. Test
// both step entry and its live monitor against synthetic GM presets.
TEST(automatic_step_hammers_use_the_instruments_profile_and_record_the_same_code) {
  const auto path = (std::filesystem::path(TESTS_SCRATCH_DIR) / "hammer_profile.sf2").string();
  sf2fixture::writeMinimalSf2(path, {{"Keys", 0, {}, {}}, {"Strings", 25, {}, {}}, {"Trumpet", 56, {}, {}}, {"Brass", 57, {}, {}}});
  InstrumentProvider provider;
  provider.loadSoundFont(path);
  for (const auto & [name, code] : std::vector<std::pair<std::string, int>>{
         {"piano.acoustic.grand", -1},
         {"guitar.acoustic.steel", pitch_glide::encode(120.0 * std::log2(4.0 / 3.0))},
         {"brass.trumpet", pitch_glide::encode(PitchArticulation::brassSlur().value)},
         {"brass.trombone", pitch_glide::defaultCode()}}) {
    ChordFixture f;
    auto & song = f.controller->getSong();
    auto instrument = std::make_unique<GenericInstrument>();
    instrument->setFrom(name);
    instrument->prepare(provider);
    song.addInstrument(std::move(instrument));
    song.editTrack(f.track_id, [](Track & track) { static_cast<InstrumentTrack &>(track).setInstrumentId(1); });
    f.group();
    f.down('z'); // C
    f.wait();
    heard(f);
    f.down('v'); // F, 4/3 above the first pitch (about 498 cents)
    f.wait();
    const auto on = heard(f);
    CHECK(glideAt(f, 1) == code);
    if (code < 0) CHECK(on.glided.empty() && on.struck.size() == 1);
    else {
      CHECK(on.struck.empty() && on.glided.size() == 1);
      CHECK(on.rate == code);
    }
    f.up('v');
    f.up('z');
    f.wait();
  }
}

TEST(speed_profile_uses_corrected_pitch_and_the_previous_dispatched_motion) {
  const auto path = (std::filesystem::path(TESTS_SCRATCH_DIR) / "hammer_profile_ratios.sf2").string();
  sf2fixture::writeMinimalSf2(path, {{"Strings", 25, {}, {}}});
  InstrumentProvider provider;
  provider.loadSoundFont(path);
  ChordFixture f;
  auto & song = f.controller->getSong();
  song.setTuning(Tuning::EDO12);
  auto instrument = std::make_unique<GenericInstrument>();
  instrument->setFrom("guitar.acoustic.steel");
  instrument->prepare(provider);
  song.addInstrument(std::move(instrument));
  song.editTrack(f.track_id, [](Track & track) { static_cast<InstrumentTrack &>(track).setInstrumentId(1); });

  auto & player = f.controller->chordPlayer();
  std::optional<hammer::PitchMotion> motion;
  const auto start = hammer::PitchMotion::Time{};
  const auto higher = ratioIndex(Ratio{9, 5}), lower = ratioIndex(Ratio{7, 4});
  const int value = 70; // same 12-EDO step, different corrected pitches
  const auto codes = player.hammerCodes(f.track_id, {{0, value, value, higher, lower, &motion}}, start);
  const int code = codes.at(f.track_id);
  CHECK(code == pitch_glide::encode(4.9)); // 49 cents at 10,000 cents/s
  CHECK(motion.has_value());
  if (!motion) return;
  CHECK_NEAR(motion->from - motion->to, 49.0, 0.001);
  const auto interrupted = start + std::chrono::milliseconds(2);
  const double current = motion->at(interrupted), initial = motion->from;
  const int back = player.hammerCodes(f.track_id, {{0, value, value, lower, higher, &motion}}, interrupted).at(f.track_id);
  CHECK(back == pitch_glide::encode(std::abs(current - initial) / 10.0));
  CHECK(back > 0 && back < code);
  CHECK_NEAR(motion->to, initial, 1e-6);
  CHECK_NEAR(motion->from, current, 1e-6);
}

// A chord key pressed while another is held bends the notes to its chord on a new row, and releasing it bends them back.
TEST(a_chord_key_hammered_on_and_off_writes_a_row_for_each_and_glides) {
  HeightFixture f;
  f.group();
  f.down('q');
  f.wait();
  CHECK(f.chordRow(0) == kChordC);
  heard(f);
  f.down('r');
  f.wait();
  CHECK(f.chordRow(1) == kChordF);
  CHECK(glideAt(f, 1) == rateOf(kChordC, kChordF));
  // The sounding notes move: nothing is struck again.
  auto on = heard(f);
  CHECK(on.struck.empty() && on.glided.size() == 5);
  CHECK(on.rate == glideAt(f, 1));
  CHECK(f.shows("F harmonic seventh"));
  f.up('r');
  f.wait();
  const int span = landing(kChordC, kChordF);
  CHECK(f.chordRow(1 + span) == kChordC);
  CHECK(glideAt(f, 1 + span) == rateOf(kChordF, kChordC));
  // No continuation row is needed; releasing the key writes the next target.
  CHECK(span == 1);
  auto off = heard(f);
  CHECK(off.struck.empty() && off.glided.size() == 5);
  f.up('q');
  f.wait();
  // The first row has no glide command, and the cursor is one step below the last row written.
  CHECK(glideAt(f, 0) == -1);
  CHECK(f.cursorRow() == 1 + 2 * span);
  // The whole entry, all its rows, is one undo step.
  f.execute("undo");
  CHECK(f.blank(0) && f.blank(1) && f.blank(1 + span));
}

// The cursor goes on to the row below each hammer as it is written, not only when the keys are let go.
TEST(the_cursor_goes_on_at_each_hammer_on) {
  HeightFixture f;
  f.group();
  f.down('q');
  f.wait();
  CHECK(f.cursorRow() == 0);
  f.down('r');
  f.wait();
  const int span = landing(kChordC, kChordF);
  CHECK(f.cursorRow() == 1 + span);
  f.up('r');
  f.wait();
  CHECK(f.cursorRow() == 1 + 2 * span);
  f.up('q');
  f.wait();
  CHECK(f.cursorRow() == 1 + 2 * span);
}

// Keys let go together make no hammer-off, whichever order they come in.
TEST(keys_let_go_at_once_make_no_hammer_off) {
  HeightFixture f;
  f.group();
  f.down('q');
  f.wait();
  f.down('r');
  f.wait();
  f.up('r');
  f.up('q');
  f.wait();
  const int span = landing(kChordC, kChordF);
  CHECK(f.chordRow(1) == kChordF);
  CHECK(f.blank(1 + span));
  CHECK(f.cursorRow() == 1 + span);
}

// Releasing the older key first leaves the newest in charge: nothing is written for it.
TEST(releasing_the_older_key_of_a_hammer_writes_nothing) {
  HeightFixture f;
  f.group();
  f.down('q');
  f.wait();
  f.down('r');
  f.wait();
  heard(f);
  f.up('q');
  f.wait();
  const int span = landing(kChordC, kChordF);
  CHECK(f.blank(1 + span));
  auto none = heard(f);
  CHECK(none.struck.empty() && none.glided.empty() && none.stopped.empty()); // the notes keep sounding
  f.up('r');
  f.wait();
  CHECK(f.blank(1 + span));
  CHECK(f.chordRow(1) == kChordF);
  CHECK(f.cursorRow() == 1 + span);
  CHECK(!heard(f).stopped.empty()); // the last release ends them
}

// The same for a bass key.
TEST(a_bass_key_hammered_on_glides_to_its_note_on_a_new_row) {
  HeightFixture f;
  f.group();
  f.down('z');
  f.wait();
  CHECK(f.row(0) == (V{C - kBassOffset}));
  heard(f);
  f.down('v');
  f.wait();
  CHECK(f.row(1) == (V{F - kBassOffset}));
  CHECK(glideAt(f, 1) == rateOf({C - kBassOffset}, {F - kBassOffset}));
  auto on = heard(f);
  CHECK(on.struck.empty() && on.glided == (V{F - kBassOffset}));
  f.up('z');
  f.up('v');
  f.wait();
  const int span = landing({C - kBassOffset}, {F - kBassOffset});
  CHECK(f.blank(1 + span));
  CHECK(f.cursorRow() == 1 + span);
  // A hammer-off of a bass key.
  HeightFixture g;
  g.group();
  g.down('z');
  g.down('v');
  g.wait();
  g.up('v');
  g.wait();
  CHECK(g.row(1 + span) == (V{C - kBassOffset}));
  CHECK(glideAt(g, 1 + span) == rateOf({F - kBassOffset}, {C - kBassOffset}));
  g.up('z');
  CHECK(g.cursorRow() == 1 + 2 * span);
  g.execute("undo");
  CHECK(g.blank(0) && g.blank(1) && g.blank(1 + span));
}

// A bass key with Shift enters a Tenor and one without a Bass: neither hammers from the other or moves its notes.
TEST(a_bass_and_a_bass_keys_tenor_do_not_hammer) {
  ChordFixture f;
  f.group();
  f.downShift('z');
  f.wait();
  CHECK(f.row(0) == (V{-1, C - 53, G - 53, C}));
  f.downPlain('v'); // joins the Tenor's row
  f.wait();
  CHECK(f.row(0) == (V{F - kBassOffset, C - 53, G - 53, C}));
  CHECK(f.blank(1));
  f.up('v');
  f.up('z');
  // The other way about.
  ChordFixture g;
  g.group();
  g.down('z');
  g.wait();
  g.downShift('v');
  g.wait();
  CHECK(g.row(0) == (V{C - kBassOffset, F - 53, C, F}));
}

// A column with no target gets an OFF; a chord key under only a bass key is no hammer.
TEST(a_hammer_ends_the_columns_the_new_chord_does_not_reach) {
  ChordFixture f(Scale::DIAMOND);
  f.group();
  f.down('q'); // C: its Alto and the closing note
  f.wait();
  CHECK(trimmed(f.row(0)) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
  f.down('w'); // a chord that ends at the Tenor: the note alone, and the other columns have no target
  f.wait();
  CHECK(f.row(1)[4] == 12); // in the column of the nearest note, E
  CHECK(!offAt(f, 1, 4));
  for (int column : {3, 5, 6, 7}) CHECK(offAt(f, 1, column));
  f.up('w');
  f.up('q');
}

TEST(a_chord_key_under_a_held_bass_is_not_a_hammer) {
  HeightFixture f;
  f.group();
  f.down('z');
  f.down('q');
  f.wait();
  CHECK(f.row(0) == (V{C - kBassOffset, -1, -1, C, E, G, Asu, 53 + C}));
  CHECK(f.blank(1));
  f.up('q');
  f.up('z');
  CHECK(f.cursorRow() == 1);
}

// The first key's Shift decides the chord's registers; the new chord key's own is ignored.
TEST(a_hammered_chord_key_writes_the_registers_of_the_key_before_it) {
  ChordFixture f;
  f.group();
  f.downPlain('q'); // its Tenor
  f.wait();
  CHECK(f.row(0) == (V{-1, C - 53, G - 53, C}));
  f.downShift('r'); // with Shift: the key before it had none, so the Tenor is bent
  f.wait();
  CHECK(f.row(1) == (V{-1, F - 53, C, F}));
  f.upShift('r');
  f.upPlain('q');
  // The other way about: the first key's Shift decides, and the new key's own is ignored.
  ChordFixture g;
  g.group();
  g.downShift('q');
  g.wait();
  g.downPlain('r');
  g.wait();
  CHECK(g.alto(1) == (V{F, A, 53 + C, 53 + Ds}));
  g.upPlain('r');
  g.upShift('q');
}

// While recording, the rows are the ones the transport is at when each key goes down or comes up.
TEST(while_recording_a_hammer_is_written_on_the_transport_rows) {
  ChordFixture f;
  f.group();
  f.press(' ');
  transportAt(f, 0);
  f.down('q');
  f.wait();
  transportAt(f, 4);
  f.down('r');
  f.wait();
  transportAt(f, 6);
  f.up('r');
  f.wait();
  f.up('q');
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  CHECK(f.alto(4) == (V{F, A, 53 + C, 53 + Ds}));
  CHECK(glideAt(f, 4) >= 0);
  CHECK(f.alto(6) == (V{C, E, G, Asu}));
  CHECK(glideAt(f, 6) >= 0);
  CHECK(f.blank(1) && f.blank(5));
}

// What the row held before the recording is no strike of it: the hammer's row gets its glide all the same.
TEST(a_hammer_recorded_over_notes_keeps_its_glide) {
  ChordFixture f;
  f.group();
  {
    Song::Edit edit(f.controller->getSong(), "test");
    auto target = resolveEditTarget(f.controller->getSong(), f.track_id, 4);
    for (int column = 0; column < 8; column++) target.pattern->setNote(target.effective_row, column, Note(200 + column, 100));
  }
  f.press(' ');
  transportAt(f, 0);
  f.down('q');
  f.wait();
  transportAt(f, 4);
  f.down('r');
  f.wait();
  CHECK(glideAt(f, 4) >= 0);
  f.up('r');
  f.up('q');
}

// Struck and glided on within a row, a note is a strike there; a lap later on the same row it glides.
TEST(a_hammer_on_the_row_of_its_first_key_glides_only_a_lap_later) {
  for (bool lap : {false, true}) {
    ChordFixture f;
    f.group();
    f.press(' ');
    transportAt(f, 4);
    f.down('q');
    f.wait();
    if (lap) {
      transportAt(f, 8);
      f.advance(std::chrono::seconds(4));
      transportAt(f, 4);
    }
    f.down('r');
    f.wait();
    CHECK((glideAt(f, 4) >= 0) == lap);
    f.up('r');
    f.up('q');
  }
}

// A chord struck over a hammered row takes the glide with the notes it replaces; a note beside it keeps it.
TEST(a_chord_struck_over_a_hammered_row_takes_its_glide_off) {
  for (bool beside : {false, true}) {
    ChordFixture f;
    f.group();
    f.press(' ');
    transportAt(f, 0);
    f.down('q');
    f.wait();
    transportAt(f, 4);
    f.down('r');
    f.wait();
    transportAt(f, 6);
    f.up('r');
    f.up('q');
    f.wait();
    CHECK(glideAt(f, 4) >= 0);
    if (beside) {
      Song::Edit edit(f.controller->getSong(), "test");
      auto target = resolveEditTarget(f.controller->getSong(), f.track_id, 4);
      target.pattern->setNote(target.effective_row, 0, Note(kC - kBassOffset, 100));
    }
    transportAt(f, 4);
    f.down('q');
    f.wait();
    CHECK((glideAt(f, 4) >= 0) == beside);
    f.up('q');
  }
}

// A key hammered on late in a row still brings its note all the way when the song is played: the recorded cells, played by a
// sine, end on the note the key gave.
TEST(a_hammer_recorded_late_in_a_row_reaches_its_note) {
  for (double at : {0.0, 0.5, 0.9}) {
    ChordFixture f;
    f.group();
    f.press(' ');
    transportAt(f, 0);
    f.down('z');
    f.wait();
    PlaybackInfo info = f.controller->getPlaybackInfo();
    info.setAbsolutePos(4);
    info.setSampleInterval(1000);
    info.setSamplePos(static_cast<int>(at * 1000));
    f.controller->setPlaybackInfo(info);
    f.ui->step();
    f.down('v'); // C to F, 22 steps
    f.wait();

    constexpr int kRows = 16;
    Song song(Tuning::EDO53);
    song.addInstrument(std::make_unique<Oscillator>(WaveformType::SINE));
    const int id = song.addTrack(std::make_unique<InstrumentTrack>(0)).getInternalId();
    auto arrangement = song.getArrangement();
    Note last;
    for (int r = 0; r < kRows; r++) {
      const auto recorded = resolveEditTarget(f.controller->getSong(), f.track_id, r);
      const auto note = recorded.pattern->getNote(recorded.effective_row, 0);
      if (note.hasContent()) arrangement.setNote(r, id, 0, note);
      if (note.isNoteOn()) last = note;
      for (auto & command : recorded.pattern->getCommandsAt(recorded.effective_row)) {
        if (command.isDefined()) arrangement.setCommand(r, id, command);
      }
    }
    CHECK(last.isNoteOn() && last.getValue() == kC - kBassOffset + F);

    ChannelConfiguration config(44100, 1);
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setIsPlaying(true);
    const int row = config.getSampleInterval(song.getTempo());
    state.renderBlock(kRows * row - 1, song, *mixer);
    const auto out = mixer->encode();
    const float * left = out.getChannelData(0);
    // The pitch of the last four rows, from the rising zero crossings.
    double first = -1.0, final = -1.0;
    int periods = -1;
    for (int i = (kRows - 4) * row; i < kRows * row - 1; i++) {
      if (!(left[i - 1] < 0 && left[i] >= 0)) continue;
      final = i - static_cast<double>(left[i]) / (static_cast<double>(left[i]) - static_cast<double>(left[i - 1]));
      if (periods < 0) first = final;
      periods++;
    }
    CHECK(periods > 10);
    const double hz = 44100.0 * periods / (final - first);
    const double wanted = static_cast<double>(getFrequencyFor(Tuning::EDO53, last.getValue())) * std::exp2(last.getTuningCorrectionCents() / 1200.0);
    CHECK_NEAR(static_cast<float>(1200.0 * std::log2(hz / wanted)), 0.0f, 2.0f); // cents
  }
}

// A terminal that reports no releases cannot tell a key is held: no hammering.
TEST(without_key_releases_nothing_is_hammered) {
  ChordFixture f;
  f.group();
  f.pushStamped('Q', 0, cellui::Input::Kind::UNKNOWN);
  f.ui->step();
  f.wait();
  f.pushStamped('R', 0, cellui::Input::Kind::UNKNOWN);
  f.ui->step();
  f.wait();
  CHECK(f.alto(0) == (V{C, E, G, Asu}));
  CHECK(f.alto(1) == (V{F, A, 53 + C, 53 + Ds}));
  CHECK(glideAt(f, 1) == -1);
}

// Disarmed nothing is written, but the keys still sound as a hammer: the notes glide and are not struck again.
TEST(disarmed_a_hammered_key_only_glides_the_sounding_notes) {
  for (bool bass : {false, true}) {
    ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
    f.group();
    const char first = bass ? 'z' : 'q', second = bass ? 'v' : 'r';
    f.down(first);
    f.wait();
    heard(f);
    f.down(second);
    f.wait();
    auto on = heard(f);
    CHECK(on.struck.empty());
    CHECK(on.glided.size() == (bass ? 1u : 5u));
    CHECK(f.blank(0) && f.blank(1));
    // The newest let go: back to the first, still without a new note.
    f.up(second);
    f.wait();
    auto off = heard(f);
    CHECK(off.struck.empty() && off.glided.size() == (bass ? 1u : 5u));
    CHECK(off.stopped.empty());
    // The last key ends the notes.
    f.up(first);
    f.wait();
    CHECK(!heard(f).stopped.empty());
  }
}

// What a hammer sounds is what it records: the same notes glide to the same places at the same rate.
TEST(a_hammer_sounds_what_it_records) {
  for (bool bass : {false, true}) {
    auto run = [&](bool armed) {
      ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, armed);
      f.group();
      const char first = bass ? 'z' : 'q', second = bass ? 'v' : 'r';
      std::vector<Heard> out;
      f.down(first);
      f.wait();
      out.push_back(heard(f));
      f.down(second);
      f.wait();
      out.push_back(heard(f));
      f.up(second);
      f.wait();
      out.push_back(heard(f));
      f.up(first);
      f.wait();
      out.push_back(heard(f));
      return out;
    };
    const auto recorded = run(true), auditioned = run(false);
    for (size_t i = 0; i < recorded.size(); i++) {
      auto a = recorded[i].glided, b = auditioned[i].glided;
      std::sort(a.begin(), a.end());
      std::sort(b.begin(), b.end());
      CHECK(a == b);
      auto s1 = recorded[i].struck, s2 = auditioned[i].struck;
      std::sort(s1.begin(), s1.end());
      std::sort(s2.begin(), s2.end());
      CHECK(s1 == s2);
      CHECK(recorded[i].rate == auditioned[i].rate);
    }
  }
}

// The chord key of a hammer takes the bass held under it: the bass line's newest key.
TEST(a_chord_hammered_over_a_bass_is_named_over_it) {
  ChordFixture f;
  f.group();
  f.down('z');
  f.down('q');
  f.wait();
  f.down('r');
  f.wait();
  CHECK(f.shows("F harmonic seventh / C"));
  f.up('r');
  f.up('q');
  f.up('z');
}

namespace {
// A one-shot clip of eight rows placed at the first row of the fixture's track, with a note on `note_row` of its pattern.
void placeClipWithNote(ChordFixture & f, int note_row) {
  auto & song = f.controller->getSong();
  Song::Edit edit(song, "clip");
  Clip clip(f.track_id);
  clip.setLength(8);
  clip.setLooping(false);
  song.addClip(std::move(clip));
  placeClipInstance(song, f.track_id, 0, 0);
  song.getClips(f.track_id)[0].getLeafPattern().setNote(note_row, 0, Note(kC, 0x40, 0));
  f.controller->ensureNoteColumns(f.track_id, 1);
}
} // namespace

TEST(kill_row_on_a_clip_instance_places_a_stop_and_leaves_the_clip_pattern) {
  ChordFixture f;
  placeClipWithNote(f, 4);
  auto & song = f.controller->getSong();
  f.controller->moveEditPosition(4);
  f.ui->step();
  f.execute("kill-row");
  CHECK(resolveInstanceAt(song, f.track_id, 4).clip_index == Arrangement::kStopInstance);
  CHECK(resolveInstanceAt(song, f.track_id, 3).clip_index == 0);
  CHECK(song.getClips(f.track_id)[0].getLeafPattern().getNote(4, 0).isDefined());
}

TEST(inserting_and_removing_a_row_on_a_clip_instance_moves_the_background_commands_too) {
  ChordFixture f;
  placeClipWithNote(f, 3);
  auto & song = f.controller->getSong();
  {
    Song::Edit edit(song, "command");
    song.getArrangement().patternFor(f.track_id).setCommand(3, Command("-G04"));
  }
  f.controller->moveEditPosition(1);
  f.ui->step();
  auto clip = [&](int r) { return song.getClips(f.track_id)[0].getLeafPattern().getNote(r, 0).isDefined(); };
  auto command = [&](int r) { return song.getArrangement().getCommand(r, f.track_id).isDefined(); };
  f.execute("insert-row");
  CHECK(clip(4) && !clip(3));
  CHECK(command(4) && !command(3));
  f.execute("remove-row");
  CHECK(clip(3) && !clip(4));
  CHECK(command(3) && !command(4));
}

TEST(a_chord_key_keeps_an_off_in_the_other_registers_of_its_row) {
  ChordFixture f;
  f.group();
  f.chord_keys_shifted = false;
  {
    Song::Edit edit(f.controller->getSong(), "off");
    auto target = resolveEditTarget(f.controller->getSong(), f.track_id, 0);
    target.pattern->setNote(target.effective_row, 4, Note("off", Tuning::EDO53));
    target.pattern->setNote(target.effective_row, 5, Note(kC, 0x40, 0));
  }
  f.controller->ensureNoteColumns(f.track_id, 6);
  f.down('q');
  f.wait();
  f.up('q');
  auto target = resolveEditTarget(f.controller->getSong(), f.track_id, 0);
  CHECK(target.pattern->getNote(target.effective_row, 4).isOff());
  CHECK(!target.pattern->getNote(target.effective_row, 5).isDefined());
}

TEST(a_bass_key_with_a_cursor_of_several_rows_leaves_an_alto_arpeggio) {
  ChordFixture f;
  f.group();
  f.execute("set-edit-step-4");
  f.down('q'); // the Alto, shifted: an arpeggio over four rows
  f.wait();
  f.up('q');
  std::vector<V> before;
  for (int r = 0; r < 4; r++) before.push_back(f.row(r));
  f.controller->moveEditPosition(-f.controller->getPlaybackInfo().getAbsolutePosition());
  f.ui->step();
  f.down('z');
  f.wait();
  f.up('z');
  for (int r = 0; r < 4; r++) {
    auto now = f.row(r);
    for (size_t c = 3; c < before[static_cast<size_t>(r)].size(); c++) CHECK(now[c] == before[static_cast<size_t>(r)][c]);
  }
  CHECK(f.row(0)[0] == C - kBassOffset);
}

// ---- Chord entry on a group track ----

namespace {

// The fresh song's track, then a group of `count` instrument tracks (a percussion track before the last, with `drums`), the
// cursor on the group.
template <class Host>
struct StackFixtureOn : ChordFixtureOn<Host> {
  using Base = ChordFixtureOn<Host>;
  using Base::chord_keys_shifted;
  using Base::controller;
  using Base::downPlain;
  using Base::downShift;
  using Base::press;
  using Base::ui;
  using Base::upPlain;
  using Base::upShift;
  using Base::wait;

  explicit StackFixtureOn(int count = 2, bool drums = false, Scale scale = Scale::OTONAL, bool armed = true, cellui::DisplayInfo display = {},
                          const std::string & layout = "")
      : Base(scale, {}, armed, std::move(display)) {
    chord_keys_shifted = false;
    auto group = std::make_unique<Group>();
    // A layout names the children in order: I an instrument, D a drum track, N a nested group with an instrument of its own.
    for (char kind : layout) {
      if (kind == 'I') parts.push_back(group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId());
      if (kind == 'D') drum = group->addChild(std::make_unique<PercussionTrack>()).getInternalId();
      if (kind == 'N') {
        auto inner = std::make_unique<Group>();
        nested = inner->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
        group->addChild(std::move(inner));
      }
    }
    for (int i = 0; layout.empty() && i < count; i++) {
      if (drums && i == count - 1) drum = group->addChild(std::make_unique<PercussionTrack>()).getInternalId();
      parts.push_back(group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId());
    }
    stack_id = controller->getSong().addTrack(std::move(group)).getInternalId();
    ui->step();
    press(cellui::Key::Right, kModCtrl); // the fresh song's percussion track
    press(cellui::Key::Right, kModCtrl);
    CHECK(controller->getSong().getCurrentTrackId() == stack_id);
  }
  int stack_id = -1;
  int drum = -1;
  int nested = -1;
  std::vector<int> parts;

  static StackFixtureOn withLayout(const std::string & layout, bool armed = true) { return StackFixtureOn(0, false, Scale::OTONAL, armed, {}, layout); }
  void put(int id, int r, int column, int value) {
    Song::Edit edit(controller->getSong(), "test note", Song::Edit::Kind::CONTENT);
    auto target = resolveEditTarget(controller->getSong(), id, r);
    target.pattern->setNote(target.effective_row, column, Note(value, 100, 0));
  }
  std::vector<Note> leafNotesOf(int id, int r) {
    auto target = resolveEditTarget(controller->getSong(), id, r);
    auto view = target.pattern->getNotes(target.effective_row);
    return {view.begin(), view.end()};
  }
  LeafTrack::Monitor monitorOf(int id) { return leaf(id).getMonitor(); }
  const LeafTrack & leaf(int id) { return dynamic_cast<const LeafTrack &>(*controller->getSong().getMasterTrack().getChildByInternalId(id)); }
  void midi(MidiEvent::Type type, int note = 60, int velocity = 100) {
    static_cast<UI &>(*ui).handleMidiEvent(MidiEvent(type, static_cast<short>(note), static_cast<short>(velocity)));
    ui->step();
  }
  // Every event queued since the last call, of the given type: (track, second parameter, third).
  std::vector<std::array<int, 3>> events(PlaybackControlEvent::Type type) {
    std::vector<std::array<int, 3>> out;
    auto & queue = controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto * e = dynamic_cast<PlaybackControlEvent *>(event.get());
      if (e && e->getType() == type) out.push_back({e->getParameter1(), e->getParameter2(), e->getParameter3()});
    }
    return out;
  }

  V rowOf(int id, int r) {
    auto target = resolveEditTarget(controller->getSong(), id, r);
    V out;
    for (auto & note : target.pattern->getNotes(target.effective_row)) out.push_back(note.isDefined() ? (note.isOff() ? -999 : note.getValue() - kC) : -1);
    return trimmed(out);
  }
  // The row as the stack's columns: the Bass, two of the Tenor, the Alto, the Soprano and its closing note.
  V stackRow(int r) {
    auto stack = ChordStack::of(controller->getSong(), stack_id);
    V out;
    if (!stack) return out;
    for (auto id : parts) {
      auto row = rowOf(id, r);
      row.resize(static_cast<std::size_t>(stack->columnsOf(id)), -1);
      out.insert(out.end(), row.begin(), row.end());
    }
    return trimmed(out);
  }
  // A key held alone and let go; the cursor goes a row down.
  void tap(char key) {
    wait();
    downPlain(key);
    upPlain(key);
  }
  void tapShifted(char key) {
    wait();
    downShift(key);
    upShift(key);
  }
  std::string registers(int i) {
    auto stack = ChordStack::of(controller->getSong(), stack_id);
    return stack ? stack->registersOf(parts[static_cast<std::size_t>(i)]) : "";
  }
  // The tracks the notes played since the last call sounded on.
  std::vector<int> sounded() {
    std::vector<int> out;
    auto & queue = controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto * note = dynamic_cast<PlaybackControlEvent *>(event.get());
      if (note && note->getType() == PlaybackControlEvent::PLAY_NOTE) out.push_back(note->getParameter1());
    }
    return out;
  }
};

using StackFixture = StackFixtureOn<DriverHost>;

} // namespace

TEST(chord_stack_registers_are_shared_by_the_number_of_tracks) {
  const std::vector<std::vector<const char *>> expected = {{"B T A S"}, {"B", "T A S"}, {"B", "T", "A S"}, {"B", "T", "A", "S"}};
  for (int count = 1; count <= 4; count++) {
    StackFixture f(count);
    for (int i = 0; i < count; i++) CHECK(f.registers(i) == expected[static_cast<std::size_t>(count - 1)][static_cast<std::size_t>(i)]);
  }
}

TEST(chord_stack_effect_wrappers_preserve_registers_and_note_entry) {
  StackFixture f(2);
  auto & song = f.controller->getSong();
  const int wrapper = song.wrapTrack(f.parts[0], std::make_unique<Amplifier>());
  CHECK(wrapper >= 0);
  CHECK(song.wrapTrack(wrapper, std::make_unique<Amplifier>()) >= 0);
  CHECK(song.wrapTrack(f.parts[1], std::make_unique<Amplifier>()) >= 0);
  f.ui->step();
  CHECK(ChordStack::isGrouped(song, f.parts[0]));
  CHECK(ChordStack::isGrouped(song, f.parts[1]));
  CHECK(f.registers(0) == "B");
  CHECK(f.registers(1) == "T A S");
  CHECK(ChordStack::leadOf(song, f.stack_id) == f.parts[0]);
  CHECK(ChordStack::holds(song, f.stack_id, f.parts[1]));
  f.tap('z');
  CHECK(f.rowOf(f.parts[0], 0) == V({-106}));
  f.tapShifted('z');
  CHECK(f.rowOf(f.parts[1], 1) == V({-53, -22, 0}));
}

TEST(chord_stack_split_follows_a_track_added_to_the_group) {
  StackFixture f(2);
  auto added = f.controller->getSong().addTrack(std::make_unique<InstrumentTrack>(0), f.parts.back()).getInternalId();
  f.parts.push_back(added);
  CHECK(f.registers(0) == "B");
  CHECK(f.registers(1) == "T");
  CHECK(f.registers(2) == "A S");
}

// The same keys give the same notes in the stack's columns as at the widest cursor of one track, however the tracks share them.
TEST(chord_stack_keys_write_what_the_wide_cursor_writes_for_every_split) {
  auto keys = [](auto & f) {
    for (auto [key, shift] : {std::pair{'z', false}, {'z', true}, {'q', false}, {'q', true}}) {
      f.wait();
      if (shift) {
        f.downShift(key);
        f.upShift(key);
      } else {
        f.downPlain(key);
        f.upPlain(key);
      }
    }
  };
  ChordFixture wide;
  wide.chord_keys_shifted = false;
  wide.group();
  keys(wide);
  for (int count = 1; count <= 4; count++) {
    StackFixture f(count);
    keys(f);
    for (int r = 0; r < 4; r++) CHECK(f.stackRow(r) == trimmed(wide.row(r)));
  }
}

TEST(chord_stack_bass_and_tenor_unshifted_tenor_and_alto_shifted) {
  StackFixture f(2);
  f.tap('z'); // the Bass
  CHECK(f.rowOf(f.parts[0], 0) == V({-106}));
  CHECK(f.rowOf(f.parts[1], 0).empty());
  f.tapShifted('z'); // the Tenor alone, and its closing note in the Alto's first column
  CHECK(f.rowOf(f.parts[0], 1).empty());
  CHECK(f.rowOf(f.parts[1], 1) == V({-53, -22, 0}));
  f.wait();
  CHECK(f.shows("C harmonic fifth"));
  f.tapShifted('q'); // the Alto and its closing note
  CHECK(f.rowOf(f.parts[0], 2).empty());
  CHECK(f.rowOf(f.parts[1], 2) == V({-1, -1, C, E, G, Asu, 53}));
  f.wait();
  CHECK(f.shows("C harmonic seventh"));
}

TEST(chord_stack_bass_held_under_a_chord) {
  StackFixture f(2);
  f.wait();
  f.downShift('v'); // bass F, held
  f.downShift('q');
  f.upShift('q');
  f.upShift('v');
  CHECK(f.rowOf(f.parts[0], 0).empty());
  CHECK(f.rowOf(f.parts[1], 0) == V({F - 53, 0, C, E, G, Asu, 53}));
  f.wait();
  CHECK(f.shows("C harmonic seventh / F"));
}

// The Soprano is not played: a fourth track gets the Alto's closing note only.
TEST(chord_stack_notes_sound_on_the_track_they_are_written_to) {
  StackFixture f(4);
  f.sounded();
  f.downPlain('z');
  CHECK(f.sounded() == V({f.parts[0]}));
  f.downShift('q');
  f.advance(std::chrono::milliseconds(100));
  CHECK(f.sounded() == V({f.parts[2], f.parts[2], f.parts[2], f.parts[2], f.parts[3]}));
  f.upShift('q');
  f.upPlain('z');
}

TEST(chord_stack_plays_disarmed_on_its_tracks_and_writes_nothing) {
  StackFixture f(2, false, Scale::OTONAL, false);
  f.sounded();
  f.downPlain('z');
  f.downShift('q');
  f.advance(std::chrono::milliseconds(100));
  CHECK(f.sounded() == V({f.parts[0], f.parts[1], f.parts[1], f.parts[1], f.parts[1], f.parts[1]}));
  f.upShift('q');
  f.upPlain('z');
  CHECK(f.stackRow(0).empty());
}

TEST(chord_stack_skips_a_drum_track) {
  StackFixture f(2, true);
  CHECK(f.registers(0) == "B");
  CHECK(f.registers(1) == "T A S");
  f.tapShifted('q');
  CHECK(f.rowOf(f.drum, 0).empty());
  CHECK(f.rowOf(f.parts[1], 0) == V({-1, -1, C, E, G, Asu, 53}));
}

// The group's cursor is every column of the stack; in one of its tracks it is one note column, and a key writes one note.
TEST(chord_stack_cursor_covers_the_stack_and_one_column_in_a_track) {
  StackFixture f(2);
  f.tapShifted('z');
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Delete);
  CHECK(f.stackRow(0).empty());

  f.press(cellui::Key::Right, kModCtrl); // into the first track
  CHECK(f.controller->getSong().getCurrentTrackId() == f.parts[0]);
  const int row = 1;
  f.press(cellui::Key::Down);
  f.tap('q');
  CHECK(f.rowOf(f.parts[0], row) == V({C}));
  CHECK(f.rowOf(f.parts[1], row).empty());

  f.press(cellui::Key::Left, kModCtrl); // back on the group, and past it
  CHECK(f.controller->getSong().getCurrentTrackId() == f.stack_id);
  f.press(cellui::Key::Left, kModCtrl); // the percussion track before the group
  f.press(cellui::Key::Left, kModCtrl);
  CHECK(f.controller->getSong().getCurrentTrackId() == f.track_id);
}

TEST(chord_stack_hammer_on_writes_in_the_same_tracks) {
  StackFixture f(2);
  f.wait();
  f.downShift('q');
  f.wait();
  f.downShift('r'); // chord F over a held chord C
  CHECK(!f.rowOf(f.parts[1], 1).empty());
  CHECK(f.rowOf(f.parts[0], 1).empty());
  f.upShift('r');
  f.upShift('q');
}

TEST(chord_stack_needs_a_scale_with_chords) {
  StackFixture f(2, false, Scale::MAJOR);
  f.sounded();
  f.tap('z');
  CHECK(f.shows("otonal, utonal or diamond"));
  CHECK(f.sounded().empty());
  CHECK(f.stackRow(0).empty());
}

// A new song has a percussion track and a stack of a bass and a piano.
TEST(chord_stack_in_the_default_song) {
  InstrumentProvider provider;
  Song song;
  fillDefaultSong(song, provider);
  std::optional<ChordStack> stack;
  bool drums = false;
  for (auto & child : song.getMasterTrack().getChildren()) {
    if (child->getType() == TrackType::PERCUSSION_CONTROL) drums = true;
    if (auto found = ChordStack::of(song, child->getInternalId())) stack = found;
  }
  CHECK(drums);
  CHECK(stack && stack->children().size() == 2);
  if (stack) CHECK(stack->registersOf(stack->children()[0]) == "B" && stack->registersOf(stack->children()[1]) == "T A S");
  CHECK(chords::hasChords(song.getScale()));
}

// The cursor's box on a group is over the columns of all its tracks, as high as the edit step; in a track it is one column.
TEST(chord_stack_cursor_extent) {
  cellui::DisplayInfo display;
  display.cell_borders = true;
  StackFixtureOn<TerminalHost> f(2, false, Scale::OTONAL, true, display);
  f.execute("edit-step-increase");
  auto box = [&]() {
    std::set<int> rows, cols;
    for (auto & border : f.terminal.info().borders) {
      rows.insert(border.row);
      cols.insert(border.col);
    }
    if (rows.empty()) return V{0, 0, 0};
    return V{static_cast<int>(rows.size()), *cols.begin(), *cols.rbegin()};
  };
  const auto group = box();
  f.press(cellui::Key::Right, kModCtrl); // into the first track
  const auto first = box();
  f.press(cellui::Key::Right, kModCtrl);
  const auto second = box();
  CHECK(group[0] == 2);
  CHECK(first[0] == 2);
  CHECK(group[1] == first[1]);
  CHECK(group[2] > second[1]);
  CHECK(first[2] - first[1] < 20);
}

// In Live View each track marks its own row; with the group selected the line runs on over the divider between its tracks,
// while they are on the same row.
TEST(chord_stack_row_line_in_live_view_covers_the_divider_between_its_tracks) {
  for (bool smooth : {false, true}) {
    cellui::DisplayInfo display;
    display.smooth_scroll = smooth;
    display.cell_borders = true; // the cursor's box is a border, so what fills a row is its line
    StackFixtureOn<TerminalHost> f(2, false, Scale::OTONAL, false, display);
    auto & song = f.controller->getSong();
    {
      Song::Edit edit(song, "clips");
      for (auto id : f.parts) {
        Clip clip(id);
        clip.setLength(16);
        song.addClip(std::move(clip));
      }
    }
    f.execute("live-view");
    for (int i = 0; i < 6 && f.focused() != "pattern-editor"; i++) f.otherWindow();
    CHECK(f.focused() == "pattern-editor");
    auto go = [&](int id, int key) {
      for (int i = 0; i < 8 && song.getCurrentTrackId() != id; i++) f.press(key, kModCtrl);
      CHECK(song.getCurrentTrackId() == id);
    };
    go(f.parts[0], cellui::Key::Right); // the group is still the one selected
    // A track shows its rows once the cursor has moved on it.
    for (auto id : f.parts) {
      go(f.parts[0], cellui::Key::Left);
      go(id, cellui::Key::Right);
      f.press(cellui::Key::Down);
    }
    go(f.stack_id, cellui::Key::Left);
    for (int i = 0; i < 20; i++) f.elapse(std::chrono::milliseconds(20));
    // How many dividers the lines cover: where one track's band meets the next's, or the tinted ones where the cells are.
    auto covered = [&]() {
      int dividers = 0;
      if (smooth) {
        std::set<double> starts, ends;
        for (const auto & layer : f.terminal.info().backdrops) {
          if (!layer.scroll || layer.scroll->cols <= 60 || !layer.scroll->band) continue;
          starts.insert(layer.scroll->band->col);
          ends.insert(layer.scroll->band->col + layer.scroll->band->cols);
        }
        CHECK(starts.size() >= 2);
        for (double end : ends) dividers += static_cast<int>(starts.count(end));
        return dividers;
      }
      const auto tint = StyleProvider().window_bg_color.blend(StyleProvider::kRowTintAlpha, StyleProvider().cursor_row_tint_color);
      const auto & frame = f.terminal.frame();
      for (int r = 0; r < frame.rows(); r++) {
        for (int c = 0; c < frame.cols(); c++) {
          if (frame.at(r, c).text == "│" && frame.at(r, c).bg && *frame.at(r, c).bg == tint) dividers++;
        }
      }
      return dividers;
    };
    CHECK(covered() == 1);
    go(f.parts[0], cellui::Key::Right);
    for (int i = 0; i < 20; i++) f.elapse(std::chrono::milliseconds(20));
    CHECK(covered() == 0);
  }
}

TEST(chord_stack_armed_midi_note_goes_to_the_first_instrument_and_sounds) {
  for (const char * layout : {"II", "DII", "INI"}) {
    auto f = StackFixture::withLayout(layout);
    f.sounded();
    f.midi(MidiEvent::NOTE_ON);
    CHECK(f.sounded() == std::vector<int>({f.parts[0]}));
    CHECK(!f.rowOf(f.parts[0], 0).empty());
    if (f.drum >= 0) CHECK(f.rowOf(f.drum, 0).empty());
  }
}

TEST(chord_stack_disarmed_midi_pressure_reaches_the_children) {
  auto f = StackFixture::withLayout("DII", false);
  f.midi(MidiEvent::NOTE_ON);
  f.advance(std::chrono::milliseconds(200));
  f.events(PlaybackControlEvent::PLAY_NOTE);
  f.midi(MidiEvent::CHANNEL_PRESSURE, 0, 90);
  std::vector<int> pressed;
  for (auto & e : f.events(PlaybackControlEvent::CHANNEL_PRESSURE)) pressed.push_back(e[0]);
  CHECK(pressed == f.parts);
  f.midi(MidiEvent::NOTE_PRESSURE, 60, 90);
  auto notes = f.events(PlaybackControlEvent::NOTE_PRESSURE);
  CHECK(!notes.empty());
  for (auto & e : notes) CHECK(e[0] == f.parts[0] || e[0] == f.parts[1]);
}

TEST(chord_stack_recorded_pressure_is_never_written_to_the_group) {
  auto f = StackFixture::withLayout("II", false);
  MidiNoteInput input;
  MidiNoteInput::Options options;
  options.pressure_follows_transport = true;
  auto resolve = [&](int id) { return resolveEditTarget(f.controller->getSong(), id, 0); };
  input.handle(MidiEvent(MidiEvent::NOTE_ON, 60, 100), *f.controller, f.stack_id, options, resolve);
  f.advance(std::chrono::milliseconds(200));
  input.handle(MidiEvent(MidiEvent::NOTE_PRESSURE, 60, 90), *f.controller, f.stack_id, options, resolve);
  CHECK(f.rowOf(f.stack_id, 0).empty());
}

// Every note written by an unshifted chord key sounds on the track it is written to.
TEST(chord_stack_closing_note_sounds_where_it_is_written) {
  for (int count = 2; count <= 4; count++) {
    StackFixture f(count);
    f.events(PlaybackControlEvent::PLAY_NOTE);
    f.wait();
    f.downPlain('q');
    for (int i = 0; i < 10; i++) f.wait();
    std::multiset<std::pair<int, int>> played, written;
    for (auto & e : f.events(PlaybackControlEvent::PLAY_NOTE)) played.insert({e[0], e[2] - kC});
    for (auto id : f.parts) {
      for (int v : f.rowOf(id, 0)) {
        if (v != -1) written.insert({id, v});
      }
    }
    CHECK(!written.empty());
    CHECK(played == written);
    f.upPlain('q');
  }
}

TEST(chord_stack_hammer_on_leaves_an_unmonitored_child_silent) {
  StackFixture f(2);
  f.controller->cycleTrackMonitor(f.parts[1]);
  CHECK(f.monitorOf(f.parts[1]) == LeafTrack::Monitor::OFF);
  f.wait();
  f.downShift('q');
  f.wait();
  f.events(PlaybackControlEvent::GLIDE_NOTE);
  f.downShift('r');
  f.advance(std::chrono::milliseconds(200));
  for (auto & e : f.events(PlaybackControlEvent::GLIDE_NOTE)) CHECK(e[0] != f.parts[1]);
}

TEST(chord_stack_kill_region_takes_only_the_stack_columns) {
  auto f = StackFixture::withLayout("IDNI");
  const int first = f.parts[0], second = f.parts[1];
  f.controller->ensureNoteColumns(second, 8);
  f.put(first, 0, 0, kC);
  f.put(second, 0, 0, kC + 1);
  f.put(second, 0, 7, kC + 2); // past the stack's columns
  f.put(f.drum, 0, 0, 38);
  f.put(f.nested, 0, 0, kC + 3);
  f.execute("kill-region");
  CHECK(f.rowOf(first, 0).empty());
  CHECK(f.rowOf(second, 0) == V({-1, -1, -1, -1, -1, -1, -1, 2}));
  CHECK(!f.rowOf(f.drum, 0).empty());
  CHECK(!f.rowOf(f.nested, 0).empty());
  CHECK(f.controller->getSong().getCurrentTrackId() == f.stack_id);
  f.execute("yank");
  CHECK(f.rowOf(first, 0) == V({0}));
  CHECK(f.rowOf(second, 0) == V({1, -1, -1, -1, -1, -1, -1, 2}));
}

TEST(chord_stack_marked_region_is_the_stack_over_its_rows) {
  auto f = StackFixture::withLayout("DII");
  f.put(f.parts[0], 0, 0, kC);
  f.put(f.parts[1], 1, 2, kC + 1);
  f.put(f.drum, 1, 0, 38);
  f.execute("set-mark");
  f.press(cellui::Key::Down);
  f.execute("kill-ring-save");
  f.press(cellui::Key::Down);
  f.execute("yank");
  CHECK(f.rowOf(f.parts[0], 2) == V({0}));
  CHECK(f.rowOf(f.parts[1], 3) == V({-1, -1, 1}));
  CHECK(f.rowOf(f.drum, 3).empty());
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Up);
  f.execute("set-mark");
  f.press(cellui::Key::Down);
  f.execute("exchange-point-and-mark");
  CHECK(f.controller->getSong().getCurrentTrackId() == f.stack_id);
  f.execute("kill-region");
  CHECK(f.rowOf(f.parts[0], 0).empty());
  CHECK(f.rowOf(f.parts[1], 1).empty());
  CHECK(!f.rowOf(f.drum, 1).empty());
}

TEST(chord_stack_track_commands_act_on_every_child) {
  auto f = StackFixture::withLayout("DINI");
  auto all = [&](auto && state) { return state(f.parts[0]) && state(f.parts[1]); };
  auto none = [&](auto && state) { return !state(f.drum) && !state(f.nested); };
  auto muted = [&](int id) { return f.leaf(id).isMuted(); };
  auto solo = [&](int id) { return f.leaf(id).isSolo(); };
  auto collapsed = [&](int id) { return f.leaf(id).isCollapsed(); };
  f.execute("toggle-mute");
  CHECK(all(muted) && none(muted));
  f.execute("toggle-mute");
  CHECK(!muted(f.parts[0]) && !muted(f.parts[1]));
  f.execute("toggle-solo");
  CHECK(all(solo) && none(solo));
  f.execute("toggle-solo");
  f.execute("toggle-track-collapse");
  CHECK(all(collapsed) && none(collapsed));
  f.execute("toggle-track-collapse");
  CHECK(!collapsed(f.parts[0]));
  f.execute("rename-track");
  CHECK(f.shows("group"));
  f.type("x");
  f.press(cellui::Key::Enter);
  CHECK(f.leaf(f.parts[0]).getName().empty());
}

TEST(chord_stack_row_commands_keep_the_children_aligned) {
  auto f = StackFixture::withLayout("DII");
  f.put(f.parts[0], 0, 0, kC);
  f.put(f.parts[1], 0, 0, kC + 1);
  f.put(f.drum, 0, 0, 38);
  f.execute("insert-row");
  CHECK(f.rowOf(f.parts[0], 1) == V({0}));
  CHECK(f.rowOf(f.parts[1], 1) == V({1}));
  CHECK(!f.rowOf(f.drum, 0).empty());
  f.execute("undo"); // one step
  CHECK(f.rowOf(f.parts[0], 0) == V({0}));
  CHECK(f.rowOf(f.parts[1], 0) == V({1}));
  f.execute("insert-row");
  f.execute("remove-row");
  CHECK(f.rowOf(f.parts[0], 0) == V({0}));
  CHECK(f.rowOf(f.parts[1], 0) == V({1}));
  f.execute("kill-row");
  CHECK(f.rowOf(f.parts[0], 0).empty());
  CHECK(f.rowOf(f.parts[1], 0).empty());
  CHECK(!f.rowOf(f.drum, 0).empty());
  f.execute("yank");
  CHECK(f.rowOf(f.parts[0], 0) == V({0}));
  CHECK(f.rowOf(f.parts[1], 0) == V({1}));
}

TEST(chord_stack_undo_and_redo_keep_the_group_selected) {
  for (char key : {'z', 'q'}) { // a cell in the first child's first column, and cells further on
    auto f = StackFixture::withLayout("DII");
    f.tap(key);
    f.press(cellui::Key::Up);
    for (const char * command : {"undo", "undo-redo"}) {
      f.execute(command);
      CHECK(f.controller->getSong().getCurrentTrackId() == f.stack_id);
      f.put(f.parts[1], 5, 0, kC);
      f.execute("kill-region"); // still the whole stack
      CHECK(f.controller->getSong().getCurrentTrackId() == f.stack_id);
    }
  }
}

// A Launchpad wired to the UI as the running program wires it, with one pad to press.
struct Pads {
  LaunchpadManager manager;
  Controller & controller;
  Pads(ChordFixture & f) : controller(*f.controller) {
    f.ui->wireLaunchpad(manager);
    manager.handleRawButton(96, 0, controller);
  }
  void pad(LaunchpadPadEvent::Kind kind, int velocity = 100, int x = 4, int y = 2) {
    manager.handlePadEvent(LaunchpadPadEvent(0, x, y, kind, velocity, LaunchpadProtocol::Model::X), controller, 0, 1);
  }
  void channel(int velocity) { manager.handleChannelPressureEvent(LaunchpadChannelPressureEvent(0, velocity, LaunchpadProtocol::Model::X), controller); }
};

// The velocities of a row's aftertouch cells.
static std::vector<int> aftertouch(ChordFixture & f, int id, int r) {
  auto target = resolveEditTarget(f.controller->getSong(), id, r);
  std::vector<int> columns;
  int c = 0;
  for (auto & note : target.pattern->getNotes(target.effective_row)) {
    if (note.isDefined() && note.isAftertouch()) columns.push_back(c);
    c++;
  }
  return columns;
}

TEST(pad_pressure_is_stored_in_the_tracks_of_the_stack) {
  for (bool channel : {false, true}) {
    StackFixture f(2);
    Pads pads(f);
    f.press(' '); // the transport runs
    transportAt(f, 0);
    pads.pad(LaunchpadPadEvent::PRESS);
    CHECK(!f.rowOf(f.parts[1], 0).empty());
    transportAt(f, 2);
    f.events(PlaybackControlEvent::NOTE_PRESSURE);
    if (channel)
      pads.channel(90);
    else
      pads.pad(LaunchpadPadEvent::AFTERTOUCH, 90);
    auto heard = f.events(PlaybackControlEvent::NOTE_PRESSURE);
    CHECK(!heard.empty());
    for (auto & e : heard) CHECK(e[0] == f.parts[0] || e[0] == f.parts[1]);
    CHECK(!aftertouch(f, f.parts[1], 2).empty());
    CHECK(aftertouch(f, f.stack_id, 2).empty());
    pads.pad(LaunchpadPadEvent::RELEASE);
  }
}

TEST(pad_pressure_is_stored_on_an_ordinary_track) {
  ChordFixture f;
  Pads pads(f);
  f.press(' ');
  transportAt(f, 0);
  pads.pad(LaunchpadPadEvent::PRESS);
  transportAt(f, 2);
  pads.pad(LaunchpadPadEvent::AFTERTOUCH, 90);
  CHECK(aftertouch(f, f.track_id, 2) == V({0}));
  pads.pad(LaunchpadPadEvent::RELEASE);
}

TEST(pad_pressure_is_heard_on_a_stack_that_is_only_played) {
  auto f = StackFixture::withLayout("II", false);
  Pads pads(f);
  pads.pad(LaunchpadPadEvent::PRESS);
  f.advance(std::chrono::milliseconds(200));
  f.events(PlaybackControlEvent::NOTE_PRESSURE);
  pads.pad(LaunchpadPadEvent::AFTERTOUCH, 90);
  auto heard = f.events(PlaybackControlEvent::NOTE_PRESSURE);
  CHECK(!heard.empty());
  for (auto & e : heard) CHECK(e[0] == f.parts[0] || e[0] == f.parts[1]);
  CHECK(f.stackRow(0).empty());
  pads.pad(LaunchpadPadEvent::RELEASE);
}

// A register has its columns once it has notes: a group that is only selected, or whose Alto is never played, takes no room for it.
TEST(a_register_gets_its_columns_with_its_first_notes) {
  StackFixture f(4);
  auto columns = [&] {
    V out;
    for (int id : f.parts) out.push_back(f.leaf(id).getMinNoteColumns());
    return out;
  };
  CHECK(columns() == (V{1, 1, 1, 1})); // the group is selected
  f.tap('z');
  CHECK(columns() == (V{1, 1, 1, 1})); // a Bass
  f.tap('q');
  CHECK(columns() == (V{1, 2, 1, 1})); // a Tenor, whose closing note is the Alto's first
  f.wait();
  f.tapShifted('q');
  CHECK(columns() == (V{1, 2, 4, 1})); // an Alto
  // Leaving the group and coming back changes nothing.
  f.press(cellui::Key::Right, kModCtrl);
  f.press(cellui::Key::Left, kModCtrl);
  CHECK(columns() == (V{1, 2, 4, 1}));
  // Without its notes the Alto needs none.
  StackFixture g(4);
  g.tapShifted('q');
  CHECK(columns() == (V{1, 2, 4, 1}) && g.leaf(g.parts[2]).getMinNoteColumns() == 4);
  g.execute("undo");
  CHECK(g.leaf(g.parts[2]).getMinNoteColumns() == 1);
}

// A root whose chord ends at the Tenor still closes it: the note gets its column wherever the Alto is, with other registers on the
// track or alone.
TEST(a_closing_note_gets_its_column_for_a_root_without_an_alto) {
  for (int count : {1, 2, 3, 4}) {
    for (bool pad : {false, true}) {
      StackFixture f(count, false, Scale::DIAMOND);
      const auto closing = noteColumnOf(f.controller->getSong(), f.stack_id, chords::kAltoFirst);
      if (pad) {
        Pads pads(f);
        pads.pad(LaunchpadPadEvent::PRESS, 100, 1, 5); // D♯ 7/6
        pads.pad(LaunchpadPadEvent::RELEASE, 0, 1, 5);
      } else {
        f.tap(static_cast<char>(keyFor("D♯", Scale::DIAMOND)));
      }
      const auto notes = f.leafNotesOf(closing.first, 0);
      CHECK(static_cast<int>(notes.size()) == closing.second + 1);
      CHECK(!notes.empty() && notes.back().isNoteOn() && notes.back().getValue() == kC + 12);
      CHECK(f.leaf(closing.first).getMinNoteColumns() == closing.second + 1);
      f.execute("undo");
      CHECK(f.leaf(closing.first).getMinNoteColumns() == 1);
    }
  }
}

// The Bass and the Alto are humanized as the Tenor is: their velocities vary from entry to entry, and so do an Alto's delays, which
// rise from its lowest note.
TEST(every_register_is_humanized) {
  std::set<int> bass, alto, delays;
  for (int i = 0; i < 12; i++) {
    StackFixture f(4);
    f.tap('z');
    f.tapShifted('q');
    const auto low = f.leafNotesOf(f.parts[0], 0);
    const auto high = f.leafNotesOf(f.parts[2], f.leafNotesOf(f.parts[2], 0).empty() ? 1 : 0);
    CHECK(low.size() == 1 && low[0].getDelay() == 0);
    CHECK(high.size() == 4);
    if (low.empty() || high.size() < 4) return;
    bass.insert(low[0].getVelocity());
    CHECK(high[0].getDelay() == 0);
    for (std::size_t n = 1; n < 4; n++) {
      CHECK(high[n].getDelay() > high[n - 1].getDelay());
      alto.insert(high[n].getVelocity());
      delays.insert(high[n].getDelay() - high[n - 1].getDelay());
    }
  }
  CHECK(bass.size() > 1);
  CHECK(alto.size() > 1);
  CHECK(delays.size() > 1);
}

// Two degrees on one key of a coarser tuning are written, sounded and built on at the ratio of the key pressed.
TEST(roots_that_share_a_key_are_entered_at_their_own_ratios) {
  struct Pair {
    Tuning tuning;
    Scale scale;
    std::array<const char *, 2> names;
    std::array<Ratio, 2> ratios;
  };
  const std::vector<Pair> pairs = {
      {Tuning::EDO12, Scale::OTONAL, {"E", "D𝄪"}, {Ratio{5, 4}, Ratio{49, 40}}},
      {Tuning::EDO12, Scale::UTONAL, {"A♭", "A♭↑"}, {Ratio{8, 5}, Ratio{80, 49}}},
  };
  for (auto & [tuning, scale, names, ratios] : pairs) {
    const int edo = edoStepsFor(tuning);
    CHECK(ratios[0].steps(edo) == ratios[1].steps(edo));
    CHECK(fxOf(ratios[0], edo) != fxOf(ratios[1], edo));
    for (std::size_t i = 0; i < 2; i++) {
      const char key = static_cast<char>(keyFor(names[i], scale));
      for (bool group : {false, true}) {
        StackFixture f(4, false, scale);
        f.controller->getSong().setTuning(tuning);
        f.ui->step();
        if (!group) f.press(cellui::Key::Right, kModCtrl); // the group's first track
        f.tap(key);
        const auto notes = f.leafNotesOf(group ? f.parts[1] : f.parts[0], 0);
        CHECK(!notes.empty() && std::string(notes[0].getFx()) == fxOf(ratios[i], edo));
        if (!group) continue;
        const auto closing = f.leafNotesOf(f.parts[2], 0);
        CHECK(!closing.empty() && std::string(closing[0].getFx()) == fxOf(ratios[i], edo));
        const auto at = std::find_if(gamut::kExtendedDiamond.begin(), gamut::kExtendedDiamond.end(), [&](const GamutNote & note) { return note.ratio == ratios[i]; });
        const auto chord = chords::anchoredChords(scale, static_cast<std::size_t>(at - gamut::kExtendedDiamond.begin())).front();
        CHECK(notes.size() == 2 && std::string(notes[1].getFx()) == fxOf(gamut::kExtendedDiamond[chord.notes[1]].ratio, edo));
      }
    }
  }
}

TEST(chord_stack_refuses_commands_that_need_one_track) {
  auto f = StackFixture::withLayout("DII");
  f.put(f.drum, 0, 0, 38);
  f.put(f.parts[0], 0, 0, kC);
  auto columns = [&](int id) { return f.leaf(id).getMinNoteColumns(); };
  const int drum_columns = columns(f.drum), first_columns = columns(f.parts[0]);
  const auto clips = f.controller->getSong().getClips(f.drum).size();
  for (const char * command : {"insert-column-cell", "remove-column-cell", "add-note-column", "remove-note-column", "copy-to-clip"}) {
    f.execute(command);
    CHECK(f.shows("move into one of its tracks"));
  }
  CHECK(f.rowOf(f.drum, 0) == V({38 - kC}));
  CHECK(f.rowOf(f.parts[0], 0) == V({0}));
  CHECK(columns(f.drum) == drum_columns && columns(f.parts[0]) == first_columns);
  CHECK(f.controller->getSong().getClips(f.drum).size() == clips);
}

// On a Launchpad's Live grid a group has a column too: its pads launch the clips of all its tracks.
TEST(pad_on_a_group_column_launches_the_clips_of_its_tracks) {
  StackFixture f(2);
  auto & song = f.controller->getSong();
  for (auto id : f.parts) {
    Clip clip(id);
    clip.setLength(16);
    clip.getLeafPattern().setNote(0, 0, Note(kC, 100, 0));
    song.addClip(std::move(clip));
  }
  Pads pads(f);
  const auto columns = song.getClipColumnIds();
  LaunchpadManager::LiveWindow live;
  live.track_ids = columns;
  pads.manager.refresh(song, song.getPlayableTrackIds(), f.controller->getPlaybackInfo(), 0, *f.controller, live);
  const auto column = static_cast<int>(std::find(columns.begin(), columns.end(), f.stack_id) - columns.begin());
  pads.manager.handleLivePadEvent(LaunchpadPadEvent(0, column, 7, LaunchpadPadEvent::PRESS, 100, LaunchpadProtocol::Model::X), *f.controller);
  for (auto id : f.parts) CHECK(f.controller->getClipPlayer().clipHighlight(id, 0) != ClipHighlight::NONE);
}

// Pads played during a group take sound its stack, and each track's clip keeps the notes it sounded.
TEST(pads_in_a_group_take_record_into_the_clips_of_its_tracks) {
  StackFixture f(2);
  f.controller->armTrack(f.stack_id);
  for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
  Pads pads(f);
  pads.pad(LaunchpadPadEvent::PRESS);
  for (int i = 0; i < 20; i++) {
    f.advance(std::chrono::milliseconds(20));
  }
  pads.pad(LaunchpadPadEvent::RELEASE);
  auto notes_in = [&](int id) {
    int count = 0;
    for (auto clip : f.controller->getSong().getClips(id)) {
      for (const auto & [row, notes] : clip.getLeafPattern().getNotesByRow()) {
        for (const auto & note : notes) {
          if (note.isDefined() && !note.isOff()) count++;
        }
      }
    }
    return count;
  };
  CHECK(notes_in(f.parts[0]) + notes_in(f.parts[1]) > 0);
  CHECK(!f.controller->getSong().getClips(f.parts[0]).empty());
  CHECK(!f.controller->getSong().getClips(f.parts[1]).empty());
}

// Every pad on a note of the gamut plays and writes the Tenor of that note in the scale it is a root of, whatever the song's
// scale, and changes no scale.
TEST(a_pad_plays_the_chord_of_any_root_of_the_gamut) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL}) {
    StackFixture f(1, false, kind, true);
    f.controller->ensureNoteColumns(f.parts[0], 8);
    auto & song = f.controller->getSong();
    Pads pads(f);
    const chords::ScaleChords scale(kind, song.getTuning(), song.getKey());
    const chords::ScaleChords other(kind == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL, song.getTuning(), song.getKey());
    std::set<std::size_t> roots;
    for (int y = 0; y < 8; y++) {
      for (int x = 0; x < 8; x++) {
        const int step = ((LaunchpadLayout::noteForPad(LaunchpadLayout::kGamutLattice, x, y, 0) % 53) + 53) % 53;
        const auto found = scale.noteAt(5 * 53 + step);
        if (!found) continue;
        const std::size_t ratio = *found;
        if (!roots.insert(ratio).second) continue;
        const int row = static_cast<int>(roots.size()) - 1; // each entry steps the cursor on
        f.events(PlaybackControlEvent::PLAY_NOTE);
        pads.pad(LaunchpadPadEvent::PRESS, 100, x, y);
        for (int i = 0; i < 20; i++) f.advance(std::chrono::milliseconds(20));
        const auto started = f.events(PlaybackControlEvent::PLAY_NOTE);
        const auto cells = f.leafNotesOf(f.parts[0], row);
        pads.pad(LaunchpadPadEvent::RELEASE, 0, x, y);
        for (int i = 0; i < 20; i++) f.advance(std::chrono::milliseconds(20));
        std::multiset<std::pair<int, std::string>> written, expected;
        for (auto & note : cells) {
          if (note.isNoteOn()) written.emplace(((note.getValue() - kC) % 53 + 53) % 53, std::string(note.getFx()));
        }
        // What the key of that note gives in a song of the scale it belongs to.
        const auto & home = scale.contains(ratio) ? scale : other;
        const int value = 5 * 53 + step;
        const auto levels = chords::chordLevels(home, std::nullopt, value, chords::kTenorWidth, {{value, ratio}});
        std::size_t voices = 0;
        for (auto & column : levels.upper) {
          if (!column) continue;
          voices++;
          expected.emplace(((column->value - kC) % 53 + 53) % 53, fxOf(gamut::kExtendedDiamond[column->ratio].ratio));
        }
        CHECK(written == expected);
        CHECK(started.size() == voices);
        CHECK(f.events(PlaybackControlEvent::PLAY_NOTE).empty());
      }
    }
    // The pads reach every step of the gamut but one; of the ratios that share one, the song's own.
    CHECK(roots.size() == 52);
    for (auto ratio : scaleGamutIndices(kind)) CHECK(roots.contains(ratio));
    CHECK(song.getScale() == kind);
  }
}

namespace {
// The part of a stack that has a register, by its letter.
int partWith(StackFixture & f, char letter) {
  const auto stack = ChordStack::of(f.controller->getSong(), f.stack_id);
  CHECK(stack.has_value());
  for (int id : f.parts) {
    if (stack && stack->registersOf(id).find(letter) != std::string::npos) return id;
  }
  CHECK(false);
  return -1;
}
using Cells = std::set<std::array<int, 3>>; // track, note column, note value
} // namespace

// Written, only played or taken, a chord pad's Tenor is played by the Tenor's track, and the closing note by the next one up.
TEST(a_chord_pad_plays_its_tenor_on_the_tenors_track_whatever_is_armed) {
  enum class How { WRITTEN,
                   PLAYED,
                   TAKEN };
  for (auto how : {How::WRITTEN, How::PLAYED, How::TAKEN}) {
    StackFixture f(3, false, Scale::OTONAL, how == How::WRITTEN);
    Pads pads(f);
    if (how == How::TAKEN) {
      f.controller->armTrack(f.stack_id);
      for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
    }
    f.events(PlaybackControlEvent::PLAY_NOTE);
    pads.pad(LaunchpadPadEvent::PRESS);
    for (int i = 0; i < 20; i++) f.advance(std::chrono::milliseconds(20));
    const auto struck = f.events(PlaybackControlEvent::PLAY_NOTE);
    pads.pad(LaunchpadPadEvent::RELEASE);
    for (int i = 0; i < 20; i++) f.advance(std::chrono::milliseconds(20));
    const auto stopped = f.events(PlaybackControlEvent::STOP_NOTE);
    Cells cells;
    // A note that is written may sound as a second voice of its column.
    for (auto & e : struck) cells.insert({e[0], e[1] % ChordStack::kVoiceStride, e[2]});
    CHECK(struck.size() == 3 && cells.size() == 3);
    const int tenor = partWith(f, 'T'), alto = partWith(f, 'A');
    CHECK(tenor != alto);
    const int root = struck.empty() ? 0 : std::min_element(struck.begin(), struck.end(), [](const auto & a, const auto & b) { return a[2] < b[2]; })->at(2);
    CHECK(cells == Cells({{tenor, 0, root}, {tenor, 1, root + G}, {alto, 0, root + 53}}));
    for (auto & cell : cells) CHECK(std::any_of(stopped.begin(), stopped.end(), [&](const auto & e) { return e[0] == cell[0] && e[1] % ChordStack::kVoiceStride == cell[1]; }));
    if (how != How::WRITTEN) continue;
    // The pad writes what the computer keyboard's chord key does.
    StackFixture g(3);
    g.events(PlaybackControlEvent::PLAY_NOTE);
    g.downPlain('q');
    for (int i = 0; i < 20; i++) g.advance(std::chrono::milliseconds(20));
    g.upPlain('q');
    for (std::size_t part = 0; part < f.parts.size(); part++) CHECK(f.rowOf(f.parts[part], 0) == g.rowOf(g.parts[part], 0));
    CHECK(f.rowOf(tenor, 0).size() == 2);
  }
}

// A note without a fifth sounds alone in the Tenor: no other register stands in for the one the pad plays.
TEST(a_chord_pad_keeps_its_register_where_the_degree_has_no_chord_there) {
  StackFixture f(3, false, Scale::DIAMOND, false);
  Pads pads(f);
  f.events(PlaybackControlEvent::PLAY_NOTE);
  pads.pad(LaunchpadPadEvent::PRESS, 100, 2, 6); // F♯↑ 7/5, 26 steps above the tonic
  for (int i = 0; i < 20; i++) f.advance(std::chrono::milliseconds(20));
  Cells cells;
  for (auto & e : f.events(PlaybackControlEvent::PLAY_NOTE)) cells.insert({e[0], e[1], (e[2] - kC + 530) % 53});
  CHECK(cells == Cells({{partWith(f, 'T'), 0, Fsu}, {partWith(f, 'A'), 0, Fsu}})); // and its closing note
  pads.pad(LaunchpadPadEvent::RELEASE, 0, 2, 6);
}

namespace {
// A song whose stack has a track for each register, and what a pad's Tenor does to the notes on its row.
enum class Writing { STOPPED,
                     TRANSPORT,
                     TAKE };
// What enters the Tenor: a pad, a chord key, a bass key with Shift.
enum class From { PAD,
                  KEY,
                  BASS_KEY };
struct RegisterFixture : StackFixture {
  using Cell = std::pair<int, std::string>; // the note from middle C, and its correction as written
  static inline const Cell kNone{-1, ""};
  static inline const Cell kOff{-999, ""};

  Writing writing;
  From from = From::PAD;
  Pads pads;
  explicit RegisterFixture(Writing writing_, Scale scale = Scale::OTONAL) : StackFixture(4, false, scale, writing_ != Writing::TAKE), writing(writing_), pads(*this) {}

  PatternView patternOf(int id) {
    auto & song = controller->getSong();
    return writing == Writing::TAKE ? song.getClips(id)[0].getLeafPattern() : resolveEditTarget(song, id, 0).pattern;
  }
  std::pair<int, int> cell(int column) { return noteColumnOf(controller->getSong(), stack_id, column); }
  void write(int column, const Note & note, int row = 0) {
    Song::Edit edit(controller->getSong(), "test note", Song::Edit::Kind::CONTENT);
    patternOf(cell(column).first).setNote(row, cell(column).second, note);
  }
  // Fills row 0: a Bass, a Tenor, this Alto and a Soprano, then lets the writing begin there.
  void fill(const V & alto) {
    auto & song = controller->getSong();
    if (writing == Writing::TAKE) {
      Song::Edit edit(song, "test clips");
      for (int id : parts) {
        auto clip = song.ensureClipAt(id, 0);
        clip.setId(song.generateUniqueClipId());
        clip.setLength(16);
      }
    }
    write(0, Note(kC - 106, 100, 0));
    write(1, Note(kC - 40, 100, 0));
    write(2, Note(kC - 11, 100, 0));
    for (std::size_t i = 0; i < alto.size(); i++) write(chords::kAltoFirst + static_cast<int>(i), Note(kC + alto[i], 100, 0));
    write(chords::kSopranoFirst, Note(kC + 77, 100, 0));
    if (writing == Writing::TRANSPORT) {
      press(' ');
      transportAt(*this, 0);
    }
    if (writing == Writing::TAKE) {
      controller->armTrack(stack_id);
      for (auto id : parts) {
        controller->armClipTrackRecording(id, 0, parts);
        controller->primeClipRecordingOrigin(id, 0); // over the clip
      }
    }
  }
  void hold(int x = 4, int y = 2) {
    if (from == From::PAD) pads.pad(LaunchpadPadEvent::PRESS, 100, x, y);
    if (from == From::KEY) downPlain('q');
    if (from == From::BASS_KEY) downShift('z');
    for (int i = 0; i < 5; i++) advance(std::chrono::milliseconds(10));
  }
  void letGo(int x = 4, int y = 2) {
    if (from == From::PAD) pads.pad(LaunchpadPadEvent::RELEASE, 0, x, y);
    if (from == From::KEY) upPlain('q');
    if (from == From::BASS_KEY) upShift('z');
  }
  // Moves the transport, or the live clock of a take, to a row and a part of it.
  void at(int row, double part = 0.0) {
    PlaybackInfo info = controller->getPlaybackInfo();
    info.setIsPlaying(true);
    info.setAbsolutePos(row);
    info.setLiveClock(row);
    info.setSampleInterval(1000);
    info.setSamplePos(static_cast<int>(1000 * part));
    controller->setPlaybackInfo(info);
    ui->step();
  }
  // An entry of its own: an Alto, with a note in each of the other registers' columns.
  std::vector<Cell> putChord(int row) {
    for (int column = 0; column < chords::kAltoWidth; column++) write(column, Note(kC + 100 + column, 100, 0), row);
    return cells(row);
  }
  std::vector<Cell> cells(int row = 0) {
    std::vector<Cell> out;
    for (int column = 0; column < chords::kAltoWidth; column++) {
      auto note = patternOf(cell(column).first).getNote(row, cell(column).second);
      out.push_back(!note.isDefined() ? kNone : note.isOff() ? kOff
                                                             : Cell{note.getValue() - kC, std::string(note.getFx())});
    }
    return out;
  }
};
} // namespace

// A pad's Tenor takes the place of the Tenor and, its closing note being the Alto's anchor, of the whole Alto, whatever Alto that
// was; the Bass and the Soprano stay. A key's does the same, and all alike in the editor, with the transport running and in a take
// over a clip.
TEST(a_tenor_replaces_the_tenor_and_the_alto_and_nothing_else) {
  using R = RegisterFixture;
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    for (auto kind : {Scale::OTONAL, Scale::UTONAL}) {
      // The pad's own Alto, one that does not fit, one of its anchor alone, and none.
      for (const V & alto : {V{0, 17, 31, 43}, V{9, 26, 40, 50}, V{0}, V{}}) {
        for (auto from : {From::PAD, From::KEY, From::BASS_KEY}) {
          R f(writing, kind);
          f.from = from;
          f.fill(alto);
          const auto before = f.cells();
          f.hold();
          const auto levels = chords::chordLevels(chords::ScaleChords(kind, Tuning::EDO53, f.controller->getSong().getKey()), std::nullopt, kC, chords::kTenorWidth, {{kC, 0}});
          std::vector<R::Cell> expected(static_cast<std::size_t>(chords::kAltoWidth), R::kNone);
          expected.front() = before.front();
          expected.back() = before.back();
          for (std::size_t i = 0; i < 3; i++) {
            if (const auto & column = levels.upper[i]) expected[i + 1] = {column->value - kC, fxOf(gamut::kExtendedDiamond[column->ratio].ratio)};
            CHECK(expected[i + 1] != R::kNone);
          }
          CHECK(f.cells() == expected);
          CHECK(expected[3].first == 0); // the closing note, for an upward and a downward Tenor
          f.letGo();
          CHECK(f.cells() == expected);
          if (writing == Writing::TAKE) continue; // a take is one step as a whole
          f.execute("undo");
          CHECK(f.cells() == before);
          f.execute("undo-redo");
          CHECK(f.cells() == expected);
        }
      }
    }
  }
}

// The Alto's own closing note, in the column after it, goes with the Alto: entered with it, or read from the notes.
TEST(a_tenor_clears_the_closing_note_of_the_alto_it_replaces) {
  using R = RegisterFixture;
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    for (auto from : {From::PAD, From::KEY, From::BASS_KEY}) {
      for (bool held : {false, true}) {
        if (held && from == From::KEY) continue; // a chord key over a held one hammers on, in the Alto
        R f(writing);
        f.from = from;
        f.fill({9, 26, 40, 50});
        if (held) {
          f.downShift('w'); // D♯'s Alto and its closing note, still held under the Tenor
          for (int i = 0; i < 5; i++) f.advance(std::chrono::milliseconds(10));
          CHECK(f.cells().back().first == 12 + 53);
        } else {
          f.write(chords::kSopranoFirst, Note(kC + 9 + 53, 100, 0));
        }
        f.hold();
        const auto after = f.cells();
        CHECK(after[3].first == 0);
        for (std::size_t i = 4; i < after.size(); i++) CHECK(after[i] == R::kNone);
        f.letGo();
      }
    }
  }
}

// A supporting note has no fifth and no closing note: its pad takes the place of the Tenor alone. An Alto on the row stays, but
// not the closing note of the Tenor that goes.
TEST(a_supporting_pad_plays_one_note_and_leaves_an_alto) {
  using R = RegisterFixture;
  const int up = 4 - 53; // C♯↑ 21/20 in the Tenor
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    for (const V & alto : {V{0, 17, 31, 43}, V{13, 26, 40}, V{13}, V{}}) { // 13 is the Tenor's anchor (kC - 40) an octave up
      R f(writing);
      f.fill(alto);
      const auto before = f.cells();
      f.events(PlaybackControlEvent::PLAY_NOTE);
      f.hold(3, 3);
      const auto played = f.events(PlaybackControlEvent::PLAY_NOTE);
      CHECK(played.size() == 1 && played[0][0] == f.parts[1] && played[0][2] == kC + up);
      auto expected = before;
      expected[1] = {up, fxOf(Ratio{21, 20})};
      expected[2] = R::kNone;
      if (alto.size() == 1) expected[3] = R::kNone;
      CHECK(f.cells() == expected);
      f.letGo(3, 3);
      CHECK(f.cells() == expected);
      if (writing == Writing::TAKE) continue;
      f.execute("undo");
      CHECK(f.cells() == before);
    }
  }
}

// A pad ends the chord held before it, whatever its own note is: on one row that chord goes, its Alto or closing note too.
TEST(a_supporting_pad_takes_the_place_of_a_held_chord) {
  using R = RegisterFixture;
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    for (bool alto : {false, true}) {
      R f(writing);
      f.fill({});
      const auto before = f.cells();
      if (alto) {
        f.downShift('q');
      } else {
        f.hold();
      }
      for (int i = 0; i < 5; i++) f.advance(std::chrono::milliseconds(10));
      CHECK(f.cells()[3].first == 0);
      f.events(PlaybackControlEvent::PLAY_NOTE);
      f.hold(3, 3);
      CHECK(f.events(PlaybackControlEvent::PLAY_NOTE).size() == 1);
      const auto after = f.cells();
      CHECK(after[0] == before[0] && after[1] == R::Cell(4 - 53, fxOf(Ratio{21, 20})) && after[2] == R::kNone);
      for (std::size_t i = 3; i < 7; i++) CHECK(after[i] == R::kNone);
      if (alto) CHECK(after[7] == R::kNone);
      f.letGo(3, 3);
    }
  }
}

// A pad of no note of the scale's gamut, which the diamond has, plays nothing on a group, so it takes the place of nothing, written or held.
TEST(a_pad_outside_the_gamut_leaves_the_stack_alone) {
  using R = RegisterFixture;
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    R f(writing, Scale::DIAMOND);
    f.fill({0, 17, 31, 43});
    const auto before = f.cells();
    f.events(PlaybackControlEvent::PLAY_NOTE);
    f.hold(2, 3); // one step below the tonic
    f.letGo(2, 3);
    CHECK(f.cells() == before);
    f.hold();
    const auto held = f.cells();
    f.events(PlaybackControlEvent::STOP_NOTE);
    f.hold(2, 3);
    CHECK(f.cells() == held);
    CHECK(f.events(PlaybackControlEvent::STOP_NOTE).empty());
    f.letGo(2, 3);
    f.letGo();
    // Nor of the Alto that Shift gives a held key.
    f.downPlain('q');
    shiftKey(f, true);
    f.wait();
    const auto raised = f.cells();
    f.events(PlaybackControlEvent::STOP_NOTE);
    f.hold(2, 3);
    CHECK(f.cells() == raised);
    CHECK(f.events(PlaybackControlEvent::STOP_NOTE).empty());
    f.letGo(2, 3);
    f.upPlain('q');
    CHECK(!f.events(PlaybackControlEvent::STOP_NOTE).empty());
  }
}

namespace {
// Everything a note holds that an entry could change.
using Full = std::tuple<int, int, int, bool, double, std::string>;
Full fullNote(RegisterFixture & f, int column, int row = 0) {
  const auto cell = f.cell(column);
  const auto note = f.patternOf(cell.first).getNote(row, cell.second);
  return {note.getValue(), note.getVelocity(), note.getDelay(), note.hasTuningCorrection(), note.getTuningCorrectionCents(), std::string(note.getFx())};
}
std::vector<Full> fullRow(RegisterFixture & f, int row = 0) {
  std::vector<Full> out;
  for (int column = 0; column < chords::kAltoWidth; column++) out.push_back(fullNote(f, column, row));
  return out;
}
// A stack whose every note has a velocity, a delay and a correction of its own.
void fillDetailed(RegisterFixture & f) {
  f.fill({9, 26, 40, 50});
  for (int column = 0; column < chords::kAltoWidth; column++) {
    const auto cell = f.cell(column);
    Note note(f.patternOf(cell.first).getNote(0, cell.second).getValue(), static_cast<short>(41 + 7 * column), static_cast<short>(13 + column));
    note.setTuningCorrection(1.5 + column);
    f.write(column, note);
  }
}
} // namespace

// A Bass takes the place of the Bass alone: every other note of the stack stays as it is, to the velocity.
TEST(a_bass_replaces_the_bass_and_nothing_else) {
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    RegisterFixture f(writing);
    fillDetailed(f);
    const auto before = fullRow(f);
    f.downPlain('z');
    f.wait();
    const auto after = fullRow(f);
    CHECK(f.cells()[0].first == C - kBassOffset);
    CHECK(after[0] != before[0]);
    CHECK(std::equal(before.begin() + 1, before.end(), after.begin() + 1));
    f.upPlain('z');
    CHECK(fullRow(f) == after);
    if (writing == Writing::TAKE) continue;
    f.execute("undo");
    CHECK(fullRow(f) == before);
  }
}

// Shift after the key, however it is written: on the key's own row the Alto takes the Tenor's place, and the Tenor a held bass key
// had for a moment gives way to the chord.
TEST(shift_after_the_key_writes_what_shift_before_it_does) {
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    auto firsts = [](RegisterFixture & f) {
      V out;
      for (const auto & cell : f.cells()) out.push_back(cell == RegisterFixture::kNone || cell == RegisterFixture::kOff ? -1 : cell.first);
      return out;
    };
    auto shift = [](RegisterFixture & f, bool down) {
      f.pushStamped(cellui::Key::LeftShift, down ? cellui::kModShift : 0u, down ? cellui::Input::Kind::PRESS : cellui::Input::Kind::RELEASE);
      f.ui->step();
      f.wait();
    };
    RegisterFixture f(writing);
    f.fill({});
    const int bass = f.cells().front().first;
    f.downPlain('q');
    shift(f, true);
    if (writing == Writing::STOPPED) {
      // In step entry the Tenor stays and the Alto goes on the next row.
      CHECK(firsts(f)[1] == C - 53 && firsts(f)[2] == G - 53 && firsts(f)[3] == C);
    } else {
      CHECK(firsts(f) == (V{bass, -1, -1, C, E, G, Asu, 53 + C}));
      shift(f, false);
      CHECK(firsts(f) == (V{bass, C - 53, G - 53, C, -1, -1, -1, -1}));
    }
    f.upPlain('q');

    RegisterFixture g(writing);
    g.fill({});
    g.downPlain('z');
    shift(g, true);
    CHECK(firsts(g)[0] == C - kBassOffset && firsts(g)[1] == C - 53 && firsts(g)[2] == G - 53 && firsts(g)[3] == C);
    g.downShift('q');
    g.wait();
    CHECK(firsts(g) == (V{C - kBassOffset, -1, -1, C, E, G, Asu, 53 + C}));
    g.upShift('q');
    g.upPlain('z');
  }
}

TEST(a_tenor_leaves_every_detail_of_the_bass_and_the_soprano) {
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    for (auto from : {From::PAD, From::KEY, From::BASS_KEY}) {
      RegisterFixture f(writing);
      f.from = from;
      fillDetailed(f);
      const auto before = fullRow(f);
      f.hold();
      CHECK(fullRow(f).front() == before.front() && fullRow(f).back() == before.back());
      CHECK(f.cells()[1].first == C - 53);
      f.letGo();
      CHECK(fullRow(f).front() == before.front() && fullRow(f).back() == before.back());
    }
  }
}

namespace {
// How notes are entered while two Tenors overlap; PLAYED writes nothing.
enum class Way { STOPPED,
                 TRANSPORT,
                 TAKE,
                 PLAYED };
struct OverlapFixture : RegisterFixture {
  Way way;
  std::map<std::pair<int, int>, int> sounding; // by track and column
  explicit OverlapFixture(Way way_, Scale scale = Scale::OTONAL) : RegisterFixture(way_ == Way::TRANSPORT ? Writing::TRANSPORT : way_ == Way::STOPPED ? Writing::STOPPED
                                                                                                                                                      : Writing::TAKE,
                                                                                   scale),
                                                                   way(way_) {
    if (way != Way::PLAYED) fill({});
    listen();
  }
  bool rows() const { return way == Way::TRANSPORT || way == Way::TAKE; }
  void listen() {
    auto & queue = controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto * e = dynamic_cast<PlaybackControlEvent *>(event.get());
      if (!e) continue;
      const std::pair<int, int> at{e->getParameter1(), e->getParameter2()};
      if (e->getType() == PlaybackControlEvent::PLAY_NOTE || e->getType() == PlaybackControlEvent::GLIDE_NOTE) sounding[at] = e->getParameter3() - kC;
      if (e->getType() == PlaybackControlEvent::STOP_NOTE) sounding.erase(at);
    }
  }
  void settle() {
    for (int i = 0; i < 8; i++) advance(std::chrono::milliseconds(10));
    listen();
  }
  std::multiset<int> heard() {
    listen();
    std::multiset<int> out;
    for (auto & [at, value] : sounding) out.insert(value);
    return out;
  }
  void go(int row) {
    if (rows()) at(row);
  }
  // The first Tenor of a pair is C's, the second another's.
  void enter(From by, bool second, bool down) {
    if (by == From::PAD) pads.pad(down ? LaunchpadPadEvent::PRESS : LaunchpadPadEvent::RELEASE, down ? 100 : 0, second ? 5 : 4, 2);
    if (by == From::KEY) down ? downPlain(second ? 'w' : 'q') : upPlain(second ? 'w' : 'q');
    if (by == From::BASS_KEY) down ? downShift(second ? 'v' : 'z') : upShift(second ? 'v' : 'z');
  }
};
constexpr Way kWays[] = {Way::STOPPED, Way::TRANSPORT, Way::TAKE, Way::PLAYED};
} // namespace

// A Tenor is one thing however it is entered: a new one ends the one that sounds, notes still to sound included, and the key of
// that one has no more say. A Bass held under both is its own.
TEST(a_tenor_replaces_one_entered_another_way) {
  for (auto way : kWays) {
    for (auto first : {From::PAD, From::KEY, From::BASS_KEY}) {
      for (auto second : {From::PAD, From::KEY, From::BASS_KEY}) {
        if (first == second) continue;
        for (bool quick : {false, true}) {
          OverlapFixture alone(way);
          alone.enter(second, true, true);
          alone.settle();
          const auto tenor = alone.heard();
          CHECK(tenor.size() == 3);

          OverlapFixture f(way);
          f.go(1);
          f.downPlain('x');
          f.settle();
          const auto bass = f.heard();
          CHECK(bass.size() == 1);
          auto both = tenor;
          both.insert(bass.begin(), bass.end());
          f.enter(first, false, true);
          if (!quick) f.settle(); // else the last of its notes are still to come
          f.go(3);
          f.enter(second, true, true);
          f.settle();
          CHECK(f.heard() == both);
          std::vector<std::vector<RegisterFixture::Cell>> later;
          if (f.rows()) {
            const auto cells = f.cells(3);
            CHECK((std::multiset<int>{cells[1].first, cells[2].first, cells[3].first}) == tenor);
            for (int row = 4; row < 7; row++) later.push_back(f.cells(row));
          }
          const auto written = way == Way::PLAYED ? std::vector<RegisterFixture::Cell>() : f.cells(f.rows() ? 3 : 0);
          f.go(6);
          f.enter(first, false, false);
          f.settle();
          CHECK(f.heard() == both);
          if (f.rows()) {
            for (int row = 4; row < 7; row++) CHECK(f.cells(row) == later[static_cast<std::size_t>(row - 4)]);
          }
          f.go(8);
          f.enter(second, true, false);
          f.settle();
          CHECK(f.heard() == bass);
          if (f.rows()) {
            const auto cells = f.cells(8);
            CHECK(cells[0] == RegisterFixture::kNone && cells[1] == RegisterFixture::kOff && cells[2] == RegisterFixture::kOff && cells[3] == RegisterFixture::kOff);
          }
          if (way != Way::PLAYED) CHECK(f.cells(f.rows() ? 3 : 0) == written);
          f.go(9);
          f.upPlain('x');
          f.settle();
          CHECK(f.heard().empty());
          if (f.rows()) CHECK(f.cells(9)[0] == RegisterFixture::kOff);
        }
      }
    }
  }
}

// The same for a line of bass keys with Shift: its keys let go later touch nothing.
TEST(a_pad_replaces_a_hammered_tenor) {
  for (auto way : kWays) {
    OverlapFixture f(way);
    f.go(1);
    f.downShift('z');
    f.settle();
    f.go(2);
    f.downShift('v');
    f.settle();
    CHECK(f.heard() == (std::multiset<int>{F - 53, C, F}));
    f.go(4);
    f.enter(From::PAD, false, true);
    f.settle();
    const std::multiset<int> tenor{C - 53, G - 53, C};
    CHECK(f.heard() == tenor);
    f.go(5);
    f.upShift('v');
    f.settle();
    f.upShift('z');
    f.settle();
    CHECK(f.heard() == tenor);
    if (f.rows()) {
      for (auto & cell : f.cells(5)) CHECK(cell == RegisterFixture::kNone);
    }
    f.enter(From::PAD, false, false);
    f.settle();
    CHECK(f.heard().empty());
  }
}

// A Tenor without a fifth ends the fifth of the one before it, over a note recorded there before too. The diamond has no bass keys on
// the keyboard: its Tenor is played as another device's.
TEST(a_lone_tenor_ends_the_fifth_of_a_bass_keys_tenor) {
  for (bool occupied : {false, true}) {
    OverlapFixture f(Way::TAKE, Scale::DIAMOND);
    f.go(1);
    f.controller->chordPlayer().press(1, f.stack_id, 0, kC - kBassOffset, 0, true, true, true);
    f.settle();
    CHECK(f.cells(1)[2].first == G - 53);
    f.go(4);
    if (occupied) f.write(2, Note(kC - 9, 100, 0), 4);
    f.pads.pad(LaunchpadPadEvent::PRESS, 100, 2, 6); // F♯↑ 7/5
    f.settle();
    CHECK(f.cells(4)[1].first == Fsu - 53 && f.cells(4)[2] == RegisterFixture::kOff && f.cells(4)[3].first == Fsu);
    CHECK(f.heard() == (std::multiset<int>{Fsu - 53, Fsu}));
  }
}

// The closing note is left to an Alto only where the Alto's anchor is that note. Any other Alto is replaced as by every Tenor.
TEST(a_held_alto_stays_under_a_tenor_only_where_it_has_the_closing_note) {
  for (auto way : kWays) {
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      for (bool matching : {true, false}) {
        for (bool later : {false, true}) {
          if (later && (way == Way::STOPPED || way == Way::PLAYED)) continue;
          OverlapFixture alone(way, scale);
          alone.downShift(matching ? 'z' : 'v');
          alone.settle();
          const auto tenor = alone.heard();
          CHECK(tenor.size() == 3);
          OverlapFixture f(way, scale);
          f.go(1);
          f.downShift('q');
          f.settle();
          const auto alto = f.heard();
          const auto entered = way == Way::PLAYED ? std::vector<RegisterFixture::Cell>() : f.cells(f.rows() ? 1 : 0);
          CHECK(alto.size() == 5 && alto.count(C) == 1);
          f.go(later ? 3 : 1);
          f.downShift(matching ? 'z' : 'v');
          f.settle();
          auto expected = tenor;
          if (matching) {
            expected = alto;
            for (int value : tenor) {
              if (value != C) expected.insert(value);
            }
          }
          CHECK(f.heard() == expected);
          if (way != Way::PLAYED) {
            const auto cells = f.cells(f.rows() ? (later ? 3 : 1) : 0);
            CHECK(tenor.count(cells[1].first) == 1 && tenor.count(cells[2].first) == 1);
            if (matching && !later) CHECK(std::equal(entered.begin() + 3, entered.end(), cells.begin() + 3));
            if (matching && later) CHECK(std::all_of(cells.begin() + 3, cells.end(), [](const auto & cell) { return cell == RegisterFixture::kNone; }));
            if (!matching) CHECK(tenor.count(cells[3].first) == 1);
            if (!matching) CHECK(std::all_of(cells.begin() + 4, cells.begin() + 7, [&](const auto & cell) { return cell == (later ? RegisterFixture::kOff : RegisterFixture::kNone); }));
          }
          f.go(5);
          f.upShift('q');
          f.settle();
          expected = tenor;
          if (matching) expected.erase(C); // it was the Alto's
          CHECK(f.heard() == expected);
          f.upShift(matching ? 'z' : 'v');
          f.settle();
          CHECK(f.heard().empty());
        }
      }
    }
  }
}

// The boundary is a pitch in its octave and a ratio: neither an octave off nor the same key at another ratio is the same note.
TEST(a_closing_note_is_supplied_by_value_and_ratio) {
  StackFixture f(4, false, Scale::OTONAL, false);
  auto & player = f.controller->chordPlayer();
  auto valueOf = [](std::size_t index) {
    const auto ratio = gamut::kExtendedDiamond[index].ratio;
    return kC + static_cast<int>(std::lround(53.0 * std::log2(static_cast<double>(ratio.num) / ratio.den)));
  };
  auto held = [&](int value, std::size_t alto, int bass, std::size_t tenor) {
    player.press(1, f.stack_id, 0, value, alto, true, false, true);
    f.wait();
    f.events(PlaybackControlEvent::PLAY_NOTE);
    player.press(2, f.stack_id, 0, bass, tenor, true, true, true);
    f.wait();
    int struck = 0;
    for (auto & e : f.events(PlaybackControlEvent::PLAY_NOTE)) struck += e[2] == bass + 2 * 53;
    player.release(1);
    player.release(2);
    f.wait();
    return struck == 0;
  };
  CHECK(held(kC, 0, kC - 2 * 53, 0));
  CHECK(!held(kC + 53, 0, kC - 2 * 53, 0));
  CHECK(!held(kC - 53, 0, kC - 2 * 53, 0));
  int pairs = 0;
  for (std::size_t a = 0; a < gamut::kExtendedDiamond.size(); a++) {
    for (std::size_t b = 0; b < gamut::kExtendedDiamond.size(); b++) {
      const int value = valueOf(a);
      if (a == b || valueOf(b) != value || !chords::isRoot(Scale::OTONAL, b)) continue; // only a root's Tenor has a closing note
      pairs++;
      CHECK(!held(value, a, value - 2 * 53, b));
    }
  }
  CHECK(pairs > 0);
}

// Hammered on to a Tenor the held Alto has no closing note for, the line writes its own and the Alto ends.
TEST(a_hammered_tenor_gets_its_closing_note_when_the_alto_no_longer_has_it) {
  for (auto way : kWays) {
    OverlapFixture f(way);
    f.go(1);
    f.downShift('q');
    f.settle();
    f.downShift('z');
    f.settle();
    f.go(3);
    f.downShift('v');
    f.settle();
    CHECK(f.heard() == (std::multiset<int>{F - 53, C, F}));
    if (way != Way::PLAYED) {
      const auto cells = f.cells(f.rows() ? 3 : 1);
      CHECK((std::multiset<int>{cells[1].first, cells[2].first, cells[3].first}) == (std::multiset<int>{F - 53, C, F}));
      CHECK(cells[0] == RegisterFixture::kNone); // nothing is put in the Bass
    }
    f.upShift('q');
    f.settle();
    CHECK(f.heard().size() == 3);
    f.upShift('v');
    f.upShift('z');
    f.settle();
    CHECK(f.heard().empty());
  }
}

// An off among the Alto's columns ends an earlier note: it stays, and does not keep the closing note away.
TEST(a_pads_tenor_leaves_offs_and_writes_its_closing_note_beside_them) {
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    RegisterFixture f(writing);
    f.fill({9, 26, 40, 50});
    f.write(4, Note::off(constants::NEUTRAL_VELOCITY, 0));
    f.hold();
    const auto cells = f.cells();
    CHECK(cells[3].first == 0);
    CHECK(cells[4] == RegisterFixture::kOff);
    CHECK(cells[5] == RegisterFixture::kNone && cells[6] == RegisterFixture::kNone);
  }
}

// With a cursor of several rows the Tenor and the Alto go from all of them, the Bass and the Soprano from none.
TEST(a_pads_tenor_over_several_rows_keeps_the_bass_and_the_soprano) {
  RegisterFixture f(Writing::STOPPED);
  for (int r = 0; r < 4; r++) {
    for (int column = 0; column < chords::kAltoWidth; column++) f.put(f.cell(column).first, r, f.cell(column).second, kC + 100 + column);
  }
  f.execute("set-edit-step-4");
  f.hold();
  for (int r = 0; r < 4; r++) {
    const auto cells = f.cells(r);
    CHECK(cells.front().first == 100 && cells.back().first == 107);
    for (int column = 1; column < chords::kSopranoFirst; column++) CHECK(cells[static_cast<std::size_t>(column)].first < 100);
  }
}

// Only played, a pad sounds the notes it would write, exact corrections included, and the row keeps its own.
TEST(a_pad_only_played_sounds_what_it_would_write_and_changes_nothing) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto [x, y] : {std::pair{4, 2}, std::pair{5, 2}, std::pair{2, 6}}) {
      using Sound = std::tuple<int, int, int, std::optional<double>>; // which track, note column, note, correction
      std::vector<std::set<Sound>> heard;
      for (bool armed : {true, false}) {
        StackFixture f(4, false, kind, armed);
        Pads pads(f);
        for (std::size_t i = 0; i < f.parts.size(); i++) f.put(f.parts[i], 0, 0, kC + static_cast<int>(i));
        const auto before = f.stackRow(0);
        const auto version = f.controller->getSong().getVersion();
        f.events(PlaybackControlEvent::PLAY_NOTE);
        pads.pad(LaunchpadPadEvent::PRESS, 100, x, y);
        for (int i = 0; i < 5; i++) f.advance(std::chrono::milliseconds(10));
        auto & sounds = heard.emplace_back();
        auto & queue = f.controller->getPlaybackEventQueue();
        while (queue.hasEvents()) {
          auto event = queue.pop();
          if (event->getType() == PlaybackControlEvent::PLAY_NOTE) sounds.emplace(static_cast<int>(std::find(f.parts.begin(), f.parts.end(), event->getParameter1()) - f.parts.begin()), event->getParameter2() % ChordStack::kVoiceStride, event->getParameter3(), event->getTuningCorrection());
        }
        pads.pad(LaunchpadPadEvent::RELEASE, 0, x, y);
        if (armed) continue;
        CHECK(f.stackRow(0) == before);
        CHECK(f.controller->getSong().getVersion() == version);
      }
      CHECK(heard[0] == heard[1]);
      CHECK(std::all_of(heard[0].begin(), heard[0].end(), [](const Sound & s) { return std::get<3>(s).has_value(); }));
    }
  }
}

// A Bass held on the keys and a pad's Tenor end each with its own key, written or only played.
TEST(a_bass_key_and_a_pads_tenor_are_released_on_their_own) {
  for (bool armed : {true, false}) {
    for (bool pad_first : {true, false}) {
      StackFixture f(4, false, Scale::OTONAL, armed);
      Pads pads(f);
      f.downPlain('z');
      f.wait();
      pads.pad(LaunchpadPadEvent::PRESS);
      f.wait();
      f.events(PlaybackControlEvent::STOP_NOTE);
      auto stopped = [&] {
        std::set<int> tracks;
        for (auto & e : f.events(PlaybackControlEvent::STOP_NOTE)) tracks.insert(e[0]);
        return tracks;
      };
      const std::set<int> bass{partWith(f, 'B')}, tenor{partWith(f, 'T'), partWith(f, 'A')};
      auto release_pad = [&] { pads.pad(LaunchpadPadEvent::RELEASE); };
      auto release_bass = [&] { f.upPlain('z'); };
      pad_first ? release_pad() : release_bass();
      CHECK(stopped() == (pad_first ? tenor : bass));
      pad_first ? release_bass() : release_pad();
      CHECK(stopped() == (pad_first ? bass : tenor));
    }
  }
}

// While the transport runs a pad pressed over a held one writes its chord on the row reached; the first keeps its row, and its
// release writes nothing into the second.
TEST(while_recording_overlapping_pads_are_chords_on_rows_of_their_own) {
  for (int up : {4, 6}) {
    RegisterFixture f(Writing::TRANSPORT);
    f.press(' ');
    f.press(' ');
    transportAt(f, 1);
    f.hold();
    const auto first = f.cells(1);
    CHECK(first[1].first == -53 && first[3].first == 0);
    transportAt(f, 4);
    f.hold(5, 2);
    const auto second = f.cells(4);
    CHECK(second[1].first >= -53 && second[1].first != first[1].first);
    transportAt(f, up);
    f.events(PlaybackControlEvent::STOP_NOTE);
    f.letGo();
    CHECK(f.events(PlaybackControlEvent::STOP_NOTE).size() <= 1); // none of the second's
    CHECK(f.cells(1) == first);
    CHECK(f.cells(4) == second);
    if (up != 4) CHECK(f.cells(up)[1] == RegisterFixture::kNone);
    transportAt(f, 8);
    f.letGo(5, 2);
    CHECK(f.cells(8)[1] == RegisterFixture::kOff && f.cells(8)[3] == RegisterFixture::kOff);
  }
}

// In a take a pad pressed over a held one moves its notes: it replaces what the clip held on the row, not what the first has just
// recorded there.
TEST(overlapping_pads_in_a_take_keep_the_bass_the_soprano_and_a_whole_tenor) {
  RegisterFixture f(Writing::TAKE);
  f.fill({9, 26, 40, 50});
  const auto before = f.cells();
  f.hold();
  f.hold(5, 2);
  const auto cells = f.cells();
  CHECK(cells.front() == before.front() && cells.back() == before.back());
  for (std::size_t i = 1; i <= 3; i++) CHECK(cells[i] != RegisterFixture::kNone && cells[i] != before[i]);
  for (std::size_t i = 4; i <= 6; i++) CHECK(cells[i] == RegisterFixture::kNone);
}

// A Tenor alone after a whole one ends the note of the column it leaves empty.
TEST(while_recording_a_lone_tenor_ends_the_fifth_of_the_pad_before_it) {
  StackFixture f(4, false, Scale::DIAMOND);
  Pads pads(f);
  f.press(' ');
  transportAt(f, 1);
  pads.pad(LaunchpadPadEvent::PRESS);
  f.wait();
  transportAt(f, 4);
  pads.pad(LaunchpadPadEvent::PRESS, 100, 2, 6); // F♯↑ 7/5
  f.wait();
  const auto row = f.stackRow(4);
  CHECK(row.size() == 4 && row[1] == Fsu - 53 && row[2] == -999 && row[3] == Fsu);
}

// A pad under a held Alto key writes in the Tenor's columns and replaces that Alto.
TEST(a_pad_pressed_under_a_held_alto_key_writes_the_tenors_columns) {
  StackFixture f(4);
  Pads pads(f);
  f.downShift('q');
  f.wait();
  CHECK(f.stackRow(0) == (V{-1, -1, -1, C, E, G, Asu, 53 + C}));
  pads.pad(LaunchpadPadEvent::PRESS);
  f.wait();
  CHECK(f.stackRow(0) == (V{-1, C - 53, G - 53, C}));
  pads.pad(LaunchpadPadEvent::RELEASE);
  f.upShift('q');
}

// The note's off gives way to whatever note is on the row the key is let go on, in the editor and in a take.
TEST(a_release_leaves_the_notes_of_the_row_it_comes_on) {
  for (auto writing : {Writing::TRANSPORT, Writing::TAKE}) {
    for (auto from : {From::PAD, From::KEY, From::BASS_KEY}) {
      for (bool occupied : {true, false}) {
        RegisterFixture f(writing);
        f.from = from;
        f.fill({});
        f.at(1);
        f.hold();
        f.at(4);
        const auto later = occupied ? f.putChord(4) : f.cells(4);
        f.letGo();
        if (occupied) {
          CHECK(f.cells(4) == later);
          continue;
        }
        const auto cells = f.cells(4);
        for (std::size_t i = 0; i < cells.size(); i++) CHECK(cells[i] == (i >= 1 && i <= 3 ? RegisterFixture::kOff : RegisterFixture::kNone));
      }
    }
  }
}

// The same for one note: of a key, of a MIDI key, and of a pad in a take on a track.
TEST(a_single_notes_release_leaves_the_note_of_the_row_it_comes_on) {
  for (bool occupied : {true, false}) {
    ChordFixture f;
    f.press(' ');
    transportAt(f, 1);
    f.downPlain('q');
    transportAt(f, 4);
    if (occupied) putNote(f, 4, 0, 9);
    f.upPlain('q');
    CHECK(f.row(1) == (V{C}));
    CHECK(f.row(4).size() == 1 && emptyCell(f, 4, 0) == false && offAt(f, 4, 0) == !occupied);
  }
  for (bool occupied : {true, false}) {
    RegisterFixture f(Writing::TRANSPORT);
    f.fill({});
    f.at(1);
    f.midi(MidiEvent::NOTE_ON);
    CHECK(f.cells(1)[0].first > -999 && f.cells(1)[0] != RegisterFixture::kNone);
    f.at(4);
    const auto later = occupied ? f.putChord(4) : f.cells(4);
    f.midi(MidiEvent::NOTE_OFF);
    if (occupied)
      CHECK(f.cells(4) == later);
    else
      CHECK(f.cells(4)[0] == RegisterFixture::kOff);
  }
}

// A pad another has taken the place of has no say over the columns any more: held on over many rows and let go, it neither
// clears, ends nor stops anything of the chord after it, nor what is on the rows passed.
TEST(a_superseded_pad_held_on_leaves_the_chord_after_it_alone) {
  for (auto writing : {Writing::TRANSPORT, Writing::TAKE}) {
    RegisterFixture f(writing);
    f.fill({});
    f.at(1);
    f.hold();
    f.at(3);
    f.hold(5, 2);
    const auto second = f.cells(3);
    f.at(5);
    f.letGo(5, 2); // the newest first: the held one does not come back
    const auto ended = f.cells(5);
    CHECK(ended[1] == RegisterFixture::kOff && ended[3] == RegisterFixture::kOff);
    std::vector<std::vector<RegisterFixture::Cell>> later;
    for (int row = 6; row < 10; row++) later.push_back(f.putChord(row));
    f.events(PlaybackControlEvent::STOP_NOTE);
    for (int row = 6; row < 10; row++) f.at(row);
    f.letGo();
    CHECK(f.events(PlaybackControlEvent::STOP_NOTE).empty());
    for (int row = 6; row < 10; row++) CHECK(f.cells(row) == later[static_cast<std::size_t>(row - 6)]);
    CHECK(f.cells(3) == second && f.cells(5) == ended);
  }
}

// The members of a chord start one after the other; where the row ends between them the chord is still one entry, on the row its
// key fell on, and the next row keeps what it has.
TEST(a_chord_whose_notes_cross_the_end_of_a_row_is_recorded_on_one) {
  for (bool quantize : {false, true}) {
    for (auto from : {From::PAD, From::KEY, From::BASS_KEY}) {
      for (int sounded : {0, 1, 2}) {
        RegisterFixture f(Writing::TAKE);
        f.from = from;
        {
          Song::Edit edit(f.controller->getSong(), "test");
          f.controller->getSong().setRecordQuantize(quantize);
        }
        f.fill({9, 26, 40, 50});
        const auto next = f.putChord(3), before = f.putChord(2);
        // Raw, the row ends after the key; quantized, its middle is where the nearest row changes.
        f.at(quantize ? 1 : 2, quantize ? 0.51 : 0.99);
        const double after = quantize ? 0.49 : 0.0;
        if (from == From::PAD) f.pads.pad(LaunchpadPadEvent::PRESS);
        if (from == From::KEY) f.downPlain('q');
        if (from == From::BASS_KEY) f.downShift('z');
        for (int i = 0; i < sounded; i++) f.advance(std::chrono::milliseconds(6));
        f.at(quantize ? 2 : 3, after);
        // Quantized, on past the middle of the next.
        if (quantize) f.at(2, 0.6);
        for (int i = 0; i < 5; i++) f.advance(std::chrono::milliseconds(10));
        const auto cells = f.cells(2);
        CHECK(cells.front() == before.front() && cells.back() == before.back());
        CHECK(cells[1].first == -53 && cells[2].first == G - 53 && cells[3].first == 0);
        for (std::size_t i = 4; i <= 6; i++) CHECK(cells[i] == RegisterFixture::kNone);
        CHECK(f.cells(3) == next);
        // The spread is in the delays, which end with the row; quantized there is none.
        std::vector<int> delays;
        for (int column = 1; column <= 3; column++) delays.push_back(f.patternOf(f.cell(column).first).getNote(2, f.cell(column).second).getDelay());
        CHECK(std::is_sorted(delays.begin(), delays.end()));
        CHECK(quantize ? delays == std::vector<int>({0, 0, 0}) : delays[0] >= 250);
        f.letGo();
        CHECK(f.cells(3) == next); // its row has notes: no off
      }
    }
  }
}

// A group take writes the same per-note code and corrected target that
// the audio event receives, all at the gesture's captured clock. When two
// attacks occupy one row, the first strike is still represented as a strike.
TEST(a_group_take_records_the_live_glide_code_and_preserves_a_same_row_strike) {
  for (bool same_row : {false, true}) {
    RegisterFixture f(Writing::TAKE);
    f.fill({});
    {
      Song::Edit edit(f.controller->getSong(), "raw take");
      f.controller->getSong().setRecordQuantize(false);
    }
    f.at(1, 0.1);
    f.downPlain('q');
    f.wait();
    f.events(PlaybackControlEvent::PLAY_NOTE);
    const int row = same_row ? 1 : 2;
    f.at(row, 0.9);
    f.downPlain('r');
    f.wait();
    auto & queue = f.controller->getPlaybackEventQueue();
    int glides = 0, delay = -1;
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (!event || event->getType() != PlaybackControlEvent::GLIDE_NOTE) continue;
      const auto note = f.patternOf(event->getParameter1()).getNote(row, ChordStack::writtenColumn(event->getParameter2()));
      CHECK(note.isNoteOn());
      CHECK(note.getValue() == event->getParameter3());
      CHECK(pitch_glide::rowCode(f.patternOf(event->getParameter1()), row) == (same_row ? -1 : event->getParameter4()));
      if (auto correction = event->getTuningCorrection()) {
        CHECK_NEAR(note.getTuningCorrectionCents(), Note::quantizeTuningCorrection(*correction).value_or(0.0), 0.001);
      }
      if (delay < 0) delay = note.getDelay();
      else CHECK(note.getDelay() == delay);
      ++glides;
    }
    CHECK(glides > 0);
    CHECK(delay >= 220);
    f.upPlain('r');
    f.upPlain('q');
  }
}

TEST(a_group_take_resolves_one_duration_per_instrument_track) {
  const auto path = (std::filesystem::path(TESTS_SCRATCH_DIR) / "take_profile.sf2").string();
  sf2fixture::writeMinimalSf2(path, {{"Strings", 25, {}, {}}, {"Brass", 57, {}, {}}});
  InstrumentProvider provider;
  provider.loadSoundFont(path);
  RegisterFixture f(Writing::TAKE);
  auto & song = f.controller->getSong();
  const int guitar = f.parts[2], trombone = f.parts[3];
  for (const auto & [id, name] : std::vector<std::pair<int, std::string>>{
         {guitar, "guitar.acoustic.steel"}, {trombone, "brass.trombone"}}) {
    auto instrument = std::make_unique<GenericInstrument>();
    instrument->setFrom(name);
    instrument->prepare(provider);
    const int index = static_cast<int>(song.getInstrumentPool().getInstruments().size());
    song.addInstrument(std::move(instrument));
    song.editTrack(id, [&](Track & track) { static_cast<InstrumentTrack &>(track).setInstrumentId(index); });
  }
  f.fill({});
  song.setRecordQuantize(false);
  f.at(1, 0.1);
  f.downShift('q');
  f.wait();
  f.events(PlaybackControlEvent::PLAY_NOTE);
  f.at(2, 0.1);
  f.downShift('r');
  f.wait();
  std::map<int, double> furthest;
  std::map<int, int> codes;
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) {
    auto event = queue.pop();
    if (!event || event->getType() != PlaybackControlEvent::GLIDE_NOTE) continue;
    const int id = event->getParameter1();
    auto pattern = f.patternOf(id);
    const int column = ChordStack::writtenColumn(event->getParameter2());
    const auto from = pattern.getNote(1, column);
    const auto to = pattern.getNote(2, column);
    CHECK(from.isNoteOn() && to.isNoteOn());
    const double distance = std::abs((to.getValue() - from.getValue()) * 1200.0 / 53.0 +
                                     to.getTuningCorrectionCents() - from.getTuningCorrectionCents());
    furthest[id] = std::max(furthest[id], distance);
    const int code = event->getParameter4();
    if (codes.count(id)) CHECK(codes.at(id) == code);
    codes[id] = code;
    CHECK(pitch_glide::rowCode(pattern, 2) == code);
  }
  CHECK(codes.count(guitar) && codes.count(trombone));
  if (codes.count(guitar)) CHECK(codes.at(guitar) == pitch_glide::encode(furthest.at(guitar) / 10.0));
  if (codes.count(trombone)) CHECK(codes.at(trombone) == pitch_glide::defaultCode());
  f.upShift('r');
  f.upShift('q');
}

// Overdubbing a clip, a hammer over its old notes is recorded as the glide it sounds, and a chord struck over it as a strike.
TEST(a_group_take_records_glides_and_strikes_over_old_notes) {
  RegisterFixture f(Writing::TAKE);
  f.fill({});
  {
    Song::Edit edit(f.controller->getSong(), "test");
    f.controller->getSong().setRecordQuantize(false);
  }
  f.putChord(3);
  f.at(1, 0.1);
  f.downPlain('q');
  f.wait();
  f.events(PlaybackControlEvent::PLAY_NOTE);
  f.at(3, 0.1);
  f.downPlain('r');
  f.wait();
  std::set<int> tracks;
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) {
    auto event = queue.pop();
    if (!event || event->getType() != PlaybackControlEvent::GLIDE_NOTE) continue;
    tracks.insert(event->getParameter1());
    CHECK(pitch_glide::rowCode(f.patternOf(event->getParameter1()), 3) == event->getParameter4());
  }
  CHECK(!tracks.empty());
  f.at(5, 0.1);
  f.upPlain('r');
  f.upPlain('q');
  f.wait();
  // Other notes of the row's tracks are not of the hammer.
  for (int id : tracks) {
    Song::Edit edit(f.controller->getSong(), "test");
    auto pattern = f.patternOf(id);
    const auto notes = pattern.getNotes(3);
    for (int column = 0; column < static_cast<int>(notes.size()); column++) {
      const auto value = notes[static_cast<std::size_t>(column)].getValue();
      if (value >= 200) pattern.deleteNote(3, column);
    }
  }
  f.at(3, 0.1);
  f.downPlain('r');
  f.wait();
  for (int id : tracks) CHECK(pitch_glide::rowCode(f.patternOf(id), 3) < 0);
  f.upPlain('r');
}

// In a row with room for them the notes keep their spread.
TEST(a_recorded_chord_keeps_the_time_between_its_notes) {
  chords::seedHumanizer(7);
  RegisterFixture f(Writing::TAKE);
  f.fill({});
  f.at(2, 0.1);
  f.hold();
  std::vector<int> delays;
  for (int column = 1; column <= 3; column++) delays.push_back(f.patternOf(f.cell(column).first).getNote(2, f.cell(column).second).getDelay());
  CHECK(delays[0] >= 25 && delays[0] < delays[1] && delays[1] < delays[2] && delays[2] < 60);
}

// A pad strikes its chord though another is held, whatever becomes of it, and the first ends only itself.
TEST(overlapping_pads_strike_in_every_mode) {
  enum class Mode { STOPPED,
                    TRANSPORT,
                    TAKE,
                    PLAYED };
  for (auto mode : {Mode::STOPPED, Mode::TRANSPORT, Mode::TAKE, Mode::PLAYED}) {
    StackFixture f(4, false, Scale::OTONAL, mode != Mode::PLAYED);
    Pads pads(f);
    if (mode == Mode::TRANSPORT) f.press(' ');
    if (mode == Mode::TAKE) {
      f.controller->armTrack(f.stack_id);
      for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
    }
    pads.pad(LaunchpadPadEvent::PRESS);
    f.wait();
    auto & queue = f.controller->getPlaybackEventQueue();
    while (queue.hasEvents()) queue.pop();
    pads.pad(LaunchpadPadEvent::PRESS, 100, 5, 2);
    f.wait();
    int struck = 0, stopped = 0, glides = 0;
    auto count = [&] {
      struck = stopped = glides = 0;
      while (queue.hasEvents()) {
        const auto type = queue.pop()->getType();
        struck += type == PlaybackControlEvent::PLAY_NOTE;
        stopped += type == PlaybackControlEvent::STOP_NOTE;
        glides += type == PlaybackControlEvent::GLIDE_NOTE;
      }
    };
    count();
    CHECK(struck == 3 && stopped == 3 && glides == 0);
    pads.pad(LaunchpadPadEvent::RELEASE);
    f.wait();
    count();
    CHECK(struck == 0 && stopped == 0 && glides == 0);
    pads.pad(LaunchpadPadEvent::RELEASE, 0, 5, 2);
    f.wait();
    count();
    CHECK(struck == 0 && stopped == 3 && glides == 0);
  }
}

// The computer keyboard's keys still hammer, and a pad pressed over their line ends it: the keys let go later touch nothing.
TEST(a_pad_over_a_hammer_line_strikes_its_tenor) {
  for (bool armed : {true, false}) {
    StackFixture f(4, false, Scale::OTONAL, armed);
    Pads pads(f);
    f.downShift('q'); // an Alto
    f.wait();
    f.events(PlaybackControlEvent::GLIDE_NOTE);
    f.downShift('t');
    f.wait();
    CHECK(!f.events(PlaybackControlEvent::GLIDE_NOTE).empty());
    pads.pad(LaunchpadPadEvent::PRESS);
    f.wait();
    const auto struck = f.events(PlaybackControlEvent::PLAY_NOTE);
    std::set<std::pair<int, int>> tracks;
    for (auto & e : struck) tracks.emplace(e[0], e[2] - kC);
    CHECK(tracks == (std::set<std::pair<int, int>>{{partWith(f, 'T'), C - 53}, {partWith(f, 'T'), G - 53}, {partWith(f, 'A'), C}}));
    f.upShift('t');
    f.upShift('q');
    f.wait();
    CHECK(f.events(PlaybackControlEvent::STOP_NOTE).empty());
    pads.pad(LaunchpadPadEvent::RELEASE);
    CHECK(f.events(PlaybackControlEvent::STOP_NOTE).size() == 3);
  }
}

// A note without a fifth takes the place of a whole Tenor: the fifth goes.
TEST(a_lone_tenor_replaces_a_whole_one) {
  for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
    RegisterFixture f(writing, Scale::DIAMOND);
    f.fill({9, 26, 40, 50});
    const auto before = f.cells();
    f.hold(2, 6); // F♯↑ 7/5
    const auto cells = f.cells();
    const auto fx = fxOf({7, 5});
    CHECK(cells == (std::vector<RegisterFixture::Cell>{before[0], {Fsu - 53, fx}, RegisterFixture::kNone, {Fsu, fx}, RegisterFixture::kNone, RegisterFixture::kNone, RegisterFixture::kNone, before[7]}));
  }
}

// A Tenor pad over a held Alto key, in a take and with the transport running: the Alto ends, the Tenor is in its own columns, and
// the Alto key's release adds nothing.
TEST(a_tenor_pad_over_a_held_alto_key_is_recorded_as_a_tenor) {
  for (auto writing : {Writing::TRANSPORT, Writing::TAKE}) {
    RegisterFixture f(writing);
    f.fill({});
    f.at(1);
    f.downShift('q');
    f.wait();
    CHECK(f.cells(1)[4].first == E);
    f.at(4);
    f.hold();
    const auto cells = f.cells(4);
    CHECK(cells[1].first == C - 53 && cells[2].first == G - 53 && cells[3].first == C);
    for (std::size_t i = 4; i <= 7; i++) CHECK(cells[i] == RegisterFixture::kOff); // the Alto's notes end there
    f.at(6);
    f.upShift('q');
    for (auto & cell : f.cells(6)) CHECK(cell == RegisterFixture::kNone);
    f.at(8);
    f.letGo();
    CHECK(f.cells(8)[1] == RegisterFixture::kOff && f.cells(8)[4] == RegisterFixture::kNone);
  }
}

// A Bass held through a chord's entry and release is written and ended by its own key.
TEST(a_bass_recorded_under_a_tenor_ends_with_its_own_key) {
  for (auto writing : {Writing::TRANSPORT, Writing::TAKE}) {
    RegisterFixture f(writing);
    f.fill({});
    f.at(1);
    f.downPlain('z');
    f.at(2);
    f.hold();
    f.at(4);
    f.letGo();
    CHECK(f.cells(4)[0] == RegisterFixture::kNone && f.cells(4)[1] == RegisterFixture::kOff);
    f.at(6);
    f.upPlain('z');
    CHECK(f.cells(6)[0] == RegisterFixture::kOff && f.cells(6)[1] == RegisterFixture::kNone);
  }
}

// A pad on a track of its own plays one note.
TEST(a_pad_on_an_instrument_track_plays_a_single_note) {
  ChordFixture f;
  Pads pads(f);
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) queue.pop();
  pads.pad(LaunchpadPadEvent::PRESS);
  for (int i = 0; i < 20; i++) f.advance(std::chrono::milliseconds(20));
  int struck = 0;
  while (queue.hasEvents()) struck += queue.pop()->getType() == PlaybackControlEvent::PLAY_NOTE;
  CHECK(struck == 1);
  pads.pad(LaunchpadPadEvent::RELEASE);
}

// A chord sounded only to be heard is on the group's tracks but not in the take that runs on them.
TEST(a_chord_sounded_to_be_heard_stays_out_of_a_group_take) {
  StackFixture f(2);
  f.controller->armTrack(f.stack_id);
  for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) queue.pop();
  CHECK(f.controller->chordPlayer().soundChord(f.stack_id, chords::Register::ALTO, {{kC, 0}, {kC + 17, ratioIndex({5, 4})}, {kC + 31, ratioIndex({3, 2})}}));
  for (int i = 0; i < 100; i++) f.advance(std::chrono::milliseconds(20));
  int struck = 0, stopped = 0;
  while (queue.hasEvents()) {
    auto event = queue.pop();
    if (event->getType() == PlaybackControlEvent::PLAY_NOTE) struck++;
    if (event->getType() == PlaybackControlEvent::STOP_NOTE) stopped++;
  }
  CHECK(struck == 3);
  CHECK(stopped == 3);
  for (auto id : f.parts) CHECK(f.controller->getSong().getClips(id).empty());
}

// Where nothing would play it, a chord to be heard is refused and nothing is sent.
TEST(a_chord_to_be_heard_is_refused_where_nothing_plays_it) {
  StackFixture f(2, true);
  auto & song = f.controller->getSong();
  int sample = -1, drums_only = -1;
  {
    Song::Edit edit(song, "test track", Song::Edit::Kind::CONTENT);
    auto group = std::make_unique<Group>();
    group->addChild(std::make_unique<PercussionTrack>());
    drums_only = song.addTrack(std::move(group)).getInternalId();
    sample = song.addTrack(std::make_unique<SampleTrack>()).getInternalId();
  }
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) queue.pop();
  for (int id : {drums_only, f.drum, sample, song.getMasterTrack().getInternalId()}) {
    CHECK(!f.controller->chordPlayer().soundChord(id, chords::Register::ALTO, {{kC, 0}, {kC + 17, ratioIndex({5, 4})}, {kC + 31, ratioIndex({3, 2})}}));
  }
  while (queue.hasEvents()) CHECK(queue.pop()->getType() != PlaybackControlEvent::PLAY_NOTE);
}

// Outside a group every note key writes its one note, with and without Shift.
TEST(a_note_key_on_an_ordinary_track_writes_one_note) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    // The diamond layout has no bottom or home row.
    const auto keys = scale == Scale::DIAMOND ? std::vector<const char *>{"q", "Q", "2"} : std::vector<const char *>{"q", "Q", "z", "Z", "a"};
    for (const char * key : keys) {
      ChordFixture f(scale);
      f.type(key);
      const auto row = f.row(0);
      CHECK(std::count_if(row.begin(), row.end(), [](int v) { return v != -1; }) == 1);
    }
  }
}

// Grouping puts the track alone into a new group, which is the current track.
TEST(group_track_wraps_the_current_track_in_a_group) {
  ChordFixture f;
  auto & song = f.controller->getSong();
  f.group();
  const int group_id = song.getCurrentTrackId();
  CHECK(group_id != f.track_id);
  CHECK(song.getPlayableTrackIdsUnder(group_id) == std::vector<int>{f.track_id});
  f.execute("undo");
  CHECK(!song.getMasterTrack().getChildByInternalId(group_id));
}

TEST(group_track_has_a_shortcut_on_both_keymaps) {
  for (auto profile : {cellui::KeymapProfile::TERMINAL, cellui::KeymapProfile::DESKTOP}) {
    ChordFixture f(Scale::OTONAL, profile);
    if (profile == cellui::KeymapProfile::TERMINAL) {
      f.press('c', kModCtrl);
      f.press('G');
    } else {
      f.press('G', kModCtrl | cellui::kModShift);
    }
    CHECK(f.controller->getSong().getCurrentTrackId() != f.track_id);
  }
}

// An entry for a degree by its id and a click each sound its Tenor on the current track.
TEST(degree_graph_sounds_degrees_by_id_and_by_click) {
  StackFixtureOn<TerminalHost> f(3);
  auto & queue = f.controller->getPlaybackEventQueue();
  const auto struck = [&] {
    int count = 0;
    for (int i = 0; i < 20; i++) f.controller->chordPlayer().tick();
    while (queue.hasEvents()) count += queue.pop()->getType() == PlaybackControlEvent::PLAY_NOTE;
    return count;
  };
  bool shown = false;
  f.inModal([&] {
    f.ui->step();
    cellui::Graph * graph = nullptr;
    for (auto child : f.ui->children()) {
      if (auto found = dynamic_cast<cellui::Graph *>(child)) graph = found;
    }
    CHECK(graph != nullptr);
    if (!graph) return;
    shown = true;
    struck();
    const auto part = [](std::size_t degree) { return "k" + std::to_string(scaleGamutIndices(Scale::OTONAL)[degree]); };
    CHECK(graph->performPart(part(1), {cellui::Action::Select, {}}) == cellui::ActionResult::Applied);
    CHECK(graph->cursor() == 1u && struck() == 0);
    CHECK(graph->performPart(part(2), {cellui::Action::Press, {}}) == cellui::ActionResult::Applied);
    CHECK(graph->cursor() == 2u && struck() > 0);
    f.ui->step();
    // The button sounds both notes as it goes down, with no frame between its notes, for as long as it is held.
    int on = 0, off = 0;
    const auto count = [&] {
      on = off = 0;
      while (queue.hasEvents()) {
        const auto type = queue.pop()->getType();
        on += type == PlaybackControlEvent::PLAY_NOTE;
        off += type == PlaybackControlEvent::STOP_NOTE;
      }
    };
    for (int i = 0; i < 200; i++) f.advance(std::chrono::milliseconds(20));
    count();
    const auto cell = graph->cellOf(0); // where the layout has come to rest
    CHECK(cell.has_value());
    if (!cell) return;
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1);
    f.ui->step();
    count();
    CHECK(graph->cursor() == 0u && on == 2 && off == 0);
    for (int i = 0; i < 200; i++) f.advance(std::chrono::milliseconds(20));
    count();
    CHECK(on == 0 && off == 0);
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    count();
    CHECK(on == 0 && off == 2);
    // One held as the dialog goes is let go.
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1);
    f.ui->step();
    count();
    CHECK(on == 2);
  });
  f.execute("degree-graph");
  CHECK(shown);
  int stopped = 0;
  while (queue.hasEvents()) stopped += queue.pop()->getType() == PlaybackControlEvent::STOP_NOTE;
  CHECK(stopped == 2);
}

namespace {

// The degree graph open over a stack (or a lone instrument track), with what it strikes, glides and stops.
template <class Host>
struct GraphFixtureOn : StackFixtureOn<Host> {
  using Base = StackFixtureOn<Host>;
  using Base::advance;
  using Base::controller;
  using Base::execute;
  using Base::inModal;
  using Base::pushStamped;
  using Base::ui;

  explicit GraphFixtureOn(Scale scale = Scale::OTONAL) : Base(3, false, scale) {}
  cellui::Graph * graph = nullptr;
  int on = 0, off = 0, glides = 0;
  std::set<std::pair<int, int>> sounding; // (track, column)
  std::vector<std::array<int, 3>> struck; // since the last count(): (track, column, value)
  void open(std::function<void()> body) {
    bool shown = false;
    inModal([&] {
      ui->step();
      for (auto child : ui->children()) {
        if (auto found = dynamic_cast<cellui::Graph *>(child)) graph = found;
      }
      CHECK(graph != nullptr);
      if (!graph) return;
      shown = true;
      for (int i = 0; i < 100; i++) advance(std::chrono::milliseconds(20)); // the graph finds its places
      count();
      body();
    });
    execute("degree-graph");
    CHECK(shown);
  }
  void count() {
    on = off = glides = 0;
    struck.clear();
    auto & queue = controller->getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto * e = dynamic_cast<PlaybackControlEvent *>(event.get());
      if (!e) continue;
      const std::pair cell{e->getParameter1(), e->getParameter2()};
      if (e->getType() == PlaybackControlEvent::PLAY_NOTE) on++, sounding.insert(cell), struck.push_back({cell.first, cell.second, e->getParameter3()});
      if (e->getType() == PlaybackControlEvent::STOP_NOTE) off++, sounding.erase(cell);
      glides += e->getType() == PlaybackControlEvent::GLIDE_NOTE;
    }
  }
  // Long enough for spread notes to start and a hammer-off to apply, short of a momentary key's end.
  void settle() {
    for (int i = 0; i < 10; i++) advance(std::chrono::milliseconds(20));
    count();
  }
  void rest() {
    for (int i = 0; i < 100; i++) advance(std::chrono::milliseconds(20));
    count();
  }
  void key(int key, cellui::Input::Kind kind, unsigned mods = 0) {
    pushStamped(key, mods, kind);
    ui->step();
    settle();
  }
  void hold(int k, unsigned mods = 0) { key(k, cellui::Input::Kind::PRESS, mods); }
  void lift(int k, unsigned mods = 0) { key(k, cellui::Input::Kind::RELEASE, mods); }
  // The degree at the graph's cursor.
  std::string label() {
    auto * dialog = ui->activeModal();
    return dialog ? dialog->semanticParts().front().name : std::string();
  }
  // What the dialog says was played last.
  bool played(const std::string & what) {
    ui->step();
    return this->text().find("Played: " + what) != std::string::npos;
  }
};

using GraphFixture = GraphFixtureOn<DriverHost>;

} // namespace

TEST(degree_graph_note_keys_go_to_the_degree_of_their_note) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    GraphFixture f(kind);
    auto & song = f.controller->getSong();
    const chords::ScaleChords scale(kind, song.getTuning(), song.getKey());
    const auto degrees = chords::degreesOf(scale);
    f.open([&] {
      std::vector<int> keys{0xF6, 0xE4};
      for (int k = 33; k < 127; k++) keys.push_back(k);
      std::set<std::size_t> reached;
      for (int k : keys) {
        const auto note = keyToNote(k, song.getTuning(), kind, song.getKey(), 4);
        if (!note) continue;
        f.graph->setCursor(std::nullopt);
        f.press(k);
        f.count();
        const auto at = f.graph->cursor();
        CHECK(at.has_value() && f.on > 0);
        if (!at) continue;
        CHECK(degrees[*at].ratio == note->gamut_index);
        reached.insert(note->gamut_index);
      }
      CHECK(reached.size() == degrees.size()); // every degree has a key
      CHECK(f.ui->activeModal() != nullptr);   // q and the other note keys leave it open
    });
  }
}

TEST(degree_graph_keys_that_play_no_note_do_nothing) {
  GraphFixture f;
  f.open([&] {
    f.press('t');
    CHECK(f.label().rfind("F♯↑ 7/5", 0) == 0);
    f.press('q');
    CHECK(f.label().rfind("C 1/1", 0) == 0);
    CHECK(f.ui->activeModal() != nullptr);
    const auto at = f.graph->cursor();
    f.count();
    f.press('!'); // no note
    f.count();
    CHECK(f.graph->cursor() == at && f.on == 0);
    f.press(cellui::Key::Escape);
    f.settleEscape();
  });
  CHECK(f.ui->activeModal() == nullptr);
}

namespace {
// How the places and the colours of the graph's nodes stand.
std::vector<std::optional<std::pair<int, int>>> placesOf(cellui::Graph & graph, std::size_t count) {
  std::vector<std::optional<std::pair<int, int>>> out;
  for (std::size_t i = 0; i < count; i++) out.push_back(graph.cellOf(static_cast<uint32_t>(i)));
  return out;
}
} // namespace

// Moving plays the Tenor of any degree; with Shift only the degrees with an Alto are gone to, and their Alto plays.
TEST(degree_graph_moves_play_the_tenor_and_with_shift_the_alto) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    GraphFixture f(kind);
    auto & song = f.controller->getSong();
    const auto degrees = chords::degreesOf(chords::ScaleChords(kind, song.getTuning(), song.getKey()));
    f.open([&] {
      std::set<std::size_t> plain{0}, shifted;
      f.press(cellui::Key::Home);
      for (std::size_t i = 1; i < degrees.size(); i++) {
        f.settle();
        f.press(cellui::Key::PageDown);
        f.count();
        const auto at = f.graph->cursor();
        CHECK(at && f.on == static_cast<int>(degrees[*at].tenor.notes.size()));
        if (at) plain.insert(*at);
        if (at) CHECK(f.played(degrees[*at].tenor.name));
      }
      CHECK(plain.size() == degrees.size());
      const auto eligible = static_cast<std::size_t>(std::count_if(degrees.begin(), degrees.end(), [](const auto & d) { return d.alto.has_value(); }));
      f.press(cellui::Key::Home, cellui::kModShift);
      if (f.graph->cursor()) shifted.insert(*f.graph->cursor());
      for (std::size_t i = 1; i < degrees.size(); i++) {
        f.settle();
        const auto before = f.graph->cursor();
        f.press(cellui::Key::PageDown, cellui::kModShift);
        f.count();
        const auto at = f.graph->cursor();
        if (!at || at == before) {
          CHECK(f.on == 0); // no degree with an Alto lies further on
          continue;
        }
        CHECK(degrees[*at].alto.has_value());
        CHECK(f.on == static_cast<int>(degrees[*at].alto->notes.size()));
        CHECK(f.played(degrees[*at].alto->name));
        shifted.insert(*at);
      }
      CHECK(shifted.size() == eligible);
      // From a degree without an Alto one can still leave, and the arrows skip those on the way.
      for (int key : {cellui::Key::Left, cellui::Key::Right, cellui::Key::Up, cellui::Key::Down}) {
        for (uint32_t from = 0; from < degrees.size(); from++) {
          f.graph->setCursor(from);
          f.press(key, cellui::kModShift);
          const auto at = f.graph->cursor();
          CHECK(at.has_value());
          if (at && *at != from) CHECK(degrees[*at].alto.has_value());
        }
      }
    });
  }
}

// Holding Shift shows which degrees are destinations: nothing moves, and letting it go shows them all again.
TEST(degree_graph_shift_filters_and_moves_nothing) {
  GraphFixture f;
  auto & song = f.controller->getSong();
  const chords::ScaleChords scale(Scale::OTONAL, song.getTuning(), song.getKey());
  const auto degrees = chords::degreesOf(scale);
  f.open([&] {
    f.graph->setCursor(0u);
    const auto places = placesOf(*f.graph, degrees.size());
    CHECK(f.text().find("their Tenors") != std::string::npos);
    f.hold(cellui::Key::LeftShift, cellui::kModShift);
    CHECK(f.text().find("those with an Alto") != std::string::npos);
    CHECK(placesOf(*f.graph, degrees.size()) == places);
    CHECK(f.graph->cursor() == 0u && f.on == 0);
    // Only degrees with an Alto are listed as where the one at the cursor leads.
    for (auto & degree : degrees) {
      if (!degree.alto) CHECK(f.text().find("to " + scale.noteName(degree.ratio) + " ") == std::string::npos);
    }
    f.lift(cellui::Key::LeftShift);
    CHECK(f.text().find("their Tenors") != std::string::npos);
    CHECK(placesOf(*f.graph, degrees.size()) == places);
  });
}

// A degree with only a Tenor refuses Shift: nothing sounds, nothing is said to, and the alternative chord is not taken for one.
TEST(degree_graph_a_degree_without_an_alto_is_no_destination_with_shift) {
  GraphFixtureOn<TerminalHost> f(Scale::DIAMOND);
  auto & song = f.controller->getSong();
  const chords::ScaleChords scale(Scale::DIAMOND, song.getTuning(), song.getKey());
  const auto degrees = chords::degreesOf(scale);
  uint32_t lone = 0;
  while (lone < degrees.size() && scale.noteName(degrees[lone].ratio) != "D♯") lone++;
  f.open([&] {
    f.graph->setCursor(lone);
    f.press(cellui::Key::Enter, cellui::kModShift);
    f.count();
    CHECK(f.on == 0 && !f.played("D♯") && f.text().find("D♯ 7/6 has no Alto") != std::string::npos);
    f.press(cellui::Key::Enter);
    f.count();
    CHECK(f.on == 2 && f.played("D♯ harmonic fifth"));
    f.rest();
    // A click with Shift leaves the cursor where it was.
    f.graph->setCursor(0u);
    const auto cell = f.graph->cellOf(lone);
    CHECK(cell.has_value());
    if (!cell) return;
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1, cellui::kModShift);
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1, cellui::kModShift, cellui::Input::Kind::RELEASE);
    f.ui->step();
    f.count();
    CHECK(f.on == 0 && f.graph->cursor() == 0u);
    // A key with Shift sounds its note alone, and the graph says no more than that.
    f.hold('R', cellui::kModShift); // F, which has an Alto
    const auto at = f.graph->cursor();
    f.lift('R', cellui::kModShift);
    f.hold('W', cellui::kModShift);
    CHECK(f.on == 1 && f.graph->cursor() == at);
    CHECK(f.played("D♯") && !f.played("D♯ harmonic fifth"));
  });
}

TEST(degree_graph_note_keys_play_the_tenor_and_with_shift_the_alto_of_one_degree) {
  GraphFixture f;
  f.open([&] {
    f.hold('q');
    const auto node = f.graph->cursor();
    CHECK(f.played("C harmonic fifth, C G"));
    CHECK(f.on == 3 && f.off == 0); // the Tenor and its closing note
    f.rest();
    CHECK(f.on == 0 && f.off == 0);
    f.key('q', cellui::Input::Kind::REPEAT);
    CHECK(f.on == 0 && f.off == 0);
    f.lift('q');
    CHECK(f.off == 3 && f.sounding.empty());
    f.hold('q', cellui::kModShift);
    CHECK(f.graph->cursor() == node);
    CHECK(f.played("C harmonic seventh, C E G A♯↑"));
    CHECK(f.on == 5);
    f.lift('q', cellui::kModShift);
    CHECK(f.sounding.empty());
    CHECK(f.label().rfind("C 1/1", 0) == 0); // the degree has one name, whatever sounds
  });
}

TEST(degree_graph_shift_after_a_held_key_plays_the_register_above) {
  GraphFixture f;
  f.open([&] {
    f.hold('q');
    f.hold(cellui::Key::LeftShift, cellui::kModShift);
    CHECK(f.played("C harmonic seventh, C E G A♯↑") && f.on == 5 && f.sounding.size() == 5);
    f.lift(cellui::Key::LeftShift);
    CHECK(f.sounding.size() == 3);
    f.lift('q');
    CHECK(f.sounding.empty());
    f.hold('z');
    f.hold(cellui::Key::LeftShift, cellui::kModShift);
    CHECK(f.played("C harmonic fifth") && f.sounding.size() == 4);
    f.lift('z', cellui::kModShift);
    CHECK(f.sounding.empty());
  });
}

TEST(degree_graph_bass_keys_play_the_bass_and_with_shift_its_tenor) {
  GraphFixture f;
  f.open([&] {
    f.hold('q');
    const auto node = f.graph->cursor();
    f.lift('q');
    f.graph->setCursor(std::nullopt);
    f.hold('z');
    CHECK(f.graph->cursor() == node && f.played("C") && !f.played("C harmonic"));
    CHECK(f.on == 1);
    f.lift('z');
    CHECK(f.off == 1 && f.sounding.empty());
    f.hold('z', cellui::kModShift);
    CHECK(f.graph->cursor() == node && f.played("C harmonic fifth"));
    CHECK(f.on == 3);
    f.lift('z', cellui::kModShift);
    CHECK(f.sounding.empty());
    // Under a held chord the bass leaves the cursor with the chord.
    f.hold('t', cellui::kModShift);
    const auto chord = f.graph->cursor();
    f.hold('z');
    CHECK(f.graph->cursor() == chord && f.on == 1);
    f.lift('z');
    f.lift('t', cellui::kModShift);
    CHECK(f.sounding.empty());
  });
}

TEST(degree_graph_note_keys_hammer_on_and_off) {
  for (int first : {int{'q'}, int{'z'}}) {
    GraphFixture f;
    const int second = first == 'q' ? int{'t'} : int{'b'};
    f.open([&] {
      f.hold(first);
      const auto from = f.graph->cursor();
      const auto size = f.sounding.size();
      f.hold(second);
      CHECK(f.glides > 0 && f.on == 0);
      CHECK(f.graph->cursor() != from);
      f.lift(second);
      CHECK(f.glides > 0);
      CHECK(f.graph->cursor() == from);
      CHECK(f.sounding.size() == size);
      f.lift(first);
      CHECK(f.sounding.empty());
      // Letting the earlier key go changes nothing that is heard.
      f.hold(first);
      f.hold(second);
      const auto to = f.graph->cursor();
      f.lift(first);
      CHECK(f.glides == 0 && f.on == 0 && f.off == 0 && f.graph->cursor() == to);
      f.lift(second);
      CHECK(f.sounding.empty());
    });
  }
}

TEST(degree_graph_button_takes_over_from_the_keys) {
  GraphFixtureOn<TerminalHost> f;
  f.open([&] {
    f.hold('z');
    f.hold('r');
    const auto cell = f.graph->cellOf(*f.graph->cursor());
    CHECK(cell.has_value());
    if (!cell) return;
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1);
    f.ui->step();
    f.settle();
    CHECK(f.sounding.size() == 2);
    f.lift('r');
    f.lift('z');
    CHECK(f.off == 0 && f.sounding.size() == 2);
    f.terminal.pushMouse(cell->first, cell->second, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    f.settle();
    CHECK(f.sounding.empty());
  });
}

TEST(degree_graph_note_key_without_releases_sounds_for_a_moment) {
  for (int key : {int{'q'}, int{'z'}}) {
    GraphFixture f;
    f.open([&] {
      f.press(key);
      f.settle();
      CHECK(f.on >= 1 && f.off == 0);
      f.rest();
      CHECK(f.sounding.empty());
      // The next key is no hammer-on: it replaces the one still ringing.
      f.press(key);
      f.press('t');
      f.settle();
      CHECK(f.glides == 0);
      f.rest();
      CHECK(f.sounding.empty());
    });
  }
}

TEST(degree_graph_plays_a_lone_instrument_track_as_it_plays_a_group) {
  GraphFixture f;
  f.press(cellui::Key::Left, kModCtrl); // the percussion track
  f.press(cellui::Key::Left, kModCtrl); // the fresh song's piano
  CHECK(f.controller->getSong().getCurrentTrackId() == f.track_id);
  f.open([&] {
    f.hold('q');
    CHECK(f.on == 3);
    f.lift('q');
    CHECK(f.sounding.empty());
  });
}

TEST(degree_graph_closing_leaves_nothing_sounding_and_writes_nothing) {
  for (bool releases : {true, false}) {
    GraphFixture f;
    f.open([&] {
      const auto kind = releases ? cellui::Input::Kind::PRESS : cellui::Input::Kind::UNKNOWN;
      for (int key : {int{'z'}, int{'q'}, int{'t'}}) f.key(key, kind);
      CHECK(!f.sounding.empty());
      f.press(cellui::Key::Escape);
      f.settleEscape();
    });
    f.count();
    CHECK(f.sounding.empty());
    CHECK(f.blank(0));
  }
}

// What a move plays goes to the track of its register, at that track's own columns.
TEST(degree_graph_plays_each_register_on_its_own_track) {
  GraphFixture f;
  const int tenor = partWith(f, 'T'), alto = partWith(f, 'A');
  CHECK(tenor != alto);
  auto cells = [&] {
    std::set<std::pair<int, int>> out;
    for (auto & note : f.struck) out.emplace(note[0], note[1]);
    return out;
  };
  using Columns = std::set<std::pair<int, int>>;
  f.open([&] {
    f.graph->setCursor(0u);
    f.press(cellui::Key::Enter);
    f.count();
    CHECK(f.on == 2 && cells() == Columns({{tenor, 0}, {tenor, 1}}));
    f.press(cellui::Key::Enter, cellui::kModShift);
    f.count();
    CHECK(f.on == 4 && cells() == Columns({{alto, 0}, {alto, 1}, {alto, 2}, {alto, 3}}));
    f.rest();
    CHECK(f.sounding.empty());
  });
}

// The voices of a move go on from what was heard last, whichever way it was played; after a lone bass they start anew.
TEST(degree_graph_moves_go_on_from_what_the_keys_played) {
  for (bool bass : {false, true}) {
    for (bool shifted : {false, true}) {
      GraphFixture f;
      auto & song = f.controller->getSong();
      const int key = std::max<int>(song.getKey(), 0), middle = 5 * 53;
      const chords::ScaleChords scale(Scale::OTONAL, song.getTuning(), song.getKey());
      const auto degrees = chords::degreesOf(scale);
      f.open([&] {
        // Something else first, which must be forgotten.
        f.graph->setCursor(3u);
        f.press(cellui::Key::Enter);
        f.rest();
        const unsigned mods = shifted && !bass ? cellui::kModShift : 0u;
        f.hold(bass ? 'z' : 'q', mods);
        std::vector<int> values;
        for (auto & note : f.struck) values.push_back(note[2]);
        std::sort(values.begin(), values.end());
        f.lift(bass ? 'z' : 'q', mods);
        const auto from = f.graph->cursor();
        CHECK(from == 0u);
        const auto & alto = degrees[0].alto;
        CHECK(alto.has_value());
        const chords::RootedChord * before = bass ? nullptr : shifted && alto ? &*alto
                                                                              : &degrees[0].tenor;
        if (before)
          values.resize(before->notes.size()); // less the closing note
        else
          values.clear();
        f.graph->setCursor(8u);
        f.count();
        f.press(cellui::Key::Enter);
        f.count();
        std::vector<int> heard;
        for (auto & note : f.struck) heard.push_back(note[2]);
        CHECK(heard == chords::voicedAfter(scale, before, values, degrees[8].tenor, middle, key));
      });
    }
  }
}

// 0 plays its note; with Ctrl it still brings the whole graph back.
TEST(degree_graph_zero_plays_and_with_ctrl_shows_the_whole_graph) {
  GraphFixture f;
  f.open([&] {
    auto cells = [&] {
      std::vector<std::pair<int, int>> out;
      for (std::size_t i = 0; i < 16; i++) {
        const auto cell = f.graph->cellOf(i);
        out.push_back(cell.value_or(std::pair(-1, -1)));
      }
      return out;
    };
    const auto whole = cells();
    f.press('0');
    f.count();
    CHECK(f.label().rfind("D 9/8", 0) == 0 && f.on > 0);
    CHECK(cells() == whole);
    for (int i = 0; i < 6; i++) f.pushStamped('+', cellui::kModCtrl, cellui::Input::Kind::UNKNOWN);
    f.ui->step();
    CHECK(cells() != whole);
    f.count();
    f.pushStamped('0', cellui::kModCtrl, cellui::Input::Kind::UNKNOWN);
    f.ui->step();
    CHECK(cells() == whole);
    f.count();
    CHECK(f.on == 0);
  });
}

TEST(degree_graph_brings_a_keys_degree_into_a_zoomed_view) {
  GraphFixture f;
  f.open([&] {
    for (int i = 0; i < 12; i++) {
      f.pushStamped('+', cellui::kModCtrl, cellui::Input::Kind::UNKNOWN);
      f.ui->step();
    }
    int out_of_view = 0;
    for (char key : std::string("qwertyuiop1234567890")) {
      const auto before = f.graph->cursor();
      f.press(key);
      const auto at = f.graph->cursor();
      if (!at) continue;
      CHECK(f.graph->cellOf(*at).has_value());
      // Another of the degrees is now out of view, or the zoom did nothing.
      if (before && *before != *at) out_of_view += !f.graph->cellOf(*before).has_value();
    }
    CHECK(out_of_view > 0);
  });
}

TEST(chord_audition_keeps_the_explicit_ratio_on_a_shared_key) {
  StackFixture f(2);
  auto & song = f.controller->getSong();
  song.setScale(Scale::OTONAL);
  const Ratio alternate{28, 15};
  const std::size_t ratio = ratioIndex(alternate);
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) queue.pop();
  int note = kC + alternate.steps(53);
  CHECK(f.controller->chordPlayer().soundChord(f.stack_id, chords::Register::ALTO, {{note, ratio}}));
  int struck = 0;
  while (queue.hasEvents()) {
    auto event = queue.pop();
    if (event->getType() != PlaybackControlEvent::PLAY_NOTE) continue;
    ++struck;
    CHECK(event->getParameter3() == note);
    CHECK(event->getTuningCorrection().has_value());
    CHECK_NEAR(event->getTuningCorrection().value_or(0.0), alternate.correctionCents(53), 1e-9);
  }
  CHECK(struck == 1);
}

namespace {
// The correction the notes of a pattern on a step above C are written with, each once.
std::set<std::string> correctionsAt(const Song & song, int track_id, int step) {
  std::set<std::string> out;
  auto add = [&](const std::vector<Note> & notes) {
    for (auto & note : notes) {
      if (note.isNoteOn() && ((note.getValue() - kC) % 53 + 53) % 53 == step) out.emplace(note.getFx());
    }
  };
  for (int row = 0; row < 4; row++) add(song.getArrangement()->getNotes(row, track_id));
  return out;
}
} // namespace

// Two ratios on a key: the key by itself is the scale's own note, a chord with a supporting note there is written with that one.
TEST(a_chord_is_written_with_its_supporting_note_on_the_key_of_a_root) {
  struct Case {
    Scale scale;
    std::string anchor;
    std::string chord;
    bool preferred; // else the palette's second
    int step;       // the shared key
    Ratio supporting;
    std::string native; // the scale's own root there
    Ratio native_ratio;
  };
  for (auto & c : {Case{Scale::OTONAL, "D♭↓", "D♭↓ harmonic seventh", true, 22, {75, 56}, "F", {4, 3}},
                   Case{Scale::UTONAL, "B", "B subharmonic seventh", true, 31, {112, 75}, "G", {3, 2}},
                   Case{Scale::OTONAL, "B", "B harmonic seventh", false, 12, {75, 64}, "D♯", {7, 6}},
                   Case{Scale::UTONAL, "D♭↓", "D♭↓ subharmonic seventh", false, 41, {128, 75}, "B𝄫", {12, 7}},
                   // These two are 2401/2400 from the root on their key, on the same side.
                   Case{Scale::OTONAL, "D𝄪", "D𝄪 harmonic seventh", false, 5, {343, 320}, "D♭↓", {15, 14}},
                   Case{Scale::UTONAL, "A♭↑", "A♭↑ subharmonic seventh", false, 48, {640, 343}, "B", {28, 15}}}) {
    ChordFixture chord(c.scale);
    chord.group();
    const int key = keyFor(c.anchor.c_str(), c.scale);
    chord.down(key);
    chord.wait();
    chord.up(key);
    auto written = [&] { return correctionsAt(chord.controller->getSong(), chord.track_id, c.step); };
    if (c.preferred) CHECK(written() == (std::set<std::string>{fxOf(c.supporting)}));
    chord.meta('/');
    if (!c.preferred) chord.press(cellui::Key::Down);
    CHECK(chord.shows(c.chord.c_str()));
    chord.press(cellui::Key::Enter);
    CHECK(written() == (std::set<std::string>{fxOf(c.supporting)}));

    ChordFixture note(c.scale);
    const int own = keyFor(c.native.c_str(), c.scale);
    note.down(own);
    note.up(own);
    CHECK(correctionsAt(note.controller->getSong(), note.track_id, c.step) == (std::set<std::string>{fxOf(c.native_ratio)}));
  }
}

// The Tenor of otonal D♭↓ (15/14) ends on the supporting note 45/28, on the key of the utonal root 8/5: chosen, played, moved, saved and undone it stays that note until tuning is asked for.
TEST(a_tenor_with_a_supporting_note_keeps_its_ratio_through_everything_done_to_it) {
  const Ratio root{15, 14}, fifth{45, 28};
  ChordFixture f;
  f.group();
  auto & song = f.controller->getSong();
  const int key = keyFor("D♭↓");
  f.downPlain(static_cast<char>(key));
  f.wait();
  f.upPlain(static_cast<char>(key));
  f.meta('/');
  CHECK(f.shows("D♭↓ harmonic fifth"));
  f.press(cellui::Key::Enter);
  auto notes = [&] {
    std::vector<std::pair<int, std::string>> out;
    for (auto & note : f.leafNotes(0)) {
      if (note.isNoteOn()) out.emplace_back(note.getValue(), std::string(note.getFx()));
    }
    return out;
  };
  const auto written = notes();
  // The root and its fifth in the Tenor's octave, and the closing root.
  CHECK(written == (std::vector<std::pair<int, std::string>>{{kC - 53 + 5, fxOf(root)}, {kC - 53 + 36, fxOf(fifth)}, {kC + 5, fxOf(root)}}));
  auto moved = [&](int steps) {
    auto out = written;
    for (auto & note : out) note.first += steps;
    return out;
  };
  // What playback adds up, the key and the correction, is each ratio above the tonic; the two are a pure fifth apart.
  std::vector<double> cents;
  for (auto & note : f.leafNotes(0)) {
    if (note.isNoteOn()) cents.push_back((note.getValue() - kC) * 1200.0 / 53 + note.getTuningCorrectionCents());
  }
  CHECK(cents.size() == 3);
  if (cents.size() == 3) {
    CHECK_NEAR(cents[0], 1200 * std::log2(15.0 / 14) - 1200, 1.0 / 32 + 1e-6);
    CHECK_NEAR(cents[1], 1200 * std::log2(45.0 / 28) - 1200, 1.0 / 32 + 1e-6);
    CHECK_NEAR(cents[1] - cents[0], 1200 * std::log2(3.0 / 2), 1.0 / 16 + 1e-6);
  }
  // Up and down a region, past the degrees with a like correction.
  f.press(cellui::Key::Up);
  f.execute("transpose-region-up");
  f.execute("undo");
  CHECK(notes() == written);
  f.execute("mark-whole-buffer");
  const auto key_before = song.getKey();
  for (int i = 1; i <= 25; i++) f.execute("transpose-region-up");
  CHECK(notes() == moved(25));
  CHECK(song.getKey() - key_before == 25 || song.getKey() == key_before);
  for (int i = 1; i <= 25; i++) f.execute("transpose-region-down");
  CHECK(notes() == written && song.getKey() == key_before);
  f.execute("undo");
  CHECK(notes() == moved(1));
  f.execute("undo-redo");
  CHECK(notes() == written);
  // Another scale or key leaves it.
  {
    Song::Edit edit(song, "test scale");
    song.setScale(Scale::UTONAL);
    song.setKey(9);
  }
  CHECK(notes() == written);
  {
    Song::Edit edit(song, "test scale");
    song.setScale(Scale::OTONAL);
    song.setKey(key_before);
  }
  // An apply finds both notes at ratios of the gamut.
  applyJustIntonationToSong(song, SongScope::ARRANGEMENT);
  CHECK(notes() == written);
  const auto path = (std::filesystem::temp_directory_path() / "synth_supporting_tenor.xml").string();
  CHECK(f.controller->saveSongAs(path));
  UIFixture loaded(path, UI::View::ARRANGEMENT);
  std::filesystem::remove(path);
  auto & again = loaded.controller->getSong();
  std::vector<std::pair<int, std::string>> read;
  for (auto id : again.getPlayableTrackIds()) {
    for (auto & note : again.getArrangement()->getNotes(0, id)) {
      if (note.isNoteOn()) read.emplace_back(note.getValue(), std::string(note.getFx()));
    }
  }
  CHECK(read == written);
  // The palette knows it again by its corrections.
  f.press(cellui::Key::Home);
  f.execute("chord-palette");
  CHECK(f.shows("D♭↓ harmonic fifth"));
}

// The sevenths that end on the reciprocal pair, whose thirds share a key with two other ratios each and lie 2401/2400 from one of them:
// played, written, recorded, moved and saved they stay at the exact ratios.
TEST(the_reciprocal_pairs_chords_keep_their_ratios_through_everything_done_to_them) {
  struct Case {
    Scale scale;
    const char * root;
    std::vector<std::pair<int, Ratio>> notes; // from middle C: root, third, fifth, seventh, closing note
  };
  const std::vector<Case> cases = {
      {Scale::OTONAL, "D𝄪", {{16, {49, 40}}, {-2, {49, 25}}, {-15, {49, 30}}, {-27, {7, 5}}, {69, {49, 40}}}},
      {Scale::UTONAL, "A♭↑", {{37, {80, 49}}, {55, {50, 49}}, {68, {60, 49}}, {80, {10, 7}}, {90, {80, 49}}}},
  };
  using Notes = std::vector<std::pair<int, std::string>>;
  for (auto & c : cases) {
    Notes expected;
    for (auto & [value, ratio] : c.notes) expected.emplace_back(value, fxOf(ratio));
    const char key = static_cast<char>(keyFor(c.root, c.scale));
    for (auto writing : {Writing::STOPPED, Writing::TRANSPORT, Writing::TAKE}) {
      RegisterFixture f(writing, c.scale);
      f.fill({});
      f.events(PlaybackControlEvent::PLAY_NOTE);
      f.pushShifted(ChordFixture::shiftedDigit(key), key, cellui::Input::Kind::PRESS);
      for (int i = 0; i < 5; i++) f.advance(std::chrono::milliseconds(10));
      auto & events = f.controller->getPlaybackEventQueue();
      std::set<std::pair<int, std::string>> played;
      while (events.hasEvents()) {
        auto popped = events.pop();
        auto * event = dynamic_cast<PlaybackControlEvent *>(popped.get());
        if (!event || event->getType() != PlaybackControlEvent::PLAY_NOTE) continue;
        Note note(event->getParameter3(), 100);
        if (event->getTuningCorrection()) note.setTuningCorrection(*event->getTuningCorrection());
        played.emplace(event->getParameter3() - kC, std::string(note.getFx()));
      }
      CHECK(played == (std::set<std::pair<int, std::string>>(expected.begin(), expected.end())));
      const auto cells = f.cells();
      CHECK(cells.size() == 8 && Notes(cells.begin() + 3, cells.end()) == expected);
      f.pushShifted(ChordFixture::shiftedDigit(key), key, cellui::Input::Kind::RELEASE);
    }
    ChordFixture f(c.scale);
    f.group();
    auto & song = f.controller->getSong();
    f.down(key);
    f.wait();
    f.up(key);
    auto moved = [&](int steps) {
      auto out = expected;
      for (auto & note : out) note.first += kC + steps;
      return out;
    };
    auto notesOf = [](Song & from) {
      Notes out;
      for (auto id : from.getPlayableTrackIds()) {
        for (auto & note : from.getArrangement()->getNotes(0, id)) {
          if (note.isNoteOn()) out.emplace_back(note.getValue(), std::string(note.getFx()));
        }
      }
      return out;
    };
    CHECK(notesOf(song) == moved(0));
    applyJustIntonationToSong(song, SongScope::ARRANGEMENT);
    CHECK(notesOf(song) == moved(0));
    f.execute("mark-whole-buffer");
    for (int i = 1; i <= 7; i++) f.execute("transpose-region-up");
    CHECK(notesOf(song) == moved(7));
    applyJustIntonationToSong(song, SongScope::ARRANGEMENT); // in the key moved with the notes
    CHECK(song.getKey() != 7 || notesOf(song) == moved(7));
    const auto path = (std::filesystem::temp_directory_path() / "synth_reciprocal_pair.xml").string();
    CHECK(f.controller->saveSongAs(path));
    UIFixture loaded(path, UI::View::ARRANGEMENT);
    std::filesystem::remove(path);
    CHECK(notesOf(loaded.controller->getSong()) == moved(7));
  }
}

// The harmonic seventh of utonal A𝄫 in an otonal song: recorded, saved and tuned, its corrections stay. The palette knows the chord
// again.
TEST(a_chord_of_the_other_scale_keeps_its_corrections_and_is_known_again) {
  const std::vector<Ratio> ratios = {{32, 21}, {40, 21}, {8, 7}, {4, 3}}; // root, third, fifth, seventh
  for (auto tuning : {Tuning::EDO31, Tuning::EDO53}) {
    const int edo = edoStepsFor(tuning);
    std::set<std::string> expected;
    for (auto ratio : ratios) expected.insert(fxOf(ratio, edo));
    {
      StackFixture f(4, false, Scale::OTONAL, false);
      auto & song = f.controller->getSong();
      convertSongTuning(song, tuning); // the key too
      f.ui->step();
      f.controller->armTrack(f.stack_id);
      for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
      auto & player = f.controller->chordPlayer();
      player.press(1, f.stack_id, 0, 5 * edo + ratios[0].steps(edo), ratioIndex(ratios[0]), true, false, true);
      for (int i = 0; i < 40; i++) f.advance(std::chrono::milliseconds(20));
      player.release(1);
      std::set<std::string> recorded;
      for (auto id : f.parts) {
        for (auto clip : song.getClips(id)) {
          for (const auto & [row, notes] : clip.getLeafPattern().getNotesByRow()) {
            for (const auto & note : notes) {
              if (note.isNoteOn()) recorded.emplace(note.getFx());
            }
          }
        }
      }
      CHECK(recorded == expected);
    }
    ChordFixture f(Scale::UTONAL);
    auto & song = f.controller->getSong();
    convertSongTuning(song, tuning); // the key too
    f.group();
    f.down('5');
    f.wait();
    f.up('5');
    const std::string name = chords::ScaleChords(Scale::UTONAL, tuning, song.getKey()).noteName(ratioIndex(ratios[0])) + " harmonic seventh";
    CHECK(f.shows(name.c_str()));
    {
      Song::Edit edit(song, "test scale");
      song.setScale(Scale::OTONAL);
    }
    auto notesOf = [](Song & from) {
      std::vector<std::pair<int, std::string>> out;
      for (auto id : from.getPlayableTrackIds()) {
        for (auto & note : from.getArrangement()->getNotes(0, id)) {
          if (note.isNoteOn()) out.emplace_back(note.getValue(), std::string(note.getFx()));
        }
      }
      return out;
    };
    const auto written = notesOf(song);
    std::set<std::string> corrections;
    for (auto & [value, fx] : written) corrections.insert(fx);
    CHECK(written.size() == 5 && corrections == expected);
    applyJustIntonationToSong(song, SongScope::ARRANGEMENT);
    CHECK(notesOf(song) == written);
    const auto path = (std::filesystem::temp_directory_path() / "synth_other_scale_chord.xml").string();
    CHECK(f.controller->saveSongAs(path));
    UIFixture loaded(path, UI::View::ARRANGEMENT);
    std::filesystem::remove(path);
    CHECK(notesOf(loaded.controller->getSong()) == written);
    f.press(cellui::Key::Home);
    f.press(cellui::Key::Up);
    f.execute("chord-palette");
    CHECK(f.shows((name + " (utonal)").c_str()));
    f.press(cellui::Key::Enter);
    CHECK(notesOf(song) == written);
  }
}

// On the Tenor's columns the palette has the note's power chords, on the Alto's no power chord.
TEST(the_palette_offers_each_register_its_own_chords) {
  ChordFixture f;
  f.group();
  const char both = static_cast<char>(keyFor("F𝄪")); // a power chord each way
  f.downPlain(both);
  f.wait();
  f.upPlain(both);
  const auto tenor = f.row(0);
  f.meta('/');
  CHECK(f.shows("F𝄪 subharmonic fifth"));
  CHECK(!f.shows("triad") && !f.shows("seventh"));
  CHECK(f.row(0) == tenor);  // the closing note included
  f.execute("widen-cursor"); // a Tenor is two notes
  CHECK(f.row(0) == tenor && !f.shows("triad"));
  f.press(cellui::Key::Down);
  CHECK(f.shows("F𝄪 harmonic fifth"));
  CHECK(f.alto(0) == V{} || trimmed(f.alto(0)).size() <= 1); // nothing but a closing note in the Alto
  f.press(cellui::Key::Enter);

  // With Shift the diamond's D♯ has no Alto: its note is alone, and the palette has the alternatives.
  ChordFixture g(Scale::DIAMOND);
  g.group();
  g.down('w');
  g.wait();
  g.up('w');
  CHECK(trimmed(g.alto(0)).size() == 1);
  g.meta('/');
  CHECK(!g.shows("D♯ harmonic fifth"));
  CHECK(g.shows("from D♯"));
  CHECK(trimmed(g.triad(0)).size() == 3);
  g.execute("narrow-cursor");
  g.execute("narrow-cursor");
  g.execute("narrow-cursor");
  CHECK(g.shows("Chord: 3 notes")); // no smaller in the Alto
  g.ctrl('g');
  CHECK(trimmed(g.alto(0)).size() == 1);
}

// Held on a group during a take, the chord sounds and is recorded with its supporting note's own ratio, on the key of a root.
TEST(a_take_records_the_ratio_of_a_supporting_note) {
  StackFixture f(2, false, Scale::OTONAL, false);
  f.controller->armTrack(f.stack_id);
  for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
  auto & song = f.controller->getSong();
  auto & queue = f.controller->getPlaybackEventQueue();
  while (queue.hasEvents()) queue.pop();
  const auto anchor = chords::ScaleChords(Scale::OTONAL, Tuning::EDO53, song.getKey()).noteAt(kC + 5); // D♭↓, whose third is 75/56
  auto & player = f.controller->chordPlayer();
  player.press(1, f.stack_id, 0, kC + 5, anchor, true, false, true);
  std::set<std::string> played;
  for (int i = 0; i < 100; i++) {
    f.advance(std::chrono::milliseconds(20));
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (event->getType() != PlaybackControlEvent::PLAY_NOTE || (event->getParameter3() - kC + 106) % 53 != 22) continue;
      Note note(event->getParameter3(), 100);
      if (event->getTuningCorrection()) note.setTuningCorrection(*event->getTuningCorrection());
      played.emplace(note.getFx());
    }
  }
  player.release(1);
  CHECK(played == (std::set<std::string>{fxOf(Ratio{75, 56})}));
  std::set<std::string> recorded;
  for (auto id : f.parts) {
    for (auto clip : song.getClips(id)) {
      for (const auto & [row, notes] : clip.getLeafPattern().getNotesByRow()) {
        for (const auto & note : notes) {
          if (note.isNoteOn() && (note.getValue() - kC + 106) % 53 == 22) recorded.emplace(note.getFx());
        }
      }
    }
  }
  CHECK(recorded == (std::set<std::string>{fxOf(Ratio{75, 56})}));
}

// A pad on a root that only the other scale has records that scale's chord, and the song keeps its own.
TEST(a_take_records_the_chord_of_a_pad_on_a_root_of_the_other_scale) {
  StackFixture f(2, false, Scale::OTONAL, false);
  Pads pads(f);
  f.controller->armTrack(f.stack_id);
  for (auto id : f.parts) f.controller->armClipTrackRecording(id, 0, f.parts);
  auto & song = f.controller->getSong();
  pads.pad(LaunchpadPadEvent::PRESS, 100, 6, 2); // E𝄫 8/7, ten steps above the tonic
  for (int i = 0; i < 100; i++) f.advance(std::chrono::milliseconds(20));
  pads.pad(LaunchpadPadEvent::RELEASE, 0, 6, 2);
  std::set<std::pair<int, std::string>> recorded, expected;
  for (auto id : f.parts) {
    for (auto clip : song.getClips(id)) {
      for (const auto & [row, notes] : clip.getLeafPattern().getNotesByRow()) {
        for (const auto & note : notes) {
          if (note.isNoteOn()) recorded.emplace((note.getValue() - kC + 530) % 53, note.getFx());
        }
      }
    }
  }
  for (auto ratio : {Ratio{8, 7}, Ratio{32, 21}}) expected.emplace(ratio.steps(53), fxOf(ratio));
  CHECK(recorded == expected);
  CHECK(song.getScale() == Scale::OTONAL);
}

// A pad has one sensor: what it reads just after the strike is the strike.
TEST(pad_pressure_is_what_is_added_above_the_strike) {
  PressureFloor hard(100);
  for (int i = 0; i < 20; i++) CHECK(hard.feed(100) == 0);
  int pushed = 0;
  for (int i = 0; i < 20; i++) pushed = hard.feed(127);
  CHECK(pushed == 127);
  // Easing off lowers the floor, so pushing again from there counts from it.
  int eased = 127;
  for (int i = 0; i < 40; i++) eased = hard.feed(60);
  CHECK(eased == 0);
  for (int i = 0; i < 40; i++) pushed = hard.feed(100);
  CHECK(pushed > 70 && pushed < 80); // 40 of the 67 above the floor

  PressureFloor at_the_top(127);
  for (int i = 0; i < 20; i++) CHECK(at_the_top.feed(127) == 0);
}

// Every note of a chord is with the audio thread when its key has been handled, marked as one and each with its own delay:
// no later frame of the UI, however slow, has a part of it to send.
TEST(a_chord_goes_to_the_audio_thread_whole_whichever_way_it_is_played) {
  for (int way = 0; way < 4; way++) {
    StackFixture f(2);
    auto & player = f.controller->chordPlayer();
    auto & queue = f.controller->getPlaybackEventQueue();
    if (way != 3) CHECK(player.listenOn(f.stack_id, nullptr)); // as the degree graph does
    while (queue.hasEvents()) queue.pop();
    if (way == 0) player.soundChord(f.stack_id, chords::Register::ALTO, {{kC, 0}, {kC + 17, ratioIndex({5, 4})}, {kC + 31, ratioIndex({3, 2})}});
    if (way == 1) player.press('q', f.stack_id, 0, kC, 0, true);
    if (way == 2) player.press('z', f.stack_id, 0, kC, 0, true, true, true);
    if (way == 3) f.downPlain('q');
    std::vector<double> delays;
    bool more = false, joined = true;
    while (queue.hasEvents()) {
      const auto event = queue.pop();
      if (event->getType() == PlaybackControlEvent::PLAY_NOTE) {
        if (!delays.empty()) joined = joined && more;
        delays.push_back(event->getStartDelay());
      }
      more = event->moreFollows();
    }
    CHECK(delays.size() >= 2);
    CHECK(joined && !more);
    CHECK(std::is_sorted(delays.begin(), delays.end()));
    if (way == 0) CHECK(delays == std::vector<double>(3, 0.0));
    if (way != 0) CHECK(delays.back() > 0.0 && delays.back() < 0.05);
    for (int i = 0; i < 10; i++) f.advance(std::chrono::milliseconds(20));
    while (queue.hasEvents()) CHECK(queue.pop()->getType() != PlaybackControlEvent::PLAY_NOTE);
  }
}

namespace {
// A track's clip, 16 rows with a G at row 4, chosen in the pattern editor of Live View, beside the degree graph.
struct DegreeGraphFixture : ChordFixture {
  explicit DegreeGraphFixture(bool armed) : ChordFixture(Scale::OTONAL, {}, armed) {
    group();
    const int group_id = controller->getSong().getCurrentTrackId();
    {
      auto & song = controller->getSong();
      Song::Edit edit(song, "clip");
      auto clip = song.ensureClipAt(track_id, 0);
      clip.setId(song.generateUniqueClipId());
      clip.setLength(16);
      clip.setLooping(true);
      Note note(kC - 53 + G, 100);
      note.setTuningCorrection(Ratio(3, 2).correctionCents(53));
      clip.getLeafPattern().setNote(4, 0, note);
    }
    execute("live-view");
    resize(70, 220);
    controller->clip_selected.emit(track_id, 0);
    ui->step();
    controller->getSong().setCurrentTrackId(group_id); // its chord stack: the keys give chords
    ui->step();
    for (int i = 0; i < 6 && focused() != "pattern-editor"; i++) execute("other-window");
    CHECK(focused() == "pattern-editor");
  }
  std::string degree() {
    const auto parts = driver.parts(driver.find(cellui::Role::Graph, "Degrees"));
    return parts.empty() ? std::string() : parts.front().name;
  }
  bool hasNotes(int r) {
    for (auto & note : controller->getSong().getClips(track_id)[0].getLeafPattern().getNotes(r)) {
      if (note.isDefined()) return true;
    }
    return false;
  }
  void play(char key) {
    down(key);
    wait();
    up(key);
    wait();
  }
};
} // namespace

TEST(the_live_degree_graph_shows_the_chord_auditioned_while_stopped) {
  DegreeGraphFixture f(false);
  f.play('r');
  CHECK(f.controller->liveNotes().lastStruck().size() > 2);
  CHECK(f.degree() == "F");
  CHECK(!f.hasNotes(0));
  f.advance(std::chrono::seconds(3)); // it stays after the chord has ended
  CHECK(f.degree() == "F");
  f.play('q');
  CHECK(f.degree() == "C");
  for (int i = 0; i < 4; i++) f.press(cellui::Key::Down); // the song's position again: the G
  CHECK(f.degree() == "G");
}

// A chord of the other scale has a degree of its own in the graph, from when the song has it until it no longer does.
TEST(the_live_degree_graph_shows_a_chord_of_the_other_scale) {
  DegreeGraphFixture f(false);
  auto & song = f.controller->getSong();
  const chords::ScaleChords scale(song.getScale(), song.getTuning(), song.getKey());
  std::size_t root = 0;
  while (scale.contains(root) || !chords::isRoot(Scale::OTONAL, root)) root++;
  cellui::Graph * graph = nullptr;
  std::function<void(cellui::Widget *)> look = [&](cellui::Widget * widget) {
    if (auto found = dynamic_cast<cellui::Graph *>(widget)) graph = found;
    for (auto child : widget->children()) look(child);
  };
  look(f.ui.get());
  CHECK(graph != nullptr);
  if (!graph) return;
  const auto nodes = [&] { return graph->model()->topology()->nodeCount(); };
  const auto before = nodes();
  auto write = [&](bool on) {
    Song::Edit edit(song, "chord");
    int column = 0;
    const auto chord = chords::anchoredChords(Scale::OTONAL, root).front().notes;
    for (auto ratio : chord) {
      Note note(kC + scale.stepOf(ratio), 100);
      note.setTuningCorrection(gamut::kExtendedDiamond[ratio].ratio.correctionCents(53));
      song.getClips(f.track_id)[0].getLeafPattern().setNote(8, column++, on ? note : Note());
    }
  };
  write(true);
  f.ui->step();
  CHECK(nodes() == before + 1);
  for (int i = 0; i < 8; i++) f.press(cellui::Key::Down);
  CHECK(f.degree().find(scale.noteName(root)) == 0);
  for (int i = 0; i < 4; i++) f.press(cellui::Key::Up);
  CHECK(f.degree() == "G");
  write(false);
  f.ui->step();
  CHECK(nodes() == before);
  CHECK(f.degree() == "G");
}

TEST(the_live_degree_graph_shows_the_chord_written_on_an_armed_track) {
  DegreeGraphFixture f(true);
  for (int i = 0; i < 3; i++) f.press(cellui::Key::Down);
  f.play('r'); // the cursor steps on to the G below
  CHECK(f.hasNotes(3));
  CHECK(f.degree() == "F");
  f.advance(std::chrono::seconds(3));
  CHECK(f.degree() == "F");
  f.press(cellui::Key::Down);
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Down);
  CHECK(f.degree() == "F"); // the row it is written on
}

TEST(the_live_degree_graph_shows_a_written_chord_that_does_not_sound) {
  DegreeGraphFixture f(true);
  {
    auto & song = f.controller->getSong();
    Song::Edit edit(song, "monitor");
    for (int id : song.getPlayableTrackIds()) {
      song.editTrack(id, [](Track & track) {
        if (auto * leaf = dynamic_cast<LeafTrack *>(&track)) leaf->setMonitor(LeafTrack::Monitor::OFF);
      });
    }
  }
  f.play('r');
  CHECK(f.hasNotes(0));
  CHECK(f.degree() == "F");
}

TEST(the_live_degree_graph_leaves_the_auditioned_chord_when_the_transport_starts) {
  DegreeGraphFixture f(false);
  f.play('r');
  CHECK(f.degree() == "F");
  PlaybackInfo info;
  info.setIsPlaying(true);
  info.setTempo(120);
  LiveTrackInfo live;
  live.clip_index = 0;
  info.setLiveTracks({{f.track_id, live}});
  info.setLiveClock(5);
  f.controller->setPlaybackInfo(info);
  f.ui->step();
  CHECK(f.degree() == "G");
  f.play('q'); // played over the song: not part of it
  CHECK(f.degree() == "G");
}

// A comma arrow has its hue by itself and in a sharp or flat, the other accidentals the colour asked for, and nothing else one.
TEST(note_text_styles_arrows_and_plain_accidentals) {
  const ::StyleProvider styles;
  const cellui::Color ink(1, 2, 3);
  const auto colorOf = [&](const std::string & glyph, std::optional<cellui::Color> accidental) {
    const auto line = styledNoteText("A" + glyph + " 7/4", styles, accidental);
    CHECK(line.plain() == "A" + glyph + " 7/4");
    std::optional<cellui::Color> color;
    for (auto & span : line.spans) {
      if (span.text == glyph)
        color = span.color;
      else
        CHECK(!span.color);
    }
    return color;
  };
  for (auto up : {"↑", "\U0001D130", "\U0001D12C"}) CHECK(colorOf(up, ink) == styles.comma_up_color);
  for (auto down : {"↓", "\U0001D131", "\U0001D12D"}) CHECK(colorOf(down, ink) == styles.comma_down_color);
  for (auto plain : {"♯", "♭", "\U0001D12A", "\U0001D12B", "\U0001D132", "\U0001D133"}) {
    CHECK(colorOf(plain, ink) == ink);
    CHECK(!colorOf(plain, std::nullopt));
  }
}

// A press in the panel sounds the degree's Tenor while the button is down, with Shift its Alto, and the stopped song's
// cursor follows it, also after a chord written on an armed track.
TEST(the_live_degree_graph_plays_the_degree_pressed) {
  for (bool armed : {false, true}) {
    DegreeGraphFixture f(armed);
    cellui::Graph * graph = nullptr;
    std::function<void(cellui::Widget *)> look = [&](cellui::Widget * widget) {
      if (auto found = dynamic_cast<cellui::Graph *>(widget)) graph = found;
      for (auto child : widget->children()) look(child);
    };
    look(f.ui.get());
    CHECK(graph != nullptr);
    if (!graph) return;
    if (armed) f.play('r');
    for (int i = 0; i < 200; i++) f.advance(std::chrono::milliseconds(20)); // the graph finds its places
    auto & queue = f.controller->getPlaybackEventQueue();
    int on = 0, off = 0;
    const auto count = [&] {
      on = off = 0;
      while (queue.hasEvents()) {
        const auto type = queue.pop()->getType();
        on += type == PlaybackControlEvent::PLAY_NOTE;
        off += type == PlaybackControlEvent::STOP_NOTE;
      }
    };
    const auto version = f.controller->getSong().getVersion();
    const auto nodeNamed = [&](const std::string & name) {
      uint32_t node = 0;
      while (graph->model()->label(node) != name) node++;
      return node;
    };
    const auto mouse = [&](const std::string & name, unsigned mods, cellui::Input::Kind kind) {
      const auto cell = graph->cellOf(nodeNamed(name));
      CHECK(cell.has_value());
      if (cell) f.send(cellui::Input(cellui::Key::Button1, cell->first, cell->second, false, mods & cellui::kModShift, false, false, kind));
      f.ui->step();
      count();
    };
    // The clip has a G alone: the others are faint.
    const auto colors = graph->model()->nodeColors();
    if (!armed) CHECK(colors && (*colors)[nodeNamed("G")] != (*colors)[nodeNamed("E")]);
    count();
    mouse("G", 0, cellui::Input::Kind::PRESS);
    CHECK(on == 2 && off == 0);
    CHECK(f.degree() == "G");
    mouse("G", 0, cellui::Input::Kind::RELEASE);
    CHECK(on == 0 && off == 2);
    CHECK(f.degree() == "G");
    mouse("C", cellui::kModShift, cellui::Input::Kind::PRESS);
    CHECK(on == 4);
    mouse("C", cellui::kModShift, cellui::Input::Kind::RELEASE);
    CHECK(off == 4);
    CHECK(f.degree() == "C");
    CHECK(f.controller->getSong().getVersion() == version);
    // One with no Alto, as the diamond has, says so, and the cursor stays.
    f.controller->getSong().setScale(Scale::DIAMOND);
    for (int i = 0; i < 200; i++) f.advance(std::chrono::milliseconds(20));
    const auto before = f.degree();
    count();
    mouse("D♯", cellui::kModShift, cellui::Input::Kind::PRESS);
    CHECK(on == 0);
    mouse("D♯", cellui::kModShift, cellui::Input::Kind::RELEASE);
    CHECK(f.degree() == before);
    CHECK(f.shows("has no Alto"));
    CHECK(f.focused() == "pattern-editor");
  }
}

// The harmonic fifth of E and the subharmonic one of B are the same two notes: the key tells them apart.
TEST(the_live_degree_graph_shows_the_degree_whose_key_played_a_fifth) {
  for (bool armed : {false, true}) {
    DegreeGraphFixture f(armed);
    f.chord_keys_shifted = false; // Tenors
    const char b = static_cast<char>(keyFor("B")), e = static_cast<char>(keyFor("E"));
    f.play(b);
    CHECK(f.shows("B subharmonic fifth"));
    CHECK(f.degree() == "B");
    f.play(e);
    CHECK(f.shows("E harmonic fifth"));
    CHECK(f.degree() == "E");
    // Hammered on from E, and back.
    f.down(e);
    f.wait();
    f.down(b);
    f.wait();
    CHECK(f.degree() == "B");
    f.up(b);
    f.wait();
    CHECK(f.degree() == "E");
    f.up(e);
    f.wait();
    // The Tenor of a bass key.
    f.downShift('m');
    f.wait();
    CHECK(f.degree() == "A");
    f.upShift('m');
  }
}

// A lost note or a lacuna is one note's mark, on a group as on a track, and Shift with the key it is on plays nothing,
// whether the display reports that Shift and that key or the character alone.
TEST(a_mark_is_written_in_the_cursors_first_column_of_a_group) {
  struct Case {
    char mark;
    int base;
    bool shift;
  };
  for (auto [mark, base, shift] : {Case{'?', '+', true}, Case{'?', 0, true}, Case{'?', 0, false}, Case{'~', 0, true}, Case{'~', 0, false}}) {
    auto send = [key = mark, plain = base, reported = shift](StackFixture & f, cellui::Input::Kind kind) {
      if (reported) return f.pushShifted(key, plain, kind);
      f.pushStamped(key, 0, kind);
      f.ui->step();
    };
    for (bool group : {true, false}) {
      StackFixture f(4, false);
      if (!group) f.press(cellui::Key::Right, kModCtrl);
      for (auto id : f.parts) f.leafNotesOf(id, 0); // makes the patterns, an edit of its own
      f.events(PlaybackControlEvent::PLAY_NOTE);
      send(f, cellui::Input::Kind::PRESS);
      send(f, cellui::Input::Kind::REPEAT);
      send(f, cellui::Input::Kind::RELEASE);
      f.wait();
      CHECK(f.events(PlaybackControlEvent::PLAY_NOTE).empty());
      const auto notes = f.leafNotesOf(f.parts[0], 0);
      CHECK(notes.size() == 1 && notes[0].toString(Tuning::EDO53) == std::string(3, mark));
      for (std::size_t i = 1; i < f.parts.size(); i++) {
        for (auto & note : f.leafNotesOf(f.parts[i], 0)) CHECK(!note.isDefined());
      }
      for (auto & note : f.leafNotesOf(f.parts[0], 1)) CHECK(!note.isDefined()); // the key held does not go on
      f.execute("undo");
      for (auto & note : f.leafNotesOf(f.parts[0], 0)) CHECK(!note.isDefined());
    }
  }
}

// + is no note key, so the Shift that makes it ? raises nothing.
TEST(plus_plays_nothing_with_or_without_shift) {
  StackFixture f(4, false);
  f.events(PlaybackControlEvent::PLAY_NOTE);
  for (int key : {int('+'), 0xE4}) {
    f.pushStamped(key, 0, cellui::Input::Kind::PRESS);
    f.ui->step();
    f.pushStamped(cellui::Key::LeftShift, cellui::kModShift, cellui::Input::Kind::PRESS);
    f.ui->step();
    f.wait();
    f.pushStamped(cellui::Key::LeftShift, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    f.pushStamped(key, 0, cellui::Input::Kind::RELEASE);
    f.ui->step();
    f.wait();
  }
  CHECK(f.events(PlaybackControlEvent::PLAY_NOTE).empty());
  for (auto id : f.parts) {
    for (auto & note : f.leafNotesOf(id, 0)) CHECK(!note.isDefined());
  }
}

// + held as Shift goes down repeats as ?: a repeat writes no mark.
TEST(a_key_that_repeats_as_a_mark_writes_none) {
  StackFixture f(4, false);
  f.pushStamped('+', 0, cellui::Input::Kind::PRESS);
  f.ui->step();
  f.wait();
  f.pushStamped(cellui::Key::LeftShift, cellui::kModShift, cellui::Input::Kind::PRESS);
  f.ui->step();
  f.wait();
  f.pushShifted('?', '+', cellui::Input::Kind::REPEAT);
  for (auto id : f.parts) {
    for (int row = 0; row < 3; row++) {
      for (auto & note : f.leafNotesOf(id, row)) CHECK(!note.isLost());
    }
  }
}
