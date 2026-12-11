#include "TestFramework.h"

#include "InteractiveUIFixture.h"

#include <set>

#include "../src/model/ArrangementOps.h"
#include "../src/model/LeafTrack.h"

#include "../src/playback/KeyboardNotes.h"

#include <chrono>
#include <thread>

using namespace terminal_ui_test;

namespace {

const int kC = 5 * 53; // C-4 in 53-EDO
// Steps of 53-EDO above C; the otonal keys are z C, x D♯, c E, v F, b G, n A, m A♯↑.
enum Step { C = 0,
            Ds = 12,
            E = 17,
            F = 22,
            Fsu = 26,
            Gbv = 27,
            G = 31,
            A = 39,
            Asu = 43 };

// The key that plays a note of the scale by name, so the tests do not depend on the layout.
int keyFor(const char * name, Scale scale = Scale::OTONAL) {
  for (int id = 32; id < 127; id++)
    if (keyToMidiNote(cellui::Input(id, 0, 0, false, false, false, false, cellui::Input::Kind::PRESS), Tuning::EDO53, scale) == name) return id;
  return 0;
}

// The pattern editor of a fresh song in the arrangement, on its first track.
struct ChordFixture : UIFixture {
  explicit ChordFixture(Scale scale = Scale::OTONAL, std::optional<cellui::KeymapProfile> keymap = {}, bool armed = true)
      : UIFixture("", UI::View::ARRANGEMENT, {}, keymap) {
    // By name: the key for it is the terminal keymap's.
    for (int i = 0; i < 4 && terminal.info().focus != "pattern-editor"; i++) {
      controller->sendCommand("other-window");
      ui->step();
    }
    CHECK(terminal.info().focus == "pattern-editor");
    controller->getSong().setScale(scale);
    // New songs offer the borrowed chords; the tests of the rest of chord entry are of the scales' own.
    controller->getSong().setBorrowedChords(false);
    ui->step();
    track_id = controller->getSong().getCurrentTrackId();
    fakeClock();
    if (armed) arm(); // notes are only written armed
  }
  int track_id = -1;
  // The key reader's clock, for the Escape deadline.
  cellui::KeyReader::Clock::time_point clock_now{};
  void fakeClock() {
    app->keyReader().now = [this] { return clock_now; };
  }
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
  void settleEscape() {
    clock_now += std::chrono::milliseconds(1000);
    ui->step();
  }

  void down(char key) {
    terminal.pushKey(key, 0, cellui::Input::Kind::PRESS);
    ui->step();
  }
  void up(char key) {
    terminal.pushKey(key, 0, cellui::Input::Kind::RELEASE);
    ui->step();
  }
  // Longer than the interval that groups keys into one entry.
  void wait() {
    std::this_thread::sleep_for(std::chrono::milliseconds(130));
    ui->step();
  }
  void widen(int times) {
    for (int i = 0; i < times; i++) execute("widen-cursor");
  }
  // The notes of a row of the first track, as steps above C-4 (-1 for an empty column).
  std::vector<int> row(int r) {
    auto target = resolveEditTarget(controller->getSong(), track_id, r);
    std::vector<int> out;
    for (auto & note : target.pattern->getNotes(target.effective_row)) out.push_back(note.isDefined() ? note.getValue() - kC : -1);
    return out;
  }
  int columns() {
    auto track = dynamic_cast<const LeafTrack *>(controller->getSong().getMasterTrack().getChildByInternalId(track_id));
    return track ? track->getMinNoteColumns() : 0;
  }
  bool shows(const char * text) const { return this->text().find(text) != std::string::npos; }
};

using V = std::vector<int>;

} // namespace

TEST(chord_cursor_widens_to_six_columns_and_the_track_follows) {
  ChordFixture f;
  CHECK(f.columns() == 1);
  f.widen(2);
  CHECK(f.shows("Cursor width: 3"));
  CHECK(f.columns() == 3);
  f.widen(1);
  CHECK(f.columns() == 4);
  f.widen(1);
  CHECK(f.shows("Cursor width: 5"));
  CHECK(f.columns() == 5);
  f.widen(1);
  CHECK(f.shows("Cursor width: 6"));
  CHECK(f.columns() == 6);
  f.widen(1); // no wider than six
  CHECK(f.shows("at its widest"));
  CHECK(f.columns() == 6);
  // Narrowing removes no column.
  for (int i = 0; i < 5; i++) f.execute("narrow-cursor");
  CHECK(f.shows("Cursor width: 1"));
  CHECK(f.columns() == 6);
  f.execute("narrow-cursor");
  CHECK(f.shows("one column wide"));
  // The empty columns go when the cursor leaves the track.
  f.press(cellui::Key::Right, kModCtrl);
  CHECK(f.columns() == 1);
}

TEST(chord_cursor_leaves_the_columns_in_use_when_it_leaves_the_track) {
  ChordFixture f;
  f.widen(3);
  f.down('q');
  f.down('w');
  f.wait();
  f.up('q');
  f.up('w');
  CHECK(f.row(0) == (V{C, Ds, F, A}));
  f.widen(0);
  f.controller->ensureNoteColumns(f.track_id, 6);
  f.press(cellui::Key::Right, kModCtrl);
  CHECK(f.columns() == 4);
}

TEST(chord_entry_completes_one_key_to_a_chord_as_wide_as_the_cursor) {
  ChordFixture f;
  f.widen(3);
  f.down('q');
  // Not at the key press: more keys may follow.
  CHECK(f.row(0) == (V{C}));
  f.wait();
  CHECK(f.row(0) == (V{C, E, G, Asu}));
  CHECK(f.shows("C harmonic seventh"));
  f.up('q');
  // The cursor has stepped on and kept its width.
  f.down('r');
  f.wait();
  f.up('r');
  CHECK(f.row(0) == (V{C, E, G, Asu}));
  CHECK(f.row(1) == (V{F, A, 53 + C, 53 + Ds}));
  // One undo removes one chord.
  f.execute("undo");
  CHECK(f.row(1).empty());
  CHECK(f.row(0) == (V{C, E, G, Asu}));
  f.execute("undo");
  CHECK(f.row(0).empty());
}

// The bottom row plays the root of its q-row degree alone, at any cursor width.
TEST(chord_entry_bottom_row_plays_the_root_only) {
  ChordFixture f;
  f.widen(3);
  f.down('z');
  f.wait();
  f.up('z');
  CHECK(f.row(0) == (V{C}));
  f.down('v');
  f.wait();
  f.up('v');
  CHECK(f.row(1) == (V{F}));
}

// A root held under a chord key is the chord's lowest note: one entry, the root not played again.
TEST(chord_entry_root_held_joins_the_chord_on_its_row) {
  ChordFixture f;
  f.widen(3);
  f.down('z');
  f.down('r');
  f.wait();
  f.up('r');
  f.up('z');
  CHECK(f.row(0).size() >= 3);
  CHECK(f.row(0)[0] == C);
  CHECK(f.row(1).empty());
  // A chord over a different root of its notes is turned over it: the root is the lowest note.
  f.down('b');
  f.down('q');
  f.wait();
  f.up('q');
  f.up('b');
  CHECK(f.row(1) == (V{G, Asu, 53 + C, 53 + E}));
}

// The next root, played while the chord before it is still down, is on the next row and leaves the chord alone.
TEST(chord_entry_root_over_a_held_chord_does_not_replace_it) {
  ChordFixture f;
  f.widen(3);
  f.down('q');
  f.wait();
  auto chord = f.row(0);
  f.down('v');
  f.up('q');
  f.down('r');
  f.wait();
  f.up('r');
  f.up('v');
  CHECK(f.row(0) == chord);
  CHECK(f.row(1)[0] == F);
}

TEST(chord_entry_at_three_columns_names_the_triad) {
  ChordFixture f;
  f.widen(2);
  // A quick tap, released before the interval ends, still writes the chord.
  f.down('q');
  f.up('q');
  CHECK(f.row(0) == (V{C, E, G}));
  CHECK(f.shows("C major"));
  f.down('y');
  f.up('y');
  // A has no run: the 7sus2 it owns, cut to three notes (4:6:7).
  CHECK(f.row(1) == (V{A, 53 + E, 53 + 29}));
}

TEST(chord_entry_completes_several_keys_from_the_chords_that_contain_them) {
  {
    ChordFixture f;
    f.widen(3);
    f.down('q');
    f.down('w');
    CHECK(f.row(0) == (V{C, Ds})); // no other chord on the way
    f.wait();
    CHECK(f.row(0) == (V{C, Ds, F, A}));
    f.up('w');
    f.up('q');
    CHECK(f.row(0) == (V{C, Ds, F, A}));
  }
  {
    ChordFixture f;
    f.widen(2);
    f.down('q');
    f.down('u');
    f.wait();
    CHECK(f.row(0) == (V{C, E, Asu}));
  }
  {
    ChordFixture f;
    f.widen(3);
    f.down('u');
    f.down('e');
    f.up('u');
    f.up('e');
    CHECK(f.row(0) == (V{E, G, Asu, 53 + C}));
    CHECK(f.shows("C harmonic seventh / E"));
  }
}

TEST(chord_entry_works_the_chord_out_again_when_a_key_joins_the_held_ones) {
  ChordFixture f;
  f.widen(3);
  f.down('q');
  f.wait();
  CHECK(f.row(0) == (V{C, E, G, Asu}));
  f.down('w');
  CHECK(f.row(0) == (V{C, Ds})); // what the first completion added is gone
  f.wait();
  CHECK(f.row(0) == (V{C, Ds, F, A}));
  f.up('q');
  f.up('w');
  f.execute("undo");
  CHECK(f.row(0).empty());
}

TEST(chord_entry_adds_nothing_without_a_chord_to_add) {
  {
    // As many keys as the cursor is wide, or more: all are written and the width stays.
    ChordFixture f;
    f.widen(1);
    for (char key : std::string("qet")) f.down(key);
    f.wait();
    for (char key : std::string("qet")) f.up(key);
    CHECK(f.row(0) == (V{C, E, G}));
    CHECK(f.columns() >= 3);
    f.down('q');
    f.up('q');
    CHECK(f.row(1) == (V{C, E}));
  }
  {
    // No chord holds C, G and A.
    ChordFixture f;
    f.widen(3);
    for (char key : std::string("qty")) f.down(key);
    f.wait();
    CHECK(f.row(0) == (V{C, G, A}));
    CHECK(f.shows("No chord of the scale contains these notes"));
  }
  {
    // A cursor of one column.
    ChordFixture f;
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.row(0) == (V{C}));
  }
  {
    // A scale without chords.
    ChordFixture f(Scale::MAJOR);
    f.widen(3);
    f.down('z');
    f.down('c');
    f.wait();
    f.up('z');
    f.up('c');
    CHECK(f.row(0) == (V{C, E}));
  }
}

TEST(chord_entry_leaves_an_active_selection_alone) {
  ChordFixture f;
  f.widen(2);
  f.execute("set-mark");
  f.press(cellui::Key::Down);
  f.down('q');
  f.up('q');
  CHECK(f.row(1) == (V{C, E, G}));
  // The mark is still there to exchange with.
  f.execute("exchange-point-and-mark");
  CHECK(!f.shows("No mark"));
  f.down('r');
  f.up('r');
  CHECK(f.row(0) == (V{F, A, 53 + C}));
}

// Without key releases the keys arriving together are the entry; it is
// completed when the interval closes, and the cursor steps on then.
TEST(chord_entry_without_key_releases_completes_when_the_interval_closes) {
  ChordFixture f;
  f.widen(3);
  f.type("q");
  f.type("w");
  CHECK(f.row(0) == (V{C, Ds}));
  f.wait();
  CHECK(f.row(0) == (V{C, Ds, F, A}));
  f.type("q");
  f.wait();
  CHECK(f.row(1) == (V{C, E, G, Asu}));
  f.execute("undo");
  CHECK(f.row(1).empty());
  CHECK(f.row(0) == (V{C, Ds, F, A}));
}

TEST(saving_removes_the_empty_note_columns_from_the_file_only) {
  ChordFixture f;
  f.widen(3);
  auto path = std::string(TESTS_SCRATCH_DIR) + "/chord_columns_scratch.xml";
  f.controller->saveSongAs(path);
  CHECK(f.columns() == 4); // the cursor is still in the track

  UIFixture loaded(path, UI::View::ARRANGEMENT);
  auto & song = loaded.controller->getSong();
  auto track = dynamic_cast<const LeafTrack *>(song.getMasterTrack().getChildByInternalId(song.getRootTrackIds()[0]));
  CHECK(track && track->getMinNoteColumns() == 1);
}

// After an entry the palette acts on that entry: it opens on the chord
// written, and Up and Down step through the degree's chords, each written in place.
TEST(chord_palette_steps_through_the_chords_of_the_entry_just_made) {
  ChordFixture f;
  f.widen(2);
  f.down('q');
  f.up('q');
  CHECK(f.row(0) == (V{C, E, G}));
  f.meta('/');
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{C, E, G}));
  // The list is C's table, cut to three notes: narrow major, the subharmonic seventh, F major seventh, 7♯9,
  // then the newer kinds (7sus2 without its 9, subharmonic 7sus2, the narrow major G hangs from).
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, Ds, F}));
  CHECK(f.shows("C narrow major"));
  f.press(cellui::Key::Down);
  // The subharmonic seventh A♯↑ hangs from an octave above the played C, so it is cut to its top three
  // notes, which fall from the first column.
  CHECK(f.row(0) == (V{53 + C, Asu, Fsu}));
  CHECK(f.shows("A♯↑ subharmonic seventh / C (3 notes)"));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, E, F}));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, Ds, E}));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, G, Asu}));
  CHECK(f.shows("C seventh, no third"));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{53 + C, G, 19}));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  // Round to the first, with no chord twice.
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, E, G}));
  f.press(cellui::Key::Up);
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  f.press(cellui::Key::Enter);
  CHECK(!f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  // The whole session is one undo step, the entry another.
  f.execute("undo");
  CHECK(f.row(0) == (V{C, E, G}));
  f.execute("undo");
  CHECK(f.row(0).empty());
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
  CHECK(f.row(0) == (V{C, E}));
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
  f.widen(3);
  f.down('y');
  f.up('y');
  CHECK(f.row(0) == (V{A, 53 + E, 53 + 29, 53 + 48})); // A 7sus2
  f.meta('/');
  f.press(cellui::Key::Down);
  f.press(cellui::Key::Down);
  CHECK(f.shows("A minor"));
  CHECK(f.row(0) == (V{A, 53 + C, 53 + E})); // the minor triad rises from its lowest note
  f.press(cellui::Key::Enter);
  CHECK(f.row(0) == (V{A, 53 + C, 53 + E}));
}

// Away from the entry the palette acts at the cursor, on the note in its first column.
TEST(chord_palette_opens_on_a_chord_entered_earlier) {
  ChordFixture f;
  f.widen(2);
  f.down('q');
  f.up('q');
  f.down('r');
  f.up('r');
  f.press(cellui::Key::Up);
  f.press(cellui::Key::Up);
  CHECK(f.row(0) == (V{C, E, G}));
  // The present chord is the selected line: the first, so Up goes round to the last.
  f.meta('/');
  CHECK(f.row(0) == (V{C, E, G}));
  f.press(cellui::Key::Up);
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  f.press(cellui::Key::Down);
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, Ds, F}));
  f.ctrl('g');
  CHECK(f.row(0) == (V{C, E, G}));
  CHECK(f.row(1) == (V{F, A, 53 + C}));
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
    // Without a note the palette still opens, with its check box and no chords; accepting writes nothing.
    ChordFixture f;
    f.execute("chord-palette");
    CHECK(f.shows("Borrowed chords"));
    CHECK(f.shows("No note to build a chord on"));
    f.press(cellui::Key::Enter);
    CHECK(!f.shows("Borrowed chords"));
    for (auto v : f.row(0)) CHECK(v == -1);
  }
  {
    // A note of neither side of the scale: no key gives it, so it is written by hand.
    ChordFixture f;
    auto & song = f.controller->getSong();
    song.setKey(9);
    {
      Song::Edit edit(song, "note");
      auto target = resolveEditTarget(song, f.track_id, 0);
      target.pattern->setNote(target.effective_row, 0, Note(kC + 10, 0x40, 0));
    }
    f.controller->ensureNoteColumns(f.track_id, 1);
    f.ui->step();
    f.execute("chord-palette");
    CHECK(f.shows("is not a note of the song's scale"));
    CHECK(f.row(0) == (V{C + 10}));
  }
}

// Any other key accepts the chord and does what it does; so does the palette's own key.
TEST(chord_palette_is_accepted_by_the_next_note) {
  ChordFixture f;
  f.widen(2);
  f.down('q');
  f.up('q');
  f.meta('/');
  f.press(cellui::Key::Up);
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  f.down('r');
  f.up('r');
  CHECK(!f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  CHECK(f.row(1) == (V{F, A, 53 + C}));
  f.meta('/');
  CHECK(f.shows("Chord: 3 notes"));
  f.meta('/');
  CHECK(!f.shows("Chord: 3 notes"));
  CHECK(f.row(1) == (V{F, A, 53 + C}));
}

// The desktop keymap has its own key for the palette, and Escape cancels there.
TEST(chord_palette_on_the_desktop_keymap) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::DESKTOP);
  f.press(cellui::Key::Right, kModCtrl | cellui::kModShift);
  f.press(cellui::Key::Right, kModCtrl | cellui::kModShift);
  CHECK(f.shows("Cursor width: 3"));
  f.down('q');
  f.up('q');
  CHECK(f.row(0) == (V{C, E, G}));
  f.press(' ', kModCtrl);
  CHECK(f.shows("Chord: 3 notes"));
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{C, Ds, F}));
  f.press(cellui::Key::Escape);
  CHECK(!f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{C, E, G}));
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

TEST(delete_and_backspace_empty_every_cell_under_the_cursor) {
  HeightFixture f;
  f.fill(8, 4);
  f.widen(2); // three columns
  f.execute("set-edit-step-4");
  f.press(cellui::Key::Delete);
  // The fourth column and the rows below the cursor stay.
  for (int r = 0; r < 4; r++) CHECK(f.row(r) == (V{-1, -1, -1, 3}));
  for (int r = 4; r < 8; r++) CHECK(f.row(r) == (V{0, 1, 2, 3}));
  CHECK(f.cursorRow() == 0);
  // Backspace empties the cursor's cells and steps back by its height.
  for (int i = 0; i < 6; i++) f.press(cellui::Key::Down);
  f.execute("set-edit-step-2");
  f.press(cellui::Key::Backspace);
  for (int r : {4, 5}) CHECK(f.row(r) == (V{0, 1, 2, 3}));
  for (int r : {6, 7}) CHECK(f.row(r) == (V{-1, -1, -1, 3}));
  CHECK(f.cursorRow() == 4);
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

TEST(chord_entry_at_five_columns_writes_five_note_chords) {
  {
    ChordFixture f;
    f.widen(4);
    f.down('r');
    f.wait();
    f.up('r');
    // The harmonic run 4:5:6:7:8 from F.
    CHECK(f.row(0) == (V{F, A, 53 + C, 53 + Ds, 53 + F}));
    f.meta('/');
    CHECK(f.shows("Chord: 5 notes"));
    f.press(cellui::Key::Down);
    CHECK(f.row(0).size() == 5);
  }
  {
    ChordFixture f;
    f.widen(4);
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.row(0) == (V{C, E, G, Asu, 53 + C})); // the run 4:5:6:7:8 from C
  }
  {
    // F♯↑ has no run: the 7♯9 it owns, with its first note repeated an octave on.
    ChordFixture f;
    f.widen(4);
    f.down('5');
    f.wait();
    f.up('5');
    auto row = f.row(0);
    CHECK(row.size() == 5);
    CHECK(row == (V{26, 38, 43, 69, 79}));
    CHECK(f.shows("F♯↑ 7♯9"));
    CHECK(!f.shows("with octave"));
  }
  {
    // D𝄫 has no five-note chord: the subharmonic 7♯9 it owns, with the first note an octave lower.
    ChordFixture f;
    f.widen(4);
    f.down('1');
    f.wait();
    f.up('1');
    auto row = f.row(0);
    CHECK(row == (V{55, 43, 38, 12, 2}));
    CHECK(f.shows("D𝄫 subharmonic 7♯9"));
  }
  {
    // C and B together.
    ChordFixture f;
    f.widen(4);
    f.down('q');
    f.down(keyFor("B"));
    f.wait();
    f.up('q');
    f.up(keyFor("B"));
    auto row = f.row(0);
    CHECK(row.size() == 5);
    CHECK(row[0] == C);
    CHECK(f.shows("C major seventh"));
  }
  {
    // At four columns no five-note chord is offered.
    ChordFixture f;
    f.widen(3);
    f.down('r');
    f.wait();
    f.up('r');
    CHECK(f.row(0) == (V{F, A, 53 + C, 53 + Ds}));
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

TEST(off_key_releases_every_column_under_the_cursor) {
  for (auto scale : {Scale::OTONAL, Scale::MAJOR}) {
    ChordFixture f(scale);
    // Notes in the first two rows, then OFF over three columns of the first.
    for (int r = 0; r < 2; r++) {
      f.down('z');
      f.up('z');
    }
    f.press(cellui::Key::Up);
    f.press(cellui::Key::Up);
    f.widen(2);
    f.controller->getSong().breakTypingRun();
    f.down('`');
    f.up('`');
    auto offs = [&](int r) {
      auto target = resolveEditTarget(f.controller->getSong(), f.track_id, r);
      int n = 0;
      for (auto & note : target.pattern->getNotes(target.effective_row)) n += note.isOff() ? 1 : 0;
      return n;
    };
    CHECK(offs(0) == 3);
    CHECK(offs(1) == 0);
    f.execute("undo");
    CHECK(offs(0) == 0);
  }
}

// The keys give ratios of the gamut above the tonic, so chord entry in a key other
// than C gives the chords of C moved to that key (the keyboard's tonic is the song's).
TEST(chord_entry_in_another_key_gives_the_chords_of_c_moved) {
  ChordFixture f;
  f.controller->getSong().setKey(A);
  f.widen(3);
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.row(0) == (V{A, A + E, A + G, A + Asu}));
  CHECK(f.shows("A harmonic seventh"));
  f.down('r'); // 4/3
  f.wait();
  f.up('r');
  CHECK(f.row(1) == (V{A + F, A + F + E, A + F + G, A + F + Asu}));
}

// Q is the tonic and the keys rise from it: the octave is counted from the tonic.
TEST(chord_entry_in_another_key_follows_the_octave_from_the_tonic) {
  ChordFixture f;
  f.controller->getSong().setKey(A);
  f.controller->setGlobalOctave(5);
  f.widen(3);
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(f.row(0) == (V{53 + A, 53 + A + E, 53 + A + G, 53 + A + Asu}));
}

TEST(chord_entry_in_a_diamond_song_uses_the_diamond_keys) {
  ChordFixture f(Scale::DIAMOND);
  f.widen(3);
  f.down('7'); // A♭
  f.wait();
  f.up('7');
  // The harmonic seventh A♭ names comes first, A♭ C E♭ F♯↑ (it takes notes from both scales); the keys
  // are the diamond's, so every note is one of the 13.
  CHECK(f.row(0) == (V{36, 53, 53 + 14, 53 + 26}));
  // A key of no diamond note writes nothing.
  ChordFixture g(Scale::DIAMOND);
  g.down('4');
  g.up('4');
  CHECK(g.row(0) == (V{-1}) || g.row(0).empty());
}

// A subharmonic chord is built downward from the played note: nothing is written above it.
TEST(a_subharmonic_chord_is_entered_by_its_top_note) {
  {
    ChordFixture f(Scale::UTONAL);
    f.widen(3);
    f.down('q'); // C
    f.wait();
    f.up('q');
    CHECK(f.row(0) == (V{53, 36, 22, 10})); // C5 A♭4 F4 E𝄫4, falling
    CHECK(f.shows("C subharmonic seventh"));
  }
  {
    ChordFixture f(Scale::UTONAL);
    f.widen(3);
    f.down('t'); // G
    f.wait();
    f.up('t');
    CHECK(f.row(0) == (V{84, 67, 53, 41})); // G5 E♭5 C5 B𝄫4
  }
  {
    // Cut to the width from the first column: the played note and the ratios below it.
    ChordFixture f(Scale::UTONAL);
    f.widen(2);
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.row(0) == (V{53, 36, 22}));
  }
  {
    ChordFixture f(Scale::UTONAL);
    f.widen(1);
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.row(0) == (V{53, 36}));
  }
  {
    // An upward chord is as before.
    ChordFixture f(Scale::OTONAL);
    f.widen(3);
    f.down('q');
    f.wait();
    f.up('q');
    CHECK(f.row(0) == (V{C, E, G, Asu}));
  }
}

// The palette lists the same candidates and writes a subharmonic chord the same way.
TEST(the_palette_writes_a_subharmonic_chord_from_the_played_note) {
  ChordFixture f(Scale::UTONAL);
  f.widen(3);
  f.down('q');
  f.up('q');
  CHECK(f.row(0) == (V{53, 36, 22, 10}));
  f.meta('/');
  CHECK(f.row(0) == (V{53, 36, 22, 10}));
  f.press(cellui::Key::Down);
  CHECK(f.shows("G subharmonic seventh / C"));
  CHECK(f.row(0) == (V{53, 41, 31, 14})); // C5 B𝄫4 G4 E♭4
  f.press(cellui::Key::Down);
  CHECK(f.row(0) == (V{0, 10, 27, 41})); // E𝄫 harmonic seventh read upward from C, as before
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

// Phase 2: a line of single notes in utonal follows the melody by the top notes of its chords.
TEST(a_line_of_single_notes_in_utonal_gives_chords_whose_top_notes_are_the_notes) {
  ChordFixture f(Scale::UTONAL);
  f.widen(3);
  for (char key : std::string("qut")) { // C, B𝄫, G
    f.down(key);
    f.wait();
    f.up(key);
  }
  auto top = [&](int row) { return f.row(row).front() % 53; };
  CHECK(f.row(0).size() == 4 && f.row(1).size() == 4 && f.row(2).size() == 4);
  CHECK(top(0) == 0);  // C
  CHECK(top(1) == 41); // B𝄫
  CHECK(top(2) == 31); // G
}

// F and the C above it together write E𝄫 F A♭ C with that C on top, keeping their octaves.
TEST(two_played_notes_complete_a_subharmonic_chord_from_the_highest) {
  ChordFixture f(Scale::UTONAL);
  f.widen(3);
  f.down('r'); // F
  f.down('i'); // C an octave up
  f.wait();
  f.up('r');
  f.up('i');
  CHECK(f.row(0) == (V{53, 36, 22, 10}));
  CHECK(f.shows("C subharmonic seventh"));
}

// The chord the key's note is heard as, with a four-column cursor: the keys of otonal and diamond.
TEST(a_key_writes_the_chord_its_note_names) {
  {
    ChordFixture f(Scale::OTONAL);
    f.widen(3);
    f.down('u'); // A♯↑
    f.wait();
    f.up('u');
    CHECK(f.row(0) == (V{53 + 43, 53 + 26, 53 + 12, 53}));
  }
  {
    ChordFixture f(Scale::OTONAL);
    f.widen(3);
    f.down(keyFor("B"));
    f.wait();
    f.up(keyFor("B"));
    CHECK(f.row(0) == (V{101, 84, 70, 58}));
  }
  {
    // E is in no seventh chord it names: C harmonic seventh read from E, as a seventh chord at four columns.
    ChordFixture f(Scale::OTONAL);
    f.widen(3);
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.row(0) == (V{E, G, Asu, 53 + C}));
  }
  {
    // Diamond E (the diamond layout puts 5/4 on e): its subharmonic seventh G♭↓ A C E.
    ChordFixture f(Scale::DIAMOND);
    f.widen(3);
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.row(0) == (V{70, 53, 39, 27}));
  }
  {
    ChordFixture f(Scale::DIAMOND);
    f.widen(2);
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.row(0) == (V{70, 53, 39}));
  }
}

namespace {
struct Sound {
  bool play;
  int column;
  int value; // as steps above C-4; unused for a stop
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
      if (event->getType() == PlaybackControlEvent::PLAY_NOTE) out.push_back({true, event->getParameter2(), event->getParameter3() - kC});
      if (event->getType() == PlaybackControlEvent::STOP_NOTE) out.push_back({false, event->getParameter2(), 0});
    }
  };
  for (char key : keys) f.down(key);
  drain();
  for (int i = 0; i < 20; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    f.ui->step();
    drain();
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
  {
    // F: F4 sounds, then stops; B♭↓4, D♭↓5 and F5 follow.
    ChordFixture f(Scale::UTONAL);
    f.widen(2);
    auto events = soundOf(f, "r");
    CHECK(events.size() >= 5);
    CHECK(events[0].play && events[0].value == F);
    CHECK(f.row(0) == (V{53 + F, 53 + 5, 44}));
    CHECK(playedValues(events) == (V{F, 44, 53 + 5, 53 + F}));
    CHECK(soundingAfter(events) == sorted(f.row(0)));
  }
  {
    // C with five columns: C4 carries on as the lowest note, E𝄫4 F4 A♭4 C5 follow.
    ChordFixture f(Scale::UTONAL);
    f.widen(4);
    auto events = soundOf(f, "q");
    CHECK(playedValues(events) == (V{C, 10, 22, 36, 53}));
    CHECK(soundingAfter(events) == (V{C, 10, 22, 36, 53}));
    CHECK(soundingAfter(events) == sorted(f.row(0)));
  }
  {
    // F4 and C5 together: both carry on, E𝄫4 and A♭4 follow.
    ChordFixture f(Scale::UTONAL);
    f.widen(3);
    auto events = soundOf(f, "ri");
    CHECK(f.row(0) == (V{53, 36, 22, 10}));
    CHECK(playedValues(events) == (V{22, 53, 10, 36}) || playedValues(events) == (V{53, 22, 10, 36}));
    CHECK(soundingAfter(events) == (V{10, 22, 36, 53}));
  }
  {
    // Six columns: the note below the played one sounds first among those that follow.
    ChordFixture f(Scale::UTONAL);
    f.widen(5);
    auto events = soundOf(f, "q");
    CHECK(playedValues(events) == (V{C, -9, 10, 22, 36, 53}));
    CHECK(soundingAfter(events) == sorted(f.row(0)));
  }
  {
    // With a one-column cursor the note is written and sounded as played.
    ChordFixture f(Scale::UTONAL);
    auto events = soundOf(f, "r");
    CHECK(f.row(0) == (V{F}));
    CHECK(playedValues(events) == (V{F}));
    CHECK(soundingAfter(events) == (V{F}));
  }
  // After any entry the notes sounding are the notes written.
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (int widen = 1; widen <= 5; widen++) {
      for (char key : std::string("qwertyuiop")) {
        ChordFixture f(scale);
        f.widen(widen);
        auto events = soundOf(f, std::string(1, key));
        auto row = f.row(0);
        row.erase(std::remove(row.begin(), row.end(), -1), row.end());
        CHECK(soundingAfter(events) == sorted(row));
      }
    }
  }
}

// Chords as runs of consecutive ratios from the played note, in the order of the columns.
TEST(a_chord_is_a_run_of_ratios_from_the_played_note) {
  auto row = [](Scale scale, int widen, char key) {
    ChordFixture f(scale);
    f.widen(widen);
    f.down(key);
    f.wait();
    f.up(key);
    return f.row(0);
  };
  CHECK(row(Scale::OTONAL, 3, 'q') == (V{C, E, G, Asu}));
  CHECK(row(Scale::OTONAL, 5, 'q') == (V{C, E, G, Asu, 53 + C, 53 + 9}));
  CHECK(row(Scale::UTONAL, 2, 'q') == (V{53, 36, 22}));
  CHECK(row(Scale::UTONAL, 3, 'q') == (V{53, 36, 22, 10}));
  CHECK(row(Scale::UTONAL, 5, 'q') == (V{53, 36, 22, 10, 0, -9}));
  CHECK(row(Scale::OTONAL, 2, 'e') == (V{70, 53, 39})); // at three columns the run E C A
}

// The paging keys move the selection a page of lines and stop at the ends; the wheel over the palette browses it
// without choosing (and does not scroll the pattern behind), and a line is chosen by the release over the line it
// was pressed on.
namespace {
// The screen row of the palette's list line `k`, found from its title line.
int chordPaletteLine(ChordFixture & f, int k) {
  auto lines = f.lines();
  for (std::size_t i = 0; i < lines.size(); i++)
    if (lines[i].find("Chord: 3 notes") != std::string::npos) return static_cast<int>(i) - 8 + k;  // eight lines for the three notes
  return -1;
}
}  // namespace

TEST(chord_palette_pages_with_the_paging_keys_and_stops_at_the_ends) {
  ChordFixture f;
  f.widen(2);
  f.down('q');
  f.up('q');
  f.meta('/');
  CHECK(f.row(0) == (V{C, E, G}));
  f.press(cellui::Key::PageDown);
  CHECK(f.row(0) == (V{53 + C, Asu, G}));  // the last of the eight chords, not round to the first
  f.press(cellui::Key::PageDown);
  CHECK(f.row(0) == (V{53 + C, Asu, G}));
  f.press(cellui::Key::PageUp);
  CHECK(f.row(0) == (V{C, E, G}));
}

TEST(chord_palette_wheel_browses_without_choosing_and_a_line_is_chosen_on_release) {
  ChordFixture f;
  f.widen(2);
  f.down('q');
  f.up('q');
  f.meta('/');
  int first = chordPaletteLine(f, 0);
  CHECK(first > 0);
  // The wheel over the palette changes nothing: the same chord, the palette open.
  f.wheel(first + 2, 10);
  f.wheel(first + 2, 10, false);
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{C, E, G}));
  // Pressed on one line and let go off the list: nothing is chosen.
  f.terminal.pushMouse(first + 3, 10, cellui::Key::Button1, 0, cellui::Input::Kind::PRESS);
  f.ui->step();
  CHECK(f.shows("Chord: 3 notes"));
  f.terminal.pushMouse(first + 8, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);  // the title line
  f.ui->step();
  CHECK(f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{C, E, G}));
  // Pressed and released on the second line: that chord is written and the palette accepts it.
  f.terminal.pushMouse(first + 1, 10, cellui::Key::Button1, 0, cellui::Input::Kind::PRESS);
  f.ui->step();
  f.terminal.pushMouse(first + 1, 10, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(!f.shows("Chord: 3 notes"));
  CHECK(f.row(0) == (V{C, Ds, F}));
}

// The setting "borrowed chords" is switched in the chord palette: Tab moves the focus to its check box and
// Space toggles it, and the candidates change at once.
TEST(borrowed_chords_are_switched_in_the_chord_palette) {
  ChordFixture f; // otonal
  f.widen(3);
  f.down('e');
  f.wait();
  f.up('e');
  auto before = f.row(0);
  CHECK(before == (V{E, G, Asu, 53 + C})); // E: C harmonic seventh / E, as ever
  f.meta('/');
  CHECK(f.shows("☐ Borrowed chords"));
  {
    // The check box is on the palette's last row, under the size line and at its left edge.
    auto text = f.text();
    std::vector<std::string> lines;
    for (std::size_t start = 0; start <= text.size();) {
      auto end = text.find('\n', start);
      if (end == std::string::npos) end = text.size();
      lines.push_back(text.substr(start, end - start));
      start = end + 1;
    }
    auto column = [](const std::string & line, const std::string & what) {
      auto at = line.find(what);
      return at == std::string::npos ? -1 : static_cast<int>(std::count_if(line.begin(), line.begin() + static_cast<std::ptrdiff_t>(at), [](char c) { return (c & 0xC0) != 0x80; }));
    };
    int title = -1, box = -1;
    for (std::size_t i = 0; i < lines.size(); i++) {
      if (column(lines[i], "Chord: ") >= 0) title = static_cast<int>(i);
      if (column(lines[i], "☐ Borrowed chords") >= 0) box = static_cast<int>(i);
    }
    CHECK(title >= 0 && box == title + 1);
    if (title >= 0 && box >= 0) CHECK(column(lines[static_cast<std::size_t>(box)], "☐") == column(lines[static_cast<std::size_t>(title)], "Chord: "));
  }
  CHECK(!f.shows("(borrowed)"));
  f.press(cellui::Key::Tab);
  f.press(' ');
  CHECK(f.shows("☑ Borrowed chords"));
  CHECK(f.controller->getSong().getBorrowedChords());
  // The first candidate is now E's own chord with G♭↓, marked.
  CHECK(f.row(0) == (V{53 + E, 53 + C, A, Gbv}));
  CHECK(f.shows("(borrowed)"));
  f.press(' ');
  CHECK(f.shows("☐ Borrowed chords"));
  CHECK(f.row(0) == before);
  f.press(' ');
  f.press(cellui::Key::Enter); // toggles on the check box
  f.press(cellui::Key::Down);  // back to the list
  f.press(cellui::Key::Enter);
  CHECK(!f.shows("Borrowed chords"));
  // The setting is kept when the palette is opened again.
  CHECK(f.controller->getSong().getBorrowedChords() == false);
  f.controller->getSong().setBorrowedChords(true);
  f.meta('/');
  CHECK(f.shows("☑ Borrowed chords"));
  f.press(cellui::Key::Enter);
}

// Off, no key writes a note outside the scale; on, a key writes the chord with the borrowed note.
TEST(borrowed_chords_in_chord_entry) {
  {
    ChordFixture f;
    f.widen(3);
    f.controller->getSong().setBorrowedChords(true);
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.row(0) == (V{53 + E, 53 + C, A, Gbv}));
    CHECK(f.shows("(borrowed)"));
  }
  {
    ChordFixture f;
    f.widen(3);
    f.down('e');
    f.wait();
    f.up('e');
    CHECK(f.row(0) == (V{E, G, Asu, 53 + C}));
    CHECK(!f.shows("(borrowed)"));
  }
}

// A new song starts with the borrowed chords on, and the check box shows it.
TEST(a_new_song_offers_the_borrowed_chords) {
  ChordFixture f;
  f.controller->getSong().setBorrowedChords(true); // what a new song has (the fixture's own songs start the tests with it off)
  f.down('e');
  f.up('e');
  f.meta('/');
  CHECK(f.shows("☑ Borrowed chords"));
  UIFixture plain("", UI::View::ARRANGEMENT, {}, {});
  CHECK(plain.controller->getSong().getBorrowedChords());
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
  f.widen(3); // four columns wide
  f.execute("set-edit-step-3");
  putNote(f, 1, 2, 5); // in the cursor, to be cleared
  putNote(f, 2, 0, 9);
  f.down('q'); // otonal C: C E G A♯↑
  f.wait();
  f.up('q');
  CHECK(trimmedRow(f, 0) == (V{C}));
  CHECK(trimmedRow(f, 1) == (V{-1, E}));
  CHECK(trimmedRow(f, 2) == (V{-1, -1, G, Asu})); // the fourth note shares the last row
  // With more rows than notes, the rows after the chord are empty.
  ChordFixture g;
  g.widen(3);
  g.execute("set-edit-step-6");
  putNote(g, 5, 1, 5);
  g.down('q');
  g.wait();
  g.up('q');
  CHECK(trimmedRow(g, 0) == (V{C}));
  CHECK(trimmedRow(g, 1) == (V{-1, E}));
  CHECK(trimmedRow(g, 2) == (V{-1, -1, G}));
  CHECK(trimmedRow(g, 3) == (V{-1, -1, -1, Asu}));
  CHECK(trimmedRow(g, 4).empty());
  CHECK(trimmedRow(g, 5).empty());
}

// The chord palette writes the same arpeggio, and cancelling gives back every row.
TEST(the_chord_palette_with_a_cursor_of_several_rows_writes_an_arpeggio_and_cancel_restores) {
  ChordFixture f;
  f.widen(2);
  f.execute("set-edit-step-3");
  f.down('q');
  f.wait();
  f.up('q');
  CHECK(trimmedRow(f, 0) == (V{C}));
  CHECK(trimmedRow(f, 1) == (V{-1, E}));
  CHECK(trimmedRow(f, 2) == (V{-1, -1, G}));
  for (int i = 0; i < 3; i++) f.press(cellui::Key::Up); // back to the first row of the entry
  f.meta('/');
  CHECK(f.shows("Chord: 3 notes"));
  f.press(cellui::Key::Down); // the next chord, C narrow major
  CHECK(trimmedRow(f, 0) == (V{C}));
  CHECK(trimmedRow(f, 1) == (V{-1, Ds}));
  CHECK(trimmedRow(f, 2) == (V{-1, -1, F}));
  f.ctrl('g');
  CHECK(trimmedRow(f, 0) == (V{C}));
  CHECK(trimmedRow(f, 1) == (V{-1, E}));
  CHECK(trimmedRow(f, 2) == (V{-1, -1, G}));
}

// A click on the check box toggles it, and the palette stays open.
TEST(borrowed_chords_check_box_is_toggled_by_a_click) {
  ChordFixture f;
  f.widen(3);
  f.down('e');
  f.wait();
  f.up('e');
  f.meta('/');
  auto lines = f.lines();
  int row = -1, col = -1;
  for (std::size_t y = 0; y < lines.size(); y++) {
    auto at = lines[y].find("☐ Borrowed chords");
    if (at == std::string::npos) continue;
    row = static_cast<int>(y);
    col = static_cast<int>(std::count_if(lines[y].begin(), lines[y].begin() + static_cast<std::ptrdiff_t>(at), [](char c) { return (c & 0xC0) != 0x80; })) + 3;
  }
  CHECK(row >= 0);
  f.terminal.pushMouse(row, col, cellui::Key::Button1);
  f.ui->step();
  f.terminal.pushMouse(row, col, cellui::Key::Button1, 0, cellui::Input::Kind::RELEASE);
  f.ui->step();
  CHECK(f.shows("☑ Borrowed chords"));
  CHECK(f.controller->getSong().getBorrowedChords());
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
  CHECK(f.app->commandPaletteOpen());
  f.press(cellui::Key::Escape); // closes the palette
  CHECK(!f.app->commandPaletteOpen());
  f.down('q');
  f.up('q');
  CHECK(f.blank(0));
}

// Disarmed too, a held root is the bass of the chord played over it, and is not played again.
TEST(unarmed_chord_over_a_held_root_is_turned_over_it) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.widen(3);
  auto events = soundOf(f, "bq");
  CHECK(soundingAfter(events) == (V{G, Asu, 53 + C, 53 + E}));
  auto played = playedValues(events);
  CHECK(std::count(played.begin(), played.end(), G) == 1);
}

TEST(chord_entry_downward_chord_over_a_root_has_no_note_twice) {
  ChordFixture f(Scale::UTONAL);
  f.widen(4);
  f.down('v');
  f.down('q');
  f.wait();
  f.up('q');
  f.up('v');
  // The C subharmonic seventh with the root F: no note twice.
  auto row = f.row(0);
  CHECK(row[0] == F);
  CHECK(std::set<int>(row.begin(), row.end()).size() == row.size());
}

// With a root held the chord is decided at once: the key's own pitch never sounds by itself, so nothing is cut
// and no note is replaced, armed or not.
TEST(chord_over_a_held_root_sounds_without_a_correction) {
  for (bool armed : {false, true}) {
    ChordFixture f(Scale::UTONAL, cellui::KeymapProfile::TERMINAL, armed);
    f.widen(4);
    auto events = soundOf(f, "vq");
    CHECK(std::none_of(events.begin(), events.end(), [](const Sound & e) { return !e.play; }));
    auto played = playedValues(events);
    CHECK(std::count(played.begin(), played.end(), F) == 1);
    CHECK(std::count(played.begin(), played.end(), C) == 0);
    auto sounding = soundingAfter(events);
    CHECK(sounding.size() == 4);
    CHECK(sounding[0] == F);
  }
}

// The root and the chord key of the same note: the root stays where it sounds, nothing is replaced an octave up.
TEST(chord_over_its_own_root_keeps_the_root) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL})
    for (bool armed : {false, true}) {
      ChordFixture f(scale, cellui::KeymapProfile::TERMINAL, armed);
      f.widen(4);
      auto events = soundOf(f, "zq");
      CHECK(std::none_of(events.begin(), events.end(), [](const Sound & e) { return !e.play; }));
      auto sounding = soundingAfter(events);
      CHECK(sounding.size() >= 3);
      CHECK(sounding[0] == C);
      auto played = playedValues(events);
      CHECK(std::count(played.begin(), played.end(), C) == 1);
    }
}

// A root that is no note of the chord is its bass: the chord of the key, over the root.
TEST(chord_over_a_root_outside_it_is_a_slash_chord) {
  ChordFixture f(Scale::UTONAL);
  f.widen(4);
  f.down('n'); // A♭
  f.down('t'); // G
  f.wait();
  f.up('t');
  f.up('n');
  auto row = f.row(0);
  CHECK(row[0] == 36 + 0); // A♭ is the lowest note
  CHECK(f.shows("/ A♭"));
  CHECK(!f.shows("A♭ major seventh"));
}

// A root played while the chord before it is still held starts a new chord of its own.
TEST(unarmed_root_over_a_held_chord_does_not_join_it) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.widen(3);
  soundOf(f, "q");
  f.down('v');
  f.up('q');
  auto events = soundOf(f, "r");
  // The held root keeps sounding, as it was: the chord is worked out over it and nothing is cut or replaced.
  CHECK(soundingAfter(events) == (V{A, 53 + C, 53 + Ds}));
  CHECK(std::none_of(events.begin(), events.end(), [](const Sound & e) { return !e.play; }));
}

// Disarmed, a wide cursor still completes the keys to a chord, which only sounds.
TEST(chords_are_worked_out_and_named_but_not_written_while_disarmed) {
  ChordFixture f(Scale::OTONAL, cellui::KeymapProfile::TERMINAL, false);
  f.widen(3);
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
  CHECK(f.row(0) == (V{C, E, G, Asu}));
}
