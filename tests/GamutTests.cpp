#include "TestFramework.h"
#include "TuningTestSupport.h"

#include "../src/model/Chords.h"
#include "../src/model/Gamut.h"
#include "../src/model/JustIntonation.h"
#include "../src/model/Note.h"
#include "../src/model/Scale.h"
#include "../src/model/Song.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace just_intonation;
using namespace ratio_literals;

namespace {

int stepOf(Tuning tuning, std::string_view spelling) {
  int edo = edoStepsFor(tuning);
  return (((Note::stringToKey(tuning, spelling) - Note::stringToKey(tuning, "C")) % edo) + edo) % edo;
}

int keyOf(Ratio ratio, int edo) { return ((ratio.steps(edo) % edo) + edo) % edo; }

std::vector<Ratio> ratios(Scale scale) {
  std::vector<Ratio> out;
  for (auto i : scaleGamutIndices(scale)) out.push_back(gamut::kExtendedDiamond[i].ratio);
  return out;
}

struct Degree {
  Ratio ratio;
  const char * spelling;
  int step53;
};

// The degrees of otonal and the mirror each has in utonal, as the documentation lists them.
const std::vector<std::pair<Degree, Degree>> kDegrees = {
    {{1 / 1_r, "C", 0}, {1 / 1_r, "C", 0}},
    {{15 / 14_r, "D♭↓", 5}, {28 / 15_r, "B", 48}},
    {{9 / 8_r, "D", 9}, {16 / 9_r, "B♭↓", 44}},
    {{7 / 6_r, "D♯", 12}, {12 / 7_r, "B𝄫", 41}},
    {{49 / 40_r, "D𝄪", 16}, {80 / 49_r, "A♭↑", 37}},
    {{5 / 4_r, "E", 17}, {8 / 5_r, "A♭", 36}},
    {{21 / 16_r, "F↓", 21}, {32 / 21_r, "A𝄫", 32}},
    {{4 / 3_r, "F", 22}, {3 / 2_r, "G", 31}},
    {{7 / 5_r, "F♯↑", 26}, {10 / 7_r, "G♭↓", 27}},
    {{35 / 24_r, "F𝄪", 29}, {48 / 35_r, "G𝄫", 24}},
    {{3 / 2_r, "G", 31}, {4 / 3_r, "F", 22}},
    {{49 / 30_r, "G𝄪", 38}, {60 / 49_r, "F𝄫", 15}},
    {{5 / 3_r, "A", 39}, {6 / 5_r, "E♭", 14}},
    {{7 / 4_r, "A♯↑", 43}, {8 / 7_r, "E𝄫", 10}},
    {{9 / 5_r, "B♭", 45}, {10 / 9_r, "D↓", 8}},
    {{15 / 8_r, "B", 48}, {16 / 15_r, "D♭↓", 5}},
};

std::vector<Degree> degreesIn(Scale scale) {
  std::vector<Degree> out;
  for (auto & [otonal, utonal] : kDegrees) out.push_back(scale == Scale::OTONAL ? otonal : utonal);
  std::sort(out.begin(), out.end(), [](auto & a, auto & b) { return a.ratio < b.ratio; });
  return out;
}

std::size_t occupied(const std::vector<Ratio> & of, int edo) {
  std::set<int> keys;
  for (auto r : of) keys.insert(keyOf(r, edo));
  return keys.size();
}

// The notes of the gamut on a side, the shared ones included.
std::vector<Ratio> onOneSide(GamutSide side) {
  std::vector<Ratio> out;
  for (auto & note : gamut::kExtendedDiamond) {
    if (onSide(note.side, side)) out.push_back(note.ratio);
  }
  return out;
}

std::vector<Ratio> wholeGamut() {
  std::vector<Ratio> out;
  for (auto & note : gamut::kExtendedDiamond) out.push_back(note.ratio);
  return out;
}

bool offersTheScales(Tuning tuning) { return tuning == Tuning::EDO19 || tuning == Tuning::EDO31 || tuning == Tuning::EDO53; }

} // namespace

namespace {
// The identities as the documentation lists them, layer by layer.
const std::vector<int> kFirstTwoLayers = {1, 3, 5, 7, 9, 15, 21, 25, 35, 49};
const std::vector<int> kThirdLayer = {27, 45, 63, 75, 105, 125, 147, 175, 245, 343};

std::vector<int> allIdentities() {
  auto out = kFirstTwoLayers;
  out.insert(out.end(), kThirdLayer.begin(), kThirdLayer.end());
  std::sort(out.begin(), out.end());
  return out;
}

// The quotients of identities with the sides they are on, made here with nothing of the table's.
std::map<Ratio, std::pair<bool, bool>> quotientsOf(const std::vector<int> & identities) {
  std::map<Ratio, std::pair<bool, bool>> made;
  for (int a : identities) {
    for (int b : identities) {
      auto & [otonal, utonal] = made[Ratio(a, b).reduced()];
      otonal |= a >= b;
      utonal |= a <= b;
    }
  }
  made[4 / 3_r] = made[3 / 2_r] = {true, true};
  return made;
}
} // namespace

TEST(the_identities_are_the_products_of_the_odd_primes_layer_by_layer) {
  CHECK(std::vector<int>(gamut::kReferenceIdentities.begin(), gamut::kReferenceIdentities.end()) == kFirstTwoLayers);
  CHECK(std::vector<int>(gamut::kIdentities.begin(), gamut::kIdentities.end()) == allIdentities());
}

// The greater identity over the smaller is otonal.
TEST(the_extended_diamond_is_the_quotients_of_its_identities) {
  const auto made = quotientsOf(allIdentities());
  CHECK(gamut::kExtendedDiamond.size() == 147 && made.size() == 147);
  std::size_t i = 0;
  for (auto & [ratio, sides] : made) {
    if (i >= gamut::kExtendedDiamond.size()) break;
    const auto & note = gamut::kExtendedDiamond[i++];
    CHECK(note.ratio == ratio);
    CHECK(onSide(note.side, GamutSide::OTONAL) == sides.first && onSide(note.side, GamutSide::UTONAL) == sides.second);
  }
  for (auto side : {GamutSide::OTONAL, GamutSide::UTONAL}) {
    CHECK(onOneSide(side).size() == 75);
    CHECK(occupied(onOneSide(side), 53) == 49);
  }
  std::vector<Ratio> shared;
  for (auto & note : gamut::kExtendedDiamond) {
    if (note.side == GamutSide::BOTH) shared.push_back(note.ratio);
  }
  CHECK((shared == std::vector<Ratio>{1 / 1_r, 4 / 3_r, 3 / 2_r}));
}

TEST(the_reference_diamond_is_the_quotients_of_the_first_two_layers) {
  const auto made = quotientsOf(kFirstTwoLayers);
  CHECK(made.size() == 55);
  for (auto & note : gamut::kExtendedDiamond) {
    CHECK(note.reference == (made.count(note.ratio) > 0));
    CHECK(note.reference == gamut::kExtendedDiamond[note.mirror].reference);
    if (note.degree) CHECK(note.reference);
  }
}

TEST(the_extended_diamond_spells_a_note_for_its_53_edo_key_without_an_arrow_where_it_can) {
  const std::set<std::string_view> plain = [] {
    std::set<std::string_view> out;
    for (auto name : {"C", "D", "E", "F", "G", "A", "B"}) out.insert(name);
    return out;
  }();
  std::set<int> reached;
  for (auto name : plain) {
    for (const char * accidental : {"", "♯", "♭", "𝄪", "𝄫"}) reached.insert(stepOf(Tuning::EDO53, std::string(name) + accidental));
  }
  for (auto & note : gamut::kExtendedDiamond) {
    const int step = note.ratio.steps(53);
    CHECK(stepOf(Tuning::EDO53, note.spelling) == step);
    const bool arrow = note.spelling.find("↑") != std::string_view::npos || note.spelling.find("↓") != std::string_view::npos;
    CHECK(arrow == !reached.count(step));
  }
}

TEST(the_extended_diamond_contains_the_7_limit_diamond) {
  for (int a : {1, 3, 5, 7}) {
    for (int b : {1, 3, 5, 7}) {
      const auto r = Ratio(a, b).reduced();
      CHECK(std::any_of(gamut::kExtendedDiamond.begin(), gamut::kExtendedDiamond.end(), [&](auto & note) { return note.ratio == r; }));
    }
  }
}

TEST(the_extended_diamond_is_closed_under_r_to_2_over_r_and_the_mirror_swaps_sides) {
  for (size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    auto & note = gamut::kExtendedDiamond[i];
    CHECK(note.mirror < gamut::kExtendedDiamond.size());
    if (note.mirror >= gamut::kExtendedDiamond.size()) continue;
    auto & other = gamut::kExtendedDiamond[note.mirror];
    CHECK(other.mirror == i);
    CHECK(other.ratio == note.ratio.mirror());
    if (note.side == GamutSide::OTONAL) CHECK(other.side == GamutSide::UTONAL);
    if (note.side == GamutSide::UTONAL) CHECK(other.side == GamutSide::OTONAL);
    if (note.side == GamutSide::BOTH) CHECK(other.side == GamutSide::BOTH);
  }
  CHECK(gamut::mirrorsAreConsistent(gamut::kExtendedDiamond));
}

// The degrees made here from the cores: the means of two of their notes within the octave that the reference diamond has. The
// larger gamut has four more of the means, which are no roots.
TEST(the_melodic_scales_are_the_means_of_the_two_cores) {
  std::vector<Ratio> cores = {1 / 1_r, 8 / 7_r, 7 / 6_r, 6 / 5_r, 5 / 4_r, 4 / 3_r, 3 / 2_r, 8 / 5_r, 5 / 3_r, 12 / 7_r, 7 / 4_r, 2 / 1_r};
  std::set<Ratio> made;
  for (auto low : cores) {
    made.insert(low.reduced());
    for (auto high : cores) {
      if (!(low < high)) continue;
      made.insert(arithmeticMean(low, high).reduced());
      made.insert(harmonicMean(low, high).reduced());
    }
  }
  const auto reference = quotientsOf(kFirstTwoLayers);
  std::set<Ratio> left_out;
  for (auto & note : gamut::kExtendedDiamond) {
    if (made.count(note.ratio) && !reference.count(note.ratio)) left_out.insert(note.ratio);
  }
  CHECK((left_out == std::set<Ratio>{27 / 20_r, 40 / 27_r, 45 / 28_r, 56 / 45_r}));
  std::set<Ratio> roots;
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    std::vector<Ratio> expected;
    for (auto ratio : onOneSide(scale == Scale::OTONAL ? GamutSide::OTONAL : GamutSide::UTONAL)) {
      if (made.count(ratio) && reference.count(ratio)) expected.push_back(ratio);
    }
    CHECK(ratios(scale) == expected);
    roots.insert(expected.begin(), expected.end());
  }
  CHECK(roots.size() == 29);
  for (auto & note : gamut::kExtendedDiamond) CHECK(note.degree == (roots.count(note.ratio) > 0));
}

TEST(otonal_and_utonal_have_exactly_their_sixteen_degrees) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    const auto expected = degreesIn(scale);
    const auto names = scaleDegreeNames(scale);
    const auto have = ratios(scale);
    CHECK(have.size() == 16 && names.size() == 16 && expected.size() == 16);
    for (std::size_t i = 0; i < std::min({have.size(), names.size(), expected.size()}); i++) {
      CHECK(have[i] == expected[i].ratio);
      CHECK(names[i] == expected[i].spelling);
      CHECK(have[i].steps(53) == expected[i].step53);
    }
  }
  // Supporting notes are on a side and are no degrees.
  const auto found = justScale(Scale::OTONAL);
  CHECK(found.has_value());
  if (!found.has_value()) return;
  const JustScale just = *found;
  for (auto ratio : {21 / 20_r, 27 / 20_r, 45 / 28_r, 27 / 16_r, 343 / 320_r, 49 / 25_r}) {
    CHECK(!just.contains(ratio));
    for (auto & note : gamut::kExtendedDiamond) {
      if (note.ratio == ratio) CHECK(just.isNative(note) && !note.degree);
    }
  }
}

TEST(the_extended_diamond_occupies_the_expected_keys_of_each_tuning) {
  struct Row {
    Tuning tuning;
    std::size_t scale, both, gamut;
  };
  auto all_roots = ratios(Scale::OTONAL);
  for (auto ratio : ratios(Scale::UTONAL)) all_roots.push_back(ratio);
  for (auto & row : {Row{Tuning::EDO53, 16, 27, 53}, Row{Tuning::EDO31, 16, 23, 31}, Row{Tuning::EDO24, 16, 20, 24}, Row{Tuning::EDO19, 15, 17, 19}, Row{Tuning::EDO12, 12, 12, 12}}) {
    const int edo = edoStepsFor(row.tuning);
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      CHECK(occupied(ratios(scale), edo) == row.scale);
      CHECK(scaleSupportsTuning(scale, row.tuning) == offersTheScales(row.tuning));
    }
    CHECK(occupied(all_roots, edo) == row.both);
    CHECK(occupied(wholeGamut(), edo) == row.gamut);
  }
}

TEST(utonal_is_the_mirror_of_otonal) {
  std::set<Ratio> mirrored;
  for (auto r : ratios(Scale::OTONAL)) mirrored.insert(r.mirror());
  auto utonal = ratios(Scale::UTONAL);
  CHECK(mirrored == std::set<Ratio>(utonal.begin(), utonal.end()));
}

TEST(the_removed_scales_are_gone) {
  CHECK(scaleFromString("diamond7") == Scale::NONE);
  CHECK(scaleFromString(to_string(Scale::OTONAL)) == Scale::OTONAL);
  CHECK(scaleFromString(to_string(Scale::UTONAL)) == Scale::UTONAL);
}

TEST(the_two_scales_step_through_sixteen_degrees_in_53_edo) {
  auto steps = [](Tuning tuning, Scale scale) {
    std::vector<int> out;
    for (auto i : scaleGamutIndices(scale)) out.push_back(gamut::kExtendedDiamond[i].ratio.steps(edoStepsFor(tuning)));
    return out;
  };
  CHECK((steps(Tuning::EDO53, Scale::OTONAL) == std::vector<int>{0, 5, 9, 12, 16, 17, 21, 22, 26, 29, 31, 38, 39, 43, 45, 48}));
  CHECK((steps(Tuning::EDO53, Scale::UTONAL) == std::vector<int>{0, 5, 8, 10, 14, 15, 22, 24, 27, 31, 32, 36, 37, 41, 44, 48}));
  // The Launchpad's step view reads these: a window of the song's scale
  // degrees, on to the tonic an octave up.
  Song song(Tuning::EDO53, -1);
  song.setScale(Scale::OTONAL);
  auto window = song.getScaleDegreesWindow(0, 17);
  CHECK(window.size() == 17);
  CHECK(window.front() == 0 && window[15] == 48 && window[16] == 53);
}

TEST(no_gamut_ratio_is_more_than_half_a_step_from_its_key_in_53_edo) {
  for (auto & note : gamut::kExtendedDiamond) CHECK(std::fabs(note.ratio.correctionCents(53)) <= 600.0 / 53);
}

// A key by itself is a degree of the song's scale where one lies on it, then one of the other scale, then a supporting note, the
// song's side first; a root is never hidden by a supporting note.
TEST(a_key_of_several_ratios_is_by_default_a_degree_of_the_songs_scale) {
  for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO24, Tuning::EDO31, Tuning::EDO53}) {
    const int edo = edoStepsFor(tuning);
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      const auto just = justScale(scale);
      const auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      const chords::ScaleChords chords(scale, tuning, 0);
      CHECK(static_cast<std::size_t>(corrections.note_count) == gamut::kExtendedDiamond.size());
      for (int key = 0; key < edo; key++) {
        const auto held = chords.noteAt(5 * edo + key);
        int best = 4;
        for (auto & note : gamut::kExtendedDiamond) {
          if (just && keyOf(note.ratio, edo) == key) best = std::min(best, just->keyPriority(note));
        }
        CHECK(held.has_value() == (best < 4));
        if (!held || !just) continue;
        const auto & note = gamut::kExtendedDiamond[*held];
        CHECK(just->keyPriority(note) == best);
        const auto cents = corrections.forNote(key); // the tuner agrees
        CHECK(cents && std::fabs(*cents - note.ratio.correctionCents(edo)) < 1e-9);
      }
    }
  }
}

// A chord a key plays is read back from what is written as the chord it is: one of the song's scale in every tuning the scales have,
// one of the other scale where corrections are finer than a cent.
TEST(chords_are_read_back_as_written) {
  for (auto tuning : {Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
    const int edo = edoStepsFor(tuning);
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      const chords::ScaleChords chords(scale, tuning, 0);
      std::set<std::string> misread;
      for (std::size_t root = 0; root < gamut::kExtendedDiamond.size(); root++) {
        for (auto & chord : chords::anchoredChords(scale, root)) {
          for (auto note : chord.notes) {
            const auto ratio = gamut::kExtendedDiamond[note].ratio;
            if (chords.noteAt(5 * edo + ratio.steps(edo), Note::quantizeTuningCorrection(ratio.correctionCents(edo))) == note) continue;
            CHECK(!chords.contains(root));
            misread.insert(chords.noteName(root));
          }
        }
      }
      const std::set<std::string> otonal = {"D𝄪", "F↓", "F♯↑", "G𝄪"}, utonal = {"F𝄫", "G♭↓", "A𝄫", "A♭↑"};
      CHECK(misread == (tuning != Tuning::EDO19 ? std::set<std::string>() : scale == Scale::OTONAL ? utonal
                                                                                                   : otonal));
    }
  }
}

// A correction finer than a whole cent tells every two ratios of a key apart. A greater one is in whole cents, too coarse for ratios
// 2401/2400 (0.7 cents) apart, one of each side: those listed are stored alike, and are read as the song's own.
TEST(a_correction_names_the_exact_ratio_as_written_and_as_played) {
  using Pair = std::set<Ratio>;
  const std::map<Tuning, std::set<Pair>> alike = {
      {Tuning::EDO19, {{360 / 343_r, 21 / 20_r}, {8 / 7_r, 343 / 300_r}, {60 / 49_r, 49 / 40_r}, {200 / 147_r, 49 / 36_r}, {72 / 49_r, 147 / 100_r}, {80 / 49_r, 49 / 30_r}, {600 / 343_r, 7 / 4_r}, {40 / 21_r, 343 / 180_r}}},
      {Tuning::EDO12, {{160 / 147_r, 49 / 45_r}, {60 / 49_r, 49 / 40_r}, {80 / 49_r, 49 / 30_r}, {90 / 49_r, 147 / 80_r}}},
  };
  for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO24, Tuning::EDO31, Tuning::EDO53}) {
    const int edo = edoStepsFor(tuning);
    std::map<std::pair<int, double>, Pair> stored_as;
    for (auto & note : gamut::kExtendedDiamond) {
      const auto stored = Note::quantizeTuningCorrection(note.ratio.correctionCents(edo));
      CHECK(stored.has_value());
      if (stored) stored_as[{keyOf(note.ratio, edo), *stored}].insert(note.ratio);
    }
    std::set<Pair> found;
    for (auto & [at, ratios] : stored_as) {
      if (ratios.size() > 1) found.insert(ratios);
    }
    CHECK(found == (alike.count(tuning) ? alike.at(tuning) : std::set<Pair>()));
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      const auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      const chords::ScaleChords chords(scale, tuning, 0);
      const auto just = justScale(scale);
      if (!just) continue;
      const JustScale rules = *just;
      for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
        const auto ratio = gamut::kExtendedDiamond[i].ratio;
        const int value = 5 * edo + ratio.steps(edo);
        const double exact = ratio.correctionCents(edo);
        CHECK(chords.noteAt(value, exact) == i);
        const auto stored = Note::quantizeTuningCorrection(exact);
        if (!stored) continue;
        const double written = *stored;
        const auto read = chords.noteAt(value, written);
        const auto * tuned = corrections.tunedTo(value, written);
        CHECK(read.has_value());
        CHECK(tuned != nullptr);
        if (!read || !tuned) continue;
        const auto & named = gamut::kExtendedDiamond[*read];
        CHECK(tuned->ratio.reduced() == named.ratio);
        const auto & same = stored_as[{keyOf(ratio, edo), written}];
        CHECK(same.count(named.ratio) == 1);
        CHECK(rules.keyPriority(named) <= rules.keyPriority(gamut::kExtendedDiamond[i]));
        if (same.size() == 1) CHECK(read == i);
      }
    }
  }
}

TEST(keys_5_and_48_carry_a_root_of_each_scale_and_follow_the_songs) {
  CHECK((Ratio{15, 14} / Ratio{16, 15} == Ratio{225, 224}));
  CHECK((Ratio{15, 8} / Ratio{28, 15} == Ratio{225, 224}));
  auto otonal = scaleCorrectionsFor(Tuning::EDO53, Scale::OTONAL, 0);
  auto utonal = scaleCorrectionsFor(Tuning::EDO53, Scale::UTONAL, 0);
  CHECK_NEAR(otonal.forNote(5).value_or(0), 6.2353, 1e-3);   // 15/14
  CHECK_NEAR(utonal.forNote(5).value_or(0), -1.4763, 1e-3);  // 16/15
  CHECK_NEAR(otonal.forNote(48).value_or(0), 1.4763, 1e-3);  // 15/8
  CHECK_NEAR(utonal.forNote(48).value_or(0), -6.2353, 1e-3); // 28/15
}

TEST(a_new_song_starts_in_53_edo) {
  Song song;
  CHECK(song.getTuning() == Tuning::EDO53);
}

TEST(in_31_edo_the_scales_still_choose_the_ratio_of_a_shared_key) {
  auto otonal = scaleCorrectionsFor(Tuning::EDO31, Scale::OTONAL, 0);
  auto utonal = scaleCorrectionsFor(Tuning::EDO31, Scale::UTONAL, 0);
  CHECK(wholeCents(otonal.forNote(3)) == std::optional<int>(3));   // 15/14
  CHECK(wholeCents(utonal.forNote(3)) == std::optional<int>(-4));  // 16/15
  CHECK(wholeCents(otonal.forNote(28)) == std::optional<int>(4));  // 15/8
  CHECK(wholeCents(utonal.forNote(28)) == std::optional<int>(-3)); // 28/15
}
