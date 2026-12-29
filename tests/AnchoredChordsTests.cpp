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

// The preferred chord of each degree of the otonal scale: its direction, its fifth, third and seventh as far as it goes, and the
// ninth above it that the gamut has. The utonal table is this one's mirror.
struct Anchor {
  Ratio root;
  Direction direction;
  std::vector<Ratio> members;
  std::optional<Ratio> ninth;
};

constexpr auto H = Direction::UPWARD, S = Direction::DOWNWARD;
const std::vector<Anchor> kOtonal = {
    {1 / 1_r, H, {3 / 2_r, 5 / 4_r, 7 / 4_r}, 9 / 8_r},            // C
    {15 / 14_r, S, {10 / 7_r, 12 / 7_r, 60 / 49_r}, 40 / 21_r},    // D♭↓
    {9 / 8_r, S, {3 / 2_r, 9 / 5_r, 9 / 7_r}, 1 / 1_r},            // D
    {7 / 6_r, H, {7 / 4_r, 35 / 24_r, 49 / 48_r}, 21 / 16_r},      // D♯
    {49 / 40_r, S, {49 / 30_r, 49 / 25_r, 7 / 5_r}, std::nullopt}, // D𝄪
    {5 / 4_r, H, {15 / 8_r, 25 / 16_r, 35 / 32_r}, std::nullopt},  // E
    {21 / 16_r, S, {7 / 4_r, 21 / 20_r, 3 / 2_r}, 7 / 6_r},        // F↓
    {4 / 3_r, H, {1 / 1_r, 5 / 3_r, 7 / 6_r}, 3 / 2_r},            // F
    {27 / 20_r, S, {9 / 5_r, 27 / 25_r, 54 / 35_r}, 6 / 5_r},      // F↑
    {7 / 5_r, H, {21 / 20_r, 7 / 4_r, 49 / 40_r}, std::nullopt},   // F♯↑
    {35 / 24_r, S, {35 / 18_r, 7 / 6_r, 5 / 3_r}, 35 / 27_r},      // F𝄪
    {3 / 2_r, H, {9 / 8_r, 15 / 8_r, 21 / 16_r}, 27 / 16_r},       // G
    {49 / 30_r, H, {49 / 40_r, 49 / 48_r}, std::nullopt},          // G𝄪
    {5 / 3_r, H, {5 / 4_r, 25 / 24_r, 35 / 24_r}, 15 / 8_r},       // A
    {7 / 4_r, H, {21 / 16_r, 35 / 32_r, 49 / 32_r}, std::nullopt}, // A♯↑
    {9 / 5_r, H, {27 / 20_r, 9 / 8_r}, std::nullopt},              // B♭
    {15 / 8_r, S, {5 / 4_r, 3 / 2_r, 15 / 14_r}, 5 / 3_r},         // B
};

std::vector<Anchor> tableOf(Scale scale) {
  auto out = kOtonal;
  if (scale == Scale::OTONAL) return out;
  for (auto & row : out) {
    row.root = row.root.mirror();
    row.direction = row.direction == H ? S : H;
    for (auto & note : row.members) note = note.mirror();
    if (row.ninth) row.ninth = row.ninth->mirror();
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

TEST(the_preferred_chords_are_the_table_of_both_scales) {
  for (auto scale : kBothScales) {
    const auto table = tableOf(scale);
    CHECK(table.size() == 17);
    for (auto & row : table) {
      auto chords = anchoredChords(scale, indexOf(row.root));
      CHECK(!chords.empty());
      if (chords.empty()) continue;
      CHECK(chords[0].direction == row.direction);
      CHECK(ratioOf(chords[0].notes[0]) == row.root);
      CHECK(membersOf(chords[0]) == row.members);
      // The ninth takes no part in the chord, and is there only over a seventh.
      const auto ninth = (row.direction == H ? row.root * Ratio{9, 4} : row.root / Ratio{9, 4}).reduced();
      const bool complete_ninth = row.members.size() == 3 && inGamut(ninth);
      CHECK(complete_ninth == row.ninth.has_value());
      if (row.ninth) CHECK(ninth == *row.ninth);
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

TEST(the_preferred_chords_have_the_same_coverage_in_both_scales) {
  for (auto scale : kBothScales) {
    std::map<std::size_t, int> preferred; // by the number of notes
    std::set<Ratio> borrowing;
    int ninths = 0, native_ninths = 0;
    for (auto & row : tableOf(scale)) {
      const auto chords = anchoredChords(scale, indexOf(row.root));
      CHECK(!chords.empty()); // every root has a Tenor
      if (chords.empty()) continue;
      preferred[chords[0].notes.size()]++;
      auto members = membersOf(chords[0]);
      const auto borrows = [&] { return std::any_of(members.begin(), members.end(), [&](Ratio r) { return !native(scale, r); }); };
      if (borrows()) borrowing.insert(row.root);
      if (!row.ninth) continue;
      members.push_back(*row.ninth);
      ninths++;
      native_ninths += !borrows();
    }
    CHECK(preferred[2] == 0 && preferred[3] == 2 && preferred[4] == 15);
    CHECK(ninths == 11 && native_ninths == 9);
    CHECK(borrowing == (scale == Scale::OTONAL ? std::set<Ratio>{15 / 14_r, 27 / 20_r} : std::set<Ratio>{28 / 15_r, 40 / 27_r}));
  }
}

// The preferred direction is the one with more notes of the scale's side, then the one that borrows less, then the scale's own.
TEST(anchored_chords_prefer_the_scales_own_side) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto root : scaleGamutIndices(scale)) {
      auto chords = anchoredChords(scale, root);
      if (chords.size() < 2) continue;
      const auto rank = [&](const AnchoredChord & chord) {
        const auto members = membersOf(chord);
        const auto own = std::count_if(members.begin(), members.end(), [&](Ratio r) { return native(scale, r); });
        return std::pair(own, own - static_cast<std::ptrdiff_t>(members.size()));
      };
      CHECK(rank(chords[0]) >= rank(chords[1]));
      if (rank(chords[0]) == rank(chords[1])) CHECK(chords[0].direction == (scale == Scale::UTONAL ? S : H));
    }
    if (scale == Scale::DIAMOND) continue;
    const auto named_for = scale == Scale::OTONAL ? H : S;
    for (auto ratio : gamut::core(scale == Scale::OTONAL ? GamutSide::OTONAL : GamutSide::UTONAL)) CHECK(anchoredChords(scale, indexOf(ratio))[0].direction == named_for);
    CHECK(anchoredChords(scale, indexOf(scale == Scale::OTONAL ? 7 / 5_r : 10 / 7_r))[0].direction == named_for);
  }
}

// A note of the scale's own side that is no degree is not borrowed: G's harmonic seventh in otonal has 21/16, which is one, and
// D♯'s has 49/48, which is not.
TEST(a_supporting_note_is_native_to_a_chord_and_no_root) {
  for (auto scale : kBothScales) {
    const ScaleChords chords(scale, Tuning::EDO53, 0);
    int supporting = 0;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      CHECK(chords.isBorrowed(i) == !native(scale, ratioOf(i)));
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
    CHECK(supporting == 36);
  }
  const ScaleChords chords(Scale::OTONAL, Tuning::EDO53, 0);
  auto name = [&](Ratio ratio) {
    const auto root = indexOf(ratio);
    const int value = 5 * 53 + chords.stepOf(root);
    return chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}}).chord.name;
  };
  CHECK(name(7 / 6_r) == "D♯ harmonic seventh");
  CHECK(name(27 / 20_r) == "F↑ subharmonic seventh (borrowed)");
}

// A root of the other scale has that scale's chords, whichever is the song's; the song's own roots have the song's.
TEST(every_root_of_the_gamut_has_the_chords_of_its_scale) {
  for (auto scale : kBothScales) {
    const auto other = scale == Scale::OTONAL ? Scale::UTONAL : Scale::OTONAL;
    const ScaleChords chords(scale, Tuning::EDO53, 0), others(other, Tuning::EDO53, 0);
    int borrowed = 0;
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      CHECK(chords.offers(i));
      if (!gamut::kExtendedDiamond[i].degree) continue;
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
    CHECK(borrowed == 14);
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

// 50/49 is on the 53-EDO key of 49/48 and 36/35, and 49/25 on that of 96/49 and 35/18. The key alone gives what it gave without them;
// a chord has the exact note, whose correction tells it from the others.
TEST(the_reciprocal_pair_shares_its_keys_and_keeps_its_ratio) {
  const std::vector<std::pair<std::vector<Ratio>, Ratio>> keys = {{{50 / 49_r, 49 / 48_r, 36 / 35_r}, 50 / 49_r}, {{49 / 25_r, 96 / 49_r, 35 / 18_r}, 49 / 25_r}};
  const std::vector<int> steps = {2, 51};
  for (std::size_t k = 0; k < keys.size(); k++) {
    std::vector<Ratio> on;
    for (auto & note : gamut::kExtendedDiamond) {
      if (note.ratio.steps(53) == steps[k]) on.push_back(note.ratio);
    }
    auto expected = keys[k].first;
    std::sort(on.begin(), on.end());
    std::sort(expected.begin(), expected.end());
    CHECK(on == expected);
  }
  for (auto scale : kBothScales) {
    const bool otonal = scale == Scale::OTONAL;
    const auto root = indexOf(otonal ? 49 / 40_r : 80 / 49_r);
    const auto third = otonal ? 49 / 25_r : 50 / 49_r;
    for (int key : {0, 9, 31}) {
      const ScaleChords chords(scale, Tuning::EDO53, key);
      const auto by_key = [&](Ratio ratio) { return chords.noteAt(5 * 53 + key + ratio.steps(53)); };
      CHECK(by_key(50 / 49_r) == indexOf(otonal ? 49 / 48_r : 36 / 35_r));
      CHECK(by_key(49 / 25_r) == indexOf(otonal ? 35 / 18_r : 96 / 49_r));
      const int value = 5 * 53 + key + chords.stepOf(root);
      const auto alto = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, root}});
      CHECK(alto.status == Status::OK);
      CHECK(alto.chord.name.find(otonal ? "D𝄪 subharmonic seventh" : "A♭↑ harmonic seventh") != std::string::npos || key != 0);
      CHECK(std::any_of(alto.upper.begin(), alto.upper.end(), [&](auto & c) { return c && ratioOf(c->ratio) == third; }));
      for (auto & column : alto.upper) CHECK(!column || !chords.isBorrowed(column->ratio));
    }
  }
  // The corrections of the three on a key, as they are written, are of three notes.
  for (auto & [ratios, ratio] : keys) {
    std::set<std::string> written;
    for (auto r : ratios) {
      Note note(5 * 53, 100);
      note.setTuningCorrection(r.correctionCents(53));
      written.insert(std::string(note.getFx()));
    }
    CHECK(written.size() == 3);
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
          const auto & members = row.members;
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
           Case{Scale::OTONAL, 7 / 6_r, S, 28 / 15_r, 48}, // D♯'s other third, not 15/8
           Case{Scale::OTONAL, 7 / 5_r, S, 28 / 15_r, 48}, // F♯↑'s other fifth
           Case{Scale::OTONAL, 4 / 3_r, S, 16 / 15_r, 5},  // not 15/14
           Case{Scale::UTONAL, 12 / 7_r, H, 15 / 14_r, 5}, // B𝄫's other third, not 16/15
           Case{Scale::UTONAL, 10 / 7_r, H, 15 / 14_r, 5},
           Case{Scale::UTONAL, 3 / 2_r, H, 15 / 8_r, 48}}) {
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
