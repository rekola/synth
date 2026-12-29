#include "TestFramework.h"

#include "../src/model/Chords.h"
#include "../src/model/Note.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace chords;
using namespace ratio_literals;

namespace {

constexpr auto H = Direction::UPWARD, S = Direction::DOWNWARD;

// The chords of each degree of the otonal scale both ways: the fifth, the third, the seventh and the ninth as far as the otonal side
// has them, and the preferred one. The utonal table is this one's mirror.
struct Anchor {
  Ratio root;
  Direction direction;
  std::vector<Ratio> harmonic, subharmonic;

  const std::vector<Ratio> & preferred() const { return direction == H ? harmonic : subharmonic; }
};

const std::vector<Anchor> kOtonal = {
    {1 / 1_r, H, {3 / 2_r, 5 / 4_r, 7 / 4_r, 9 / 8_r}, {4 / 3_r}},                                              // C
    {15 / 14_r, H, {45 / 28_r, 75 / 56_r, 15 / 8_r}, {}},                                                       // D♭↓
    {9 / 8_r, S, {27 / 16_r, 45 / 32_r, 63 / 32_r}, {3 / 2_r, 9 / 5_r, 9 / 7_r, 1 / 1_r}},                      // D
    {7 / 6_r, H, {7 / 4_r, 35 / 24_r, 49 / 48_r, 21 / 16_r}, {}},                                               // D♯
    {49 / 40_r, S, {147 / 80_r, 49 / 32_r, 343 / 320_r}, {49 / 30_r, 49 / 25_r, 7 / 5_r, 49 / 45_r}},           // D𝄪
    {5 / 4_r, H, {15 / 8_r, 25 / 16_r, 35 / 32_r, 45 / 32_r}, {5 / 3_r, 1 / 1_r}},                              // E
    {21 / 16_r, S, {63 / 32_r, 105 / 64_r, 147 / 128_r}, {7 / 4_r, 21 / 20_r, 3 / 2_r, 7 / 6_r}},               // F↓
    {4 / 3_r, H, {1 / 1_r, 5 / 3_r, 7 / 6_r, 3 / 2_r}, {}},                                                     // F
    {7 / 5_r, H, {21 / 20_r, 7 / 4_r, 49 / 40_r, 63 / 40_r}, {}},                                               // F♯↑
    {35 / 24_r, S, {35 / 32_r, 175 / 96_r, 245 / 192_r, 105 / 64_r}, {35 / 18_r, 7 / 6_r, 5 / 3_r, 35 / 27_r}}, // F𝄪
    {3 / 2_r, H, {9 / 8_r, 15 / 8_r, 21 / 16_r, 27 / 16_r}, {1 / 1_r}},                                         // G
    {49 / 30_r, H, {49 / 40_r, 49 / 48_r, 343 / 240_r, 147 / 80_r}, {49 / 45_r}},                               // G𝄪
    {5 / 3_r, H, {5 / 4_r, 25 / 24_r, 35 / 24_r, 15 / 8_r}, {}},                                                // A
    {7 / 4_r, H, {21 / 16_r, 35 / 32_r, 49 / 32_r, 63 / 32_r}, {7 / 6_r, 7 / 5_r, 1 / 1_r}},                    // A♯↑
    {9 / 5_r, H, {27 / 20_r, 9 / 8_r, 63 / 40_r}, {}},                                                          // B♭
    {15 / 8_r, S, {45 / 32_r, 75 / 64_r, 105 / 64_r}, {5 / 4_r, 3 / 2_r, 15 / 14_r, 5 / 3_r}},                  // B
};

std::vector<Anchor> tableOf(Scale scale) {
  auto out = kOtonal;
  if (scale == Scale::OTONAL) return out;
  for (auto & row : out) {
    row.root = row.root.mirror();
    row.direction = row.direction == H ? S : H;
    std::swap(row.harmonic, row.subharmonic);
    for (auto * members : {&row.harmonic, &row.subharmonic}) {
      for (auto & note : *members) note = note.mirror();
    }
  }
  return out;
}

Ratio ratioOf(std::size_t index) { return gamut::kExtendedDiamond[index].ratio; }

std::size_t indexOf(Ratio ratio) {
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (ratioOf(i) == ratio) return i;
  }
  CHECK(false);
  return 0;
}

std::vector<Ratio> membersOf(const AnchoredChord & chord) {
  std::vector<Ratio> out;
  for (std::size_t i = 1; i < chord.notes.size(); i++) out.push_back(ratioOf(chord.notes[i]));
  return out;
}

bool inGamut(Ratio ratio) {
  return std::any_of(gamut::kExtendedDiamond.begin(), gamut::kExtendedDiamond.end(), [&](auto & note) { return note.ratio == ratio.reduced(); });
}

// Whether the ratio is on the scale's harmonic side, as a degree or a supporting note.
bool native(Scale scale, Ratio ratio) {
  auto just = justScale(scale);
  return just && just->isNative(gamut::kExtendedDiamond[indexOf(ratio)]);
}

constexpr auto kBothScales = {Scale::OTONAL, Scale::UTONAL};

} // namespace

TEST(the_chords_of_every_root_are_the_table_of_both_scales) {
  for (auto scale : kBothScales) {
    const auto table = tableOf(scale);
    CHECK(table.size() == 16 && scaleGamutIndices(scale).size() == 16);
    for (auto & row : table) {
      const auto root = indexOf(row.root);
      CHECK(isRoot(scale, root));
      const auto chords = anchoredChords(scale, root);
      CHECK(chords.size() == static_cast<std::size_t>(!row.harmonic.empty()) + static_cast<std::size_t>(!row.subharmonic.empty()));
      if (chords.empty()) continue;
      CHECK(chords[0].direction == row.direction);
      for (auto & chord : chords) {
        CHECK(ratioOf(chord.notes[0]) == row.root);
        // The ninth takes no part in the chord, and the table has it only over a seventh.
        const auto & all = chord.direction == H ? row.harmonic : row.subharmonic;
        CHECK(membersOf(chord) == std::vector<Ratio>(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(all.size(), 3))));
        const auto ninth = (chord.direction == H ? row.root * Ratio{9, 4} : row.root / Ratio{9, 4}).reduced();
        CHECK((all.size() == 4) == (chord.notes.size() == 4 && inGamut(ninth) && native(scale, ninth)));
        if (all.size() == 4) CHECK(all[3] == ninth);
      }
    }
  }
}

// What the tables hold, from the intervals alone: a chord ends before the first member its side lacks.
TEST(anchored_chords_are_cumulative_exact_intervals_of_one_side) {
  const std::vector<Ratio> intervals = {3 / 2_r, 5 / 4_r, 7 / 4_r};
  for (auto scale : kBothScales) {
    for (auto root : scaleGamutIndices(scale)) {
      std::set<Direction> built;
      const auto at = [&](Direction direction, Ratio interval) { return (direction == H ? ratioOf(root) * interval : ratioOf(root) / interval).reduced(); };
      for (auto & chord : anchoredChords(scale, root)) {
        built.insert(chord.direction);
        CHECK(chord.notes.size() >= 2 && chord.notes.size() <= 4);
        for (std::size_t i = 1; i < chord.notes.size(); i++) {
          CHECK(at(chord.direction, intervals[i - 1]) == ratioOf(chord.notes[i]));
          CHECK(native(scale, ratioOf(chord.notes[i])));
        }
        if (chord.notes.size() == 4) continue;
        const auto missing = at(chord.direction, intervals[chord.notes.size() - 1]);
        CHECK(!inGamut(missing) || !native(scale, missing));
      }
      for (auto direction : {H, S}) {
        const auto fifth = at(direction, 3 / 2_r);
        CHECK(built.count(direction) == static_cast<std::size_t>(inGamut(fifth) && native(scale, fifth)));
      }
    }
  }
}

TEST(the_chords_have_the_same_coverage_in_both_scales) {
  for (auto scale : kBothScales) {
    const auto named_for = scale == Scale::OTONAL ? H : S;
    int preferred_sevenths = 0, own_direction = 0, own_sevenths = 0, other_sevenths = 0, ninths = 0;
    for (auto & row : tableOf(scale)) {
      const auto chords = anchoredChords(scale, indexOf(row.root));
      CHECK(!chords.empty());
      if (chords.empty()) continue;
      preferred_sevenths += chords[0].notes.size() == 4;
      own_direction += chords[0].direction == named_for;
      ninths += row.preferred().size() == 4;
      for (auto & chord : chords) {
        if (chord.notes.size() == 4) (chord.direction == named_for ? own_sevenths : other_sevenths)++;
      }
    }
    CHECK(preferred_sevenths == 16 && ninths == 14);
    CHECK(own_direction == 11);
    CHECK(own_sevenths == 16 && other_sevenths == 6);
  }
}

// The preferred direction is the one with more notes, then the one whose notes are all in the reference diamond, then the one the
// scale is named for.
TEST(anchored_chords_prefer_the_larger_then_the_one_of_the_reference_diamond) {
  int by_size = 0, by_reference = 0, by_scale = 0;
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto root : scaleGamutIndices(scale)) {
      auto chords = anchoredChords(scale, root);
      if (chords.size() < 2) continue;
      const auto within = [](const AnchoredChord & chord) { return std::all_of(chord.notes.begin(), chord.notes.end(), [](std::size_t note) { return gamut::kExtendedDiamond[note].reference; }); };
      CHECK(chords[0].notes.size() >= chords[1].notes.size());
      if (chords[0].notes.size() != chords[1].notes.size()) {
        by_size++;
        continue;
      }
      CHECK(within(chords[0]) >= within(chords[1]));
      if (within(chords[0]) != within(chords[1])) {
        by_reference++;
        continue;
      }
      by_scale++;
      CHECK(chords[0].direction == (scale == Scale::UTONAL ? S : H));
    }
    if (scale == Scale::DIAMOND) continue;
    const auto named_for = scale == Scale::OTONAL ? H : S;
    for (auto ratio : gamut::core(scale == Scale::OTONAL ? GamutSide::OTONAL : GamutSide::UTONAL)) CHECK(anchoredChords(scale, indexOf(ratio))[0].direction == named_for);
    CHECK(anchoredChords(scale, indexOf(scale == Scale::OTONAL ? 7 / 5_r : 10 / 7_r))[0].direction == named_for);
  }
  CHECK(by_size > 0 && by_reference > 0 && by_scale > 0);
}

// The gamut's other notes are for chords: G's harmonic seventh in otonal has 21/16, which is a root, and D♯'s has 49/48, which is not.
TEST(a_supporting_note_is_in_chords_and_is_no_root) {
  for (auto scale : kBothScales) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    int supporting = 0;
    std::set<std::size_t> used; // third-order notes in the scale's own chords
    for (auto root : scaleGamutIndices(scale)) {
      for (auto & chord : anchoredChords(scale, root)) {
        for (auto note : chord.notes) {
          if (!gamut::kExtendedDiamond[note].reference) used.insert(note);
        }
      }
    }
    CHECK(!used.empty());
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (gamut::kExtendedDiamond[i].degree) continue;
      supporting++;
      CHECK(!isRoot(scale, i) && anchoredChords(scale, i).empty());
      const int value = 5 * 53 + chords.stepOf(i);
      // Played by a chord key at each register it is one note, with no closing note.
      for (int width : {kTenorWidth, kAltoWidth}) {
        const auto levels = chordLevels(chords, std::nullopt, value, width, {{value, i}});
        CHECK(std::count_if(levels.upper.begin(), levels.upper.end(), [](auto & column) { return column.has_value(); }) == 1);
      }
      const auto tenor = bassTenor(chords, value, {{value, i}});
      CHECK(tenor.columns.size() == 2 && tenor.columns[0] && !tenor.columns[1] && !tenor.closing);
      const auto offered = complete(chords, {value}, 4, {{value, i}});
      for (auto & chord : offered.chords) CHECK(!chord.preferred && !chord.anchored);
    }
    CHECK(supporting == 147 - 29);
  }
}

// No chord mixes the sides: the keys', the palette's and the library's are each of one collection, which the name says where it is not
// the song's.
TEST(no_chord_has_notes_of_both_sides) {
  for (auto scale : kBothScales) {
    const auto other = scale == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL;
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      const auto home = native(scale, ratioOf(i)) ? scale : other;
      const int value = 5 * 53 + chords.stepOf(i);
      for (int size : {2, 3, 4, 5, 6}) {
        for (auto & chord : complete(chords, {value}, size, {{value, i}}).chords) {
          for (auto note : chord.whole) CHECK(native(home, ratioOf(note)));
          CHECK((chord.name.find("(" + to_string(other) + ")") != std::string::npos) == (home == other));
        }
      }
    }
  }
}

// A root of the other scale has that scale's chords, whichever is the song's; the song's own roots have the song's.
TEST(every_root_of_the_gamut_has_the_chords_of_its_scale) {
  for (auto scale : kBothScales) {
    const auto other = scale == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL;
    const ScaleChords chords(scale, Tuning::EDO53, 0), others(other, Tuning::EDO53, 0);
    int others_roots = 0;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      CHECK(chords.offers(i));
      if (!gamut::kExtendedDiamond[i].degree) continue;
      CHECK(scaleOfRoot(scale, i) == (chords.contains(i) ? scale : other));
      const auto anchored = anchoredChords(scale, i);
      CHECK(!anchored.empty()); // a Tenor at the least
      if (chords.contains(i)) continue;
      others_roots++;
      const auto native_chords = anchoredChords(other, i);
      CHECK(anchored.size() == native_chords.size());
      for (std::size_t n = 0; n < std::min(anchored.size(), native_chords.size()); n++) CHECK(anchored[n].notes == native_chords[n].notes && anchored[n].direction == native_chords[n].direction);
      // Played as a chord key would, with the pad's ratio: the same notes in both songs, the name saying whose the root is.
      const int value = 5 * 53 + chords.stepOf(i);
      const auto played = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, i}});
      const auto at_home = chordLevels(others, std::nullopt, value, kAltoWidth, {{value, i}});
      CHECK(played.status == at_home.status);
      CHECK(played.upper.size() == at_home.upper.size());
      for (std::size_t n = 0; n < std::min(played.upper.size(), at_home.upper.size()); n++) {
        const auto & here = played.upper[n];
        const auto & there = at_home.upper[n];
        CHECK(here.has_value() == there.has_value());
        if (here && there) CHECK(here->value == there->value && here->ratio == there->ratio);
      }
      if (played.status == Status::OK) CHECK(played.chord.name.find("(" + to_string(other) + ")") != std::string::npos);
      const auto tenor = bassTenor(chords, value, {{value, i}});
      CHECK(tenor.columns.size() == 2 && tenor.columns[1].has_value());
    }
    CHECK(others_roots == 13);
  }
}

// A chord that ends at the fifth is a Tenor: an Alto's size offers it nowhere, only the note's other direction and the library.
TEST(a_power_chord_is_offered_as_a_tenor_only) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (!chords.offers(i)) continue;
      const int value = 5 * 53 + chords.stepOf(i);
      for (int size : {3, 4, 5, 6}) {
        const auto result = complete(chords, {value}, size, {{value, i}});
        for (auto & chord : result.chords) CHECK(chord.notes.size() >= 3);
      }
      const auto anchored = anchoredChords(scale, i);
      const auto tenors = complete(chords, {value}, kTenorColumns, {{value, i}});
      CHECK(static_cast<std::size_t>(std::count_if(tenors.chords.begin(), tenors.chords.end(), [](const Completion & c) { return c.anchored; })) == anchored.size());
      if (!anchored.empty()) CHECK(!tenors.chords.empty() && tenors.chords[0].preferred && tenors.chords[0].notes.size() == 2);
    }
  }
  // The diamond's D♯: its third, 35/24, is no note of the scale.
  const ScaleChords chords(Scale::DIAMOND, Tuning::EDO53, 0);
  const auto root = indexOf(7 / 6_r);
  const int value = 5 * 53 + chords.stepOf(root);
  CHECK(complete(chords, {value}, 2, {{value, root}}).chords.front().name == "D♯ harmonic fifth");
  const auto alto = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}});
  CHECK(alto.status == Status::NO_CHORD);
  CHECK(alto.message.find("Tenor") != std::string::npos);
  const auto & anchor = alto.upper[0];
  CHECK(anchor && anchor->value == value);
  for (std::size_t i = alto.from + 1; i < alto.to; i++) CHECK(!alto.upper[i]);
}

// The diamond has the same construction over its own thirteen notes.
TEST(the_diamond_anchors_chords_of_its_own_notes_only) {
  int sevenths = 0;
  for (auto root : scaleGamutIndices(Scale::DIAMOND)) {
    for (auto & chord : anchoredChords(Scale::DIAMOND, root)) {
      sevenths += chord.notes.size() == 4;
      for (auto note : chord.notes) CHECK(native(Scale::DIAMOND, ratioOf(note)));
    }
  }
  CHECK(sevenths == 8);
}

// D𝄪's third, 49/25, and A♭↑'s, 50/49, lie on keys with several other ratios. A chord has the exact note, and its correction, as it is
// written, tells it from the others.
TEST(the_reciprocal_pair_shares_its_keys_and_keeps_its_ratio) {
  for (auto scale : kBothScales) {
    const bool otonal = scale == Scale::OTONAL;
    const auto root = indexOf(otonal ? 49 / 40_r : 80 / 49_r);
    const auto third = otonal ? 49 / 25_r : 50 / 49_r;
    std::set<std::string> written;
    std::size_t on_the_key = 0;
    for (auto & note : gamut::kExtendedDiamond) {
      if (note.ratio.steps(53) != third.steps(53)) continue;
      on_the_key++;
      Note cell(5 * 53, 100);
      cell.setTuningCorrection(note.ratio.correctionCents(53));
      written.insert(std::string(cell.getFx()));
    }
    CHECK(on_the_key > 2 && written.size() == on_the_key);
    for (int key : {0, 9, 31}) {
      const ScaleChords chords(scale, Tuning::EDO53, key);
      const int value = 5 * 53 + key + chords.stepOf(root);
      const auto alto = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}});
      CHECK(alto.status == Status::OK);
      CHECK(alto.chord.name.find(otonal ? "D𝄪 subharmonic seventh" : "A♭↑ harmonic seventh") != std::string::npos || key != 0);
      CHECK(std::any_of(alto.upper.begin(), alto.upper.end(), [&](auto & c) { return c && ratioOf(c->ratio) == third; }));
      for (auto & column : alto.upper) CHECK(!column || native(scale, ratioOf(column->ratio)));
    }
  }
}

// A chord key gives its own preferred chord at each register: the Tenor is the Alto's root and fifth.
TEST(the_tenor_and_the_alto_of_a_key_are_one_structure) {
  for (auto scale : kBothScales) {
    for (auto tuning : {Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
      for (int key : {0, 9}) {
        const ScaleChords chords(scale, tuning, key);
        for (auto & row : tableOf(scale)) {
          const auto root = indexOf(row.root);
          const int value = 5 * chords.edo() + chords.stepOf(root) + key;
          const std::vector<Ratio> members(row.preferred().begin(), row.preferred().begin() + 3);
          const auto tenor = bassTenor(chords, value, {{value, root}});
          CHECK(tenor.columns.size() == 2);
          const auto second = tenor.columns.size() == 2 ? tenor.columns[1] : std::nullopt;
          CHECK(second && ratioOf(second->ratio) == members[0]);
          CHECK(tenor.downward == (row.direction == Direction::DOWNWARD));
          const auto alto = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}});
          CHECK(alto.status == Status::OK);
          CHECK(alto.chord.downward == tenor.downward);
          std::set<Ratio> sounding;
          for (std::size_t i = 0; i < static_cast<std::size_t>(kAltoColumns); i++) {
            const auto & note = alto.upper[i];
            if (!note) continue;
            sounding.insert(ratioOf(note->ratio));
            CHECK(chords.matches(note->value, note->ratio));
          }
          std::set<Ratio> expected(members.begin(), members.end());
          expected.insert(row.root);
          CHECK(sounding == expected);
        }
      }
    }
  }
}

// A single note offers its preferred chord first, then the other direction's, then the library's.
TEST(the_other_direction_is_offered_after_the_preferred_one) {
  for (auto scale : kBothScales) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    for (auto & row : tableOf(scale)) {
      const auto root = indexOf(row.root);
      const int value = 5 * 53 + chords.stepOf(root);
      const auto result = complete(chords, {value}, 4, {{value, root}});
      auto anchored = anchoredChords(scale, root);
      std::erase_if(anchored, [](const AnchoredChord & chord) { return chord.notes.size() < 3; }); // a Tenor is no Alto
      CHECK(result.status == Status::OK);
      for (std::size_t i = 0; i < anchored.size() && i < result.chords.size(); i++) {
        CHECK(result.chords[i].anchored);
        CHECK(result.chords[i].downward == (anchored[i].direction == Direction::DOWNWARD));
        auto notes = result.chords[i].ratios, expected = anchored[i].notes;
        std::sort(notes.begin(), notes.end());
        std::sort(expected.begin(), expected.end());
        CHECK(notes == expected);
      }
      for (std::size_t i = anchored.size(); i < result.chords.size(); i++) CHECK(!result.chords[i].anchored);
    }
  }
}

// Several ratios on one key of 53-EDO: a chord has the exact one, whichever the key's own is, and the correction as a cell holds it
// tells it from the others.
TEST(a_chord_has_the_exact_ratio_of_a_key_that_carries_several) {
  for (auto scale : kBothScales) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    int not_the_keys_own = 0, under_a_root = 0;
    for (auto root : scaleGamutIndices(scale)) {
      for (auto & chord : anchoredChords(scale, root)) {
        for (auto note : chord.notes) {
          const int value = 5 * 53 + chords.stepOf(note);
          CHECK(chords.noteAt(value, ratioOf(note).correctionCents(53)) == note);
          CHECK(chords.noteAt(value, Note::quantizeTuningCorrection(ratioOf(note).correctionCents(53))) == note);
          const auto own = chords.noteAt(value);
          if (own == note) continue;
          not_the_keys_own++;
          under_a_root += own && gamut::kExtendedDiamond[*own].degree;
        }
      }
    }
    CHECK(not_the_keys_own > 0 && under_a_root > 0);
  }
  // D♭↓'s fifth is 45/28, on the key of the utonal root 8/5.
  const ScaleChords chords(Scale::OTONAL, Tuning::EDO53, 0);
  CHECK((45 / 28_r).steps(53) == (8 / 5_r).steps(53));
  CHECK(chords.noteAt(5 * 53 + (8 / 5_r).steps(53)) == indexOf(8 / 5_r));
  CHECK(membersOf(anchoredChords(Scale::OTONAL, indexOf(15 / 14_r))[0])[0] == 45 / 28_r);
}
