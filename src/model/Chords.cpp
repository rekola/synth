#include "Chords.h"
#include "Note.h"
#include "Division.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>

#include "../dsp/NoiseGenerator.h"
#include <sstream>
#include <string_view>
#include <tuple>

using namespace std;

namespace chords {
namespace {

// Each chord upward from its degree, the first note. The order within a degree
// is the order they are offered in: seventh chords, a stand-alone triad, then
// the major sevenths and the 7♯9 chords.
constexpr array kOtonalChords = {
    "C E G A♯↑",
    "C D♯ F A",
    "C D♯ F♯↑ A♯↑",
    "C E F A",
    "C E G B",
    "C D♯ E A♯↑",
    "D𝄫 D♯ F𝄪 A♯↑",
    "D♭↓ E G B",
    "D F♭ G B♭",
    "D♯ F A C",
    "D♯ F♯↑ A♯↑ C",
    "D♯ F𝄪 A♯↑ D𝄫",
    "D♯ E A♯↑ C",
    "D𝄪 F♯↑ G𝄪 B♯",
    "D𝄪 F♯↑ G𝄪 A♯↑",
    "E G A♯↑ C",
    "E G B D♭↓",
    "E F A C",
    "E G B C",
    "E A♯↑ C D♯",
    "F♭ G B♭ D",
    "F A C D♯",
    "F A C E",
    "F♯↑ A♯↑ C D♯",
    "F♯↑ G𝄪 B♯ D𝄪",
    "F♯↑ G𝄪 A♯↑ D𝄪",
    "F𝄪 A♯↑ D𝄫 D♯",
    "G A♯↑ C E",
    "G B D♭↓ E",
    "G B♭ D F♭",
    "G B C E",
    "G𝄪 B♯ D𝄪 F♯↑",
    "G𝄪 A♯↑ D𝄪 F♯↑",
    "A C D♯ F",
    "A C E",
    "A C E F",
    "A♯↑ C E G",
    "A♯↑ C D♯ F♯↑",
    "A♯↑ D𝄫 D♯ F𝄪",
    "A♯↑ C D♯ E",
    "A♯↑ D𝄪 F♯↑ G𝄪",
    "B♭ D F♭ G",
    "B D♭↓ E G",
    "B C E G",
    "B♯ D𝄪 F♯↑ G𝄪",
};

constexpr array kUtonalChords = {
    "C E𝄫 F A♭",
    "C E♭ G B𝄫",
    "C E𝄫 G♭↓ B𝄫",
    "C E♭ G A♭",
    "C D♭↓ F A♭",
    "C E𝄫 F G♭↓",
    "D𝄫 F𝄫 G♭↓ A♭↑",
    "D♭↓ F A♭ B",
    "D♭↓ F A♭ C",
    "D↓ F G♯ B♭↓",
    "E𝄫 F A♭ C",
    "E𝄫 G♭↓ B𝄫 C",
    "E𝄫 G𝄫 B𝄫 B♯",
    "E𝄫 F G♭↓ C",
    "E𝄫 F𝄫 B𝄫 B♯",
    "E♭ G B𝄫 C",
    "E♭ G A♭ C",
    "E♭ G𝄫 A♭ B𝄫",
    "F𝄫 G♭↓ A♭↑ D𝄫",
    "F𝄫 B𝄫 B♯ E𝄫",
    "F A♭ C E𝄫",
    "F A♭ B D♭↓",
    "F G♯ B♭↓ D↓",
    "F A♭ C D♭↓",
    "F G♭↓ C E𝄫",
    "G𝄫 B𝄫 B♯ E𝄫",
    "G𝄫 A♭ B𝄫 E♭",
    "G♭↓ B𝄫 C E𝄫",
    "G♭↓ A♭↑ D𝄫 F𝄫",
    "G♭↓ C E𝄫 F",
    "G B𝄫 C E♭",
    "G A♭ C E♭",
    "G♯ B♭↓ D↓ F",
    "A♭ C E𝄫 F",
    "A♭ B D♭↓ F",
    "A♭ C E♭",
    "A♭ C E♭ G",
    "A♭ C D♭↓ F",
    "A♭ B𝄫 E♭ G𝄫",
    "A♭↑ D𝄫 F𝄫 G♭↓",
    "B𝄫 C E♭ G",
    "B𝄫 C E𝄫 G♭↓",
    "B𝄫 B♯ E𝄫 G𝄫",
    "B𝄫 E♭ G𝄫 A♭",
    "B𝄫 B♯ E𝄫 F𝄫",
    "B♭↓ D↓ F G♯",
    "B D♭↓ F A♭",
    "B♯ E𝄫 G𝄫 B𝄫",
    "B♯ E𝄫 F𝄫 B𝄫",
};

// Five-note chords, offered at a width of five. Same order rule per degree: chords
// from a lower step first, harmonic ninths and their subharmonic forms, major ninths and
// theirs, 7♯9 chords and theirs, then the chord named after the degree itself.
constexpr array kOtonalNinths = {
    "C D♯ F G A",
    "C E F G A",
    "C D♯ E G A♯↑",
    "C D E G A♯↑",
    "C D F♭ G B♭",
    "C D E G B",
    "C E G A B",
    "C D♯ F♯↑ G A♯↑",
    "D♭↓ E G A B",
    "D E G A♯↑ C",
    "D F♭ G B♭ C",
    "D E G B C",
    "D♯ F G A C",
    "D♯ E G A♯↑ C",
    "D♯ F♯↑ G A♯↑ C",
    "E F G A C",
    "E G A♯↑ C D♯",
    "E G A♯↑ C D",
    "E G A B D♭↓",
    "E G B C D",
    "E G A B C",
    "F♭ G B♭ C D",
    "F G A C D♯",
    "F G A C E",
    "F♯↑ G A♯↑ C D♯",
    "G A C D♯ F",
    "G A C E F",
    "G A♯↑ C D♯ E",
    "G A♯↑ C D E",
    "G A B D♭↓ E",
    "G B♭ C D F♭",
    "G B C D E",
    "G A B C E",
    "G A♯↑ C D♯ F♯↑",
    "A C D♯ F G",
    "A C E F G",
    "A B D♭↓ E G",
    "A B C E G",
    "A♯↑ C D♯ E G",
    "A♯↑ C D E G",
    "A♯↑ C D♯ F♯↑ G",
    "B♭ C D F♭ G",
    "B D♭↓ E G A",
    "B C D E G",
    "B C E G A",
};

constexpr array kUtonalNinths = {
    "C E♭ F G B𝄫",
    "C E♭ F G A♭",
    "C E𝄫 F A♭ B𝄫",
    "C D↓ F G♯ B♭↓",
    "C E𝄫 F A♭ B♭↓",
    "C D♭↓ E♭ F A♭",
    "C D♭↓ F A♭ B♭↓",
    "C E𝄫 F G♭↓ B𝄫",
    "D♭↓ E♭ F A♭ B",
    "D♭↓ E♭ F A♭ C",
    "D♭↓ F A♭ B♭↓ C",
    "D↓ F G♯ B♭↓ C",
    "E𝄫 F A♭ B𝄫 C",
    "E𝄫 F A♭ B♭↓ C",
    "E𝄫 F G♭↓ B𝄫 C",
    "E♭ F G B𝄫 C",
    "E♭ F G A♭ C",
    "E♭ F A♭ B D♭↓",
    "E♭ F A♭ C D♭↓",
    "F G B𝄫 C E♭",
    "F G A♭ C E♭",
    "F A♭ B𝄫 C E𝄫",
    "F A♭ B D♭↓ E♭",
    "F G♯ B♭↓ C D↓",
    "F A♭ B♭↓ C E𝄫",
    "F A♭ C D♭↓ E♭",
    "F A♭ B♭↓ C D♭↓",
    "F G♭↓ B𝄫 C E𝄫",
    "G♭↓ B𝄫 C E𝄫 F",
    "G B𝄫 C E♭ F",
    "G A♭ C E♭ F",
    "G♯ B♭↓ C D↓ F",
    "A♭ C E♭ F G",
    "A♭ B𝄫 C E𝄫 F",
    "A♭ B D♭↓ E♭ F",
    "A♭ B♭↓ C E𝄫 F",
    "A♭ C D♭↓ E♭ F",
    "A♭ B♭↓ C D♭↓ F",
    "B𝄫 C E♭ F G",
    "B𝄫 C E𝄫 F A♭",
    "B𝄫 C E𝄫 F G♭↓",
    "B♭↓ C D↓ F G♯",
    "B♭↓ C E𝄫 F A♭",
    "B♭↓ C D♭↓ F A♭",
    "B D♭↓ E♭ F A♭",
};

// A chord's form: its notes above the one it is named after.
struct Form {
  Kind kind;
  vector<Ratio> above;
  Direction direction; // built from its lowest note, or from its top note
  Ratio top = Ratio{1, 1}; // a downward form's top note above its lowest, within the octave
};

const vector<Form> & forms() {
  static const vector<Form> table = {
      {Kind::HARMONIC_SEVENTH, {Ratio{5, 4}, Ratio{3, 2}, Ratio{7, 4}}, Direction::UPWARD},                   // 4:5:6:7
      {Kind::SUBHARMONIC_SEVENTH, {Ratio{7, 6}, Ratio{7, 5}, Ratio{7, 4}}, Direction::DOWNWARD, Ratio{7, 4}}, // 1/4:1/5:1/6:1/7
      {Kind::MAJOR_SEVENTH, {Ratio{5, 4}, Ratio{3, 2}, Ratio{15, 8}}, Direction::UPWARD},                     // 8:10:12:15
      {Kind::SEVEN_SHARP_NINE, {Ratio{7, 6}, Ratio{5, 4}, Ratio{7, 4}}, Direction::UPWARD},                   // 12:14:15:21
      {Kind::MAJOR, {Ratio{5, 4}, Ratio{3, 2}}, Direction::UPWARD},
      {Kind::MINOR, {Ratio{6, 5}, Ratio{3, 2}}, Direction::UPWARD},
      // The ninth reduced into the octave, so 9/4 is 9/8 and sorts first.
      {Kind::HARMONIC_NINTH, {Ratio{9, 8}, Ratio{5, 4}, Ratio{3, 2}, Ratio{7, 4}}, Direction::UPWARD},                                    // 4:5:6:7:9
      {Kind::SUBHARMONIC_HARMONIC_NINTH, {Ratio{9, 8}, Ratio{9, 7}, Ratio{3, 2}, Ratio{9, 5}}, Direction::DOWNWARD, Ratio{9, 8}},         // 1/4:1/5:1/6:1/7:1/9
      {Kind::MAJOR_NINTH, {Ratio{9, 8}, Ratio{5, 4}, Ratio{3, 2}, Ratio{15, 8}}, Direction::UPWARD},                                      // 8:10:12:15:18
      {Kind::SUBHARMONIC_MAJOR_NINTH, {Ratio{9, 8}, Ratio{6, 5}, Ratio{3, 2}, Ratio{9, 5}}, Direction::DOWNWARD, Ratio{9, 8}},            // 1/8:1/10:1/12:1/15:1/18
      {Kind::SEVEN_SHARP_NINE_FIFTH, {Ratio{7, 6}, Ratio{5, 4}, Ratio{3, 2}, Ratio{7, 4}}, Direction::UPWARD},                            // 12:14:15:18:21
      {Kind::SUBHARMONIC_SEVEN_SHARP_NINE_FIFTH, {Ratio{7, 6}, Ratio{7, 5}, Ratio{3, 2}, Ratio{7, 4}}, Direction::DOWNWARD, Ratio{7, 4}}, // 1/12:1/14:1/15:1/18:1/21
      // The seventh chord with its ninth in place of its third, 4:6:7:9 (the 9 reduced like the ninths above), and the
      // 7♯9 chord's subharmonic form.
      {Kind::SEVENTH_SUS2, {Ratio{9, 8}, Ratio{3, 2}, Ratio{7, 4}}, Direction::UPWARD},                                // 4:6:7:9
      {Kind::SUBHARMONIC_SEVENTH_SUS2, {Ratio{9, 8}, Ratio{9, 7}, Ratio{3, 2}}, Direction::DOWNWARD, Ratio{9, 8}},     // 1/4:1/6:1/7:1/9
      {Kind::SUBHARMONIC_SEVEN_SHARP_NINE, {Ratio{7, 5}, Ratio{3, 2}, Ratio{7, 4}}, Direction::DOWNWARD, Ratio{7, 4}}, // 1/12:1/14:1/15:1/21
  };
  return table;
}

const char * kindName(Kind kind) {
  switch (kind) {
    case Kind::HARMONIC_SEVENTH:
      return "harmonic seventh";
    case Kind::SUBHARMONIC_SEVENTH:
      return "subharmonic seventh";
    case Kind::MAJOR_SEVENTH:
      return "major seventh";
    case Kind::SEVEN_SHARP_NINE:
      return "7♯9";
    case Kind::MAJOR:
      return "major";
    case Kind::MINOR:
      return "minor";
    case Kind::HARMONIC_NINTH:
      return "harmonic ninth";
    case Kind::SUBHARMONIC_HARMONIC_NINTH:
      return "subharmonic harmonic ninth";
    case Kind::MAJOR_NINTH:
      return "major ninth";
    case Kind::SUBHARMONIC_MAJOR_NINTH:
      return "subharmonic major ninth";
    case Kind::SEVEN_SHARP_NINE_FIFTH:
      return "7♯9 with fifth";
    case Kind::SUBHARMONIC_SEVEN_SHARP_NINE_FIFTH:
      return "subharmonic 7♯9 with fifth";
    case Kind::SEVENTH_SUS2:
      return "7sus2";
    case Kind::SUBHARMONIC_SEVENTH_SUS2:
      return "subharmonic 7sus2";
    case Kind::SUBHARMONIC_SEVEN_SHARP_NINE:
      return "subharmonic 7♯9";
  }
  return "";
}

const Ratio & ratioOf(size_t index) { return gamut::kExtendedDiamond[index].ratio; }

// The notes' ratios above `root`, within the octave and ascending, without the root.
vector<Ratio> aboveRoot(const vector<size_t> & notes, size_t root) {
  vector<Ratio> above;
  for (auto note : notes) {
    if (note != root) above.push_back((ratioOf(note) / ratioOf(root)).reduced());
  }
  sort(above.begin(), above.end());
  return above;
}

optional<size_t> gamutIndex(string_view spelling, GamutSide side) {
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    auto & note = gamut::kExtendedDiamond[i];
    if (note.spelling == spelling && (note.side == GamutSide::BOTH || note.side == side)) return i;
  }
  return nullopt;
}

const Form * formOf(Kind kind) {
  for (auto & form : forms()) {
    if (form.kind == kind) return &form;
  }
  return nullptr;
}

// The note a chord is named after: the lowest of its form, except a subharmonic seventh, a
// subharmonic 7sus2 and a subharmonic 7♯9, which are named by their top note.
size_t rootOf(Kind kind, const vector<size_t> & notes, size_t lowest) {
  if (kind != Kind::SUBHARMONIC_SEVENTH && kind != Kind::SUBHARMONIC_SEVENTH_SUS2 && kind != Kind::SUBHARMONIC_SEVEN_SHARP_NINE) return lowest;
  auto top = (ratioOf(lowest) * formOf(kind)->top).reduced();
  for (auto note : notes) {
    if (ratioOf(note) == top) return note;
  }
  return lowest;
}

using ChordTable = map<size_t, vector<Entry>>;

template <size_t N>
ChordTable buildTable(const array<const char *, N> & chords, GamutSide side) {
  ChordTable table;
  for (auto text : chords) {
    Entry entry;
    istringstream words(text);
    for (string word; words >> word;) {
      // A spelling the gamut lacks leaves the chord out.
      if (auto index = gamutIndex(word, side))
        entry.notes.push_back(*index);
      else
        entry.notes.clear(), words.setstate(ios::failbit);
    }
    bool named = false;
    for (auto root : entry.notes) {
      auto above = aboveRoot(entry.notes, root);
      for (auto & form : forms()) {
        if (form.above != above) continue;
        entry.kind = form.kind;
        entry.root = rootOf(form.kind, entry.notes, root);
        named = true;
      }
    }
    if (named) table[entry.notes[0]].push_back(std::move(entry));
  }
  return table;
}

bool hasSide(const vector<size_t> & notes, GamutSide side) {
  return any_of(notes.begin(), notes.end(), [&](size_t i) { return gamut::kExtendedDiamond[i].side == side; });
}

// The kinds of chord, in the order the lists offer them (seventh chords, triads,
// then the major sevenths and the 7♯9 chords; the five-note kinds as the enum has them).
vector<Kind> kindOrder(bool five) {
  vector<Kind> order;
  if (five) {
    for (auto & form : forms()) {
      if (form.above.size() == 4) order.push_back(form.kind);
    }
  } else {
    order = {Kind::HARMONIC_SEVENTH, Kind::SUBHARMONIC_SEVENTH, Kind::MAJOR, Kind::MINOR, Kind::MAJOR_SEVENTH, Kind::SEVEN_SHARP_NINE, Kind::SEVENTH_SUS2, Kind::SUBHARMONIC_SEVENTH_SUS2, Kind::SUBHARMONIC_SEVEN_SHARP_NINE};
  }
  return order;
}

// Calls `use` with each chord of every form (by kind, then by ascending lowest
// note) whose notes are all ratios of the gamut: the notes by gamut index, the
// lowest of the form first, and the chord's root.
template <class Use>
void forEachChord(bool five, Use use) {
  for (auto kind : kindOrder(five)) {
    const Form * form = nullptr;
    for (auto & candidate : forms()) {
      if (candidate.kind == kind) form = &candidate;
    }
    for (size_t lowest = 0; lowest < gamut::kExtendedDiamond.size(); lowest++) {
      vector<size_t> notes = {lowest};
      for (auto & above : form->above) {
        auto ratio = (ratioOf(lowest) * above).reduced();
        for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
          if (ratioOf(i) == ratio) {
            notes.push_back(i);
            break;
          }
        }
      }
      if (notes.size() == form->above.size() + 1) use(kind, notes, rootOf(kind, notes, lowest));
    }
  }
}

// The chord read upward from one of its notes.
Entry readFrom(Kind kind, size_t root, const vector<size_t> & notes, size_t degree) {
  Entry entry;
  entry.kind = kind;
  entry.root = root;
  entry.notes = {degree};
  vector<pair<Ratio, size_t>> upward;
  for (auto note : notes) {
    if (note != degree) upward.emplace_back((ratioOf(note) / ratioOf(degree)).reduced(), note);
  }
  sort(upward.begin(), upward.end());
  for (auto & [ratio, note] : upward) entry.notes.push_back(note);
  return entry;
}

// Every chord of every form that has notes of both scales, each read upward from
// each of its notes, by kind and by ascending lowest note within a kind.
ChordTable buildCrossTable(bool five) {
  ChordTable table;
  forEachChord(five, [&](Kind kind, const vector<size_t> & notes, size_t root) {
    if (!hasSide(notes, GamutSide::OTONAL) || !hasSide(notes, GamutSide::UTONAL)) return;
    for (auto degree : notes) table[degree].push_back(readFrom(kind, root, notes, degree));
  });
  return table;
}

// The note that owns a chord: its root if it is an upward chord (its lowest note, whose overtones the
// others are), its top note if it is a downward one. A major seventh is owned by its root only.
optional<size_t> ownerOf(const Entry & entry) {
  auto form = formOf(entry.kind);
  if (!form) return nullopt;
  for (auto lowest : entry.notes) {
    if (aboveRoot(entry.notes, lowest) != form->above) continue;
    if (form->direction == Direction::UPWARD) return lowest;
    auto top = (ratioOf(lowest) * form->top).reduced();
    for (auto note : entry.notes) {
      if (ratioOf(note) == top) return note;
    }
  }
  return nullopt;
}

// The chords of the kinds the string tables do not list (7sus2, subharmonic 7sus2, subharmonic 7♯9)
// whose notes are all notes of the scale, each read upward from each of its notes.
ChordTable buildExtraTable(Scale scale) {
  ChordTable table;
  auto just = justScale(scale);
  if (!just) return table;
  forEachChord(false, [&](Kind kind, const vector<size_t> & notes, size_t root) {
    if (kind != Kind::SEVENTH_SUS2 && kind != Kind::SUBHARMONIC_SEVENTH_SUS2 && kind != Kind::SUBHARMONIC_SEVEN_SHARP_NINE) return;
    for (auto note : notes) {
      if (!just->contains(gamut::kExtendedDiamond[note])) return;
    }
    for (auto degree : notes) table[degree].push_back(readFrom(kind, root, notes, degree));
  });
  return table;
}

// Whether the gamut note is one `scale` borrows: a note of a chord the division gives it, that the
// scale does not have.
bool borrowedNote(const JustScale & just, size_t index) {
  if (!just.side || !just.only.empty()) return false;
  auto & note = gamut::kExtendedDiamond[index];
  return !just.contains(note) && division::borrows(*just.side, note.ratio);
}

// The chords of a scale that have a borrowed note: every chord of every form whose notes are all
// notes of the scale or borrowed, each read upward from each of its notes.
ChordTable buildBorrowedTable(Scale scale, bool five) {
  ChordTable table;
  auto just = justScale(scale);
  if (!just) return table;
  forEachChord(five, [&](Kind kind, const vector<size_t> & notes, size_t root) {
    bool borrowed = false;
    for (auto note : notes) {
      if (borrowedNote(*just, note))
        borrowed = true;
      else if (!just->contains(gamut::kExtendedDiamond[note]))
        return;
    }
    if (!borrowed) return;
    for (auto degree : notes) table[degree].push_back(readFrom(kind, root, notes, degree));
  });
  return table;
}

// The diamond scales' lists: each degree's otonal chords, then its utonal ones,
// then the chords that take notes from both.
ChordTable joinTables(const ChordTable & otonal, const ChordTable & utonal, const ChordTable & cross) {
  ChordTable table;
  for (auto * part : {&otonal, &utonal, &cross}) {
    for (auto & [degree, entries] : *part) table[degree].insert(table[degree].end(), entries.begin(), entries.end());
  }
  return table;
}

// The chords of notes up to four (size 4), or of exactly five.
const ChordTable & tableFor(Scale scale, int size, bool borrowed = false) {
  static const ChordTable otonal_lists = joinTables(buildTable(kOtonalChords, GamutSide::OTONAL), buildExtraTable(Scale::OTONAL), {});
  static const ChordTable utonal_lists = joinTables(buildTable(kUtonalChords, GamutSide::UTONAL), buildExtraTable(Scale::UTONAL), {});
  static const ChordTable otonal5_lists = buildTable(kOtonalNinths, GamutSide::OTONAL);
  static const ChordTable utonal5_lists = buildTable(kUtonalNinths, GamutSide::UTONAL);
  static const ChordTable cross = buildCrossTable(false);
  static const ChordTable cross5 = buildCrossTable(true);
  static const ChordTable diamond = joinTables(otonal_lists, utonal_lists, cross);
  static const ChordTable diamond5 = joinTables(otonal5_lists, utonal5_lists, cross5);
  // With the borrowed chords: the scale's own lists, then the chords that borrow.
  static const ChordTable otonal_b = joinTables(otonal_lists, buildBorrowedTable(Scale::OTONAL, false), {});
  static const ChordTable utonal_b = joinTables(utonal_lists, buildBorrowedTable(Scale::UTONAL, false), {});
  static const ChordTable otonal5_b = joinTables(otonal5_lists, buildBorrowedTable(Scale::OTONAL, true), {});
  static const ChordTable utonal5_b = joinTables(utonal5_lists, buildBorrowedTable(Scale::UTONAL, true), {});
  static const ChordTable none;
  bool five = size >= 5;
  if (borrowed) {
    if (scale == Scale::OTONAL) return five ? otonal5_b : otonal_b;
    if (scale == Scale::UTONAL) return five ? utonal5_b : utonal_b;
  }
  switch (scale) {
    case Scale::OTONAL:
      return five ? otonal5_lists : otonal_lists;
    case Scale::UTONAL:
      return five ? utonal5_lists : utonal_lists;
    case Scale::DIAMOND:
      return five ? diamond5 : diamond;
    default:
      return none;
  }
}

} // namespace

Direction directionOf(Kind kind) {
  for (auto & form : forms()) {
    if (form.kind == kind) return form.direction;
  }
  return Direction::UPWARD;
}

const vector<Entry> & degreeChords(Scale scale, size_t gamut_index, int size, bool borrowed) {
  static const vector<Entry> none;
  auto & table = tableFor(scale, size, borrowed);
  auto it = table.find(gamut_index);
  return it == table.end() ? none : it->second;
}

optional<string> triadName(Ratio second, Ratio third) {
  struct Triad {
    Ratio second, third;
    const char * name;
  };
  static const array<Triad, 6> triads = {{
      {Ratio{5, 4}, Ratio{3, 2}, "major"},
      {Ratio{6, 5}, Ratio{3, 2}, "minor"},
      {Ratio{7, 6}, Ratio{4, 3}, "narrow major"},
      {Ratio{8, 7}, Ratio{4, 3}, "narrow minor"},
      {Ratio{6, 5}, Ratio{7, 5}, "septimal diminished"},
      {Ratio{7, 6}, Ratio{7, 5}, "subharmonic diminished"},
  }};
  for (auto & triad : triads) {
    if (triad.second == second && triad.third == third) return string(triad.name);
  }
  return nullopt;
}

ScaleChords::ScaleChords(Scale scale, Tuning tuning, int key, bool borrowed) : scale_(scale), tuning_(tuning), borrowed_(borrowed && (scale == Scale::OTONAL || scale == Scale::UTONAL)) {
  int edo = edoStepsFor(tuning);
  auto just = justScale(scale);
  if (!chords::hasChords(scale) || edo <= 0 || !just) return;
  edo_ = edo;
  key_ = ((max(key, 0) % edo) + edo) % edo;
  held_.assign(static_cast<size_t>(edo), -1);
  vector<double> error(static_cast<size_t>(edo), 0.0);
  vector<int> rank(static_cast<size_t>(edo), 0);
  for (size_t i = 0; i < just->gamut.size(); i++) {
    auto & note = just->gamut[i];
    // A note of the scale, or with the setting a borrowed one, which never takes the key of a note of the scale.
    int note_rank = just->contains(note) ? 2 : (borrowed_ && borrowedNote(*just, i) ? 1 : 0);
    if (note_rank == 0) continue;
    int steps = note.ratio.steps(edo);
    auto step = static_cast<size_t>(((steps % edo) + edo) % edo);
    double off = fabs(note.ratio.cents() - steps * 1200.0 / edo);
    if (held_[step] >= 0 && (note_rank < rank[step] || (note_rank == rank[step] && off >= error[step] - 1e-9))) continue;
    held_[step] = static_cast<int>(i);
    rank[step] = note_rank;
    error[step] = off;
  }
}

bool ScaleChords::isBorrowed(size_t gamut_index) const {
  auto just = justScale(scale_);
  return borrowed_ && just && borrowedNote(*just, gamut_index);
}

optional<size_t> ScaleChords::degreeOf(int note_value) const {
  if (edo_ <= 0 || note_value < 0) return nullopt;
  auto step = static_cast<size_t>((((note_value - key_) % edo_) + edo_) % edo_);
  if (held_[step] < 0) return nullopt;
  return static_cast<size_t>(held_[step]);
}

bool ScaleChords::holds(size_t gamut_index) const {
  return edo_ > 0 && held_[static_cast<size_t>(stepOf(gamut_index))] == static_cast<int>(gamut_index);
}

int ScaleChords::stepOf(size_t gamut_index) const {
  if (edo_ <= 0) return 0;
  return ((ratioOf(gamut_index).steps(edo_) % edo_) + edo_) % edo_;
}

vector<const Entry *> ScaleChords::chordsOf(size_t gamut_index, int size) const {
  vector<const Entry *> out;
  if (edo_ <= 0) return out;
  for (auto & entry : degreeChords(scale_, gamut_index, size, borrowed_)) {
    bool held = true;
    for (auto note : entry.notes) held = held && held_[static_cast<size_t>(stepOf(note))] == static_cast<int>(note);
    if (held) out.push_back(&entry);
  }
  return out;
}

string ScaleChords::noteName(size_t gamut_index) const {
  if (key_ == 0 || edo_ <= 0) return string(gamut::kExtendedDiamond[gamut_index].spelling);
  return Note::keyToString(tuning_, (key_ + stepOf(gamut_index)) % edo_);
}

string ScaleChords::chordName(const Entry & entry) const {
  auto name = noteName(entry.root) + " " + kindName(entry.kind);
  if (entry.root != entry.notes[0]) name += " from " + noteName(entry.notes[0]);
  return name;
}

optional<ScaleChords> ScaleChords::otherSide() const {
  if (edo_ <= 0 || (scale_ != Scale::OTONAL && scale_ != Scale::UTONAL)) return nullopt;
  return ScaleChords(scale_ == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL, tuning_, key_, borrowed_);
}

optional<size_t> ScaleChords::noteAt(int note_value) const {
  if (auto degree = degreeOf(note_value)) return degree;
  if (auto other = otherSide()) return other->degreeOf(note_value);
  return nullopt;
}

static Result completeIn(const ScaleChords & scale, vector<int> given, int size, const map<int, size_t> & known) {
  Result result;
  if (!scale.hasChords()) return result;
  sort(given.begin(), given.end());
  given.erase(unique(given.begin(), given.end()), given.end());
  result.status = Status::NOT_A_DEGREE;
  if (given.empty()) return result;
  auto ratio_of = [&](int value) -> optional<size_t> {
    if (auto it = known.find(value); it != known.end()) return it->second;
    return scale.degreeOf(value);
  };
  // An upward candidate is found from the lowest played note, a downward one from the highest.
  auto low_degree = ratio_of(given.front());
  if (!low_degree) return result;
  result.status = Status::NOTHING_TO_ADD;
  if (static_cast<int>(given.size()) >= size) return result;
  result.status = Status::NO_CHORD;

  vector<size_t> given_notes; // distinct
  for (auto value : given) {
    auto note = ratio_of(value);
    if (!note) return result;
    if (find(given_notes.begin(), given_notes.end(), *note) == given_notes.end()) given_notes.push_back(*note);
  }
  const bool single = given.size() == 1;
  auto high_degree = ratio_of(given.back()); // a note of the scale: the loop above would have returned
  if (!high_degree) return result;

  auto add = [&](const Entry * entry) {
    auto in_entry = [&](size_t note) { return find(entry->notes.begin(), entry->notes.end(), note) != entry->notes.end(); };
    if (!all_of(given_notes.begin(), given_notes.end(), in_entry)) return;
    const bool downward = directionOf(entry->kind) == Direction::DOWNWARD;
    // A 7sus2 read from its root (or top note) has its ninth an octave higher than the other chords' ninths.
    const bool owned_sus2 = single && (entry->kind == Kind::SEVENTH_SUS2 || entry->kind == Kind::SUBHARMONIC_SEVENTH_SUS2) && entry->root == *low_degree;

    Completion chord;
    vector<pair<int, size_t>> placed; // value and ratio
    for (auto value : given) placed.emplace_back(value, *ratio_of(value));
    auto written = given_notes;
    if (downward) {
      // A downward chord hangs from its top note; nothing is added above it. The played notes
      // keep their octaves, the highest being the top. The others are added below, the nearest
      // first, so a chord cut to the size keeps the notes just below the top.
      const size_t top_note = *high_degree;
      const int top = given.back();
      vector<pair<int, size_t>> below; // steps below the top note, note
      for (auto note : entry->notes) {
        if (find(written.begin(), written.end(), note) != written.end()) continue;
        int steps = (((scale.stepOf(top_note) - scale.stepOf(note)) % scale.edo()) + scale.edo()) % scale.edo();
        // The 9 of a 7sus2 is a ninth below the top, not a second.
        if (owned_sus2 && (ratioOf(top_note) / ratioOf(note)).reduced() == Ratio{9, 8}) steps += scale.edo();
        below.emplace_back(steps, note);
      }
      sort(below.begin(), below.end());
      for (auto & [steps, note] : below) {
        if (static_cast<int>(placed.size()) >= size) break;
        placed.emplace_back(top - steps, note);
        written.push_back(note);
      }
      // A note below the lowest the track can hold: the chord is not offered.
      if (any_of(placed.begin(), placed.end(), [](const pair<int, size_t> & note) { return note.first < 0; })) return;
    } else {
      vector<pair<int, size_t>> above; // steps above the lowest note, note
      for (auto note : entry->notes) {
        if (find(written.begin(), written.end(), note) != written.end()) continue;
        int steps = (((scale.stepOf(note) - scale.stepOf(*low_degree)) % scale.edo()) + scale.edo()) % scale.edo();
        // The 9 of a 7sus2 is a ninth above the root, not a second.
        if (owned_sus2 && (ratioOf(note) / ratioOf(*low_degree)).reduced() == Ratio{9, 8}) steps += scale.edo();
        above.emplace_back(steps, note);
      }
      sort(above.begin(), above.end());
      for (auto & [steps, note] : above) {
        if (static_cast<int>(placed.size()) >= size) break;
        placed.emplace_back(given.front() + steps, note);
        written.push_back(note);
      }
    }
    sort(placed.begin(), placed.end());
    // A triad is named on its lowest note.
    auto lowest = placed.front().second;
    // A seventh chord at five or more columns repeats its first note an octave on: higher in an
    // upward chord, lower in a downward one.
    if (size >= 5 && placed.size() == 4 && entry->notes.size() == 4) {
      auto & first = downward ? placed.back() : placed.front();
      int value = downward ? first.first - scale.edo() : first.first + scale.edo();
      bool taken = any_of(placed.begin(), placed.end(), [&](const pair<int, size_t> & note) { return note.first == value; });
      if (value >= 0 && !taken) {
        if (downward)
          placed.insert(placed.begin(), {value, first.second});
        else
          placed.emplace_back(value, first.second);
        sort(placed.begin(), placed.end()); // the octave takes its place by pitch
      }
    }
    // The first column holds the played note: an upward chord rises from it, a downward one falls.
    if (downward) reverse(placed.begin(), placed.end());
    for (auto & [value, note] : placed) {
      chord.notes.push_back(value);
      chord.ratios.push_back(note);
    }
    bool repeat = any_of(result.chords.begin(), result.chords.end(), [&](const Completion & c) { return c.notes == chord.notes && c.ratios == chord.ratios; });
    if (repeat) return;

    chord.name = scale.chordName(*entry);
    chord.root = entry->root;
    chord.downward = downward;
    chord.altered = entry->kind == Kind::SEVENTH_SUS2 || entry->kind == Kind::SUBHARMONIC_SEVENTH_SUS2 || entry->kind == Kind::SEVEN_SHARP_NINE || entry->kind == Kind::SUBHARMONIC_SEVEN_SHARP_NINE || entry->kind == Kind::SEVEN_SHARP_NINE_FIFTH || entry->kind == Kind::SUBHARMONIC_SEVEN_SHARP_NINE_FIFTH;
    chord.whole = entry->notes;
    chord.seventh = entry->kind == Kind::HARMONIC_SEVENTH || entry->kind == Kind::SUBHARMONIC_SEVENTH;
    if (written.size() < entry->notes.size()) {
      optional<string> triad;
      if (written.size() == 3) {
        auto above = aboveRoot(written, lowest);
        triad = triadName(above[0], above[1]);
      }
      if (triad) {
        chord.name = scale.noteName(lowest) + " " + *triad;
        chord.triad = true;
      } else if (owned_sus2 && written.size() == 3)
        chord.name = scale.noteName(entry->root) + (downward ? " subharmonic" : "") + " seventh, no third";
      else
        chord.name += " (" + to_string(chord.notes.size()) + " notes)";
    }
    // A chord the list gives with three notes is a triad too.
    if (entry->notes.size() == 3) chord.triad = true;
    result.chords.push_back(std::move(chord));
  };
  // The candidates of a list size. One played note has its own list, each chord read in its
  // direction. Several played notes take the upward chords of the lowest note's list and the
  // downward chords of the highest note's, those of the direction the scale is named for first.
  auto candidates = [&](int list) {
    vector<const Entry *> out;
    if (single) return scale.chordsOf(*low_degree, list);
    vector<const Entry *> up, down;
    for (auto entry : scale.chordsOf(*low_degree, list)) {
      if (directionOf(entry->kind) == Direction::UPWARD) up.push_back(entry);
    }
    for (auto entry : scale.chordsOf(*high_degree, list)) {
      if (directionOf(entry->kind) == Direction::DOWNWARD) down.push_back(entry);
    }

    bool upward_first = scale.lists() != Scale::UTONAL;
    out = upward_first ? up : down;
    out.insert(out.end(), upward_first ? down.begin() : up.begin(), upward_first ? down.end() : up.end());
    return out;
  };
  // A note's own chord is a run of consecutive ratios from 4: its notes times 5/4, 6/4, 7/4, 8/4 and
  // 9/4 (harmonic) or its top note times 4/5 ... 4/9 (subharmonic); the width says how many are written.
  // The run stops at the first ratio the scale lacks, and a note names one if it has at least 4:5:6.
  // Only for one played note; a subharmonic chord hangs from it.
  auto run = [&](Direction direction, int count) {
    vector<pair<int, size_t>> out;
    const int base = given.front();
    out.emplace_back(base, *low_degree);
    for (int k = 5; k <= 9 && static_cast<int>(out.size()) < count; k++) {
      auto ratio = (direction == Direction::UPWARD ? ratioOf(*low_degree) * Ratio{k, 4} : ratioOf(*low_degree) * Ratio{4, k}).reduced();
      optional<size_t> note;
      for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (ratioOf(i) == ratio) note = i;
      }
      if (!note || !scale.holds(*note)) break;
      int octaves = k >= 8 ? 1 : 0;
      int offset = direction == Direction::UPWARD ? scale.stepOf(*note) - scale.stepOf(*low_degree) : scale.stepOf(*low_degree) - scale.stepOf(*note);
      offset = ((offset % scale.edo()) + scale.edo()) % scale.edo() + octaves * scale.edo();
      int value = direction == Direction::UPWARD ? base + offset : base - offset;
      if (value < 0) break;
      out.emplace_back(value, *note);
    }
    return out;
  };
  if (single) {
    const Direction preferred = scale.lists() == Scale::UTONAL ? Direction::DOWNWARD : Direction::UPWARD;
    const Direction other = preferred == Direction::UPWARD ? Direction::DOWNWARD : Direction::UPWARD;
    size_t preferred_length = run(preferred, kMaxSize).size();
    size_t other_length = run(other, kMaxSize).size();
    // The longer run comes first; if they are equally long, the kind the scale is named for.
    vector<Direction> order;
    if (other_length > preferred_length)
      order = {other, preferred};
    else
      order = {preferred, other};
    auto emit_run = [&](Direction direction) {
      auto notes = run(direction, size);
      Completion chord;
      for (auto & [value, note] : notes) {
        chord.notes.push_back(value);
        chord.ratios.push_back(note);
      }
      if (any_of(result.chords.begin(), result.chords.end(), [&](const Completion & c) { return c.notes == chord.notes && c.ratios == chord.ratios; })) return;
      const bool up = direction == Direction::UPWARD;
      chord.root = *low_degree;
      chord.downward = !up;
      chord.seventh = true;
      const string root = scale.noteName(*low_degree);
      const string family = up ? "harmonic" : "subharmonic";
      switch (notes.size()) {
        case 2:
          chord.name = root + " " + family + " seventh (2 notes)";
          break;
        case 3: {
          // A triad is named on its lowest note: C major, F minor.
          const size_t lowest_note = up ? notes.front().second : notes.back().second;
          vector<size_t> members;
          for (auto & [value, note] : notes) members.push_back(note);
          auto above = aboveRoot(members, lowest_note);
          auto triad = triadName(above[0], above[1]);
          chord.name = triad ? scale.noteName(lowest_note) + " " + *triad : root + " " + family + " seventh (3 notes)";
          chord.triad = triad.has_value();
          break;
        }
        case 4:
        case 5:
          chord.name = root + " " + family + " seventh";
          break;
        default:
          chord.name = root + " " + family + " ninth";
          break;
      }
      result.chords.push_back(std::move(chord));
    };
    auto length_of = [&](Direction direction) { return direction == preferred ? preferred_length : other_length; };
    // The width chooses the class of chord: a triad, a seventh chord (four and five columns) or a
    // ninth chord. In each class the note's own run comes first if it reaches the class, then the
    // chords the note owns that fill the width (a 7sus2 first), then the first chord of the class
    // in the note's list; a ninth class falls back to the seventh class.
    struct Owned {
      int list;
      vector<Kind> kinds;
    };
    struct Class {
      size_t run_length;
      int list;
      vector<Owned> owned;
    };
    // Whether the scale has the 5 above the note (the 1/5 below it, for a downward chord).
    auto has_fifth = [&](bool up) {
      auto ratio = (ratioOf(*low_degree) * (up ? Ratio{5, 4} : Ratio{4, 5})).reduced();
      for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (ratioOf(i) == ratio && scale.holds(i)) return true;
      }
      return false;
    };
    // A downward kind first where the scale is named for it.
    auto by_direction = [&](Kind up, Kind down) {
      return preferred == Direction::UPWARD ? vector<Kind>{up, down} : vector<Kind>{down, up};
    };
    const auto sus2 = by_direction(Kind::SEVENTH_SUS2, Kind::SUBHARMONIC_SEVENTH_SUS2);
    const auto sharp_nine = by_direction(Kind::SEVEN_SHARP_NINE, Kind::SUBHARMONIC_SEVEN_SHARP_NINE);
    const auto sharp_nine_fifth = by_direction(Kind::SEVEN_SHARP_NINE_FIFTH, Kind::SUBHARMONIC_SEVEN_SHARP_NINE_FIFTH);
    vector<Class> classes;
    if (size >= 6)
      classes = {{6, 5, {{4, sus2}, {5, sharp_nine_fifth}}}, {4, 4, {}}};
    else if (size >= 4)
      classes = {{4, 4, {{4, sus2}, {4, sharp_nine}}}};
    else
      classes = {{3, 0, {{4, sus2}}}};
    for (auto & klass : classes) {
      bool has_run = false;
      for (auto direction : order) {
        if (length_of(direction) >= klass.run_length) {
          emit_run(direction);
          has_run = true;
        }
      }
      // With no run that reaches the class, a chord the note owns comes first; the rest of the list keeps its order.
      for (auto & owned : klass.owned) {
        if (has_run) break;
        for (auto kind : owned.kinds) {
          for (auto entry : scale.chordsOf(*low_degree, owned.list)) {
            if (entry->kind != kind || ownerOf(*entry) != *low_degree) continue;
            // A 7sus2 is owned only by a note whose scale lacks its 5 (or 1/5): it has no run to give.
            if ((kind == Kind::SEVENTH_SUS2 || kind == Kind::SUBHARMONIC_SEVENTH_SUS2) && has_fifth(kind == Kind::SEVENTH_SUS2)) continue;
            add(entry);
          }
        }
      }
      if (klass.list == 0) continue;
      for (auto entry : scale.chordsOf(*low_degree, klass.list)) {
        if (static_cast<int>(entry->notes.size()) == klass.list) {
          add(entry);
          break;
        }
      }
    }
    // The other runs and chords follow as alternatives.
    for (auto direction : order) {
      if (length_of(direction) >= 3) emit_run(direction);
    }
  }
  // Ninth chords come first at a width of six or more, then the seventh chords; at five columns
  // the seventh chords are first and the ninth chords follow.
  if (size >= 6) {
    for (auto entry : candidates(5)) add(entry);
    for (auto entry : candidates(4)) add(entry);
  } else {
    for (auto entry : candidates(4)) add(entry);
    if (size >= 5) {
      for (auto entry : candidates(5)) add(entry);
    }
  }
  // A chord with a borrowed note says so.
  for (auto & chord : result.chords) {
    chord.borrowed = any_of(chord.ratios.begin(), chord.ratios.end(), [&](size_t note) { return scale.isBorrowed(note); });
    if (chord.borrowed) chord.name += " (borrowed)";
  }
  if (!result.chords.empty()) result.status = Status::OK;
  return result;
}

// What a chord is, for telling two keys' chords apart: its root and its notes.
static vector<size_t> chordIdentity(const Completion & chord) {
  vector<size_t> id = chord.whole.empty() ? chord.ratios : chord.whole;
  sort(id.begin(), id.end());
  id.insert(id.begin(), chord.root);
  return id;
}

// The first chord of every key of the scale that owns a chord, at a width of four with no bass.
static vector<vector<size_t>> keyFirstChords(const ScaleChords & scale) {
  vector<vector<size_t>> out;
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (!scale.holds(i) || scale.isBorrowed(i)) continue;
    const int value = scale.edo() * 8 + scale.stepOf(i);
    auto first = completeIn(scale, {value}, 4, {{value, i}});
    if (first.status == Status::OK && first.chords[0].root == i) out.push_back(chordIdentity(first.chords[0]));
  }
  return out;
}

// The number of notes of the chords a width asks for: a triad, a seventh chord (four and five columns) or a ninth chord.
static size_t chordNotesAt(int size) { return size >= 6 ? 5 : size >= 4 ? 4 : 3; }

static const vector<size_t> & notesOf(const Completion & chord) { return chord.whole.empty() ? chord.ratios : chord.whole; }

// A key that owns no chord chooses among every chord of its list that has the notes the width asks for, wherever it stands: one that is no key's first chord comes before one that is, and a plain chord before a suspended or sharp-nine one.
static void preferOthersFirstChords(const ScaleChords & scale, Result & result, size_t key_note, int size) {
  if (result.status != Status::OK || result.chords.empty() || result.chords[0].root == key_note) return;
  // A chord with a borrowed note counts as the key's own where borrowed chords are on.
  if (result.chords[0].borrowed) return;
  auto firsts = keyFirstChords(scale);
  auto is_first = [&](const Completion & c) { return find(firsts.begin(), firsts.end(), chordIdentity(c)) != firsts.end(); };
  // Only among the chords of the class the width asks for; a list with none of them uses the class of its first chord.
  size_t wanted = chordNotesAt(size);
  if (none_of(result.chords.begin(), result.chords.end(), [&](const Completion & c) { return notesOf(c).size() == wanted; })) wanted = notesOf(result.chords[0]).size();
  auto in_class = [&](const Completion & c) { return notesOf(c).size() == wanted; };
  // The class first, in the list's order otherwise; then the plain chords before the suspended and sharp-nine ones.
  stable_partition(result.chords.begin(), result.chords.end(), in_class);
  auto end = find_if_not(result.chords.begin(), result.chords.end(), in_class);
  stable_sort(result.chords.begin(), end, [&](const Completion & a, const Completion & b) { return pair(is_first(a), a.altered) < pair(is_first(b), b.altered); });
}

static Result completeRaw(const ScaleChords & scale, vector<int> given, int size, const map<int, size_t> & known) {
  auto result = completeIn(scale, given, size, known);
  if (result.status == Status::OK) return result;
  auto lacks = [&](const ScaleChords & s, int value) {
    auto it = known.find(value);
    return it != known.end() ? !s.holds(it->second) : !s.degreeOf(value);
  };
  if (!any_of(given.begin(), given.end(), [&](int value) { return lacks(scale, value); })) return result;
  auto other = scale.otherSide();
  if (!other) return result;
  auto fallback = completeIn(*other, given, size, known);
  return fallback.status == Status::OK ? fallback : result;
}

Result complete(const ScaleChords & scale, vector<int> given, int size, const map<int, size_t> & known) {
  auto result = completeRaw(scale, given, size, known);
  if (given.size() == 1 && result.status == Status::OK) {
    // A note the scale lacks has the chords of the other side, and so the other side's first chords.
    const ScaleChords * chosen = &scale;
    optional<ScaleChords> other_side;
    optional<size_t> note;
    if (auto it = known.find(given[0]); it != known.end()) note = it->second;
    else note = scale.degreeOf(given[0]);
    if (!note || !scale.holds(*note)) {
      other_side = scale.otherSide();
      if (other_side) {
        if (!note) note = other_side->degreeOf(given[0]);
        chosen = &*other_side;
      }
    }
    if (note) preferOthersFirstChords(*chosen, result, *note, size);
  }
  return result;
}

Result completeOver(const ScaleChords & scale, int bass, int other, int size, const map<int, size_t> & known) {
  if (scale.edo() <= 0) return complete(scale, {bass, other}, size, known);
  auto result = complete(scale, {other}, size, known);
  if (result.status != Status::OK) return result;
  auto ratio_of = [&](int value) -> optional<size_t> {
    if (auto it = known.find(value); it != known.end()) return it->second;
    return scale.noteAt(value);
  };
  auto bass_note = ratio_of(bass);
  auto key_note = ratio_of(other);
  if (!bass_note || !key_note) return result;
  // The two notes must be at an interval of the gamut, whatever their octaves.
  const auto between = (ratioOf(*key_note) / ratioOf(*bass_note)).reduced();
  bool fits = false;
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) fits = fits || ratioOf(i).reduced() == between;
  if (!fits) {
    Result none;
    none.status = Status::NO_CHORD_OVER_BASS;
    none.message = "No chord over the bass " + scale.noteName(*bass_note) + " with " + scale.noteName(*key_note);
    return none;
  }
  auto same_note = [](size_t a, size_t b) { return a == b || ratioOf(a).reduced() == ratioOf(b).reduced(); };
  // A key that owns no chord (the chord is named after another note) gives one that contains the bass first, among the chords the width asks for.
  if (result.chords[0].root != *key_note) {
    auto contains_bass = [&](const Completion & c) {
      auto & notes = notesOf(c);
      return std::any_of(notes.begin(), notes.end(), [&](size_t note) { return same_note(note, *bass_note); });
    };
    const size_t wanted = notesOf(result.chords[0]).size();
    auto it = std::find_if(result.chords.begin(), result.chords.end(), [&](const Completion & c) { return notesOf(c).size() == wanted && contains_bass(c); });
    if (it == result.chords.end()) it = std::find_if(result.chords.begin(), result.chords.end(), contains_bass);
    if (it != result.chords.end()) std::rotate(result.chords.begin(), it, it + 1);
  }
  nameOverBass(scale, result.chords[0], bass, known);
  return result;
}

void nameOverBass(const ScaleChords & scale, Completion & chord, int bass, const map<int, size_t> & known) {
  optional<size_t> bass_note;
  if (auto it = known.find(bass); it != known.end()) bass_note = it->second;
  else bass_note = scale.noteAt(bass);
  if (!bass_note) return;
  const bool same = chord.root == *bass_note || ratioOf(chord.root).reduced() == ratioOf(*bass_note).reduced();
  if (chord.downward || !same) chord.name += " / " + scale.noteName(*bass_note);
}

int cursorWidthOrBelow(int width) {
  int out = kCursorWidths.front();
  for (int w : kCursorWidths) {
    if (w <= width) out = w;
  }
  return out;
}

int widerCursorWidth(int width) {
  width = cursorWidthOrBelow(width);
  for (int w : kCursorWidths) {
    if (w > width) return w;
  }
  return width;
}

int narrowerCursorWidth(int width) {
  width = cursorWidthOrBelow(width);
  int out = kCursorWidths.front();
  for (int w : kCursorWidths) {
    if (w < width) out = w;
  }
  return out;
}

CursorColumns cursorColumns(int width) {
  switch (cursorWidthOrBelow(width)) {
    case 1:
      return {0, 1};
    case kTenorWidth:
      return {kBassColumns, kTenorColumns + kClosingColumns};
    case kTriadWidth:
      return {kBassColumns + kTenorColumns, kTriadColumns};
    case kAltoWidth:
      return {kBassColumns + kTenorColumns, kAltoColumns + kClosingColumns};
    default:
      return {kBassColumns + kTenorColumns, kAltoColumns + kSopranoColumns};
  }
}

namespace {
// The humanizing is the one place the entry is random on purpose: drawn once, when it is made, and written in the cells.
NoiseGenerator & humanizerSource() {
  static NoiseGenerator source(std::random_device{}());
  return source;
}
// A draw in [0, 1).
double unit(NoiseGenerator & source) { return (static_cast<double>(source.next()) + 1.0) / 2.0; }
} // namespace

void seedHumanizer(unsigned seed) { humanizerSource() = NoiseGenerator(seed); }

vector<Spread> humanize(const vector<StackRole> & roles) {
  auto & source = humanizerSource();
  vector<Spread> out;
  double at = 0.0;
  for (size_t i = 0; i < roles.size(); i++) {
    if (i > 0) at += kStaggerMinSeconds + unit(source) * (kStaggerMaxSeconds - kStaggerMinSeconds);
    int percent = kFirstPercent, jitter = kFirstJitter;
    if (roles[i] == StackRole::LOWER_TENOR) percent = kLowerTenorPercent, jitter = kTenorJitter;
    if (roles[i] == StackRole::UPPER_TENOR) percent = kUpperTenorPercent, jitter = kTenorJitter;
    out.push_back({at, percent - jitter + std::min(2 * jitter, static_cast<int>(unit(source) * (2 * jitter + 1)))});
  }
  return out;
}

namespace {

// The scale's note at a ratio (octaves ignored), if it holds one.
optional<size_t> scaleNoteAt(const ScaleChords & scale, Ratio ratio) {
  ratio = ratio.reduced();
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (ratioOf(i).reduced() == ratio && scale.holds(i)) return i;
  }
  return nullopt;
}

int stepsAbove(const ScaleChords & scale, size_t from, size_t to) {
  return ((scale.stepOf(to) - scale.stepOf(from)) % scale.edo() + scale.edo()) % scale.edo();
}

// The scale's note a ratio above (or below) a note on `value`, if it holds one.
Column noteAbove(const ScaleChords & scale, int value, size_t from, Ratio ratio) {
  auto note = scaleNoteAt(scale, ratioOf(from) * ratio);
  if (!note) return nullopt;
  return Placed{value + stepsAbove(scale, from, *note), *note};
}

Column noteBelow(const ScaleChords & scale, int value, size_t from, Ratio ratio) {
  auto note = scaleNoteAt(scale, ratioOf(from) * ratio);
  if (!note) return nullopt;
  return Placed{value - stepsAbove(scale, *note, from), *note};
}

optional<size_t> noteOfValue(const ScaleChords & scale, int value, const map<int, size_t> & known) {
  if (auto it = known.find(value); it != known.end()) return it->second;
  return scale.noteAt(value);
}

bool sameNote(size_t a, size_t b) { return a == b || ratioOf(a).reduced() == ratioOf(b).reduced(); }

// Whether two notes are at an interval of the gamut, whatever their octaves.
bool atGamutInterval(size_t a, size_t b) {
  const auto between = (ratioOf(b) / ratioOf(a)).reduced();
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (ratioOf(i).reduced() == between) return true;
  }
  return false;
}

// Whether the bass is the chord's fundamental: every note of the chord is in its series. For an upward chord on
// R the bass is R, or R divided by 3, 5 or 7; for a downward chord it is one of the chord's own notes.
bool isFundamental(const Completion & chord, size_t bass) {
  if (chord.downward) {
    auto & notes = notesOf(chord);
    return any_of(notes.begin(), notes.end(), [&](size_t note) { return sameNote(note, bass); });
  }
  for (int divisor : {1, 3, 5, 7}) {
    if ((ratioOf(chord.root) / Ratio{divisor, 1}).reduced() == ratioOf(bass).reduced()) return true;
  }
  return false;
}

// The kind of chord a bass commits to: that of the first chord the chord key of its note gives (four columns, no bass).
optional<Completion> keyTriad(const ScaleChords & scale, int key_note, const map<int, size_t> & known);

bool bassIsDownward(const ScaleChords & scale, int bass, size_t bass_note, int width = kMaxCursorWidth) {
  const int edo = scale.edo();
  // A note of a high octave, so that a downward chord has room below it.
  const int value = (bass % edo) + 8 * edo;
  // At the triad width the kind is that of the triad the same key gives there.
  if (width == kTriadWidth) {
    auto triad = keyTriad(scale, value, {{value, bass_note}});
    return triad && triad->downward;
  }
  auto first = complete(scale, {value}, kAltoColumns, {{value, bass_note}});
  return first.status == Status::OK && first.chords[0].downward;
}

// The Tenor on an anchor: the anchor and the fifth above it (below it, for a downward Tenor, written falling from the
// anchor); a note the scale lacks is an empty column. The lowest note starts first.
Tenor tenorOn(const ScaleChords & scale, int anchor, size_t note, bool downward, bool after_bass) {
  Tenor out;
  out.downward = downward;
  out.columns.push_back(Placed{anchor, note});
  out.columns.push_back(downward ? noteBelow(scale, anchor, note, Ratio{2, 3}) : noteAbove(scale, anchor, note, Ratio{3, 2}));
  out.closing = Placed{anchor + scale.edo(), note};
  // The fifth is named only where it is written.
  out.name = scale.noteName(note);
  if (out.columns[1]) out.name += downward ? " subharmonic fifth" : " harmonic fifth";
  // The notes start in turn, the lowest first and the closing note last: an upward Tenor is anchor, fifth; a downward one
  // fifth, anchor. A bass key's Bass is the first of them, on the row.
  vector<StackRole> roles;
  if (after_bass) roles.push_back(StackRole::FIRST);
  roles.push_back(StackRole::LOWER_TENOR);
  if (out.columns[1]) roles.push_back(StackRole::UPPER_TENOR);
  roles.push_back(StackRole::UPPER_TENOR);
  auto spread = humanize(roles);
  size_t at = 0;
  if (after_bass) out.bass = spread[at++];
  const Spread first = spread[at++];
  if (out.columns[1]) {
    const Spread second = spread[at++];
    out.spread = downward ? array<Spread, 3>{second, first, spread[at]} : array<Spread, 3>{first, second, spread[at]};
  } else {
    out.spread = {first, Spread{}, spread[at]};
  }
  return out;
}

// The chord a key gives under a bass, as a bass chooses it: of the key's four-note chords the first that has the kind
// the bass committed to and has the bass as its fundamental; else (none) the chord it gives with no bass.
optional<Completion> conformingChord(const ScaleChords & scale, size_t bass_note, bool downward, int key_note, size_t key_ratio, const map<int, size_t> & known) {
  auto candidates = complete(scale, {key_note}, kAltoColumns, known);
  if (candidates.status != Status::OK) return nullopt;
  auto firsts = keyFirstChords(scale);
  // A chord with a borrowed note counts as the key's own where borrowed chords are on, as in a key's own choice.
  auto is_first = [&](const Completion & c) { return !c.borrowed && find(firsts.begin(), firsts.end(), chordIdentity(c)) != firsts.end(); };
  // A chord the key owns is the first chord it gives, where that is named for its own note.
  const auto own = chordIdentity(candidates.chords[0]);
  auto owned = [&](const Completion & c) { return sameNote(candidates.chords[0].root, key_ratio) && chordIdentity(c) == own; };
  vector<Completion> fits;
  for (auto & c : candidates.chords) {
    if (notesOf(c).size() == static_cast<size_t>(kAltoColumns) && c.downward == downward && isFundamental(c, bass_note)) fits.push_back(c);
  }
  if (fits.empty()) return nullopt;
  // The usual order: a chord the key owns, then a chord no key gives first, then plain before suspended and sharp-nine, then the list's.
  stable_sort(fits.begin(), fits.end(), [&](const Completion & a, const Completion & b) {
    return tuple(!owned(a), is_first(a), a.altered) < tuple(!owned(b), is_first(b), b.altered);
  });
  return fits.front();
}

} // namespace

Tenor bassTenor(const ScaleChords & scale, int bass, const map<int, size_t> & known, int width) {
  auto note = noteOfValue(scale, bass, known);
  if (!note || scale.edo() <= 0) return {};
  return tenorOn(scale, bass + scale.edo(), *note, bassIsDownward(scale, bass, *note, width), true);
}

Tenor bassTenorUnder(const ScaleChords & scale, int bass, const Completion * chord, const map<int, size_t> & known, int width) {
  auto note = noteOfValue(scale, bass, known);
  if (!note || scale.edo() <= 0) return {};
  if (chord && !chord->notes.empty() && isFundamental(*chord, *note)) return tenorOn(scale, bass + scale.edo(), *note, chord->downward, true);
  return bassTenor(scale, bass, known, width);
}

namespace {

// The key's first triad of the library: its own run of three where the scale has it, else the first three-note chord
// by the usual order (the one it owns, then one no key gives first, then the list's).
optional<Completion> keyTriad(const ScaleChords & scale, int key_note, const map<int, size_t> & known) {
  auto candidates = complete(scale, {key_note}, kTriadColumns, known);
  if (candidates.status != Status::OK) return nullopt;
  // The key's own run of three, where the scale has it (a run lists first).
  for (auto & chord : candidates.chords) {
    if (chord.triad && chord.whole.empty()) return chord;
    break;
  }
  // A major or minor triad the key is the root of: a traditional triad before the others.
  if (auto note = noteOfValue(scale, key_note, known)) {
    const string root = scale.noteName(*note);
    for (auto & chord : candidates.chords) {
      if (!chord.triad || chord.name.rfind(root + " ", 0) != 0) continue;
      const auto kind = chord.name.substr(root.size() + 1);
      if (kind.rfind("major", 0) == 0 || kind.rfind("minor", 0) == 0) return chord;
    }
  }
  for (auto & chord : candidates.chords) {
    if (chord.triad) return chord;
  }
  return nullopt;
}

} // namespace

Levels chordLevels(const ScaleChords & scale, optional<int> bass, int key_note, int width, const map<int, size_t> & known, bool raised) {
  Levels out;
  width = cursorWidthOrBelow(width);
  const int upper = cursorColumns(width).upper;
  out.upper.assign(static_cast<size_t>(upper), nullopt);
  out.to = out.upper.size();
  auto key_ratio = noteOfValue(scale, key_note, known);
  // At a width of four the chord key writes the Tenor, on the key's note an octave below the keyboard's, and the closing note.
  const int tenor_anchor = key_note - scale.edo();
  auto key_alone = [&]() {
    if (!key_ratio) return;
    if (width == kTenorWidth) {
      if (tenor_anchor >= 0) out.upper[0] = Placed{tenor_anchor, *key_ratio};
    } else {
      out.upper[0] = Placed{key_note, *key_ratio};
    }
  };
  if (raised && (width == kTriadWidth || width == kAltoWidth) && scale.hasChords()) {
    out.status = Status::NO_REGISTER;
    out.message = "The cursor does not reach the Soprano";
    out.to = 0;
    return out;
  }
  if (width <= 1 || !scale.hasChords()) {
    out.status = Status::NO_SCALE;
    key_alone();
    return out;
  }
  auto bass_note = bass ? noteOfValue(scale, *bass, known) : nullopt;
  // The name ends "/ bass" for a bass that is not the chord's own root, whichever way the chord goes.
  auto nameUnder = [&](Completion & chord) {
    if (bass && !(bass_note && sameNote(chord.root, *bass_note))) nameOverBass(scale, chord, *bass, known);
  };
  if (bass && bass_note && key_ratio) {
    // A bass and a key's note at no interval of the gamut give no chord: the key's note alone.
    if (!atGamutInterval(*bass_note, *key_ratio)) {
      out.status = Status::NO_CHORD_OVER_BASS;
      out.message = "No chord over the bass " + scale.noteName(*bass_note) + " with " + scale.noteName(*key_ratio);
      key_alone();
      return out;
    }
  }
  if (width == kTenorWidth) {
    // The bass key writes one note and decides nothing: the chord key's Tenor is of its own kind.
    if (!key_ratio || tenor_anchor < 0) {
      out.status = Status::NOT_A_DEGREE;
      return out;
    }
    auto tenor = tenorOn(scale, tenor_anchor, *key_ratio, bassIsDownward(scale, key_note, *key_ratio), false);
    out.upper = tenor.columns;
    out.upper.push_back(tenor.closing);
    out.spread.assign(tenor.spread.begin(), tenor.spread.end());
    out.status = Status::OK;
    out.chord.name = tenor.name;
    out.chord.root = *key_ratio;
    out.chord.downward = tenor.downward;
    for (auto & column : tenor.columns) {
      if (!column) continue;
      out.chord.notes.push_back(column->value);
      out.chord.ratios.push_back(column->ratio);
    }
    nameUnder(out.chord);
    return out;
  }
  Result result;
  if (width == kTriadWidth) {
    if (auto triad = keyTriad(scale, key_note, known)) {
      result.status = Status::OK;
      result.chords.push_back(*triad);
      nameUnder(result.chords[0]);
    } else {
      result.status = Status::NO_CHORD; // no triad of the library has the key's note
    }
  } else {
    if (bass && bass_note && key_ratio) {
      if (auto chord = conformingChord(scale, *bass_note, bassIsDownward(scale, *bass, *bass_note), key_note, *key_ratio, known)) {
        result.status = Status::OK;
        result.chords.push_back(*chord);
        nameUnder(result.chords[0]);
      }
    }
    if (result.status != Status::OK) {
      result = complete(scale, {key_note}, kAltoColumns, known);
      if (result.status == Status::OK) nameUnder(result.chords[0]);
    }
  }
  out.status = result.status;
  if (result.status != Status::OK) {
    key_alone();
    return out;
  }
  auto & chord = result.chords[0];
  for (size_t i = 0; i < chord.notes.size() && i < out.upper.size(); i++) out.upper[i] = Placed{chord.notes[i], chord.ratios[i]};
  if (width == kAltoWidth && key_ratio) {
    // The closing note: the key's note an octave above the keyboard's, the anchor of the Soprano.
    out.upper[kAltoColumns] = Placed{key_note + scale.edo(), *key_ratio};
  }
  if (width == kMaxCursorWidth) out.to = raised ? out.upper.size() : static_cast<size_t>(kAltoColumns);
  if (width == kMaxCursorWidth) out.from = raised ? static_cast<size_t>(kAltoColumns) : 0;
  if (width == kMaxCursorWidth && raised && key_ratio) {
    // The Soprano: a key's own harmonic or subharmonic seventh has the one of the table, on the key's note an octave above
    // the keyboard's. Any other chord (a chord read from a note that does not name it too) has its anchor alone.
    const int base = key_note + scale.edo();
    if (chord.seventh && sameNote(chord.root, chord.ratios[0])) {
      static constexpr Ratio kUp[kSopranoColumns] = {{1, 1}, {9, 8}, {5, 4}, {3, 2}, {7, 4}};
      static constexpr Ratio kDown[kSopranoColumns] = {{1, 1}, {8, 9}, {4, 5}, {2, 3}, {4, 7}};
      for (int k = 0; k < kSopranoColumns; k++) {
        out.upper[static_cast<size_t>(kAltoColumns + k)] = chord.downward ? noteBelow(scale, base, chord.root, kDown[k]) : noteAbove(scale, base, chord.root, kUp[k]);
      }
      // A ninth is named where the Soprano has its second note.
      if (out.upper[kAltoColumns + 1]) {
        if (auto at = chord.name.find(" seventh"); at != string::npos) chord.name.replace(at, 8, " ninth");
      }
    } else {
      out.upper[kAltoColumns] = Placed{base, *key_ratio};
    }
  }
  out.chord = chord;
  return out;
}

Levels raisedBassLevels(const ScaleChords & scale, int bass, int width, const map<int, size_t> & known) {
  Levels out;
  width = cursorWidthOrBelow(width);
  auto note = noteOfValue(scale, bass, known);
  if (width <= 1 || !note || !scale.hasChords()) return out;
  auto tenor = bassTenor(scale, bass, known, width);
  if (tenor.columns.empty()) return out;
  out.status = Status::OK;
  out.upper = tenor.columns;
  out.chord.name = tenor.name;
  out.chord.root = *note;
  out.chord.downward = tenor.downward;
  // With no Bass the lowest Tenor note is the first, on the row.
  const double lowest = min(tenor.columns[1] ? tenor.spread[tenor.downward ? 1 : 0].seconds : tenor.spread[0].seconds, tenor.spread[0].seconds);
  auto spread = tenor.spread;
  for (auto & each : spread) each.seconds = max(0.0, each.seconds - lowest);
  for (int i = 0; i < kTenorColumns; i++) out.spread.push_back(spread[static_cast<size_t>(i)]);
  if (width == kTenorWidth) {
    out.upper.push_back(tenor.closing);
    out.spread.push_back(spread[2]);
  } else {
    // The chord key of the same note, two octaves up, gives the rest.
    const int key_note = bass + 2 * scale.edo();
    auto chord = chordLevels(scale, nullopt, key_note, width, {{key_note, *note}});
    if (chord.status != Status::OK) {
      out.upper.insert(out.upper.end(), chord.upper.begin(), chord.upper.begin() + (chord.to > 0 ? static_cast<ptrdiff_t>(chord.to) : 0));
      out.to = out.upper.size();
      return out;
    }
    const size_t alto = width == kMaxCursorWidth ? static_cast<size_t>(kAltoColumns) : chord.upper.size();
    out.upper.insert(out.upper.end(), chord.upper.begin(), chord.upper.begin() + static_cast<ptrdiff_t>(alto));
    out.chord = chord.chord;
  }
  out.to = out.upper.size();
  return out;
}

} // namespace chords
