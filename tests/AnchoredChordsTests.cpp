#include "TestFramework.h"

#include "../src/model/Chords.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace chords;
using namespace ratio_literals;

namespace {

// The chords a note of the otonal scale anchors: the fifth, third and seventh of each direction, as far as it goes, and the
// direction that is preferred. The utonal table is this one's mirror.
struct Anchor {
  Ratio root;
  std::vector<Ratio> harmonic, subharmonic;
  Direction preferred;
};

const std::vector<Anchor> kOtonal = {
    {1 / 1_r, {3 / 2_r, 5 / 4_r, 7 / 4_r}, {4 / 3_r, 8 / 5_r, 8 / 7_r}, Direction::UPWARD}, // C
    {21 / 20_r, {}, {7 / 5_r}, Direction::DOWNWARD}, // C♯↑
    {15 / 14_r, {}, {10 / 7_r, 12 / 7_r}, Direction::DOWNWARD}, // D♭↓
    {9 / 8_r, {}, {3 / 2_r, 9 / 5_r, 9 / 7_r}, Direction::DOWNWARD}, // D
    {7 / 6_r, {7 / 4_r}, {14 / 9_r, 28 / 15_r, 4 / 3_r}, Direction::DOWNWARD}, // D♯
    {5 / 4_r, {15 / 8_r}, {5 / 3_r, 1 / 1_r, 10 / 7_r}, Direction::DOWNWARD}, // E
    {9 / 7_r, {27 / 14_r}, {12 / 7_r}, Direction::UPWARD}, // F♭
    {4 / 3_r, {1 / 1_r, 5 / 3_r, 7 / 6_r}, {16 / 9_r, 16 / 15_r}, Direction::UPWARD}, // F
    {7 / 5_r, {21 / 20_r, 7 / 4_r}, {28 / 15_r}, Direction::UPWARD}, // F♯↑
    {10 / 7_r, {15 / 14_r}, {40 / 21_r, 8 / 7_r}, Direction::UPWARD}, // G♭↓
    {3 / 2_r, {9 / 8_r, 15 / 8_r}, {1 / 1_r, 6 / 5_r, 12 / 7_r}, Direction::UPWARD}, // G
    {14 / 9_r, {7 / 6_r}, {28 / 27_r}, Direction::UPWARD}, // G♯
    {5 / 3_r, {5 / 4_r}, {10 / 9_r, 4 / 3_r, 40 / 21_r}, Direction::DOWNWARD}, // A
    {7 / 4_r, {}, {7 / 6_r, 7 / 5_r, 1 / 1_r}, Direction::DOWNWARD}, // A♯↑
    {9 / 5_r, {}, {6 / 5_r}, Direction::DOWNWARD}, // B♭
    {15 / 8_r, {}, {5 / 4_r, 3 / 2_r, 15 / 14_r}, Direction::DOWNWARD}, // B
    {27 / 14_r, {}, {9 / 7_r}, Direction::DOWNWARD}, // B♯↓
};

std::vector<Anchor> tableOf(Scale scale) {
  auto out = kOtonal;
  if (scale == Scale::OTONAL) return out;
  for (auto & row : out) {
    row.root = row.root.mirror();
    for (auto * notes : {&row.harmonic, &row.subharmonic})
      for (auto & note : *notes) note = note.mirror();
    std::swap(row.harmonic, row.subharmonic);
    row.preferred = row.preferred == Direction::UPWARD ? Direction::DOWNWARD : Direction::UPWARD;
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

bool native(Scale scale, Ratio ratio) {
  auto just = justScale(scale);
  return just && just->contains(ratio);
}

constexpr auto kBothScales = {Scale::OTONAL, Scale::UTONAL};

} // namespace

TEST(anchored_chords_are_the_tables_of_both_scales) {
  for (auto scale : kBothScales) {
    const auto table = tableOf(scale);
    CHECK(table.size() == 17);
    for (auto & row : table) {
      auto chords = anchoredChords(scale, indexOf(row.root));
      const auto expected = (row.harmonic.empty() ? 0u : 1u) + (row.subharmonic.empty() ? 0u : 1u);
      CHECK(chords.size() == expected);
      if (chords.empty()) continue;
      CHECK(chords[0].direction == row.preferred);
      for (auto & chord : chords) {
        CHECK(ratioOf(chord.notes[0]) == row.root);
        CHECK(membersOf(chord) == (chord.direction == Direction::UPWARD ? row.harmonic : row.subharmonic));
      }
    }
  }
}

// What the tables hold, from the intervals alone.
TEST(anchored_chords_are_cumulative_exact_intervals_of_the_gamut) {
  const std::vector<Ratio> intervals = {3 / 2_r, 5 / 4_r, 7 / 4_r};
  for (auto scale : kBothScales) {
    for (auto root : scaleGamutIndices(scale)) {
      for (auto & chord : anchoredChords(scale, root)) {
        CHECK(chord.notes.size() >= 2 && chord.notes.size() <= 4);
        for (std::size_t i = 1; i < chord.notes.size(); i++) {
          const auto up = chord.direction == Direction::UPWARD;
          CHECK((up ? ratioOf(root) * intervals[i - 1] : ratioOf(root) / intervals[i - 1]).reduced() == ratioOf(chord.notes[i]));
        }
        if (chord.notes.size() == 4) continue;
        const auto next = intervals[chord.notes.size() - 1];
        const auto missing = (chord.direction == Direction::UPWARD ? ratioOf(root) * next : ratioOf(root) / next).reduced();
        CHECK(std::none_of(gamut::kExtendedDiamond.begin(), gamut::kExtendedDiamond.end(), [&](auto & note) { return note.ratio == missing; }));
      }
    }
  }
}

TEST(anchored_chords_have_the_same_coverage_in_both_scales) {
  for (auto scale : kBothScales) {
    std::map<std::size_t, int> preferred; // by the number of notes
    int tenors = 0, altos = 0, sevenths = 0, borrowing = 0, harmonic = 0;
    for (auto root : scaleGamutIndices(scale)) {
      auto chords = anchoredChords(scale, root);
      CHECK(!chords.empty()); // every root has a Tenor
      if (chords.empty()) continue;
      preferred[chords[0].notes.size()]++;
      harmonic += chords[0].direction == Direction::UPWARD;
      const auto members = membersOf(chords[0]);
      borrowing += std::any_of(members.begin(), members.end(), [&](Ratio r) { return !native(scale, r); });
      for (auto & chord : chords) {
        tenors++;
        altos += chord.notes.size() >= 3;
        sevenths += chord.notes.size() == 4;
      }
    }
    CHECK(preferred[4] == 8 && preferred[3] == 3 && preferred[2] == 6);
    CHECK(tenors == 27 && altos == 15 && sevenths == 10);
    CHECK(borrowing == 4);
    CHECK(harmonic == (scale == Scale::OTONAL ? 7 : 10));
  }
}

// The preferred direction is the one with more notes of the scale, then the one with more notes, then the scale's own.
TEST(anchored_chords_prefer_the_scales_own_notes) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto root : scaleGamutIndices(scale)) {
      auto chords = anchoredChords(scale, root);
      if (chords.size() < 2) continue;
      auto own = [&](const AnchoredChord & chord) {
        auto members = membersOf(chord);
        return std::count_if(members.begin(), members.end(), [&](Ratio r) { return native(scale, r); });
      };
      const auto rank = [&](const AnchoredChord & chord) { return std::pair(own(chord), chord.notes.size()); };
      CHECK(rank(chords[0]) >= rank(chords[1]));
      if (rank(chords[0]) == rank(chords[1])) CHECK(chords[0].direction == (scale == Scale::UTONAL ? Direction::DOWNWARD : Direction::UPWARD));
    }
  }
}

// A root of the other scale has that scale's chords, whichever is the song's; the song's own roots have the song's.
TEST(every_note_of_the_gamut_is_a_root_with_the_chords_of_its_scale) {
  for (auto scale : kBothScales) {
    const auto other = scale == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL;
    const ScaleChords chords(scale, Tuning::EDO53, 0), others(other, Tuning::EDO53, 0);
    int borrowed = 0;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      CHECK(chords.offers(i));
      CHECK(chords.isBorrowed(i) == !chords.contains(i));
      CHECK(scaleOfRoot(scale, i) == (chords.contains(i) ? scale : other));
      const auto anchored = anchoredChords(scale, i);
      CHECK(!anchored.empty()); // a Tenor at the least
      if (chords.contains(i)) continue;
      borrowed++;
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
    CHECK(borrowed == 10);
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
  // The otonal G♭↓: a harmonic power chord, and a subharmonic triad to choose.
  const ScaleChords chords(Scale::OTONAL, Tuning::EDO53, 0);
  const auto root = indexOf(10 / 7_r);
  const int value = 5 * 53 + chords.stepOf(root);
  CHECK(complete(chords, {value}, 2, {{value, root}}).chords.front().name == "G♭↓ harmonic fifth");
  const auto alto = complete(chords, {value}, 4, {{value, root}});
  CHECK(!alto.chords.empty() && alto.chords[0].name == "G♭↓ subharmonic triad (borrowed)" && !alto.chords[0].preferred);
  CHECK(chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}}).status == Status::NO_CHORD);
}

// The diamond has the same construction over its own thirteen notes, and borrows none.
TEST(the_diamond_anchors_chords_of_its_own_notes_only) {
  int sevenths = 0;
  for (auto root : scaleGamutIndices(Scale::DIAMOND)) {
    for (auto & chord : anchoredChords(Scale::DIAMOND, root)) {
      sevenths += chord.notes.size() == 4;
      for (auto note : chord.notes) CHECK(native(Scale::DIAMOND, ratioOf(note)));
    }
  }
  CHECK(sevenths == 8);
  const ScaleChords chords(Scale::DIAMOND, Tuning::EDO53, 0);
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) CHECK(!chords.isBorrowed(i));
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
          const auto & members = row.preferred == Direction::UPWARD ? row.harmonic : row.subharmonic;
          const auto tenor = bassTenor(chords, value, {{value, root}});
          CHECK(tenor.columns.size() == 2);
          const auto second = tenor.columns.size() == 2 ? tenor.columns[1] : std::nullopt;
          CHECK(second && ratioOf(second->ratio) == members[0]);
          CHECK(tenor.downward == (row.preferred == Direction::DOWNWARD));
          const auto alto = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}});
          if (members.size() < 2) {
            // Its chord ends at the Tenor: the key's note alone, and the status says why.
            CHECK(alto.status == Status::NO_CHORD);
            CHECK(alto.message.find("Tenor") != std::string::npos);
            const auto & anchor = alto.upper[0];
            CHECK(anchor && anchor->value == value);
            for (std::size_t i = alto.from + 1; i < alto.to; i++) CHECK(!alto.upper[i]);
            continue;
          }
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
        const bool borrows = std::any_of(expected.begin(), expected.end(), [&](std::size_t n) { return chords.isBorrowed(n); });
        CHECK(result.chords[i].borrowed == borrows);
        CHECK((result.chords[i].name.find("(borrowed)") != std::string::npos) == borrows);
      }
      for (std::size_t i = anchored.size(); i < result.chords.size(); i++) CHECK(!result.chords[i].anchored);
    }
  }
}

// Two ratios on one key of 53-EDO: a chord has the exact one, whichever the key's own is, and the correction tells them apart.
TEST(a_chord_has_the_exact_ratio_of_a_key_that_carries_two) {
  struct Case {
    Scale scale;
    Ratio root;
    Direction direction;
    Ratio member;
    int step;
  };
  for (auto & c : {
           Case{Scale::OTONAL, 7 / 6_r, Direction::DOWNWARD, 28 / 15_r, 48}, // D♯'s third, not 15/8
           Case{Scale::OTONAL, 7 / 5_r, Direction::DOWNWARD, 28 / 15_r, 48}, // F♯↑'s other fifth
           Case{Scale::OTONAL, 4 / 3_r, Direction::DOWNWARD, 16 / 15_r, 5},  // not 15/14
           Case{Scale::UTONAL, 12 / 7_r, Direction::UPWARD, 15 / 14_r, 5},   // B𝄫's third, not 16/15
           Case{Scale::UTONAL, 10 / 7_r, Direction::UPWARD, 15 / 14_r, 5},
           Case{Scale::UTONAL, 3 / 2_r, Direction::UPWARD, 15 / 8_r, 48}}) {
    const ScaleChords chords(c.scale, Tuning::EDO53, 0);
    const auto member = indexOf(c.member);
    CHECK(chords.isBorrowed(member));
    CHECK(chords.stepOf(member) == c.step);
    // The key by itself is the scale's own note; the correction names the other.
    CHECK(chords.noteAt(5 * 53 + c.step) != member);
    CHECK(chords.contains(chords.noteAt(5 * 53 + c.step).value_or(member)));
    CHECK(chords.noteAt(5 * 53 + c.step, c.member.correctionCents(53)) == member);
    CHECK(chords.noteAt(5 * 53 + c.step, std::round(c.member.correctionCents(53) * 16.0) / 16.0) == member); // as a cell holds it
    bool found = false;
    for (auto & chord : anchoredChords(c.scale, indexOf(c.root))) {
      if (chord.direction == c.direction) found = std::find(chord.notes.begin(), chord.notes.end(), member) != chord.notes.end();
    }
    CHECK(found);
  }
}
