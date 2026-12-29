#include "TestFramework.h"

#include "../src/model/Chords.h"

#include <map>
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

ScaleChords scaleOf(Scale scale) { return ScaleChords(scale, Tuning::EDO53, 0); }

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
  explicit Keys(Scale s) : which(s), scale(scaleOf(s)) {}

  // The gamut note a spelling is in this scale.
  std::optional<std::size_t> noteOf(const char * spelling) const {
    auto side = which == Scale::UTONAL ? GamutSide::UTONAL : GamutSide::OTONAL;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      auto & note = gamut::kExtendedDiamond[i];
      if (note.spelling == spelling && (note.side == GamutSide::BOTH || note.side == side) && scale.offers(i)) return i;
    }
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (gamut::kExtendedDiamond[i].spelling == spelling && scale.offers(i)) return i;
    }
    return std::nullopt;
  }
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
  Tenor tenor(const char * bass) const { return bassTenor(scale, bassKey(bass), {{bassKey(bass), noteOf(bass).value_or(0)}}); }
  Levels shiftedBass(const char * bass, int width) const {
    return shiftedBassLevels(scale, bassKey(bass), width, {{bassKey(bass), noteOf(bass).value_or(0)}});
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

// The acceptance rows: keyboard octave 4; "–" is an empty column.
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
  // The seventh and the fifth are supporting notes, which have no key.
  CHECK(at9("B♭", std::nullopt, false, false) == "– – – B♭4 D5 F↑5 A♭↓5 B♭5 – – –");
  // A key whose chord ends at the Tenor has its note alone.
  CHECK(join(Keys(Scale::DIAMOND).row("D♯", std::nullopt, 11, false, false)) == "– – – D♯4 – – – – – – –");
  CHECK(at9("D𝄪", std::nullopt, false, false) == "– – – D𝄪4 B♯3 G𝄪3 F♯↑3 D𝄪5 – – –");
  CHECK(o.name("C", std::nullopt, 11) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 11, true) == "C harmonic ninth");
  CHECK(o.name("F", std::nullopt, 11, true) == "F harmonic ninth");
  CHECK(o.name("B", std::nullopt, 11, true) == "B subharmonic ninth");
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
  CHECK(join(o.row("A", std::nullopt, 7)) == "– – – A4 C♯5 E5 A5");
  CHECK(join(o.row("C", std::nullopt, 8)) == "– – – C4 E4 G4 A♯↑4 C5");
  CHECK(join(o.row("C", "F", 4, false, true)) == "F2 C3 G3 C4");
  // The Tenor's closing note is in the first Alto column, and a chord key written after it replaces it.
  CHECK(join(o.row(std::nullopt, "F", 11, false, true)) == "F2 F3 C4 F4 – – – – – – –");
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
  CHECK(join(Row{spelled(o.shiftedBass("B", 8).upper[1]), spelled(o.shiftedBass("B", 8).upper[2]), spelled(o.shiftedBass("B", 8).upper[3])}) == "B3 E3 B4");
  CHECK(o.shiftedBass("B", 8).chord.name == "B subharmonic fifth");
  CHECK(o.shiftedBass("F♯↑", 8).chord.name == "F♯↑ harmonic fifth");
  CHECK(u.shiftedBass("C", 8).chord.name == "C subharmonic fifth");
  // A note that anchors nothing: its own name.
  CHECK(Keys(Scale::DIAMOND).shiftedBass("F♯↑", 8).chord.name == "F♯↑");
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
  Keys d(Scale::DIAMOND);
  auto none = d.levels("E", std::nullopt, 11, true);
  CHECK(none.status == Status::OK && none.message == "No larger chord" && none.closing == 4 && none.to == 5);
  CHECK(none.chord.name == d.name("E", std::nullopt, 11));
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
    Keys k(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.offers(i)) continue;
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
  CHECK(o.name("A", std::nullopt, 11, true) == "A harmonic ninth");
  CHECK(o.name("E", std::nullopt, 11, true) == "E harmonic ninth");
  // A key whose Alto is in no ninth takes the first other five-note chord of the library.
  CHECK(o.name("D♭↓", std::nullopt, 11, true) == "D♭↓ 7♯9 with fifth");
  // The diamond has neither the ninth nor the fifteenth of C.
  Keys d(Scale::DIAMOND);
  CHECK(d.name("C", std::nullopt, 11, true) == "C 7♯9 with fifth");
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
      if (!keys.scale.offers(i)) continue;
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
  CHECK(has(names({"C"}, 5), "A minor ninth from C"));
  // The downward forms of the two ninths, which are not their own mirrors, hang from the played note.
  CHECK(has(names({"F"}, 5), "G subharmonic minor ninth from F"));
  CHECK(has(names({"C"}, 5), "D subharmonic septimal minor ninth from C"));
  // The minor seventh is its own mirror: no subharmonic form.
  for (auto & name : names({"A"}, 4)) CHECK(name.find("subharmonic minor seventh") == std::string::npos);
}

// The triad width gives the anchored chord without its seventh, and in otonal and utonal nothing where the chord ends at the Tenor.
TEST(a_key_gives_the_triad_it_anchors) {
  Keys o(Scale::OTONAL);
  CHECK(o.name("A", std::nullopt, 7) == "A harmonic triad");
  CHECK(o.name("G", std::nullopt, 7) == "G harmonic triad");
  CHECK(join(o.row("C", std::nullopt, 7)) == "– – – C4 E4 G4 C5");
  Keys u(Scale::UTONAL);
  CHECK(join(u.row("C", std::nullopt, 7)) == "– – – C4 A♭3 F3 C5");
  CHECK(u.name("C", std::nullopt, 7) == "C subharmonic triad");
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (auto i : scaleGamutIndices(which)) {
      const int value = kC + keys.scale.stepOf(i);
      auto levels = chordLevels(keys.scale, std::nullopt, value, 7, {{value, i}});
      const auto anchored = anchoredChords(which, i);
      CHECK(levels.upper.size() == 4 && levels.upper[0] && valueOf(levels.upper[0]) == value);
      if (anchored.empty() || anchored[0].notes.size() < 3) {
        CHECK(levels.status == Status::NO_CHORD);
        CHECK(!levels.upper[1] && !levels.upper[2] && !levels.upper[3]);
        continue;
      }
      CHECK(levels.status == Status::OK && levels.upper[1] && levels.upper[2]);
      CHECK(levels.chord.notes.size() == 3);
      // The triad's closing note is the one the Alto's would be.
      CHECK(spelled(levels.upper[3]) == spelled(Placed{value + kEdo, i}));
      CHECK(levels.chord.name.find("harmonic triad") != std::string::npos);
    }
  }
}

// A downward level hangs from the key's own note: no octave shift, for a key's own chord and for a chord read from another note.
TEST(a_downward_chord_hangs_from_the_keys_own_note) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.offers(i)) continue;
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

// The names say what is written; the closing note adds nothing.
TEST(the_names_say_what_is_written) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  CHECK(o.name("C", std::nullopt, 8) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 11) == "C harmonic seventh");
  CHECK(u.name("C", std::nullopt, 11) == "C subharmonic seventh");
  CHECK(o.name("E", std::nullopt, 11) == "E harmonic seventh");
  CHECK(o.name("C", "F", 11).find(" / F") != std::string::npos);
  CHECK(o.name("C", "C", 4) == "C harmonic fifth");
  // A fifth is named only where it is written.
  Keys d(Scale::DIAMOND);
  CHECK(d.tenor("F♯↑").columns[1] == std::nullopt);
  CHECK(d.tenor("F♯↑").name == "F♯↑");
  CHECK(o.tenor("C").name == "C harmonic fifth");
  CHECK(o.tenor("B").name == "B subharmonic fifth");
  CHECK(u.tenor("C").name == "C subharmonic fifth");
}

// A bass key writes the Tenor on its note an octave above the Bass: the fifth above it, or below it for a downward Tenor.
TEST(the_bass_key_writes_a_tenor_in_the_octave_above_it) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  auto show = [](const Tenor & t) { return spelled(t.columns[0]) + " " + spelled(t.columns[1]); };
  CHECK(show(o.tenor("C")) == "C3 G3");
  CHECK(!o.tenor("C").downward);
  CHECK(show(o.tenor("B")) == "B3 E3");
  CHECK(o.tenor("B").downward);
  CHECK(show(u.tenor("C")) == "C3 F2");
  CHECK(u.tenor("C").downward);
  // The closing note is the anchor an octave up.
  CHECK(spelled(o.tenor("C").closing) == "C4");
  CHECK(spelled(o.tenor("B").closing) == "B4");
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.offers(i)) continue;
      const int bass = kC - kBass + keys.scale.stepOf(i);
      auto tenor = bassTenor(keys.scale, bass, {{bass, i}});
      CHECK(tenor.columns.size() == 2);
      if (tenor.columns.size() != 2) continue;
      CHECK(tenor.columns[0] && valueOf(tenor.columns[0]) == bass + kEdo && ratioOf(tenor.columns[0]) == i);
      // A supporting note is no root: it is one note.
      CHECK(tenor.closing.has_value() == isRoot(which, i));
      if (!tenor.closing) continue;
      CHECK(valueOf(tenor.closing) == bass + 2 * kEdo);
      if (!tenor.columns[1]) continue;
      const int fifth = tenor.downward ? valueOf(tenor.columns[0]) - valueOf(tenor.columns[1]) : valueOf(tenor.columns[1]) - valueOf(tenor.columns[0]);
      CHECK(fifth == 31);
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
  auto down = o.tenor("B");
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
  for (const char * key : {"C", "B"}) {
    auto levels = o.levels(key, std::nullopt, 4);
    CHECK(levels.spread.size() == 3);
    const bool downwards = levels.chord.downward;
    const std::size_t lower = downwards ? 1 : 0;
    const std::size_t higher = downwards ? 0 : 1;
    CHECK(levels.spread[lower].seconds < levels.spread[higher].seconds && levels.spread[higher].seconds < levels.spread[2].seconds);
  }
  // So is an Alto with its closing note, each note near the velocity played.
  for (const char * key : {"C", "B"}) {
    auto levels = o.levels(key, std::nullopt, 8);
    CHECK(levels.spread.size() == levels.upper.size());
    std::map<int, Spread> rising;
    for (std::size_t i = 0; i < levels.spread.size(); i++) {
      if (levels.upper[i]) rising[levels.upper[i]->value] = levels.spread[i];
    }
    CHECK(rising.size() == 5 && rising.begin()->second.seconds == 0.0);
    double before = -1.0;
    for (auto & [value, spread] : rising) {
      CHECK(spread.seconds > before && std::abs(spread.percent - kAltoPercent) <= kAltoJitter);
      before = spread.seconds;
    }
  }
}

// A bass that shares no interval of the gamut with the chord key's note stands in the name alone, whatever the two are.
TEST(no_bass_keeps_a_chord_key_from_its_chord) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    for (auto root : scaleGamutIndices(scale)) {
      const int key = 5 * 53 + chords.stepOf(root);
      for (int width : {kTenorWidth, kTriadWidth, kAltoWidth}) {
        seedHumanizer(1);
        const auto alone = chordLevels(chords, std::nullopt, key, width, {{key, root}});
        for (std::size_t bass_ratio = 0; bass_ratio < gamut::kExtendedDiamond.size(); bass_ratio++) {
          const int bass = 3 * 53 + chords.stepOf(bass_ratio);
          const auto over = chordLevels(chords, bass, key, width, {{key, root}, {bass, bass_ratio}});
          CHECK(over.status == alone.status && over.message == alone.message);
          CHECK(over.upper.size() == alone.upper.size());
          for (std::size_t i = 0; i < std::min(over.upper.size(), alone.upper.size()); i++) {
            const auto & with_bass = over.upper[i];
            const auto & without = alone.upper[i];
            CHECK(with_bass.has_value() == without.has_value());
            if (with_bass && without) CHECK(with_bass->value == without->value && with_bass->ratio == without->ratio);
          }
          CHECK(over.chord.name.rfind(alone.chord.name, 0) == 0);
        }
      }
    }
  }
  Keys k(Scale::OTONAL);
  CHECK(k.name("F♯↑", "G♯", 8) == "F♯↑ harmonic seventh / G♯");
}

// The bass names the chord and changes none of its notes, and the chord key changes none of the bass's.
TEST(the_bass_and_the_chord_key_each_give_their_own) {
  Keys k(Scale::OTONAL);
  CHECK(join(k.row("C", "F", 8, false, true)) == "F2 F3 C4 C4 E4 G4 A♯↑4 C5");
  CHECK(join(k.row("C", "E", 8, false, true)) == "E2 E3 B3 C4 E4 G4 A♯↑4 C5");
  CHECK(k.name("C", "E", 8) == "C harmonic seventh / E");
  CHECK(k.name("E", "C", 8) == "E harmonic seventh / C");
  CHECK(k.name("E", "E", 8) == "E harmonic seventh");
  for (const char * bass : {"C", "E", "G", "F", "D"}) {
    for (const char * chord : {"C", "E", "G", "A", "D"}) {
      const auto alone = k.levels(chord, std::nullopt, 8).chord;
      for (int width : {7, 8, 11}) {
        auto row = k.row(chord, bass, width, false, true);
        auto tenor = k.tenor(bass);
        CHECK(row[1] == spelled(tenor.columns[0]) && row[2] == spelled(tenor.columns[1]));
        const auto over = k.levels(chord, bass, width).chord;
        CHECK(over.notes == std::vector<int>(alone.notes.begin(), alone.notes.begin() + static_cast<std::ptrdiff_t>(over.notes.size())));
        CHECK(std::count(over.name.begin(), over.name.end(), '/') <= 1);
      }
    }
  }
}

// A key gives its own chord at every width from eight: the same Alto and closing note, with the Soprano when Shift is held.
TEST(a_key_gives_its_own_chord_at_every_width) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.offers(i)) continue;
      const int value = kC + k.scale.stepOf(i);
      auto alto = chordLevels(k.scale, std::nullopt, value, 8, {{value, i}});
      if (alto.status != Status::OK) continue;
      auto wide = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}});
      auto soprano = chordLevels(k.scale, std::nullopt, value, 11, {{value, i}}, true);
      CHECK(wide.chord.notes == alto.chord.notes);
      CHECK(wide.from == 0 && wide.to == 5);
      for (std::size_t c = 0; c < 5; c++) CHECK(wide.upper[c].has_value() == alto.upper[c].has_value() && valueOf(wide.upper[c]) == valueOf(alto.upper[c]));
      // Shift never changes the Alto.
      for (std::size_t c = 0; c < 4; c++) CHECK(valueOf(soprano.upper[c]) == valueOf(alto.upper[c]));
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
    Keys k(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.offers(i)) continue;
      const int value = kC + k.scale.stepOf(i);
      for (int size : {4, 5, 6}) {
        auto result = complete(k.scale, {value}, size, {{value, i}});
        for (auto & chord : result.chords) {
          CHECK(chord.name.find("subharmonic harmonic") == std::string::npos);
          if (!chord.downward) continue;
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
  CHECK(o.name("F↓", std::nullopt, 11, true) == "F↓ subharmonic ninth");
}

// An extra note of an upward chord goes in the lowest octave above every Alto note (and the extra before it); one of a downward
// chord hangs from the Soprano's anchor, where the old Soprano had it.
TEST(the_extra_notes_are_in_the_lowest_octave_above_the_alto_or_hang_from_the_anchor) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!k.scale.offers(i)) continue;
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

TEST(the_columns_of_a_chord_are_the_bass_keys_and_then_the_chord_keys) {
  // The last of a chord key's columns (but at the widest) is a closing note.
  CHECK(cursorColumns(1).lower == 0 && cursorColumns(1).upper == 1);
  CHECK(cursorColumns(4).lower == 1 && cursorColumns(4).upper == 3);
  CHECK(cursorColumns(8).lower == 3 && cursorColumns(8).upper == 5);
  CHECK(cursorColumns(11).lower == 3 && cursorColumns(11).upper == 8); // the Alto, the Soprano's three and its closing note
}
