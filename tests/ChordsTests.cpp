#include "TestFramework.h"

#include "../src/model/Chords.h"
#include "../src/model/Note.h"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace chords;

namespace {

const int kC = 5 * 53; // C-4 in 53-EDO

// Steps of 53-EDO above C.
enum Step {
  C = 0,
  Dbv = 5,
  Ebb = 10,
  Ds = 12,
  Eb = 14,
  E = 17,
  F = 22,
  Fsu = 26,
  Gbv = 27,
  G = 31,
  Ab = 36,
  A = 39,
  Bbb = 41,
  Asu = 43,
  B = 48,
};

std::vector<int> notes(const std::vector<int> & steps) {
  std::vector<int> out;
  for (auto step : steps) out.push_back(kC + step);
  return out;
}

// A downward chord of one played note hangs from it: each step is an octave below where a chord hung from the octave above had it.
std::vector<int> lowered(std::vector<int> steps) {
  for (auto & step : steps) step -= 53;
  return steps;
}

Result completeIn(Scale scale, std::initializer_list<int> given, int size, Tuning tuning = Tuning::EDO53, int key = 0) {
  return complete(ScaleChords(scale, tuning, key), notes(std::vector<int>(given)), size);
}

std::size_t gamutNote(Scale scale, const char * spelling) {
  auto side = scale == Scale::OTONAL ? GamutSide::OTONAL : GamutSide::UTONAL;
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    auto & note = gamut::kExtendedDiamond[i];
    if (note.spelling == spelling && (note.side == GamutSide::BOTH || note.side == side)) return i;
  }
  CHECK(false);
  return 0;
}

bool offers(const Result & result, const std::string & name, const std::vector<int> & steps) {
  return std::any_of(result.chords.begin(), result.chords.end(), [&](const Completion & c) { return c.name == name && c.notes == notes(steps); });
}

std::vector<std::string> namesOf(Scale scale, const char * degree, int size = 4) {
  ScaleChords chords(scale, Tuning::EDO53, 0);
  std::vector<std::string> out;
  for (auto entry : chords.chordsOf(gamutNote(scale, degree), size)) out.push_back(chords.chordName(*entry));
  return out;
}

std::vector<int> relative(const Completion & chord) {
  std::vector<int> out;
  for (auto note : chord.notes) out.push_back(note - kC);
  return out;
}

Ratio ratioOf(std::size_t index) { return gamut::kExtendedDiamond[index].ratio; }

} // namespace

// Every chord of the library is named after a note of its scale, has the note it is listed for as its first and no note twice,
// and in otonal and utonal any other note may be borrowed.
TEST(chords_the_library_is_rooted_in_the_scale) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      for (int size : {4, 5, 6}) {
        for (auto & entry : degreeChords(scale, i, size)) {
          CHECK(entry.notes[0] == i);
          CHECK(chords.contains(entry.root));
          for (auto note : entry.notes) CHECK(chords.offers(note));
          CHECK(std::set<std::size_t>(entry.notes.begin(), entry.notes.end()).size() == entry.notes.size());
          CHECK(size == 4 ? entry.notes.size() == 3 || entry.notes.size() == 4 : entry.notes.size() == static_cast<std::size_t>(size));
        }
      }
      // A chord is in the list of each of its notes.
      for (auto & entry : degreeChords(scale, i)) {
        const std::set<std::size_t> notes(entry.notes.begin(), entry.notes.end());
        for (auto note : notes) {
          auto & list = degreeChords(scale, note);
          CHECK(std::any_of(list.begin(), list.end(), [&](const Entry & e) { return e.kind == entry.kind && e.root == entry.root && std::set<std::size_t>(e.notes.begin(), e.notes.end()) == notes; }));
        }
      }
    }
  }
  CHECK(degreeChords(Scale::MAJOR, 0).empty());
  CHECK(degreeChords(Scale::MAJOR, 0, 5).empty());
}

// The utonal library is the otonal one mirrored: as many chords, on the mirrored notes.
TEST(chords_the_utonal_library_mirrors_the_otonal_one) {
  using Set = std::set<std::set<std::size_t>>;
  auto sets = [](Scale scale, int size, bool mirror) {
    Set out;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      for (auto & entry : degreeChords(scale, i, size)) {
        // (A minor triad is listed as an upward chord, so it is in both forms' place.)
        std::set<std::size_t> notes;
        for (auto note : entry.notes) notes.insert(mirror ? gamut::kExtendedDiamond[note].mirror : note);
        out.insert(notes);
      }
    }
    return out;
  };
  for (int size : {5, 6}) CHECK(sets(Scale::OTONAL, size, true) == sets(Scale::UTONAL, size, false));
}

TEST(chords_with_no_borrowed_note_come_first_in_a_notes_list) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    for (auto i : scaleGamutIndices(scale)) {
      auto & list = degreeChords(scale, i);
      CHECK(!list.empty());
      CHECK(std::is_partitioned(list.begin(), list.end(), [&](const Entry & entry) { return std::none_of(entry.notes.begin(), entry.notes.end(), [&](std::size_t n) { return chords.isBorrowed(n); }); }));
    }
  }
}

TEST(chords_are_named_after_their_root) {
  // A harmonic seventh by its lowest note, a subharmonic seventh by its top note.
  auto has = [](Scale scale, const char * degree, const char * name) {
    auto names = namesOf(scale, degree);
    return std::find(names.begin(), names.end(), name) != names.end();
  };
  CHECK(has(Scale::OTONAL, "C", "C harmonic seventh"));
  CHECK(has(Scale::OTONAL, "C", "F harmonic seventh from C"));
  CHECK(has(Scale::OTONAL, "C", "A♯↑ subharmonic seventh from C"));
  CHECK(has(Scale::OTONAL, "C", "C 7♯9"));
  CHECK(has(Scale::OTONAL, "A", "A minor"));
  CHECK(has(Scale::OTONAL, "B", "B subharmonic seventh"));
  CHECK(has(Scale::UTONAL, "C", "C subharmonic seventh"));
  CHECK(has(Scale::UTONAL, "A♭", "D♭↓ harmonic seventh from A♭"));
  CHECK(has(Scale::UTONAL, "F", "F minor"));
}

TEST(chords_one_note_is_completed_to_the_chord_it_anchors) {
  auto four = completeIn(Scale::OTONAL, {C}, 4);
  CHECK(four.status == Status::OK);
  CHECK(four.chords[0].notes == notes({C, E, G, Asu}));
  CHECK(four.chords[0].name == "C harmonic seventh");
  // The other direction, which is borrowed, then the library.
  CHECK(four.chords[1].notes == notes(lowered({53 + C, Ab, F, Ebb})));
  CHECK(four.chords[1].name == "C subharmonic seventh (borrowed)");
  CHECK(four.chords[2].name == "F harmonic seventh from C");
  CHECK(offers(four, "C 7♯9", {C, Ds, E, Asu}));

  // Fewer notes: the seventh goes first, then the third, so two notes are the Tenor's.
  auto three = completeIn(Scale::OTONAL, {C}, 3);
  CHECK(three.chords[0].notes == notes({C, E, G}));
  CHECK(three.chords[0].name == "C harmonic triad");
  auto two = completeIn(Scale::OTONAL, {C}, 2);
  CHECK(two.chords[0].notes == notes({C, G}));
  CHECK(two.chords[0].name == "C harmonic fifth");
  CHECK(two.chords[1].notes == notes({C, F - 53}));
  CHECK(two.chords[1].name == "C subharmonic fifth");

  // A note whose chord ends at the fifth has that as its Tenor, and no more than what the library offers of three notes and over.
  auto tenor = completeIn(Scale::OTONAL, {16}, 2);
  CHECK(tenor.chords[0].notes == notes({16, 38 - 53}));
  CHECK(tenor.chords[0].name == "D𝄪 subharmonic fifth" && tenor.chords[0].preferred);
  for (auto & chord : completeIn(Scale::OTONAL, {16}, 4).chords) CHECK(chord.notes.size() >= 3 && !chord.preferred);
  // A supporting note has no chord of its own, and is found in those of the roots.
  for (auto & chord : completeIn(Scale::OTONAL, {4}, 2).chords) CHECK(!chord.anchored && !chord.preferred);
  auto csharp = completeIn(Scale::OTONAL, {4}, 4);
  for (auto & chord : csharp.chords) CHECK(chord.notes.size() >= 3 && !chord.preferred);
  CHECK(offers(csharp, "F♯↑ major from C♯↑", {4, Fsu, Asu}));

  auto utonal = completeIn(Scale::UTONAL, {C}, 4);
  CHECK(utonal.chords[0].notes == notes(lowered({53 + C, Ab, F, Ebb})));
  CHECK(utonal.chords[0].name == "C subharmonic seventh");
  CHECK(completeIn(Scale::UTONAL, {C}, 3).chords[0].name == "C subharmonic triad");
}

TEST(chords_several_given_notes_pick_the_chords_that_contain_them) {
  auto c_ds = completeIn(Scale::OTONAL, {C, Ds}, 4);
  CHECK(offers(c_ds, "F harmonic seventh from C", {C, Ds, F, A}));
  CHECK(offers(c_ds, "C 7♯9", {C, Ds, E, Asu}));
  // The subharmonic seventh is found from the highest given note, D♯, and hangs from it: the played
  // notes keep their octaves and nothing is added above D♯.
  CHECK(offers(c_ds, "A♯↑ subharmonic seventh from D♯", {Ds, C, Asu - 53, Fsu - 53}));
  for (auto & chord : c_ds.chords) {
    CHECK(!chord.anchored);
    for (auto played : {kC + C, kC + Ds}) CHECK(std::find(chord.notes.begin(), chord.notes.end(), played) != chord.notes.end());
  }

  // A given note is never left out; the rest fill from the chord's lowest.
  auto c_as = completeIn(Scale::OTONAL, {C, Asu}, 3);
  CHECK(c_as.chords[0].notes == notes({C, E, Asu}));

  // Upward from the lowest given note, whatever the chord's usual lowest is.
  auto e_as = completeIn(Scale::OTONAL, {E, Asu}, 4);
  CHECK(offers(e_as, "C harmonic seventh from E", {E, G, Asu, 53 + C}));

  // Given notes keep their octaves; added ones lie within an octave above the lowest.
  auto wide = complete(ScaleChords(Scale::OTONAL, Tuning::EDO53, 0), {kC + E, kC + 2 * 53 + C}, 4);
  CHECK(std::any_of(wide.chords.begin(), wide.chords.end(), [](const Completion & c) { return c.notes == (std::vector<int>{kC + E, kC + G, kC + Asu, kC + 2 * 53 + C}); }));

  // A short chord is not padded.
  CHECK(offers(completeIn(Scale::OTONAL, {A, 53 + E}, 4), "A minor", {A, 53 + C, 53 + E}));
}

TEST(chords_nothing_is_added_without_a_chord) {
  CHECK(completeIn(Scale::OTONAL, {C, F, B}, 4).status == Status::NO_CHORD);
  CHECK(completeIn(Scale::OTONAL, {C, E, G}, 3).status == Status::NOTHING_TO_ADD);
  CHECK(completeIn(Scale::OTONAL, {C, E, G}, 2).status == Status::NOTHING_TO_ADD);
  CHECK(completeIn(Scale::OTONAL, {C}, 1).status == Status::NOTHING_TO_ADD);
  CHECK(completeIn(Scale::OTONAL, {1}, 4).status == Status::NOT_A_DEGREE); // C↑ is no note of the scale
  CHECK(completeIn(Scale::OTONAL, {C, 1}, 4).status == Status::NO_CHORD);
  CHECK(completeIn(Scale::MAJOR, {C}, 4).status == Status::NO_SCALE);
  CHECK(completeIn(Scale::NONE, {C}, 4).status == Status::NO_SCALE);
  CHECK(completeIn(Scale::OTONAL, {C}, 4, Tuning::PERCUSSION).status == Status::NO_SCALE);
}

// A note the scale lacks has the library chords that borrow it, whichever side they are of.
TEST(chords_a_note_the_scale_lacks_has_the_chords_that_borrow_it) {
  ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 0);
  auto ab = completeIn(Scale::OTONAL, {Ab}, 4);
  CHECK(ab.status == Status::OK);
  CHECK(offers(ab, "C subharmonic seventh from A♭ (borrowed)", {Ab, F, Ebb, C}));
  // A pad gives its gamut note: the scale's own, else the borrowed one.
  auto pad = scale.noteAt(kC + Ab);
  CHECK(pad && ratioOf(*pad) == Ratio(8, 5));
  CHECK(scale.noteAt(kC + E) == scale.degreeOf(kC + E));
  CHECK(!scale.degreeOf(kC + Ab));
  CHECK(!scale.noteAt(kC + 1));
  // A note of neither has none.
  CHECK(completeIn(Scale::OTONAL, {1}, 4).status == Status::NOT_A_DEGREE);
}

TEST(chords_follow_the_tonic_and_the_tuning) {
  // On D (step 9 of 53-EDO) the tonic's key completes to the same shape, named by the tuning's keys.
  auto on_d = completeIn(Scale::OTONAL, {9}, 4, Tuning::EDO53, 9);
  CHECK(on_d.chords[0].notes == notes({9, 9 + E, 9 + G, 9 + Asu}));
  CHECK(on_d.chords[0].name == "D harmonic seventh");
  CHECK(completeIn(Scale::OTONAL, {C}, 4, Tuning::EDO53, 9).status == Status::OK); // C is 16/9 above D, which otonal borrows

  // 31-EDO holds the whole scale: C E G A♯↑ are steps 0, 10, 18, 25.
  ScaleChords edo31(Scale::OTONAL, Tuning::EDO31, 0);
  auto in31 = complete(edo31, {5 * 31}, 4);
  CHECK(in31.status == Status::OK);
  CHECK(in31.chords[0].notes == (std::vector<int>{155, 165, 173, 180}));

  // 12-EDO cannot hold every note; a chord is offered only with each of its notes on a key of its own.
  ScaleChords edo12(Scale::OTONAL, Tuning::EDO12, 0);
  std::size_t offered = 0;
  for (auto index : scaleGamutIndices(Scale::OTONAL)) {
    for (auto entry : edo12.chordsOf(index)) {
      std::set<int> steps;
      for (auto note : entry->notes) {
        steps.insert(edo12.stepOf(note));
      }
      CHECK(steps.size() == entry->notes.size());
      offered++;
    }
  }
  CHECK(offered > 0);
}

TEST(chords_triads_are_named_by_their_ratios) {
  CHECK(triadName(Ratio{5, 4}, Ratio{3, 2}) == "major");
  CHECK(triadName(Ratio{6, 5}, Ratio{3, 2}) == "minor");
  CHECK(triadName(Ratio{7, 6}, Ratio{4, 3}) == "narrow major");
  CHECK(triadName(Ratio{8, 7}, Ratio{4, 3}) == "narrow minor");
  CHECK(triadName(Ratio{6, 5}, Ratio{7, 5}) == "septimal diminished");
  CHECK(triadName(Ratio{7, 6}, Ratio{7, 5}) == "subharmonic diminished");
  CHECK(!triadName(Ratio{5, 4}, Ratio{4, 3}));
}

// At five notes a seventh chord has its first note again an octave on, and the ninth chords of the library follow.
TEST(chords_five_columns_hold_a_seventh_chord_and_the_ninths_follow) {
  auto f = completeIn(Scale::OTONAL, {F}, 5);
  CHECK(f.chords[0].notes == notes({F, A, 53 + C, 53 + Ds, 53 + F}));
  CHECK(f.chords[0].name == "F harmonic seventh"); // a name does not depend on the voicing
  CHECK(offers(f, "F harmonic ninth", {F, G, A, 53 + C, 53 + Ds}));
  CHECK(offers(f, "F major ninth", {F, G, A, 53 + C, 53 + E}));
  auto c = completeIn(Scale::UTONAL, {C}, 5);
  CHECK(c.chords[0].notes == notes(lowered({53 + C, Ab, F, Ebb, C})));
  CHECK(c.chords[0].name == "C subharmonic seventh");
  CHECK(offers(c, "C subharmonic 7♯9 with fifth", lowered({53 + C, Bbb, Ab, F, Ebb})));
}

TEST(chords_five_note_chords_are_not_offered_at_narrower_widths) {
  for (int size : {2, 3, 4}) {
    for (auto & chord : completeIn(Scale::OTONAL, {C}, size).chords) CHECK(static_cast<int>(chord.notes.size()) <= size);
    for (auto & chord : completeIn(Scale::OTONAL, {F}, size).chords) CHECK(chord.name.find("ninth") == std::string::npos);
  }
  // As many given notes as the width: nothing to add.
  CHECK(completeIn(Scale::OTONAL, {C, Ds, F, G, A}, 5).status == Status::NOTHING_TO_ADD);
  // Four given notes of a five-note chord are completed by it.
  auto four = completeIn(Scale::OTONAL, {C, Ds, F, G}, 5);
  CHECK(four.status == Status::OK);
  CHECK(std::any_of(four.chords.begin(), four.chords.end(), [](const Completion & c) { return c.notes == notes({C, Ds, F, G, A}); }));
}

// A given note whose ratio the caller knows is that ratio, whatever its key holds; the
// completion says each note's ratio.
TEST(complete_takes_the_ratio_of_a_given_note_when_it_is_known) {
  ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 39); // A otonal
  auto tonic = gamutNote(Scale::OTONAL, "C");
  // The note value of A is the tonic whatever its name; no ratio needs working out from it.
  auto result = complete(scale, {kC + 39}, 4, {{kC + 39, tonic}});
  CHECK(result.status == Status::OK);
  CHECK(result.chords[0].notes == (std::vector<int>{kC + 39, kC + 39 + E, kC + 39 + G, kC + 39 + Asu}));
  CHECK(result.chords[0].ratios.size() == 4);
  CHECK(result.chords[0].ratios[0] == tonic);
  CHECK(result.chords[0].ratios[1] == gamutNote(Scale::OTONAL, "E"));
  // Without it, the key's own note is used: the same chord.
  CHECK(complete(scale, {kC + 39}, 4).chords[0].notes == result.chords[0].notes);
}

TEST(every_kind_of_chord_has_a_direction_and_the_subharmonic_form_of_an_upward_kind_is_downward) {
  const std::vector<std::pair<Kind, Direction>> kinds = {
      {Kind::HARMONIC_SEVENTH, Direction::UPWARD},
      {Kind::SUBHARMONIC_SEVENTH, Direction::DOWNWARD},
      {Kind::MAJOR_SEVENTH, Direction::UPWARD},
      {Kind::SEVEN_SHARP_NINE, Direction::UPWARD},
      {Kind::MAJOR, Direction::UPWARD},
      {Kind::MINOR, Direction::UPWARD},
      {Kind::HARMONIC_NINTH, Direction::UPWARD},
      {Kind::SUBHARMONIC_HARMONIC_NINTH, Direction::DOWNWARD},
      {Kind::MAJOR_NINTH, Direction::UPWARD},
      {Kind::SUBHARMONIC_MAJOR_NINTH, Direction::DOWNWARD},
      {Kind::SEVEN_SHARP_NINE_FIFTH, Direction::UPWARD},
      {Kind::SUBHARMONIC_SEVEN_SHARP_NINE_FIFTH, Direction::DOWNWARD},
  };
  for (auto & [kind, direction] : kinds) CHECK(directionOf(kind) == direction);
}

// A subharmonic chord is written with its top note an octave above the played note, and nothing above that.
TEST(a_subharmonic_chord_is_written_downward_from_the_played_note) {
  // utonal C: E𝄫4 F4 A♭4 C5
  auto c = completeIn(Scale::UTONAL, {C}, 4);
  CHECK(relative(c.chords[0]) == lowered({53 + C, Ab, F, Ebb}));
  // utonal G: B𝄫4 C5 E♭5 G5
  auto g = completeIn(Scale::UTONAL, {G}, 4);
  CHECK(relative(g.chords[0]) == lowered({53 + G, 53 + Eb, 53 + C, Bbb}));
  CHECK(c.chords[0].notes.front() == kC + C); // nothing above the top note, which is in the first column
  // otonal C: unchanged, C4 E4 G4 A♯↑4.
  CHECK(relative(completeIn(Scale::OTONAL, {C}, 4).chords[0]) == (std::vector<int>{C, E, G, Asu}));
  // An upward chord of utonal is as before: E𝄫4 G♭↓4 B𝄫4 C5 is one of E𝄫's candidates.
  auto ebb = completeIn(Scale::UTONAL, {Ebb}, 4);
  CHECK(std::any_of(ebb.chords.begin(), ebb.chords.end(), [](const Completion & chord) {
    return relative(chord) == (std::vector<int>{Ebb, Gbv, Bbb, 53 + C}) && chord.name == "E𝄫 harmonic seventh";
  }));
}

// A chord with more notes than the cursor is wide loses its seventh, then its third, whichever way it is built.
TEST(a_subharmonic_chord_is_cut_to_the_fifth_and_the_third) {
  CHECK(relative(completeIn(Scale::UTONAL, {C}, 3).chords[0]) == lowered({53 + C, Ab, F}));
  CHECK(relative(completeIn(Scale::UTONAL, {C}, 2).chords[0]) == lowered({53 + C, F}));
  CHECK(relative(completeIn(Scale::OTONAL, {C}, 3).chords[0]) == (std::vector<int>{C, E, G}));
}

// Several played notes: the upward chord is found from the lowest, the downward chord from the highest, and each
// contains every played note.
TEST(several_played_notes_find_upward_chords_from_the_lowest_and_downward_chords_from_the_highest) {
  // utonal: F and the C above it write E𝄫 F A♭ C with that C on top; F and C keep their octaves.
  auto f_c = completeIn(Scale::UTONAL, {F, 53 + C}, 4);
  CHECK(f_c.status == Status::OK);
  CHECK(relative(f_c.chords[0]) == (std::vector<int>{53 + C, Ab, F, Ebb}));
  CHECK(f_c.chords[0].name == "C subharmonic seventh");
  // Nothing is added above the highest played note.
  for (auto & chord : f_c.chords) {
    for (auto note : chord.notes) CHECK(note <= kC + 53 + C || chord.notes.front() != kC + 53 + C);
  }
  // otonal: C and D♯ give upward chords from C, then the subharmonic seventh from D♯, in which every note but
  // the played ones is below D♯.
  auto c_ds = completeIn(Scale::OTONAL, {C, Ds}, 4);
  for (auto & chord : c_ds.chords) {
    for (auto played : {kC + C, kC + Ds}) CHECK(std::find(chord.notes.begin(), chord.notes.end(), played) != chord.notes.end());
  }
  bool hangs = false;
  for (auto & chord : c_ds.chords) {
    if (chord.name == "A♯↑ subharmonic seventh from D♯") {
      hangs = true;
      CHECK(relative(chord) == (std::vector<int>{Ds, C, Asu - 53, Fsu - 53})); // D♯ is the top, in the first column
    }
  }
  CHECK(hangs);
  // The chord must contain every played note: the notes C, F and B are in no chord together.
  CHECK(completeIn(Scale::OTONAL, {C, F, B}, 4).status == Status::NO_CHORD);
}

// A downward chord that would need a note below the lowest the track can hold is not offered.
TEST(a_downward_chord_that_needs_a_note_below_the_lowest_is_not_offered) {
  // utonal: C at the bottom and G: the subharmonic seventh B𝄫 C E♭ G hangs from G and needs B𝄫 below C.
  ScaleChords scale(Scale::UTONAL, Tuning::EDO53, 0);
  auto low = complete(scale, {0, G}, 4);
  for (auto & chord : low.chords) {
    for (auto note : chord.notes) CHECK(note >= 0);
    CHECK(chord.name.find("G subharmonic seventh") == std::string::npos);
  }
  // An octave up the same chord is offered, with every note one octave higher.
  auto high = complete(scale, {53, 53 + G}, 4);
  CHECK(std::any_of(high.chords.begin(), high.chords.end(), [](const Completion & chord) { return chord.name == "G subharmonic seventh"; }));
  // One played note hangs from an octave above it, so it is never short of room.
  CHECK(!complete(scale, {0}, 4).chords.empty());
}

TEST(no_chord_name_has_a_slash_without_a_bass) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    ScaleChords chords(scale, Tuning::EDO53, 0);
    for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      for (int size : {4, 5, 6}) {
        for (auto & entry : chords.chordsOf(i, size)) CHECK(chords.chordName(*entry).find('/') == std::string::npos);
      }
    }
  }
}

// A known ratio identifies a pitch class, not a way to arbitrarily name any
// note value. The reciprocal-side comma variants at one key remain legal.
TEST(chords_known_ratio_must_match_the_note_value) {
  const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 9);
  const auto tonic = gamutNote(Scale::OTONAL, "C");
  const auto b = gamutNote(Scale::OTONAL, "B");
  CHECK(complete(scale, {kC + 9}, 4, {{kC + 9, tonic}}).status == Status::OK);
  CHECK(complete(scale, {kC + 9}, 4, {{kC + 9, b}}).status != Status::OK);
  CHECK(complete(scale, {kC + 9}, 4, {{kC + 9, 99999}}).status != Status::OK);
}

TEST(rational_scale_validation_distinguishes_membership_from_key_collisions) {
  const auto otonal = justScale(Scale::OTONAL), utonal = justScale(Scale::UTONAL);
  CHECK(otonal && utonal);
  if (!otonal || !utonal) return;
  const auto & o = *otonal;
  const auto & u = *utonal;
  CHECK((o.contains(Ratio{15, 8}) && !o.contains(Ratio{28, 15})));
  CHECK((u.contains(Ratio{28, 15}) && !u.contains(Ratio{15, 8})));
  CHECK((o.contains(Ratio{21, 16}) && !u.contains(Ratio{21, 16})));
  CHECK((!o.contains(Ratio{21, 20}) && !o.contains(Ratio{27, 16}) && !o.contains(Ratio{27, 14})));
  CHECK((Ratio{15, 8} / Ratio{28, 15} == Ratio{225, 224}));
  CHECK((Ratio{15, 8}.steps(53) == Ratio{28, 15}.steps(53)));
  CHECK((Ratio{15, 14} / Ratio{16, 15} == Ratio{225, 224}));
  CHECK((Ratio{15, 14}.steps(53) == Ratio{16, 15}.steps(53)));
  CHECK(hasDistinctScaleSteps(o, 53) && hasDistinctScaleSteps(u, 53));
  CHECK(!hasDistinctScaleSteps(o, 31) && !hasDistinctScaleSteps(u, 31));
  CHECK(!hasDistinctScaleSteps(o, 12) && !hasDistinctScaleSteps(u, 12));
  CHECK(scaleSupportsTuning(Scale::OTONAL, Tuning::EDO31)); // its degrees there have corrections each
  CHECK(scaleSupportsTuning(Scale::OTONAL, Tuning::EDO19));
  CHECK(!scaleSupportsTuning(Scale::DIAMOND, Tuning::EDO24));
  CHECK(scaleSupportsTuning(Scale::DIAMOND, Tuning::EDO31));
}
