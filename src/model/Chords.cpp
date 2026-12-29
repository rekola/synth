#include "Chords.h"
#include "Note.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>
#include <set>

#include "../dsp/NoiseGenerator.h"
#include <tuple>

using namespace std;

namespace chords {
namespace {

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
      // The minor seventh is its own mirror. The minor ninth and the septimal minor ninth (the 7sus2 with its minor third) are
      // not, and have a subharmonic form each.
      {Kind::MINOR_SEVENTH, {Ratio{6, 5}, Ratio{3, 2}, Ratio{9, 5}}, Direction::UPWARD},                                                 // 10:12:15:18
      {Kind::MINOR_NINTH, {Ratio{9, 8}, Ratio{6, 5}, Ratio{3, 2}, Ratio{9, 5}}, Direction::UPWARD},                                      // 20:24:30:36:45
      {Kind::SUBHARMONIC_MINOR_NINTH, {Ratio{9, 8}, Ratio{5, 4}, Ratio{3, 2}, Ratio{15, 8}}, Direction::DOWNWARD, Ratio{9, 8}},          // 1/20:1/24:1/30:1/36:1/45
      {Kind::SEPTIMAL_MINOR_NINTH, {Ratio{9, 8}, Ratio{6, 5}, Ratio{3, 2}, Ratio{7, 4}}, Direction::UPWARD},                             // 20:24:30:35:45
      {Kind::SUBHARMONIC_SEPTIMAL_MINOR_NINTH, {Ratio{9, 8}, Ratio{9, 7}, Ratio{3, 2}, Ratio{15, 8}}, Direction::DOWNWARD, Ratio{9, 8}}, // 1/20:1/24:1/30:1/35:1/45
      // The harmonic seventh with the ninth and the fifteenth harmonic of the next octave of the series, and its mirror.
      {Kind::HARMONIC_FIFTEENTH, {Ratio{9, 8}, Ratio{5, 4}, Ratio{3, 2}, Ratio{7, 4}, Ratio{15, 8}}, Direction::UPWARD},                      // 8:9:10:12:14:15
      {Kind::SUBHARMONIC_FIFTEENTH, {Ratio{15, 14}, Ratio{5, 4}, Ratio{3, 2}, Ratio{5, 3}, Ratio{15, 8}}, Direction::DOWNWARD, Ratio{15, 8}}, // 1/8:1/9:1/10:1/12:1/14:1/15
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
      return "subharmonic ninth";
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
    case Kind::MINOR_SEVENTH:
      return "minor seventh";
    case Kind::MINOR_NINTH:
      return "minor ninth";
    case Kind::SUBHARMONIC_MINOR_NINTH:
      return "subharmonic minor ninth";
    case Kind::SEPTIMAL_MINOR_NINTH:
      return "septimal minor ninth";
    case Kind::SUBHARMONIC_SEPTIMAL_MINOR_NINTH:
      return "subharmonic septimal minor ninth";
    case Kind::HARMONIC_FIFTEENTH:
      return "harmonic fifteenth";
    case Kind::SUBHARMONIC_FIFTEENTH:
      return "subharmonic fifteenth";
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

optional<size_t> gamutIndexOf(Ratio ratio) {
  const auto reduced = ratio.reduced();
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (ratioOf(i) == reduced) return i;
  }
  return nullopt;
}

// Whether the note is a degree of the scale.
bool isDegree(Scale scale, size_t index) {
  auto just = justScale(scale);
  return just && hasChords(scale) && index < gamut::kExtendedDiamond.size() && just->contains(gamut::kExtendedDiamond[index]);
}

// Whether it is on the scale's harmonic side, as a degree or a supporting note.
bool isNative(Scale scale, size_t index) {
  auto just = justScale(scale);
  return just && hasChords(scale) && index < gamut::kExtendedDiamond.size() && just->isNative(gamut::kExtendedDiamond[index]);
}

// Whether a chord of the scale may have this note: for otonal and utonal any of the gamut, for the diamond its own.
bool isAvailable(Scale scale, size_t index) {
  if (index >= gamut::kExtendedDiamond.size()) return false;
  return scale == Scale::OTONAL || scale == Scale::UTONAL || isNative(scale, index);
}

const Form * formOf(Kind kind) {
  for (auto & form : forms()) {
    if (form.kind == kind) return &form;
  }
  return nullptr;
}

// The note a chord is named after: the lowest of its form, or for a downward chord the note it hangs from,
// the one that corresponds to the root of its upward form.
size_t rootOf(Kind kind, const vector<size_t> & notes, size_t lowest) {
  auto form = formOf(kind);
  if (!form || form->direction != Direction::DOWNWARD) return lowest;
  auto top = (ratioOf(lowest) * form->top).reduced();
  for (auto note : notes) {
    if (ratioOf(note) == top) return note;
  }
  return lowest;
}

using ChordTable = map<size_t, vector<Entry>>;

// The kinds of chord, in the order the lists offer them (seventh chords, triads,
// then the major sevenths and the 7♯9 chords; the five-note kinds as the enum has them).
vector<Kind> kindOrder(int list) {
  vector<Kind> order;
  if (list >= 5) {
    for (auto & form : forms()) {
      if (static_cast<int>(form.above.size()) == list - 1) order.push_back(form.kind);
    }
  } else {
    order = {Kind::HARMONIC_SEVENTH, Kind::SUBHARMONIC_SEVENTH, Kind::MAJOR, Kind::MINOR, Kind::MAJOR_SEVENTH, Kind::SEVEN_SHARP_NINE, Kind::SEVENTH_SUS2, Kind::SUBHARMONIC_SEVENTH_SUS2, Kind::SUBHARMONIC_SEVEN_SHARP_NINE, Kind::MINOR_SEVENTH};
  }
  return order;
}

// Calls `use` with each chord of every form (by kind, then by ascending lowest
// note) whose notes are all ratios of the gamut: the notes by gamut index, the
// lowest of the form first, and the chord's root.
template <class Use>
void forEachChord(int list, Use use) {
  for (auto kind : kindOrder(list)) {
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

// A scale's chords of up to four notes, of five, or of six: every chord of every form that is named after a degree of the
// scale and whose notes are all available to it, each read upward from each of its notes. Those with no borrowed note come
// first; then by kind, and by ascending lowest note within a kind.
ChordTable buildTable(Scale scale, int list) {
  ChordTable table;
  for (bool borrowed : {false, true}) {
    forEachChord(list, [&](Kind kind, const vector<size_t> & notes, size_t root) {
      if (!isDegree(scale, root)) return;
      if (!all_of(notes.begin(), notes.end(), [&](size_t note) { return isAvailable(scale, note); })) return;
      if (all_of(notes.begin(), notes.end(), [&](size_t note) { return isNative(scale, note); }) == borrowed) return;
      for (auto degree : notes) table[degree].push_back(readFrom(kind, root, notes, degree));
    });
  }
  return table;
}

const ChordTable & tableFor(Scale scale, int size) {
  using Lists = array<ChordTable, 3>;
  auto build = [](Scale which) { return Lists{buildTable(which, 4), buildTable(which, 5), buildTable(which, 6)}; };
  static const Lists otonal = build(Scale::OTONAL);
  static const Lists utonal = build(Scale::UTONAL);
  static const Lists diamond = build(Scale::DIAMOND);
  static const ChordTable none;
  const size_t list = size >= 6 ? 2 : size >= 5 ? 1 : 0;
  switch (scale) {
    case Scale::OTONAL:
      return otonal[list];
    case Scale::UTONAL:
      return utonal[list];
    case Scale::DIAMOND:
      return diamond[list];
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

const vector<Entry> & degreeChords(Scale scale, size_t gamut_index, int size) {
  static const vector<Entry> none;
  auto & table = tableFor(scale, size);
  auto it = table.find(gamut_index);
  return it == table.end() ? none : it->second;
}

Scale scaleOfRoot(Scale scale, size_t gamut_index) {
  if (isDegree(scale, gamut_index) || (scale != Scale::OTONAL && scale != Scale::UTONAL)) return scale;
  const Scale other = scale == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL;
  return isDegree(other, gamut_index) ? other : scale;
}

bool isRoot(Scale scale, size_t gamut_index) { return isDegree(scaleOfRoot(scale, gamut_index), gamut_index); }

vector<AnchoredChord> anchoredChords(Scale song_scale, size_t anchor) {
  vector<AnchoredChord> out;
  const Scale scale = scaleOfRoot(song_scale, anchor);
  if (!isDegree(scale, anchor)) return out;
  const Direction named_for = scale == Scale::UTONAL ? Direction::DOWNWARD : Direction::UPWARD;
  // The notes of the scale's side, then the borrowed ones; the anchor, native to its own scale, counts for neither.
  auto membership = [&](const AnchoredChord & chord) {
    const auto natives = count_if(chord.notes.begin() + 1, chord.notes.end(), [&](size_t note) { return isNative(scale, note); });
    return pair(natives, static_cast<std::ptrdiff_t>(chord.notes.size()) - 1 - natives);
  };
  for (auto direction : {named_for, named_for == Direction::UPWARD ? Direction::DOWNWARD : Direction::UPWARD}) {
    AnchoredChord chord{direction, {anchor}};
    // The fifth, the third and the seventh, each only on top of the one before.
    for (auto interval : {Ratio{3, 2}, Ratio{5, 4}, Ratio{7, 4}}) {
      auto note = gamutIndexOf(direction == Direction::UPWARD ? ratioOf(anchor) * interval : ratioOf(anchor) / interval);
      if (!note || !isAvailable(scale, *note)) break;
      chord.notes.push_back(*note);
    }
    if (chord.notes.size() > 1) out.push_back(std::move(chord));
  }
  // Equal in both counts, the direction the scale is named for stays first.
  stable_sort(out.begin(), out.end(), [&](const AnchoredChord & a, const AnchoredChord & b) {
    const auto [a_native, a_borrowed] = membership(a);
    const auto [b_native, b_borrowed] = membership(b);
    return a_native != b_native ? a_native > b_native : a_borrowed < b_borrowed;
  });
  return out;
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

ScaleChords::ScaleChords(Scale scale, Tuning tuning, int key) : scale_(scale), tuning_(tuning) {
  int edo = edoStepsFor(tuning);
  if (!chords::hasChords(scale) || edo <= 0) return;
  edo_ = edo;
  key_ = ((max(key, 0) % edo) + edo) % edo;
  defaults_.assign(static_cast<size_t>(edo), nullopt);
  const auto just = justScale(scale);
  if (!just) return;
  auto rank = [&](size_t i) { return pair(just->keyPriority(gamut::kExtendedDiamond[i]), fabs(ratioOf(i).correctionCents(edo))); };
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (!isAvailable(scale, i)) continue;
    auto & held = defaults_[static_cast<size_t>(stepOf(i))];
    if (!held || rank(i) < rank(*held)) held = i;
  }
}

bool ScaleChords::contains(size_t gamut_index) const { return edo_ > 0 && isDegree(scale_, gamut_index); }

bool ScaleChords::offers(size_t gamut_index) const { return edo_ > 0 && isAvailable(scale_, gamut_index); }

bool ScaleChords::isBorrowed(size_t gamut_index) const { return offers(gamut_index) && !isNative(scale_, gamut_index); }

optional<size_t> ScaleChords::degreeOf(int note_value) const {
  const auto note = noteAt(note_value);
  return note && contains(*note) ? note : nullopt;
}

optional<size_t> ScaleChords::noteAt(int note_value, optional<double> correction_cents) const {
  if (edo_ <= 0 || note_value < 0) return nullopt;
  if (correction_cents) {
    CorrectedNote means(*correction_cents);
    optional<size_t> nearest;
    const auto just = justScale(scale_);
    for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!just || !offers(i) || !matches(note_value, i)) continue;
      if (means.offer(ratioOf(i).correctionCents(edo_), just->keyPriority(gamut::kExtendedDiamond[i]))) nearest = i;
    }
    if (nearest) return nearest;
  }
  return defaults_[static_cast<size_t>((((note_value - key_) % edo_) + edo_) % edo_)];
}

bool ScaleChords::matches(int note_value, std::size_t gamut_index) const {
  return edo_ > 0 && note_value >= 0 && gamut_index < gamut::kExtendedDiamond.size() &&
         ((note_value - key_) % edo_ + edo_) % edo_ == stepOf(gamut_index);
}

int ScaleChords::stepOf(size_t gamut_index) const {
  if (edo_ <= 0) return 0;
  return ((ratioOf(gamut_index).steps(edo_) % edo_) + edo_) % edo_;
}

vector<const Entry *> ScaleChords::chordsOf(size_t gamut_index, int size) const {
  vector<const Entry *> out;
  if (edo_ <= 0) return out;
  for (auto & entry : degreeChords(scale_, gamut_index, size)) {
    // A coarse tuning may have two of a chord's notes on one key.
    set<int> steps;
    for (auto note : entry.notes) steps.insert(stepOf(note));
    if (steps.size() == entry.notes.size()) out.push_back(&entry);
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

namespace {

// An anchored chord as notes from a key's note: rising above it, or falling below it, as many as `count`; with room for
// one more than a seventh chord has, the key's note again an octave on. Empty where it reaches below the lowest note.
Completion anchoredCompletion(const ScaleChords & scale, const AnchoredChord & anchored, int value, size_t count) {
  static constexpr array kNames = {"fifth", "triad", "seventh"};
  const bool up = anchored.direction == Direction::UPWARD;
  const size_t anchor = anchored.notes[0];
  Completion chord;
  vector<pair<int, size_t>> above; // steps away from the anchor
  for (size_t i = 0; i < anchored.notes.size() && i < count; i++) {
    const int steps = up ? scale.stepOf(anchored.notes[i]) - scale.stepOf(anchor) : scale.stepOf(anchor) - scale.stepOf(anchored.notes[i]);
    above.emplace_back(((steps % scale.edo()) + scale.edo()) % scale.edo(), anchored.notes[i]);
  }
  const size_t members = above.size();
  if (members < 2) return {};
  sort(above.begin(), above.end());
  if (members == 4 && count > members) above.emplace_back(scale.edo(), anchor);
  for (auto & [steps, note] : above) {
    chord.notes.push_back(up ? value + steps : value - steps);
    chord.ratios.push_back(note);
  }
  if (chord.notes.back() < 0) return {};
  chord.name = scale.noteName(anchor) + (up ? " harmonic " : " subharmonic ") + kNames[members - 2];
  chord.root = anchor;
  chord.downward = !up;
  chord.kind = members == 4 ? (up ? Kind::HARMONIC_SEVENTH : Kind::SUBHARMONIC_SEVENTH) : (up ? Kind::MAJOR : Kind::MINOR);
  chord.whole = anchored.notes;
  chord.anchored = true;
  return chord;
}

// Says in the name what is not of the song's scale and its harmonic side: members borrowed by one of its chords, or the whole chord of a root of the
// other scale.
void markBorrowed(const ScaleChords & scale, Completion & chord) {
  chord.borrowed = any_of(chord.ratios.begin(), chord.ratios.end(), [&](size_t note) { return scale.isBorrowed(note); });
  if (!scale.contains(chord.root))
    chord.name += " (" + to_string(scaleOfRoot(scale.lists(), chord.root)) + ")";
  else if (chord.borrowed)
    chord.name += " (borrowed)";
}

} // namespace

Result complete(const ScaleChords & scale, vector<int> given, int size, const map<int, size_t> & known) {
  Result result;
  if (!scale.hasChords()) return result;
  sort(given.begin(), given.end());
  given.erase(unique(given.begin(), given.end()), given.end());
  result.status = Status::NOT_A_DEGREE;
  if (given.empty()) return result;
  auto ratio_of = [&](int value) -> optional<size_t> {
    if (auto it = known.find(value); it != known.end()) {
      if (scale.matches(value, it->second) && scale.offers(it->second)) return it->second;
      return nullopt;
    }
    return scale.noteAt(value);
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
    chord.whole = entry->notes;
    chord.kind = entry->kind;
    if (written.size() < entry->notes.size()) {
      optional<string> triad;
      if (written.size() == 3) {
        auto above = aboveRoot(written, lowest);
        triad = triadName(above[0], above[1]);
      }
      if (triad)
        chord.name = scale.noteName(lowest) + " " + *triad;
      else if (owned_sus2 && written.size() == 3)
        chord.name = scale.noteName(entry->root) + (downward ? " subharmonic" : "") + " seventh, no third";
      else
        chord.name += " (" + to_string(chord.notes.size()) + " notes)";
    }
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
  // The chords anchored on the note come first, the preferred one before the other, whatever larger chord the list has.
  // Two notes are a Tenor, three and more an Alto: a chord that ends at the fifth is none.
  if (single) {
    const size_t least = size > kTenorColumns ? static_cast<size_t>(kTriadColumns) : static_cast<size_t>(kTenorColumns);
    const auto anchors = anchoredChords(scale.lists(), *low_degree);
    for (size_t i = 0; i < anchors.size(); i++) {
      if (anchors[i].notes.size() < least) continue;
      auto chord = anchoredCompletion(scale, anchors[i], given.front(), static_cast<size_t>(size));
      if (chord.notes.empty()) continue;
      chord.preferred = i == 0;
      result.chords.push_back(std::move(chord));
    }
  }
  // Ninth chords come first at a width of six or more, then the seventh chords; at five columns
  // the seventh chords are first and the ninth chords follow.
  if (size >= 6) {
    for (auto entry : candidates(5)) add(entry);
    for (auto entry : candidates(4)) add(entry);
    for (auto entry : candidates(6)) add(entry);
  } else {
    for (auto entry : candidates(4)) add(entry);
    if (size >= 5) {
      for (auto entry : candidates(5)) add(entry);
    }
  }
  for (auto & chord : result.chords) markBorrowed(scale, chord);
  if (!result.chords.empty()) result.status = Status::OK;
  return result;
}

void nameOverBass(const ScaleChords & scale, Completion & chord, int bass, const map<int, size_t> & known) {
  optional<size_t> bass_note;
  if (auto it = known.find(bass); it != known.end()) {
    if (scale.matches(bass, it->second)) bass_note = it->second;
  } else bass_note = scale.noteAt(bass);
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

CursorColumns cursorColumns(int width) {
  switch (cursorWidthOrBelow(width)) {
    case 1:
      return {0, 1};
    case kTenorWidth:
      return {kBassColumns, kTenorColumns + kClosingColumns};
    case kTriadWidth:
      return {kAltoFirst, kTriadColumns + kClosingColumns};
    case kAltoWidth:
      return {kAltoFirst, kAltoColumns + kClosingColumns};
    default:
      return {kAltoFirst, kAltoColumns + kSopranoColumns + kClosingColumns};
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
    if (roles[i] == StackRole::ALTO) percent = kAltoPercent, jitter = kAltoJitter;
    out.push_back({at, percent - jitter + std::min(2 * jitter, static_cast<int>(unit(source) * (2 * jitter + 1)))});
  }
  return out;
}

namespace {

int stepsAbove(const ScaleChords & scale, size_t from, size_t to) {
  return ((scale.stepOf(to) - scale.stepOf(from)) % scale.edo() + scale.edo()) % scale.edo();
}

optional<size_t> noteOfValue(const ScaleChords & scale, int value, const map<int, size_t> & known) {
  if (auto it = known.find(value); it != known.end()) {
    // At a non-chord scale, the keyboard may still supply a gamut ratio.
    if (!scale.hasChords() || scale.matches(value, it->second)) return it->second;
    return nullopt;
  }
  return scale.noteAt(value);
}

// The note's preferred anchored chord; nothing for a note that anchors none.
optional<AnchoredChord> preferredChord(const ScaleChords & scale, size_t note) {
  auto chords = anchoredChords(scale.lists(), note);
  if (chords.empty()) return nullopt;
  return chords.front();
}

// The Tenor on a note: the note and the fifth of its preferred anchored chord, above it or below it (written falling),
// else the note alone, which only a root closes. The lowest note starts first.
Tenor tenorOn(const ScaleChords & scale, int anchor, size_t note, bool after_bass) {
  Tenor out;
  out.columns = {Placed{anchor, note}, nullopt};
  const bool root = isRoot(scale.lists(), note);
  if (root) out.closing = Placed{anchor + scale.edo(), note};
  out.name = scale.noteName(note);
  if (auto chord = preferredChord(scale, note)) {
    auto power = anchoredCompletion(scale, *chord, anchor, 2);
    if (!power.notes.empty()) {
      markBorrowed(scale, power);
      out.downward = power.downward;
      out.columns[1] = Placed{power.notes[1], power.ratios[1]};
      out.name = power.name;
    }
  }
  // The notes start in turn, the lowest first and the closing note last: an upward Tenor is anchor, second; a downward one
  // second, anchor. A bass key's Bass is the first of them, on the row.
  vector<StackRole> roles;
  if (after_bass) roles.push_back(StackRole::FIRST);
  roles.push_back(StackRole::LOWER_TENOR);
  if (out.columns[1]) roles.push_back(StackRole::UPPER_TENOR);
  if (root) roles.push_back(StackRole::UPPER_TENOR);
  auto spread = humanize(roles);
  size_t at = 0;
  if (after_bass) out.bass = spread[at++];
  const Spread first = spread[at++];
  if (out.columns[1]) {
    const Spread second = spread[at++];
    out.spread = out.downward ? array<Spread, 3>{second, first, spread[at]} : array<Spread, 3>{first, second, spread[at]};
  } else {
    out.spread = {first, Spread{}, root ? spread[at] : Spread{}};
  }
  return out;
}

} // namespace

Tenor bassTenor(const ScaleChords & scale, int bass, const map<int, size_t> & known) {
  auto note = noteOfValue(scale, bass, known);
  if (!note || scale.edo() <= 0) return {};
  return tenorOn(scale, bass + scale.edo(), *note, true);
}

namespace {

// The rank of a kind among the library's, the order its lists give them in.
size_t kindRank(Kind kind) {
  size_t rank = 0;
  for (auto & form : forms()) {
    if (form.kind == kind) return rank;
    rank++;
  }
  return rank;
}

// The Soprano of an Alto: the library's first five-note chord that has all its notes (by ratio), with the chord's other
// notes each in the octave of the Soprano's anchor, the key's note at K + 1: above it for an upward chord, hanging from
// it for a downward one, the nearest first.
struct Larger {
  Completion chord;
  vector<Column> soprano; // the anchor, the notes added, the closing note (see sopranoOf())
};
} // namespace

vector<Column> sopranoOf(const ScaleChords & scale, const vector<int> & alto_notes, const vector<size_t> & alto_ratios, bool downward, const Completion & chord, int key_note, size_t key_ratio) {
  auto in_alto = [&](size_t note) { return any_of(alto_ratios.begin(), alto_ratios.end(), [&](size_t in) { return in == note; }); };
  bool holds = all_of(alto_ratios.begin(), alto_ratios.end(), [&](size_t note) { return any_of(chord.whole.begin(), chord.whole.end(), [&](size_t in) { return in == note; }); });
  if (!holds || alto_notes.empty()) return {};
  const int anchor = key_note + scale.edo();
  vector<Column> out(static_cast<size_t>(kSopranoColumns + kClosingColumns));
  out[0] = Placed{anchor, key_ratio};
  out.back() = Placed{anchor + scale.edo(), key_ratio};
  // The notes the Alto lacks, in the order they have in the chord (above its root, reduced).
  vector<pair<Ratio, size_t>> extras;
  for (auto note : chord.whole) {
    if (in_alto(note)) continue;
    extras.emplace_back(downward ? (ratioOf(chord.root) / ratioOf(note)).reduced() : (ratioOf(note) / ratioOf(chord.root)).reduced(), note);
  }
  sort(extras.begin(), extras.end());
  int above = *max_element(alto_notes.begin(), alto_notes.end());
  size_t at = 1;
  for (auto & [place, note] : extras) {
    const int steps = downward ? stepsAbove(scale, note, key_ratio) : stepsAbove(scale, key_ratio, note);
    int value = downward ? anchor - steps : key_note + steps;
    if (!downward) {
      while (value <= above) value += scale.edo();
      while (value - scale.edo() > above) value -= scale.edo();
      above = value;
    }
    if (static_cast<int>(at) <= kSopranoAdded) out[at++] = Placed{value, note};
  }
  return out;
}

namespace {

// The Soprano of an Alto: the library's first larger chord that has all its notes (by ratio).
optional<Larger> largerChord(const ScaleChords & scale, const Completion & alto, int key_note, size_t key_ratio, const map<int, size_t> & known) {
  map<int, size_t> all = known;
  for (size_t i = 0; i < alto.notes.size(); i++) all[alto.notes[i]] = alto.ratios[i];
  auto result = complete(scale, alto.notes, 6, all);
  if (result.status != Status::OK) return nullopt;
  vector<Completion> candidates;
  for (auto & chord : result.chords) {
    if (chord.whole.size() != 5 && chord.whole.size() != 6) continue;
    bool holds = all_of(alto.ratios.begin(), alto.ratios.end(), [&](size_t note) { return any_of(chord.whole.begin(), chord.whole.end(), [&](size_t in) { return in == note; }); });
    if (holds) candidates.push_back(chord);
  }
  if (candidates.empty()) return nullopt;
  // The Alto's own ninth first (harmonic for an upward Alto, subharmonic for a downward one), then the other five-note chords in the
  // order of the library, the six-note chords last.
  const Kind ninth = alto.downward ? Kind::SUBHARMONIC_HARMONIC_NINTH : Kind::HARMONIC_NINTH;
  auto rank = [&](const Completion & c) { return pair(c.whole.size() == 6, c.kind == ninth ? size_t(0) : kindRank(c.kind) + 1); };
  stable_sort(candidates.begin(), candidates.end(), [&](const Completion & a, const Completion & b) { return rank(a) < rank(b); });
  Larger out;
  out.chord = candidates[0];
  // The chord is read from the key's note, not from the lowest note it was found from.
  Entry read;
  read.kind = out.chord.kind;
  read.root = out.chord.root;
  read.notes = {key_ratio};
  out.chord.name = scale.chordName(read) + (out.chord.borrowed ? " (borrowed)" : "");
  out.soprano = sopranoOf(scale, alto.notes, alto.ratios, alto.downward, out.chord, key_note, key_ratio);
  return out;
}

} // namespace

bool onlyClosesTenor(optional<int> tenor_anchor, const vector<optional<int>> & alto, int edo) {
  if (!tenor_anchor || alto.empty() || alto.front() != *tenor_anchor + edo) return false;
  return none_of(alto.begin() + 1, alto.end(), [](const optional<int> & value) { return value.has_value(); });
}

bool closesAlto(optional<int> note, const vector<optional<int>> & alto, int edo) {
  return note && any_of(alto.begin(), alto.end(), [&](const optional<int> & value) { return value && *value + edo == *note; });
}

// The spread of an Alto's columns, the lowest note first; an empty column's is of no use.
static vector<Spread> altoSpread(const vector<Column> & columns) {
  vector<size_t> order;
  for (size_t i = 0; i < columns.size(); i++) {
    if (columns[i]) order.push_back(i);
  }
  stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return columns[a]->value < columns[b]->value; });
  vector<StackRole> roles(order.size(), StackRole::ALTO);
  if (!roles.empty()) roles.front() = StackRole::FIRST;
  const auto drawn = humanize(roles);
  vector<Spread> out(columns.size());
  for (size_t i = 0; i < order.size(); i++) out[order[i]] = drawn[i];
  return out;
}

Levels chordLevels(const ScaleChords & scale, optional<int> bass, int key_note, int width, const map<int, size_t> & known, bool shifted) {
  Levels out;
  width = cursorWidthOrBelow(width);
  const auto columns = cursorColumns(width);
  out.first = columns.lower;
  out.upper.assign(static_cast<size_t>(columns.upper), nullopt);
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
  if (width <= 1 || !scale.hasChords()) {
    out.status = Status::NO_SCALE;
    key_alone();
    return out;
  }
  // Shift adds a register the cursor may not reach.
  if (shifted && width < kSopranoWidth) out.message = width == kTenorWidth ? "The cursor does not reach the Alto" : "The cursor does not reach the Soprano";
  auto bass_note = bass ? noteOfValue(scale, *bass, known) : nullopt;
  // The name ends "/ bass" for a bass that is not the chord's own root, whichever way the chord goes.
  auto nameUnder = [&](Completion & chord) {
    if (bass && chord.root != bass_note) nameOverBass(scale, chord, *bass, known);
  };
  if (width == kTenorWidth) {
    // The bass key writes one note and decides nothing: the chord key's Tenor is of its own kind.
    if (!key_ratio || tenor_anchor < 0) {
      out.status = Status::NOT_A_DEGREE;
      return out;
    }
    auto tenor = tenorOn(scale, tenor_anchor, *key_ratio, false);
    out.upper = tenor.columns;
    out.upper.push_back(tenor.closing);
    out.closing = kTenorColumns;
    out.closing_from = kAltoFirst;
    out.closing_to = kSopranoFirst;
    if (!out.closes()) out.to = kTenorColumns; // the closing note's column is the Alto's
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
  if (!key_ratio) {
    out.status = Status::NOT_A_DEGREE;
    return out;
  }
  // The Alto is the preferred chord of the key's note, whatever the bass; a chord that ends at the Tenor has none.
  const size_t notes = static_cast<size_t>(width == kTriadWidth ? kTriadColumns : kAltoColumns);
  auto offered = complete(scale, {key_note}, static_cast<int>(notes), {{key_note, *key_ratio}});
  if (offered.chords.empty() || !offered.chords.front().preferred) {
    out.status = Status::NO_CHORD;
    out.message = scale.noteName(*key_ratio) + (isRoot(scale.lists(), *key_ratio) ? " has no Alto: its chord ends at the Tenor" : " is no root: it plays alone");
    key_alone();
    out.spread = altoSpread(out.upper);
    return out;
  }
  Completion chord = std::move(offered.chords.front());
  nameUnder(chord);
  out.status = Status::OK;
  for (size_t i = 0; i < chord.notes.size(); i++) out.upper[i] = Placed{chord.notes[i], chord.ratios[i]};
  out.chord = chord;
  if (width == kTriadWidth) {
    // The triad's closing note is the one the Alto's would be: the key's note an octave above the keyboard's.
    out.upper[kTriadColumns] = Placed{key_note + scale.edo(), *key_ratio};
    out.spread = altoSpread(out.upper);
    return out;
  }
  // The Alto's closing note: the Soprano's anchor, in the first Soprano column where the Soprano is not used.
  out.closing = kAltoColumns;
  out.closing_from = kSopranoFirst;
  out.closing_to = kSopranoFirst + 1;
  out.upper[kAltoColumns] = Placed{key_note + scale.edo(), *key_ratio};
  out.spread = altoSpread(out.upper);
  if (width == kAltoWidth) {
    out.to = out.upper.size();
    return out;
  }
  out.to = kAltoColumns + kClosingColumns; // the Alto and its closing note: the Soprano's anchor
  if (!shifted) return out;
  // Shift: the Alto and the Soprano, the anchor kept, the notes the larger chord adds, and the Soprano's closing note.
  auto larger = largerChord(scale, chord, key_note, *key_ratio, known);
  if (!larger) {
    out.message = "No larger chord";
    return out;
  }
  out.closing = -1;
  for (size_t i = 0; i < larger->soprano.size(); i++) out.upper[kAltoColumns + i] = larger->soprano[i];
  out.to = out.upper.size();
  out.spread = altoSpread(out.upper);
  out.chord = larger->chord;
  nameUnder(out.chord);
  out.chord.downward = chord.downward;
  return out;
}

Hammered hammeredBass(const ScaleChords & scale, int bass, bool shifted, int width, const std::map<int, std::size_t> & known, size_t count) {
  Hammered out;
  out.columns.resize(count);
  if (shifted && width >= kTenorWidth) {
    auto levels = shiftedBassLevels(scale, bass, width, known);
    if (levels.status == Status::OK) {
      out.ok = true;
      out.name = levels.chord.name;
      // Shift writes the Tenor and its closing note, not the Bass: the first column is left empty.
      for (size_t i = 1; i < count && i < levels.upper.size(); i++) out.columns[i] = levels.upper[i];
      return out;
    }
  }
  // The Bass alone: the note's own name.
  auto at = known.find(bass);
  auto ratio = at != known.end() ? std::optional<std::size_t>(at->second) : scale.noteAt(bass);
  if (!ratio || count == 0) return out;
  out.ok = true;
  out.name = scale.noteName(*ratio);
  out.columns[0] = Placed{bass, *ratio};
  return out;
}

Hammered hammeredChord(const ScaleChords & scale, std::optional<int> bass, int key_note, bool shifted, int width, const std::map<int, std::size_t> & known, size_t count) {
  Hammered out;
  out.columns.resize(count);
  auto levels = chordLevels(scale, bass, key_note, width, known, shifted);
  if (levels.status == Status::NO_CHORD) {
    // The key's note alone.
    out.ok = true;
    if (count > 0) out.columns[0] = levels.upper[0];
    if (const auto & alone = levels.upper[0]) out.name = scale.noteName(alone->ratio);
    return out;
  }
  if (levels.status != Status::OK) return out;
  out.ok = true;
  out.name = levels.message.empty() ? levels.chord.name : levels.chord.name + " (" + levels.message + ")";
  for (size_t i = 0; i < count; i++) {
    const size_t at = levels.from + i;
    if (at < levels.to && at < levels.upper.size()) out.columns[i] = levels.upper[at];
  }
  return out;
}

Levels shiftedBassLevels(const ScaleChords & scale, int bass, int width, const map<int, size_t> & known) {
  Levels out;
  width = cursorWidthOrBelow(width);
  auto note = noteOfValue(scale, bass, known);
  if (width <= 1 || !note || !scale.hasChords()) return out;
  auto tenor = bassTenor(scale, bass, known);
  if (tenor.columns.empty()) return out;
  out.status = Status::OK;
  out.upper.push_back(Placed{bass, *note});
  for (auto & column : tenor.columns) out.upper.push_back(column);
  out.upper.push_back(tenor.closing);
  out.closing = static_cast<int>(out.upper.size()) - 1;
  out.closing_from = kAltoFirst;
  out.closing_to = kSopranoFirst;
  out.chord.name = tenor.name;
  out.chord.root = *note;
  out.chord.downward = tenor.downward;
  out.spread = {tenor.bass, tenor.spread[0], tenor.spread[1], tenor.spread[2]};
  out.to = out.upper.size();
  return out;
}

} // namespace chords
