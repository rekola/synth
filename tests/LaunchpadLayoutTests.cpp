#include "TestFramework.h"
#include "../src/model/SendFader.h"

#include "../src/launchpad/LaunchpadLayout.h"
#include "../src/model/Gamut.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

using namespace std;
using namespace LaunchpadLayout;

TEST(edo_steps_matches_each_pitched_tuning_and_is_zero_for_unpitched_ones) {
  CHECK(edoSteps(Tuning::EDO12) == 12);
  CHECK(edoSteps(Tuning::EDO19) == 19);
  CHECK(edoSteps(Tuning::EDO31) == 31);
  CHECK(edoSteps(Tuning::EDO53) == 53);
  CHECK(edoSteps(Tuning::PERCUSSION) == 0);
}

TEST(basis_for_12edo_matches_wicki_hayden) {
  auto basis = computeBasis(12);
  CHECK(basis.fifth == 7);
  CHECK(basis.whole_tone == 2);
  CHECK(basis.semitone == 1);
  CHECK(!basis.degenerate);
}

TEST(basis_for_31edo_matches_expected_generalization) {
  auto basis = computeBasis(31);
  CHECK(basis.fifth == 18);
  CHECK(basis.whole_tone == 5);
  CHECK(basis.semitone == 3);
  CHECK(!basis.degenerate);
}

TEST(basis_for_19edo_and_53edo_are_well_formed) {
  auto basis19 = computeBasis(19);
  CHECK(basis19.fifth == 11);
  CHECK(basis19.whole_tone == 3);
  CHECK(basis19.semitone == 2);
  CHECK(!basis19.degenerate);

  auto basis53 = computeBasis(53);
  CHECK(basis53.fifth == 31);
  CHECK(basis53.whole_tone == 9);
  CHECK(basis53.semitone == 4);
  CHECK(!basis53.degenerate);
}

TEST(basis_major_and_minor_third_match_expected_step_counts) {
  // Confirmed for every EDO this engine supports: major_third+minor_third
  // == fifth exactly - the identity computeConsonanceLevels() relies on to
  // reduce its rescaled split back to the exact thirds for any fifth-sized
  // span (see its own doc comment).
  auto basis12 = computeBasis(12);
  CHECK(basis12.major_third == 4);
  CHECK(basis12.minor_third == 3);
  CHECK(basis12.major_third + basis12.minor_third == basis12.fifth);

  auto basis31 = computeBasis(31);
  CHECK(basis31.major_third == 10);
  CHECK(basis31.minor_third == 8);
  CHECK(basis31.major_third + basis31.minor_third == basis31.fifth);

  auto basis19 = computeBasis(19);
  CHECK(basis19.major_third + basis19.minor_third == basis19.fifth);

  auto basis53 = computeBasis(53);
  CHECK(basis53.major_third + basis53.minor_third == basis53.fifth);
}

TEST(tiny_edo_values_trigger_the_degenerate_fallback) {
  // 5edo: T=1, S=0 - a whole step in y would never change pitch.
  CHECK(computeBasis(5).degenerate);
  // 2edo: T=0 - a whole step in x would never change pitch.
  CHECK(computeBasis(2).degenerate);
  // 1edo: S<0.
  CHECK(computeBasis(1).degenerate);
}

TEST(note_for_pad_applies_the_whole_tone_and_semitone_basis) {
  auto basis = computeBasis(12);
  CHECK(noteForPad(basis, 0, 0, 60) == 60);
  CHECK(noteForPad(basis, 1, 0, 60) == 62); // +T (whole tone)
  CHECK(noteForPad(basis, 0, 1, 60) == 61); // +S (semitone)
  CHECK(noteForPad(basis, 3, 2, 60) == 60 + 3 * 2 + 2 * 1);
}

TEST(note_for_pad_falls_back_to_chromatic_run_when_degenerate) {
  auto basis = computeBasis(5); // degenerate, per above
  CHECK(noteForPad(basis, 0, 0, 60) == 60);
  CHECK(noteForPad(basis, 1, 0, 60) == 61);
  CHECK(noteForPad(basis, 0, 1, 60) == 68); // + 8 (one grid row)
  CHECK(noteForPad(basis, 3, 1, 60) == 60 + 3 + 8);
}

TEST(compute_consonance_levels_tonic_fourth_fifth_for_12edo) {
  auto basis = computeBasis(12);
  auto levels = computeConsonanceLevels(basis, 12);
  CHECK(levels.size() == 12);
  CHECK(levels[0].tier == PadTier::TONIC);
  CHECK(levels[0].depth == 1);
  CHECK(levels[static_cast<size_t>(basis.fifth)].tier == PadTier::FIFTH); // pitch 7
  CHECK(levels[static_cast<size_t>(12 - basis.fifth)].tier == PadTier::FOURTH); // pitch 5
  CHECK(levels[static_cast<size_t>(basis.fifth)].depth == 2);
  CHECK(levels[static_cast<size_t>(12 - basis.fifth)].depth == 2);
}

TEST(compute_consonance_levels_fourth_and_fifth_hues_are_close_but_distinct) {
  // Both level-2 landmarks use hues close to one shared center, but
  // (confirmed against real hardware) distinct rather than identical.
  for (int edo_steps : {12, 19, 31, 53}) {
    auto basis = computeBasis(edo_steps);
    auto levels = computeConsonanceLevels(basis, edo_steps);
    auto fourth_hue = levels[static_cast<size_t>(edo_steps - basis.fifth)].hue;
    auto fifth_hue = levels[static_cast<size_t>(basis.fifth)].hue;
    CHECK(fourth_hue != fifth_hue);
    CHECK(fabs(fourth_hue - fifth_hue) < 20.0f);
  }
}

TEST(compute_consonance_levels_31edo_depth3_landmarks_match_worked_example) {
  // Confirmed against a worked example (in 31-EDO: major-family
  // {D#,E,A,A#}, minor-family {Ebb,Eb,Ab,Bbb}) - see the plan this was
  // implemented from. Position+depth is the
  // load-bearing, exactly-reproducible invariant; exact hue is a tunable
  // display constant, checked separately (not here) as a property instead.
  auto basis = computeBasis(31);
  auto levels = computeConsonanceLevels(basis, 31);
  for (int pitch : {7, 10, 23, 25, 6, 8, 21, 24}) {
    CHECK(levels[static_cast<size_t>(pitch)].tier == PadTier::RECURSIVE);
    CHECK(levels[static_cast<size_t>(pitch)].depth == 3);
  }
}

TEST(compute_consonance_levels_reaches_full_coverage_for_every_supported_edo) {
  // The key new invariant this scheme provides over the old distance-based
  // one: no catch-all/dissonant bucket is needed - every pitch class ends
  // up genuinely classified. depth==0 is otherwise impossible (TONIC is
  // depth 1, everything else deeper), so it doubles as "never assigned".
  for (int edo_steps : {12, 19, 31, 53}) {
    auto basis = computeBasis(edo_steps);
    auto levels = computeConsonanceLevels(basis, edo_steps);
    for (auto & classification : levels) {
      CHECK(classification.depth >= 1);
    }
  }
}

TEST(compute_consonance_levels_max_depth_matches_worked_table) {
  // Confirmed numerically - depth stays bounded (4-7) across every
  // supported EDO. Only depths 3-4 get their own distinguishable hue
  // shade (LaunchpadManager's consonanceColor() shares one saturation
  // across depth 4+ rather than continuing to differentiate by shade -
  // every depth still keeps a real family hue, none are flattened to
  // gray), so this is mainly a termination/coverage regression guard.
  struct { int edo_steps, expected_max_depth; } cases[] = {
    {12, 4}, {19, 5}, {31, 6}, {53, 7},
  };
  for (auto & c : cases) {
    auto basis = computeBasis(c.edo_steps);
    auto levels = computeConsonanceLevels(basis, c.edo_steps);
    int max_depth = 0;
    for (auto & classification : levels) max_depth = max(max_depth, classification.depth);
    CHECK(max_depth == c.expected_max_depth);
  }
}

TEST(compute_consonance_levels_12edo_ties_resolve_via_fifth_priority) {
  // 12-EDO is coarse enough that pitch classes 3 and 9 are reachable via
  // both a fifth-descended and a fourth-descended span at the same depth -
  // resolved by processing order (fifth-descended spans split first), not
  // a bug to work around. Both land at depth 3, deterministically. This is
  // a distinct phenomenon from the seconds-based ENHARMONIC overlay below
  // (neither 3 nor 9 is the seconds collision, pitch class 2) - included
  // here as a regression guard that the overlay pass's TONIC/FOURTH/FIFTH
  // exclusion doesn't leak into unrelated RECURSIVE pitch classes.
  auto basis = computeBasis(12);
  auto levels = computeConsonanceLevels(basis, 12);
  CHECK(levels[3].tier == PadTier::RECURSIVE);
  CHECK(levels[3].depth == 3);
  CHECK(levels[9].tier == PadTier::RECURSIVE);
  CHECK(levels[9].depth == 3);
}

TEST(compute_consonance_levels_grades_enharmonic_blend_via_mediant_recursion) {
  // Hand-verified (Python) against the mediant-splitting recursion
  // collectMediantCollisions() implements: walk the tree down from the
  // octave until each EDO's own resolution runs out (self-terminating -
  // see its own comment), mirror every low-half finding across the
  // octave, and accumulate 1/2^(depth-2) per hit at each pitch class
  // (a pitch class is often hit more than once, most of all near unison,
  // where every branch of the tree eventually converges), then normalize
  // against the EDO's own highest total. That highest-scoring pitch class
  // is always the near-unison one (pc 1, or its octave mirror) - many
  // independent, ever-finer colliding ratio pairs outweigh a shallower
  // pitch class hit only once or twice, which is deliberate: a note under
  // pressure from many directions reads as more contested than one with a
  // single, simple ambiguity. Every other pitch class must stay at 0 -
  // that's the "no pitch class quietly inherits a stray blend" half of
  // the regression guard.
  struct Case { int edo_steps; vector<pair<int, float>> expected_blend; };
  Case cases[] = {
    {12, {{1, 1.0f}, {2, 0.32f}, {10, 0.32f}, {11, 1.0f}}},
    {19, {{1, 1.0f}, {2, 0.4f}, {3, 0.16f}, {4, 0.32f}, {15, 0.32f}, {16, 0.16f}, {17, 0.4f}, {18, 1.0f}}},
    {31, {{1, 1.0f}, {2, 0.5f}, {3, 0.25f}, {4, 1.0f / 6.0f}, {5, 1.0f / 6.0f},
          {26, 1.0f / 6.0f}, {27, 1.0f / 6.0f}, {28, 0.25f}, {29, 0.5f}, {30, 1.0f}}},
    {53, {{1, 1.0f}, {2, 0.36f}, {3, 0.32f}, {4, 0.16f}, {5, 0.16f}, {6, 0.16f}, {7, 0.16f},
          {46, 0.16f}, {47, 0.16f}, {48, 0.16f}, {49, 0.16f}, {50, 0.32f}, {51, 0.36f}, {52, 1.0f}}},
  };
  for (auto & c : cases) {
    auto basis = computeBasis(c.edo_steps);
    auto levels = computeConsonanceLevels(basis, c.edo_steps);
    map<int, float> expected(c.expected_blend.begin(), c.expected_blend.end());
    for (int pc = 0; pc < c.edo_steps; pc++) {
      auto it = expected.find(pc);
      auto expected_blend = it == expected.end() ? 0.0f : it->second;
      CHECK_NEAR(levels[static_cast<size_t>(pc)].enharmonic_blend, expected_blend, 1e-3f);
    }
  }
}

TEST(compute_consonance_levels_enharmonic_depth_marks_the_shallowest_colliding_ratio_pair) {
  // Hand-verified (Python) alongside the enharmonic_blend table above -
  // enharmonic_depth is the same per-pitch-class minimum this function
  // internally tracks before normalizing it into enharmonic_blend, so
  // every pitch class with a nonzero blend must have a nonzero depth
  // here too, and vice versa. D (12/19-EDO's pitch class 2, 31-EDO's
  // pitch class 5) always lands at depth 3 - a third's own immediate
  // split, the shallowest depth that actually occurs for every EDO this
  // engine supports except 19-EDO, where splitting the fourth itself
  // (8/7 vs 7/6) reaches depth 2, one level shallower still.
  struct Case { int edo_steps; vector<pair<int, int>> expected_depth; };
  Case cases[] = {
    {12, {{1, 3}, {2, 3}, {10, 3}, {11, 3}}},
    {19, {{1, 4}, {2, 3}, {3, 3}, {4, 2}, {15, 2}, {16, 3}, {17, 3}, {18, 4}}},
    {31, {{1, 4}, {2, 4}, {3, 3}, {4, 3}, {5, 3}, {26, 3}, {27, 3}, {28, 3}, {29, 4}, {30, 4}}},
    {53, {{1, 5}, {2, 5}, {3, 4}, {4, 4}, {5, 3}, {6, 3}, {7, 3},
          {46, 3}, {47, 3}, {48, 3}, {49, 4}, {50, 4}, {51, 5}, {52, 5}}},
  };
  for (auto & c : cases) {
    auto basis = computeBasis(c.edo_steps);
    auto levels = computeConsonanceLevels(basis, c.edo_steps);
    map<int, int> expected(c.expected_depth.begin(), c.expected_depth.end());
    for (int pc = 0; pc < c.edo_steps; pc++) {
      auto it = expected.find(pc);
      auto expected_depth = it == expected.end() ? 0 : it->second;
      CHECK(levels[static_cast<size_t>(pc)].enharmonic_depth == expected_depth);
      CHECK((levels[static_cast<size_t>(pc)].enharmonic_blend > 0.0f) == (expected_depth != 0));
    }
  }
}

TEST(compute_consonance_levels_31edo_c_double_sharp_is_enharmonic_but_less_than_the_near_unison_worst_case) {
  // The specific worked example that prompted collectMediantCollisions()'s
  // mediant recursion to go one level deeper than the whole-tone case:
  // splitting the minor third (6/5) into 12/11 * 11/10 - both land on
  // pitch class 4, the same pitch class the codebase's own depth-4 hue
  // recursion comment already calls "C-double-sharp". It's hit only once,
  // by a single shallow (depth-3) collision, so it reads as clearly
  // enharmonic but well below the near-unison pitch class (1, and its
  // mirror 30) that many independent, deeper collisions all also land on
  // - see the mediant_recursion test above for the exact expected values.
  auto basis = computeBasis(31);
  auto levels = computeConsonanceLevels(basis, 31);
  CHECK_NEAR(levels[4].enharmonic_blend, 1.0f / 6.0f, 1e-4f);
  CHECK(levels[4].enharmonic_blend < levels[1].enharmonic_blend);
}

TEST(classify_pad_looks_up_the_precomputed_table_by_pitch_class) {
  auto basis = computeBasis(12);
  auto levels = computeConsonanceLevels(basis, 12);
  // pad (0,0) is the base note itself - always the tonic.
  CHECK(classifyPad(levels, basis, 12, 0, 0, 60).tier == PadTier::TONIC);
  // an octave away (x*T+y*S == 12 for some (x,y): e.g. x=6,y=0 -> 6*2=12) -
  // pitch class wraps back to the tonic.
  CHECK(classifyPad(levels, basis, 12, 6, 0, 60).tier == PadTier::TONIC);
}

TEST(clamp_octave_shifts_within_bounds_and_clamps_at_the_edges) {
  CHECK(clampOctave(4, 1) == 5);
  CHECK(clampOctave(4, -1) == 3);
  CHECK(clampOctave(0, -1) == 0);  // already at the floor
  CHECK(clampOctave(9, 1) == 9);   // already at the ceiling
  CHECK(clampOctave(9, -1) == 8);
}

TEST(clamp_octave_offset_shifts_within_bounds_and_clamps_at_the_edges) {
  CHECK(clampOctaveOffset(0, 1) == 1);
  CHECK(clampOctaveOffset(0, -1) == -1);
  CHECK(clampOctaveOffset(-9, -1) == -9); // already at the floor
  CHECK(clampOctaveOffset(9, 1) == 9);    // already at the ceiling
  CHECK(clampOctaveOffset(9, -1) == 8);
}

TEST(advance_track_index_steps_within_bounds_and_clamps_at_the_edges) {
  CHECK(advanceTrackIndex(2, 1, 5) == 3);
  CHECK(advanceTrackIndex(2, -1, 5) == 1);
  CHECK(advanceTrackIndex(4, 1, 5) == 4);  // already at the last track (index 4 of 5)
  CHECK(advanceTrackIndex(0, -1, 5) == 0); // already at the first track
  CHECK(advanceTrackIndex(0, 0, 0) == 0);  // defensive: no tracks at all
}

TEST(advance_track_index_seeds_from_the_fallback_when_unassigned) {
  // -1 means "not yet assigned" - the caller folds the fallback track in
  // before calling, so this is really just "seed from N, then step".
  CHECK(advanceTrackIndex(/*current_or_unassigned=*/2, 1, 5) == 3);
  CHECK(advanceTrackIndex(/*current_or_unassigned=*/2, -1, 5) == 1);
}

namespace {
  using LaunchpadLayout::NumberPixel;
  using LaunchpadLayout::renderNumber;

  int count(const LaunchpadLayout::NumberGrid & grid, NumberPixel pixel, int first_column = 0, int last_column = 7) {
    int n = 0;
    for (auto & row : grid) for (int x = first_column; x <= last_column; x++) if (row[static_cast<size_t>(x)] == pixel) n++;
    return n;
  }

  // The white digit as 5 strings of its three columns (2-4).
  std::string middleDigit(const LaunchpadLayout::NumberGrid & grid) {
    std::string s;
    for (int row = 1; row <= 5; row++) {
      for (int x = 2; x <= 4; x++) s += grid[static_cast<size_t>(row)][static_cast<size_t>(x)] == NumberPixel::MIDDLE ? '#' : '.';
      s += '/';
    }
    return s;
  }
}

TEST(number_display_draws_all_three_digits_without_margin) {
  auto grid = renderNumber(120);
  CHECK(middleDigit(grid) == "###/..#/###/#../###/"); // the 2
  CHECK(count(grid, NumberPixel::MIDDLE, 0, 1) == 0); // white only in its own columns 2-4
  CHECK(count(grid, NumberPixel::MIDDLE, 5, 7) == 0);
  CHECK(count(grid, NumberPixel::SIDE, 0, 1) == 5);   // the 1, a bar in the first column
  CHECK(count(grid, NumberPixel::SIDE, 5, 7) == 12);  // the 0, whole
  CHECK(count(grid, NumberPixel::SIDE, 2, 4) == 0);
  CHECK(count(renderNumber(300), NumberPixel::SIDE, 0, 1) == 8); // the 3
}

TEST(number_display_of_two_digits_has_a_white_tens_digit) {
  auto grid = renderNumber(50);
  CHECK(middleDigit(grid) == "###/#../###/..#/###/"); // the 5
  CHECK(count(grid, NumberPixel::SIDE, 5, 7) > 0); // the 0
  CHECK(count(grid, NumberPixel::SIDE, 0, 1) == 0); // no hundreds
}

TEST(number_display_of_one_digit_has_nothing_white) {
  auto grid = renderNumber(9);
  CHECK(count(grid, NumberPixel::MIDDLE) == 0);
  CHECK(count(grid, NumberPixel::SIDE, 5, 7) > 0); // the 9 sits in the units slot
  CHECK(count(grid, NumberPixel::SIDE, 0, 4) == 0);
}

TEST(number_display_keeps_the_digits_in_fixed_slots_and_clamps) {
  // The tens digit never moves as the value changes.
  CHECK(middleDigit(renderNumber(65)) != middleDigit(renderNumber(75))); // different digits differ...
  CHECK(middleDigit(renderNumber(65)) == middleDigit(renderNumber(60)));          // ...and the same digit keeps its slot
  CHECK(middleDigit(renderNumber(65)) == middleDigit(renderNumber(165)));
  // Out of range values are clamped, not wrapped.
  CHECK(middleDigit(renderNumber(5000)) == middleDigit(renderNumber(999)));
  CHECK(count(renderNumber(-5), NumberPixel::MIDDLE) == 0);
  // Only the first and last rows of the grid are ever dark.
  auto grid = renderNumber(88);
  for (int x = 0; x < 8; x++) {
    CHECK(grid[0][static_cast<size_t>(x)] == NumberPixel::OFF);
    CHECK(grid[6][static_cast<size_t>(x)] == NumberPixel::OFF);
    CHECK(grid[7][static_cast<size_t>(x)] == NumberPixel::OFF);
  }
}

TEST(drum_rack_is_a_4x4_block_of_distinct_gm_sounds_in_the_bottom_left) {
  std::set<int> seen;
  for (int y = 0; y < 8; y++) {
    for (int x = 0; x < 8; x++) {
      auto note = drumPadNoteForPad(x, y);
      if (x < 4 && y < 4) {
        CHECK(note >= 27 && note <= 82);
        CHECK(percussionFamilyForNote(note) != PercussionFamily::UNUSED);
        CHECK(seen.insert(note).second);
      } else {
        CHECK(note == -1);
      }
    }
  }
  CHECK(seen.size() == 16);
  // Notes 36-51 in order, left to right then bottom to top.
  for (int y = 0; y < 4; y++) {
    for (int x = 0; x < 4; x++) CHECK(drumPadNoteForPad(x, y) == 36 + x + 4 * y);
  }
  CHECK(drumPadNoteForPad(-1, 0) == -1);
}

TEST(step_rows_cover_the_top_half_left_to_right_then_bottom_to_top) {
  for (int y = 0; y < kPlayRows; y++) CHECK(stepForPad(3, y) == -1);
  CHECK(stepForPad(0, kPlayRows) == 0);
  CHECK(stepForPad(7, kPlayRows) == 7);
  CHECK(stepForPad(0, kPlayRows + 1) == 8);
  CHECK(stepForPad(7, 7) == kStepsPerView - 1);
  CHECK(stepForPad(8, 5) == -1);
}

TEST(send_dial_points_apart_for_every_fader_row) {
  // Row 0 is its first press (-42 dB), row r >= 1 is -36 dB plus 6 dB per row above the first.
  float previous = -1.0f;
  for (int row = 0; row < 8; row++) {
    float db = row == 0 ? -42.0f : -36.0f + 6.0f * static_cast<float>(row - 1);
    float fraction = sendDbToFraction(db);
    CHECK(fraction > previous);
    previous = fraction;
  }
  CHECK_NEAR(sendDbToFraction(0.0f), 1.0f, 1e-6);
}

// ---- The 53-EDO lattice ----

TEST(lattice_tiers_count_the_notes_of_each_step_of_the_scale) {
  for (bool utonal : {false, true}) {
    map<int, int> count;
    for (int pc = 0; pc < 53; pc++) count[latticeTier(pc, utonal)]++;
    CHECK(count[1] == 1); // the tonic
    CHECK(count[2] == 2); // the fourth and the fifth
    CHECK(count[3] == 4); // the rest of the core
    CHECK(count[4] == 10); // the other notes of the scale
    CHECK(count[0] == 53 - 17); // a borrowed-only note is no note of the scale
  }
  // Otonal C: D♯ E A A♯↑ are the core; utonal C: E𝄫 E♭ A♭ B𝄫.
  for (int pc : {12, 17, 39, 43}) CHECK(latticeTier(pc, false) == 3);
  for (int pc : {10, 14, 36, 41}) CHECK(latticeTier(pc, true) == 3);
  CHECK(latticeTier(22, false) == 2 && latticeTier(31, false) == 2);
}

TEST(lattice_notes_cover_the_whole_gamut_and_name_their_side) {
  for (bool utonal : {false, true}) {
    int count[4] = {0, 0, 0, 0};
    for (int pc = 0; pc < 53; pc++) count[static_cast<int>(latticeNote(pc, utonal).side)]++;
    // The exactly shared notes only: two ratios on one step are the song's own side.
    CHECK(count[static_cast<int>(LatticeSide::BOTH)] == 7);
    CHECK(count[static_cast<int>(LatticeSide::NONE)] == 53 - 25);
    for (int pc : {5, 48}) CHECK(latticeNote(pc, utonal).side == (utonal ? LatticeSide::UTONAL : LatticeSide::OTONAL));
  }
  // Otonal C: E (5/4) is otonal and E♭ (6/5) utonal, whichever scale the song is in.
  for (bool utonal : {false, true}) {
    CHECK(latticeNote(17, utonal).side == LatticeSide::OTONAL);
    CHECK(latticeNote(14, utonal).side == LatticeSide::UTONAL);
  }
}

// One geometry for every scale: 4 steps right, 9 up, the tonic on the fourth pad of the second row. Notes a 9/8 apart are one
// above the other.
TEST(lattice_puts_every_note_of_the_gamut_between_the_tonic_and_its_octave) {
  CHECK(noteForPad(kGamutLattice, 3, 1, 1000) == 1000);
  std::map<int, std::pair<int, int>> pads; // steps above the tonic, within the octave
  for (int y = 0; y < 8; y++) {
    for (int x = 0; x < 8; x++) {
      const int step = noteForPad(kGamutLattice, x, y, 0);
      CHECK(step == 4 * (x - 3) + 9 * (y - 1));
      if (step >= 0 && step <= 53) CHECK(pads.emplace(step, std::pair(x, y)).second);
    }
  }
  std::set<int> gamut_steps;
  for (const auto & note : gamut::kExtendedDiamond) {
    gamut_steps.insert(note.ratio.steps(53));
    CHECK(pads.contains(note.ratio.steps(53)));
  }
  CHECK(gamut_steps.size() == 25);       // 27 ratios, two pairs of them on one step
  CHECK(pads.at(53) == std::pair(5, 6)); // the tonic's octave
  for (auto [low, high] : std::vector<std::pair<Ratio, Ratio>>{{{1, 1}, {9, 8}}, {{4, 3}, {3, 2}}, {{5, 3}, {15, 8}}}) {
    const auto from = pads.at(low.steps(53)), to = pads.at(high.steps(53));
    CHECK(from.first == to.first && from.second + 1 == to.second);
  }
}

// The scale of the song says which notes of the lattice are its own, not where they are.
TEST(lattice_notes_say_which_are_the_songs_own) {
  for (bool utonal : {false, true}) {
    int native = 0;
    for (int pc = 0; pc < 53; pc++) {
      const auto note = latticeNote(pc, utonal);
      native += note.native;
      CHECK(note.native == (latticeTier(pc, utonal) > 0));
      if (note.side == LatticeSide::BOTH) CHECK(note.native);
      if (note.side == LatticeSide::OTONAL) CHECK(note.native == !utonal);
      if (note.side == LatticeSide::UTONAL) CHECK(note.native == utonal);
    }
    CHECK(native == 17);
  }
}
