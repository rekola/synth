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
const int kNoSuchNote = -100000;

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
  return kNoSuchNote;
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
  Levels levels(const char * chord, std::optional<const char *> bass, int upper) const {
    return chordLevels(scale, bass ? std::optional<int>(bassKey(*bass)) : std::nullopt, chordKey(chord), upper);
  }
  // What the cursor of a width holds when the bass key is pressed first and then the chord key: the Bass and its Mid
  // are the bass key's alone, whatever the chord key is.
  V row(const char * chord, std::optional<const char *> bass, int width) const {
    auto columns = cursorColumns(width);
    auto levels_ = levels(chord, bass, columns.upper);
    V out;
    if (columns.lower > 0) out.push_back(bass ? bassKey(*bass) - kC : -1);
    if (columns.lower > 1) {
      V mid = bass ? flat(bassMid(scale, bassKey(*bass))) : V{-1, -1};
      out.insert(out.end(), mid.begin(), mid.end());
    }
    for (auto v : flat(levels_.upper)) out.push_back(v);
    return out;
  }
  bool has(const char * name) const { return stepOf(scale, which, name) != kNoSuchNote; }
  V mid(const char * bass) const { return flat(bassMid(scale, bassKey(bass))); }
};

} // namespace

TEST(a_cursor_has_a_bass_column_two_mid_columns_from_seven_and_the_rest_for_the_chord_and_the_high) {
  CHECK(cursorColumns(1).lower == 0 && cursorColumns(1).upper == 1);
  for (int width = 2; width <= 6; width++) CHECK(cursorColumns(width).lower == 1 && cursorColumns(width).upper == width - 1);
  for (int width = 7; width <= 13; width++) CHECK(cursorColumns(width).lower == 3 && cursorColumns(width).upper == width - 3);
  CHECK(cursorColumns(13).upper == kMaxUpperColumns);
  CHECK(kMaxCursorWidth == 13);
}

// The bass key decides the Mid from its own degree: the first chord its chord key gives (no bass, four upper columns)
// says upward (the fifth) or downward (the fourth).
TEST(the_bass_key_decides_the_mid_from_its_own_degree) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.holds(i)) continue;
      const int bass = kC - kBass + k.scale.stepOf(i);
      auto mid = bassMid(k.scale, bass, {{bass, i}});
      CHECK(mid.size() == 2);
      // A note the scale lacks leaves its column empty.
      if (mid.size() != 2) continue;
      const Column low = mid[0];
      const Column high = mid[1];
      if (!low || !high) continue;
      const auto lower = *low;
      const auto upper = *high;
      CHECK(lower.value == bass + 53);
      auto first = chordLevels(k.scale, std::nullopt, kC + k.scale.stepOf(i), 4, {{kC + k.scale.stepOf(i), i}});
      const int above = upper.value - lower.value;
      if (first.status == Status::OK) CHECK(above == (first.chord.downward ? 22 : 31));
    }
  }
  Keys otonal(Scale::OTONAL);
  CHECK(otonal.mid("C") == (V{-53, -22}));
  Keys utonal(Scale::UTONAL);
  CHECK(utonal.mid("C") == (V{-53, -31}));
}

// The bass is played before the chord: no chord key changes what the bass key wrote.
TEST(the_mid_is_the_bass_keys_whatever_chord_key_follows) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL}) {
    Keys k(which);
    for (const char * bass : {"C", "E", "G", "F", "D"}) {
      for (const char * chord : {"C", "E", "G", "A", "D"}) {
        if (!k.has(bass) || !k.has(chord)) continue;
        for (int width : {7, 9, 13}) {
          auto row = k.row(chord, bass, width);
          V head(row.begin(), row.begin() + 3);
          V expect = {k.bassKey(bass) - kC};
          for (auto v : k.mid(bass)) expect.push_back(v);
          CHECK(head == expect);
        }
      }
    }
  }
}

// The acceptance rows: C otonal, borrowed chords on, width 7, the bass key first.
TEST(the_chord_follows_the_kind_the_bass_committed_to) {
  Keys k(Scale::OTONAL);
  // A bass alone: its Bass and Mid only.
  CHECK(trimmed(k.row("C", std::nullopt, 7)) == (V{-1, -1, -1, 0, 17, 31, 43}));
  auto alone = [&](const char * bass) { return k.mid(bass); };
  CHECK(alone("C") == (V{-53, -22}));
  // C bass and C key: the C harmonic seventh.
  auto c = k.levels("C", "C", 4);
  CHECK(c.status == Status::OK && c.chord.name.find("seventh") != std::string::npos);
  CHECK(flat(c.upper) == (V{0, 17, 31, 43}));
  // F bass and C key: still the C harmonic seventh, the Mid not rewritten.
  auto f = k.levels("C", "F", 4);
  CHECK(flat(f.upper) == (V{0, 17, 31, 43}));
  CHECK(k.row("C", "F", 7)[1] == k.mid("F")[0] && k.row("C", "F", 7)[2] == k.mid("F")[1]);
  // A bass A and C key: the C harmonic seventh again (A is a sixth of it, an interval of the gamut).
  CHECK(flat(k.levels("C", "A", 4).upper) == (V{0, 17, 31, 43}));
  // E bass and C key: the bass committed downward, so the chord is read from C downward, the E subharmonic seventh.
  auto e = k.levels("C", "E", 4);
  CHECK(e.status == Status::OK && e.chord.downward);
  CHECK(e.chord.name.find("E subharmonic seventh from C") == 0);
  CHECK(flat(e.upper) == (V{53, 39, 27, 17}));
  CHECK(k.mid("E") == (V{17 - 53, 17 - 53 + 22}));
  CHECK(k.levels("C", "D", 4).chord.name.find("D subharmonic 7sus2 from C") == 0);
  // D bass and C key: downward as well.
  CHECK(k.levels("C", "D", 4).chord.downward);
  // No gamut interval between the bass and the key's note: the key's note alone, the Mid untouched.
  auto none = k.levels("F♭", "A", 7);
  CHECK(none.status == Status::NO_CHORD_OVER_BASS);
  CHECK(trimmed(flat(none.upper)).size() == 1);
  CHECK(k.row("F♭", "A", 7).size() == 7);
}

TEST(a_downward_bass_commits_the_fourth_and_an_upward_chord_is_read_from_the_bass_in_utonal) {
  Keys k(Scale::UTONAL);
  CHECK(k.mid("C") == (V{-53, -31}));
  CHECK(trimmed(k.row("C", std::nullopt, 7)) == (V{-1, -1, -1, 53, 36, 22, 10}));
  CHECK(!k.levels("C", "C", 4).chord.name.empty());
  CHECK(k.levels("C", "C", 4).chord.downward);
}

// A chord read from another note has no High: only a key's own harmonic or subharmonic seventh does.
TEST(a_chord_read_from_another_note_has_no_high) {
  Keys k(Scale::OTONAL);
  for (const char * key : {"F♭", "B♭"}) {
    auto levels = k.levels(key, std::nullopt, 10);
    CHECK(levels.status == Status::OK);
    CHECK(trimmed(flat(levels.upper)).size() == 4);
    CHECK(flat(levels.upper)[4] == -1 && flat(levels.upper)[9] == -1);
  }
  // C's own harmonic seventh keeps its High, all ten notes.
  CHECK(trimmed(flat(k.levels("C", std::nullopt, 10).upper)).size() == 10);
}

// A bass under a held chord: the chord is kept, the Mid is built by the bass key's rule or on the bass with the chord's kind.
TEST(a_bass_under_a_held_chord_keeps_the_chord) {
  Keys k(Scale::OTONAL);
  auto held = k.levels("C", std::nullopt, 4).chord;
  // F is not the C seventh's fundamental... R/3 is no F in a harmonic seventh on C? F is C's fundamental by 1/3: the Mid is F3 C4.
  auto under = flat(bassMidUnder(k.scale, k.bassKey("F"), &held));
  CHECK(under == (V{k.bassKey("F") + 53 - kC, k.bassKey("F") + 53 + 31 - kC}));
  // A bass that is not the chord's fundamental gets the rule of the bass key.
  CHECK(flat(bassMidUnder(k.scale, k.bassKey("E"), &held)) == k.mid("E"));
  // No chord held: the bass key's rule.
  CHECK(flat(bassMidUnder(k.scale, k.bassKey("E"), nullptr)) == k.mid("E"));
}

// Fewer than four upper columns: as before.
TEST(fewer_than_four_upper_columns_are_the_chord_as_before) {
  Keys k(Scale::OTONAL);
  CHECK(trimmed(k.row("C", std::nullopt, 2)) == (V{-1, 0}));
  CHECK(trimmed(k.row("C", std::nullopt, 3)) == (V{-1, 0, 17}));
  CHECK(trimmed(k.row("C", std::nullopt, 4)) == (V{-1, 0, 17, 31}));
}

// A note the scale lacks leaves its column empty.
TEST(a_note_the_scale_lacks_leaves_its_column_empty) {
  Keys k(Scale::OTONAL);
  auto d = k.levels("D♯", std::nullopt, 6);
  CHECK(flat(d.upper)[5] == -1);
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
        auto first = chordLevels(k.scale, std::nullopt, value, 4, {{value, i}});
        if (first.status != Status::OK) continue;
        if (owns) CHECK(first.chord.root == i);
        // The first candidate is the same at every width, and a wider cursor only adds to it.
        for (int upper = 5; upper <= kMaxUpperColumns; upper++) {
          auto wide = chordLevels(k.scale, std::nullopt, value, upper, {{value, i}});
          CHECK(wide.chord.name == first.chord.name);
          CHECK(wide.chord.notes == first.chord.notes);
          for (int c = 0; c < 4 && c < static_cast<int>(first.chord.notes.size()); c++) CHECK(wide.upper[static_cast<std::size_t>(c)] && wide.upper[static_cast<std::size_t>(c)]->value == first.chord.notes[static_cast<std::size_t>(c)]);
        }
      }
    }
  }
}
