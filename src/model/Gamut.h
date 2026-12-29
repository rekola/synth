#ifndef _GAMUT_H_
#define _GAMUT_H_

#include "Ratio.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// A gamut is a set of just ratios above the tonic that scales (Scale.h) are
// selections from, and that the tuner (JustIntonation.h) tunes from whatever
// scale a song is in. There are three: the extended diamond below (kExtendedDiamond),
// which the otonal and utonal scales select from, Ellis's duodene (kDuodene),
// and the Pythagorean gamut (kPythagorean), a chain of fifths.
//
// The extended diamond is made from eleven odd identities (gamut::kIdentities):
// every quotient of two of them, octave-reduced, less one reciprocal pair: 65
// ratios on 47 keys of 53-EDO. A quotient of the greater by the smaller is
// otonal, its reciprocal utonal, so the gamut has two harmonic sides of 34,
// each the mirror r -> 2/r of the other; the tonic, the fourth and the fifth are
// in both. Seventeen notes of each side are the degrees of its melodic scale, the
// roots; the others are supporting notes, which chords are made with.
// docs/extended-diamond.md has the construction.
enum class GamutSide {
  BOTH,   // on both sides
  OTONAL, // on the otonal side only
  UTONAL, // on the utonal side only
};

constexpr bool onSide(GamutSide note, GamutSide side) { return note == GamutSide::BOTH || note == side; }

struct GamutNote {
  Ratio ratio;
  GamutSide side;
  // In Note::stringToKey()'s syntax, resolved by the song's tuning. The arrow
  // is one 53-EDO step and ignored elsewhere.
  std::string_view spelling;
  // Index of the mirror note in the same table (itself for 1/1), or
  // gamut::kNoMirror when the table is not closed under mirroring.
  std::size_t mirror;
  // A degree of the melodic scale of its side. False for a supporting note.
  bool degree = true;
};

namespace gamut {
inline constexpr std::size_t kNoMirror = static_cast<std::size_t>(-1);

// The seven-note core of each scale: the octave divided at the fourth (its
// harmonic mean) and the fifth (its arithmetic mean), then the fourth and the
// fifth above the tonic and the ones below its octave each divided once more, by
// the arithmetic mean for otonal and by the harmonic mean for utonal. Ascending.
constexpr std::array<Ratio, 7> core(GamutSide side) {
  constexpr Ratio tonic{1, 1}, octave{2, 1};
  constexpr Ratio fourth = harmonicMean(tonic, octave), fifth = arithmeticMean(tonic, octave);
  auto divide = [&](Ratio low, Ratio high) { return side == GamutSide::UTONAL ? harmonicMean(low, high) : arithmeticMean(low, high); };
  return {tonic, divide(tonic, fourth), divide(tonic, fifth), fourth, fifth, divide(fourth, octave), divide(fifth, octave)};
}

// The odd identities of the extended diamond: those of the 7-limit diamond (1, 3, 5, 7), every product of two of them, and 27.
inline constexpr std::array<int, 11> kIdentities = {1, 3, 5, 7, 9, 15, 21, 25, 27, 35, 49};

// A quotient of the identities that is left out, with its reciprocal: neither carries a fifth, and each falls on the key of
// another note of its side in 53-EDO.
inline constexpr Ratio kExcluded{49, 25};

namespace detail {
struct SidedRatio {
  Ratio ratio;
  bool otonal = false, utonal = false;
};

// Every distinct quotient with the sides it is on, ascending; `size` of them.
struct Quotients {
  std::array<SidedRatio, kIdentities.size() * kIdentities.size()> notes{};
  std::size_t size = 0;
  constexpr void add(Ratio ratio, bool otonal, bool utonal) {
    if (ratio == kExcluded || ratio == kExcluded.mirror()) return;
    for (std::size_t i = 0; i < size; i++) {
      if (notes[i].ratio != ratio) continue;
      notes[i].otonal |= otonal;
      notes[i].utonal |= utonal;
      return;
    }
    notes[size++] = {ratio, otonal, utonal};
  }
};

constexpr Quotients quotients() {
  Quotients out;
  for (int a : kIdentities) {
    for (int b : kIdentities) out.add(Ratio{a, b}.reduced(), a >= b, a <= b);
  }
  // The fourth and the fifth are in both cores, so on both sides.
  for (auto ratio : {Ratio{4, 3}, Ratio{3, 2}}) out.add(ratio, true, true);
  std::sort(out.notes.begin(), out.notes.begin() + static_cast<std::ptrdiff_t>(out.size), [](const SidedRatio & a, const SidedRatio & b) { return a.ratio < b.ratio; });
  return out;
}

// Every pitch the melodic degrees are chosen from: the notes of the two cores together, and the two means of each pair of them
// within one octave, both ends included. Made once: a compiler's limit on constant evaluation leaves no room to make them for each
// ratio of the gamut.
constexpr auto coreMeans() {
  std::array<Ratio, 15> cores{};
  std::size_t size = 0;
  for (auto side : {GamutSide::OTONAL, GamutSide::UTONAL}) {
    for (auto note : core(side)) cores[size++] = note;
  }
  cores[size++] = Ratio{2, 1};
  std::array<Ratio, cores.size() * cores.size()> out{}; // the unused ones are 1/1, the tonic
  std::size_t count = 0;
  for (auto low : cores) {
    out[count++] = low.reduced();
    for (auto high : cores) {
      if (!(low < high)) continue;
      out[count++] = arithmeticMean(low, high).reduced();
      out[count++] = harmonicMean(low, high).reduced();
    }
  }
  return out;
}
inline constexpr auto kCoreMeans = coreMeans();

// The 53-EDO key of a 7-limit ratio within the octave, counted by its primes: 3, 5 and 7 are 84, 123 and 149 steps. It is the
// nearest key for every ratio of the gamut.
constexpr int stepIn53(Ratio ratio) {
  auto steps = [](int n) {
    int out = 0;
    for (; n % 2 == 0; n /= 2) out += 53;
    for (; n % 3 == 0; n /= 3) out += 84;
    for (; n % 5 == 0; n /= 5) out += 123;
    for (; n % 7 == 0; n /= 7) out += 149;
    return out;
  };
  return steps(ratio.num) - steps(ratio.den);
}

// The name of a 53-EDO key in the extended diamond: without an arrow wherever one of the usual accidentals reaches the key.
// Where a sharp and a flat both do, an otonal note has the sharp.
constexpr std::string_view spelling(int step, bool otonal) {
  constexpr std::array<std::string_view, 53> kNames = {
      "C", "C↑", "D𝄫", "C♯", "C♯↑", "D♭↓", "D♭", "C𝄪", "D↓", "D", "E𝄫", "D♯↓", "D♯", "E♭↓",
      "E♭", "F𝄫", "D𝄪", "E", "E↑", "F♭", "E♯", "F↓", "F", "F↑", "G𝄫", "F♯", "F♯↑",
      "G♭↓", "G♭", "F𝄪", "G↓", "G", "A𝄫", "G♯↓", "G♯", "A♭↓", "A♭", "A♭↑", "G𝄪", "A",
      "A↑", "B𝄫", "A♯", "A♯↑", "B♭↓", "B♭", "C𝄫", "B↓", "B", "B↑", "C♭", "B♯", "C↓"};
  if (otonal && step == 24) return "E𝄪";
  if (otonal && step == 46) return "A𝄪";
  return kNames[static_cast<std::size_t>(step)];
}

inline constexpr Quotients kQuotients = quotients();
inline constexpr std::size_t kExtendedDiamondSize = kQuotients.size;

constexpr std::array<GamutNote, kExtendedDiamondSize> extendedDiamond() {
  std::array<GamutNote, kExtendedDiamondSize> out{};
  const auto & made = kQuotients;
  for (std::size_t i = 0; i < out.size(); i++) {
    const auto & note = made.notes[i];
    out[i].ratio = note.ratio;
    out[i].side = !note.utonal ? GamutSide::OTONAL : !note.otonal ? GamutSide::UTONAL
                                                                  : GamutSide::BOTH;
    out[i].spelling = spelling(stepIn53(note.ratio), note.otonal);
    out[i].degree = std::find(kCoreMeans.begin(), kCoreMeans.end(), note.ratio) != kCoreMeans.end();
    const Ratio mirror = note.ratio.mirror();
    for (std::size_t j = 0; j < out.size(); j++) {
      if (made.notes[j].ratio == mirror) out[i].mirror = j;
    }
  }
  return out;
}
} // namespace detail

// By ascending ratio, so the mirror of index i is size() - i (1/1 is its own).
inline constexpr auto kExtendedDiamond = detail::extendedDiamond();

constexpr std::size_t countIn(std::span<const GamutNote> table, GamutSide side, bool degrees_only) {
  std::size_t count = 0;
  for (const auto & note : table) count += onSide(note.side, side) && (note.degree || !degrees_only);
  return count;
}

// The Pythagorean gamut: thirteen notes of the chain of fifths, six below the
// tonic and six above, octave-reduced and in the order of the chain. All are 3-limit. For 53-EDO only:
// 31-EDO cannot tune it under any spelling (81/64 lies between its steps 10
// and 11). The spellings are 53-EDO's names for each note's step, where the
// natural notes are the just major scale, so they are not always the
// chain-of-fifths names (given in the comments): the Pythagorean E, A and B♭
// are an arrow away from the natural ones, and the notes six fifths out are
// named for the nearer step.
inline constexpr std::array<GamutNote, 13> kPythagorean = {{
    {Ratio{1024, 729}, GamutSide::BOTH, "F♯↑", 12}, // chain: G♭, 6 fifths down
    {Ratio{256, 243}, GamutSide::BOTH, "C♯↑", 11},  // chain: D♭
    {Ratio{128, 81}, GamutSide::BOTH, "A♭↓", 10},   // chain: A♭
    {Ratio{32, 27}, GamutSide::BOTH, "E♭↓", 9},     // chain: E♭
    {Ratio{16, 9}, GamutSide::BOTH, "B♭↓", 8},      // chain: B♭
    {Ratio{4, 3}, GamutSide::BOTH, "F", 7},         // chain: F
    {Ratio{1, 1}, GamutSide::BOTH, "C", 6},
    {Ratio{3, 2}, GamutSide::BOTH, "G", 5},       // chain: G
    {Ratio{9, 8}, GamutSide::BOTH, "D", 4},       // chain: D
    {Ratio{27, 16}, GamutSide::BOTH, "A↑", 3},    // chain: A
    {Ratio{81, 64}, GamutSide::BOTH, "E↑", 2},    // chain: E
    {Ratio{243, 128}, GamutSide::BOTH, "B↑", 1},  // chain: B
    {Ratio{729, 512}, GamutSide::BOTH, "G♭↓", 0}, // chain: F♯, 6 fifths up
}};

// Ellis's duodene: twelve 5-limit notes, one per key of 12-EDO. B♭ is 9/5, not
// 16/9, so that in minor the v and ♭III triads are pure; F-B♭ is then 27/20,
// the comma any fixed twelve-note just scale leaves somewhere. By ascending
// ratio. The spellings mean these ratios in 31 and 53-EDO; the notes are not
// closed under mirroring (the mirror of 9/5 is 10/9).
inline constexpr std::array<GamutNote, 12> kDuodene = {{
    {Ratio{1, 1}, GamutSide::BOTH, "C", kNoMirror},
    {Ratio{16, 15}, GamutSide::BOTH, "D♭↓", kNoMirror},
    {Ratio{9, 8}, GamutSide::BOTH, "D", kNoMirror},
    {Ratio{6, 5}, GamutSide::BOTH, "E♭", kNoMirror},
    {Ratio{5, 4}, GamutSide::BOTH, "E", kNoMirror},
    {Ratio{4, 3}, GamutSide::BOTH, "F", kNoMirror},
    {Ratio{45, 32}, GamutSide::BOTH, "F♯↑", kNoMirror},
    {Ratio{3, 2}, GamutSide::BOTH, "G", kNoMirror},
    {Ratio{8, 5}, GamutSide::BOTH, "A♭", kNoMirror},
    {Ratio{5, 3}, GamutSide::BOTH, "A", kNoMirror},
    {Ratio{9, 5}, GamutSide::BOTH, "B♭", kNoMirror},
    {Ratio{15, 8}, GamutSide::BOTH, "B", kNoMirror},
}};

constexpr bool mirrorsAreConsistent(std::span<const GamutNote> table) {
  for (std::size_t i = 0; i < table.size(); i++) {
    const auto & note = table[i];
    if (note.mirror == kNoMirror) continue;
    if (note.mirror >= table.size() || table[note.mirror].mirror != i) return false;
    if (table[note.mirror].ratio != note.ratio.mirror()) return false;
  }
  return true;
}
constexpr bool hasDistinctNormalizedRatios(std::span<const GamutNote> table) {
  for (std::size_t i = 0; i < table.size(); ++i) {
    if (table[i].ratio != table[i].ratio.reduced()) return false;
    for (std::size_t j = 0; j < i; ++j) if (table[i].ratio == table[j].ratio) return false;
  }
  return true;
}
static_assert(kExtendedDiamond.size() == 65);
static_assert(countIn(kExtendedDiamond, GamutSide::OTONAL, false) == 34 && countIn(kExtendedDiamond, GamutSide::UTONAL, false) == 34);
static_assert(countIn(kExtendedDiamond, GamutSide::OTONAL, true) == 17 && countIn(kExtendedDiamond, GamutSide::UTONAL, true) == 17);
static_assert(hasDistinctNormalizedRatios(kExtendedDiamond));
static_assert(hasDistinctNormalizedRatios(kPythagorean));
static_assert(hasDistinctNormalizedRatios(kDuodene));
static_assert(mirrorsAreConsistent(kExtendedDiamond));
static_assert(mirrorsAreConsistent(kPythagorean));
static_assert(core(GamutSide::OTONAL) == std::array<Ratio, 7>{Ratio{1, 1}, Ratio{7, 6}, Ratio{5, 4}, Ratio{4, 3}, Ratio{3, 2}, Ratio{5, 3}, Ratio{7, 4}});
static_assert(core(GamutSide::UTONAL) == std::array<Ratio, 7>{Ratio{1, 1}, Ratio{8, 7}, Ratio{6, 5}, Ratio{4, 3}, Ratio{3, 2}, Ratio{8, 5}, Ratio{12, 7}});

} // namespace gamut

#endif
