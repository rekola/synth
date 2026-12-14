#include "TestFramework.h"

#include "../src/model/Chords.h"

#include <algorithm>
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
  Levels levels(const char * chord, std::optional<const char *> bass, int width) const {
    return chordLevels(scale, bass ? std::optional<int>(bassKey(*bass)) : std::nullopt, chordKey(chord), width, known(chord, bass));
  }
  Tenor tenor(const char * bass) const { return bassTenor(scale, bassKey(bass), {{bassKey(bass), noteOf(bass).value_or(0)}}); }
  // What the cursor of a width holds when the bass key is pressed first and then the chord key: the Bass and the
  // Tenor are the bass key's alone, the others the chord key's.
  Row row(std::optional<const char *> chord, std::optional<const char *> bass, int width) const {
    auto columns = cursorColumns(width);
    Row out;
    if (columns.lower > 0) out.push_back(bass ? spelled(Placed{bassKey(*bass), noteOf(*bass).value_or(0)}) : "–");
    if (columns.lower > kBassColumns) {
      for (int i = 0; i < kTenorColumns; i++) out.push_back(bass ? spelled(tenor(*bass).columns[static_cast<std::size_t>(i)]) : "–");
    }
    if (chord) {
      for (auto & column : levels(*chord, bass, width).upper) out.push_back(spelled(column));
    } else {
      for (int i = 0; i < columns.upper; i++) out.push_back("–");
    }
    return out;
  }
  std::string name(const char * chord, std::optional<const char *> bass, int width) const { return levels(chord, bass, width).chord.name; }
};

} // namespace

TEST(the_cursor_has_five_widths_and_steps_through_them) {
  CHECK(kMaxCursorWidth == 13);
  const std::vector<int> widths = {1, 3, 6, 7, 13};
  for (std::size_t i = 0; i + 1 < widths.size(); i++) {
    CHECK(widerCursorWidth(widths[i]) == widths[i + 1]);
    CHECK(narrowerCursorWidth(widths[i + 1]) == widths[i]);
  }
  CHECK(widerCursorWidth(13) == 13);
  CHECK(narrowerCursorWidth(1) == 1);
  // A width that is none of them is the next one down.
  const std::vector<std::pair<int, int>> snapped = {{0, 1}, {1, 1}, {2, 1}, {3, 3}, {4, 3}, {5, 3}, {6, 6}, {7, 7}, {8, 7}, {12, 7}, {13, 13}, {20, 13}};
  for (auto [asked, got] : snapped) {
    CHECK(cursorWidthOrBelow(asked) == got);
    CHECK(cursorColumns(asked).lower == cursorColumns(got).lower && cursorColumns(asked).upper == cursorColumns(got).upper);
  }
  // The columns: a bass key's, then a chord key's.
  CHECK(cursorColumns(1).lower == 0 && cursorColumns(1).upper == 1);
  CHECK(cursorColumns(3).lower == 1 && cursorColumns(3).upper == 2);
  CHECK(cursorColumns(6).lower == 3 && cursorColumns(6).upper == 3);
  CHECK(cursorColumns(7).lower == 3 && cursorColumns(7).upper == 4);
  CHECK(cursorColumns(13).lower == 3 && cursorColumns(13).upper == 10);
  for (int width : widths) {
    if (width == 1) continue;
    CHECK(cursorColumns(width).lower + cursorColumns(width).upper == width || width == 3 || width == 6);
  }
  CHECK(cursorColumns(3).lower + cursorColumns(3).upper == 3);
  CHECK(cursorColumns(6).lower + cursorColumns(6).upper == 6);
}

// The acceptance rows: keyboard octave 4, borrowed chords on; "–" is an empty column.
TEST(the_levels_of_the_acceptance_rows) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  // A plain note: the key's own note in octave K and no chord name.
  CHECK(join(o.row("C", std::nullopt, 1)) == "C4");
  CHECK(o.name("C", std::nullopt, 1).empty());
  CHECK(join(o.row(std::nullopt, "C", 3)) == "C2 – –");
  CHECK(join(o.row("C", std::nullopt, 3)) == "– C3 G3");
  CHECK(o.name("C", std::nullopt, 3) == "C harmonic fifth");
  CHECK(join(o.row("E", std::nullopt, 3)) == "– E3 A2");
  CHECK(o.name("E", std::nullopt, 3) == "E subharmonic fifth");
  CHECK(join(o.row("C", "F", 3)) == "F2 C3 G3");
  CHECK(o.name("C", "F", 3) == "C harmonic fifth / F");
  // The bass does not decide the kind of the chord key's Tenor at a width of three.
  for (const char * bass : {"C", "D", "E", "F", "G", "A"}) {
    if (!o.has(bass)) continue;
    CHECK(o.levels("C", bass, 3).chord.downward == false);
    CHECK(o.levels("E", bass, 3).chord.downward == true);
    if (o.levels("C", bass, 3).status == Status::OK) CHECK(join(o.row("C", bass, 3)).substr(join(o.row("C", bass, 3)).size() - 5) == "C3 G3");
    if (o.levels("E", bass, 3).status == Status::OK) CHECK(join(o.row("E", bass, 3)).substr(join(o.row("E", bass, 3)).size() - 5) == "E3 A2");
  }
  CHECK(join(o.row("C", "C", 6)) == "C2 C3 G3 C4 E4 G4");
  CHECK(o.name("C", "C", 6) == "C major");
  CHECK(join(o.row("C", "C", 7)) == "C2 C3 G3 C4 E4 G4 A♯↑4");
  CHECK(o.name("C", "C", 7) == "C harmonic seventh");
  CHECK(join(o.row("C", std::nullopt, 7)) == "– – – C4 E4 G4 A♯↑4");
  CHECK(join(o.row(std::nullopt, "E", 7)) == "E2 E3 A2 – – – –");
  CHECK(join(o.row("C", "C", 13)) == "C2 C3 G3 C4 E4 G4 A♯↑4 C5 D5 E5 G5 A♯↑5 B5");
  CHECK(o.name("C", "C", 13) == "C harmonic ninth");
  CHECK(join(o.row("D♯", std::nullopt, 13)) == "– – – D♯4 F𝄪4 A♯↑4 D𝄫5 D♯5 – F𝄪5 A♯↑5 D𝄫6 –");
  CHECK(o.name("D♯", std::nullopt, 13) == "D♯ harmonic seventh");
  // A chord with no Soprano of its own still has the Soprano's anchor.
  CHECK(join(o.row("F♯↑", std::nullopt, 13)) == "– – – F♯↑4 G𝄪4 A♯↑4 D𝄪5 F♯↑5 – – – – –");
  CHECK(o.name("F♯↑", std::nullopt, 13) == "F♯↑ 7♯9");
  CHECK(join(o.row("F♭", std::nullopt, 13)) == "– – – F♭4 G4 B𝄫4 D♭↓5 F♭5 – – – – –");
  CHECK(o.name("F♭", std::nullopt, 13) == "B𝄫 harmonic seventh from F♭ (borrowed)");
  CHECK(join(u.row("C", std::nullopt, 7)) == "– – – C4 A♭3 F3 E𝄫3");
  CHECK(u.name("C", std::nullopt, 7) == "C subharmonic seventh");
  CHECK(join(u.row("C", "C", 13)) == "C2 C3 F2 C4 A♭3 F3 E𝄫3 C5 B♭↓4 A♭4 F4 E𝄫4 D♭↓4");
  CHECK(u.name("C", "C", 13) == "C subharmonic ninth");
}

// Both thirteen-column rows have every C from C2 to C5.
TEST(a_full_stack_on_c_has_every_c_from_c2_to_c5) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL}) {
    Keys k(which);
    auto row = k.row("C", "C", 13);
    for (const char * c : {"C2", "C3", "C4", "C5"}) CHECK(std::find(row.begin(), row.end(), c) != row.end());
  }
}

// A downward level hangs from the key's own note: no octave shift, for a key's own chord and for a chord read from another note.
TEST(a_downward_chord_hangs_from_the_keys_own_note) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys k(which);
    for (bool borrowed : {false, true}) {
      if (which == Scale::DIAMOND && borrowed) continue;
      Keys keys(which, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!keys.scale.holds(i)) continue;
        const int value = kC + keys.scale.stepOf(i);
        auto levels = chordLevels(keys.scale, std::nullopt, value, 7, {{value, i}});
        if (levels.status != Status::OK) continue;
        // A chord key alone puts the key's own note in octave K in the first Alto column, whatever the direction.
        CHECK(levels.upper[0] && valueOf(levels.upper[0]) == value && ratioOf(levels.upper[0]) == i);
        for (auto & column : levels.upper) {
          if (!column) continue;
          CHECK(levels.chord.downward ? column->value <= value : column->value >= value);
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
  // Every key has a triad of the library but the two whose note no triad has (the borrowed F𝄫 and G𝄪 have none either): the key's note alone, and the status says so.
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

// A Soprano of its own is a key's own seventh: any other chord has the anchor alone, and nothing is added.
TEST(a_chord_with_no_soprano_has_the_anchor_alone) {
  Keys o(Scale::OTONAL);
  for (const char * key : {"F♭", "B♭", "F♯↑"}) {
    if (!o.has(key)) continue;
    auto levels = o.levels(key, std::nullopt, 13);
    CHECK(levels.status == Status::OK);
    int soprano = 0;
    for (std::size_t i = kAltoColumns; i < levels.upper.size(); i++) soprano += levels.upper[i] ? 1 : 0;
    CHECK(soprano == 1);
    CHECK(levels.upper[kAltoColumns] && valueOf(levels.upper[kAltoColumns]) == o.chordKey(key) + kEdo);
  }
  // A chord read from a note that does not name it too: the E subharmonic seventh from C has the anchor C5 and nothing else.
  auto from = o.levels("C", "E", 13);
  CHECK(from.status == Status::OK && from.chord.downward);
  CHECK(spelled(from.upper[kAltoColumns]) == "C5");
  for (std::size_t i = kAltoColumns + 1; i < from.upper.size(); i++) CHECK(!from.upper[i]);
  CHECK(from.chord.name.find("ninth") == std::string::npos);
}

// The names: a ninth where the Soprano has its second note, else a seventh; a plain note has none.
TEST(the_names_say_the_highest_level_written) {
  Keys o(Scale::OTONAL);
  Keys u(Scale::UTONAL);
  CHECK(o.name("C", std::nullopt, 7) == "C harmonic seventh");
  CHECK(o.name("C", std::nullopt, 13) == "C harmonic ninth");
  CHECK(u.name("C", std::nullopt, 7) == "C subharmonic seventh");
  CHECK(u.name("C", std::nullopt, 13) == "C subharmonic ninth");
  // A note the scale lacks has no ninth: it stays a seventh at a width of thirteen.
  CHECK(o.name("D♯", std::nullopt, 13) == "D♯ harmonic seventh");
  CHECK(o.name("E", std::nullopt, 13).find("E subharmonic seventh") == 0);
  // The Soprano's last note does not change the name, and the other kinds keep theirs.
  CHECK(o.name("F♯↑", std::nullopt, 13) == "F♯↑ 7♯9");
  CHECK(o.name("C", "F", 13).find(" / F") != std::string::npos);
  CHECK(o.name("C", "C", 3) == "C harmonic fifth");
  // A bass key alone names its Tenor.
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
  // Every bass key of the three scales: the anchor is the bass an octave up, and the second note is a fifth from it.
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    Keys keys(which);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!keys.scale.holds(i)) continue;
      const int bass = kC - kBass + keys.scale.stepOf(i);
      auto tenor = bassTenor(keys.scale, bass, {{bass, i}});
      CHECK(tenor.columns.size() == 2);
      if (tenor.columns.size() != 2) continue;
      CHECK(tenor.columns[0] && valueOf(tenor.columns[0]) == bass + kEdo && ratioOf(tenor.columns[0]) == i);
      if (!tenor.columns[1]) continue;
      const int fifth = tenor.downward ? valueOf(tenor.columns[0]) - valueOf(tenor.columns[1]) : valueOf(tenor.columns[1]) - valueOf(tenor.columns[0]);
      CHECK(fifth == 31);
    }
  }
}

// The notes of the Bass and the Tenor start in order from the lowest to the highest, softer as they rise.
TEST(a_bass_and_its_tenor_start_from_the_lowest_to_the_highest) {
  CHECK(kStaggerSeconds > 0.0 && kLowerTenorPercent > kUpperTenorPercent && kUpperTenorPercent < 100);
  for (auto which : {Scale::OTONAL, Scale::UTONAL}) {
    Keys k(which);
    for (const char * bass : {"C", "E", "G", "D"}) {
      if (!k.has(bass)) continue;
      auto tenor = k.tenor(bass);
      if (!tenor.columns[0] || !tenor.columns[1]) continue;
      // Pitch order: the lower note, then the higher.
      const bool down = tenor.downward;
      const std::size_t lower = down ? 1 : 0;
      const std::size_t higher = down ? 0 : 1;
      CHECK(valueOf(tenor.columns[lower]) < valueOf(tenor.columns[higher]));
      const auto & a = tenor.spread[lower];
      const auto & b = tenor.spread[higher];
      CHECK(a.seconds > 0.0);                          // after the Bass, which starts on the row
      CHECK(b.seconds > a.seconds);                    // the higher after the lower
      CHECK(b.seconds - a.seconds == kStaggerSeconds); // about 20 ms after the one before
      CHECK(a.seconds == kStaggerSeconds);
      CHECK(a.percent == kLowerTenorPercent && b.percent == kUpperTenorPercent);
    }
  }
  // The Tenor a chord key writes at a width of three is spread the same way, the lower note first on the row.
  Keys o(Scale::OTONAL);
  for (const char * key : {"C", "E"}) {
    auto levels = o.levels(key, std::nullopt, 3);
    CHECK(levels.spread.size() == 2);
    const bool down = levels.chord.downward;
    const std::size_t lower = down ? 1 : 0;
    const std::size_t higher = down ? 0 : 1;
    CHECK(levels.spread[lower].seconds == 0.0 && levels.spread[higher].seconds == kStaggerSeconds);
    CHECK(levels.spread[lower].percent == kLowerTenorPercent && levels.spread[higher].percent == kUpperTenorPercent);
  }
  CHECK(o.levels("C", std::nullopt, 7).spread.empty());
}

// No gamut interval between the bass and the key's note: the chord key writes the key's note alone.
TEST(no_interval_of_the_gamut_gives_the_keys_note_alone) {
  Keys k(Scale::OTONAL);
  auto none = k.levels("F♭", "A", 7);
  CHECK(none.status == Status::NO_CHORD_OVER_BASS);
  CHECK(spelled(none.upper[0]) == "F♭4");
  for (std::size_t i = 1; i < none.upper.size(); i++) CHECK(!none.upper[i]);
  // At a width of three it is the Tenor's anchor alone.
  auto three = k.levels("F♭", "A", 3);
  CHECK(three.status == Status::NO_CHORD_OVER_BASS);
  CHECK(spelled(three.upper[0]) == "F♭3" && !three.upper[1]);
}

// The bass commits the Tenor's kind and the chord follows it; nothing the chord key does changes the Tenor.
TEST(the_chord_follows_the_kind_the_bass_committed_to) {
  Keys k(Scale::OTONAL);
  CHECK(join(k.row("C", "F", 7)) == "F2 F3 C4 C4 E4 G4 A♯↑4");
  // E bass and C key: the bass committed downward, so the chord is read from C downward, the E subharmonic seventh.
  auto e = k.levels("C", "E", 7);
  CHECK(e.status == Status::OK && e.chord.downward);
  CHECK(e.chord.name.find("E subharmonic seventh from C") == 0);
  CHECK(join(k.row("C", "E", 7)) == "E2 E3 A2 C4 A3 G♭↓3 E3");
  CHECK(k.levels("C", "D", 7).chord.name.find("D subharmonic 7sus2 from C") == 0);
  for (const char * bass : {"C", "E", "G", "F", "D"}) {
    for (const char * chord : {"C", "E", "G", "A", "D"}) {
      if (!k.has(bass) || !k.has(chord)) continue;
      for (int width : {6, 7, 13}) {
        auto row = k.row(chord, bass, width);
        auto tenor = k.tenor(bass);
        CHECK(row[1] == spelled(tenor.columns[0]) && row[2] == spelled(tenor.columns[1]));
      }
    }
  }
}

// A bass under a held chord: the Tenor has the chord's kind where the bass is its fundamental, else the bass key's rule.
TEST(a_bass_under_a_held_chord_keeps_the_chord) {
  Keys k(Scale::OTONAL);
  auto held = k.levels("C", std::nullopt, 7).chord;
  auto show = [](const Tenor & t) { return spelled(t.columns[0]) + " " + spelled(t.columns[1]); };
  auto under = bassTenorUnder(k.scale, k.bassKey("F"), &held, {{k.bassKey("F"), k.noteOf("F").value_or(0)}});
  CHECK(show(under) == "F3 C4");
  auto e = bassTenorUnder(k.scale, k.bassKey("E"), &held, {{k.bassKey("E"), k.noteOf("E").value_or(0)}});
  CHECK(show(e) == show(k.tenor("E")));
  CHECK(show(bassTenorUnder(k.scale, k.bassKey("E"), nullptr, {{k.bassKey("E"), k.noteOf("E").value_or(0)}})) == show(k.tenor("E")));
}

// A key gives its own chord at every width from seven: the same chord, with the Soprano added.
TEST(a_key_gives_its_own_chord_at_every_width) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      if (which == Scale::DIAMOND && borrowed) continue;
      Keys k(which, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!k.scale.holds(i) || k.scale.isBorrowed(i)) continue;
        const int value = kC + k.scale.stepOf(i);
        bool owns = false;
        for (auto entry : k.scale.chordsOf(i, 4)) owns = owns || (entry->root == i && (entry->kind == Kind::HARMONIC_SEVENTH || entry->kind == Kind::SUBHARMONIC_SEVENTH));
        auto alto = chordLevels(k.scale, std::nullopt, value, 7, {{value, i}});
        if (alto.status != Status::OK) continue;
        if (owns) CHECK(alto.chord.root == i);
        auto wide = chordLevels(k.scale, std::nullopt, value, 13, {{value, i}});
        CHECK(wide.chord.notes == alto.chord.notes);
        for (std::size_t c = 0; c < alto.upper.size(); c++) CHECK(wide.upper[c] && alto.upper[c] && valueOf(wide.upper[c]) == valueOf(alto.upper[c]));
      }
    }
  }
}
