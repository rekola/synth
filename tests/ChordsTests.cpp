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
  Dbb = 2,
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

std::vector<std::string> namesOf(Scale scale, const char * degree, int size = 4) {
  ScaleChords chords(scale, Tuning::EDO53, 0);
  std::vector<std::string> out;
  for (auto entry : chords.chordsOf(gamutNote(scale, degree), size)) out.push_back(chords.chordName(*entry));
  return out;
}

using NinthNames = std::vector<std::pair<const char *, std::vector<std::string>>>;
const NinthNames kOtonalNinthNames = {
    {"C", {"F harmonic ninth from C", "F major ninth from C", "C 7♯9 with fifth", "C harmonic ninth", "D subharmonic ninth from C", "C major ninth", "B subharmonic major ninth from C", "A♯↑ subharmonic 7♯9 with fifth from C", "A minor ninth from C", "D subharmonic minor ninth from C", "G subharmonic minor ninth from C", "A septimal minor ninth from C", "D subharmonic septimal minor ninth from C"}},
    {"D♭↓", {"B subharmonic ninth from D♭↓"}},
    {"D", {"C harmonic ninth from D", "D subharmonic ninth", "C major ninth from D", "D subharmonic minor ninth", "D subharmonic septimal minor ninth"}},
    {"D♯", {"F harmonic ninth from D♯", "C 7♯9 with fifth from D♯", "A♯↑ subharmonic 7♯9 with fifth from D♯"}},
    {"E", {"F major ninth from E", "C 7♯9 with fifth from E", "C harmonic ninth from E", "B subharmonic ninth from E", "C major ninth from E", "B subharmonic major ninth from E", "A minor ninth from E", "D subharmonic minor ninth from E", "G subharmonic minor ninth from E", "A septimal minor ninth from E"}},
    {"F♭", {"D subharmonic ninth from F♭", "D subharmonic septimal minor ninth from F♭"}},
    {"F", {"F harmonic ninth", "F major ninth", "G subharmonic minor ninth from F"}},
    {"F♯↑", {"A♯↑ subharmonic 7♯9 with fifth from F♯↑"}},
    {"G", {"F harmonic ninth from G", "F major ninth from G", "C 7♯9 with fifth from G", "C harmonic ninth from G", "B subharmonic ninth from G", "D subharmonic ninth from G", "C major ninth from G", "B subharmonic major ninth from G", "A♯↑ subharmonic 7♯9 with fifth from G", "A minor ninth from G", "D subharmonic minor ninth from G", "G subharmonic minor ninth", "D subharmonic septimal minor ninth from G"}},
    {"A", {"F harmonic ninth from A", "F major ninth from A", "B subharmonic ninth from A", "B subharmonic major ninth from A", "A minor ninth", "G subharmonic minor ninth from A", "A septimal minor ninth"}},
    {"A♯↑", {"C 7♯9 with fifth from A♯↑", "C harmonic ninth from A♯↑", "A♯↑ subharmonic 7♯9 with fifth"}},
    {"B♭", {"D subharmonic ninth from B♭"}},
    {"B", {"B subharmonic ninth", "C major ninth from B", "B subharmonic major ninth", "A minor ninth from B", "D subharmonic minor ninth from B", "A septimal minor ninth from B", "D subharmonic septimal minor ninth from B"}},
};

const NinthNames kUtonalNinthNames = {
    {"C", {"G subharmonic ninth from C", "G subharmonic major ninth from C", "C subharmonic 7♯9 with fifth", "B♭↓ harmonic ninth from C", "C subharmonic ninth", "D♭↓ major ninth from C", "C subharmonic major ninth", "E𝄫 7♯9 with fifth from C", "F minor ninth from C", "B♭↓ minor ninth from C", "E♭ subharmonic minor ninth from C", "B♭↓ septimal minor ninth from C", "E♭ subharmonic septimal minor ninth from C"}},
    {"D♭↓", {"D♭↓ harmonic ninth", "D♭↓ major ninth", "C subharmonic major ninth from D♭↓", "B♭↓ minor ninth from D♭↓", "E♭ subharmonic minor ninth from D♭↓", "B♭↓ septimal minor ninth from D♭↓", "E♭ subharmonic septimal minor ninth from D♭↓"}},
    {"D↓", {"B♭↓ harmonic ninth from D↓"}},
    {"E𝄫", {"C subharmonic 7♯9 with fifth from E𝄫", "C subharmonic ninth from E𝄫", "E𝄫 7♯9 with fifth"}},
    {"E♭", {"G subharmonic ninth from E♭", "G subharmonic major ninth from E♭", "D♭↓ harmonic ninth from E♭", "D♭↓ major ninth from E♭", "F minor ninth from E♭", "E♭ subharmonic minor ninth", "E♭ subharmonic septimal minor ninth"}},
    {"F", {"G subharmonic ninth from F", "G subharmonic major ninth from F", "C subharmonic 7♯9 with fifth from F", "D♭↓ harmonic ninth from F", "B♭↓ harmonic ninth from F", "C subharmonic ninth from F", "D♭↓ major ninth from F", "C subharmonic major ninth from F", "E𝄫 7♯9 with fifth from F", "F minor ninth", "B♭↓ minor ninth from F", "E♭ subharmonic minor ninth from F", "B♭↓ septimal minor ninth from F"}},
    {"G♭↓", {"E𝄫 7♯9 with fifth from G♭↓"}},
    {"G", {"G subharmonic ninth", "G subharmonic major ninth", "F minor ninth from G"}},
    {"G♯", {"B♭↓ harmonic ninth from G♯", "B♭↓ septimal minor ninth from G♯"}},
    {"A♭", {"G subharmonic major ninth from A♭", "C subharmonic 7♯9 with fifth from A♭", "D♭↓ harmonic ninth from A♭", "C subharmonic ninth from A♭", "D♭↓ major ninth from A♭", "C subharmonic major ninth from A♭", "F minor ninth from A♭", "B♭↓ minor ninth from A♭", "E♭ subharmonic minor ninth from A♭", "E♭ subharmonic septimal minor ninth from A♭"}},
    {"B𝄫", {"G subharmonic ninth from B𝄫", "C subharmonic 7♯9 with fifth from B𝄫", "E𝄫 7♯9 with fifth from B𝄫"}},
    {"B♭↓", {"B♭↓ harmonic ninth", "C subharmonic ninth from B♭↓", "C subharmonic major ninth from B♭↓", "B♭↓ minor ninth", "B♭↓ septimal minor ninth"}},
    {"B", {"D♭↓ harmonic ninth from B"}},
};

} // namespace

TEST(chords_every_degree_of_both_scales_has_its_list) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    std::size_t total = 0;
    for (auto index : scaleGamutIndices(scale)) {
      auto & list = degreeChords(scale, index);
      CHECK(!list.empty());
      for (auto & entry : list) {
        CHECK(entry.notes[0] == index);
        CHECK(entry.notes.size() == 4 || entry.kind == Kind::MAJOR || entry.kind == Kind::MINOR);
        // No note twice.
        CHECK(std::set<std::size_t>(entry.notes.begin(), entry.notes.end()).size() == entry.notes.size());
      }
      total += list.size();
    }
    CHECK(total == 85u); // with the 7sus2, subharmonic 7♯9 and minor seventh chords
  }
  CHECK(degreeChords(Scale::MAJOR, 0).empty());
}

TEST(chords_are_named_after_their_root) {
  // A harmonic seventh by its lowest note, a subharmonic seventh by its top note. A note's list is in
  // the order of its table: its seventh chords, a stand-alone triad, then the major sevenths and 7♯9.
  using V = std::vector<std::string>;
  CHECK(namesOf(Scale::OTONAL, "C") == (V{"C harmonic seventh", "F harmonic seventh from C", "A♯↑ subharmonic seventh from C", "F major seventh from C", "C major seventh", "C 7♯9", "C 7sus2", "F 7sus2 from C", "D subharmonic 7sus2 from C", "A♯↑ subharmonic 7♯9 from C", "A minor seventh from C"}));
  CHECK(namesOf(Scale::OTONAL, "D♯") == (V{"F harmonic seventh from D♯", "A♯↑ subharmonic seventh from D♯", "D♯ harmonic seventh", "C 7♯9 from D♯", "F 7sus2 from D♯", "D𝄫 subharmonic 7♯9 from D♯", "F𝄪 subharmonic 7♯9 from D♯"}));
  CHECK(namesOf(Scale::OTONAL, "A") == (V{"F harmonic seventh from A", "A minor", "F major seventh from A", "A 7sus2", "B subharmonic 7sus2 from A", "F𝄪 subharmonic 7♯9 from A", "A minor seventh"}));
  CHECK(namesOf(Scale::OTONAL, "D𝄪") == (V{"D𝄪 subharmonic seventh", "F♯↑ 7♯9 from D𝄪"}));
  CHECK(namesOf(Scale::OTONAL, "D♭↓") == (V{"B subharmonic seventh from D♭↓", "B subharmonic 7sus2 from D♭↓"}));
  CHECK(namesOf(Scale::OTONAL, "B") == (V{"B subharmonic seventh", "C major seventh from B", "A 7sus2 from B", "B subharmonic 7sus2", "E minor seventh from B"}));
  CHECK(namesOf(Scale::UTONAL, "C") == (V{"C subharmonic seventh", "G subharmonic seventh from C", "E𝄫 harmonic seventh from C", "A♭ major seventh from C", "D♭↓ major seventh from C", "E𝄫 7♯9 from C", "B♭↓ 7sus2 from C", "G subharmonic 7sus2 from C", "C subharmonic 7sus2", "C subharmonic 7♯9", "F minor seventh from C"}));
  CHECK(namesOf(Scale::UTONAL, "A♭") == (V{"C subharmonic seventh from A♭", "D♭↓ harmonic seventh from A♭", "A♭ major", "A♭ major seventh", "D♭↓ major seventh from A♭", "G𝄫 7♯9 from A♭", "D♭↓ 7sus2 from A♭", "E♭ subharmonic 7sus2 from A♭", "C subharmonic 7♯9 from A♭", "F minor seventh from A♭", "B♭↓ minor seventh from A♭"}));
  CHECK(namesOf(Scale::UTONAL, "D♭↓") == (V{"D♭↓ harmonic seventh", "D♭↓ major seventh", "D♭↓ 7sus2", "E♭ subharmonic 7sus2 from D♭↓", "B♭↓ minor seventh from D♭↓"}));
  CHECK(namesOf(Scale::UTONAL, "B♯") == (V{"B𝄫 subharmonic seventh from B♯", "B♯ 7♯9"}));
  CHECK(namesOf(Scale::UTONAL, "B") == (V{"D♭↓ harmonic seventh from B", "D♭↓ 7sus2 from B"}));
  CHECK(namesOf(Scale::UTONAL, "E𝄫") == (V{"C subharmonic seventh from E𝄫", "E𝄫 harmonic seventh", "B𝄫 subharmonic seventh from E𝄫", "E𝄫 7♯9", "B♯ 7♯9 from E𝄫", "C subharmonic 7sus2 from E𝄫", "C subharmonic 7♯9 from E𝄫", "G♭↓ subharmonic 7♯9 from E𝄫"}));
}

TEST(chords_one_note_is_completed_to_the_first_notes_of_its_first_chord) {
  auto four = completeIn(Scale::OTONAL, {C}, 4);
  CHECK(four.status == Status::OK);
  CHECK(four.chords[0].notes == notes({C, E, G, Asu}));
  CHECK(four.chords[0].name == "C harmonic seventh");
  CHECK(four.chords.size() == 11); // the minor seventh (A C E G) is the last
  // Then the list in the order of its table: the other seventh chords C belongs to, the major sevenths, the
  // 7♯9 and the chords of the newer kinds (7sus2, subharmonic 7♯9). A chord C owns is not moved up when C has a run.
  CHECK(four.chords[1].name == "F harmonic seventh from C");
  CHECK(four.chords[2].name == "A♯↑ subharmonic seventh from C");
  CHECK(four.chords[3].name == "F major seventh from C");
  CHECK(four.chords[4].name == "C major seventh");
  CHECK(four.chords[5].name == "C 7♯9");
  CHECK(four.chords[6].name == "C 7sus2");

  auto three = completeIn(Scale::OTONAL, {C}, 3);
  CHECK(three.chords[0].notes == notes({C, E, G}));
  CHECK(three.chords[0].name == "C major");
  // The alternatives in list order; C E G of the major seventh repeats the first and is dropped.
  CHECK(three.chords.size() == 8);
  CHECK(three.chords[1].notes == notes({C, Ds, F}));
  CHECK(three.chords[1].name == "C narrow major");
  // A subharmonic seventh hangs from the played note's octave up, so its three notes at a width of
  // three are the top three: F♯↑ A♯↑ C, ending an octave above the played C.
  // The played note is in the first column and a subharmonic chord falls from it.
  CHECK(three.chords[2].notes == notes(lowered({53 + C, Asu, Fsu})));
  CHECK(three.chords[2].name == "A♯↑ subharmonic seventh from C (3 notes)");
  CHECK(three.chords[3].notes == notes({C, E, F}));
  CHECK(three.chords[3].name == "F major seventh from C (3 notes)");
  CHECK(three.chords[4].notes == notes({C, Ds, E}));
  CHECK(three.chords[4].name == "C 7♯9 (3 notes)");

  auto two = completeIn(Scale::OTONAL, {C}, 2);
  CHECK(two.chords.size() == 5);
  CHECK(two.chords[0].notes == notes({C, E}));
  CHECK(two.chords[0].name == "C harmonic seventh (2 notes)");
  CHECK(two.chords[1].notes == notes({C, Ds}));
  CHECK(two.chords[2].notes == notes(lowered({53 + C, Asu}))); // the subharmonic seventh, from its top note

  auto a = completeIn(Scale::OTONAL, {A}, 3);
  // A has no run: the 7sus2 it owns comes first, cut to three notes (4:6:7), then the list.
  CHECK(a.chords[0].notes == notes({A, 53 + E, 53 + 29}));
  CHECK(a.chords[0].name == "A seventh, no third");
  CHECK(a.chords[1].notes == notes({A, 53 + C, 53 + Ds}));
  CHECK(a.chords[1].name == "A septimal diminished");
  // The minor triad is an upward chord: A C E from A.
  CHECK(a.chords[2].notes == notes({A, 53 + C, 53 + E}));
  CHECK(a.chords[2].name == "A minor");

  auto utonal = completeIn(Scale::UTONAL, {C}, 4);
  CHECK(utonal.chords[0].notes == notes(lowered({53 + C, Ab, F, Ebb})));
  CHECK(utonal.chords[0].name == "C subharmonic seventh");
  auto utonal_three = completeIn(Scale::UTONAL, {C}, 3);
  CHECK(utonal_three.chords[0].name == "F minor"); // F A♭ C, from its top note C
  CHECK(std::any_of(utonal_three.chords.begin(), utonal_three.chords.end(), [](const Completion & c) { return c.name == "C narrow minor"; }));
  CHECK(completeIn(Scale::UTONAL, {Ab}, 3).chords[0].name == "A♭ major"); // the triad A♭ names comes first
}

TEST(chords_several_given_notes_pick_the_chords_that_contain_them) {
  auto c_ds = completeIn(Scale::OTONAL, {C, Ds}, 4);
  CHECK(c_ds.chords.size() == 4);
  CHECK(c_ds.chords[0].notes == notes({C, Ds, F, A}));
  CHECK(c_ds.chords[0].name == "F harmonic seventh from C");
  CHECK(c_ds.chords[1].notes == notes({C, Ds, E, Asu}));
  CHECK(c_ds.chords[1].name == "C 7♯9");
  // The subharmonic seventh is found from the highest given note, D♯, and hangs from it: the played
  // notes keep their octaves and nothing is added above D♯.
  CHECK(c_ds.chords[2].name == "F 7sus2 from C");
  CHECK(c_ds.chords[3].notes == notes({Ds, C, Asu - 53, Fsu - 53}));
  CHECK(c_ds.chords[3].name == "A♯↑ subharmonic seventh from D♯");

  // A given note is never left out; the rest fill from the chord's lowest.
  auto c_as = completeIn(Scale::OTONAL, {C, Asu}, 3);
  CHECK(c_as.chords[0].notes == notes({C, E, Asu}));
  CHECK(c_as.chords[0].name == "C harmonic seventh (3 notes)");

  // Upward from the lowest given note, whatever the chord's usual lowest is.
  auto e_as = completeIn(Scale::OTONAL, {E, Asu}, 4);
  CHECK(e_as.chords.size() == 2);
  CHECK(e_as.chords[0].notes == notes({E, G, Asu, 53 + C}));
  CHECK(e_as.chords[0].name == "C harmonic seventh from E");
  CHECK(e_as.chords[1].notes == notes({E, Asu, 53 + C, 53 + Ds}));
  CHECK(e_as.chords[1].name == "C 7♯9 from E");

  // Given notes keep their octaves; added ones lie within an octave above the lowest.
  auto wide = complete(ScaleChords(Scale::OTONAL, Tuning::EDO53, 0), {kC + E, kC + 2 * 53 + C}, 4);
  CHECK(wide.chords[0].notes == (std::vector<int>{kC + E, kC + G, kC + Asu, kC + 2 * 53 + C}));

  // A short chord is not padded.
  auto minor = completeIn(Scale::OTONAL, {A, 53 + E}, 4);
  // (The minor triad hangs from the highest played note, E, and follows the upward chord.)
  CHECK(minor.chords[0].notes == notes({A, 53 + C, 53 + E}));
  CHECK(minor.chords[0].name == "A minor");
  CHECK(minor.chords[1].notes == notes({A, 53 + C, 53 + E, 53 + F}));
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

TEST(chords_a_note_the_scale_lacks_has_the_chords_of_the_other_side) {
  // A♭ (8/5) is a note of the utonal scale only.
  auto utonal = completeIn(Scale::UTONAL, {Ab}, 4);
  CHECK(utonal.status == Status::OK);
  auto otonal = completeIn(Scale::OTONAL, {Ab}, 4);
  CHECK(otonal.status == Status::OK);
  CHECK(otonal.chords[0].notes == utonal.chords[0].notes);
  CHECK(otonal.chords[0].name == utonal.chords[0].name);
  // A pad gives its gamut note: the scale's own, else the other side's.
  ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 0);
  CHECK(scale.noteAt(kC + Ab) == ScaleChords(Scale::UTONAL, Tuning::EDO53, 0).degreeOf(kC + Ab));
  CHECK(scale.noteAt(kC + E) == scale.degreeOf(kC + E));
  CHECK(!scale.noteAt(kC + 1));
  // The ratio a pad names completes the same as the note alone.
  auto pad = scale.noteAt(kC + Ab);
  CHECK(pad.has_value());
  if (pad) {
    auto named = complete(scale, notes({Ab}), 4, {{kC + Ab, *pad}});
    CHECK(named.status == Status::OK);
    CHECK(named.chords[0].notes == utonal.chords[0].notes);
  }
  // A note of neither still has none.
  CHECK(completeIn(Scale::OTONAL, {1}, 4).status == Status::NOT_A_DEGREE);
}

TEST(chords_follow_the_tonic_and_the_tuning) {
  // On D (step 9 of 53-EDO) the tonic's key completes to the same shape, named by the tuning's keys.
  auto on_d = completeIn(Scale::OTONAL, {9}, 4, Tuning::EDO53, 9);
  CHECK(on_d.chords[0].notes == notes({9, 9 + E, 9 + G, 9 + Asu}));
  CHECK(on_d.chords[0].name == "D harmonic seventh");
  CHECK(completeIn(Scale::OTONAL, {C}, 4, Tuning::EDO53, 9).status == Status::OK); // C is 16/9 above D: a note of the utonal side

  // 31-EDO holds the whole scale: C E G A♯ are steps 0, 10, 18, 25.
  ScaleChords edo31(Scale::OTONAL, Tuning::EDO31, 0);
  auto in31 = complete(edo31, {5 * 31}, 4);
  CHECK(in31.status == Status::OK);
  CHECK(in31.chords[0].notes == (std::vector<int>{155, 165, 173, 180}));

  // 12-EDO cannot hold every note; a chord is offered only with notes it holds, each on a key of its own.
  ScaleChords edo12(Scale::OTONAL, Tuning::EDO12, 0);
  std::size_t offered = 0;
  for (auto index : scaleGamutIndices(Scale::OTONAL)) {
    for (auto entry : edo12.chordsOf(index)) {
      std::set<int> steps;
      for (auto note : entry->notes) {
        steps.insert(edo12.stepOf(note));
        CHECK(edo12.degreeOf(edo12.stepOf(note)) == note);
      }
      CHECK(steps.size() == entry->notes.size());
      offered++;
    }
  }
  CHECK(offered > 0 && offered < 45);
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

TEST(chords_every_degree_has_its_five_note_chords_in_order) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    std::size_t total = 0;
    for (auto & [degree, expected] : scale == Scale::OTONAL ? kOtonalNinthNames : kUtonalNinthNames) {
      CHECK(namesOf(scale, degree, 5) == expected);
      total += expected.size();
      for (auto & entry : degreeChords(scale, gamutNote(scale, degree), 5)) {
        CHECK(entry.notes.size() == 5);
        CHECK(entry.notes[0] == gamutNote(scale, degree));
      }
    }
    CHECK(total == 69u);
  }
  CHECK(degreeChords(Scale::MAJOR, 0, 5).empty());
}

TEST(chords_five_columns_hold_a_seventh_chord_and_the_ninths_follow) {
  auto f = completeIn(Scale::OTONAL, {F}, 5);
  // The run from F comes first: F A C D♯ F, the harmonic seventh with its octave (a name does not
  // depend on the voicing).
  CHECK(f.chords[0].notes == notes({F, A, 53 + C, 53 + Ds, 53 + F}));
  CHECK(f.chords[0].name == "F harmonic seventh");
  auto has = [&](const Result & r, const char * name, const std::vector<int> & want) {
    return std::any_of(r.chords.begin(), r.chords.end(), [&](const Completion & c) { return c.name == name && c.notes == notes(want); });
  };
  // The ninth chords stay in the list, after the seventh chords.
  CHECK(has(f, "F harmonic ninth", {F, G, A, 53 + C, 53 + Ds}));
  CHECK(has(f, "F major ninth", {F, G, A, 53 + C, 53 + E}));
  CHECK(f.chords[1].name == "F major seventh");

  auto c = completeIn(Scale::OTONAL, {C}, 5);
  CHECK(c.chords[0].notes == notes({C, E, G, Asu, 53 + C}));
  CHECK(c.chords[0].name == "C harmonic seventh");
  CHECK(has(c, "C 7♯9 with fifth", {C, Ds, E, G, Asu}));

  // F♯↑ has no run: a seventh chord that contains it, read from it, with its first note repeated an octave on.
  auto fsu = completeIn(Scale::OTONAL, {Fsu}, 5);
  CHECK(fsu.chords[0].notes.size() == 5);
  // The subharmonic seventh falls from F♯↑'s octave above, with that note an octave lower at the end.
  // F♯↑ owns a 7♯9 (12:14:15:21), which comes first, with its first note an octave on.
  CHECK(fsu.chords[0].notes == notes({26, 38, 43, 69, 79}));
  CHECK(fsu.chords[0].name == "F♯↑ 7♯9");
  CHECK(has(fsu, "A♯↑ subharmonic seventh from F♯↑", lowered({79, 65, 53, 43, 26})));
  CHECK(has(fsu, "A♯↑ subharmonic 7♯9 with fifth from F♯↑", lowered({53 + Fsu, 53 + Ds, 53 + C, Asu, G})));

  auto cb = completeIn(Scale::OTONAL, {C, B}, 5);
  CHECK(cb.chords[0].name == "C major seventh");
  CHECK(has(cb, "C major ninth", {C, 9, E, G, B}));
}

TEST(chords_a_degree_without_five_note_chords_falls_back_to_four) {
  // D𝄫 (step 2 in 53-EDO) has none.
  auto dbb = completeIn(Scale::OTONAL, {Dbb}, 5);
  CHECK(dbb.status == Status::OK);
  auto four = completeIn(Scale::OTONAL, {Dbb}, 4);
  CHECK(dbb.chords.size() == four.chords.size());
  // The seventh chord with its first note an octave on.
  auto first = four.chords[0].notes;
  first.push_back(first[0] + (first[1] > first[0] ? 53 : -53)); // a subharmonic chord falls
  CHECK(dbb.chords[0].notes == first);
}

TEST(chords_five_note_chords_are_not_offered_at_narrower_widths) {
  for (int size : {2, 3, 4}) {
    for (auto & chord : completeIn(Scale::OTONAL, {C}, size).chords) CHECK(static_cast<int>(chord.notes.size()) <= size);
    for (auto & chord : completeIn(Scale::OTONAL, {F}, size).chords) CHECK(chord.name.find("ninth") == std::string::npos);
  }
  // A width beyond the largest chord is the largest.
  CHECK(completeIn(Scale::OTONAL, {F}, 7).chords[0].name == "F harmonic ninth"); // the run to 9
  // As many given notes as the width: nothing to add.
  CHECK(completeIn(Scale::OTONAL, {C, Ds, F, G, A}, 5).status == Status::NOTHING_TO_ADD);
  // Four given notes of a five-note chord are completed by it.
  auto four = completeIn(Scale::OTONAL, {C, Ds, F, G}, 5);
  CHECK(four.status == Status::OK);
  CHECK(std::any_of(four.chords.begin(), four.chords.end(), [](const Completion & c) { return c.notes == notes({C, Ds, F, G, A}); }));
}

TEST(chords_utonal_five_note_chords_complete_from_a_degree) {
  auto c = completeIn(Scale::UTONAL, {C}, 5);
  // The chords C names (as their top note) come first: a subharmonic chord hung from an octave above the played C.
  CHECK(c.chords[0].notes == notes(lowered({53 + C, Ab, F, Ebb, C})));
  CHECK(c.chords[0].name == "C subharmonic seventh");
  CHECK(std::any_of(c.chords.begin(), c.chords.end(), [](const Completion & chord) { return chord.name == "C subharmonic 7♯9 with fifth" && chord.notes == notes(lowered({53 + C, Bbb, Ab, F, Ebb})); }));
  CHECK(std::any_of(c.chords.begin(), c.chords.end(), [](const Completion & chord) { return chord.name == "G subharmonic ninth from C" && chord.notes == notes(lowered({53 + C, Bbb, G, F, Eb})); }));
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

// ---- Subharmonic chords are built downward from the played note ----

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

namespace {
std::vector<int> relative(const Completion & chord) {
  std::vector<int> out;
  for (auto note : chord.notes) out.push_back(note - kC);
  return out;
}
} // namespace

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

// A chord with more notes than the cursor is wide is cut from its far end: a subharmonic chord keeps the played
// note and the notes just below it.
TEST(a_subharmonic_chord_is_cut_to_the_width_from_the_bottom) {
  auto three = completeIn(Scale::UTONAL, {C}, 3);
  CHECK(relative(three.chords[0]) == lowered({53 + C, Ab, F}));
  auto two = completeIn(Scale::UTONAL, {C}, 2);
  CHECK(relative(two.chords[0]) == lowered({53 + C, Ab}));
  // An upward chord keeps the played note and the notes just above it, as before.
  CHECK(relative(completeIn(Scale::OTONAL, {C}, 3).chords[0]) == (std::vector<int>{C, E, G}));
}

// A downward chord in a note's list is read downward from the note, even where the note is not its top
// note, and the played note is in the first column.
TEST(a_downward_chord_in_the_list_is_read_downward_from_the_note) {
  auto c = completeIn(Scale::OTONAL, {C}, 3);
  CHECK(std::any_of(c.chords.begin(), c.chords.end(), [](const Completion & chord) {
    return relative(chord) == lowered({53 + C, Asu, Fsu}) && chord.name == "A♯↑ subharmonic seventh from C (3 notes)";
  }));
  // The minor triad is upward: A C E from A, and from E it is the run at a width of three.
  auto a = completeIn(Scale::OTONAL, {A}, 3);
  CHECK(std::any_of(a.chords.begin(), a.chords.end(), [](const Completion & chord) { return relative(chord) == (std::vector<int>{A, 53 + C, 53 + E}) && chord.name == "A minor"; }));
  CHECK(relative(completeIn(Scale::OTONAL, {E}, 3).chords[0]) == lowered({53 + E, 53 + C, A}));
}

// ---- Phase 2: several played notes, the order of the lists, the range limit ----

// With one played note, the chords the note names come first, in its scale: a subharmonic chord hangs from an
// octave above the played note.
TEST(a_note_gives_the_chord_it_is_heard_as) {
  // otonal A♯↑ names the subharmonic seventh C D♯ F♯↑ A♯↑, the first column holding the top note: A♯↑5 F♯↑5 D♯5 C5
  CHECK(relative(completeIn(Scale::OTONAL, {Asu}, 4).chords[0]) == lowered({53 + Asu, 53 + Fsu, 53 + Ds, 53 + C}));
  // otonal B names D♭↓ E G B: B5 G5 E5 D♭↓5
  CHECK(relative(completeIn(Scale::OTONAL, {B}, 4).chords[0]) == lowered({53 + B, 53 + G, 53 + E, 53 + Dbv}));
  // otonal D names F♭ G B♭ D: D5 B♭4 G4 F♭4
  CHECK(relative(completeIn(Scale::OTONAL, {9}, 4).chords[0]) == lowered({53 + 9, 45, G, 19}));
  // otonal E: its run falls E5 C5 A4 and stops, since G♭↓ is no note of otonal
  auto e = completeIn(Scale::OTONAL, {E}, 4);
  // The width chooses the class: a seventh chord that contains E, read from E, at four columns.
  CHECK(e.chords[0].name == "F major seventh from E"); // no borrowed chords: F major seventh is the chord no key gives first
  auto e3 = completeIn(Scale::OTONAL, {E}, 3);
  CHECK(relative(e3.chords[0]) == lowered({53 + E, 53 + C, A}));
  CHECK(e3.chords[0].name == "A minor");
  // diamond E: G♭↓ A C E from the top, E5 C5 A4 G♭↓4, and cut to three notes E5 C5 A4
  CHECK(relative(completeIn(Scale::DIAMOND, {E}, 4).chords[0]) == lowered({53 + E, 53 + C, A, Gbv}));
  CHECK(relative(completeIn(Scale::DIAMOND, {E}, 3).chords[0]) == lowered({53 + E, 53 + C, A}));
}

// A note's list is its table: in the diamond the otonal chords come first, in utonal the utonal ones.
TEST(a_notes_list_starts_with_its_scales_own_chords) {
  auto first_two = [](Scale scale) {
    ScaleChords chords(scale, Tuning::EDO53, 0);
    std::vector<std::string> out;
    auto list = chords.chordsOf(0);
    for (std::size_t i = 0; i < 2 && i < list.size(); i++) out.push_back(chords.chordName(*list[i]));
    return out;
  };
  using V = std::vector<std::string>;
  CHECK(first_two(Scale::DIAMOND) == (V{"C harmonic seventh", "F harmonic seventh from C"}));
  CHECK(first_two(Scale::UTONAL)[0] == "C subharmonic seventh");
  CHECK(first_two(Scale::OTONAL)[0] == "C harmonic seventh");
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

// The width chooses the class of chord for every note: three columns a triad, four and five a
// seventh chord, six a ninth chord where the note has one and a seventh chord else.
TEST(chords_the_width_chooses_the_class_of_chord) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    ScaleChords chords(scale, Tuning::EDO53, 0);
    for (int step = 0; step < 53; step++) {
      if (!chords.degreeOf(step)) continue;
      auto at = [&](int width) { return complete(chords, notes({step}), width); };
      auto three = at(3), four = at(4), five = at(5), six = at(6);
      CHECK(!three.chords.empty());
      CHECK(three.chords[0].notes.size() <= 3u);
      CHECK(four.chords[0].notes.size() == 4u);
      // A seventh chord at five columns has its first note an octave on.
      CHECK(five.chords[0].notes.size() == 5u);
      // (a 7sus2 has it between the 7 and the 9: by pitch, so the fifth column is not always the octave)
      const int first_note = five.chords[0].notes[0];
      const int octave = first_note + (five.chords[0].notes[1] > first_note ? 53 : -53);
      CHECK(std::count(five.chords[0].notes.begin(), five.chords[0].notes.end(), octave) == 1);
      CHECK(six.chords[0].notes.size() >= 5u);
      for (auto * r : {&four, &five, &six}) {
        for (auto & chord : r->chords) CHECK(chord.name.find("with octave") == std::string::npos);
      }
      // The fourth column is a seventh chord's, whatever the note.
      auto & name = five.chords[0].name;
      CHECK(name.find("ninth") == std::string::npos);
      CHECK(name.find("seventh") != std::string::npos || name.find("7♯9") != std::string::npos || name.find("7sus2") != std::string::npos);
    }
  }
}

TEST(chords_names_do_not_depend_on_the_voicing) {
  // 4:5:6:7 from C is a seventh at four and five columns, a ninth only with the run to 9.
  CHECK(completeIn(Scale::OTONAL, {C}, 4).chords[0].name == "C harmonic seventh");
  CHECK(completeIn(Scale::OTONAL, {C}, 5).chords[0].name == "C harmonic seventh");
  CHECK(completeIn(Scale::UTONAL, {C}, 5).chords[0].name == "C subharmonic seventh");
  CHECK(completeIn(Scale::UTONAL, {C}, 6).chords[0].name == "C subharmonic ninth");
  CHECK(completeIn(Scale::UTONAL, {C}, 6).chords[0].notes == notes(lowered({53 + C, 36, 22, 10, C, -9})));
  CHECK(completeIn(Scale::UTONAL, {C}, 3).chords[0].name == "F minor");
}

// A seventh chord read from another of its notes repeats the played note an octave on: higher in an
// upward chord, lower in a downward one.
TEST(chords_a_seventh_chord_at_five_columns_repeats_the_first_note) {
  auto d = completeIn(Scale::UTONAL, {8}, 5); // D↓
  CHECK(d.chords[0].name == "B♭↓ harmonic seventh from D↓");
  CHECK(d.chords[0].notes == notes({8, 22, 34, 44, 8 + 53}));
  auto f = completeIn(Scale::UTONAL, {F}, 5);
  CHECK(f.chords[0].notes.size() == 5u);
  CHECK(f.chords[0].notes[4] == f.chords[0].notes[0] + (f.chords[0].downward ? -53 : 53));
  CHECK(f.chords[0].name.find("seventh") != std::string::npos);
}

// ---- Runs: the chord of consecutive ratios from the played note ----

namespace {

struct Run {
  std::vector<int> values;
  std::vector<std::size_t> notes;
};

// The run found from the definition: upward the note times 5/4, 6/4, ... 9/4, downward the note an octave up
// times 4/5, 4/6, ... 4/9, stopping at the first ratio the scale does not hold.
Run oracleRun(const ScaleChords & scale, std::size_t low, bool up) {
  auto ratio_of = [](std::size_t i) { return gamut::kExtendedDiamond[i].ratio; };
  const int edo = scale.edo();
  const int base = 5 * edo + scale.stepOf(low);
  Run run;
  run.values.push_back(base);
  run.notes.push_back(low);
  for (int k = 5; k <= 9; k++) {
    auto ratio = (up ? ratio_of(low) * Ratio{k, 4} : ratio_of(low) * Ratio{4, k}).reduced();
    std::optional<std::size_t> found;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (ratio_of(i) == ratio) found = i;
    }
    if (!found || !scale.holds(*found)) break;
    int offset = up ? scale.stepOf(*found) - scale.stepOf(low) : scale.stepOf(low) - scale.stepOf(*found);
    offset = ((offset % edo) + edo) % edo + (k >= 8 ? edo : 0);
    run.values.push_back(up ? base + offset : base - offset);
    run.notes.push_back(*found);
  }
  return run;
}

bool offers(const Result & result, const Run & run, std::size_t count) {
  std::vector<int> values(run.values.begin(), run.values.begin() + static_cast<std::ptrdiff_t>(std::min(count, run.values.size())));
  return std::any_of(result.chords.begin(), result.chords.end(), [&](const Completion & c) { return c.notes == values; });
}

} // namespace

TEST(runs_every_note_of_the_three_scales_offers_its_runs) {
  int checked = 0;
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      ScaleChords chords(scale, Tuning::EDO53, 0, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!chords.holds(i)) continue;
        auto result = complete(chords, {kC + chords.stepOf(i)}, 6);
        for (bool up : {true, false}) {
          auto run = oracleRun(chords, i, up);
          if (run.values.size() < 3) continue;
          CHECK(offers(result, run, 6));
          checked++;
        }
      }
    }
  }
  CHECK(checked > 40);
}

// A run stops at the first ratio the scale lacks: the remaining columns are left empty.
TEST(runs_stop_where_the_scale_runs_out) {
  // Otonal E: E5 C5 A4, and G♭↓ (1/7 of the way) is no note of otonal.
  auto e = completeIn(Scale::OTONAL, {17}, 6);
  CHECK(std::any_of(e.chords.begin(), e.chords.end(), [](const Completion & c) { return c.notes == notes(lowered({53 + 17, 53 + 0, 39})); }));
  for (auto & c : e.chords) {
    // (E C A G, a minor seventh read downward, is a chord of the scale and is offered.)
    if (c.notes.size() > 3 && c.notes[0] == kC + 17 && c.notes[1] == kC && c.notes[2] == kC + 39 - 53 && c.notes[3] == kC + 27 - 53) CHECK(false);
  }
  // Otonal D♯: D♯ F𝄪 A♯↑ D𝄫 D♯, and 9/4 of D♯ is no note of otonal.
  auto ds = completeIn(Scale::OTONAL, {12}, 6);
  CHECK(std::any_of(ds.chords.begin(), ds.chords.end(), [](const Completion & c) { return c.notes.size() == 5 && c.notes[0] == kC + 12 && c.notes[4] == kC + 12 + 53 && c.notes[1] == kC + 29; }));
  // And with the scale's own G♭↓ taken away nothing changes: a run never takes a note the scale lacks.
  CHECK(completeIn(Scale::OTONAL, {17}, 4, Tuning::EDO53).chords[0].notes.size() == 4); // a seventh chord of the list instead
}

// A note that names both runs gives the longer first, and the kind the scale is named for when they are
// equally long.
TEST(runs_the_longer_of_two_comes_first_and_equals_go_by_the_scale) {
  int longer = 0, equal = 0; // longer: none exists in these scales
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto tuning : {Tuning::EDO53, Tuning::EDO31, Tuning::EDO19}) {
      ScaleChords chords(scale, tuning, 0, tuning == Tuning::EDO53);
      const bool preferred_up = scale != Scale::UTONAL;
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!chords.holds(i)) continue;
        auto up = oracleRun(chords, i, true), down = oracleRun(chords, i, false);
        if (std::max(up.values.size(), down.values.size()) < 3) continue;
        bool first_up = up.values.size() == down.values.size() ? preferred_up : up.values.size() > down.values.size();
        auto & want = first_up ? up : down;
        auto result = complete(chords, {5 * chords.edo() + chords.stepOf(i)}, 3);
        CHECK(!result.chords.empty());
        CHECK(result.chords[0].notes == std::vector<int>(want.values.begin(), want.values.begin() + 3));
        if (up.values.size() >= 3 && down.values.size() >= 3) (up.values.size() == down.values.size() ? equal : longer)++;
      }
    }
  }
  // The only notes with two runs are equal ones, in the diamond; no note of these scales has runs of
  // different lengths, so the longer-first rule is only checked where it cannot yet differ.
  CHECK(equal > 0);
}

// The minor triad is upward from its lowest note and the downward run from its top note.
TEST(runs_the_minor_triad_from_both_ends) {
  // Otonal: A C E from A, and E C A from E (the run).
  auto from_a = completeIn(Scale::OTONAL, {39}, 3);
  CHECK(std::any_of(from_a.chords.begin(), from_a.chords.end(), [](const Completion & c) { return c.name == "A minor" && c.notes == notes({39, 53, 53 + 17}); }));
  auto from_e = completeIn(Scale::OTONAL, {17}, 3);
  CHECK(from_e.chords[0].name == "A minor");
  CHECK(from_e.chords[0].notes == notes(lowered({53 + 17, 53, 39})));
  // Utonal: F A♭ C from F, and C A♭ F from C.
  auto from_f = completeIn(Scale::UTONAL, {22}, 3);
  CHECK(std::any_of(from_f.chords.begin(), from_f.chords.end(), [](const Completion & c) { return c.name == "F minor" && c.notes == notes({22, 36, 53}); }));
  auto from_c = completeIn(Scale::UTONAL, {0}, 3);
  CHECK(from_c.chords[0].name == "F minor");
  CHECK(from_c.chords[0].notes == notes(lowered({53, 36, 22})));
}

// In otonal C's list the run comes first, then the other seventh chords C belongs to, then C major seventh and C 7♯9.
TEST(runs_only_the_run_is_moved_to_the_front_of_a_list) {
  auto c = completeIn(Scale::OTONAL, {0}, 4);
  CHECK(c.chords[0].name == "C harmonic seventh");
  CHECK(c.chords[1].name == "F harmonic seventh from C");
  auto position = [&](const std::string & name) {
    for (std::size_t i = 0; i < c.chords.size(); i++) {
      if (c.chords[i].name == name) return static_cast<int>(i);
    }
    return -1;
  };
  CHECK(position("F harmonic seventh from C") < position("C major seventh"));
  CHECK(position("F harmonic seventh from C") < position("C 7♯9"));
}

// ---- Every degree gets its own chord where it can ----

namespace {

// The first chord of one note played in octave 4, as steps above C-4, with its name.
struct First {
  std::vector<int> notes;
  std::string name;
};

First firstChord(Scale scale, bool borrowed, const char * degree, int width) {
  ScaleChords chords(scale, Tuning::EDO53, 0, borrowed);
  auto result = complete(chords, {kC + chords.stepOf(gamutNote(scale, degree))}, width);
  First out;
  if (result.chords.empty()) return out;
  for (int value : result.chords[0].notes) out.notes.push_back(value - kC);
  out.name = result.chords[0].name;
  return out;
}

} // namespace

TEST(owned_the_acceptance_rows_of_otonal_with_borrowing) {
  using V = std::vector<int>;
  auto row = [](const char * degree, int width, V notes, std::string name) {
    auto got = firstChord(Scale::OTONAL, true, degree, width);
    CHECK(got.notes == notes);
    CHECK(got.name == name);
  };
  row("F♯↑", 4, {26, 38, 43, 69}, "F♯↑ 7♯9");
  row("F♯↑", 5, {26, 38, 43, 69, 79}, "F♯↑ 7♯9");
  row("D𝄫", 4, lowered({55, 43, 38, 12}), "D𝄫 subharmonic 7♯9");
  row("A", 3, {39, 70, 82}, "A seventh, no third");
  row("A", 4, {39, 70, 82, 101}, "A 7sus2");
  row("A", 5, {39, 70, 82, 92, 101}, "A 7sus2");
  row("A", 6, {39, 70, 82, 92, 101}, "A 7sus2"); // the sixth column is empty
  // G's 7sus2 needs the borrowed B𝄫: G5 C5 B𝄫4 F4, with G4 between at five columns.
  row("G", 4, lowered({84, 53, 41, 22}), "G subharmonic 7sus2 (borrowed)");
  row("G", 5, lowered({84, 53, 41, 31, 22}), "G subharmonic 7sus2 (borrowed)");
  row("E", 4, lowered({70, 53, 39, 27}), "E subharmonic seventh (borrowed)");
  row("C", 4, {0, 17, 31, 43}, "C harmonic seventh");
  // With borrowing off, G has no 7sus2 and writes what it wrote.
  auto off = firstChord(Scale::OTONAL, false, "G", 4);
  CHECK(off.notes == (V{31, 48, 53, 70}));
  CHECK(off.name == "C major seventh from G");
}

// The chords of step 2 come after a run that reaches the class and before the chords a note only belongs to.
TEST(owned_a_run_comes_first_and_the_rest_of_the_list_keeps_its_order) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      ScaleChords chords(scale, Tuning::EDO53, 0, borrowed);
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!chords.holds(i)) continue;
        auto up = oracleRun(chords, i, true), down = oracleRun(chords, i, false);
        if (std::max(up.values.size(), down.values.size()) < 4) continue;
        // A note with a complete run to the 7 has it first, whatever else it owns.
        auto result = complete(chords, {5 * chords.edo() + chords.stepOf(i)}, 4);
        auto prefix = [](const Run & run) { return std::vector<int>(run.values.begin(), run.values.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(4, run.values.size()))); };
        bool first_is_run = result.chords[0].notes == prefix(up) || result.chords[0].notes == prefix(down);
        CHECK(first_is_run);
      }
    }
  }
  // C owns a 7♯9 and a 7sus2 too, but only after its run and the list's other chords, in the list's order.
  auto c = completeIn(Scale::OTONAL, {0}, 4);
  CHECK(c.chords[1].name == "F harmonic seventh from C");
}

// Every note of the three scales: a note owns a 7sus2 if the scale has its 6, 7 and 9 and lacks its 5, and then
// the 7sus2 is its first chord when it has no run.
TEST(owned_7sus2_for_every_note_of_the_three_scales) {
  int owners = 0;
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      ScaleChords chords(scale, Tuning::EDO53, 0, borrowed);
      auto find = [&](Ratio r) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
          if (gamut::kExtendedDiamond[i].ratio == r && chords.holds(i)) return i;
        }
        return std::nullopt;
      };
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        if (!chords.holds(i)) continue;
        auto ratio = gamut::kExtendedDiamond[i].ratio;
        bool has_sus2 = false;
        for (bool up : {true, false}) {
          auto at = [&](int num, int den) { return find((up ? ratio * Ratio{num, den} : ratio * Ratio{den, num}).reduced()); };
          has_sus2 = has_sus2 || (at(6, 4) && at(7, 4) && at(9, 4) && !at(5, 4));
        }
        auto run = oracleRun(chords, i, true);
        auto other = oracleRun(chords, i, false);
        // A note with a run that reaches the class does not have the chord first.
        if (std::max(run.values.size(), other.values.size()) >= 4 || !has_sus2) continue;
        owners++;
        auto got = complete(chords, {5 * chords.edo() + chords.stepOf(i)}, 4);
        CHECK(!got.chords.empty());
        auto & name = got.chords[0].name;
        CHECK(name.find("7sus2") != std::string::npos);
        CHECK(name.find(" from ") == std::string::npos); // owned, not read from another note
      }
    }
  }
  CHECK(owners > 0);
}

// A 7sus2 is 4:6:7:9 upward and 1/4:1/6:1/7:1/9 downward, its width cut and octave as the table says.
TEST(owned_7sus2_widths) {
  using V = std::vector<int>;
  // Utonal F, with borrowing, owns the upward 7sus2 F C′ D♯′ G′ (4:6:7:9).
  auto four = firstChord(Scale::UTONAL, true, "F", 4);
  CHECK(four.name == "F 7sus2 (borrowed)");
  CHECK(four.notes.size() == 4);
  auto five = firstChord(Scale::UTONAL, true, "F", 5);
  CHECK(five.notes.size() == 5);
  // The ninth is a ninth above the root, an octave above the other chords' ninths; the octave sits between.
  CHECK(four.notes[3] - four.notes[0] > 53);
  CHECK(five.notes[3] == five.notes[0] + 53);
  // The same for the subharmonic form, falling.
  auto sub = firstChord(Scale::OTONAL, true, "G", 5);
  CHECK(sub.notes == lowered({84, 53, 41, 31, 22}));
  CHECK(sub.notes[0] - sub.notes[4] > 53);
}

namespace {
// The chord a key gives over a bass (the bass two octaves down, as the root keys sound), or its status.
struct Over {
  Status status;
  std::string name;
  std::string message;
};

Over chordOver(Scale scale, const char * bass, const char * key, int size = 4) {
  ScaleChords chords(scale, Tuning::EDO53, 0, true);
  auto b = gamutNote(scale, bass), k = gamutNote(scale, key);
  const int bass_value = kC + chords.stepOf(b) - 2 * 53, key_value = kC + chords.stepOf(k);
  auto result = completeOver(chords, bass_value, key_value, size, {{bass_value, b}, {key_value, k}});
  return {result.status, result.chords.empty() ? "" : result.chords[0].name, result.message};
}

Over chordOf(Scale scale, const char * key, int size = 4) {
  ScaleChords chords(scale, Tuning::EDO53, 0, true);
  auto k = gamutNote(scale, key);
  const int key_value = kC + chords.stepOf(k);
  auto result = complete(chords, {key_value}, size, {{key_value, k}});
  return {result.status, result.chords.empty() ? "" : result.chords[0].name, result.message};
}
} // namespace

// The bass chooses the chord (C otonal, borrowed chords, a width of four).
TEST(a_bass_chooses_the_chord_of_a_key) {
  const auto o = Scale::OTONAL;
  CHECK(chordOf(o, "F♭").name == "B𝄫 harmonic seventh from F♭ (borrowed)");
  CHECK(chordOver(o, "C", "F♭").name == "D subharmonic 7sus2 from F♭ / C");
  CHECK(chordOver(o, "D♭↓", "F♭").name == "B𝄫 harmonic seventh from F♭ (borrowed) / D♭↓");
  CHECK(chordOver(o, "B♭", "F♭").name == "D subharmonic seventh from F♭ / B♭");
  CHECK(chordOver(o, "A", "F♭").status == Status::NO_CHORD_OVER_BASS);
  CHECK(chordOver(o, "A", "F♭").message.find("A") != std::string::npos);
  CHECK(chordOver(o, "A", "F♭").message.find("F♭") != std::string::npos);
  CHECK(chordOf(o, "B♭").name == "D subharmonic seventh from B♭");
  // A key that owns a chord gives it over any bass.
  CHECK(chordOf(o, "C").name == "C harmonic seventh");
  CHECK(chordOver(o, "C", "C").name == "C harmonic seventh");
  CHECK(chordOver(o, "F", "C").name == "C harmonic seventh / F");
  CHECK(chordOver(o, "E", "C").name == "C harmonic seventh / E");
  CHECK(chordOver(o, "C", "F♯↑").name == "F♯↑ 7♯9 / C");
  // Without the borrowed chords F♭ gives the 7sus2.
  {
    ScaleChords chords(o, Tuning::EDO53, 0, false);
    auto k = gamutNote(o, "F♭");
    const int v = kC + chords.stepOf(k);
    CHECK(complete(chords, {v}, 4, {{v, k}}).chords[0].name == "D subharmonic 7sus2 from F♭");
  }
  // The mirror: utonal, and G♭↓ over a C bass gives its own 7♯9.
  const auto u = Scale::UTONAL;
  CHECK(chordOver(u, "C", "G♭↓").name.find("G♭↓ ") == 0);
  CHECK(chordOver(u, "C", "G♭↓").name.find("7♯9") != std::string::npos);
}

// A key with no chord of its own gives a chord that is no other key's first chord, where the scale has one.
TEST(a_key_gives_a_chord_no_other_key_gives_where_there_is_one) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    ScaleChords chords(scale, Tuning::EDO53, 0, true);
    std::set<std::string> owned; // the first chords of the keys that own one
    for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!chords.holds(i) || chords.isBorrowed(i)) continue;
      const int v = kC + chords.stepOf(i);
      auto r = complete(chords, {v}, 4, {{v, i}});
      if (r.status == Status::OK && r.chords[0].root == i) owned.insert(r.chords[0].name);
    }
    for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!chords.holds(i) || chords.isBorrowed(i)) continue;
      const int v = kC + chords.stepOf(i);
      auto r = complete(chords, {v}, 4, {{v, i}});
      if (r.status != Status::OK || r.chords[0].root == i) continue;
      bool other = false;
      for (auto & c : r.chords) other = other || (c.whole.size() == r.chords[0].whole.size() && !owned.count(c.name));
      if (other) CHECK(!owned.count(r.chords[0].name)); // one that no key leads with comes first
    }
  }
}

namespace {
// The first chord of a key at a width of four, with no bass, by name.
std::string firstOf(Scale scale, bool borrowed, const char * key, Scale spelling) {
  ScaleChords chords(scale, Tuning::EDO53, 0, borrowed);
  auto k = gamutNote(spelling, key);
  const int v = kC + chords.stepOf(k);
  auto r = complete(chords, {v}, 4, {{v, k}});
  return r.chords.empty() ? "" : r.chords[0].name;
}
} // namespace

// The four-note chords of a key are all candidates, even where a triad stands before them in its list.
TEST(a_key_with_no_chord_looks_past_a_triad_for_a_chord_no_key_gives) {
  ScaleChords diamond(Scale::DIAMOND, Tuning::EDO53, 0, true);
  auto a = gamutNote(Scale::OTONAL, "A");
  const int v = kC + diamond.stepOf(a);
  auto r = complete(diamond, {v}, 4, {{v, a}});
  CHECK(r.chords[0].whole.size() == 4);
  CHECK(r.chords[0].name == "F major seventh from A");
  CHECK(firstOf(Scale::DIAMOND, true, "E♭", Scale::UTONAL) == "A♭ major seventh from E♭");
}

// A key that owns a chord gives it with borrowed chords on; with them off the keys own nothing and look for another.
TEST(borrowed_chords_count_as_owned_and_without_them_the_rule_applies) {
  CHECK(firstOf(Scale::OTONAL, true, "E", Scale::OTONAL) == "E subharmonic seventh (borrowed)");
  CHECK(firstOf(Scale::OTONAL, true, "G", Scale::OTONAL) == "G subharmonic 7sus2 (borrowed)");
  CHECK(firstOf(Scale::UTONAL, true, "A♭", Scale::UTONAL) == "A♭ harmonic seventh (borrowed)");
  CHECK(firstOf(Scale::UTONAL, true, "F", Scale::UTONAL) == "F 7sus2 (borrowed)");
  CHECK(firstOf(Scale::OTONAL, false, "E", Scale::OTONAL) == "F major seventh from E");
  CHECK(firstOf(Scale::OTONAL, false, "G", Scale::OTONAL) == "C major seventh from G");
  CHECK(firstOf(Scale::UTONAL, false, "A♭", Scale::UTONAL) == "A♭ major seventh");
  CHECK(firstOf(Scale::UTONAL, false, "F", Scale::UTONAL) == "D♭↓ major seventh from F");
}


TEST(no_chord_name_has_two_slashes_and_a_slash_names_only_the_bass) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    ScaleChords chords(scale, Tuning::EDO53, 0, true);
    for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!chords.holds(i)) continue;
      for (int size : {3, 4, 5, 6}) {
        for (auto & entry : chords.chordsOf(i, size)) {
          CHECK(chords.chordName(*entry).find('/') == std::string::npos);
        }
      }
    }
  }
}

// Whatever the bass, a name has at most one "/", and it names the bass.
TEST(a_bass_adds_only_one_slash_to_a_name) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    ScaleChords chords(scale, Tuning::EDO53, 0, true);
    std::vector<size_t> held;
    for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (chords.holds(i)) held.push_back(i);
    }
    for (auto b : held) {
      for (auto k : held) {
        const int bv = kC + chords.stepOf(b) - 2 * 53, kv = kC + chords.stepOf(k);
        for (int size : {4, 5, 6}) {
          auto r = completeOver(chords, bv, kv, size, {{bv, b}, {kv, k}});
          if (r.status != Status::OK) continue;
          auto & name = r.chords[0].name;
          CHECK(std::count(name.begin(), name.end(), '/') <= 1);
          if (name.find('/') != std::string::npos) CHECK(name.substr(name.find('/') + 2).find(chords.noteName(b)) == 0);
        }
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

TEST(complete_alto_and_tenor_share_a_power_pair_when_available) {
  for (auto which : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto tuning : kPitchedTunings) {
      for (bool borrowed : {false, true}) {
        const ScaleChords scale(which, tuning, 9, borrowed);
        const int base = 5 * scale.edo() + scale.key();
        for (std::size_t d = 0; d < gamut::kExtendedDiamond.size(); ++d) {
          if (!scale.holds(d)) continue;
          bool fifth = false;
          for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); ++i) {
            if (!scale.holds(i)) continue;
            const auto interval = (gamut::kExtendedDiamond[i].ratio / gamut::kExtendedDiamond[d].ratio).reduced();
            fifth |= interval == Ratio{3, 2} || interval == Ratio{4, 3};
          }
          if (!fifth) continue;
          const int value = base + scale.stepOf(d);
          const auto tenor = bassTenor(scale, value, {{value, d}});
          CHECK(tenor.columns.size() == 2 && tenor.columns[1].has_value());
          const auto result = complete(scale, {value}, 4, {{value, d}});
          if (!tenor.columns[1] || result.status != Status::OK) continue;
          const auto partner = tenor.columns[1]->ratio;
          const auto & first = result.chords.front();
          const auto suitable = [&](const Completion & chord) {
            if (chord.ratios.size() != first.ratios.size()) return false;
            for (auto i : chord.ratios) {
              const auto interval = (gamut::kExtendedDiamond[i].ratio / gamut::kExtendedDiamond[d].ratio).reduced();
              if (interval == Ratio{3, 2} || interval == Ratio{4, 3}) return true;
            }
            return false;
          };
          if (std::any_of(result.chords.begin(), result.chords.end(), suitable))
            CHECK(std::find(first.ratios.begin(), first.ratios.end(), partner) != first.ratios.end());
        }
      }
    }
  }
}

TEST(rational_scale_validation_distinguishes_membership_from_key_collisions) {
  const auto o = justScale(Scale::OTONAL).value();
  const auto u = justScale(Scale::UTONAL).value();
  CHECK((o.contains(Ratio{15, 8}) && !o.contains(Ratio{28, 15})));
  CHECK((u.contains(Ratio{28, 15}) && !u.contains(Ratio{15, 8})));
  CHECK((!o.contains(Ratio{21, 16})));
  CHECK((Ratio{15, 8} / Ratio{28, 15} == Ratio{225, 224}));
  CHECK((Ratio{15, 8}.steps(53) == Ratio{28, 15}.steps(53)));
  CHECK((Ratio{15, 14} / Ratio{16, 15} == Ratio{225, 224}));
  CHECK((Ratio{15, 14}.steps(53) == Ratio{16, 15}.steps(53)));
  CHECK(hasDistinctScaleSteps(o, 53) && hasDistinctScaleSteps(u, 53));
  CHECK(!hasDistinctScaleSteps(o, 12) && !hasDistinctScaleSteps(u, 12));
  CHECK(scaleSupportsTuning(Scale::OTONAL, Tuning::EDO31));
  CHECK(!scaleSupportsTuning(Scale::OTONAL, Tuning::EDO19));
  CHECK(!scaleSupportsTuning(Scale::DIAMOND, Tuning::EDO24));
  CHECK(scaleSupportsTuning(Scale::DIAMOND, Tuning::EDO31));
}
