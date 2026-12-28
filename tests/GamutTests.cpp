#include "TestFramework.h"
#include "TuningTestSupport.h"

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

struct Row {
  Ratio ratio;
  GamutSide side;
  const char * spelling;
  int step31, step53;
};

const std::vector<Row> kTable = {
    {1 / 1_r, GamutSide::BOTH, "C", 0, 0},
    {28 / 27_r, GamutSide::UTONAL, "C♯", 2, 3},
    {21 / 20_r, GamutSide::OTONAL, "C♯↑", 2, 4},
    {16 / 15_r, GamutSide::UTONAL, "D♭↓", 3, 5},
    {15 / 14_r, GamutSide::OTONAL, "D♭↓", 3, 5},
    {10 / 9_r, GamutSide::UTONAL, "D↓", 5, 8},
    {9 / 8_r, GamutSide::OTONAL, "D", 5, 9},
    {8 / 7_r, GamutSide::UTONAL, "E𝄫", 6, 10},
    {7 / 6_r, GamutSide::OTONAL, "D♯", 7, 12},
    {6 / 5_r, GamutSide::UTONAL, "E♭", 8, 14},
    {5 / 4_r, GamutSide::OTONAL, "E", 10, 17},
    {9 / 7_r, GamutSide::BOTH, "F♭", 11, 19},
    {4 / 3_r, GamutSide::BOTH, "F", 13, 22},
    {7 / 5_r, GamutSide::BOTH, "F♯↑", 15, 26},
    {10 / 7_r, GamutSide::BOTH, "G♭↓", 16, 27},
    {3 / 2_r, GamutSide::BOTH, "G", 18, 31},
    {14 / 9_r, GamutSide::BOTH, "G♯", 20, 34},
    {8 / 5_r, GamutSide::UTONAL, "A♭", 21, 36},
    {5 / 3_r, GamutSide::OTONAL, "A", 23, 39},
    {12 / 7_r, GamutSide::UTONAL, "B𝄫", 24, 41},
    {7 / 4_r, GamutSide::OTONAL, "A♯↑", 25, 43},
    {16 / 9_r, GamutSide::UTONAL, "B♭↓", 26, 44},
    {9 / 5_r, GamutSide::OTONAL, "B♭", 26, 45},
    {28 / 15_r, GamutSide::UTONAL, "B", 28, 48},
    {15 / 8_r, GamutSide::OTONAL, "B", 28, 48},
    {40 / 21_r, GamutSide::UTONAL, "B↑", 29, 49},
    {27 / 14_r, GamutSide::OTONAL, "B♯↓", 29, 50},
};

// The keys of a tuning that more than one ratio of the gamut lies on.
std::set<int> sharedKeys(int edo) {
  std::map<int, int> count;
  for (auto & note : gamut::kExtendedDiamond) count[keyOf(note.ratio, edo)]++;
  std::set<int> out;
  for (auto [key, n] : count)
    if (n > 1) out.insert(key);
  return out;
}

std::size_t occupied(const std::vector<Ratio> & of, int edo) {
  std::set<int> keys;
  for (auto r : of) keys.insert(keyOf(r, edo));
  return keys.size();
}

int largestPrime(long n) {
  int out = 1;
  for (int p = 2; n > 1; p++)
    for (; n % p == 0; n /= p) out = p;
  return out;
}

} // namespace

TEST(the_extended_diamond_has_the_27_ratios_with_spellings_sides_and_keys) {
  CHECK(gamut::kExtendedDiamond.size() == 27);
  CHECK(gamut::kExtendedDiamond.size() == kTable.size());
  std::map<GamutSide, int> sides;
  for (size_t i = 0; i < std::min(kTable.size(), gamut::kExtendedDiamond.size()); i++) {
    auto & note = gamut::kExtendedDiamond[i];
    CHECK(note.ratio == kTable[i].ratio);
    CHECK(note.side == kTable[i].side);
    CHECK(note.spelling == kTable[i].spelling);
    CHECK(note.ratio.steps(31) == kTable[i].step31);
    CHECK(note.ratio.steps(53) == kTable[i].step53);
    CHECK(largestPrime(note.ratio.num) <= 7 && largestPrime(note.ratio.den) <= 7);
    // The spelling names that key in 53-EDO.
    CHECK(stepOf(Tuning::EDO53, note.spelling) == kTable[i].step53);
    sides[note.side]++;
  }
  CHECK(sides[GamutSide::BOTH] == 7);
  CHECK(sides[GamutSide::OTONAL] == 10);
  CHECK(sides[GamutSide::UTONAL] == 10);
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

// Every note comes from the means: the cores, the superparticular families of 5, 7, 9 and 15, the shared notes and the edges.
TEST(the_two_scales_are_what_the_means_and_the_superparticular_families_give) {
  auto derived = [](bool otonal) {
    std::set<Ratio> out;
    auto add = [&](Ratio r) { out.insert((otonal ? r : r.mirror()).reduced()); };
    for (auto r : gamut::core(GamutSide::OTONAL)) add(r);
    for (int n : {5, 7, 9, 15}) {
      add(Ratio(n, n - 1));
      add(Ratio(2 * n, n + 1));
    }
    const auto shared = {harmonicMean(7 / 6_r, 7 / 4_r), harmonicMean(5 / 4_r, 5 / 3_r), harmonicMean(9 / 8_r, 3 / 2_r), harmonicMean(7 / 5_r, 7 / 4_r)};
    for (auto r : shared) add(r);
    add(arithmeticMean(12 / 7_r, 15 / 7_r));
    add(arithmeticMean(28 / 15_r, 7 / 3_r));
    return out;
  };
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    auto have = ratios(scale);
    CHECK(derived(scale == Scale::OTONAL) == std::set<Ratio>(have.begin(), have.end()));
  }
  // The edges by the harmonic mean are the reciprocal scale's.
  CHECK((harmonicMean(12 / 7_r, 15 / 7_r) == 40 / 21_r));
  CHECK((harmonicMean(28 / 15_r, 7 / 3_r).reduced() == 28 / 27_r));
}

TEST(otonal_and_utonal_have_exactly_their_seventeen_notes) {
  CHECK((ratios(Scale::OTONAL) == std::vector<Ratio>{1 / 1_r, 21 / 20_r, 15 / 14_r, 9 / 8_r, 7 / 6_r, 5 / 4_r, 9 / 7_r, 4 / 3_r, 7 / 5_r, 10 / 7_r, 3 / 2_r, 14 / 9_r, 5 / 3_r, 7 / 4_r, 9 / 5_r, 15 / 8_r, 27 / 14_r}));
  CHECK((ratios(Scale::UTONAL) == std::vector<Ratio>{1 / 1_r, 28 / 27_r, 16 / 15_r, 10 / 9_r, 8 / 7_r, 6 / 5_r, 9 / 7_r, 4 / 3_r, 7 / 5_r, 10 / 7_r, 3 / 2_r, 14 / 9_r, 8 / 5_r, 12 / 7_r, 16 / 9_r, 28 / 15_r, 40 / 21_r}));
  auto names = [](Scale scale) {
    std::vector<std::string> out;
    for (auto name : scaleDegreeNames(scale)) out.emplace_back(name);
    return out;
  };
  CHECK((names(Scale::OTONAL) == std::vector<std::string>{"C", "C♯↑", "D♭↓", "D", "D♯", "E", "F♭", "F", "F♯↑", "G♭↓", "G", "G♯", "A", "A♯↑", "B♭", "B", "B♯↓"}));
  CHECK((names(Scale::UTONAL) == std::vector<std::string>{"C", "C♯", "D♭↓", "D↓", "E𝄫", "E♭", "F♭", "F", "F♯↑", "G♭↓", "G", "G♯", "A♭", "B𝄫", "B♭↓", "B", "B↑"}));
}

TEST(every_note_of_a_scale_has_a_key_of_its_own_in_19_31_and_53_edo) {
  std::vector<Ratio> all;
  for (auto & note : gamut::kExtendedDiamond) all.push_back(note.ratio);
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    for (int edo : {19, 31, 53}) CHECK(occupied(ratios(scale), edo) == 17);
    for (auto tuning : {Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) CHECK(scaleSupportsTuning(scale, tuning));
    for (auto tuning : {Tuning::EDO12, Tuning::EDO24}) CHECK(!scaleSupportsTuning(scale, tuning));
  }
  CHECK(occupied(all, 19) == 19);
  CHECK(occupied(all, 31) == 21);
  CHECK(occupied(all, 53) == 25);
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

TEST(the_two_scales_step_through_seventeen_degrees_in_53_edo) {
  auto steps = [](Tuning tuning, Scale scale) {
    std::vector<int> out;
    for (auto i : scaleGamutIndices(scale)) out.push_back(gamut::kExtendedDiamond[i].ratio.steps(edoStepsFor(tuning)));
    return out;
  };
  CHECK((steps(Tuning::EDO53, Scale::OTONAL) == std::vector<int>{0, 4, 5, 9, 12, 17, 19, 22, 26, 27, 31, 34, 39, 43, 45, 48, 50}));
  CHECK((steps(Tuning::EDO53, Scale::UTONAL) == std::vector<int>{0, 3, 5, 8, 10, 14, 19, 22, 26, 27, 31, 34, 36, 41, 44, 48, 49}));
  // The Launchpad's step view reads these: a window of the song's scale
  // degrees, on to the tonic an octave up.
  Song song(Tuning::EDO53, -1);
  song.setScale(Scale::OTONAL);
  auto window = song.getScaleDegreesWindow(0, 18);
  CHECK(window.size() == 18);
  CHECK(window.front() == 0 && window[16] == 50 && window[17] == 53);
}

TEST(no_gamut_ratio_is_more_than_11_cents_from_its_key_in_53_edo) {
  for (auto & note : gamut::kExtendedDiamond) CHECK(std::fabs(note.ratio.correctionCents(53)) < 11.0);
}

TEST(with_just_intonation_every_gamut_note_sounds_at_its_exact_ratio_on_its_key) {
  for (auto tuning : {Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
    const int edo = edoStepsFor(tuning);
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      for (auto & note : gamut::kExtendedDiamond) {
        // A key that two ratios share carries the scale's own.
        bool own = note.side == GamutSide::BOTH || (note.side == GamutSide::OTONAL) == (scale == Scale::OTONAL);
        if (sharedKeys(edo).count(keyOf(note.ratio, edo)) && !own) continue;
        auto cents = corrections.forNote(keyOf(note.ratio, edo));
        CHECK(cents && std::fabs(*cents - note.ratio.correctionCents(edo)) < 1e-9);
      }
    }
  }
}

TEST(keys_5_and_48_carry_two_ratios_a_comma_apart_and_follow_the_songs_scale) {
  CHECK((sharedKeys(53) == std::set<int>{5, 48}));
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
