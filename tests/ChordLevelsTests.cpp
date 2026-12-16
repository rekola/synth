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
  Levels levels(const char * chord, std::optional<const char *> bass, int width, bool raised = false) const {
    return chordLevels(scale, bass ? std::optional<int>(bassKey(*bass)) : std::nullopt, chordKey(chord), width, known(chord, bass), raised);
  }
  Tenor tenor(const char * bass, int width = kMaxCursorWidth) const { return bassTenor(scale, bassKey(bass), {{bassKey(bass), noteOf(bass).value_or(0)}}, width); }
  // What a bass key moved up one register writes: the Tenor and above it, after the (unwritten) Bass column.
  Row raisedBass(const char * bass, int width) const {
    auto levels = raisedBassLevels(scale, bassKey(bass), width, {{bassKey(bass), noteOf(bass).value_or(0)}});
    Row out = {"–"};
    for (auto & column : levels.upper) out.push_back(spelled(column));
    while (static_cast<int>(out.size()) < width) out.push_back("–");
    return out;
  }
  // What the cursor of a width holds when the bass key is pressed first and then the chord key: the Bass and the
  // Tenor are the bass key's alone, the others the chord key's.
  Row row(std::optional<const char *> chord, std::optional<const char *> bass, int width, bool raised = false) const {
    auto columns = cursorColumns(width);
    Row out;
    if (columns.lower > 0) out.push_back(bass ? spelled(Placed{bassKey(*bass), noteOf(*bass).value_or(0)}) : "–");
    if (columns.lower > kBassColumns) {
      for (int i = 0; i < kTenorColumns; i++) out.push_back(bass ? spelled(tenor(*bass, width).columns[static_cast<std::size_t>(i)]) : "–");
    }
    if (chord) {
      auto made = levels(*chord, bass, width, raised);
      for (std::size_t i = 0; i < made.upper.size(); i++) out.push_back(i >= made.from && i < made.to ? spelled(made.upper[i]) : "–");
    } else {
      for (int i = 0; i < columns.upper; i++) out.push_back("–");
    }
    return out;
  }
  std::string name(const char * chord, std::optional<const char *> bass, int width, bool raised = false) const { return levels(chord, bass, width, raised).chord.name; }
};

} // namespace

TEST(the_cursor_has_five_widths_and_steps_through_them) {
  CHECK(kMaxCursorWidth == 12);
  const std::vector<int> widths = {1, 4, 6, 8, 12};
  for (std::size_t i = 0; i + 1 < widths.size(); i++) {
    CHECK(widerCursorWidth(widths[i]) == widths[i + 1]);
    CHECK(narrowerCursorWidth(widths[i + 1]) == widths[i]);
  }
  CHECK(widerCursorWidth(12) == 12);
  CHECK(narrowerCursorWidth(1) == 1);
  // A width that is none of them is the next one down.
  const std::vector<std::pair<int, int>> snapped = {{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 4}, {5, 4}, {6, 6}, {7, 6}, {8, 8}, {11, 8}, {12, 12}, {20, 12}};
  for (auto [asked, got] : snapped) {
    CHECK(cursorWidthOrBelow(asked) == got);
    CHECK(cursorColumns(asked).lower == cursorColumns(got).lower && cursorColumns(asked).upper == cursorColumns(got).upper);
  }
  // The columns: a bass key's, then a chord key's.
  CHECK(cursorColumns(1).lower == 0 && cursorColumns(1).upper == 1);
  CHECK(cursorColumns(4).lower == 1 && cursorColumns(4).upper == 3);
  CHECK(cursorColumns(6).lower == 3 && cursorColumns(6).upper == 3);
  CHECK(cursorColumns(8).lower == 3 && cursorColumns(8).upper == 5);
  CHECK(cursorColumns(12).lower == 3 && cursorColumns(12).upper == 9);
  for (int width : widths) {
    if (width > 1) CHECK(cursorColumns(width).lower + cursorColumns(width).upper == width);
  }
}

// The acceptance rows: keyboard octave 4, borrowed chords on; "–" is an empty column.
TEST(the_levels_of_the_acceptance_rows) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  // A plain note: the key's own note in octave K and no chord name.
  CHECK(join(o.row("C", std::nullopt, 1)) == "C4");
  CHECK(o.name("C", std::nullopt, 1).empty());
  CHECK(join(o.row(std::nullopt, "C", 4)) == "C2 – – –");
  CHECK(o.tenor("C").name == "C harmonic fifth");
  CHECK(join(o.row("C", std::nullopt, 4)) == "– C3 G3 C4");
  CHECK(o.name("C", std::nullopt, 4) == "C harmonic fifth");
  CHECK(join(o.row("E", std::nullopt, 4)) == "– E3 A2 E4");
  CHECK(o.name("E", std::nullopt, 4) == "E subharmonic fifth");
  CHECK(join(o.row("F♯↑", std::nullopt, 4)) == "– F♯↑3 – F♯↑4");
  CHECK(o.name("F♯↑", std::nullopt, 4) == "F♯↑");
  CHECK(join(o.row("C", "F", 4)) == "F2 C3 G3 C4");
  CHECK(o.name("C", "F", 4) == "C harmonic fifth / F");
  CHECK(join(o.row("A", "A", 6)) == "A2 A3 E4 A4 C5 E5");
  CHECK(o.name("A", "A", 6) == "A minor");
  CHECK(join(o.row("G", "G", 6)) == "G2 G3 D4 G4 B4 D5");
  CHECK(o.name("G", "G", 6) == "G major");
  CHECK(join(o.row("C", "C", 6)) == "C2 C3 G3 C4 E4 G4");
  CHECK(o.name("C", "C", 6) == "C major");
  CHECK(join(o.row("C", "C", 8)) == "C2 C3 G3 C4 E4 G4 A♯↑4 C5");
  CHECK(o.name("C", "C", 8) == "C harmonic seventh");
  // At the full width a chord key writes the Alto alone, and moved up one register the Soprano alone.
  CHECK(join(o.row("C", "C", 12)) == "C2 C3 G3 C4 E4 G4 A♯↑4 – – – – –");
  CHECK(o.name("C", "C", 12) == "C harmonic seventh");
  CHECK(join(o.row("C", std::nullopt, 12, true)) == "– – – – – – – C5 D5 E5 G5 A♯↑5");
  CHECK(o.name("C", std::nullopt, 12, true) == "C harmonic ninth");
  CHECK(join(o.row("D♯", std::nullopt, 12)) == "– – – D♯4 F𝄪4 A♯↑4 D𝄫5 – – – – –");
  CHECK(join(o.row("D♯", std::nullopt, 12, true)) == "– – – – – – – D♯5 – F𝄪5 A♯↑5 D𝄫6");
  CHECK(o.name("D♯", std::nullopt, 12, true) == "D♯ harmonic seventh");
  // A chord with no Soprano of its own has the Soprano's anchor alone.
  CHECK(join(o.row("F♯↑", std::nullopt, 12, true)) == "– – – – – – – F♯↑5 – – – –");
  CHECK(o.name("F♯↑", std::nullopt, 12, true) == "F♯↑ 7♯9");
  CHECK(join(o.row("F♭", std::nullopt, 12)) == "– – – F♭4 G4 B𝄫4 D♭↓5 – – – – –");
  CHECK(o.name("F♭", std::nullopt, 12) == "B𝄫 harmonic seventh from F♭ (borrowed)");
  CHECK(join(u.row("C", std::nullopt, 8)) == "– – – C4 A♭3 F3 E𝄫3 C5");
  CHECK(u.name("C", std::nullopt, 8) == "C subharmonic seventh");
  CHECK(join(u.row("C", "C", 12)) == "C2 C3 F2 C4 A♭3 F3 E𝄫3 – – – – –");
  CHECK(join(u.row("C", "C", 12, true)) == "C2 C3 F2 – – – – C5 B♭↓4 A♭4 F4 E𝄫4");
  CHECK(u.name("C", std::nullopt, 12, true) == "C subharmonic ninth");
  // A bass key moved up one register: the Tenor and the Alto, no Bass.
  CHECK(join(o.raisedBass("C", 4)) == "– C3 G3 C4");
  CHECK(join(o.raisedBass("C", 6)) == "– C3 G3 C4 E4 G4");
  CHECK(join(o.raisedBass("C", 8)) == "– C3 G3 C4 E4 G4 A♯↑4 C5");
  CHECK(join(o.raisedBass("C", 12)) == "– C3 G3 C4 E4 G4 A♯↑4 – – – – –");
  CHECK(join(o.raisedBass("E", 8)) == "– E3 A2 E4 C4 A3 G♭↓3 E5");
  // Moved up past what the cursor covers, a chord key writes nothing and says so.
  for (int width : {6, 8}) {
    auto none = o.levels("C", std::nullopt, width, true);
    CHECK(none.status == Status::NO_REGISTER && none.from == none.to);
  }
}

// Both full-width rows, the Alto's and the Soprano's, have every C from C2 to C5.
TEST(a_full_stack_on_c_has_every_c_from_c2_to_c5) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL}) {
    Keys k(which);
    auto alto = k.row("C", "C", 12);
    auto soprano = k.row("C", "C", 12, true);
    std::vector<std::string> all = alto;
    all.insert(all.end(), soprano.begin(), soprano.end());
    for (const char * c : {"C2", "C3", "C4", "C5"}) CHECK(std::find(all.begin(), all.end(), c) != all.end());
  }
}

// No stack has a note at 15/8 above or 8/15 below its Soprano's anchor.
TEST(the_soprano_has_five_notes_and_no_fifteenth_harmonic) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i)) continue;
      const int value = kC + keys.scale.stepOf(i);
      auto levels = chordLevels(keys.scale, std::nullopt, value, 12, {{value, i}}, true);
      CHECK(levels.upper.size() == 9);
      if (levels.status != Status::OK) continue;
      for (std::size_t c = kAltoColumns; c < levels.upper.size(); c++) {
        if (!levels.upper[c]) continue;
        const auto between = (gamut::kExtendedDiamond[ratioOf(levels.upper[c])].ratio / gamut::kExtendedDiamond[i].ratio).reduced();
        CHECK(!(between == Ratio{15, 8}) && !(between == Ratio{8, 15}));
      }
    }
  }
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
        // A chord key alone puts the key's own note in octave K in the first Alto column, whatever the direction.
        CHECK(levels.upper[0] && valueOf(levels.upper[0]) == value && ratioOf(levels.upper[0]) == i);
        for (std::size_t c = 0; c < 4; c++) {
          const auto placed = levels.upper[c];
          if (!placed) continue;
          CHECK(levels.chord.downward ? placed->value <= value : placed->value >= value);
        }
      }
    }
  }
}

// At a width of six every key writes a triad of the library in the Alto, from the key's own note.
TEST(a_width_of_six_gives_every_key_a_triad) {
  Keys o(Scale::OTONAL);
  CHECK(join(o.row("C", std::nullopt, 6)) == "– – – C4 E4 G4");
  CHECK(o.name("C", std::nullopt, 6) == "C major");
  Keys u(Scale::UTONAL);
  CHECK(join(u.row("C", std::nullopt, 6)) == "– – – C4 A♭3 F3");
  CHECK(u.name("C", std::nullopt, 6) == "F minor");
  std::vector<std::string> without;
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i) || keys.scale.isBorrowed(i)) continue;
      const int value = kC + keys.scale.stepOf(i);
      auto levels = chordLevels(keys.scale, std::nullopt, value, 6, {{value, i}});
      CHECK(levels.upper.size() == 3 && levels.upper[0] && valueOf(levels.upper[0]) == value);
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
      CHECK(!levels.chord.name.empty() && levels.chord.name.find("seventh") == std::string::npos && levels.chord.name.find("notes)") == std::string::npos);
    }
  }
  CHECK(without == (std::vector<std::string>{"otonal D𝄫", "utonal B♯"}));
}

// A traditional triad comes before the others: a key that is the root of a major or minor triad gives one.
TEST(a_key_gives_a_major_or_minor_triad_it_is_the_root_of) {
  Keys o(Scale::OTONAL);
  CHECK(o.name("A", std::nullopt, 6) == "A minor");
  CHECK(o.name("G", std::nullopt, 6) == "G major");
  CHECK(o.name("C", std::nullopt, 6) == "C major");
  CHECK(o.name("F", std::nullopt, 6) == "F major");
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i) || keys.scale.isBorrowed(i)) continue;
      const int value = kC + keys.scale.stepOf(i);
      auto triad = chordLevels(keys.scale, std::nullopt, value, 6, {{value, i}});
      if (triad.status != Status::OK) continue;
      // If any major or minor triad has the key as its root, the key gives one (a run of three comes first).
      auto candidates = complete(keys.scale, {value}, 3, {{value, i}});
      bool traditional = false;
      const std::string root = keys.scale.noteName(i);
      for (auto & chord : candidates.chords) {
        traditional = traditional || (chord.triad && (chord.name == root + " major" || chord.name == root + " minor"));
      }
      const bool run = !candidates.chords.empty() && candidates.chords[0].triad && candidates.chords[0].whole.empty();
      if (traditional && !run) CHECK(triad.chord.name == root + " major" || triad.chord.name == root + " minor");
    }
  }
}

// A chord with no Soprano of its own has the anchor alone, and nothing is added.
TEST(a_chord_with_no_soprano_has_the_anchor_alone) {
  Keys o(Scale::OTONAL);
  for (const char * key : {"F♭", "B♭", "F♯↑"}) {
    if (!o.has(key)) continue;
    auto levels = o.levels(key, std::nullopt, 12, true);
    CHECK(levels.status == Status::OK);
    int soprano = 0;
    for (std::size_t i = kAltoColumns; i < levels.upper.size(); i++) soprano += levels.upper[i] ? 1 : 0;
    CHECK(soprano == 1);
    CHECK(levels.upper[kAltoColumns] && valueOf(levels.upper[kAltoColumns]) == o.chordKey(key) + kEdo);
  }
  // A chord read from a note that does not name it too: the E subharmonic seventh from C has the anchor C5 and nothing else.
  auto from = o.levels("C", "E", 12, true);
  CHECK(from.status == Status::OK && from.chord.downward);
  CHECK(spelled(from.upper[kAltoColumns]) == "C5");
  for (std::size_t i = kAltoColumns + 1; i < from.upper.size(); i++) CHECK(!from.upper[i]);
  CHECK(from.chord.name.find("ninth") == std::string::npos);
}

// The names: a ninth where the Soprano has its second note, else a seventh; a plain note has none; the closing note adds nothing.
TEST(the_names_say_the_highest_level_written) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  CHECK(o.name("C", std::nullopt, 8) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 12) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 12, true) == "C harmonic ninth");
  CHECK(u.name("C", std::nullopt, 12) == "C subharmonic seventh");
  CHECK(u.name("C", std::nullopt, 12, true) == "C subharmonic ninth");
  // A note the scale lacks has no ninth: it stays a seventh at a width of twelve.
  CHECK(o.name("D♯", std::nullopt, 12, true) == "D♯ harmonic seventh");
  CHECK(o.name("E", std::nullopt, 12).find("E subharmonic seventh") == 0);
  CHECK(o.name("F♯↑", std::nullopt, 12, true) == "F♯↑ 7♯9");
  CHECK(o.name("C", "F", 12).find(" / F") != std::string::npos);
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
      CHECK(fifth == 31);
    }
  }
}

// At the triad width the bass key decides the Tenor's kind from the triad the same key gives there.
TEST(the_tenor_agrees_with_the_triad) {
  Keys o(Scale::OTONAL);
  CHECK(join(o.row("G", "G", 6)) == "G2 G3 D4 G4 B4 D5");
  CHECK(join(o.row("A", "A", 6)) == "A2 A3 E4 A4 C5 E5");
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i) || keys.scale.isBorrowed(i)) continue;
      const int bass = kC - kBass + keys.scale.stepOf(i);
      const int key = kC + keys.scale.stepOf(i);
      auto triad = chordLevels(keys.scale, std::nullopt, key, 6, {{key, i}});
      if (triad.status != Status::OK) continue;
      CHECK(bassTenor(keys.scale, bass, {{bass, i}}, 6).downward == triad.chord.downward);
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
  CHECK(join(k.row("C", "F", 8)) == "F2 F3 C4 C4 E4 G4 A♯↑4 C5");
  // E bass and C key: the bass committed downward, so the chord is read from C downward, the E subharmonic seventh.
  auto e = k.levels("C", "E", 8);
  CHECK(e.status == Status::OK && e.chord.downward);
  CHECK(e.chord.name.find("E subharmonic seventh from C") == 0);
  CHECK(join(k.row("C", "E", 8)) == "E2 E3 A2 C4 A3 G♭↓3 E3 C5");
  CHECK(k.levels("C", "D", 8).chord.name.find("D subharmonic 7sus2 from C") == 0);
  for (const char * bass : {"C", "E", "G", "F", "D"}) {
    for (const char * chord : {"C", "E", "G", "A", "D"}) {
      if (!k.has(bass) || !k.has(chord)) continue;
      for (int width : {6, 8, 12}) {
        auto row = k.row(chord, bass, width);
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

// A key gives its own chord at every width from eight: the same Alto, with the Soprano alone when it is moved up.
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
        auto wide = chordLevels(k.scale, std::nullopt, value, 12, {{value, i}});
        auto soprano = chordLevels(k.scale, std::nullopt, value, 12, {{value, i}}, true);
        CHECK(wide.chord.notes == alto.chord.notes && soprano.chord.notes == alto.chord.notes);
        CHECK(wide.from == 0 && wide.to == 4 && soprano.from == 4 && soprano.to == 9);
        for (std::size_t c = 0; c < 4; c++) CHECK(wide.upper[c] && alto.upper[c] && valueOf(wide.upper[c]) == valueOf(alto.upper[c]));
        for (std::size_t c = 4; c < wide.upper.size(); c++) CHECK(!wide.upper[c]);
      }
    }
  }
}
