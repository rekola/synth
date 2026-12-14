#include "TestFramework.h"

#include "../src/model/Chords.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace chords;

namespace {

const int kC = 5 * 53;    // the chord keys' C in 53-EDO
const int kBass = 2 * 53; // the bass keys sound two octaves below the chord keys
using V = std::vector<int>;

ScaleChords scaleOf(Scale scale, bool borrowed = true) { return ScaleChords(scale, Tuning::EDO53, 0, borrowed); }

// A note's step above C by its spelling in a scale.
int stepOf(const ScaleChords & scale, Scale which, const char * spelling) {
  auto side = which == Scale::UTONAL ? GamutSide::UTONAL : GamutSide::OTONAL;
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    auto & note = gamut::kExtendedDiamond[i];
    if (note.spelling == spelling && (note.side == GamutSide::BOTH || note.side == side)) return scale.stepOf(i);
  }
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (gamut::kExtendedDiamond[i].spelling == spelling && scale.holds(i)) return scale.stepOf(i);
  }
  CHECK(false);
  return 0;
}

// Notes as steps above the chord keys' C, -1 where empty.
V flat(const std::vector<Column> & columns) {
  V out;
  for (auto & column : columns) out.push_back(column ? column->value - kC : -1);
  return out;
}
V trimmed(V row) {
  while (!row.empty() && row.back() == -1) row.pop_back();
  return row;
}

struct Keys {
  Scale which;
  ScaleChords scale;
  explicit Keys(Scale s, bool borrowed = true) : which(s), scale(scaleOf(s, borrowed)) {}
  int chordKey(const char * name) const { return kC + stepOf(scale, which, name); }
  int bassKey(const char * name) const { return kC - kBass + stepOf(scale, which, name); }
  Levels levels(const char * chord, std::optional<const char *> bass, int upper, bool mid) const {
    return chordLevels(scale, bass ? std::optional<int>(bassKey(*bass)) : std::nullopt, chordKey(chord), upper, mid);
  }
  // What the lower columns and then the upper ones hold, as the cursor writes them.
  V row(const char * chord, std::optional<const char *> bass, int width) const {
    auto columns = cursorColumns(width);
    auto levels_ = levels(chord, bass, columns.upper, columns.lower > 1);
    V out;
    if (columns.lower > 0) out.push_back(bass ? bassKey(*bass) - kC : -1);
    for (auto v : flat(levels_.mid)) out.push_back(v);
    for (auto v : flat(levels_.upper)) out.push_back(v);
    return out;
  }
};

} // namespace

TEST(a_cursor_has_a_bass_column_two_mid_columns_from_seven_and_the_rest_for_the_chord_and_the_high) {
  CHECK(cursorColumns(1).lower == 0 && cursorColumns(1).upper == 1);
  for (int width = 2; width <= 6; width++) CHECK(cursorColumns(width).lower == 1 && cursorColumns(width).upper == width - 1);
  for (int width = 7; width <= 13; width++) CHECK(cursorColumns(width).lower == 3 && cursorColumns(width).upper == width - 3);
  CHECK(cursorColumns(13).upper == kMaxUpperColumns);
  CHECK(kMaxCursorWidth == 13);
}

// The four levels of an upward chord, with borrowed chords on: C otonal.
TEST(the_levels_of_an_upward_chord_are_the_bass_the_mid_the_chord_and_the_high) {
  Keys k(Scale::OTONAL);
  const V chord = {0, 17, 31, 43};
  const V high = {53, 62, 70, 84, 96, 101}; // R x 2, 9/4, 5/2, 3, 7/2, 15/4
  V all = chord;
  all.insert(all.end(), high.begin(), high.end());
  CHECK(k.row("C", std::nullopt, 5) == (V{-1, 0, 17, 31, 43}));
  CHECK(k.row("C", "C", 7) == (V{-106, -53, -22, 0, 17, 31, 43}));
  CHECK(trimmed(k.row("C", "C", 6)) == (V{-106, 0, 17, 31, 43, 53}));
  // A bass key alone: the Mid on the bass, and the chord's columns empty.
  auto alone = chordLevels(k.scale, std::nullopt, k.chordKey("C"), 4, true);
  CHECK(flat(alone.mid) == (V{-1, -1}));
  CHECK(flat(bassMid(k.scale, k.bassKey("C"), false)) == (V{-53, -22}));
  CHECK(trimmed(k.row("C", std::nullopt, 7)) == (V{-1, -1, -1, 0, 17, 31, 43}));
  // The widest cursor holds all ten notes, the High after the Chord.
  V wide = {-106, -53, -22};
  wide.insert(wide.end(), all.begin(), all.end());
  CHECK(k.row("C", "C", 13) == wide);
  // Widths 8 to 12 hold the first notes of the High, in order.
  for (int width = 8; width <= 12; width++) {
    V expect = {-106, -53, -22};
    expect.insert(expect.end(), all.begin(), all.begin() + (width - 3));
    CHECK(k.row("C", "C", width) == expect);
  }
  // A bass a third of the chord's root has its Mid on itself, its fifth being the Chord's C: written once.
  V under_f = {k.bassKey("F") - kC, 22 - 53, -1};
  under_f.insert(under_f.end(), all.begin(), all.end());
  CHECK(k.row("C", "F", 13) == under_f);
}

// The three cases of the Mid under a chord key, upward.
TEST(the_mid_under_an_upward_chord_is_on_the_fundamental_or_the_chords_own_or_none) {
  Keys k(Scale::OTONAL);
  // The fundamental: R, and R divided by 3, 5 and 7.
  Keys diamond(Scale::DIAMOND, false);
  for (auto * keys : {&k, &diamond}) {
    for (const char * bass : {"C", "F", "A♭", "E𝄫"}) {
      if (keys == &k && bass[0] != 'C' && bass[0] != 'F') continue; // the otonal scale has no 8/5 or 8/7
      auto mid = flat(keys->levels("C", bass, 4, true).mid);
      const int on = stepOf(keys->scale, keys->which, bass) - 53; // the bass an octave up
      CHECK(mid[0] == on);
    }
  }
  // Any other bass at an interval of the gamut: the chord's own, C and its fifth an octave below the Chord.
  for (const char * bass : {"E", "D", "G"}) CHECK(flat(k.levels("C", bass, 4, true).mid) == (V{-53, -22}));
  // A bass with no interval of the gamut to the key's note: no Mid, no chord, the key's note alone.
  auto none = k.levels("A", "F♭", 7, true);
  CHECK(none.status == Status::NO_CHORD_OVER_BASS);
  CHECK(flat(none.mid) == (V{-1, -1}));
  CHECK(trimmed(flat(none.upper)) == (V{39}));
}

// A downward chord hangs from the tonic an octave above the key, the Mid has the fourth and the High is the next octave up.
TEST(the_levels_of_a_downward_chord_hang_from_the_tonic_of_each_level) {
  Keys k(Scale::UTONAL);
  const V chord = {53, 36, 22, 10};
  const V high = {106, 97, 89, 75, 63, 58}; // T, 8/9, 4/5, 2/3, 4/7, 8/15
  V all = chord;
  all.insert(all.end(), high.begin(), high.end());
  V wide = {-106, -53, -31};
  wide.insert(wide.end(), all.begin(), all.end());
  CHECK(k.row("C", "C", 13) == wide);
  CHECK(k.row("C", std::nullopt, 7) == (V{-1, -1, -1, 53, 36, 22, 10}));
  // A bass key alone makes a utonal Mid: its fourth.
  CHECK(flat(bassMid(k.scale, k.bassKey("C"), true)) == (V{-53, -31}));
  CHECK(flat(bassMid(k.scale, k.bassKey("C"), false)).size() == 2);
  // The fundamental is one of the chord's notes: the Mid is on it, with its fourth.
  CHECK(flat(k.levels("C", "F", 4, true).mid) == (V{22 - 53, 22 - 53 + 22}));
  // Any other bass at an interval of the gamut: the chord's own, the note it is named by an octave below the key, with its fourth.
  CHECK(flat(k.levels("C", "B♭↓", 4, true).mid) == (V{-53, -31}));
}

// Where the scale lacks a note its column is empty and the others stay in place.
TEST(a_note_the_scale_lacks_leaves_its_column_empty) {
  Keys k(Scale::OTONAL);
  CHECK(trimmed(k.row("D♯", std::nullopt, 9)) == (V{-1, -1, -1, 12, 29, 43, 55, 65}));
  auto d = k.levels("D♯", std::nullopt, 6, false);
  CHECK(flat(d.upper) == (V{12, 29, 43, 55, 65, -1})); // D♯ has no ninth
  // Further on, the columns after the empty one are filled.
  CHECK(flat(k.levels("D♯", std::nullopt, 10, false).upper)[6] != -1);
  // F♯↑ owns a 7♯9, which has no High: its four notes, every column after them empty. No note is repeated an octave on.
  CHECK(flat(k.levels("F♯↑", std::nullopt, 10, false).upper) == (V{26, 38, 43, 69, -1, -1, -1, -1, -1, -1}));
  CHECK(trimmed(k.row("F♯↑", std::nullopt, 9)) == (V{-1, -1, -1, 26, 38, 43, 69}));
}

// A seventh chord read from another of its notes keeps the High of the chord's own root; a note is written once.
TEST(a_chord_read_from_another_note_keeps_the_high_of_its_own_root) {
  Keys k(Scale::OTONAL);
  for (const char * key : {"F♭", "B♭"}) {
    auto levels = k.levels(key, std::nullopt, 10, false);
    CHECK(levels.status == Status::OK);
    CHECK(levels.chord.seventh);
    // The chord is named for another note, and read from the key's.
    CHECK(levels.chord.root != levels.upper[0]->ratio);
    CHECK((levels.upper[0]->value - k.chordKey(key)) % 53 == 0); // the key's note, an octave up in a downward chord
    // The High is the notes of the chord's own root (R x 2, 9/4, 5/2, 3, 7/2, 15/4 or its mirror), none twice.
    const auto root = gamut::kExtendedDiamond[levels.chord.root].ratio;
    const bool down = levels.chord.downward;
    bool any_high = false;
    for (std::size_t c = kChordColumns; c < levels.upper.size(); c++) {
      if (!levels.upper[c]) continue;
      any_high = true;
      auto above = (gamut::kExtendedDiamond[levels.upper[c]->ratio].ratio / root).reduced();
      bool known = false;
      for (Ratio r : {Ratio{1, 1}, Ratio{9, 8}, Ratio{5, 4}, Ratio{3, 2}, Ratio{7, 4}, Ratio{15, 8}, Ratio{16, 9}, Ratio{8, 5}, Ratio{4, 3}, Ratio{8, 7}, Ratio{16, 15}}) known = known || above == r.reduced();
      CHECK(known);
    }
    CHECK(any_high);
    (void)down;
    for (std::size_t a = 0; a < levels.upper.size(); a++) {
      for (std::size_t b = a + 1; b < levels.upper.size(); b++) {
        if (levels.upper[a] && levels.upper[b]) CHECK(levels.upper[a]->value != levels.upper[b]->value);
      }
    }
  }
  // A chord that is no harmonic or subharmonic seventh has no High, read from its own root or another note.
  auto major = k.levels("E", std::nullopt, 10, false);
  Keys plain(Scale::OTONAL, false);
  auto from_e = plain.levels("E", std::nullopt, 10, false);
  CHECK(!from_e.chord.seventh);
  CHECK(trimmed(flat(from_e.upper)).size() == 4);
  (void)major;
}

// Fewer than four upper columns: as before.
TEST(fewer_than_four_upper_columns_are_the_chord_as_before) {
  Keys k(Scale::OTONAL);
  CHECK(trimmed(k.row("C", std::nullopt, 2)) == (V{-1, 0}));
  CHECK(trimmed(k.row("C", std::nullopt, 3)) == (V{-1, 0, 17}));
  CHECK(trimmed(k.row("C", std::nullopt, 4)) == (V{-1, 0, 17, 31}));
}

// No key of the three scales gives a chord named for another root where it owns one, at any width.
TEST(a_key_gives_its_own_chord_at_every_width) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      if (which == Scale::DIAMOND && borrowed) continue;
      Keys k(which, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!k.scale.holds(i) || k.scale.isBorrowed(i)) continue;
        const int value = kC + k.scale.stepOf(i);
        // A note owns a harmonic or subharmonic seventh where one of its list is named for it.
        bool owns = false;
        for (auto entry : k.scale.chordsOf(i, 4)) owns = owns || (entry->root == i && (entry->kind == Kind::HARMONIC_SEVENTH || entry->kind == Kind::SUBHARMONIC_SEVENTH));
        auto first = chordLevels(k.scale, std::nullopt, value, 4, false, {{value, i}});
        if (first.status != Status::OK) continue;
        if (owns) CHECK(first.chord.root == i);
        // The first candidate is the same at every width, and a wider cursor only adds to it.
        for (int upper = 5; upper <= kMaxUpperColumns; upper++) {
          auto wide = chordLevels(k.scale, std::nullopt, value, upper, false, {{value, i}});
          CHECK(wide.chord.name == first.chord.name);
          CHECK(wide.chord.notes == first.chord.notes);
          for (int c = 0; c < 4 && c < static_cast<int>(first.chord.notes.size()); c++) CHECK(wide.upper[static_cast<std::size_t>(c)] && wide.upper[static_cast<std::size_t>(c)]->value == first.chord.notes[static_cast<std::size_t>(c)]);
        }
      }
    }
  }
}
