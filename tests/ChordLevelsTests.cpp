#include "TestFramework.h"

#include "../src/model/Chords.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

using namespace chords;

namespace {
int valueOf(const chords::Column & column) { return column.value_or(chords::Placed{}).value; }
std::size_t ratioOf(const chords::Column & column) { return column.value_or(chords::Placed{}).ratio; }

const int kEdo = 53;
const int kC = 5 * kEdo;    // the chord keys' C: the keyboard's octave K, written "4"
const int kBass = 2 * kEdo; // the bass keys sound two octaves below the chord keys
using Row = std::vector<std::string>;
const int kNoSuchNote = -100000;

ScaleChords scaleOf(Scale scale, bool borrowed = true) { return ScaleChords(scale, Tuning::EDO53, 0, borrowed); }

// A note's name and octave, "C4", "A♯↑4": the keyboard's octave is 4.
std::string spelled(const Placed & placed) {
  return std::string(gamut::kExtendedDiamond[placed.ratio].spelling) + std::to_string(placed.value / kEdo - 1);
}
std::string spelled(const Column & column) { return column ? spelled(*column) : "–"; }

std::string join(const Row & row) {
  std::string out;
  for (auto & item : row) out += (out.empty() ? "" : " ") + item;
  return out;
}

struct Keys {
  Scale which;
  ScaleChords scale;
  explicit Keys(Scale s, bool borrowed = true) : which(s), scale(scaleOf(s, borrowed)) {}

  // The gamut note a spelling is in this scale.
  std::optional<std::size_t> noteOf(const char * spelling) const {
    auto side = which == Scale::UTONAL ? GamutSide::UTONAL : GamutSide::OTONAL;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      auto & note = gamut::kExtendedDiamond[i];
      if (note.spelling == spelling && (note.side == GamutSide::BOTH || note.side == side) && scale.holds(i)) return i;
    }
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (gamut::kExtendedDiamond[i].spelling == spelling && scale.holds(i)) return i;
    }
    return std::nullopt;
  }
  bool has(const char * name) const { return noteOf(name).has_value(); }
  int step(const char * name) const { return noteOf(name) ? scale.stepOf(noteOf(name).value_or(0)) : kNoSuchNote; }
  int chordKey(const char * name) const { return kC + step(name); }
  int bassKey(const char * name) const { return kC - kBass + step(name); }
  std::map<int, std::size_t> known(const char * chord, std::optional<const char *> bass) const {
    std::map<int, std::size_t> out;
    out[chordKey(chord)] = noteOf(chord).value_or(0);
    if (bass) out[bassKey(*bass)] = noteOf(*bass).value_or(0);
    return out;
  }
  Levels levels(const char * chord, std::optional<const char *> bass, int width, bool shifted = false) const {
    return chordLevels(scale, bass ? std::optional<int>(bassKey(*bass)) : std::nullopt, chordKey(chord), width, known(chord, bass), shifted);
  }
  Tenor tenor(const char * bass, int width = kMaxCursorWidth) const { return bassTenor(scale, bassKey(bass), {{bassKey(bass), noteOf(bass).value_or(0)}}, width); }
  Levels shiftedBass(const char * bass, int width, const Completion * under = nullptr) const {
    return shiftedBassLevels(scale, bassKey(bass), under, width, {{bassKey(bass), noteOf(bass).value_or(0)}});
  }
  // The cursor's columns after a bass key (with or without Shift) and then a chord key (with or without), as the editor writes them:
  // a closing note goes in the next register only where it holds nothing on the row.
  Row row(std::optional<const char *> chord, std::optional<const char *> bass, int width, bool shift_chord = false, bool shift_bass = false) const {
    Row out(static_cast<std::size_t>(width), "–");
    int bass_closing = -1; // the closing note of a Shift on the bass: the same entry's, the chord key's own closing replaces it
    auto empty = [&](int from, int to) {
      for (int i = from; i < to && i < width; i++) {
        if (i != bass_closing && out[static_cast<std::size_t>(i)] != "–") return false;
      }
      return true;
    };
    if (bass) {
      if (shift_bass && width > 1) {
        auto made = shiftedBass(*bass, width);
        for (std::size_t i = 0; i < made.upper.size(); i++) {
          if (static_cast<int>(i) == made.closing && !empty(made.closing_from, made.closing_to)) continue;
          if (static_cast<int>(i) == made.closing) bass_closing = static_cast<int>(i);
          if (static_cast<int>(i) < width) out[i] = spelled(made.upper[i]);
        }
      } else {
        out[0] = spelled(Placed{bassKey(*bass), noteOf(*bass).value_or(0)});
      }
    }
    if (chord) {
      auto made = levels(*chord, bass, width, shift_chord);
      std::size_t to = made.to;
      if (made.closing >= 0 && static_cast<std::size_t>(made.closing) + 1 == to && !empty(made.closing_from, made.closing_to)) to--;
      for (std::size_t i = made.from; i < to; i++) out[static_cast<std::size_t>(made.first) + i] = spelled(made.upper[i]);
    }
    return out;
  }
  std::string name(const char * chord, std::optional<const char *> bass, int width, bool shifted = false) const { return levels(chord, bass, width, shifted).chord.name; }
};

} // namespace

TEST(the_cursor_has_five_widths_and_steps_through_them) {
  CHECK(kSopranoWidth == 11 && kMaxCursorWidth == 8);
  // The Soprano's width is off for now: widening stops at the Alto, though the width still exists.
  const std::vector<int> widths = {1, 4, 7, 8, 11};
  for (std::size_t i = 0; i + 1 < widths.size(); i++) {
    CHECK(widerCursorWidth(widths[i]) == (widths[i + 1] <= kMaxCursorWidth ? widths[i + 1] : widths[i]));
    CHECK(narrowerCursorWidth(widths[i + 1]) == widths[i]);
  }
  CHECK(widerCursorWidth(8) == 8);
  CHECK(narrowerCursorWidth(1) == 1);
  // A width that is none of them is the next one down.
  const std::vector<std::pair<int, int>> snapped = {{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 4}, {5, 4}, {6, 4}, {7, 7}, {8, 8}, {9, 8}, {10, 8}, {11, 11}, {20, 11}};
  for (auto [asked, got] : snapped) {
    CHECK(cursorWidthOrBelow(asked) == got);
    CHECK(cursorColumns(asked).lower == cursorColumns(got).lower && cursorColumns(asked).upper == cursorColumns(got).upper);
  }
  // The columns a chord key writes: after the bass key's, the last of them (but at the widest) a closing note.
  CHECK(cursorColumns(1).lower == 0 && cursorColumns(1).upper == 1);
  CHECK(cursorColumns(4).lower == 1 && cursorColumns(4).upper == 3);
  CHECK(cursorColumns(7).lower == 3 && cursorColumns(7).upper == 4);
  CHECK(cursorColumns(8).lower == 3 && cursorColumns(8).upper == 5);
  CHECK(cursorColumns(11).lower == 3 && cursorColumns(11).upper == 8); // the Alto, the Soprano's three columns and its closing note
  for (int width : widths) {
    if (width > 1) CHECK(cursorColumns(width).lower + cursorColumns(width).upper == width);
  }
}

// The acceptance rows: keyboard octave 4, borrowed chords on; "–" is an empty column.
TEST(the_columns_of_the_acceptance_rows) {
  Keys o(Scale::OTONAL);
  auto at9 = [&](std::optional<const char *> chord, std::optional<const char *> bass, bool shift_chord, bool shift_bass) { return join(o.row(chord, bass, 11, shift_chord, shift_bass)); };
  CHECK(at9(std::nullopt, "C", false, false) == "C2 – – – – – – – – – –");
  CHECK(at9(std::nullopt, "C", false, true) == "C2 C3 G3 C4 – – – – – – –");
  CHECK(at9("C", std::nullopt, false, false) == "– – – C4 E4 G4 A♯↑4 C5 – – –");
  CHECK(at9("C", std::nullopt, true, false) == "– – – C4 E4 G4 A♯↑4 C5 D5 – C6");
  CHECK(at9("F", std::nullopt, true, false) == "– – – F4 A4 C5 D♯5 F5 G5 – F6");
  CHECK(at9("B", std::nullopt, true, false) == "– – – B4 G4 E4 D♭↓4 B5 A5 – B6");
  CHECK(at9("C", "C", false, true) == "C2 C3 G3 C4 E4 G4 A♯↑4 C5 – – –");
  CHECK(at9("C", "F", false, true) == "F2 F3 C4 C4 E4 G4 A♯↑4 C5 – – –");
  // No larger chord: the Alto and its closing note, and no Soprano closing note.
  CHECK(at9("F♯↑", std::nullopt, true, false) == "– – – F♯↑4 G𝄪4 A♯↑4 D𝄪5 F♯↑5 – – –");
  CHECK(at9("A", std::nullopt, true, false) == "– – – A4 E5 F𝄪5 B5 A5 C6 – A6");
  CHECK(o.name("C", std::nullopt, 11) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 11, true) == "C harmonic ninth");
  CHECK(o.name("F", std::nullopt, 11, true) == "F harmonic ninth");
  CHECK(o.name("B", std::nullopt, 11, true) == "B subharmonic ninth");
  CHECK(o.name("A", std::nullopt, 11, true) == "A septimal minor ninth");
  CHECK(o.name("C", "F", 11) == "C harmonic seventh / F");
  // A plain note, and a bass key's Shift written at a width of one: nothing but the note.
  CHECK(join(o.row("C", std::nullopt, 1)) == "C4");
  CHECK(o.name("C", std::nullopt, 1).empty());
  CHECK(join(o.row(std::nullopt, "C", 1, false, true)) == "C2");
  // Bass and Tenor: the Shift of a bass key at the smaller widths.
  CHECK(join(o.row(std::nullopt, "C", 4, false, true)) == "C2 C3 G3 C4");
  CHECK(join(o.row(std::nullopt, "C", 7, false, true)) == "C2 C3 G3 C4 – – –");
  CHECK(join(o.row(std::nullopt, "C", 8, false, true)) == "C2 C3 G3 C4 – – – –");
  CHECK(join(o.row("F", "F", 4, false, false)) == "F2 F3 C4 F4");
  // A chord key at a width of four writes the Tenor on its own note; at seven the triad and its closing note; at eight the Alto and its closing note.
  CHECK(join(o.row("C", std::nullopt, 4)) == "– C3 G3 C4");
  CHECK(join(o.row("A", std::nullopt, 7)) == "– – – A4 C5 E5 A5");
  CHECK(join(o.row("C", std::nullopt, 8)) == "– – – C4 E4 G4 A♯↑4 C5");
  CHECK(join(o.row("C", "F", 4, false, true)) == "F2 C3 G3 C4");
  // The Tenor's closing note is in the first Alto column, and a chord key written after it replaces it.
  CHECK(join(o.row(std::nullopt, "F", 11, false, true)) == "F2 F3 C4 F4 – – – – – – –");
  // An Alto already on the row keeps the Tenor from writing a closing note.
  auto held = o.levels("C", std::nullopt, 11).chord;
  auto under = o.shiftedBass("C", 11, &held);
  CHECK(under.closing >= 0 && under.closing_from == kAltoFirst && under.closing_to == kSopranoFirst);
  // The shifted bass key of an Alto's own entry: Shift on the bass, the chord key after it.
  CHECK(join(o.row("C", "C", 7, false, true)) == "C2 C3 G3 C4 E4 G4 C5");
}

// A bass key moved with Shift writes Bass and Tenor and the closing note; nothing at a width of one.
TEST(shift_on_a_bass_key_adds_the_tenor_and_its_closing_note) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  auto made = o.shiftedBass("C", 11);
  CHECK(made.status == Status::OK && made.chord.name == "C harmonic fifth");
  CHECK(join(Row{spelled(made.upper[0]), spelled(made.upper[1]), spelled(made.upper[2]), spelled(made.upper[3])}) == "C2 C3 G3 C4");
  CHECK(made.closing == 3 && made.closing_from == kAltoFirst && made.closing_to == kSopranoFirst);
  CHECK(made.spread.size() == 4 && made.spread[0].seconds == 0.0);
  CHECK(o.shiftedBass("C", 1).upper.empty());
  CHECK(join(Row{spelled(o.shiftedBass("E", 8).upper[1]), spelled(o.shiftedBass("E", 8).upper[2]), spelled(o.shiftedBass("E", 8).upper[3])}) == "E3 A2 E4");
  CHECK(o.shiftedBass("E", 8).chord.name == "E subharmonic fifth");
  // Where the scale lacks the Tenor's second note: the note's own name.
  CHECK(o.shiftedBass("F♯↑", 8).chord.name == "F♯↑");
  CHECK(u.shiftedBass("C", 8).chord.name == "C subharmonic fifth");
  // A chord held under the bass keeps its kind.
  auto held = o.levels("C", std::nullopt, 11).chord;
  auto under = o.shiftedBass("F", 11, &held);
  CHECK(spelled(under.upper[1]) == "F3" && spelled(under.upper[2]) == "C4");
}

// A chord key without Shift writes the Alto and the Alto's closing note; Shift adds the Soprano of a larger chord of the library.
TEST(shift_on_a_chord_key_finds_a_larger_chord) {
  Keys o(Scale::OTONAL);
  auto plain = o.levels("C", std::nullopt, 11);
  CHECK(plain.status == Status::OK && plain.closing == 4 && plain.to == 5 && plain.closing_from == kSopranoFirst && plain.closing_to == kSopranoFirst + 1);
  CHECK(spelled(plain.upper[4]) == "C5");
  // The Soprano: its anchor (kept), the note the larger chord adds, and its closing note in the column of its own.
  auto up = o.levels("C", std::nullopt, 11, true);
  CHECK(up.closing == -1 && up.to == 8 && up.from == 0 && up.upper.size() == 8);
  CHECK(spelled(up.upper[4]) == "C5" && spelled(up.upper[5]) == "D5" && !up.upper[6] && spelled(up.upper[7]) == "C6");
  CHECK(up.message.empty());
  // The candidates are the library's five- and six-note chords with the Alto's four notes.
  std::vector<int> given;
  std::map<int, std::size_t> known;
  for (std::size_t c = 0; c < 4; c++) {
    given.push_back(valueOf(plain.upper[c]));
    known[valueOf(plain.upper[c])] = ratioOf(plain.upper[c]);
  }
  auto found = complete(o.scale, given, 6, known);
  CHECK(found.status == Status::OK);
  std::vector<std::string> found_names;
  for (auto & chord : found.chords) found_names.push_back(chord.name);
  CHECK(std::find(found_names.begin(), found_names.end(), "C harmonic fifteenth") != found_names.end());
  CHECK(std::find(found_names.begin(), found_names.end(), "C harmonic ninth") != found_names.end());
  CHECK(std::find(found_names.begin(), found_names.end(), "C 7♯9 with fifth") != found_names.end());
  // Shift writes the Alto's own ninth, though the fifteenth is in the list: the six-note chords are last.
  CHECK(up.chord.name == "C harmonic ninth");
  // A key with no larger chord writes its Alto and the Alto's closing note and says so; no Soprano closing note.
  auto none = o.levels("F♯↑", std::nullopt, 11, true);
  CHECK(none.status == Status::OK && none.message == "No larger chord" && none.closing == 4 && none.to == 5);
  CHECK(none.chord.name == "F♯↑ 7♯9");
  // Shift at a width that does not reach a register writes as without it, and says so.
  CHECK(o.levels("C", std::nullopt, 4, true).message == "The cursor does not reach the Alto");
  for (int width : {7, 8}) {
    auto less = o.levels("C", std::nullopt, width, true);
    CHECK(less.message == "The cursor does not reach the Soprano");
    auto same = o.levels("C", std::nullopt, width);
    CHECK(less.upper.size() == same.upper.size());
    for (std::size_t c = 0; c < same.upper.size() && c < less.upper.size(); c++) CHECK(spelled(less.upper[c]) == spelled(same.upper[c]));
  }
}

// The order of the search: the Alto's own ninth (harmonic over an upward Alto, subharmonic over a downward one), then the other
// five-note chords in the order of the library, and the six-note chords last; no key gets a six-note chord from Shift.
TEST(shift_gives_the_ninth_first_and_never_a_six_note_chord) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which, which != Scale::DIAMOND);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.holds(i)) continue;
      const int value = kC + k.scale.stepOf(i);
      auto shifted = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}}, true);
      if (shifted.status != Status::OK || shifted.closing >= 0) continue;
      CHECK(shifted.chord.whole.size() == 5);
      CHECK(shifted.chord.name.find("fifteenth") == std::string::npos);
    }
  }
  Keys o(Scale::OTONAL);
  CHECK(o.name("C", std::nullopt, 11, true) == "C harmonic ninth");
  CHECK(o.name("F", std::nullopt, 11, true) == "F harmonic ninth");
  CHECK(o.name("B", std::nullopt, 11, true) == "B subharmonic ninth");
  CHECK(o.name("D", std::nullopt, 11, true) == "D subharmonic ninth");
  // A key whose Alto is in no ninth takes the first other five-note chord of the library.
  CHECK(o.name("E", std::nullopt, 11, true) == "E subharmonic 7♯9 with fifth (borrowed)");
  CHECK(o.name("A", std::nullopt, 11, true) == "A septimal minor ninth");
  // The diamond has neither the ninth nor the fifteenth of C.
  Keys d(Scale::DIAMOND, false);
  CHECK(d.name("C", std::nullopt, 11, true) == "C 7♯9 with fifth");
  CHECK(o.levels("F♯↑", std::nullopt, 11, true).message == "No larger chord");
}

// The Soprano has three parts: its anchor (the Alto's closing note), the notes the larger chord adds, and its closing note.
TEST(the_soprano_has_an_anchor_the_notes_added_and_a_closing_note) {
  Keys o(Scale::OTONAL);
  auto part = [&](const char * key, std::size_t at) { return spelled(o.levels(key, std::nullopt, 11, true).upper[at]); };
  // Upward: C5, D5 above the Alto, C6.
  CHECK(part("C", 4) == "C5" && part("C", 5) == "D5" && part("C", 7) == "C6");
  // Downward: B5 hanging, A5 below it, B6.
  CHECK(part("B", 4) == "B5" && part("B", 5) == "A5" && part("B", 7) == "B6");
  // A chord that adds one note leaves the second column empty; the closing note stays in its own column.
  CHECK(!o.levels("C", std::nullopt, 11, true).upper[6] && !o.levels("B", std::nullopt, 11, true).upper[6]);
  // A larger chord that adds two (the fifteenth, as the palette gives it) fills both.
  const auto alto = o.levels("C", std::nullopt, 11).chord;
  Completion fifteenth;
  for (auto & chord : complete(o.scale, alto.notes, 6, [&] { std::map<int, std::size_t> m; for (std::size_t c = 0; c < alto.notes.size(); c++) m[alto.notes[c]] = alto.ratios[c]; return m; }()).chords) {
    if (chord.kind == Kind::HARMONIC_FIFTEENTH) fifteenth = chord;
  }
  CHECK(fifteenth.whole.size() == 6);
  auto soprano = sopranoOf(o.scale, alto.notes, alto.ratios, false, fifteenth, kC, o.noteOf("C").value_or(0));
  CHECK(soprano.size() == 4 && spelled(soprano[0]) == "C5" && spelled(soprano[1]) == "D5" && spelled(soprano[2]) == "B5" && spelled(soprano[3]) == "C6");
  // A chord that lacks a note of the Alto has no Soprano.
  Completion other;
  other.whole = {o.noteOf("C").value_or(0), o.noteOf("D").value_or(0)};
  CHECK(sopranoOf(o.scale, alto.notes, alto.ratios, false, other, kC, o.noteOf("C").value_or(0)).empty());
}

// The Soprano adds at most two notes, none of them an Alto note an octave up, for every key of every scale.
TEST(the_soprano_has_at_most_two_new_notes) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i)) continue;
      const int value = kC + keys.scale.stepOf(i);
      auto levels = chordLevels(keys.scale, std::nullopt, value, 11, {{value, i}}, true);
      CHECK(levels.upper.size() == 8);
      if (levels.status != Status::OK || levels.closing >= 0) continue;
      int soprano = 0;
      for (std::size_t c = kAltoColumns + kClosingColumns; c < kAltoColumns + kSopranoColumns; c++) {
        if (!levels.upper[c]) continue;
        soprano++;
        for (std::size_t a = 0; a < kAltoColumns; a++) {
          if (!levels.upper[a]) continue;
          CHECK(ratioOf(levels.upper[c]) != ratioOf(levels.upper[a]) || valueOf(levels.upper[c]) % kEdo != valueOf(levels.upper[a]) % kEdo);
        }
      }
      CHECK(soprano >= 1 && soprano <= 2);
    }
  }
}

// The chords added to the library, with the downward forms.
TEST(the_library_has_the_minor_seventh_and_the_minor_ninths) {
  Keys o(Scale::OTONAL);
  // The notes of a chord as played, rising: A in the keyboard's octave, the others in the next.
  auto names = [&](std::initializer_list<const char *> notes, int size) {
    std::vector<int> given;
    std::map<int, std::size_t> known;
    for (auto note : notes) {
      const int value = o.chordKey(note) + (std::string(note) == "A" ? 0 : kEdo);
      given.push_back(value);
      known[value] = o.noteOf(note).value_or(0);
    }
    std::vector<std::string> out;
    for (auto & chord : complete(o.scale, given, size, known).chords) out.push_back(chord.name);
    return out;
  };
  auto has = [](const std::vector<std::string> & list, const std::string & name) { return std::find(list.begin(), list.end(), name) != list.end(); };
  CHECK(has(names({"A", "C", "E"}, 4), "A minor seventh"));
  CHECK(has(names({"A", "C", "E", "G"}, 5), "A minor ninth"));
  CHECK(has(names({"A", "C", "E", "F𝄪"}, 5), "A septimal minor ninth"));
  CHECK(has(names({"A", "E", "F𝄪", "B"}, 5), "A septimal minor ninth"));
  // The downward forms of the two ninths, which are not their own mirrors, hang from the played note.
  CHECK(has(names({"F"}, 5), "G subharmonic minor ninth from F"));
  CHECK(has(names({"C"}, 5), "D subharmonic septimal minor ninth from C"));
  // The minor seventh is its own mirror: no subharmonic form.
  for (auto & name : names({"A"}, 4)) CHECK(name.find("subharmonic minor seventh") == std::string::npos);
}

// A traditional triad comes before the others: a key that is the root of a major or minor triad gives one.
TEST(a_key_gives_a_major_or_minor_triad_it_is_the_root_of) {
  Keys o(Scale::OTONAL);
  CHECK(o.name("A", std::nullopt, 7) == "A minor");
  CHECK(o.name("G", std::nullopt, 7) == "G major");
  CHECK(o.name("C", std::nullopt, 7) == "C major");
  CHECK(o.name("F", std::nullopt, 7) == "F major");
  CHECK(join(o.row("C", std::nullopt, 7)) == "– – – C4 E4 G4 C5");
  Keys u(Scale::UTONAL);
  CHECK(join(u.row("C", std::nullopt, 7)) == "– – – C4 A♭3 F3 C5");
  CHECK(u.name("C", std::nullopt, 7) == "F minor");
  std::vector<std::string> without;
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i) || keys.scale.isBorrowed(i)) continue;
      const int value = kC + keys.scale.stepOf(i);
      auto levels = chordLevels(keys.scale, std::nullopt, value, 7, {{value, i}});
      CHECK(levels.upper.size() == 4 && levels.upper[0] && valueOf(levels.upper[0]) == value);
      if (levels.status != Status::OK) {
        CHECK(levels.status == Status::NO_CHORD);
        CHECK(!levels.upper[1] && !levels.upper[2]);
        without.push_back(std::string(which == Scale::OTONAL ? "otonal " : which == Scale::UTONAL ? "utonal "
                                                                                                  : "diamond ") +
                          std::string(gamut::kExtendedDiamond[i].spelling));
        continue;
      }
      CHECK(levels.upper[1] && levels.upper[2]);
      CHECK(levels.chord.triad && levels.chord.notes.size() == 3);
      // The triad's closing note is the one the Alto's would be.
      CHECK(spelled(levels.upper[3]) == spelled(Placed{value + kEdo, i}));
      CHECK(!levels.chord.name.empty() && levels.chord.name.find("seventh") == std::string::npos && levels.chord.name.find("notes)") == std::string::npos);
    }
  }
  CHECK(without == (std::vector<std::string>{"otonal D𝄫", "utonal B♯"}));
}

// A downward level hangs from the key's own note: no octave shift, for a key's own chord and for a chord read from another note.
TEST(a_downward_chord_hangs_from_the_keys_own_note) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      if (which == Scale::DIAMOND && borrowed) continue;
      Keys keys(which, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!keys.scale.holds(i)) continue;
        const int value = kC + keys.scale.stepOf(i);
        auto levels = chordLevels(keys.scale, std::nullopt, value, 8, {{value, i}});
        if (levels.status != Status::OK) continue;
        CHECK(levels.upper[0] && valueOf(levels.upper[0]) == value && ratioOf(levels.upper[0]) == i);
        for (std::size_t c = 0; c < 4; c++) {
          const auto placed = levels.upper[c];
          if (!placed) continue;
          CHECK(levels.chord.downward ? placed->value <= value : placed->value >= value);
        }
        // The closing note is the key's note an octave above the keyboard's, whichever way the chord goes.
        CHECK(levels.upper[4] && valueOf(levels.upper[4]) == value + kEdo && ratioOf(levels.upper[4]) == i);
      }
    }
  }
}

// The names say what is written; the closing note adds nothing.
TEST(the_names_say_what_is_written) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  CHECK(o.name("C", std::nullopt, 8) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 11) == "C harmonic seventh");
  CHECK(u.name("C", std::nullopt, 11) == "C subharmonic seventh");
  CHECK(o.name("E", std::nullopt, 11).find("E subharmonic seventh") == 0);
  CHECK(o.name("C", "F", 11).find(" / F") != std::string::npos);
  CHECK(o.name("C", "C", 4) == "C harmonic fifth");
  // A fifth is named only where it is written.
  CHECK(o.tenor("F♯↑").columns[1] == std::nullopt);
  CHECK(o.tenor("F♯↑").name == "F♯↑");
  CHECK(o.tenor("C").name == "C harmonic fifth");
  CHECK(o.tenor("E").name == "E subharmonic fifth");
  CHECK(u.tenor("C").name == "C subharmonic fifth");
}

// A bass key writes the Tenor on its note an octave above the Bass: the fifth above it, or below it for a downward Tenor.
TEST(the_bass_key_writes_a_tenor_in_the_octave_above_it) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  auto show = [](const Tenor & t) { return spelled(t.columns[0]) + " " + spelled(t.columns[1]); };
  CHECK(show(o.tenor("C")) == "C3 G3");
  CHECK(!o.tenor("C").downward);
  CHECK(show(o.tenor("E")) == "E3 A2");
  CHECK(o.tenor("E").downward);
  CHECK(show(u.tenor("C")) == "C3 F2");
  CHECK(u.tenor("C").downward);
  // The closing note is the anchor an octave up.
  CHECK(spelled(o.tenor("C").closing) == "C4");
  CHECK(spelled(o.tenor("E").closing) == "E4");
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i)) continue;
      const int bass = kC - kBass + keys.scale.stepOf(i);
      auto tenor = bassTenor(keys.scale, bass, {{bass, i}});
      CHECK(tenor.columns.size() == 2);
      if (tenor.columns.size() != 2) continue;
      CHECK(tenor.columns[0] && valueOf(tenor.columns[0]) == bass + kEdo && ratioOf(tenor.columns[0]) == i);
      CHECK(valueOf(tenor.closing) == bass + 2 * kEdo);
      if (!tenor.columns[1]) continue;
      const int fifth = tenor.downward ? valueOf(tenor.columns[0]) - valueOf(tenor.columns[1]) : valueOf(tenor.columns[1]) - valueOf(tenor.columns[0]);
      // A fifth, or a fourth where the chord has the note from the other end.
      CHECK(fifth == 31 || fifth == 22);
    }
  }
}

// At the triad width the bass key decides the Tenor's kind from the triad the same key gives there.
TEST(the_tenor_agrees_with_the_triad) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i) || keys.scale.isBorrowed(i)) continue;
      const int bass = kC - kBass + keys.scale.stepOf(i);
      const int key = kC + keys.scale.stepOf(i);
      auto triad = chordLevels(keys.scale, std::nullopt, key, 7, {{key, i}});
      if (triad.status != Status::OK) continue;
      CHECK(bassTenor(keys.scale, bass, {{bass, i}}, 7).downward == triad.chord.downward);
    }
  }
}

// The notes of a stack start in order from the lowest to the highest, a few milliseconds apart and softer as they rise.
TEST(a_stack_starts_from_the_lowest_to_the_highest_at_random_intervals) {
  CHECK(kStaggerMinSeconds > 0.0 && kStaggerMinSeconds < kStaggerMaxSeconds);
  CHECK(kLowerTenorPercent > kUpperTenorPercent && kUpperTenorPercent + kTenorJitter < kLowerTenorPercent - kTenorJitter + 10);
  Keys o(Scale::OTONAL);
  std::vector<std::vector<double>> entries;
  for (int n = 0; n < 10; n++) {
    auto tenor = o.tenor("C");
    // Pitch order: the lower note first on an upward Tenor.
    const auto & lower = tenor.spread[0];
    const auto & higher = tenor.spread[1];
    const auto & closing = tenor.spread[2];
    CHECK(tenor.bass.seconds == 0.0 && std::abs(tenor.bass.percent - kFirstPercent) <= kFirstJitter); // the Bass is on the row
    CHECK(lower.seconds >= kStaggerMinSeconds && lower.seconds <= kStaggerMaxSeconds);
    CHECK(higher.seconds - lower.seconds >= kStaggerMinSeconds - 1e-9 && higher.seconds - lower.seconds <= kStaggerMaxSeconds + 1e-9);
    CHECK(closing.seconds - higher.seconds >= kStaggerMinSeconds - 1e-9 && closing.seconds - higher.seconds <= kStaggerMaxSeconds + 1e-9);
    CHECK(std::abs(lower.percent - kLowerTenorPercent) <= kTenorJitter);
    CHECK(std::abs(higher.percent - kUpperTenorPercent) <= kTenorJitter);
    entries.push_back({lower.seconds, higher.seconds, closing.seconds, static_cast<double>(lower.percent), static_cast<double>(higher.percent)});
  }
  // The entries are not all alike.
  bool all_alike = true;
  for (auto & e : entries) all_alike = all_alike && e == entries[0];
  CHECK(!all_alike);
  // A downward Tenor starts with the fifth below the anchor, then the anchor.
  auto down = o.tenor("E");
  CHECK(down.downward && down.spread[1].seconds < down.spread[0].seconds);
  // The same seed gives the same entries.
  seedHumanizer(7);
  auto first = o.tenor("C");
  seedHumanizer(7);
  auto again = o.tenor("C");
  for (std::size_t i = 0; i < 3; i++) CHECK(first.spread[i].seconds == again.spread[i].seconds && first.spread[i].percent == again.spread[i].percent);
  // A whole stack: the first note on the row within three percent, the rest later, in order.
  for (int n = 0; n < 20; n++) {
    auto spread = humanize({StackRole::FIRST, StackRole::LOWER_TENOR, StackRole::UPPER_TENOR});
    CHECK(spread[0].seconds == 0.0 && std::abs(spread[0].percent - kFirstPercent) <= kFirstJitter);
    CHECK(spread[1].seconds > spread[0].seconds && spread[2].seconds > spread[1].seconds);
  }
  // The Tenor a chord key writes at four columns is spread the same way, the lowest note first.
  for (const char * key : {"C", "E"}) {
    auto levels = o.levels(key, std::nullopt, 4);
    CHECK(levels.spread.size() == 3);
    const bool downwards = levels.chord.downward;
    const std::size_t lower = downwards ? 1 : 0;
    const std::size_t higher = downwards ? 0 : 1;
    CHECK(levels.spread[lower].seconds < levels.spread[higher].seconds && levels.spread[higher].seconds < levels.spread[2].seconds);
  }
  CHECK(o.levels("C", std::nullopt, 8).spread.empty());
}

// No gamut interval between the bass and the key's note: the chord key writes the key's note alone.
TEST(no_interval_of_the_gamut_gives_the_keys_note_alone) {
  Keys k(Scale::OTONAL);
  auto none = k.levels("F♭", "A", 8);
  CHECK(none.status == Status::NO_CHORD_OVER_BASS);
  CHECK(spelled(none.upper[0]) == "F♭4");
  for (std::size_t i = 1; i < none.upper.size(); i++) CHECK(!none.upper[i]);
  // At a width of four it is the Tenor's anchor alone.
  auto three = k.levels("F♭", "A", 4);
  CHECK(three.status == Status::NO_CHORD_OVER_BASS);
  CHECK(spelled(three.upper[0]) == "F♭3" && !three.upper[1]);
}

// The bass commits the Tenor's kind and the chord follows it; nothing the chord key does changes the Tenor.
TEST(the_chord_follows_the_kind_the_bass_committed_to) {
  Keys k(Scale::OTONAL);
  CHECK(join(k.row("C", "F", 8, false, true)) == "F2 F3 C4 C4 E4 G4 A♯↑4 C5");
  // E bass and C key: the bass committed downward, so the chord is read from C downward, the E subharmonic seventh.
  auto e = k.levels("C", "E", 8);
  CHECK(e.status == Status::OK && e.chord.downward);
  CHECK(e.chord.name.find("E subharmonic seventh from C") == 0);
  CHECK(join(k.row("C", "E", 8, false, true)) == "E2 E3 A2 C4 A3 G♭↓3 E3 C5");
  CHECK(k.levels("C", "D", 8).chord.name.find("D subharmonic 7sus2 from C") == 0);
  for (const char * bass : {"C", "E", "G", "F", "D"}) {
    for (const char * chord : {"C", "E", "G", "A", "D"}) {
      if (!k.has(bass) || !k.has(chord)) continue;
      for (int width : {7, 8, 11}) {
        auto row = k.row(chord, bass, width, false, true);
        auto tenor = k.tenor(bass, width);
        CHECK(row[1] == spelled(tenor.columns[0]) && row[2] == spelled(tenor.columns[1]));
      }
    }
  }
}

// A bass under a held chord: the Tenor has the chord's kind where the bass is its fundamental, else the bass key's rule.
TEST(a_bass_under_a_held_chord_keeps_the_chord) {
  Keys k(Scale::OTONAL);
  auto held = k.levels("C", std::nullopt, 8).chord;
  auto show = [](const Tenor & t) { return spelled(t.columns[0]) + " " + spelled(t.columns[1]); };
  auto under = bassTenorUnder(k.scale, k.bassKey("F"), &held, {{k.bassKey("F"), k.noteOf("F").value_or(0)}});
  CHECK(show(under) == "F3 C4");
  auto e = bassTenorUnder(k.scale, k.bassKey("E"), &held, {{k.bassKey("E"), k.noteOf("E").value_or(0)}});
  CHECK(show(e) == show(k.tenor("E")));
  CHECK(show(bassTenorUnder(k.scale, k.bassKey("E"), nullptr, {{k.bassKey("E"), k.noteOf("E").value_or(0)}})) == show(k.tenor("E")));
}

// A key gives its own chord at every width from eight: the same Alto and closing note, with the Soprano when Shift is held.
TEST(a_key_gives_its_own_chord_at_every_width) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      if (which == Scale::DIAMOND && borrowed) continue;
      Keys k(which, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!k.scale.holds(i) || k.scale.isBorrowed(i)) continue;
        const int value = kC + k.scale.stepOf(i);
        auto alto = chordLevels(k.scale, std::nullopt, value, 8, {{value, i}});
        if (alto.status != Status::OK) continue;
        auto wide = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}});
        auto soprano = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}}, true);
        CHECK(wide.chord.notes == alto.chord.notes);
        CHECK(wide.from == 0 && wide.to == 5);
        for (std::size_t c = 0; c < 5; c++) CHECK(wide.upper[c] && alto.upper[c] && valueOf(wide.upper[c]) == valueOf(alto.upper[c]));
        // Shift never changes the Alto.
        for (std::size_t c = 0; c < 4; c++) CHECK(valueOf(soprano.upper[c]) == valueOf(alto.upper[c]));
      }
    }
  }
}

// The harmonic fifteenth, 8:9:10:12:14:15, and its mirror are in the library; the mirror hangs from its first note.
TEST(the_library_has_the_fifteenths_in_both_directions) {
  Keys o(Scale::OTONAL);
  auto find = [&](Kind kind, const char * degree) -> const Entry * {
    for (auto entry : o.scale.chordsOf(o.noteOf(degree).value_or(0), 6)) {
      if (entry->kind == kind) return entry;
    }
    return nullptr;
  };
  auto up = find(Kind::HARMONIC_FIFTEENTH, "C");
  CHECK(up != nullptr);
  if (up) {
    CHECK(up->notes.size() == 6 && o.scale.chordName(*up) == "C harmonic fifteenth");
    std::vector<std::string> notes;
    for (auto note : up->notes) notes.emplace_back(gamut::kExtendedDiamond[note].spelling);
    std::sort(notes.begin(), notes.end());
    auto want = std::vector<std::string>{"A♯↑", "B", "C", "D", "E", "G"};
    std::sort(want.begin(), want.end());
    CHECK(notes == want);
  }
  auto down = find(Kind::SUBHARMONIC_FIFTEENTH, "B");
  CHECK(down != nullptr);
  if (down) CHECK(o.scale.chordName(*down) == "B subharmonic fifteenth");
  CHECK(directionOf(Kind::HARMONIC_FIFTEENTH) == Direction::UPWARD);
  CHECK(directionOf(Kind::SUBHARMONIC_FIFTEENTH) == Direction::DOWNWARD);
  // Six notes in both, none in the lists of four and five.
  for (auto kind : {Kind::HARMONIC_FIFTEENTH, Kind::SUBHARMONIC_FIFTEENTH}) {
    for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
      for (int size : {4, 5}) {
        for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
          for (auto & entry : degreeChords(scale, i, size)) CHECK(entry.kind != kind);
        }
      }
    }
  }
}

// A downward chord is named by the note it hangs from, of any size; "from X" only when it is read from another note.
TEST(a_downward_chord_is_named_by_the_note_it_hangs_from) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which, which != Scale::DIAMOND);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.holds(i)) continue;
      const int value = kC + k.scale.stepOf(i);
      for (int size : {4, 5, 6}) {
        auto result = complete(k.scale, {value}, size, {{value, i}});
        for (auto & chord : result.chords) {
          CHECK(chord.name.find("subharmonic harmonic") == std::string::npos);
          if (!chord.downward || chord.triad) continue;
          // A downward chord played from one note hangs from it unless it says it is read from it.
          const bool from = chord.name.find(" from ") != std::string::npos;
          CHECK(from == (chord.root != i));
          // Its first column is the played note; the note it hangs from is the highest of its notes.
          const auto & notes = chord.notes;
          if (!from) CHECK(notes[0] == *std::max_element(notes.begin(), notes.end()));
        }
      }
    }
  }
  Keys o(Scale::OTONAL);
  CHECK(o.name("D", std::nullopt, 11, true) == "D subharmonic ninth");
  CHECK(o.name("B", std::nullopt, 11, true) == "B subharmonic ninth");
  CHECK(o.name("E", std::nullopt, 11, true) == "E subharmonic 7♯9 with fifth (borrowed)");
  CHECK(o.name("G", std::nullopt, 11, true) == "G subharmonic septimal minor ninth (borrowed)");
  // Read from another note of the chord, it says so.
  CHECK(o.name("B♭", std::nullopt, 11, true) == "D subharmonic ninth from B♭");
  // The chord a key reads from itself, the larger one too: the diamond's E♭ reads a downward chord from E♭, not from the C it lies on.
  Keys d(Scale::DIAMOND, false);
  CHECK(d.name("E♭", std::nullopt, 11, true) == "G subharmonic major ninth from E♭");
}

// An extra note of an upward chord goes in the lowest octave above every Alto note (and the extra before it); one of a downward
// chord hangs from the Soprano's anchor, where the old Soprano had it.
TEST(the_extra_notes_are_in_the_lowest_octave_above_the_alto_or_hang_from_the_anchor) {
  Keys d(Scale::DIAMOND, false);
  // The diamond's A: Alto A4 C5 E5 F5, so the ninth G is G5, not G6, and the seventh D♯ above it.
  CHECK(join(d.row("A", std::nullopt, 11, true)) == "– – – A4 C5 E5 F5 A5 G5 – A6");
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which, which != Scale::DIAMOND);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.holds(i)) continue;
      const int value = kC + k.scale.stepOf(i);
      auto plain = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}});
      auto shifted = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}}, true);
      if (shifted.closing >= 0 || plain.status != Status::OK) continue;
      const int top = *std::max_element(plain.chord.notes.begin(), plain.chord.notes.end());
      int above = top;
      for (std::size_t c = kAltoColumns + kClosingColumns; c < kAltoColumns + kSopranoColumns; c++) {
        if (!shifted.upper[c]) continue;
        const int v = valueOf(shifted.upper[c]);
        if (plain.chord.downward) {
          CHECK(v < value + kEdo && v > value + kEdo - 2 * kEdo);
        } else {
          CHECK(v > above && v - kEdo <= above);
          above = v;
        }
      }
    }
  }
}

namespace {
// What a bass key's Tenor shows: its two notes and its name.
std::string tenorShown(const Keys & keys, const char * bass, int width = kMaxCursorWidth) {
  auto t = keys.tenor(bass, width);
  return spelled(t.columns[0]) + " " + spelled(t.columns[1]) + " | " + t.name;
}
// Whether a gamut note is one of a chord's notes, octaves ignored.
bool inChord(const Completion & chord, std::size_t note) {
  return std::any_of(chord.ratios.begin(), chord.ratios.end(), [&](std::size_t in) { return gamut::kExtendedDiamond[in].ratio.reduced() == gamut::kExtendedDiamond[note].ratio.reduced(); });
}
} // namespace

// The Tenor is built from the key's chord: the fifth from the anchor in the chord's direction if the chord has it, else the fourth, else the anchor alone.
TEST(the_tenor_follows_the_chord_of_its_key) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  Keys d(Scale::DIAMOND);
  // The fifth, both directions.
  CHECK(tenorShown(o, "C") == "C3 G3 | C harmonic fifth");
  CHECK(tenorShown(o, "E") == "E3 A2 | E subharmonic fifth");
  // The fourth, both directions, named by the fifth it is read from.
  CHECK(tenorShown(o, "F♭") == "F♭3 B𝄫3 | B𝄫 harmonic fifth from F♭ (borrowed)");
  CHECK(tenorShown(o, "G𝄪") == "G𝄪3 D𝄪3 | D𝄪 subharmonic fifth from G𝄪");
  CHECK(tenorShown(u, "F𝄫") == "F𝄫3 A♭↑3 | A♭↑ harmonic fifth from F𝄫");
  CHECK(tenorShown(u, "G♯") == "G♯3 D♯3 | D♯ subharmonic fifth from G♯ (borrowed)");
  CHECK(tenorShown(d, "E♭") == "E♭3 A♭3 | A♭ harmonic fifth from E♭");
  // Neither: the anchor alone.
  CHECK(tenorShown(o, "B♭") == "B♭3 – | B♭");
  CHECK(tenorShown(o, "F♯↑") == "F♯↑3 – | F♯↑");
  CHECK(tenorShown(d, "B𝄫") == "B𝄫3 – | B𝄫");
  // Without borrowed chords F♭ has no partner.
  Keys plain(Scale::OTONAL, false);
  CHECK(plain.tenor("F♭").columns[1] == std::nullopt);
  // The Tenor of a chord key is the same.
  CHECK(o.levels("F♭", std::nullopt, kTenorWidth).chord.name == "B𝄫 harmonic fifth from F♭ (borrowed)");
  CHECK(spelled(o.levels("F♭", std::nullopt, kTenorWidth).upper[1]) == "B𝄫3");
}

// At the triad width the rule is applied to the triad the key gives there.
TEST(the_tenor_follows_the_triad_at_the_triad_width) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i)) continue;
      const int bass = kC - kBass + keys.scale.stepOf(i);
      const int key = kC + keys.scale.stepOf(i);
      auto triad = chordLevels(keys.scale, std::nullopt, key, 7, {{key, i}});
      auto tenor = bassTenor(keys.scale, bass, {{bass, i}}, 7);
      if (triad.status != Status::OK || !tenor.columns[1]) continue;
      CHECK(inChord(triad.chord, tenor.columns[1]->ratio));
    }
  }
}

// No Tenor holds a note outside its key's chord, borrowed chords on or off.
TEST(no_tenor_holds_a_note_outside_its_chord) {
  for (bool borrowed : {true, false}) {
    for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
      Keys keys(which, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!keys.scale.holds(i)) continue;
        const int bass = kC - kBass + keys.scale.stepOf(i);
        const int key = kC + keys.scale.stepOf(i);
        auto alto = chordLevels(keys.scale, std::nullopt, key, kMaxCursorWidth, {{key, i}});
        auto tenor = bassTenor(keys.scale, bass, {{bass, i}});
        if (alto.status != Status::OK) continue;
        CHECK(tenor.downward == alto.chord.downward);
        if (!tenor.columns[1]) continue;
        CHECK(inChord(alto.chord, tenor.columns[1]->ratio));
        // The partner is written on the side of the chord's direction.
        CHECK(tenor.downward == (tenor.columns[1]->value < tenor.columns[0]->value));
      }
    }
  }
}
